// Helpers of the format tests: bytes written the way the formats do, files in
// the temporary folder, a file decoded whole.
#pragma once

#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <random>
#include <string>
#include <vector>

#include "om/formats.h"
#include "om_test.h"

namespace fmts {

using Bytes = std::vector<uint8_t>;
using Rng = std::mt19937_64;

inline int64_t pick(Rng& rng, int64_t lo, int64_t hi) {  // lo..hi
  return lo + static_cast<int64_t>(rng() % static_cast<uint64_t>(hi - lo + 1));
}

inline void text(Bytes& b, const char* s) { while (*s) b.push_back(static_cast<uint8_t>(*s++)); }
inline void big(Bytes& b, uint64_t v, int bytes) { for (int i = bytes - 1; i >= 0; i--) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
inline void little(Bytes& b, uint64_t v, int bytes) { for (int i = 0; i < bytes; i++) b.push_back(static_cast<uint8_t>(v >> (8 * i))); }
inline void append(Bytes& b, const Bytes& more) { b.insert(b.end(), more.begin(), more.end()); }

// Most significant bit first.
class BitWriter {
 public:
  explicit BitWriter(Bytes& out) : out_(&out) {}
  void put(uint64_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
      if (!free_) {
        out_->push_back(0);
        free_ = 8;
      }
      free_--;
      out_->back() = static_cast<uint8_t>(out_->back() | (((v >> i) & 1) << free_));
    }
  }
  void zerosThenOne(uint64_t zeros) {
    for (; zeros >= 32; zeros -= 32) put(0, 32);
    put(1, static_cast<int>(zeros) + 1);
  }
  void align() { free_ = 0; }

 private:
  Bytes* out_;
  int free_ = 0;
};

inline Bytes id3v2(size_t body) {
  Bytes b;
  text(b, "ID3");
  b.insert(b.end(), {3, 0, 0});
  for (int shift = 21; shift >= 0; shift -= 7) b.push_back(static_cast<uint8_t>((body >> shift) & 0x7F));
  b.insert(b.end(), body, 0);
  return b;
}

struct TempFile {
  explicit TempFile(const Bytes& bytes, const char* suffix = ".bin") {
    static std::atomic<int> serial{0};
    file = std::filesystem::temp_directory_path() / ("omtest_format_" + std::to_string(++serial) + suffix);
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    const std::u8string u = file.u8string();
    path.assign(u.begin(), u.end());
  }
  ~TempFile() {
    std::error_code ec;
    std::filesystem::remove(file, ec);
  }
  TempFile(const TempFile&) = delete;
  TempFile& operator=(const TempFile&) = delete;

  std::filesystem::path file;
  std::string path;
};

struct Decoded {
  bool ok = false;
  om::DecodeError error = om::DecodeError::None;
  std::string message;
  int rate = 0, channels = 0, bits = 0;
  int64_t total = 0;
  std::vector<float> samples;  // stereo, interleaved
  int64_t frames() const { return static_cast<int64_t>(samples.size() / 2); }
};

// The whole file (`most` frames of it), read by blocks of uneven sizes. Checks
// what every reader promises: the exact number of frames, then the end; finite
// samples.
inline Decoded decode(const std::string& path, uint64_t seed = 1, int64_t most = INT64_MAX) {
  Decoded d;
  auto reader = om::openAudioReader(path, &d.error, &d.message);
  OM_CHECK((reader != nullptr) == (d.error == om::DecodeError::None));
  if (!reader) return d;
  d.rate = reader->sampleRate();
  d.channels = reader->sourceChannels();
  d.bits = reader->bitsPerSample();
  d.total = reader->totalFrames();
  OM_CHECK(d.total > 0);
  Rng rng(seed);
  while (d.frames() <= d.total && d.frames() < most) {
    const auto want = static_cast<size_t>(pick(rng, 1, 9000));
    const size_t at = d.samples.size();
    d.samples.resize(at + 2 * want);
    const int64_t n = reader->read(d.samples.data() + at, static_cast<int64_t>(want));
    OM_CHECK(n >= 0 && n <= static_cast<int64_t>(want));
    d.samples.resize(at + 2 * static_cast<size_t>(n));
    if (!n) break;
  }
  d.error = reader->error();
  d.message = reader->message();
  d.ok = d.error == om::DecodeError::None;
  if (d.ok && d.frames() < most) OM_CHECK(d.frames() == d.total);
  for (float v : d.samples) OM_CHECK(std::isfinite(v));
  return d;
}
inline Decoded decode(const Bytes& bytes, uint64_t seed = 1, int64_t most = INT64_MAX) {
  const TempFile f(bytes);
  return decode(f.path, seed, most);
}

// Random damage: the reader refuses the file, or delivers what it promised.
inline void fuzz(const Bytes& file, int rounds, uint64_t seed) {
  Rng rng(seed);
  for (int i = 0; i < rounds; i++) {
    Bytes b = file;
    switch (rng() % 4) {
      case 0: b.resize(static_cast<size_t>(pick(rng, 0, static_cast<int64_t>(b.size())))); break;
      case 1: {  // a few bytes missing
        const auto at = static_cast<size_t>(pick(rng, 0, static_cast<int64_t>(b.size()) - 1));
        const auto n = static_cast<size_t>(pick(rng, 1, 40));
        b.erase(b.begin() + static_cast<ptrdiff_t>(at), b.begin() + static_cast<ptrdiff_t>(std::min(b.size(), at + n)));
        break;
      }
      default: break;
    }
    // more often in the headers, where the damage is worth more
    for (int64_t k = b.empty() ? 0 : pick(rng, 0, 8); k > 0; k--) {
      const int64_t last = static_cast<int64_t>(b.size()) - 1;
      b[static_cast<size_t>(pick(rng, 0, rng() % 2 ? last : std::min<int64_t>(last, 80)))] = static_cast<uint8_t>(rng());
    }
    decode(b, rng(), 100000);
  }
}

}  // namespace fmts
