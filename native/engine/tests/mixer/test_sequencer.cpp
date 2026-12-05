// Tests of the Studio's sequencer (om/sequencer.h, SPEC.md §10.10) and of the
// sampler's notes (Sampler::playAt / playNote): notes on the exact frame of
// their tick on the master beat clock, free running, the loop region, jumps
// and loops of the master, note length, pitch, channels. Pure DSP: no
// device, no file.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "../om_test.h"
#include "om/media.h"
#include "om/sampler.h"
#include "om/sequencer.h"
#include "om/synth.h"

using namespace om;

namespace {

constexpr double kRate = 48000.0;

// A sound of `frames` frames: `v` on frame `at`, `rest` everywhere else.
std::unique_ptr<TrackBuffer> sound(int64_t frames, int64_t at, float v, float rest = 0.0f) {
  auto tb = TrackBuffer::allocate(1, PcmKind::Sample, PcmFormat::F32, 48000, frames, 0.0f);
  for (int64_t c = 0; c < tb->numChunks; c++) {
    const int64_t first = c * TrackBuffer::kChunkFrames;
    std::vector<float> inter(static_cast<size_t>(tb->chunkFramesOf(c)) * 2, rest);
    if (at >= first && at < first + tb->chunkFramesOf(c)) {
      inter[static_cast<size_t>(at - first) * 2] = v;
      inter[static_cast<size_t>(at - first) * 2 + 1] = v;
    }
    tb->writeChunkRaw(first, inter.data(), inter.size() * sizeof(float), 1.0f);
  }
  return tb;
}
std::unique_ptr<TrackBuffer> click(float v) { return sound(480, 0, v); }

SeqNote note(int tick, int dur, int chan, int pitch = 60, int vel = 127) {
  SeqNote n;
  n.tick = tick;
  n.dur = dur;
  n.chan = static_cast<uint8_t>(chan);
  n.pitch = static_cast<uint8_t>(pitch);
  n.vel = static_cast<uint8_t>(vel);
  return n;
}

SeqChannel drum(int slot, float gain = 1.0f) {
  SeqChannel c;
  c.kind = SeqChannelKind::Sample;
  c.slot = static_cast<int8_t>(slot);
  c.choke = true;
  c.gain = gain;
  return c;
}

// Renders the sequencer + sampler + synth block by block. The master beat
// clock is beat(frame), given by the test (NaN = no deck leads).
struct Rig {
  Sampler smp;
  Synth syn;
  Sequencer seq;
  Sequence song;           // what the test attaches (kept alive here)
  std::vector<float> out;  // left channel of everything rendered
  std::vector<float> outR;
  int64_t pos = 0;
  int k = 0;
  Rig() {
    smp.prepare(kRate, kMaxBlockFrames);
    syn.prepare(kRate);
    seq.reset();
  }
  void attach(int lengthTicks, std::vector<SeqNote> notes) {
    song.lengthTicks = lengthTicks;
    song.loopStart = 0;
    song.loopEnd = lengthTicks;
    song.notes = std::move(notes);
    // (a Sequence's notes are sorted by tick: protocol.cpp buildSequence does it for the engine)
    std::stable_sort(song.notes.begin(), song.notes.end(), [](const SeqNote& a, const SeqNote& b) { return a.tick < b.tick; });
    seq.attach(&song);
  }
  int nextBlock() {  // uneven sizes, like a real device with sub-blocks
    static const int sizes[] = {256, 480, 333, 128, 309, 1024, 77, 512};
    return sizes[k++ % 8];
  }
  template <typename BeatAt, typename RateAt>
  void run(int64_t frames, BeatAt beatAt, RateAt beatsPerSecAt) {
    std::vector<float> l(kMaxBlockFrames), r(kMaxBlockFrames);
    int64_t done = 0;
    while (done < frames) {
      int n = nextBlock();
      if (done + n > frames) n = static_cast<int>(frames - done);
      BlockClock c;
      c.frame = pos;
      c.frames = n;
      c.sampleRate = kRate;
      c.sampleTime = static_cast<double>(pos) / kRate;
      c.presentTime = c.sampleTime;
      c.callbackTime = c.sampleTime;
      BeatClock ref;
      const double b = beatAt(pos);
      ref.valid = ref.playing = std::isfinite(b);
      ref.beatPos = std::isfinite(b) ? b : 0.0;
      ref.beatsPerSec = beatsPerSecAt(pos);
      ref.beatDur = ref.beatsPerSec > 0 ? 1.0 / ref.beatsPerSec : 0.5;
      seq.process(ref, c, n, smp, syn);
      std::fill(l.begin(), l.begin() + n, 0.0f);
      std::fill(r.begin(), r.begin() + n, 0.0f);
      smp.render(l.data(), r.data(), n, c);
      syn.render(l.data(), r.data(), n);
      out.insert(out.end(), l.begin(), l.begin() + n);
      outR.insert(outR.end(), r.begin(), r.begin() + n);
      pos += n;
      done += n;
    }
  }
  void runFree(int64_t frames) {
    run(frames, [](int64_t) { return std::nan(""); }, [](int64_t) { return 0.0; });
  }
  std::vector<int64_t> hits() const {  // frames where the output is not zero
    std::vector<int64_t> h;
    for (size_t i = 0; i < out.size(); i++)
      if (out[i] != 0.0f) h.push_back(static_cast<int64_t>(i));
    return h;
  }
  void end() {
    smp.stopAll();
    seq.attach(nullptr);
    for (int s = 0; s < kMaxSamplerSlots; s++) smp.attach(s, nullptr);
  }
};

const double kNoDeck = std::nan("");
constexpr int kBar = kSeqTicksPerBar, kBeat = kSeqTicksPerBeat, kStep = kSeqTicksPerBeat / 4;

}  // namespace

