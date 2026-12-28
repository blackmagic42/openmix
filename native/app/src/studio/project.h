// The Studio's PROJECT (owner: app): what the user composes, and what the
// engine is given to play. A project is channels (instruments: a sound played
// at the pitch of the notes, or a patch of the built-in synth) and patterns
// (notes on these channels). The SONG is the arrangement: clips of patterns
// placed on tracks along the timeline. The engine only plays a flat list of
// notes: flattenPattern() and flattenSong() make it, with the swing applied.
//
// Port of src/js/studio/project.js; saved as "studioProject", the same JSON.
// Plain values: a copy of a Project is a step of the undo. What is selected is
// a mark on the notes and on the clips, never saved.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "model/client.h"
#include "om/synth.h"
#include "studio/sample.h"

namespace omapp::studio {

constexpr int kBeat = 96;          // ticks, the engine's kSeqTicksPerBeat
constexpr int kStep = kBeat / 4;   // one 16th note
constexpr int kBar = kBeat * 4;
constexpr size_t kMaxChannels = 64;  // the engine's kSeqChannels
constexpr size_t kMaxPatterns = 64;
constexpr size_t kMaxNotes = 65536;  // the engine's kSeqMaxNotes
constexpr size_t kLongestName = 40;  // characters
constexpr int kMaxBars = 16;       // of a pattern
constexpr int kSongTracks = 8;
constexpr int kSongBars = 512;

struct Note {
  int channel = 0;     // index in Project::channels
  int tick = 0, length = kStep;
  int pitch = 60;      // MIDI, 60 = middle C
  int velocity = 100;  // 1 .. 127
  bool selected = false;
};

struct Channel {
  std::string id, name;
  bool synth = false;
  // A sound: "kit:<id>" (kit.h), "pad:<n>" (of the sampler), "file:<path>"; "" = none.
  std::string sound;
  SampleEdit edit;
  bool choke = true;     // a new note ends the previous one
  bool oneShot = true;   // the whole sound, whatever the length of the note
  // Or the synth.
  std::string preset;
  om::SynthPatch patch;

  int root = 60;         // the note at which the sound plays as it is
  double gain = 1, pan = 0;
  bool mute = false, solo = false;
  uint32_t color = 0x2fb9f5;
};

struct Pattern {
  std::string id, name;
  int bars = 2;
  std::vector<Note> notes;  // of every channel, in any order
  int length() const { return bars * kBar; }
};

struct Clip {
  std::string id;
  int track = 0;
  std::string pattern;  // its id
  int start = 0, length = kBar;
  bool mute = false;
  bool selected = false;
};

struct SongTrack {
  std::string name;
  bool mute = false, solo = false;
};

struct Song {
  std::array<SongTrack, kSongTracks> tracks;
  std::vector<Clip> clips;
  int loopStart = 0, loopEnd = 0;  // loopEnd 0 = the end of the song
  int snap = kBar;
};

struct Project {
  double bpm = 120;    // while no deck leads
  double swing = 0;    // 0 .. 0.6 of a 16th
  int snap = kStep;    // of the piano roll
  int loopOffset = 0;  // beats the loop of the pattern is late by, 0 .. 3
  bool songMode = false;
  std::vector<Channel> channels;  // never empty
  std::vector<Pattern> patterns;  // never empty
  size_t current = 0;             // the pattern on the table
  Song song;

  Pattern& pattern() { return patterns[current]; }
  const Pattern& pattern() const { return patterns[current]; }
  const Pattern* find(std::string_view id) const;
};

constexpr std::array<uint32_t, 16> kChannelColors{0xff5d5d, 0xffb547, 0xf2e85c, 0x7bd96a, 0x3fd5c8, 0x2fb9f5, 0x7e8bff, 0xc77dff,
                                                  0xff7ac8, 0xff9466, 0xb4e04a, 0x52e0a0, 0x5cc8ff, 0x9aa5ff, 0xe39bff, 0xffa3b8};
constexpr std::array<std::string_view, 10> kPresets{"bass", "sub", "acid", "lead", "pluck", "pad", "keys", "organ", "strings", "bell"};
constexpr std::array<std::string_view, 4> kWaves{"saw", "square", "triangle", "sine"};  // om::SynthWave

om::SynthPatch presetPatch(std::string_view id);
std::string kitName(std::string_view id);     // in the language of the interface
std::string presetName(std::string_view id);
std::string pitchName(int pitch);             // "C4", "F#2"

std::string newId();
Channel sampleChannel(std::string sound, std::string name, uint32_t color);
Channel synthChannel(std::string_view preset, std::string name, uint32_t color);
Clip newClip(int track, const std::string& pattern, int start, int length);

// A first project that makes music at once: the kit, three synths and a two-bar idea.
Project defaultProject();
Json toJson(const om::SynthPatch& p);
Json toJson(const Project& p);
// What is valid of a saved one; nothing when it cannot be used.
std::optional<Project> projectFrom(const Json& j);

// Silent: muted, or another channel is played alone.
bool silent(const Project& p, size_t channel);
uint32_t patternColor(const Project& p, std::string_view id);
// The end of the last clip, whole bars, at least four.
int songLength(const Project& p);
// Its notes follow their channel; those of the removed one go.
void removeChannel(Project& p, size_t index);
// And its clips.
void removePattern(Project& p, size_t index);

// What the engine plays.
struct FlatNote {
  int tick = 0, length = 1, channel = 0, pitch = 60, velocity = 100;
  bool operator==(const FlatNote&) const = default;
};
struct Flat {
  int length = kBar, loopStart = 0, loopEnd = kBar;
  std::vector<FlatNote> notes;  // in time order
  bool operator==(const Flat&) const = default;
};
// The pattern, looped, `loopOffset` applied.
Flat flattenPattern(const Project& p, const Pattern& pattern);
// Every clip repeats its pattern; a note cut by the end of its clip ends there.
Flat flattenSong(const Project& p);

}  // namespace omapp::studio
