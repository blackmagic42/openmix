// The mixer between the decks: master, one strip per deck, crossfader, and the
// rack of the four effects and of the master's.
#include <algorithm>
#include <cmath>
#include <string>

#include "control/controllers.h"
#include "plugins/plugins.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr Color kFaintText = rgb(0x5a6272), kCaption = theme::kFaint;
constexpr Color kCell = rgb(0x101216), kCellLine = rgb(0x23262d);

// In the order of om::FxType and om::ColorType.
constexpr const char* kFxShort[om::kNumFxTypes] = {"DLY",  "ECHO", "SPIR", "MTDL", "ECH↑", "ECH↓", "LCUT", "PONG", "REV",
                                                   "FLNG", "PHSR", "PAN",  "TRNS", "FILT", "ROLL", "RBOT", "HLX",  "CRSH"};
const std::vector<std::string>& colorNames() {
  static const std::vector<std::string> kNames = {"Filter", "Dub Echo", "HPF Echo", "LPF Echo", "BPF Echo", "Crush Echo", "Space", "Noise", "Crush"};
  return kNames;
}
const std::vector<std::string>& fxNames() {
  static const std::vector<std::string> kNames = [] {
    std::vector<std::string> names;
    for (int t = 0; t < om::kNumFxTypes; t++) names.emplace_back(om::fxTypeName(static_cast<om::FxType>(t)));
    return names;
  }();
  return kNames;
}

void caption(DrawList& d, float cx, float y, std::string_view text) {
  d.text({cx - 40, y, 80, 10}, text, ui(7, 700, 0.6f), kCaption, Align::Center, false);
}

void tipOver(Ui& u, std::string_view name, int n, const Rect& r, std::string_view text) {
  u.tip(u.hit(makeId(name, n), r), text);
}

void vstButton(App& app, int n, const Rect& r, std::string_view text) {
  const int slot = n == 0 ? kMasterSlot : n - 1;  // master, then decks 1 to 4
  Plugins::Button state = app.plugins->button(slot);
  if (state.label.empty()) state.label = "VST3";
  if (state.loading) state.label += "…";
  const std::string tip = state.tip.empty() ? std::string(text) : state.tip;

  ButtonStyle s;
  s.font = ui(9, 800, 0.5f);
  s.opacity = state.bypassed ? 0.8f : 0.55f;
  if (state.bypassed) {
    s.top = s.bottom = rgb(0x33291b);
    s.border = rgb(0xb7832f);
    s.text = rgb(0xf2c46d);
  }
  Hit h;
  const bool clicked = button(app.ui, makeId("vst", n), r, state.label, s, state.on, &h);
  if (state.late) app.ui.d.disc({r.right() - 5, r.y + 5}, 2.5f, rgb(0xf0ad3d));
  if (clicked || h.rightClicked) app.plugins->menu(slot, r.x, r.bottom());
  app.ui.tip(h, tip);
}

// ---- master ---------------------------------------------------------------------------------

void colorRow(App& app, const Rect& r) {
  Ui& u = app.ui;
  Mix& m = app.mix;
  if (app.controllers) app.controllers->reach.color = r;
  u.d.text({r.x + 4, r.y, 46, r.h}, "COLOR", ui(9.5f, 800, 1.2f), kCaption, Align::Left, false);
  const Rect list{r.x + 50, r.y, 82, r.h};
  SelectStyle s;
  s.font = ui(11);
  select(u, makeId("color"), list, colorNames(), static_cast<int>(m.colorType), [&m](int i) { m.setColorType(static_cast<om::ColorType>(i)); }, s);
  tipOver(u, "color", 0, list, tr("color_fx_title"));
  ButtonStyle on;
  on.font = ui(10, 800);
  Hit h;
  if (button(u, makeId("color-on"), {r.x + 140, r.y, 38, r.h}, m.colorOn ? "ON" : "OFF", on, m.colorOn, &h)) m.setColorOn(!m.colorOn);
  u.tip(h, tr("color_toggle_title"));
}

