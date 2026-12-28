// Standard-layout gamepads. XInput and Sony HID are sampled away from the
// interface thread; only small, time-stamped state snapshots cross the queue.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace omapp::sys {

constexpr int kGamepadButtons = 17;
constexpr int kGamepadAxes = 4;
constexpr int kGamepadSlots = 8;

struct GamepadSample {
  int index = 0;
  bool connected = false;
  double at = 0;  // steady-clock seconds
  std::array<bool, kGamepadButtons> buttons{};
  std::array<float, kGamepadAxes> axes{};
};

struct GamepadEndpoint {
  int index = 0;
  std::string name;
};

class Gamepads {
 public:
  Gamepads();
  ~Gamepads();
  Gamepads(const Gamepads&) = delete;
  Gamepads& operator=(const Gamepads&) = delete;

  void start(std::function<void()> wake);
  void stop();
  bool next(GamepadSample& sample);
  uint64_t revision() const;
  void endpoints(std::vector<GamepadEndpoint>& out) const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace omapp::sys
