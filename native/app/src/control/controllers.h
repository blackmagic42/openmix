// The controllers as the rest of the application sees them: two OS queues in,
// App gestures and deck feedback out, all dispatched on the interface thread.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "control/gamepad.h"
#include "control/gamepad_deck.h"
#include "control/midi.h"
#include "control/midi_deck.h"
#include "gfx/gfx.h"
#include "sys/gamepad.h"
#include "sys/midi.h"

namespace omapp {

class App;
class Ui;

class Controllers {
 public:
  explicit Controllers(App& app);
  ~Controllers();
  Controllers(const Controllers&) = delete;
  Controllers& operator=(const Controllers&) = delete;

  void start();
  void stop();
  void update();
  bool animated() const;

  struct Reach {
    std::array<std::array<Rect, 5>, kDecks> knobs{};  // TRIM, HI, MID, LOW, FILTER on each mixer strip
    std::array<Rect, kDecks> select{};               // SEL button above each mixer strip
    Rect color;                                     // COLOR row, including its ON button
    std::array<Rect, 4> fx{};                       // shared rack: effect, duration, level, ON/OFF
    Rect fxType;                                    // effect selector under which the held-Square list opens
    std::array<std::array<Rect, kPads>, kDecks> pads{};  // on-screen pads A..J on each deck
    std::array<Rect, kDecks> waves{};                // scrolling waveform frame of each deck
    Rect library;                                   // whole track list, fallback for a hidden navigation row
    std::vector<Rect> libraryRows;                   // visible rows; element zero is app.list.first
  } reach;

  MidiManager& midi() { return *midi_; }
  const MidiManager& midi() const { return *midi_; }
  GamepadManager& gamepads() { return gamepads_; }
  const GamepadManager& gamepads() const { return gamepads_; }
  TempoBends& bends() { return bends_; }
  GamepadDeck& gamepadDeck() { return gamepadDeck_; }
  const GamepadDeck& gamepadDeck() const { return gamepadDeck_; }
  const std::vector<sys::MidiEndpoint>& midiEndpoints() const { return midiEndpoints_; }
  const std::vector<sys::GamepadEndpoint>& gamepadEndpoints() const { return gamepadEndpoints_; }

  int midiSettingsDeck = -1;  // -1 = global actions, 0..3 = a deck

 private:
  App& app_;
  sys::MidiPorts midiPorts_;
  sys::Gamepads gamepadPorts_;
  TempoBends bends_;
  std::unique_ptr<MidiManager> midi_;
  MidiDeck midiDeck_;
  GamepadDeck gamepadDeck_;
  GamepadManager gamepads_;
  bool started_ = false;
  uint64_t midiRevision_ = 0, gamepadRevision_ = 0;
  std::vector<sys::MidiEndpoint> midiEndpoints_;
  std::vector<sys::GamepadEndpoint> gamepadEndpoints_;
  std::array<std::string, sys::kGamepadSlots> gamepadNames_{};
};

void gamepadMarks(App& app);
// The colours of these players (one bit each) side by side; `none` when there is nobody.
void playersBox(DrawList& d, const Rect& r, unsigned players, Color none, float opacity = 1);
// Several players on a deck share its pads: the part of one of them.
Rect padPart(const Rect& pad, int place, int count);
float midiSettingsHeight(App& app);
void midiSettings(App& app, Ui& u, Rect r);

}  // namespace omapp
