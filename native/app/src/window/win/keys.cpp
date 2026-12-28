#include "window/win/keys.h"

#include <string_view>

#include "ui/ui.h"

namespace omapp {

int layoutKey(WPARAM wp) {
  const auto vk = static_cast<UINT>(wp);
  switch (vk) {
    case VK_BACK: return key::Backspace;
    case VK_TAB: return key::Tab;
    case VK_RETURN: return key::Enter;
    case VK_ESCAPE: return key::Escape;
    case VK_SPACE: return key::Space;
    case VK_LEFT: return key::Left;
    case VK_RIGHT: return key::Right;
    case VK_UP: return key::Up;
    case VK_DOWN: return key::Down;
    case VK_HOME: return key::Home;
    case VK_END: return key::End;
    case VK_PRIOR: return key::PageUp;
    case VK_NEXT: return key::PageDown;
    case VK_INSERT: return key::Insert;
    case VK_DELETE: return key::Delete;
    case VK_ADD:
    case VK_OEM_PLUS: return key::Plus;
    case VK_SUBTRACT: return key::Minus;
    case VK_DECIMAL: return key::Period;
    default: break;
  }
  if (vk >= VK_F1 && vk <= VK_F12) return key::F1 + static_cast<int>(vk - VK_F1);
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return '0' + static_cast<int>(vk - VK_NUMPAD0);
  // The signs move with the layout: on a French keyboard "-" is the key of the 6.
  const UINT sign = MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR);
  if (sign == '+' || sign == '-' || sign == ',' || sign == '.') return static_cast<int>(sign);
  return (vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') ? static_cast<int>(vk) : key::None;
}

int placeKey(LPARAM lp) {
  if ((lp >> 24) & 1) return key::None;  // the arrows, the right Ctrl...: layoutKey says it all
  const auto scan = static_cast<size_t>((lp >> 16) & 0xff);
  constexpr std::string_view kPlaces = "1234567890....QWERTYUIOP....ASDFGHJKL.....ZXCVBNM";
  if (scan >= 0x02 && scan - 0x02 < kPlaces.size() && kPlaces[scan - 0x02] != '.') return kPlaces[scan - 0x02];
  if (scan == 0x39) return key::Space;
  if (scan >= 0x3B && scan <= 0x44) return key::F1 + static_cast<int>(scan - 0x3B);
  return scan == 0x57 ? key::F11 : scan == 0x58 ? key::F12 : key::None;
}

}  // namespace omapp
