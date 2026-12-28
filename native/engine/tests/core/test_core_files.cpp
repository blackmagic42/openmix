// Loading of tracks from their files (owner: host): the PCM stream of
// src/core/track_loader.h against the renderer's route, its arrays and its
// analysis against the modules used directly, the order of the events, a
// reload into a stream already begun, cancellation, a new page and a stop in
// the middle of a load, unreadable files and limits; then the analysis of a
// file on its own (om/file_analysis.h). Silent: NULL device, temporary files
// only. SPEC.md §7.5, §7.6, §18.3.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../src/core/stem_set.h"
#include "../../src/core/track_loader.h"
#include "../analysis/analysis_signals.h"
#include "../formats/mp3_writer.h"
#include "../om_test.h"
#include "core_util.h"
#include "om/file_analysis.h"
#include "om/formats.h"
#include "om/om_engine.h"
#include "om/pcm.h"
#include "om/track_decode.h"

using namespace om;
using namespace omtest;

namespace {
namespace fs = std::filesystem;

struct Folder {
  fs::path path = fs::temp_directory_path() /
                  ("om_core_files_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000007));
  Folder() { fs::create_directories(path); }
  ~Folder() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
};

std::string utf8(const fs::path& p) {
  const std::u8string s = p.u8string();
  return std::string(s.begin(), s.end());
}

std::string quoted(const std::string& s) { return json::stringify(json::Value::string(s)); }

void save(const fs::path& path, const std::vector<unsigned char>& b) {
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

// Interleaved stereo written as a 16-bit or a float32 WAV file (mono: the left channel).
void writeWav(const fs::path& path, int rate, int channels, int bits, const std::vector<float>& stereo) {
  const size_t frames = stereo.size() / 2;
  std::vector<unsigned char> b;
  auto put = [&](uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) b.push_back(static_cast<unsigned char>(v >> (8 * i)));
  };
  auto id = [&](const char* s) { b.insert(b.end(), s, s + 4); };
  const uint32_t data = static_cast<uint32_t>(frames * static_cast<size_t>(channels * bits / 8));
  id("RIFF"), put(36 + data, 4), id("WAVE"), id("fmt "), put(16, 4);
  put(bits == 32 ? 3 : 1, 2), put(static_cast<uint32_t>(channels), 2), put(static_cast<uint32_t>(rate), 4);
  put(static_cast<uint32_t>(rate * channels * bits / 8), 4), put(static_cast<uint32_t>(channels * bits / 8), 2);
  put(static_cast<uint32_t>(bits), 2), id("data"), put(data, 4);
  for (size_t i = 0; i < frames; i++) {
    for (int c = 0; c < channels; c++) {
      const float v = stereo[2 * i + static_cast<size_t>(c)];
      uint32_t word;
      if (bits == 32) std::memcpy(&word, &v, 4);
      else word = static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 32000.0f)));
      put(word, bits / 8);
    }
  }
  save(path, b);
}

// The 16-bit samples of writeWav, in the two other formats that lose nothing.
uint64_t word(float v) { return static_cast<uint16_t>(std::lround(v * 32000.0f)); }

void writeAiff(const fs::path& path, int rate, const std::vector<float>& stereo) {
  using namespace fmts;
  const uint64_t frames = stereo.size() / 2;
  int top = 0;
  while (rate >> (top + 1)) top++;
  Bytes b;
  text(b, "FORM"), big(b, 46 + 4 * frames, 4), text(b, "AIFFCOMM"), big(b, 18, 4);
  big(b, 2, 2), big(b, frames, 4), big(b, 16, 2);
  big(b, static_cast<uint64_t>(16383 + top), 2), big(b, static_cast<uint64_t>(rate) << (63 - top), 8);  // an 80-bit float
  text(b, "SSND"), big(b, 8 + 4 * frames, 4), big(b, 0, 8);
  for (const float v : stereo) big(b, word(v), 2);
  save(path, b);
}

void writeFlac(const fs::path& path, int rate, const std::vector<float>& stereo) {  // (nothing is compressed)
  using namespace fmts;
  constexpr uint64_t kBlock = 4096;
  const auto crc = [](const Bytes& b, size_t from, int width, uint32_t poly) {
    uint32_t c = 0;
    for (size_t i = from; i < b.size(); i++) {
      c ^= static_cast<uint32_t>(b[i]) << (width - 8);
      for (int k = 0; k < 8; k++) c = (c >> (width - 1)) & 1 ? (c << 1) ^ poly : c << 1;
    }
    return c & ((1u << width) - 1);
  };
  const uint64_t frames = stereo.size() / 2;
  Bytes b;
  text(b, "fLaC"), big(b, 0x80000022, 4), big(b, kBlock, 2), big(b, kBlock, 2), big(b, 0, 6);
  big(b, static_cast<uint64_t>(rate) << 44 | uint64_t{1} << 41 | uint64_t{15} << 36 | frames, 8), big(b, 0, 8), big(b, 0, 8);
  for (uint64_t at = 0; at < frames; at += kBlock) {
    const uint64_t n = std::min(kBlock, frames - at), number = at / kBlock;
    const size_t start = b.size();
    big(b, 0xFFF87010, 4);
    if (number < 128) big(b, number, 1);
    else big(b, 0xC080 | (number >> 6) << 8 | (number & 63), 2);
    big(b, n - 1, 2);
    big(b, crc(b, start, 8, 0x07), 1);
    for (uint64_t c = 0; c < 2; c++) {
      big(b, 2, 1);
      for (uint64_t i = at; i < at + n; i++) big(b, word(stereo[static_cast<size_t>(2 * i + c)]), 2);
    }
    big(b, crc(b, start, 16, 0x8005), 2);
  }
  save(path, b);
}

void writeTrack(const fs::path& path, int rate, int bits, const std::vector<float>& stereo) {
  if (path.extension() == ".aiff") writeAiff(path, rate, stereo);
  else if (path.extension() == ".flac") writeFlac(path, rate, stereo);
  else writeWav(path, rate, 2, bits, stereo);
}

// A loader on its own store, driven by drain(), and its events.
struct Bench {
  PcmStore store;
  std::vector<std::pair<std::string, json::Value>> events;
  std::string calls;
  std::function<void()> onEvent;
  core::TrackLoader loader;
  explicit Bench(uint64_t maxBytes = 0, int rate = 48000, int patienceMs = 10000)
      : store(maxBytes),
        loader(store, {[rate] { return rate; },
                       [this](const char* name, json::Value v) {
                         events.emplace_back(name, std::move(v));
                         if (onEvent) onEvent();
                       },
                       [this](const char* route, const char*) { calls += std::string(route) + " "; }, patienceMs}) {}
  std::string names() const {
    std::string s;
    for (const auto& e : events) s += (s.empty() ? "" : " ") + e.first;
    return s;
  }
  json::Value event(const char* name) const {
    for (const auto& e : events)
      if (e.first == name) return e.second;
    return json::Value();
  }
};

core::TrackLoadRequest request(uint32_t loadId, const fs::path& path) {
  core::TrackLoadRequest r;
  r.loadId = loadId;
  r.path = utf8(path);
  return r;
}

