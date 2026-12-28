// The single pass over a track (owner: analysis): each block of source frames
// goes through the transients at the source's rate, the three color filters
// at 16 kHz and, at 8 kHz, the bass of the tempo detection and the mono
// signal of the key. The 8 kHz frames are read from the source, not from the
// 16 kHz ones: the position of an AudioBufferSourceNode accumulates its own
// rounding at each rate.
#include <algorithm>
#include <cmath>
#include <utility>

#include "analysis_internal.h"

namespace om {
namespace {

using analysis::BiquadPair;
using analysis::KeyAccumulator;
using analysis::LinearReader;
using analysis::Pair;
using analysis::foldAbs;
using analysis::kBassHop;
using analysis::kBassRate;
using analysis::kKeyMaxSec;
using analysis::kKeyRate;
using analysis::kTempoMaxSec;
using analysis::loadFloats;
using dsp::BiquadType;

constexpr int kBandRate = 16000;  // waveform.js: enough for the colors
constexpr int kBandHop = kBandRate / BandPeaks::kPerSecond;
constexpr std::size_t kScratch = 512;  // frames rendered per pass
constexpr uint64_t kBassMaxFrames = static_cast<uint64_t>(kTempoMaxSec) * kBassRate;
constexpr uint64_t kKeyMaxFrames = static_cast<uint64_t>(kKeyMaxSec) * kKeyRate;
static_assert(kKeyRate == kBassRate, "the bass and the key share one reader");

// Lowpass or highpass with the default Q of a BiquadFilterNode (1 dB). Chromium
// converts the decibels to a FLOAT ratio; dsp::webAudioBiquad keeps a double,
// which sounds the same but changes the last bit of some samples.
BiquadPair passFilter(BiquadType type, double rate, double frequency) {
  const double resonance = static_cast<float>(std::pow(10.0, 1.0 / 20));
  const double theta = kPi * (frequency / (0.5 * rate));
  const double alpha = std::sin(theta) / (2 * resonance);
  const double cosw = std::cos(theta);
  const double sign = type == BiquadType::Lowpass ? -1 : 1;
  const double beta = (1 + sign * cosw) / 2;
  return BiquadPair(dsp::detail::normalized(beta, -sign * 2 * beta, beta, 1 + alpha, -2 * cosw, 1 - alpha));
}

}  // namespace

struct TrackAnalyzer::Impl {
  Impl(int sampleRate, const TrackAnalysisOptions& o)
      : options(o),
        rate(sampleRate),
        bandReader(sampleRate, kBandRate),
        low(passFilter(BiquadType::Lowpass, kBandRate, 200)),
        // AudioParam values are floats: 0.35 is not exact
        mid(dsp::webAudioBiquad(BiquadType::Bandpass, kBandRate, 630, static_cast<double>(0.35f), 0)),
        high(passFilter(BiquadType::Highpass, kBandRate, 2000)),
        bassReader(sampleRate, kBassRate),
        bassLow(passFilter(BiquadType::Lowpass, kBassRate, 150)),
        bassHigh(passFilter(BiquadType::Highpass, kBassRate, 35)) {
    transients.sampleRate = sampleRate;
    transients.hop = std::max(1, static_cast<int>(std::floor(sampleRate * 0.002)));
  }

  void append(const float* x, std::size_t n) {
    const dsp::FpEnvGuard guard;
    dsp::flushDenormals();
    float out[2 * kScratch];
    const float* before = tail + 2;
    if (options.tempo) addTransients(x, n);
    if (options.bands) {
      while (const std::size_t k = bandReader.read(x, frames, n, before, out, kScratch)) addBands(out, k);
    }
    if (wantsLow()) {
      while (const std::size_t k = bassReader.read(x, frames, n, before, out, kScratch)) addLow(out, k);
    }
    if (n >= 2) {
      std::copy(x + 2 * (n - 2), x + 2 * n, tail);
    } else {
      tail[0] = tail[2];
      tail[1] = tail[3];
      tail[2] = x[0];
      tail[3] = x[1];
    }
    frames += n;
  }

  void finish() {
    const dsp::FpEnvGuard guard;
    dsp::flushDenormals();
    transients.frames = frames;
    const double seconds = static_cast<double>(frames) / rate;
    float out[2 * kScratch];
    if (options.bands) {
      const uint64_t length = static_cast<uint64_t>(std::ceil(seconds * kBandRate));
      while (bandFrames < length) {
        const std::size_t k = static_cast<std::size_t>(std::min<uint64_t>(kScratch, length - bandFrames));
        for (std::size_t i = 0; i < k; i++) bandReader.readEnd(tail, frames, out + 2 * i);
        addBands(out, k);
      }
      if (bandLeft != kBandHop) pushBand();
      const uint64_t r = static_cast<uint64_t>(rate);
      const uint64_t bins = (frames / r) * BandPeaks::kPerSecond + ((frames % r) * BandPeaks::kPerSecond + r - 1) / r;
      const std::size_t total = static_cast<std::size_t>(std::max<uint64_t>(1, bins));
      bands.low.resize(total);
      bands.mid.resize(total);
      bands.high.resize(total);
    }
    keyLength = static_cast<uint64_t>(std::ceil(std::min(seconds, kKeyMaxSec) * kKeyRate));
    const uint64_t bassLength = static_cast<uint64_t>(std::floor(std::min(seconds, kTempoMaxSec) * kBassRate));
    const uint64_t length = std::max(options.key ? keyLength : 0, options.tempo ? bassLength : 0);
    while (lowFrames < length) {
      const std::size_t k = static_cast<std::size_t>(std::min<uint64_t>(kScratch, length - lowFrames));
      for (std::size_t i = 0; i < k; i++) bassReader.readEnd(tail, frames, out + 2 * i);
      addLow(out, k);
    }
  }

