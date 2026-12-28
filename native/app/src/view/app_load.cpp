// Tracks: from a list or a file to a deck, queues, samples, covers and little waveforms.
#include <algorithm>
#include <any>
#include <cmath>
#include <cstdlib>
#include <utility>

#include "cloud/downloads.h"
#include "cloud/soundcloud.h"
#include "gfx/picture.h"
#include "model/cover.h"
#include "stems/separator.h"
#include "sys/trace.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

namespace {
std::string nth(int d) { return std::to_string(d + 1); }
bool memoryError(const std::string& e) { return e == "memory" || e == "outOfMemory"; }
// A file made for a deck: useless from now on.
void discard(std::string& file) {
  if (!file.empty()) sys::removeFile(file);
  file.clear();
}
const sys::FileFilter& audioFiles() {
  static const sys::FileFilter f{"Audio", "*.mp3;*.wav;*.flac;*.aif;*.aiff;*.m4a;*.aac;*.ogg;*.opus;*.webm"};
  return f;
}
}  // namespace

// ---- loading ------------------------------------------------------------------------

void App::load(int d, const TrackPtr& t, bool autoplay) { bring(d, t, autoplay, nullptr); }

void App::restore(int d, const TrackPtr& t, std::function<void(bool)> done) { bring(d, t, false, std::move(done)); }

void App::bring(int d, const TrackPtr& t, bool autoplay, std::function<void(bool)> restored) {
  const auto refuse = [&](const std::string& why) {
    if (restored) restored(false);
    else if (!why.empty()) flash(why);
  };
  if (!t || !t->playable()) {
    refuse({});
    return;
  }
  DeckView& v = at(d);
  if (t->drm) {
    refuse(tr("track_drm_protected_status", {{"name", t->name}}));
    return;
  }
  for (int k = 0; k < kDecks; k++) {
    if (k == d || !deck(k).playing || !at(k).track || at(k).track->key != t->key) continue;
    if (!restored) at(k).shakeUntil = v.shakeUntil = now_ + 0.55;
    refuse(tr("track_already_playing", {{"n", nth(k)}}));
    return;
  }
  if (!restored) flash(v.coming ? tr("load_cancelled", {{"n", nth(d)}, {"old", v.coming->name}, {"name", t->name}}) : std::string(tr("reading_file")));
  const uint32_t request = ++v.request;
  letComingGo(d);
  v.coming = t;
  v.restored = std::move(restored);
  const std::string notice = tr("loading_title", {{"name", t->title.empty() ? t->name : t->title}});
  v.notice = notice;
  if (t->kind == Track::Kind::File) {
    openFile(d, t, t->path, false, autoplay, request);
    return;
  }
  // SoundCloud: a copy comes first, read like any file.
  const uint32_t id = soundCloud->fetch(
      t,
      [this, d, request, notice](double part) {
        if (at(d).request == request) at(d).notice = notice + "  " + fixed(part * 100, 0) + " %";
      },
      [this, d, t, autoplay, request](const std::string& path, const std::string& error) {
        DeckView& x = at(d);
        if (x.request != request) return;
        x.scRequest = 0;
        if (path.empty()) {
          loadFailed(d, t, error);
          return;
        }
        x.comingCopy = path;
        openFile(d, t, path, false, autoplay, request);
      });
  if (v.request == request && v.coming == t) v.scRequest = id;
}

// What was on its way to this deck is not wanted any more.
void App::letComingGo(int d) {
  DeckView& v = at(d);
  if (v.coming) mix.cancelLoad(d);
  if (v.scRequest) soundCloud->cancel(std::exchange(v.scRequest, 0u));
  discard(v.comingFile);
  v.coming = nullptr;
  if (const auto restored = std::exchange(v.restored, nullptr)) restored(false);
}

