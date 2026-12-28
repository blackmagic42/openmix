// The scrolling waveforms, one above the other under the same playhead: what is
// about to be heard, the beats, the loops and the cues. They can be scratched,
// zoomed, and take the tracks dropped on them. The notes of the Studio come last.
#include <algorithm>
#include <cmath>
#include <string>

#include "control/controllers.h"
#include "om/grid.h"
#include "studio/editor_main.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr Color kBar = rgb(0xff2d2d), kLoop = rgb(0xe97f16), kFlag = theme::kDark, kFlagText = rgb(0xffb054);

// Where the times of the track are on the screen.
struct Lane {
  Rect r;
  double from = 0;   // time at the left edge
  double perUnit = 1;

  double to() const { return from + perUnit * r.w; }
  float x(double t) const { return r.x + static_cast<float>((t - from) / perUnit); }
  bool sees(double t, double units = 12) const { return t > from - units * perUnit && t < to() + units * perUnit; }
  Rect stroke(double t, float width) const { return {x(t) - width / 2, r.y, width, r.h}; }
};

// The lines are where the engine puts the beats: a phrase of 16 and a bar show
// more than the other beats.
void beats(DrawList& d, const Lane& lane, const Deck& k, double offset) {
  const om::BeatGrid& grid = k.grid;
  const double from = std::max(0.0, lane.from), to = std::min(k.duration, lane.to());
  const bool detected = grid.hasDynamic();
  if (to <= from || !(detected || grid.hasFixed())) return;
  const double period = detected ? om::grid::localPeriod(grid, (from + to) / 2, offset) : 60 / grid.bpm;
  if (!(period > 0)) return;
  const double beatWidth = period / lane.perUnit;
  const int anchor = detected ? grid.barAnchor : 0;
  const auto index = [&](double t) { return detected ? om::grid::indexFracAt(grid, t, offset) : (t - grid.beatOffset) / period; };
  const auto time = [&](double i) { return detected ? om::grid::timeAtIndex(grid, i, offset) : grid.beatOffset + i * period; };
  const float tick = std::max(5.0f, std::round(lane.r.h * 0.1f)), bottom = lane.r.bottom();
  const Color line = fade(theme::kWhite, 0.22f), end = fade(theme::kWhite, 0.6f), quarter = fade(theme::kWhite, 0.3f);

  const int first = static_cast<int>(std::ceil(index(from))), last = static_cast<int>(std::floor(index(to)));
  for (int i = first; i <= last; i++) {
    const double t = time(i);
    const int inPhrase = ((i - anchor) % 16 + 16) % 16;
    if (detected && inPhrase == 0) {
      d.box(lane.stroke(t, 3), kBar);
      d.box({lane.x(t) - 3.5f, lane.r.y, 7, 4}, kBar);
    } else if (inPhrase % 4 == 0) {
      d.box(lane.stroke(t, 2), fade(kBar, detected ? 0.85f : 0.95f));
    } else if (beatWidth >= 4) {
      const Rect beat = lane.stroke(t, 1);
      d.box(beat, line);
      d.box({beat.x, beat.y, 1, tick}, end);
      d.box({beat.x, bottom - tick, 1, tick}, end);
    }
    if (beatWidth <= 34) continue;
    for (int q = 1; q < 4; q++) {
      const float x = lane.x(time(i + q * 0.25)) - 0.5f;
      d.box({x, lane.r.y, 1, 6}, quarter);
      d.box({x, bottom - 6, 1, 6}, quarter);
    }
  }
}

