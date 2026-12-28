// Synthetic tracks of the analysis tests (owner: analysis): the C++ twin of
// goldens/signals.js. The references store the description of each track (the
// `spec` of <case>.json), not its samples; both sides render it with the same
// operations in the same order (+ - * / and floor only), and a checksum
// proves that they got the same samples. Any change here must be made in
// signals.js too.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "om/json.h"

namespace analysistest {

struct Layer {
  enum class Type { Drum, Noise, Tone };
  Type type = Type::Drum;
  double left = 0, right = 0;  // gains
  double length = 0;           // s
  double f0 = 0, f1 = 0, tc = 1;  // drum: sweep f0 -> f1 (Hz) of time constant tc (s)
  int32_t seed = 0;            // noise
  double ramp = 0;             // tone: fades (s)
  std::vector<double> freqs;   // tone (Hz)
  std::vector<double> times;   // s
};

struct Spec {
  int rate = 44100;
  int channels = 2;
  uint64_t frames = 0;
  std::vector<Layer> layers;
};

struct Track {
  int rate = 0;
  std::vector<float> stereo;  // interleaved (a mono track has both channels equal)
  uint32_t checksum = 0;
  uint64_t frames() const { return stereo.size() / 2; }
};

// sin(2 pi x), Taylor series on a quarter of a turn
inline double sine(double turns) {
  double x = turns - std::floor(turns + 0.5);
  if (x > 0.25) x = 0.5 - x;
  else if (x < -0.25) x = -0.5 - x;
  const double a = x * 6.283185307179586;
  const double b = a * a;
  return a * (1 + b * (-1.0 / 6 +
                       b * (1.0 / 120 + b * (-1.0 / 5040 + b * (1.0 / 362880 + b * (-1.0 / 39916800))))));
}

// FNV-1a over the 32-bit words of the samples
inline uint32_t checksum(uint32_t h, const std::vector<float>& x) {
  for (const float v : x) {
    uint32_t word;
    std::memcpy(&word, &v, sizeof word);
    h = (h ^ word) * 16777619u;
  }
  return h;
}

inline Track synthesize(const Spec& spec) {
  const double rate = spec.rate;
  const double frames = static_cast<double>(spec.frames);
  std::vector<float> left(static_cast<std::size_t>(spec.frames)), right(static_cast<std::size_t>(spec.frames));
  for (const Layer& y : spec.layers) {
    uint32_t s = static_cast<uint32_t>(y.seed);
    const double len = std::floor(y.length * rate);
    for (const double t : y.times) {
      const double start = std::floor(t * rate + 0.5);
      for (double n = 0; n < len; n++) {
        const double u = n / rate;
        double v = 0;
        if (y.type == Layer::Type::Drum) {
          const double e = 1 - n / len;
          v = e * e * sine(y.f1 * u + ((y.f0 - y.f1) * u) / (1 + u / y.tc));
        } else if (y.type == Layer::Type::Noise) {
          s ^= s << 13;
          s ^= s >> 17;
          s ^= s << 5;
          const double e = 1 - n / len;
          v = e * e * e * (static_cast<double>(static_cast<int32_t>(s)) / 2147483648.0);
        } else {
          for (const double f : y.freqs) v += sine(f * u);
          v *= std::min({1.0, n / (y.ramp * rate), (len - n) / (y.ramp * rate)});
        }
        const double i = start + n;
        if (i < 0 || i >= frames) continue;
        float& l = left[static_cast<std::size_t>(i)];
        float& r = right[static_cast<std::size_t>(i)];
        l = static_cast<float>(l + y.left * v);
        r = static_cast<float>(r + y.right * v);
      }
    }
  }
  Track out;
  out.rate = spec.rate;
  out.checksum = checksum(0x811c9dc5u, left);
  if (spec.channels > 1) out.checksum = checksum(out.checksum, right);
  out.stereo.resize(left.size() * 2);
  for (std::size_t i = 0; i < left.size(); i++) {
    out.stereo[2 * i] = left[i];
    out.stereo[2 * i + 1] = spec.channels > 1 ? right[i] : left[i];
  }
  return out;
}

inline std::vector<double> numbers(const om::json::Value& v) {
  std::vector<double> out;
  out.reserve(v.size());
  for (const om::json::Value& x : v.items()) out.push_back(x.asNumber(0));
  return out;
}

inline Spec specFromJson(const om::json::Value& v) {
  Spec spec;
  spec.rate = static_cast<int>(v["rate"].asNumber(0));
  spec.channels = static_cast<int>(v["channels"].asNumber(0));
  spec.frames = static_cast<uint64_t>(v["frames"].asNumber(0));
  for (const om::json::Value& y : v["layers"].items()) {
    Layer layer;
    const std::string& type = y["type"].asString();
    layer.type = type == "drum" ? Layer::Type::Drum : type == "noise" ? Layer::Type::Noise : Layer::Type::Tone;
    layer.left = y["left"].asNumber(0);
    layer.right = y["right"].asNumber(0);
    layer.length = y["length"].asNumber(0);
    layer.f0 = y["f0"].asNumber(0);
    layer.f1 = y["f1"].asNumber(0);
    layer.tc = y["tc"].asNumber(1);
    layer.seed = static_cast<int32_t>(y["seed"].asNumber(0));
    layer.ramp = y["ramp"].asNumber(1);
    layer.freqs = numbers(y["freqs"]);
    layer.times = numbers(y["times"]);
    spec.layers.push_back(std::move(layer));
  }
  return spec;
}

// ---- tracks of the tests without references --------------------------------
inline std::vector<double> every(double from, double step, double to) {
  std::vector<double> out;
  for (int k = 0; from + k * step < to; k++) out.push_back(from + k * step);
  return out;
}

// Kick on every beat, hat between the beats, one sustained chord (Hz).
inline Spec club(double bpm, double first, double seconds, int rate, std::vector<double> chord = {220, 261.6256, 329.6276}) {
  const double beat = 60 / bpm;
  Layer kick;
  kick.left = kick.right = 0.8;
  kick.length = 0.28;
  kick.f0 = 180;
  kick.f1 = 48;
  kick.tc = 0.018;
  kick.times = every(first, beat, seconds);
  Layer hat;
  hat.type = Layer::Type::Noise;
  hat.left = 0.1;
  hat.right = 0.15;
  hat.length = 0.05;
  hat.seed = 0x1b873593;
  hat.times = every(first + beat / 2, beat, seconds);
  Layer pad;
  pad.type = Layer::Type::Tone;
  pad.left = pad.right = 0.05;
  pad.length = seconds;
  pad.ramp = 0.05;
  pad.freqs = std::move(chord);
  pad.times = {0};
  Spec spec;
  spec.rate = rate;
  spec.frames = static_cast<uint64_t>(seconds * rate);
  spec.layers = {kick, hat, pad};
  return spec;
}

}  // namespace analysistest
