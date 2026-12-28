// Tempo and beat grid (owner: analysis): port of src/js/bpm.js, operation for
// operation, so that a track analyzed here gets the grid the JavaScript
// analysis gave it. bpm.js explains every rule and threshold (they were
// measured against Rekordbox grids); the comments here only name the steps.
//
// JavaScript details that matter:
//  - Float32Array stores round to float, everything else is double, and sums
//    run in the same order;
//  - a write outside a typed array is ignored: a phase that rounds just below
//    0 is dropped, not counted in the first bin;
//  - Array.sort is stable and `>` keeps the first of equal candidates.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "analysis_internal.h"

namespace om {
namespace analysis {
namespace {

constexpr double kHopSec = static_cast<double>(kBassHop) / kBassRate;
// Values closer than this to an integer are recomputed with the exact
// divisions (see addPhases).
constexpr double kNearInteger = 1e-9;

struct Series {
  std::vector<double> t, w;  // times (s) and weights
  std::size_t size() const noexcept { return t.size(); }
};

struct Candidate {
  double bpm = 0;
  double s1 = 0, s2 = 0;  // sharpness of the phase peak: bass power, transients
  bool ternary = false;
};

struct PhasePeak {
  double score = 0, phase = 0;
};

struct WindowPeak {
  bool found = false;
  double phase = 0, score = 0, mass = 0, total = 0;
};

double circularDistance(double a, double b, double p) noexcept {
  double d = std::fmod(std::fabs(a - b), p);
  if (d > p / 2) d = p - d;
  return d;
}

double median(std::vector<double>& v) {
  std::sort(v.begin(), v.end());
  return v[v.size() >> 1];
}

// ---------------------------------------------------------------------------
// Circular phase histogram
// ---------------------------------------------------------------------------
class PhaseHistogram {
 public:
  // hist[bin of (t mod p)] += w for every point, smoothed over +-3 bins.
  void build(double p, const double* ts, const double* ws, std::size_t n, bool byModulo) {
    bins_ = std::max(48, static_cast<int>(roundJs(p / 0.002)));
    const std::size_t size = static_cast<std::size_t>(bins_) + 2 * kPad;
    if (raw_.size() < size) {
      raw_.resize(size);
      smooth_.resize(size);
    }
    std::fill(raw_.begin(), raw_.begin() + static_cast<std::ptrdiff_t>(size), 0.0);
    double* h = raw_.data() + kPad;
    if (byModulo) {
      for (std::size_t i = 0; i < n; i++) {
        double ph = std::fmod(ts[i], p);
        if (ph < 0) ph += p;
        h[binOf(ph, p)] += ws[i];
      }
    } else {
      addPhases(p, ts, ws, n, h);
    }
    // wrap around (this also discards what fell in bin -1)
    for (int i = 1; i <= kSmooth; i++) {
      h[-i] = h[bins_ - i];
      h[bins_ - 1 + i] = h[i - 1];
    }
    double* s = smooth_.data();
    const int count = bins_;
    for (int i = 0; i < count; i++) {
      s[i] = h[i - 3] + h[i - 2] * 2 + h[i - 1] * 3 + h[i] * 4 + h[i + 1] * 3 + h[i + 2] * 2 + h[i + 3];
    }
  }

  int bins() const noexcept { return bins_; }
  double at(int i) const noexcept { return smooth_[static_cast<std::size_t>(i)]; }
  double before(int i) const noexcept { return at(i > 0 ? i - 1 : bins_ - 1); }
  double after(int i) const noexcept { return at(i + 1 < bins_ ? i + 1 : 0); }

  // Phase of a peak at bin i, refined between the bins.
  double phaseOf(int i, double best, double p) const noexcept {
    const double d = vertex(before(i), best, after(i));
    return std::fmod(std::fmod(((i + 0.5 + d) / bins_) * p, p) + p, p);
  }

 private:
  static constexpr int kSmooth = 3;
  static constexpr int kPad = 4;

  int binOf(double ph, double p) const noexcept {
    return static_cast<int>(std::min(static_cast<double>(bins_ - 1), std::floor((ph / p) * bins_)));
  }

  void addOne(double p, double t, double w, double* h) const noexcept {
    const double ph = t - std::floor(t / p) * p;
    h[binOf(ph, p)] += w;  // (-1 when ph rounded below 0)
  }

