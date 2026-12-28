// Port of src/js/gamepad.js. The caller supplies its steady clock in seconds.
#include "control/gamepad.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "model/text.h"

namespace omapp {

GamepadType GamepadManager::detectType(std::string_view name) {
  std::string lower(name);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
  const bool ps = lower.find("dualshock") != std::string::npos || lower.find("dualsense") != std::string::npos ||
                  lower.find("054c") != std::string::npos || lower.find("sony") != std::string::npos ||
                  lower.find("wireless controller") != std::string::npos;
  return ps ? GamepadType::PlayStation : GamepadType::Xbox;
}

bool GamepadManager::connected() const {
  return std::any_of(pads_.begin(), pads_.end(), [](const GamepadPlayer& pad) { return pad.connected; });
}

int GamepadManager::count() const {
  int n = 0;
  for (const GamepadPlayer& pad : pads_) n += pad.connected ? 1 : 0;
  return n;
}

GamepadType GamepadManager::type() const {
  for (const GamepadPlayer& pad : pads_) {
    if (pad.connected) return pad.type;
  }
  return GamepadType::Xbox;
}

const GamepadPlayer* GamepadManager::player(int index) const {
  return index >= 0 && index < kGamepadPlayers && pads_[static_cast<size_t>(index)].connected ? &pads_[static_cast<size_t>(index)] : nullptr;
}
GamepadPlayer* GamepadManager::player(int index) {
  return index >= 0 && index < kGamepadPlayers && pads_[static_cast<size_t>(index)].connected ? &pads_[static_cast<size_t>(index)] : nullptr;
}

int GamepadManager::nextFreeDeck() const {
  const int n = std::max(1, actions_.gamepadDeckCount());
  for (int deck = 0; deck < n; deck++) {
    bool used = false;
    for (const GamepadPlayer& pad : pads_) used = used || (pad.connected && pad.deck == deck);
    if (!used) return deck;
  }
  return 0;
}

void GamepadManager::update(int index, std::string_view name, const GamepadState& state, double now) {
  if (index < 0 || index >= kGamepadPlayers) return;
  GamepadPlayer& pad = pads_[static_cast<size_t>(index)];
  if (!pad.connected) {
    GamepadPlayer fresh;
    fresh.connected = true;
    fresh.index = index;
    fresh.player = index + 1;
    fresh.deck = nextFreeDeck();
    fresh.cur = {1, fresh.deck};
    fresh.name = name;
    fresh.type = detectType(name);
    fresh.state = state;
    fresh.polledAt = now;
    pad = std::move(fresh);
    actions_.gamepadConnection();
    pollPad(pad, 0, now);
    return;
  }
  pad.name = name;
  pad.type = detectType(name);
  pad.state = state;
  const double dt = std::max(0.0, now - pad.polledAt);
  pad.polledAt = now;
  pollPad(pad, dt, now);
}

void GamepadManager::remove(int index, double now) {
  GamepadPlayer* const pad = player(index);
  if (!pad) return;
  pad->state = {};
  pad->bT = -1;
  pad->sqT = -1;
  pad->shareT = -1;
  const double dt = std::max(0.0, now - pad->polledAt);
  pad->polledAt = now;
  pollPad(*pad, dt, now);
  pad->connected = false;
  pad->name.clear();
  actions_.gamepadConnection();
}

void GamepadManager::poll(double now) {
  for (GamepadPlayer& pad : pads_) {
    if (!pad.connected) continue;
    const double dt = std::max(0.0, now - pad.polledAt);
    pad.polledAt = now;
    pollPad(pad, dt, now);
  }
}

void GamepadManager::clear(double now) {
  for (int i = 0; i < kGamepadPlayers; i++) remove(i, now);
}

double GamepadManager::angleHold(double x, double y) {
  const double magnitude = std::fabs(x);
  if (magnitude <= kGamepadDeadzone || magnitude <= std::fabs(y) * 1.6) return 0;
  return (magnitude - kGamepadDeadzone) / (1 - kGamepadDeadzone) * (x > 0 ? 1 : -1);
}

void GamepadManager::pollPad(GamepadPlayer& pad, double dt, double now) {
  const auto& pressed = pad.state.buttons;
  const auto& axes = pad.state.axes;
  const auto was = [&](int button) { return pad.previous[static_cast<size_t>(button)]; };
  const auto edge = [&](int button) { return pressed[static_cast<size_t>(button)] && !was(button); };
  const int rows = actions_.gamepadGridRows();
  const int navigation = rows;
  const auto clampCursor = [&] {
    if (pad.cur.r >= navigation || pad.cur.c == 4) return;
    const int n = actions_.gamepadDeckCount();
    if (pad.cur.c >= n) pad.cur.c = n - 1;
    pad.deck = pad.cur.c;
  };
  const auto inNavigation = [&] { return pad.cur.r >= navigation; };

  // ---- D-pad: knob matrix and the virtual library row -------------------------------------
  withRepeat(pad, 12, pressed[12], now, [&] {
    if (inNavigation()) {
      if (pad.navSel <= 0) {
        pad.cur.r = rows - 1;
        pad.navSel = -1;
        clampCursor();
      } else {
        actions_.gamepadNavMove(pad, -1);
      }
    } else if (pad.cur.r > 0) {
      pad.cur.r--;
      clampCursor();
    }
  });
  withRepeat(pad, 13, pressed[13], now, [&] {
    if (inNavigation()) {
      actions_.gamepadNavMove(pad, 1);
    } else {
      pad.cur.r++;
      if (inNavigation() && pad.navSel < 0) pad.navSel = actions_.gamepadNavSelection();
      clampCursor();
    }
  });
  const auto stepColumn = [&](int direction) {
    const std::vector<int> order = actions_.gamepadVisualOrder();
    if (order.empty()) return;
    const auto found = std::find(order.begin(), order.end(), pad.cur.c);
    int position = found == order.end() ? 0 : static_cast<int>(found - order.begin());
    position = (position + direction + static_cast<int>(order.size())) % static_cast<int>(order.size());
    pad.cur.c = order[static_cast<size_t>(position)];
    clampCursor();
  };
  withRepeat(pad, 14, pressed[14], now, [&] {
    if (inNavigation()) actions_.gamepadNavTab(pad, -1);
    else stepColumn(-1);
  });
  withRepeat(pad, 15, pressed[15], now, [&] {
    if (inNavigation()) actions_.gamepadNavTab(pad, 1);
    else stepColumn(1);
  });
  const int deck = pad.deck;
  const bool nav = inNavigation();

  // ---- face buttons and stick clicks --------------------------------------------------------
  if (edge(16) && !nav) actions_.gamepadKill(pad.cur, pad.player - 1);
  if (edge(0)) {
    if (nav) actions_.gamepadNavEnter(pad, deck);
    else actions_.gamepadPrimary(pad, deck);
  }
  if (edge(1)) pad.bT = now;
  if (pressed[1] && pad.bT >= 0 && now - pad.bT >= 0.5) {
    actions_.gamepadSelect(deck, pad.player - 1);
    pad.bT = -1;
  }
  if (!pressed[1] && was(1) && pad.bT >= 0) {
    if (nav) actions_.gamepadNavBack(pad);
    else actions_.gamepadReset(pad.cur, deck, pad.player - 1);
    pad.bT = -1;
  }
  if (edge(3)) actions_.gamepadCut(deck);
  if (edge(10)) actions_.gamepadColorToggle();
  if (edge(11)) actions_.gamepadFxToggle(pad);
  if (edge(9)) actions_.gamepadSync(deck);

  if (edge(2)) {
    pad.sqT = now;
    pad.sqHeld = false;
  }
  if (pressed[2] && pad.sqT >= 0 && now - pad.sqT >= 0.55) {
    actions_.gamepadFxTypeList(pad, pad.sqHeld ? "next" : "show");
    pad.sqT = now;
    pad.sqHeld = true;
  }
  if (!pressed[2] && was(2)) {
    if (pad.sqHeld) actions_.gamepadFxTypeList(pad, "hide");
    else if (pad.sqT >= 0) actions_.gamepadFxBeatsCycle(pad);
    pad.sqT = -1;
    pad.sqHeld = false;
  }

  if (edge(8)) pad.shareT = now;
  if (pressed[8] && pad.shareT >= 0 && now - pad.shareT >= 0.6) {
    actions_.gamepadHelp();
    pad.shareT = -1;
  }
  if (!pressed[8] && was(8) && pad.shareT >= 0) {
    actions_.gamepadCycleMode(pad);
    pad.shareT = -1;
  }

  // ---- shoulders and triggers ----------------------------------------------------------------
  if (edge(5) && actions_.gamepadHasSelection(pad.player - 1)) {
    actions_.gamepadSelectionReset(deck, pad.cur);
    pad.r1Used = true;
  }
  if (!pressed[5]) pad.r1Used = false;
  if (pressed[5] && !pad.r1Used) actions_.gamepadVolume(pad.cur, 1, dt);
  if (pressed[4]) actions_.gamepadVolume(pad.cur, -1, dt);

  if (edge(7)) {
    actions_.gamepadSide(pad, 1);
    pad.r2T = now;
    pad.r2Down = true;
  }
  if (pressed[7] && pad.r2T >= 0 && now - pad.r2T >= 1) {
    actions_.gamepadSideHold(pad, 1);
    pad.r2T = -1;
  }
  if (!pressed[7]) {
    pad.r2T = -1;
    if (pad.r2Down) {
      pad.r2Down = false;
      actions_.gamepadSideRelease(pad, 1);
    }
  }
  if (edge(6)) {
    actions_.gamepadSide(pad, -1);
    pad.l2T = now;
    pad.l2Down = true;
  }
  if (pressed[6] && pad.l2T >= 0 && now - pad.l2T >= 1) {
    actions_.gamepadSideHold(pad, -1);
    pad.l2T = -1;
  }
  if (!pressed[6]) {
    pad.l2T = -1;
    if (pad.l2Down) {
      pad.l2Down = false;
      actions_.gamepadSideRelease(pad, -1);
    }
  }

  // ---- sticks ---------------------------------------------------------------------------------
  const double lxHold = angleHold(axes[0], axes[1]);
  if (!nav && lxHold != 0) {
    actions_.gamepadJog(pad.cur, lxHold, dt);
    pad.lxBend = true;
  } else if (pad.lxBend) {
    actions_.gamepadJogRelease();
    pad.lxBend = false;
  }
  if (!nav && std::fabs(axes[1]) > kGamepadDeadzone && std::fabs(axes[1]) > std::fabs(axes[0])) {
    const double value = (std::fabs(axes[1]) - kGamepadDeadzone) / (1 - kGamepadDeadzone) * (axes[1] > 0 ? 1 : -1);
    actions_.gamepadStick(pad, -value, dt);
  }
  if (std::fabs(axes[3]) > kGamepadDeadzone && std::fabs(axes[3]) > std::fabs(axes[2])) {
    const double value = (std::fabs(axes[3]) - kGamepadDeadzone) / (1 - kGamepadDeadzone) * (axes[3] > 0 ? 1 : -1);
    actions_.gamepadFxLevel(pad, -value, dt);
  }
  const double rxHold = angleHold(axes[2], axes[3]);
  if (rxHold != 0) actions_.gamepadZoom(rxHold, dt);

  pad.previous = pressed;
}

std::string GamepadManager::buttonLabel(int button) const {
  const bool ps = type() == GamepadType::PlayStation;
  switch (button) {
    case 0: return ps ? std::string(tr("gamepad_btn_cross")) : "A";
    case 1: return ps ? std::string(tr("gamepad_btn_circle")) : "B";
    case 2: return ps ? std::string(tr("gamepad_btn_square")) : "X";
    case 3: return ps ? "Triangle" : "Y";
    case 4: return ps ? "L1" : "LB";
    case 5: return ps ? "R1" : "RB";
    case 6: return ps ? "L2" : "LT";
    case 7: return ps ? "R2" : "RT";
    case 8: return ps ? "Share" : "View";
    case 9: return ps ? "Options" : "Menu";
    case 10: return "L3";
    case 11: return "R3";
    case 16: return std::string(tr(ps ? "gamepad_btn_ps" : "gamepad_btn_xbox"));
    default: return "B" + std::to_string(button);
  }
}

}  // namespace omapp
