// MIDI device summary and the learn table, inserted as one settings row.
#include <algorithm>
#include <array>
#include <string>
#include <vector>

#include "control/controllers.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

float midiSettingsHeight(App& app) {
  if (!app.controllers) return 0;
  const int deck = app.controllers->midiSettingsDeck;
  const size_t rows = app.controllers->midi().device().empty() ? 0 : deck < 0 ? midiGlobalActions().size() : midiDeckActions().size();
  return 30 + 20 + 28 + 8 + static_cast<float>(rows) * 26 + 22;
}

void midiSettings(App& app, Ui& u, Rect r) {
  if (!app.controllers) return;
  Controllers& controllers = *app.controllers;
  MidiManager& midi = controllers.midi();
  DrawList& d = u.d;
  const Rect device = r.cutTop(30);
  if (midi.device().empty()) {
    d.text(device, tr("no_midi_device"), ui(12), theme::kDim);
  } else {
    const std::string ddj = midi.pioneer() ? std::string(tr("midi_ddj_preset")) : std::string();
    d.text(device, tr("midi_connected", {{"name", midi.device()}, {"ddj", ddj}}), ui(12), theme::kText);
  }
  d.text(r.cutTop(20), tr("midi_learn_hint"), ui(10.5f), theme::kFaint);

  std::vector<std::string> decks{"GLOBAL", "DECK 1", "DECK 2", "DECK 3", "DECK 4"};
  const Rect selector = r.cutTop(28, 8).cutLeft(220);
  select(u, makeId("midi-settings-deck"), selector, decks, controllers.midiSettingsDeck + 1, [&controllers](int index) {
    controllers.midiSettingsDeck = index - 1;
    controllers.midi().cancelLearn();
  });

  if (midi.device().empty()) return;
  const int deck = controllers.midiSettingsDeck;
  const std::span<const MidiActionDescriptor> actions = deck < 0 ? midiGlobalActions() : midiDeckActions();
  ButtonStyle small;
  small.font = ui(10, 600);
  for (size_t i = 0; i < actions.size(); i++) {
    const MidiActionDescriptor& descriptor = actions[i];
    const Rect line = r.cutTop(26);
    d.box({line.x, line.bottom() - 1, line.w, 1}, theme::kHairline);
    Rect text = line.inset(8, 3);
    const Rect clear = text.cutRight(26, 6), learn = text.cutRight(62, 8), binding = text.cutRight(92, 10);
    const std::string label = midiActionLabel(descriptor);
    d.text(text, label, ui(11.5f), theme::kText);
    const std::string bound = midi.bindingFor(descriptor.action, deck);
    d.text(binding, bound.empty() ? "—" : bound, mono(10), bound.empty() ? theme::kFaint : theme::kAccent);
    const bool learning = midi.learning() && midi.learningAction() == descriptor.action && midi.learningDeck() == deck;
    Hit h;
    if (button(u, makeId("midi-learn", static_cast<uint64_t>(deck + 1), i), learn, learning ? "…" : "Learn", small, learning, &h)) {
      midi.learn(descriptor.action, deck);
    }
    u.tip(h, tr("midi_learn_button_title"));
    if (button(u, makeId("midi-clear", static_cast<uint64_t>(deck + 1), i), clear, "✕", small, false, &h)) midi.clearBinding(descriptor.action, deck);
    u.tip(h, tr("midi_clear_binding_title"));
  }
}

}  // namespace omapp