  // bpm.js: ph = t - floor(t / p) * p; bin = min(bins - 1, floor((ph / p) * bins)).
  // The two divisions are the cost of the whole tempo sweep (about 3,500
  // candidates over 40,000 points). Multiplying by the reciprocals gives the
  // same bin unless a value lies so close to an integer that the rounding
  // could change its floor: only those points take the divisions.
  void addPhases(double p, const double* ts, const double* ws, std::size_t n, double* h) const noexcept {
    const double inv = 1.0 / p;
    const double scale = bins_ * inv;
    std::size_t i = 0;
#if defined(OM_FPENV_X86)
    const __m128d vp = _mm_set1_pd(p), vInv = _mm_set1_pd(inv), vScale = _mm_set1_pd(scale);
    const __m128d half = _mm_set1_pd(0.5), limit = _mm_set1_pd(0.5 - kNearInteger);
    const __m128d noSign = _mm_castsi128_pd(_mm_set_epi32(0x7fffffff, -1, 0x7fffffff, -1));
    for (; i + 1 < n; i += 2) {
      const __m128d t = _mm_loadu_pd(ts + i);
      const __m128d q = _mm_mul_pd(t, vInv);
      const __m128d turns = _mm_cvtepi32_pd(_mm_cvttpd_epi32(q));
      const __m128d x = _mm_mul_pd(_mm_sub_pd(t, _mm_mul_pd(turns, vp)), vScale);
      const __m128i bin = _mm_cvttpd_epi32(x);
      const __m128d fq = _mm_and_pd(noSign, _mm_sub_pd(_mm_sub_pd(q, turns), half));
      const __m128d fx = _mm_and_pd(noSign, _mm_sub_pd(_mm_sub_pd(x, _mm_cvtepi32_pd(bin)), half));
      const __m128d safe = _mm_and_pd(_mm_cmplt_pd(fq, limit), _mm_cmplt_pd(fx, limit));
      if (_mm_movemask_pd(safe) == 3) {
        h[_mm_cvtsi128_si32(bin)] += ws[i];
        h[_mm_cvtsi128_si32(_mm_shuffle_epi32(bin, 1))] += ws[i + 1];
      } else {
        addOne(p, ts[i], ws[i], h);
        addOne(p, ts[i + 1], ws[i + 1], h);
      }
    }
#else
    for (; i < n; i++) {
      const double q = ts[i] * inv;
      const double turns = static_cast<double>(static_cast<int>(q));
      const double x = (ts[i] - turns * p) * scale;
      const int bin = static_cast<int>(x);
      if (std::fabs(q - turns - 0.5) < 0.5 - kNearInteger && std::fabs(x - bin - 0.5) < 0.5 - kNearInteger) {
        h[bin] += ws[i];
      } else {
        addOne(p, ts[i], ws[i], h);
      }
    }
#endif
    for (; i < n; i++) addOne(p, ts[i], ws[i], h);
  }

  int bins_ = 0;
  std::vector<double> raw_, smooth_;
};

// ---------------------------------------------------------------------------
// The detection
// ---------------------------------------------------------------------------
class TempoDetector {
 public:
  TempoDetector(const std::vector<float>& bass, const TransientEnvelope& transients, const TempoRange& range,
                const std::atomic<bool>* cancel)
      : env_(bass), tr_(transients), cancel_(cancel) {
    lo_ = range.lo > 0 ? range.lo : 85;
    hi_ = range.hi > 0 ? range.hi : 170;
    foldHi_ = std::max(hi_ * 1.06, 180.0);
  }

  TempoResult run() {
    TempoResult out;
    const double seconds = std::min(tr_.duration(), kTempoMaxSec);
    const double length = std::floor(seconds * kBassRate);
    if (length < kBassRate * 5) return out;  // too short
    nH_ = std::min(static_cast<int>(std::floor(length / kBassHop)), static_cast<int>(env_.size()));
    if (nH_ < 200) return out;
    dur_ = length / kBassRate;
    if (!findOnsets()) return out;
    double bpm0 = 0;
    if (!autocorrelate(bpm0)) return out;
    bpm0 = chooseOctave(bpm0);
    period_ = 60 / bpm0;
    offset_ = bestPhase();
    regress(bpm0);
    offset_ -= std::floor(offset_ / period_) * period_;
    buildTransients(seconds);
    if (times_.size() >= 40 && dur_ > 30) findRigidGrid();
    if (cancelled()) {
      out.cancelled = true;
      return out;
    }

    std::vector<double> beats;
    if (rigid_) {
      for (double t = rigidPhase_; t < dur_ + period_ * 0.5 && beats.size() < 6000; t += period_) {
        beats.push_back(roundJs(t * 10000) / 10000);
      }
    } else {
      beats = trackBeats();
    }
    realign(beats);
    if (!rigid_ && beats.size() > 8) smoothOutliers(beats);
    keepOctave(beats);

    double bpmOut = 60 / period_;
    if (rigid_) {
      bpmOut = rigidBpm_;
    } else if (beats.size() > 8) {
      std::vector<double> gaps = intervals(beats);
      const double med = median(gaps);
      if (med > 0) bpmOut = 60 / med;
    }
    out.found = true;
    out.barAnchor = barAnchor(beats);
    out.bpm = roundJs(bpmOut * 1000) / 1000;
    out.beatOffset = !beats.empty() ? beats[0] : roundJs(offset_ * 10000) / 10000;
    out.rigid = rigid_;
    out.q = rigidDev_;
    if (beats.size() > 8) out.beats = std::move(beats);
    return out;
  }

 private:
  bool cancelled() const noexcept { return cancel_ && cancel_->load(std::memory_order_relaxed); }
  // Float32Array[j] || 0
  double onsetAt(int j) const noexcept { return j >= 0 && j < nH_ ? onset_[static_cast<std::size_t>(j)] : 0.0; }
  double envAt(int j) const noexcept { return j >= 0 && j < nH_ ? env_[static_cast<std::size_t>(j)] : 0.0; }
  double onsetVertex(int j) const noexcept { return vertex(onsetAt(j - 1), onsetAt(j), onsetAt(j + 1)); }
  static std::vector<double> intervals(const std::vector<double>& v) {
    std::vector<double> out;
    out.reserve(v.size());
    for (std::size_t i = 1; i < v.size(); i++) out.push_back(v[i] - v[i - 1]);
    return out;
  }