OM_TEST(sampler_play_at_starts_inside_the_block) {
  Sampler smp;
  smp.prepare(kRate, kMaxBlockFrames);
  auto snd = click(0.5f);
  smp.attach(0, snd.get());
  std::vector<float> l(512, 0.0f), r(512, 0.0f);
  BlockClock c;
  c.frames = 512;
  c.sampleRate = kRate;
  smp.playAt(0, 1, 1.0f, 100, c);   // inside this block
  smp.playAt(0, 2, 0.5f, 700, c);   // in the next one (512 + 188)
  smp.render(l.data(), r.data(), 512, c);
  int nonZero = 0;
  for (float v : l) nonZero += v != 0.0f;
  OM_CHECK(nonZero == 1 && l[100] == 0.5f && r[100] == 0.5f);
  std::fill(l.begin(), l.end(), 0.0f);
  std::fill(r.begin(), r.end(), 0.0f);
  c.frame = 512;
  c.sampleTime = 512 / kRate;
  smp.render(l.data(), r.data(), 512, c);
  nonZero = 0;
  for (float v : l) nonZero += v != 0.0f;
  OM_CHECK(nonZero == 1 && l[188] == 0.25f);
  smp.stopAll();
  smp.attach(0, nullptr);
}

OM_TEST(sampler_play_note_pitch_gate_and_pan) {
  Sampler smp;
  smp.prepare(kRate, kMaxBlockFrames);
  BlockClock c;
  c.frames = 2048;
  c.sampleRate = kRate;
  std::vector<float> l(2048, 0.0f), r(2048, 0.0f);
  // pitch: one octave up reads the sound twice as fast (its frame 100 is heard at frame 50)
  auto imp = sound(4800, 100, 0.5f);
  smp.attach(0, imp.get());
  smp.playNote(0, 1, 1.0f, 0, 2.0, -1, 0.0f, c);
  smp.render(l.data(), r.data(), 2048, c);
  int first = -1;
  for (int i = 0; i < 2048 && first < 0; i++)
    if (l[static_cast<size_t>(i)] != 0.0f) first = i;
  OM_CHECK(first == 50 && l[50] == 0.5f);
  smp.stopAll();
  // gate: a held sound is released 1000 frames after its start, with a 10 ms (480 frames) fade
  auto dc = sound(48000, -1, 0.0f, 0.25f);
  smp.attach(1, dc.get());
  std::fill(l.begin(), l.end(), 0.0f);
  std::fill(r.begin(), r.end(), 0.0f);
  smp.playNote(1, 2, 1.0f, 10, 1.0, 1000, 0.0f, c);
  smp.render(l.data(), r.data(), 2048, c);
  OM_CHECK(l[9] == 0.0f && l[10] == 0.25f && l[1009] == 0.25f);
  OM_CHECK(l[1010 + 240] > 0.1f && l[1010 + 240] < 0.14f);  // half way down the fade
  OM_CHECK(l[1010 + 480] == 0.0f && l[2047] == 0.0f);
  // pan: hard left leaves the right channel silent, the centre is unchanged
  std::fill(l.begin(), l.end(), 0.0f);
  std::fill(r.begin(), r.end(), 0.0f);
  smp.playNote(1, 3, 1.0f, 0, 1.0, 200, -1.0f, c);
  smp.render(l.data(), r.data(), 2048, c);
  OM_CHECK(std::fabs(l[100] - 0.25f * 1.41421356f) < 1e-6f && std::fabs(r[100]) < 1e-7f);
  smp.stopAll();
  smp.attach(0, nullptr);
  smp.attach(1, nullptr);
}

