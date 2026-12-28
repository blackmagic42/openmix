// MP3 frames written at random, and the sound they stand for (used by
// test_formats_mp3.cpp). Together they use everything a frame may hold: mixed
// blocks, intensity stereo, every word of every Huffman table... which no usual
// encoder does. The sound does not come from the bytes but from the numbers put
// in them, by the formulas of ISO/IEC 11172-3 and 13818-3 as they are printed.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <numbers>
#include <vector>

#include "../../src/formats/mp3_tables.h"
#include "formats_util.h"

namespace mp3test {

using namespace fmts;
using namespace om::formats::mp3;  // the tables of the standard

constexpr int kLines = 576;

struct Granule {
  int block = 0;  // 0 long, 1 start, 2 short, 3 stop
  bool mixed = false;
  int bits = 0, pairs = 0, gain = 210, compress = 0, quadTable = 0;
  int table[3] = {}, region[2] = {}, windowGain[3] = {};
  bool preflag = false, coarse = false;
  int scale[39] = {}, scaleBits[39] = {};  // by band, in the order of the file
  int x[kLines] = {};                      // quantised, in the order of the file
  bool lost = false;                       // not all of its data are in the file: silence
};

struct Frame {
  int channels = 2;
  int extension = 0;  // of joint stereo: 1 = intensity, 2 = M/S
  bool shared[2][4] = {};
  Granule g[2][2];
  int64_t own = 0, begin = 0;  // among the main data of all frames: its own room, and where its data begin
};

struct Spec {
  int rate = 0;        // index in kRates
  int mode = 0;        // 0 stereo, 1 joint, 2 two channels, 3 mono
  int extension = -1;  // of joint stereo; -1 = another one at each frame
  int frames = 12;
  bool reservoir = true;
  bool usual = false;  // leaves out the oddities where FFmpeg takes a short cut, to compare the files with it
  uint64_t seed = 1;

  bool mpeg1() const { return rate < 3; }
  int granules() const { return mpeg1() ? 2 : 1; }
  int samples() const { return granules() * kLines; }
  int channels() const { return mode == 3 ? 1 : 2; }
  int side() const { return mpeg1() ? (mode == 3 ? 17 : 32) : (mode == 3 ? 9 : 17); }
  int bytes(int bitrate) const { return (mpeg1() ? 144000 : 72000) * kBitrates[mpeg1() ? 0 : 1][0][bitrate] / kRates[rate]; }
};

struct Stream {
  Spec spec;
  std::vector<Frame> frames;
  std::vector<Bytes> bytes;  // of each frame

  Bytes file(size_t from = 0, size_t to = SIZE_MAX) const {
    Bytes b;
    for (size_t i = from; i < std::min(to, bytes.size()); i++) append(b, bytes[i]);
    return b;
  }
};

// What the tests have really exercised.
struct Seen {
  int word[32][256] = {}, quad[2][16] = {};
  int block[4][2] = {}, compress1[16] = {}, cut2[6][3] = {}, shared = 0, preflag = 0, coarse = 0, windowGain = 0;
  int position1[8] = {}, position2[2][32] = {}, noPosition2 = 0, middle = 0;
  int back = 0, farBack = 0, stuffing = 0, crc = 0, padding = 0, bitrate[2][15] = {};
};
inline Seen gSeen;

struct Band {
  int from, to, window;  // of a short block; -1 = a long one
};

// The scale factor bands in the order of the file.
inline std::vector<Band> bandsOf(int rate, const Granule& g) {
  std::vector<Band> bands;
  const int longs = g.block != 2 ? 22 : !g.mixed ? 0 : rate < 3 ? 8 : 6;
  for (int i = 0; i < longs; i++) bands.push_back({kLongBands[rate][i], kLongBands[rate][i + 1], -1});
  for (int i = g.block != 2 ? 13 : g.mixed ? 3 : 0; i < 13; i++) {
    const int from = 3 * kShortBands[rate][i], width = kShortBands[rate][i + 1] - kShortBands[rate][i];
    for (int w = 0; w < 3; w++) bands.push_back({from + w * width, from + (w + 1) * width, w});
  }
  return bands;
}

// The lines as they are played, before stereo.
inline void dequantize(int rate, const Granule& g, double* x) {
  const std::vector<Band> bands = bandsOf(rate, g);
  for (size_t b = 0; b < bands.size(); b++) {
    const double scale = b < std::size(g.scale) ? g.scale[b] : 0, step = g.coarse ? 1 : 0.5;
    double power = (g.gain - 210) / 4.0;
    if (bands[b].window < 0) power -= step * (scale + (g.preflag ? kPretab[b] : 0));
    else power -= step * scale + 2.0 * g.windowGain[bands[b].window];
    for (int n = bands[b].from; n < bands[b].to; n++)
      x[n] = std::copysign(std::pow(std::abs(g.x[n]), 4.0 / 3), g.x[n]) * std::exp2(power);
  }
}

// ---- writing -------------------------------------------------------------------

class Writer {
 public:
  explicit Writer(const Spec& spec) : spec_(spec), rng_(spec.seed) {}

