// The Studio among the waveforms of the decks: its notes scroll under the same
// playhead, at the same scale, with its loop at hand (owner: app). Same
// geometry as waveRow() in view/waves.cpp.
// Port of the "lane" of src/js/studio/studio.js.
#include <algorithm>
#include <array>
#include <cmath>

#include "studio/editor_state.h"

namespace omapp::studio {

void Editor::State::lane(Ui& u, const Rect& r) {
  if (!app) return;
  DrawList& d = u.d;
  constexpr Color kInk = rgb(0xc9d2e6);
  d.box(r, rgb(0x050608), rgb(0x15171c));
  d.box({r.x, r.y, 3, r.h}, kInk);
  const Rect badge{r.x + 9, std::floor(r.cy() - 10), 24, 20};
  const Hit open = u.hit(makeId("lane-open"), badge);
  if (open.hover) d.box(badge, fade(kInk, 0.16f));
  d.outline(badge, kInk);
  d.text(badge, "ST", display(12, 700), kInk, Align::Center, false);
  u.tip(open, tr("studio_lane_open"));

  const Rect frame{r.x + 41, r.y + 5, r.w - 104, r.h - 10};
  d.box(frame, theme::kInset, fade(theme::kWhite, 0.043f), 5);
  const Rect in = frame.inset(1);
  if (const float notches = u.wheel(makeId("lane"), r); notches != 0) app->zoomWaves(std::pow(1.18, -notches));

  // In ticks from the start of the loop, which is repeated on both sides.
  const Project& p = desk.project;
  const double bpm = bpmNow(), px = in.w / (std::max(0.5, app->waveWindow) * (bpm > 0 ? bpm : 120) / 60 * kBeat);
  const double loop = std::max(kBeat, flat.loopEnd - flat.loopStart), heard = running ? tick - flat.loopStart : 0;
  const double from = heard - in.w / 2 / px, to = heard + in.w / 2 / px;
  const auto x = [&](double t) { return in.cx() + static_cast<float>((t - heard) * px); };
  d.pushClip(in);
  for (double t = std::floor(from / kBeat) * kBeat; t <= to; t += kBeat) {
    const double inside = t - std::floor(t / loop) * loop;
    const bool start = inside < 0.5;
    d.box({std::round(x(t)), in.y, start ? 2.0f : 1.0f, in.h}, rgba(0xffffff, start ? 0.75f : std::fmod(inside, kBar) < 0.5 ? 0.3f : 0.1f));
  }
  std::array<bool, kMaxChannels> off{};
  for (size_t i = 0; i < p.channels.size(); i++) off[i] = silent(p, i);
  const float row = std::max(2.0f, (in.h - 4) / static_cast<float>(p.channels.size()));
  for (double turn = std::floor(from / loop) * loop; turn <= to; turn += loop) {
    const double origin = turn - flat.loopStart;
    auto n = std::lower_bound(flat.notes.begin(), flat.notes.end(), std::max<double>(flat.loopStart, from - origin - longest),
                              [](const FlatNote& a, double t) { return a.tick < t; });
    for (; n != flat.notes.end() && n->tick < flat.loopEnd && origin + n->tick <= to; ++n) {
      const auto channel = static_cast<size_t>(n->channel);
      if (channel >= p.channels.size() || off[channel]) continue;
      const Rect b{x(origin + n->tick), in.y + 2 + static_cast<float>(channel) * row, std::max(2.0f, static_cast<float>(n->length * px) - 1), std::max(1.5f, row - 1)};
      if (b.right() < in.x) continue;
      d.soft(b, fade(rgb(p.channels[channel].color), (running ? 1.0f : 0.55f) * (0.4f + 0.6f * static_cast<float>(n->velocity) / 127)));
    }
  }
  d.popClip();
  d.text({frame.right(), r.y, r.right() - 7 - frame.right(), r.h}, bpm > 0 ? fixed(bpm, 1) : "--.-", display(14, 700), kInk, Align::Right, false);

  // Transport and loop, at the left of the notes.
  Rect line{in.x + 6, std::round(in.cy() - 10), in.w - 12, 20};
  PushStyle s;
  s.on = color::kGlow;
  s.font = ui(9.5f, 700, 0.38f);
  s.icon = 11;
  PushStyle green = s;
  green.on = color::kPlay;
  green.onText = rgb(0x06140c);
  if (push(u, makeId("lane-play"), line.cutLeft(26, 4), running ? Icon::Stop : Icon::Play, {}, running, tr("studio_play"), green)) play(!running);
  for (const int beats : {4, 8, 16, 32}) {
    const std::string label = std::to_string(beats);
    const int looped = p.songMode ? flat.loopEnd - flat.loopStart : p.pattern().length();
    if (!push(u, makeId("lane-loop", static_cast<uint64_t>(beats)), line.cutLeft(26, 4), Icon::None, label, looped == beats * kBeat,
              tr("studio_lane_loop", {{"n", beats}}), s)) continue;
    if (p.songMode) {
      desk.project.song.loopEnd = p.song.loopStart + beats * kBeat;
      commit();
    } else {
      setBars(beats / 4);
    }
  }
  if (!p.songMode) {
    const auto shift = [&](int beatsLater) {
      desk.project.loopOffset = ((p.loopOffset + beatsLater) % 4 + 4) % 4;
      commit();
    };
    if (push(u, makeId("lane-back"), line.cutLeft(26, 4), Icon::None, "◂", false, tr("studio_lane_shift_back"), s)) shift(-1);
    if (push(u, makeId("lane-forward"), line.cutLeft(26, 4), Icon::None, "▸", false, tr("studio_lane_shift_fwd"), s)) shift(1);
  }
  if (open.clicked) app->openStudio(true);
}

}  // namespace omapp::studio
