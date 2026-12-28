// Most significant bit first reader over bytes in memory (owner: decoder). The
// 8 bytes after the end must be readable (ByteSource::kGuard): past the end it
// delivers zeros, and over() says so. No allocation, no exception.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(_MSC_VER)
#include <stdlib.h>
#endif

namespace om {
namespace formats {

class BitReader {
 public:
  BitReader() noexcept = default;
  BitReader(const uint8_t* data, size_t bytes) noexcept : begin_(data), p_(data), end_(data + bytes) {}

  // Bits read so far, exact even past the end.
  int64_t position() const noexcept { return (static_cast<int64_t>(p_ - begin_) + past_) * 8 - count_; }
  int64_t left() const noexcept { return static_cast<int64_t>(end_ - begin_) * 8 - position(); }
  bool over() const noexcept { return left() < 0; }

  // At least 56 bits in the cache.
  void refill() noexcept {
    cache_ |= load(p_) >> count_;
    p_ += (63 - count_) >> 3;
    count_ |= 56;
    if (p_ > end_) {
      past_ += p_ - end_;
      p_ = end_;
    }
  }
  int cached() const noexcept { return count_; }
  uint64_t cache() const noexcept { return cache_; }  // the next bits, from the top
  void drop(int n) noexcept {                         // n <= cached(), n < 64
    cache_ <<= n;
    count_ -= n;
  }

  uint32_t peek(int n) noexcept {  // 0..32
    if (count_ < n) refill();
    return static_cast<uint32_t>((cache_ >> 1) >> (63 - n));
  }
  uint32_t bits(int n) noexcept {  // 0..32
    const uint32_t v = peek(n);
    drop(n);
    return v;
  }
  int64_t signedBits(int n) noexcept {  // 1..56, two's complement
    if (count_ < n) refill();
    const int64_t v = static_cast<int64_t>(cache_) >> (64 - n);
    drop(n);
    return v;
  }
  // Zeros before the next one, which is read too; `limit` + 1 when there are more.
  uint32_t unary(uint32_t limit) noexcept {
    uint32_t zeros = 0;
    for (;;) {
      refill();
      const int n = std::countl_zero(cache_);
      if (n < count_) {
        drop(n + 1);
        zeros += static_cast<uint32_t>(n);
        return zeros <= limit ? zeros : limit + 1;
      }
      zeros += static_cast<uint32_t>(count_);
      drop(count_);
      if (zeros > limit || over()) return limit + 1;
    }
  }
  void alignToByte() noexcept {
    const int n = static_cast<int>(position() & 7);
    if (n) bits(8 - n);
  }

 private:
  static uint64_t load(const uint8_t* p) noexcept {
    uint64_t v;
    std::memcpy(&v, p, 8);
#if defined(_MSC_VER)
    return _byteswap_uint64(v);
#else
    return std::endian::native == std::endian::little ? __builtin_bswap64(v) : v;
#endif
  }

  const uint8_t* begin_ = nullptr;
  const uint8_t* p_ = nullptr;
  const uint8_t* end_ = nullptr;
  int64_t past_ = 0;  // bytes delivered after the end
  uint64_t cache_ = 0;
  int count_ = 0;
};

}  // namespace formats
}  // namespace om
