// Windows helpers shared by the win/ folders (owner: app).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <string_view>

namespace omapp::win {

std::wstring wide(std::string_view utf8);
std::string utf8(std::wstring_view wide);

// Owner of the dialogs.
void setMainWindow(HWND h);
HWND mainWindow();

}  // namespace omapp::win
