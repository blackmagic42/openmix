// OpenMix offline C++ decoder regression tests. No device or media file required.
// Checks remain active in optimized Release builds.
#include "om/track_decode.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Error = om::DecodeError;
using Samples = std::vector<float>;

void require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error(message);
}

class TestReader final : public om::IAudioFileReader {
 public:
  TestReader(const Samples& data, int rate, bool split = true)
      : data_(data), rate_(rate), split_(split) {}

  int sampleRate() const noexcept override { return rate_; }
  int sourceChannels() const noexcept override { return 2; }
  Error error() const noexcept override { return error_; }
  std::string message() const override { return error_ == Error::None ? "" : "synthetic read failure"; }

  int64_t read(float* dst, int64_t capacity) override {
    ++calls;
    if (failAfterFirst && position_ > 0) {
      error_ = Error::Io;
      return 0;
    }
    if (invalidLength) return capacity + 1;
    constexpr std::array<int64_t, 9> blocks{1, 37, 3, 509, 17, 211, 4096, 11, 1031};
    const auto remaining = static_cast<int64_t>(data_.size() / 2) - position_;
    auto count = (std::min)(capacity, remaining);
    if (split_) count = (std::min)(count, blocks[turn_++ % blocks.size()]);
    if (count <= 0) return 0;
    std::copy_n(data_.data() + 2 * position_, 2 * count, dst);
    position_ += count;
    return count;
  }

  bool failAfterFirst = false;
  bool invalidLength = false;
  int calls = 0;

 private:
  const Samples& data_;
  int rate_;
  bool split_;
  int64_t position_ = 0;
  std::size_t turn_ = 0;
  Error error_ = Error::None;
};

Samples fixture(std::size_t frames) {
  Samples data(frames * 2, 0.0f);
  uint32_t seed = 193u;
  for (std::size_t i = 0; i + 512 < frames; ++i) {
    seed = seed * 1664525u + 1013904223u;
    data[2 * i] = (static_cast<int>(seed >> 24) - 128) / 256.0f;
    seed = seed * 1664525u + 1013904223u;
    data[2 * i + 1] = (static_cast<int>(seed >> 24) - 128) / 256.0f;
  }
  if (frames) {
    data[2 * frames - 2] = 0.75f;
    data[2 * frames - 1] = -0.5f;
  }
  return data;
}

void checkDecode(int sourceRate, int targetRate, std::size_t frames, bool fine) {
  const auto input = fixture(frames);
  const uint64_t expectedFrames = (static_cast<uint64_t>(frames) * targetRate + sourceRate - 1) / sourceRate;
  om::TrackDecodeOptions options;
  options.targetRate = targetRate;
  options.perSecond = 400;
  options.fine = fine;
  options.maxFrames = expectedFrames;

  Samples delivered;
  delivered.reserve(static_cast<std::size_t>(expectedFrames) * 2);
  TestReader reader(input, sourceRate);
  const auto result = om::decodeTrackStream(reader, options,
      [&](const float* data, std::size_t n, uint64_t offset) {
        if (!data || !n || offset != delivered.size() / 2 || offset + n > expectedFrames)
          return Error::Mismatch;
        delivered.insert(delivered.end(), data, data + 2 * n);
        return Error::None;
      });
  require(result.ok(), "stream decode failed: " + result.message);
  require(result.sourceRate == sourceRate && result.sourceChannels == 2, "wrong source metadata");
  require(result.sourceFrames == frames, "wrong source frame count");
  require(result.outputFrames == expectedFrames, "wrong output frame count");
  require(delivered.size() == expectedFrames * 2, "missing or duplicated PCM frames");

  Samples reference;
  if (sourceRate == targetRate) {
    reference = input;
    require(reference == delivered, "matching-rate decode changed the PCM");
  } else {
    om::Resampler converter(sourceRate, targetRate, 2);
    converter.process(input.data(), static_cast<int64_t>(frames), reference, true);
    require(reference.size() == delivered.size(), "resampler tail length mismatch");
    for (std::size_t i = 0; i < reference.size(); ++i) {
      if (!std::isfinite(delivered[i]) || std::abs(reference[i] - delivered[i]) > 0.00001f)
        throw std::runtime_error("PCM mismatch at sample " + std::to_string(i));
    }
  }

  om::WaveformEnvelopeBuilder builder(targetRate, options.perSecond, fine);
  builder.appendStereo(delivered.data(), delivered.size() / 2);
  const auto& expected = builder.result();
  const auto& actual = result.waveform;
  require(actual.frames == expectedFrames && actual.sampleRate == targetRate, "waveform timeline mismatch");
  require(actual.perSecond == 400 && actual.finePps == (fine ? 4000 : 0), "waveform resolution mismatch");
  require(actual.top == expected.top && actual.bottom == expected.bottom, "coarse envelope differs from delivered PCM");
  require(actual.fineTop == expected.fineTop && actual.fineBottom == expected.fineBottom, "zoom envelope differs from delivered PCM");
  if (!fine) require(actual.fineTop.empty() && actual.fineBottom.empty(), "unexpected zoom allocation");

  TestReader waveformOnly(input, sourceRate, false);
  const auto analysis = om::decodeTrackStream(waveformOnly, options);
  require(analysis.ok() && analysis.outputFrames == expectedFrames, "waveform-only decode failed");
  require(analysis.waveform.top == actual.top && analysis.waveform.bottom == actual.bottom,
          "reader block size changed the waveform");
  require(analysis.waveform.fineTop == actual.fineTop && analysis.waveform.fineBottom == actual.fineBottom,
          "reader block size changed the zoom waveform");
}

