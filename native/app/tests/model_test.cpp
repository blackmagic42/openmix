// The model of the mix against the real engine, without a sound card.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <thread>

#include "model/mix.h"
#include "om_test.h"

using namespace omapp;

namespace {

// Clicks on a 120 BPM grid over a quiet tone, 16-bit stereo at 48 kHz.
std::string clickTrack(const char* name, double seconds) {
  const int rate = 48000;
  const auto frames = static_cast<uint32_t>(seconds * rate);
  std::vector<int16_t> pcm(size_t{frames} * 2);
  for (uint32_t i = 0; i < frames; i++) {
    const double t = static_cast<double>(i) / rate;
    const double beat = std::fmod(t, 0.5);
    double v = 0.05 * std::sin(2 * om::kPi * 220 * t);
    if (beat < 0.03) v += 0.7 * std::exp(-beat * 120) * std::sin(2 * om::kPi * 90 * beat);
    pcm[size_t{i} * 2] = pcm[size_t{i} * 2 + 1] = static_cast<int16_t>(v * 32767);
  }
  const std::string path = (std::filesystem::temp_directory_path() / name).string();
  std::FILE* f = nullptr;
  if (fopen_s(&f, path.c_str(), "wb") != 0) return "";
  const uint32_t bytes = frames * 4, riff = 36 + bytes, sixteen = 16, sr = rate, byteRate = rate * 4;
  const uint16_t pcmTag = 1, channels = 2, align = 4, bits = 16;
  std::fwrite("RIFF", 1, 4, f);
  std::fwrite(&riff, 4, 1, f);
  std::fwrite("WAVEfmt ", 1, 8, f);
  std::fwrite(&sixteen, 4, 1, f);
  std::fwrite(&pcmTag, 2, 1, f);
  std::fwrite(&channels, 2, 1, f);
  std::fwrite(&sr, 4, 1, f);
  std::fwrite(&byteRate, 4, 1, f);
  std::fwrite(&align, 2, 1, f);
  std::fwrite(&bits, 2, 1, f);
  std::fwrite("data", 1, 4, f);
  std::fwrite(&bytes, 4, 1, f);
  std::fwrite(pcm.data(), 1, bytes, f);
  std::fclose(f);
  return path;
}

// The engine driven by hand: its clock only moves when a block is rendered.
struct Bench {
  MainQueue main;
  Workers workers{main, 2};
  Mix mix{main, workers};
  float out[256 * 2] = {};
  float loudest = 0;

  Bench() {
    om::EngineOptions o;
    o.nullDevice = o.manual = true;
    o.nullConfig.sampleRate = 48000;
    o.nullConfig.channels = 2;
    o.nullConfig.blockFrames = 128;
    std::string err;
    OM_CHECK(mix.start(o, nullptr, &err));
    mix.client.send(Cmd("device.open").str("role", "console").str("mode", "shared"));
    step(0.05);
  }
  void frame() {
    main.run();
    mix.update();
    mix.flush();
    mix.client.engine()->pump();
    const int n = mix.client.engine()->render(out, 128);
    for (int i = 0; i < n * 2; i++) loudest = std::max(loudest, std::fabs(out[i]));
  }
  void step(double seconds) {
    const double end = mix.now() + seconds;
    while (mix.now() < end) frame();
    main.run();
    mix.update();
  }
  bool until(const std::function<bool()>& done, double realSeconds = 20) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(realSeconds);
    while (!done()) {
      if (std::chrono::steady_clock::now() > end) return false;
      frame();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }
  bool load(int deck, const std::string& path, om::BeatGrid grid = {}, bool analyse = false) {
    bool opened = false, wave = false, analysed = !analyse, failed = false;
    LoadRequest r;
    r.path = path;
    r.grid = std::move(grid);
    r.tempo = r.key = analyse;
    r.opened = [&] { opened = true; };
    r.waveReady = [&] { wave = true; };
    r.analysed = [&](const Json& done) {
      analysed = true;
      bpm = done["tempo"]["bpm"].asNumber(0);
    };
    r.failed = [&](const std::string&, const std::string&) { failed = true; };
    mix.load(deck, std::move(r));
    return until([&] { return failed || (opened && wave && analysed); }) && !failed;
  }
  double bpm = 0;
};

om::BeatGrid grid120() {
  om::BeatGrid g;
  g.bpm = 120;
  g.beatOffset = 0;
  return g;
}

}  // namespace

