// What each button of a gamepad does: a page of the help (owner: app).
#pragma once

#include "ui/ui.h"

namespace omapp {

class App;

float gamepadHelpHeight(App& app, Ui& u, float width);
void gamepadHelp(App& app, Ui& u, Rect r);

}  // namespace omapp
