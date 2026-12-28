// Tracks come back paused where they were, with their tempo, key, cue and sync;
// the effects come back silent.
#include "view/session.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "view/app.h"

namespace omapp {

namespace {

constexpr double kEvery = 2;  // s

// A number of the file, within its bounds; an absent one changes nothing.
template <class Set>
void number(const Json& j, double lo, double hi, Set set) {
  if (j.isNumber()) set(std::clamp(j.asNumber(0), lo, hi));
}

Json rounded(double v) { return Json::number(std::round(v * 1e4) / 1e4); }

}  // namespace

void Session::start() {
  at_ = app_.now() + kEvery;
  wanted_ = app_.settings.json("session");
  if (!app_.settings.flag("restoreSession", false) || wanted_["v"].asNumber(0) != 1) {
    ready_ = true;
    return;
  }
  restoring_ = true;
  mixer();
  next(0);
}

void Session::update() {
  if (!ready_ || app_.now() < at_) return;
  at_ = app_.now() + kEvery;
  if (app_.settings.flag("restoreSession", false)) save();  // no use of the disk otherwise
}

void Session::stop() {
  *alive_ = false;
  if (std::exchange(ready_, false)) save();
}

void Session::save() {
  Json j = capture();
  std::string text = om::json::stringify(j);
  if (text == last_) return;
  last_ = std::move(text);
  app_.settings.set("session", std::move(j));
}

Json Session::capture() const {
  Json decks = Json::array();
  for (int d = 0; d < kDecks; d++) {
    const Deck& k = app_.deck(d);
    const TrackPtr& t = app_.at(d).track;
    const bool there = k.loaded && t;
    Json eq = Json::object();
    eq.set("low", rounded(k.eqLow));
    eq.set("mid", rounded(k.eqMid));
    eq.set("high", rounded(k.eqHigh));
    Json j = Json::object();
    j.set("track", there ? trackJson(*t) : Json::null());
    j.set("pos", rounded(there ? std::max(0.0, k.currentTime()) : 0));
    j.set("cue", rounded(there ? k.cuePoint : 0));
    // Without what the sync adds or takes away for a moment.
    j.set("tempo", Json::number(k.synced && isSet(k.syncBase) ? k.syncBase : k.baseTempo()));
    j.set("key", Json::number(k.keyShift));
    j.set("synced", Json::boolean(k.synced));
    j.set("vol", rounded(k.volume));
    j.set("eq", std::move(eq));
    j.set("trim", rounded(k.trim));
    j.set("filter", rounded(k.color));
    decks.push(std::move(j));
  }
  const Mix& mix = app_.mix;
  Json fx = Json::array(), assign = Json::array();
  for (size_t i = 0; i < mix.fx.size(); i++) {
    Json unit = Json::object();
    unit.set("type", Json::string(om::fxTypeName(mix.fx[i].type)));
    unit.set("beats", Json::number(mix.fx[i].beats));
    fx.push(std::move(unit));
    Json row = Json::array();
    for (int d = 0; d < kDecks; d++) row.push(Json::boolean(mix.fxAssign[i][d]));
    assign.push(std::move(row));
  }
  Json color = Json::object();
  color.set("type", Json::string(om::colorTypeName(mix.colorType)));
  color.set("on", Json::boolean(mix.colorOn));
  Json j = Json::object();
  j.set("v", Json::number(1));
  j.set("decks", std::move(decks));
  j.set("xf", rounded(mix.crossfader));
  j.set("mvol", rounded(mix.masterVolume));
  j.set("mfilter", rounded(mix.masterFilter));
  j.set("masterIdx", Json::number(mix.masterIdx));
  j.set("color", std::move(color));
  j.set("fx", std::move(fx));
  j.set("fxAssign", std::move(assign));
  return j;
}

void Session::mixer() {
  Mix& mix = app_.mix;
  const Json& decks = wanted_["decks"];
  for (int d = 0; d < kDecks; d++) {
    const Json& j = decks.at(static_cast<size_t>(d));
    Deck& k = app_.deck(d);
    number(j["vol"], 0, 1, [&](double v) { k.setVolume(v); });
    number(j["trim"], -1, 1, [&](double v) { k.setTrim(v); });
    number(j["eq"]["low"], -1, 1, [&](double v) { k.setEq(om::EqBand::Low, v); });
    number(j["eq"]["mid"], -1, 1, [&](double v) { k.setEq(om::EqBand::Mid, v); });
    number(j["eq"]["high"], -1, 1, [&](double v) { k.setEq(om::EqBand::High, v); });
    number(j["filter"], -1, 1, [&](double v) { k.setColor(v); });
  }
  number(wanted_["xf"], 0, 1, [&](double v) { mix.setCrossfader(v); });
  number(wanted_["mvol"], 0, 1, [&](double v) { mix.setMasterVolume(v); });
  number(wanted_["mfilter"], -1, 1, [&](double v) { mix.setMasterFilter(v); });
  const Json& color = wanted_["color"];
  if (om::ColorType type{}; om::colorTypeFromName(color["type"].asString().c_str(), type)) mix.setColorType(type);
  if (color["on"].isBool()) mix.setColorOn(color["on"].asBool());
  number(wanted_["masterIdx"], -1, kDecks - 1, [&](double v) {
    if (const int d = static_cast<int>(v); d >= 0 && d != mix.masterIdx) mix.toggleMaster(d);
  });
  const Json &fx = wanted_["fx"], &assign = wanted_["fxAssign"];
  for (size_t i = 0; i < mix.fx.size(); i++) {
    if (om::FxType type{}; om::fxTypeFromName(fx.at(i)["type"].asString().c_str(), type)) mix.setFx(mix.fx[i], type);
    number(fx.at(i)["beats"], 0.0625, 32, [&](double v) { mix.setFxBeats(mix.fx[i], v); });
    for (int d = 0; d < kDecks; d++) {
      if (const Json& on = assign.at(i).at(static_cast<size_t>(d)); on.isBool()) mix.fxAssign[i][d] = on.asBool();
    }
  }
  mix.updateFxSends();
}

// One track after the other, paused where it was.
void Session::next(int d) {
  const Json& decks = wanted_["decks"];
  for (; d < kDecks; d++) {
    if (app_.at(d).track || app_.at(d).coming) continue;  // the DJ was faster
    const TrackPtr t = trackOfJson(decks.at(static_cast<size_t>(d))["track"]);
    if (!t) continue;
    app_.restore(d, t, [this, alive = alive_, d](bool ok) {
      if (!*alive) return;
      if (ok) place(d);
      app_.main.post([this, alive, d] {
        if (*alive) next(d + 1);
      });
    });
    return;
  }
  restoring_ = false;
  ready_ = true;
  at_ = app_.now() + kEvery;
  if (back_ > 0) app_.flash(tr("session_restored", {{"n", back_}}));
}

void Session::place(int d) {
  const Json& j = wanted_["decks"].at(static_cast<size_t>(d));
  Deck& k = app_.deck(d);
  if (const double tempo = j["tempo"].asNumber(0); tempo > 0) k.setTempo(std::clamp(tempo, 0.25, 4.0));
  number(j["key"], -12, 12, [&](double v) { k.setKey(static_cast<int>(std::lround(v))); });
  number(j["cue"], 0, k.duration, [&](double v) { k.setCuePoint(v); });
  number(j["pos"], 0, k.duration, [&](double v) { k.seek(v); });
  if (j["synced"].asBool(false)) k.setSynced(true);
  back_++;
}

}  // namespace omapp