// What the renderer's route stores: the same decode, sent by chunks, with
// the per-track headroom of a track that never exceeds full scale (0: the one
// of each chunk, like the loader).
struct Direct {
  std::vector<float> stereo;
  WaveformEnvelope wave;
  int sourceRate = 0;
};
Direct decodeDirectly(const fs::path& path, int rate) {
  Direct d;
  auto reader = openAudioReader(utf8(path), nullptr, nullptr);
  OM_CHECK(reader != nullptr);
  if (!reader) return d;
  d.sourceRate = reader->sampleRate();
  TrackDecodeOptions o;
  o.targetRate = rate;
  o.exactFrames = resampledTrackFrames(static_cast<uint64_t>(reader->totalFrames()), d.sourceRate, rate);
  o.maxFrames = o.exactFrames;
  TrackDecodeResult r = decodeTrackStream(*reader, o, [&](const float* s, size_t n, uint64_t) {
    d.stereo.insert(d.stereo.end(), s, s + 2 * n);
    return DecodeError::None;
  });
  OM_CHECK(r.ok());
  d.wave = std::move(r.waveform);
  return d;
}
void sendChunks(PcmStore& store, uint32_t loadId, const Direct& d, int rate, PcmFormat format, float headroom = 1.0f) {
  const int64_t frames = static_cast<int64_t>(d.stereo.size() / 2);
  PcmDesc desc;
  desc.loadId = loadId;
  desc.format = format;
  desc.sampleRate = rate;
  desc.frames = frames;
  desc.headroom = headroom;
  OM_CHECK(store.begin(desc) == PcmError::None);
  for (int64_t at = 0; at < frames; at += TrackBuffer::kChunkFrames) {
    const int n = static_cast<int>(std::min<int64_t>(TrackBuffer::kChunkFrames, frames - at));
    std::vector<float> planar(static_cast<size_t>(n) * 2);
    for (int i = 0; i < n; i++) {
      planar[static_cast<size_t>(i)] = d.stereo[static_cast<size_t>(2 * (at + i))];
      planar[static_cast<size_t>(n + i)] = d.stereo[static_cast<size_t>(2 * (at + i) + 1)];
    }
    OM_CHECK(store.write(loadId, at, n, 2, planar.data()) == PcmError::None);
  }
  OM_CHECK(store.end(loadId) == PcmError::None);
}
bool sameSamples(const TrackBuffer& a, const TrackBuffer& b) {
  if (a.frames != b.frames || a.format != b.format || a.sampleRate != b.sampleRate || !a.complete() || !b.complete()) return false;
  if (a.format == PcmFormat::F32) return std::memcmp(a.f32.get(), b.f32.get(), a.bytes()) == 0;
  return std::memcmp(a.s16.get(), b.s16.get(), a.bytes()) == 0 &&
         std::memcmp(a.chunkScale.get(), b.chunkScale.get(), static_cast<size_t>(a.numChunks) * sizeof(float)) == 0;
}
// A separated set of `stereo`: four files whose sum is the track, `late` frames behind it.
struct StemFolder {
  fs::path paths[4];
  StemFolder(const Folder& dir, int rate, int bits, const std::vector<float>& stereo, int64_t late,
             const std::vector<const char*>& names = {"vocals.wav", "drums.wav", "bass.wav", "other.wav"}) {
    const int64_t frames = static_cast<int64_t>(stereo.size() / 2);
    for (int s = 0; s < 4; s++) {
      std::vector<float> part(stereo.size(), 0.0f);
      for (int64_t i = 0; i < frames; i++) {
        const int64_t from = i - late;
        if (from < 0 || from >= frames) continue;
        // shares that move slowly and always add up to one
        const double share = 0.25 * (1 + 0.8 * std::sin(6.283185307179586 * (static_cast<double>(from) / (3.0 * rate) + s / 4.0)));
        for (size_t c = 0; c < 2; c++)
          part[static_cast<size_t>(2 * i) + c] = static_cast<float>(stereo[static_cast<size_t>(2 * from) + c] * share);
      }
      writeTrack(paths[s] = dir.path / names[static_cast<size_t>(s)], rate, bits, part);
    }
  }
  std::string request(const char* rest) const {
    std::string text = R"({"kind":"stems","loadIds":[2,3,4],"paths":[)";
    for (int s = 0; s < 4; s++) text += (s ? "," : "") + quoted(utf8(paths[s]));
    return text + "]," + rest + "}";
  }
  // What the page would send: each file decoded whole, moved by `lag`, bass and other added up.
  void send(PcmStore& store, int rate, int64_t lag) const {
    for (int s = 0; s < 3; s++) {
      Direct d = moved(paths[s], rate, lag);
      if (s == 2) {
        const Direct other = moved(paths[3], rate, lag);
        for (size_t i = 0; i < d.stereo.size(); i++) d.stereo[i] += other.stereo[i];
      }
      sendChunks(store, static_cast<uint32_t>(2 + s), d, rate, PcmFormat::S16);
    }
  }

 private:
  static Direct moved(const fs::path& path, int rate, int64_t lag) {
    const Direct d = decodeDirectly(path, rate);
    Direct out;
    const int64_t frames = static_cast<int64_t>(d.stereo.size() / 2);
    out.stereo.assign(d.stereo.size(), 0.0f);
    for (int64_t k = std::max<int64_t>(0, -lag); k < std::min(frames, frames - lag); k++)
      for (int64_t c = 0; c < 2; c++) out.stereo[static_cast<size_t>(2 * k + c)] = d.stereo[static_cast<size_t>(2 * (k + lag) + c)];
    return out;
  }
};
bool sameStems(const PcmStore& a, const PcmStore& b) {
  for (uint32_t id = 2; id <= 4; id++) {
    const auto x = a.peek(id), y = b.peek(id);
    if (!x || !y || !sameSamples(*x, *y)) return false;
  }
  return true;
}
template <class T>
bool same(const std::vector<T>& a, const std::vector<T>& b) {
  return a.size() == b.size() && !a.empty() && std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0;
}
bool sameNumbers(const json::Value& list, const std::vector<double>& v) {
  if (list.size() != v.size()) return false;
  for (size_t i = 0; i < v.size(); i++)
    if (list.at(i).asNumber(NAN) != v[i]) return false;
  return true;
}
}  // namespace

