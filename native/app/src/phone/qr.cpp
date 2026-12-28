#include "phone/qr.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

namespace omapp {
namespace {

struct Spec {
  int data;
  int ecc;
  int blocks1, data1;
  int blocks2, data2;
};

// Correction M. The two groups keep their original order for interleaving.
constexpr Spec kSpecs[10] = {
    {16, 10, 1, 16, 0, 0},   {28, 16, 1, 28, 0, 0},   {44, 26, 1, 44, 0, 0},
    {64, 18, 2, 32, 0, 0},   {86, 24, 2, 43, 0, 0},   {108, 16, 4, 27, 0, 0},
    {124, 18, 4, 31, 0, 0},  {154, 22, 2, 38, 2, 39}, {182, 22, 3, 36, 2, 37},
    {216, 26, 4, 43, 1, 44},
};

struct Matrix {
  int size = 0;
  std::vector<uint8_t> dark;
  std::vector<uint8_t> function;

  explicit Matrix(int version) : size(17 + 4 * version), dark(static_cast<size_t>(size * size)), function(dark.size()) {}
  size_t at(int x, int y) const { return static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x); }
  void set(int x, int y, bool on, bool isFunction = true) {
    const size_t i = at(x, y);
    dark[i] = on ? 1 : 0;
    if (isFunction) function[i] = 1;
  }
};

uint8_t multiply(uint8_t a, uint8_t b) {
  unsigned z = 0;
  for (int i = 7; i >= 0; i--) {
    z = (z << 1) ^ ((z >> 7) * 0x11d);
    z ^= ((b >> i) & 1) * a;
  }
  return static_cast<uint8_t>(z);
}

std::vector<uint8_t> generator(int degree) {
  std::vector<uint8_t> out{1};
  uint8_t root = 1;
  for (int i = 0; i < degree; i++) {
    std::vector<uint8_t> next(out.size() + 1, 0);
    for (size_t j = 0; j < out.size(); j++) {
      next[j] ^= out[j];
      next[j + 1] ^= multiply(out[j], root);
    }
    out = std::move(next);
    root = multiply(root, 2);
  }
  return out;
}

std::vector<uint8_t> remainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& gen) {
  std::vector<uint8_t> out(data.size() + gen.size() - 1, 0);
  std::copy(data.begin(), data.end(), out.begin());
  for (size_t i = 0; i < data.size(); i++) {
    const uint8_t factor = out[i];
    if (!factor) continue;
    for (size_t j = 0; j < gen.size(); j++) out[i + j] ^= multiply(gen[j], factor);
  }
  return std::vector<uint8_t>(out.end() - static_cast<std::ptrdiff_t>(gen.size() - 1), out.end());
}

void bits(std::vector<uint8_t>& out, unsigned value, int count) {
  for (int i = count - 1; i >= 0; i--) out.push_back(static_cast<uint8_t>((value >> i) & 1));
}

std::vector<uint8_t> codewords(const std::vector<uint8_t>& bitsOut) {
  std::vector<uint8_t> out;
  out.reserve((bitsOut.size() + 7) / 8);
  for (size_t i = 0; i < bitsOut.size(); i += 8) {
    uint8_t v = 0;
    for (size_t j = 0; j < 8 && i + j < bitsOut.size(); j++) v = static_cast<uint8_t>((v << 1) | bitsOut[i + j]);
    if (bitsOut.size() - i < 8) v = static_cast<uint8_t>(v << (8 - (bitsOut.size() - i)));
    out.push_back(v);
  }
  return out;
}

void finder(Matrix& m, int left, int top) {
  for (int dy = -1; dy <= 7; dy++) {
    for (int dx = -1; dx <= 7; dx++) {
      const int x = left + dx, y = top + dy;
      if (x < 0 || y < 0 || x >= m.size || y >= m.size) continue;
      const bool inside = dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6;
      const bool on = inside && (dx == 0 || dx == 6 || dy == 0 || dy == 6 || (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4));
      m.set(x, y, on);
    }
  }
}