void App::openFile(int d, const TrackPtr& t, const std::string& path, bool temporary, bool autoplay, uint32_t request) {
  const KnownPtr known = library.known(t->key);
  trace(Trace::Load, [&] { return "deck " + nth(d) + " opens " + path + (temporary ? " (converted)" : "") + (known && known->fresh() ? "" : ", to analyse"); });
  at(d).askedAt = mix.now();
  LoadRequest r;
  r.path = path;
  if (known) r.grid = gridOf(*known);
  r.tempo = !known || !known->fresh();
  r.key = !t->snippet && (!known || (known->musicKey < 0 && !known->keyFailed));
  if (const size_t dash = library.bpmRange.find('-'); dash != std::string::npos) {
    r.lo = std::atof(library.bpmRange.c_str());
    r.hi = std::atof(library.bpmRange.c_str() + dash + 1);
  }
  if (known && known->rekordbox && !known->aligned) {
    if (std::vector<double> beats = unpackBeats(known->beats); beats.size() > 8) r.imported = std::move(beats);
  }
  const auto current = [this, d, request] { return at(d).request == request; };
  r.opened = [=, this] {
    if (!current()) return;
    // The stems are kept under the name of the track, not of a file made from it.
    at(d).file = t->kind == Track::Kind::File ? t->path : at(d).comingCopy;
    opened(d, t, autoplay);
  };
  r.slow = [=, this] {
    if (current()) flash(tr("app_drive_slow", {{"n", nth(d)}, {"name", t->name}}), 30);
  };
  r.analysed = [=, this, tempo = r.tempo, key = r.key](const Json& done) { analysed(d, t, tempo, key, done); };
  r.failed = [=, this](const std::string& error, const std::string& message) {
    const bool other = error == "unsupported" && !temporary && !options.helper.empty();
    if (!other) logLine("load: " + t->name + ": " + error + (message.empty() ? "" : " (" + message + ")"));
    if (!current()) return;
    if (!other || at(d).track == t) {
      loadFailed(d, t, error);
      return;
    }
    // A format of the system's codecs: a helper makes a WAV file of it.
    flash(std::string(tr("app_decoding_file")), 20);
    analyser->convert(path, [=, this](const std::string& wav, const std::string& why) {
      if (wav.empty()) logLine("conversion: " + t->name + ": " + why);
      if (!current()) {
        if (!wav.empty()) sys::removeFile(wav);
      } else if (wav.empty()) {
        loadFailed(d, t, why);
      } else {
        at(d).comingFile = wav;
        openFile(d, t, wav, true, autoplay, request);
      }
    });
  };
  mix.load(d, r);
}

void App::opened(int d, const TrackPtr& t, bool autoplay) {
  DeckView& v = at(d);
  Deck& k = deck(d);
  logLine(format("[load] deck %d: %s, %.0f s, ready in %.0f ms", d + 1, t->name.c_str(), k.duration, (mix.now() - v.askedAt) * 1000));
  discard(v.temporary);
  v.temporary.swap(v.comingFile);
  v.track = t;
  v.coming = nullptr;
  v.notice.clear();
  separator->forget(d);
  v.fxHeld = -1;
  v.cueHeld = false;
  v.cuePlayers = {};
  v.loopPlayer = -1;
  if (const KnownPtr known = library.known(t->key)) {
    k.musicKey = known->musicKey;
    k.hotCues = known->hotCues;
  }
  library.edit(t->key, [&](Known& f) { f.duration = k.duration; });
  if (const auto restored = std::exchange(v.restored, nullptr)) {
    restored(true);
    return;
  }
  library.played(*t);
  used_[t->key] = true;
  flash(tr("track_loaded", {{"name", t->name}, {"n", nth(d)}}));
  if (browser->mode() == Browser::Mode::History) browser->listChanged();
  if (autoplay) play(d);
}

void App::analysed(int d, const TrackPtr& t, bool tempo, bool key, const Json& done) {
  Analysis a = parseAnalysis(done);
  a.tempo = tempo;
  a.key = key;
  const bool here = at(d).track == t;
  trace(Trace::Load, [&] { return "deck " + nth(d) + " analysed " + t->name + (tempo ? ", tempo" : "") + (key ? ", key" : ""); });
  if (here) a.duration = deck(d).duration;
  if (tempo || key) library.store(t->key, a, t->snippet);
  // The grid of another program, now set on the sound of this decoder.
  if (const Json& moved = done["imported"]; moved.isObject()) {
    std::vector<double> beats;
    for (size_t i = 0; i < moved["beats"].size(); i++) beats.push_back(moved["beats"].at(i).asNumber(0));
    library.edit(t->key, [&](Known& f) {
      f.aligned = true;
      if (beats.empty() || moved["shift"].asNumber(0) == 0) return;
      f.beatOffset = beats.front();
      f.beats = packBeats(beats);
    });
  }
  if (t->kind == Track::Kind::File) analyser->hurry(t);  // its little waveform
  const KnownPtr known = library.known(t->key);
  if (!here || !known) return;
  Deck& k = deck(d);
  const double before = k.bpm();
  k.grid = gridOf(*known);
  k.gridChanged(true);
  k.musicKey = known->musicKey;
  if (!(before > 0) && k.synced && k.playing) mix.sync(d);  // it waited for its tempo
}