  // Rises of the bass energy, then their peaks (threshold lowered until
  // there are enough) at sub-millisecond positions.
  bool findOnsets() {
    onset_.assign(static_cast<std::size_t>(nH_), 0.0f);
    for (int j = 1; j < nH_; j++) {
      onset_[j] = static_cast<float>(std::max(0.0, static_cast<double>(env_[j]) - static_cast<double>(env_[j - 1])));
    }
    maxO_ = 0;
    for (int j = 0; j < nH_; j++) maxO_ = std::max(maxO_, static_cast<double>(onset_[j]));
    if (maxO_ <= 0) return false;
    constexpr int kMinGap = 50;  // 0.25 s: 240 BPM max
    for (double thr = maxO_ * 0.5; thr > maxO_ * 0.06; thr *= 0.72) {
      peaks_.clear();
      int last = -kMinGap;
      for (int j = 2; j < nH_ - 2; j++) {
        if (onset_[j] > thr && onset_[j] >= onset_[j - 1] && onset_[j] >= onset_[j + 1] && j - last >= kMinGap) {
          peaks_.push_back(j);
          last = j;
        }
      }
      if (peaks_.size() >= 60) break;
    }
    if (peaks_.size() < 8) return false;
    times_.reserve(peaks_.size());
    for (const int j : peaks_) times_.push_back(((j + 0.5 + onsetVertex(j)) * kBassHop) / kBassRate);
    return true;
  }

  // Autocorrelation of the onset strength, reinforced by twice the lag.
  bool autocorrelate(double& bpm0) {
    const int acMin = std::max(4, static_cast<int>(std::floor((60 / hi_) / kHopSec)));
    const int acMax = std::min(nH_ - 10, static_cast<int>(std::ceil((60 / lo_) / kHopSec)));
    if (acMax <= acMin + 2) return false;
    const int acLen = std::min(nH_, static_cast<int>(std::floor(240 / kHopSec)));  // 4 min is enough
    const int acTop = std::min(acMax * 2 + 1, nH_ - 2);
    std::vector<float> ac(static_cast<std::size_t>(acTop) + 1, 0.0f);
    const float* o = onset_.data();
    // Four lags side by side: each sum still runs in order.
    for (int lag = acMin; lag <= acTop; lag += 4) {
      const int count = std::min(4, acTop - lag + 1);
      double s[4] = {0, 0, 0, 0};
      const int common = std::min(acLen, nH_ - (lag + 3));
      int j = 0;
      double s0 = 0, s1 = 0, s2 = 0, s3 = 0;
      for (; j < common; j++) {
        const double v = o[j];
        s0 += v * o[j + lag];
        s1 += v * o[j + lag + 1];
        s2 += v * o[j + lag + 2];
        s3 += v * o[j + lag + 3];
      }
      s[0] = s0;
      s[1] = s1;
      s[2] = s2;
      s[3] = s3;
      const int done = std::max(0, common);
      for (int k = 0; k < count; k++) {
        const int limit = std::min(acLen, nH_ - (lag + k));
        for (int i = done; i < limit; i++) s[k] += static_cast<double>(o[i]) * o[i + lag + k];
        ac[static_cast<std::size_t>(lag + k)] = static_cast<float>(s[k]);
      }
    }
    auto at = [&](int lag) -> double { return lag >= 0 && lag <= acTop ? ac[static_cast<std::size_t>(lag)] : 0.0; };
    int bestLag = acMin;
    double bestScore = -1;
    for (int lag = acMin; lag <= acMax; lag++) {
      const double score = at(lag) + 0.5 * (lag * 2 <= acTop ? at(lag * 2) : 0);
      if (score > bestScore) {
        bestScore = score;
        bestLag = lag;
      }
    }
    bpm0 = 60 / ((bestLag + vertex(at(bestLag - 1), at(bestLag), at(bestLag + 1))) * kHopSec);
    return true;
  }

  // The octave whose beat is closest to the median gap between onsets.
  double chooseOctave(double bpm0) const {
    if (times_.size() <= 10) return bpm0;
    std::vector<double> gaps = intervals(times_);
    const double med = median(gaps);
    if (!(med > 0)) return bpm0;
    const double bpmMed = 60 / med;
    double best = bpm0;
    double bestD = std::fabs(std::log(bpm0 / bpmMed));
    for (const double c : {bpm0 / 2, bpm0 * 2}) {
      if (c < 60 || c > foldHi_) continue;
      const double d = std::fabs(std::log(c / bpmMed));
      if (d < bestD) {
        bestD = d;
        best = c;
      }
    }
    return best;
  }

  // The phase that maximizes the onset strength at the expected positions.
  double bestPhase() const {
    const double periodH = (period_ * kBassRate) / kBassHop;
    constexpr int kSteps = 64;
    const int spanH = std::min(nH_, 40 * kBassRate / kBassHop);
    double best = 0;
    double bestScore = -1;
    for (int s = 0; s < kSteps; s++) {
      const double off0 = (periodH * s) / kSteps;
      double score = 0;
      for (double x = off0; x < spanH; x += periodH) {
        const int j = static_cast<int>(roundJs(x));
        double m = 0;
        for (int d = -1; d <= 1; d++) m = std::max(m, onsetAt(j + d));
        score += m;
      }
      if (score > bestScore) {
        bestScore = score;
        best = off0;
      }
    }
    return (best * kBassHop) / kBassRate;
  }

