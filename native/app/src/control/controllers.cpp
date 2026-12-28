// Controller lifetime and the hand-off between lock-free OS queues and App.
#include "control/controllers.h"

#include <chrono>
#include <cmath>

#include "sys/trace.h"
#include "view/app.h"

namespace omapp {
namespace {

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

Controllers::Controllers(App& app)
    : app_(app),
      bends_(app),
      midi_(std::make_unique<MidiManager>(app.settings, [this](const uint8_t* bytes, size_t count) { midiPorts_.send(bytes, count); })),
      midiDeck_(app, *midi_, bends_),
      gamepadDeck_(app, bends_),
      gamepads_(gamepadDeck_) {
  midi_->onLearned = [this](const std::string& action, int deck, const std::string& key) {
    std::string label = action;
    const auto scan = [&](std::span<const MidiActionDescriptor> actions) {
      for (const MidiActionDescriptor& descriptor : actions) {
        if (action == descriptor.action) label = midiActionLabel(descriptor);
      }
    };
    scan(midiDeckActions());
    scan(midiGlobalActions());
    (void)deck;
    app_.flash(tr("midi_learned", {{"label", label}, {"key", key}}));
  };
}

Controllers::~Controllers() { stop(); }

void Controllers::start() {
  if (started_) return;
  started_ = true;
  midi_->setActions(midiDeck_);
  midiPorts_.start(app_.host.wake);
  gamepadPorts_.start(app_.host.wake);
}

void Controllers::stop() {
  if (!started_) return;
  const double now = steadySeconds();
  gamepads_.clear(now);
  gamepadDeck_.stop();
  midiDeck_.stop(now);
  gamepadPorts_.stop();
  midiPorts_.stop();
  started_ = false;
}

void Controllers::update() {
  if (!started_) return;
  const double now = steadySeconds();
  midiDeck_.time(now);
  gamepadDeck_.time(now);
  for (int d = 0; d < kDecks; d++) gamepadDeck_.setWaveRect(d, reach.waves[static_cast<size_t>(d)]);

  const uint64_t midiRevision = midiPorts_.revision();
  if (midiRevision != midiRevision_) {
    midiRevision_ = midiRevision;
    midiPorts_.endpoints(midiEndpoints_);
    std::string device;
    bool outputs = false;
    for (const sys::MidiEndpoint& endpoint : midiEndpoints_) {
      if (endpoint.input && endpoint.open && device.empty()) device = endpoint.name;
      if (!endpoint.input && endpoint.open) outputs = true;
      trace(Trace::Midi, [&] { return std::string(endpoint.input ? "in: " : "out: ") + endpoint.name + (endpoint.open ? ", open" : ", closed"); });
    }
    midi_->setDevice(device);
    // A different USB endpoint must relearn every cached lamp, even when another output stayed open.
    midi_->setOutputsAvailable(false, now);
    midi_->setOutputsAvailable(outputs, now);
  }

  for (sys::MidiMessage message; midiPorts_.next(message);) {
    const uint8_t bytes[] = {message.status, message.data1, message.data2};
    trace(Trace::Midi, [&] { return format("%02X %02X %02X, waited %.1f ms", message.status, message.data1, message.data2, (now - message.at) * 1000); });
    midi_->message(bytes, sizeof bytes, message.at, now);
  }

  const uint64_t gamepadRevision = gamepadPorts_.revision();
  if (gamepadRevision != gamepadRevision_) {
    gamepadRevision_ = gamepadRevision;
    gamepadPorts_.endpoints(gamepadEndpoints_);
    gamepadNames_.fill({});
    for (const sys::GamepadEndpoint& endpoint : gamepadEndpoints_) {
      if (endpoint.index >= 0 && endpoint.index < sys::kGamepadSlots) gamepadNames_[static_cast<size_t>(endpoint.index)] = endpoint.name;
    }
  }
  for (sys::GamepadSample sample; gamepadPorts_.next(sample);) {
    if (sample.index < 0 || sample.index >= sys::kGamepadSlots) continue;
    if (!sample.connected) {
      gamepads_.remove(sample.index, sample.at);
      continue;
    }
    GamepadState state;
    state.buttons = sample.buttons;
    state.axes = sample.axes;
    const std::string& name = gamepadNames_[static_cast<size_t>(sample.index)];
    gamepads_.update(sample.index, name.empty() ? "Xbox Controller" : name, state, sample.at);
  }
  gamepads_.poll(now);

  // One shared FX rack follows the first player currently on its column.
  for (const GamepadPlayer& pad : gamepads_.players()) {
    if (pad.connected && pad.cur.r >= 1 && pad.cur.c == 4) {
      app_.fxShown = std::min(pad.player - 1, 3);
      break;
    }
  }
  midiDeck_.update(now);
  gamepadDeck_.update(now);
}

bool Controllers::animated() const {
  if (midiDeck_.animated() || gamepadDeck_.animated()) return true;
  for (const sys::MidiEndpoint& endpoint : midiEndpoints_) {
    if (!endpoint.input && endpoint.open) return true;  // keep-alive also matters with no input port
  }
  for (const GamepadPlayer& pad : gamepads_.players()) {
    if (!pad.connected) continue;
    for (const float axis : pad.state.axes) {
      if (std::fabs(axis) > kGamepadDeadzone) return true;
    }
    for (const bool button : pad.state.buttons) {
      if (button) return true;  // repeats and long presses must keep running after the edge's wake
    }
  }
  return false;
}

}  // namespace omapp