void App::loadFailed(int d, const TrackPtr& t, const std::string& error) {
  trace(Trace::Load, [&] { return "deck " + nth(d) + " refused " + t->name + ": " + error; });
  DeckView& v = at(d);
  if (v.track == t && !v.coming) {  // what is decoded stays
    flash(tr("track_incomplete", {{"n", nth(d)}, {"name", t->name}}), 8);
    return;
  }
  v.coming = nullptr;
  v.scRequest = 0;
  discard(v.comingFile);
  if (const auto restored = std::exchange(v.restored, nullptr)) {
    v.notice.clear();
    restored(false);
    return;
  }
  v.notice = v.track ? "" : std::string(tr("load_error_title"));
  if (memoryError(error)) {
    if (now_ - memoryMessage_ < 10) return;
    memoryMessage_ = now_;
  }
  const std::string why = memoryError(error) ? std::string(tr("engine_reason_memory"))
                          : error == "unsupported" || error == "corrupt" || error == "io" ? std::string(tr("file_not_readable")) : error;
  flash(tr("track_load_failed", {{"name", t->name}, {"error", why}}), 8);
}

void App::unload(int d) {
  DeckView& v = at(d);
  v.request++;
  letComingGo(d);
  mix.unload(d);
  separator->forget(d);
  v.track = nullptr;
  v.file.clear();
  v.notice.clear();
  discard(v.temporary);
}

void App::loadSelected() {
  const TrackPtr row = browser->selectedTrack();
  if (!row) {
    if (browser->selected() >= 0 && static_cast<size_t>(browser->selected()) < browser->rows().size()) browser->enter(browser->rows()[static_cast<size_t>(browser->selected())]);
    return;
  }
  if (row->playable()) load(active, row);
  else browser->enter(row);
}

void App::analyseAgain(const TrackPtr& t) {
  if (!t || t->kind != Track::Kind::File) {
    flash(std::string(tr("load_track_first")));
    return;
  }
  library.edit(t->key, [](Known& f) {
    f.version = 0;
    f.manual = f.manualBpm = f.manualOffset = f.rekordbox = f.aligned = f.keyFailed = false;
    f.gridShift.reset();
    f.barAnchor.reset();
    f.musicKey = kNoKey;
  });
  again_ = t->key;
  analyser->hurry(t, true);
  flash(tr("reanalyzing_track", {{"name", t->name}}));
}

// The background analysis finished a track: the decks that hold it take the result.
void App::analysisDone(const TrackPtr& t) {
  const bool asked = again_ == t->key;
  if (asked) again_.clear();
  const KnownPtr known = library.known(t->key);
  if (known) {
    for (int d = 0; d < kDecks; d++) {
      Deck& k = deck(d);
      if (!at(d).track || at(d).track->key != t->key || (!asked && k.bpm() > 0)) continue;
      k.grid = gridOf(*known);
      k.gridChanged(true);
      k.musicKey = known->musicKey;
    }
  }
  if (asked) {
    const bool found = known && known->bpm > 0;
    flash(found ? tr("track_reanalyzed", {{"name", t->name}, {"bpm", fixed(known->bpm, 1)}}) : std::string(tr("track_analysis_failed")));
  }
  if (std::any_of(mix.decks.begin(), mix.decks.end(), [](const Deck& k) { return k.playing; })) return;
  const std::string n = std::to_string(browser->trackCount());
  const size_t left = analyser->remaining(), skipped = analyser->skipped();
  std::string text = left ? tr("library_analyzing_status", {{"n", n}, {"remaining", left}}) : tr("library_analysis_done", {{"n", n}});
  if (skipped) text += tr("library_long_skipped_note", {{"n", skipped}});
  status(text + browser->cutNote());
}

std::string App::nameOf(int d) const {
  const DeckView& v = view[static_cast<size_t>(d)];
  return v.track ? v.track->name : std::string();
}

void App::setHotCue(int d, int i, double t) {
  Deck& k = deck(d);
  k.hotCues[static_cast<size_t>(i)] = t;
  if (at(d).track) library.edit(at(d).track->key, [&](Known& f) { f.hotCues = k.hotCues; });
}

// ---- queues ---------------------------------------------------------------------------

