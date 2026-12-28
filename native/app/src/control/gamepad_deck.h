// Gamepad gestures applied to App: matrix knobs, selection and grouped CUT,
// personal FX units, pads, library navigation and tempo bends.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "control/gamepad.h"
#include "control/midi_deck.h"
#include "view/app.h"

namespace omapp {

class GamepadDeck : public GamepadActions {
 public:
  GamepadDeck(App& app, TempoBends& bends) : app_(app), bends_(bends) {}

  int gamepadDeckCount() const override { return app_.deckCount; }
  std::vector<int> gamepadVisualOrder() const override;
  void gamepadPrimary(GamepadPlayer& pad, int deck) override;
  void gamepadKill(const GamepadCursor& cursor, int player) override;
  void gamepadReset(const GamepadCursor& cursor, int deck, int player) override;
  void gamepadSelect(int deck, int player) override { app_.selectDeck(deck, std::min(player, 3)); }
  void gamepadCut(int deck) override;
  void gamepadColorToggle() override { app_.mix.setColorOn(!app_.mix.colorOn); }
  void gamepadFxToggle(GamepadPlayer& pad) override;
  void gamepadSync(int deck) override { app_.sync(deck); }
  void gamepadFxTypeList(GamepadPlayer& pad, std::string_view operation) override;
  void gamepadFxBeatsCycle(GamepadPlayer& pad) override;
  void gamepadHelp() override;
  void gamepadCycleMode(GamepadPlayer& pad) override;
  bool gamepadHasSelection(int player) const override;
  void gamepadSelectionReset(int deck, const GamepadCursor& cursor) override;
  void gamepadVolume(const GamepadCursor& cursor, int direction, double dt) override;
  void gamepadSide(GamepadPlayer& pad, int side) override;
  void gamepadSideHold(GamepadPlayer& pad, int side) override;
  void gamepadSideRelease(GamepadPlayer& pad, int side) override;
  void gamepadJog(const GamepadCursor& cursor, double value, double dt) override;
  void gamepadJogRelease() override { bends_.releaseAll(); }
  void gamepadStick(GamepadPlayer& pad, double value, double dt) override;
  void gamepadFxLevel(GamepadPlayer& pad, double value, double dt) override;
  void gamepadZoom(double value, double dt) override { app_.zoomWaves(std::pow(0.45, value * dt)); }
  int gamepadNavSelection() const override { return std::max(0, app_.browser->selected()); }
  void gamepadNavMove(GamepadPlayer& pad, int direction) override;
  void gamepadNavEnter(GamepadPlayer& pad, int deck) override;
  void gamepadNavBack(GamepadPlayer& pad) override;
  void gamepadNavTab(GamepadPlayer& pad, int direction) override;

  void time(double now) { now_ = now; }
  void update(double now);
  void stop();
  bool animated() const;
  double now() const { return now_; }
  void setWaveRect(int deck, const Rect& rect) { if (deck >= 0 && deck < kDecks) waveRects_[static_cast<size_t>(deck)] = rect; }

  static int sidePad(int row, int side) { return side > 0 ? 10 - row : row - 1; }
  // The deck whose pads this gamepad plays with L2 and R2, -1 when its cursor is elsewhere.
  static int padDeck(const GamepadPlayer& pad, int decks) {
    return pad.connected && pad.cur.r >= 1 && pad.cur.r <= 5 && pad.cur.c != 4 ? std::clamp(pad.cur.c, 0, decks - 1) : -1;
  }
  static PadMode padMode(GamepadPadMode mode);
  std::string sideLabel(const GamepadPlayer& pad, int side) const;
  int fxListUnit() const { return fxListUnit_; }
  const TrackPtr& loadedTrack(int player) const;
  // The bass goes to this deck: it gets its own back, the others lose theirs.
  void bassTo(int deck);

  struct Burst {
    Rect area;
    Color color;
    double from = 0, until = -1;
  };
  const std::array<Burst, 32>& bursts() const { return bursts_; }

 private:
  struct HeldFx {
    bool active = false;
    int deck = 0, pad = 0;
  };

  std::vector<int> selection(int player = -1) const;  // -1 = union, otherwise this player plus the mouse
  std::vector<int> groupTargets(int deck) const;
  bool anySelection() const;
  bool bassCut(int deck) const { return app_.deck(deck).eqLow <= -0.9; }
  void adjustKnob(int row, int deck, double delta);
  void resetKnob(int row, int deck);
  double knobValue(int row, int deck) const;
  int fxRow(int row) const;  // 0 type, 1 beats, 2 level, 3 on/off
  int fxUnit(const GamepadCursor& cursor) const;
  bool stepFxBeats(int unit, int direction);
  void burst(const GamepadPlayer& pad, int side);
  void loopEdit(int deck, double value, double dt);
  void addBurst(const Rect& area, Color color);
  static const char* modeName(GamepadPadMode mode);

  App& app_;
  TempoBends& bends_;
  double now_ = 0, fxFlashAt_ = -1000;
  std::map<std::string, double> kills_;
  std::array<std::array<HeldFx, 2>, kGamepadPlayers> heldFx_{};
  std::array<TrackPtr, kGamepadPlayers> loadedTracks_{};
  std::array<double, kDecks> loopEditAt_{};
  std::array<double, kDecks> loopFlashAt_{};
  std::array<Rect, kDecks> waveRects_{};
  std::array<Burst, 32> bursts_{};
  size_t nextBurst_ = 0;
  int fxListUnit_ = -1;
};

}  // namespace omapp
