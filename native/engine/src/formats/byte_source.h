// A file read forward through a window (owner: decoder): need(n) makes the next
// n bytes contiguous in memory. The bytes after them are always readable
// (kGuard zeros after the last one read), so that a bit reader may load whole
// words. Worker threads only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "om/shadow.h"

namespace om {
namespace formats {

class ByteSource {
 public:
  static constexpr size_t kGuard = 16;

  bool open(const std::string& pathUtf8, DecodeError* err, std::string* message);
  int64_t size() const noexcept { return size_; }
  int64_t tell() const noexcept { return base_ + static_cast<int64_t>(at_); }  // file position of data()
  const uint8_t* data() const noexcept { return buffer_.data() + at_; }
  // Bytes readable at data(): at least n, unless the file ends (or fails) before.
  size_t need(size_t n);
  void consume(size_t n) noexcept;  // n <= what need() returned
  bool seek(int64_t position);
  bool failed() const noexcept { return failed_; }  // a read error, not the end of the file

 private:
  static constexpr size_t kBlock = 256 * 1024;

  std::ifstream f_;
  std::vector<uint8_t> buffer_;
  size_t at_ = 0, end_ = 0;
  int64_t base_ = 0, size_ = 0;
  bool failed_ = false;
};

// Bytes of the ID3v2 tags at the head of a file (0 = none).
int64_t id3v2Size(ByteSource& in);

inline uint16_t be16(const uint8_t* p) noexcept { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
inline uint32_t be32(const uint8_t* p) noexcept {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
inline uint64_t be64(const uint8_t* p) noexcept { return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4); }

}  // namespace formats
}  // namespace om