void loopMarks(DrawList& d, const Lane& lane, const Deck& k) {
  const auto flag = [&](double t, std::string_view name, bool before) {
    const float x = lane.x(t);
    d.box(lane.stroke(t, 2), fade(kLoop, 0.95f));
    const Rect box{before ? x - 21 : x + 1, lane.r.y, 20, 12};
    d.box(box, kFlag);
    d.text(box, name, ui(9, 900), kFlagText, Align::Center, false);
  };
  if (k.looping) {
    const float a = std::max(lane.x(k.loopStart), lane.r.x), b = std::min(lane.x(k.loopEnd), lane.r.right());
    if (b > a) d.box({a, lane.r.y, b - a, lane.r.h}, fade(kLoop, 0.25f));
    flag(k.loopStart, "IN", false);
    flag(k.loopEnd, "OUT", true);
  } else if (isSet(k.loopIn)) {
    flag(k.loopIn, "IN", false);
  }
}

void cues(DrawList& d, const Lane& lane, const Deck& k) {
  if (isSet(k.cuePoint) && k.cuePoint > 0.005 && lane.sees(k.cuePoint, 30)) {
    const float x = lane.x(k.cuePoint), y = lane.r.bottom();
    const Color c = theme::kCue[1];
    d.box(lane.stroke(k.cuePoint, 2), c);
    d.triangle({x - 7, y}, {x + 7, y}, {x, y - 10}, c);
    d.text({x + 6, y - 11, 24, 10}, "CUE", ui(8, 900), c, Align::Left, false);
  }
  for (int i = 0; i < kHotCues; i++) {
    const double t = k.hotCues[static_cast<size_t>(i)];
    if (!isSet(t) || !lane.sees(t)) continue;
    const float x = lane.x(t), y = lane.r.y;
    const Color c = theme::kCue[i % 8];
    d.box(lane.stroke(t, 2), c);
    d.box({x - 1, y, 11, 11}, c);
    const char letter = static_cast<char>('A' + i);
    d.text({x - 1, y, 11, 11}, {&letter, 1}, ui(8.5f, 800), theme::kDark, Align::Center, false);
  }
}

// The hand on the record. A simple click never cuts the music: the record is
// held from the first real move.
void scratch(App& app, int i, const Hit& h, double perUnit) {
  Deck& k = app.deck(i);
  App::Drag& hand = app.hand;
  if (k.loaded && h.pressed) {
    hand = {};
    hand.deck = i;
  }
  if (hand.deck != i || hand.overview) return;
  if (h.held && h.moved && !hand.moving) {
    hand.moving = true;
    hand.from = k.currentTime();
    hand.x = app.ui.mx;
    app.scratchStart(i);
  }
  if (hand.moving && h.held && h.dx != 0) app.scratchMove(i, hand.from - (app.ui.mx - hand.x) * perUnit);
  if (h.released || !h.held) {
    if (hand.moving) app.scratchEnd(i, true);
    hand.deck = -1;
  }
}

void waveRow(App& app, int i, const Rect& r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  const Deck& k = app.deck(i);
  const Color color = theme::kDeck[i];
  const bool chosen = app.active == i;

  if (chosen) d.shadow(r, color, 14, 0, 0, -4);
  d.box(r, rgb(0x050608), chosen ? color : rgb(0x15171c));
  if (chosen) d.shadow(r, color, 18, 0, 0, -12, 0, true);
  d.box({r.x, r.y, 3, r.h}, color);

  const char digit = static_cast<char>('1' + i);
  const Rect badge{r.x + 9, std::floor(r.cy() - 10), 24, 20};
  d.outline(badge, color);
  d.text(badge, {&digit, 1}, display(13, 700), color, Align::Center);

  const Rect frame{r.x + 41, r.y + 5, r.w - 104, r.h - 10};
  d.box(frame, theme::kInset, fade(theme::kWhite, 0.043f), 5);
  if (app.controllers) app.controllers->reach.waves[static_cast<size_t>(i)] = frame;

  Lane lane{frame.inset(1)};
  // The scale follows neither the small corrections of the sync nor a nudge.
  lane.perUnit = app.waveWindow * app.cleanTempo(i) / lane.r.w;
  const Hit h = u.hit(makeId("wave", i), frame);
  if (h.hover && k.loaded) u.setCursor(Cursor::Hand);
  scratch(app, i, h, lane.perUnit);
  if (const float notches = u.wheel(makeId("wave", i), r); notches != 0) app.zoomWaves(std::pow(1.18, -notches));

  if (k.loaded) {
    const double t = k.positionAt(app.shown);
    lane.from = t - lane.perUnit * lane.r.w / 2;
    d.pushClip(lane.r);
    if (k.wave) d.wave({lane.r, k.wave, lane.from, lane.perUnit, lane.r.cx(), 1, 0.5f, 0.47f, app.palette});
    beats(d, lane, k, app.mix.gridOffset);
    loopMarks(d, lane, k);
    cues(d, lane, k);
    d.popClip();
  }

  const double bpm = app.heardBpm(i);
  d.text({frame.right(), r.y, r.right() - 7 - frame.right(), r.h}, bpm > 0 ? fixed(bpm, 1) : "--.-", display(14, 700), color, Align::Right, false);

  const DropHit drop = u.drop(makeId("wave-drop", i), r, kDragTracks | kDragUrl);
  if (drop.over) {
    d.outline(r, theme::kWhite);
    d.shadow(r, fade(theme::kWhite, 0.55f), 14, 0, 0, -2);
  }
  app.pressedIn(i, r);
  if (drop.dropped) app.drop(i, *drop.data);
}

