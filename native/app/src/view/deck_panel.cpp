// A deck: name and key of the track, the whole track, its queue, the pads, the
// record, the stems, the transport.
#include <algorithm>
#include <any>
#include <array>
#include <bit>
#include <cmath>
#include <string>

#include "om/grid.h"
#include "control/controllers.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr Color kLine = rgb(0x262a31), kLoop = rgb(0xe97f16), kShifted = rgb(0xffd166), kGrid = rgb(0xff8a8a);

// A gamepad whose cursor is on this deck: its L2 and R2 play the pads in a mode of its own.
struct Hand {
  int player = 0;
  PadMode mode = PadMode::Jump;
};

struct Panel {
  App& app;
  Ui& u;
  DrawList& d;
  Deck& k;
  DeckView& v;
  int i;
  Color color;  // of the deck
  float scale;  // two decks: there is more room
  std::array<Hand, kGamepadPlayers> hands{};
  int handCount = 0;

  Id id(std::string_view name, int n = 0) const { return makeId(name, i, n); }
  float px(float v1) const { return std::round(v1 * scale); }
  double position() const { return k.positionAt(app.shown); }
};

// Without a box until the mouse is on it.
ButtonStyle bare(const Font& font, Color text) {
  ButtonStyle s;
  s.font = font;
  s.top = s.bottom = s.border = s.hoverBorder = Color{};
  s.hoverTop = s.hoverBottom = theme::kPanel3;
  s.text = text;
  s.hoverText = theme::kWhite;
  return s;
}

// ---- header -----------------------------------------------------------------------------

void keyTip(Panel& p, const Hit& h, const HeardKey& heard) {
  if (!h.hover) return;
  if (heard.code == kNoKey) {
    p.u.tip(h, tr("key_analyzing"));
    return;
  }
  std::string text = std::string(tr("key_camelot")) + " : " + std::string(keyName(heard.code));
  if (std::abs(heard.cents) >= 5) text += tr("key_cents_hint", {{"cents", heard.cents}});
  const int m = p.app.mix.master();
  if (m >= 0 && m != p.i) {
    const int code = p.app.deck(m).heardKey().code;
    static const char* const kNames[] = {"key_rel_same", "key_rel_compatible", "key_rel_energy", "key_rel_clash"};
    const int far = keyDistance(heard.code, code);
    if (far >= 0) text += tr("key_vs_master", {{"key", std::string(camelotLabel(code))}, {"rel", tr(kNames[std::min(far, 3)])}});
  }
  text += tr("key_click_sync");
  p.u.tip(h, text);
}

// Lock, key heard on the Camelot wheel, shift in semitones. Returns its left edge.
float keyBox(Panel& p, const Rect& head) {
  App& app = p.app;
  Ui& u = p.u;
  DrawList& d = p.d;
  const HeardKey heard = p.k.heardKey();
  const std::string label = !p.k.loaded ? "" : heard.code == kNoKey ? "…" : std::string(camelotLabel(heard.code));
  const Font font = display(p.px(11), 800);
  const float labelWidth = label.empty() ? 0 : std::max(p.px(30), std::ceil(d.width(label, font)) + 10);
  Rect r{0, 0, p.px(115) + (label.empty() ? 0 : labelWidth + 4), p.px(19)};
  r.x = head.right() - r.w;
  r.y = std::round(head.cy() - r.h / 2);
  d.box(r, theme::kInset, theme::kBorder);
  u.tip(u.hit(p.id("key"), r), tr("deck_key_title"));

  Rect line = r.inset(5, 2);
  const Rect lock = line.cutLeft(p.px(22), 3);
  Hit h = u.hit(p.id("keylock"), lock);
  if (p.k.keylock) {
    d.shadow(lock, fade(kShifted, 0.6f), 6, 0, 0, -1);
    d.box(lock, rgb(0x2a220e), fade(rgb(0xffd24a), 0.4f));
  } else if (h.hover) {
    d.box(lock, theme::kPanel3);
  }
  d.icon(lock, 0xE72E, p.px(9), p.k.keylock ? rgb(0xffd24a) : fade(h.hover ? theme::kWhite : theme::kDim, h.hover ? 1 : 0.55f));
  if (h.hover) u.setCursor(Cursor::Hand);
  u.tip(h, tr("keylock_title"));
  if (h.clicked) app.toggleKeylock(p.i);
  d.text(line.cutLeft(p.px(17), 3), "KEY", ui(p.px(8), 700, 0.5f), theme::kFaint, Align::Left, false);

  const ButtonStyle step = bare(ui(p.px(11), 800), theme::kDim);
  if (button(u, p.id("key-up"), line.cutRight(p.px(18), 1), "+", step)) app.setKey(p.i, p.k.keyShift + 1);
  const Rect value = line.cutRight(p.px(22), 1);
  if (button(u, p.id("key-down"), line.cutRight(p.px(18), 4), "−", step)) app.setKey(p.i, p.k.keyShift - 1);
  h = u.hit(p.id("key-value"), value);
  u.tip(h, tr("deck_key_title"));
  if (h.doubleClicked) app.setKey(p.i, 0);
  const int shift = p.k.keyShift;
  d.text(value, (shift > 0 ? "+" : shift < 0 ? "−" : "") + std::to_string(std::abs(shift)), ui(p.px(10.5f), 800), shift ? kShifted : theme::kText,
         Align::Center, false);

  if (!label.empty()) {
    const Rect box = line.cutRight(labelWidth);
    h = u.hit(p.id("key-label"), box);
    const int m = app.mix.master();
    const int far = m < 0 || m == p.i ? -1 : keyDistance(heard.code, app.deck(m).heardKey().code);
    const Color text = m == p.i ? theme::kWhite : far < 0 ? theme::kDim : far <= 1 ? theme::kGreen : theme::kClash;
    d.box(box, h.hover ? theme::kPanel3 : Color{}, far < 0 ? theme::kBorder : fade(text, 0.33f));
    d.text(box, label, font, text, Align::Center, false);
    if (h.hover) u.setCursor(Cursor::Hand);
    keyTip(p, h, heard);
    if (h.clicked) app.keySync(p.i);
  }
  return r.x;
}

