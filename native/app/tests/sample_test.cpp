// Sample edits, the deterministic kit and audio file decoding, without a device.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "model/sound.h"
#include "om_test.h"
#include "studio/kit.h"
#include "studio/sample.h"
#include "sys/sys.h"

using namespace omapp;
using namespace omapp::studio;

namespace {

struct TempFolder {
  std::filesystem::path path;

  TempFolder() {
    const auto stamp = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() / ("openmix-samples-" + std::to_string(stamp));
    std::filesystem::create_directories(path);
  }
  ~TempFolder() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
};

Sound ramp(size_t count, int sampleRate = 48000) {
  Sound out;
  out.rate = sampleRate;
  out.left.resize(count);
  for (size_t i = 0; i < count; i++) out.left[i] = static_cast<float>(i + 1) / static_cast<float>(count);
  return out;
}

void append16(std::string& out, uint16_t value) {
  out.push_back(static_cast<char>(value & 255));
  out.push_back(static_cast<char>(value >> 8));
}

void append32(std::string& out, uint32_t value) {
  append16(out, static_cast<uint16_t>(value & 65535));
  append16(out, static_cast<uint16_t>(value >> 16));
}

void writeStereoWav(const std::string& path, const std::vector<int16_t>& samples, int sampleRate) {
  const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * 2);
  std::string bytes;
  bytes.append("RIFF", 4);
  append32(bytes, 36 + dataBytes);
  bytes.append("WAVEfmt ", 8);
  append32(bytes, 16);
  append16(bytes, 1);
  append16(bytes, 2);
  append32(bytes, static_cast<uint32_t>(sampleRate));
  append32(bytes, static_cast<uint32_t>(sampleRate * 4));
  append16(bytes, 4);
  append16(bytes, 16);
  bytes.append("data", 4);
  append32(bytes, dataBytes);
  for (const int16_t sample : samples) append16(bytes, static_cast<uint16_t>(sample));
  OM_CHECK(sys::writeFile(path, bytes));
}

}  // namespace

OM_TEST(sample_identity_json_and_damaged_json) {
  const SampleEdit original;
  OM_CHECK(original.identity());
  OM_CHECK(editFrom(Json{}).identity());

  Json damaged;
  std::string error;
  OM_CHECK(!om::json::parse("{not valid JSON", damaged, &error));
  OM_CHECK(!error.empty());
  OM_CHECK(editFrom(damaged).identity());

  Json raw = Json::object();
  raw.set("start", Json::number(0.8));
  raw.set("end", Json::number(0.2));
  raw.set("fadeIn", Json::number(100));
  raw.set("fadeOut", Json::number(-2));
  raw.set("gain", Json::number(20));
  raw.set("tune", Json::number(1200.6));
  raw.set("reverse", Json::boolean(true));
  raw.set("normalize", Json::boolean(true));
  const SampleEdit sanitized = editFrom(raw);
  OM_CHECK(sanitized.start == 0 && sanitized.end == 1);
  OM_CHECK(sanitized.fadeIn == 30 && sanitized.fadeOut == 0);
  OM_CHECK(sanitized.gain == 4 && sanitized.tune == 1201);
  OM_CHECK(sanitized.reverse && sanitized.normalize);
  OM_CHECK(!sanitized.identity());
  OM_CHECK(editFrom(toJson(sanitized)) == sanitized);
}

OM_TEST(sample_trim_shortest_reverse_gain_and_tune) {
  const Sound source = ramp(1000, 1000);
  SampleEdit edit;
  edit.start = 0.2;
  edit.end = 0.7;
  const auto range = editRange(source, edit);
  OM_CHECK(range.first == 200 && range.second == 700);
  const SoundPtr trimmed = renderSample(source, edit);
  OM_CHECK(trimmed->frames() == 500);
  OM_CHECK_NEAR(trimmed->left.front(), source.left[200], 1e-7);
  OM_CHECK_NEAR(trimmed->left.back(), source.left[699], 1e-7);
  OM_CHECK_NEAR(source.left[200], 0.201, 1e-7);  // the source is never changed

  edit.start = 0.5;
  edit.end = 0.5001;
  const auto shortest = editRange(source, edit);
  OM_CHECK(shortest.second - shortest.first == kShortestSample);
  edit.start = 0.9999;
  edit.end = 1;
  const auto atEnd = editRange(source, edit);
  OM_CHECK(atEnd.first == 936 && atEnd.second == 1000);

  SampleEdit changed;
  changed.start = 0.1;
  changed.end = 0.2;
  changed.reverse = true;
  changed.gain = 0.5;
  changed.tune = 1200;
  const SoundPtr rendered = renderSample(source, changed);
  OM_CHECK(rendered->frames() == 100);
  OM_CHECK(rendered->rate == 3000);  // never under what a sound card takes
  OM_CHECK(renderSample(ramp(1000, 24000), changed)->rate == 48000);  // tuning changes the rate, never the frame count
  OM_CHECK_NEAR(rendered->left.front(), source.left[199] * 0.5, 1e-7);
  OM_CHECK_NEAR(rendered->left.back(), source.left[100] * 0.5, 1e-7);
}

