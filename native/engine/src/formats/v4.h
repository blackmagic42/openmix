// Four floats at once (owner: decoder): SSE2 where there is one, plain C++
// elsewhere, with the same results.
#pragma once

#include <utility>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define OM_FORMATS_SSE2 1
#include <emmintrin.h>
#else
#define OM_FORMATS_SSE2 0
#endif

namespace om {
namespace formats {

#if OM_FORMATS_SSE2

struct V4 {
  __m128 v;
  static V4 load(const float* p) noexcept { return {_mm_loadu_ps(p)}; }
  static V4 all(float x) noexcept { return {_mm_set1_ps(x)}; }
  static V4 of(float a, float b, float c, float d) noexcept { return {_mm_setr_ps(a, b, c, d)}; }
  void store(float* p) const noexcept { _mm_storeu_ps(p, v); }
};
inline V4 operator+(V4 a, V4 b) noexcept { return {_mm_add_ps(a.v, b.v)}; }
inline V4 operator-(V4 a, V4 b) noexcept { return {_mm_sub_ps(a.v, b.v)}; }
inline V4 operator*(V4 a, V4 b) noexcept { return {_mm_mul_ps(a.v, b.v)}; }
inline V4 reversed(V4 a) noexcept { return {_mm_shuffle_ps(a.v, a.v, _MM_SHUFFLE(0, 1, 2, 3))}; }
// The two first of a, the two last of b.
inline V4 halves(V4 a, V4 b) noexcept { return {_mm_shuffle_ps(a.v, b.v, _MM_SHUFFLE(3, 2, 1, 0))}; }
inline void transpose(V4& a, V4& b, V4& c, V4& d) noexcept { _MM_TRANSPOSE4_PS(a.v, b.v, c.v, d.v); }

#else

struct V4 {
  float v[4];
  static V4 load(const float* p) noexcept { return {{p[0], p[1], p[2], p[3]}}; }
  static V4 all(float x) noexcept { return {{x, x, x, x}}; }
  static V4 of(float a, float b, float c, float d) noexcept { return {{a, b, c, d}}; }
  void store(float* p) const noexcept { for (int i = 0; i < 4; i++) p[i] = v[i]; }
};
inline V4 operator+(V4 a, V4 b) noexcept { return {{a.v[0] + b.v[0], a.v[1] + b.v[1], a.v[2] + b.v[2], a.v[3] + b.v[3]}}; }
inline V4 operator-(V4 a, V4 b) noexcept { return {{a.v[0] - b.v[0], a.v[1] - b.v[1], a.v[2] - b.v[2], a.v[3] - b.v[3]}}; }
inline V4 operator*(V4 a, V4 b) noexcept { return {{a.v[0] * b.v[0], a.v[1] * b.v[1], a.v[2] * b.v[2], a.v[3] * b.v[3]}}; }
inline V4 reversed(V4 a) noexcept { return {{a.v[3], a.v[2], a.v[1], a.v[0]}}; }
inline V4 halves(V4 a, V4 b) noexcept { return {{a.v[0], a.v[1], b.v[2], b.v[3]}}; }
inline void transpose(V4& a, V4& b, V4& c, V4& d) noexcept {
  std::swap(a.v[1], b.v[0]);
  std::swap(a.v[2], c.v[0]);
  std::swap(a.v[3], d.v[0]);
  std::swap(b.v[2], c.v[1]);
  std::swap(b.v[3], d.v[1]);
  std::swap(c.v[3], d.v[2]);
}

#endif

}  // namespace formats
}  // namespace om