  // --- transients: peak of (L + R) / 2 over every second frame of a slice ---
  void addTransients(const float* x, std::size_t n) {
    const std::size_t hop = static_cast<std::size_t>(transients.hop);
    for (std::size_t i = 0; i < n;) {
      const std::size_t end = std::min(n, i + (hop - inSlice));
      float m = slicePeak;
      for (std::size_t k = i + (inSlice & 1); k < end; k += 2) {
        const float v = std::fabs(x[2 * k] + x[2 * k + 1]) * 0.5f;
        if (v > m) m = v;
      }
      slicePeak = m;
      inSlice += end - i;
      i = end;
      if (inSlice == hop) {
        transients.peaks.push_back(slicePeak);
        slicePeak = 0;
        inSlice = 0;
      }
    }
  }

  // --- colors ---
  void pushBand() {
    bands.low.push_back(peakLow);
    bands.mid.push_back(peakMid);
    bands.high.push_back(peakHigh);
    peakLow = peakMid = peakHigh = 0;
    bandLeft = kBandHop;
  }

  void addBands(const float* x, std::size_t n) {
    BiquadPair fl = low, fm = mid, fh = high;  // (locals: kept in registers)
    std::size_t i = 0;
    while (i < n) {
      const std::size_t end = std::min(n, i + static_cast<std::size_t>(bandLeft));
      bandLeft -= static_cast<int>(end - i);
      float l = peakLow, m = peakMid, h = peakHigh;
      for (; i < end; i++) {
        const Pair in = loadFloats(x + 2 * i);
        l = std::max(l, foldAbs(fl.tick(in)));
        m = std::max(m, foldAbs(fm.tick(in)));
        h = std::max(h, foldAbs(fh.tick(in)));
      }
      peakLow = l;
      peakMid = m;
      peakHigh = h;
      if (bandLeft == 0) pushBand();
    }
    low = fl;
    mid = fm;
    high = fh;
    bandFrames += n;
  }

  // --- bass (first 10 minutes) and mono signal of the key (first 15) ---
  bool wantsLow() const {
    return (options.tempo && lowFrames < kBassMaxFrames) || (options.key && lowFrames < kKeyMaxFrames);
  }

  void addLow(const float* x, std::size_t n) {
    if (options.key && lowFrames < kKeyMaxFrames) {
      const std::size_t count = static_cast<std::size_t>(std::min<uint64_t>(n, kKeyMaxFrames - lowFrames));
      float mono[kScratch];
      for (std::size_t i = 0; i < count; i++) mono[i] = 0.5f * x[2 * i] + 0.5f * x[2 * i + 1];
      key.append(mono, count);
    }
    if (options.tempo && lowFrames < kBassMaxFrames) {
      const std::size_t count = static_cast<std::size_t>(std::min<uint64_t>(n, kBassMaxFrames - lowFrames));
      BiquadPair lp = bassLow, hp = bassHigh;
      float m = bassPeak;
      for (std::size_t i = 0; i < count; i++) {
        m = std::max(m, foldAbs(hp.tick(lp.tick(loadFloats(x + 2 * i)))));
        if (--bassLeft == 0) {
          bass.push_back(m);
          m = 0;
          bassLeft = kBassHop;
        }
      }
      bassPeak = m;
      bassLow = lp;
      bassHigh = hp;
    }
    lowFrames += n;
  }

  TrackAnalysisOptions options;
  int rate;
  uint64_t frames = 0;
  float tail[4] = {0, 0, 0, 0};  // last two source frames

  LinearReader bandReader;
  BiquadPair low, mid, high;
  uint64_t bandFrames = 0;
  int bandLeft = kBandHop;
  float peakLow = 0, peakMid = 0, peakHigh = 0;
  BandPeaks bands;

  LinearReader bassReader;
  BiquadPair bassLow, bassHigh;
  uint64_t lowFrames = 0;
  int bassLeft = kBassHop;
  float bassPeak = 0;
  std::vector<float> bass;  // peak per 5 ms slice, complete slices only
  KeyAccumulator key;
  uint64_t keyLength = 0;

  std::size_t inSlice = 0;
  float slicePeak = 0;
  TransientEnvelope transients;
};

TrackAnalyzer::TrackAnalyzer(int sampleRate, const TrackAnalysisOptions& options)
    : impl_(std::make_unique<Impl>(std::max(1, sampleRate), options)) {}
TrackAnalyzer::~TrackAnalyzer() = default;

void TrackAnalyzer::appendStereo(const float* interleaved, std::size_t frames) {
  if (frames) impl_->append(interleaved, frames);
}
void TrackAnalyzer::finish() { impl_->finish(); }

const BandPeaks& TrackAnalyzer::bands() const noexcept { return impl_->bands; }
BandPeaks TrackAnalyzer::takeBands() noexcept { return std::move(impl_->bands); }
const TransientEnvelope& TrackAnalyzer::transients() const noexcept { return impl_->transients; }

TempoResult TrackAnalyzer::tempo(const TempoRange& range, const std::atomic<bool>* cancel) const {
  if (!impl_->options.tempo) return {};
  return analysis::detectTempo(impl_->bass, impl_->transients, range, cancel);
}

KeyResult TrackAnalyzer::key() const {
  if (!impl_->options.key) return {};
  return impl_->key.result(impl_->keyLength);
}

}  // namespace om
