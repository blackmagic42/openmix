// What the readers of the engine's own decoders share (owner: decoder): facts,
// error, and the delivery of planar blocks as interleaved stereo.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "byte_source.h"
#include "om/pcm.h"
#include "om/shadow.h"

namespace om {
namespace formats {

class ReaderBase : public IAudioFileReader {
 public:
  int sampleRate() const noexcept override { return rate_; }
  int sourceChannels() const noexcept override { return channels_; }
  int64_t totalFrames() const noexcept override { return total_; }
  int bitsPerSample() const noexcept override { return bits_; }
  DecodeError error() const noexcept override { return err_; }
  std::string message() const override { return msg_; }

  // Exactly totalFrames() frames: silence for what the file does not hold.
  int64_t read(float* out, int64_t maxFrames) override {
    if (err_ != DecodeError::None || maxFrames <= 0 || !out) return 0;
    int64_t done = 0;
    while (done < maxFrames && at_ < total_) {
      if (taken_ >= ready_) {
        taken_ = ready_ = 0;
        if (!ended_ && !next()) ended_ = true;
        if (err_ != DecodeError::None) return done;
      }
      int64_t n = std::min(maxFrames - done, total_ - at_);
      if (taken_ < ready_) {
        n = std::min(n, ready_ - taken_);
        deliver(out + 2 * done, n);
        taken_ += n;
      } else if (ended_) {
        std::fill_n(out + 2 * done, static_cast<size_t>(2 * n), 0.0f);
      } else {
        continue;  // (a block without a sample)
      }
      done += n;
      at_ += n;
    }
    return done;
  }

 protected:
  // The next block: channel c in block_[c * stride_ ...], ready_ frames, the
  // first taken_ of them left out. false = no more.
  virtual bool next() = 0;

  bool fail(DecodeError e, const char* why) {
    err_ = e;
    msg_ = why;
    return false;
  }

  int rate_ = 0, channels_ = 0, bits_ = 0;
  int64_t total_ = 0;
  std::vector<float> block_;
  int64_t stride_ = 0, ready_ = 0, taken_ = 0;
  DecodeError err_ = DecodeError::None;
  std::string msg_;

 private:
  void deliver(float* out, int64_t n) {
    const float* l = block_.data() + taken_;
    const float* r = channels_ > 1 ? l + stride_ : l;
    if (channels_ > 2) {
      const auto count = static_cast<size_t>(n);
      planar_.resize(count * static_cast<size_t>(channels_ + 2));
      for (int c = 0; c < channels_; c++)
        std::copy_n(block_.data() + c * stride_ + taken_, n, planar_.data() + static_cast<size_t>(c) * count);
      float* folded = planar_.data() + static_cast<size_t>(channels_) * count;
      downmixToStereo(planar_.data(), channels_, n, folded, folded + count);
      l = folded;
      r = folded + count;
    }
    for (int64_t i = 0; i < n; i++) {
      out[2 * i] = l[i];
      out[2 * i + 1] = r[i];
    }
  }

  std::vector<float> planar_;
  int64_t at_ = 0;  // frames delivered
  bool ended_ = false;
};

// One of the open functions of om/formats.h, for a reader with a method
// open(ByteSource opened on the file).
template <class Reader>
std::unique_ptr<IAudioFileReader> openReader(const std::string& pathUtf8, DecodeError* err, std::string* message) {
  auto r = std::make_unique<Reader>();
  DecodeError e = DecodeError::None;
  std::string m;
  if (r->in().open(pathUtf8, &e, &m) && !r->open()) {
    e = r->error() == DecodeError::None ? DecodeError::Internal : r->error();
    m = r->message();
  }
  if (err) *err = e;
  if (message) *message = m;
  if (e != DecodeError::None) return nullptr;
  return r;
}

}  // namespace formats
}  // namespace om
