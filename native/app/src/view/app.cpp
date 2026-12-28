#include "view/app.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <vector>

#include "cloud/downloads.h"
#include "cloud/soundcloud.h"
#include "control/controllers.h"
#include "plugins/plugins.h"
#include "stems/separator.h"
#include "studio/editor_main.h"
#include "sys/secret.h"
#include "sys/trace.h"
#include "ui/theme.h"
#include "view/privacy.h"
#include "view/session.h"

namespace omapp {

namespace {
constexpr float kBarHeight = 46, kMixerWidth = 316;

bool anyPlaying(const Mix& mix) {
  return std::any_of(mix.decks.begin(), mix.decks.end(), [](const Deck& k) { return k.playing; });
}

// The last five are enough to look for a cause.
void removeOldCrashes(const std::string& dir) {
  std::vector<sys::Entry> files;
  if (!sys::list(dir, files)) return;
  std::erase_if(files, [](const sys::Entry& f) { return f.dir || f.name.rfind("crash-", 0) != 0 || sys::extension(f.name) != "dmp"; });
  std::sort(files.begin(), files.end(), [](const sys::Entry& a, const sys::Entry& b) { return a.name > b.name; });  // the date is in the name
  for (size_t i = 5; i < files.size(); i++) sys::removeFile(files[i].path);
}
}  // namespace

std::string clockText(double seconds) { return seconds < 0 ? "−" + timeText(-seconds) : timeText(seconds); }

App::App(Ui& u, Host& h, AppOptions o) : ui(u), host(h), options(std::move(o)) {}

App::~App() { stop(); }

bool App::start(std::string* err) {
  sys::makeDirs(options.dataDir);
  const bool wiped = wipeIfAsked(options.dataDir);
  // The sign-ins are kept under the protection of the Windows account.
  scSeal = ytSeal = [](std::string_view text, std::string& out) {
    out = sys::seal(text);
    return !out.empty();
  };
  scUnseal = ytUnseal = [](std::string_view text, std::string& out) {
    out = sys::unseal(text);
    return !out.empty();
  };
  ytBrowserProgId = sys::defaultBrowser;
  sys::makeDirs(options.tempDir);
  std::vector<sys::Entry> left;  // by a session that did not end well
  if (sys::list(options.tempDir, left)) {
    for (const sys::Entry& f : left) {
      if (!f.dir && (f.name.rfind("track-", 0) == 0 || f.name.rfind("analysis-", 0) == 0) && sys::extension(f.name) == "wav") sys::removeFile(f.path);
    }
  }
  removeOldCrashes(options.dataDir);
  setLogFile(sys::join(options.dataDir, "openmix.log"));
  logLine("[start] OpenMix " OM_APP_VERSION ", " + sys::machine());
  saver.onState = [this](bool failing) { flash(std::string(tr(failing ? "library_save_failed" : "library_save_ok_again")), 8); };
  settings.open(sys::join(options.dataDir, "settings.json"));
  if (wiped) {  // what was erased does not come back from there
    settings.setFlag("electronTaken", true);
    settings.setFlag("electronAccounts", true);
  }
  setDiagnostic(settings.flag("diagnostic", false));
  takeAccounts();
  setLanguage(settings.text("lang", sys::language()));
  // A library of a hundred thousand tracks takes a moment: meanwhile the engine starts.
  std::thread opening([this] { library.open(options.dataDir); });

  library.bpmRange = settings.text("bpmRange", "85-170");
  deckCount = settings.number("deckCount", 4) == 2 ? 2 : 4;
  scratchSound = settings.flag("scratchSound", true);
  keepBar = settings.flag("keepBarOnJump", true);
  snapRelease = settings.flag("snapRelease", true);
  largeWaves = settings.text("waveSize", "normal") == "grand";
  libraryHidden = settings.flag("libraryHidden", false);
  waveWindow = std::clamp(settings.number("waveWindow", 8), 0.5, 60.0);
  setPalette(settings.text("wavePalette", "rgb"));
  // The mix sends all of this to the engine when it starts.
  mix.gridOffset = std::clamp(settings.number("gridOffsetMs", 0), -60.0, 60.0) / 1000;
  mix.keylockPrecision = settings.flag("keylockPrecision", false);
  for (int d = 0; d < kDecks; d++) {
    deck(d).keylock = settings.flag("keylock" + std::to_string(d), false);
    const double range = settings.number("tempoRange" + std::to_string(d), 0.16);
    at(d).tempoRange = std::find(std::begin(kTempoRanges), std::end(kTempoRanges), range) != std::end(kTempoRanges) ? range : 0.16;
  }
  mix.onEnded = [this](int d) { ended(d); };
  mix.onEvent = [this](const std::string& name, const Json& e) { engineEvent(name, e); };
  mix.prepareWave = [this](const std::shared_ptr<const WaveData>& wave) {
    std::lock_guard lock(rendererMutex_);
    if (renderer) renderer->prepareWave(wave);
  };
  main.setWake(host.wake);
  const bool ok = mix.start(options.engine, host.wake, err);
  opening.join();
  if (!ok) return false;
  started_ = true;
  now_ = shown = mix.now();

  browser = std::make_unique<Browser>(library, settings, workers);
  browser->ownFolder = settings.text("ownFolder", sys::join(sys::place(sys::Place::Music), "OpenMix"));
  browser->onStatus = [this](const std::string& s) { status(s); };
  browser->onList = [this] { watchList(); };
  analyser = std::make_unique<Analyser>(library, main, options.helper, options.tempDir);
  analyser->onDone = [this](const TrackPtr& t) { analysisDone(t); };
  soundCloud = std::make_unique<SoundCloud>(*this);
  downloads = std::make_unique<Downloads>(*this);
  separator = std::make_unique<Separator>(*this);
  plugins = std::make_unique<Plugins>(*this);
  phone = std::make_unique<Phone>(*this);
  browser->onSoundCloudRoot = [this] { soundCloud->showRoot(); };
  browser->onSoundCloudRow = [this](const TrackPtr& row) { soundCloud->open(row); };
  phone->search = [this](const std::string& query, auto done) {
    soundCloud->guestSearch(query, std::move(done));
  };
  phone->openLink = [this](const std::string& url, auto done) {
    soundCloud->resolveTrack(url, std::move(done));
  };
  phone->artwork = [this](const std::string& url, float uv[4]) {
    return soundCloud->artworkUrl(url, uv);
  };
  downloads->searchSoundCloud = [this](const std::string& text, auto done) {
    soundCloud->guestSearch(text, [done = std::move(done)](bool ok, std::vector<Phone::Hit> hits) {
      Downloads::Results rows;
      for (Phone::Hit& x : hits) {
        Downloads::Hit row;
        row.url = std::move(x.url);
        row.title = std::move(x.name);
        row.author = std::move(x.artist);
        row.seconds = x.seconds;
        row.soundCloud = true;
        row.drm = x.drm;
        rows.push_back(std::move(row));
      }
      done(std::move(rows), ok ? std::string() : std::string(tr("app_sc_search_failed")));
    });
  };
  if (options.openDevice) {
    soundCloud->start();
    downloads->start();
    separator->start();
    plugins->start();
    phone->start();
  }
  status(std::string(tr("choose_music_folder")));
  const std::string folder = options.libraryFolder.empty() ? settings.text("folder") : options.libraryFolder;
  browser->refreshTree();
  browser->readPlaces();
  if (folder.empty()) browser->showRoots();
  else browser->openFolder(folder);
  if (library.readOnly()) {
    choose(std::string(tr("library_unreadable_title")), std::string(tr("library_unreadable_text")), {{std::string(tr("ok")), nullptr}});
  } else if (const Library::Issue& issue = library.issue(); issue.kind != Library::Issue::None) {
    const std::string name = issue.kind == Library::Issue::Restored ? "library_restored" : issue.kind == Library::Issue::Repaired ? "app_library_repaired" : "library_damaged";
    const sys::Date t = sys::localDate(issue.date);
    std::string text = tr(name + "_text", {{"date", format("%02d/%02d/%04d %02d:%02d", t.day, t.month, t.year, t.hour, t.minute)}});
    if (!issue.aside.empty()) text += tr("library_damaged_kept", {{"name", issue.aside}});
    choose(std::string(tr(name + "_title")), text, {{std::string(tr("ok")), nullptr}});
  }

  const Json bank = settings.json("samplerBank");
  for (size_t i = 0; i < samples.size() && i < bank.size(); i++) {
    if (!bank.at(i).isString() || bank.at(i).asString().empty()) continue;
    samples[i].path = bank.at(i).asString();
    loadSample(static_cast<int>(i), true);
  }
  takeOver();
  if (options.openDevice) openAudio();
  findRecordings();
  studioPinned = settings.flag("studioLanePinned", false);
  if (studioPinned) studioEditor = std::make_unique<studio::Editor>(*this);
  controllers = std::make_unique<Controllers>(*this);
  session = std::make_unique<Session>(*this);
  if (options.openDevice) {
    controllers->start();
    session->start();
  }
  return true;
}

void App::stop() {
  if (!started_) return;
  if (session) session->stop();
  if (controllers) controllers->stop();
  if (downloads) downloads->stop();
  if (phone) phone->stop();
  if (soundCloud) soundCloud->stop();
  if (separator) separator->stop();
  letGo();
  started_ = false;
  if (analyser) analyser->stop();
  if (studioEditor) studioEditor->save();
  if (plugins) plugins->stop();
  mix.stop();
  workers.stop();
  for (DeckView& v : view) {
    if (!v.temporary.empty()) sys::removeFile(v.temporary);
    if (!v.comingFile.empty()) sys::removeFile(v.comingFile);
  }
  logLine(saver.finish() ? "[stop]" : "[stop] some changes could not be written on the disk");
  setTraces(0, {});
}

void App::setRenderer(Renderer* r) {
  std::lock_guard lock(rendererMutex_);
  renderer = r;
  covers_.clear();  // the pictures went with the old one
  if (!r) return;
  for (const Deck& k : mix.decks) {
    if (k.wave) r->prepareWave(k.wave);
  }
}

// The library of the Electron version, once; its file is only read.
void App::takeOver() {
  if (options.electronCache.empty() || !library.empty() || settings.flag("electronTaken", false) || !sys::exists(options.electronCache)) return;
  library.importElectron(options.electronCache, [this](int tracks, const std::string& folder) {
    settings.setFlag("electronTaken", true);
    browser->refreshTree();
    if (!folder.empty() && settings.text("folder").empty() && options.libraryFolder.empty()) browser->openFolder(folder);
    else browser->listChanged();
    watchList();
    flash(tr("app_import_done", {{"n", std::to_string(tracks)}}), 8);
  });
}

// Its SoundCloud accounts, once: sealed again our way, under the ids the library knows them by.
void App::takeAccounts() {
  if (options.electronCache.empty() || settings.flag("electronAccounts", false)) return;
  const std::string dir = sys::folderOf(options.electronCache);
  std::string text;
  Json old, state;
  if (!sys::readFile(sys::join(dir, "turbo-settings.json"), text) || !om::json::parse(text, old, nullptr)) return;
  if (sys::readFile(sys::join(dir, "Local State"), text)) om::json::parse(text, state, nullptr);
  const std::string& key = state["os_crypt"]["encrypted_key"].asString();

  std::vector<Json> all;
  bool owner = false;
  for (const Json& a : settings.json("scAccounts").items()) {
    owner = owner || a["owner"].asBool();
    all.push_back(a);
  }
  int taken = 0, lost = 0;
  for (const Json& a : old["scAccounts"].items()) {
    const std::string &id = a["id"].asString(), &name = a["name"].asString();
    if (id.empty()) continue;
    const auto same = std::find_if(all.begin(), all.end(), [&](const Json& b) {
      return b["id"].asString() == id || (!name.empty() && b["name"].asString() == name);
    });
    if (same != all.end()) {  // signed in again meanwhile
      same->set("id", Json::string(id));
      continue;
    }
    std::string token = sys::unsealElectron(key, a["tokenEnc"].asString()), sealed;
    if (token.empty() || !scSeal(token, sealed)) lost++;  // stays listed, to be signed in again
    Json item = Json::object();
    item.set("id", Json::string(id));
    item.set("name", Json::string(name));
    item.set("owner", Json::boolean(!owner && a["owner"].asBool()));
    item.set("token", Json::string(base64(sealed)));
    all.push_back(std::move(item));
    taken++;
  }
  if (!all.empty()) {
    Json entries = Json::array();
    for (Json& a : all) entries.push(std::move(a));
    settings.set("scAccounts", std::move(entries));
  }
  settings.setFlag("electronAccounts", true);
  if (taken) logLine("[soundcloud] accounts taken over: " + std::to_string(taken) + ", to sign in again: " + std::to_string(lost));
}

void App::watchList() {
  if (analyser) analyser->watch(browser->rows());
}

// ---- one picture ------------------------------------------------------------------

void App::update() {
  now_ = mix.now();
  main.run();
  if (phone) phone->update();
  if (soundCloud) soundCloud->update();
  if (downloads) downloads->update();
  mix.update();
  watchHealth();
  if (plugins) plugins->update();
  if (studioEditor) studioEditor->update(shown);
  if (analyser) analyser->update(now_, anyPlaying(mix) || mix.state().seq.playing != 0);
  if (cardsAt_ > 0 && now_ >= cardsAt_) {
    cardsAt_ = 0;
    refreshOutputs();
  }
  if (controllers) controllers->update();
  if (session) session->update();
  if (separator) prepareStems();
}

void App::input(const Event& e) {
  update();
  ui.event(e, [this] { walk(); }, now_);
  mix.flush();
}

void App::picture() {
  update();
  ui.picture([this] { walk(); }, now_);
  mix.flush();
}

void App::letGo() {
  for (int i = 0; i < kPads; i++) {
    HeldPad& h = keyPads_[static_cast<size_t>(i)];
    if (h.deck >= 0) padRelease(h.deck, i, h.mode);
    h.deck = -1;
  }
  for (int d = 0; d < kDecks; d++) cueUp(d);
  if (started_) mix.flush();
}

bool App::animated() const {
  if (studioEditor && studioEditor->playing()) return true;
  if (ui.busy() || recording || masterMeter.level > 0 || message() || list.rows.at != list.rows.target || list.tree.at != list.tree.target) return true;
  if ((controllers && controllers->animated()) || (phone && phone->panelScroll().at != phone->panelScroll().target)) return true;
  for (int d = 0; d < kDecks; d++) {
    const Deck& k = deck(d);
    const DeckView& v = view[static_cast<size_t>(d)];
    if (k.playing || k.scrubbing || k.spinning || v.coming || v.stemsLoading || v.meter.level > 0 || v.shakeUntil > now_) return true;
    if (std::any_of(v.padUntil.begin(), v.padUntil.end(), [&](double t) { return t > now_; })) return true;
  }
  return false;
}

void App::walk() {
  ui.d.box(ui.screen, theme::kBg);
  if (ui.dt > 0) {
    for (int d = 0; d < kDecks; d++) at(d).meter.feed(deck(d).peak, ui.now, ui.dt);
    masterMeter.feed(mix.state().mixer.master_peak, ui.now, ui.dt, 1.0f);
  }
  if (const Event* e = ui.pending(); e && (e->type == Event::KeyUp || (!studioOpen && !ui.focus() && !ui.dialogOpen() && !ui.menuOpen()))) keyboard();
  if (controllers) controllers->reach = {};
  layout(ui.screen);
  requestsPanel(*this);
  if (!studioOpen) gamepadMarks(*this);
  ui.overlays();
}

void App::openStudio(bool on) {
  if (on && !studioEditor) studioEditor = std::make_unique<studio::Editor>(*this);
  studioOpen = on;
  letGo();  // the keys go to what is shown
  ui.setFocus(0);
  if (on) studioEditor->opened();
}

void App::pinStudio(bool on) {
  studioPinned = on;
  settings.setFlag("studioLanePinned", on);
  if (on && !studioEditor) studioEditor = std::make_unique<studio::Editor>(*this);
}

void App::layout(Rect r) {
  if (studioOpen && studioEditor) {
    topBar(*this, r.cutTop(kBarHeight));
    studioEditor->draw(ui, r);
    const DropHit drop = ui.drop(makeId("studio-drop"), r, kDragTracks);
    if (drop.over) ui.d.outline(r, theme::kAccent);
    if (const auto* const drag = drop.dropped ? std::any_cast<DragTracks>(&drop.data->value) : nullptr) {
      std::vector<std::string> paths;
      for (const TrackPtr& t : drag->tracks) {
        if (t->kind == Track::Kind::File) paths.push_back(t->path);
      }
      studioEditor->importFiles(paths);
    }
    return;
  }
  const bool four = deckCount == 4;
  const float decksMin = (four ? 342.0f : 230.0f) + 12;
  const auto rows = static_cast<float>(deckCount);
  float row = largeWaves ? 80.0f : four ? 58.0f : 74.0f;
  float lib = libraryHidden ? 0.0f : four ? 238.0f : 300.0f;
  const auto waves = [&] { return 6 + rows * row + 4 * (rows - 1); };
  // A low window: the library gives first, then the waveforms, then the library again.
  const auto missing = [&] { return decksMin - (r.h - kBarHeight - waves() - lib); };
  if (missing() > 0 && lib > 166) lib = std::max(166.0f, lib - missing());
  if (missing() > 0 && row > 44) row = std::max(44.0f, std::floor(row - missing() / rows));
  if (missing() > 0 && lib > 120) lib = std::max(120.0f, lib - missing());

  const Rect bar = r.cutTop(kBarHeight), top = r.cutTop(waves());
  topBar(*this, bar);
  waveRows(*this, top, row);
  if (lib > 0) libraryPanel(*this, r.cutBottom(lib));
  r = r.inset(8, 6);
  const float side = std::floor((r.w - kMixerWidth - 12) / 2);
  Rect left = r.cutLeft(side, 6), right = r.cutRight(side, 6);
  mixerPanel(*this, r);
  if (four) {
    const float h = std::floor((left.h - 6) / 2);
    deckPanel(*this, 0, left.cutTop(h, 6));
    deckPanel(*this, 1, right.cutTop(h, 6));
    deckPanel(*this, 2, left);
    deckPanel(*this, 3, right);
  } else {
    deckPanel(*this, 0, left);
    deckPanel(*this, 1, right);
  }
}

bool App::isCaption(float x, float y) const {
  if (y < 0 || y >= kBarHeight || ui.menuOpen()) return false;  // a press closes the menu
  const auto in = [&](const Rect& r) { return r.contains(x, y); };
  return std::none_of(barItems.begin(), barItems.end(), in) && std::none_of(windowButtons.begin(), windowButtons.end(), in);
}

// ---- messages ---------------------------------------------------------------------

void App::status(const std::string& text) {
  durable_ = text;
  if (message_.action.empty()) message_.until = 0;
}

void App::flash(const std::string& text, double seconds) { message_ = {text, {}, nullptr, now_ + seconds}; }

void App::offer(const std::string& text, const std::string& action, std::function<void()> run) {
  message_ = {text, action, std::move(run), now_ + 20};
}

void App::copyStatus() {
  const Message* m = message();
  sys::setClipboardText(m ? m->text : durable_);
  flash(std::string(tr("status_copied")), 1.2);
}

// ---- keyboard -----------------------------------------------------------------------

void App::keyboard() {
  const Event& e = *ui.pending();
  const bool pad = e.key > key::F1 && e.key <= key::F1 + kPads;
  if (e.type == Event::KeyUp) {
    // What the key pressed, even if another deck or another mode was chosen since.
    if (pad) {
      const int i = e.key - key::F1 - 1;
      HeldPad& h = keyPads_[static_cast<size_t>(i)];
      if (h.deck >= 0) padRelease(h.deck, i, h.mode);
      h.deck = -1;
    } else if (e.key == 'C') {
      for (int d = 0; d < kDecks; d++) cueUp(d);
    }
    return;
  }
  if (e.type != Event::KeyDown) return;
  if (pad && !ui.alt) {
    if (!e.repeat) {
      const int i = e.key - key::F1 - 1;
      keyPads_[static_cast<size_t>(i)] = {active, at(active).padMode};
      padPress(active, i, at(active).padMode);
    }
    ui.use();
    return;
  }
  if (ui.ctrl && !ui.alt && e.key == 'F') {
    ui.setFocus(makeId("search"), true);
    ui.use();
    return;
  }
  if (ui.ctrl || ui.alt) return;
  const int digit = e.code >= '1' && e.code <= '4' ? e.code : e.key;
  if (digit >= '1' && digit <= '4') {
    if (digit - '1' < deckCount) setActive(digit - '1');
    ui.use();
    return;
  }
  const bool first = !e.repeat;
  switch (e.key) {
    case key::Space:
      if (first) play(active);
      break;
    case 'C':
      if (first) cueDown(active);
      break;
    case 'S':
      if (first) sync(active);
      break;
    case key::Enter:
      if (first) loadSelected();
      break;
    case key::F1:
      if (first) showHelp();
      break;
    case key::Up: browser->move(-1); break;
    case key::Down: browser->move(1); break;
    case key::PageUp: browser->move(-10); break;
    case key::PageDown: browser->move(10); break;
    case key::Plus: zoomWaves(1 / 1.35); break;
    case key::Minus: zoomWaves(1.35); break;
    case 'H': setPadMode(active, PadMode::Cue); break;
    case 'J': setPadMode(active, PadMode::Jump); break;
    case 'L': setPadMode(active, PadMode::Loop); break;
    case 'K': setPadMode(active, PadMode::Key); break;
    case 'F': setPadMode(active, PadMode::Fx); break;
    case 'M': setPadMode(active, PadMode::Sampler); break;
    default: return;
  }
  ui.use();
}

// ---- waveforms ----------------------------------------------------------------------

void App::zoomWaves(double factor) {
  waveWindow = std::clamp(waveWindow * factor, 0.5, 60.0);
  settings.setNumber("waveWindow", waveWindow);
}

void App::setPalette(const std::string& name) {
  static const std::pair<const char*, Palette> kNames[] = {
      {"rgb", Palette::Rgb}, {"club", Palette::Club}, {"blueorange", Palette::BlueOrange}, {"neon", Palette::Neon}, {"mono", Palette::Mono}};
  for (const auto& [n, p] : kNames) {
    if (name == n) palette = p;
  }
}

// ---- events of the engine -------------------------------------------------------------

void App::engineEvent(const std::string& name, const Json& e) {
  if (plugins && name.starts_with("vst.")) {
    plugins->event(name, e);
  } else if (name == "device") {
    deviceEvent(e);
  } else if (name == "rec.status") {
    recordingEvent(e);
  } else if (name == "diag" || name == "error") {
    logLine(name + ": " + om::json::stringify(e));
  }
}

}  // namespace omapp
