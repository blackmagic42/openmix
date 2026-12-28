// FLAC decoder (owner: decoder), written from RFC 9639. The checksums of every
// frame are verified: a damaged frame becomes silence of the same length
// instead of a burst of noise, and the music after it keeps its place.
#include <array>
#include <bit>
#include <cstring>
#include <type_traits>
#include <utility>

#include "bit_reader.h"
#include "om/formats.h"
#include "reader_base.h"

namespace om {
namespace formats {
namespace {

constexpr int kMaxOrder = 32;
constexpr size_t kMaxHeader = 16;

// CRC tables: 8-bit of the headers (x^8 + x^2 + x + 1), 16-bit of the frames
// (x^16 + x^15 + x^2 + 1) for 8 bytes at a time.
struct Crc {
  std::array<uint8_t, 256> head{};
  std::array<std::array<uint16_t, 256>, 8> frame{};
};
constexpr Crc makeCrc() {
  Crc t;
  for (unsigned i = 0; i < 256; i++) {
    unsigned a = i, b = i << 8;
    for (int k = 0; k < 8; k++) {
      a = (a & 0x80) ? (a << 1) ^ 0x07 : a << 1;
      b = (b & 0x8000) ? (b << 1) ^ 0x8005 : b << 1;
    }
    t.head[i] = static_cast<uint8_t>(a);
    t.frame[0][i] = static_cast<uint16_t>(b);
  }
  for (size_t s = 1; s < 8; s++)
    for (size_t i = 0; i < 256; i++) {
      const uint16_t v = t.frame[s - 1][i];
      t.frame[s][i] = static_cast<uint16_t>((v << 8) ^ t.frame[0][v >> 8]);
    }
  return t;
}
constexpr Crc kCrc = makeCrc();

uint8_t crc8(const uint8_t* p, size_t n) noexcept {
  uint8_t c = 0;
  while (n--) c = kCrc.head[c ^ *p++];
  return c;
}
uint16_t crc16(const uint8_t* p, size_t n) noexcept {
  const auto& t = kCrc.frame;
  uint32_t c = 0;
  for (; n >= 8; n -= 8, p += 8)
    c = t[7][(c >> 8) ^ p[0]] ^ t[6][(c & 0xFF) ^ p[1]] ^ t[5][p[2]] ^ t[4][p[3]] ^ t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
  while (n--) c = ((c << 8) & 0xFFFF) ^ t[0][(c >> 8) ^ *p++];
  return static_cast<uint16_t>(c);
}

// ---- prediction: x[order...] holds the residual on entry, the signal on return.
// Unsigned sums: a damaged stream wraps around instead of overflowing.

template <class Sum, class T, size_t... J>
void predict(T* x, int n, const int32_t* c, int shift, std::index_sequence<J...>) noexcept {
  using Signed = std::make_signed_t<Sum>;
  using Out = std::make_unsigned_t<T>;
  for (int i = static_cast<int>(sizeof...(J)); i < n; i++) {
    const T* before = x + i - 1;
    Sum sum = 0;
    ((sum += static_cast<Sum>(static_cast<Signed>(c[J])) * static_cast<Sum>(static_cast<Signed>(before[-static_cast<ptrdiff_t>(J)]))), ...);
    x[i] = static_cast<T>(static_cast<Out>(x[i]) + static_cast<Out>(static_cast<Signed>(sum) >> shift));
  }
}
template <class Sum, class T>
using Predict = void (*)(T*, int, const int32_t*, int);
template <class Sum, class T, size_t N>
void predictN(T* x, int n, const int32_t* c, int shift) noexcept {
  predict<Sum, T>(x, n, c, shift, std::make_index_sequence<N>{});
}
template <class Sum, class T, size_t... N>
constexpr std::array<Predict<Sum, T>, sizeof...(N)> predictors(std::index_sequence<N...>) noexcept {
  return {{&predictN<Sum, T, N + 1>...}};
}
template <class Sum, class T>
constexpr auto kPredict = predictors<Sum, T>(std::make_index_sequence<kMaxOrder>{});

template <class T>
void predictFixed(T* x, int n, int order) noexcept {
  using U = std::make_unsigned_t<T>;
  const auto at = [x](int i) { return static_cast<U>(x[i]); };
  switch (order) {
    case 1:
      for (int i = 1; i < n; i++) x[i] = static_cast<T>(at(i) + at(i - 1));
      break;
    case 2:
      for (int i = 2; i < n; i++) x[i] = static_cast<T>(at(i) + 2 * at(i - 1) - at(i - 2));
      break;
    case 3:
      for (int i = 3; i < n; i++) x[i] = static_cast<T>(at(i) + 3 * at(i - 1) - 3 * at(i - 2) + at(i - 3));
      break;
    case 4:
      for (int i = 4; i < n; i++) x[i] = static_cast<T>(at(i) + 4 * at(i - 1) - 6 * at(i - 2) + 4 * at(i - 3) - at(i - 4));
      break;
    default: break;
  }
}

template <class T>
bool readResidual(BitReader& in, T* x, int n, int order) noexcept {
  const uint32_t method = in.bits(2);
  if (method > 1) return false;
  const int width = method ? 5 : 4;
  const uint32_t escape = (1u << width) - 1;
  const int partitions = static_cast<int>(in.bits(4));
  const int size = n >> partitions;
  if ((size << partitions) != n || size < order) return false;
  int i = order;
  for (int p = 0; p < (1 << partitions); p++) {
    const int end = (p + 1) * size;
    const uint32_t k = in.bits(width);
    if (k == escape) {
      const int raw = static_cast<int>(in.bits(5));
      for (; i < end; i++) x[i] = raw ? static_cast<T>(in.signedBits(raw)) : T{0};
    } else {
      const uint32_t most = 0xFFFFFFFFu >> k;
      for (; i < end; i++) {
        in.refill();
        const int zeros = std::countl_zero(in.cache());
        uint32_t v;
        if (zeros + 1 + static_cast<int>(k) <= in.cached()) {
          in.drop(zeros + 1);
          v = (static_cast<uint32_t>(zeros) << k) | static_cast<uint32_t>((in.cache() >> 1) >> (63 - k));
          in.drop(static_cast<int>(k));
        } else {
          const uint32_t q = in.unary(most);
          if (q > most) return false;
          v = (q << k) | in.bits(static_cast<int>(k));
        }
        x[i] = static_cast<T>(static_cast<int32_t>((v >> 1) ^ (0u - (v & 1))));
      }
    }
    if (in.over()) return false;
  }
  return true;
}

template <class T>
bool readSubframe(BitReader& in, T* x, int n, int bits) noexcept {
  const uint32_t head = in.bits(8);
  if (head & 0x80) return false;
  const int type = static_cast<int>(head >> 1);
  int wasted = 0;
  if (head & 1) {
    wasted = static_cast<int>(in.unary(63)) + 1;
    if (wasted >= bits) return false;
    bits -= wasted;
  }
  if (type == 0) {
    std::fill_n(x, n, static_cast<T>(in.signedBits(bits)));
  } else if (type == 1) {
    for (int i = 0; i < n; i++) x[i] = static_cast<T>(in.signedBits(bits));
  } else if (type >= 8 && type <= 12) {
    const int order = type - 8;
    if (order > n) return false;
    for (int i = 0; i < order; i++) x[i] = static_cast<T>(in.signedBits(bits));
    if (!readResidual(in, x, n, order)) return false;
    predictFixed(x, n, order);
  } else if (type >= 32) {
    const int order = type - 31;
    if (order > n) return false;
    for (int i = 0; i < order; i++) x[i] = static_cast<T>(in.signedBits(bits));
    const int precision = static_cast<int>(in.bits(4)) + 1;
    const int shift = static_cast<int>(in.signedBits(5));
    if (precision == 16 || shift < 0) return false;
    int32_t c[kMaxOrder];
    for (int j = 0; j < order; j++) c[j] = static_cast<int32_t>(in.signedBits(precision));
    if (!readResidual(in, x, n, order)) return false;
    // 32-bit sums when they cannot overflow: twice as fast, and the usual case
    if constexpr (sizeof(T) == 4) {
      if (bits + precision + std::bit_width(static_cast<unsigned>(order - 1)) <= 32)
        kPredict<uint32_t, T>[static_cast<size_t>(order - 1)](x, n, c, shift);
      else
        kPredict<uint64_t, T>[static_cast<size_t>(order - 1)](x, n, c, shift);
    } else {
      kPredict<uint64_t, T>[static_cast<size_t>(order - 1)](x, n, c, shift);
    }
  } else {
    return false;
  }
  if (wasted)
    for (int i = 0; i < n; i++) x[i] = static_cast<T>(static_cast<std::make_unsigned_t<T>>(x[i]) << wasted);
  return !in.over();
}

enum Assignment { LeftSide = 8, SideRight = 9, MidSide = 10 };

struct FrameHeader {
  int frames = 0, rate = 0, channels = 0, assignment = 0, bits = 0;
  bool variable = false;
  uint64_t number = 0;  // of the frame, or of its first sample when the block size varies
  size_t bytes = 0;     // of the header, checksum included
};

class FlacReader final : public ReaderBase {
 public:
  ByteSource& in() noexcept { return in_; }