// The stream holds what the renderer's chunks hold, bit for bit; the arrays
// and the analysis are those of the modules; each array is given once.
OM_TEST(core_file_stream_arrays_and_analysis) {
  Folder dir;
  struct Case {
    const char* name;
    int rate, channels, bits, device;
  };
  for (const Case& c : {Case{"s16 at the device rate", 44100, 2, 16, 44100}, Case{"s16 resampled", 44100, 2, 16, 48000},
                        Case{"float mono", 48000, 1, 32, 48000}, Case{"float resampled down", 96000, 2, 32, 44100}}) {
    std::printf("  [info] %s\n", c.name);
    const analysistest::Track track = analysistest::synthesize(analysistest::club(126, 0.35, 21.7, c.rate));
    const fs::path file = dir.path / u8"\u00e9t\u00e9.wav";
    writeWav(file, c.rate, c.channels, c.bits, track.stereo);
    const Direct direct = decodeDirectly(file, c.device);
    const PcmFormat format = c.bits > 16 ? PcmFormat::F32 : PcmFormat::S16;

    Bench b(0, c.device);
    core::TrackLoadRequest r = request(7, file);
    r.range = {100, 200};
    std::string err;
    OM_CHECK(b.loader.post(r, &err));
    OM_CHECK(b.events.empty() && b.store.count() == 0);  // only queued
    b.loader.drain();
    OM_CHECK(b.names() == "file.open pcm.done file.wave file.done");
    OM_CHECK(b.calls == "file analysis ");

    const json::Value open = b.event("file.open");
    OM_CHECK(open["loadId"].asNumber(0) == 7 && open["sampleRate"].asNumber(0) == c.device);
    OM_CHECK(open["frames"].asNumber(0) == static_cast<double>(direct.stereo.size() / 2));
    OM_CHECK(open["sourceRate"].asNumber(0) == c.rate && open["channels"].asNumber(0) == c.channels);
    OM_CHECK(open["bits"].asNumber(0) == c.bits && open["format"].asString() == (c.bits > 16 ? "f32" : "s16"));

    PcmStore renderer;
    sendChunks(renderer, 7, direct, c.device, format);
    const auto got = b.store.peek(7), want = renderer.peek(7);
    OM_CHECK(got && want && sameSamples(*got, *want));
    PcmInfo info;
    OM_CHECK(b.store.info(7, info) && info.ended && info.clipped == 0);

    TrackAnalyzer analyzer(c.device);
    analyzer.appendStereo(direct.stereo.data(), direct.stereo.size() / 2);
    analyzer.finish();
    TrackArrayData a;
    OM_CHECK(b.loader.take(7, TrackArray::Top, a) && same(a.f32, direct.wave.top) && a.s8.empty());
    OM_CHECK(!b.loader.take(7, TrackArray::Top, a));  // given once
    OM_CHECK(b.loader.take(7, TrackArray::Bottom, a) && same(a.f32, direct.wave.bottom));
    OM_CHECK(b.loader.take(7, TrackArray::FineTop, a) && same(a.s8, direct.wave.fineTop) && a.f32.empty());
    OM_CHECK(b.loader.take(7, TrackArray::FineBottom, a) && same(a.s8, direct.wave.fineBottom));
    OM_CHECK(b.loader.take(7, TrackArray::Low, a) && same(a.f32, analyzer.bands().low));
    OM_CHECK(b.loader.take(7, TrackArray::Mid, a) && same(a.f32, analyzer.bands().mid));
    OM_CHECK(!b.loader.take(8, TrackArray::High, a) && !b.loader.take(7, TrackArray::Count, a));
    OM_CHECK(b.loader.take(7, TrackArray::High, a) && same(a.f32, analyzer.bands().high));
    OM_CHECK(!b.loader.take(7, TrackArray::High, a));

    const json::Value done = b.event("file.done");
    const TempoResult tempo = analyzer.tempo({100, 200});
    const KeyResult key = analyzer.key();
    OM_CHECK(tempo.found && std::fabs(tempo.bpm - 126) < 0.5);
    OM_CHECK(done["loadId"].asNumber(0) == 7 && done["imported"].isNull());
    OM_CHECK(done["tempo"]["bpm"].asNumber(0) == tempo.bpm && done["tempo"]["beatOffset"].asNumber(-1) == tempo.beatOffset);
    OM_CHECK(tempo.beats.empty() ? done["tempo"]["beats"].isNull() : sameNumbers(done["tempo"]["beats"], tempo.beats));
    OM_CHECK(done["tempo"]["barAnchor"].asNumber(-1) == tempo.barAnchor && done["tempo"]["q"].asNumber(-9) == tempo.q);
    OM_CHECK(done["tempo"]["rigid"].asBool(false) == tempo.rigid);
    OM_CHECK(key.found ? done["key"]["code"].asNumber(-1) == key.code && done["key"]["confidence"].asNumber(0) == key.confidence
                       : done["key"].isNull());
  }
}

// A track and its stems are the same in every format; an MP3 is what its reader gives.
OM_TEST(core_file_every_format) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(126, 0.35, 13, 44100));
  const StemFolder wavStems(dir, 44100, 16, track.stereo, 1176);
  const StemFolder stems(dir, 44100, 16, track.stereo, 1176, {"vocals.flac", "drums.aiff", "bass.flac", "other.wav"});
  std::string err;
  const auto load = [&](Bench& b, const char* name, const StemFolder& set) {
    writeTrack(dir.path / name, 44100, 16, track.stereo);
    core::TrackLoadRequest r = request(1, dir.path / name);
    r.range = {100, 200};
    OM_CHECK(b.loader.post(r, &err) && b.loader.post(set.request(R"("track":1)"), &err));
    b.loader.drain();
    OM_CHECK(b.names() == "file.open pcm.done file.wave file.open file.open file.open pcm.done pcm.done pcm.done file.done");
  };
  Bench wav;
  load(wav, "track.wav", wavStems);
  TrackArrayData want, got;
  OM_CHECK(wav.loader.take(1, TrackArray::FineTop, want));
  for (const char* name : {"track.aiff", "track.flac"}) {
    Bench b;
    load(b, name, stems);
    for (const char* event : {"file.open", "file.done"}) OM_CHECK(json::stringify(b.event(event)) == json::stringify(wav.event(event)));
    OM_CHECK(b.store.peek(1) && sameSamples(*b.store.peek(1), *wav.store.peek(1)) && sameStems(b.store, wav.store));
    OM_CHECK(b.loader.take(1, TrackArray::FineTop, got) && same(got.s8, want.s8));
  }

  mp3test::Spec spec;
  spec.frames = 100;
  const fs::path mp3 = dir.path / "track.mp3";
  save(mp3, mp3test::write(spec).file());
  Bench b;
  OM_CHECK(b.loader.post(request(7, mp3), &err));
  b.loader.drain();
  OM_CHECK(b.names() == "file.open pcm.done file.wave file.done");
  const json::Value open = b.event("file.open");
  OM_CHECK(open["bits"].asNumber(-1) == 0 && open["format"].asString() == "s16" && open["sourceRate"].asNumber(0) == 44100);
  OM_CHECK(open["frames"].asNumber(0) == static_cast<double>(resampledTrackFrames(100 * 1152, 44100, 48000)));
  PcmStore renderer;
  sendChunks(renderer, 7, decodeDirectly(mp3, 48000), 48000, PcmFormat::S16, 0);  // (it goes above full scale)
  OM_CHECK(b.store.peek(7) && sameSamples(*b.store.peek(7), *renderer.peek(7)));
}

