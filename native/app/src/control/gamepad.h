// Portable GamepadManager: one cursor and one set of holds per player, with
// the original dead zone, repeat delays and long-press timings.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace omapp {

constexpr int kGamepadPlayers = 8;
constexpr int kStandardButtons = 17;
constexpr int kStandardAxes = 4;
constexpr double kGamepadDeadzone = 0.18;

enum class GamepadType : uint8_t { Xbox, PlayStation };
enum class GamepadPadMode : uint8_t { Jump, Loop, Cue, Key, Fx, Sampler };

struct GamepadCursor {
  int r = 1, c = 0;  // row 0 = master/select, 1..5 = knobs, 6 = navigation; column 4 = FX
};

struct GamepadState {
  std::array<bool, kStandardButtons> buttons{};
  std::array<float, kStandardAxes> axes{};
};

struct GamepadPlayer {
  bool connected = false;
  int index = 0, player = 1, deck = 0;
  GamepadType type = GamepadType::Xbox;
  std::string name;
  GamepadCursor cur;
  GamepadPadMode mode = GamepadPadMode::Jump;
  int navSel = -1;
  GamepadState state;
  double polledAt = 0;

  std::array<bool, kStandardButtons> previous{};
  std::array<double, kStandardButtons> repeat{};
  double bT = -1, sqT = -1, shareT = -1, r2T = -1, l2T = -1;
  bool sqHeld = false, r1Used = false, r2Down = false, l2Down = false, lxBend = false;
  bool r2WasSel = false, l2WasSel = false;
};

class GamepadActions {
 public:
  virtual ~GamepadActions() = default;
  virtual int gamepadDeckCount() const { return 4; }
  virtual int gamepadGridRows() const { return 6; }
  virtual std::vector<int> gamepadVisualOrder() const { return {2, 0, 1, 3, 4}; }
  virtual void gamepadConnection() {}
  virtual void gamepadPrimary(GamepadPlayer&, int) {}
  virtual void gamepadKill(const GamepadCursor&, int) {}
  virtual void gamepadReset(const GamepadCursor&, int, int) {}
  virtual void gamepadSelect(int, int) {}
  virtual void gamepadCut(int) {}
  virtual void gamepadColorToggle() {}
  virtual void gamepadFxToggle(GamepadPlayer&) {}
  virtual void gamepadSync(int) {}
  virtual void gamepadFxTypeList(GamepadPlayer&, std::string_view) {}
  virtual void gamepadFxBeatsCycle(GamepadPlayer&) {}
  virtual void gamepadHelp() {}
  virtual void gamepadCycleMode(GamepadPlayer&) {}
  virtual bool gamepadHasSelection(int) const { return false; }
  virtual void gamepadSelectionReset(int, const GamepadCursor&) {}
  virtual void gamepadVolume(const GamepadCursor&, int, double) {}
  virtual void gamepadSide(GamepadPlayer&, int) {}
  virtual void gamepadSideHold(GamepadPlayer&, int) {}
  virtual void gamepadSideRelease(GamepadPlayer&, int) {}
  virtual void gamepadJog(const GamepadCursor&, double, double) {}
  virtual void gamepadJogRelease() {}
  virtual void gamepadStick(GamepadPlayer&, double, double) {}
  virtual void gamepadFxLevel(GamepadPlayer&, double, double) {}
  virtual void gamepadZoom(double, double) {}
  virtual int gamepadNavSelection() const { return 0; }
  virtual void gamepadNavMove(GamepadPlayer&, int) {}
  virtual void gamepadNavEnter(GamepadPlayer&, int) {}
  virtual void gamepadNavBack(GamepadPlayer&) {}
  virtual void gamepadNavTab(GamepadPlayer&, int) {}
};

class GamepadManager {
 public:
  explicit GamepadManager(GamepadActions& actions) : actions_(actions) {}

  void update(int index, std::string_view name, const GamepadState& state, double now);
  void remove(int index, double now);
  void poll(double now);
  void clear(double now);

  bool connected() const;
  int count() const;
  GamepadType type() const;
  const GamepadPlayer* player(int index) const;
  GamepadPlayer* player(int index);
  const std::array<GamepadPlayer, kGamepadPlayers>& players() const { return pads_; }
  std::string buttonLabel(int button) const;

 private:
  void pollPad(GamepadPlayer& pad, double dt, double now);
  template <class Fn>
  void withRepeat(GamepadPlayer& pad, int button, bool pressed, double now, Fn&& fn) {
    if (pressed && !pad.previous[static_cast<size_t>(button)]) {
      fn();
      pad.repeat[static_cast<size_t>(button)] = now + 0.35;
    } else if (pressed && now >= pad.repeat[static_cast<size_t>(button)]) {
      fn();
      pad.repeat[static_cast<size_t>(button)] = now + 0.09;
    }
  }
  int nextFreeDeck() const;
  static GamepadType detectType(std::string_view name);
  static double angleHold(double x, double y);

  GamepadActions& actions_;
  std::array<GamepadPlayer, kGamepadPlayers> pads_{};
};

}  // namespace omapp
