// MPEG audio layer III, one frame at a time (owner: decoder): see mp3.h.
#include "mp3.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <numbers>
#include <vector>

#include "bit_reader.h"
#include "byte_source.h"
#include "mp3_tables.h"

namespace om {
namespace formats {
namespace mp3 {

namespace {

constexpr int kFirstBits = 9;           // of a code word, looked up at once
constexpr int kLowestGain = -400;       // in quarters of a power of two
constexpr uint8_t kNoPosition = 0xFF;
constexpr float kHalfRoot = 0.70710678118654752f;

enum Block : int { kLong = 0, kStart = 1, kShort = 2, kStop = 3 };

// The scale factor bands of a granule in the order of the file: the long ones,
// then each short one three times, once per window.
struct Bands {
  int longs = 0, count = 0;
  uint16_t edge[40] = {};  // first line of each, and the end of the last
};

struct PairTable {
  const uint16_t* first = nullptr;  // nullptr = no code, zeros
  int more = 0;                     // bits of the longest word after kFirstBits
  int linbits = 0;
};

struct Turn {
  V4 c, s;
};

}  // namespace

struct Tables {
  Tables();

  PairTable pairs[32];
  uint16_t quads[2][64];
  float power[15 + 8192];            // x^(4/3)
  float gain[60 - kLowestGain];      // 2^(q/4), from kLowestGain
  float pan1[7][2], pan2[2][32][2];  // left and right by position: MPEG-1, MPEG-2 by intensity_scale
  float aliasC[8], aliasS[8];
  V4 window[4][36], shortWindow[12];
  Turn longTurn[9], shortTurn[3];
  Turn turn[15];                     // of dct4<N>, from N / 2 - 1
  float synthesis[512];
  Bands bands[9][3];                 // by rate: long, short, mixed