OM_TEST(transport_prediction) {
  TransportModel m;
  m.holdThenMove(10, 100, 1.5);
  OM_CHECK_NEAR(m.value(105), 10, 1e-12);  // the engine has not said when it is heard
  m.adopt({1, 100.2, 100.1, 10, 1.5}, 100.1, [](double t) { return t; });
  OM_CHECK_NEAR(m.value(100.15), 10, 1e-12);
  OM_CHECK_NEAR(m.value(101.1), 10 + 1.0 * 1.5, 1e-9);
  // One segment, a millisecond apart: absorbed, never a jump.
  const double before = m.value(102);
  m.adopt({1, 100.2, 102, before + 0.001, 1.5}, 102, [](double t) { return t; });
  OM_CHECK_NEAR(m.value(102), before, 1e-9);
  OM_CHECK_NEAR(m.value(102.2), before + 0.001 + 0.3, 1e-9);
  // Pause: heard until the sound already sent runs out.
  m.moveThenStop(103, 103.02);
  const double at = m.value(103);
  OM_CHECK_NEAR(m.value(103.5), at + 0.02 * 1.5, 1e-9);
}

OM_TEST(gate_ignores_older_snapshots) {
  Gate g;
  OM_CHECK(g.open(0, 0));
  g.mark(12, 5);
  OM_CHECK(!g.open(11, 5.5));
  OM_CHECK(g.open(12, 5.5));
  OM_CHECK(g.open(0, 6.1));  // never applied: one second at most
}

OM_TEST(keys) {
  OM_CHECK(camelotLabel(9 + 12) == "8A" && camelotLabel(0) == "8B" && camelotLabel(kNoKey).empty());
  OM_CHECK(keyDistance(21, 21) == 0);
  OM_CHECK(keyDistance(21, 0) == 1);           // A minor, C major
  OM_CHECK(keyDistance(21, 4 + 12) == 1);      // A minor, E minor
  OM_CHECK(keyDistance(0, 6) == 3);
  OM_CHECK(shiftKey(23, 2) == 13);
  OM_CHECK(heardKey(0, 1, true, 1.3).code == 1);
  OM_CHECK(heardKey(0, 0, false, std::pow(2.0, 1.0 / 12)).code == 1);
}

OM_TEST(load_play_cue_loop) {
  Bench b;
  const std::string path = clickTrack("openmix-app-test-1.wav", 20);
  OM_CHECK(b.load(0, path, grid120(), true));
  Deck& d = b.mix.decks[0];
  OM_CHECK(d.loaded && d.wave != nullptr);
  OM_CHECK_NEAR(d.duration, 20, 0.01);
  OM_CHECK_NEAR(b.bpm, 120, 0.2);
  OM_CHECK_NEAR(d.currentTime(), 0, 1e-9);

  b.loudest = 0;
  d.play();
  OM_CHECK(d.playing);
  b.step(1.0);
  OM_CHECK(d.playing && b.loudest > 0.05f);
  OM_CHECK_NEAR(d.currentTime(), 1.0, 0.03);
  OM_CHECK_NEAR(d.positionAt(b.mix.now() + 0.1) - d.currentTime(), 0.1, 0.002);

  // A jump shows at once and the engine confirms it.
  d.seek(8);
  OM_CHECK_NEAR(d.currentTime(), 8, 1e-9);
  b.step(0.5);
  OM_CHECK_NEAR(d.currentTime(), 8.5, 0.03);

  // Loop of one beat: the position stays inside, turn after turn.
  d.setLoop(8.5, 9.0);
  d.setLoopBeats(1);
  for (int i = 0; i < 60; i++) {
    b.step(0.03);
    const double t = d.currentTime();
    OM_CHECK(t >= 8.45 && t <= 9.001);
  }
  OM_CHECK(d.looping && d.loopBeats == 1);
  d.exitLoop();
  b.step(1.0);
  OM_CHECK(!d.looping && !isSet(d.loopBeats) && d.currentTime() > 9.2);

  d.pause();
  b.step(0.2);
  const double stopped = d.currentTime();
  b.step(0.2);
  OM_CHECK_NEAR(d.currentTime(), stopped, 1e-9);
  d.cue();
  OM_CHECK_NEAR(d.cuePoint, stopped, 1e-9);
  d.play();
  b.step(0.4);
  d.cue();
  b.step(0.1);
  OM_CHECK(!d.playing);
  OM_CHECK_NEAR(d.currentTime(), stopped, 1e-6);

  // The end stops the deck and is told once.
  int ends = 0;
  b.mix.onEnded = [&](int i) { ends += i == 0; };
  d.seek(19.7);
  d.play();
  b.step(1.0);
  OM_CHECK(!d.playing && ends == 1);
  std::filesystem::remove(path);
}