OM_TEST(seq_follows_the_master_clock_on_the_exact_frame) {
  Rig g;
  auto kick = click(0.5f), hat = click(0.25f);
  g.smp.attach(2, kick.get());
  g.smp.attach(5, hat.get());
  g.seq.setChannel(0, drum(2));
  g.seq.setChannel(1, drum(5));
  // one bar: a kick on every beat, a hat on the off-beats of beats 1 and 3
  g.attach(kBar, {note(0, kStep, 0), note(kBeat, kStep, 0), note(2 * kBeat, kStep, 0), note(3 * kBeat, kStep, 0),
                  note(kBeat / 2, kStep, 1), note(2 * kBeat + kBeat / 2, kStep, 1)});
  g.seq.setPlaying(true);
  // 120 BPM: 2 beats per second, 24000 frames per beat; the master is 0.3 beat before a bar
  const double start = -0.3, perFrame = 2.0 / kRate;
  g.run(4 * 24000, [&](int64_t f) { return start + static_cast<double>(f) * perFrame; }, [](int64_t) { return 2.0; });
  OM_CHECK(g.seq.playing() && g.seq.following());
  OM_CHECK(std::fabs(g.seq.tempoBpm() - 120.0) < 1e-9);
  const int64_t kicks[] = {7200, 31200, 55200, 79200};  // (k + 0.3) * 24000
  const int64_t hats[] = {19200, 67200};                // (0.5 + 0.3) and (2.5 + 0.3) * 24000
  if (g.hits().size() != 6 || g.seq.notesStarted() != 6) {
    std::printf("  [info] notes started %llu, sounding frames:", static_cast<unsigned long long>(g.seq.notesStarted()));
    for (int64_t f : g.hits()) std::printf(" %lld", static_cast<long long>(f));
    std::printf("\n");
  }
  OM_CHECK(g.hits().size() == 6 && g.seq.notesStarted() == 6);
  for (int64_t f : kicks) OM_CHECK(g.out[static_cast<size_t>(f)] == 0.5f);
  for (int64_t f : hats) OM_CHECK(g.out[static_cast<size_t>(f)] == 0.25f);
  // the position is the master's, modulo one bar
  OM_CHECK(std::fabs(g.seq.positionBeats() - std::fmod(start + 96000 * perFrame, 4.0)) < 1e-6);
  // velocity, the channel's gain and mute
  g.attach(kBar, {note(0, kStep, 0, 60, 64), note(kBeat / 2, kStep, 1)});
  g.seq.setChannel(0, drum(2, 0.5f));
  SeqChannel muted = drum(5);
  muted.mute = true;
  g.seq.setChannel(1, muted);
  const size_t before = g.out.size();
  g.run(24000, [&](int64_t f) { return start + static_cast<double>(f) * perFrame; }, [](int64_t) { return 2.0; });
  int n = 0;
  for (size_t i = before; i < g.out.size(); i++) {
    if (g.out[i] == 0.0f) continue;
    n++;
    OM_CHECK(i == 103200 && std::fabs(g.out[i] - 0.5f * 0.5f * 64.0f / 127.0f) < 1e-7f);  // beat 4 of the master = tick 0
  }
  OM_CHECK(n == 1);
  g.end();
}