// Only what is asked is computed; an imported grid is aligned on the audio.
OM_TEST(core_file_known_analysis_and_imported_grid) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(124, 0.2, 16, 44100));
  const fs::path file = dir.path / "club.wav";
  writeWav(file, 44100, 2, 16, track.stereo);
  {
    Bench b;
    core::TrackLoadRequest r = request(3, file);
    r.tempo = r.key = r.bands = false;
    std::string err;
    OM_CHECK(b.loader.post(r, &err));
    b.loader.drain();
    OM_CHECK(b.names() == "file.open pcm.done file.wave file.done" && b.calls == "file ");
    const json::Value done = b.event("file.done");
    OM_CHECK(done["tempo"].isNull() && done["key"].isNull() && done["imported"].isNull());
    TrackArrayData a;
    OM_CHECK(!b.loader.take(3, TrackArray::Low, a) && b.loader.take(3, TrackArray::Top, a));
  }
  {
    Bench b;
    core::TrackLoadRequest r = request(4, file);
    r.tempo = r.key = false;
    for (int i = 0; i < 30; i++) r.imported.push_back(0.2 + 0.012 + i * 60.0 / 124);  // 12 ms late
    std::string err;
    OM_CHECK(b.loader.post(r, &err));
    b.loader.drain();
    const json::Value done = b.event("file.done");
    OM_CHECK(done["tempo"].isNull() && done["key"].isNull());
    const Direct direct = decodeDirectly(file, 48000);
    TrackAnalyzer analyzer(48000);
    analyzer.appendStereo(direct.stereo.data(), direct.stereo.size() / 2);
    analyzer.finish();
    const GridAlignment want = alignImportedGrid(analyzer.transients(), r.imported);
    OM_CHECK(want.shift != 0 && done["imported"]["shift"].asNumber(0) == want.shift);
    OM_CHECK(sameNumbers(done["imported"]["beats"], want.beats));
  }
}

// After an engine restart the page begins the stream itself (the deck is
// attached at once), then asks for the file: that stream is filled.
OM_TEST(core_file_fills_a_stream_already_begun) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(128, 0.1, 5, 44100));
  const fs::path file = dir.path / "again.wav";
  writeWav(file, 44100, 2, 16, track.stereo);
  const Direct direct = decodeDirectly(file, 48000);
  const int64_t frames = static_cast<int64_t>(direct.stereo.size() / 2);
  for (const int64_t change : {0, 1}) {
    Bench b(0, 44100);  // the device rate no longer matters: the stream has its own
    PcmDesc d;
    d.loadId = 9;
    d.sampleRate = 48000;
    d.frames = frames + change;
    OM_CHECK(b.store.begin(d) == PcmError::None);
    const auto attached = b.store.acquire(9);
    core::TrackLoadRequest r = request(9, file);
    r.begun = true;
    r.bands = r.tempo = r.key = false;
    std::string err;
    OM_CHECK(b.loader.post(r, &err));
    b.loader.drain();
    if (change) {
      OM_CHECK(b.names() == "pcm.error" && b.event("pcm.error")["error"].asString() == "mismatch");
      OM_CHECK(attached->readyChunks.load() == 0);
    } else {
      PcmStore renderer;
      sendChunks(renderer, 9, direct, 48000, PcmFormat::S16);
      OM_CHECK(b.names() == "file.open pcm.done file.wave file.done" && sameSamples(*attached, *renderer.peek(9)));
    }
    b.store.release(attached.get());
  }
  Bench b;  // no such stream
  core::TrackLoadRequest r = request(9, file);
  r.begun = true;
  std::string err;
  OM_CHECK(b.loader.post(r, &err));
  b.loader.drain();
  OM_CHECK(b.names() == "pcm.error" && b.event("pcm.error")["error"].asString() == "notFound" && b.store.count() == 0);
}

OM_TEST(core_file_errors_and_limits) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.1, 4, 44100));
  const fs::path good = dir.path / "good.wav", text = dir.path / "text.wav", empty = dir.path / "empty.wav", cut = dir.path / "cut.wav";
  writeWav(good, 44100, 2, 16, track.stereo);
  writeWav(empty, 44100, 2, 16, {});
  std::ofstream(text) << "not a wave file at all, but long enough to hold a header of forty-four bytes";
  writeWav(cut, 44100, 2, 16, track.stereo);
  fs::resize_file(cut, 50001);
  auto errorOf = [&](const fs::path& p, uint64_t maxBytes) {
    Bench b(maxBytes);
    std::string err;
    OM_CHECK(b.loader.post(request(1, p), &err));
    b.loader.drain();
    OM_CHECK(b.store.count() == 0 && b.names() == "pcm.error" && b.event("pcm.error")["loadId"].asNumber(0) == 1);
    return b.event("pcm.error")["error"].asString();
  };
  OM_CHECK(errorOf(dir.path / "missing.wav", 0) == decodeErrorName(DecodeError::NotFound));
  OM_CHECK(errorOf(text, 0) == decodeErrorName(DecodeError::Unsupported) || errorOf(text, 0) == decodeErrorName(DecodeError::Io));
  OM_CHECK(!errorOf(empty, 0).empty());
  OM_CHECK(errorOf(good, 1000) == pcmErrorName(PcmError::OutOfMemory));
  {
    // a file cut by a failed copy plays what it holds, like today
    Bench b;
    std::string err;
    OM_CHECK(b.loader.post(request(1, cut), &err));
    b.loader.drain();
    OM_CHECK(b.names() == "file.open pcm.done file.wave file.done");
  }
  {
    Bench b;
    std::string err;
    OM_CHECK(b.loader.post(request(1, good), &err));
    OM_CHECK(!b.loader.post(request(1, good), &err) && !err.empty());
    core::TrackLoadRequest old = request(2, good);
    old.epoch = b.store.epoch() + 1;
    OM_CHECK(!b.loader.post(old, &err) && err == "old connection");
    for (uint32_t i = 2; i <= 64; i++) OM_CHECK(b.loader.post(request(i, good), &err));
    OM_CHECK(!b.loader.post(request(65, good), &err) && err == "too many loads");
    b.loader.cancel(64);
    b.loader.reset();
    b.loader.drain();
    OM_CHECK(b.events.empty() && b.store.count() == 0);
    OM_CHECK(b.loader.post(request(1, good), &err));  // room again
  }
  {
    // the arrays nobody takes are bounded: the oldest are forgotten
    Bench b;
    std::string err;
    for (uint32_t i = 1; i <= 9; i++) {
      OM_CHECK(b.loader.post(request(i, good), &err));
      b.loader.drain();
    }
    TrackArrayData a;
    OM_CHECK(!b.loader.take(1, TrackArray::Top, a) && b.loader.take(2, TrackArray::Top, a) && b.loader.take(9, TrackArray::Top, a));
  }
  core::TrackLoadRequest r;
  std::string err;
  OM_CHECK(core::parseTrackLoad(R"({"loadId":5,"epoch":2,"path":"C:\\a.wav","kind":"stem","sampleRate":44100,"begun":true,"bands":false,)"
                                R"("tempo":false,"key":false,"range":[60,120],"imported":[0.5,1.25]})", r, &err));
  OM_CHECK(r.loadId == 5 && r.epoch == 2 && r.path == "C:\\a.wav" && r.kind == PcmKind::Stem && r.sampleRate == 44100 && r.begun);
  OM_CHECK(!r.bands && !r.tempo && !r.key && r.range.lo == 60 && r.range.hi == 120 && r.imported == std::vector<double>({0.5, 1.25}));
  for (const char* bad : {"[]", "{", R"({"loadId":5})", R"({"path":"a.wav"})", R"({"loadId":0,"path":"a.wav"})", R"({"loadId":1.5,"path":"a.wav"})",
                          R"({"loadId":5,"path":"a.wav","sampleRate":100})", R"({"loadId":5,"path":"a.wav","range":[120,60]})",
                          R"({"loadId":5,"path":"a.wav","range":[0,60]})", R"({"loadId":5,"path":"a.wav","imported":["x"]})"})
    OM_CHECK(!core::parseTrackLoad(bad, r, &err) && !err.empty());
}