  Stream write() {
    Stream s{spec_, {}, {}};
    Bytes data;                // the main data of all the frames, end to end
    std::vector<Bytes> heads;  // header and side information
    const uint64_t rights = rng_() % 4;
    int64_t own = 0, end = 0;
    for (int i = 0; i < spec_.frames; i++) {
      Frame f;
      f.channels = spec_.channels();
      f.extension = spec_.mode != 1 ? 0 : spec_.extension >= 0 ? spec_.extension : static_cast<int>(rng_() % 4);
      const bool crc = rng_() % 3 == 0;
      const int padding = static_cast<int>(rng_() % 2);
      const int head = 4 + (crc ? 2 : 0) + spec_.side();
      const auto room = [&](int bitrate) { return int64_t{spec_.bytes(bitrate) + padding - head}; };
      const int64_t lowest = std::max(end, own - (!spec_.reservoir ? 0 : spec_.mpeg1() ? 511 : 255));
      f.own = own;
      f.begin = rng_() % 4 ? lowest : pick(rng_, lowest, own);
      const Bytes main = mainData(f, 8 * (own + room(14) - f.begin) * pick(rng_, 1, 8) / 8);
      end = f.begin + static_cast<int64_t>(main.size());
      int bitrate = 1;
      while (own + room(bitrate) < end) bitrate++;
      if (rng_() % 3 == 0) bitrate = static_cast<int>(pick(rng_, bitrate, 14));
      while (static_cast<int64_t>(data.size()) < own + room(bitrate)) data.push_back(static_cast<uint8_t>(rng_()));
      std::copy(main.begin(), main.end(), data.begin() + static_cast<ptrdiff_t>(f.begin));
      heads.push_back(headOf(f, crc, bitrate, padding, rights));
      gSeen.back += f.begin < own;
      gSeen.farBack += own - f.begin == (spec_.mpeg1() ? 511 : 255);
      gSeen.crc += crc;
      gSeen.padding += padding;
      gSeen.bitrate[spec_.mpeg1() ? 0 : 1][bitrate]++;
      own += room(bitrate);
      s.frames.push_back(f);
    }
    for (size_t i = 0; i < heads.size(); i++) {
      const int64_t to = i + 1 < heads.size() ? s.frames[i + 1].own : own;
      heads[i].insert(heads[i].end(), data.begin() + static_cast<ptrdiff_t>(s.frames[i].own), data.begin() + static_cast<ptrdiff_t>(to));
    }
    s.bytes = std::move(heads);
    return s;
  }

 private:
  struct Word {
    uint32_t code = 0;
    int length = 0;
  };
  struct Words {
    Word pairs[32][256], quads[2][16];