void App::enqueue(int d, const TrackPtr& t) {
  if (!t || !t->playable()) return;
  DeckView& v = at(d);
  if (!v.track && !v.coming && v.queue.empty()) {
    load(d, t);
    return;
  }
  v.queue.push_back(t);
  flash(tr("queue_added", {{"name", t->name}, {"n", nth(d)}}));
}

void App::clearQueue(int d) { at(d).queue.clear(); }

void App::ended(int d) {
  DeckView& v = at(d);
  if (v.queue.empty()) return;
  const TrackPtr next = v.queue.front();
  v.queue.erase(v.queue.begin());
  load(d, next);
  flash(tr("queue_loaded", {{"n", nth(d)}, {"name", next->name}}));
}

void App::drop(int d, const DragData& data) {
  setActive(d);
  if (const auto* const drag = std::any_cast<DragTracks>(&data.value)) {
    if (drag->tracks.empty()) flash(std::string(tr("app_no_audio_file")));
    for (size_t i = 0; i < drag->tracks.size(); i++) i == 0 ? load(d, drag->tracks[0]) : enqueue(d, drag->tracks[i]);
  } else if (const auto* const url = std::any_cast<std::string>(&data.value)) {
    downloads->add(*url, d);
  }
}

// ---- samples ----------------------------------------------------------------------------

void App::assignSamples(int first) {
  pickFiles(std::string(tr("sampler_title")), audioFiles(), true, [this, first](std::vector<std::string> files) {
    for (size_t i = 0; i < files.size() && static_cast<size_t>(first) + i < samples.size(); i++) {
      samples[static_cast<size_t>(first) + i].path = files[i];
      loadSample(first + static_cast<int>(i), false);
    }
    if (!files.empty()) saveSamples();
  });
}

void App::loadSample(int i, bool quiet) {
  Sample& s = samples[static_cast<size_t>(i)];
  const bool was = s.state == Sample::Missing;
  s.name = sys::withoutExtension(sys::fileName(s.path));
  if (!was) s.state = Sample::Loading;
  const std::string path = s.path;
  const auto finish = [this, i, path, was, quiet](const std::string& error) {
    Sample& x = samples[static_cast<size_t>(i)];
    if (x.path != path) return;
    x.state = error.empty() ? Sample::Ready : Sample::Missing;
    if (memoryError(error)) flash(std::string(tr("engine_memory_sample")));
    else if (!error.empty() && !quiet) flash(tr("sampler_missing_status", {{"name", x.name}}));
    else if (was) flash(tr("sampler_back_status", {{"name", x.name}}));
  };
  mix.loadSample(i, path, [this, i, path, finish](const std::string& error) {
    if (error != "unsupported" || options.helper.empty()) {
      finish(error);
      return;
    }
    analyser->convert(path, [this, i, finish](const std::string& wav, const std::string& why) {
      if (wav.empty()) {
        finish(why);
        return;
      }
      mix.loadSample(i, wav, [wav, finish](const std::string& e) {
        sys::removeFile(wav);
        finish(e);
      });
    });
  });
}

void App::saveSamples() {
  Json bank = Json::array();
  for (const Sample& s : samples) bank.push(s.path.empty() ? Json::null() : Json::string(s.path));
  settings.set("samplerBank", bank);
}

// A drive that came back.
void App::retrySamples() {
  if (now_ - samplesTried_ < 5) return;
  samplesTried_ = now_;
  for (int i = 0; i < kPads; i++) {
    if (samples[static_cast<size_t>(i)].state == Sample::Missing) loadSample(i, true);
  }
}

void App::playSample(int i) {
  Sample& s = samples[static_cast<size_t>(i)];
  if (s.state == Sample::Empty) {
    assignSamples(i);
  } else if (s.state == Sample::Missing) {
    loadSample(i, false);
  } else {
    if (s.voice) mix.stopSample(s.voice);
    s.voice = mix.playSample(i, 1);
  }
}

// ---- stems ------------------------------------------------------------------------------

void App::stemPress(int d, int group) {
  Deck& k = deck(d);
  if (!k.loaded || !at(d).track) {
    flash(std::string(tr("stems_need_track")));
    return;
  }
  if (!k.stemsReady) {
    separator->ensure(d, [this, d, group] { stemPress(d, group); });
    return;
  }
  if (!k.stemsOn) {
    for (int s = 0; s < om::kNumStems; s++) k.setStemGain(static_cast<om::Stem>(s), 1);
    k.setStemsOn(true);
  }
  const double gain = stemAudible(d, group) ? 0 : 1;
  if (group == 0) k.setStemGain(om::Stem::Vocals, gain);
  if (group == 1) k.setStemGain(om::Stem::Drums, gain);
  if (group == 2) {
    k.setStemGain(om::Stem::Bass, gain);
    k.setStemGain(om::Stem::Other, gain);
  }
}

