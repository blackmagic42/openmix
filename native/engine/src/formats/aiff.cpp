// AIFF and AIFF-C reader (owner: decoder): "FORM" chunks, uncompressed PCM of
// both byte orders and floats. A truncated file keeps the frames it holds.
#include <cmath>
#include <cstring>

#include "om/formats.h"
#include "reader_base.h"

namespace om {
namespace formats {
namespace {

constexpr int64_t kBlockFrames = 4096;

// 80-bit extended float, big-endian: the way AIFF writes its sample rate.
double extended(const uint8_t* p) noexcept {
  const int exponent = ((p[0] & 0x7F) << 8) | p[1];
  const uint64_t mantissa = be64(p + 2);
  if (!mantissa || (p[0] & 0x80) || exponent == 0x7FFF) return 0;
  return std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
}

class AiffReader final : public ReaderBase {
 public:
  ByteSource& in() noexcept { return in_; }

  bool open() {
    if (in_.need(12) < 12 || std::memcmp(in_.data(), "FORM", 4) != 0)
      return fail(DecodeError::Unsupported, "not an AIFF file");
    const bool aifc = std::memcmp(in_.data() + 8, "AIFC", 4) == 0;
    if (!aifc && std::memcmp(in_.data() + 8, "AIFF", 4) != 0) return fail(DecodeError::Unsupported, "not an AIFF file");
    int64_t position = 12, sound = -1, bytes = 0;
    uint32_t announced = 0;
    bool common = false;
    while ((sound < 0 || !common) && in_.seek(position) && in_.need(26) >= 8) {
      const size_t have = in_.need(26) - 8;
      const uint8_t* c = in_.data();
      const int64_t size = be32(c + 4);
      if (std::memcmp(c, "COMM", 4) == 0) {
        if (size < 18 || have < 18) return fail(DecodeError::Io, "bad COMM chunk");
        channels_ = be16(c + 8);
        announced = be32(c + 10);
        bits_ = be16(c + 14);
        rate_ = static_cast<int>(std::lround(std::min(extended(c + 16), 2e6)));
        if (aifc && !encoding(size)) return false;
        common = true;
      } else if (std::memcmp(c, "SSND", 4) == 0) {
        if (size < 8 || have < 8) return fail(DecodeError::Io, "bad SSND chunk");
        const int64_t offset = be32(c + 8);
        sound = position + 16 + offset;
        bytes = size - 8 - offset;
      }
      position += 8 + size + (size & 1);
    }
    if (!common) return fail(DecodeError::Io, "no COMM chunk");
    if (sound < 0) return fail(DecodeError::Io, "no SSND chunk");
    if (channels_ < 1 || channels_ > 64 || rate_ < 1000 || rate_ > 1000000 || bits_ < 1 || bits_ > (float_ ? 64 : 32) ||
        (float_ && bits_ != 32 && bits_ != 64))
      return fail(DecodeError::Unsupported, "unsupported sample format");
    sample_ = (bits_ + 7) / 8;  // (a 12 or 20-bit sample is at the top of its bytes)
    frame_ = sample_ * channels_;
    const int64_t present = std::max<int64_t>(0, std::min(bytes, in_.size() - sound));
    total_ = std::min<int64_t>(announced, present / frame_);
    if (total_ <= 0 || !in_.seek(sound)) return fail(DecodeError::Io, "no sound in the file");
    block_.resize(static_cast<size_t>(kBlockFrames) * static_cast<size_t>(channels_));
    stride_ = kBlockFrames;
    return true;
  }

 private:
  bool encoding(int64_t commSize) {
    if (commSize < 22 || in_.need(30) < 30) return fail(DecodeError::Io, "bad COMM chunk");
    const uint8_t* t = in_.data() + 26;
    const auto is = [&](const char* name) { return std::memcmp(t, name, 4) == 0; };
    if (is("NONE") || is("twos")) return true;
    if (is("sowt")) little_ = true;
    else if (is("fl32") || is("FL32")) { float_ = true; bits_ = 32; }
    else if (is("fl64") || is("FL64")) { float_ = true; bits_ = 64; }
    else if (is("in24")) bits_ = 24;
    else if (is("in32")) bits_ = 32;
    else return fail(DecodeError::Unsupported, "compressed AIFF-C");
    return true;
  }

  bool next() override {
    const size_t want = static_cast<size_t>(kBlockFrames) * static_cast<size_t>(frame_);
    const auto n = static_cast<int64_t>(std::min(want, in_.need(want)) / static_cast<size_t>(frame_));
    if (in_.failed()) return fail(DecodeError::Io, "read error");
    if (n <= 0) return false;
    for (int ch = 0; ch < channels_; ch++) {
      const uint8_t* p = in_.data() + ch * sample_;
      float* dst = block_.data() + ch * stride_;
      if (float_ && bits_ == 32) {
        for (int64_t i = 0; i < n; i++, p += frame_) dst[i] = finite(std::bit_cast<float>(be32(p)));
      } else if (float_) {
        for (int64_t i = 0; i < n; i++, p += frame_) dst[i] = finite(static_cast<float>(std::bit_cast<double>(be64(p))));
      } else {
        // the bytes of a sample at the top of 32 bits, whatever their number
        for (int64_t i = 0; i < n; i++, p += frame_) {
          uint32_t v = 0;
          for (int b = 0; b < sample_; b++) v |= static_cast<uint32_t>(p[little_ ? sample_ - 1 - b : b]) << (24 - 8 * b);
          dst[i] = static_cast<float>(static_cast<int32_t>(v)) * (1.0f / 2147483648.0f);
        }
      }
    }
    in_.consume(static_cast<size_t>(n) * static_cast<size_t>(frame_));
    ready_ = n;
    return true;
  }

  static float finite(float v) noexcept { return std::isfinite(v) ? v : 0.0f; }

  ByteSource in_;
  bool float_ = false, little_ = false;
  int sample_ = 0, frame_ = 0;
};

}  // namespace
}  // namespace formats

std::unique_ptr<IAudioFileReader> openAiffReader(const std::string& pathUtf8, DecodeError* err, std::string* message) {
  return formats::openReader<formats::AiffReader>(pathUtf8, err, message);
}

}  // namespace om