    Words() {
      for (int t = 0; t < 32; t++) build(kPairCodes[t].words, kPairCodes[t].count, pairs[t]);
      build(kQuadsA, 16, quads[0]);
      build(kQuadsB, 16, quads[1]);
    }
    static void build(const uint16_t* words, int count, Word* out) {
      uint64_t at = 0;
      for (int i = 0; i < count; i++) {
        const int length = words[i] >> 8;
        out[words[i] & 0xFF] = {static_cast<uint32_t>(at >> (32 - length)), length};
        at += uint64_t{1} << (32 - length);
      }
      OM_CHECK(count == 0 || at == uint64_t{1} << 32);
    }
  };

  // One bit per byte.
  static void put(Bytes& bits, uint64_t v, int n) {
    for (int i = n - 1; i >= 0; i--) bits.push_back(static_cast<uint8_t>((v >> i) & 1));
  }
  int upTo(int most) { return static_cast<int>(pick(rng_, 0, most)); }

  Bytes mainData(Frame& f, int64_t most) {
    Bytes bits;
    const int granules = spec_.granules();
    for (int i = 0; i < granules; i++) {
      for (int c = 0; c < f.channels; c++) {
        Granule& g = f.g[i][c];
        g.block = rng_() % 3 ? upTo(3) : 0;
        g.mixed = g.block && rng_() % 2;
        if (spec_.usual) follow(g, before_[c]);
        // the bands of intensity stereo are those of both channels
        if (c && (spec_.usual || (f.extension & 1) || (f.extension && rng_() % 4))) {
          g.block = f.g[i][0].block;
          g.mixed = f.g[i][0].mixed;
        }
        before_[c] = g;
        gSeen.block[g.block][g.mixed]++;
      }
    }
    for (int c = 0; c < f.channels; c++)
      for (bool& shared : f.shared[c]) shared = spec_.mpeg1() && f.g[0][c].block != 2 && f.g[1][c].block != 2 && rng_() % 3 == 0;
    int left = granules * f.channels;
    for (int i = 0; i < granules; i++) {
      for (int c = 0; c < f.channels; c++, left--) {
        Granule& g = f.g[i][c];
        const Bytes mine = granule(g, i ? &f.g[0][c] : nullptr, f.shared[c], (f.extension & 1) && c,
                                   std::min<int64_t>(4095, (most - static_cast<int64_t>(bits.size())) / left));
        g.bits = static_cast<int>(mine.size());
        append(bits, mine);
      }
    }
    while (bits.size() % 8) bits.push_back(static_cast<uint8_t>(rng_() % 2));
    Bytes bytes(bits.size() / 8);
    for (size_t i = 0; i < bits.size(); i++) bytes[i / 8] = static_cast<uint8_t>(bytes[i / 8] << 1 | bits[i]);
    return bytes;
  }

  // Short blocks come between a start and a stop, all of them mixed or none.
  void follow(Granule& g, const Granule& before) {
    const bool open = before.block == 1 || before.block == 2;
    g.block = open ? 2 + (rng_() % 3 == 0) : rng_() % 2;
    if (open) g.mixed = before.mixed;
    else g.mixed = g.block && g.mixed;
  }

  Bytes granule(Granule& g, const Granule* first, const bool (&shared)[4], bool positions, int64_t most) {
    Bytes bits;
    g.coarse = rng_() % 2;
    gSeen.coarse += g.coarse;
    if (g.block)
      for (int& w : g.windowGain) w = rng_() % 2 ? upTo(7) : 0;
    if (g.block == 2) gSeen.windowGain += g.windowGain[0] || g.windowGain[1] || g.windowGain[2];
    if (spec_.mpeg1()) scales1(g, first, shared, bits);
    else scales2(g, positions, bits);
    if (static_cast<int64_t>(bits.size()) > most) {  // no room, not even for them
      const Granule bare = g;
      g = Granule();
      g.block = bare.block;
      g.mixed = bare.mixed;
      if (first)
        for (int i = 0; i < 21; i++)
          if (shared[i < 6 ? 0 : i < 11 ? 1 : i < 16 ? 2 : 3]) g.scale[i] = first->scale[i];
      return {};
    }
    spectrum(g, most, bits);
    // loud enough to be compared, without going far over full scale
    double x[kLines] = {}, peak = 0;
    dequantize(spec_.rate, g, x);
    for (double v : x) peak = std::max(peak, std::fabs(v));
    if (peak > 0) g.gain = static_cast<int>(std::clamp(std::floor(210 - 4 * std::log2(peak) - static_cast<double>(pick(rng_, 6, 24))), 0.0, 255.0));
    return bits;
  }