bool App::stemAudible(int d, int group) const {
  const Deck& k = deck(d);
  if (!k.stemsOn) return true;
  const om::Stem s = group == 0 ? om::Stem::Vocals : group == 1 ? om::Stem::Drums : om::Stem::Other;
  return k.stemGain[static_cast<size_t>(s)] > 0.5;
}

// The stems of what is on the decks, made before they are asked for. Without a
// graphics card Demucs takes the whole processor: never while a track plays.
void App::prepareStems() {
  constexpr double kLongest = 15 * 60;  // a whole mix would take gigabytes of memory
  if (now_ < stemsAt_) return;
  stemsAt_ = now_ + 3;
  if (!settings.flag("autoStems", true)) return;
  const DemucsInfo python = separator->python();
  if (python.python.empty()) return;
  if (!python.cuda && std::any_of(mix.decks.begin(), mix.decks.end(), [](const Deck& k) { return k.playing; })) return;
  int next = -1;
  for (int d = 0; d < kDecks; d++) {
    const Deck& k = deck(d);
    const DeckView& v = at(d);
    if (separator->busy(d)) return;
    if (next < 0 && k.loaded && v.track && !k.stemsReady && !v.track->snippet && k.duration <= kLongest && !v.file.empty() && v.file != v.stemsTried) next = d;
  }
  if (next < 0) return;
  at(next).stemsTried = at(next).file;
  separator->ensure(next, nullptr, true);
}

// ---- pictures of the tracks ----------------------------------------------------------------

bool App::cover(const TrackPtr& t, float uv[4]) {
  if (!renderer || !t) return false;
  if (t->kind == Track::Kind::SoundCloud) return soundCloud->artwork(t, uv);
  if (t->kind != Track::Kind::File) return false;
  constexpr int kSide = kImageSize;
  enum { Asked = 1, None, Made };
  const uint64_t id = makeId(t->key);
  int& state = covers_[t->key];
  if (state == Made && renderer->imageSlot(id, uv)) return true;
  if (state == Asked || state == None || coversAsked_ >= 4) return false;
  state = Asked;
  coversAsked_++;
  workers.run(
      [path = t->path] {
        std::vector<uint8_t> rgba;
        const std::string image = readCover(path);
        if (image.empty() || !decodePicture(reinterpret_cast<const uint8_t*>(image.data()), image.size(), kSide, rgba)) rgba.clear();
        return rgba;
      },
      [this, id, key = t->key](std::vector<uint8_t> rgba) {
        coversAsked_--;
        float at0[4];
        covers_[key] = !rgba.empty() && renderer && renderer->setImage(id, rgba.data(), kSide, kSide, at0) ? Made : None;
      });
  return false;
}

int App::preview(const TrackPtr& t, int* columns) {
  const KnownPtr k = renderer ? library.known(t->key) : nullptr;
  if (!k || k->preview.size() < 5) {
    if (renderer && t->kind == Track::Kind::SoundCloud) soundCloud->wantPreview(t);
    return -1;
  }
  const std::string& bytes = k->preview;
  const int n = static_cast<int>(std::min<size_t>(bytes.size() / 5, kPreviewColumns));
  bool fresh = false;
  const int slot = renderer->previewSlot(makeId(t->key, std::hash<std::string_view>{}(bytes)), &fresh);
  if (slot >= 0 && fresh) {
    uint32_t rgb[kPreviewColumns];
    float top[kPreviewColumns], bottom[kPreviewColumns];
    for (int i = 0; i < n; i++) {
      const auto* const c = reinterpret_cast<const uint8_t*>(bytes.data()) + i * 5;
      top[i] = static_cast<float>(c[0]) / 255;
      bottom[i] = static_cast<float>(c[1]) / 255;
      rgb[i] = static_cast<uint32_t>(c[2]) << 16 | static_cast<uint32_t>(c[3]) << 8 | c[4];
    }
    renderer->setPreview(slot, rgb, top, bottom, n);
  }
  *columns = n;
  return slot;
}

}  // namespace omapp
