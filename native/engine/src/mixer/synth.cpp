// The Studio's built-in synthesizer (owner: mixer): see om/synth.h and
// SPEC.md §10.11. Voices are rendered one after the other into the block;
// the filter coefficient and the envelope rates are refreshed every
// kControlFrames frames, everything else runs per sample.
#include "om/synth.h"

#include <cmath>
#include <cstring>

namespace om {

namespace {

constexpr int kControlFrames = 16;        // control rate of the filter cutoff
constexpr double kStealFadeSec = 0.004;   // a stolen voice fades out this fast before the new note starts
constexpr float kSilence = 1e-4f;         // a released voice below this level is over (-80 dB)

enum class Stage : uint8_t { Off = 0, Attack, Decay, Release };

struct Voice {
  Stage stage = Stage::Off;
  uint8_t channel = 0;
  int pitch = 60;
  int delay = 0;          // frames before the note starts
  int64_t gate = -1;      // frames of sound left before the release (< 0: held)
  uint64_t order = 0;     // start order (the smallest is the oldest)
  double ph1 = 0, ph2 = 0, phSub = 0;     // oscillator phases, 0 .. 1
  double inc1 = 0, inc2 = 0, incSub = 0;  // per frame
  float amp = 0;          // amplitude envelope
  float fenv = 0;         // filter envelope
  Stage fstage = Stage::Off;
  float s1 = 0, s2 = 0;   // filter state
  float g = 0, k = 2;     // filter coefficients (refreshed at the control rate)
  float vel = 1, gainL = 0, gainR = 0;
  float fade = 1;         // steal fade (1 = none)
  float fadeStep = 0;
  // the note waiting behind a stolen voice
  bool pending = false;
  int pPitch = 60;
  float pVel = 1, pGainL = 0, pGainR = 0;
  int64_t pGate = -1;
  uint8_t pChannel = 0;
};

inline float polyBlep(double t, double dt) noexcept {
  if (t < dt) {
    const double x = t / dt;
    return static_cast<float>(x + x - x * x - 1.0);
  }
  if (t > 1.0 - dt) {
    const double x = (t - 1.0) / dt;
    return static_cast<float>(x * x + x + x + 1.0);
  }
  return 0.0f;
}

inline float osc(uint8_t wave, double ph, double inc) noexcept {
  switch (static_cast<SynthWave>(wave)) {
    case SynthWave::Saw: return static_cast<float>(2.0 * ph - 1.0) - polyBlep(ph, inc);
    case SynthWave::Square: {
      double h = ph + 0.5;
      if (h >= 1.0) h -= 1.0;
      return (ph < 0.5 ? 1.0f : -1.0f) + polyBlep(ph, inc) - polyBlep(h, inc);
    }
    case SynthWave::Triangle: return static_cast<float>(4.0 * std::fabs(ph - 0.5) - 1.0);
    default: return static_cast<float>(std::sin(2.0 * kPi * ph));
  }
}

inline double noteHz(double pitch) noexcept { return 440.0 * std::pow(2.0, (pitch - 69.0) / 12.0); }

}  // namespace

struct Synth::Impl {
  SynthPatch patches[kSynthChannels];
  Voice voices[kSynthVoices];
  double rate = 48000.0;
  uint64_t counter = 0;

  // one-pole rate of an exponential segment that covers 60 dB in `sec`
  float coef(float sec) const noexcept {
    const double s = sec > 0.0005f ? sec : 0.0005;
    return static_cast<float>(std::exp(-6.9 / (s * rate)));
  }

  void start(Voice& v, uint8_t channel, int pitch, float vel, float gainL, float gainR, int64_t gate) noexcept {
    const SynthPatch& p = patches[channel];
    v.channel = channel;
    v.pitch = pitch;
    v.gate = gate;
    v.order = ++counter;
    const double hz = noteHz(pitch);
    v.inc1 = hz / rate;
    v.inc2 = noteHz(pitch + 12.0 * p.octave2 + p.detune / 100.0) / rate;
    v.incSub = 0.5 * hz / rate;
    if (v.inc1 > 0.45) v.inc1 = 0.45;
    if (v.inc2 > 0.45) v.inc2 = 0.45;
    v.ph1 = 0.0;
    v.ph2 = 0.25;  // (not in phase with oscillator 1: a fuller start)
    v.phSub = 0.0;
    v.amp = 0.0f;
    v.fenv = 0.0f;
    v.s1 = v.s2 = 0.0f;
    v.stage = Stage::Attack;
    v.fstage = Stage::Attack;
    v.vel = vel;
    v.gainL = gainL;
    v.gainR = gainR;
    v.fade = 1.0f;
    v.fadeStep = 0.0f;
    v.pending = false;
    updateFilter(v);
  }

