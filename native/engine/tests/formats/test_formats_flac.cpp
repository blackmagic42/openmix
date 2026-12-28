// FLAC reader: an encoder of its own writes streams that use everything the
// format allows (every subframe type, prediction order, partition, escape,
// wasted bits, stereo mode, block size and depth), which no usual encoder does.
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#include "formats_util.h"
#include "om/pcm.h"

using namespace fmts;

namespace {

uint32_t crc(const Bytes& b, size_t from, size_t to, int width, uint32_t poly) {
  uint32_t c = 0;
  for (size_t i = from; i < to; i++) {
    c ^= static_cast<uint32_t>(b[i]) << (width - 8);
    for (int k = 0; k < 8; k++) c = (c >> (width - 1)) & 1 ? (c << 1) ^ poly : c << 1;
  }
  return c & ((1u << width) - 1);
}

struct Spec {
  int rate = 44100, channels = 2, bits = 16;
  int block = 4096;
  bool variable = false;
  int assignment = -1;  // of a stereo stream; -1 = a different one at each frame
  int64_t frames = 20000;
  uint64_t seed = 1;
  bool lengthUnknown = false;
  int64_t first = 0;  // frame number of the first frame
};
struct Stream {
  Bytes bytes;
  std::vector<std::vector<int64_t>> samples;  // per channel
  std::vector<size_t> at;                     // position of every frame, then the end
  std::vector<int64_t> start;                 // its first sample, then the length
};

// What the tests have really exercised.
struct Seen {
  int constant = 0, verbatim = 0, fixed[5] = {}, lpc[33] = {}, escape = 0, wasted = 0, rice4 = 0, rice5 = 0, wideLpc = 0;
};
Seen gSeen;

int widthOf(int64_t lo, int64_t hi) {  // of a two's complement number that holds both
  int n = 1;
  while (lo < -(int64_t{1} << (n - 1)) || hi >= (int64_t{1} << (n - 1))) n++;
  return n;
}

bool putResidual(BitWriter& w, const std::vector<int64_t>& r, int n, int order, Rng& rng) {
  for (int64_t v : r)
    if (v <= -(int64_t{1} << 31) || v >= (int64_t{1} << 31)) return false;
  int partitions = static_cast<int>(pick(rng, 0, 8));
  while (partitions && ((n & ((1 << partitions) - 1)) || (n >> partitions) < order)) partitions--;
  const int size = n >> partitions;
  struct Part { size_t from, to; int k; bool escape; int raw; };
  std::vector<Part> parts;
  int most = 0;
  for (int p = 0; p < (1 << partitions); p++) {
    Part part{static_cast<size_t>(std::max(0, p * size - order)), static_cast<size_t>((p + 1) * size - order), 0, false, 0};
    double sum = 0;
    int64_t lo = 0, hi = 0;
    for (size_t i = part.from; i < part.to; i++) {
      sum += 2.0 * std::fabs(static_cast<double>(r[i]));
      lo = std::min(lo, r[i]);
      hi = std::max(hi, r[i]);
    }
    const double mean = part.to > part.from ? sum / static_cast<double>(part.to - part.from) : 0;
    part.k = std::clamp(static_cast<int>(std::log2(mean + 1)) - static_cast<int>(rng() % 3), 0, 30);
    part.raw = lo || hi ? widthOf(lo, hi) : 0;
    part.escape = part.raw < 32 && rng() % 6 == 0;
    if (!part.escape) most = std::max(most, part.k);
    parts.push_back(part);
  }
  const bool wide = most > 14 || rng() % 2;
  w.put(wide ? 1 : 0, 2);
  w.put(static_cast<uint64_t>(partitions), 4);
  (wide ? gSeen.rice5 : gSeen.rice4)++;
  for (const Part& p : parts) {
    if (p.escape) {
      gSeen.escape++;
      w.put(wide ? 31 : 15, wide ? 5 : 4);
      w.put(static_cast<uint64_t>(p.raw), 5);
      for (size_t i = p.from; i < p.to; i++) w.put(static_cast<uint64_t>(r[i]), p.raw);
      continue;
    }
    w.put(static_cast<uint64_t>(p.k), wide ? 5 : 4);
    for (size_t i = p.from; i < p.to; i++) {
      const uint64_t u = r[i] < 0 ? static_cast<uint64_t>(-2 * r[i] - 1) : static_cast<uint64_t>(2 * r[i]);
      w.zerosThenOne(u >> p.k);
      w.put(u, p.k);
    }
  }
  return true;
}

void putSubframe(Bytes& out, BitWriter& w, std::vector<int64_t> x, int bits, Rng& rng) {
  const int n = static_cast<int>(x.size());
  int64_t any = 0;
  for (int64_t v : x) any |= v;
  int wasted = any ? std::min(bits - 1, std::countr_zero(static_cast<uint64_t>(any))) : 0;
  if (rng() % 4 == 0) wasted = 0;
  for (int64_t& v : x) v >>= wasted;
  bits -= wasted;
  const auto head = [&](int type) {
    w.put(static_cast<uint64_t>(type), 7);
    w.put(wasted ? 1 : 0, 1);
    if (wasted) w.zerosThenOne(static_cast<uint64_t>(wasted - 1));
  };
  if (wasted) gSeen.wasted++;
  const bool constant = std::all_of(x.begin(), x.end(), [&](int64_t v) { return v == x[0]; });
  const auto kind = rng() % 10;
  if (constant && kind < 8) {
    gSeen.constant++;
    head(0);
    w.put(static_cast<uint64_t>(x[0]), bits);
    return;
  }
  const Bytes before = out;
  const BitWriter mark = w;
  if (kind < 4) {
    const int order = static_cast<int>(pick(rng, 0, std::min(4, n)));
    static constexpr int kC[5][4] = {{}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}};
    std::vector<int64_t> r;
    for (int i = order; i < n; i++) {
      int64_t p = 0;
      for (int j = 0; j < order; j++) p += kC[order][j] * x[static_cast<size_t>(i - 1 - j)];
      r.push_back(x[static_cast<size_t>(i)] - p);
    }
    head(8 + order);
    for (int i = 0; i < order; i++) w.put(static_cast<uint64_t>(x[static_cast<size_t>(i)]), bits);
    if (putResidual(w, r, n, order, rng)) {
      gSeen.fixed[order]++;
      return;
    }
  } else if (kind < 9) {
    const int order = static_cast<int>(pick(rng, 1, std::min(32, n)));
    const int precision = static_cast<int>(pick(rng, 3, 15));
    const int shift = static_cast<int>(pick(rng, 0, precision - 2));
    const int64_t one = int64_t{1} << shift, top = (int64_t{1} << (precision - 1)) - 1;
    std::vector<int64_t> c;
    for (int j = 0; j < order; j++) c.push_back(std::clamp<int64_t>((j ? 0 : one) + pick(rng, -one, one) / (j ? 16 : 8), -top - 1, top));
    std::vector<int64_t> r;
    for (int i = order; i < n; i++) {
      int64_t p = 0;
      for (int j = 0; j < order; j++) p += c[static_cast<size_t>(j)] * x[static_cast<size_t>(i - 1 - j)];
      r.push_back(x[static_cast<size_t>(i)] - (p >> shift));
    }
    head(31 + order);
    for (int i = 0; i < order; i++) w.put(static_cast<uint64_t>(x[static_cast<size_t>(i)]), bits);
    w.put(static_cast<uint64_t>(precision - 1), 4);
    w.put(static_cast<uint64_t>(shift), 5);
    for (int64_t v : c) w.put(static_cast<uint64_t>(v), precision);
    if (putResidual(w, r, n, order, rng)) {
      gSeen.lpc[order]++;
      if (bits + precision > 32) gSeen.wideLpc++;
      return;
    }
  }
  out = before;  // the residual does not fit: as it is
  w = mark;
  gSeen.verbatim++;
  head(1);
  for (int64_t v : x) w.put(static_cast<uint64_t>(v), bits);
}

