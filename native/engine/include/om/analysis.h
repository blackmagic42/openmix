// Musical analysis of a track (owner: analysis): the color bands of the
// waveform (waveform.js computeBandPeaks), the tempo and beat grid (bpm.js
// detectBPM), the realignment of an imported grid (bpm.js alignImportedGrid)
// and the key (key.js detectKey). One pass over the decoded stereo frames, at
// the source's own rate: only small envelopes are kept, never the track.
//
// The grids, cues and keys already saved in every library come from the
// JavaScript analysis, so the results must not move. The module therefore
// reproduces what Chromium renders in those functions (the linear, unfiltered
// resampling of AudioBufferSourceNode in an OfflineAudioContext, the
// BiquadFilterNodes, the stereo to mono fold) and the JavaScript arithmetic,
// operation for operation: tests/analysis compares it with references
// rendered by Chromium from the original sources.
// Only sources with more than two channels differ: the engine folds them to
// stereo before the analysis, Chromium filtered every channel first.
//
// Runs on a decoder worker or in a helper process, NEVER on the audio
// thread: it allocates, and tempo() takes a fraction of a second.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace om {

// Peak of each frequency band per 2.5 ms slice (the colors of the waveform).
struct BandPeaks {
  static constexpr int kPerSecond = 400;
  std::vector<float> low, mid, high;  // lowpass 200 Hz, bandpass 630 Hz, highpass 2 kHz
};

// Peak of (L + R) / 2 per 2 ms slice of the ORIGINAL signal (bpm.js wenv,
// every second frame): the true transients, without the group delay of the
// bass filter.
struct TransientEnvelope {
  int sampleRate = 0;
  int hop = 0;               // frames per slice: max(1, floor(sampleRate * 0.002))
  uint64_t frames = 0;       // frames of the track
  std::vector<float> peaks;  // complete slices only

  double duration() const noexcept { return sampleRate > 0 ? static_cast<double>(frames) / sampleRate : 0.0; }
};

// Base BPM range (the range of the settings; it also decides the octave).
struct TempoRange {
  double lo = 85;
  double hi = 170;
};

struct TempoResult {
  bool found = false;         // false = no usable rhythm (too short, silent, too few onsets)
  bool cancelled = false;
  double bpm = 0;             // to a thousandth
  double beatOffset = 0;      // s, first beat
  std::vector<double> beats;  // s, every beat; empty when there are 8 or fewer
  int barAnchor = 0;          // index of the beat that starts a phrase
  bool rigid = false;         // one constant tempo (no drift possible)
  int q = -1;                 // median phase deviation in ms (diagnostics), -1 = not measured
};

struct KeyResult {
  bool found = false;
  int code = -1;          // tonic 0 = C .. 11 = B, + 12 when minor
  double confidence = 0;  // lead over the second key
  double score = 0;
  double tuning = 0;      // semitones: -1/3, 0 or +1/3
};

struct GridAlignment {
  std::vector<double> beats;
  double shift = 0;  // s, 0 = the grid was left as it is
};

struct TrackAnalysisOptions {
  bool bands = true;
  bool tempo = true;  // also needed by alignImportedGrid() (the transients)
  bool key = true;
};

class TrackAnalyzer {
 public:
  explicit TrackAnalyzer(int sampleRate, const TrackAnalysisOptions& options = {});
  ~TrackAnalyzer();
  TrackAnalyzer(const TrackAnalyzer&) = delete;
  TrackAnalyzer& operator=(const TrackAnalyzer&) = delete;

  // Next frames of the track (interleaved stereo, finite samples), any count.
  void appendStereo(const float* interleaved, std::size_t frames);
  // End of the track: call once, then read the results.
  void finish();

  const BandPeaks& bands() const noexcept;
  BandPeaks takeBands() noexcept;
  const TransientEnvelope& transients() const noexcept;
  // Computed on request. A raised `cancel` ends tempo() early (cancelled).
  TempoResult tempo(const TempoRange& range = {}, const std::atomic<bool>* cancel = nullptr) const;
  KeyResult key() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Realigns an imported grid (Rekordbox) on this decode's timeline: other
// decoders keep the encoder delay of an mp3 (up to 51 ms). Median distance
// from the beats to the strongest transients, applied once to the whole grid.
GridAlignment alignImportedGrid(const TransientEnvelope& transients, const std::vector<double>& beats);

// Key of a 12-bin chroma (0 = C): correlation with the key profiles.
KeyResult keyFromChroma(const double chroma[12]);

}  // namespace om
