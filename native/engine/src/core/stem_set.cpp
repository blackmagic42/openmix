// Signal side of a separated set (owner: host): see stem_set.h.
#include "stem_set.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "om/formats.h"
#include "om/track_decode.h"

namespace om {
namespace core {

namespace {
constexpr int kDecimation = 8;
constexpr int64_t kInputFrames = 4096;

int64_t longestLag(int sampleRate) noexcept { return static_cast<int64_t>(std::floor(0.12 * sampleRate)); }

double correlation(const float* a, const float* b, int64_t n) noexcept {
  double sum = 0;
  for (int64_t i = 0; i < n; i++) sum += static_cast<double>(a[i]) * b[i];
  return sum;
}

std::vector<float> decimated(const std::vector<float>& x) {
  std::vector<float> out(x.size() / kDecimation);
  for (size_t k = 0; k < out.size(); k++) {
    double sum = 0;
    for (size_t j = 0; j < kDecimation; j++) sum += x[k * kDecimation + j];
    out[k] = static_cast<float>(sum);
  }
  return out;
}
}  // namespace

StemWindow stemWindow(int64_t commonFrames, int sampleRate) noexcept {
  StemWindow w;
  if (sampleRate <= 0 || commonFrames < static_cast<int64_t>(sampleRate) * 12) return w;
  const int64_t length = static_cast<int64_t>(sampleRate) * 4, margin = longestLag(sampleRate) + 2 * kDecimation;
  w.start = commonFrames / 2 - length / 2 - margin;
  w.frames = length + 2 * margin;
  return w;
}

int64_t stemLag(const std::vector<float>& track, const std::vector<float>& stems, int sampleRate,
                const std::atomic<bool>* cancel) {
  const int64_t length = static_cast<int64_t>(sampleRate) * 4, reach = longestLag(sampleRate);
  const int64_t from = reach + 2 * kDecimation;
  const int64_t needed = length + 2 * from;
  if (static_cast<int64_t>(track.size()) < needed || static_cast<int64_t>(stems.size()) < needed) return 0;
  // 1) on the signals decimated x8, +-120 ms
  const std::vector<float> a = decimated(track), b = decimated(stems);
  int64_t best = 0;
  double top = -std::numeric_limits<double>::infinity();
  for (int64_t lag = -(reach / kDecimation); lag <= reach / kDecimation; lag++) {
    if (cancel && cancel->load(std::memory_order_relaxed)) return 0;
    const double v = correlation(a.data() + from / kDecimation, b.data() + from / kDecimation + lag, length / kDecimation);
    if (v > top) {
      top = v;
      best = lag * kDecimation;
    }
  }
  if (!(top > 0)) return 0;  // nothing to compare: a silent middle
  // 2) to the exact frame around it, over 1 s
  int64_t exact = best;
  top = -std::numeric_limits<double>::infinity();
  for (int64_t lag = best - kDecimation; lag <= best + kDecimation; lag++) {
    const double v = correlation(track.data() + from, stems.data() + from + lag, sampleRate);
    if (v > top) {
      top = v;
      exact = lag;
    }
  }
  return exact;
}

bool StemReader::open(const std::string& pathUtf8, int rate, DecodeError* error, std::string* message) {
  reader_ = openAudioReader(pathUtf8, error, message);
  if (!reader_) return false;
  const int64_t total = reader_->totalFrames();
  frames_ = total > 0 ? static_cast<int64_t>(resampledTrackFrames(static_cast<uint64_t>(total), reader_->sampleRate(), rate)) : 0;
  if (frames_ <= 0) {
    if (error) *error = DecodeError::Unsupported;
    if (message) *message = "empty file";
    return false;
  }
  if (reader_->sampleRate() != rate) resampler_ = std::make_unique<Resampler>(reader_->sampleRate(), rate, 2);
  input_.resize(static_cast<size_t>(kInputFrames) * 2);
  left_ = frames_;
  return true;
}

bool StemReader::seek(int64_t at) {
  before_ = std::max<int64_t>(0, -at);
  at = std::max<int64_t>(0, at);
  if (at >= frames_) {
    left_ = 0;
    return true;
  }
  left_ = frames_ - at;
  if (!resampler_) return reader_->skip(at);
  // The phases of the filter start again every `down` source frames, and it
  // needs its own length of signal before it is right.
  const int64_t up = resampler_->upFactor(), down = resampler_->downFactor();
  const int64_t periods = std::max<int64_t>(0, at / up - resampler_->halfLengthFrames() / down - 1);
  drop_ = at - periods * up;
  return reader_->skip(periods * down);
}

bool StemReader::fill() {
  output_.clear();
  taken_ = 0;
  while (output_.empty() && !ended_) {
    const int64_t n = reader_->read(input_.data(), kInputFrames);
    if (reader_->error() != DecodeError::None) return false;
    ended_ = n <= 0;
    if (resampler_) resampler_->process(input_.data(), std::max<int64_t>(0, n), output_, ended_);
    else if (n > 0) output_.assign(input_.begin(), input_.begin() + static_cast<ptrdiff_t>(2 * n));
    const auto dropped = static_cast<size_t>(std::min<int64_t>(drop_, static_cast<int64_t>(output_.size() / 2)));
    output_.erase(output_.begin(), output_.begin() + static_cast<ptrdiff_t>(2 * dropped));
    drop_ -= static_cast<int64_t>(dropped);
  }
  return true;
}

bool StemReader::read(float* stereo, int64_t frames) {
  while (frames > 0) {
    int64_t n = 0;
    if (before_ > 0 || left_ <= 0) {
      n = before_ > 0 ? std::min(before_, frames) : frames;
      std::fill_n(stereo, static_cast<size_t>(2 * n), 0.0f);
      if (before_ > 0) before_ -= n;
    } else {
      if (taken_ == output_.size() / 2) {
        if (!fill()) return false;
        if (output_.empty()) {
          left_ = 0;  // (shorter than its header says)
          continue;
        }
      }
      n = std::min({frames, left_, static_cast<int64_t>(output_.size() / 2 - taken_)});
      std::copy_n(output_.data() + 2 * taken_, static_cast<size_t>(2 * n), stereo);
      taken_ += static_cast<size_t>(n);
      left_ -= n;
    }
    stereo += 2 * n;
    frames -= n;
  }
  return true;
}

}  // namespace core
}  // namespace om