// Points to the right (1) or to the left (-1).
void arrow(DrawList& d, const Rect& r, float height, int direction, Color color) {
  const float x = r.cx(), y = r.cy(), w = height * 0.45f * static_cast<float>(direction);
  d.triangle({x - w, y - height / 2}, {x - w, y + height / 2}, {x + w, y}, color);
}

void beatDots(Panel& p, const Rect& r) {
  const double phase = p.k.playing ? om::grid::barPhase(p.k.grid, p.position(), p.app.mix.gridOffset) : kNone;
  const int now = isSet(phase) ? std::min(3, static_cast<int>(phase * 4)) : -1;
  p.u.tip(p.u.hit(p.id("beats"), r), tr("beat_dots_title"));
  float x = r.x;
  for (int b = 0; b < 4; b++) {
    const float size = p.px(b == 0 ? 7.0f : 6.0f);
    const Vec2 c{x + size / 2, r.cy()};
    if (b == now) p.d.shadow({x, r.cy() - size / 2, size, size}, p.color, 6, 0, 0, 0, size / 2);
    p.d.disc(c, size / 2, b == now ? p.color : rgb(0x2b3040));
    if (b != now) p.d.disc(c, size / 2 - 1, rgb(0x232a3a));
    x += size + p.px(3);
  }
}

void header(Panel& p, Rect r) {
  App& app = p.app;
  DrawList& d = p.d;
  const char digit = static_cast<char>('1' + p.i);
  const Rect badge = r.cutLeft(p.px(24), 8).centered(p.px(24), p.px(20));
  d.outline(badge, p.color);
  d.text(badge, {&digit, 1}, display(p.px(13), 700), p.color, Align::Center);

  r.w = keyBox(p, r) - 8 - r.x;
  beatDots(p, r.cutRight(p.px(34), 8));
  if (app.mix.master() == p.i) {
    const Font font = ui(p.px(9), 800, 0.8f);
    const Rect box = r.cutRight(std::ceil(d.width("MASTER", font)) + 12, 8);
    const Rect lit = box.centered(box.w, p.px(16));
    d.box(lit, theme::kMaster);
    d.text(lit, "MASTER", font, theme::kDark, Align::Center, false);
  }

  float uv[4];
  if (p.v.track && app.cover(p.v.track, uv)) {
    const Rect art = r.cutLeft(p.px(18), 7).centered(p.px(18), p.px(18));
    d.image(art, uv);
    d.outline(art, theme::kBorder2);
    p.u.tip(p.u.hit(p.id("cover"), art), tr("deck_cover_title"));
  }
  const std::string name = app.nameOf(p.i);
  const std::string_view title = !p.v.notice.empty() ? std::string_view(p.v.notice) : !name.empty() ? std::string_view(name) : tr("deck_empty");
  const Font font = ui(p.scale > 1 ? 14 : 12.5f, 600);
  d.text(r, title, font, name.empty() && p.v.notice.empty() ? theme::kDim : theme::kText);
  const Hit h = p.u.hit(p.id("title"), r);
  if (d.width(title, font) > r.w) p.u.tip(h, title);
  if (h.rightClicked && p.k.loaded) {
    p.u.menu(p.u.mx, p.u.my, {{std::string(tr("app_unload")), [&app, i = p.i] { app.unload(i); }}, {std::string(tr("app_fix_bpm")), [&app, i = p.i] { app.askBpm(i); }}});
  }
}

// ---- the whole track, and what comes next -------------------------------------------------