OM_TEST(sample_fades_and_normalize) {
  Sound source;
  source.rate = 1000;
  source.left.assign(1000, 0.5f);
  SampleEdit edit;
  edit.start = 0.2;
  edit.end = 0.7;
  edit.fadeIn = 0.1;
  edit.fadeOut = 0.1;
  const SoundPtr faded = renderSample(source, edit);
  OM_CHECK(faded->left.front() == 0);
  OM_CHECK(faded->left.back() == 0);
  OM_CHECK_NEAR(faded->left[99], 0.495, 1e-6);
  OM_CHECK_NEAR(faded->left[399], 0.5, 1e-6);
  OM_CHECK_NEAR(faded->left[400], 0.495, 1e-6);
  OM_CHECK_NEAR(faded->left[250], 0.5, 1e-6);

  edit.fadeIn = 2;
  edit.fadeOut = 2;
  edit.normalize = true;
  const SoundPtr normalized = renderSample(source, edit);
  OM_CHECK(normalized->frames() == 500);
  // The two 2 s fades are shrunk to 250 frames each: at the junction the
  // normalized 0.98 peak is still multiplied by 249 / 250.
  OM_CHECK_NEAR(normalized->left[250], 0.98 * 249.0 / 250.0, 1e-6);
  OM_CHECK(normalized->left.front() == 0 && normalized->left.back() == 0);
  for (const float sample : normalized->left) OM_CHECK(std::isfinite(sample));
}

OM_TEST(sample_peaks_zero_crossing_and_length) {
  Sound source;
  source.left.assign(300, 0);
  source.right.assign(300, 0);
  source.left[0] = -1;
  source.right[0] = 1;
  source.left[1] = source.right[1] = 1;
  source.left[256] = source.right[256] = -0.5f;
  const Peaks peaks = buildPeaks(source);
  OM_CHECK(peaks.low.size() == 2 && peaks.high.size() == 2);
  OM_CHECK_NEAR(peaks.low[0], 0, 1e-7);
  OM_CHECK_NEAR(peaks.high[0], 1, 1e-7);
  OM_CHECK_NEAR(peaks.low[1], -0.5, 1e-7);
  OM_CHECK_NEAR(peaks.high[1], 0, 1e-7);

  Sound crossings;
  crossings.left = {1, 1, -1, -1, 1, 1, -1, -1};
  OM_CHECK(nearestZeroCrossing(crossings, 3, 2) == 4);
  OM_CHECK(nearestZeroCrossing(crossings, 0, 2) == 2);
  OM_CHECK(nearestZeroCrossing(crossings, 7, 0) == 7);
  OM_CHECK(lengthText(1.2344) == "1.234 s");
  OM_CHECK(lengthText(0.056) == "56 ms");
}

OM_TEST(kit_sounds_are_finite_deterministic_and_click_free) {
  for (const std::string_view id : kKitSounds) {
    const SoundPtr sound = makeKitSound(id);
    OM_CHECK(static_cast<bool>(sound));
    OM_CHECK(sound->rate == 48000 && sound->channels() == 1);
    OM_CHECK(!sound->left.empty());
    float peak = 0;
    for (const float sample : sound->left) {
      OM_CHECK(std::isfinite(sample));
      peak = std::max(peak, std::fabs(sample));
    }
    OM_CHECK(peak > 0.1f);
    OM_CHECK(sound->left.back() == 0);
    const SoundPtr again = makeKitSound(id);
    OM_CHECK(sound->left == again->left);
  }
  OM_CHECK(!makeKitSound("unknown"));
}

OM_TEST(read_sound_from_a_wav_written_here) {
  TempFolder temp;
  const std::string path = (temp.path / "stereo.wav").string();
  const std::vector<int16_t> samples{0, 16384, 8192, -8192, -16384, 16384, 32767, -32768};
  writeStereoWav(path, samples, 48000);
  std::string error;
  const SoundPtr sound = readSound(path, 0, &error);
  OM_CHECK(static_cast<bool>(sound));
  OM_CHECK(error.empty());
  OM_CHECK(sound->rate == 48000 && sound->channels() == 2 && sound->frames() == 4);
  OM_CHECK_NEAR(sound->left[0], 0, 1e-7);
  OM_CHECK_NEAR(sound->right[0], 0.5, 1e-7);
  OM_CHECK_NEAR(sound->left[1], 0.25, 1e-7);
  OM_CHECK_NEAR(sound->right[1], -0.25, 1e-7);
  OM_CHECK_NEAR(sound->left[3], 32767.0 / 32768.0, 1e-7);
  OM_CHECK_NEAR(sound->right[3], -1, 1e-7);

  const SoundPtr shortened = readSound(path, 2.0 / 48000.0, &error);
  OM_CHECK(static_cast<bool>(shortened));
  OM_CHECK(shortened->frames() == 2 && shortened->right.size() == 2);
  const SoundPtr absent = readSound((temp.path / "absent.wav").string(), 0, &error);
  OM_CHECK(!absent);
  OM_CHECK(!error.empty());
}
