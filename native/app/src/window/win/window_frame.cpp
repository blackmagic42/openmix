#include "window/win/window.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace omapp {

namespace {

constexpr float kWidth = 1720, kHeight = 990;     // the first time, logical
constexpr float kNeededW = 1180, kNeededH = 720;  // by the interface: it is drawn smaller in a window without that room
constexpr float kLeastW = 800, kLeastH = 490;
constexpr float kEdge = 4, kCorner = 12;  // of the upper border, which is over the content

// The button under the mouse, as Host counts them.
int buttonOf(WPARAM hit) { return hit == HTMINBUTTON ? 1 : hit == HTMAXBUTTON ? 2 : hit == HTCLOSE ? 3 : 0; }

MONITORINFO screenOf(HWND h) {
  MONITORINFO m{};
  m.cbSize = sizeof m;
  GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &m);
  return m;
}

// A taskbar that hides comes back when the mouse touches the edge of the screen: it has to be reached.
void leaveTaskbar(HWND h, RECT& r) {
  APPBARDATA bar{};
  bar.cbSize = sizeof bar;
  if (!(SHAppBarMessage(ABM_GETSTATE, &bar) & ABS_AUTOHIDE)) return;
  bar.rc = screenOf(h).rcMonitor;
  const auto hidden = [&bar](UINT edge) {
    bar.uEdge = edge;
    return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar) ? 2 : 0;
  };
  r.left += hidden(ABE_LEFT);
  r.top += hidden(ABE_TOP);
  r.right -= hidden(ABE_RIGHT);
  r.bottom -= hidden(ABE_BOTTOM);
}

}  // namespace

Window::Answer Window::frame(UINT m, WPARAM wp, LPARAM lp) {
  switch (m) {
    case WM_CREATE: {
      const BOOL dark = TRUE;
      const COLORREF edge = RGB(38, 43, 56);
      DwmSetWindowAttribute(h_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
      DwmSetWindowAttribute(h_, DWMWA_BORDER_COLOR, &edge, sizeof edge);
      SetWindowPos(h_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
      return 0;
    }
    // The content takes the place of the title bar; the other borders stay those of the system.
    case WM_NCCALCSIZE: {
      if (!wp) return {};
      if (full_) return 0;
      RECT& r = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp)->rgrc[0];
      const LONG top = r.top;
      DefWindowProcW(h_, m, wp, lp);
      r.top = top;
      if (IsZoomed(h_)) {
        const UINT dpi = GetDpiForWindow(h_);
        r.top += GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);  // out of the screen
        leaveTaskbar(h_, r);
      }
      return 0;
    }
    case WM_NCACTIVATE: return DefWindowProcW(h_, m, wp, -1);  // nothing to draw
    case WM_NCHITTEST: return hitTest(lp);

    case WM_NCMOUSEMOVE:
      if (const int b = buttonOf(wp); b != host_.hotButton) {
        host_.hotButton = b;
        dirty_ = true;
      }
      if (!frameTracked_) {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE | TME_NONCLIENT, h_, 0};
        frameTracked_ = TrackMouseEvent(&t) != 0;
      }
      return {};
    case WM_NCMOUSELEAVE:
      frameTracked_ = false;
      host_.hotButton = host_.pressedButton = 0;
      dirty_ = true;
      return {};
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
      enter([this] { ui_->closeMenus(); });
      dirty_ = true;
      if (const int b = buttonOf(wp)) {
        host_.hotButton = host_.pressedButton = b;
        return 0;
      }
      // Before it moves the window the system waits for the mouse, up to half a second, without a picture.
      if (m == WM_NCLBUTTONDOWN && wp == HTCAPTION) {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h_, &p);
        PostMessageW(h_, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
      }
      return {};
    case WM_NCLBUTTONUP: {
      const int was = std::exchange(host_.pressedButton, 0);
      if (!was) return {};
      dirty_ = true;
      if (was == buttonOf(wp)) pressed(was);
      return 0;
    }

    case WM_SYSCOMMAND: {
      const WPARAM what = wp & 0xfff0;
      if (what == SC_KEYMENU && lp != VK_SPACE) return 0;  // Alt and F10 are ours
      if (full_ && !IsIconic(h_) && (what == SC_RESTORE || what == SC_MAXIMIZE)) {
        toggleFull();
        return 0;
      }
      return {};
    }
    case WM_ACTIVATE:
      host_.focused = LOWORD(wp) != WA_INACTIVE;
      dirty_ = true;
      return {};

    case WM_GETMINMAXINFO:
      reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {std::lround(kLeastW * dpiScale()), std::lround(kLeastH * dpiScale())};
      return 0;
    case WM_SIZE:
      // On its way back from the taskbar the window can go through the size it has there.
      if (placing_ || wp == SIZE_MINIMIZED || LOWORD(lp) < kLeastW / 2) return 0;
      host_.maximized = full_ || wp == SIZE_MAXIMIZED;
      fit();
      follow();
      return 0;
    case WM_EXITSIZEMOVE:
      enter([this] { savePlace(); });
      return {};
    case WM_DPICHANGED:
      if (!placing_ && !full_) {
        const RECT& r = *reinterpret_cast<const RECT*>(lp);
        SetWindowPos(h_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
      }
      fit();
      return 0;
    case WM_DISPLAYCHANGE:
      if (full_) coverScreen();
      dirty_ = true;
      return {};
    default: return {};
  }
}