void overview(Panel& p, const Rect& frame) {
  App& app = p.app;
  DrawList& d = p.d;
  Deck& k = p.k;
  d.box(frame, theme::kInset, fade(theme::kWhite, 0.043f), 5);
  const Hit h = p.u.hit(p.id("overview"), frame);
  const Rect r = frame.inset(1);
  if (!k.loaded || !(k.duration > 0)) {
    if (app.hand.deck == p.i && app.hand.overview) app.hand.deck = -1;
    return;
  }
  if (h.hover) p.u.setCursor(Cursor::Hand);

  // A press jumps at once, a move then slides the record.
  App::Drag& hand = app.hand;
  const double at = std::clamp((p.u.mx - r.x) / r.w, 0.0f, 1.0f) * k.duration;
  if (h.pressed) {
    hand = {};
    hand.deck = p.i;
    hand.overview = true;
    app.jumpTo(p.i, at);
  }
  if (hand.deck == p.i && hand.overview) {
    if (h.held && h.moved && !hand.moving) {
      hand.moving = true;
      app.scratchStart(p.i);
    }
    if (hand.moving && h.held && h.dx != 0) app.scratchMove(p.i, at);
    if (h.released || !h.held) {
      if (hand.moving) app.scratchEnd(p.i, false);
      hand.deck = -1;
    }
  }

  const double perUnit = k.duration / r.w;
  const auto x = [&](double t) { return r.x + static_cast<float>(std::clamp(t, 0.0, k.duration) / perUnit); };
  const float head = x(p.position());
  d.pushClip(r);
  if (k.wave) d.wave({r, k.wave, 0, perUnit, head, 0.4f, 1, 0.45f, app.palette});
  if (k.looping) d.box({x(k.loopStart), r.y, std::max(2.0f, x(k.loopEnd) - x(k.loopStart)), r.h}, fade(kLoop, 0.35f));
  if (k.pcmReady < 1) d.box({r.x, r.bottom() - 2, r.w * std::max(0.0f, k.pcmReady), 2}, fade(p.color, 0.8f));  // what can already be played
  for (int c = 0; c < kHotCues; c++) {
    const double t = k.hotCues[static_cast<size_t>(c)];
    if (!isSet(t)) continue;
    const char letter = static_cast<char>('A' + c);
    d.box({x(t) - 1, r.y, 2, r.h}, theme::kCue[c % 8]);
    d.box({x(t) + 1, r.y, 7, 8}, theme::kCue[c % 8]);
    d.text({x(t) + 1, r.y, 7, 8}, {&letter, 1}, ui(7, 800), theme::kDark, Align::Center, false);
  }
  d.box({head - 1, r.y, 2, r.h}, theme::kWhite);
  d.popClip();
}

void queueLine(Panel& p, Rect r) {
  App& app = p.app;
  DrawList& d = p.d;
  const std::vector<TrackPtr>& next = p.v.queue;
  d.box(r, theme::kBg2, fade(theme::kWhite, 0.043f));
  p.u.tip(p.u.hit(p.id("queue"), r), tr("queue_drop_title"));
  const DropHit drop = p.u.drop(p.id("queue-drop"), r, kDragTracks);
  if (drop.over) d.box(r, fade(p.color, 0.25f), p.color);

  Rect line = r.inset(7, 0);
  const Font caption = ui(p.px(8), 800, 0.6f);
  const std::string_view name = tr("deck_queue_chip_label");
  d.text(line.cutLeft(std::ceil(d.width(name, caption)), 7), name, caption, theme::kFaint, Align::Left, false);
  if (next.empty()) {
    d.text(line, tr("queue_empty"), ui(p.px(8.5f)), theme::kFaint);
  } else {
    const Rect cross{r.right() - r.h - 1, r.y + 1, r.h, r.h - 2};
    line.w = cross.x - 4 - line.x;
    d.text(line, tr("deck_queue_next_info", {{"count", next.size()}, {"name", next.front()->name}}), ui(p.px(8.5f), 700), p.color);
    Hit h;
    if (button(p.u, p.id("queue-clear"), cross, "✕", bare(ui(p.px(8)), theme::kDim), false, &h)) app.clearQueue(p.i);
    p.u.tip(h, tr("queue_clear_title"));
  }
  if (drop.dropped) {
    if (const auto* const drag = std::any_cast<DragTracks>(&drop.data->value)) {
      for (const TrackPtr& t : drag->tracks) app.enqueue(p.i, t);
    }
  }
}

// ---- pads -------------------------------------------------------------------------------

constexpr const char* kModeNames[kPadModes] = {"JUMP", "LOOP", "CUE", "KEY", "FX", "SMPL"};

void padModes(Panel& p, const Rect& r) {
  ButtonStyle s;
  s.font = ui(p.px(8), 800, 0.6f);
  s.text = rgb(0x8a94ae);
  s.opacity = 0.55f;
  // Two columns when there is no height for one.
  const bool two = r.h < 84;
  const float half = p.scale > 1 ? 18.0f : 15.0f;
  const float step = two ? r.h / 4 : (r.h - half) / 6, w = two ? (r.w - 2) / 2 : r.w;
  for (int m = 0; m < kPadModes; m++) {
    const float line = static_cast<float>(two ? m / 2 : m);
    const float top = std::round(r.y + line * step);
    const Rect b{two && m % 2 ? r.x + w + 2 : r.x, top, w, std::round(r.y + (line + 1) * step) - top - 2};
    const auto mode = static_cast<PadMode>(m);
    const bool on = p.v.padMode == mode;
    ButtonStyle look = s;
    if (on) look.opacity = 1;
    Hit h;
    if (button(p.u, p.id("pad-mode", m), b, kModeNames[m], look, on, &h)) p.app.setPadMode(p.i, mode);
    if (mode == PadMode::Fx) p.u.tip(h, tr("padfx_title"));
    if (mode == PadMode::Sampler) p.u.tip(h, tr("sampler_title"));
  }
  s.font = ui(p.px(8.5f), 800);
  s.opacity = p.v.padMode == PadMode::Jump || p.v.padMode == PadMode::Loop ? 0.9f : 0.4f;
  const float low = two ? std::round(r.y + 3 * step) : r.bottom() - half, cell = std::floor((r.w - 2) / 2);
  Hit h;
  if (button(p.u, p.id("pads-half"), {r.x, low, cell, r.bottom() - low}, "½", s, false, &h)) p.app.scalePads(p.i, 0.5);
  p.u.tip(h, tr("jump_half_title"));
  if (button(p.u, p.id("pads-double"), {r.right() - cell, low, cell, r.bottom() - low}, "×2", s, false, &h)) p.app.scalePads(p.i, 2);
  p.u.tip(h, tr("jump_double_title"));
}

