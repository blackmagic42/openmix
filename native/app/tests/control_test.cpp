// Portable controller mapping: no device and no audio engine needed.
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "control/gamepad.h"
#include "control/midi.h"
#include "om_test.h"

using namespace omapp;

namespace {

struct MidiEvent {
  std::string kind, action;
  int deck = -1, delta = 0, cc = 0;
  bool on = false;
  double value = 0;
};

struct MidiRecorder : MidiActions {
  std::vector<MidiEvent> events;
  void midiPress(std::string_view action, int deck, bool on) override { events.push_back({"press", std::string(action), deck, 0, 0, on, 0}); }
  void midiAbsolute(std::string_view action, int deck, double value) override { events.push_back({"abs", std::string(action), deck, 0, 0, false, value}); }
  void midiRelative(std::string_view action, int deck, int delta, int cc) override {
    events.push_back({"rel", std::string(action), deck, delta, cc, false, 0});
  }
};

struct MidiBench {
  MainQueue main;
  Saver saver{main};
  Settings settings{saver};
  MidiRecorder actions;
  std::vector<std::vector<uint8_t>> sent;
  MidiManager midi{settings, actions, [this](const uint8_t* bytes, size_t count) { sent.emplace_back(bytes, bytes + count); }};

  MidiBench() {
    midi.setDevice("Pioneer DDJ-FLX6");
    midi.setOutputsAvailable(true, 0);
  }
  void message(uint8_t status, uint8_t data1, uint8_t data2, double at, double now = -1) {
    const uint8_t bytes[] = {status, data1, data2};
    midi.message(bytes, sizeof bytes, at, now < 0 ? at : now);
  }
};

struct GamepadRecorder : GamepadActions {
  int connections = 0, primary = 0, reset = 0, selected = 0, cut = 0, help = 0, modes = 0;
  int side = 0, sideHold = 0, sideRelease = 0, navEnter = 0, navBack = 0;
  std::vector<int> moves, tabs;
  std::vector<std::string> fxList;
  double volume = 0, stick = 0, jog = 0, zoom = 0;
  int jogReleases = 0;

  void gamepadConnection() override { connections++; }
  void gamepadPrimary(GamepadPlayer&, int) override { primary++; }
  void gamepadReset(const GamepadCursor&, int, int) override { reset++; }
  void gamepadSelect(int, int) override { selected++; }
  void gamepadCut(int) override { cut++; }
  void gamepadHelp() override { help++; }
  void gamepadCycleMode(GamepadPlayer& pad) override {
    modes++;
    pad.mode = static_cast<GamepadPadMode>((static_cast<int>(pad.mode) + 1) % 6);
  }
  void gamepadFxTypeList(GamepadPlayer&, std::string_view operation) override { fxList.emplace_back(operation); }
  void gamepadVolume(const GamepadCursor&, int direction, double dt) override { volume += direction * dt; }
  void gamepadSide(GamepadPlayer&, int) override { side++; }
  void gamepadSideHold(GamepadPlayer&, int) override { sideHold++; }
  void gamepadSideRelease(GamepadPlayer&, int) override { sideRelease++; }
  void gamepadJog(const GamepadCursor&, double value, double dt) override { jog += value * dt; }
  void gamepadJogRelease() override { jogReleases++; }
  void gamepadStick(GamepadPlayer&, double value, double dt) override { stick += value * dt; }
  void gamepadZoom(double value, double dt) override { zoom += value * dt; }
  void gamepadNavMove(GamepadPlayer& pad, int direction) override {
    moves.push_back(direction);
    pad.navSel = std::max(0, pad.navSel + direction);
  }
  void gamepadNavEnter(GamepadPlayer&, int) override { navEnter++; }
  void gamepadNavBack(GamepadPlayer& pad) override {
    navBack++;
    pad.navSel = 0;
  }
  void gamepadNavTab(GamepadPlayer&, int direction) override { tabs.push_back(direction); }
};

struct PadBench {
  GamepadRecorder actions;
  GamepadManager manager{actions};
  GamepadState state;

  PadBench() { manager.update(0, "Xbox Controller", state, 0); }
  void update(double now) { manager.update(0, "Xbox Controller", state, now); }
  void poll(double now) { manager.poll(now); }
  void button(int index, bool on, double now) {
    state.buttons[static_cast<size_t>(index)] = on;
    update(now);
  }
};

}  // namespace

// ---- MIDI ---------------------------------------------------------------------------------