void alignment(Matrix& m, int cx, int cy) {
  if ((cx == 6 && cy == 6) || (cx == 6 && cy == m.size - 7) || (cx == m.size - 7 && cy == 6)) return;  // finder corners
  for (int dy = -2; dy <= 2; dy++) {
    for (int dx = -2; dx <= 2; dx++) {
      m.set(cx + dx, cy + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
    }
  }
}

void format(Matrix& m, int mask) {
  const int data = mask;  // correction M has format bits 00
  int rem = data;
  for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
  const int value = ((data << 10) | rem) ^ 0x5412;
  const auto bit = [&](int i) { return ((value >> i) & 1) != 0; };
  for (int i = 0; i <= 5; i++) m.set(8, i, bit(i));
  m.set(8, 7, bit(6));
  m.set(8, 8, bit(7));
  m.set(7, 8, bit(8));
  for (int i = 9; i < 15; i++) m.set(14 - i, 8, bit(i));
  for (int i = 0; i < 8; i++) m.set(m.size - 1 - i, 8, bit(i));
  for (int i = 8; i < 15; i++) m.set(8, m.size - 15 + i, bit(i));
  m.set(8, m.size - 8, true);
}

void versionInformation(Matrix& m, int version) {
  if (version < 7) return;
  int rem = version;
  for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1f25);
  const int value = (version << 12) | rem;
  for (int i = 0; i < 18; i++) {
    const bool on = ((value >> i) & 1) != 0;
    const int a = m.size - 11 + i % 3, b = i / 3;
    m.set(a, b, on);
    m.set(b, a, on);
  }
}

Matrix baseMatrix(int version) {
  Matrix m(version);
  finder(m, 0, 0);
  finder(m, m.size - 7, 0);
  finder(m, 0, m.size - 7);
  for (int i = 8; i < m.size - 8; i++) {
    m.set(6, i, i % 2 == 0);
    m.set(i, 6, i % 2 == 0);
  }
  static constexpr int kAlign[10][3] = {{0, 0, 0}, {6, 18, 0}, {6, 22, 0}, {6, 26, 0}, {6, 30, 0},
                                        {6, 34, 0}, {6, 22, 38}, {6, 24, 42}, {6, 26, 46}, {6, 28, 50}};
  const int count = version == 1 ? 0 : version < 7 ? 2 : 3;
  for (int i = 0; i < count; i++) {
    for (int j = 0; j < count; j++) alignment(m, kAlign[version - 1][i], kAlign[version - 1][j]);
  }
  format(m, 0);  // reserve both copies before placing the data
  versionInformation(m, version);
  return m;
}

bool masked(int mask, int x, int y) {
  switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (y / 2 + x / 3) % 2 == 0;
    case 5: return (x * y) % 2 + (x * y) % 3 == 0;
    case 6: return ((x * y) % 2 + (x * y) % 3) % 2 == 0;
    default: return ((x + y) % 2 + (x * y) % 3) % 2 == 0;
  }
}

void placeData(Matrix& m, const std::vector<uint8_t>& data) {
  size_t bit = 0;
  for (int right = m.size - 1; right >= 1; right -= 2) {
    if (right == 6) right = 5;
    for (int vertical = 0; vertical < m.size; vertical++) {
      for (int j = 0; j < 2; j++) {
        const int x = right - j;
        const int y = ((right + 1) & 2) == 0 ? m.size - 1 - vertical : vertical;
        const size_t at = m.at(x, y);
        if (m.function[at]) continue;
        const bool on = bit < data.size() * 8 && ((data[bit / 8] >> (7 - bit % 8)) & 1) != 0;
        m.set(x, y, on, false);
        bit++;
      }
    }
  }
}

int penalty(const Matrix& m) {
  int out = 0;
  for (int pass = 0; pass < 2; pass++) {
    for (int outer = 0; outer < m.size; outer++) {
      int runColor = -1, run = 0;
      for (int inner = 0; inner < m.size; inner++) {
        const int color = pass == 0 ? m.dark[m.at(inner, outer)] : m.dark[m.at(outer, inner)];
        if (color == runColor) {
          run++;
        } else {
          if (run >= 5) out += 3 + run - 5;
          runColor = color;
          run = 1;
        }
      }
      if (run >= 5) out += 3 + run - 5;
    }
  }
  for (int y = 0; y + 1 < m.size; y++) {
    for (int x = 0; x + 1 < m.size; x++) {
      const uint8_t c = m.dark[m.at(x, y)];
      if (c == m.dark[m.at(x + 1, y)] && c == m.dark[m.at(x, y + 1)] && c == m.dark[m.at(x + 1, y + 1)]) out += 3;
    }
  }
  static constexpr uint8_t kPatterns[2][11] = {{0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1}, {1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0}};
  for (int pass = 0; pass < 2; pass++) {
    for (int outer = 0; outer < m.size; outer++) {
      for (int first = 0; first + 11 <= m.size; first++) {
        for (const auto& pattern : kPatterns) {
          bool same = true;
          for (int i = 0; i < 11; i++) {
            const uint8_t c = pass == 0 ? m.dark[m.at(first + i, outer)] : m.dark[m.at(outer, first + i)];
            same = same && c == pattern[i];
          }
          if (same) out += 40;
        }
      }
    }
  }
  int dark = 0;
  for (const uint8_t c : m.dark) dark += c;
  const int total = m.size * m.size;
  out += (std::abs(dark * 20 - total * 10) / total) * 10;
  return out;
}

}  // namespace