std::string padTip(Panel& p, int j, PadMode mode) {
  const auto n = static_cast<size_t>(j);
  switch (mode) {
    case PadMode::Jump: {
      const double bars = kPadJumps[n] * p.v.padScale;
      return tr("jump_measures_title", {{"n", p.app.padLabel(p.i, j, mode).substr(bars < 0 ? std::string_view("−").size() : 1)},
                                        {"dir", tr(bars < 0 ? "jump_backward" : "jump_forward")}});
    }
    case PadMode::Loop:
      if (j < 5) return std::string(tr(j == 0 ? "loop_set_in_title" : j == 1 ? "loop_set_out_title" : "loop_exit_title"));
      return tr("loop_resize_title", {{"label", p.app.padLabel(p.i, j, mode)}});
    case PadMode::Cue: return std::string(tr("hotcue_pad_title"));
    case PadMode::Key: {
      const int code = heardKey(p.k.loaded ? p.k.musicKey : kNoKey, kPadKeys[n], p.k.keylock, p.k.tempo).code, m = p.app.mix.master();
      const char* const sign = kPadKeys[n] < 0 ? "−" : "+";
      if (code == kNoKey) return tr("key_semitones_title", {{"sign", sign}, {"n", std::abs(kPadKeys[n])}});
      const int lead = m >= 0 && m != p.i ? p.app.deck(m).heardKey().code : kNoKey;
      return tr("key_pad_result_title", {{"sign", std::string(sign) + std::to_string(std::abs(kPadKeys[n]))},
                                         {"name", std::string(keyName(code))},
                                         {"lab", std::string(camelotLabel(code))},
                                         {"master", lead == kNoKey ? std::string() : tr("key_pad_master_suffix", {{"key", std::string(camelotLabel(lead))}})}});
    }
    case PadMode::Fx: return tr("padfx_hold_title", {{"label", kPadFx[n].label}});
    case PadMode::Sampler: break;
  }
  const Sample& s = p.app.samples[n];
  if (s.state == Sample::Empty) return std::string(tr("sampler_pad_empty_title"));
  return tr(s.state == Sample::Missing ? "sampler_pad_missing_title" : "sampler_pad_filled_title", {{"name", s.name}, {"path", s.path}});
}

// The value of the pad is the one in use.
bool padOn(const Panel& p, int j, PadMode mode) {
  const auto n = static_cast<size_t>(j);
  switch (mode) {
    case PadMode::Loop:
      if (j == 0) return isSet(p.k.loopIn) && !p.k.looping;
      return j >= 5 && p.k.looping && std::fabs(p.k.loopBeats - kPadLoops[n] * p.v.padScale) < 1e-6;
    case PadMode::Key: return p.k.loaded && p.k.keyShift == kPadKeys[n];
    case PadMode::Fx: return p.v.fxHeld == j;
    default: return false;
  }
}

// The cue of this pad is set, or what it does is on.
bool padUsed(const Panel& p, int j, PadMode mode) {
  return mode == PadMode::Cue ? isSet(p.k.hotCues[static_cast<size_t>(j)]) : padOn(p, j, mode);
}

// Who set the cue or holds the loop of this pad, one bit per player.
unsigned padPlayers(const Panel& p, int j, PadMode mode) {
  if (mode == PadMode::Cue) return isSet(p.k.hotCues[static_cast<size_t>(j)]) ? p.v.cuePlayers[static_cast<size_t>(j)] : 0u;
  return mode == PadMode::Loop && j >= 5 && p.v.loopPlayer >= 0 && padOn(p, j, mode) ? 1u << p.v.loopPlayer : 0u;
}

// Several players on this deck: each has their part of the pad, lit by what they did themselves.
// In the same mode they share the label (`mode` is null when the modes differ).
void sharedPad(Panel& p, int j, const Rect& r, const PadMode* mode) {
  DrawList& d = p.d;
  d.box(r, rgb(0x14161b), rgb(0x23262d));
  const Rect in = r.inset(1, 1);
  for (int i = 0; i < p.handCount; i++) {
    const Hand& hand = p.hands[static_cast<size_t>(i)];
    const Color color = theme::kPlayer[hand.player];
    Rect part = padPart(in, i, p.handCount);
    if (!mode && i) part.y += 1, part.h -= 1;
    const unsigned players = padPlayers(p, j, hand.mode);
    const bool lit = (players >> hand.player & 1) != 0;
    if (lit) d.shadow(part, color, 9);
    d.box(part, lit ? color : fade(color, mode ? 0.32f : 0.22f));
    d.box({part.x, part.y, 3, part.h}, color);
    if (mode) continue;
    if (!players && padUsed(p, j, hand.mode)) d.outline(part, rgb(0x8a94ae));  // from the mouse or an earlier session
    std::string label = p.app.padLabel(p.i, j, hand.mode);
    if (hand.mode == PadMode::Key) label += "♪";
    d.text({part.x + 4, part.y, part.w - 5, part.h}, label, ui(9, 900), lit ? theme::kDark : color, Align::Center);
  }
  if (mode && !padPlayers(p, j, *mode) && padUsed(p, j, *mode)) d.outline(r, rgb(0x8a94ae));
}

