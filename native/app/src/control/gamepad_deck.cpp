// Port of the gamepad actions of app.js. Player indexes are zero-based here;
// App's selection and FX units already implement their co-selection rules.
#include "control/gamepad_deck.h"

#include <cmath>
#include <iterator>

#include "om/grid.h"
#include "ui/theme.h"

namespace omapp {
namespace {

constexpr double kJumpRows[5] = {2, 1, 0.5, 0.25, 0.125};
constexpr double kLoopRows[5] = {16, 8, 4, 2, 1};
constexpr double kFxBeats[] = {0.25, 0.5, 0.75, 1, 2, 4, 8, 16, 32};
constexpr const char* kColorNames[] = {"Filter", "Dub Echo", "HPF Echo", "LPF Echo", "BPF Echo", "Crush Echo", "Space", "Noise", "Crush"};

std::string nth(int deck) { return std::to_string(deck + 1); }

std::string decksText(const std::vector<int>& decks, std::string_view between = "+") {
  std::string text;
  for (const int deck : decks) {
    if (!text.empty()) text += between;
    text += nth(deck);
  }
  return text;
}

std::string measures(double value) {
  const double magnitude = std::fabs(value);
  const std::string number = magnitude >= 1 ? fixed(magnitude, 0) : "1/" + fixed(std::round(1 / magnitude), 0);
  return (value > 0 ? "+" : "−") + number;
}

}  // namespace

// ---- selection and groups ------------------------------------------------------------------

std::vector<int> GamepadDeck::selection(int player) const {
  std::vector<int> out;
  for (int d = 0; d < app_.deckCount; d++) {
    bool on = player < 0 ? app_.selected(d, -1) : app_.selected(d, -1) || app_.selected(d, std::min(player, 3));
    if (player < 0) {
      for (int p = 0; p < om::kNumFxUnits; p++) on = on || app_.selected(d, p);
    }
    if (on) out.push_back(d);
  }
  return out;
}

std::vector<int> GamepadDeck::groupTargets(int deck) const {
  std::vector<int> all = selection();
  if (std::find(all.begin(), all.end(), deck) != all.end()) return all;
  return {deck};
}

bool GamepadDeck::anySelection() const { return !selection().empty(); }
bool GamepadDeck::gamepadHasSelection(int player) const { return !selection(player).empty(); }

// A cut is remembered while the knob stays down: turned up by hand since, it has
// nothing to give back, and turned down by hand it comes back to the middle.
void GamepadDeck::bassTo(int deck) {
  for (int d = 0; d < app_.deckCount; d++) {
    const std::string key = "low:" + std::to_string(d);
    Deck& k = app_.deck(d);
    if (d != deck) {
      if (!bassCut(d)) kills_[key] = k.eqLow;
      k.setEq(om::EqBand::Low, -1);
      continue;
    }
    const auto saved = kills_.find(key);
    if (bassCut(d)) k.setEq(om::EqBand::Low, saved != kills_.end() && saved->second > -0.9 ? saved->second : 0);
    if (saved != kills_.end()) kills_.erase(saved);
  }
}

// ---- matrix helpers --------------------------------------------------------------------------

int GamepadDeck::fxRow(int row) const { return std::clamp(row - 1, 0, 3); }
int GamepadDeck::fxUnit(const GamepadCursor& cursor) const {
  return cursor.c == 4 ? app_.fxShown : std::clamp(cursor.c, 0, app_.deckCount - 1);
}

double GamepadDeck::knobValue(int row, int deck) const {
  const Deck& k = app_.deck(deck);
  if (row == 1) return k.trim;
  if (row == 2) return k.eqHigh;
  if (row == 3) return k.eqMid;
  if (row == 4) return k.eqLow;
  return k.color;
}

void GamepadDeck::adjustKnob(int row, int deck, double delta) {
  Deck& k = app_.deck(deck);
  const double value = knobValue(row, deck) + delta;
  if (row == 1) k.setTrim(value);
  else if (row == 2) k.setEq(om::EqBand::High, value);
  else if (row == 3) k.setEq(om::EqBand::Mid, value);
  else if (row == 4) k.setEq(om::EqBand::Low, value);
  else if (row == 5) k.setColor(std::clamp(value, -1.0, 1.0));
}

void GamepadDeck::resetKnob(int row, int deck) {
  kills_.erase(row == 4 ? "low:" + std::to_string(deck) : std::to_string(row) + ":" + std::to_string(deck));
  Deck& k = app_.deck(deck);
  if (row == 1) k.setTrim(0);
  else if (row == 2) k.setEq(om::EqBand::High, 0);
  else if (row == 3) k.setEq(om::EqBand::Mid, 0);
  else if (row == 4) k.setEq(om::EqBand::Low, 0);
  else if (row == 5) k.setColor(0);
}

bool GamepadDeck::stepFxBeats(int unit, int direction) {
  FxUnit& fx = app_.mix.fx[static_cast<size_t>(unit)];
  const auto at = std::min_element(std::begin(kFxBeats), std::end(kFxBeats),
                                   [&](double a, double b) { return std::fabs(a - fx.beats) < std::fabs(b - fx.beats); });
  const int current = static_cast<int>(at - std::begin(kFxBeats));
  const int next = std::clamp(current + direction, 0, static_cast<int>(std::size(kFxBeats)) - 1);
  if (next == current) return false;
  app_.mix.setFxBeats(fx, kFxBeats[next]);
  return true;
}

PadMode GamepadDeck::padMode(GamepadPadMode mode) {
  switch (mode) {
    case GamepadPadMode::Jump: return PadMode::Jump;
    case GamepadPadMode::Loop: return PadMode::Loop;
    case GamepadPadMode::Cue: return PadMode::Cue;
    case GamepadPadMode::Key: return PadMode::Key;
    case GamepadPadMode::Fx: return PadMode::Fx;
    case GamepadPadMode::Sampler: break;
  }
  return PadMode::Sampler;
}

const char* GamepadDeck::modeName(GamepadPadMode mode) {
  static constexpr const char* names[] = {"BEAT JUMP", "BEAT LOOP", "HOT CUE", "KEY", "PAD FX", "SAMPLER"};
  return names[static_cast<size_t>(mode)];
}

// ---- primary actions -------------------------------------------------------------------------

std::vector<int> GamepadDeck::gamepadVisualOrder() const { return app_.deckCount == 2 ? std::vector<int>{0, 1, 4} : std::vector<int>{2, 0, 1, 3, 4}; }

void GamepadDeck::gamepadPrimary(GamepadPlayer& pad, int deck) {
  if (pad.cur.r == 0) {
    if (pad.cur.c == 4) {
      const int type = (static_cast<int>(app_.mix.colorType) + 1) % om::kNumColorTypes;
      app_.mix.setColorType(static_cast<om::ColorType>(type));
      app_.flash("COLOR — " + std::string(kColorNames[type]));
    } else {
      app_.selectDeck(std::min(pad.cur.c, app_.deckCount - 1), std::min(pad.player - 1, 3));
    }
    return;
  }
  if (pad.cur.c == 4) {
    const int unit = app_.fxShown;
    FxUnit& fx = app_.mix.fx[static_cast<size_t>(unit)];
    switch (fxRow(pad.cur.r)) {
      case 0: app_.nextFxType(unit, 1); break;
      case 1: app_.nextFxBeats(unit, 1); break;
      case 2: app_.mix.setFxLevel(fx, fx.level >= 0.99 ? 0 : std::min(1.0, fx.level + 0.25)); break;
      default: app_.toggleFx(unit); break;
    }
    return;
  }
  app_.play(deck);
}

void GamepadDeck::gamepadKill(const GamepadCursor& cursor, int player) {
  if (cursor.r == 0) {
    if (cursor.c == 4) gamepadColorToggle();
    else app_.selectDeck(std::min(cursor.c, app_.deckCount - 1), std::min(player, 3));
    return;
  }
  if (cursor.c == 4) {
    if (fxRow(cursor.r) != 2) return;
    const int unit = app_.fxShown;
    const std::string key = "fx:" + std::to_string(unit);
    FxUnit& fx = app_.mix.fx[static_cast<size_t>(unit)];
    const auto saved = kills_.find(key);
    if (saved != kills_.end()) {
      app_.mix.setFxLevel(fx, saved->second);
      kills_.erase(saved);
      app_.flash(tr("fx_reenabled", {{"label", std::string(tr("gp_cell_fx_level_label"))}}));
    } else {
      kills_[key] = fx.level;
      app_.mix.setFxLevel(fx, 0);
      app_.flash(tr("fx_cut", {{"label", std::string(tr("gp_cell_fx_level_label"))}}));
    }
    return;
  }
  const int deck = std::min(cursor.c, app_.deckCount - 1);
  const int row = std::clamp(cursor.r, 1, 5);
  const std::string key = row == 4 ? "low:" + std::to_string(deck) : std::to_string(row) + ":" + std::to_string(deck);
  const auto saved = kills_.find(key);
  if (row == 4) {
    if (bassCut(deck)) {
      bassTo(deck);
      app_.flash(tr("bass_routed", {{"n", nth(deck)}}));
    } else {
      kills_[key] = app_.deck(deck).eqLow;
      app_.deck(deck).setEq(om::EqBand::Low, -1);
      app_.flash(tr("bass_cut", {{"n", nth(deck)}}));
    }
    return;
  }
  if (saved != kills_.end()) {
    adjustKnob(row, deck, saved->second - knobValue(row, deck));
    kills_.erase(saved);
    app_.flash(tr("fx_reenabled", {{"label", "D" + nth(deck)}}));
  } else {
    kills_[key] = knobValue(row, deck);
    adjustKnob(row, deck, (row == 5 ? 0 : -1) - knobValue(row, deck));
    app_.flash(tr("fx_cut", {{"label", "D" + nth(deck)}}));
  }
}

void GamepadDeck::gamepadCut(int deck) {
  bool any = false;
  for (int d = 0; d < kDecks; d++) any = any || app_.at(d).cutVolume >= 0;
  if (any) {
    for (int d = 0; d < kDecks; d++) {
      if (app_.at(d).cutVolume >= 0) app_.setVolume(d, app_.at(d).cutVolume);
    }
    app_.flash(std::string(tr("cut_released")));
    return;
  }
  const std::vector<int> targets = anySelection() ? selection() : std::vector<int>{deck};
  for (const int d : targets) {
    app_.at(d).cutVolume = app_.deck(d).volume;
    app_.deck(d).setVolume(0);
  }
  app_.flash(tr("cut_status", {{"decks", decksText(targets, " + ")}, {"s", targets.size() > 1 ? "s" : ""}}));
}

void GamepadDeck::gamepadFxToggle(GamepadPlayer& pad) {
  if (pad.cur.r == 0) {
    if (pad.cur.c == 4) {
      gamepadColorToggle();
      return;
    }
    const int unit = std::min(pad.player - 1, 3);
    const std::vector<int> targets = anySelection() ? selection() : std::vector<int>{std::min(pad.cur.c, app_.deckCount - 1)};
    for (const int d : targets) app_.mix.fxAssign[unit][d] = true;
    app_.mix.setFxOn(app_.mix.fx[static_cast<size_t>(unit)], true);
    app_.mix.updateFxSends();
    app_.flash(tr("fx_enabled_on_decks", {{"u", nth(unit)}, {"decks", decksText(targets, " + ")}}));
    return;
  }
  if (pad.cur.c == 4) {
    app_.toggleFx(app_.fxShown);
    return;
  }
  app_.selectDeck(std::min(pad.cur.c, app_.deckCount - 1), std::min(pad.player - 1, 3));
}

void GamepadDeck::gamepadFxTypeList(GamepadPlayer& pad, std::string_view operation) {
  const int unit = pad.cur.c == 4 ? fxUnit(pad.cur) : std::min(pad.player - 1, 3);
  if (operation == "hide") {
    fxListUnit_ = -1;
    return;
  }
  if (operation == "next") app_.nextFxType(unit, 1);
  fxListUnit_ = unit;
}

void GamepadDeck::gamepadFxBeatsCycle(GamepadPlayer& pad) {
  const int unit = pad.cur.c == 4 ? fxUnit(pad.cur) : std::min(pad.player - 1, 3);
  static constexpr double wanted[] = {0.5, 0.75, 1, 2};
  static constexpr const char* labels[] = {"1/2", "3/4", "1", "2"};
  FxUnit& fx = app_.mix.fx[static_cast<size_t>(unit)];
  int position = -1;
  for (int i = 0; i < 4; i++) {
    if (fx.beats == wanted[i]) position = i;
  }
  const int next = (position + 1) % 4;
  app_.mix.setFxBeats(fx, wanted[next]);
  app_.flash(tr("fx_duration_pos", {{"n", nth(unit)}, {"val", labels[next]}}));
}

void GamepadDeck::gamepadHelp() {
  if (app_.ui.dialogOpen()) app_.ui.closeDialog();
  else app_.showHelp();
}

void GamepadDeck::gamepadCycleMode(GamepadPlayer& pad) {
  const int next = (static_cast<int>(pad.mode) + 1) % 6;
  pad.mode = static_cast<GamepadPadMode>(next);
  app_.flash(tr("gp_mode_changed", {{"n", pad.player}, {"mode", modeName(pad.mode)}}));
}

// ---- resets -----------------------------------------------------------------------------------

void GamepadDeck::gamepadReset(const GamepadCursor& cursor, int deck, int player) {
  if (cursor.r >= 1 && cursor.r <= 5 && cursor.c != 4) {
    for (const int d : groupTargets(std::min(cursor.c, app_.deckCount - 1))) resetKnob(cursor.r, d);
  } else if (cursor.r != 0 && cursor.c == 4 && fxRow(cursor.r) == 2) {
    const int unit = app_.fxShown;
    kills_.erase("fx:" + std::to_string(unit));
    app_.mix.setFxLevel(app_.mix.fx[static_cast<size_t>(unit)], 0);
  }
  std::vector<int> targets = selection();
  if (targets.empty()) {
    const int fallback = cursor.c == 4 && cursor.r >= 1 ? app_.fxShown : cursor.c == 4 ? deck : std::min(cursor.c, app_.deckCount - 1);
    targets = {std::clamp(fallback, 0, app_.deckCount - 1)};
  }
  for (const int d : targets) app_.deck(d).setColor(0);
  bool units[om::kNumFxUnits]{};
  units[std::min(player, 3)] = true;
  for (const int d : targets) {
    for (int u = 0; u < om::kNumFxUnits; u++) units[u] = units[u] || app_.mix.fxAssign[u][d];
  }
  for (int u = 0; u < om::kNumFxUnits; u++) {
    if (units[u]) app_.mix.setFxLevel(app_.mix.fx[static_cast<size_t>(u)], 0);
  }
  if (anySelection()) app_.flash(tr("fx_reset_selection", {{"sel", decksText(targets)}}));
  else app_.flash(tr("fx_reset_deck", {{"n", nth(targets[0])}}));
}

void GamepadDeck::gamepadSelectionReset(int deck, const GamepadCursor& cursor) {
  const std::vector<int> targets = selection();
  if (targets.empty()) return;
  for (const int d : targets) app_.deck(d).setColor(0);
  bool touched[om::kNumFxUnits]{};
  for (const int d : targets) {
    for (int u = 0; u < om::kNumFxUnits; u++) {
      touched[u] = touched[u] || app_.mix.fxAssign[u][d];
      app_.mix.fxAssign[u][d] = false;
    }
  }
  for (int u = 0; u < om::kNumFxUnits; u++) {
    if (!touched[u]) continue;
    bool routed = false;
    for (int d = 0; d < kDecks; d++) routed = routed || app_.mix.fxAssign[u][d];
    if (!routed) {
      app_.mix.setFxLevel(app_.mix.fx[static_cast<size_t>(u)], 0);
      app_.mix.setFxOn(app_.mix.fx[static_cast<size_t>(u)], false);
    }
  }
  app_.mix.updateFxSends();
  std::string bass;
  if (cursor.r == 4 && cursor.c != 4) {
    const int low = std::min(cursor.c, app_.deckCount - 1);
    bassTo(low);
    bass = tr("bass_routed_suffix", {{"n", nth(low)}});
  }
  bool cut = false;
  for (int d = 0; d < kDecks; d++) cut = cut || app_.at(d).cutVolume >= 0;
  if (cut) gamepadCut(deck);
  for (int p = -1; p < om::kNumFxUnits; p++) {
    for (int d = 0; d < app_.deckCount; d++) {
      if (app_.selected(d, p)) app_.selectDeck(d, p);
    }
  }
  app_.flash(tr("reset_r1", {{"bass", bass}}));
}

// ---- sticks and shoulders ----------------------------------------------------------------------

void GamepadDeck::gamepadVolume(const GamepadCursor& cursor, int direction, double dt) {
  if (cursor.r == 0) {
    app_.mix.setMasterVolume(app_.mix.masterVolume + direction * 0.7 * dt);
    return;
  }
  if (cursor.c == 4) {
    if (fxRow(cursor.r) != 2) return;
    FxUnit& fx = app_.mix.fx[static_cast<size_t>(app_.fxShown)];
    app_.mix.setFxLevel(fx, std::clamp(fx.level + direction * 1.1 * dt, 0.0, 1.0));
    return;
  }
  const int deck = std::min(cursor.c, app_.deckCount - 1);
  for (const int d : groupTargets(deck)) app_.deck(d).setVolume(app_.deck(d).volume + direction * 0.7 * dt);
}

void GamepadDeck::gamepadStick(GamepadPlayer& pad, double value, double dt) {
  const std::vector<int> mine = selection(pad.player - 1);
  if (!mine.empty()) {
    if (app_.mix.colorType != om::ColorType::Filter) {
      app_.mix.setColorType(om::ColorType::Filter);
      app_.flash(std::string(tr("gp_color_back_to_filter")));
    }
    for (const int d : mine) app_.deck(d).setColor(std::clamp(app_.deck(d).color + value * 1.2 * 1.8 * dt, -1.0, 1.0));
    return;
  }
  const GamepadCursor& cursor = pad.cur;
  if (cursor.r >= 1 && cursor.r <= 5 && cursor.c != 4) {
    const int deck = std::min(cursor.c, app_.deckCount - 1);
    for (const int d : groupTargets(deck)) adjustKnob(cursor.r, d, value * 1.8 * 1.2 * dt);
    return;
  }
  if (cursor.c == 4) {
    if (fxRow(cursor.r) != 2) return;
    FxUnit& fx = app_.mix.fx[static_cast<size_t>(app_.fxShown)];
    app_.mix.setFxLevel(fx, std::clamp(fx.level + value * 1.1 * 1.8 * dt, 0.0, 1.0));
  } else {
    app_.mix.setMasterFilter(std::clamp(app_.mix.masterFilter + value * 1.2 * 1.8 * dt, -1.0, 1.0));
  }
}

void GamepadDeck::gamepadFxLevel(GamepadPlayer& pad, double value, double dt) {
  const auto one = [&](int unit) {
    FxUnit& fx = app_.mix.fx[static_cast<size_t>(unit)];
    app_.mix.setFxLevel(fx, std::clamp(fx.level + value * 1.1 * dt, 0.0, 1.0));
  };
  const auto percent = [&](int unit) { return fixed(app_.mix.fx[static_cast<size_t>(unit)].level * 100, 0) + "%"; };
  std::string message;
  const std::vector<int> mine = selection(pad.player - 1);
  if (!mine.empty()) {
    const int unit = std::min(pad.player - 1, 3);
    one(unit);
    message = tr("gp_fx_level_player_decks", {{"n", pad.player}, {"pct", percent(unit)}, {"decks", decksText(mine)}});
  } else if (pad.cur.r == 0) {
    for (int u = 0; u < om::kNumFxUnits; u++) one(u);
    message = "FX MASTER — " + percent(0) + " · " + percent(1) + " · " + percent(2) + " · " + percent(3);
  } else if (pad.cur.c == 4) {
    one(app_.fxShown);
    message = tr("gp_fx_unit_level", {{"n", app_.fxShown + 1}, {"pct", percent(app_.fxShown)}});
  } else {
    const int unit = std::min(pad.player - 1, 3);
    one(unit);
    message = tr("gp_fx_level_player", {{"n", pad.player}, {"pct", percent(unit)}});
  }
  if (now_ - fxFlashAt_ >= 0.15) {
    fxFlashAt_ = now_;
    app_.flash(message);
  }
}

// ---- L2 / R2 -----------------------------------------------------------------------------------

void GamepadDeck::gamepadSide(GamepadPlayer& pad, int side) {
  const GamepadCursor& cursor = pad.cur;
  if (cursor.r == 0 && cursor.c != 4) {
    app_.nudgeMasterBpm(side);
    return;
  }
  const std::vector<int> mine = selection(pad.player - 1);
  const bool loopPads = pad.mode == GamepadPadMode::Loop && cursor.r >= 1 && cursor.r <= 5 && cursor.c != 4;
  const bool selected = !mine.empty() && !loopPads;
  if (side > 0) pad.r2WasSel = selected;
  else pad.l2WasSel = selected;
  if (selected) {
    const int unit = std::min(pad.player - 1, 3);
    if (!stepFxBeats(unit, side)) {
      app_.flash(tr("fx_at_limit", {{"n", pad.player}, {"limit", std::string(tr(side > 0 ? "fx_limit_max" : "fx_limit_min"))}}));
      return;
    }
    app_.flash(tr("fx_duration_deck", {{"n", pad.player},
                                      {"val", beatsText(app_.mix.fx[static_cast<size_t>(unit)].beats)},
                                      {"decks", decksText(mine, " + ")}}));
    return;
  }
  if (cursor.r == 0 && cursor.c == 4) {
    const int n = om::kNumColorTypes;
    const int type = (static_cast<int>(app_.mix.colorType) + side + n) % n;
    app_.mix.setColorType(static_cast<om::ColorType>(type));
    app_.flash("COLOR — " + std::string(kColorNames[type]));
    return;
  }
  if (cursor.r < 1 || cursor.r > 5) return;
  if (cursor.c == 4) {
    const int unit = app_.fxShown;
    FxUnit& fx = app_.mix.fx[static_cast<size_t>(unit)];
    switch (fxRow(cursor.r)) {
      case 0: app_.nextFxType(unit, side); break;
      case 1: app_.nextFxBeats(unit, side); break;
      case 2: app_.mix.setFxLevel(fx, std::clamp(fx.level + side * 0.12, 0.0, 1.0)); break;
      default: app_.toggleFx(unit); break;
    }
    return;
  }
  const int deck = std::min(cursor.c, app_.deckCount - 1);
  burst(pad, side);
  const int index = sidePad(cursor.r, side);
  if (pad.mode == GamepadPadMode::Fx) {
    app_.padPress(deck, index, PadMode::Fx, pad.index % 4);
    HeldFx& held = heldFx_[static_cast<size_t>(pad.index)][static_cast<size_t>(side > 0 ? 1 : 0)];
    held = {true, deck, index};
    return;
  }
  app_.padPress(deck, index, padMode(pad.mode), pad.index % 4);
}

void GamepadDeck::gamepadSideHold(GamepadPlayer& pad, int side) {
  if (side > 0 ? pad.r2WasSel : pad.l2WasSel) return;
  if (pad.mode != GamepadPadMode::Cue || pad.cur.r < 1 || pad.cur.r > 5 || pad.cur.c == 4) return;
  const int deck = std::min(pad.cur.c, app_.deckCount - 1);
  const int index = sidePad(pad.cur.r, side);
  if (!isSet(app_.deck(deck).hotCues[static_cast<size_t>(index)])) return;
  app_.padClear(deck, index, PadMode::Cue);
  app_.at(deck).padUntil[static_cast<size_t>(index)] = app_.now() + 0.35;
  app_.at(deck).padColor[static_cast<size_t>(index)] = theme::kPlayer[pad.index % 4];
}

void GamepadDeck::gamepadSideRelease(GamepadPlayer& pad, int side) {
  HeldFx& held = heldFx_[static_cast<size_t>(pad.index)][static_cast<size_t>(side > 0 ? 1 : 0)];
  if (!held.active) return;
  held.active = false;
  app_.padRelease(held.deck, held.pad, PadMode::Fx);
}

// ---- tempo bend and loop OUT --------------------------------------------------------------------

void GamepadDeck::gamepadJog(const GamepadCursor& cursor, double value, double dt) {
  if (cursor.r < 1 || cursor.c == 4) return;
  const int deck = std::min(cursor.c, app_.deckCount - 1);
  Deck& k = app_.deck(deck);
  if (!k.loaded) return;
  if (k.looping && k.bpm() > 0) {
    loopEdit(deck, value, dt);
    return;
  }
  if (!k.playing) {
    k.seek(std::max(-om::kPreRollSec, k.currentTime() + value * 0.25 * dt));
    return;
  }
  bends_.begin(deck, true);
  bends_.set(deck, bends_.base(deck) * (1 + value * std::fabs(value) * 0.06));
}

void GamepadDeck::loopEdit(int deck, double value, double dt) {
  (void)dt;
  Deck& k = app_.deck(deck);
  const double period = 60 / k.bpm();
  double& last = loopEditAt_[static_cast<size_t>(deck)];
  if (value > 0) {
    if (now_ - last < 0.28) return;
    last = now_;
    double end = kNone;
    if (k.grid.hasDynamic()) {
      const double index = om::grid::indexFracAt(k.grid, k.loopEnd, app_.mix.gridOffset);
      end = om::grid::timeAtIndex(k.grid, std::floor(index + 1.0001), app_.mix.gridOffset);
    }
    if (!isSet(end)) end = k.loopEnd + period;
    if (end > k.duration) return;
    k.setLoop(k.loopStart, end);
    k.setLoopBeats(std::round((end - k.loopStart) / period));
    app_.flash(tr("loop_out_forward", {{"beats", fixed(k.loopBeats, 0)}}));
    return;
  }
  if (value >= 0 || now_ - last < 0.1) return;
  last = now_;
  const double end = std::max(k.loopStart + period / 8, k.loopEnd - std::fabs(value) * 0.1 * period * 1.5);
  if (end >= k.loopEnd) return;
  k.setLoop(k.loopStart, end);
  k.setLoopBeats(std::round((end - k.loopStart) / period * 8) / 8);
  const double current = k.currentTime();
  if (current > end) {
    const double length = end - k.loopStart;
    k.seek(k.loopStart + std::fmod(current - k.loopStart, length));
  }
  if (now_ - loopFlashAt_[static_cast<size_t>(deck)] > 0.15) {
    loopFlashAt_[static_cast<size_t>(deck)] = now_;
    app_.flash(tr("loop_out_backward", {{"beats", fixed((end - k.loopStart) / period, 2)}}));
  }
}

// ---- library ------------------------------------------------------------------------------------

void GamepadDeck::gamepadNavMove(GamepadPlayer& pad, int direction) {
  const int count = static_cast<int>(app_.browser->rows().size());
  if (!count) return;
  if (pad.navSel < 0) pad.navSel = app_.browser->selected();
  pad.navSel = std::clamp(pad.navSel + direction, 0, count - 1);
  const float top = static_cast<float>(pad.navSel) * 24;
  const float height = app_.list.count > 0 ? static_cast<float>(app_.list.count) * 24 : 240;
  if (top < app_.list.rows.target) app_.list.rows.to(top, height, static_cast<float>(count) * 24);
  else if (top + 24 > app_.list.rows.target + height) app_.list.rows.to(top + 24 - height, height, static_cast<float>(count) * 24);
}

void GamepadDeck::gamepadNavEnter(GamepadPlayer& pad, int deck) {
  const int previous = app_.browser->selected();
  if (pad.navSel >= 0 && !app_.browser->rows().empty()) app_.browser->select(pad.navSel);
  const TrackPtr row = app_.browser->selectedTrack();
  if (!row) return;
  if (!row->playable()) {
    app_.browser->enter(row);
    pad.navSel = 0;
    return;
  }
  loadedTracks_[static_cast<size_t>(pad.index)] = row;
  if (app_.at(deck).track && app_.at(deck).track->key == row->key) app_.play(deck);
  else app_.load(deck, row, true);
  app_.browser->select(previous);  // the player's colored row remains independent of the global one
}

void GamepadDeck::gamepadNavBack(GamepadPlayer& pad) {
  app_.browser->up();
  pad.navSel = 0;
}

void GamepadDeck::gamepadNavTab(GamepadPlayer& pad, int direction) {
  static constexpr Browser::Mode modes[] = {Browser::Mode::Files, Browser::Mode::SoundCloud, Browser::Mode::History, Browser::Mode::Playlists};
  int current = 0;
  for (int i = 0; i < 4; i++) {
    if (app_.browser->mode() == modes[i]) current = i;
  }
  app_.browser->setMode(modes[(current + direction + 4) % 4]);
  pad.navSel = 0;
}

const TrackPtr& GamepadDeck::loadedTrack(int player) const {
  static const TrackPtr none;
  return player >= 0 && player < kGamepadPlayers ? loadedTracks_[static_cast<size_t>(player)] : none;
}

// ---- marks and lifetime --------------------------------------------------------------------------

void GamepadDeck::addBurst(const Rect& area, Color color) {
  Burst& burst = bursts_[nextBurst_];
  nextBurst_ = (nextBurst_ + 1) % bursts_.size();
  burst = {area, color, now_, now_ + 0.52};
}

void GamepadDeck::burst(const GamepadPlayer& pad, int side) {
  const int deck = std::min(pad.cur.c, app_.deckCount - 1);
  const Deck& k = app_.deck(deck);
  const Rect r = waveRects_[static_cast<size_t>(deck)];
  if (!k.loaded || r.empty()) return;
  const Color color = theme::kPlayer[pad.index % 4];
  const double current = k.currentTime();
  const double window = app_.waveWindow * app_.cleanTempo(deck);
  const auto x = [&](double t) { return r.cx() + static_cast<float>((t - current) / window * r.w); };
  const int row = pad.cur.r - 1;
  const double beats = pad.mode == GamepadPadMode::Jump ? kJumpRows[row] * 4 : kLoopRows[row];
  const auto gridTime = [&](double away) {
    if (k.grid.hasDynamic()) {
      const double at = om::grid::indexFracAt(k.grid, current, app_.mix.gridOffset);
      const double t = om::grid::timeAtIndex(k.grid, at + away, app_.mix.gridOffset);
      if (isSet(t)) return t;
    }
    return current + away * 60 / k.bpm();
  };
  if (pad.mode == GamepadPadMode::Jump && k.bpm() > 0) {
    const float at = std::clamp(x(gridTime(side * beats)), r.x, r.right());
    addBurst({at - 12, r.y, 24, r.h}, color);
  } else if (pad.mode == GamepadPadMode::Loop && k.bpm() > 0) {
    double start = current;
    if (k.grid.hasDynamic()) {
      const double at = std::round(om::grid::indexFracAt(k.grid, current, app_.mix.gridOffset));
      const double t = om::grid::timeAtIndex(k.grid, at, app_.mix.gridOffset);
      if (isSet(t)) start = t;
    }
    const float x0 = std::max(r.x, x(start)), x1 = std::min(r.right(), x(start + beats * 60 / k.bpm()));
    if (x1 > x0) addBurst({x0, r.y, x1 - x0, r.h}, color);
  } else {
    addBurst({r.cx() - 12, r.y, 24, r.h}, color);
  }
}

std::string GamepadDeck::sideLabel(const GamepadPlayer& pad, int side) const {
  const char* const trigger = side > 0 ? "R2" : "L2";
  if (pad.cur.r == 0 && pad.cur.c != 4) return std::string(trigger) + (side > 0 ? " ♩+" : " ♩−");
  if (pad.cur.c == 4) {
    switch (fxRow(pad.cur.r)) {
      case 0: return std::string(trigger) + (side > 0 ? " ▶" : " ◀");
      case 1: return std::string(trigger) + (side > 0 ? " ×2" : " ÷2");
      case 2: return std::string(trigger) + (side > 0 ? " +" : " −");
      default: return std::string(trigger) + " ⏻";
    }
  }
  if (pad.cur.r < 1 || pad.cur.r > 5) return trigger;
  const int index = sidePad(pad.cur.r, side);
  if (pad.mode == GamepadPadMode::Cue) return std::string(trigger) + "·" + static_cast<char>('A' + index);
  if (pad.mode == GamepadPadMode::Jump) return std::string(trigger) + " " + measures(side * kJumpRows[pad.cur.r - 1]);
  if (pad.mode == GamepadPadMode::Key) {
    const int value = kPadKeys[index];
    return std::string(trigger) + " " + (value > 0 ? "+" : "") + std::to_string(value) + "♪";
  }
  if (pad.mode == GamepadPadMode::Fx) return std::string(trigger) + " " + kPadFx[static_cast<size_t>(index)].label;
  if (pad.mode == GamepadPadMode::Sampler) {
    const Sample& sample = app_.samples[static_cast<size_t>(index)];
    return std::string(trigger) + " " + (sample.state == Sample::Empty ? "+" : sample.name.substr(0, 7));
  }
  const int row = pad.cur.r - 1;
  if (side > 0) return std::string(trigger) + " ↻" + fixed(kLoopRows[row], 0);
  return std::string(trigger) + (row == 0 ? " IN" : row == 1 ? " OUT" : " ✕");
}

void GamepadDeck::update(double now) { now_ = now; }

void GamepadDeck::stop() {
  for (int p = 0; p < kGamepadPlayers; p++) {
    for (int side = 0; side < 2; side++) {
      HeldFx& held = heldFx_[static_cast<size_t>(p)][static_cast<size_t>(side)];
      if (held.active) app_.padRelease(held.deck, held.pad, PadMode::Fx);
      held.active = false;
    }
  }
  bends_.releaseAll();
  for (int d = 0; d < kDecks; d++) {
    if (app_.at(d).cutVolume >= 0) app_.setVolume(d, app_.at(d).cutVolume);
  }
  fxListUnit_ = -1;
  for (Burst& burst : bursts_) burst.until = -1;
}

bool GamepadDeck::animated() const {
  return std::any_of(bursts_.begin(), bursts_.end(), [&](const Burst& burst) { return burst.until > now_; });
}

}  // namespace omapp
