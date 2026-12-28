// The sample editor: a source waveform and its non-destructive trim and fades.
#include "studio/sample_editor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

namespace omapp::studio {

namespace {

constexpr float kRulerHeight = 18;
constexpr float kFadeHeight = 16;
constexpr float kHandleRadius = 7;

// Kept separate from Tool: this is only the gesture of the waveform.
enum class Part : uint8_t { None, Start, End, FadeIn, FadeOut, Body, Outside };

double unit(double value, double fallback) {
  return std::isfinite(value) ? std::clamp(value, 0.0, 1.0) : fallback;
}

// editRange() expects a valid edit. Views can nevertheless meet a caller that
// changed the plain struct directly, so do not let an inverted interval wrap
// its unsigned subtraction.
std::pair<size_t, size_t> rangeOf(const Sound& sound, const SampleEdit& edit) {
  if (sound.frames() == 0) return {0, 0};
  SampleEdit valid = edit;
  valid.start = unit(edit.start, 0);
  valid.end = unit(edit.end, 1);
  if (valid.end <= valid.start) {
    valid.start = 0;
    valid.end = 1;
  }
  return editRange(sound, valid);
}

float monoAt(const Sound& sound, size_t frame) {
  return frame < sound.right.size() ? (sound.left[frame] + sound.right[frame]) * 0.5f : sound.left[frame];
}

double fadeFrames(double seconds, int rate) {
  return std::isfinite(seconds) && seconds > 0 ? seconds * rate : 0;
}

void audition(Desk& desk, const Channel& channel, const Sound& sound, const SampleEdit& edit) {
  if (!desk.audition) return;
  const auto [first, second] = rangeOf(sound, edit);
  const double seconds = sound.rate > 0 ? static_cast<double>(second - first) / sound.rate : 0;
  desk.audition(channel.root, 100, seconds);
}

void applyDrag(Part part, Sound& sound, SampleEdit& edit, double at, bool exact, double framesPerPixel) {
  const size_t length = sound.frames();
  if (length == 0 || sound.rate <= 0 || !std::isfinite(at)) return;
  const auto [first, second] = rangeOf(sound, edit);
  double frame = std::clamp(at, 0.0, static_cast<double>(length));

  if (part == Part::Start || part == Part::End) {
    // There is no meaningful trim handle to move in a sound shorter than the
    // minimum rendered interval.
    if (length <= kShortestSample || second <= first) return;
    if (!exact && frame > 0 && frame < static_cast<double>(length)) {
      const double wanted = std::max(8.0, std::round(6 * framesPerPixel));
      const size_t range = static_cast<size_t>(std::min(wanted, 65536.0));
      frame = static_cast<double>(nearestZeroCrossing(sound, static_cast<size_t>(std::round(frame)), range));
    }
    if (part == Part::Start) {
      const double latest = static_cast<double>(second >= kShortestSample ? second - kShortestSample : 0);
      edit.start = std::min(frame, latest) / static_cast<double>(length);
      edit.start = std::clamp(edit.start, 0.0, 1.0);
    } else {
      const double earliest = static_cast<double>(std::min(length, first + kShortestSample));
      edit.end = std::max(frame, earliest) / static_cast<double>(length);
      edit.end = std::clamp(edit.end, 0.0, 1.0);
    }
  } else if (part == Part::FadeIn) {
    const double frames = std::clamp(frame - static_cast<double>(first), 0.0, static_cast<double>(second - first));
    edit.fadeIn = frames / sound.rate;
  } else if (part == Part::FadeOut) {
    const double frames = std::clamp(static_cast<double>(second) - frame, 0.0, static_cast<double>(second - first));
    edit.fadeOut = frames / sound.rate;
  }
}

}  // namespace

struct SampleEditor::State {
  SoundPtr sound;
  std::shared_ptr<const Peaks> peaks;
  Rect view, ruler, wave;
  double firstFrame = 0;
  double framesPerPixel = 1;
  bool fitted = false;
  Part drag = Part::None;
  bool dragMoved = false;
  bool dragChanged = false;
  float dragX = 0;
  bool normalizationValid = false;
  size_t normalizationFirst = 0, normalizationSecond = 0;
  double normalization = 1;

  double displayGain(const Sound& s, const SampleEdit& edit, size_t first, size_t second) {
    const double gain = std::isfinite(edit.gain) ? edit.gain : 1;
    if (!edit.normalize) return gain;
    if (!normalizationValid || normalizationFirst != first || normalizationSecond != second) {
      float peak = 0;
      for (size_t frame = first; frame < second; frame++) {
        peak = std::max(peak, std::fabs(s.left[frame]));
        if (frame < s.right.size()) peak = std::max(peak, std::fabs(s.right[frame]));
      }
      normalization = peak > 0 ? 0.98 / peak : 1;
      normalizationFirst = first;
      normalizationSecond = second;
      normalizationValid = true;
    }
    return gain * normalization;
  }