OM_TEST(midi_preset_whole_message_path) {
  MidiBench b;
  OM_CHECK(b.midi.pioneer());
  OM_CHECK(b.midi.bindingCount() > 200);

  b.message(0x90, 11, 127, 1);
  b.message(0x80, 11, 0, 1.01);
  OM_CHECK(b.actions.events.size() == 2);
  OM_CHECK(b.actions.events[0].action == "play" && b.actions.events[0].deck == 0 && b.actions.events[0].on);
  OM_CHECK(!b.actions.events[1].on);

  b.message(0xb0, 19, 64, 1.1);
  OM_CHECK(b.actions.events.back().kind == "abs" && b.actions.events.back().action == "volume");
  OM_CHECK_NEAR(b.actions.events.back().value, 64.0 / 127, 1e-12);
  b.message(0xb0, 34, 65, 1.2);
  OM_CHECK(b.actions.events.back().action == "jog" && b.actions.events.back().delta == 1);
  b.message(0xb0, 33, 63, 1.21);
  OM_CHECK(b.actions.events.back().action == "jogBend" && b.actions.events.back().delta == -1);
  b.message(0x97, 0, 100, 1.3);
  OM_CHECK(b.actions.events.back().action == "pad1" && b.actions.events.back().deck == 0);

  b.midi.learn("tempo", 0);
  b.message(0xe0, 0, 64, 1.35);  // capture the pitch-bend binding
  b.message(0xe0, 0, 64, 1.4);  // 14-bit centre
  OM_CHECK(b.actions.events.back().action == "tempo");
  OM_CHECK_NEAR(b.actions.events.back().value, 8192.0 / 16383, 1e-12);
}

OM_TEST(midi_learn_save_and_clear) {
  MidiBench b;
  bool learned = false;
  b.midi.onLearned = [&](const std::string& action, int deck, const std::string& key) {
    learned = action == "play" && deck == 0 && key == "144:0:40";
  };
  b.midi.learn("play", 0);
  b.message(0x90, 40, 0, 1);  // a release does not capture
  OM_CHECK(b.midi.learning());
  b.message(0x90, 40, 127, 1.01);
  OM_CHECK(learned && !b.midi.learning());
  OM_CHECK(b.midi.bindingFor("play", 0) == "144:0:40");
  OM_CHECK(b.midi.bindingFor("cue", 0) == "144:0:14");
  OM_CHECK(b.settings.json("midi:Pioneer DDJ-FLX6")["__v"].asNumber(0) == MidiManager::kPresetVersion);
  OM_CHECK(b.settings.json("midi:Pioneer DDJ-FLX6")["map"].has("144:0:40"));

  b.actions.events.clear();
  b.message(0x90, 40, 127, 1.1);
  OM_CHECK(b.actions.events.size() == 1 && b.actions.events[0].action == "play");
  b.midi.clearBinding("play", 0);
  b.message(0x90, 40, 127, 1.2);
  OM_CHECK(b.actions.events.size() == 1);
  OM_CHECK(b.midi.bindingFor("play", 0).empty());
}

OM_TEST(midi_fx_selector_and_level_at_every_position) {
  MidiBench b;
  double at = 1;
  for (const int side : {0, 1}) {
    for (int n = 0; n < 3; n++) {
      b.message(static_cast<uint8_t>(0x94 + side), static_cast<uint8_t>(112 + n), 127, at += 0.4);
      OM_CHECK(b.actions.events.back().action == "fxSelect" && b.actions.events.back().deck == side * 3 + n);
      b.message(static_cast<uint8_t>(0xb4 + side), static_cast<uint8_t>(2 + 2 * n), 127, at += 0.4);
      OM_CHECK(b.actions.events.back().action == "fxLevel" && b.actions.events.back().value == 1);
    }
  }
}

OM_TEST(midi_saved_map_comes_back_whole_at_the_next_start) {
  MidiBench b;
  const size_t count = b.midi.bindingCount();
  OM_CHECK(count > 400);
  b.midi.setDevice("");
  b.midi.setDevice("Pioneer DDJ-FLX6");
  OM_CHECK(b.midi.bindingCount() == count);
  b.message(0x90, 11, 127, 1);
  OM_CHECK(b.actions.events.size() == 1 && b.actions.events[0].action == "play");
}