// Over the end of the first waveform, clear of the BPM: row of the Studio, sound of the scratch, zoom.
void controls(App& app, const Rect& row) {
  Ui& u = app.ui;
  ButtonStyle s;
  s.font = ui(14, 800);
  s.top = s.bottom = fade(theme::kPanel2, 0.9f);
  s.border = rgb(0x262a31);
  s.opacity = 0.7f;
  Rect line{row.x, row.y + 9, row.w - 67, 25};
  Hit h;
  if (button(u, makeId("zoom-in"), line.cutRight(26, 3), "+", s, false, &h)) app.zoomWaves(1 / 1.35);
  u.tip(h, tr("zoom_in"));
  if (button(u, makeId("zoom-out"), line.cutRight(26, 3), "−", s, false, &h)) app.zoomWaves(1.35);
  u.tip(h, tr("zoom_out"));
  const Rect sound = line.cutRight(34, 3);
  if (button(u, makeId("scratch-sound"), sound, "", s, app.scratchSound, &h)) {
    app.scratchSound = !app.scratchSound;
    app.settings.setFlag("scratchSound", app.scratchSound);
    app.flash(std::string(tr(app.scratchSound ? "scratch_enabled_status" : "scratch_disabled_status")));
  }
  u.d.icon(sound, app.scratchSound ? 0xE767 : 0xE74F, 13, app.scratchSound ? theme::kWhite : s.text);
  u.tip(h, tr("scratch_sound"));
  if (button(u, makeId("studio-pin"), line.cutRight(34), "ST", s, app.studioPinned, &h)) app.pinStudio(!app.studioPinned);
  u.tip(h, tr("studio_lane_pin"));
}

}  // namespace

void waveRows(App& app, Rect r, float row) {
  DrawList& d = app.ui.d;
  // The Studio takes its row from the height of the others.
  const bool studio = app.studioEditor && (app.studioPinned || app.studioEditor->playing());
  const auto decks = static_cast<float>(app.deckCount);
  if (studio) row = std::floor(decks * (row + 4) / (decks + 1)) - 4;
  const Rect first{r.x + 8, r.y + 6, r.w - 16, row};
  for (int i = 0; i < app.deckCount; i++) waveRow(app, i, first.moved(0, static_cast<float>(i) * (row + 4)));
  if (studio) app.studioEditor->lane(app.ui, first.moved(0, decks * (row + 4)));
  const Rect head{first.x + 41 + (first.w - 104) / 2 - 1, first.y, 2, (studio ? decks + 1 : decks) * (row + 4) - 4};
  d.shadow(head, fade(theme::kWhite, 0.8f), 8);
  d.box(head, theme::kWhite);
  controls(app, first);
}

}  // namespace omapp