  void scales1(Granule& g, const Granule* first, const bool (&shared)[4], Bytes& bits) {
    g.compress = upTo(15);
    g.preflag = g.block != 2 && rng_() % 2;
    gSeen.compress1[g.compress]++;
    gSeen.preflag += g.preflag;
    const auto write = [&](int from, int to, int length) {
      for (int i = from; i < to; i++) {
        g.scale[i] = upTo((1 << length) - 1);
        put(bits, static_cast<uint64_t>(g.scale[i]), length);
      }
    };
    const int low = kScaleBits[g.compress][0], high = kScaleBits[g.compress][1];
    if (g.block == 2) {
      const int middle = g.mixed ? 17 : 18;
      write(0, middle, low);
      write(middle, middle + 18, high);
      return;
    }
    static constexpr int kGroups[5] = {0, 6, 11, 16, 21};
    for (int k = 0; k < 4; k++) {
      if (first && shared[k]) {
        gSeen.shared++;
        std::copy(first->scale + kGroups[k], first->scale + kGroups[k + 1], g.scale + kGroups[k]);
      } else {
        write(kGroups[k], kGroups[k + 1], k < 2 ? low : high);
      }
    }
  }

  void scales2(Granule& g, bool positions, Bytes& bits) {
    const int cut = static_cast<int>(rng_() % 3) + (positions ? 3 : 0);
    int length[4] = {};
    const auto choose = [&](int a, int b, int c, int d) {
      length[0] = upTo(a);
      length[1] = upTo(b);
      length[2] = upTo(c);
      length[3] = upTo(d);
    };
    switch (cut) {
      case 0: choose(4, 4, 3, 3); g.compress = 16 * (5 * length[0] + length[1]) + 4 * length[2] + length[3]; break;
      case 1: choose(4, 4, 3, 0); g.compress = 400 + 4 * (5 * length[0] + length[1]) + length[2]; break;
      case 2: choose(3, 2, 0, 0); g.compress = 500 + 3 * length[0] + length[1]; break;
      case 3: {
        choose(4, 5, 5, 0);
        if (rng_() % 2) length[2] = 5;  // (the only way to the last positions)
        g.compress = 36 * length[0] + 6 * length[1] + length[2];
        break;
      }
      case 4: choose(3, 3, 3, 0); g.compress = 180 + 16 * length[0] + 4 * length[1] + length[2]; break;
      default: choose(3, 2, 0, 0); g.compress = 244 + 3 * length[0] + length[1]; break;
    }
    if (positions) g.compress = 2 * g.compress + static_cast<int>(rng_() % 2);
    g.preflag = cut == 2;
    const int kind = g.block != 2 ? 0 : g.mixed ? 2 : 1;
    static int turn = 0;  // each position is used in its turn
    gSeen.cut2[cut][kind]++;
    for (int group = 0, i = 0; group < 4; group++) {
      for (int k = 0; k < kScaleGroups[cut][kind][group]; k++, i++) {
        g.scaleBits[i] = length[group];
        const int most = (1 << length[group]) - 1;
        g.scale[i] = positions ? turn++ % (spec_.usual ? std::clamp(most, 1, 16) : most + 1) : upTo(most);
        put(bits, static_cast<uint64_t>(g.scale[i]), length[group]);
      }
    }
  }