  // Linear regression on the real onset positions (3 passes, narrower window).
  void regress(double bpm0) {
    for (const double win : {0.22, 0.15, 0.12}) {
      std::vector<double> ks, ts;
      double kMin = std::numeric_limits<double>::infinity();
      double kMax = -kMin;
      for (const double t : times_) {
        const double k = roundJs((t - offset_) / period_);
        const double res = t - (offset_ + k * period_);
        if (std::fabs(res) < period_ * win) {
          ks.push_back(k);
          ts.push_back(t);
          kMin = std::min(kMin, k);
          kMax = std::max(kMax, k);
        }
      }
      if (ks.size() < 12 || kMax - kMin < 16) break;
      const double n = static_cast<double>(ks.size());
      double sk = 0, st = 0, skk = 0, skt = 0;
      for (std::size_t i = 0; i < ks.size(); i++) {
        sk += ks[i];
        st += ts[i];
        skk += ks[i] * ks[i];
        skt += ks[i] * ts[i];
      }
      const double denom = n * skk - sk * sk;
      if (denom == 0) break;
      const double b = (n * skt - sk * st) / denom;
      const double a = (st - b * sk) / n;
      const double nb = 60 / b;
      if (!std::isfinite(nb) || std::fabs(nb - bpm0) > 3) break;
      period_ = b;
      offset_ = a;
    }
  }

  // Wideband onsets of the original signal, and the two weighted series the
  // phase histograms use: continuous bass power and sharp transients.
  void buildTransients(double seconds) {
    const double osr = tr_.sampleRate;
    const int wn = static_cast<int>(
        std::min(std::floor(std::min(static_cast<double>(tr_.frames), seconds * osr) / tr_.hop),
                 static_cast<double>(tr_.peaks.size())));
    wons_.assign(static_cast<std::size_t>(wn), 0.0f);
    const std::vector<float>& w = tr_.peaks;
    for (int j = 1; j < wn; j++) {
      wons_[j] = static_cast<float>(std::max(0.0, static_cast<double>(w[j]) - static_cast<double>(w[j - 1])));
    }
    wHopSec_ = tr_.hop / osr;

    bassPower_.t.reserve(static_cast<std::size_t>(nH_ / 2 + 1));
    bassPower_.w.reserve(static_cast<std::size_t>(nH_ / 2 + 1));
    for (int j = 0; j < nH_; j += 2) {
      bassPower_.t.push_back(j * kHopSec);
      bassPower_.w.push_back(static_cast<double>(env_[j]) * static_cast<double>(env_[j]));
    }

    double wMax = 0;
    for (int j = 1; j < wn - 1; j++) wMax = std::max(wMax, static_cast<double>(wons_[j]));
    const int gap = static_cast<int>(roundJs(0.1 / wHopSec_));
    int last = -gap;
    for (int j = 1; j < wn - 1; j++) {
      if (wons_[j] >= wons_[j - 1] && wons_[j] >= wons_[j + 1] && wons_[j] > wMax * 0.12 && j - last >= gap) {
        transients_.t.push_back(j * wHopSec_);
        transients_.w.push_back(wons_[j]);
        last = j;
      }
    }
  }

  // Strongest wideband onset around a time (s).
  bool transientNear(double center, double radius, double& t) const {
    const int wn = static_cast<int>(wons_.size());
    const int r = std::max(1, static_cast<int>(roundJs(radius / wHopSec_)));
    const int jc = static_cast<int>(roundJs(center / wHopSec_));
    int bj = -1;
    float bv = 0;
    for (int j = std::max(1, jc - r); j <= std::min(wn - 2, jc + r); j++) {
      if (wons_[j] > bv) {
        bv = wons_[j];
        bj = j;
      }
    }
    if (bj <= 0) return false;
    t = (bj + vertex(wons_[bj - 1], wons_[bj], wons_[bj + 1])) * wHopSec_;
    return true;
  }

  PhasePeak phasePeak(double p, const Series& s) {
    hist_.build(p, s.t.data(), s.w.data(), s.size(), false);
    int bestI = 0;
    double best = -1;
    for (int i = 0; i < hist_.bins(); i++) {
      if (hist_.at(i) > best) {
        best = hist_.at(i);
        bestI = i;
      }
    }
    return {best, hist_.phaseOf(bestI, best, p)};
  }

  // Peak of the histogram inside a circular window [lo, hi].
  WindowPeak windowPeak(double p, const double* ts, const double* ws, std::size_t n, double lo, double hi) {
    hist_.build(p, ts, ws, n, true);
    WindowPeak out;
    double size = std::fmod(hi - lo, p);
    if (size < 0) size += p;
    int bestI = -1;
    double best = -1;
    for (int i = 0; i < hist_.bins(); i++) {
      const double s = hist_.at(i);
      out.total += s;
      double x = std::fmod(((i + 0.5) / hist_.bins()) * p - lo, p);
      if (x < 0) x += p;
      if (x <= size) {
        out.mass += s;
        if (s > best) {
          best = s;
          bestI = i;
        }
      }
    }
    if (bestI < 0 || best <= 0) return out;
    out.found = true;
    out.score = best;
    out.phase = hist_.phaseOf(bestI, best, p);
    return out;
  }