LRESULT Window::hitTest(LPARAM lp) const {
  const LRESULT r = DefWindowProcW(h_, WM_NCHITTEST, 0, lp);
  if (r != HTCLIENT || !running_) return r;
  POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
  ScreenToClient(h_, &p);
  if (!full_ && !IsZoomed(h_) && static_cast<float>(p.y) < kEdge * dpiScale()) {
    RECT c{};
    GetClientRect(h_, &c);
    const LONG corner = std::lround(kCorner * dpiScale());
    return p.x < corner ? HTTOPLEFT : p.x >= c.right - corner ? HTTOPRIGHT : HTTOP;
  }
  const float x = static_cast<float>(p.x) / scale_, y = static_cast<float>(p.y) / scale_;
  constexpr LRESULT kButtons[] = {HTMINBUTTON, HTMAXBUTTON, HTCLOSE};
  for (size_t i = 0; i < app_->windowButtons.size(); i++) {
    if (app_->windowButtons[i].contains(x, y)) return kButtons[i];
  }
  return !full_ && app_->isCaption(x, y) ? HTCAPTION : HTCLIENT;
}

void Window::pressed(int button) {
  if (button == 1) PostMessageW(h_, WM_SYSCOMMAND, SC_MINIMIZE, 0);
  if (button == 2) PostMessageW(h_, WM_SYSCOMMAND, full_ || IsZoomed(h_) ? SC_RESTORE : SC_MAXIMIZE, 0);
  if (button == 3) PostMessageW(h_, WM_CLOSE, 0, 0);
}

// ---- size and place -----------------------------------------------------------------

void Window::fit() {
  const auto apply = [this] {
    RECT r{};
    GetClientRect(h_, &r);
    if (r.right < 1 || r.bottom < 1) return;
    const auto w = static_cast<float>(r.right), h = static_cast<float>(r.bottom);
    const float room = std::min(w / kNeededW, h / kNeededH);
    scale_ = room < dpiScale() ? std::max(0.5f, std::floor(room * 64) / 64) : dpiScale();
    if (renderer_) renderer_->resize(r.right, r.bottom);
    ui_->resize(w / scale_, h / scale_, scale_);
    dirty_ = true;
  };
  if (running_) enter(apply);
  else apply();
}

// Where it was the last time. It appears with its first picture in it.
void Window::place(int show) {
  int x = 0, y = 0, w = 0, h = 0, zoomed = 0;
  placing_ = true;
  WINDOWPLACEMENT p{};
  p.length = sizeof p;
  if (sscanf_s(app_->settings.text("window", "").c_str(), "%d %d %d %d %d", &x, &y, &w, &h, &zoomed) == 5 && w > 0 && h > 0) {
    p.showCmd = SW_HIDE;
    p.rcNormalPosition = {x, y, x + w, y + h};
    SetWindowPlacement(h_, &p);
  } else {
    const RECT r = screenOf(h_).rcWork;
    const int roomW = r.right - r.left, roomH = r.bottom - r.top;
    w = static_cast<int>(std::lround(kWidth * dpiScale()));
    h = static_cast<int>(std::lround(kHeight * dpiScale()));
    zoomed = w > roomW || h > roomH;
    if (zoomed) w = roomW * 9 / 10, h = roomH * 9 / 10;
    SetWindowPos(h_, nullptr, r.left + (roomW - w) / 2, r.top + (roomH - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
  }

  const BOOL on = TRUE, off = FALSE;
  DwmSetWindowAttribute(h_, DWMWA_CLOAK, &on, sizeof on);
  if (show == SW_MINIMIZE || show == SW_SHOWMINIMIZED || show == SW_SHOWMINNOACTIVE) {
    GetWindowPlacement(h_, &p);
    p.flags = zoomed ? WPF_RESTORETOMAXIMIZED : 0;
    p.showCmd = static_cast<UINT>(show);
    SetWindowPlacement(h_, &p);
  } else {
    const bool quiet = show == SW_SHOWNOACTIVATE || show == SW_SHOWNA;
    ShowWindow(h_, quiet ? show : zoomed || show == SW_SHOWMAXIMIZED ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    // The program that starts it can ask for the first call to do nothing: it could not be reached any more.
    if (!IsWindowVisible(h_)) ShowWindow(h_, SW_SHOWNORMAL);
  }
  placing_ = false;
  host_.maximized = IsZoomed(h_) != 0;
  fit();
  follow();
  DwmFlush();
  DwmSetWindowAttribute(h_, DWMWA_CLOAK, &off, sizeof off);
}

void Window::savePlace() {
  WINDOWPLACEMENT p{};
  p.length = sizeof p;
  if (full_) p = before_;
  else if (!GetWindowPlacement(h_, &p)) return;
  const RECT& r = p.rcNormalPosition;
  const bool zoomed = p.showCmd == SW_SHOWMAXIMIZED || (p.showCmd == SW_SHOWMINIMIZED && (p.flags & WPF_RESTORETOMAXIMIZED));
  app_->settings.setText("window", format("%ld %ld %ld %ld %d", r.left, r.top, r.right - r.left, r.bottom - r.top, zoomed));
}

// ---- full screen --------------------------------------------------------------------

void Window::toggleFull() {
  const LONG_PTR style = GetWindowLongPtrW(h_, GWL_STYLE);
  placing_ = true;  // one picture at the end, not one per step
  if (!full_) {
    before_.length = sizeof before_;
    GetWindowPlacement(h_, &before_);
    full_ = true;
    SetWindowLongPtrW(h_, GWL_STYLE, style & ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW | WS_MAXIMIZE));
    coverScreen();
  } else {
    full_ = false;
    SetWindowLongPtrW(h_, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
    SetWindowPlacement(h_, &before_);
    SetWindowPos(h_, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
  }
  placing_ = false;
  host_.maximized = full_ || IsZoomed(h_);
  fit();
  follow();
}

void Window::coverScreen() {
  const RECT r = screenOf(h_).rcMonitor;
  SetWindowPos(h_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
}

}  // namespace omapp
