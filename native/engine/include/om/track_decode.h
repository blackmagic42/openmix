// OpenMix offline track decoder. Run on a decoder worker, never on the audio thread.
// The same stereo frames feed the PCM consumer and the waveform builder.
// The caller chooses the file reader and owns the destination and its memory budget.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "om/resampler.h"
#include "om/shadow.h"
#include "om/waveform.h"

namespace om {

struct TrackDecodeOptions {
  int targetRate = 48000;
  int perSecond = 400;
  bool fine = true;
  // Required upper bound in output frames, supplied by the destination.
  uint64_t maxFrames = 0;
  uint64_t reserveFrames = 0;  // Optional validated output length.
  // Exact output length (0 = whatever the stream holds). The resampler rounds
  // the length up and Chromium rounds it down: that last frame is dropped.
  // Any other difference is a Mismatch.
  uint64_t exactFrames = 0;
};

// Length of a track after Chromium's decodeAudioData resampled it to the
// device rate: the timeline of the saved cue points and beat grids.
inline uint64_t resampledTrackFrames(uint64_t frames, int sourceRate, int targetRate) noexcept {
  if (sourceRate == targetRate) return frames;
  const double ratio = static_cast<double>(sourceRate) / targetRate;
  return static_cast<uint64_t>(static_cast<double>(frames) / ratio);
}

struct TrackDecodeResult {
  DecodeError error = DecodeError::None;
  std::string message;
  int sourceRate = 0;
  int sourceChannels = 0;
  uint64_t sourceFrames = 0;
  uint64_t outputFrames = 0;
  WaveformEnvelope waveform;

  bool ok() const noexcept { return error == DecodeError::None; }
};

// Borrowed interleaved stereo samples, valid only during the call.
// An empty sink enables waveform-only analysis without storing the track.
// A consumer must discard its partial destination if decoding fails.
using TrackPcmSink = std::function<DecodeError(const float* stereo, std::size_t frames, uint64_t offset)>;

inline TrackDecodeResult decodeTrackStream(IAudioFileReader& reader,
                                           const TrackDecodeOptions& options,
                                           const TrackPcmSink& sink = {},
                                           const std::atomic<bool>* cancel = nullptr) {
  constexpr int64_t kInputFrames = 4096;
  TrackDecodeResult result;
  result.sourceRate = reader.sampleRate();
  result.sourceChannels = reader.sourceChannels();

  auto cancelled = [&]() noexcept {
    return cancel && cancel->load(std::memory_order_relaxed);
  };
  auto fail = [&](DecodeError error, std::string message = {}) {
    result.error = error;
    result.message = std::move(message);
    return std::move(result);
  };

  try {
    if (cancelled()) return fail(DecodeError::Cancelled);
    if (reader.error() != DecodeError::None)
      return fail(reader.error(), reader.message());
    if (result.sourceRate <= 0 || result.sourceChannels <= 0 ||
        options.targetRate <= 0 || options.perSecond <= 0 ||
        options.perSecond > options.targetRate || (options.fine && options.targetRate < 4000))
      return fail(DecodeError::Unsupported, "invalid decoder or waveform rate");
    if (options.maxFrames == 0 || options.maxFrames > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()))
      return fail(DecodeError::OutOfMemory, "invalid output frame budget");

    WaveformEnvelopeBuilder waveform(options.targetRate, options.perSecond, options.fine);
    if (options.reserveFrames && options.reserveFrames <= options.maxFrames) waveform.reserveFrames(options.reserveFrames);
    std::vector<float> input(static_cast<std::size_t>(kInputFrames) * 2);
    std::vector<float> converted;
    std::unique_ptr<Resampler> resampler;
    if (result.sourceRate != options.targetRate) {
      resampler = std::make_unique<Resampler>(result.sourceRate, options.targetRate, 2);
    }

    uint64_t dropped = 0;
    auto consume = [&](const float* data, std::size_t frames) -> DecodeError {
      if (cancelled()) return DecodeError::Cancelled;
      if (options.exactFrames && frames > options.exactFrames - result.outputFrames) {
        const auto kept = static_cast<std::size_t>(options.exactFrames - result.outputFrames);
        dropped += frames - kept;
        if (dropped > (resampler ? 1u : 0u)) return DecodeError::Mismatch;
        frames = kept;
      }
      if (!frames) return DecodeError::None;
      if (frames > options.maxFrames - result.outputFrames) return DecodeError::OutOfMemory;
      if (sink) {
        const auto error = sink(data, frames, result.outputFrames);
        if (error != DecodeError::None) return error;
      }
      waveform.appendStereo(data, frames);
      result.outputFrames += frames;
      return DecodeError::None;
    };

    for (;;) {
      if (cancelled()) return fail(DecodeError::Cancelled);
      const int64_t count = reader.read(input.data(), kInputFrames);
      if (reader.error() != DecodeError::None)
        return fail(reader.error(), reader.message());
      if (count < 0 || count > kInputFrames)
        return fail(DecodeError::Io, "invalid decoder block length");
      if (count == 0) break;
      if (static_cast<uint64_t>(count) > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)()) - result.sourceFrames)
        return fail(DecodeError::OutOfMemory, "source frame count overflow");
      result.sourceFrames += static_cast<uint64_t>(count);

      DecodeError error;
      if (resampler) {
        converted.clear();
        resampler->process(input.data(), count, converted, false);
        if (converted.size() % 2 != 0)
          return fail(DecodeError::Internal, "incomplete stereo frame");
        error = consume(converted.data(), converted.size() / 2);
      } else {
        // At matching sample rates the reader's block is consumed directly.
        error = consume(input.data(), static_cast<std::size_t>(count));
      }
      if (error != DecodeError::None) return fail(error);
    }

    if (cancelled()) return fail(DecodeError::Cancelled);
    if (!result.sourceFrames) return fail(DecodeError::Io, "empty audio stream");
    if (resampler) {
      // Flush exactly once after a successful EOF. Retain the scratch capacity.
      converted.clear();
      resampler->process(input.data(), 0, converted, true);
      if (converted.size() % 2 != 0)
        return fail(DecodeError::Internal, "incomplete stereo tail");
      const auto error = consume(converted.data(), converted.size() / 2);
      if (error != DecodeError::None) return fail(error);
      const auto expected = resampler->outputFramesFor(static_cast<int64_t>(result.sourceFrames));
      if (expected < 0 || result.outputFrames + dropped != static_cast<uint64_t>(expected))
        return fail(DecodeError::Internal, "resampler frame count mismatch");
    }
    if (options.exactFrames && result.outputFrames != options.exactFrames)
      return fail(DecodeError::Mismatch, "the stream is shorter than announced");
    if (cancelled()) return fail(DecodeError::Cancelled);
    if (waveform.result().frames != result.outputFrames)
      return fail(DecodeError::Internal, "waveform timeline mismatch");
    result.waveform = std::move(waveform).finish();
    return result;
  } catch (const std::bad_alloc&) {
    return fail(DecodeError::OutOfMemory);
  } catch (const std::length_error&) {
    return fail(DecodeError::OutOfMemory);
  } catch (const std::exception& e) {
    return fail(DecodeError::Internal, e.what());
  } catch (...) {
    return fail(DecodeError::Internal);
  }
}

}  // namespace om