void masterRow(App& app, const Rect& r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  Mix& m = app.mix;
  d.box({r.x, r.bottom() - 1, r.w, 1}, theme::kHairline);
  d.text({r.x + 4, r.y, 56, r.h}, "MASTER", ui(9, 800, 1.2f), theme::kDim, Align::Left, false);

  KnobStyle s;
  s.size = 26;
  const Rect filter{r.x + 56.8f, r.y + 2, 26, 26}, level{r.x + 90.8f, r.y + 2, 26, 26};
  double v = m.masterFilter;
  if (knob(u, makeId("master-filter"), filter, v, s)) m.setMasterFilter(v);
  tipOver(u, "master-filter-name", 0, {filter.x - 3, r.y + 29, 32, 12}, tr("filter_master_title"));
  caption(d, filter.cx(), r.y + 30, "FILTER");
  v = m.masterVolume * 2 - 1;
  s.reset = 0.8;
  if (knob(u, makeId("master-volume"), level, v, s)) m.setMasterVolume((v + 1) / 2);
  tipOver(u, "master-volume-name", 0, {level.x - 3, r.y + 29, 32, 12}, tr("volume_master_title"));
  caption(d, level.cx(), r.y + 30, "VOL");
  vstButton(app, 0, {r.x + 125, r.y + 11, 46, 20}, tr("vst_master_btn_title"));

  ButtonStyle step;
  step.font = ui(12, 900);
  step.hoverBorder = step.hoverText = theme::kAccent;
  const Rect less{r.x + 183, r.y + 12, 18, 18}, bpm{less.right() + 1, r.y + 12, 42, 18}, more{bpm.right() + 1, r.y + 12, 18, 18};
  int moves = -repeatButton(u, app.repeat, makeId("master-slower"), less, "−", step);
  moves += repeatButton(u, app.repeat, makeId("master-faster"), more, "+", step);
  if (moves != 0) app.nudgeMasterBpm(moves);
  const double heard = app.masterBpm();
  d.text(bpm, heard > 0 ? fixed(heard, 1) : "–", display(12, 700), theme::kAccent, Align::Center, false);
  tipOver(u, "master-bpm", 0, bpm, tr("master_bpm_title"));
  const Rect meter{r.x + 270, r.y + 16, 30, 9};
  tipOver(u, "master-meter", 0, meter, tr("master_meter_level_title"));
  meterHorizontal(u, meter, app.masterMeter);
}

// ---- strips ---------------------------------------------------------------------------------

struct Heights {  // of the parts of a strip
  float knob, fader, plugins;
  bool names;
};
Heights heightsOf(float h) {
  constexpr float kTop = 39;
  if (h >= 300) return {36, h - kTop - 5 * 36 - 34, 20, true};
  if (h >= 266) return {36, h - kTop - 5 * 36 - 6, 0, true};
  return {std::clamp(std::floor((h - kTop - 46) / 5), 23.0f, 30.0f), std::max(40.0f, h - kTop - 5 * std::clamp(std::floor((h - kTop - 46) / 5), 23.0f, 30.0f) - 6), 0, false};
}

