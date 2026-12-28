// Signal side of a separated set (owner: host): the four files written by the
// separation, brought to the rate of the deck's track and aligned to it.
//
// The separation reads the track with a decoder of its own: depending on the
// file, the two timelines differ by a few tens of ms (encoder delay of an
// MP3). Left as is, muting a stem would move the sound off the beat grid and
// off the sync, so the lag is measured on the audio itself (the sum of the
// stems is the track) and the stems are shifted by whole frames. Same search
// as alignStems (src/js/stems.js), which does it for the stems decoded by the
// page. Worker threads only.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "om/resampler.h"
#include "om/shadow.h"

namespace om {
namespace core {

// Where the lag is measured: 4 s in the middle of the track, with the margins
// of the search. `frames` = 0 when the track is too short to tell (lag 0).
struct StemWindow {
  int64_t start = 0, frames = 0;
};
StemWindow stemWindow(int64_t commonFrames, int sampleRate) noexcept;

// Left channel of the track and of the sum of its stems over that window ->
// the lag in frames: stems[k + lag] plays with track[k].
int64_t stemLag(const std::vector<float>& track, const std::vector<float>& stems, int sampleRate,
                const std::atomic<bool>* cancel = nullptr);

// One file as an endless stereo signal at the rate of the track: silence
// before its first frame and after its last one.
class StemReader {
 public:
  bool open(const std::string& pathUtf8, int rate, DecodeError* error, std::string* message);
  int sourceRate() const noexcept { return reader_->sampleRate(); }
  int sourceChannels() const noexcept { return reader_->sourceChannels(); }
  int bitsPerSample() const noexcept { return reader_->bitsPerSample(); }
  int64_t frames() const noexcept { return frames_; }  // at the rate of the track
  // Before the first read only: starts at frame `at` (negative: silence first).
  bool seek(int64_t at);
  bool read(float* stereo, int64_t frames);  // always `frames` frames; false on a read error
  std::string message() const { return reader_->message(); }

 private:
  bool fill();

  std::unique_ptr<IAudioFileReader> reader_;
  std::unique_ptr<Resampler> resampler_;  // nullptr at the same rate
  std::vector<float> input_, output_;
  size_t taken_ = 0;                      // frames of output_ delivered
  int64_t frames_ = 0;
  int64_t before_ = 0, drop_ = 0, left_ = 0;  // silence first, warm-up of the filter, then the file
  bool ended_ = false;
};

}  // namespace core
}  // namespace om
