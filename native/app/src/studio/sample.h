// The samples of the Studio (owner: app). A channel keeps what was asked of its
// sound (trim, fades, gain, tune...), never a changed file: renderSample()
// makes the sound the engine plays from the untouched one, so that everything
// can be changed again later. Port of src/js/studio/sample.js.
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "model/client.h"
#include "model/sound.h"

namespace omapp::studio {

constexpr size_t kShortestSample = 64;  // frames left by the trim
constexpr size_t kPeakFrames = 256;     // per bucket of the peaks

struct SampleEdit {
  double start = 0, end = 1;       // part of the sound that is kept
  double fadeIn = 0, fadeOut = 0;  // s of the source
  double gain = 1;                 // 0 .. 4
  int tune = 0;                    // cents, -2400 .. 2400
  bool reverse = false, normalize = false;

  bool operator==(const SampleEdit&) const = default;
  bool identity() const;  // nothing changed: the source itself can be played
};
Json toJson(const SampleEdit& e);
SampleEdit editFrom(const Json& j);  // valid whatever was saved

// The frames [first, second) it keeps.
std::pair<size_t, size_t> editRange(const Sound& s, const SampleEdit& e);
// The tuning is carried by the sample rate: nothing is resampled.
SoundPtr renderSample(const Sound& s, const SampleEdit& e);

// What a waveform is drawn from: the lowest and the highest value of the mono
// mix in every bucket.
struct Peaks {
  std::vector<float> low, high;
};
Peaks buildPeaks(const Sound& s);

// The zero crossing of the left channel nearest to `frame`, `range` frames away at most (else `frame`).
size_t nearestZeroCrossing(const Sound& s, size_t frame, size_t range = 256);

std::string lengthText(double seconds);  // "1.234 s", "56 ms"

}  // namespace omapp::studio
