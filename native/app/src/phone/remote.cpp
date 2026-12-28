#include "phone/remote.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include "cloud/soundcloud.h"
#include "control/controllers.h"
#include "om/waveform.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr int kWaveRate = 24;

double number(const om::json::Value& value) {
  if (value.isNumber()) return value.asNumber(0);
  if (value.isBool()) return value.asBool() ? 1 : 0;
  if (value.isNull()) return 0;
  if (!value.isString()) return std::numeric_limits<double>::quiet_NaN();
  const std::string& text = value.asString();
  const size_t first = text.find_first_not_of(" \t\r\n\f\v");
  if (first == std::string::npos) return 0;
  const size_t last = text.find_last_not_of(" \t\r\n\f\v");
  const std::string cut = text.substr(first, last - first + 1);
  char* end = nullptr;
  const double out = std::strtod(cut.c_str(), &end);
  return end == cut.c_str() + cut.size() ? out : std::numeric_limits<double>::quiet_NaN();
}

double finite(double value, double fallback = 0) { return std::isfinite(value) ? value : fallback; }

void member(std::string& out, const char* name, double value) {
  out += ",\"";
  out += name;
  out += "\":";
  om::json::appendNumber(out, value);
}

void member(std::string& out, const char* name, bool value) {
  out += ",\"";
  out += name;
  out += value ? "\":true" : "\":false";
}

void member(std::string& out, const char* name, const std::string& value) {
  out += ",\"";
  out += name;
  out += "\":";
  om::json::appendQuoted(out, value);
}

float half(uint16_t value) {
  const unsigned exponent = (value >> 10) & 31, mantissa = value & 1023;
  if (!exponent) return std::ldexp(static_cast<float>(mantissa), -24);
  if (exponent == 31) return 0;  // the bands are levels; a damaged non-finite is silent
  return std::ldexp(static_cast<float>(1024 + mantissa), static_cast<int>(exponent) - 25);
}

void hashText(uint64_t& hash, std::string_view text) {
  for (const unsigned char c : text) hash = (hash ^ c) * 1099511628211ull;
}

}  // namespace

Remote::Remote(App& app) : app_(app) {}

std::string Remote::waveJson(const WaveData& wave, uint64_t stamp) {
  const double duration = finite(wave.duration);
  const size_t n = static_cast<size_t>(std::max(1.0, std::round(duration * kWaveRate)));
  std::array<std::string, 3> bands;
  if (!wave.bandLevels.empty() && wave.bandsPerSecond > 0) {
    const WaveData::Level level = wave.bandLevels.front();
    for (int band = 0; band < 3; band++) {
      std::string& out = bands[static_cast<size_t>(band)];
      out.reserve(n * 4);
      out += '[';
      for (size_t k = 0; k < n; k++) {
        const size_t a = static_cast<size_t>((static_cast<double>(k) / kWaveRate) * wave.bandsPerSecond);
        const size_t end = std::min<size_t>(level.count, std::max(a + 1, static_cast<size_t>((static_cast<double>(k + 1) / kWaveRate) * wave.bandsPerSecond)));
        float loudest = 0;
        for (size_t j = a; j < end; j++) {
          const size_t at = (static_cast<size_t>(level.first) + j) * 4 + static_cast<size_t>(band);
          if (at < wave.bands.size()) loudest = std::max(loudest, half(wave.bands[at]));
        }
        if (k) out += ',';
        out += std::to_string(std::min(255l, std::lround(loudest * 255)));
      }
      out += ']';
    }
  } else {
    bands.fill(std::string(n > 0 ? "[0]" : "[]"));
  }
  std::string out = "{\"stamp\":";
  om::json::appendNumber(out, static_cast<double>(stamp));
  out += ",\"rate\":24,\"duration\":";
  om::json::appendNumber(out, duration);
  out += ",\"low\":" + bands[0] + ",\"mid\":" + bands[1] + ",\"high\":" + bands[2] + "}";
  return out;
}

void Remote::refreshWaves() {
  for (int d = 0; d < kDecks; d++) {
    const std::shared_ptr<const WaveData>& current = app_.deck(d).wave;
    WaveCache& cache = waves_[static_cast<size_t>(d)];
    if (current == cache.source) continue;
    cache.source = current;
    cache.stamp++;
    // Between two tracks there is none: the phone must not keep the previous one.
    cache.json = current ? waveJson(*current, cache.stamp) : "{\"stamp\":" + std::to_string(cache.stamp) + "}";
  }
}