  void spectrum(Granule& g, int64_t most, Bytes& bits) {
    static const Words words;
    static size_t turn[34] = {};  // each word of a table is used in its turn
    const auto fits = [&](const Bytes& more) { return static_cast<int64_t>(bits.size() + more.size()) <= most; };
    int ends[2] = {g.block == 2 ? 3 * kShortBands[spec_.rate][3] : kLongBands[spec_.rate][8], kLines};
    for (int& t : g.table) do t = upTo(31); while (t == 4 || t == 14);
    if (!g.block) {
      g.region[0] = upTo(15);
      g.region[1] = upTo(7);
      ends[0] = kLongBands[spec_.rate][g.region[0] + 1];
      ends[1] = kLongBands[spec_.rate][std::min(g.region[0] + g.region[1] + 2, 22)];
    }
    const int pairs = upTo(kLines / 2);
    int at = 0;
    for (; at < 2 * pairs; at += 2) {
      const int t = g.table[at < ends[0] ? 0 : at < ends[1] ? 1 : 2];
      if (!t) continue;
      const PairCode& code = kPairCodes[t];
      const int symbol = code.words[turn[t]++ % code.count] & 0xFF;
      const Word& w = words.pairs[t][symbol];
      Bytes more;
      put(more, w.code, w.length);
      for (int k = 0; k < 2; k++) {
        int v = k ? symbol & 15 : symbol >> 4;
        if (v == 15 && code.linbits) {
          const int over = rng_() % 4 ? upTo((1 << code.linbits) - 1) : (1 << code.linbits) - 1;
          put(more, static_cast<uint64_t>(over), code.linbits);
          v += over;
        }
        if (v && rng_() % 2) v = -v;
        if (v) put(more, v < 0, 1);
        g.x[at + k] = v;
      }
      if (!fits(more)) {
        g.x[at] = g.x[at + 1] = 0;
        break;
      }
      gSeen.word[t][symbol]++;
      append(bits, more);
    }
    g.pairs = at / 2;
    g.quadTable = static_cast<int>(rng_() % 2);
    for (int quads = upTo((kLines - at) / 4); quads > 0; quads--, at += 4) {
      const uint16_t* code = g.quadTable ? kQuadsB : kQuadsA;
      const int symbol = code[turn[32 + g.quadTable]++ % 16] & 15;
      const Word& w = words.quads[g.quadTable][symbol];
      Bytes more;
      put(more, w.code, w.length);
      int v[4] = {};
      for (int k = 0; k < 4; k++) {
        if (!(symbol & (8 >> k))) continue;
        v[k] = rng_() % 2 ? 1 : -1;
        put(more, v[k] < 0, 1);
      }
      if (!fits(more)) break;
      gSeen.quad[g.quadTable][symbol]++;
      append(bits, more);
      std::copy_n(v, 4, g.x + at);
    }
    // bits that stand for nothing: after the last line, or too few for a word
    int64_t stuffing = at > kLines - 4 ? upTo(40) : g.quadTable ? upTo(3) : 0;
    if (spec_.usual && at > kLines - 8 && at <= kLines - 4) stuffing = 0;
    stuffing = std::min(stuffing, most - static_cast<int64_t>(bits.size()));
    if (stuffing > 0) gSeen.stuffing++;
    for (; stuffing > 0; stuffing--) bits.push_back(static_cast<uint8_t>(rng_() % 2));
  }

