// OpenMix native waveform analysis. Run on a decoder worker, never on
// the audio callback. Both zoom levels share one pass over the source.
// Matches waveform.js signed stereo envelopes and exact-time slicing.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace om {

struct WaveformEnvelope {
  std::vector<float> top, bottom;
  std::vector<int8_t> fineTop, fineBottom;
  int perSecond = 400;
  int finePps = 0;
  int sampleRate = 0;
  uint64_t frames = 0;

  double duration() const noexcept {
    return sampleRate > 0 ? static_cast<double>(frames) / sampleRate : 0.0;
  }
};

class WaveformEnvelopeBuilder {
 private:
  // Integer accumulator for round(b * sampleRate / pointsPerSecond).
  // Boundaries are absolute and remain identical across decoder blocks.
  struct Grid {
    uint64_t rate;
    uint64_t pps;
    uint64_t step;
    uint64_t remainder;
    uint64_t carry;
    uint64_t index = 0;
    uint64_t end = 0;

    Grid(int sampleRate, int pointsPerSecond)
        : rate(sampleRate), pps(pointsPerSecond), step(0), remainder(0), carry(0) {
      if (sampleRate <= 0 || pointsPerSecond <= 0 || pointsPerSecond > sampleRate)
        throw std::invalid_argument("invalid waveform time grid");
      step = rate / pps;
      remainder = rate % pps;
      carry = pps / 2;
      advance();
    }

    void advance() noexcept {
      end += step;
      carry += remainder;
      if (carry >= pps) {
        carry -= pps;
        ++end;
      }
    }

    void seek(uint64_t frame) noexcept {
      while (end <= frame) {
        ++index;
        advance();
      }
    }

    uint64_t sizeAt(uint64_t frames) const noexcept {
      const uint64_t whole = (frames / rate) * pps;
      const uint64_t tail = ((frames % rate) * pps + rate - 1) / rate;
      return (std::max)(uint64_t{1}, whole + tail);
    }
  };

  static constexpr int kFinePps = 4000;
  Grid coarse_;
  Grid fine_;
  bool useFine_;
  WaveformEnvelope result_;

  // JavaScript Math.round rounds negative ties towards positive infinity.
  // std::lround would give the wrong lower envelope for those ties.
  static int8_t quantize(float value) noexcept {
    const double clipped = (std::max)(-1.0, (std::min)(1.0, static_cast<double>(value)));
    return static_cast<int8_t>(std::floor(clipped * 127.0 + 0.5));
  }

  template <typename T>
  static void grow(std::vector<T>& values, uint64_t count) {
    if (count > values.max_size()) throw std::length_error("waveform too large");
    const auto n = static_cast<std::size_t>(count);
    if (n > values.size()) values.resize(n, T{});
  }

  void ensureSize(uint64_t frames) {
    const auto n = coarse_.sizeAt(frames);
    grow(result_.top, n);
    grow(result_.bottom, n);
    if (useFine_) {
      const auto fineCount = fine_.sizeAt(frames);
      grow(result_.fineTop, fineCount);
      grow(result_.fineBottom, fineCount);
    }
  }

  template <std::size_t Stride>
  void consume(const float* left, const float* right, std::size_t count) {
    if (!count) return;
    if (!left || !right) throw std::invalid_argument("missing waveform PCM");
    constexpr auto maxFrames = static_cast<uint64_t>((std::numeric_limits<int64_t>::max)());
    if (count > maxFrames - result_.frames || count > (std::numeric_limits<std::size_t>::max)() / Stride)
      throw std::length_error("waveform frame count overflow");

    uint64_t pos = result_.frames;
    const uint64_t last = pos + count;
    ensureSize(last);
    std::size_t offset = 0;
    while (pos < last) {
      coarse_.seek(pos);
      uint64_t stop = (std::min)(last, coarse_.end);
      if (useFine_) {
        fine_.seek(pos);
        stop = (std::min)(stop, fine_.end);
      }

      // Preserve signed extrema independently of stereo phase. An average
      // would hide a perfectly audible opposite-phase stereo transient.
      float hi = 0.0f;
      float lo = 0.0f;
      const auto limit = offset + static_cast<std::size_t>(stop - pos) * Stride;
      for (; offset < limit; offset += Stride) {
        const float l = left[offset];
        const float r = right[offset];
        if (l > hi) hi = l;
        if (r > hi) hi = r;
        if (l < lo) lo = l;
        if (r < lo) lo = r;
      }

      const auto c = static_cast<std::size_t>(coarse_.index);
      result_.top[c] = (std::max)(result_.top[c], hi);
      result_.bottom[c] = (std::min)(result_.bottom[c], lo);
      if (useFine_) {
        const auto f = static_cast<std::size_t>(fine_.index);
        result_.fineTop[f] = (std::max)(result_.fineTop[f], quantize(hi));
        result_.fineBottom[f] = (std::min)(result_.fineBottom[f], quantize(lo));
      }
      pos = stop;
    }
    result_.frames = last;
  }

 public:
  explicit WaveformEnvelopeBuilder(int sampleRate, int perSecond = 400, bool fine = true)
      : coarse_(sampleRate, perSecond),
        fine_(sampleRate, fine ? kFinePps : perSecond),
        useFine_(fine) {
    result_.sampleRate = sampleRate;
    result_.perSecond = perSecond;
    result_.finePps = fine ? kFinePps : 0;
    ensureSize(0);
  }

  // Optional preallocation when the decoder knows the exact track length.
  void reserveFrames(uint64_t frames) {
    const auto coarseCount = coarse_.sizeAt(frames);
    const auto fineCount = useFine_ ? fine_.sizeAt(frames) : 0;
    if (coarseCount > result_.top.max_size() || fineCount > result_.fineTop.max_size())
      throw std::length_error("waveform reservation too large");
    result_.top.reserve(static_cast<std::size_t>(coarseCount));
    result_.bottom.reserve(static_cast<std::size_t>(coarseCount));
    if (useFine_) {
      result_.fineTop.reserve(static_cast<std::size_t>(fineCount));
      result_.fineBottom.reserve(static_cast<std::size_t>(fineCount));
    }
  }

  // Direct input from IAudioFileReader::read, without a deinterleaving copy.
  void appendStereo(const float* interleaved, std::size_t frames) {
    if (!frames) return;
    if (!interleaved) throw std::invalid_argument("missing stereo PCM");
    consume<2>(interleaved, interleaved + 1, frames);
  }

  // Direct input from planar PCM. A null right channel denotes mono.
  void appendPlanar(const float* left, const float* right, std::size_t frames) {
    consume<1>(left, right ? right : left, frames);
  }

  const WaveformEnvelope& result() const noexcept { return result_; }

  // Transfer ownership of the completed vectors without copying their data.
  WaveformEnvelope finish() && noexcept { return std::move(result_); }
};

}  // namespace om