// A load stops wherever it is; what a deck uses is never freed under it.
OM_TEST(core_file_cancel_and_new_page) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.1, 8, 48000));
  const fs::path file = dir.path / "cancel.wav";
  writeWav(file, 48000, 2, 16, track.stereo);
  for (const char* at : {"file.open", "pcm.done", "file.wave"}) {
    for (const bool page : {false, true}) {
      Bench b;
      b.onEvent = [&] {
        if (b.events.back().first != at) return;
        if (page) {
          b.store.newEpoch();
          b.loader.reset();
        } else {
          b.loader.cancel(1);
          b.store.abort(1);
        }
      };
      std::string err;
      OM_CHECK(b.loader.post(request(1, file), &err));
      b.loader.drain();
      OM_CHECK(b.events.back().first == at);  // nothing after the cancellation
      OM_CHECK(b.store.count() == 0);
      TrackArrayData a;
      OM_CHECK(!b.loader.take(1, TrackArray::Top, a));
      b.onEvent = nullptr;
      OM_CHECK(b.loader.post(request(1, file), &err));  // the same loadId on the next page
      b.loader.drain();
      OM_CHECK(b.events.back().first == "file.done");
    }
  }
  // the page drops the stream without telling the loader (its epoch only)
  Bench b;
  b.onEvent = [&] {
    if (b.events.back().first == "file.open") b.store.newEpoch();
  };
  std::string err;
  OM_CHECK(b.loader.post(request(1, file), &err));
  b.loader.drain();
  OM_CHECK(b.names() == "file.open" && b.store.count() == 0);
}

// Three streams at the rate of the track, moved onto its timeline: the same
// samples as each file decoded whole and shifted, wherever the reading starts.
OM_TEST(core_file_stems_on_the_track) {
  Folder dir;
  struct Case {
    const char* name;
    int trackRate, stemRate, device, bits;
    int64_t late, lag;
    double seconds;
  };
  for (const Case& c : {Case{"late, resampled", 44100, 44100, 48000, 32, 1176, 1280, 13}, Case{"early, same rate", 44100, 44100, 44100, 16, -701, -701, 13},
                        Case{"another rate, on time", 48000, 44100, 48000, 16, 0, 0, 12.5}, Case{"early, resampled down", 48000, 48000, 44100, 32, -640, -588, 13},
                        Case{"too short to tell", 44100, 44100, 48000, 16, 300, 0, 5}}) {
    std::printf("  [info] %s\n", c.name);
    const analysistest::Track track = analysistest::synthesize(analysistest::club(126, 0.35, c.seconds, c.trackRate));
    const fs::path file = dir.path / "track.wav";
    writeWav(file, c.trackRate, 2, 16, track.stereo);
    const StemFolder set(dir, c.stemRate, c.bits, decodeDirectly(file, c.stemRate).stereo, c.late);

    Bench b(0, c.device);
    std::string err;
    core::TrackLoadRequest r = request(1, file);
    r.bands = r.tempo = r.key = false;
    OM_CHECK(b.loader.post(r, &err));
    OM_CHECK(b.loader.post(set.request(R"("track":1,"lag":null)"), &err));  // served after the track
    b.loader.drain();
    OM_CHECK(b.calls == "file stems ");
    OM_CHECK(b.names() == "file.open pcm.done file.wave file.done file.open file.open file.open pcm.done pcm.done pcm.done");
    const auto whole = b.store.peek(1);
    for (size_t s = 0; s < 3; s++) {
      const json::Value &open = b.events[4 + s].second, &done = b.events[7 + s].second;
      OM_CHECK(open["loadId"].asNumber(0) == static_cast<double>(2 + s) && done["loadId"].asNumber(0) == static_cast<double>(2 + s));
      if (open["lag"].asNumber(NAN) != static_cast<double>(c.lag)) std::printf("  [info] lag %.0f, expected %lld\n", open["lag"].asNumber(NAN), static_cast<long long>(c.lag));
      OM_CHECK(open["lag"].asNumber(NAN) == static_cast<double>(c.lag) && open["sampleRate"].asNumber(0) == c.device);
      OM_CHECK(open["sourceRate"].asNumber(0) == c.stemRate && open["bits"].asNumber(0) == c.bits && open["format"].asString() == "s16");
      OM_CHECK(std::fabs(open["frames"].asNumber(0) - static_cast<double>(whole->frames)) <= 2);
    }
    PcmStore page;
    set.send(page, c.device, c.lag);
    OM_CHECK(sameStems(b.store, page));

    // Loaded again (engine restart): the streams are there, the lag is known, the track is not needed.
    for (const int64_t change : {0, 1}) {
      Bench again(0, 96000);
      for (uint32_t id = 2; id <= 4; id++) {
        PcmDesc d;
        d.loadId = id;
        d.kind = PcmKind::Stem;
        d.sampleRate = c.device;
        d.frames = b.store.peek(id)->frames + change;
        OM_CHECK(again.store.begin(d) == PcmError::None);
      }
      OM_CHECK(again.loader.post(set.request((R"("begun":true,"lag":)" + std::to_string(c.lag)).c_str()), &err));
      again.loader.drain();
      if (change) {
        OM_CHECK(again.names() == "pcm.error pcm.error pcm.error" && again.event("pcm.error")["error"].asString() == "mismatch");
        OM_CHECK(again.store.count() == 0);
      } else {
        OM_CHECK(again.names() == "file.open file.open file.open pcm.done pcm.done pcm.done" && sameStems(again.store, page));
      }
    }
  }
}