  bool open() {
    const int64_t tag = id3v2Size(in_);
    if (!in_.seek(tag) || in_.need(4) < 4 || std::memcmp(in_.data(), "fLaC", 4) != 0)
      return fail(DecodeError::Unsupported, "not a FLAC file");
    in_.consume(4);
    bool facts = false, last = false;
    int64_t announced = 0;
    while (!last) {
      if (in_.need(4) < 4) return fail(DecodeError::Io, "truncated file");
      const uint32_t head = be32(in_.data());
      last = (head >> 31) != 0;
      const int type = (head >> 24) & 0x7F;
      const int64_t size = head & 0xFFFFFF;
      if (type == 0 && !facts) {
        if (size < 34 || in_.need(4 + 34) < 4 + 34) return fail(DecodeError::Io, "bad STREAMINFO");
        const uint8_t* s = in_.data() + 4;
        minBlock_ = be16(s);
        maxBlock_ = be16(s + 2);
        const uint64_t packed = be64(s + 10);
        rate_ = static_cast<int>(packed >> 44);
        channels_ = static_cast<int>((packed >> 41) & 7) + 1;
        bits_ = static_cast<int>((packed >> 36) & 31) + 1;
        announced = static_cast<int64_t>(packed & 0xFFFFFFFFFull);
        facts = true;
      }
      if (!in_.seek(in_.tell() + 4 + size)) return fail(DecodeError::Io, "truncated file");
    }
    if (!facts || rate_ < 1000 || rate_ > 1000000 || bits_ < 4 || maxBlock_ < 16 || maxBlock_ < minBlock_)
      return fail(DecodeError::Unsupported, "unsupported stream");
    const int64_t audio = in_.tell();
    // The end of the file says more than its head: it may have been cut, or its
    // recorder never came back to write the length. Without it, no more than the
    // smallest frames (10 bytes) would hold.
    const int64_t held = framesHeld(audio, announced);
    total_ = held > 0 ? held : std::min(announced, ((in_.size() - audio) / 10 + 1) * maxBlock_);
    if (total_ <= 0) return fail(DecodeError::Io, "no sound in the file");
    return in_.seek(audio) ? true : fail(DecodeError::Io, "read error");
  }