 private:
  std::vector<uint16_t> words_[15];
};

namespace {

// Each word fills the entries it begins; the ones longer than kFirstBits go to
// a second level, 0x8000 | its number.
std::vector<uint16_t> lookup(const PairCode& code, int& more) {
  int longest = 0;
  for (int i = 0; i < code.count; i++) longest = std::max(longest, code.words[i] >> 8);
  more = std::max(0, longest - kFirstBits);
  std::vector<uint16_t> t(size_t{1} << kFirstBits);
  uint32_t at = 0;  // the code word, over kFirstBits + more bits
  for (int i = 0; i < code.count; i++) {
    const uint16_t w = code.words[i];
    const int length = w >> 8;
    const uint32_t span = 1u << (kFirstBits + more - length);
    if (length <= kFirstBits) {
      std::fill_n(t.begin() + (at >> more), span >> more, w);
    } else {
      if (!t[at >> more]) {
        t[at >> more] = static_cast<uint16_t>(0x8000 | ((t.size() - (size_t{1} << kFirstBits)) >> more));
        t.resize(t.size() + (size_t{1} << more));
      }
      const size_t second = (size_t{1} << kFirstBits) + (static_cast<size_t>(t[at >> more] & 0x7FFF) << more);
      std::fill_n(t.begin() + static_cast<ptrdiff_t>(second + (at & ((1u << more) - 1))), span, w);
    }
    at += span;
  }
  return t;
}

}  // namespace

Tables::Tables() {
  constexpr double pi = std::numbers::pi;
  int codes = 0;
  for (int i = 0; i < 32; i++) {
    const PairCode& code = kPairCodes[i];
    if (!code.words) continue;
    pairs[i].linbits = code.linbits;
    if (i && kPairCodes[i - 1].words == code.words) {
      pairs[i].first = pairs[i - 1].first;
      pairs[i].more = pairs[i - 1].more;
      continue;
    }
    words_[codes] = lookup(code, pairs[i].more);
    pairs[i].first = words_[codes++].data();
  }
  for (int i = 0; i < 2; i++) {
    int at = 0;
    for (const uint16_t w : i ? kQuadsB : kQuadsA) {
      std::fill_n(quads[i] + at, 64 >> (w >> 8), w);
      at += 64 >> (w >> 8);
    }
  }
  for (int i = 0; i < static_cast<int>(std::size(power)); i++) power[i] = static_cast<float>(i * std::cbrt(static_cast<double>(i)));
  for (int i = 0; i < static_cast<int>(std::size(gain)); i++) gain[i] = static_cast<float>(std::exp2((i + kLowestGain) / 4.0));
  for (int i = 0; i < 7; i++) {
    const double l = std::sin(i * pi / 12), r = i == 6 ? 0.0 : std::cos(i * pi / 12);
    pan1[i][0] = static_cast<float>(l / (l + r));
    pan1[i][1] = static_cast<float>(r / (l + r));
  }
  for (int scale = 0; scale < 2; scale++) {
    for (int i = 0; i < 32; i++) {
      const auto less = static_cast<float>(std::exp2(-(scale + 1) * ((i + 1) / 2) / 4.0));
      pan2[scale][i][0] = (i & 1) ? less : 1.0f;
      pan2[scale][i][1] = (i & 1) ? 1.0f : less;
    }
  }
  for (int i = 0; i < 8; i++) {
    aliasC[i] = static_cast<float>(1 / std::sqrt(1 + kAlias[i] * kAlias[i]));
    aliasS[i] = static_cast<float>(kAlias[i] / std::sqrt(1 + kAlias[i] * kAlias[i]));
  }
  for (int i = 0; i < 36; i++) {
    const double wide = std::sin(pi / 36 * (i + 0.5));
    window[kLong][i] = window[kShort][i] = V4::all(static_cast<float>(wide));
    window[kStart][i] = V4::all(static_cast<float>(i < 18 ? wide : i < 24 ? 1 : i < 30 ? std::sin(pi / 12 * (i - 18 + 0.5)) : 0));
    window[kStop][i] = V4::all(static_cast<float>(i < 6 ? 0 : i < 12 ? std::sin(pi / 12 * (i - 6 + 0.5)) : i < 18 ? 1 : wide));
  }
  for (int i = 0; i < 12; i++) shortWindow[i] = V4::all(static_cast<float>(std::sin(pi / 12 * (i + 0.5))));
  const auto turnBy = [](double angle) {
    return Turn{V4::all(static_cast<float>(std::cos(angle))), V4::all(static_cast<float>(std::sin(angle)))};
  };
  for (int n = 0; n < 9; n++) longTurn[n] = turnBy(pi * (2 * n + 1) / 72);
  for (int n = 0; n < 3; n++) shortTurn[n] = turnBy(pi * (2 * n + 1) / 24);
  for (int half = 1; half <= 8; half *= 2)
    for (int k = 0; k < half; k++) turn[half - 1 + k] = turnBy(pi * (2 * k + 1) / (8 * half));
  for (int i = 0; i < 512; i++) {
    const int d = i <= 256 ? kWindow[i] : (i & 63) ? -kWindow[512 - i] : kWindow[512 - i];
    synthesis[i] = static_cast<float>(d / 65536.0);
  }
  for (int rate = 0; rate < 9; rate++) {
    for (int kind = 0; kind < 3; kind++) {
      Bands& b = bands[rate][kind];
      b.longs = kind == 0 ? 22 : kind == 1 ? 0 : rate < 3 ? 8 : 6;
      std::copy_n(kLongBands[rate], b.longs + 1, b.edge);
      b.count = b.longs;
      if (kind == 0) continue;
      for (int band = kind == 1 ? 0 : 3; band < 13; band++) {
        const int from = kShortBands[rate][band], width = kShortBands[rate][band + 1] - from;
        for (int w = 0; w < 3; w++) b.edge[b.count++] = static_cast<uint16_t>(3 * from + w * width);
      }
      b.edge[b.count] = kGranule;
    }
  }
}

namespace {

const Tables& tables() {
  static const Tables t;
  return t;
}

// What the side information says of a granule of one channel.
struct Granule {
  int bits = 0;        // of its scale factors and of its spectrum
  int bigValues = 0;   // pairs
  int gain = 0;
  int scaleCompress = 0;
  int block = kLong;
  bool mixed = false;  // the two lowest subbands are long all the same
  int table[3] = {};
  int windowGain[3] = {};
  int regionEnd[3] = {};
  bool preflag = false;
  int scaleShift = 1;
  int quadTable = 0;