OM_TEST(seq_free_runs_loops_and_keeps_the_tempo_when_the_deck_stops) {
  // free from the start: tick 0 at once, one 16th every 6000 frames at 120 BPM, through the loop wraps
  {
    Rig g;
    auto snd = click(0.5f);
    g.smp.attach(0, snd.get());
    g.seq.setChannel(3, drum(0));
    std::vector<SeqNote> notes;
    for (int s = 0; s < 16; s++) notes.push_back(note(s * kStep, kStep, 3));
    g.attach(kBar, notes);
    g.seq.setTempo(120.0);
    g.seq.setPlaying(true);
    g.runFree(200000);  // two wraps of the bar (96000 frames each)
    const std::vector<int64_t> h = g.hits();
    OM_CHECK(h.size() == 34);
    bool even = true;
    for (size_t i = 0; i < h.size(); i++) even = even && std::llabs(h[i] - static_cast<int64_t>(i) * 6000) <= 1;
    OM_CHECK(even);
    OM_CHECK(g.seq.playing() && !g.seq.following());
    // stopped: nothing more, the position stays; started again: it goes on from there
    g.seq.setPlaying(false);
    const double at = g.seq.positionTicks();
    g.runFree(12000);
    OM_CHECK(g.hits().size() == 34 && !g.seq.playing() && g.seq.positionTicks() == at);
    g.seq.locate(0);
    g.seq.setPlaying(true);
    g.runFree(1);
    OM_CHECK(g.hits().size() == 35 && g.hits().back() == 212000);
    g.end();
  }
  // a deck leads at 150 BPM, then stops: the sequencer goes on at 150 BPM, in phase
  {
    Rig g;
    auto snd = click(0.5f);
    g.smp.attach(0, snd.get());
    g.seq.setChannel(0, drum(0));
    std::vector<SeqNote> notes;
    for (int s = 0; s < 16; s++) notes.push_back(note(s * kStep, kStep, 0));
    g.attach(kBar, notes);
    g.seq.setPlaying(true);
    const double perFrame = 2.5 / kRate;  // 150 BPM: one 16th = 4800 frames
    const int64_t stopAt = 50000;
    g.run(150000, [&](int64_t f) { return f < stopAt ? static_cast<double>(f) * perFrame : kNoDeck; },
          [](int64_t) { return 2.5; });
    const std::vector<int64_t> h = g.hits();
    OM_CHECK(h.size() == 32);
    bool even = true;
    for (size_t i = 0; i < h.size(); i++) even = even && std::llabs(h[i] - static_cast<int64_t>(i) * 4800) <= 1;
    OM_CHECK(even);  // no gap and no double note where the deck stopped
    OM_CHECK(!g.seq.following() && std::fabs(g.seq.tempoBpm() - 150.0) < 1e-6);
    g.end();
  }
}

