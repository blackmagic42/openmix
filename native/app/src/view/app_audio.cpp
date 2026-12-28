// The sound cards and the recording of the mix.
#include <algorithm>

#include "om/recorder.h"
#include "sys/trace.h"
#include "view/app.h"

namespace omapp {

namespace {

// A DJ controller has its own sound card: the headphones are plugged there.
bool isController(const std::string& name) {
  static const char* const kMakers[] = {"ddj",     "pioneer", "flx",  "xdj",    "numark",   "hercules", "traktor",
                                        "kontrol", "denon",   "rane", "reloop", "mixtrack", "roland dj"};
  const std::string n = sys::lower(name);
  return std::any_of(std::begin(kMakers), std::end(kMakers), [&](const char* m) { return n.find(m) != std::string::npos; });
}

Cmd defaultCard() {
  Cmd c("device.open");
  c.str("role", "console").flag("followDefault", true).str("mode", "lowlatency");
  return c;
}

// The card of that name; the next one of the same name when this one is not there.
int indexOf(const std::vector<App::Output>& outputs, const std::string& name, int nameIndex) {
  int found = -1;
  for (size_t i = 0; i < outputs.size(); i++) {
    if (outputs[i].name == name && (found < 0 || outputs[i].nameIndex == nameIndex)) found = static_cast<int>(i);
  }
  return found;
}

}  // namespace

// ---- the card of the mix ------------------------------------------------------------------

void App::openAudio() {
  const std::string card = settings.text("audioOut");
  Cmd c = defaultCard();
  if (!card.empty()) {
    c = Cmd("device.open");
    c.str("name", card).num("nameIndex", settings.number("audioOutIndex", 0)).str("mode", "lowlatency");
  }
  mix.client.request(c, [this, card](const Json& r) {
    if (!r["ok"].asBool()) {
      flash(tr("audio_output_error", {{"error", r["error"].asString()}}), 8);
      // The card chosen stays chosen, for the day it is back.
      if (!card.empty()) mix.client.request(defaultCard(), [](const Json&) {}, 20);
    }
    cardsChanged();
  }, 20);
}

// Several events come for one plug: they are waited for together.
void App::cardsChanged() { cardsAt_ = now_ + 0.8; }

void App::refreshOutputs() {
  mix.client.request(Cmd("device.list"), [this](const Json& r) {
    const Json& list = r["devices"];
    outputs.clear();
    for (size_t i = 0; i < list.size(); i++) {
      const Json& o = list.at(i);
      if (o.has("active") && !o["active"].asBool(true)) continue;
      outputs.push_back({o["name"].asString(), static_cast<int>(o["nameIndex"].asNumber(0)), static_cast<int>(o["channels"].asNumber(2)), o["isDefault"].asBool()});
    }
    openPhones(false);
  }, 20);
}

int App::chosenOutput() const {
  const std::string card = settings.text("audioOut");
  return card.empty() ? -1 : indexOf(outputs, card, static_cast<int>(settings.number("audioOutIndex", 0)));
}

void App::chooseOutput(int index) {
  const bool one = index >= 0 && index < static_cast<int>(outputs.size());
  settings.setText("audioOut", one ? outputs[static_cast<size_t>(index)].name : std::string());
  settings.setNumber("audioOutIndex", one ? outputs[static_cast<size_t>(index)].nameIndex : 0);
  openAudio();
  flash(std::string(tr("audio_output_changed")));
}

// ---- the headphones ------------------------------------------------------------------------

int App::phonesCard() const {
  const std::string card = settings.text("phonesOut", "auto");
  if (card.empty()) return -1;
  if (card != "auto") return indexOf(outputs, card, static_cast<int>(settings.number("phonesOutIndex", 0)));
  const int master = chosenOutput();
  for (size_t i = 0; i < outputs.size(); i++) {
    const bool isMaster = master >= 0 ? static_cast<int>(i) == master : outputs[i].isDefault;
    if (!isMaster && isController(outputs[i].name)) return static_cast<int>(i);
  }
  return -1;
}

int App::chosenPhones() const {
  const std::string card = settings.text("phonesOut", "auto");
  return card == "auto" ? kPhonesAuto : phonesCard();
}

void App::choosePhones(int index) {
  const bool one = index >= 0 && index < static_cast<int>(outputs.size());
  settings.setText("phonesOut", one ? outputs[static_cast<size_t>(index)].name : index == kPhonesAuto ? "auto" : "");
  settings.setNumber("phonesOutIndex", one ? outputs[static_cast<size_t>(index)].nameIndex : 0);
  openPhones(true);
}

void App::openPhones(bool announce) {
  const int i = phonesCard();
  const Output none, &card = i < 0 ? none : outputs[static_cast<size_t>(i)];
  const std::string wanted = i < 0 ? std::string() : card.name + "#" + std::to_string(card.nameIndex);
  // Opened again, the headphones would be cut for a moment.
  if (!announce && wanted == phonesOpen_) return;
  phonesOpen_ = wanted;
  Cmd c("device.phones");
  if (i < 0) c.raw("name", "null");
  else c.str("name", card.name).num("nameIndex", card.nameIndex);
  mix.client.request(c, [this, name = card.name, announce](const Json& r) {
    const bool ok = r["ok"].asBool();
    if (!ok) phonesOpen_ = "?";  // tried again at the next change
    if (!ok && !name.empty()) flash(std::string(tr("phones_card_error")), 8);
    else if (announce) flash(name.empty() ? std::string(tr("phones_master_34")) : tr("phones_on_card", {{"name", name}}));
  }, 20);
}

void App::deviceEvent(const Json& e) {
  logLine("[audio] " + (e["target"].isString() ? e["target"].asString() + ": " : std::string()) + e["reason"].asString() + ", " + om::json::stringify(e["status"]).substr(0, 500));
  if (e["target"].asString() == "phones") return;  // the engine takes care of them
  const std::string reason = e["reason"].asString();
  if (const Json& name = e["status"]["name"]; name.isString()) outputName_ = name.asString();
  if (reason == "lost") flash(std::string(tr("device_lost")), 8);
  else if (reason == "restored") flash(std::string(tr("device_restored")));
  if (reason != "periodStep" && reason != "stalled") cardsChanged();
}

std::string App::audioLine() const {
  const auto& s = mix.state().device;
  static const char* const kModes[] = {"", "", "app_mode_shared", "app_mode_lowlatency", "app_mode_exclusive"};
  if (s.mode < 2 || s.mode > 4 || s.sample_rate <= 0) return std::string(tr("app_no_card"));
  return outputName_ + " — " +
         tr("engine_period", {{"mode", tr(kModes[s.mode])},
                              {"period", static_cast<int>(s.period_frames)},
                              {"ms", fixed(1000.0 * s.period_frames / s.sample_rate, 1)},
                              {"latency", fixed(1000.0 * s.output_latency, 0)}});
}

// The state is read at every picture: what goes wrong is written once in a while,
// a summary every quarter of an hour, and everything every second in a trace.
void App::watchHealth() {
  const om_state& s = mix.state();
  Health& h = health_;
  if (h.nextSummary == 0) {
    h.nextSummary = now_ + 900;
    h.xruns = s.device.xruns;
    h.stalls = s.health.stalls;
    h.lost = s.health.events_lost;
  }
  h.load = std::max(h.load, s.device.max_load);
  const auto figures = [&] {
    return format("load %.0f %% (most %.0f %%), jitter %.2f ms, period %d, latency %.0f ms, %llu dropouts, memory %llu MB, tracks %llu MB", s.device.load * 100.0,
                  h.load * 100.0, static_cast<double>(s.device.present_jitter_ms), s.device.period_frames, s.device.output_latency * 1000,
                  static_cast<unsigned long long>(s.device.xruns), static_cast<unsigned long long>(sys::usedMemory() >> 20),
                  static_cast<unsigned long long>(s.pcm_bytes >> 20));
  };
  if (now_ >= h.nextTrace) {
    h.nextTrace = now_ + 1;
    trace(Trace::Audio, figures);
  }
  if (s.device.xruns < h.xruns) h.xruns = s.device.xruns;  // another card was opened
  if ((s.device.xruns > h.xruns || s.health.stalls != h.stalls || s.health.events_lost != h.lost) && now_ >= h.nextWarning) {
    logLine(format("[health] %llu new dropouts, %u stalls, %u events lost; ", static_cast<unsigned long long>(s.device.xruns - h.xruns), s.health.stalls,
                   s.health.events_lost) + figures());
    h.xruns = s.device.xruns;
    h.stalls = s.health.stalls;
    h.lost = s.health.events_lost;
    h.nextWarning = now_ + 5;
  }
  if (now_ >= h.nextSummary) {
    logLine("[health] " + figures());
    h.nextSummary = now_ + 900;
    h.load = 0;
  }
}

// By `--trace` for this time, or by the settings.
void App::setDiagnostic(bool on) {
  diagnostic = on;
  setTraces(options.traces ? options.traces : on ? kAllTraces : 0, sys::join(options.dataDir, "openmix-trace.log"));
}

// ---- recording -----------------------------------------------------------------------------

void App::toggleRecording() {
  if (recordBusy_) return;
  recordBusy_ = true;
  if (recording) {
    mix.client.request(Cmd("rec.stop"), [this](const Json& r) {
      recordBusy_ = recording = false;
      logLine(r["ok"].asBool() ? format("[record] stopped after %.0f s", recordSeconds) : "[record] not kept: " + r["error"].asString());
      if (const std::string path = r["path"].asString(); r["ok"].asBool() && !path.empty()) keepRecording(path);
      else flash(tr("recording_error", {{"error", r["error"].asString()}}), 8);
    }, 30);
    return;
  }
  const sys::Date t = sys::localDate(sys::unixTime());
  Cmd c("rec.start");
  c.str("name", format("OpenMix %04d-%02d-%02d %02dh%02d", t.year, t.month, t.day, t.hour, t.minute)).str("format", "wav24");
  mix.client.request(c, [this](const Json& r) {
    recordBusy_ = false;
    recording = r["ok"].asBool();
    recordSeconds = 0;
    logLine(recording ? std::string("[record] started") : "[record] refused: " + r["error"].asString());
    if (recording) flash(std::string(tr("rec_mix_recording_status")));
    else flash(tr("recording_error", {{"error", r["error"].asString()}}), 8);
  });
}

// The file is whole on the disk; it only has to be given a place.
void App::keepRecording(const std::string& path) {
  workers.run(
      [path, title = std::string(tr("save_mix"))]() -> std::string {
        const std::string to = sys::saveFile(title, {"WAV", "*.wav"}, sys::fileName(path));
        if (to.empty() || sys::samePath(to, path)) return to;
        if (sys::exists(to) && !sys::recycle(to)) return {};
        return sys::moveFile(path, to) ? to : std::string();
      },
      [this, path](const std::string& to) { offerRecording(to.empty() ? "recording_kept" : "recording_saved_wav", to.empty() ? path : to); });
}

void App::offerRecording(const char* sentence, const std::string& path, size_t n) {
  offer(tr(sentence, {{"path", path}, {"n", n}}), std::string(tr("show_in_folder")), [this, path] { workers.run([path] { sys::revealFile(path); }); });
}

void App::recordingEvent(const Json& e) {
  recording = e["active"].asBool(recording);
  recordSeconds = e["seconds"].asNumber(recordSeconds);
  const std::string error = e["error"].asString(), path = e["path"].asString();
  if (error.empty()) return;
  recording = false;
  logLine("[record] interrupted: " + error);
  if (path.empty()) flash(tr("recording_error", {{"error", error}}), 10);
  else offerRecording("recording_kept", path);
}

// Those of a session that ended badly, or that were not given a place; else those of the Electron version.
void App::findRecordings() {
  mix.client.request(Cmd("rec.list"), [this](const Json& r) {
    const Json& files = r["files"];
    if (files.size() > 0) return offerRecording("recordings_unsaved", files.at(files.size() - 1)["path"].asString(), files.size());
    if (options.electronCache.empty()) return;
    workers.run([dir = sys::join(sys::folderOf(options.electronCache), "recordings")] { return om::Recorder::listRecordings(dir, false); },
                [this](const std::vector<om::RecFileInfo>& old) {
                  if (!old.empty()) offerRecording("recordings_unsaved", old.back().path, old.size());
                });
  });
}

}  // namespace omapp