void checkFailures() {
  const auto data = fixture(16391);
  om::TrackDecodeOptions options;
  options.maxFrames = 32782;

  {
    TestReader reader(data, 48000);
    std::atomic<bool> cancel{true};
    const auto r = om::decodeTrackStream(reader, options, {}, &cancel);
    require(r.error == Error::Cancelled && reader.calls == 0, "pre-cancelled job accessed the reader");
  }
  {
    TestReader reader(data, 48000);
    std::atomic<bool> cancel{false};
    int calls = 0;
    const auto r = om::decodeTrackStream(reader, options,
        [&](const float*, std::size_t, uint64_t) {
          ++calls;
          cancel.store(true, std::memory_order_relaxed);
          return Error::None;
        }, &cancel);
    require(r.error == Error::Cancelled && calls == 1, "mid-stream cancellation ignored");
    require(r.waveform.top.empty(), "cancelled waveform published");
  }
  {
    TestReader reader(data, 44100);
    reader.failAfterFirst = true;
    const auto r = om::decodeTrackStream(reader, options);
    require(r.error == Error::Io && r.message == "synthetic read failure", "read failure lost");
    require(r.waveform.top.empty(), "partial waveform published after read failure");
  }
  {
    TestReader reader(data, 48000);
    reader.invalidLength = true;
    require(om::decodeTrackStream(reader, options).error == Error::Io, "invalid block length accepted");
  }
  for (auto error : {Error::Io, Error::OutOfMemory, Error::Cancelled}) {
    TestReader reader(data, 48000);
    int calls = 0;
    const auto r = om::decodeTrackStream(reader, options,
        [&](const float*, std::size_t, uint64_t) { ++calls; return error; });
    require(r.error == error && calls == 1, "PCM consumer failure ignored");
    require(r.outputFrames == 0 && r.waveform.top.empty(), "rejected PCM counted as committed");
  }
  {
    TestReader reader(data, 48000);
    const auto r = om::decodeTrackStream(reader, options,
        [](const float*, std::size_t, uint64_t) -> Error { throw std::bad_alloc(); });
    require(r.error == Error::OutOfMemory, "allocation failure escaped decoder");
  }
  {
    const Samples empty;
    TestReader reader(empty, 48000);
    require(om::decodeTrackStream(reader, options).error == Error::Io, "empty file accepted");
  }
  {
    TestReader reader(data, 0);
    require(om::decodeTrackStream(reader, options).error == Error::Unsupported, "invalid source rate accepted");
  }
  {
    TestReader reader(data, 48000);
    auto invalid = options;
    invalid.targetRate = 0;
    require(om::decodeTrackStream(reader, invalid).error == Error::Unsupported, "invalid target rate accepted");
  }
  for (const uint64_t limit : {uint64_t{0}, uint64_t{1}, uint64_t{32781}}) {
    auto restricted = options;
    restricted.maxFrames = limit;
    TestReader reader(data, 24000);
    uint64_t received = 0;
    const auto r = om::decodeTrackStream(reader, restricted,
        [&](const float*, std::size_t count, uint64_t offset) {
          if (offset != received || offset + count > limit) return Error::Mismatch;
          received += count;
          return Error::None;
        });
    require(r.error == Error::OutOfMemory, "output frame budget not enforced");
    require(received <= limit && r.waveform.top.empty(), "oversized decode published partial results");
  }
}

// The exact length asked by the track loader: Chromium's length of the same file.
void checkExactLength() {
  const auto data = fixture(16391);
  for (const auto& rates : std::array<std::array<int, 2>, 4>{{{44100, 48000}, {48000, 44100}, {96000, 48000}, {48000, 48000}}}) {
    om::TrackDecodeOptions options;
    options.targetRate = rates[1];
    options.maxFrames = 1 << 20;
    TestReader all(data, rates[0]);
    const auto whole = om::decodeTrackStream(all, options);
    const auto frames = om::resampledTrackFrames(16391, rates[0], rates[1]);
    require(whole.ok() && whole.outputFrames - frames <= (rates[0] == rates[1] ? 0u : 1u), "unexpected Chromium length");
    for (const int64_t change : {0, 1, -1, 2, -2}) {
      auto exact = options;
      exact.exactFrames = frames + static_cast<uint64_t>(change);
      TestReader reader(data, rates[0]);
      uint64_t received = 0;
      const auto r = om::decodeTrackStream(reader, exact, [&](const float*, std::size_t count, uint64_t offset) {
        require(offset == received, "gap in the exact stream");
        received += count;
        return Error::None;
      });
      const uint64_t dropped = whole.outputFrames - exact.exactFrames;  // (wraps when longer: refused)
      if (dropped <= (rates[0] == rates[1] ? 0u : 1u)) {
        require(r.ok() && r.outputFrames == exact.exactFrames && received == exact.exactFrames, "exact length not kept");
        require(r.waveform.frames == exact.exactFrames, "waveform longer than the track");
      } else {
        require(r.error == Error::Mismatch && r.waveform.top.empty(), "wrong length accepted");
      }
    }
  }
}
}  // namespace

int main() {
  try {
    for (const auto& rates : std::array<std::array<int, 2>, 6>{{
        {44100, 48000}, {48000, 48000}, {48000, 44100},
        {96000, 48000}, {24000, 48000}, {44100, 44100}}}) {
      checkDecode(rates[0], rates[1], 16391, true);
      checkDecode(rates[0], rates[1], 4097, false);
      checkDecode(rates[0], rates[1], 1, true);
      std::cout << "PASS " << rates[0] << " -> " << rates[1]
                << " Hz, PCM, exact length, final block, waveform and zoom\n";
    }
    checkExactLength();
    std::cout << "PASS exact length of a resampled track\n";
    checkFailures();
    std::cout << "PASS decoder cancellation, memory budgets and error handling\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "FAIL native track decoder: " << e.what() << '\n';
    return 1;
  }
}
