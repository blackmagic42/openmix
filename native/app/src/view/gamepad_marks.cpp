// Player cursors, L2/R2 targets, waveform previews and the neon impact marks.
// Called after the panels and before Ui::overlays(), so dialogs stay on top.
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

#include "control/controllers.h"
#include "om/grid.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr double kJumpRows[5] = {2, 1, 0.5, 0.25, 0.125};
constexpr double kLoopRows[5] = {16, 8, 4, 2, 1};

bool same(const Rect& a, const Rect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

void tag(DrawList& d, const Rect& frame, std::string_view text, Color color, bool below) {
  const Font font = ui(8, 800);
  const float width = std::ceil(d.width(text, font)) + 10;
  const Rect box{frame.right() - width, below ? frame.bottom() + 2 : frame.y - 13, width, 12};
  d.box(box, color);
  d.text(box, text, font, theme::kDark, Align::Center, false);
}

void cursorFrame(DrawList& d, const Rect& target, Color color, int nested, std::string_view label) {
  if (target.empty()) return;
  const Rect r = target.inset(-3 - static_cast<float>(nested) * 5);
  d.glow(r, color, 10);
  d.glow(r, fade(color, 0.33f), 22);
  d.outline(r, color, 2);
  tag(d, r, label, color, nested > 0);
}

void padFrame(DrawList& d, const Rect& target, Color color, std::string_view label, bool below) {
  if (target.empty()) return;
  const Rect r = target.inset(-2);
  d.box(r, fade(color, 0.19f));
  d.glow(r, color, 9);
  d.glow(r, fade(color, 0.4f), 18);
  d.dashes(r, color, 2);
  tag(d, r, label, color, below);
}

Rect cursorRect(const Controllers::Reach& reach, const GamepadPlayer& pad) {
  if (pad.cur.r >= 6) return reach.library;
  if (pad.cur.r == 0) return pad.cur.c == 4 ? reach.color : reach.select[static_cast<size_t>(std::clamp(pad.cur.c, 0, kDecks - 1))];
  if (pad.cur.c == 4) return reach.fx[static_cast<size_t>(std::clamp(pad.cur.r - 1, 0, 3))];
  const int deck = std::clamp(pad.cur.c, 0, kDecks - 1);
  return reach.knobs[static_cast<size_t>(deck)][static_cast<size_t>(std::clamp(pad.cur.r - 1, 0, 4))];
}

void preview(DrawList& d, const Controllers::Reach& reach, const GamepadPlayer& pad, const App& app) {
  if (pad.cur.r < 1 || pad.cur.r > 5 || pad.cur.c == 4 || (pad.mode != GamepadPadMode::Jump && pad.mode != GamepadPadMode::Loop)) return;
  const int deck = std::min(pad.cur.c, app.deckCount - 1);
  const Deck& k = app.deck(deck);
  const Rect r = reach.waves[static_cast<size_t>(deck)];
  if (!k.loaded || !(k.bpm() > 0) || r.empty()) return;
  const Color color = theme::kPlayer[pad.index % 4];
  const double current = k.positionAt(app.shown);
  const double window = app.waveWindow * app.cleanTempo(deck);
  const auto x = [&](double t) { return r.cx() + static_cast<float>((t - current) / window * r.w); };
  const double beats = pad.mode == GamepadPadMode::Jump ? kJumpRows[pad.cur.r - 1] * 4 : kLoopRows[pad.cur.r - 1];
  const auto gridTime = [&](double from, double away) {
    if (k.grid.hasDynamic()) {
      const double at = om::grid::indexFracAt(k.grid, from, app.mix.gridOffset);
      const double t = om::grid::timeAtIndex(k.grid, at + away, app.mix.gridOffset);
      if (isSet(t)) return t;
    }
    return from + away * 60 / k.bpm();
  };
  const auto line = [&](double t) {
    const float at = x(t);
    if (at < r.x || at > r.right()) return;
    const Rect mark{at - 1, r.y, 2, r.h};
    d.shadow(mark, fade(color, 0.8f), 6);
    d.box(mark, fade(color, 0.9f));
  };
  if (pad.mode == GamepadPadMode::Jump) {
    line(gridTime(current, -beats));
    line(gridTime(current, beats));
    return;
  }
  double start = k.looping ? k.loopStart : current;
  if (!k.looping && k.grid.hasDynamic()) {
    const double at = std::round(om::grid::indexFracAt(k.grid, current, app.mix.gridOffset));
    const double t = om::grid::timeAtIndex(k.grid, at, app.mix.gridOffset);
    if (isSet(t)) start = t;
  }
  const double end = gridTime(start, beats);
  const float x0 = std::max(r.x, x(start)), x1 = std::min(r.right(), x(end));
  if (x1 - x0 < 2) return;
  d.box({x0, r.y, x1 - x0, r.h}, fade(color, 0.17f));
  d.box({x0, r.y, 2, r.h}, color);
  d.box({x1 - 2, r.y, 2, r.h}, color);
}

void knobMarks(DrawList& d, const Controllers::Reach& reach, const App& app) {
  for (int deck = 0; deck < app.deckCount; deck++) {
    const Deck& k = app.deck(deck);
    const DeckView& v = app.view[static_cast<size_t>(deck)];
    for (int row = 1; row <= 5; row++) {
      const Rect& r = reach.knobs[static_cast<size_t>(deck)][static_cast<size_t>(row - 1)];
      if (r.empty()) continue;
      const int left = row - 1, right = 10 - row;
      const auto letter = [&](int index, bool rightSide) {
        if (!isSet(k.hotCues[static_cast<size_t>(index)])) return;
        const char text = static_cast<char>('A' + index);
        const Rect box{rightSide ? r.right() + 2 : r.x - 12, r.cy() - 5, 10, 10};
        playersBox(d, box, v.cuePlayers[static_cast<size_t>(index)], rgb(0x8a94ae));
        d.text(box, {&text, 1}, ui(7, 900), theme::kDark, Align::Center, false);
      };
      letter(left, false);
      letter(right, true);
      if (k.looping && std::fabs(k.loopBeats - kLoopRows[row - 1] * v.padScale) < 1e-6) {
        const float radius = std::min(r.w, r.h) * 0.55f;
        const double from = k.playing ? app.now() * 0.35 : 0;
        d.ring({r.cx(), r.cy()}, radius, 2, v.loopPlayer < 0 ? rgb(0x5fe08a) : theme::kPlayer[v.loopPlayer], static_cast<float>(from), static_cast<float>(from + 0.78));
      }
    }
  }
}

void libraryMarks(DrawList& d, App& app, const GamepadManager& pads, const GamepadDeck& deck) {
  const auto& reach = app.controllers->reach;
  const auto& rows = app.browser->rows();
  const auto rowRect = [&](int index) -> Rect {
    const int visible = index - app.list.first;
    return visible >= 0 && visible < static_cast<int>(reach.libraryRows.size()) ? reach.libraryRows[static_cast<size_t>(visible)] : Rect{};
  };
  for (const GamepadPlayer& pad : pads.players()) {
    if (!pad.connected) continue;
    const Color color = theme::kPlayer[pad.index % 4];
    const TrackPtr loaded = deck.loadedTrack(pad.index);
    if (loaded) {
      for (size_t i = 0; i < rows.size(); i++) {
        if (rows[i]->key != loaded->key) continue;
        const Rect r = rowRect(static_cast<int>(i));
        if (!r.empty()) {
          d.box({r.right() - 4, r.y, 4, r.h}, color);
          tag(d, r, tr("gp_player_tag", {{"n", pad.player}}), color, false);
        }
        break;
      }
    }
    if (pad.cur.r < 6 || pad.navSel < 0) continue;
    const Rect r = rowRect(pad.navSel);
    if (!r.empty()) {
      d.box(r, fade(color, 0.12f));
      d.box({r.x, r.y, 4, r.h}, color);
    }
  }
}

void fxList(DrawList& d, App& app, int unit) {
  if (unit < 0) return;
  const Rect anchor = app.controllers->reach.fxType;
  if (anchor.empty()) return;
  constexpr float row = 16;
  const Rect panel{std::max(4.0f, anchor.x), anchor.bottom() + 4, 180, row * om::kNumFxTypes + 8};
  d.shadow(panel, rgba(0x000000, 0.55f), 18, 0, 8);
  d.box(panel, theme::kPanel2, theme::kBorder2);
  Rect line = panel.inset(4, 4);
  for (int type = 0; type < om::kNumFxTypes; type++) {
    const bool on = static_cast<int>(app.mix.fx[static_cast<size_t>(unit)].type) == type;
    if (on) d.box(line, theme::kAccent);
    d.text(line, om::fxTypeName(static_cast<om::FxType>(type)), ui(10, on ? 800 : 400), on ? theme::kWhite : theme::kText);
    line.y += row;
  }
}

}  // namespace

