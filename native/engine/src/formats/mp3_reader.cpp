// MP3 files (owner: decoder): where their frames are, and which samples count.
//
// An encoder puts silence in front of the music, and fills its last frame after
// it. Most files say how much in a tag that takes the place of the first frame.
// The timeline of the library is the one Chromium gives a track, so the one of
// FFmpeg: what FFmpeg takes off is taken off here, in the same cases and in no
// other, or the cue points would be up to 50 ms away.
#include <algorithm>
#include <cstring>

#include "mp3.h"
#include "om/formats.h"
#include "reader_base.h"

namespace om {
namespace formats {
namespace mp3 {

namespace {

constexpr int64_t kSearch = 64 * 1024;
constexpr uint32_t kSameStream = 0xFFFE0C00;  // version, layer and rate
constexpr uint32_t kSameKind = 0xFFFE0CCF;    // and mode, and the last four bits
constexpr int kDecoderDelay = 529;            // samples, of any decoder

bool alike(const uint8_t* a, const uint8_t* b, uint32_t bits) noexcept { return ((be32(a) ^ be32(b)) & bits) == 0; }

}  // namespace

int64_t findStart(ByteSource& in, int64_t position) {
  if (!in.seek(position)) return -1;
  for (int64_t i = 0; i < kSearch && in.need(4) >= 4; i++, in.consume(1)) {
    FrameHeader h, second, third;
    if (!parseHeader(in.data(), h)) continue;
    const auto one = static_cast<size_t>(h.bytes);
    if (in.need(one + 4) < one + 4 || !parseHeader(in.data() + one, second) || !alike(in.data(), in.data() + one, kSameKind)) continue;
    // two in a row are where FFmpeg starts; the third says it is no accident
    const size_t two = one + static_cast<size_t>(second.bytes);
    if (in.need(two + 4) < two + 4) return in.tell();
    return parseHeader(in.data() + two, third) && alike(in.data(), in.data() + two, kSameStream) ? in.tell() : -1;
  }
  return -1;
}

namespace {

class Mp3Reader final : public ReaderBase {
 public:
  ByteSource& in() noexcept { return in_; }

  bool open() {
    const int64_t start = findStart(in_, readTag(id3v2Size(in_)));
    if (start < 0 || !in_.seek(start) || in_.need(4) < 4 || !parseHeader(in_.data(), first_))
      return fail(in_.failed() ? DecodeError::Io : DecodeError::Unsupported, "not an MP3 file");
    rate_ = first_.rate;
    channels_ = first_.channels;
    stride_ = kMaxFrameSamples;
    block_.resize(2 * static_cast<size_t>(stride_));
    // Nothing but the frames themselves says how many there are.
    const int64_t skip = skip_;
    FrameHeader h;
    while (find(h)) {
      total_ += ready_ - taken_;
      pass(h.bytes);
    }
    if (in_.failed()) return fail(DecodeError::Io, "read error");
    if (total_ <= 0 || !in_.seek(start)) return fail(DecodeError::Io, "no sound in the file");
    skip_ = skip;
    frame_ = 0;
    ready_ = taken_ = 0;
    return true;
  }