OM_TEST(midi_older_map_gains_the_fx_selector_and_keeps_learned_controls) {
  MidiBench b;
  Json play = Json::object();
  play.set("action", Json::string("play"));
  play.set("deck", Json::number(2));
  Json map = Json::object();
  map.set("144:0:40", play);
  map.set("176:4:4", play);  // learned by hand on an address of the selector
  Json saved = Json::object();
  saved.set("__v", Json::number(45));
  saved.set("map", std::move(map));
  b.settings.set("midi:DDJ-FLX6", std::move(saved));
  b.midi.setDevice("DDJ-FLX6");
  OM_CHECK(b.midi.bindingFor("play", 2) == "144:0:40");
  OM_CHECK(b.midi.bindingFor("fxSelect", 0) == "144:4:112");
  OM_CHECK(b.midi.bindingFor("fxLevel", -1) == "176:4:6");  // the learned one was not replaced
  OM_CHECK(b.midi.bindingCount() == 2 + 6 + 3);
  OM_CHECK(b.settings.json("midi:DDJ-FLX6")["__v"].asNumber(0) == MidiManager::kPresetVersion);
}

OM_TEST(midi_echo_uses_arrival_not_processing_time) {
  MidiBench b;
  b.midi.setLed(0, 11, true, 1);
  OM_CHECK(b.sent.size() == 1);
  b.message(0x90, 11, 127, 1.010, 1.080);  // processed late, arrived inside 25 ms
  OM_CHECK(b.actions.events.empty());
  b.message(0x90, 11, 127, 1.030, 1.031);
  OM_CHECK(b.actions.events.size() == 1);  // a real re-press is outside that short window
}

OM_TEST(midi_suppression_window_and_activity_exemption) {
  MidiBench b;
  b.midi.tick(5);
  OM_CHECK(b.sent.size() == 1 && b.sent[0].size() == 12);
  b.message(0xb0, 19, 10, 5.01);
  OM_CHECK(b.actions.events.empty());
  b.message(0xb0, 19, 20, 5.02);  // continuous movement is exempt for 300 ms
  OM_CHECK(b.actions.events.size() == 1);

  b.midi.tick(5.5);
  b.message(0xb0, 19, 30, 5.51);  // idle for 490 ms: a re-declaration is dropped
  OM_CHECK(b.actions.events.size() == 1);
  b.message(0xb0, 19, 40, 5.52);
  OM_CHECK(b.actions.events.size() == 2);

  b.message(0xb6, 64, 127, 5.53);  // the first isolated relative tick is dropped too
  OM_CHECK(b.actions.events.size() == 2);
  b.message(0xb6, 64, 127, 5.54);  // browser two's complement = -1
  OM_CHECK(b.actions.events.back().action == "browse" && b.actions.events.back().delta == -1);
}

OM_TEST(midi_led_cache_and_vu_throttle) {
  MidiBench b;
  b.midi.setLed(0, 11, true, 1);
  b.midi.setLed(0, 11, true, 1.01);
  OM_CHECK(b.sent.size() == 1);
  b.midi.setLed(0, 11, false, 1.02);
  OM_CHECK(b.sent.size() == 2 && b.sent.back()[2] == 0);
  b.midi.setLedCC(4, 16, true, 1.03);
  b.midi.setLedCC(4, 16, true, 1.04);
  OM_CHECK(b.sent.size() == 3 && b.sent.back()[0] == 0xb4 && b.sent.back()[1] == 16);

  b.midi.setVu(0, 0.5, 2);
  OM_CHECK(b.sent.size() == 4 && b.sent.back()[1] == 2 && b.sent.back()[2] == 64);
  b.midi.setVu(0, 0.5, 2.1);  // under 200 ms
  OM_CHECK(b.sent.size() == 4);
  b.midi.setVu(0, 0.51, 2.21);  // under the six-step dead band
  OM_CHECK(b.sent.size() == 4);
  b.midi.setVu(0, 1, 2.22);
  OM_CHECK(b.sent.size() == 5 && b.sent.back()[2] == 127);
  b.midi.setVu(0, 0, 2.43);  // zero always passes, even near the previous value
  OM_CHECK(b.sent.size() == 6 && b.sent.back()[2] == 0);
}

// ---- gamepads --------------------------------------------------------------------------------