void strip(App& app, int i, const Rect& r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  Deck& k = app.deck(i);
  const Color color = theme::kDeck[i];
  const float cx = std::round(r.cx());
  if (app.active == i) {
    d.box(r, fade(theme::kWhite, 0.015f));
    d.box({r.x, r.y, r.w, 2}, color);
  }

  // The whole strip shows who took it, one band per player.
  std::string players;
  int owners = 0;
  for (int p = 0; p < om::kNumFxUnits; p++) owners += app.selected(i, p) ? 1 : 0;
  if (const Color first = app.selectColor(i); first.visible()) {
    const Rect in = r.inset(1, 1);
    d.shadow(in, fade(first, 0.55f), 12);
    d.box(in, theme::kPanel);
    if (!owners) d.box(in, fade(first, 0.14f));
    float y = in.y;
    for (int p = 0; p < om::kNumFxUnits; p++) {
      if (!app.selected(i, p)) continue;
      const float h = in.h / static_cast<float>(owners);
      d.box({in.x, y, in.w, h}, fade(theme::kPlayer[p], owners > 1 ? 0.16f : 0.14f));
      y += h;
      players += (players.empty() ? "" : "+") + std::to_string(p + 1);
    }
    d.outline(in, first, 1.5f);
  }

  const char digit = static_cast<char>('1' + i);
  d.text({cx - 21, r.y + 2, 20, 14}, {&digit, 1}, display(11, 700, 0.5f), app.active == i ? color : rgb(0x8a94ae), Align::Center, false);
  const Rect phones{cx + 1, r.y + 2, 20, 14};
  Hit h = u.hit(makeId("pfl", i), phones);
  if (k.pfl) d.box(phones, theme::kAccent);
  d.icon(phones, 0xE7F6, 10, k.pfl || h.hover ? theme::kWhite : theme::kFaint);
  if (h.hover) u.setCursor(Cursor::Hand);
  u.tip(h, tr("app_pfl"));
  if (h.clicked) k.setPfl(!k.pfl);

  ButtonStyle sel;
  sel.font = ui(8, 900, 1);
  sel.text = rgb(0x8a94ae);
  sel.on = app.selectColor(i);
  sel.onText = theme::kDark;
  const bool on = sel.on.visible();
  const std::string name = players.empty() ? "SEL" : tr("gp_sel_btn_players", {{"players", players}});
  if (!players.empty()) sel.font = ui(8, 900);
  const float selWidth = std::clamp(std::ceil(d.width(name, sel.font)) + 8, 42.0f, r.w - 6);
  const Rect selBox{std::round(cx - selWidth / 2), r.y + 18, selWidth, 17};
  if (on) d.shadow(selBox, fade(sel.on, 0.6f), 8);
  if (app.controllers) app.controllers->reach.select[static_cast<size_t>(i)] = selBox;
  if (button(u, makeId("sel", i), selBox, name, sel, on, &h)) app.selectDeck(i);
  u.tip(h, tr("select_track_title"));

  const Heights z = heightsOf(r.h);
  static const char* const kNames[5] = {"TRIM", "HI", "MID", "LOW", "FILTER"};
  const double values[5] = {k.trim, k.eqHigh, k.eqMid, k.eqLow, k.color};
  const float wide = cx - 5.5f, top = r.y + 39;
  for (int n = 0; n < 5; n++) {
    double v = values[n];
    const float y = top + z.knob * static_cast<float>(n);
    const Rect box{wide - 13, y - 1, 26, 24};
    if (app.controllers) app.controllers->reach.knobs[static_cast<size_t>(i)][static_cast<size_t>(n)] = box;
    if (knob(u, makeId("strip", i, n), box, v)) {
      if (n == 0) k.setTrim(v);
      else if (n == 4) k.setColor(v);
      else k.setEq(n == 1 ? om::EqBand::High : n == 2 ? om::EqBand::Mid : om::EqBand::Low, v);
    }
    if (z.names) caption(d, wide, y + 23, kNames[n]);
  }
  meterVertical(u, {cx + 12, top + 3, 5, 5 * z.knob - 9}, app.at(i).meter);

  double volume = k.volume;
  if (channelFader(u, makeId("fader", i), {cx - 15, top + 5 * z.knob + 4, 30, z.fader}, volume, color)) app.setVolume(i, volume);
  if (z.plugins > 0) vstButton(app, i + 1, {cx - 25, r.bottom() - z.plugins, 50, z.plugins}, tr("vst_btn_title"));
  app.pressedIn(i, r);
}

