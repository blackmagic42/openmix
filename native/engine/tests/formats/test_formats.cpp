// The choice of the reader, the AIFF reader, and a file decoded on request
// (OM_FORMAT_FILE) to be compared with another decoder.
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "formats_util.h"

using namespace fmts;
using om::AudioFormat;
using om::DecodeError;

namespace {

Bytes chunk(const char* id, const Bytes& body, bool bigEndian) {
  Bytes b;
  text(b, id);
  if (bigEndian) big(b, body.size(), 4); else little(b, body.size(), 4);
  append(b, body);
  if (body.size() & 1) b.push_back(0);
  return b;
}

Bytes extended(double rate) {
  int exponent = 0;
  const double m = std::frexp(rate, &exponent);  // rate = m * 2^exponent, m in [0.5, 1)
  Bytes b;
  big(b, static_cast<uint64_t>(exponent - 1 + 16383), 2);
  big(b, static_cast<uint64_t>(std::ldexp(m, 64)), 8);
  return b;
}

struct Aiff {
  int rate = 44100, channels = 2, bits = 16;
  const char* encoding = nullptr;  // AIFF-C: its 4 letters
  int64_t frames = 5000;
  bool soundFirst = false;
  uint32_t offset = 0;
};

double tone(int64_t i, int c) { return 0.7 * std::sin(0.01 * (c + 1) * static_cast<double>(i)); }

// The file, and the samples a reader must find in it (interleaved).
Bytes aiff(const Aiff& a, std::vector<double>* samples) {
  const bool isFloat = a.encoding && (a.encoding[0] == 'f' || a.encoding[0] == 'F');
  const bool isLittle = a.encoding && !std::strcmp(a.encoding, "sowt");
  const int bytes = (a.bits + 7) / 8;
  Bytes sound;
  big(sound, a.offset, 4);
  big(sound, 0, 4);
  sound.insert(sound.end(), a.offset, 0x55);
  for (int64_t i = 0; i < a.frames; i++) {
    for (int c = 0; c < a.channels; c++) {
      const double x = tone(i, c);
      if (isFloat) {
        const uint64_t v = a.bits == 32 ? std::bit_cast<uint32_t>(static_cast<float>(x)) : std::bit_cast<uint64_t>(x);
        big(sound, v, bytes);
        samples->push_back(static_cast<float>(x));
        continue;
      }
      const int64_t v = std::llround(x * std::ldexp(1.0, a.bits - 1));
      const uint64_t placed = static_cast<uint64_t>(v) << (8 * bytes - a.bits);
      if (isLittle) little(sound, placed, bytes); else big(sound, placed, bytes);
      samples->push_back(std::ldexp(static_cast<double>(v), 1 - a.bits));
    }
  }
  Bytes common;
  big(common, static_cast<uint64_t>(a.channels), 2);
  big(common, static_cast<uint64_t>(a.frames), 4);
  big(common, static_cast<uint64_t>(a.bits), 2);
  append(common, extended(a.rate));
  if (a.encoding) {
    text(common, a.encoding);
    common.insert(common.end(), {4, 'n', 'a', 'm', 'e', 0});
  }
  Bytes body;
  text(body, a.encoding ? "AIFC" : "AIFF");
  append(body, chunk("NAME", Bytes{'o', 'd', 'd'}, true));
  if (a.soundFirst) append(body, chunk("SSND", sound, true));
  append(body, chunk("COMM", common, true));
  if (!a.soundFirst) append(body, chunk("SSND", sound, true));
  append(body, chunk("ANNO", Bytes{'x'}, true));
  return chunk("FORM", body, true);
}

void checkAiff(const Aiff& a) {
  std::vector<double> want;
  const Decoded d = decode(aiff(a, &want));
  OM_CHECK(d.ok && d.rate == a.rate && d.channels == a.channels && d.bits == a.bits && d.total == a.frames);
  for (int64_t i = 0; i < a.frames; i++) {
    for (int c = 0; c < 2; c++) {
      const double w = want[static_cast<size_t>(i * a.channels + std::min(c, a.channels - 1))];
      OM_CHECK(d.samples[static_cast<size_t>(2 * i + c)] == static_cast<float>(w));
    }
  }
}

Bytes wav16(int64_t frames) {
  Bytes format, sound;
  little(format, 1, 2);
  little(format, 2, 2);
  little(format, 48000, 4);
  little(format, 48000 * 4, 4);
  little(format, 4, 2);
  little(format, 16, 2);
  for (int64_t i = 0; i < 2 * frames; i++) little(sound, static_cast<uint64_t>(i % 1000), 2);
  Bytes body;
  text(body, "WAVE");
  append(body, chunk("fmt ", format, false));
  append(body, chunk("data", sound, false));
  return chunk("RIFF", body, false);
}

}  // namespace