  Bytes headOf(const Frame& f, bool crc, int bitrate, int padding, uint64_t rights) {
    Bytes b;
    BitWriter w(b);
    const bool mpeg1 = spec_.mpeg1();
    w.put(0x7FF, 11);
    w.put(mpeg1 ? 3 : spec_.rate < 6 ? 2 : 0, 2);
    w.put(1, 2);
    w.put(crc ? 0 : 1, 1);
    w.put(static_cast<uint64_t>(bitrate), 4);
    w.put(static_cast<uint64_t>(spec_.rate % 3), 2);
    w.put(static_cast<uint64_t>(padding), 1);
    w.put(rng_(), 1);
    w.put(static_cast<uint64_t>(spec_.mode), 2);
    w.put(spec_.mode == 1 ? static_cast<uint64_t>(f.extension) : spec_.usual ? 0 : rng_(), 2);  // (means nothing without joint stereo)
    w.put(rights, 2);
    w.put(0, 2);
    if (crc) w.put(rng_(), 16);  // (nobody looks at it)
    w.put(static_cast<uint64_t>(f.own - f.begin), mpeg1 ? 9 : 8);
    w.put(rng_(), mpeg1 ? (f.channels == 1 ? 5 : 3) : f.channels);
    if (mpeg1)
      for (int c = 0; c < f.channels; c++)
        for (bool shared : f.shared[c]) w.put(shared, 1);
    for (int i = 0; i < spec_.granules(); i++) {
      for (int c = 0; c < f.channels; c++) {
        const Granule& g = f.g[i][c];
        w.put(static_cast<uint64_t>(g.bits), 12);
        w.put(static_cast<uint64_t>(g.pairs), 9);
        w.put(static_cast<uint64_t>(g.gain), 8);
        w.put(static_cast<uint64_t>(g.compress), mpeg1 ? 4 : 9);
        w.put(g.block != 0, 1);
        if (g.block) {
          w.put(static_cast<uint64_t>(g.block), 2);
          w.put(g.mixed, 1);
          for (int k = 0; k < 2; k++) w.put(static_cast<uint64_t>(g.table[k]), 5);
          for (int gain : g.windowGain) w.put(static_cast<uint64_t>(gain), 3);
        } else {
          for (int t : g.table) w.put(static_cast<uint64_t>(t), 5);
          w.put(static_cast<uint64_t>(g.region[0]), 4);
          w.put(static_cast<uint64_t>(g.region[1]), 3);
        }
        if (mpeg1) w.put(g.preflag, 1);
        w.put(g.coarse, 1);
        w.put(static_cast<uint64_t>(g.quadTable), 1);
      }
    }
    OM_CHECK(static_cast<int>(b.size()) == 4 + (crc ? 2 : 0) + spec_.side());
    return b;
  }

  Spec spec_;
  Rng rng_;
  Granule before_[2];
};

inline Stream write(const Spec& spec) { return Writer(spec).write(); }

// ---- playing -------------------------------------------------------------------

struct Sound {
  std::vector<double> l, r;

  int64_t frames() const { return static_cast<int64_t>(l.size()); }
  Sound part(int64_t from, int64_t to = INT64_MAX) const {
    const auto a = static_cast<ptrdiff_t>(from), b = static_cast<ptrdiff_t>(std::min(to, frames()));
    return {std::vector<double>(l.begin() + a, l.begin() + b), std::vector<double>(r.begin() + a, r.begin() + b)};
  }
  Sound then(const Sound& s) const {
    Sound all = *this;
    all.l.insert(all.l.end(), s.l.begin(), s.l.end());
    all.r.insert(all.r.end(), s.r.begin(), s.r.end());
    return all;
  }
  static Sound silence(int64_t n) { return {std::vector<double>(static_cast<size_t>(n)), std::vector<double>(static_cast<size_t>(n))}; }
};

// The frames one after the other, in a file of `channels`.
class Player {
 public:
  explicit Player(int channels) : channels_(channels), channel_(2) {}

