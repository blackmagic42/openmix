// OpenMix native waveform regression tests. Standalone C++17 executable.
// Independent reference based on waveform.js. Checks remain active in Release.
#include "om/waveform.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

void require(bool ok, const std::string& message) {
  if (!ok) throw std::runtime_error(message);
}

enum class Input { Interleaved, Planar, Mono };

void checkEnvelope(int sr, std::size_t n, Input input, int pps = 400, bool fine = true) {
  std::vector<float> left(n), right(n), stereo(2 * n);
  std::uint32_t seed = 7;
  auto next = [&]() {
    seed = seed * 1664525u + 1013904223u;
    return (static_cast<int>(seed >> 24) - 128) / 128.0f;
  };
  for (std::size_t i = 256; i < n; ++i) {
    left[i] = next();
    right[i] = next();
  }
  if (n) {
    // Opposite phase and a negative rounding tie: Math.round(-63.5) == -63.
    left[0] = -0.5f;
    right[0] = 0.5f;
  }
  if (n > 220) {
    left[220] = 1.25f;
    right[220] = -1.5f;
  }
  for (std::size_t i = 0; i < n; ++i) {
    stereo[2 * i] = left[i];
    stereo[2 * i + 1] = right[i];
  }

  om::WaveformEnvelopeBuilder builder(sr, pps, fine);
  if (input == Input::Interleaved) builder.reserveFrames(n + 317);
  builder.appendStereo(nullptr, 0);
  builder.appendPlanar(nullptr, nullptr, 0);
  constexpr std::array<std::size_t, 10> blocks{1, 10, 99, 1, 110, 7, 4093, 513, 65536, 23};
  for (std::size_t i = 0, k = 0; i < n; ++k) {
    const auto count = (std::min)(n - i, blocks[k % blocks.size()]);
    if (input == Input::Interleaved) {
      builder.appendStereo(stereo.data() + 2 * i, count);
    } else {
      builder.appendPlanar(left.data() + i, input == Input::Mono ? nullptr : right.data() + i, count);
    }
    i += count;
    require(builder.result().frames == i, "wrong incremental frame count");
  }

  const auto out = std::move(builder).finish();
  const double seconds = static_cast<double>(n) / sr;
  require(out.frames == n && out.sampleRate == sr && out.perSecond == pps, "wrong metadata");
  require(std::abs(out.duration() - seconds) < 1e-12, "wrong duration");

  auto compare = [&](int rate, const auto& top, const auto& bottom, auto encode) {
    const auto bins = (std::max)(std::size_t{1}, static_cast<std::size_t>(std::ceil(seconds * rate)));
    require(top.size() == bins && bottom.size() == bins, "wrong envelope length at " + std::to_string(rate));
    auto edge = [&](std::size_t b) {
      const double frame = static_cast<double>(b) * sr / rate;
      return (std::min)(n, static_cast<std::size_t>(std::floor(frame + 0.5)));
    };
    for (std::size_t b = 0; b < bins; ++b) {
      float hi = 0.0f;
      float lo = 0.0f;
      const auto end = edge(b + 1);
      for (auto i = edge(b); i < end; ++i) {
        const float r = input == Input::Mono ? left[i] : right[i];
        hi = (std::max)({hi, left[i], r});
        lo = (std::min)({lo, left[i], r});
      }
      if (top[b] != encode(hi) || bottom[b] != encode(lo)) {
        throw std::runtime_error("envelope mismatch sr=" + std::to_string(sr) +
          " pps=" + std::to_string(rate) + " bin=" + std::to_string(b) +
          " input=" + std::to_string(static_cast<int>(input)));
      }
    }
  };
  compare(pps, out.top, out.bottom, [](float x) { return x; });
  if (fine) {
    require(out.finePps == 4000, "wrong zoom resolution");
    compare(4000, out.fineTop, out.fineBottom, [](float x) {
      return std::clamp(static_cast<int>(std::floor(static_cast<double>(x) * 127 + 0.5)), -127, 127);
    });
  } else {
    require(out.finePps == 0 && out.fineTop.empty() && out.fineBottom.empty(), "unexpected zoom allocation");
  }
}

template <typename Fn>
void expectInvalid(Fn fn) {
  try { fn(); } catch (const std::invalid_argument&) { return; }
  throw std::runtime_error("invalid input accepted");
}

}  // namespace

int main() {
  try {
    for (int sr : {44100, 48000, 96000}) {
      for (Input input : {Input::Interleaved, Input::Planar, Input::Mono}) {
        checkEnvelope(sr, 25u * sr + 221, input);
        checkEnvelope(sr, sr, input);
      }
      checkEnvelope(sr, 0, Input::Mono);
      checkEnvelope(sr, 1, Input::Interleaved);
      checkEnvelope(sr, sr + 7, Input::Planar, 317, false);
      checkEnvelope(sr, sr + 37, Input::Interleaved, 317, true);
      expectInvalid([&]() { om::WaveformEnvelopeBuilder invalid(sr, sr + 1); });
      std::cout << "PASS " << sr << " Hz: stereo, mono, phase, clipping, zoom, irregular blocks, timing\n";
    }
    expectInvalid([]() { om::WaveformEnvelopeBuilder invalid(0); });
    expectInvalid([]() { om::WaveformEnvelopeBuilder invalid(48000, 0); });
    expectInvalid([]() { om::WaveformEnvelopeBuilder invalid(2000, 400, true); });
    expectInvalid([]() { om::WaveformEnvelopeBuilder b(48000); b.appendStereo(nullptr, 1); });
    expectInvalid([]() { om::WaveformEnvelopeBuilder b(48000); b.appendPlanar(nullptr, nullptr, 1); });
    std::cout << "PASS native waveform envelope regression suite\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "FAIL native waveform: " << e.what() << '\n';
    return 1;
  }
}