OM_TEST(sync_two_decks) {
  Bench b;
  const std::string path = clickTrack("openmix-app-test-2.wav", 30);
  om::BeatGrid other = grid120();
  other.bpm = 119;  // as if its analysis had found 119: the sync must change the tempo
  OM_CHECK(b.load(0, path, grid120()));
  OM_CHECK(b.load(1, path, other));
  Deck &a = b.mix.decks[0], &c = b.mix.decks[1];
  a.play();
  b.step(1.13);
  c.play();
  b.step(0.3);
  OM_CHECK(b.mix.sync(1));
  OM_CHECK(c.synced);
  OM_CHECK_NEAR(c.tempo, 120.0 / 119, 1e-9);
  b.step(2);
  OM_CHECK(c.synced && b.mix.master() == 0);
  OM_CHECK_NEAR(c.effectiveBpm(), 120, 0.05);
  const double pa = om::grid::beatPhase(a.grid, a.currentTime(), 0), pc = om::grid::beatPhase(c.grid, c.currentTime(), 0);
  double err = std::fabs(pa - pc);
  err = std::min(err, 1 - err);
  OM_CHECK(err < 0.02);
  a.setTempo(1.05);  // the leader takes its follower along
  b.step(1);
  OM_CHECK(c.synced);
  OM_CHECK_NEAR(c.effectiveBpm(), 126, 0.05);
  b.mix.toggleMaster(1);
  OM_CHECK(b.mix.masterIdx == 1);
  b.step(0.1);
  OM_CHECK(b.mix.masterIdx == 1);
  b.mix.toggleMaster(1);
  b.step(0.1);
  OM_CHECK(b.mix.masterIdx == -1);
  std::filesystem::remove(path);
}

OM_TEST(scrub_spin_roll_sample) {
  Bench b;
  const std::string path = clickTrack("openmix-app-test-3.wav", 20);
  OM_CHECK(b.load(2, path, grid120()));
  Deck& d = b.mix.decks[2];
  d.seek(5);
  d.play();
  b.step(0.5);
  d.pause();
  d.scrubStart();
  for (int i = 0; i < 20; i++) {
    d.scrubMove(5.5 + i * 0.05);
    OM_CHECK_NEAR(d.currentTime(), 5.5 + i * 0.05, 1e-9);
    b.step(0.016);
  }
  d.scrubEnd();
  b.step(0.1);
  OM_CHECK_NEAR(d.currentTime(), 6.45, 0.01);

  // An effect over the music: it comes back where it would be.
  d.play();
  b.step(0.5);
  const double before = d.currentTime();
  d.startSpin(om::SpinKind::VBrake);
  b.step(0.6);
  OM_CHECK_NEAR(d.currentTime(), before + 0.6, 0.01);
  d.stopSpin();
  b.step(0.3);
  OM_CHECK(d.playing);
  OM_CHECK_NEAR(d.currentTime(), before + 0.9, 0.05);

  d.setPadRoll(0.5);
  b.step(0.2);
  OM_CHECK(d.rolling);
  d.setPadRoll(kNone);
  b.step(0.2);
  OM_CHECK(!d.rolling && d.playing);
  d.pause();
  b.step(0.3);

  std::string error = "?";
  b.mix.loadSample(3, path, [&](const std::string& e) { error = e; });
  OM_CHECK(b.until([&] { return error != "?"; }));
  OM_CHECK(error.empty());
  b.loudest = 0;
  b.mix.playSample(3, 1);
  b.step(0.3);
  OM_CHECK(b.loudest > 0.02f);
  b.mix.loadSample(4, path + ".absent", [&](const std::string& e) { error = e; });
  OM_CHECK(b.until([&] { return !error.empty(); }));
  std::filesystem::remove(path);
}

OM_TEST(load_that_fails_keeps_the_deck) {
  Bench b;
  const std::string path = clickTrack("openmix-app-test-4.wav", 5);
  OM_CHECK(b.load(1, path, grid120()));
  const uint32_t id = b.mix.decks[1].loadId;
  OM_CHECK(!b.load(1, path + ".absent"));
  OM_CHECK(b.mix.decks[1].loaded && b.mix.decks[1].loadId == id && !b.mix.loading(1));
  b.mix.unload(1);
  b.step(0.1);
  OM_CHECK(!b.mix.decks[1].loaded && b.mix.state().decks[1].loaded == 0);
  std::filesystem::remove(path);
}
