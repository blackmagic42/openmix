// The built-in kit: short mono sounds, computed the same way at every start.
#include "studio/kit.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace omapp::studio {

namespace {

constexpr int kRate = 48000;
constexpr double kPi = 3.14159265358979323846;

size_t frames(double seconds) {
  return static_cast<size_t>(std::llround(seconds * kRate));
}

// Xorshift32, the seeded white noise of the JavaScript kit, in [-1, 1).
class Noise {
 public:
  explicit Noise(uint32_t seed) : state_(seed ? seed : 1) {}

  double next() {
    state_ ^= state_ << 13;
    state_ ^= state_ >> 17;
    state_ ^= state_ << 5;
    return static_cast<double>(state_) / 2147483648.0 - 1.0;
  }

 private:
  uint32_t state_;
};

void highPass(std::vector<float>& data, double hz) {
  const double a = 1 / (1 + 2 * kPi * hz / kRate);
  double previousIn = 0, previousOut = 0;
  for (float& sample : data) {
    const double v = sample;
    previousOut = a * (previousOut + v - previousIn);
    previousIn = v;
    sample = static_cast<float>(previousOut);
  }
}

// RBJ band-pass, constant peak gain.
void bandPass(std::vector<float>& data, double hz, double q) {
  const double w = 2 * kPi * hz / kRate;
  const double alpha = std::sin(w) / (2 * q);
  const double a0 = 1 + alpha;
  const double b0 = alpha / a0;
  const double b2 = -alpha / a0;
  const double a1 = -2 * std::cos(w) / a0;
  const double a2 = (1 - alpha) / a0;
  double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  for (float& sample : data) {
    const double x = sample;
    const double y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1;
    x1 = x;
    y2 = y1;
    y1 = y;
    sample = static_cast<float>(y);
  }
}

// The last 3 ms always fade out: a kit sound never clicks at its end.
void finish(std::vector<float>& data, double wantedPeak) {
  float largest = 0;
  for (const float sample : data) largest = std::max(largest, std::fabs(sample));
  const double gain = largest > 0 ? wantedPeak / largest : 0;
  const size_t fade = std::min(data.size(), frames(0.003));
  for (size_t i = 0; i < data.size(); i++) {
    const size_t left = data.size() - 1 - i;
    const double envelope = left < fade ? static_cast<double>(left) / static_cast<double>(fade) : 1;
    data[i] = static_cast<float>(data[i] * gain * envelope);
  }
}

std::vector<float> kick() {
  std::vector<float> data(frames(0.42));
  double phase = 0;
  for (size_t i = 0; i < data.size(); i++) {
    const double t = static_cast<double>(i) / kRate;
    phase += 2 * kPi * (45 + 110 * std::exp(-t / 0.035)) / kRate;
    data[i] = static_cast<float>(std::sin(phase) * std::exp(-t / 0.16) + 0.25 * std::exp(-t / 0.002) * (i % 2 ? -1 : 1));
  }
  finish(data, 0.9);
  return data;
}

std::vector<float> snare() {
  const size_t count = frames(0.26);
  std::vector<float> noise(count);
  Noise random(0x51a7e);
  for (size_t i = 0; i < count; i++) noise[i] = static_cast<float>(random.next() * std::exp(-(static_cast<double>(i) / kRate) / 0.085));
  highPass(noise, 1400);
  std::vector<float> data(count);
  for (size_t i = 0; i < count; i++) {
    const double t = static_cast<double>(i) / kRate;
    const double body = (std::sin(2 * kPi * 185 * t) + 0.6 * std::sin(2 * kPi * 330 * t)) * std::exp(-t / 0.05);
    data[i] = static_cast<float>(0.55 * body + noise[i]);
  }
  finish(data, 0.8);
  return data;
}

std::vector<float> clap() {
  std::vector<float> data(frames(0.28));
  Noise random(0xc1a9);
  for (size_t i = 0; i < data.size(); i++) {
    const double t = static_cast<double>(i) / kRate;
    double envelope = 0;
    for (const double start : {0.0, 0.011, 0.022}) {
      if (t >= start) envelope = std::max(envelope, std::exp(-(t - start) / 0.004));
    }
    if (t >= 0.03) envelope = std::max(envelope, 0.8 * std::exp(-(t - 0.03) / 0.075));
    data[i] = static_cast<float>(random.next() * envelope);
  }
  bandPass(data, 1250, 1.1);
  finish(data, 0.8);
  return data;
}

std::vector<float> hat(bool open) {
  std::vector<float> data(frames(open ? 0.36 : 0.07));
  Noise random(open ? 0x0be7 : 0x4a7);
  const double decay = open ? 0.13 : 0.018;
  for (size_t i = 0; i < data.size(); i++) {
    data[i] = static_cast<float>(random.next() * std::exp(-(static_cast<double>(i) / kRate) / decay));
  }
  highPass(data, open ? 6500 : 7000);
  highPass(data, open ? 6500 : 7000);
  finish(data, 0.5);
  return data;
}

std::vector<float> tom() {
  std::vector<float> data(frames(0.38));
  double phase = 0;
  for (size_t i = 0; i < data.size(); i++) {
    const double t = static_cast<double>(i) / kRate;
    phase += 2 * kPi * (82 + 60 * std::exp(-t / 0.06)) / kRate;
    data[i] = static_cast<float>(std::sin(phase) * std::exp(-t / 0.15));
  }
  finish(data, 0.8);
  return data;
}

std::vector<float> rim() {
  std::vector<float> data(frames(0.05));
  for (size_t i = 0; i < data.size(); i++) {
    const double t = static_cast<double>(i) / kRate;
    data[i] = static_cast<float>((std::sin(2 * kPi * 1720 * t) + 0.7 * std::sin(2 * kPi * 930 * t)) * std::exp(-t / 0.009));
  }
  finish(data, 0.7);
  return data;
}

std::vector<float> shaker() {
  std::vector<float> data(frames(0.11));
  Noise random(0x5ba4e);
  for (size_t i = 0; i < data.size(); i++) {
    const double t = static_cast<double>(i) / kRate;
    data[i] = static_cast<float>(random.next() * std::min(1.0, t / 0.015) * std::exp(-std::max(0.0, t - 0.015) / 0.03));
  }
  bandPass(data, 5200, 0.9);
  finish(data, 0.45);
  return data;
}

}  // namespace

SoundPtr makeKitSound(std::string_view id) {
  std::vector<float> data;
  if (id == "kick") data = kick();
  else if (id == "snare") data = snare();
  else if (id == "clap") data = clap();
  else if (id == "hat") data = hat(false);
  else if (id == "openhat") data = hat(true);
  else if (id == "tom") data = tom();
  else if (id == "rim") data = rim();
  else if (id == "shaker") data = shaker();
  else return {};
  auto sound = std::make_shared<Sound>();
  sound->rate = kRate;
  sound->left = std::move(data);
  return sound;
}

}  // namespace omapp::studio
