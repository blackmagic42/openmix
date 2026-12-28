// Key of a track (owner: analysis): port of src/js/key.js. The spectrum of
// each frame becomes a chroma of 12 notes (three sub-bins per semitone, for
// the tuning), compared with the major and minor key profiles.
//
// key.js runs a complex FFT of 8192 points on the real signal; here the even
// and odd samples go through one complex FFT of 4096 points, twice as fast.
// The spectra agree to about 1e-15, the frames are chosen and weighted with
// the same rules.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "analysis_internal.h"

namespace om {
namespace analysis {
namespace {

constexpr int kFft = 8192;  // about 1 Hz per bin: separates the low notes
constexpr int kHalf = kFft / 2;
constexpr int kFrameHop = 4096;
constexpr double kMaxFrames = 1400;  // about 12 min at the full hop, sampled beyond that
constexpr int kMidiLo = 36;          // C2 (65 Hz)
constexpr int kSemis = 60;           // 5 octaves: C2 to B6
constexpr int kSub = 3;              // sub-bins per semitone
constexpr int kNotes = kSemis * kSub;

// Key profiles of key.js: an approximation of the libKeyFinder v2.1 tone
// profiles by Ibrahim Sha'ath (only these weights are reused, no KeyFinder
// code; see "Credits" in README.md), and its slight minor bias.
constexpr double kProfiles[2][12] = {
    {7.23900502618145, 3.5035183304246, 3.5844599761337, 2.84511477063833, 5.81898391564628, 4.55865043428244,
     2.4477861994943, 6.99473684210526, 3.39106280193237, 4.55614242247193, 4.0739247311828, 4.45932095553986},
    {7.00255325900951, 3.14360210696459, 4.35904551201406, 5.4041866908751, 3.67234855610808, 4.08971222914409,
     3.9079187555457, 6.2068325136939, 3.63167721694189, 2.87065311391596, 5.35643002212298, 3.83555012908213}};
constexpr double kMinorBias = 0.1;

double pearson(const double* a, const double* b) noexcept {
  double ma = 0, mb = 0;
  for (int i = 0; i < 12; i++) {
    ma += a[i];
    mb += b[i];
  }
  ma /= 12;
  mb /= 12;
  double num = 0, da = 0, db = 0;
  for (int i = 0; i < 12; i++) {
    const double x = a[i] - ma;
    const double y = b[i] - mb;
    num += x * y;
    da += x * x;
    db += y * y;
  }
  return da != 0 && db != 0 ? num / std::sqrt(da * db) : 0;
}

}  // namespace

struct KeyAccumulator::Tables {
  std::vector<int> rev;          // bit reversal of the 4096-point FFT
  std::vector<double> wr, wi;    // twiddles of the stage of half size h: [h, 2h)
  std::vector<double> cosN, sinN;  // exp(-2 pi i k / 8192)
  std::vector<double> window;
  std::vector<int> note;       // spectrum bin -> lower sub-bin (-1: below the first one)
  std::vector<float> weight;   // share of the upper one
  int top = 0;                 // last spectrum bin used

