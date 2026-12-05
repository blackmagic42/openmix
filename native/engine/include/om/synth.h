// BUILT-IN SYNTHESIZER of the Studio (owner: mixer). SPEC.md §10.11.
//
// A polyphonic subtractive synth the sequencer plays (sequencer.h): one PATCH
// per sequencer channel, kSynthVoices voices shared by all the channels (the
// oldest released voice, else the oldest one, is taken when none is free).
// A voice = two oscillators (saw / square with polyBLEP, triangle, sine), the
// second one detuned and shifted by octaves, a sine one octave below, a
// resonant low-pass filter (trapezoidal state-variable filter) whose cutoff
// follows its own envelope and the note's pitch, and an amplitude envelope
// (linear attack, exponential decay and release). Notes are started with a
// delay in frames (sample-exact inside a block) and a gate length; the
// release starts when the gate ends.
//
// Audio thread only. No allocation, no lock. Voices are ADDED into the
// mixer's post bus, like the sampler's (after the master volume, before the
// master filter, the master insert and the limiter).
#pragma once

#include <cstdint>
#include <memory>

#include "om/common.h"

namespace om {

constexpr int kSynthChannels = 64;  // one patch per sequencer channel (kSeqChannels; a power of two)
constexpr int kSynthVoices = 32;

enum class SynthWave : uint8_t { Saw = 0, Square = 1, Triangle = 2, Sine = 3 };

// A patch: plain values, sent whole by seq.synth (the control thread clamps
// them, protocol.cpp).
struct SynthPatch {
  uint8_t wave1 = 0;        // SynthWave of oscillator 1
  uint8_t wave2 = 0;        // SynthWave of oscillator 2
  int8_t octave2 = 0;       // oscillator 2: octaves from oscillator 1 (-2 .. 2)
  uint8_t mono = 0;         // one note at a time on this channel (a new note ends the previous one)
  float mix2 = 0.0f;        // level of oscillator 2 (0 .. 1)
  float detune = 0.0f;      // oscillator 2 detune, cents (-100 .. 100)
  float sub = 0.0f;         // level of the sine one octave below (0 .. 1)
  float cutoff = 18000.0f;  // low-pass cutoff, Hz (20 .. 20000)
  float resonance = 0.0f;   // 0 .. 1
  float envAmount = 0.0f;   // filter envelope depth, octaves (-6 .. 6)
  float keyTrack = 0.0f;    // share of the note's pitch the cutoff follows (0 .. 1, around middle C)
  float attack = 0.003f;    // amplitude envelope: seconds, seconds, level 0 .. 1, seconds
  float decay = 0.25f;
  float sustain = 0.7f;
  float release = 0.15f;
  float fAttack = 0.003f;   // filter envelope: seconds, seconds, level 0 .. 1 (released with the amplitude)
  float fDecay = 0.25f;
  float fSustain = 0.0f;
  float gain = 0.5f;        // 0 .. 2
};

class Synth {
 public:
  Synth();
  ~Synth();
  Synth(const Synth&) = delete;
  Synth& operator=(const Synth&) = delete;

  void prepare(double sampleRate);  // control thread (device rate)
  // Every voice off at once and the default patch on every channel (hello {reset}).
  void reset() noexcept;
  void setPatch(int channel, const SynthPatch& p) noexcept;
  // Starts a note of `channel`'s patch: MIDI pitch (60 = middle C), velocity
  // 0 .. 1, the channel's gain and pan (-1 .. 1), `delayFrames` into the block
  // being rendered, released after `gateFrames` frames of sound (< 0: held
  // until allNotesOff).
  void noteOn(int channel, int pitch, float velocity, float gain, float pan, int delayFrames, int64_t gateFrames) noexcept;
  // Releases the notes of a channel (-1: every channel).
  void allNotesOff(int channel) noexcept;
  // ADDS the voices into l / r (n <= kMaxBlockFrames).
  void render(float* l, float* r, int n) noexcept;
  int activeVoices() const noexcept;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace om