// The stems may be there before their track: they wait for its middle only,
// and no longer than its stream makes progress.
OM_TEST(core_file_stems_wait_for_the_track) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(126, 0.35, 13, 48000));
  const StemFolder set(dir, 48000, 16, track.stereo, 96);
  const int64_t frames = static_cast<int64_t>(track.stereo.size() / 2);
  Bench b(0, 48000, 400);
  std::atomic<int> done{0}, failed{0};
  b.onEvent = [&] {
    if (b.events.back().first == "pcm.done") done++;
    if (b.events.back().first == "pcm.error") failed++;
  };
  PcmDesc d;
  d.loadId = 1;
  d.sampleRate = 48000;
  d.frames = frames;
  OM_CHECK(b.store.begin(d) == PcmError::None);
  auto send = [&](int64_t chunk) {
    const int64_t at = chunk * TrackBuffer::kChunkFrames;
    const int n = static_cast<int>(std::min<int64_t>(TrackBuffer::kChunkFrames, frames - at));
    std::vector<float> planar(static_cast<size_t>(n) * 2);
    for (int i = 0; i < n; i++)
      for (int c = 0; c < 2; c++) planar[static_cast<size_t>(c * n + i)] = track.stereo[static_cast<size_t>(2 * (at + i) + c)];
    OM_CHECK(b.store.write(1, at, n, 2, planar.data()) == PcmError::None);
  };
  auto wait = [](const std::atomic<int>& count, int n) {
    for (int i = 0; i < 4000 && count < n; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return count >= n;
  };
  const core::StemWindow w = core::stemWindow(frames, 48000);
  OM_CHECK(w.start > 0 && w.start + w.frames < frames);
  const int64_t first = w.start / TrackBuffer::kChunkFrames, last = (w.start + w.frames - 1) / TrackBuffer::kChunkFrames;
  OM_CHECK(first > 0 && last < (frames - 1) / TrackBuffer::kChunkFrames);
  std::string err;
  b.loader.start();
  OM_CHECK(b.loader.post(set.request(R"("track":1)"), &err));
  for (int64_t c = first; c <= last; c++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));  // (4 x 250 ms: more than the patience, but it moves)
    OM_CHECK(done == 0 && failed == 0 && b.store.count() == 1);
    send(c);
  }
  OM_CHECK(wait(done, 3) && failed == 0);
  OM_CHECK(b.events.front().second["lag"].asNumber(NAN) == 96);

  // a track that never comes
  for (uint32_t id = 2; id <= 4; id++) b.store.abort(id);
  d.loadId = 9;
  OM_CHECK(b.store.begin(d) == PcmError::None);
  OM_CHECK(b.loader.post(set.request(R"("track":9)"), &err));
  OM_CHECK(wait(failed, 3) && b.store.count() == 2);
  // and one dropped while its stems wait: they stop at once
  const auto t0 = std::chrono::steady_clock::now();
  OM_CHECK(b.loader.post(set.request(R"("track":9)"), &err));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  b.loader.cancel(4);
  b.loader.stop();
  OM_CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(390));
  OM_CHECK(failed == 3 && done == 3 && b.store.count() == 2);
}

// All three or none; a set nobody waits for any more ends without a word.
OM_TEST(core_file_stems_errors_and_cancel) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.1, 13, 48000));
  const fs::path file = dir.path / "track.wav";
  writeWav(file, 48000, 2, 16, track.stereo);
  StemFolder set(dir, 48000, 16, track.stereo, 0);
  std::string err;
  auto errorsOf = [&](uint64_t maxBytes, const char* rest) {
    Bench b(maxBytes);
    core::TrackLoadRequest r = request(1, file);
    r.bands = r.tempo = r.key = false;
    OM_CHECK(b.loader.post(r, &err));
    b.loader.drain();
    b.events.clear();
    OM_CHECK(b.loader.post(set.request(rest), &err));
    b.loader.drain();
    OM_CHECK(b.names() == "pcm.error pcm.error pcm.error" && b.store.count() == 1);
    for (size_t s = 0; s < 3; s++) OM_CHECK(b.events[s].second["loadId"].asNumber(0) == static_cast<double>(2 + s));
    return b.events[2].second["error"].asString();
  };
  const uint64_t one = static_cast<uint64_t>(track.stereo.size()) * 2;
  OM_CHECK(errorsOf(one * 7 / 2, R"("track":1)") == pcmErrorName(PcmError::OutOfMemory));  // (the third one is refused)
  OM_CHECK(errorsOf(0, R"("track":8)") == "notFound");
  OM_CHECK(errorsOf(0, R"("track":1,"begun":true)") == "notFound");
  const fs::path other = set.paths[3];
  set.paths[3] = dir.path / "missing.wav";
  OM_CHECK(errorsOf(0, R"("track":1)") == decodeErrorName(DecodeError::NotFound));
  set.paths[3] = other;
  for (const bool page : {false, true}) {
    for (const size_t at : {size_t{1}, size_t{4}}) {  // on a file.open, on a pcm.done
      Bench b;
      core::TrackLoadRequest r = request(1, file);
      r.bands = r.tempo = r.key = false;
      OM_CHECK(b.loader.post(r, &err));
      b.loader.drain();
      b.events.clear();
      b.onEvent = [&] {
        if (b.events.size() != at) return;
        if (page) {
          b.store.newEpoch();
          b.loader.reset();
        } else {
          b.loader.cancel(3);
          for (uint32_t id = 2; id <= 4; id++) b.store.abort(id);
        }
      };
      OM_CHECK(b.loader.post(set.request(R"("track":1)"), &err));
      OM_CHECK(!b.loader.post(request(3, file), &err) && err == "loadId already loading");
      b.loader.drain();
      OM_CHECK(b.events.size() == at && b.store.count() == (page ? 0u : 1u));
    }
  }

  core::StemLoadRequest r;
  OM_CHECK(core::parseStemLoad(R"({"kind":"stems","loadIds":[5,6,7],"epoch":2,"paths":["a","b","c","d"],"track":4,"lag":-12})", r, &err));
  OM_CHECK(r.loadIds[0] == 5 && r.loadIds[2] == 7 && r.epoch == 2 && r.paths[0] == "a" && r.paths[3] == "d" && r.track == 4);
  OM_CHECK(!r.begun && r.aligned && r.lag == -12);
  for (const char* bad : {"[]", "{", R"({"loadIds":[5,6],"paths":["a","b","c","d"],"track":4})", R"({"loadIds":[5,6,5],"paths":["a","b","c","d"],"track":4})",
                          R"({"loadIds":[5,6,0],"paths":["a","b","c","d"],"track":4})", R"({"loadIds":[5,6,7],"paths":["a","b","c"],"track":4})",
                          R"({"loadIds":[5,6,7],"paths":["a","b","c",""],"track":4})", R"({"loadIds":[5,6,7],"paths":["a","b","c",3],"track":4})",
                          R"({"loadIds":[5,6,7],"paths":["a","b","c","d"]})", R"({"loadIds":[5,6,7],"paths":["a","b","c","d"],"lag":3})",
                          R"({"loadIds":[5,6,7],"paths":["a","b","c","d"],"track":4,"lag":0.5})", R"({"loadIds":[5,6,7],"paths":["a","b","c","d"],"track":4,"lag":"x"})"})
    OM_CHECK(!core::parseStemLoad(bad, r, &err) && !err.empty());
  OM_CHECK(core::stemWindow(48000 * 12 - 1, 48000).frames == 0);
  OM_CHECK(core::stemLag(std::vector<float>(400000, 0.0f), std::vector<float>(400000, 0.0f), 48000) == 0);  // silence
}