void putFrame(Stream& s, const Spec& spec, uint64_t number, int64_t start, int n, Rng& rng) {
  Bytes& b = s.bytes;
  const size_t from = b.size();
  BitWriter w(b);
  w.put(0x3FFE, 14);
  w.put(0, 1);
  w.put(spec.variable ? 1 : 0, 1);
  int block = n <= 256 ? 6 : 7;
  if (n == 192) block = 1;
  for (int i = 2; i <= 5; i++) if (n == 144 << i) block = i;
  for (int i = 8; i <= 15; i++) if (n == 1 << i) block = i;
  w.put(static_cast<uint64_t>(block), 4);
  static constexpr int kRates[12] = {0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
  int rate = spec.rate % 1000 == 0 && spec.rate <= 255000 ? 12 : spec.rate <= 65535 ? 13 : spec.rate % 10 == 0 && spec.rate <= 655350 ? 14 : 0;
  for (int i = 1; i < 12; i++) if (spec.rate == kRates[i]) rate = i;
  if (rng() % 5 == 0) rate = 0;
  w.put(static_cast<uint64_t>(rate), 4);
  int assignment = spec.channels - 1;
  if (spec.channels == 2) {
    static constexpr int kModes[4] = {1, 8, 9, 10};
    assignment = spec.assignment >= 0 ? spec.assignment : kModes[rng() % 4];
  }
  w.put(static_cast<uint64_t>(assignment), 4);
  int depth = 0;
  static constexpr int kBits[8] = {0, 8, 12, 0, 16, 20, 24, 32};
  for (int i = 1; i < 8; i++) if (kBits[i] == spec.bits) depth = i;
  w.put(static_cast<uint64_t>(depth), 3);
  w.put(0, 1);
  if (number < 0x80) {
    w.put(number, 8);
  } else {
    int length = 2;
    while (number >> (5 * length + 1)) length++;
    w.put((0xFF00u >> length) & 0xFF, 8);
    b.back() = static_cast<uint8_t>(b.back() | (length < 7 ? number >> (6 * (length - 1)) : 0));
    for (int i = length - 2; i >= 0; i--) w.put(0x80 | ((number >> (6 * i)) & 0x3F), 8);
  }
  if (block == 6) w.put(static_cast<uint64_t>(n - 1), 8);
  if (block == 7) w.put(static_cast<uint64_t>(n - 1), 16);
  if (rate == 12) w.put(static_cast<uint64_t>(spec.rate / 1000), 8);
  if (rate == 13) w.put(static_cast<uint64_t>(spec.rate), 16);
  if (rate == 14) w.put(static_cast<uint64_t>(spec.rate / 10), 16);
  w.put(crc(b, from, b.size(), 8, 0x07), 8);
  std::vector<std::vector<int64_t>> ch;
  for (const auto& c : s.samples) ch.emplace_back(c.begin() + start, c.begin() + start + n);
  if (assignment >= 8) {
    for (size_t i = 0; i < ch[0].size(); i++) {
      const int64_t l = ch[0][i], r = ch[1][i];
      if (assignment == 8) ch[1][i] = l - r;
      else if (assignment == 9) ch[0][i] = l - r;
      else { ch[0][i] = (l + r) >> 1; ch[1][i] = l - r; }
    }
  }
  for (size_t c = 0; c < ch.size(); c++) {
    const bool side = (assignment == 9 && c == 0) || ((assignment == 8 || assignment == 10) && c == 1);
    putSubframe(b, w, ch[c], spec.bits + (side ? 1 : 0), rng);
  }
  w.align();
  big(b, crc(b, from, b.size(), 16, 0x8005), 2);
}

Stream encode(const Spec& spec) {
  Stream s;
  Rng rng(spec.seed);
  const double full = std::ldexp(1.0, spec.bits - 1);
  for (int c = 0; c < spec.channels; c++) {
    std::vector<int64_t> x(static_cast<size_t>(spec.frames));
    const double freq = 0.002 + 0.01 * static_cast<double>(c + 1), level = 0.45, noise = c % 3 == 0 ? 0.001 : 0.05;
    for (size_t i = 0; i < x.size(); i++) {
      const double v = level * std::sin(6.283185307 * freq * static_cast<double>(i)) + noise * static_cast<double>(pick(rng, -1000, 1000)) / 1000;
      x[i] = static_cast<int64_t>(std::llround(v * (full - 1)));
    }
    // here and there: a silence, a steady value, empty low bits, full scale
    for (int k = 0; k < 6; k++) {
      const auto from = static_cast<size_t>(pick(rng, 0, spec.frames - 1));
      const size_t to = std::min(x.size(), from + static_cast<size_t>(pick(rng, 1, 3 * spec.block)));
      const auto what = rng() % 5;
      const int empty = static_cast<int>(pick(rng, 1, spec.bits - 1));
      for (size_t i = from; i < to; i++)
        x[i] = what == 0 ? 0 : what == 1 ? x[from] : what < 4 ? (x[i] >> empty) * (int64_t{1} << empty)
             : (rng() % 2 ? static_cast<int64_t>(full) - 1 : -static_cast<int64_t>(full));
    }
    s.samples.push_back(std::move(x));
  }
  text(s.bytes, "fLaC");
  big(s.bytes, 34, 4);
  big(s.bytes, static_cast<uint64_t>(spec.variable ? 16 : spec.block), 2);
  big(s.bytes, static_cast<uint64_t>(spec.block), 2);
  big(s.bytes, 0, 6);
  big(s.bytes, (static_cast<uint64_t>(spec.rate) << 44) | (static_cast<uint64_t>(spec.channels - 1) << 41) |
                   (static_cast<uint64_t>(spec.bits - 1) << 36) | static_cast<uint64_t>(spec.lengthUnknown ? 0 : spec.frames), 8);
  s.bytes.insert(s.bytes.end(), 16, 0);
  const auto padding = static_cast<size_t>(pick(rng, 0, 5000));
  big(s.bytes, 0x81000000u | padding, 4);
  s.bytes.insert(s.bytes.end(), padding, 0xFF);
  int64_t at = 0;
  for (int64_t index = spec.first; at < spec.frames; index++) {
    const int size = spec.variable ? static_cast<int>(pick(rng, 16, spec.block)) : spec.block;
    const int n = static_cast<int>(std::min<int64_t>(size, spec.frames - at));
    s.at.push_back(s.bytes.size());
    s.start.push_back(at);
    putFrame(s, spec, static_cast<uint64_t>(spec.variable ? spec.first * spec.block + at : index), at, n, rng);
    at += n;
  }
  s.at.push_back(s.bytes.size());
  s.start.push_back(at);
  return s;
}

// The samples expected of frames [from, to), as stereo floats.
std::vector<float> expected(const Stream& s, const Spec& spec, int64_t from, int64_t to) {
  const auto n = static_cast<size_t>(to - from);
  const float scale = static_cast<float>(std::ldexp(1.0, 1 - spec.bits));
  std::vector<float> planar;
  for (const auto& c : s.samples)
    for (int64_t i = from; i < to; i++) planar.push_back(static_cast<float>(c[static_cast<size_t>(i)]) * scale);
  std::vector<float> l(n), r(n), out(2 * n);
  om::downmixToStereo(planar.data(), spec.channels, to - from, l.data(), r.data());
  for (size_t i = 0; i < n; i++) {
    out[2 * i] = l[i];
    out[2 * i + 1] = r[i];
  }
  return out;
}

void checkWhole(const Stream& s, const Spec& spec, const Decoded& d) {
  OM_CHECK(d.ok);
  OM_CHECK(d.rate == spec.rate && d.channels == spec.channels && d.bits == spec.bits);
  OM_CHECK(d.total == spec.frames);
  OM_CHECK(d.samples == expected(s, spec, 0, spec.frames));
}

void checkSame(const Decoded& d, const Stream& s, const Spec& spec, int64_t from, int64_t to) {
  const std::vector<float> want = expected(s, spec, from, to);
  OM_CHECK(std::equal(want.begin(), want.end(), d.samples.begin() + 2 * from));
}
void checkSilent(const Decoded& d, int64_t from, int64_t to) {
  OM_CHECK(std::all_of(d.samples.begin() + 2 * from, d.samples.begin() + 2 * to, [](float v) { return v == 0; }));
}

}  // namespace

