// Demucs and the stems cache in the settings page.
#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "stems/separator.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

namespace {

struct StemsSettingsState {
  App* owner = nullptr;
  std::string cap;
  uint64_t bytes = 0;
  int tracks = 0;
  double asked = -100;
  bool clearing = false;
};

StemsSettingsState& settingsState(App& app) {
  static StemsSettingsState state;
  if (state.owner != &app) state = StemsSettingsState{&app};
  return state;
}

void askUsage(App& app, StemsSettingsState& state, bool force = false) {
  if (!force && app.now() - state.asked < 5) return;
  state.asked = app.now();
  app.separator->usage([&app, &state](uint64_t bytes, int tracks) {
    if (state.owner != &app) return;
    state.bytes = bytes;
    state.tracks = tracks;
  });
}

}  // namespace

float stemsSettingsHeight(App& app) {
  return app.separator ? 126.0f : 0.0f;
}

void stemsSettings(App& app, Ui& u, const Rect& r) {
  if (!app.separator) return;
  StemsSettingsState& state = settingsState(app);
  if (state.cap.empty()) state.cap = fixed(app.separator->capGb(), 1);
  askUsage(app, state);
  Rect rest = r;

  // ---- cache size and use
  Rect capLine = rest.cutTop(30);
  Rect number = capLine.cutRight(86, 12);
  u.d.text(capLine, tr("privacy_stems_cap_label"), ui(12), theme::kText);
  if (textField(u, makeId("stems cache cap"), number, state.cap)) {
    const std::string cleaned = state.cap;
    char* end = nullptr;
    const double gb = std::strtod(cleaned.c_str(), &end);
    if (end != cleaned.c_str() && end && *end == '\0' && gb > 0 && gb <= 1024) app.separator->setCapGb(gb);
  }
  const double shownBytes = static_cast<double>(state.bytes);
  u.d.text(rest.cutTop(24), tr("privacy_usage_stems", {{"size", sizeText(shownBytes)}, {"n", state.tracks},
                                                       {"max", sizeText(app.separator->capGb() * 1073741824.0)}}),
           ui(11.5f), theme::kDim);

  // ---- clearing never touches the read-only Electron cache
  Rect clearLine = rest.cutTop(32, 4);
  const std::string clearLabel = std::string(tr(state.clearing ? "stems_clearing" : "privacy_clear_stems_btn"));
  if (button(u, makeId("stems clear cache"), clearLine.cutLeft(buttonWidth(u, clearLabel) + 12), clearLabel, {}, state.clearing)) {
    app.choose(std::string(tr("privacy_clear_stems_btn")), std::string(tr("stems_clear_confirm")),
               {{std::string(tr("privacy_clear_stems_btn")), [&app, &state] {
                   if (state.clearing) return;
                   state.clearing = true;
                   app.separator->clear([&app, &state] {
                     if (state.owner != &app) return;
                     state.clearing = false;
                     const uint64_t before = state.bytes;
                     state.bytes = 0;
                     state.tracks = 0;
                     app.flash(tr("privacy_clear_stems_done", {{"size", sizeText(static_cast<double>(before))}}));
                     askUsage(app, state, true);
                   });
                 }},
                {std::string(tr("cancel")), nullptr}},
               true);
  }

  // ---- the interpreter that will actually run Demucs
  const DemucsInfo python = app.separator->python();
  const std::string interpreter = python.python.empty() ? std::string(tr("stems_python_missing"))
                                                        : tr("stems_python_found", {{"path", python.python},
                                                                                     {"device", python.cuda ? "CUDA" : "CPU"}});
  u.d.text(rest.cutTop(30, 4), interpreter, ui(11), python.python.empty() ? theme::kFaint : theme::kDim);
}

}  // namespace omapp
