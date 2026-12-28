#include "studio/project.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <unordered_set>

#include "model/text.h"
#include "studio/kit.h"

namespace omapp::studio {
namespace {

using om::SynthPatch;

constexpr uint8_t kSaw = 0, kSquare = 1, kTriangle = 2, kSine = 3;  // om::SynthWave
constexpr int kLastTick = kSongBars * kBar;

struct Preset {
  std::string_view id;
  SynthPatch patch;
};
const Preset kPatches[] = {
    {"bass",
     {.wave2 = kSquare, .octave2 = -1, .mono = 1, .mix2 = 0.4f, .cutoff = 420, .resonance = 0.3f, .envAmount = 2.4f, .decay = 0.25f, .sustain = 0.6f,
      .release = 0.08f, .fDecay = 0.18f, .gain = 0.6f}},
    {"sub", {.wave1 = kSine, .mono = 1, .sub = 0.5f, .cutoff = 900, .decay = 0.2f, .sustain = 0.85f, .release = 0.08f, .gain = 0.7f}},
    {"acid",
     {.mono = 1, .cutoff = 300, .resonance = 0.8f, .envAmount = 3.5f, .decay = 0.2f, .sustain = 0.3f, .release = 0.05f, .fDecay = 0.15f, .gain = 0.5f}},
    {"lead",
     {.mix2 = 0.8f, .detune = 14, .cutoff = 3200, .resonance = 0.2f, .envAmount = 1, .keyTrack = 0.5f, .attack = 0.005f, .decay = 0.3f, .sustain = 0.7f,
      .release = 0.15f, .gain = 0.4f}},
    {"pluck",
     {.wave2 = kSquare, .mix2 = 0.5f, .cutoff = 900, .resonance = 0.3f, .envAmount = 3, .keyTrack = 0.5f, .decay = 0.22f, .sustain = 0, .release = 0.12f,
      .fDecay = 0.12f, .gain = 0.5f}},
    {"pad",
     {.mix2 = 1, .detune = 18, .cutoff = 1400, .resonance = 0.1f, .envAmount = 0.6f, .attack = 0.35f, .decay = 0.8f, .sustain = 0.8f, .release = 0.7f,
      .fAttack = 0.5f, .fDecay = 1, .fSustain = 0.6f, .gain = 0.3f}},
    {"keys",
     {.wave1 = kTriangle, .wave2 = kSine, .octave2 = 1, .mix2 = 0.3f, .cutoff = 5000, .keyTrack = 0.6f, .decay = 0.6f, .sustain = 0.25f, .release = 0.25f,
      .gain = 0.5f}},
    {"organ", {.wave1 = kSine, .wave2 = kSine, .octave2 = 1, .mix2 = 0.5f, .sub = 0.4f, .attack = 0.005f, .sustain = 1, .release = 0.06f, .gain = 0.4f}},
    {"strings", {.mix2 = 1, .detune = 10, .cutoff = 2500, .attack = 0.15f, .decay = 0.5f, .sustain = 0.85f, .release = 0.4f, .gain = 0.3f}},
    {"bell",
     {.wave1 = kSine, .wave2 = kSine, .octave2 = 2, .mix2 = 0.45f, .detune = 31, .decay = 1.2f, .sustain = 0, .release = 0.8f, .gain = 0.4f}},
};

// The numbers of a patch and what the engine accepts.
struct Field {
  const char* name;
  float SynthPatch::*value;
  double low, high;
};
constexpr Field kFields[] = {
    {"mix2", &SynthPatch::mix2, 0, 1},           {"detune", &SynthPatch::detune, -100, 100}, {"sub", &SynthPatch::sub, 0, 1},
    {"cutoff", &SynthPatch::cutoff, 20, 20000},  {"resonance", &SynthPatch::resonance, 0, 1}, {"envAmount", &SynthPatch::envAmount, -6, 6},
    {"keyTrack", &SynthPatch::keyTrack, 0, 1},   {"attack", &SynthPatch::attack, 0.0005, 10}, {"decay", &SynthPatch::decay, 0.001, 10},
    {"sustain", &SynthPatch::sustain, 0, 1},     {"release", &SynthPatch::release, 0.001, 10}, {"fAttack", &SynthPatch::fAttack, 0.0005, 10},
    {"fDecay", &SynthPatch::fDecay, 0.001, 10},  {"fSustain", &SynthPatch::fSustain, 0, 1},   {"gain", &SynthPatch::gain, 0, 2},
};

double number(const Json& v, double low, double high, double def) {
  const double n = v.asNumber(def);
  return std::isfinite(n) ? std::clamp(n, low, high) : def;
}
int whole(const Json& v, double low, double high, double def) { return static_cast<int>(std::lround(number(v, low, high, def))); }
bool finite(const Json& v) { return v.isNumber() && std::isfinite(v.asNumber(NAN)); }

// `n` characters of a UTF-8 text at most.
std::string shortened(std::string s, size_t n) {
  size_t i = 0;
  for (size_t left = n; i < s.size() && left; left--) {
    i++;
    while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80) i++;
  }
  if (i < s.size()) s.resize(i);
  return s;
}
std::string nameFrom(const Json& v, const std::string& def) { return v.asString().empty() ? def : shortened(v.asString(), kLongestName); }
std::string idFrom(const Json& v) { return v.asString().empty() ? newId() : v.asString(); }

std::string colorText(uint32_t c) {
  char text[8];
  std::snprintf(text, sizeof text, "#%06x", c & 0xffffffu);
  return text;
}
uint32_t colorFrom(const Json& v, uint32_t def) {
  const std::string& s = v.asString();
  if (s.size() != 7 || s[0] != '#' || s.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos) return def;
  return static_cast<uint32_t>(std::stoul(s.substr(1), nullptr, 16));
}

uint8_t waveFrom(const Json& v, uint8_t def) {
  const auto it = std::find(kWaves.begin(), kWaves.end(), v.asString());
  return it == kWaves.end() ? def : static_cast<uint8_t>(it - kWaves.begin());
}
SynthPatch patchFrom(const Json& j, SynthPatch p) {
  p.wave1 = waveFrom(j["wave1"], p.wave1);
  p.wave2 = waveFrom(j["wave2"], p.wave2);
  p.octave2 = static_cast<int8_t>(whole(j["octave2"], -2, 2, p.octave2));
  p.mono = j["mono"].asBool(p.mono != 0) ? 1 : 0;
  for (const Field& f : kFields) p.*f.value = static_cast<float>(number(j[f.name], f.low, f.high, p.*f.value));
  return p;
}

Song newSong() {
  Song s;
  for (size_t i = 0; i < s.tracks.size(); i++) s.tracks[i].name = "Track " + std::to_string(i + 1);
  return s;
}

Channel channelFrom(const Json& j, size_t i) {
  Channel c;
  c.id = idFrom(j["id"]);
  c.name = nameFrom(j["name"], "Channel " + std::to_string(i + 1));
  c.synth = j["kind"].asString() == "synth";
  c.root = whole(j["root"], 0, 127, 60);
  c.gain = number(j["gain"], 0, 2, 1);
  c.pan = number(j["pan"], -1, 1, 0);
  c.mute = j["mute"].asBool(false);
  c.solo = j["solo"].asBool(false);
  c.color = colorFrom(j["color"], kChannelColors[i % kChannelColors.size()]);
  if (c.synth) {
    c.preset = j["preset"].isString() ? j["preset"].asString() : "lead";
    c.patch = patchFrom(j["patch"], presetPatch(c.preset));
  } else {
    c.sound = j["sound"].asString();
    c.edit = editFrom(j["edit"]);
    c.choke = j["choke"].asBool(true);
    c.oneShot = j["oneShot"].asBool(true);
  }
  return c;
}

Pattern patternFrom(const Json& j, size_t i, size_t channels) {
  Pattern p;
  p.id = idFrom(j["id"]);
  p.name = nameFrom(j["name"], "Pattern " + std::to_string(i + 1));
  p.bars = whole(j["bars"], 1, kMaxBars, 2);
  for (const Json& n : j["notes"].items()) {
    if (!finite(n["t"]) || !finite(n["p"]) || p.notes.size() >= kMaxNotes) continue;
    Note note;
    note.channel = whole(n["c"], 0, kMaxChannels - 1, 0);
    note.tick = whole(n["t"], 0, p.length() - 1, 0);
    note.length = whole(n["d"], 1, kMaxBars * kBar, kStep);
    note.pitch = whole(n["p"], 0, 127, 60);
    note.velocity = whole(n["v"], 1, 127, 100);
    if (note.channel < static_cast<int>(channels)) p.notes.push_back(note);
  }
  return p;
}

Song songFrom(const Json& j, const std::vector<Pattern>& patterns) {
  Song s = newSong();
  if (!j.isObject()) {
    // Saved before the arrangement existed: its first pattern, four times.
    s.clips.push_back(newClip(0, patterns[0].id, 0, 4 * patterns[0].length()));
    return s;
  }
  std::unordered_set<std::string_view> known;
  for (const Pattern& p : patterns) known.insert(p.id);
  for (size_t i = 0; i < s.tracks.size(); i++) {
    const Json& t = j["tracks"].at(i);
    s.tracks[i] = {nameFrom(t["name"], s.tracks[i].name), t["mute"].asBool(false), t["solo"].asBool(false)};
  }
  for (const Json& c : j["clips"].items()) {
    if (!finite(c["start"]) || !known.count(c["pattern"].asString())) continue;
    Clip clip;
    clip.id = idFrom(c["id"]);
    clip.track = whole(c["track"], 0, kSongTracks - 1, 0);
    clip.pattern = c["pattern"].asString();
    clip.start = whole(c["start"], 0, kLastTick - kStep, 0);
    clip.length = whole(c["length"], kStep, kLastTick, kBar);
    clip.mute = c["mute"].asBool(false);
    s.clips.push_back(std::move(clip));
  }
  s.loopStart = whole(j["loopStart"], 0, kLastTick, 0);
  s.loopEnd = whole(j["loopEnd"], 0, kLastTick, 0);
  s.snap = whole(j["snap"], 1, 4 * kBar, kBar);
  return s;
}

// Every second 16th is late.
int swung(const Project& p, int tick) {
  const int late = static_cast<int>(std::lround(p.swing * kStep));
  return late > 0 && tick / kStep % 2 == 1 ? tick + late : tick;
}

void order(std::vector<FlatNote>& notes) {
  std::stable_sort(notes.begin(), notes.end(), [](const FlatNote& a, const FlatNote& b) { return a.tick < b.tick; });
  if (notes.size() > kMaxNotes) notes.resize(kMaxNotes);
}

}  // namespace