  const Bands* bands = nullptr;
  uint8_t scale[40] = {};     // one per band, or the position of intensity stereo
  uint8_t position[40] = {};  // the same for the right channel, kNoPosition where it is none
  int lines = 0;              // those that follow are zeros
};

// false when it cannot be the one of a frame.
bool readSide(const Tables& t, BitReader& r, const FrameHeader& h, Granule (&g)[2][2], int& back, uint32_t (&shared)[2]) {
  const bool mpeg1 = h.mpeg1();
  back = static_cast<int>(r.bits(mpeg1 ? 9 : 8));
  r.bits(mpeg1 ? (h.channels == 1 ? 5 : 3) : h.channels);  // private
  for (int c = 0; c < h.channels; c++) shared[c] = mpeg1 ? r.bits(4) : 0;
  for (int i = 0; i < h.samples() / kGranule; i++) {
    for (int c = 0; c < h.channels; c++) {
      Granule& a = g[i][c];
      a.bits = static_cast<int>(r.bits(12));
      a.bigValues = static_cast<int>(r.bits(9));
      a.gain = static_cast<int>(r.bits(8)) - 210;
      a.scaleCompress = static_cast<int>(r.bits(mpeg1 ? 4 : 9));
      if (a.bigValues > kGranule / 2) return false;
      a.regionEnd[2] = kGranule;
      if (r.bits(1)) {  // another window than the long one
        a.block = static_cast<int>(r.bits(2));
        if (a.block == kLong) return false;
        a.mixed = r.bits(1) != 0;
        for (int k = 0; k < 2; k++) a.table[k] = static_cast<int>(r.bits(5));
        for (int& w : a.windowGain) w = static_cast<int>(r.bits(3));
        a.regionEnd[0] = a.block == kShort ? 3 * kShortBands[h.rateIndex][3] : kLongBands[h.rateIndex][8];
        a.regionEnd[1] = kGranule;
      } else {
        for (int& k : a.table) k = static_cast<int>(r.bits(5));
        const int first = static_cast<int>(r.bits(4)) + 1;
        const int second = first + static_cast<int>(r.bits(3)) + 1;
        a.regionEnd[0] = kLongBands[h.rateIndex][first];
        a.regionEnd[1] = kLongBands[h.rateIndex][std::min(second, 22)];
      }
      a.preflag = mpeg1 && r.bits(1);
      a.scaleShift = r.bits(1) ? 2 : 1;
      a.quadTable = static_cast<int>(r.bits(1));
      a.bands = &t.bands[h.rateIndex][a.block != kShort ? 0 : a.mixed ? 2 : 1];
    }
  }
  return true;
}

// Scale factors, MPEG-1. `before` = the first granule, whose factors the second
// one may share by groups.
void readScale1(BitReader& r, Granule& g, const Granule* before, uint32_t shared) {
  const uint8_t* length = kScaleBits[g.scaleCompress];
  const auto read = [&](int from, int to, int bits) {
    for (int i = from; i < to; i++) {
      g.scale[i] = static_cast<uint8_t>(r.bits(bits));
      g.position[i] = g.scale[i] < 7 ? g.scale[i] : kNoPosition;
    }
  };
  if (g.block == kShort) {
    const int low = g.mixed ? 17 : 18;
    read(0, low, length[0]);
    read(low, low + 18, length[1]);
    return;
  }
  constexpr int kGroups[5] = {0, 6, 11, 16, 21};
  for (int i = 0; i < 4; i++) {
    if (before && (shared & (8u >> i))) {
      std::copy(before->scale + kGroups[i], before->scale + kGroups[i + 1], g.scale + kGroups[i]);
      std::copy(before->position + kGroups[i], before->position + kGroups[i + 1], g.position + kGroups[i]);
    } else {
      read(kGroups[i], kGroups[i + 1], length[i / 2]);
    }
  }
}

// Scale factors, MPEG-2: four groups, their sizes and their bits packed in
// scalefac_compress.
void readScale2(BitReader& r, Granule& g, bool positions) {
  int v = positions ? g.scaleCompress >> 1 : g.scaleCompress;
  int cut = 0, length[4] = {};
  const auto unpack = [&](int second, int third, int fourth) {
    length[3] = v % fourth;
    v /= fourth;
    length[2] = v % third;
    v /= third;
    length[1] = v % second;
    length[0] = v / second;
  };
  if (positions) {
    cut = v < 180 ? 3 : v < 244 ? 4 : 5;
    v -= v < 180 ? 0 : v < 244 ? 180 : 244;
    if (cut == 3) unpack(6, 6, 1);
    else if (cut == 4) unpack(4, 4, 1);
    else unpack(3, 1, 1);
  } else {
    cut = v < 400 ? 0 : v < 500 ? 1 : 2;
    v -= v < 400 ? 0 : v < 500 ? 400 : 500;
    if (cut == 0) unpack(5, 4, 4);
    else if (cut == 1) unpack(5, 4, 1);
    else unpack(3, 1, 1);
    g.preflag = cut == 2;
  }
  const uint8_t* size = kScaleGroups[cut][g.block != kShort ? 0 : g.mixed ? 2 : 1];
  for (int group = 0, i = 0; group < 4; group++) {
    const int bits = length[group], most = bits ? (1 << bits) - 1 : -1;
    for (int k = 0; k < size[group]; k++, i++) {
      const int s = static_cast<int>(r.bits(bits));
      g.scale[i] = static_cast<uint8_t>(s);
      g.position[i] = s == most ? kNoPosition : static_cast<uint8_t>(s);
    }
  }
}

// The spectrum as it was quantised: x^(4/3), with its sign. `x` holds zeros.
// Returns the number of lines that may be anything else.
int readSpectrum(const Tables& t, BitReader& r, int64_t end, const Granule& g, float* x) {
  const auto value = [&](uint32_t v) {  // its sign follows, zero has none
    const uint32_t sign = static_cast<uint32_t>(r.cache() >> 63) << 31;
    r.drop(v != 0);
    return std::bit_cast<float>(std::bit_cast<uint32_t>(t.power[v]) ^ sign);
  };
  int at = 0;
  for (int region = 0; region < 3; region++) {
    const int to = std::min(2 * g.bigValues, g.regionEnd[region]);
    const PairTable& code = t.pairs[g.table[region]];
    if (!code.first) {
      at = std::max(at, to);
      continue;
    }
    for (; at < to; at += 2) {
      if (r.position() >= end) return at;
      r.refill();  // (47 bits at most: a word of 19, twice 13 linbits and a sign)
      uint32_t w = code.first[r.cache() >> (64 - kFirstBits)];
      if (w & 0x8000) {
        const auto rest = static_cast<uint32_t>((r.cache() << kFirstBits) >> (64 - code.more));
        w = code.first[(1u << kFirstBits) + ((w & 0x7FFF) << code.more) + rest];
      }
      r.drop(static_cast<int>(w >> 8));
      uint32_t a = (w >> 4) & 15, b = w & 15;
      if (a == 15 && code.linbits) a += r.bits(code.linbits);
      x[at] = value(a);
      if (b == 15 && code.linbits) b += r.bits(code.linbits);
      x[at + 1] = value(b);
    }
  }
  for (; at <= kGranule - 4 && r.position() < end; at += 4) {  // -1, 0 or 1
    r.refill();
    const uint32_t w = t.quads[g.quadTable][r.cache() >> 58];
    r.drop(static_cast<int>(w >> 8));
    for (int k = 0; k < 4; k++) x[at + k] = value((w >> (3 - k)) & 1);
    if (r.position() > end) {  // the encoder stopped before this one
      std::fill_n(x + at, 4, 0.0f);
      break;
    }
  }
  return at;
}

// Applies the gains.
void requantize(const Tables& t, const Granule& g, bool middleOnly, float* x) {
  const Bands& b = *g.bands;
  const int gain = g.gain - (middleOnly ? 2 : 0) - kLowestGain;  // (M/S is a rotation: half a power of two)
  for (int i = 0; i < b.count && b.edge[i] < g.lines; i++) {
    int q = gain;
    if (i < b.longs) q -= (g.scale[i] + (g.preflag ? kPretab[i] : 0)) << g.scaleShift;
    else q -= (g.scale[i] << g.scaleShift) + 8 * g.windowGain[(i - b.longs) % 3];
    const float k = t.gain[q];
    for (int n = b.edge[i]; n < b.edge[i + 1]; n++) x[n] *= k;
  }
}

void middleSide(float* l, float* r, int from, int to, float k) {
  for (int n = from; n < to; n++) {
    const float m = l[n], s = r[n];
    l[n] = (m + s) * k;
    r[n] = (m - s) * k;
  }
}

// Intensity stereo: above the last line of the right channel, in each window,
// both channels are the left one, placed by the "scale factor" of the right.
void intensity(const Tables& t, const FrameHeader& h, const Granule& right, float* l, float* r) {
  const Bands& b = *right.bands;
  const int windows = b.longs == b.count ? 1 : 3;
  bool heard[3] = {};
  for (int i = b.count - 1; i >= 0; i--) {
    if (i == b.longs - 1) heard[0] = heard[0] || heard[1] || heard[2];
    bool& used = heard[i < b.longs ? 0 : (i - b.longs) % 3];
    const int from = b.edge[i], to = b.edge[i + 1];
    for (int n = from; n < to && !used; n++) used = r[n] != 0.0f;
    const uint8_t position = right.position[i < b.count - windows ? i : i - windows];  // (the last band has none)
    if (used || position == kNoPosition) {
      if (h.middle) middleSide(l, r, from, to, kHalfRoot);
      continue;
    }
    const float* pan = h.mpeg1() ? t.pan1[position] : t.pan2[right.scaleCompress & 1][position];
    for (int n = from; n < to; n++) {
      r[n] = l[n] * pan[1];
      l[n] *= pan[0];
    }
  }
}

// Short blocks: from window by window to line by line. Returns the new number
// of lines.
int interleave(const Bands& b, int lines, float* x) {
  int end = std::min<int>(lines, b.edge[b.longs]);
  float band[3 * 66];
  for (int i = b.longs; i < b.count && b.edge[i] < lines; i += 3) {
    const int from = b.edge[i], width = b.edge[i + 1] - from;
    std::copy_n(x + from, 3 * width, band);
    for (int n = 0; n < width; n++)
      for (int w = 0; w < 3; w++) x[from + 3 * n + w] = band[w * width + n];
    end = from + 3 * width;
  }
  return end;
}

int reduceAlias(const Tables& t, int boundaries, int lines, float* x) {
  for (int sb = 1; sb <= boundaries && 18 * sb - 8 < lines; sb++) {
    float* at = x + 18 * sb;
    for (int i = 0; i < 8; i += 4) {
      const V4 c = V4::load(t.aliasC + i), s = V4::load(t.aliasS + i);
      const V4 up = reversed(V4::load(at - 4 - i)), down = V4::load(at + i);
      reversed(up * c - down * s).store(at - 4 - i);
      (down * c + up * s).store(at + i);
    }
    if (lines < 18 * sb + 8) lines = 18 * sb + 8;
  }
  return lines;
}

// y[n] = sum of x[m] cos(pi m (2n + 1) / 18), nine of them.
void dct3of9(const V4* x, V4* y) {
  const auto c = [](double v) { return V4::all(static_cast<float>(v)); };
  const V4 c10 = c(0.98480775301220806), c20 = c(0.93969262078590838), c30 = c(0.86602540378443865);
  const V4 c40 = c(0.76604444311897804), c50 = c(0.64278760968653933), c60 = c(0.5);
  const V4 c70 = c(0.34202014332566873), c80 = c(0.17364817766693035);
  const V4 a = x[0] + x[6] * c60, b = x[3] * c30;
  const V4 even0 = a + x[2] * c20 + x[4] * c40 + x[8] * c80;
  const V4 even1 = x[0] - x[6] + (x[2] - x[4] - x[8]) * c60;
  const V4 even2 = a - x[2] * c80 - x[4] * c20 + x[8] * c40;
  const V4 even3 = a - x[2] * c40 + x[4] * c80 - x[8] * c20;
  const V4 odd0 = x[1] * c10 + b + x[5] * c50 + x[7] * c70;
  const V4 odd1 = (x[1] - x[5] - x[7]) * c30;
  const V4 odd2 = x[1] * c50 - b - x[5] * c70 + x[7] * c10;
  const V4 odd3 = x[1] * c70 - b + x[5] * c10 - x[7] * c50;
  y[0] = even0 + odd0;
  y[1] = even1 + odd1;
  y[2] = even2 + odd2;
  y[3] = even3 + odd3;
  y[4] = x[0] - x[2] + x[4] - x[6] + x[8];
  y[5] = even3 - odd3;
  y[6] = even2 - odd2;
  y[7] = even1 - odd1;
  y[8] = even0 - odd0;
}

// The inverse MDCT of 18 lines into 36 samples, windowed. With
// y[n] = sum of x[k] cos(pi (2n + 1)(2k + 1) / 72), n < 18, they are
// y[9..17], -y[17..0], -y[0..8]. And y[n], y[17 - n] are a rotation of two
// transforms of nine points: cos((4j -+ 1) a) = cos 4ja cos a +- sin 4ja sin a.
void longBlock(const Tables& t, const V4* window, const V4* x, V4* z) {
  V4 sums[9], differences[9], c[9], s[9];
  sums[0] = x[0];
  differences[0] = x[17];
  for (int j = 1; j < 9; j++) {
    sums[j] = x[2 * j - 1] + x[2 * j];
    differences[j] = x[17 - 2 * j] - x[18 - 2 * j];
  }
  dct3of9(sums, c);
  dct3of9(differences, s);
  const V4 zero = V4::all(0);
  for (int n = 0; n < 9; n++) {
    const Turn& a = t.longTurn[n];
    const V4 u = (n & 1) ? zero - s[n] : s[n];
    const V4 high = c[n] * a.s - u * a.c, low = c[n] * a.c + u * a.s;
    z[8 - n] = high * window[8 - n];
    z[9 + n] = zero - high * window[9 + n];
    z[26 - n] = zero - low * window[26 - n];
    z[27 + n] = zero - low * window[27 + n];
  }
}

// Three transforms of 6 lines into 12 samples, the same way, one after the
// other in the middle of the 36.
void shortBlocks(const Tables& t, const V4* x, V4* z) {
  const V4 zero = V4::all(0), half = V4::all(0.5f), c30 = V4::all(0.86602540378443865f);
  std::fill_n(z, 36, zero);
  for (int w = 0; w < 3; w++, z += 6) {
    const V4 x0 = x[w], x5 = x[15 + w];
    const V4 p1 = x[3 + w] + x[6 + w], q1 = x[3 + w] - x[6 + w];
    const V4 p2 = x[9 + w] + x[12 + w], q2 = x[9 + w] - x[12 + w];
    const V4 c[3] = {x0 + p2 * half + p1 * c30, x0 - p2, x0 + p2 * half - p1 * c30};
    const V4 s[3] = {x5 + q1 * half + q2 * c30, q1 - x5, x5 + q1 * half - q2 * c30};
    for (int n = 0; n < 3; n++) {
      const Turn& a = t.shortTurn[n];
      const V4 high = c[n] * a.s - s[n] * a.c, low = c[n] * a.c + s[n] * a.s;
      z[6 + 2 - n] = z[6 + 2 - n] + high * t.shortWindow[2 - n];
      z[6 + 3 + n] = z[6 + 3 + n] - high * t.shortWindow[3 + n];
      z[6 + 8 - n] = z[6 + 8 - n] - low * t.shortWindow[8 - n];
      z[6 + 9 + n] = z[6 + 9 + n] - low * t.shortWindow[9 + n];
    }
  }
}

// The lines of the 32 subbands (then 4 readable floats) into 18 samples of
// each, `sub[sb][0..17]`.
void hybrid(const Tables& t, const float* x, int lines, int block, bool mixed, V4 (*overlap)[18], float (*sub)[20]) {
  const V4 zero = V4::all(0), flip = V4::of(1, -1, 1, -1);
  for (int b = 0; b < 8; b++, x += 4 * 18) {
    V4* after = overlap[b];
    V4 out[20];
    out[18] = out[19] = zero;
    if (4 * 18 * b < lines) {
      V4 in[20], z[36];
      for (int i = 0; i < 20; i += 4) {
        for (int k = 0; k < 4; k++) in[i + k] = V4::load(x + 18 * k + i);
        transpose(in[i], in[i + 1], in[i + 2], in[i + 3]);
      }
      if (block == kShort) shortBlocks(t, in, z);
      else longBlock(t, t.window[block], in, z);
      if (mixed && b == 0) {
        V4 low[36];
        longBlock(t, t.window[kLong], in, low);
        for (int i = 0; i < 36; i++) z[i] = halves(low[i], z[i]);
      }
      for (int i = 0; i < 18; i++) {
        out[i] = after[i] + z[i];
        after[i] = z[18 + i];
      }
    } else {
      for (int i = 0; i < 18; i++) {
        out[i] = after[i];
        after[i] = zero;
      }
    }
    for (int i = 1; i < 18; i += 2) out[i] = out[i] * flip;  // the odd subbands come upside down
    for (int i = 0; i < 20; i += 4) {
      transpose(out[i], out[i + 1], out[i + 2], out[i + 3]);
      for (int k = 0; k < 4; k++) out[i + k].store(sub[4 * b + k] + i);
    }
  }
}

// The cosine transforms of the synthesis, cut in two until nothing is left.
// Rotations only: no division by a small cosine, so no loss of precision.
template <int N>
void dct4(const V4* x, V4* y, int step, const Turn* turn);

// y[m] = sum of x[k] cos(pi m (2k + 1) / 2N)
template <int N>
void dct2(const V4* x, V4* y, int step, const Turn* turn) {
  if constexpr (N == 1) {
    y[0] = x[0];
  } else {
    V4 sums[N / 2], differences[N / 2];
    for (int k = 0; k < N / 2; k++) {
      sums[k] = x[k] + x[N - 1 - k];
      differences[k] = x[k] - x[N - 1 - k];
    }
    dct2<N / 2>(sums, y, 2 * step, turn);
    dct4<N / 2>(differences, y + step, 2 * step, turn);
  }
}

// y[m] = sum of x[k] cos(pi (2m + 1)(2k + 1) / 4N)
template <int N>
void dct4(const V4* x, V4* y, int step, const Turn* turn) {
  if constexpr (N == 1) {
    y[0] = x[0] * V4::all(kHalfRoot);
  } else {
    constexpr int H = N / 2;
    V4 a[H], b[H], p[H], q[H];
    for (int k = 0; k < H; k++) {
      const Turn& by = turn[H - 1 + k];
      const V4 u = x[k], v = x[N - 1 - k];
      a[k] = u * by.c + v * by.s;
      b[k] = (k & 1) ? v * by.c - u * by.s : u * by.s - v * by.c;
    }
    dct2<H>(a, p, 1, turn);
    dct2<H>(b, q, 1, turn);
    y[0] = p[0];
    for (int j = 1; j < H; j++) {
      y[(2 * j - 1) * step] = p[j] + q[H - j];
      y[2 * j * step] = p[j] - q[H - j];
    }
    y[(N - 1) * step] = q[0];
  }
}

// 18 samples of the 32 subbands into 576 samples: for each slot a vector V of
// 64 values, then the window over the 16 last ones.
void synthesize(const Tables& t, const float (*sub)[20], float* history, float* out) {
  const V4 zero = V4::all(0);
  float* fresh = history + 15 * 64;
  for (int slot = 0; slot < 18; slot += 4) {
    V4 x[32], y[32], v[64];
    for (int sb = 0; sb < 32; sb++) x[sb] = V4::load(sub[sb] + slot);
    dct2<32>(x, y, 1, t.turn);
    // V[i] = sum of S[k] cos(pi (16 + i)(2k + 1) / 64)
    for (int i = 0; i < 16; i++) v[i] = y[16 + i];
    v[16] = zero;
    for (int i = 17; i < 48; i++) v[i] = zero - y[48 - i];
    v[48] = zero - y[0];
    for (int i = 49; i < 64; i++) v[i] = zero - y[i - 48];
    for (int i = 0; i < 64; i += 4) {
      transpose(v[i], v[i + 1], v[i + 2], v[i + 3]);
      for (int k = 0; k < 4; k++) v[i + k].store(fresh + 64 * (slot + k) + i);
    }
  }
  for (int slot = 0; slot < 18; slot++, out += 32) {
    const float* now = fresh + 64 * slot;
    for (int i = 0; i < 32; i += 4) {
      const float* v = now + i;
      const float* d = t.synthesis + i;
      V4 sum = V4::load(v) * V4::load(d) + V4::load(v - 64 + 32) * V4::load(d + 32);
      for (int k = 1; k < 8; k++) {
        v -= 128;
        d += 64;
        sum = sum + V4::load(v) * V4::load(d) + V4::load(v - 64 + 32) * V4::load(d + 32);
      }
      sum.store(out + i);
    }
  }
  std::memmove(history, history + 18 * 64, 15 * 64 * sizeof(float));
}

}  // namespace

namespace {

int rateIndexOf(uint32_t v) noexcept {
  const uint32_t version = (v >> 19) & 3;
  return static_cast<int>((v >> 10) & 3) + (version == 3 ? 0 : version == 2 ? 3 : 6);
}

}  // namespace

int frameBytes(const uint8_t* p) noexcept {
  const uint32_t v = be32(p);
  const uint32_t version = (v >> 19) & 3, layer = (v >> 17) & 3, bitrate = (v >> 12) & 15, rate = (v >> 10) & 3;
  if ((v >> 21) != 0x7FF || version == 1 || layer == 0 || bitrate == 0 || bitrate == 15 || rate == 3) return 0;
  const bool mpeg1 = version == 3;
  const int kbps = kBitrates[mpeg1 ? 0 : 1][layer - 1][bitrate], hz = kRates[rateIndexOf(v)], padding = static_cast<int>((v >> 9) & 1);
  if (layer == 3) return 4 * (12000 * kbps / hz + padding);
  return (layer == 1 && !mpeg1 ? 72000 : 144000) * kbps / hz + padding;
}

bool parseHeader(const uint8_t* p, FrameHeader& h) noexcept {
  const uint32_t v = be32(p);
  h.bytes = frameBytes(p);
  if (!h.bytes || ((v >> 17) & 3) != 1) return false;
  h.rateIndex = rateIndexOf(v);
  h.rate = kRates[h.rateIndex];
  h.channels = ((v >> 6) & 3) == 3 ? 1 : 2;
  h.crc = !((v >> 16) & 1);
  const bool joint = ((v >> 6) & 3) == 1;
  h.middle = joint && (v & 0x20);
  h.intensity = joint && (v & 0x10);
  return true;
}

Decoder::Decoder() : t_(tables()) {
  for (Channel& c : channel_) {
    for (auto& four : c.overlap) std::fill_n(four, 18, V4::all(0));
    std::fill(std::begin(c.history), std::end(c.history), 0.0f);
  }
  std::memset(data_, 0, sizeof(data_));
}

bool Decoder::decode(const uint8_t* frame, const FrameHeader& h, float* out, int64_t stride) {
  Granule g[2][2];
  int back = 0;            // bytes, where the data of the frame begins before it
  uint32_t shared[2] = {};
  const int head = 4 + (h.crc ? 2 : 0) + h.sideBytes();
  bool good = h.bytes >= head;
  if (good) {
    BitReader side(frame + head - h.sideBytes(), static_cast<size_t>(h.sideBytes()));
    good = readSide(t_, side, h, g, back, shared);
  }
  const int fresh = std::max(0, h.bytes - head);
  std::memcpy(data_ + held_, frame + head, static_cast<size_t>(fresh));
  const int total = held_ + fresh;
  std::memset(data_ + total, 0, 16);

  int64_t at = 8 * (static_cast<int64_t>(held_) - back);  // bits
  bool known = true;  // the scale factors of the first granule, which the second one may share
  for (int i = 0; i < h.samples() / kGranule; i++) {
    float x[2][kGranule + 4] = {};
    known = good && at >= 0 && (known || !(shared[0] | shared[1]));
    for (int c = 0; c < h.channels; c++) {
      Granule& a = g[i][c];
      if (known && at + a.bits <= 8 * static_cast<int64_t>(total)) {
        BitReader r(data_ + at / 8, static_cast<size_t>(total - at / 8));
        r.bits(static_cast<int>(at & 7));
        if (h.mpeg1()) readScale1(r, a, i ? &g[0][c] : nullptr, shared[c]);
        else readScale2(r, a, h.intensity && c == 1);
        a.lines = readSpectrum(t_, r, (at & 7) + a.bits, a, x[c]);
        requantize(t_, a, h.middle && !h.intensity, x[c]);
      }
      at += a.bits;
    }
    if (h.middle || h.intensity) {
      const int lines = std::max(g[i][0].lines, g[i][1].lines);
      if (h.intensity && g[i][1].bands) intensity(t_, h, g[i][1], x[0], x[1]);
      else middleSide(x[0], x[1], 0, lines, 1.0f);
      g[i][0].lines = g[i][1].lines = lines;
    }
    for (int c = 0; c < h.channels; c++) {
      const Granule& a = g[i][c];
      int lines = a.lines;
      if (a.block == kShort && lines) lines = interleave(*a.bands, lines, x[c]);
      lines = reduceAlias(t_, a.block != kShort ? 31 : a.mixed ? 1 : 0, lines, x[c]);
      float sub[32][20];
      hybrid(t_, x[c], lines, a.block, a.mixed, channel_[c].overlap, sub);
      synthesize(t_, sub, channel_[c].history, out + c * stride + i * kGranule);
    }
  }
  held_ = std::min(total, kReservoir);
  std::memmove(data_, data_ + total - held_, static_cast<size_t>(held_));
  return good;
}

}  // namespace mp3
}  // namespace formats
}  // namespace om