void pad(Panel& p, int j, const Rect& r) {
  DrawList& d = p.d;
  const auto n = static_cast<size_t>(j);
  if (p.app.controllers) p.app.controllers->reach.pads[static_cast<size_t>(p.i)][n] = r;
  // On the press, not on the click: it is played like an instrument.
  const PadMode own = p.v.padMode;
  const Hit h = p.u.hit(p.id("pad", j), r);
  if (h.pressed) p.app.padPress(p.i, j, own);
  if (h.released) p.app.padRelease(p.i, j, p.v.fxHeld == j ? PadMode::Fx : own);
  if (h.rightClicked) p.app.padClear(p.i, j, own);
  if (h.hover) {
    p.u.setCursor(Cursor::Hand);
    std::string tip;
    for (int i = 0; i < p.handCount; i++) {
      const Hand& hand = p.hands[static_cast<size_t>(i)];
      tip += (tip.empty() ? "" : " · ") + tr("gp_pad_player_mode_title", {{"n", hand.player + 1}, {"mode", kModeNames[static_cast<size_t>(hand.mode)]}});
    }
    p.u.tip(h, tip.empty() ? padTip(p, j, own) : tip);
  }

  // The pads show what the gamepads of this deck will do; without any, the mode of the deck.
  const PadMode mode = p.handCount ? p.hands[0].mode : own;
  const bool split = std::any_of(p.hands.begin(), p.hands.begin() + p.handCount, [&](const Hand& x) { return x.mode != mode; });
  const auto pressed = [&]() -> float {
    const double left = p.v.padUntil[n] - p.app.now();
    return left > 0 ? static_cast<float>(left / 0.35) : 0;
  };
  if (split) {
    sharedPad(p, j, r, nullptr);
    if (const float light = pressed(); light > 0) d.box(r, fade(p.v.padColor[n], light * 0.7f));
    return;
  }

  const bool cue = mode == PadMode::Cue && isSet(p.k.hotCues[n]), on = padOn(p, j, mode);
  const Sample::State sample = p.app.samples[n].state;
  const bool quiet = mode == PadMode::Sampler && sample != Sample::Ready;
  const unsigned players = padPlayers(p, j, mode);
  const bool several = p.handCount > 1;
  Color text = several ? theme::kWhite : on || players ? theme::kDark : cue ? theme::kText : quiet ? theme::kFaint : rgb(0xaeb6c2);
  if (several) {
    sharedPad(p, j, r, &mode);
  } else if (on || players) {
    const Color color = players ? theme::kPlayer[std::countr_zero(players)] : theme::kDeck[2];
    d.shadow(r, fade(color, 0.7f), 9);
    playersBox(d, r, players, color);
  } else {
    d.box(r, rgb(cue ? 0x1c212c : 0x14161b), rgb(cue ? 0x8a94ae : h.hover ? 0x363c47 : 0x23262d));
    if (p.handCount && !cue) d.box(r, fade(theme::kPlayer[p.hands[0].player], 0.27f), theme::kPlayer[p.hands[0].player]);
    if (cue) d.box({r.x, r.y, r.w, 3}, theme::kCue[j % 8]);  // the colour of its flag on the waveforms
  }
  if (const float light = pressed(); light > 0) {
    d.shadow(r, fade(p.v.padColor[n], light), 12);
    d.box(r, fade(p.v.padColor[n], light));
    text = mix(text, theme::kDark, light);
  }

  const std::string label = p.app.padLabel(p.i, j, mode);
  const auto write = [&](const Rect& at, std::string_view s, const Font& font, Color c, bool ellipsis) {
    if (several) {  // across two parts: over their frames, with a dark edge
      d.setLayer(kLayerOver);
      for (const Vec2 by : {Vec2{-1, 0}, Vec2{1, 0}, Vec2{0, -1}, Vec2{0, 1}}) d.text(at.moved(by.x, by.y), s, font, fade(theme::kDark, 0.8f), Align::Center, ellipsis);
    }
    d.text(at, s, font, c, Align::Center, ellipsis);
    d.setLayer(kLayerMain);
  };
  const Rect in = r.inset(3, 4);
  if (mode == PadMode::Fx || mode == PadMode::Sampler) {
    const Font font = ui(p.scale > 1 ? 9.5f : 7.5f, 800);
    const std::vector<std::string> lines = wrapText(d, (sample == Sample::Missing && mode == PadMode::Sampler ? "⚠ " : "") + label, font, in.w);
    const float height = font.size * 1.3f;
    const size_t count = std::min(lines.size(), std::max<size_t>(1, static_cast<size_t>(in.h / height)));
    float y = r.cy() - height * static_cast<float>(count) / 2;
    for (size_t l = 0; l < count; l++, y += height) write({in.x, y, in.w, height}, lines[l], font, text, true);
    return;
  }
  const Font font = ui(p.scale > 1 ? 13 : 9.5f, 800);
  const int code = mode == PadMode::Key && p.k.loaded ? heardKey(p.k.musicKey, kPadKeys[n], p.k.keylock, p.k.tempo).code : kNoKey;
  if (code == kNoKey) {
    write(r, label, font, text, false);
    return;
  }
  const float line = font.size * 1.35f;
  write({r.x, r.cy() - line, r.w, line}, label, font, text, false);
  write({r.x, r.cy(), r.w, line}, camelotLabel(code), display(p.px(8.5f), 600), fade(text, 0.75f), false);
  const int m = p.app.mix.master();
  const int far = m < 0 || m == p.i ? -1 : keyDistance(code, p.app.deck(m).heardKey().code);
  if (far >= 0 && far <= 1) d.box({r.x + 1, r.bottom() - 4, r.w - 2, 3}, theme::kGreen);
}