  Candidate dual(double bpm, bool ternary = false) {
    const double p = 60 / bpm;
    return {bpm, phasePeak(p, bassPower_).score, phasePeak(p, transients_).score, ternary};
  }

  // The constant tempo that best aligns ALL the onsets of the track, locked
  // on the integer BPM, then its phase, then the proof that it never slides.
  void findRigidGrid() {
    const double bpmEst = 60 / period_;
    struct Basin {
      double center, span;
      bool ternary;
    };
    std::vector<Basin> octaves;
    for (const double c : {bpmEst, bpmEst * 2, bpmEst / 2}) {
      if (c >= 40 && c <= 240) octaves.push_back({c, 1.2, false});
    }
    for (const double r : {1.5, 1 / 1.5, 4.0 / 3, 0.75}) {
      const double c = bpmEst * r;
      if (c >= lo_ - 1 && c <= hi_ + 1) octaves.push_back({c, 3, true});
    }
    for (std::size_t i = octaves.size(); i-- > 1;) {
      std::size_t first = 0;
      while (!(std::fabs(octaves[first].center - octaves[i].center) < 0.5)) first++;
      if (first < i) octaves.erase(octaves.begin() + static_cast<std::ptrdiff_t>(i));
    }
    std::vector<Candidate> cands;
    for (const Basin& o : octaves) {
      for (double c = std::max(40.0, o.center - o.span); c <= o.center + o.span; c += 0.01) {
        if (cancelled()) return;
        cands.push_back(dual(c, o.ternary));
      }
    }
    // The whole range competes too: a coarse pass, then the 3 best basins.
    {
      std::vector<Candidate> coarse;
      for (double c = lo_; c <= hi_; c += 0.5) coarse.push_back(dual(c));
      double cm1 = 0, cm2 = 0;
      for (const Candidate& x : coarse) {
        cm1 = std::max(cm1, x.s1);
        cm2 = std::max(cm2, x.s2);
      }
      auto score = [&](const Candidate& x) { return (cm1 != 0 ? x.s1 / cm1 : 0) + (cm2 != 0 ? x.s2 / cm2 : 0); };
      std::vector<Candidate> tops;
      for (const Candidate& x : coarse) {
        auto basin = std::find_if(tops.begin(), tops.end(),
                                  [&](const Candidate& t) { return std::fabs(t.bpm - x.bpm) < 2.5; });
        if (basin == tops.end()) {
          tops.push_back(x);
        } else if (score(x) > score(*basin)) {
          *basin = x;
        }
      }
      std::stable_sort(tops.begin(), tops.end(),
                       [&](const Candidate& a, const Candidate& b) { return score(a) > score(b); });
      if (tops.size() > 3) tops.resize(3);
      for (const Candidate& t : tops) {
        for (double c = std::max(lo_, t.bpm - 0.6); c <= std::min(hi_, t.bpm + 0.6); c += 0.02) {
          if (cancelled()) return;
          cands.push_back(dual(c));
        }
      }
    }
    double m1 = 0, m2 = 0;
    for (const Candidate& x : cands) {
      m1 = std::max(m1, x.s1);
      m2 = std::max(m2, x.s2);
    }
    auto comb = [&](const Candidate& x) { return (m1 != 0 ? x.s1 / m1 : 0) + (m2 != 0 ? x.s2 / m2 : 0); };
    const Candidate* octave = nullptr;    // best octave (a real 190 exists)
    const Candidate* inRange = nullptr;   // best octave inside the range
    const Candidate* ternary = nullptr;   // best ternary (already inside the range)
    for (const Candidate& x : cands) {
      if (!x.ternary) {
        if (!octave || comb(x) > comb(*octave)) octave = &x;
        if (x.bpm >= lo_ - 1 && x.bpm <= hi_ + 1 && (!inRange || comb(x) > comb(*inRange))) inRange = &x;
      } else if (!ternary || comb(x) > comb(*ternary)) {
        ternary = &x;
      }
    }
    const Candidate* pick = octave;
    if (inRange && octave && comb(*inRange) >= comb(*octave) * 0.7) pick = inRange;
    if (ternary && (!pick || comb(*ternary) >= comb(*pick) * 1.15)) pick = ternary;
    if (!pick) return;
    Candidate best = *pick;
    if (best.bpm > foldHi_) {  // a double tempo: refine around the half
      const double h0 = best.bpm / 2;
      Candidate hb = dual(h0);
      for (double c = h0 - 0.1; c <= h0 + 0.1; c += 0.01) {
        const Candidate x = dual(c);
        if (comb(x) > comb(hb)) hb = x;
      }
      best = hb;
    }
    const double snaps[2] = {roundJs(best.bpm), roundJs(best.bpm * 2) / 2};
    for (const double snap : snaps) {
      if (std::fabs(snap - best.bpm) < 0.005) break;
      const Candidate sc = dual(snap);
      if (comb(sc) >= comb(best) * 0.97) {
        best = sc;
        break;
      }
    }

    // Anchor: the phase peak of the bass power, then back to the transient
    // just before it (the attack of the kick).
    const double p = 60 / best.bpm;
    const double phiBass = phasePeak(p, bassPower_).phase;
    const WindowPeak kick = windowPeak(p, transients_.t.data(), transients_.w.data(), transients_.size(),
                                       phiBass - 0.09, phiBass + 0.005);
    const double phase = kick.found ? kick.phase : std::fmod(phiBass - 0.03 + p, p);
    period_ = p;
    offset_ = phase;

    // Constant tempo? Every chunk of the track must keep the same phase.
    const int chunks = std::max(4, std::min(10, static_cast<int>(std::floor(dur_ / 30))));
    const std::vector<double> devBass = chunkDeviations(bassPower_, phiBass, 50, p, chunks);
    const std::vector<double> devSharp = chunkDeviations(transients_, phase, 20, p, chunks);
    std::vector<double> devs;
    for (int c = 0; c < chunks; c++) {
      const double a = devBass[static_cast<std::size_t>(c)], b = devSharp[static_cast<std::size_t>(c)];
      if (a >= 0 && b >= 0) devs.push_back(std::min(a, b));
      else if (a >= 0) devs.push_back(a);
      else if (b >= 0) devs.push_back(b);
    }
    std::sort(devs.begin(), devs.end());
    const std::size_t n = devs.size();
    const bool ok = (n >= 3 && devs[n >> 1] <= 0.015 && devs[(n * 3) / 4] <= 0.03) ||
                    (n == 2 && devs[0] <= 0.01 && devs[1] <= 0.02);
    rigidDev_ = n ? static_cast<int>(roundJs(devs[n >> 1] * 1000)) : 1000;
    if (ok) {
      rigid_ = true;
      rigidBpm_ = roundJs(best.bpm * 100) / 100;
      rigidPhase_ = phase;
      period_ = 60 / rigidBpm_;
    }
  }

