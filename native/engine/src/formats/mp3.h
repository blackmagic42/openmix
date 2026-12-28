// MPEG audio layer III, one frame at a time (owner: decoder): ISO/IEC 11172-3
// (MPEG-1), 13818-3 (MPEG-2) and the MPEG-2.5 extension, written from the
// standard. The file around the frames is the business of mp3_reader.cpp.
#pragma once

#include <cstddef>
#include <cstdint>

#include "v4.h"

namespace om {
namespace formats {

class ByteSource;

namespace mp3 {

struct Tables;

constexpr int kGranule = 576;                 // samples of a channel, twice in a frame of MPEG-1
constexpr int kMaxFrameSamples = 2 * kGranule;
constexpr int kMaxFrameBytes = 1441;

struct FrameHeader {
  int rateIndex = 0;  // in kRates: 0-2 MPEG-1, 3-5 MPEG-2, 6-8 MPEG-2.5
  int rate = 0, channels = 0;
  int bytes = 0;      // of the whole frame
  bool crc = false;
  bool middle = false, intensity = false;  // joint stereo: M/S, positions of the bands

  bool mpeg1() const noexcept { return rateIndex < 3; }
  int samples() const noexcept { return mpeg1() ? 2 * kGranule : kGranule; }
  int sideBytes() const noexcept { return mpeg1() ? (channels == 1 ? 17 : 32) : (channels == 1 ? 9 : 17); }
};

// The 4 bytes of a header. false for anything but layer III, and for the free
// format, whose frames do not tell their length.
bool parseHeader(const uint8_t* p, FrameHeader& h) noexcept;
// The size of the frame they announce, of any of the three layers (0 = they are
// not a header).
int frameBytes(const uint8_t* p) noexcept;

// The first frame of a file, looked for in the 64 KiB after `position`: where
// it is, or -1 (mp3_reader.cpp).
int64_t findStart(ByteSource& in, int64_t position);

class Decoder {
 public:
  Decoder();

  // One whole frame (h.bytes of them, then 8 readable ones) into h.samples()
  // samples of each channel, channel c at out + c * stride. The granules whose
  // data began in a frame that is not there are silent, and so is a frame that
  // makes no sense: false.
  bool decode(const uint8_t* frame, const FrameHeader& h, float* out, int64_t stride);
  // Bytes are missing before the next frame.
  void gap() noexcept { held_ = 0; }

 private:
  static constexpr int kReservoir = 511;  // how far back the data of a frame may begin

  struct Channel {
    V4 overlap[8][18];         // second halves of the last blocks, four subbands at once
    float history[35 * 64];    // of the synthesis: 15 slots of the past, then those of the granule
  };

  const Tables& t_;
  Channel channel_[2];
  uint8_t data_[kReservoir + kMaxFrameBytes + 16];
  int held_ = 0;  // bytes of the frames before, at the start of data_
};

}  // namespace mp3
}  // namespace formats
}  // namespace om
