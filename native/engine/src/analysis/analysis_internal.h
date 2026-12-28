// Private building blocks of the track analysis (owner: analysis), shared by
// track_analyzer.cpp, tempo.cpp and key.cpp:
//  - Pair: two doubles computed together (left and right), SSE2 on x86/x64
//    and plain C++ elsewhere, with the same results,
//  - LinearReader: the AudioBufferSourceNode of an OfflineAudioContext whose
//    rate differs from the buffer's,
//  - BiquadPair: Chromium's biquad on both channels,
//  - the inputs of the tempo detection and the key accumulator.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "om/analysis.h"
#include "om/dsp.h"

#if defined(OM_FPENV_X86)
#include <emmintrin.h>
#endif

namespace om {
namespace analysis {

// Math.round as V8 computes it (jsRound() of common.h differs for the double
// just below 0.5).
inline double roundJs(double x) noexcept {
  const double r = std::ceil(x);
  return r - 0.5 > x ? r - 1.0 : r;
}

// Vertex of the parabola through three neighboring values, in steps from the
// middle one (-0.5 .. 0.5).
inline double vertex(double y1, double y2, double y3) noexcept {
  const double den = y1 - 2 * y2 + y3;
  double d = den != 0 ? (0.5 * (y1 - y3)) / den : 0;
  if (d > 0.5) d = 0.5;
  if (d < -0.5) d = -0.5;
  return d;
}

// ---------------------------------------------------------------------------
// Two doubles, computed together
// ---------------------------------------------------------------------------
#if defined(OM_FPENV_X86)
struct Pair {
  __m128d v;
};
inline Pair pairOf(double x) noexcept { return {_mm_set1_pd(x)}; }
inline Pair loadFloats(const float* p) noexcept {
  return {_mm_cvtps_pd(_mm_castsi128_ps(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(p))))};
}
inline void storeFloats(float* p, Pair a) noexcept {
  _mm_storel_epi64(reinterpret_cast<__m128i*>(p), _mm_castps_si128(_mm_cvtpd_ps(a.v)));
}
inline Pair operator+(Pair a, Pair b) noexcept { return {_mm_add_pd(a.v, b.v)}; }
inline Pair operator-(Pair a, Pair b) noexcept { return {_mm_sub_pd(a.v, b.v)}; }
inline Pair operator*(Pair a, Pair b) noexcept { return {_mm_mul_pd(a.v, b.v)}; }
// Rounds to float and back (Chromium keeps the filter output as a float).
inline Pair toFloat(Pair a) noexcept { return {_mm_cvtps_pd(_mm_cvtpd_ps(a.v))}; }
// |0.5 L + 0.5 R| in float: the "speakers" fold of a stereo node to mono.
inline float foldAbs(Pair a) noexcept {
  const __m128 half = _mm_mul_ps(_mm_cvtpd_ps(a.v), _mm_set1_ps(0.5f));
  const __m128 sum = _mm_add_ss(half, _mm_shuffle_ps(half, half, 1));
  return _mm_cvtss_f32(_mm_and_ps(sum, _mm_castsi128_ps(_mm_set1_epi32(0x7fffffff))));
}
#else
struct Pair {
  double a, b;
};
inline Pair pairOf(double x) noexcept { return {x, x}; }
inline Pair loadFloats(const float* p) noexcept { return {p[0], p[1]}; }
inline void storeFloats(float* p, Pair a) noexcept {
  p[0] = static_cast<float>(a.a);
  p[1] = static_cast<float>(a.b);
}
inline Pair operator+(Pair a, Pair b) noexcept { return {a.a + b.a, a.b + b.b}; }
inline Pair operator-(Pair a, Pair b) noexcept { return {a.a - b.a, a.b - b.b}; }
inline Pair operator*(Pair a, Pair b) noexcept { return {a.a * b.a, a.b * b.b}; }
inline Pair toFloat(Pair a) noexcept { return {static_cast<float>(a.a), static_cast<float>(a.b)}; }
inline float foldAbs(Pair a) noexcept {
  return std::fabs(0.5f * static_cast<float>(a.a) + 0.5f * static_cast<float>(a.b));
}
#endif

// ---------------------------------------------------------------------------
// Chromium's Biquad::Process on both channels: double state, the output
// rounded to float before it feeds back. Same samples as dsp::StereoBiquad.
// ---------------------------------------------------------------------------
struct BiquadPair {
  Pair b0, b1, b2, a1, a2;
  Pair x1 = pairOf(0), x2 = pairOf(0), y1 = pairOf(0), y2 = pairOf(0);

  explicit BiquadPair(const dsp::BiquadCoeffs& c) noexcept
      : b0(pairOf(c.b0)), b1(pairOf(c.b1)), b2(pairOf(c.b2)), a1(pairOf(c.a1)), a2(pairOf(c.a2)) {}

