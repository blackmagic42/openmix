// Portable MIDI mapping and feedback: the DDJ preset, MIDI learn, anti-echo,
// keep-alive suppression and the LED/VU caches. No operating-system calls.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "model/settings.h"

namespace omapp {

class MidiActions {
 public:
  virtual ~MidiActions() = default;
  virtual void midiPress(std::string_view action, int deck, bool on) = 0;  // deck -1 = active/global
  virtual void midiAbsolute(std::string_view action, int deck, double value) = 0;
  virtual void midiRelative(std::string_view action, int deck, int delta, int cc) = 0;
};

struct MidiBinding {
  std::string action;
  int deck = -1;
};

struct MidiActionDescriptor {
  const char* action;
  const char* label;      // literal when labelKey is null
  const char* labelKey;   // key in strings.inc
  const char* mode = nullptr;  // {mode} of midi_action_pad_mode
};

std::span<const MidiActionDescriptor> midiDeckActions();
std::span<const MidiActionDescriptor> midiGlobalActions();
std::string midiActionLabel(const MidiActionDescriptor& action);

class MidiManager {
 public:
  static constexpr int kPresetVersion = 46;
  using Send = std::function<void(const uint8_t* bytes, size_t count)>;

  MidiManager(Settings& settings, Send send);
  MidiManager(Settings& settings, MidiActions& actions, Send send);
  void setActions(MidiActions& actions) { actions_ = &actions; }

  void setDevice(std::string name);
  void setOutputsAvailable(bool available, double now);
  const std::string& device() const { return device_; }
  bool pioneer() const { return pioneer_; }
  size_t bindingCount() const { return map_.size(); }

  void tick(double now);  // 500 ms Pioneer keep-alive
  void message(const uint8_t* bytes, size_t count, double arrival, double now);
  void send(const uint8_t* bytes, size_t count, double now);  // optional vendor frames

  void learn(std::string action, int deck);
  void cancelLearn();
  bool learning() const { return learning_; }
  const std::string& learningAction() const { return learningAction_; }
  int learningDeck() const { return learningDeck_; }
  std::function<void(const std::string& action, int deck, const std::string& key)> onLearned;
  std::string bindingFor(std::string_view action, int deck) const;
  void clearBinding(std::string_view action, int deck);

  void setLed(int channel, int note, bool on, double now);
  void sendLedRaw(int channel, int note, bool on, double now);  // the single re-asserted FLX6 FX lamp
  void setLedCC(int channel, int cc, bool on, double now);
  void setVu(int channel, double value, double now);
  void allLedsOff(double now);
  void clearFeedbackCaches();

  bool feedback = false;  // generic send(); the validated LED/VU paths bypass this flag

 private:
  static uint32_t key(uint8_t type, int channel, int data1);
  static std::string keyText(uint32_t key);
  static bool parseKey(std::string_view text, uint32_t& key);
  static bool absoluteAction(std::string_view action);
  static bool relativeAction(std::string_view action);
  static bool pioneerName(std::string_view name);
  static int activityIndex(uint32_t key);

  void loadMap();
  void saveMap();
  void useDdjPreset();
  void bindFxSelector();
  void bind(uint8_t type, int channel, int data1, std::string action, int deck);
  void sendRaw(const uint8_t* bytes, size_t count, double now);
  void pushEcho(const uint8_t* bytes, double now);
  bool isEcho(uint8_t status, uint8_t data1, double arrival, double now);
  bool suppressed(uint32_t key, double now);

  Settings& settings_;
  MidiActions* actions_ = nullptr;
  Send send_;
  std::string device_;
  bool pioneer_ = false, outputs_ = false;
  std::map<uint32_t, MidiBinding> map_;
  std::vector<uint32_t> order_;  // JavaScript object order, also used by bindingFor()

  bool learning_ = false;
  std::string learningAction_;
  int learningDeck_ = -1;

  struct Echo {
    uint8_t status = 0, data1 = 0;
    double at = 0;
  };
  std::array<Echo, 128> echoes_{};
  size_t echoFirst_ = 0, echoCount_ = 0;
  double keepAliveSentAt_ = -1000, nextKeepAlive_ = 0;
  std::array<double, 3 * 16 * 128> activity_{};

  std::array<int8_t, 16 * 128> noteLeds_{}, ccLeds_{};
  std::array<int, 16> vuValues_{};
  std::array<double, 16> vuAt_{};
};

}  // namespace omapp
