// Files and links dragged over the window from another program (owner: app).
#pragma once

#include "sys/win/win.h"

#include <objidl.h>
#include <oleidl.h>
#include <wrl/client.h>

#include <functional>
#include <string>
#include <vector>

namespace omapp {

struct Dropped {
  std::vector<std::string> files;  // files and folders
  std::string url;                 // a link of a browser
};

// Interface thread; `at` is on the screen.
struct DropSink {
  std::function<void(bool link)> enter;
  std::function<bool(POINT at)> over;  // false: nothing takes it there
  std::function<void()> leave;
  std::function<void(POINT at, Dropped what)> drop;
};

Microsoft::WRL::ComPtr<IDropTarget> makeDropTarget(DropSink sink);

}  // namespace omapp
