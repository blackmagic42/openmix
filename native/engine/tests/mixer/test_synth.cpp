// Tests of the Studio's built-in synthesizer (om/synth.h, SPEC.md §10.11):
// silence at rest, pitch, the note's delay and gate, the envelopes' end,
// polyphony and voice stealing, mono patches, pan, the filter. Pure DSP.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "../om_test.h"
#include "om/synth.h"

using namespace om;

namespace {

constexpr double kRate = 48000.0;

struct Out {
  std::vector<float> l, r;
};

// Renders `frames` frames in blocks of 256.
Out render(Synth& s, int frames) {
  Out o;
  o.l.assign(static_cast<size_t>(frames), 0.0f);
  o.r.assign(static_cast<size_t>(frames), 0.0f);
  for (int at = 0; at < frames; at += 256) s.render(o.l.data() + at, o.r.data() + at, std::min(256, frames - at));
  return o;
}

double peakOf(const std::vector<float>& v, size_t from, size_t to) {
  double p = 0;
  for (size_t i = from; i < to && i < v.size(); i++) p = std::max(p, static_cast<double>(std::fabs(v[i])));
  return p;
}

bool finite(const std::vector<float>& v) {
  for (float x : v)
    if (!std::isfinite(x)) return false;
  return true;
}

int risingZeroCrossings(const std::vector<float>& v, size_t from, size_t to) {
  int n = 0;
  for (size_t i = from + 1; i < to; i++) n += v[i - 1] < 0.0f && v[i] >= 0.0f;
  return n;
}

SynthPatch sinePatch() {
  SynthPatch p;
  p.wave1 = static_cast<uint8_t>(SynthWave::Sine);
  p.sustain = 1.0f;
  p.release = 0.02f;
  return p;
}

}  // namespace

OM_TEST(synth_is_silent_at_rest_and_plays_the_right_pitch) {
  Synth s;
  s.prepare(kRate);
  Out o = render(s, 4800);
  OM_CHECK(peakOf(o.l, 0, 4800) == 0.0 && peakOf(o.r, 0, 4800) == 0.0 && s.activeVoices() == 0);
  s.setPatch(0, sinePatch());
  s.noteOn(0, 69, 1.0f, 1.0f, 0.0f, 0, -1);  // A 440, held
  o = render(s, 48000);
  OM_CHECK(finite(o.l) && s.activeVoices() == 1);
  OM_CHECK(std::abs(risingZeroCrossings(o.l, 0, 48000) - 440) <= 1);
  const double pk = peakOf(o.l, 4800, 48000);
  OM_CHECK(pk > 0.45 && pk < 0.55);  // gain 0.5, velocity 1, centre
  OM_CHECK(std::fabs(peakOf(o.r, 4800, 48000) - pk) < 1e-6);
  // one octave up: twice the crossings
  s.allNotesOff(-1);
  render(s, 9600);
  OM_CHECK(s.activeVoices() == 0);
  s.noteOn(0, 81, 1.0f, 1.0f, 0.0f, 0, -1);
  o = render(s, 48000);
  OM_CHECK(std::abs(risingZeroCrossings(o.l, 0, 48000) - 880) <= 1);
  s.reset();
  OM_CHECK(s.activeVoices() == 0);
}

OM_TEST(synth_note_delay_gate_and_release) {
  Synth s;
  s.prepare(kRate);
  s.setPatch(3, sinePatch());
  s.noteOn(3, 60, 0.8f, 1.0f, 0.0f, 1000, 4800);  // starts 1000 frames in, 4800 frames long
  const Out o = render(s, 24000);
  OM_CHECK(peakOf(o.l, 0, 1000) == 0.0);            // nothing before its start
  OM_CHECK(o.l[1001] != 0.0f || o.l[1002] != 0.0f);  // then the attack
  OM_CHECK(peakOf(o.l, 2000, 5800) > 0.3);           // sounding for its length
  OM_CHECK(peakOf(o.l, 5800 + 2400, 24000) == 0.0);  // released (20 ms to -60 dB) and over
  OM_CHECK(s.activeVoices() == 0);
  // a patch that decays to a sustain of zero ends by itself, even held
  SynthPatch pluck = sinePatch();
  pluck.sustain = 0.0f;
  pluck.decay = 0.05f;
  s.setPatch(4, pluck);
  s.noteOn(4, 60, 1.0f, 1.0f, 0.0f, 0, -1);
  render(s, 24000);
  OM_CHECK(s.activeVoices() == 0);
}

OM_TEST(synth_polyphony_stealing_mono_and_pan) {
  Synth s;
  s.prepare(kRate);
  SynthPatch saw;
  saw.sustain = 1.0f;
  saw.mix2 = 0.5f;
  saw.detune = 12.0f;
  saw.sub = 0.3f;
  saw.cutoff = 1200.0f;
  saw.resonance = 0.6f;
  saw.envAmount = 3.0f;
  s.setPatch(0, saw);
  // more notes than voices: never more than kSynthVoices sound, the output stays finite
  for (int i = 0; i < kSynthVoices + 8; i++) s.noteOn(0, 36 + i, 0.7f, 0.3f, 0.0f, 0, -1);
  Out o = render(s, 9600);
  OM_CHECK(s.activeVoices() == kSynthVoices && finite(o.l) && peakOf(o.l, 0, 9600) > 0.05);
  s.allNotesOff(0);
  render(s, 48000);
  OM_CHECK(s.activeVoices() == 0);
  // a mono patch: the new note ends the previous one within a few ms
  SynthPatch mono = sinePatch();
  mono.mono = 1;
  s.setPatch(1, mono);
  s.noteOn(1, 48, 1.0f, 1.0f, 0.0f, 0, -1);
  render(s, 4800);
  s.noteOn(1, 55, 1.0f, 1.0f, 0.0f, 0, -1);
  render(s, 480);  // 10 ms
  OM_CHECK(s.activeVoices() == 1);
  s.allNotesOff(-1);
  render(s, 9600);
  // pan: hard right leaves the left channel silent
  s.setPatch(2, sinePatch());
  s.noteOn(2, 69, 1.0f, 1.0f, 1.0f, 0, -1);
  o = render(s, 9600);
  OM_CHECK(peakOf(o.l, 0, 9600) < 1e-6 && peakOf(o.r, 2400, 9600) > 0.6);
  s.reset();
}

OM_TEST(synth_filter_cuts_the_highs) {
  // the same saw note, filter open then closed at 300 Hz: the closed one is much duller
  double level[2] = {0, 0};
  for (int pass = 0; pass < 2; pass++) {
    Synth s;
    s.prepare(kRate);
    SynthPatch p;
    p.sustain = 1.0f;
    p.cutoff = pass == 0 ? 18000.0f : 300.0f;
    s.setPatch(0, p);
    s.noteOn(0, 57, 1.0f, 1.0f, 0.0f, 0, -1);  // A 220
    const Out o = render(s, 24000);
    OM_CHECK(finite(o.l));
    // "brightness": the size of the second difference (it grows with the square of the frequency)
    double d = 0;
    for (size_t i = 4802; i < 24000; i++) d += std::fabs(o.l[i] - 2.0f * o.l[i - 1] + o.l[i - 2]);
    level[pass] = d;
  }
  OM_CHECK(level[0] > 0 && level[1] > 0 && level[1] < 0.35 * level[0]);
}