// A file of several hours does not hold the next track up.
OM_TEST(core_file_two_files_at_once) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.1, 2, 48000));
  const fs::path file = dir.path / "track.wav";
  writeWav(file, 48000, 2, 16, track.stereo);
  PcmStore store;
  std::atomic<int> begun{0};
  std::atomic<bool> first{false}, second{false}, held{false};
  auto wait = [](const auto& condition) {
    for (int i = 0; i < 2000 && !condition(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return condition();
  };
  core::TrackLoader loader(store, {[] { return 48000; },
                                   [&](const char* name, json::Value v) {
                                     if (std::strcmp(name, "pcm.done") == 0) (v["loadId"].asNumber(0) == 1 ? first : second) = true;
                                   },
                                   [&](const char* route, const char*) {
                                     if (std::strcmp(route, "file") == 0 && begun++ == 0) held = wait([&] { return second.load(); });
                                   }});
  loader.start();
  std::string err;
  OM_CHECK(loader.post(request(1, file), &err));
  OM_CHECK(wait([&] { return begun == 1; }));
  OM_CHECK(loader.post(request(2, file), &err));
  OM_CHECK(wait([&] { return first.load(); }));
  OM_CHECK(held && second);  // the second was ready while the first was held
  loader.stop();
}

// Through the engine: the deck is loaded on "file.open" and plays the file
// exactly as it plays the renderer's chunks.
OM_TEST(core_file_on_a_deck) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.05, 4, 44100));
  const fs::path file = dir.path / "deck.wav";
  writeWav(file, 44100, 2, 16, track.stereo);
  const Direct direct = decodeDirectly(file, 48000);
  const char* play = R"([{"cmd":"deck.load","deck":0,"loadId":1,"grid":{"bpm":120,"beatOffset":0.05}},{"cmd":"deck.play","deck":0}])";
  std::vector<float> want(2 * 25600), got(want.size());
  const auto stereo = [](EngineOptions& o) { o.nullConfig.channels = 2; };
  {
    TestEngine t(true, stereo);
    OM_CHECK(t.started);
    const int64_t frames = static_cast<int64_t>(direct.stereo.size() / 2);
    PcmDesc d;
    d.loadId = 1;
    d.sampleRate = 48000;
    d.frames = frames;
    d.headroom = 1.0f;
    OM_CHECK(t.e->pcmBegin(d) == PcmError::None);
    for (int64_t at = 0; at < frames; at += TrackBuffer::kChunkFrames) {
      const int n = static_cast<int>(std::min<int64_t>(TrackBuffer::kChunkFrames, frames - at));
      std::vector<float> planar(static_cast<size_t>(n) * 2);
      for (int i = 0; i < n; i++)
        for (int c = 0; c < 2; c++) planar[static_cast<size_t>(c * n + i)] = direct.stereo[static_cast<size_t>(2 * (at + i) + c)];
      OM_CHECK(t.e->pcmWrite(1, at, n, 2, planar.data()) == PcmError::None);
    }
    OM_CHECK(t.e->pcmEnd(1) == PcmError::None && t.cmd(play) == CommandResult::Ok);
    t.e->render(want.data(), static_cast<int>(want.size() / 2));
  }
  TestEngine t(true, stereo);
  std::string err;
  OM_CHECK(!t.e->loadFile(R"({"loadId":1})", &err) && !err.empty());
  OM_CHECK(t.e->loadFile(R"({"loadId":1,"path":)" + quoted(utf8(file)) + "}", &err));
  t.e->pump();
  OM_CHECK(t.countEvents("file.open") == 1 && t.countEvents("pcm.done") == 1 && t.countEvents("file.done") == 1);
  OM_CHECK(t.cmd(play) == CommandResult::Ok);
  t.e->render(got.data(), static_cast<int>(got.size() / 2));
  double energy = 0;
  for (const float v : want) energy += static_cast<double>(v) * v;
  OM_CHECK(energy > 1 && std::memcmp(got.data(), want.data(), want.size() * sizeof(float)) == 0);
  TrackArrayData a;
  OM_CHECK(t.e->takeTrackArray(1, TrackArray::Top, a) && a.f32.size() == direct.wave.top.size());

  // pcm.abort and a new page reach the loader too
  OM_CHECK(t.e->loadFile(R"({"loadId":2,"path":)" + quoted(utf8(file)) + "}", &err));
  t.cmd(R"({"cmd":"pcm.abort","loadId":2})");
  OM_CHECK(t.e->loadFile(R"({"loadId":3,"path":)" + quoted(utf8(file)) + "}", &err));
  t.cmd(R"({"cmd":"hello","id":1,"reset":true,"protocol":2})");
  t.e->pump();
  OM_CHECK(t.countEvents("file.open") == 1 && t.countEvents("pcm.error") == 0);
  OM_CHECK(!t.e->takeTrackArray(1, TrackArray::Bottom, a));
}