const Pattern* Project::find(std::string_view id) const {
  const auto it = std::find_if(patterns.begin(), patterns.end(), [id](const Pattern& p) { return p.id == id; });
  return it == patterns.end() ? nullptr : &*it;
}

SynthPatch presetPatch(std::string_view id) {
  for (const Preset& p : kPatches) {
    if (p.id == id) return p.patch;
  }
  return {};
}

std::string kitName(std::string_view id) { return std::string(tr("seq_kit_" + std::string(id))); }
std::string presetName(std::string_view id) { return std::string(tr("studio_preset_" + std::string(id))); }

std::string pitchName(int pitch) {
  static constexpr const char* kNames[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  const int p = std::clamp(pitch, 0, 127);
  return kNames[p % 12] + std::to_string(p / 12 - 1);
}

std::string newId() {
  static uint32_t made = 0;
  auto ms = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  std::string s;
  for (; ms; ms /= 36) s.insert(s.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[ms % 36]);
  return s + "-" + std::to_string(++made);
}

Channel sampleChannel(std::string sound, std::string name, uint32_t color) {
  Channel c;
  c.id = newId();
  c.name = shortened(std::move(name), kLongestName);
  c.sound = std::move(sound);
  c.color = color;
  return c;
}

Channel synthChannel(std::string_view preset, std::string name, uint32_t color) {
  Channel c;
  c.id = newId();
  c.name = shortened(std::move(name), kLongestName);
  c.synth = true;
  c.preset = preset;
  c.patch = presetPatch(preset);
  c.color = color;
  return c;
}

Clip newClip(int track, const std::string& pattern, int start, int length) {
  Clip c;
  c.id = newId();
  c.track = track;
  c.pattern = pattern;
  c.start = start;
  c.length = length;
  return c;
}

Project defaultProject() {
  Project p;
  for (size_t i = 0; i < kKitSounds.size(); i++) p.channels.push_back(sampleChannel("kit:" + std::string(kKitSounds[i]), kitName(kKitSounds[i]), kChannelColors[i]));
  p.channels.push_back(synthChannel("bass", presetName("bass"), kChannelColors[8]));
  p.channels.push_back(synthChannel("pluck", presetName("pluck"), kChannelColors[5]));
  p.channels.push_back(synthChannel("pad", presetName("pad"), kChannelColors[7]));

  Pattern idea;
  idea.id = newId();
  idea.name = "Pattern 1";
  const auto add = [&idea](int channel, int step, int pitch, int steps, int velocity) {
    idea.notes.push_back({channel, step * kStep, steps * kStep, pitch, velocity});
  };
  for (int bar = 0; bar < 32; bar += 16) {
    for (int s : {0, 4, 8, 12}) add(0, bar + s, 60, 1, 100);     // kick
    for (int s : {4, 12}) add(2, bar + s, 60, 1, 96);            // clap
    for (int s : {2, 6, 10, 14}) add(3, bar + s, 60, 1, 84);     // closed hat
  }
  add(4, 30, 60, 1, 70);                                         // one open hat before the turn
  // A bass in A minor, a pluck that answers it: step, pitch, length.
  constexpr int kBass[][3] = {{0, 33, 3}, {3, 33, 1}, {6, 33, 2}, {10, 36, 2}, {14, 31, 2}, {16, 33, 3}, {19, 33, 1}, {22, 40, 2}, {26, 38, 2}, {30, 36, 2}};
  for (const auto& n : kBass) add(8, n[0], n[1], n[2], 104);
  constexpr int kPluck[][2] = {{2, 69}, {5, 72}, {8, 76}, {11, 72}, {18, 69}, {21, 72}, {24, 79}, {27, 76}};
  for (const auto& n : kPluck) add(9, n[0], n[1], 2, 88);

  p.song = newSong();
  p.song.clips.push_back(newClip(0, idea.id, 0, 8 * kBar));  // the idea, four times
  p.patterns.push_back(std::move(idea));
  return p;
}

Json toJson(const SynthPatch& p) {
  Json j = Json::object();
  j.set("wave1", Json::string(std::string(kWaves[p.wave1 & 3])));
  j.set("wave2", Json::string(std::string(kWaves[p.wave2 & 3])));
  j.set("octave2", Json::number(p.octave2));
  j.set("mono", Json::boolean(p.mono != 0));
  for (const Field& f : kFields) j.set(f.name, Json::number(p.*f.value));
  return j;
}

Json toJson(const Project& p) {
  Json channels = Json::array(), patterns = Json::array(), tracks = Json::array(), clips = Json::array();
  for (const Channel& c : p.channels) {
    Json j = Json::object();
    j.set("id", Json::string(c.id));
    j.set("name", Json::string(c.name));
    j.set("kind", Json::string(c.synth ? "synth" : "sample"));
    if (c.synth) {
      j.set("preset", Json::string(c.preset));
      j.set("patch", toJson(c.patch));
    } else {
      j.set("sound", c.sound.empty() ? Json::null() : Json::string(c.sound));
      j.set("edit", toJson(c.edit));
      j.set("choke", Json::boolean(c.choke));
      j.set("oneShot", Json::boolean(c.oneShot));
    }
    j.set("root", Json::number(c.root));
    j.set("gain", Json::number(c.gain));
    j.set("pan", Json::number(c.pan));
    j.set("mute", Json::boolean(c.mute));
    j.set("solo", Json::boolean(c.solo));
    j.set("color", Json::string(colorText(c.color)));
    channels.push(std::move(j));
  }
  for (const Pattern& pattern : p.patterns) {
    Json notes = Json::array();
    for (const Note& n : pattern.notes) {
      Json j = Json::object();
      j.set("c", Json::number(n.channel));
      j.set("t", Json::number(n.tick));
      j.set("d", Json::number(n.length));
      j.set("p", Json::number(n.pitch));
      j.set("v", Json::number(n.velocity));
      notes.push(std::move(j));
    }
    Json j = Json::object();
    j.set("id", Json::string(pattern.id));
    j.set("name", Json::string(pattern.name));
    j.set("bars", Json::number(pattern.bars));
    j.set("notes", std::move(notes));
    patterns.push(std::move(j));
  }
  for (const SongTrack& t : p.song.tracks) {
    Json j = Json::object();
    j.set("name", Json::string(t.name));
    j.set("mute", Json::boolean(t.mute));
    j.set("solo", Json::boolean(t.solo));
    tracks.push(std::move(j));
  }
  for (const Clip& c : p.song.clips) {
    Json j = Json::object();
    j.set("id", Json::string(c.id));
    j.set("track", Json::number(c.track));
    j.set("pattern", Json::string(c.pattern));
    j.set("start", Json::number(c.start));
    j.set("length", Json::number(c.length));
    j.set("mute", Json::boolean(c.mute));
    clips.push(std::move(j));
  }
  Json song = Json::object();
  song.set("tracks", std::move(tracks));
  song.set("clips", std::move(clips));
  song.set("loopStart", Json::number(p.song.loopStart));
  song.set("loopEnd", Json::number(p.song.loopEnd));
  song.set("snap", Json::number(p.song.snap));

  Json j = Json::object();
  j.set("version", Json::number(1));
  j.set("bpm", Json::number(p.bpm));
  j.set("swing", Json::number(p.swing));
  j.set("snap", Json::number(p.snap));
  j.set("loopOffset", Json::number(p.loopOffset));
  j.set("mode", Json::string(p.songMode ? "song" : "pattern"));
  j.set("channels", std::move(channels));
  j.set("patterns", std::move(patterns));
  j.set("current", Json::number(static_cast<double>(p.current)));
  j.set("song", std::move(song));
  return j;
}

std::optional<Project> projectFrom(const Json& j) {
  if (!j["channels"].isArray() || !j["patterns"].isArray()) return {};
  Project p;
  // (the notes name their channel by its place: an unknown kind keeps its own, silent)
  for (const Json& c : j["channels"].items()) {
    if (p.channels.size() < kMaxChannels && c.isObject()) p.channels.push_back(channelFrom(c, p.channels.size()));
  }
  if (p.channels.empty()) return {};
  for (const Json& c : j["patterns"].items()) {
    if (p.patterns.size() < kMaxPatterns && c.isObject()) p.patterns.push_back(patternFrom(c, p.patterns.size(), p.channels.size()));
  }
  if (p.patterns.empty()) return {};
  p.bpm = number(j["bpm"], 40, 300, 120);
  p.swing = number(j["swing"], 0, 0.6, 0);
  p.snap = whole(j["snap"], 1, kBar, kStep);
  p.loopOffset = whole(j["loopOffset"], 0, 3, 0);
  p.songMode = j["mode"].asString() == "song";
  p.current = static_cast<size_t>(whole(j["current"], 0, static_cast<double>(p.patterns.size() - 1), 0));
  p.song = songFrom(j["song"], p.patterns);
  return p;
}

bool silent(const Project& p, size_t channel) {
  if (channel >= p.channels.size() || p.channels[channel].mute) return true;
  return !p.channels[channel].solo && std::any_of(p.channels.begin(), p.channels.end(), [](const Channel& c) { return c.solo; });
}

uint32_t patternColor(const Project& p, std::string_view id) {
  const Pattern* found = p.find(id);
  const size_t i = found ? static_cast<size_t>(found - p.patterns.data()) : 0;
  return kChannelColors[(i * 5 + 5) % kChannelColors.size()];
}

int songLength(const Project& p) {
  int end = 0;
  for (const Clip& c : p.song.clips) end = std::max(end, c.start + c.length);
  return std::max(4 * kBar, (end + kBar - 1) / kBar * kBar);
}

void removeChannel(Project& p, size_t index) {
  if (index >= p.channels.size() || p.channels.size() <= 1) return;
  p.channels.erase(p.channels.begin() + static_cast<std::ptrdiff_t>(index));
  const int gone = static_cast<int>(index);
  for (Pattern& pattern : p.patterns) {
    std::erase_if(pattern.notes, [gone](const Note& n) { return n.channel == gone; });
    for (Note& n : pattern.notes) {
      if (n.channel > gone) n.channel--;
    }
  }
}

void removePattern(Project& p, size_t index) {
  if (index >= p.patterns.size() || p.patterns.size() <= 1) return;
  const std::string gone = p.patterns[index].id;
  p.patterns.erase(p.patterns.begin() + static_cast<std::ptrdiff_t>(index));
  std::erase_if(p.song.clips, [&gone](const Clip& c) { return c.pattern == gone; });
  p.current = std::min(p.current, p.patterns.size() - 1);
}

Flat flattenPattern(const Project& p, const Pattern& pattern) {
  Flat f;
  f.length = f.loopEnd = pattern.length();
  const int offset = p.loopOffset * kBeat;
  for (const Note& n : pattern.notes) {
    if (n.channel >= static_cast<int>(p.channels.size()) || n.tick >= f.length) continue;
    const int tick = std::min(swung(p, n.tick), f.length - 1);
    f.notes.push_back({(tick + offset) % f.length, std::max(1, n.length), n.channel, n.pitch, n.velocity});
  }
  order(f.notes);
  return f;
}

Flat flattenSong(const Project& p) {
  Flat f;
  f.length = songLength(p);
  const bool alone = std::any_of(p.song.tracks.begin(), p.song.tracks.end(), [](const SongTrack& t) { return t.solo; });
  for (const Clip& clip : p.song.clips) {
    if (clip.track < 0 || clip.track >= kSongTracks) continue;
    const SongTrack& track = p.song.tracks[static_cast<size_t>(clip.track)];
    const Pattern* pattern = p.find(clip.pattern);
    if (!pattern || clip.mute || track.mute || (alone && !track.solo)) continue;
    for (int turn = 0; turn < clip.length; turn += pattern->length()) {
      for (const Note& n : pattern->notes) {
        const int at = turn + swung(p, n.tick);
        if (n.channel >= static_cast<int>(p.channels.size()) || n.tick >= pattern->length() || at >= clip.length || clip.start + at >= f.length) continue;
        f.notes.push_back({clip.start + at, std::clamp(n.length, 1, clip.length - at), n.channel, n.pitch, n.velocity});
      }
    }
  }
  order(f.notes);
  f.loopStart = std::min(p.song.loopStart, f.length - kBeat);
  f.loopEnd = p.song.loopEnd > f.loopStart ? std::min(p.song.loopEnd, f.length) : f.length;
  return f;
}

}  // namespace omapp::studio
