// Sample edits: the source stays untouched, every render can be changed again.
#include "studio/sample.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "model/text.h"

namespace omapp::studio {

namespace {

double number(const Json& value, double low, double high, double fallback) {
  const double v = value.asNumber(fallback);
  return std::isfinite(v) ? std::clamp(v, low, high) : fallback;
}

double unit(double v) {
  return std::isfinite(v) ? std::clamp(v, 0.0, 1.0) : 0.0;
}

}  // namespace

bool SampleEdit::identity() const {
  return start <= 0 && end >= 1 && !fadeIn && !fadeOut && gain == 1 && !tune && !reverse && !normalize;
}

Json toJson(const SampleEdit& e) {
  Json out = Json::object();
  out.set("start", Json::number(e.start));
  out.set("end", Json::number(e.end));
  out.set("fadeIn", Json::number(e.fadeIn));
  out.set("fadeOut", Json::number(e.fadeOut));
  out.set("gain", Json::number(e.gain));
  out.set("tune", Json::number(e.tune));
  out.set("reverse", Json::boolean(e.reverse));
  out.set("normalize", Json::boolean(e.normalize));
  return out;
}

SampleEdit editFrom(const Json& j) {
  SampleEdit out;
  out.start = number(j["start"], 0, 1, 0);
  out.end = number(j["end"], 0, 1, 1);
  if (out.end <= out.start) {
    out.start = 0;
    out.end = 1;
  }
  out.fadeIn = number(j["fadeIn"], 0, 30, 0);
  out.fadeOut = number(j["fadeOut"], 0, 30, 0);
  out.gain = number(j["gain"], 0, 4, 1);
  out.tune = static_cast<int>(std::round(number(j["tune"], -2400, 2400, 0)));
  out.reverse = j["reverse"].asBool(false);
  out.normalize = j["normalize"].asBool(false);
  return out;
}

std::pair<size_t, size_t> editRange(const Sound& s, const SampleEdit& e) {
  const size_t length = s.frames();
  size_t first = static_cast<size_t>(std::floor(unit(e.start) * static_cast<double>(length)));
  size_t second = static_cast<size_t>(std::ceil(unit(e.end) * static_cast<double>(length)));
  if (second - first < kShortestSample) {
    second = std::min(length, first + kShortestSample);
    first = second > kShortestSample ? second - kShortestSample : 0;
  }
  return {first, second};
}

SoundPtr renderSample(const Sound& s, const SampleEdit& e) {
  const auto [first, second] = editRange(s, e);
  const size_t count = second - first;
  auto out = std::make_shared<Sound>();
  const double tuned = static_cast<double>(s.rate) * std::pow(2.0, static_cast<double>(e.tune) / 1200.0);
  out->rate = static_cast<int>(std::clamp(std::round(tuned), 3000.0, 768000.0));
  out->left.resize(count);
  const bool stereo = !s.right.empty();
  if (stereo) out->right.resize(count);

  float peak = 0;
  for (int channel = 0; channel < (stereo ? 2 : 1); channel++) {
    std::vector<float>& data = channel == 0 ? out->left : out->right;
    const std::vector<float>& source = channel == 0 ? s.left : s.right;
    std::copy_n(source.begin() + static_cast<std::ptrdiff_t>(first), count, data.begin());
    if (e.reverse) std::reverse(data.begin(), data.end());
    if (e.normalize) {
      for (const float v : data) peak = std::max(peak, std::fabs(v));
    }
  }

  const double gain = std::isfinite(e.gain) ? e.gain : 1.0;
  const float scale = static_cast<float>(gain * (e.normalize && peak > 0 ? 0.98 / peak : 1.0));
  // Fades are seconds of the source, never longer than the rendered sound.
  size_t fadeIn = static_cast<size_t>(std::max(0.0, std::round(e.fadeIn * s.rate)));
  size_t fadeOut = static_cast<size_t>(std::max(0.0, std::round(e.fadeOut * s.rate)));
  if (fadeIn + fadeOut > count && fadeIn + fadeOut > 0) {
    const double factor = static_cast<double>(count) / static_cast<double>(fadeIn + fadeOut);
    fadeIn = static_cast<size_t>(std::floor(static_cast<double>(fadeIn) * factor));
    fadeOut = static_cast<size_t>(std::floor(static_cast<double>(fadeOut) * factor));
  }
  for (int channel = 0; channel < (stereo ? 2 : 1); channel++) {
    std::vector<float>& data = channel == 0 ? out->left : out->right;
    if (scale != 1) {
      for (float& v : data) v *= scale;
    }
    for (size_t i = 0; i < fadeIn; i++) data[i] *= static_cast<float>(i) / static_cast<float>(fadeIn);
    for (size_t i = 0; i < fadeOut; i++) data[count - 1 - i] *= static_cast<float>(i) / static_cast<float>(fadeOut);
  }
  return out;
}

Peaks buildPeaks(const Sound& s) {
  Peaks out;
  const size_t buckets = (s.frames() + kPeakFrames - 1) / kPeakFrames;
  out.low.resize(buckets);
  out.high.resize(buckets);
  for (size_t bucket = 0; bucket < buckets; bucket++) {
    float low = 1, high = -1;
    const size_t end = std::min(s.frames(), (bucket + 1) * kPeakFrames);
    for (size_t i = bucket * kPeakFrames; i < end; i++) {
      const float v = s.right.empty() ? s.left[i] : (s.left[i] + s.right[i]) * 0.5f;
      low = std::min(low, v);
      high = std::max(high, v);
    }
    out.low[bucket] = low;
    out.high[bucket] = high;
  }
  return out;
}

size_t nearestZeroCrossing(const Sound& s, size_t frame, size_t range) {
  if (s.left.size() < 2) return s.left.empty() ? 0 : std::min(frame, s.left.size() - 1);
  const size_t at = std::clamp(frame, size_t{1}, s.left.size() - 1);
  for (size_t distance = 0;; distance++) {
    const size_t later = at + distance;
    if (later < s.left.size() && later >= 1 &&
        ((s.left[later - 1] <= 0 && s.left[later] > 0) || (s.left[later - 1] >= 0 && s.left[later] < 0))) {
      return later;
    }
    if (distance > 0 && at >= distance) {
      const size_t earlier = at - distance;
      if (earlier >= 1 &&
          ((s.left[earlier - 1] <= 0 && s.left[earlier] > 0) || (s.left[earlier - 1] >= 0 && s.left[earlier] < 0))) {
        return earlier;
      }
    }
    if (distance == range) break;
  }
  return at;
}

std::string lengthText(double seconds) {
  return seconds >= 1 ? fixed(seconds, 3) + " s" : std::to_string(static_cast<long long>(std::llround(seconds * 1000))) + " ms";
}

}  // namespace omapp::studio