 private:
  // A frame is never longer than its samples stored as they are; twice that
  // leaves room for a careless encoder.
  size_t longest(int frames) const noexcept {
    return kMaxHeader + 2 + static_cast<size_t>(channels_) * (static_cast<size_t>(frames) * static_cast<size_t>(bits_ + 1) / 4 + 64);
  }

  bool parse(const uint8_t* p, size_t size, FrameHeader& h) const noexcept {
    if (size < 6 || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8) return false;
    BitReader b(p + 1, std::min(size, kMaxHeader) - 1);
    h.variable = b.bits(8) & 1;
    const uint32_t block = b.bits(4), rate = b.bits(4), assignment = b.bits(4), depth = b.bits(3);
    if (b.bits(1) || !block || rate == 15 || assignment > MidSide || depth == 3) return false;
    // the number: 1 to 7 bytes, UTF-8 style
    const uint32_t first = b.bits(8);
    const int length = std::countl_one(static_cast<uint8_t>(first));
    if (length == 1 || length == 8) return false;
    h.number = length ? first & (0x7Fu >> length) : first;
    for (int i = 1; i < length; i++) {
      const uint32_t c = b.bits(8);
      if ((c & 0xC0) != 0x80) return false;
      h.number = (h.number << 6) | (c & 0x3F);
    }
    if (block == 1) h.frames = 192;
    else if (block <= 5) h.frames = 144 << block;
    else if (block <= 7) h.frames = static_cast<int>(b.bits(block == 6 ? 8 : 16)) + 1;
    else h.frames = 1 << block;
    static constexpr int kRates[12] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
    if (rate < 12) h.rate = rate ? kRates[rate] : rate_;
    else if (rate == 12) h.rate = static_cast<int>(b.bits(8)) * 1000;
    else h.rate = static_cast<int>(b.bits(16)) * (rate == 14 ? 10 : 1);
    static constexpr int kBits[8] = {0, 8, 12, 0, 16, 20, 24, 32};
    h.bits = depth ? kBits[depth] : bits_;
    h.assignment = static_cast<int>(assignment);
    h.channels = assignment < LeftSide ? static_cast<int>(assignment) + 1 : 2;
    h.bytes = static_cast<size_t>(b.position() / 8) + 2;
    if (h.bytes > size || crc8(p, h.bytes - 1) != p[h.bytes - 1]) return false;
    return h.channels == channels_ && h.bits == bits_ && h.rate == rate_;
  }