OM_TEST(seq_stays_on_the_master_bar_through_loops_and_jumps) {
  // a 4-beat loop on the master: the two-bar sequence goes on (same bar phase), nothing doubles
  {
    Rig g;
    auto loud = click(0.5f), soft = click(0.25f);
    g.smp.attach(0, loud.get());
    g.smp.attach(1, soft.get());
    g.seq.setChannel(0, drum(0));
    g.seq.setChannel(1, drum(1));
    std::vector<SeqNote> notes;
    for (int b = 0; b < 8; b++) notes.push_back(note(b * kBeat, kStep, b == 4 ? 1 : 0));  // beat 4 (bar 2) is the soft one
    g.attach(2 * kBar, notes);
    g.seq.setPlaying(true);
    const double perFrame = 2.0 / kRate;  // one beat = 24000 frames, the master's loop = 96000 frames
    g.run(4 * 96000 - 1000, [&](int64_t f) { return std::fmod(static_cast<double>(f) * perFrame, 4.0); },
          [](int64_t) { return 2.0; });
    const std::vector<int64_t> h = g.hits();
    OM_CHECK(h.size() == 16);
    bool ok = h.size() == 16;
    for (size_t i = 0; ok && i < 16; i++) {
      ok = std::llabs(h[i] - static_cast<int64_t>(i) * 24000) <= 1;
      ok = ok && g.out[static_cast<size_t>(h[i])] == (i % 8 == 4 ? 0.25f : 0.5f);  // bar 2 is played every second turn
    }
    OM_CHECK(ok);
    g.end();
  }
  // a seek of the master (+ 2.1 beats at frame 30000): the notes follow the new bar phase
  {
    Rig g;
    auto snd = click(0.5f);
    g.smp.attach(0, snd.get());
    g.seq.setChannel(0, drum(0));
    g.attach(kBar, {note(0, kStep, 0), note(2 * kBeat, kStep, 0)});  // beats 1 and 3 of the bar
    g.seq.setPlaying(true);
    const double perFrame = 2.0 / kRate;
    const auto beatAt = [&](int64_t f) { return static_cast<double>(f) * perFrame + (f >= 30000 ? 2.1 : 0.0); };
    g.run(120000, beatAt, [](int64_t) { return 2.0; });
    // before the seek: beat 0 (frame 0). After: the master's beats 4 and 6 = (b - 2.1) * 24000
    const std::vector<int64_t> h = g.hits();
    OM_CHECK(h.size() == 3);
    OM_CHECK(h.size() == 3 && h[0] == 0 && std::llabs(h[1] - 45600) <= 1 && std::llabs(h[2] - 93600) <= 1);
    g.end();
  }
}

OM_TEST(seq_note_length_pitch_loop_region_and_live_edits) {
  // a held (not one-shot) sample note lasts its length, one octave up reads twice as fast
  {
    Rig g;
    auto dc = sound(96000, -1, 0.0f, 0.25f);
    auto imp = sound(4800, 100, 0.5f);
    g.smp.attach(0, dc.get());
    g.smp.attach(1, imp.get());
    SeqChannel held;
    held.kind = SeqChannelKind::Sample;
    held.slot = 0;
    held.oneShot = false;
    g.seq.setChannel(0, held);
    SeqChannel pitched = drum(1);
    pitched.root = 60;
    g.seq.setChannel(1, pitched);
    g.attach(4 * kBar, {note(0, kBeat, 0), note(2 * kBeat, kStep, 1, 72)});
    g.seq.setTempo(120.0);
    g.seq.setPlaying(true);
    g.runFree(60000);
    OM_CHECK(g.out[0] == 0.25f && g.out[23999] == 0.25f);            // one beat = 24000 frames of sound
    OM_CHECK(g.out[24240] > 0.1f && g.out[24240] < 0.14f);            // then the 10 ms release
    OM_CHECK(g.out[24480] == 0.0f && g.out[40000] == 0.0f);
    OM_CHECK(g.out[48000 + 50] == 0.5f && g.out[48000 + 100] == 0.0f);  // pitch 72 on root 60: rate 2
    g.end();
  }
  // the loop region, an edit while playing (the position continues), locate
  {
    Rig g;
    auto snd = click(0.5f);
    g.smp.attach(0, snd.get());
    g.seq.setChannel(0, drum(0));
    std::vector<SeqNote> beats;
    for (int b = 0; b < 16; b++) beats.push_back(note(b * kBeat, kStep, 0));
    g.attach(4 * kBar, beats);
    g.song.loopStart = kBar;       // bar 2 only
    g.song.loopEnd = 2 * kBar;
    g.seq.attach(&g.song);
    g.seq.locate(kBar);
    g.seq.setTempo(120.0);
    g.seq.setPlaying(true);
    g.runFree(100000);
    OM_CHECK(g.seq.positionTicks() >= kBar && g.seq.positionTicks() < 2 * kBar);
    OM_CHECK(g.hits().size() == 5);  // one note per beat: 0, 24000 .. 96000 (the wrap), never outside bar 2
    // an edit: the same notes sent again (a new object): no note is lost or doubled
    Sequence edited = g.song;
    g.seq.attach(&edited);
    g.runFree(100000);
    const std::vector<int64_t> h = g.hits();
    OM_CHECK(h.size() == 9);
    bool even = true;
    for (size_t i = 0; i < h.size(); i++) even = even && std::llabs(h[i] - static_cast<int64_t>(i) * 24000) <= 1;
    OM_CHECK(even);
    g.end();
  }
  // channels: none and out-of-range values
  {
    Rig g;
    auto snd = click(0.5f);
    g.smp.attach(0, snd.get());
    g.attach(kBar, {note(0, kStep, 0), note(kBeat, kStep, 5)});
    g.seq.setPlaying(true);
    g.runFree(48000);
    OM_CHECK(g.hits().empty());  // no channel is set: nothing sounds
    SeqChannel wild = drum(0, 99.0f);
    wild.pan = -7.0f;
    g.seq.setChannel(0, wild);
    g.seq.setChannel(-1, wild);
    g.seq.setChannel(kSeqChannels, wild);
    OM_CHECK(g.seq.channel(0).gain == 4.0f && g.seq.channel(0).pan == -1.0f);
    g.seq.setTempo(5.0);
    OM_CHECK(g.seq.tempoBpm() == 120.0);  // an out-of-range tempo is ignored
    g.end();
  }
}