// Appendix D.1 of RFC 9639, one sample of two channels.
OM_TEST(flac_example_of_the_rfc) {
  static constexpr uint8_t kFile[] = {
      0x66, 0x4c, 0x61, 0x43, 0x80, 0x00, 0x00, 0x22, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x0f, 0x0a, 0xc4, 0x42, 0xf0, 0x00, 0x00,
      0x00, 0x01, 0x3e, 0x84, 0xb4, 0x18, 0x07, 0xdc, 0x69, 0x03, 0x07, 0x58, 0x6a, 0x3d, 0xad, 0x1a, 0x2e, 0x0f, 0xff, 0xf8, 0x69, 0x18, 0x00, 0x00,
      0xbf, 0x03, 0x58, 0xfd, 0x03, 0x12, 0x8b, 0xaa, 0x9a};
  const Decoded d = decode(Bytes(std::begin(kFile), std::end(kFile)));
  OM_CHECK(d.ok && d.rate == 44100 && d.channels == 2 && d.bits == 16 && d.total == 1);
  OM_CHECK(d.samples[0] == 25588.0f / 32768 && d.samples[1] == 10416.0f / 32768);
}

OM_TEST(flac_every_depth_and_stereo_mode) {
  uint64_t seed = 100;
  for (int bits = 4; bits <= 32; bits++) {
    for (int assignment : {1, 8, 9, 10}) {
      Spec spec;
      spec.bits = bits;
      spec.assignment = assignment;
      spec.frames = 9000;
      spec.block = 1152;
      spec.seed = seed++;
      const Stream s = encode(spec);
      checkWhole(s, spec, decode(s.bytes, seed));
    }
  }
}