void Remote::refreshList() {
  if (!app_.browser) return;
  const std::vector<TrackPtr>& rows = app_.browser->rows();
  uint64_t hash = 1469598103934665603ull;
  hash = (hash ^ app_.library.revision()) * 1099511628211ull;
  hash = (hash ^ rows.size()) * 1099511628211ull;
  hash = (hash ^ static_cast<uint64_t>(app_.browser->mode())) * 1099511628211ull;
  const bool soundCloud = app_.browser->mode() == Browser::Mode::SoundCloud;
  std::string title(tr("library_label"));
  if (soundCloud) title = app_.soundCloud && !app_.soundCloud->title().empty() ? app_.soundCloud->title() : "SoundCloud";
  hashText(hash, title);
  const size_t count = std::min<size_t>(rows.size(), 400);
  for (size_t i = 0; i < count; i++) {
    const TrackPtr& track = rows[i];
    if (!track) continue;
    hashText(hash, track->key);
    hashText(hash, track->name);
    hash = (hash ^ static_cast<uint64_t>(track->kind)) * 1099511628211ull;
    const double bpm = app_.library.bpmOf(*track);
    uint64_t bits = 0;
    static_assert(sizeof bits == sizeof bpm);
    std::memcpy(&bits, &bpm, sizeof bits);
    hash = (hash ^ bits) * 1099511628211ull;
  }
  if (hash == listHash_) return;
  listHash_ = hash;
  libraryStamp_++;

  auto served = std::make_shared<ServedList>();
  served->stamp = libraryStamp_;
  served->rows.assign(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(count));
  const char* mode = app_.browser->mode() == Browser::Mode::History ? "hist" : soundCloud ? "sc" : app_.browser->mode() == Browser::Mode::Playlists ? "playlists" : "files";
  std::string items = "[", guest = "[";
  bool firstGuest = true;
  for (size_t i = 0; i < count; i++) {
    const TrackPtr& track = rows[i];
    if (i) items += ',';
    items += "{\"name\":";
    om::json::appendQuoted(items, track ? track->name : std::string());
    const double bpm = track ? app_.library.bpmOf(*track) : 0;
    items += ",\"bpm\":";
    if (bpm > 0 && std::isfinite(bpm)) om::json::appendNumber(items, std::round(bpm * 10) / 10);
    else items += "null";
    items += ",\"pl\":";
    items += track && track->playable() ? "false" : "true";
    items += '}';
    if (track && track->playable()) {
      if (!firstGuest) guest += ',';
      firstGuest = false;
      guest += "{\"name\":";
      om::json::appendQuoted(guest, track->name);
      guest += ",\"bpm\":";
      if (bpm > 0 && std::isfinite(bpm)) om::json::appendNumber(guest, std::round(bpm * 10) / 10);
      else guest += "null";
      guest += '}';
    }
  }
  items += ']';
  guest += ']';
  libraryJson_ = "{\"stamp\":" + std::to_string(libraryStamp_) + ",\"mode\":";
  om::json::appendQuoted(libraryJson_, mode);
  libraryJson_ += ",\"title\":";
  om::json::appendQuoted(libraryJson_, title);
  libraryJson_ += ",\"items\":" + items + "}";
  if (app_.browser->mode() != Browser::Mode::History) {
    // The guests never inherit the DJ's play history.
    guestJson_ = "{\"stamp\":" + std::to_string(libraryStamp_) + ",\"items\":" + guest + "}";
  }
  while (served_.size() >= 64) served_.pop_front();
  served_.push_back(std::move(served));
}

void Remote::command(const om::json::Value& body, const std::string& address) {
  if (!body.isObject()) return;
  const double rawDeck = body.has("deck") && !body["deck"].isNull() ? number(body["deck"]) : 0;
  if (!std::isfinite(rawDeck) || rawDeck != std::floor(rawDeck) || rawDeck < 0 || rawDeck >= kDecks) return;
  const int d = static_cast<int>(rawDeck);
  const std::string& action = body["action"].asString();
  const double value = number(body["value"]);
  const bool needsValue = action == "vol" || action == "filter" || action == "jump" || action == "hotcue" || action == "pad" || action == "tempo" ||
                          action == "trim" || action == "eq" || action == "load" || action == "mbpm" || action == "mvol" || action == "xf";
  if (needsValue && (!body.has("value") || body["value"].isNull() || (body["value"].isString() && body["value"].asString().empty()) || !std::isfinite(value))) return;
  const std::string& band = body["band"].asString();
  if (action == "eq" && band != "high" && band != "mid" && band != "low") return;
  Deck& deck = app_.deck(d);
  if (action == "play") app_.play(d);
  else if (action == "cue") deck.cue();
  else if (action == "sync") {
    if (deck.synced) {
      deck.setSynced(false);
      deck.clearSyncBase();
      app_.flash(tr("deck_sync_off_flash", {{"n", d + 1}}));
    } else {
      app_.sync(d);
    }
  } else if (action == "vol") deck.setVolume(value);
  else if (action == "filter") deck.setColor(std::clamp(value, -1.0, 1.0));
  else if (action == "bass") {
    app_.controllers->gamepadDeck().bassTo(d);
    app_.flash(tr("bass_routed_remote", {{"n", d + 1}}));
  } else if (action == "jump") app_.jump(d, value);
  else if (action == "hotcue" || action == "pad") {
    if (value != std::floor(value) || value < 0 || value >= kPads) return;
    if (action == "hotcue") {
      app_.padPress(d, static_cast<int>(value), PadMode::Cue);
      return;
    }
    const std::string& mode = body["mode"].asString();
    const PadMode padMode = mode == "loop" ? PadMode::Loop : mode == "jump" ? PadMode::Jump : PadMode::Cue;
    app_.padPress(d, static_cast<int>(value), padMode);
  } else if (action == "loopin") app_.loopIn(d);
  else if (action == "loopout") app_.loopOut(d);
  else if (action == "tempo") app_.setTempo(d, std::clamp(value, 0.5, 1.6));
  else if (action == "trim") deck.setTrim(std::clamp(value, -1.0, 1.0));
  else if (action == "eq") deck.setEq(band == "high" ? om::EqBand::High : band == "mid" ? om::EqBand::Mid : om::EqBand::Low, std::clamp(value, -1.0, 1.0));
  else if (action == "load") {
    if (value != std::floor(value) || value < 0 || value > 400) return;
    const size_t index = static_cast<size_t>(value);
    for (auto it = served_.rbegin(); it != served_.rend(); ++it) {
      if ((*it)->address != address) continue;
      if (index < (*it)->rows.size() && (*it)->rows[index] && (*it)->rows[index]->playable()) app_.load(d, (*it)->rows[index]);
      return;
    }
  } else if (action == "mbpm") {
    if (value < static_cast<double>((std::numeric_limits<int>::min)()) || value > static_cast<double>((std::numeric_limits<int>::max)())) return;
    app_.nudgeMasterBpm(static_cast<int>(value));
  }
  else if (action == "mvol") app_.mix.setMasterVolume(value);
  else if (action == "xf") app_.mix.setCrossfader(value);
}