OM_TEST(gamepad_matrix_moves_and_repetition) {
  PadBench b;
  const GamepadPlayer* pad = b.manager.player(0);
  OM_CHECK(pad && pad->cur.r == 1 && pad->cur.c == 0);
  b.button(13, true, 0);
  OM_CHECK(pad->cur.r == 2);
  b.poll(0.349);
  OM_CHECK(pad->cur.r == 2);
  b.poll(0.35);
  OM_CHECK(pad->cur.r == 3);
  b.poll(0.44);
  OM_CHECK(pad->cur.r == 4);
  b.poll(0.53);
  b.poll(0.62);
  OM_CHECK(pad->cur.r == 6 && pad->navSel == 0);
  b.button(13, false, 0.7);
  b.button(12, true, 0.71);
  b.button(12, false, 0.72);  // leave the navigation row before moving columns

  b.button(15, true, 0.8);
  b.button(15, false, 0.81);
  OM_CHECK(pad->cur.c == 1 && pad->deck == 1);
  b.button(15, true, 0.82);
  b.button(15, false, 0.83);
  OM_CHECK(pad->cur.c == 3 && pad->deck == 3);
  b.button(15, true, 0.84);
  b.button(15, false, 0.85);
  OM_CHECK(pad->cur.c == 4 && pad->deck == 3);  // FX does not change the player's deck
}

OM_TEST(gamepad_long_presses_and_release_semantics) {
  PadBench b;
  b.button(1, true, 0);
  b.poll(0.49);
  OM_CHECK(b.actions.selected == 0);
  b.poll(0.5);
  OM_CHECK(b.actions.selected == 1);
  b.button(1, false, 0.51);
  OM_CHECK(b.actions.reset == 0);  // a long Circle press never also resets the knob
  b.button(1, true, 0.6);
  b.button(1, false, 0.7);
  OM_CHECK(b.actions.reset == 1);

  b.button(2, true, 1);
  b.poll(1.54);
  OM_CHECK(b.actions.fxList.empty());
  b.poll(1.55);
  b.poll(2.10);
  b.button(2, false, 2.11);
  OM_CHECK(b.actions.fxList.size() == 3);
  OM_CHECK(b.actions.fxList[0] == "show" && b.actions.fxList[1] == "next" && b.actions.fxList[2] == "hide");

  b.button(8, true, 3);
  b.poll(3.6);
  b.button(8, false, 3.61);
  OM_CHECK(b.actions.help == 1 && b.actions.modes == 0);
  b.button(8, true, 4);
  b.button(8, false, 4.1);
  OM_CHECK(b.actions.modes == 1);

  b.button(7, true, 5);
  b.poll(6);
  b.button(7, false, 6.01);
  OM_CHECK(b.actions.side == 1 && b.actions.sideHold == 1 && b.actions.sideRelease == 1);
}

OM_TEST(gamepad_navigation_row) {
  PadBench b;
  const GamepadPlayer* pad = b.manager.player(0);
  for (int i = 0; i < 5; i++) {
    b.button(13, true, static_cast<double>(i));
    b.button(13, false, static_cast<double>(i) + 0.01);
  }
  OM_CHECK(pad->cur.r == 6 && pad->navSel == 0);
  b.button(13, true, 6);
  b.button(13, false, 6.01);
  OM_CHECK(b.actions.moves.size() == 1 && pad->navSel == 1);
  b.button(0, true, 7);
  b.button(0, false, 7.01);
  OM_CHECK(b.actions.navEnter == 1 && b.actions.primary == 0);
  b.button(1, true, 8);
  b.button(1, false, 8.1);
  OM_CHECK(b.actions.navBack == 1 && b.actions.reset == 0);
  b.button(15, true, 9);
  b.button(15, false, 9.01);
  OM_CHECK(b.actions.tabs.size() == 1 && b.actions.tabs[0] == 1);
  b.button(12, true, 10);
  b.button(12, false, 10.01);
  OM_CHECK(pad->cur.r == 5 && pad->navSel == -1);
}

OM_TEST(gamepad_stick_deadzone_and_disconnect_release) {
  PadBench b;
  b.state.axes[1] = 0.17f;
  b.update(0);
  OM_CHECK(b.actions.stick == 0);
  b.state.axes[1] = 0.59f;  // normalized value = 0.5 after removing the dead zone
  b.update(0.1);
  OM_CHECK_NEAR(b.actions.stick, -0.05, 1e-7);
  b.state.axes[0] = 0.9f;
  b.state.axes[1] = 0;
  b.update(0.2);
  OM_CHECK(b.actions.jog != 0);
  b.manager.remove(0, 0.21);
  OM_CHECK(b.actions.jogReleases == 1 && !b.manager.connected());
}