void padRow(Panel& p, const Rect& r) {
  if (p.app.controllers) {
    for (const GamepadPlayer& g : p.app.controllers->gamepads().players()) {
      if (GamepadDeck::padDeck(g, p.app.deckCount) == p.i) p.hands[static_cast<size_t>(p.handCount++)] = {g.index % 4, GamepadDeck::padMode(g.mode)};
    }
  }
  const float step = (r.w + 3) / kPads;
  for (int j = 0; j < kPads; j++) {
    const float left = std::round(r.x + step * static_cast<float>(j)), right = std::round(r.x + step * static_cast<float>(j + 1)) - 3;
    pad(p, j, {left, r.y, right - left - (j == 4 ? 4 : 0), r.h});  // two hands: five and five
  }
}

// ---- record and stems -----------------------------------------------------------------------

void wheel(Panel& p, const Rect& r) {
  App& app = p.app;
  DrawList& d = p.d;
  const Vec2 c{r.cx(), r.cy()};
  const float s = r.w / 100;
  const bool moving = p.k.playing || p.k.scrubbing || p.k.spinning;
  d.ring(c, 46 * s, 3 * s, fade(theme::kAccent, moving ? 0.95f : 0.3f));
  d.disc(c, 42 * s, theme::kDeckBg);
  for (const float radius : {30.0f, 35.0f, 40.0f}) d.ring(c, radius * s, 1, fade(theme::kWhite, 0.05f));
  const double angle = p.k.loaded ? p.position() * 3.49 : 0;
  const auto ax = static_cast<float>(std::cos(angle)), ay = static_cast<float>(std::sin(angle));
  d.line({c.x + ax * 29 * s, c.y + ay * 29 * s}, {c.x + ax * 41 * s, c.y + ay * 41 * s}, moving ? theme::kAccent : rgb(0x3a4258), 3 * s);
  d.disc(c, 30 * s, rgba(0x06080b, 0.95f));
  d.ring(c, 30 * s, 1, fade(theme::kWhite, 0.08f));

  const double bpm = app.heardBpm(p.i), percent = (app.cleanTempo(p.i) - 1) * 100;
  const auto line = [&](float y, std::string_view text, float size, Color color) {
    d.text({c.x - 34 * s, c.y + (y - size * 0.7f) * s, 68 * s, size * 1.4f * s}, text, mono(size * s, 800), color, Align::Center, false);
  };
  line(-8, bpm > 0 ? fixed(bpm, 2) : "--.--", 17, bpm > 0 ? rgb(0xeef2f8) : rgb(0x39414f));
  line(8, (percent >= 0.05 ? "+" : "") + fixed(percent, 1) + "%", 13, std::fabs(percent) < 0.05 ? theme::kDeck[2] : rgb(0xffb054));
  const bool wide = p.v.tempoRange >= kTempoRanges[2];
  line(21, wide ? "WIDE" : "±" + fixed(p.v.tempoRange * 100, 0) + "%", 10, wide ? rgb(0xff7a59) : rgb(0x8b94a8));

  const Hit h = p.u.hit(p.id("wheel"), r);
  if (h.hover) p.u.setCursor(Cursor::Hand);
  p.u.tip(h, tr("deck_wheel_title"));
  const bool range = p.u.my > r.y + r.h * 0.62f;
  if (h.clicked && range) app.cycleTempoRange(p.i);
  if (h.doubleClicked && !range) app.askBpm(p.i);
}

void stems(Panel& p, const Rect& r) {
  static const char* const kNames[3] = {"VOX", "DRM", "INST"};
  static const char* const kTips[3] = {"stem_vocals_title", "stem_drums_title", "stem_inst_title"};
  const float title = r.h < 74 ? 0 : p.px(14), gap = 2, height = std::min(p.px(20), std::floor((r.h - title - 2 * gap) / 3));
  float y = std::round(r.cy() - (title + 3 * height + 2 * gap) / 2);
  if (title > 0) p.d.text({r.x - 3, y, r.w + 6, title - 3}, "STEMS", ui(p.px(8), 800, 1), theme::kStems, Align::Center, false);
  y += title;
  const bool ready = p.k.loaded && p.k.stemsReady;
  for (int g = 0; g < 3; g++, y += height + gap) {
    ButtonStyle s;
    s.font = ui(p.px(9), 800, 0.5f);
    s.top = rgb(0x1d222e);
    s.bottom = rgb(0x171b25);
    s.text = ready ? theme::kStems : theme::kDim;
    if (ready) s.border = fade(theme::kStems, 0.4f);
    else s.opacity = 0.55f;
    if (p.v.stemsLoading) s.opacity = static_cast<float>(0.7 + 0.3 * std::cos(p.app.now() * 6.2832));
    Hit h;
    if (button(p.u, p.id("stem", g), {r.x, y, r.w, height}, kNames[g], s, ready && p.k.stemsOn && p.app.stemAudible(p.i, g), &h)) p.app.stemPress(p.i, g);
    p.u.tip(h, tr(kTips[g]));
  }
}

// ---- transport ------------------------------------------------------------------------------

