// Audio files into the memory sounds of the Studio. Workers only.
#include "model/sound.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <new>
#include <utility>
#include <vector>

#include "om/formats.h"
#include "om/shadow.h"

namespace omapp {

SoundPtr readSound(const std::string& path, double maxSeconds, std::string* error) {
  const auto fail = [error](om::DecodeError why) -> SoundPtr {
    if (error) *error = om::decodeErrorName(why);
    return {};
  };
  try {
    om::DecodeError decodeError = om::DecodeError::None;
    std::string message;
    const std::unique_ptr<om::IAudioFileReader> reader = om::openAudioReader(path, &decodeError, &message);
    if (!reader) return fail(decodeError);
    const int rate = reader->sampleRate();
    if (rate <= 0) return fail(om::DecodeError::Unsupported);

    int64_t leftToRead = std::numeric_limits<int64_t>::max();
    if (std::isfinite(maxSeconds) && maxSeconds > 0) {
      const double frames = std::floor(maxSeconds * rate);
      if (frames > static_cast<double>(std::numeric_limits<int64_t>::max())) return fail(om::DecodeError::OutOfMemory);
      leftToRead = static_cast<int64_t>(frames);
    }
    const int64_t total = reader->totalFrames();
    const int64_t planned = total > 0 ? std::min(total, leftToRead) : leftToRead;
    if (planned > static_cast<int64_t>(std::numeric_limits<size_t>::max() / 2)) return fail(om::DecodeError::OutOfMemory);

    auto sound = std::make_shared<Sound>();
    sound->rate = rate;
    if (planned > 0 && planned != std::numeric_limits<int64_t>::max()) {
      sound->left.reserve(static_cast<size_t>(planned));
      if (reader->sourceChannels() > 1) sound->right.reserve(static_cast<size_t>(planned));
    }
    constexpr int64_t kChunkFrames = 16384;
    std::vector<float> interleaved(static_cast<size_t>(kChunkFrames) * 2);
    while (leftToRead > 0) {
      const int64_t asked = std::min(kChunkFrames, leftToRead);
      const int64_t got = reader->read(interleaved.data(), asked);
      if (got <= 0) break;
      const bool stereo = reader->sourceChannels() > 1;
      if (stereo && sound->right.empty()) sound->right.reserve(sound->left.capacity());
      for (int64_t i = 0; i < got; i++) {
        sound->left.push_back(interleaved[static_cast<size_t>(i) * 2]);
        if (stereo) sound->right.push_back(interleaved[static_cast<size_t>(i) * 2 + 1]);
      }
      if (leftToRead != std::numeric_limits<int64_t>::max()) leftToRead -= got;
      if (got < asked) break;
    }
    if (reader->error() != om::DecodeError::None) return fail(reader->error());
    if (sound->left.empty()) return fail(om::DecodeError::Unsupported);
    return sound;
  } catch (const std::bad_alloc&) {
    return fail(om::DecodeError::OutOfMemory);
  } catch (const std::exception&) {
    return fail(om::DecodeError::Internal);
  }
}

}  // namespace omapp