  uint64_t firstSample(const FrameHeader& h) const noexcept {
    return h.variable ? h.number : h.number * static_cast<uint64_t>(maxBlock_);
  }

  template <class T>
  size_t decodeAs(const uint8_t* p, size_t size, const FrameHeader& h, std::vector<T>& samples) {
    const auto n = static_cast<size_t>(h.frames);
    if (samples.size() < n * static_cast<size_t>(channels_)) samples.resize(n * static_cast<size_t>(channels_));
    BitReader in(p + h.bytes, size - h.bytes);
    for (int c = 0; c < channels_; c++) {
      const bool side = (c == 1 && (h.assignment == LeftSide || h.assignment == MidSide)) || (c == 0 && h.assignment == SideRight);
      if (!readSubframe(in, samples.data() + static_cast<size_t>(c) * n, h.frames, bits_ + (side ? 1 : 0))) return 0;
    }
    in.alignToByte();
    const size_t bytes = h.bytes + static_cast<size_t>(in.position() / 8);
    if (in.left() < 16 || crc16(p, bytes) != be16(p + bytes)) return 0;
    if (h.assignment >= LeftSide) {
      using U = std::make_unsigned_t<T>;
      T* a = samples.data();
      T* b = a + n;
      if (h.assignment == LeftSide) {
        for (size_t i = 0; i < n; i++) b[i] = static_cast<T>(static_cast<U>(a[i]) - static_cast<U>(b[i]));
      } else if (h.assignment == SideRight) {
        for (size_t i = 0; i < n; i++) a[i] = static_cast<T>(static_cast<U>(a[i]) + static_cast<U>(b[i]));
      } else {
        for (size_t i = 0; i < n; i++) {
          const U side = static_cast<U>(b[i]), mid = (static_cast<U>(a[i]) << 1) | (side & 1);
          a[i] = static_cast<T>(static_cast<T>(mid + side) >> 1);
          b[i] = static_cast<T>(static_cast<T>(mid - side) >> 1);
        }
      }
    }
    return bytes + 2;
  }

  // The whole frame at p: its size, 0 when it is damaged or cut.
  size_t decode(const uint8_t* p, size_t size, const FrameHeader& h) {
    return bits_ < 32 ? decodeAs(p, size, h, samples_) : decodeAs(p, size, h, wide_);
  }

