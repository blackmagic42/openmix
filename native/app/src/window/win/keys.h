// The keys of Windows, as the interface knows them (owner: app).
#pragma once

#include "sys/win/win.h"

namespace omapp {

// From the parameters of a WM_KEYDOWN; 0 = a key the interface does not use.
int layoutKey(WPARAM wp);  // what the key is for the current layout
int placeKey(LPARAM lp);   // what is written at its place on a US keyboard

}  // namespace omapp