  // Distance between the phase of each chunk and `phi` (-1 = the chunk says
  // nothing: nearly silent, or no peak near phi).
  std::vector<double> chunkDeviations(const Series& s, double phi, std::size_t minCount, double p, int chunks) {
    const double clen = dur_ / chunks;
    double total = 0;
    for (const double w : s.w) total += w;
    std::vector<double> out(static_cast<std::size_t>(chunks), -1.0);
    std::size_t k0 = 0;
    for (int c = 0; c < chunks; c++) {
      const double t1 = (c + 1) * clen;
      const std::size_t from = k0;
      double mass = 0;
      while (k0 < s.size() && s.t[k0] < t1) mass += s.w[k0++];
      if (k0 - from < minCount || mass < (total / chunks) * 0.15) continue;
      const WindowPeak r = windowPeak(p, s.t.data() + from, s.w.data() + from, k0 - from, phi - p / 5, phi + p / 5);
      if (!r.found || r.mass < r.total * 0.08) continue;
      out[static_cast<std::size_t>(c)] = circularDistance(r.phase, phi, p);
    }
    return out;
  }

  // Strongest bass onset near a predicted beat (strength x closeness).
  bool onsetNear(double center, double radius, double& t, double& strength) const {
    const int j0 = std::max(2, static_cast<int>(roundJs((center - radius) * kBassRate / kBassHop)));
    const int j1 = static_cast<int>(
        std::min(static_cast<double>(nH_ - 3), roundJs((center + radius) * kBassRate / kBassHop)));
    const double jc = (center * kBassRate) / kBassHop;
    const double jr = (radius * kBassRate) / kBassHop;
    int bj = -1;
    double bScore = 0;
    for (int j = j0; j <= j1; j++) {
      if (onset_[j] >= onset_[j - 1] && onset_[j] >= onset_[j + 1]) {
        const double x = (j - jc) / jr;
        const double score = onset_[j] * std::max(0.1, 1 - x * x);
        if (score > bScore) {
          bScore = score;
          bj = j;
        }
      }
    }
    if (bj < 0) return false;
    t = ((bj + 0.5 + onsetVertex(bj)) * kBassHop) / kBassRate;
    strength = onset_[bj];
    return true;
  }

  struct Section {
    double a, b;  // s
  };

  // Sections with bass; the breaks between them are bridged afterwards.
  std::vector<Section> findSections() const {
    const int segStep = std::max(1, static_cast<int>(roundJs(0.25 / kHopSec)));
    const int nSegs = std::max(1, nH_ / segStep);
    std::vector<float> energy(static_cast<std::size_t>(nSegs));
    for (int s = 0; s < nSegs; s++) {
      double acc = 0;
      const int j0 = s * segStep;
      for (int j = j0; j < j0 + segStep && j < nH_; j++) acc += env_[j];
      energy[s] = static_cast<float>(acc / segStep);
    }
    std::vector<float> sorted = energy;
    std::sort(sorted.begin(), sorted.end());
    const std::size_t ref = static_cast<std::size_t>(std::floor(nSegs * 0.8));
    const double refE = ref < sorted.size() ? sorted[ref] : 0.0;
    std::vector<char> active(static_cast<std::size_t>(nSegs));
    for (int s = 0; s < nSegs; s++) active[s] = energy[s] > refE * 0.22;
    auto runEnd = [&](int from) {
      int j = from;
      while (j < nSegs && active[j] == active[from]) j++;
      return j;
    };
    constexpr int kHoleMax = 8, kIsleMin = 6;  // 2 s, 1.5 s
    for (int i = 0; i < nSegs;) {  // fill small holes
      const int j = runEnd(i);
      if (!active[i] && i > 0 && j < nSegs && j - i <= kHoleMax) std::fill(active.begin() + i, active.begin() + j, char(1));
      i = j;
    }
    for (int i = 0; i < nSegs;) {  // remove isolated islands
      const int j = runEnd(i);
      if (active[i] && j - i < kIsleMin) std::fill(active.begin() + i, active.begin() + j, char(0));
      i = j;
    }
    std::vector<Section> out;
    for (int i = 0; i < nSegs;) {
      const int j = runEnd(i);
      if (active[i]) out.push_back({i * segStep * kHopSec, j * segStep * kHopSec});
      i = j;
    }
    if (out.empty()) out.push_back({0, dur_});
    return out;
  }