std::optional<QrCode> qrEncode(std::string_view utf8, std::optional<int> mask) {
  if (mask && (*mask < 0 || *mask > 7)) return std::nullopt;
  int version = 0;
  for (int v = 1; v <= 10; v++) {
    const int countBits = v == 10 ? 16 : 8;
    const size_t used = 4 + static_cast<size_t>(countBits) + utf8.size() * 8;
    if (used <= static_cast<size_t>(kSpecs[v - 1].data) * 8) {
      version = v;
      break;
    }
  }
  if (!version) return std::nullopt;
  const Spec& spec = kSpecs[version - 1];
  std::vector<uint8_t> dataBits;
  bits(dataBits, 4, 4);  // byte mode
  bits(dataBits, static_cast<unsigned>(utf8.size()), version == 10 ? 16 : 8);
  for (const unsigned char c : utf8) bits(dataBits, c, 8);
  const size_t capacity = static_cast<size_t>(spec.data) * 8;
  for (int i = 0; i < 4 && dataBits.size() < capacity; i++) dataBits.push_back(0);
  while (dataBits.size() % 8) dataBits.push_back(0);
  std::vector<uint8_t> data = codewords(dataBits);
  for (uint8_t pad = 0xec; data.size() < static_cast<size_t>(spec.data); pad ^= 0xec ^ 0x11) data.push_back(pad);

  std::vector<std::vector<uint8_t>> blocks, corrections;
  size_t first = 0;
  const auto gen = generator(spec.ecc);
  for (int group = 0; group < 2; group++) {
    const int count = group == 0 ? spec.blocks1 : spec.blocks2;
    const int length = group == 0 ? spec.data1 : spec.data2;
    for (int i = 0; i < count; i++) {
      std::vector<uint8_t> block(data.begin() + static_cast<std::ptrdiff_t>(first), data.begin() + static_cast<std::ptrdiff_t>(first + length));
      first += static_cast<size_t>(length);
      corrections.push_back(remainder(block, gen));
      blocks.push_back(std::move(block));
    }
  }
  std::vector<uint8_t> interleaved;
  const size_t longest = static_cast<size_t>(std::max(spec.data1, spec.data2));
  for (size_t i = 0; i < longest; i++) {
    for (const auto& block : blocks) {
      if (i < block.size()) interleaved.push_back(block[i]);
    }
  }
  for (size_t i = 0; i < static_cast<size_t>(spec.ecc); i++) {
    for (const auto& block : corrections) interleaved.push_back(block[i]);
  }
  const int remainderBits = version == 1 ? 0 : version <= 6 ? 7 : 0;
  if (remainderBits) interleaved.push_back(0);  // its high seven bits are the remainder, the last one is not placed

  Matrix base = baseMatrix(version);
  placeData(base, interleaved);
  int chosen = mask.value_or(0), best = -1;
  Matrix result = base;
  for (int candidate = 0; candidate < 8; candidate++) {
    if (mask && candidate != *mask) continue;
    Matrix trial = base;
    for (int y = 0; y < trial.size; y++) {
      for (int x = 0; x < trial.size; x++) {
        const size_t at = trial.at(x, y);
        if (!trial.function[at] && masked(candidate, x, y)) trial.dark[at] ^= 1;
      }
    }
    format(trial, candidate);
    const int score = penalty(trial);
    if (best < 0 || score < best) {
      best = score;
      chosen = candidate;
      result = std::move(trial);
    }
    if (mask) break;
  }
  return QrCode{version, chosen, result.size, std::move(result.dark)};
}

}  // namespace omapp