OM_TEST(flac_every_block_size_rate_and_channel_count) {
  uint64_t seed = 500;
  for (int block : {16, 17, 192, 255, 256, 257, 512, 576, 1024, 1152, 2048, 2304, 4095, 4096, 4608, 8192, 16384, 32768, 65535}) {
    Spec spec;
    spec.block = block;
    spec.frames = std::min(3 * block + 7, 70000);
    spec.seed = seed++;
    spec.lengthUnknown = seed % 3 == 0;
    const Stream s = encode(spec);
    checkWhole(s, spec, decode(s.bytes, seed));
  }
  for (int rate : {8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000, 64000, 88200, 96000, 176400, 192000, 200000, 384000, 655350, 700001}) {
    Spec spec;
    spec.rate = rate;
    spec.block = 576;
    spec.frames = 3000;
    spec.seed = seed++;
    const Stream s = encode(spec);
    checkWhole(s, spec, decode(s.bytes, seed));
  }
  for (int channels = 1; channels <= 8; channels++) {
    for (int bits : {16, 24}) {
      Spec spec;
      spec.channels = channels;
      spec.bits = bits;
      spec.variable = channels % 2 == 0;
      spec.seed = seed++;
      const Stream s = encode(spec);
      checkWhole(s, spec, decode(s.bytes, seed));
    }
  }
}