  Tables() : rev(kHalf), wr(kHalf), wi(kHalf), cosN(kHalf), sinN(kHalf), window(kFft) {
    int bits = 0;
    while ((1 << bits) < kHalf) bits++;
    for (int i = 0; i < kHalf; i++) {
      int r = 0;
      for (int b = 0; b < bits; b++) r |= ((i >> b) & 1) << (bits - 1 - b);
      rev[i] = r;
    }
    for (int h = 1; h < kHalf; h <<= 1) {
      for (int k = 0; k < h; k++) {
        wr[h + k] = std::cos((kPi * k) / h);
        wi[h + k] = -std::sin((kPi * k) / h);
      }
    }
    for (int k = 0; k < kHalf; k++) {
      cosN[k] = std::cos((2 * kPi * k) / kFft);
      sinN[k] = -std::sin((2 * kPi * k) / kFft);
    }
    for (int i = 0; i < kFft; i++) window[i] = 0.5 - 0.5 * std::cos((2 * kPi * i) / (kFft - 1));
    // Spectrum bin -> two neighboring semitone sub-bins (a note between two
    // bins is not lost). Sub-bin 3 s + 1 is exactly on the note.
    top = std::min(kHalf - 1, static_cast<int>(std::ceil(
                                  (440 * std::pow(2.0, (kMidiLo + kSemis - 69) / 12.0) * kFft) / kKeyRate)) + 2);
    note.assign(static_cast<std::size_t>(top) + 1, -1);
    weight.assign(static_cast<std::size_t>(top) + 1, 0.0f);
    for (int k = 2; k <= top; k++) {
      const double f = (static_cast<double>(k) * kKeyRate) / kFft;
      const double midi = 69 + 12 * std::log2(f / 440);
      const double u = (midi - kMidiLo) * kSub + 1;
      const double j = std::floor(u);
      if (j < -1 || j >= kNotes) continue;
      note[k] = static_cast<int>(j);
      weight[k] = static_cast<float>(u - j);
    }
  }
};

const KeyAccumulator::Tables& KeyAccumulator::tables() {
  static const Tables t;
  return t;
}

KeyAccumulator::KeyAccumulator() : re_(kHalf), im_(kHalf) { fifo_.reserve(kFft); }
KeyAccumulator::~KeyAccumulator() = default;

void KeyAccumulator::append(const float* mono, std::size_t n) {
  while (n > 0) {
    const std::size_t take = std::min(n, static_cast<std::size_t>(kFft) - fifo_.size());
    fifo_.insert(fifo_.end(), mono, mono + take);
    mono += take;
    n -= take;
    if (fifo_.size() == static_cast<std::size_t>(kFft)) {
      analyzeFrame(fifo_.data());
      fifo_.erase(fifo_.begin(), fifo_.begin() + kFrameHop);
    }
  }
}

void KeyAccumulator::analyzeFrame(const float* x) {
  const Tables& t = tables();
  double* re = re_.data();
  double* im = im_.data();
  for (int i = 0; i < kHalf; i++) {
    const int j = t.rev[i];
    re[j] = x[2 * i] * t.window[2 * i];
    im[j] = x[2 * i + 1] * t.window[2 * i + 1];
  }
  // first two stages together (the twiddles are 1 and -i)
  for (int a = 0; a < kHalf; a += 4) {
    const double r0 = re[a] + re[a + 1], i0 = im[a] + im[a + 1];
    const double r1 = re[a] - re[a + 1], i1 = im[a] - im[a + 1];
    const double r2 = re[a + 2] + re[a + 3], i2 = im[a + 2] + im[a + 3];
    const double r3 = re[a + 2] - re[a + 3], i3 = im[a + 2] - im[a + 3];
    re[a] = r0 + r2;
    im[a] = i0 + i2;
    re[a + 1] = r1 + i3;
    im[a + 1] = i1 - r3;
    re[a + 2] = r0 - r2;
    im[a + 2] = i0 - i2;
    re[a + 3] = r1 - i3;
    im[a + 3] = i1 + r3;
  }
  for (int h = 4; h < kHalf; h <<= 1) {
    const double* wr = t.wr.data() + h;
    const double* wi = t.wi.data() + h;
    for (int start = 0; start < kHalf; start += 2 * h) {
      double* __restrict ar = re + start;
      double* __restrict ai = im + start;
      double* __restrict br = ar + h;
      double* __restrict bi = ai + h;
      for (int k = 0; k < h; k++) {
        const double xr = br[k] * wr[k] - bi[k] * wi[k];
        const double xi = br[k] * wi[k] + bi[k] * wr[k];
        br[k] = ar[k] - xr;
        bi[k] = ai[k] - xi;
        ar[k] += xr;
        ai[k] += xi;
      }
    }
  }

  double notes[kNotes] = {};
  for (int k = 2; k <= t.top; k++) {
    // spectrum of the real signal: even samples + exp(-2 pi i k / 8192) x odd ones
    const int m = kHalf - k;
    const double er = 0.5 * (re[k] + re[m]), ei = 0.5 * (im[k] - im[m]);
    const double dr = 0.5 * (im[k] + im[m]), di = 0.5 * (re[m] - re[k]);
    const double xr = er + dr * t.cosN[k] - di * t.sinN[k];
    const double xi = ei + dr * t.sinN[k] + di * t.cosN[k];
    const double mag = std::sqrt(xr * xr + xi * xi);
    const int j = t.note[k];
    const double w = t.weight[k];
    if (j >= 0) notes[j] += mag * (1 - w);
    if (j + 1 < kNotes) notes[j + 1] += mag * w;
  }
  Frame frame;
  for (const double v : notes) frame.energy += v;
  if (frame.energy > 0) {
    // every frame weighs the same: a melodic break counts as much as a drop
    for (int j = 0; j < kNotes; j++) {
      float& c = frame.c[j % kBins36];
      c = static_cast<float>(c + notes[j] / frame.energy);
    }
  } else {
    frame.energy = 0;
  }
  frames_.push_back(frame);
}

KeyResult KeyAccumulator::result(uint64_t length) const {
  if (length < static_cast<uint64_t>(kFft)) return {};
  const uint64_t total = std::min<uint64_t>((length - kFft) / kFrameHop + 1, frames_.size());
  if (total < 8) return {};
  const double stride = std::max(1.0, static_cast<double>(total) / kMaxFrames);
  std::vector<const Frame*> chosen;
  std::vector<double> energies;
  for (double f = 0; f < static_cast<double>(total); f += stride) {
    const Frame& frame = frames_[static_cast<std::size_t>(f)];
    if (!(frame.energy > 0)) continue;
    chosen.push_back(&frame);
    energies.push_back(frame.energy);
  }
  if (chosen.empty()) return {};
  std::sort(energies.begin(), energies.end());
  const double med = energies[energies.size() >> 1];
  double sum[kBins36] = {};
  int used = 0;
  for (const Frame* frame : chosen) {
    if (frame->energy < med * 0.1) continue;  // silence or fade
    for (int j = 0; j < kBins36; j++) sum[j] += frame->c[j];
    used++;
  }
  if (used < 4) return {};
  // Tuning: the offset (-1/3, 0, +1/3 of a semitone) that gathers the most
  // energy; a track tuned to 432 Hz or slowed down keeps its key.
  int offset = 1;
  double best = -1;
  for (int o = 0; o < kSub; o++) {
    double e = 0;
    for (int c = 0; c < 12; c++) e += sum[c * kSub + o];
    if (e > best) {
      best = e;
      offset = o;
    }
  }
  double chroma[12];
  for (int c = 0; c < 12; c++) chroma[c] = sum[c * kSub + offset];
  KeyResult out = keyFromChroma(chroma);
  out.tuning = static_cast<double>(offset - 1) / kSub;
  return out;
}

}  // namespace analysis

KeyResult keyFromChroma(const double chroma[12]) {
  using namespace analysis;
  double scores[24];
  for (int mode = 0; mode < 2; mode++) {
    for (int t = 0; t < 12; t++) {
      double rotated[12];
      for (int i = 0; i < 12; i++) rotated[i] = kProfiles[mode][(i - t + 12) % 12];
      scores[t + mode * 12] = pearson(chroma, rotated) + (mode ? kMinorBias : 0);
    }
  }
  int first = 0;
  for (int i = 1; i < 24; i++) {
    if (scores[i] > scores[first]) first = i;
  }
  int second = first == 0 ? 1 : 0;
  for (int i = 0; i < 24; i++) {
    if (i != first && scores[i] > scores[second]) second = i;
  }
  KeyResult out;
  out.found = true;
  out.code = first;
  out.score = scores[first];
  out.confidence = scores[first] - scores[second];
  return out;
}

}  // namespace om