void crossfader(App& app, const Rect& r) {
  Ui& u = app.ui;
  const Font font = display(11, 700);
  u.d.text({r.x, r.y, 14, r.h}, "A", font, theme::kDim, Align::Center, false);
  u.d.text({r.right() - 14, r.y, 14, r.h}, "B", font, theme::kDim, Align::Center, false);
  double x = app.mix.crossfader;
  if (crossFader(u, makeId("crossfader"), r.inset(20, 0), x)) app.mix.setCrossfader(x);
}

// ---- effects --------------------------------------------------------------------------------

// The colours of the decks an effect is on.
void routes(DrawList& d, const Mix& m, int unit, const Rect& r) {
  int count = 0;
  for (int i = 0; i < kDecks; i++) count += m.fxAssign[unit][i] ? 1 : 0;
  float x = r.x;
  for (int i = 0; i < kDecks; i++) {
    if (!m.fxAssign[unit][i]) continue;
    const float w = r.w / static_cast<float>(count);
    d.box({x, r.y, w, r.h}, theme::kDeck[i]);
    x += w;
  }
}

void fxTabs(App& app, const Rect& r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  for (int n = 0; n < om::kNumFxUnits; n++) {
    const FxUnit& unit = app.mix.fx[static_cast<size_t>(n)];
    const Rect b{r.x + static_cast<float>(n) * (r.w - 22) / 3, r.y, 22, 22};
    const Color color = app.fxColor(n);
    const bool shown = app.fxShown == n;
    const Hit h = u.hit(makeId("fx-tab", n), b);
    const char digit = static_cast<char>('1' + n);
    Color text = fade(color, h.hover ? 1 : 0.75f);
    if (shown) {
      d.shadow(b, fade(color, 0.6f), 8);
      d.box(b, color);
      text = theme::kDark;
    } else {
      d.box(b, unit.enabled ? mix(theme::kDeckBg, theme::kAccent, 0.22f) : theme::kBg2, unit.enabled ? theme::kAccent : theme::kBorder);
      if (unit.enabled) text = theme::kAccent;
    }
    d.text(b, {&digit, 1}, ui(10.5f, 800), text, Align::Center, false);
    routes(d, app.mix, n, {b.x, b.y, b.w, 3});
    d.box({b.x, b.bottom() - 2, b.w * static_cast<float>(unit.level), 2}, shown ? theme::kDark : color);
    if (h.hover) u.setCursor(Cursor::Hand);
    u.tip(h, tr("fx_controller_effect_title", {{"n", n + 1}}));
    if (h.clicked) app.fxShown = n;
    if (h.rightClicked) app.toggleFx(n);
  }
}