  void play(int rate, const Frame& f) {
    for (int i = 0; i < (rate < 3 ? 2 : 1); i++) {
      double x[2][kLines] = {}, y[2][kLines] = {};
      if (!f.g[i][0].lost) {
        for (int c = 0; c < f.channels; c++) dequantize(rate, f.g[i][c], x[c]);
        if (f.extension) joint(rate, f.extension, f.g[i][1], x[0], x[1]);
      }
      for (int c = 0; c < f.channels; c++) synthesize(channel_[static_cast<size_t>(c)], rate, f.g[i][c], x[c], y[c]);
      for (int n = 0; n < kLines; n++) {
        const double l = y[0][n], r = f.channels == 1 ? l : y[1][n];
        sound_.l.push_back(channels_ == 1 ? (l + r) / 2 : l);
        sound_.r.push_back(channels_ == 1 ? (l + r) / 2 : r);
      }
    }
  }
  const Sound& sound() const { return sound_; }

 private:
  static constexpr double kPi = std::numbers::pi;

  struct Channel {
    double overlap[32][18] = {};
    double v[1024] = {};
  };
  struct Cosines {
    double wide[36][18], narrow[12][6], bank[64][32], window[4][36], d[512];

    Cosines() {
      for (int i = 0; i < 36; i++)
        for (int k = 0; k < 18; k++) wide[i][k] = std::cos(kPi / 72 * (2 * i + 1 + 18) * (2 * k + 1));
      for (int i = 0; i < 12; i++)
        for (int k = 0; k < 6; k++) narrow[i][k] = std::cos(kPi / 24 * (2 * i + 1 + 6) * (2 * k + 1));
      for (int i = 0; i < 64; i++)
        for (int k = 0; k < 32; k++) bank[i][k] = std::cos(kPi / 64 * (16 + i) * (2 * k + 1));
      for (int i = 0; i < 36; i++) {
        const double normal = std::sin(kPi / 36 * (i + 0.5));
        window[0][i] = normal;
        window[1][i] = i < 18 ? normal : i < 24 ? 1 : i < 30 ? std::sin(kPi / 12 * (i - 18 + 0.5)) : 0;
        window[2][i] = i < 12 ? std::sin(kPi / 12 * (i + 0.5)) : 0;
        window[3][i] = i < 6 ? 0 : i < 12 ? std::sin(kPi / 12 * (i - 6 + 0.5)) : i < 18 ? 1 : normal;
      }
      for (int i = 0; i < 512; i++) d[i] = (i <= 256 ? kWindow[i] : (i & 63) ? -kWindow[512 - i] : kWindow[512 - i]) / 65536.0;
    }
  };

  static void joint(int rate, int extension, const Granule& right, double* l, double* r) {
    const std::vector<Band> bands = bandsOf(rate, right);
    const int count = static_cast<int>(bands.size()), windows = bands.back().window < 0 ? 1 : 3;
    bool heard[3] = {};  // the right channel, from the top, in each window
    for (int b = count - 1; b >= 0; b--) {
      const Band& band = bands[static_cast<size_t>(b)];
      if (std::any_of(right.x + band.from, right.x + band.to, [](int v) { return v != 0; })) {
        if (band.window < 0) heard[0] = heard[1] = heard[2] = true;
        else heard[band.window] = true;
      }
      const bool covered = band.window < 0 ? heard[0] || heard[1] || heard[2] : heard[band.window];
      const int by = b < count - windows ? b : b - windows;  // the last band goes with the one before
      const int position = right.scale[by];
      const bool legal = rate < 3 ? position < 7 : !right.scaleBits[by] || position != (1 << right.scaleBits[by]) - 1;
      if ((extension & 1) && !covered && legal) {
        double left = 1, other = 1;
        if (rate < 3) {
          const double ratio = std::tan(position * kPi / 12);
          left = position == 6 ? 1 : ratio / (1 + ratio);
          other = position == 6 ? 0 : 1 / (1 + ratio);
          gSeen.position1[position]++;
        } else {
          const double step = (right.compress & 1) ? std::sqrt(0.5) : std::sqrt(std::sqrt(0.5));
          if (position % 2) left = std::pow(step, (position + 1) / 2);
          else other = std::pow(step, position / 2);
          gSeen.position2[right.compress & 1][position]++;
        }
        for (int n = band.from; n < band.to; n++) {
          r[n] = l[n] * other;
          l[n] *= left;
        }
        continue;
      }
      if ((extension & 1) && !covered) (rate < 3 ? gSeen.position1[7] : gSeen.noPosition2)++;
      if (!(extension & 2)) continue;
      gSeen.middle++;
      for (int n = band.from; n < band.to; n++) {
        const double m = l[n], s = r[n];
        l[n] = (m + s) / std::sqrt(2.0);
        r[n] = (m - s) / std::sqrt(2.0);
      }
    }
  }