  void toFloat(int frames) {
    const auto count = static_cast<size_t>(frames) * static_cast<size_t>(channels_);
    if (block_.size() < count) block_.resize(count);
    const float scale = 1.0f / static_cast<float>(int64_t{1} << (bits_ - 1));
    if (bits_ < 32)
      for (size_t i = 0; i < count; i++) block_[i] = static_cast<float>(samples_[i]) * scale;
    else
      for (size_t i = 0; i < count; i++) block_[i] = static_cast<float>(wide_[i]) * scale;
    stride_ = ready_ = frames;
  }

  // The length by the last whole frame of the file (its number is written in
  // it), 0 when the end of the file does not tell.
  int64_t framesHeld(int64_t audio, int64_t announced) {
    FrameHeader h;
    const size_t head = in_.need(kMaxHeader);
    const bool begins = parse(in_.data(), head, h);
    const uint64_t first = begins ? firstSample(h) : 0;
    const int64_t window = std::min<int64_t>(in_.size() - audio, static_cast<int64_t>(std::max<size_t>(longest(maxBlock_), 1 << 16)));
    if (!in_.seek(in_.size() - window)) return 0;
    const size_t have = in_.need(static_cast<size_t>(window));
    for (size_t i = have; i-- > 0;) {
      const uint8_t* p = in_.data() + i;
      if (p[0] != 0xFF || !parse(p, have - i, h) || !decode(p, have - i, h)) continue;
      if (!h.variable && minBlock_ != maxBlock_) return 0;  // (an old encoder: frame numbers without a fixed size)
      const uint64_t end = firstSample(h) + static_cast<uint64_t>(h.frames);
      if (end <= first || end - first >= (1ull << 40)) return 0;
      const auto held = static_cast<int64_t>(end - first);
      return begins || !announced ? held : std::min(held, announced);
    }
    return 0;
  }

  bool next() override {
    for (;;) {
      const size_t have = in_.need(kMaxHeader);
      if (in_.failed()) return fail(DecodeError::Io, "read error");
      if (have < 6) return false;
      FrameHeader h;
      if (in_.data()[0] == 0xFF && parse(in_.data(), have, h) && h.frames <= std::max(maxBlock_, 16)) {
        const uint64_t first = firstSample(h);
        // after a damaged part: silence up to the place of this frame
        if (lost_ && first > expected_ && first - expected_ < static_cast<uint64_t>(total_)) {
          const auto gap = static_cast<int>(std::min<uint64_t>(first - expected_, 65536));
          block_.assign(static_cast<size_t>(gap) * static_cast<size_t>(channels_), 0.0f);
          stride_ = ready_ = gap;
          expected_ += static_cast<uint64_t>(gap);
          return true;
        }
        const size_t size = in_.need(longest(h.frames));
        if (in_.failed()) return fail(DecodeError::Io, "read error");
        if (const size_t bytes = decode(in_.data(), size, h)) {
          in_.consume(bytes);
          toFloat(h.frames);
          expected_ = first + static_cast<uint64_t>(h.frames);
          lost_ = false;
          return true;
        }
      }
      lost_ = true;  // to the next frame that holds together
      const size_t size = in_.need(4096);
      const auto* from = in_.data() + 1;
      const void* sync = size > 1 ? std::memchr(from, 0xFF, size - 1) : nullptr;
      in_.consume(sync ? static_cast<size_t>(static_cast<const uint8_t*>(sync) - in_.data()) : size);
    }
  }

  ByteSource in_;
  int minBlock_ = 0, maxBlock_ = 0;
  std::vector<int32_t> samples_;
  std::vector<int64_t> wide_;  // 32-bit streams: their side channel needs 33
  uint64_t expected_ = 0;      // the sample after the last good frame
  bool lost_ = false;
};

}  // namespace
}  // namespace formats

std::unique_ptr<IAudioFileReader> openFlacReader(const std::string& pathUtf8, DecodeError* err, std::string* message) {
  return formats::openReader<formats::FlacReader>(pathUtf8, err, message);
}

}  // namespace om
