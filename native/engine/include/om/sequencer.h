// The Studio's SEQUENCER (owner: mixer): the event player behind OpenMix's
// built-in DAW, locked to the master deck. SPEC.md §10.10.
//
// The renderer owns the music (patterns, the arrangement, swing, snap) and
// flattens what must play into one SEQUENCE: notes sorted by time, a length
// and a loop region, at kSeqTicksPerBeat ticks per beat. The engine plays it
// on the exact frame and knows nothing else. A note goes to its CHANNEL: a
// sampler sound played at the note's pitch (sampler.h) or a patch of the
// built-in synth (synth.h).
//
// CLOCK. While a deck leads (the master beat clock is valid and playing) the
// position advances at the master's tempo and stays in phase with the
// master's BAR: position = master beat position modulo one bar (4 beats),
// counted from the bar anchor of the master's grid as it is HEARD. A jump of
// the master (seek, hot cue, a loop shorter than a bar, another master)
// moves the position by the same amount modulo a bar. With no leading deck
// the sequencer runs at its own tempo (the last one it followed, or
// seq.config {bpm}) from where it is. At the end of the loop region the
// position wraps to its start, inside the block.
//
// Audio thread only (the core applies the seq.* commands there). No
// allocation, no lock. A Sequence is immutable once attached: built by the
// control thread, swapped here, the previous one handed back to be retired.
#pragma once

#include <cstdint>
#include <vector>

#include "om/common.h"
#include "om/sampler.h"
#include "om/synth.h"

namespace om {

constexpr int kSeqChannels = kSynthChannels;  // 64 instruments
constexpr int kSeqTicksPerBeat = 96;
constexpr int kSeqTicksPerBar = 4 * kSeqTicksPerBeat;
constexpr int kSeqMaxNotes = 65536;           // notes of one sequence
constexpr int32_t kSeqMaxTicks = 4000 * kSeqTicksPerBar;  // 4000 bars
constexpr double kSeqMinBpm = 40.0;
constexpr double kSeqMaxBpm = 300.0;
// Voice ids of the sequencer's sampler notes: above the JS proxy's range
// (sampler.js VOICE_ID_LIMIT), so they never end a pad's voice.
constexpr uint32_t kSeqVoiceBase = 0x80000000u;

struct SeqNote {
  int32_t tick = 0;   // start, ticks from the beginning of the sequence
  int32_t dur = 0;    // length in ticks (>= 1)
  uint8_t chan = 0;   // channel 0 .. kSeqChannels - 1
  uint8_t pitch = 60; // MIDI pitch (60 = middle C)
  uint8_t vel = 100;  // 1 .. 127
  uint8_t pad = 0;
};

// What plays: immutable once attached.
struct Sequence {
  int32_t lengthTicks = kSeqTicksPerBar;
  int32_t loopStart = 0;                  // the region played in a loop: [loopStart, loopEnd)
  int32_t loopEnd = kSeqTicksPerBar;
  std::vector<SeqNote> notes;             // sorted by tick
};

enum class SeqChannelKind : uint8_t { None = 0, Sample = 1, Synth = 2 };

// One instrument of the channel rack.
struct SeqChannel {
  SeqChannelKind kind = SeqChannelKind::None;
  int8_t slot = -1;       // Sample: the sampler slot of its sound
  uint8_t root = 60;      // Sample: the pitch at which the sound plays unchanged
  bool mute = false;
  bool choke = false;     // Sample: a new note ends the channel's previous one (drums, mono samples)
  bool oneShot = true;    // Sample: the whole sound plays whatever the note's length
  float gain = 1.0f;      // 0 .. 4
  float pan = 0.0f;       // -1 .. 1
};

class Sequencer {
 public:
  // Stopped at tick 0, default channels and tempo. The attached sequence
  // stays (the core retires it with attach(nullptr)).
  void reset() noexcept;
  // Swaps the sequence (nullptr = none) and returns the previous one, to
  // retire. The position is kept (wrapped into the new loop region).
  const Sequence* attach(const Sequence* s) noexcept;
  void setChannel(int channel, const SeqChannel& c) noexcept;
  void setTempo(double bpm) noexcept;      // the free-running tempo (ignored while a deck leads)
  // Starts from the current position (aligned to the master's bar when a
  // deck leads) or stops. Notes already sounding ring out.
  void setPlaying(bool on) noexcept;
  void locate(double tick) noexcept;       // moves the position (clamped to the sequence)
  // Plays one note now on a channel, outside the sequence (the piano roll's
  // audition, a keyboard): `gateFrames` frames long.
  void noteNow(int channel, int pitch, float velocity, int64_t gateFrames, const BlockClock& clk, Sampler& sampler,
               Synth& synth) noexcept;

  // Once per rendered (sub-)block, before the sampler and the synth render
  // it: starts the notes whose time falls inside the block. `ref` is the
  // master beat clock at the block's presentTime (already leading by the
  // master insert's latency).
  void process(const BeatClock& ref, const BlockClock& clk, int frames, Sampler& sampler, Synth& synth) noexcept;

  bool playing() const noexcept { return playing_; }
  bool following() const noexcept { return playing_ && following_; }  // locked to a deck (else free)
  double positionTicks() const noexcept { return pos_; }
  double positionBeats() const noexcept { return pos_ / kSeqTicksPerBeat; }
  double tempoBpm() const noexcept { return bpm_; }
  uint64_t notesStarted() const noexcept { return started_; }  // since reset (tests)
  const SeqChannel& channel(int c) const noexcept { return channels_[c & (kSeqChannels - 1)]; }

 private:
  void fire(const SeqNote& n, int offset, double ticksPerFrame, const BlockClock& clk, Sampler& sampler, Synth& synth) noexcept;
  size_t lowerBound(double tick) const noexcept;  // index of the first note at or after `tick`
  void wrapIntoLoop() noexcept;

  const Sequence* seq_ = nullptr;
  SeqChannel channels_[kSeqChannels];
  double bpm_ = 120.0;
  bool playing_ = false;
  bool following_ = false;
  bool primed_ = false;      // the cursor is valid for pos_ (false after start, locate, attach)
  double pos_ = 0.0;         // position in ticks
  double shift_ = 0.0;       // ticks the loop wraps have moved the position away from the master's bar phase
  size_t cursor_ = 0;        // index of the next note to start
  int64_t sinceNote_ = 1 << 30;  // frames since a note was last started
  uint32_t voice_ = 0;       // counter of polyphonic sampler voices
  uint64_t started_ = 0;
};

}  // namespace om