OM_TEST(seq_plays_the_synth_and_auditions_notes) {
  Rig g;
  SeqChannel c;
  c.kind = SeqChannelKind::Synth;
  g.seq.setChannel(2, c);
  SynthPatch p;
  p.wave1 = static_cast<uint8_t>(SynthWave::Sine);
  p.sustain = 1.0f;
  p.release = 0.01f;
  g.syn.setPatch(2, p);
  g.attach(kBar, {note(kBeat, kBeat, 2, 69)});  // A 440 on beat 2, one beat long
  g.seq.setTempo(120.0);
  g.seq.setPlaying(true);
  g.runFree(90000);
  // silent before the note, sounding during it, silent after its release
  bool quietBefore = true, quietAfter = true;
  double peak = 0;
  for (int i = 0; i < 24000; i++) quietBefore = quietBefore && g.out[static_cast<size_t>(i)] == 0.0f;
  for (int i = 26000; i < 47000; i++) peak = std::max(peak, static_cast<double>(std::fabs(g.out[static_cast<size_t>(i)])));
  for (int i = 60000; i < 90000; i++) quietAfter = quietAfter && g.out[static_cast<size_t>(i)] == 0.0f;
  OM_CHECK(quietBefore && quietAfter && peak > 0.2 && peak < 1.0);
  // its pitch: 440 Hz = 220 positive-going zero crossings in half a second
  int crossings = 0;
  for (int i = 24100; i < 48100; i++) crossings += g.out[static_cast<size_t>(i - 1)] < 0.0f && g.out[static_cast<size_t>(i)] >= 0.0f;
  OM_CHECK(std::abs(crossings - 220) <= 1);
  // audition (the piano roll's keyboard): a note now, outside the sequence
  g.seq.setPlaying(false);
  const size_t before = g.out.size();
  BlockClock clk;
  clk.sampleRate = kRate;
  g.seq.noteNow(2, 60, 0.8f, 4800, clk, g.smp, g.syn);
  g.runFree(20000);
  double p2 = 0;
  for (size_t i = before; i < before + 4800; i++) p2 = std::max(p2, static_cast<double>(std::fabs(g.out[i])));
  OM_CHECK(p2 > 0.1 && g.out.back() == 0.0f && g.syn.activeVoices() == 0);
  g.end();
}