  static void synthesize(Channel& ch, int rate, const Granule& g, const double* lines, double* out) {
    static const Cosines t;
    double x[kLines] = {};
    for (const Band& b : bandsOf(rate, g)) {
      const int width = b.to - b.from;
      for (int n = 0; n < width; n++) x[b.window < 0 ? b.from + n : b.from - b.window * width + 3 * n + b.window] = lines[b.from + n];
    }
    for (int sb = 1; sb <= (g.block != 2 ? 31 : g.mixed ? 1 : 0); sb++) {
      for (int i = 0; i < 8; i++) {
        const double cs = 1 / std::sqrt(1 + kAlias[i] * kAlias[i]), ca = kAlias[i] * cs;
        double& up = x[18 * sb - 1 - i];
        double& down = x[18 * sb + i];
        const double u = up * cs - down * ca;
        down = down * cs + up * ca;
        up = u;
      }
    }
    double samples[18][32];
    for (int sb = 0; sb < 32; sb++) {
      const double* s = x + 18 * sb;
      const int block = g.mixed && sb < 2 ? 0 : g.block;
      double z[36] = {};
      for (int w = 0; w < 3 && block == 2; w++) {
        for (int i = 0; i < 12; i++)
          for (int k = 0; k < 6; k++) z[6 + 6 * w + i] += s[3 * k + w] * t.narrow[i][k] * t.window[2][i];
      }
      for (int i = 0; i < 36 && block != 2; i++)
        for (int k = 0; k < 18; k++) z[i] += s[k] * t.wide[i][k] * t.window[block][i];
      for (int i = 0; i < 18; i++) {
        const double v = z[i] + ch.overlap[sb][i];
        samples[i][sb] = (i & sb & 1) ? -v : v;
        ch.overlap[sb][i] = z[18 + i];
      }
    }
    for (int slot = 0; slot < 18; slot++, out += 32) {
      std::copy_backward(ch.v, ch.v + 960, ch.v + 1024);
      for (int i = 0; i < 64; i++) {
        ch.v[i] = 0;
        for (int k = 0; k < 32; k++) ch.v[i] += t.bank[i][k] * samples[slot][k];
      }
      for (int j = 0; j < 32; j++)
        for (int i = 0; i < 8; i++) out[j] += ch.v[128 * i + j] * t.d[64 * i + j] + ch.v[128 * i + 96 + j] * t.d[64 * i + 32 + j];
    }
  }

  int channels_;
  std::vector<Channel> channel_;
  Sound sound_;
};

// Frames [from, to) of a stream, where the ones before are not in the file.
inline Sound play(const Stream& s, size_t from = 0, size_t to = SIZE_MAX) {
  Player p(s.spec.channels());
  for (size_t i = from; i < std::min(to, s.frames.size()); i++) {
    Frame f = s.frames[i];
    int64_t at = 8 * (f.begin - s.frames[from].own);
    for (int k = 0; k < s.spec.granules(); k++) {
      const bool sharing = std::any_of(&f.shared[0][0], &f.shared[0][0] + 8, [](bool v) { return v; });
      f.g[k][0].lost = at < 0 || (k && sharing && f.g[0][0].lost);
      for (int c = 0; c < f.channels; c++) at += f.g[k][c].bits;
    }
    p.play(s.spec.rate, f);
  }
  return p.sound();
}

}  // namespace mp3test
