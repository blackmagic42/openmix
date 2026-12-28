// What can be done on the mixer and the effects.
#include <algorithm>
#include <cmath>

#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

namespace {

constexpr double kFxBeats[] = {0.25, 0.5, 0.75, 1, 2, 4, 8, 16, 32};
constexpr int kFxTypes = 18;

std::string nth(int d) { return std::to_string(d + 1); }

// The next of the lengths; it stops at both ends.
double stepBeats(double beats, int step) {
  const auto* at = std::min_element(std::begin(kFxBeats), std::end(kFxBeats), [&](double a, double b) { return std::fabs(a - beats) < std::fabs(b - beats); });
  const int i = std::clamp(static_cast<int>(at - std::begin(kFxBeats)) + step, 0, static_cast<int>(std::size(kFxBeats)) - 1);
  return kFxBeats[i];
}

// "1 + 2" of the decks that are set.
template <class Set>
std::string deckList(const Set& set, const char* between) {
  std::string s;
  for (int d = 0; d < kDecks; d++) {
    if (set[d]) s += (s.empty() ? "" : between) + nth(d);
  }
  return s;
}

}  // namespace

std::string beatsText(double b) { return b == 0.25 ? "1/4" : b == 0.5 ? "1/2" : b == 0.75 ? "3/4" : fixed(b, 0); }

void App::setVolume(int d, double v) {
  at(d).cutVolume = -1;
  deck(d).setVolume(v);
}

// ---- selection: the effect of a player goes on the decks they select ---------------------

bool App::selected(int d, int player) const { return player >= 0 ? selected_[player][d] : selectedMouse_[d]; }

Color App::selectColor(int d) const {
  for (int p = 0; p < om::kNumFxUnits; p++) {
    if (selected_[p][d]) return theme::kPlayer[p];
  }
  return selectedMouse_[d] ? theme::kDeck[d] : Color{};
}

void App::selectDeck(int d, int player) {
  bool* const set = player >= 0 ? selected_[player] : selectedMouse_;
  const int u = player >= 0 ? player : d;
  FxUnit& unit = mix.fx[static_cast<size_t>(u)];
  set[d] = !set[d];
  if (set[d]) {
    mix.fxAssign[u][d] = true;
    mix.setFxOn(unit, true);
    mix.setColorOn(true);
    mix.setColorType(om::ColorType::Filter);
  } else if (player >= 0 || !selected_[u][d]) {
    mix.fxAssign[u][d] = false;
    if (std::none_of(std::begin(mix.fxAssign[u]), std::end(mix.fxAssign[u]), [](bool on) { return on; })) mix.setFxOn(unit, false);
  }
  mix.updateFxSends();
  fxShown = u;
  bool all[kDecks] = {};
  for (int k = 0; k < kDecks; k++) {
    all[k] = selectedMouse_[k];
    for (int p = 0; p < om::kNumFxUnits; p++) all[k] = all[k] || selected_[p][k];
  }
  const std::string together = deckList(all, "+"), mine = deckList(selected_[u], " + ");
  if (together.empty()) flash(std::string(tr("selection_cleared")));
  else flash(tr("selection_status", {{"player", player >= 0 ? tr("player_prefix", {{"n", nth(player)}}) + " " : ""}, {"decks", player < 0 ? together : mine.empty() ? "—" : mine}, {"union", together}}));
}

// ---- effect units --------------------------------------------------------------------------

Color App::fxColor(int unit) const {
  const bool chosen = std::any_of(std::begin(selected_[unit]), std::end(selected_[unit]), [](bool on) { return on; });
  return chosen ? theme::kPlayer[unit] : rgb(0x5a6272);
}

int App::fxReference(int unit) const {
  for (int d = 0; d < kDecks; d++) {
    if (mix.fxAssign[unit][d] && deck(d).playing && deck(d).bpm() > 0) return d;
  }
  return mix.referenceDeck(-1);
}

void App::setFxType(int unit, om::FxType t) {
  FxUnit& u = mix.fx[static_cast<size_t>(unit)];
  mix.setFx(u, t);
  flash(tr("fx_unit_effect_status", {{"n", nth(unit)}, {"name", std::string(om::fxTypeName(t))}}));
}

void App::nextFxType(int unit, int step) {
  const int now = static_cast<int>(mix.fx[static_cast<size_t>(unit)].type);
  setFxType(unit, static_cast<om::FxType>((now + step + kFxTypes) % kFxTypes));
}

void App::nextFxBeats(int unit, int step) {
  FxUnit& u = mix.fx[static_cast<size_t>(unit)];
  const double beats = stepBeats(u.beats, step);
  if (beats == u.beats) {
    flash(tr("fx_at_limit", {{"n", nth(unit)}, {"limit", std::string(tr(step > 0 ? "fx_limit_max" : "fx_limit_min"))}}));
    return;
  }
  mix.setFxBeats(u, beats);
  flash(tr("fx_duration", {{"u", nth(unit)}, {"val", beatsText(beats)}}));
}

void App::nextFxLevel(int unit) {
  FxUnit& u = mix.fx[static_cast<size_t>(unit)];
  mix.setFxLevel(u, u.level >= 0.999 ? 0 : std::min(1.0, std::floor(u.level * 4 + 1.001) / 4));
}

void App::toggleFx(int unit) {
  FxUnit& u = mix.fx[static_cast<size_t>(unit)];
  mix.setFxOn(u, !u.enabled);
  const std::string decks = deckList(mix.fxAssign[unit], " + ");
  if (u.enabled) flash(tr("fx_enabled_on_decks", {{"u", nth(unit)}, {"decks", decks.empty() ? "—" : decks}}) + (u.level > 0 ? "" : " " + std::string(tr("fx_on_raise_hint"))));
}

void App::assignFx(int unit, int d) {
  mix.fxAssign[unit][d] = !mix.fxAssign[unit][d];
  mix.updateFxSends();
}

// ---- effect of the master ----------------------------------------------------------------

void App::setMasterFxType(om::FxType t) {
  mix.setFx(mix.masterFx, t);
  flash(tr("fx_master_effect_status", {{"name", std::string(om::fxTypeName(t))}}));
}

void App::nextMasterFxBeats(int step) {
  double beats = stepBeats(mix.masterFx.beats, step);
  if (beats == mix.masterFx.beats) beats = step > 0 ? kFxBeats[0] : std::end(kFxBeats)[-1];  // round again
  mix.setFxBeats(mix.masterFx, beats);
  flash(tr("fx_master_duration", {{"val", beatsText(beats)}}));
}

void App::nextMasterFxLevel() {
  const double level = mix.masterFx.level;
  mix.setFxLevel(mix.masterFx, level >= 0.999 ? 0 : std::min(1.0, std::floor(level * 4 + 1.001) / 4));
}

void App::toggleMasterFx() {
  mix.setFxOn(mix.masterFx, !mix.masterFx.enabled);
  const char* const state = !mix.masterFx.enabled ? "fx_master_off" : mix.masterFx.level > 0 ? "fx_master_on" : "fx_master_on_raise";
  flash(tr("fx_master_status", {{"state", std::string(tr(state))}}));
}

}  // namespace omapp