void tempoSlider(Panel& p, const Rect& r) {
  App& app = p.app;
  Ui& u = p.u;
  DrawList& d = p.d;
  const double range = p.v.tempoRange;
  const float half = (r.w - 10) / 2;
  const Hit h = u.hit(p.id("tempo"), r);
  if (h.hover || h.held) u.setCursor(Cursor::Hand);
  u.tip(h, tr("tempo_gauge_title"));
  // From where it is: the press alone changes nothing.
  if (h.pressed) u.grab = (app.cleanTempo(p.i) - 1) * 100;
  if (h.held && h.dx != 0) {
    u.grab = std::clamp(u.grab + h.dx / half * range * 100 * (u.shift ? 0.1 : 1), -range * 100, range * 100);
    const double percent = std::fabs(u.grab) < range * 1.6 ? 0 : std::round(u.grab * 100) / 100;
    app.setTempo(p.i, 1 + percent / 100);
  }
  if (h.doubleClicked) {
    app.setTempo(p.i, 1);
    u.grab = 0;
  }

  d.box({r.x, std::round(r.cy()) - 2, r.w, 4}, mix(rgb(0x14181f), p.color, 0.4f), rgb(0x14181f), Color{}, 0, 2, true);
  d.box({std::round(r.cx()) - 1, r.y - 2, 2, r.h + 4}, fade(theme::kWhite, 0.55f));
  // Where the slider would be at the tempo of the others.
  const double own = p.k.bpm();
  for (int o = 0; o < app.deckCount && own > 0; o++) {
    const Deck& other = app.deck(o);
    if (o == p.i || !other.loaded || !(other.bpm() > 0)) continue;
    const double at = (other.bpm() * app.cleanTempo(o) / own - 1) / range;
    if (std::fabs(at) > 1) continue;
    d.box({std::round(r.cx() + static_cast<float>(at) * half) - 1.5f, r.y - 3, 3, r.h + 6}, theme::kDeck[o]);
  }
  const float x = r.cx() + static_cast<float>(std::clamp((app.cleanTempo(p.i) - 1) / range, -1.0, 1.0)) * half;
  const Rect thumb{x - 5, r.cy() - 8, 10, 16};
  d.shadow(thumb, fade(theme::kBg, 0.6f), 3, 0, 1, 0, 2);
  d.box(thumb, rgb(0xe7ebf3), rgb(0xb9c2d4), Color{}, 0, 2);
}

// − and +: a tenth of a BPM, then faster while it is held.
void tempoStep(Panel& p, const Rect& r, int direction, float size) {
  App& app = p.app;
  const Id id = p.id("tempo-step", direction);
  ButtonStyle s;
  s.font = ui(size, 800);
  s.text = rgb(0xc9d1de);
  s.hoverText = theme::kWhite;
  s.hoverBorder = p.color;
  if (p.u.active(id)) {
    s.top = s.bottom = s.hoverTop = s.hoverBottom = s.pressed = p.color;
    s.text = s.hoverText = theme::kDark;
  }
  Hit h;
  const int steps = repeatButton(p.u, app.repeat, id, r, direction > 0 ? "+" : "−", s, 0.38, 0.075, &h);
  if (steps > 0) app.nudgeBpm(p.i, direction * steps * (p.u.shift ? 1 : app.repeat.count > 20 ? 0.5 : 0.1));
  p.u.tip(h, tr(direction > 0 ? "tempo_up_title" : "tempo_dn_title"));
}

// The grid by hand, a few milliseconds at a time; with Shift, its BPM.
void gridStep(Panel& p, const Rect& r, int direction, const ButtonStyle& s) {
  App& app = p.app;
  const Id id = p.id("grid-step", direction);
  const bool first = app.repeat.id != id;
  Hit h;
  const int steps = repeatButton(p.u, app.repeat, id, r, "", s, 0.3, p.u.shift ? 0.06 : 0.04, &h);
  arrow(p.d, r, s.font.size * 0.8f, direction, s.text);
  p.u.tip(h, tr(direction > 0 ? "grid_right_shift_title" : "grid_left_shift_title"));
  if (steps > 0) {
    if (p.u.shift) app.gridTune(p.i, p.k.grid.bpm + direction * (first ? 0.01 : 0.005 * steps));
    else app.gridShift(p.i, direction * (first ? 0.003 : 0.002 * steps));
  }
  if (!first && app.repeat.id != id) app.gridSaved(p.i);
}