std::string Remote::state() {
  refreshWaves();
  refreshList();
  std::string out = "{\"deckCount\":" + std::to_string(app_.deckCount) + ",\"mbpm\":";
  const double masterBpm = app_.masterBpm();
  om::json::appendQuoted(out, masterBpm > 0 && std::isfinite(masterBpm) ? fixed(masterBpm, 1) : "—");
  member(out, "mvol", finite(app_.mix.masterVolume, 0.9));
  member(out, "xf", finite(app_.mix.crossfader, 0.5));
  member(out, "libStamp", static_cast<double>(libraryStamp_));
  out += ",\"decks\":[";
  for (int d = 0; d < kDecks; d++) {
    const Deck& deck = app_.deck(d);
    if (d) out += ',';
    out += "{\"title\":";
    om::json::appendQuoted(out, app_.at(d).track ? app_.at(d).track->name : "—");
    member(out, "playing", deck.playing);
    member(out, "synced", deck.synced);
    member(out, "master", d == app_.mix.master());
    const double bpm = deck.bpm() * app_.cleanTempo(d);
    member(out, "bpm", bpm > 0 && std::isfinite(bpm) ? fixed(bpm, 1) : "--");
    member(out, "bpmRaw", finite(deck.bpm()));
    member(out, "beatOffset", isSet(deck.grid.beatOffset) ? finite(deck.grid.beatOffset) : 0);
    member(out, "t", finite(deck.currentTime()));
    member(out, "dur", finite(deck.duration));
    member(out, "tempo", finite(deck.tempo, 1) == 0 ? 1 : finite(deck.tempo, 1));
    member(out, "vol", finite(deck.volume));
    member(out, "filter", finite(deck.color));
    member(out, "trim", finite(deck.trim));
    member(out, "eqh", finite(deck.eqHigh));
    member(out, "eqm", finite(deck.eqMid));
    member(out, "eql", finite(deck.eqLow));
    member(out, "bassKilled", deck.eqLow <= -0.9);
    member(out, "wstamp", static_cast<double>(waves_[static_cast<size_t>(d)].stamp));
    member(out, "loopOn", deck.looping);
    member(out, "loopBeats", isSet(deck.loopBeats) ? finite(deck.loopBeats) : 0);
    member(out, "loopStart", deck.looping ? finite(deck.loopStart) : 0);
    member(out, "loopEnd", deck.looping ? finite(deck.loopEnd) : 0);
    out += ",\"cues\":[";
    for (int i = 0; i < 8; i++) {
      if (i) out += ',';
      out += isSet(deck.hotCues[static_cast<size_t>(i)]) ? "true" : "false";
    }
    out += "]}";
  }
  return out + "]}";
}

const std::string& Remote::wave(int deck) const {
  static const std::string empty = "{\"stamp\":0}";
  return deck >= 0 && deck < kDecks ? waves_[static_cast<size_t>(deck)].json : empty;
}

const std::string& Remote::library(const std::string& address) {
  const uint64_t before = libraryStamp_;
  refreshList();
  if (!served_.empty() && libraryStamp_ == before) {
    for (auto it = served_.rbegin(); it != served_.rend(); ++it) {
      if ((*it)->address == address && (*it)->stamp == libraryStamp_) return libraryJson_;
    }
  }
  if (!served_.empty() && served_.back()->stamp == libraryStamp_) {
    auto copy = std::make_shared<ServedList>(*served_.back());
    copy->address = address;
    while (served_.size() >= 64) served_.pop_front();
    served_.push_back(std::move(copy));
  }
  return libraryJson_;
}

const std::string& Remote::guestLibrary() {
  refreshList();
  return guestJson_;
}

}  // namespace omapp