OM_TEST(formats_are_found_in_the_content) {
  std::vector<double> none;
  const auto is = [](const Bytes& b, AudioFormat f, const char* suffix) {
    const TempFile file(b, suffix);
    return om::detectAudioFormat(file.path) == f;
  };
  OM_CHECK(is(wav16(100), AudioFormat::Wav, ".mp3"));
  OM_CHECK(is(aiff({}, &none), AudioFormat::Aiff, ".wav"));
  Bytes flac = id3v2(100);
  text(flac, "fLaC");
  flac.insert(flac.end(), 100, 0);
  OM_CHECK(is(flac, AudioFormat::Flac, ".wav"));
  OM_CHECK(is(Bytes(5000, 0), AudioFormat::Unknown, ".wav"));
  OM_CHECK(is(Bytes(), AudioFormat::Unknown, ".flac"));
  Bytes ogg;
  text(ogg, "OggS");
  ogg.insert(ogg.end(), 5000, 0x21);
  OM_CHECK(is(ogg, AudioFormat::Unknown, ".mp3"));
  const Decoded d = decode(ogg);
  OM_CHECK(!d.ok && d.error == DecodeError::Unsupported);
  const Decoded w = decode(wav16(3000));
  OM_CHECK(w.ok && w.rate == 48000 && w.total == 3000 && w.samples[3] == 3.0f / 32768);
  DecodeError e = DecodeError::None;
  OM_CHECK(!om::openAudioReader("Z:/nowhere/at/all.flac", &e, nullptr) && e == DecodeError::NotFound);
  OM_CHECK(std::strcmp(om::audioFormatName(AudioFormat::Flac), "flac") == 0);
}

OM_TEST(aiff_every_encoding) {
  for (int bits : {8, 12, 16, 20, 24, 32}) {
    Aiff a;
    a.bits = bits;
    checkAiff(a);
  }
  for (int rate : {8000, 11025, 22050, 44100, 48000, 88200, 96000, 192000}) {
    Aiff a;
    a.rate = rate;
    a.frames = 300;
    checkAiff(a);
  }
  struct { const char* name; int bits; } encodings[] = {{"NONE", 24}, {"twos", 16}, {"sowt", 16}, {"sowt", 24}, {"in24", 24},
                                                        {"in32", 32}, {"fl32", 32}, {"FL32", 32}, {"fl64", 64}};
  for (const auto& e : encodings) {
    Aiff a;
    a.encoding = e.name;
    a.bits = e.bits;
    a.soundFirst = e.bits == 24;
    a.offset = e.bits == 32 ? 12 : 0;
    checkAiff(a);
  }
  Aiff mono;
  mono.channels = 1;
  mono.frames = 1;
  checkAiff(mono);
}

OM_TEST(aiff_cut_compressed_and_damaged) {
  std::vector<double> want;
  Aiff a;
  Bytes b = aiff(a, &want);
  b.resize(b.size() - 10 - 4 * 1000 - 3);  // (the ANNO chunk after the sound, then 1000.75 frames)
  const Decoded cut = decode(b);
  OM_CHECK(cut.ok && cut.total == a.frames - 1001);
  for (size_t i = 0; i < cut.samples.size(); i++) OM_CHECK(cut.samples[i] == static_cast<float>(want[i]));
  a.encoding = "ima4";
  want.clear();
  OM_CHECK(decode(aiff(a, &want)).error == DecodeError::Unsupported);
  a.encoding = "fl32";
  a.bits = 32;
  a.frames = 700;
  fuzz(aiff(a, &want), 300, 1);
  a.encoding = nullptr;
  a.bits = 24;
  fuzz(aiff(a, &want), 300, 2);
}

// OM_FORMAT_FILE=<file> [OM_FORMAT_OUT=<raw stereo f32>]: what the engine reads
// of a file, to compare it with another decoder, and the time it takes.
OM_TEST(formats_decode_file) {
  const std::string path = omtest::envString("OM_FORMAT_FILE"), outPath = omtest::envString("OM_FORMAT_OUT");
  if (path.empty()) OM_SKIP("OM_FORMAT_FILE not set");
  DecodeError e = DecodeError::None;
  std::string message;
  const auto t0 = std::chrono::steady_clock::now();
  const auto ms = [&t0] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
  auto r = om::openAudioReader(path, &e, &message);
  const double opened = ms();
  if (!r) {
    std::printf("{\"error\":%d,\"message\":\"%s\"}\n", static_cast<int>(e), message.c_str());
    return;
  }
  std::ofstream out;
  if (!outPath.empty()) out.open(std::filesystem::path(std::u8string(outPath.begin(), outPath.end())), std::ios::binary | std::ios::trunc);
  std::vector<float> block(2 * 65536);
  int64_t frames = 0;
  for (int64_t n; (n = r->read(block.data(), 65536)) > 0; frames += n)
    if (out.is_open()) out.write(reinterpret_cast<const char*>(block.data()), static_cast<std::streamsize>(n * 8));
  std::printf("{\"rate\":%d,\"channels\":%d,\"bits\":%d,\"total\":%lld,\"frames\":%lld,\"openMs\":%.2f,\"ms\":%.1f,\"message\":\"%s\"}\n",
              r->sampleRate(), r->sourceChannels(), r->bitsPerSample(), static_cast<long long>(r->totalFrames()),
              static_cast<long long>(frames), opened, ms(), r->message().c_str());
  OM_CHECK(r->error() == DecodeError::None);
}