  void updateFilter(Voice& v) noexcept {
    const SynthPatch& p = patches[v.channel];
    const double oct = static_cast<double>(p.envAmount) * v.fenv + static_cast<double>(p.keyTrack) * (v.pitch - 60) / 12.0;
    double hz = static_cast<double>(p.cutoff) * std::pow(2.0, oct);
    const double top = 0.45 * rate;
    if (hz > top) hz = top;
    if (hz < 20.0) hz = 20.0;
    v.g = static_cast<float>(std::tan(kPi * hz / rate));
    v.k = 2.0f - 1.96f * (p.resonance >= 0.0f ? (p.resonance <= 1.0f ? p.resonance : 1.0f) : 0.0f);
  }

  // Renders up to n frames of one voice (after its delay) into l / r.
  void renderVoice(Voice& v, float* l, float* r, int n) noexcept {
    int i = 0;
    if (v.delay > 0) {
      const int skip = v.delay < n ? v.delay : n;
      v.delay -= skip;
      i = skip;
      if (i >= n) return;
    }
    while (i < n) {
      const SynthPatch& p = patches[v.channel];
      int chunk = n - i < kControlFrames ? n - i : kControlFrames;
      updateFilter(v);
      const float aStep = static_cast<float>(1.0 / ((p.attack > 0.0005f ? p.attack : 0.0005) * rate));
      const float dCoef = coef(p.decay);
      const float rCoef = coef(p.release);
      const float faStep = static_cast<float>(1.0 / ((p.fAttack > 0.0005f ? p.fAttack : 0.0005) * rate));
      const float fdCoef = coef(p.fDecay);
      const float mix2 = p.mix2, sub = p.sub;
      const float level = p.gain * v.vel;
      const float g = v.g, k = v.k;
      const float a1 = 1.0f / (1.0f + g * (g + k));
      for (int c = 0; c < chunk; c++, i++) {
        // gate: the release starts when the note's length is over
        if (v.gate >= 0 && v.stage != Stage::Release) {
          if (v.gate == 0) {
            v.stage = Stage::Release;
            v.fstage = Stage::Release;
          } else {
            v.gate--;
          }
        }
        float x = osc(p.wave1, v.ph1, v.inc1);
        if (mix2 > 0.0f) x += mix2 * osc(p.wave2, v.ph2, v.inc2);
        if (sub > 0.0f) x += sub * static_cast<float>(std::sin(2.0 * kPi * v.phSub));
        v.ph1 += v.inc1;
        if (v.ph1 >= 1.0) v.ph1 -= 1.0;
        v.ph2 += v.inc2;
        if (v.ph2 >= 1.0) v.ph2 -= 1.0;
        v.phSub += v.incSub;
        if (v.phSub >= 1.0) v.phSub -= 1.0;
        // low-pass (trapezoidal state-variable filter)
        const float v1 = a1 * (v.s1 + g * (x - v.s2));
        const float v2 = v.s2 + g * v1;
        v.s1 = 2.0f * v1 - v.s1;
        v.s2 = 2.0f * v2 - v.s2;
        // amplitude envelope
        switch (v.stage) {
          case Stage::Attack:
            v.amp += aStep;
            if (v.amp >= 1.0f) {
              v.amp = 1.0f;
              v.stage = Stage::Decay;
            }
            break;
          case Stage::Decay: v.amp = p.sustain + (v.amp - p.sustain) * dCoef; break;
          case Stage::Release: v.amp *= rCoef; break;
          default: break;
        }
        // filter envelope (it falls with the amplitude's release)
        switch (v.fstage) {
          case Stage::Attack:
            v.fenv += faStep;
            if (v.fenv >= 1.0f) {
              v.fenv = 1.0f;
              v.fstage = Stage::Decay;
            }
            break;
          case Stage::Decay: v.fenv = p.fSustain + (v.fenv - p.fSustain) * fdCoef; break;
          case Stage::Release: v.fenv *= rCoef; break;
          default: break;
        }
        float out = v2 * v.amp * level;
        if (v.fadeStep > 0.0f) {  // being stolen: a short fade, then the waiting note starts
          v.fade -= v.fadeStep;
          if (v.fade <= 0.0f) {
            if (v.pending) {
              const int64_t gate = v.pGate;
              start(v, v.pChannel, v.pPitch, v.pVel, v.pGainL, v.pGainR, gate);
              i++;
              goto next_chunk;  // the patch may be another channel's
            }
            v.stage = Stage::Off;
            return;
          }
          out *= v.fade;
        }
        l[i] += out * v.gainL;
        r[i] += out * v.gainR;
        // over: released down to silence, or decayed to a sustain level of zero
        if (v.amp < kSilence && (v.stage == Stage::Release || (v.stage == Stage::Decay && p.sustain <= 0.0f))) {
          v.stage = Stage::Off;
          return;
        }
      }
    next_chunk:;
    }
  }
};

Synth::Synth() : impl_(std::make_unique<Impl>()) {}
Synth::~Synth() = default;

void Synth::prepare(double sampleRate) {
  Impl& m = *impl_;
  const double r = sampleRate > 0 ? sampleRate : 48000.0;
  if (r != m.rate) {
    // the voices' increments belong to the old rate: they end here (a device change)
    for (Voice& v : m.voices) v = Voice();
    m.rate = r;
  }
}

void Synth::reset() noexcept {
  Impl& m = *impl_;
  for (Voice& v : m.voices) v = Voice();
  for (SynthPatch& p : m.patches) p = SynthPatch();
}

void Synth::setPatch(int channel, const SynthPatch& p) noexcept {
  if (channel < 0 || channel >= kSynthChannels) return;
  impl_->patches[channel] = p;
}

void Synth::noteOn(int channel, int pitch, float velocity, float gain, float pan, int delayFrames, int64_t gateFrames) noexcept {
  if (channel < 0 || channel >= kSynthChannels) return;
  Impl& m = *impl_;
  if (pitch < 0) pitch = 0;
  if (pitch > 127) pitch = 127;
  const float vel = velocity >= 0.0f ? (velocity <= 1.0f ? velocity : 1.0f) : 0.0f;  // (NaN -> 0)
  const float g = gain >= 0.0f ? (gain <= 4.0f ? gain : 4.0f) : 0.0f;
  const float p = pan >= -1.0f ? (pan <= 1.0f ? pan : 1.0f) : 0.0f;
  // constant-power pan, 1 / 1 at the centre
  const double a = (static_cast<double>(p) + 1.0) * kPi / 4.0;
  const float gl = g * static_cast<float>(std::cos(a) * 1.4142135623730951);
  const float gr = g * static_cast<float>(std::sin(a) * 1.4142135623730951);
  const uint8_t ch = static_cast<uint8_t>(channel);
  const int delay = delayFrames > 0 ? delayFrames : 0;
  const float fadeStep = static_cast<float>(1.0 / (kStealFadeSec * m.rate));
  // a mono patch: the channel's sounding notes make way
  if (m.patches[channel].mono) {
    for (Voice& v : m.voices) {
      if (v.stage == Stage::Off || v.channel != ch) continue;
      v.pending = false;
      if (v.fadeStep <= 0.0f) v.fadeStep = fadeStep;
    }
  }
  Voice* free = nullptr;
  Voice* oldestReleased = nullptr;
  Voice* oldest = nullptr;
  for (Voice& v : m.voices) {
    if (v.stage == Stage::Off) {
      if (!free) free = &v;
      continue;
    }
    if (v.pending) continue;  // already promised to another note
    if (v.stage == Stage::Release && (!oldestReleased || v.order < oldestReleased->order)) oldestReleased = &v;
    if (!oldest || v.order < oldest->order) oldest = &v;
  }
  if (free) {
    m.start(*free, ch, pitch, vel, gl, gr, gateFrames);
    free->delay = delay;
    return;
  }
  Voice* take = oldestReleased ? oldestReleased : oldest;
  if (!take) return;  // every voice is already promised: the note is dropped
  // the taken voice fades out quickly, then starts this note (a few ms late, never a click)
  take->pending = true;
  take->pChannel = ch;
  take->pPitch = pitch;
  take->pVel = vel;
  take->pGainL = gl;
  take->pGainR = gr;
  take->pGate = gateFrames;
  if (take->fadeStep <= 0.0f) take->fadeStep = fadeStep;
}

void Synth::allNotesOff(int channel) noexcept {
  for (Voice& v : impl_->voices) {
    if (v.stage == Stage::Off) continue;
    if (channel >= 0 && v.channel != channel) continue;
    v.pending = false;
    v.delay = 0;
    v.stage = Stage::Release;
    v.fstage = Stage::Release;
    if (v.amp <= 0.0f) v.stage = Stage::Off;  // (it had not started yet)
  }
}

void Synth::render(float* l, float* r, int n) noexcept {
  Impl& m = *impl_;
  for (Voice& v : m.voices) {
    if (v.stage == Stage::Off) continue;
    m.renderVoice(v, l, r, n);
  }
}

int Synth::activeVoices() const noexcept {
  int n = 0;
  for (const Voice& v : impl_->voices) n += v.stage != Stage::Off;
  return n;
}

}  // namespace om
