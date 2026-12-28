// Windows renderer of the native app (owner: app).
#pragma once

#include "gfx/gfx.h"

namespace omapp {

// `window` = the HWND to draw in, or null for an off-screen target (capture() only).
std::unique_ptr<Renderer> createD3D11Renderer(void* window, int widthPx, int heightPx, std::string* err);

}  // namespace omapp