  double frameAt(float px) const {
    return firstFrame + (static_cast<double>(px) - view.x) * framesPerPixel;
  }

  float place(double frame) const {
    return view.x + static_cast<float>((frame - firstFrame) / framesPerPixel);
  }

  void clampView(size_t frames) {
    if (!std::isfinite(framesPerPixel) || framesPerPixel <= 0) framesPerPixel = 1;
    if (!std::isfinite(firstFrame)) firstFrame = 0;
    const double span = std::max(0.0f, view.w) * framesPerPixel;
    const double padding = 8 * framesPerPixel;
    const double low = -padding;
    const double high = std::max(low, static_cast<double>(frames) + padding - span);
    firstFrame = std::clamp(firstFrame, low, high);
  }

  Part partAt(float px, float py, const SampleEdit& edit) const {
    if (!sound || sound->frames() == 0 || !wave.contains(px, py)) return Part::None;
    const auto [first, second] = rangeOf(*sound, edit);
    const float a = place(static_cast<double>(first)), b = place(static_cast<double>(second));
    if (py < ruler.bottom() + kFadeHeight) {
      const float in = place(first + fadeFrames(edit.fadeIn, sound->rate));
      const float out = place(second - fadeFrames(edit.fadeOut, sound->rate));
      if (std::fabs(px - out) <= kHandleRadius + 1) return Part::FadeOut;
      if (std::fabs(px - in) <= kHandleRadius + 1) return Part::FadeIn;
    }
    if (std::fabs(px - a) <= kHandleRadius) return Part::Start;
    if (std::fabs(px - b) <= kHandleRadius) return Part::End;
    return px > a && px < b ? Part::Body : Part::Outside;
  }
};

SampleEditor::SampleEditor() : s_(std::make_unique<State>()) {}
SampleEditor::~SampleEditor() = default;

float SampleEditor::x(double frame) const {
  return s_->place(frame);
}

std::string SampleEditor::info(const Sound& sound, const SampleEdit& edit) {
  if (sound.frames() == 0 || sound.rate <= 0) return {};
  const auto [first, second] = rangeOf(sound, edit);
  return lengthText(static_cast<double>(first) / sound.rate) + " → " + lengthText(static_cast<double>(second) / sound.rate) +
         " (" + lengthText(static_cast<double>(second - first) / sound.rate) + ")";
}

void SampleEditor::draw(Ui& u, const Rect& r, Desk& desk, const Source& source, std::string_view empty, bool keys) {
  State& state = *s_;
  if (state.sound != source.sound) {
    state.sound = source.sound;
    state.fitted = false;
    state.firstFrame = 0;
    state.framesPerPixel = 1;
    state.drag = Part::None;
    state.dragMoved = state.dragChanged = false;
    state.normalizationValid = false;
  }
  state.peaks = source.peaks;
  state.view = r;
  const float rulerHeight = std::min(kRulerHeight, std::max(0.0f, r.h));
  state.ruler = {r.x, r.y, std::max(0.0f, r.w), rulerHeight};
  state.wave = {r.x, r.y + rulerHeight, std::max(0.0f, r.w), std::max(0.0f, r.h - rulerHeight)};

  if (!r.empty()) u.d.box(r, rgb(0x0c0e12));
  const bool usable = source.sound && source.peaks && source.sound->frames() > 0 && source.sound->rate > 0 &&
                      desk.channel < desk.project.channels.size();
  if (r.empty()) return;
  if (!usable) {
    state.drag = Part::None;
    if (!empty.empty()) u.d.text(r, empty, ui(10.5f), rgb(0x7d8596), Align::Center);
    return;
  }

  Sound& sound = *const_cast<Sound*>(source.sound.get());
  // SoundPtr is const for callers; edits only concern Channel::edit. This
  // reference is never written and keeps the interaction helpers simple.
  Channel& channel = desk.project.channels[desk.channel];
  SampleEdit& edit = channel.edit;
  const size_t length = sound.frames();

  if (!state.fitted && r.w >= 20) {
    state.framesPerPixel = std::max(0.05, static_cast<double>(length) / std::max(1.0f, r.w - 16));
    state.firstFrame = -8 * state.framesPerPixel;
    state.fitted = true;
  }
  state.clampView(length);

  const Id id = makeId("studio.sample-editor.waveform");
  float sideways = 0;
  const float scrolled = u.wheel(id, r, &sideways);
  if (scrolled != 0 || sideways != 0) {
    if (u.ctrl) {
      const double at = state.frameAt(u.mx);
      const double widest = std::max(1.0, static_cast<double>(length) / std::max(50.0f, r.w - 16));
      const double factor = std::pow(1.25, -static_cast<double>(scrolled));
      state.framesPerPixel = std::min(widest, std::max(0.05, state.framesPerPixel * factor));
      state.firstFrame = at - (static_cast<double>(u.mx) - r.x) * state.framesPerPixel;
    } else {
      state.firstFrame += static_cast<double>(sideways - scrolled) * kNotch * state.framesPerPixel;
    }
    state.clampView(length);
  }

  const Hit hit = u.hit(id, r);
  if (hit.rightClicked) u.use();  // The reference suppresses the context menu.
  if (hit.doubleClicked) {
    edit.start = 0;
    edit.end = 1;
    state.drag = Part::None;
    state.dragMoved = state.dragChanged = false;
    if (desk.changed) desk.changed();
  } else {
    if (hit.pressed) {
      state.drag = state.partAt(u.mx, u.my, edit);
      state.dragX = u.mx;
      state.dragMoved = state.dragChanged = false;
    }
    if (state.drag != Part::None && (hit.held || hit.released)) {
      if (std::fabs(u.mx - state.dragX) > 2) state.dragMoved = true;
      const bool adjustable = state.drag == Part::Start || state.drag == Part::End || state.drag == Part::FadeIn ||
                              state.drag == Part::FadeOut;
      if (hit.held && state.dragMoved && adjustable) {
        const SampleEdit before = edit;
        applyDrag(state.drag, sound, edit, state.frameAt(u.mx), u.alt, state.framesPerPixel);
        if (!(before == edit)) state.dragChanged = true;
      }
      if (hit.released) {
        if (!state.dragMoved && state.drag == Part::Body) {
          studio::audition(desk, channel, sound, edit);
        } else if (state.dragMoved && state.dragChanged && adjustable && desk.changed) {
          desk.changed();
        }
        state.drag = Part::None;
        state.dragMoved = state.dragChanged = false;
      }
    }
  }

  if (hit.hover && !u.busy()) {
    const Part part = state.partAt(u.mx, u.my, edit);
    if (part == Part::Start || part == Part::End || part == Part::FadeIn || part == Part::FadeOut) {
      u.setCursor(Cursor::SizeWE);
    } else if (part == Part::Body) {
      u.setCursor(Cursor::Hand);
    }
  }
  if (keys && u.keyPressed(key::Space)) studio::audition(desk, channel, sound, edit);

  const auto [first, second] = rangeOf(sound, edit);
  const float a = state.place(static_cast<double>(first)), b = state.place(static_cast<double>(second));
  if (!state.wave.empty()) {
    const Rect kept = intersect(state.wave, {a, state.wave.y, std::max(0.0f, b - a), state.wave.h});
    if (!kept.empty()) u.d.box(kept, rgb(0x12151b));

    u.d.pushClip(state.wave);
    const float middle = state.wave.cy();
    const float amplitude = std::max(0.0f, state.wave.h * 0.5f - 4);
    const Color inside = fade(rgb(channel.color), 0.95f);
    const Color outside = fade(rgb(0x3a4050), 0.6f);
    const size_t peakCount = std::min(state.peaks->low.size(), state.peaks->high.size());
    const int columns = static_cast<int>(std::min<double>(std::ceil(state.wave.w), std::numeric_limits<int>::max()));
    const double fadeIn = fadeFrames(edit.fadeIn, sound.rate);
    const double fadeOut = fadeFrames(edit.fadeOut, sound.rate);
    const double displayGain = state.displayGain(sound, edit, first, second);

    for (int column = 0; column < columns; column++) {
      const float px = state.wave.x + column;
      const bool selected = px >= a && px <= b;
      double f1 = std::floor(state.frameAt(px));
      double f2 = std::floor(state.frameAt(px + 1));
      if (selected && edit.reverse) {
        const double mirror = static_cast<double>(first + second) - 1;
        const double source1 = mirror - f2, source2 = mirror - f1;
        f1 = std::floor(source1);
        f2 = std::floor(source2);
      }
      if (f2 < 0 || f1 >= static_cast<double>(length)) continue;
      float low = 1, high = -1;
      bool found = false;
      if (state.framesPerPixel >= kPeakFrames && peakCount > 0) {
        const size_t bucket1 = static_cast<size_t>(std::max(0.0, std::floor(f1 / kPeakFrames)));
        const size_t bucket2 = std::min(peakCount - 1,
                                        static_cast<size_t>(std::max(0.0, std::floor(f2 / kPeakFrames))));
        if (bucket1 < peakCount && bucket1 <= bucket2) {
          for (size_t bucket = bucket1; bucket <= bucket2; bucket++) {
            const float lo = state.peaks->low[bucket], hi = state.peaks->high[bucket];
            if (std::isfinite(lo)) low = std::min(low, lo);
            if (std::isfinite(hi)) high = std::max(high, hi);
            found = found || std::isfinite(lo) || std::isfinite(hi);
          }
        }
      } else {
        const size_t i1 = static_cast<size_t>(std::clamp(f1, 0.0, static_cast<double>(length - 1)));
        const size_t i2 = static_cast<size_t>(std::clamp(std::max(f1, f2), 0.0, static_cast<double>(length - 1)));
        for (size_t frame = i1; frame <= i2; frame++) {
          const float value = monoAt(sound, frame);
          if (!std::isfinite(value)) continue;
          low = std::min(low, value);
          high = std::max(high, value);
          found = true;
        }
      }
      if (!found || high < low) continue;
      double gain = 1;
      if (selected) {
        const double frame = state.frameAt(px);
        if (fadeIn > 0 && frame - first < fadeIn) gain = std::max(0.0, (frame - first) / fadeIn);
        if (fadeOut > 0 && second - frame < fadeOut) gain = std::min(gain, std::max(0.0, (second - frame) / fadeOut));
        gain *= displayGain;
      }
      const float y1 = middle - static_cast<float>(high * gain) * amplitude;
      const float y2 = middle - static_cast<float>(low * gain) * amplitude;
      u.d.soft({px, y1, 1, std::max(1.0f, y2 - y1)}, selected ? inside : outside);
    }

    if (state.wave.h >= 1) u.d.box({state.wave.x, std::round(middle), state.wave.w, 1}, rgba(0xffffff, 0.12f));
    if (state.wave.h >= 4) {
      const float fadeY = state.ruler.bottom() + kFadeHeight * 0.5f;
      const float in = state.place(first + fadeIn);
      const float out = state.place(second - fadeOut);
      const Color fadeLine = rgba(0xffffff, 0.75f);
      u.d.line({a, state.wave.bottom() - 2}, {in, fadeY}, fadeLine);
      u.d.line({in, fadeY}, {out, fadeY}, fadeLine);
      u.d.line({out, fadeY}, {b, state.wave.bottom() - 2}, fadeLine);
      for (const float handle : {in, out}) {
        const Rect box{handle - 4, fadeY - 4, 8, 8};
        u.d.box(box, theme::kWhite);
        u.d.box(box.inset(2), rgb(0x0c0e12));
      }
      u.d.box({std::round(a), state.wave.y, 1.5f, state.wave.h}, theme::kWhite);
      u.d.box({std::round(b) - 1, state.wave.y, 1.5f, state.wave.h}, theme::kWhite);
      if (state.wave.h >= 18) {
        const float labelY = state.wave.bottom() - 16;
        const Rect startLabel{a, labelY, 14, 14};
        const Rect endLabel{b - 14, labelY, 14, 14};
        u.d.box(startLabel, theme::kWhite);
        u.d.box(endLabel, theme::kWhite);
        u.d.text({a + 4, labelY, 10, 14}, "S", ui(9, 700), rgb(0x0c0e12));
        u.d.text({b - 10.5f, labelY, 10, 14}, "E", ui(9, 700), rgb(0x0c0e12));
      }
    }
    u.d.popClip();
  }

  if (!state.ruler.empty()) {
    u.d.box(state.ruler, rgb(0x0f1116));
    u.d.box({state.ruler.x, state.ruler.bottom() - 1, state.ruler.w, 1}, rgba(0xffffff, 0.08f));
    constexpr std::array<double, 18> steps{0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5,
                                           1,     2,     5,     10,   30,   60,   120,  300,  600};
    const double secondsPerPixel = state.framesPerPixel / sound.rate;
    double step = 600;
    for (const double candidate : steps) {
      if (candidate / secondsPerPixel >= 64) {
        step = candidate;
        break;
      }
    }
    double seconds = std::max(0.0, std::floor(state.firstFrame / sound.rate / step) * step);
    const double last = state.frameAt(state.ruler.right()) / sound.rate;
    for (int tick = 0; tick < 256 && seconds <= last; tick++) {
      const float at = state.place(seconds * sound.rate);
      if (at >= state.ruler.right()) break;
      if (at >= state.ruler.x) {
        u.d.box({std::round(at), state.ruler.bottom() - 6, 1, 6}, rgba(0xffffff, 0.25f));
        char label[48];
        if (step >= 1) {
          std::snprintf(label, sizeof(label), "%.0f s", seconds);
        } else {
          std::snprintf(label, sizeof(label), "%.0f ms", seconds * 1000);
        }
        const float tx = at + 4;
        const float width = state.ruler.right() - tx;
        if (width > 0) u.d.text({tx, state.ruler.y, width, state.ruler.h}, label, ui(10), rgb(0x7d8596));
      }
      const double next = seconds + step;
      if (!(next > seconds)) break;
      seconds = next;
    }
  }
}

}  // namespace omapp::studio