  // First kick of a section: the strongest onset of its first 2.5 seconds.
  double anchorIn(double a, double b) const {
    const int j0 = std::max(2, static_cast<int>(roundJs(a / kHopSec)));
    const int j1 = std::min(nH_ - 3, static_cast<int>(roundJs(std::min(b, a + 2.5) / kHopSec)));
    int bj = -1;
    float bv = 0;
    for (int j = j0; j <= j1; j++) {
      if (onset_[j] > bv && onset_[j] >= onset_[j - 1] && onset_[j] >= onset_[j + 1]) {
        bv = onset_[j];
        bj = j;
      }
    }
    return bj < 0 ? a : (bj + onsetVertex(bj)) * kHopSec;
  }

  // Beat by beat tracking, for a tempo that really varies.
  std::vector<double> trackBeats() const {
    constexpr std::size_t kMaxBeats = 5000;
    std::vector<double> beats;
    auto push = [&](double t) { beats.push_back(roundJs(t * 1000) / 1000); };
    double p = period_;
    for (const Section& sec : findSections()) {
      double anchor = anchorIn(sec.a, sec.b);
      if (!beats.empty()) {
        const double last = beats.back();
        if (anchor <= last + p * 0.5) {
          anchor = last + p;  // touching sections: simple continuity
        } else {
          // Bridging the break: a whole number of beats spread evenly
          const double gapBeats = std::max(1.0, roundJs((anchor - last) / p));
          const double step = (anchor - last) / gapBeats;
          if (step > p * 0.7 && step < p * 1.3) {
            for (double g = 1; g < gapBeats; g++) push(last + g * step);
          } else {
            for (double tb = last + p; tb < anchor - p * 0.6; tb += p) push(tb);
          }
        }
      } else if (anchor > p * 0.6) {
        // Back from the first anchor to the start of the file
        std::vector<double> pre;
        for (double tb = anchor - p; tb > 0.02; tb -= p) pre.push_back(tb);
        for (std::size_t i = pre.size(); i-- > 0;) push(pre[i]);
      }
      double t = anchor;
      bool hasPrev = !beats.empty();
      double prev = hasPrev ? beats.back() : 0;
      while (t < sec.b + p * 0.5 && beats.size() < kMaxBeats) {
        double found = 0, strength = 0;
        const double bt = onsetNear(t, p * 0.15, found, strength) && strength > maxO_ * 0.03 ? found : t;
        if (beats.empty() || bt > beats.back() + p * 0.3) push(bt);
        if (hasPrev) {
          const double d = bt - prev;
          if (d > p * 0.7 && d < p * 1.3) p = 0.92 * p + 0.08 * d;  // gentle adaptation
        }
        prev = bt;
        hasPrev = true;
        t = bt + p;
      }
    }
    if (!beats.empty()) {
      for (double tb = beats.back() + p; tb < dur_ + p * 0.5 && beats.size() < kMaxBeats; tb += p) push(tb);
    }
    return beats;
  }

  // The bass filter delays the onsets by a few ms: back to the transients of
  // the original signal (one shift for a rigid grid, beat by beat otherwise).
  void realign(std::vector<double>& beats) const {
    if (beats.size() <= 8) return;
    if (rigid_) {
      std::vector<double> deltas;
      for (const double b : beats) {
        double t = 0;
        if (transientNear(b, 0.014, t)) deltas.push_back(t - b);
      }
      if (deltas.size() < 16) return;
      const double shift = median(deltas);
      if (std::fabs(shift) <= 0.016) {
        for (double& b : beats) b = roundJs((b + shift) * 10000) / 10000;
      }
    } else {
      for (double& b : beats) {
        double t = 0;
        if (transientNear(b, 0.014, t) && std::fabs(t - b) <= 0.016) b = roundJs(t * 1000) / 1000;
      }
    }
  }

  static void smoothOutliers(std::vector<double>& beats) {
    std::vector<double> gaps = intervals(beats);
    const double med = median(gaps);
    for (int pass = 0; pass < 2; pass++) {
      for (std::size_t k = 1; k + 1 < beats.size(); k++) {
        const double expected = (beats[k - 1] + beats[k + 1]) / 2;
        if (std::fabs(beats[k] - expected) > med * 0.15) beats[k] = roundJs(expected * 1000) / 1000;
      }
    }
  }

