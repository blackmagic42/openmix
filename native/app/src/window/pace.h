// When the picture being drawn will be seen (owner: app).
//
// The waveforms are placed for the instant of a refresh of the screen, one
// refresh after the other, and not for the instant each picture was drawn at:
// that one varies by a few milliseconds, which the eye sees as a tremor.
//
// The system takes a picture at the next refresh and shows it one refresh
// later, or at once in full screen: what became of the pictures already seen
// tells which.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace omapp {

class Pace {
 public:
  // The main screen was refreshed at `at`, and is again every `period` seconds.
  void refresh(double at, double period) {
    if (!sound(period)) return;
    at_ = at;
    period_ = period;
  }
  // The screen the window is on says it better, but only from time to time.
  bool blind(double now) const { return !last_.at || now - last_.at > 2; }
  double period() const { return period_; }

  // The instant at which a picture drawn at `now` is seen.
  double next(double now) {
    const double due = (now - at_) / period_ + 1 + delay_;  // in refreshes, the whole part counts
    passed_ = std::max(1, static_cast<int>(std::lround(std::min((now - drawn_) / period_, 1e6))));
    double n = std::round((shown_ - at_) / period_) + passed_;
    // Drawn right at a refresh, a picture falls on one side or the other of it: only a real difference counts.
    if (!(n > due - 1.25 && n < due + 0.0005 / period_)) n = std::floor(due);
    drawn_ = now;
    return shown_ = at_ + n * period_;
  }
  // Refreshes since the picture before the last one: more than 1 = some had no new picture.
  int passed() const { return passed_; }
  int delay() const { return delay_; }

  // The last picture drawn has this number...
  void given(uint32_t picture) { given_[picture % given_.size()] = {picture, shown_}; }
  // ... and this one was seen at `at`, which is the refresh number `count` of its screen.
  void seen(uint32_t picture, uint32_t count, double at) {
    if (picture == seen_) return;
    seen_ = picture;
    follow({count, at});
    const Refresh& g = given_[picture % given_.size()];
    if (g.count != picture) return;
    const int late = static_cast<int>(std::lround(std::clamp((at - g.at) / period_, -9.0, 9.0)));
    times_ = late == late_ ? times_ + 1 : 1;
    late_ = late;
    if (!late || times_ < 4) return;
    delay_ = std::clamp(delay_ + late, 0, 3);
    times_ = 0;
    given_ = {};  // those on their way were made with the old delay
  }

 private:
  struct Refresh {
    uint32_t count = 0;
    double at = 0;
  };
  static bool sound(double period) { return period > 1e-3 && period < 0.1; }

  void follow(Refresh r) {
    const uint32_t step = r.count - last_.count;
    if (!step) return;
    const double one = step < 1000 ? (r.at - last_.at) / step : 0;
    if (sound(one)) {
      if (std::fabs(one / period_ - 1) > 0.01 || last_.count - first_.count > 600) first_ = last_;  // another rate; a fresh average
      refresh(r.at, (r.at - first_.at) / (r.count - first_.count));
    } else {
      first_ = r;  // another screen
    }
    last_ = r;
  }

  double at_ = 0, period_ = 1.0 / 60;
  double drawn_ = -1, shown_ = -1;
  int passed_ = 1;
  int delay_ = 1;  // refreshes between the one that takes a picture and the one that shows it
  std::array<Refresh, 64> given_{};  // number of a picture, instant it was made for
  uint32_t seen_ = 0;
  int late_ = 0, times_ = 0;
  Refresh first_, last_;
};

}  // namespace omapp
