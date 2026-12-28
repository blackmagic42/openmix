// The buttons carry the names of the gamepad that is plugged in, else those of both kinds.
#include "view/gamepad_help.h"

#include <array>
#include <string>
#include <vector>

#include "control/controllers.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

namespace {

constexpr float kLine = 18, kKeys = 170;
constexpr size_t kRows = 15;

std::string nameOf(App& app, int button) {
  if (app.controllers && !app.controllers->gamepadEndpoints().empty()) return app.controllers->gamepads().buttonLabel(button);
  static constexpr std::array<std::string_view, 12> kNames{"help_btn_cross", "help_btn_circle", "help_btn_square",  "help_btn_triangle",
                                                           "help_btn_l1",    "help_btn_r1",     "help_btn_l2",      "help_btn_r2",
                                                           "help_btn_share", "help_btn_options", "help_btn_l3",     "help_btn_r3"};
  return std::string(tr(button == 16 ? "help_btn_ps_xbox" : kNames[static_cast<size_t>(button)]));
}

std::array<std::string, kRows> buttons(App& app) {
  const auto b = [&](int i) { return nameOf(app, i); };
  const std::string brief(tr("help_btn_short_suffix"));
  return {std::string(tr("help_cross_dpad_label")),
          b(16),
          b(6) + " / " + b(7),
          b(8) + brief,
          b(2),
          std::string(tr("help_stick_right_label")),
          b(11),
          b(10),
          b(4) + " / " + b(5),
          std::string(tr("help_stick_left_label")),
          b(9),
          b(0),
          b(1) + brief,
          b(3),
          std::string(tr("help_navigation_label"))};
}

std::vector<std::string> sentence(Ui& u, size_t row, float width) {
  return wrapText(u.d, tr("help_row" + std::to_string(row + 1) + "_desc"), ui(12), width - kKeys - 16);
}

}  // namespace

float gamepadHelpHeight(App&, Ui& u, float width) {
  float height = 0;
  for (size_t i = 0; i < kRows; i++) height += kLine * static_cast<float>(sentence(u, i, width).size()) + 10;
  return height;
}

void gamepadHelp(App& app, Ui& u, Rect r) {
  const std::array<std::string, kRows> names = buttons(app);
  for (size_t i = 0; i < kRows; i++) {
    const std::vector<std::string> text = sentence(u, i, r.w);
    Rect line = r.cutTop(kLine * static_cast<float>(text.size()) + 10);
    u.d.box({line.x, line.bottom() - 1, line.w, 1}, theme::kHairline);
    line = line.inset(8, 5);
    u.d.text(line.cutLeft(kKeys).cutTop(kLine), names[i], ui(12, 800), theme::kAccent);
    for (const std::string& s : text) u.d.text(line.cutTop(kLine), s, ui(12), theme::kText);
  }
}

}  // namespace omapp