 private:
  // The tag that may take the place of the first frame ("Xing", "Info" or
  // "VBRI"). Returns where the sound begins.
  int64_t readTag(int64_t at) {
    uint8_t t[192] = {};
    FrameHeader h;
    if (!in_.seek(at)) return at;
    const size_t have = std::min(in_.need(sizeof(t)), sizeof(t));
    std::memcpy(t, in_.data(), have);
    if (!parseHeader(t, h)) return at;
    const auto is = [](const uint8_t* p, const char* name) { return std::memcmp(p, name, 4) == 0; };
    int64_t frames = 0, bytes = 0;
    if (const uint8_t* p = t + 4 + h.sideBytes(); is(p, "Xing") || is(p, "Info")) {
      const uint32_t flags = be32(p + 4);
      p += 8;
      if (flags & 1) frames = be32(p), p += 4;
      if (flags & 2) bytes = be32(p), p += 4;
      if (flags & 4) p += 100;
      if (flags & 8) p += 4;
      const int64_t more = in_.size() - at - 4 - bytes;
      if (bytes && more > bytes / 16) frames = 0;  // files one after the other: only the first is counted
      if (is(p, "LAME") || is(p, "Lavf") || is(p, "Lavc")) {
        const int delay = (p[21] << 4) | (p[22] >> 4), padding = ((p[22] & 15) << 8) | p[23];
        skip_ = delay + kDecoderDelay;
        if (frames) {
          last_ = frames * h.samples();
          cut_ = last_ - padding + kDecoderDelay;
        }
      }
    } else if (is(t + 36, "VBRI") && be16(t + 40) == 1) {
      bytes = be32(t + 46);
      frames = be32(t + 50);
    }
    return frames || bytes ? at + h.bytes : at;
  }

  // Goes to the next frame, and sets which of its samples count.
  //
  // After bytes that belong to no frame, FFmpeg goes on at the first header it
  // meets, of any layer. Its decoder gets that frame with these bytes in front,
  // and refuses the whole unless they are zeros. So the frame is lost, but it
  // has a number like the others.
  bool find(FrameHeader& h) {
    const int64_t samples = first_.samples();
    bool stray = false;
    lost_ = false;
    while (in_.need(4) >= 4) {
      const int bytes = frameBytes(in_.data());
      if (!bytes) {
        if (in_.data()[0]) stray = true;
        in_.consume(1);
        continue;
      }
      const int64_t from = samples * frame_++, to = from + samples;
      if (stray || !parseHeader(in_.data(), h) || h.rateIndex != first_.rateIndex) {
        pass(bytes);
        stray = false;
        lost_ = true;
        continue;
      }
      taken_ = std::min(skip_, samples);
      skip_ -= taken_;
      ready_ = samples;
      if (cut_ && to >= cut_ && from < last_) {
        const int64_t less = std::min(to - cut_, samples);
        if (less <= ready_ - taken_) ready_ -= less;
      }
      return true;
    }
    return false;
  }

  void pass(int bytes) {
    const auto n = static_cast<size_t>(bytes);
    in_.consume(std::min(in_.need(n), n));
  }

  bool next() override {
    FrameHeader h;
    if (!find(h)) return in_.failed() && fail(DecodeError::Io, "read error");
    if (lost_) decoder_.gap();
    const auto bytes = static_cast<size_t>(h.bytes);
    const size_t have = std::min(in_.need(bytes), bytes);
    if (have == bytes) {
      decoder_.decode(in_.data(), h, block_.data(), stride_);
    } else {  // the file ends in the middle of the frame
      uint8_t whole[kMaxFrameBytes + 8] = {};
      std::memcpy(whole, in_.data(), have);
      decoder_.decode(whole, h, block_.data(), stride_);
    }
    in_.consume(have);
    if (h.channels != channels_) {
      float* l = block_.data();
      float* r = l + stride_;
      if (channels_ == 2) std::copy_n(l, stride_, r);
      else for (int i = 0; i < h.samples(); i++) l[i] = 0.5f * (l[i] + r[i]);
    }
    return true;
  }

  ByteSource in_;
  Decoder decoder_;
  FrameHeader first_;
  int64_t skip_ = 0;              // samples still to leave out in front,
  int64_t cut_ = 0, last_ = 0;    // and after cut_, in the frames that begin before last_ (0 = none)
  int64_t frame_ = 0;             // number of the next one
  bool lost_ = false;             // find() passed over a frame
};

}  // namespace
}  // namespace mp3
}  // namespace formats

std::unique_ptr<IAudioFileReader> openMp3Reader(const std::string& pathUtf8, DecodeError* err, std::string* message) {
  return formats::openReader<formats::mp3::Mp3Reader>(pathUtf8, err, message);
}

}  // namespace om
