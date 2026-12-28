// A sound in memory: the samples of the Studio, before the engine gets them
// (owner: app).
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace omapp {

struct Sound {
  int rate = 48000;
  std::vector<float> left, right;  // `right` is empty with one channel

  size_t frames() const { return left.size(); }
  int channels() const { return right.empty() ? 1 : 2; }
  double seconds() const { return rate > 0 ? static_cast<double>(left.size()) / rate : 0; }
};
using SoundPtr = std::shared_ptr<const Sound>;

// The file, `maxSeconds` of it at most. Waits for the disk: on a worker only.
// Null when it cannot be read; `error` is then the engine's word for it
// ("unsupported": a format of the system's codecs, see Analyser::convert).
SoundPtr readSound(const std::string& path, double maxSeconds, std::string* error);

}  // namespace omapp