OM_TEST(flac_everything_was_exercised) {
  OM_CHECK(gSeen.constant > 20 && gSeen.verbatim > 20 && gSeen.escape > 20 && gSeen.wasted > 20);
  OM_CHECK(gSeen.rice4 > 20 && gSeen.rice5 > 20 && gSeen.wideLpc > 20);
  for (int n : gSeen.fixed) OM_CHECK(n > 5);
  for (int order = 1; order <= 32; order++) OM_CHECK(gSeen.lpc[order] > 5);
}

// A tag in front, tags behind, a file that starts in the middle of a take.
OM_TEST(flac_with_foreign_tags_and_a_late_start) {
  for (bool variable : {false, true}) {
    for (int64_t first : {int64_t{0}, int64_t{130}, int64_t{70000}}) {
      Spec spec;
      spec.variable = variable;
      spec.first = first;
      spec.lengthUnknown = true;
      spec.seed = 900 + static_cast<uint64_t>(first);
      const Stream s = encode(spec);
      Bytes b = id3v2(3000);
      append(b, id3v2(17));
      append(b, s.bytes);
      text(b, "TAG");
      b.insert(b.end(), 125, 0x20);
      checkWhole(s, spec, decode(b));
    }
  }
}

OM_TEST(flac_damaged_frame_is_silence_and_the_rest_keeps_its_place) {
  for (bool variable : {false, true}) {
    Spec spec;
    spec.variable = variable;
    spec.frames = 60000;
    spec.block = 2048;
    spec.seed = 77;
    const Stream s = encode(spec);
    const size_t last = s.start.size() - 2;
    Rng rng(5);
    for (size_t k = 0; k <= last; k++) {
      Bytes b = s.bytes;
      if (k % 3 == 2) {  // frames k and k+1 gone, their bytes replaced by noise of another length
        const size_t to = std::min(k + 2, last);
        b.erase(b.begin() + static_cast<ptrdiff_t>(s.at[k]), b.begin() + static_cast<ptrdiff_t>(s.at[to]));
        Bytes noise(500);
        for (uint8_t& v : noise) v = static_cast<uint8_t>(rng());
        b.insert(b.begin() + static_cast<ptrdiff_t>(s.at[k]), noise.begin(), noise.end());
        const Decoded d = decode(b, k);
        OM_CHECK(d.ok && d.total == spec.frames);
        checkSame(d, s, spec, 0, s.start[k]);
        checkSilent(d, s.start[k], s.start[to]);
        checkSame(d, s, spec, s.start[to], spec.frames);
        continue;
      }
      const auto at = static_cast<size_t>(pick(rng, static_cast<int64_t>(s.at[k]), static_cast<int64_t>(s.at[k + 1]) - 1));
      b[at] = static_cast<uint8_t>(b[at] ^ (1 + rng() % 255));
      const Decoded d = decode(b, k);
      OM_CHECK(d.ok);
      checkSame(d, s, spec, 0, s.start[k]);
      if (k == last) {  // the length is then the one of the last good frame
        OM_CHECK(d.total == s.start[k]);
        continue;
      }
      OM_CHECK(d.total == spec.frames);
      checkSilent(d, s.start[k], s.start[k + 1]);
      checkSame(d, s, spec, s.start[k + 1], spec.frames);
    }
  }
}

OM_TEST(flac_cut_file_keeps_its_whole_frames) {
  Spec spec;
  spec.block = 1024;
  spec.seed = 78;
  const Stream s = encode(spec);
  Rng rng(6);
  for (size_t k = 1; k + 1 < s.at.size(); k++) {
    for (int part = 0; part < 3; part++) {
      Bytes b = s.bytes;
      b.resize(part ? static_cast<size_t>(pick(rng, static_cast<int64_t>(s.at[k]) + 1, static_cast<int64_t>(s.at[k + 1]) - 1)) : s.at[k]);
      const Decoded d = decode(b, k);
      OM_CHECK(d.ok && d.total == s.start[k]);
      checkSame(d, s, spec, 0, s.start[k]);
    }
  }
}

OM_TEST(flac_random_damage) {
  for (uint64_t seed = 1; seed <= 6; seed++) {
    Spec spec;
    spec.bits = seed % 3 == 0 ? 24 : seed % 3 == 1 ? 16 : 32;
    spec.channels = seed % 2 ? 2 : 3;
    spec.variable = seed > 3;
    spec.block = 256;
    spec.frames = 1500;
    spec.seed = seed;
    fuzz(encode(spec).bytes, 250, seed);
  }
}
