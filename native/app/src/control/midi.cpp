// Port of src/js/midi.js. Times are seconds on the caller's steady clock.
#include "control/midi.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <utility>

#include "model/text.h"

namespace omapp {
namespace {

constexpr MidiActionDescriptor kDeckActions[] = {
    {"play", "Play / Pause", nullptr},
    {"cue", nullptr, "midi_action_cue"},
    {"sync", "SYNC", nullptr},
    {"master", "MASTER", nullptr},
    {"grid", nullptr, "midi_action_grid"},
    {"load", nullptr, "midi_action_load"},
    {"volume", nullptr, "midi_action_volume"},
    {"trim", "TRIM", nullptr},
    {"eqHigh", nullptr, "midi_action_eq_high"},
    {"eqMid", nullptr, "midi_action_eq_mid"},
    {"eqLow", nullptr, "midi_action_eq_low"},
    {"filter", "FILTER (color)", nullptr},
    {"tempo", nullptr, "midi_action_tempo"},
    {"jog", nullptr, "midi_action_jog"},
    {"jogBend", nullptr, "midi_action_jog_bend"},
    {"jogTouch", nullptr, "midi_action_jog_touch"},
    {"padHotcue", nullptr, "midi_action_pad_mode", "HOT CUE"},
    {"padJump", nullptr, "midi_action_pad_mode", "BEAT JUMP"},
    {"padLoop", nullptr, "midi_action_pad_mode", "LOOP"},
    {"padKey", nullptr, "midi_action_pad_mode", "KEY"},
    {"padFx", nullptr, "midi_action_pad_mode", "PAD FX"},
    {"padSmp", nullptr, "midi_action_pad_mode", "SAMPLER"},
    {"pad1", "Pad 1", nullptr}, {"pad2", "Pad 2", nullptr}, {"pad3", "Pad 3", nullptr}, {"pad4", "Pad 4", nullptr},
    {"pad5", "Pad 5", nullptr}, {"pad6", "Pad 6", nullptr}, {"pad7", "Pad 7", nullptr}, {"pad8", "Pad 8", nullptr},
    {"loopIn", nullptr, "midi_action_loop_in"},
    {"loopOut", nullptr, "midi_action_loop_out"},
    {"reloop", "RELOOP / EXIT", nullptr},
    {"fxOn", nullptr, "midi_action_fx_on"},
    {"keyUp", nullptr, "midi_action_key_up"},
    {"keyDn", nullptr, "midi_action_key_dn"},
    {"select", nullptr, "midi_action_select"},
};

constexpr MidiActionDescriptor kGlobalActions[] = {
    {"crossfader", "Crossfader", nullptr},
    {"browse", nullptr, "midi_action_browse"},
    {"browsePush", nullptr, "midi_action_browse_push"},
    {"browseBack", nullptr, "midi_action_browse_back"},
    {"viewToggle", nullptr, "midi_action_view_toggle"},
    {"masterVol", nullptr, "midi_action_master_vol"},
    {"masterFilter", nullptr, "midi_action_master_filter"},
    {"fxLevel", nullptr, "midi_action_fx_level"},
    {"fxBeatsDn", nullptr, "midi_action_fx_beats_dn"},
    {"fxBeatsUp", nullptr, "midi_action_fx_beats_up"},
    {"selectMaster", nullptr, "midi_action_select_master"},
    {"bpmUp", nullptr, "midi_action_bpm_up"},
    {"bpmDn", nullptr, "midi_action_bpm_dn"},
};

constexpr uint8_t kKeepAlive[] = {0xF0, 0x00, 0x40, 0x05, 0x00, 0x00, 0x04, 0x05, 0x00, 0x50, 0x02, 0xF7};

}  // namespace

std::span<const MidiActionDescriptor> midiDeckActions() { return kDeckActions; }
std::span<const MidiActionDescriptor> midiGlobalActions() { return kGlobalActions; }

std::string midiActionLabel(const MidiActionDescriptor& action) {
  if (!action.labelKey) return action.label;
  if (action.mode) return tr(action.labelKey, {{"mode", action.mode}});
  return std::string(tr(action.labelKey));
}

MidiManager::MidiManager(Settings& settings, Send send) : settings_(settings), send_(std::move(send)) {
  activity_.fill(-1000);
  noteLeds_.fill(-1);
  ccLeds_.fill(-1);
  vuValues_.fill(-1);
  vuAt_.fill(-1000);
}

MidiManager::MidiManager(Settings& settings, MidiActions& actions, Send send) : settings_(settings), actions_(&actions), send_(std::move(send)) {
  activity_.fill(-1000);
  noteLeds_.fill(-1);
  ccLeds_.fill(-1);
  vuValues_.fill(-1);
  vuAt_.fill(-1000);
}

uint32_t MidiManager::key(uint8_t type, int channel, int data1) {
  return (static_cast<uint32_t>(type) << 16) | (static_cast<uint32_t>(channel & 15) << 8) | static_cast<uint32_t>(data1 & 127);
}

std::string MidiManager::keyText(uint32_t value) {
  char text[48];
  std::snprintf(text, sizeof text, "%u:%u:%u", value >> 16, (value >> 8) & 15, value & 127);
  return text;
}

bool MidiManager::parseKey(std::string_view text, uint32_t& value) {
  unsigned part[3]{};
  size_t at = 0;
  for (int n = 0; n < 3; n++) {
    const size_t colon = text.find(':', at);
    if ((n < 2 && colon == std::string_view::npos) || (n == 2 && colon != std::string_view::npos)) return false;
    const std::string_view piece = text.substr(at, colon == std::string_view::npos ? text.size() - at : colon - at);
    const char* const first = piece.data();
    const char* const last = first + piece.size();
    const auto result = std::from_chars(first, last, part[n]);
    if (result.ec != std::errc{} || result.ptr != last) return false;
    at = colon == std::string_view::npos ? text.size() : colon + 1;
  }
  if (part[0] != 0x90 && part[0] != 0xb0 && part[0] != 0xe0) return false;
  if (part[1] > 15 || part[2] > 127) return false;
  value = key(static_cast<uint8_t>(part[0]), static_cast<int>(part[1]), static_cast<int>(part[2]));
  return true;
}

bool MidiManager::absoluteAction(std::string_view action) {
  static constexpr std::string_view names[] = {"volume", "trim", "eqHigh", "eqMid", "eqLow", "filter",
                                               "tempo", "crossfader", "masterVol", "masterFilter", "fxLevel"};
  return std::find(std::begin(names), std::end(names), action) != std::end(names);
}

bool MidiManager::relativeAction(std::string_view action) {
  return action == "jog" || action == "jogBend" || action == "browse" || action == "browseZoom";
}

bool MidiManager::pioneerName(std::string_view name) {
  std::string lower(name);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lower.find("ddj") != std::string::npos || lower.find("pioneer") != std::string::npos;
}

int MidiManager::activityIndex(uint32_t value) {
  const uint32_t type = value >> 16;
  const int group = type == 0x90 ? 0 : type == 0xb0 ? 1 : 2;
  return group * 16 * 128 + static_cast<int>((value >> 8) & 15) * 128 + static_cast<int>(value & 127);
}

void MidiManager::setDevice(std::string name) {
  if (name == device_) return;
  device_ = std::move(name);
  pioneer_ = pioneerName(device_);
  map_.clear();
  order_.clear();
  if (!device_.empty()) loadMap();
}

void MidiManager::setOutputsAvailable(bool available, double now) {
  if (available == outputs_) return;
  outputs_ = available;
  clearFeedbackCaches();
  nextKeepAlive_ = now;
}

void MidiManager::loadMap() {
  const Json& saved = settings_.json("midi:" + device_);
  const double version = saved.isObject() ? saved["__v"].asNumber(0) : 0;
  if ((version == kPresetVersion || version == 45) && saved["map"].isObject()) {
    const Json& mappings = saved["map"];
    const auto& keys = mappings.keys();
    for (size_t i = 0; i < keys.size(); i++) {
      uint32_t value = 0;
      const Json& binding = mappings[keys[i]];  // at() only reads arrays
      if (!parseKey(keys[i], value) || !binding.isObject() || !binding["action"].isString()) continue;
      const std::string& action = binding["action"].asString();
      if (action.empty()) continue;
      if (!map_.count(value)) order_.push_back(value);
      map_[value] = {action, static_cast<int>(binding["deck"].asNumber(-1))};
    }
    // 45 did not know the FX selector: add it once, the learned controls stay.
    if (version == 45) {
      if (pioneer_) bindFxSelector();
      saveMap();
    }
  } else {
    if (pioneer_) useDdjPreset();
    saveMap();
  }
}

void MidiManager::saveMap() {
  if (device_.empty()) return;
  Json mappings = Json::object();
  for (const uint32_t value : order_) {
    const MidiBinding& binding = map_.at(value);
    Json item = Json::object();
    item.set("action", Json::string(binding.action));
    if (binding.deck < 0) item.set("deck", Json::null());
    else item.set("deck", Json::number(binding.deck));
    mappings.set(keyText(value), std::move(item));
  }
  Json saved = Json::object();
  saved.set("__v", Json::number(kPresetVersion));
  saved.set("map", std::move(mappings));
  settings_.set("midi:" + device_, std::move(saved));
}

void MidiManager::bind(uint8_t type, int channel, int data1, std::string action, int deck) {
  const uint32_t value = key(type, channel, data1);
  if (!map_.count(value)) order_.push_back(value);
  map_[value] = {std::move(action), deck};
}

// FX SELECT, recorded on the FLX6: six positions, notes 112-114 on channels 4 and 5.
// The LEVEL knob changes address with the position: CC 2, 4 or 6.
void MidiManager::bindFxSelector() {
  const auto add = [this](uint8_t type, int channel, int data1, const char* action, int deck) {
    if (!map_.count(key(type, channel, data1))) bind(type, channel, data1, action, deck);
  };
  for (const int channel : {4, 5}) {
    for (int n = 0; n < 3; n++) add(0x90, channel, 112 + n, "fxSelect", (channel - 4) * 3 + n);
    for (const int cc : {4, 6}) add(0xb0, channel, cc, "fxLevel", -1);
  }
}

void MidiManager::useDdjPreset() {
  for (int d = 0; d < 4; d++) {
    // PLAY=11 and CUE=14: verified on the FLX6; they must never be merged.
    bind(0x90, d, 11, "play", d);
    bind(0x90, d, 14, "cue", d);
    bind(0x90, d, 12, "cue", d);
    bind(0x90, d, 88, "sync", d);
    bind(0x90, d, 16, "loopIn", d);
    bind(0x90, d, 17, "loopOut", d);
    bind(0x90, d, 77, "reloop", d);
    bind(0x90, d, 81, "loopHalf", d);
    bind(0x90, d, 83, "loopDouble", d);
    bind(0x90, d, 84, "cuePfl", d);
    bind(0xb0, d, 0, "tempo", d);
    bind(0xb0, d, 19, "volume", d);
    bind(0xb0, d, 4, "trim", d);
    bind(0xb0, d, 7, "eqHigh", d);
    bind(0xb0, d, 11, "eqMid", d);
    bind(0xb0, d, 15, "eqLow", d);
    // All top-surface dialects scratch; the side alone bends the tempo.
    bind(0xb0, d, 33, "jogBend", d);
    bind(0xb0, d, 34, "jog", d);
    bind(0xb0, d, 35, "jog", d);
    bind(0x90, d, 54, "jogTouch", d);
    bind(0xb0, 6, 23 + d, "filter", d);
  }
  for (const int channel : {4, 5}) {
    for (int n = 0; n < 3; n++) bind(0x90, channel, 71 + n, "fxSlot", (channel - 4) * 3 + n);
    // CC34 is a sawtooth fraction of CC2, not a second absolute control.
    bind(0xb0, channel, 2, "fxLevel", -1);
    bind(0x90, channel, 6, "fxBeatsDn", -1);
    bind(0x90, channel, 7, "fxBeatsUp", -1);
    bind(0x90, channel, 102, "fxPrev", -1);
    bind(0x90, channel, 107, "fxNext", -1);
  }
  for (const int channel : {4, 5}) {
    bind(0x90, channel, 28, "select", 0);
    bind(0x90, channel, 29, "select", 1);
    bind(0x90, channel, 31, "select", 3);
    bind(0x90, channel, 20, "selectMaster", -1);
    bind(0x90, channel, 30, "select", 2);
  }
  static constexpr int padChannels[4] = {7, 9, 11, 13};
  static constexpr int padBases[] = {0, 16, 32, 48, 96};
  for (int d = 0; d < 4; d++) {
    for (int p = 0; p < 8; p++) {
      for (const int base : padBases) {
        bind(0x90, padChannels[d], base + p, "pad" + std::to_string(p + 1), d);
        bind(0x90, padChannels[d] + 1, base + p, "padDel" + std::to_string(p + 1), d);
      }
    }
    bind(0x90, d, 63, "shift", d);
    bind(0x90, d, 72, "cueBack", d);
    bind(0x90, d, 71, "grid", d);
    bind(0x90, d, 92, "master", d);
    bind(0x90, d, 93, "master", d);
    bind(0x90, d, 27, "padHotcue", d);
    bind(0x90, d, 30, "padFx", d);
    bind(0x90, d, 107, "padFx", d);
    bind(0x90, d, 32, "padJump", d);
    bind(0x90, d, 34, "padSmp", d);
    bind(0x90, d, 109, "padLoop", d);
    bind(0x90, d, 105, "padKey", d);
    bind(0x90, d, 111, "padKey", d);
    bind(0x90, 6, 70 + d, "load", d);
  }
  bind(0xb0, 6, 8, "masterVol", -1);
  // The physical crossfader is always the truth, including re-declarations.
  bind(0xb0, 6, 31, "crossfader", -1);
  bind(0xb0, 6, 64, "browse", -1);
  bind(0xb0, 6, 100, "browseZoom", -1);
  bind(0x90, 6, 65, "browsePush", -1);
  bind(0x90, 6, 101, "browseBack", -1);
  bind(0x90, 6, 122, "viewToggle", -1);
  bindFxSelector();
}

void MidiManager::learn(std::string action, int deck) {
  cancelLearn();
  learning_ = true;
  learningAction_ = std::move(action);
  learningDeck_ = deck;
}

void MidiManager::cancelLearn() {
  learning_ = false;
  learningAction_.clear();
  learningDeck_ = -1;
}

std::string MidiManager::bindingFor(std::string_view action, int deck) const {
  for (const uint32_t value : order_) {
    const MidiBinding& binding = map_.at(value);
    if (binding.action == action && binding.deck == deck) return keyText(value);
  }
  return {};
}

void MidiManager::clearBinding(std::string_view action, int deck) {
  for (auto it = map_.begin(); it != map_.end();) {
    if (it->second.action == action && it->second.deck == deck) it = map_.erase(it);
    else ++it;
  }
  std::erase_if(order_, [this](uint32_t value) { return map_.count(value) == 0; });
  saveMap();
}

void MidiManager::sendRaw(const uint8_t* bytes, size_t count, double now) {
  if (!outputs_ || !send_) return;
  // Every output may make the deck re-declare its controls.
  keepAliveSentAt_ = now;
  send_(bytes, count);
}

void MidiManager::send(const uint8_t* bytes, size_t count, double now) {
  if (feedback) sendRaw(bytes, count, now);
}

void MidiManager::pushEcho(const uint8_t* bytes, double now) {
  if (echoCount_ == echoes_.size()) {
    echoFirst_ = (echoFirst_ + 1) % echoes_.size();
    echoCount_--;
  }
  const size_t at = (echoFirst_ + echoCount_) % echoes_.size();
  echoes_[at] = {bytes[0], bytes[1], now};
  echoCount_++;
}

bool MidiManager::isEcho(uint8_t status, uint8_t data1, double arrival, double now) {
  const double at = arrival > now - 1 && arrival <= now + 0.005 ? arrival : now;
  while (echoCount_ > 0) {
    const Echo& first = echoes_[echoFirst_];
    if (at - first.at <= 0.025) break;
    echoFirst_ = (echoFirst_ + 1) % echoes_.size();
    echoCount_--;
  }
  // A USB echo is quick. A 25 ms window cannot swallow a human re-press.
  for (size_t i = 0; i < echoCount_; i++) {
    const size_t atIndex = (echoFirst_ + i) % echoes_.size();
    const Echo& echo = echoes_[atIndex];
    if (echo.status != status || echo.data1 != data1 || echo.at > at + 0.001) continue;
    for (size_t j = i + 1; j < echoCount_; j++) {
      echoes_[(echoFirst_ + j - 1) % echoes_.size()] = echoes_[(echoFirst_ + j) % echoes_.size()];
    }
    echoCount_--;
    if (echoCount_ == 0) echoFirst_ = 0;
    return true;
  }
  return false;
}

bool MidiManager::suppressed(uint32_t value, double now) {
  double& last = activity_[static_cast<size_t>(activityIndex(value))];
  const double previous = last;
  last = now;
  if (now - keepAliveSentAt_ >= 0.08) return false;
  // A continuous gesture is real and passes through the whole window.
  return now - previous >= 0.3;
}

void MidiManager::tick(double now) {
  if (!outputs_ || now < nextKeepAlive_) return;
  nextKeepAlive_ = now + 0.5;
  sendRaw(kKeepAlive, sizeof kKeepAlive, now);
}

void MidiManager::message(const uint8_t* bytes, size_t count, double arrival, double now) {
  if (!bytes || count < 2) return;
  const uint8_t status = bytes[0];
  const uint8_t data1 = bytes[1];
  const uint8_t data2 = count > 2 ? bytes[2] : 0;
  const uint8_t type = status & 0xf0;
  const int channel = status & 15;
  if (type != 0x90 && type != 0x80 && type != 0xb0 && type != 0xe0) return;
  if ((type == 0x90 || type == 0x80) && isEcho(status, data1, arrival, now)) return;

  const uint8_t normalized = type == 0x80 ? static_cast<uint8_t>(0x90) : type;
  const uint32_t value = key(normalized, channel, type == 0xe0 ? 0 : data1);
  if (learning_) {
    if (type == 0x80 || (type == 0x90 && data2 == 0)) return;
    clearBinding(learningAction_, learningDeck_);
    if (!map_.count(value)) order_.push_back(value);
    map_[value] = {learningAction_, learningDeck_};
    const std::string action = learningAction_;
    const int deck = learningDeck_;
    const std::string learned = keyText(value);
    learning_ = false;
    learningAction_.clear();
    saveMap();
    if (onLearned) onLearned(action, deck, learned);
    return;
  }

  const auto found = map_.find(value);
  if (found == map_.end()) return;
  const MidiBinding& binding = found->second;
  const std::string_view action = binding.action;
  if (type == 0xe0) {
    if (absoluteAction(action)) actions_->midiAbsolute(action, binding.deck, (static_cast<int>(data2) * 128 + data1) / 16383.0);
    return;
  }
  if (type == 0xb0) {
    if (absoluteAction(action)) {
      if (!suppressed(value, now)) actions_->midiAbsolute(action, binding.deck, data2 / 127.0);
    } else if (relativeAction(action)) {
      if (suppressed(value, now)) return;
      // Jogs are centred on 64; the browser uses two's complement.
      const int delta = action.starts_with("jog") ? static_cast<int>(data2) - 64 : data2 < 64 ? data2 : static_cast<int>(data2) - 128;
      // One tick is one tick in vinyl and non-vinyl mode, on both platters.
      actions_->midiRelative(action, binding.deck, delta, data1);
    } else {
      actions_->midiPress(action, binding.deck, data2 > 0);
    }
    return;
  }
  actions_->midiPress(action, binding.deck, type == 0x90 && data2 > 0);
}

void MidiManager::setLed(int channel, int note, bool on, double now) {
  if (channel < 0 || channel >= 16 || note < 0 || note >= 128) return;
  int8_t& cached = noteLeds_[static_cast<size_t>(channel * 128 + note)];
  const int8_t wanted = on ? 1 : 0;
  if (cached == wanted) return;
  cached = wanted;
  const uint8_t bytes[] = {static_cast<uint8_t>(0x90 | channel), static_cast<uint8_t>(note), static_cast<uint8_t>(on ? 0x7f : 0)};
  pushEcho(bytes, now);
  sendRaw(bytes, sizeof bytes, now);
}

void MidiManager::sendLedRaw(int channel, int note, bool on, double now) {
  if (channel < 0 || channel >= 16 || note < 0 || note >= 128) return;
  const uint8_t bytes[] = {static_cast<uint8_t>(0x90 | channel), static_cast<uint8_t>(note), static_cast<uint8_t>(on ? 0x7f : 0)};
  pushEcho(bytes, now);
  sendRaw(bytes, sizeof bytes, now);
}

void MidiManager::setLedCC(int channel, int cc, bool on, double now) {
  if (channel < 0 || channel >= 16 || cc < 0 || cc >= 128) return;
  int8_t& cached = ccLeds_[static_cast<size_t>(channel * 128 + cc)];
  const int8_t wanted = on ? 1 : 0;
  if (cached == wanted) return;
  cached = wanted;
  const uint8_t bytes[] = {static_cast<uint8_t>(0xb0 | channel), static_cast<uint8_t>(cc), static_cast<uint8_t>(on ? 0x7f : 0)};
  sendRaw(bytes, sizeof bytes, now);
}

void MidiManager::setVu(int channel, double value, double now) {
  if (channel < 0 || channel >= 16 || now - vuAt_[static_cast<size_t>(channel)] < 0.2) return;
  const int v = std::clamp(static_cast<int>(std::lround(std::clamp(value, 0.0, 1.0) * 127)), 0, 127);
  const int previous = vuValues_[static_cast<size_t>(channel)];
  if (previous >= 0 && std::abs(previous - v) < 6 && v != 0 && v != 127) return;
  vuAt_[static_cast<size_t>(channel)] = now;
  vuValues_[static_cast<size_t>(channel)] = v;
  const uint8_t bytes[] = {static_cast<uint8_t>(0xb0 | channel), 2, static_cast<uint8_t>(v)};
  sendRaw(bytes, sizeof bytes, now);
}

void MidiManager::allLedsOff(double now) {
  for (int channel = 0; channel < 16; channel++) {
    for (int note = 0; note < 128; note++) {
      if (noteLeds_[static_cast<size_t>(channel * 128 + note)] == 1) setLed(channel, note, false, now);
      if (ccLeds_[static_cast<size_t>(channel * 128 + note)] == 1) setLedCC(channel, note, false, now);
    }
  }
  for (const int channel : {4, 5}) {
    for (const int note : {71, 72, 73}) sendLedRaw(channel, note, false, now);
  }
}

void MidiManager::clearFeedbackCaches() {
  noteLeds_.fill(-1);
  ccLeds_.fill(-1);
  vuValues_.fill(-1);
  vuAt_.fill(-1000);
}

}  // namespace omapp