// One line of the rack: a click steps the value of the effect shown, a click on
// a badge that of its effect. Returns the unit to change, -1 = none; `back`: the other way.
int fxCell(App& app, int row, const Rect& r, std::string_view name, bool* back) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  const Mix& m = app.mix;
  const Color color = app.fxColor(app.fxShown);
  const FxUnit& shown = m.fx[static_cast<size_t>(app.fxShown)];
  const bool power = row == 3, lit = power && shown.enabled;
  const Hit h = u.hit(makeId("fx-cell", row), r);
  if (lit) d.shadow(r, fade(color, 0.5f), 8);
  if (lit) d.box(r, color);
  else d.box(r, h.hover ? theme::kPanel2 : kCell, h.hover ? theme::kBorder2 : kCellLine);
  d.box({r.x, r.y, 2, r.h}, color);
  if (h.hover) u.setCursor(Cursor::Hand);
  int hitUnit = h.clicked || h.rightClicked ? app.fxShown : -1;
  *back = h.rightClicked;

  const float top = r.y + std::min(6.0f, std::floor(r.h * 0.1f));
  d.text({r.x, top, r.w, 10}, name, ui(7, 800, 0.5f), lit ? theme::kDark : kCaption, Align::Center, false);
  if (row == 2) {  // the levels, as rings
    const Rect box{r.x, top + 11, r.w, r.bottom() - top - 14};
    const float size = std::min(48.0f, box.h);
    const Vec2 c{r.cx(), box.cy()};
    for (int n = 0; n < om::kNumFxUnits; n++) {
      const FxUnit& unit = m.fx[static_cast<size_t>(n)];
      const float radius = (21 - 4.5f * static_cast<float>(n)) * size / 48;
      d.ring(c, radius, 3 * size / 48, fade(theme::kWhite, n == app.fxShown ? 0.14f : 0.06f), -0.375f, 0.375f);
      if (unit.level > 0) d.ring(c, radius, 3 * size / 48, fade(app.fxColor(n), unit.enabled ? 1 : 0.35f), -0.375f, -0.375f + 0.75f * static_cast<float>(unit.level));
    }
    d.text({c.x - 30, c.y + size / 2 - 11, 60, 12}, fixed(shown.level * 100, 0) + "%", ui(9, 900), color, Align::Center, false);
    return hitUnit;
  }
  const float w = std::floor((r.w - 14) / 4), height = std::min(12.0f, r.bottom() - top - 13), y = std::round(std::min(r.bottom() - height - 3, top + 14 + (r.h - 41) / 2));
  for (int n = 0; n < om::kNumFxUnits; n++) {
    const FxUnit& unit = m.fx[static_cast<size_t>(n)];
    const Rect b{r.x + 5 + static_cast<float>(n) * (w + 2), y, w, height};
    const Hit bh = u.hit(makeId("fx-badge", row, n), b);
    const Color tint = unit.enabled ? theme::kAccent : fade(kFaintText, bh.hover ? 1 : 0.55f);
    const std::string text = row == 0 ? kFxShort[static_cast<size_t>(unit.type)] : power ? std::to_string(n + 1) : beatsText(unit.beats);
    const bool full = power && unit.enabled;
    d.box(b, full ? theme::kAccent : lit ? theme::kDeckBg : Color{}, tint);
    d.text(b, text, ui(7.5f, 900), full ? theme::kWhite : unit.enabled ? theme::kAccent : bh.hover ? theme::kText : fade(kFaintText, 0.8f), Align::Center, false);
    if (n == app.fxShown) d.outline({b.x - 1, b.y - 1, b.w + 2, b.h + 2}, fade(theme::kWhite, 0.8f));
    routes(d, m, n, {b.x, b.bottom() - 2, b.w, 2});
    if (bh.hover) u.setCursor(Cursor::Hand);
    if (bh.clicked || bh.rightClicked) {
      hitUnit = n;
      *back = bh.rightClicked;
    }
  }
  return hitUnit;
}

void masterFx(App& app, const Rect& r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  FxUnit& fx = app.mix.masterFx;
  d.box(r, theme::kBg2);
  d.box({r.x, r.y, r.w, 1}, theme::kAccent);
  d.text({r.x, r.y + 5, r.w, 12}, "MASTER", ui(8, 800, 2), theme::kAccent, Align::Center, false);
  Rect line{r.x + 6, r.y + 21, r.w - 12, 15};
  SelectStyle s;
  s.font = ui(10);
  const Rect list = line;
  select(u, makeId("master-fx"), list, fxNames(), static_cast<int>(fx.type), [&app](int i) { app.setMasterFxType(static_cast<om::FxType>(i)); }, s);
  tipOver(u, "master-fx", 0, list, tr("fx_master_type_title"));

  const auto row = [&](std::string_view id, std::string_view name, const std::string& value, std::string_view tip, Hit* h) {
    line.y += 18;
    *h = u.hit(makeId(id), line);
    d.box(line, h->hover ? theme::kPanel2 : kCell, h->hover ? theme::kBorder2 : kCellLine);
    d.text({line.x + 5, line.y, line.w, line.h}, name, ui(7, 800, 0.5f), kCaption, Align::Left, false);
    d.text({line.x, line.y, line.w - 5, line.h}, value, ui(10, 800), theme::kWhite, Align::Right, false);
    if (h->hover) u.setCursor(Cursor::Hand);
    u.tip(*h, tip);
  };
  Hit h;
  row("master-fx-beats", tr("duree_label"), beatsText(fx.beats), tr("fx_duration_dbl_title"), &h);
  if (h.clicked || h.rightClicked) app.nextMasterFxBeats(h.rightClicked ? -1 : 1);
  row("master-fx-level", tr("fx_row_level"), fixed(fx.level * 100, 0) + "%", tr("fx_master_level_title"), &h);
  if (h.clicked) app.nextMasterFxLevel();
  if (const float notches = u.wheel(makeId("master-fx-level"), line); notches != 0) app.mix.setFxLevel(fx, std::clamp(fx.level + notches * 0.05, 0.0, 1.0));
  line.y += 18;
  ButtonStyle power;
  power.font = ui(11, 800);
  if (button(u, makeId("master-fx-on"), line, fx.enabled ? "ON" : "OFF", power, fx.enabled, &h)) app.toggleMasterFx();
  u.tip(h, tr("fx_master_onoff_title"));
}

