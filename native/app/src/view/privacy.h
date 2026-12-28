// What OpenMix keeps on this PC, and how to make it forget (owner: app).
#pragma once

#include <string>

#include "ui/widgets.h"

namespace omapp {

class App;

float privacySettingsHeight(App& app);
void privacySettings(App& app, Ui& u, const Rect& r);

// Empties the data folder when this was asked before the last stop. Before anything is opened in it.
bool wipeIfAsked(const std::string& dataDir);
// The same at once, and yt-dlp too: for the uninstaller. False when something could not go.
bool eraseData(const std::string& dataDir);

}  // namespace omapp