Rect padPart(const Rect& pad, int place, int count) {
  const auto edge = [&](int i) { return std::round(pad.y + pad.h * static_cast<float>(i) / static_cast<float>(count)); };
  return {pad.x, edge(place), pad.w, edge(place + 1) - edge(place)};
}

void playersBox(DrawList& d, const Rect& r, unsigned players, Color none, float opacity) {
  int count = 0;
  for (int p = 0; p < 4; p++) count += players >> p & 1;
  if (!count) d.box(r, none);
  float x = r.x;
  for (int p = 0; p < 4; p++) {
    if (!(players >> p & 1)) continue;
    const float w = r.w / static_cast<float>(count);
    d.box({x, r.y, w, r.h}, fade(theme::kPlayer[p], opacity));
    x += w;
  }
}

void gamepadMarks(App& app) {
  if (!app.controllers) return;
  Controllers& controllers = *app.controllers;
  const GamepadManager& pads = controllers.gamepads();
  DrawList& d = app.ui.d;
  knobMarks(d, controllers.reach, app);
  libraryMarks(d, app, pads, controllers.gamepadDeck());

  std::vector<Rect> earlier;
  for (const GamepadPlayer& pad : pads.players()) {
    if (!pad.connected) continue;
    preview(d, controllers.reach, pad, app);
    Rect target = cursorRect(controllers.reach, pad);
    if (pad.cur.r >= 6 && pad.navSel >= 0) {
      const int visible = pad.navSel - app.list.first;
      if (visible >= 0 && visible < static_cast<int>(controllers.reach.libraryRows.size())) target = controllers.reach.libraryRows[static_cast<size_t>(visible)];
    }
    int nested = 0;
    for (const Rect& other : earlier) nested += same(other, target) ? 1 : 0;
    earlier.push_back(target);
    const Color color = theme::kPlayer[pad.index % 4];
    cursorFrame(d, target, color, nested, tr("gp_player_tag", {{"n", pad.player}}));

    const int deck = GamepadDeck::padDeck(pad, app.deckCount);
    if (deck < 0) continue;
    int place = 0, count = 0;
    for (const GamepadPlayer& other : pads.players()) {
      if (GamepadDeck::padDeck(other, app.deckCount) != deck) continue;
      if (&other == &pad) place = count;
      count++;
    }
    for (const int side : {-1, 1}) {
      const Rect all = controllers.reach.pads[static_cast<size_t>(deck)][static_cast<size_t>(GamepadDeck::sidePad(pad.cur.r, side))];
      padFrame(d, all.empty() ? all : padPart(all, place, count), color, controllers.gamepadDeck().sideLabel(pad, side), place > 0 || count == 1);
    }
  }

  for (const GamepadDeck::Burst& burst : controllers.gamepadDeck().bursts()) {
    const double duration = burst.until - burst.from;
    if (duration <= 0) continue;
    const double elapsed = controllers.gamepadDeck().now() - burst.from;
    if (elapsed < 0 || elapsed >= duration) continue;
    const float progress = static_cast<float>(elapsed / duration);
    const float scale = 1 + 0.9f * progress;
    const Rect r{burst.area.cx() - burst.area.w * scale / 2, burst.area.y, burst.area.w * scale, burst.area.h};
    const Color color = fade(burst.color, 0.85f * (1 - progress));
    d.shadow(r, color, 14);
    d.box(r, color);
  }
  fxList(d, app, controllers.gamepadDeck().fxListUnit());
}

}  // namespace omapp