void rack(App& app, Rect r) {
  Ui& u = app.ui;
  fxTabs(app, r.cutTop(22, 3));
  masterFx(app, r.cutBottom(96, 3));
  const float unit = (r.h - 9) / 5.4f;
  const auto cell = [&](float share) {
    const float h = std::floor(unit * share);
    return r.cutTop(h, 3);
  };
  bool back = false;
  const Rect effect = cell(1);
  if (const int n = fxCell(app, 0, effect, tr("fx_row_effect"), &back); n >= 0) {
    if (back) u.dropdown(makeId("fx-list"), effect, fxNames(), static_cast<int>(app.mix.fx[static_cast<size_t>(n)].type), [&app, n](int i) { app.setFxType(n, static_cast<om::FxType>(i)); });
    else app.nextFxType(n);
  }
  const Rect length = cell(1), level = cell(2.4f);
  if (app.controllers) {
    app.controllers->reach.fxType = effect;
    app.controllers->reach.fx = {effect, length, level, r};
  }
  if (const int n = fxCell(app, 1, length, tr("duree_label"), &back); n >= 0) app.nextFxBeats(n, back ? -1 : 1);
  if (const int n = fxCell(app, 2, level, tr("fx_row_level"), &back); n >= 0 && !back) app.nextFxLevel(n);
  if (const float notches = u.wheel(makeId("fx-level"), level); notches != 0) {
    FxUnit& shown = app.mix.fx[static_cast<size_t>(app.fxShown)];
    app.mix.setFxLevel(shown, std::clamp(shown.level + notches * 0.05, 0.0, 1.0));
  }
  if (const int n = fxCell(app, 3, r, app.mix.fx[static_cast<size_t>(app.fxShown)].enabled ? "ON" : "OFF", &back); n >= 0) app.toggleFx(n);
}

}  // namespace

void mixerPanel(App& app, Rect r) {
  DrawList& d = app.ui.d;
  d.shadow(r, fade(theme::kBg, 0.35f), 10, 0, 2, 0, 10);
  d.box(r, theme::kDeckBg, theme::kDeckBorder, 10);
  app.ui.block(makeId("mixer"), r);
  Rect in = r.inset(7, 7);
  colorRow(app, in.cutTop(22, 5));
  masterRow(app, in.cutTop(45, 3));

  rack(app, in.cutRight(94, 4).inset(0, 0));
  crossfader(app, in.cutBottom(26, 9).moved(0, -3));
  static const int kOrder[2][4] = {{0, 1, -1, -1}, {2, 0, 1, 3}};  // as the decks are on the screen
  const int count = app.deckCount;
  const float w = std::floor(in.w / static_cast<float>(count));
  for (int n = 0; n < count; n++) {
    const Rect s{in.x + w * static_cast<float>(n), in.y, w, in.h};
    strip(app, kOrder[count == 4 ? 1 : 0][n], s);
    if (n + 1 < count) d.box({s.right() - 1, s.y, 1, s.h}, theme::kHairline);
  }
}

}  // namespace omapp