// The two threads: a deck gets its audio while the analysis of another track
// is running, and the engine stops at once in the middle of both.
OM_TEST(core_file_threads) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.05, 6, 48000));
  const fs::path file = dir.path / "threads.wav";
  writeWav(file, 48000, 2, 16, track.stereo);
  std::atomic<bool> hold{true};
  std::atomic<int> analyses{0};
  auto t = std::make_unique<TestEngine>(false, [&](EngineOptions& o) {
    o.nullConfig.realtime = true;
    o.jobHook = [&](const char* route, const char*) {
      if (std::string(route) != "analysis") return;
      analyses++;
      for (int i = 0; hold && i < 1000; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    };
  });
  auto load = [&](int id) {
    std::string err;
    return t->e->loadFile(R"({"loadId":)" + std::to_string(id) + R"(,"path":)" + quoted(utf8(file)) + "}", &err);
  };
  auto waitFor = [](const std::function<bool()>& pred) {
    for (int i = 0; i < 1000 && !pred(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    return pred();
  };
  OM_CHECK(load(1) && load(2) && load(3));
  OM_CHECK(waitFor([&] { return t->countEvents("file.wave") == 3; }));  // the first analysis is still held
  OM_CHECK(analyses == 1 && t->countEvents("file.done") == 0);
  hold = false;
  OM_CHECK(waitFor([&] { return t->countEvents("file.done") == 3; }));
  for (int id = 4; id < 20; id++) OM_CHECK(load(id));
  waitFor([&] { return t->countEvents("file.open") > 4; });
  const auto t0 = std::chrono::steady_clock::now();
  t->e->stop();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("  [info] engine stopped in %.0f ms with loads running\n", ms);
  OM_CHECK(ms < 2000);
  t.reset();
}

// The columns of the library's little waveform, by hand.
OM_TEST(core_file_preview_columns) {
  WaveformEnvelope wave;
  BandPeaks bands;
  OM_CHECK(previewColumns(wave, bands, 4).empty());
  wave.top = {0.1f, 0.5f, 0.2f, -0.3f, 0.4f, 0.0f, 0.9f};  // three columns: slices 0-1, 2-3 and 4-6
  wave.bottom = {-0.2f, 0.1f, 0.6f, 0.4f, -0.1f, -0.8f, 0.3f};
  bands.low = {1, 1, 0, 0, 0.5f, 0, 0};
  bands.mid = {0, 1, 0, 0, 0, 0.25f, 0};
  bands.high = {0, 0, 0, 0, 1, 0, 0};
  const auto is = [](const PreviewColumn& c, float top, float bottom, int r, int g, int b) {
    return c.top == top && c.bottom == bottom && c.r == r && c.g == g && c.b == b;
  };
  std::vector<PreviewColumn> c = previewColumns(wave, bands, 3);
  OM_CHECK(c.size() == 3 && is(c[0], 0.5f, -0.2f, 255, 128, 0) && is(c[1], 0.2f, 0, 0, 0, 0) && is(c[2], 0.9f, -0.8f, 128, 64, 255));
  bands.high.resize(4);  // the slices without colours keep their height
  c = previewColumns(wave, bands, 3);
  OM_CHECK(c.size() == 3 && is(c[0], 0.5f, -0.2f, 255, 128, 0) && is(c[2], 0.9f, -0.8f, 0, 0, 0));
  wave.top = {0.1f, 0.2f};  // fewer slices than columns
  wave.bottom = {-0.1f, -0.2f};
  c = previewColumns(wave, bands, 4);
  OM_CHECK(c.size() == 4 && is(c[1], 0.1f, -0.1f, 255, 0, 0) && is(c[2], 0.2f, -0.2f, 255, 255, 0));
  OM_CHECK(previewColumns(wave, bands, 0).empty());
}

// A file analysed alone gives what the modules find at its own rate (48 kHz
// for an unusual one), whatever its format, and the grid a deck would find
// (over 30 s: a shorter grid is not refined, and moves with the rate).
OM_TEST(core_file_analysis_alone) {
  Folder dir;
  for (const int rate : {44100, 48000, 96000, 22050}) {
    const analysistest::Track track = analysistest::synthesize(analysistest::club(126, 0.35, 32, rate));
    const int at = rate == 44100 ? rate : 48000;
    std::string first;
    for (const char* name : {"alone.wav", "alone.aiff", "alone.flac"}) {
      const fs::path file = dir.path / name;
      writeTrack(file, rate, 16, track.stereo);
      const Direct direct = decodeDirectly(file, at);
      TrackAnalyzer analyzer(at);
      analyzer.appendStereo(direct.stereo.data(), direct.stereo.size() / 2);
      analyzer.finish();
      FileAnalysisRequest r;
      r.path = utf8(file);
      r.columns = 150;
      r.range = {100, 200};
      const FileAnalysis a = analyseFile(r);
      OM_CHECK(a.ok() && a.sampleRate == rate && a.channels == 2 && a.bits == 16);
      OM_CHECK(a.duration == static_cast<double>(direct.stereo.size() / 2) / at);
      const TempoResult tempo = analyzer.tempo({100, 200});
      OM_CHECK(tempo.found && a.tempo.found && a.tempo.bpm == tempo.bpm && a.tempo.beatOffset == tempo.beatOffset);
      OM_CHECK(a.tempo.beats == tempo.beats && a.tempo.barAnchor == tempo.barAnchor && a.tempo.rigid == tempo.rigid);
      const KeyResult key = analyzer.key();
      OM_CHECK(a.key.found == key.found && a.key.code == key.code && a.key.confidence == key.confidence);
      const std::vector<PreviewColumn> columns = previewColumns(direct.wave, analyzer.bands(), 150);
      OM_CHECK(columns.size() == 150 && a.preview.size() == 150);
      bool equal = true;
      for (size_t i = 0; i < 150 && i < a.preview.size(); i++) {
        const PreviewColumn &x = columns[i], &y = a.preview[i];
        equal = equal && x.top == y.top && x.bottom == y.bottom && x.r == y.r && x.g == y.g && x.b == y.b;
      }
      OM_CHECK(equal);
      if (!first.empty()) {
        OM_CHECK(fileAnalysisJson(a) == first);
        continue;
      }
      first = fileAnalysisJson(a);

      // a deck on another sound card finds the same grid
      const int device = at == 48000 ? 44100 : 48000;
      const Direct other = decodeDirectly(file, device);
      TrackAnalyzer deck(device);
      deck.appendStereo(other.stereo.data(), other.stereo.size() / 2);
      deck.finish();
      const TempoResult t = deck.tempo({100, 200});
      std::printf("  [info] %d Hz: %.3f BPM from %.4f s, on a deck at %d Hz %.3f from %.4f\n", rate, a.tempo.bpm, a.tempo.beatOffset,
                  device, t.bpm, t.beatOffset);
      OM_CHECK(a.tempo.rigid && t.rigid && t.bpm == a.tempo.bpm && std::fabs(t.beatOffset - a.tempo.beatOffset) < 0.001);
      OM_CHECK(deck.key().code == a.key.code);
    }
  }
}

// What is not asked is null, a long file is only measured, and a file that
// cannot be read says why.
OM_TEST(core_file_analysis_options_and_errors) {
  Folder dir;
  const analysistest::Track track = analysistest::synthesize(analysistest::club(120, 0.05, 6, 44100));
  const fs::path file = dir.path / u8"été.wav";
  writeWav(file, 44100, 2, 16, track.stereo);
  const std::string path = quoted(utf8(file));
  const auto collect = [](void* user, const char* json, size_t len) { static_cast<std::string*>(user)->assign(json, len); };
  const auto run = [&](const std::string& job, om_result expected = OM_OK) {
    std::string text;
    OM_CHECK(om_analyse_file(job.data(), job.size(), collect, &text) == expected);
    json::Value v;
    OM_CHECK(text.empty() ? expected != OM_OK : json::parse(text, v, nullptr));
    return v;
  };
  json::Value v = run(R"({"path":)" + path + R"(,"columns":10})");
  OM_CHECK(v["ok"].asBool(false) && v["duration"].asNumber(0) == static_cast<double>(track.stereo.size() / 2) / 44100);
  OM_CHECK(v["sampleRate"].asNumber(0) == 44100 && v["channels"].asNumber(0) == 2 && v["bits"].asNumber(0) == 16);
  OM_CHECK(v["preview"]["top"].size() == 10 && v["preview"]["bottom"].size() == 10 && v["preview"]["color"].size() == 10);
  OM_CHECK(std::fabs(v["tempo"]["bpm"].asNumber(0) - 120) < 0.5 && v["error"].isNull());
  v = run(R"({"path":)" + path + R"(,"tempo":false,"key":false,"range":null})");
  OM_CHECK(v["ok"].asBool(false) && v["preview"].isNull() && v["tempo"].isNull() && v["key"].isNull());
  v = run(R"({"path":)" + path + R"(,"columns":10,"maxSeconds":5})");
  OM_CHECK(!v["ok"].asBool(true) && v["error"].asString() == "tooLong" && v["duration"].asNumber(0) > 5.9);
  OM_CHECK(run(R"({"path":)" + path + R"(,"maxSeconds":7})")["ok"].asBool(false));

  save(dir.path / "text.mp3", {'n', 'o', 't', ' ', 'm', 'u', 's', 'i', 'c'});
  writeWav(dir.path / "empty.wav", 44100, 2, 16, {});
  for (const auto& [name, error] : {std::pair{"absent.wav", "notFound"}, std::pair{"text.mp3", "unsupported"}, std::pair{"empty.wav", "unsupported"}}) {
    v = run(R"({"path":)" + quoted(utf8(dir.path / name)) + "}");
    OM_CHECK(!v["ok"].asBool(true) && v["error"].asString() == error);
  }
  for (const char* job : {"", "[]", R"({"columns":10})", R"({"path":"a\u0000b"})", R"({"path":"a","columns":5000})", R"({"path":"a","columns":1.5})",
                          R"({"path":"a","range":[200,100]})", R"({"path":"a","maxSeconds":-1})"})
    run(job, OM_ERR_INVALID);
  OM_CHECK(om_analyse_file(nullptr, 0, collect, nullptr) == OM_ERR_INVALID && om_analyse_file("{}", 2, nullptr, nullptr) == OM_ERR_INVALID);

  FileAnalysisRequest r;
  r.path = utf8(file);
  const std::atomic<bool> cancel{true};
  const FileAnalysis cancelled = analyseFile(r, &cancel);
  OM_CHECK(cancelled.error == DecodeError::Cancelled && !cancelled.ok() && !cancelled.tempo.found);
}