  Pair tick(Pair in) noexcept {
    const Pair y = toFloat(b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2);
    x2 = x1;
    x1 = in;
    y2 = y1;
    y1 = y;
    return y;
  }
};

// ---------------------------------------------------------------------------
// AudioBufferSourceNode of an OfflineAudioContext that runs at another rate
// than the buffer (RenderFromBuffer, the rules of deckimpl::sampleAt checked
// against Chromium's renders): the position accumulates bufferRate /
// contextRate in double, each sample is float((1 - f) * s[i] + f * s[i + 1])
// computed in double, with no anti-aliasing; at the very end the last two
// frames are extrapolated, then the source is silent.
// ---------------------------------------------------------------------------
class LinearReader {
 public:
  LinearReader(int sourceRate, int contextRate) noexcept
      : step_(static_cast<double>(sourceRate) / static_cast<double>(contextRate)) {}

  // Output frames whose two source frames are known, at most `max`. `block`
  // holds the source frames [base, base + n), `before` the frame base - 1.
  std::size_t read(const float* block, uint64_t base, std::size_t n, const float* before, float* out,
                   std::size_t max) noexcept {
    std::size_t k = 0;
    double pos = pos_;
    const int64_t first = static_cast<int64_t>(base);
    const int64_t last = first + static_cast<int64_t>(n) - 1;  // a frame i needs i + 1 <= last
    // positions between the previous block and this one
    while (k < max) {
      const int64_t i = static_cast<int64_t>(pos);
      if (i >= first || i >= last) break;
      emit(before, block, pos - static_cast<double>(i), out + 2 * k);
      k++;
      pos += step_;
    }
    while (k < max) {
      const int64_t i = static_cast<int64_t>(pos);
      if (i < first || i >= last) break;
      const float* s = block + 2 * (i - first);
      emit(s, s + 2, pos - static_cast<double>(i), out + 2 * k);
      k++;
      pos += step_;
    }
    pos_ = pos;
    return k;
  }

  // One output frame after the last source frame arrived: `tail` holds the
  // last two source frames. Silence at the end, and for a source of a single
  // frame (Chromium has nothing to interpolate).
  void readEnd(const float tail[4], uint64_t total, float out[2]) noexcept {
    const double len = static_cast<double>(total);
    if (pos_ >= len || total < 2) {
      out[0] = out[1] = 0.0f;
      return;  // (the position no longer matters)
    }
    emit(tail, tail + 2, pos_ - (len - 2), out);
    pos_ += step_;
  }

 private:
  static void emit(const float* s1, const float* s2, double f, float* out) noexcept {
    storeFloats(out, pairOf(1.0 - f) * loadFloats(s1) + pairOf(f) * loadFloats(s2));
  }

  double pos_ = 0;
  double step_;
};

// ---------------------------------------------------------------------------
// Tempo (tempo.cpp)
// ---------------------------------------------------------------------------
constexpr int kBassRate = 8000;           // bpm.js: only the bass is kept, 8 kHz is enough
constexpr int kBassHop = 40;              // 5 ms
constexpr double kTempoMaxSec = 600.0;    // bpm.js analyzes the first 10 minutes

// Peaks of the bass (lowpass 150 Hz, highpass 35 Hz) per 5 ms slice, and the
// transients of the original signal.
TempoResult detectTempo(const std::vector<float>& bass, const TransientEnvelope& transients, const TempoRange& range,
                        const std::atomic<bool>* cancel);

// ---------------------------------------------------------------------------
// Key (key.cpp)
// ---------------------------------------------------------------------------
constexpr int kKeyRate = 8000;
constexpr double kKeyMaxSec = 900.0;  // key.js analyzes the first 15 minutes

// key.js keyFromMono() on a mono signal received in pieces: the spectrum of
// every 8192-sample frame (hop 4096) becomes 36 sub-bins and an energy; the
// frames are chosen and weighted in result(), once the length is known.
class KeyAccumulator {
 public:
  KeyAccumulator();
  ~KeyAccumulator();
  void append(const float* mono, std::size_t n);
  // `length`: samples of the whole signal (as many were appended).
  KeyResult result(uint64_t length) const;

 private:
  static constexpr int kBins36 = 36;
  struct Frame {
    double energy = 0;     // 0 = silent, left out
    float c[kBins36] = {};
  };
  struct Tables;
  static const Tables& tables();
  void analyzeFrame(const float* x);

  std::vector<float> fifo_;  // samples not consumed yet (< 8192 between calls)
  std::vector<double> re_, im_;
  std::vector<Frame> frames_;
};

}  // namespace analysis
}  // namespace om