void transport(Panel& p, Rect r) {
  App& app = p.app;
  Ui& u = p.u;
  const int i = p.i;
  constexpr float kGap = 5, kFixed = 514, kTime = 78;  // the widths of a deck 688 wide
  const float k = std::clamp((r.w - 12 * kGap) / (kFixed + kTime), 0.5f, 1.4f);
  const float grow = std::min(k, p.scale > 1 ? 1.25f : 1.0f);  // a wide deck has larger buttons, then a longer slider
  const float size = k < 0.75f ? 9 : k < 0.9f ? 10.5f : p.scale > 1 ? 14 : 12;
  ButtonStyle s;
  s.font = ui(size, 700);
  const auto cell = [&](float w) { return r.cutLeft(std::floor(w * grow), kGap); };
  Hit h;

  ButtonStyle press = s;  // these act when the finger goes down
  press.onPress = true;
  ButtonStyle cue = press;
  cue.on = theme::kMaster;
  cue.onText = theme::kDark;
  button(u, p.id("cue"), cell(52), "CUE", cue, p.v.cueHeld, &h);
  if (h.pressed) app.cueDown(i);
  if (h.released) app.cueUp(i);

  const Rect play = cell(52);
  if (button(u, p.id("play"), play, "", press, p.k.playing, &h)) app.play(i);
  if (p.k.playing) {
    const Rect bars = play.centered(size * 0.8f, size * 0.9f);
    p.d.box({bars.x, bars.y, size * 0.27f, bars.h}, theme::kWhite);
    p.d.box({bars.right() - size * 0.27f, bars.y, size * 0.27f, bars.h}, theme::kWhite);
  } else {
    arrow(p.d, play, size * 0.9f, 1, s.text);
  }

  if (button(u, p.id("sync"), cell(52), "SYNC", press, p.k.synced, &h)) app.sync(i);
  ButtonStyle small = press;
  small.font = ui(std::min(size, grow < 0.9f ? 8.5f : 12.0f), 700);
  if (button(u, p.id("master"), cell(52), "MASTER", small, app.mix.masterIdx == i, &h)) app.toggleMaster(i);
  u.tip(h, tr("deck_master_title"));

  ButtonStyle grid = press;
  grid.on = rgb(0xff5a5a);
  grid.onText = theme::kDark;
  const Id gridId = p.id("grid");
  if (button(u, gridId, cell(44), "GRID", grid, u.active(gridId), &h)) app.gridHere(i);
  u.tip(h, tr("grid_recal_title"));
  ButtonStyle fine = s;
  fine.text = fine.hoverText = kGrid;
  fine.font = ui(size - 3, 700);
  gridStep(p, cell(24), -1, fine);
  gridStep(p, cell(24), 1, fine);
  fine.font = ui(size - 2, 700);
  if (button(u, p.id("grid-half"), cell(26), "÷2", fine, false, &h)) app.gridScale(i, 0.5);
  u.tip(h, tr("grid_half_title"));
  if (button(u, p.id("grid-double"), cell(26), "×2", fine, false, &h)) app.gridScale(i, 2);
  u.tip(h, tr("grid_double_title"));

  // From the right: + slider −, and the time in what is left.
  const float step = std::floor(22 * grow);
  tempoStep(p, r.cutRight(step, kGap).centered(step, step), 1, size + 2);
  const float slider = std::clamp(118 * k + (r.w - (kTime + 118 + 2 * kGap) * k - step) * 0.4f, 50.0f, 260.0f);
  const Rect track = r.cutRight(std::floor(slider), kGap);
  tempoStep(p, r.cutRight(step, kGap).centered(step, step), -1, size + 2);
  tempoSlider(p, track.centered(track.w, 16));

  const double t = p.k.loaded ? p.position() : 0;
  p.d.text(r, clockText(t) + " · −" + clockText(std::max(0.0, p.k.loaded ? p.k.duration - t : 0)), display(p.scale > 1 ? std::max(size, 14.0f) : size, 600),
           theme::kDim, Align::Center, false);
}

// A refused track: the deck shakes its head.
float shake(double left) {
  static const float kPlaces[6] = {0, -6, 5, -4, 3, 0};
  const double at = std::clamp(1 - left / 0.5, 0.0, 0.9999) * 5;
  const auto k = static_cast<size_t>(at);
  return kPlaces[k] + (kPlaces[k + 1] - kPlaces[k]) * static_cast<float>(at - static_cast<double>(k));
}

}  // namespace

void deckPanel(App& app, int i, Rect r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  const bool two = app.deckCount == 2;
  Panel p{app, u, d, app.deck(i), app.at(i), i, theme::kDeck[i], two ? 1.2f : 1.0f};
  const double refused = p.v.shakeUntil - app.now();
  if (refused > 0) r.x += shake(refused);
  const DropHit drop = u.drop(p.id("deck-drop"), r, kDragTracks | kDragUrl);
  if (refused > 0) d.shadow(r, fade(theme::kDanger, 0.6f), 14);
  d.box(r, theme::kDeckBg, refused > 0 ? theme::kDanger : app.active == i ? theme::kAccent : theme::kDeckBorder);

  Rect in = r.inset(9, 7);
  const float gap = two ? 6.0f : 4.0f;
  header(p, in.cutTop(two ? 28.0f : 24.0f, gap));
  const Rect low = in.cutBottom(two ? std::min(42.0f, in.h * 0.2f) : 32, gap);
  overview(p, in.cutTop(two ? std::floor(std::clamp(in.h * 0.32f, 24.0f, 130.0f)) : 20, gap));
  queueLine(p, in.cutTop(two ? 18.0f : 15.0f, gap));

  // Modes, pads, record, stems.
  const float side = p.px(37), dish = std::floor(std::min({in.h - (in.h > 90 ? 12 : 0), two ? 150.0f : 86.0f, in.w * 0.24f}));
  Rect zone = in;
  const Rect names = zone.cutLeft(in.h < 84 ? 80 : p.px(40), 5);
  const Rect sound = zone.cutRight(side);
  const Rect record = zone.cutRight(dish + 10);
  padModes(p, names);
  stems(p, sound);
  wheel(p, record.centered(dish, dish));
  padRow(p, zone);
  transport(p, low);

  if (p.v.fxHeld >= 0) {
    const std::string_view name = kPadFx[static_cast<size_t>(p.v.fxHeld)].label;
    const Font font = ui(11, 800, 1);
    const float w = std::ceil(d.width(name, font)) + 20;
    const Rect chip{r.right() - 10 - w, r.y + 6, w, 22};
    d.box(chip, theme::kAccent);
    d.text(chip, name, font, rgb(0x04070d), Align::Center, false);
  }
  if (drop.over) d.box(r, fade(p.color, 0.10f), p.color);
  app.pressedIn(i, r);
  if (drop.dropped) app.drop(i, *drop.data);
}

}  // namespace omapp