  // A grid above the ceiling keeps every other beat, the strongest parity.
  void keepOctave(std::vector<double>& beats) {
    if (beats.size() <= 16) return;
    std::vector<double> gaps = intervals(beats);
    const double med = median(gaps);
    if (!(med > 0 && 60 / med > foldHi_)) return;
    double strength[2] = {0, 0};
    for (std::size_t k = 0; k < beats.size(); k++) {
      const int j = static_cast<int>(roundJs(beats[k] / kHopSec));
      strength[k % 2] += std::max(std::max(onsetAt(j - 1), onsetAt(j)), onsetAt(j + 1));
    }
    const std::size_t parity = strength[1] > strength[0] ? 1 : 0;
    std::size_t kept = 0;
    for (std::size_t k = parity; k < beats.size(); k += 2) beats[kept++] = beats[k];
    beats.resize(kept);
    period_ *= 2;
    if (rigid_) rigidBpm_ = roundJs((rigidBpm_ / 2) * 100) / 100;
  }

  // The downbeat (strongest beat modulo 4), then the bar where phrases start.
  int barAnchor(const std::vector<double>& beats) const {
    const std::size_t n = beats.size();
    if (n <= 32) return 0;
    std::vector<double> strength(n), energy(n), novelty(n, 0.0);
    for (std::size_t k = 0; k < n; k++) {
      const int j = static_cast<int>(roundJs(beats[k] / kHopSec));
      for (int d = -1; d <= 1; d++) {
        strength[k] = std::max(strength[k], onsetAt(j + d));
        energy[k] = std::max(energy[k], envAt(j + d));
      }
    }
    for (std::size_t k = 8; k + 8 < n; k++) {
      double prev = 0, next = 0;
      for (std::size_t d = 1; d <= 8; d++) {
        prev += energy[k - d];
        next += energy[k + d - 1];
      }
      novelty[k] = std::max(0.0, (next - prev) / 8);
    }
    double s4[4] = {0, 0, 0, 0};
    for (std::size_t k = 0; k < n; k++) s4[k % 4] += strength[k] + novelty[k] * 2;
    std::size_t p4 = 0;
    for (std::size_t i = 1; i < 4; i++) {
      if (s4[i] > s4[p4]) p4 = i;
    }
    double s16[4] = {0, 0, 0, 0};
    for (std::size_t k = p4; k < n; k += 4) s16[(k / 4) % 4] += novelty[k];
    std::size_t q = 0;
    for (std::size_t i = 1; i < 4; i++) {
      if (s16[i] > s16[q]) q = i;
    }
    return static_cast<int>(p4 + q * 4);
  }

  const std::vector<float>& env_;
  const TransientEnvelope& tr_;
  const std::atomic<bool>* cancel_;
  double lo_ = 85, hi_ = 170, foldHi_ = 180;
  int nH_ = 0;
  double dur_ = 0;
  std::vector<float> onset_;
  double maxO_ = 0;
  std::vector<int> peaks_;
  std::vector<double> times_;
  double period_ = 0, offset_ = 0;
  std::vector<float> wons_;
  double wHopSec_ = 0;
  Series bassPower_, transients_;
  PhaseHistogram hist_;
  bool rigid_ = false;
  double rigidBpm_ = 0, rigidPhase_ = 0;
  int rigidDev_ = -1;
};

}  // namespace

TempoResult detectTempo(const std::vector<float>& bass, const TransientEnvelope& transients, const TempoRange& range,
                        const std::atomic<bool>* cancel) {
  return TempoDetector(bass, transients, range, cancel).run();
}

}  // namespace analysis

GridAlignment alignImportedGrid(const TransientEnvelope& transients, const std::vector<double>& beats) {
  using analysis::roundJs;
  GridAlignment out;
  out.beats = beats;
  const std::vector<float>& w = transients.peaks;
  const int wn = static_cast<int>(w.size());
  if (beats.size() < 8 || wn < 100) return out;
  std::vector<float> wons(w.size(), 0.0f);
  for (int j = 1; j < wn; j++) {
    wons[j] = static_cast<float>(std::max(0.0, static_cast<double>(w[j]) - static_cast<double>(w[j - 1])));
  }
  const double hopSec = static_cast<double>(transients.hop) / transients.sampleRate;
  const int r = static_cast<int>(roundJs(0.08 / hopSec));  // +-80 ms: covers 0 / +-26 / +-51 ms
  std::vector<double> deltas;
  for (const double b : beats) {
    const double center = roundJs(b / hopSec);
    if (!(center >= 2 && center < wn - 2)) continue;
    const int jc = static_cast<int>(center);
    int bj = -1;
    float bv = 0;
    for (int j = std::max(1, jc - r); j <= std::min(wn - 2, jc + r); j++) {
      if (wons[j] > bv) {
        bv = wons[j];
        bj = j;
      }
    }
    if (bj > 0) deltas.push_back(bj * hopSec - b);
  }
  if (deltas.size() < 16) return out;
  std::sort(deltas.begin(), deltas.end());
  const double shift = deltas[deltas.size() >> 1];
  // under 4 ms it is not a decoder offset, beyond 80 ms it is suspicious
  if (std::fabs(shift) < 0.004 || std::fabs(shift) > 0.08) return out;
  for (double& b : out.beats) b = roundJs((b + shift) * 10000) / 10000;
  out.shift = shift;
  return out;
}

}  // namespace om
