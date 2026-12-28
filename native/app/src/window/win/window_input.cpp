#include "window/win/window.h"

#include <imm.h>
#include <ole2.h>
#include <tpcshrd.h>
#include <windowsx.h>

#include <algorithm>
#include <memory>

#include "window/win/keys.h"

namespace omapp {

namespace {

constexpr float kAway = -1e6f;           // the mouse is somewhere else
constexpr double kMovesApart = 0.002;    // a mouse can send thousands of moves per second

bool down(int key) { return GetKeyState(key) < 0; }

HCURSOR shape(Cursor c) {
  const wchar_t* name = IDC_ARROW;
  switch (c) {
    case Cursor::Arrow: break;
    case Cursor::Hand: name = IDC_HAND; break;
    case Cursor::Text: name = IDC_IBEAM; break;
    case Cursor::SizeAll: name = IDC_SIZEALL; break;
    case Cursor::SizeWE: name = IDC_SIZEWE; break;
    case Cursor::No: name = IDC_NO; break;
  }
  return LoadCursorW(nullptr, name);
}

// The tracks among what was dropped; those of a folder, in the order of the Explorer.
std::vector<TrackPtr> tracksOf(const std::vector<std::string>& files) {
  std::vector<TrackPtr> out;
  for (const std::string& path : files) {
    sys::Entry e;
    if (!sys::info(path, e)) continue;
    std::vector<sys::Entry> found{e};
    if (e.dir) {
      found.clear();
      sys::list(path, found);
      std::sort(found.begin(), found.end(), [](const sys::Entry& a, const sys::Entry& b) { return sys::sortKey(a.name) < sys::sortKey(b.name); });
    }
    for (const sys::Entry& f : found) {
      if (!f.dir && isAudio(f.path)) out.push_back(trackOf(f));
    }
  }
  return out;
}

}  // namespace

Window::Answer Window::input(UINT m, WPARAM wp, LPARAM lp) {
  if (!running_) return {};
  const auto client = [this, lp] {
    x_ = static_cast<float>(GET_X_LPARAM(lp)) / scale_;
    y_ = static_cast<float>(GET_Y_LPARAM(lp)) / scale_;
  };
  switch (m) {
    case WM_MOUSEMOVE: moved(wp, lp); return 0;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
      client();
      button(0, m == WM_LBUTTONDOWN);
      return 0;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
      client();
      button(1, m == WM_RBUTTONDOWN);
      return 0;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
      client();
      button(2, m == WM_MBUTTONDOWN);
      return 0;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL: {
      at({GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
      Event e;
      e.type = Event::Wheel;
      (m == WM_MOUSEWHEEL ? e.wheel : e.sideways) = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA;
      send(std::move(e));
      return 0;
    }
    case WM_MOUSELEAVE:
      tracked_ = false;
      if (!held_) x_ = y_ = kAway;
      dirty_ = true;
      return 0;
    case WM_CAPTURECHANGED:
      letButtonsGo();
      return 0;
    case WM_SETCURSOR:
      if (LOWORD(lp) != HTCLIENT) return {};
      SetCursor(shape(cursor_));
      return TRUE;
    // A finger that stays on a pad is not a right click, and does not make it wait.
    case WM_TABLET_QUERYSYSTEMGESTURESTATUS:
      return TABLET_DISABLE_PRESSANDHOLD | TABLET_DISABLE_PENTAPFEEDBACK | TABLET_DISABLE_PENBARRELFEEDBACK | TABLET_DISABLE_FLICKS;

    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP: return keyed(m, wp, lp);
    case WM_CHAR: typed(static_cast<wchar_t>(wp)); return 0;
    case WM_SYSCHAR: return wp == VK_SPACE ? Answer() : Answer(0);  // the menu of the window, or a beep
    case WM_KILLFOCUS:
      half_ = 0;
      enter([this] { app_->letGo(); });
      dirty_ = true;
      return 0;
    default: return {};
  }
}

// A gesture, with what the mouse and the keys were when it arrived.
void Window::send(Event e) {
  touched();
  passedAt_ = touchedAt_;
  enter([this, e = std::move(e), x = x_, y = y_, shift = down(VK_SHIFT), ctrl = down(VK_CONTROL), alt = down(VK_MENU), graph = down(VK_RMENU)] {
    ui_->mouseMoved(x, y);
    ui_->shift = shift;
    ui_->ctrl = ctrl && !(graph && alt);  // AltGr is Ctrl and Alt
    ui_->alt = alt && !(graph && ctrl);
    app_->input(e);
  });
}

// The same for a picture.
void Window::aim() {
  const bool ctrl = down(VK_CONTROL), alt = down(VK_MENU), graph = down(VK_RMENU);
  ui_->mouseMoved(x_, y_);
  ui_->shift = down(VK_SHIFT);
  ui_->ctrl = ctrl && !(graph && alt);
  ui_->alt = alt && !(graph && ctrl);
}

void Window::touched() {
  touchedAt_ = seconds();
  dirty_ = true;
}

void Window::at(POINT screen) {
  ScreenToClient(h_, &screen);
  x_ = static_cast<float>(screen.x) / scale_;
  y_ = static_cast<float>(screen.y) / scale_;
}

// ---- mouse --------------------------------------------------------------------------

void Window::moved(WPARAM wp, LPARAM lp) {
  if ((held_ & 1) && !(wp & MK_LBUTTON)) letButtonsGo();  // it came up without a word
  const float x = static_cast<float>(GET_X_LPARAM(lp)) / scale_, y = static_cast<float>(GET_Y_LPARAM(lp)) / scale_;
  if (x == x_ && y == y_) return;  // the system repeats them
  x_ = x;
  y_ = y;
  touched();
  if (!tracked_) {
    TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h_, 0};
    tracked_ = TrackMouseEvent(&t) != 0;
  }
  // What the hand holds follows it at once; the rest can wait for the picture.
  if (ui_->busy() && touchedAt_ - passedAt_ >= kMovesApart) send({});
}

void Window::button(int n, bool isDown) {
  const unsigned bit = 1u << n;
  if (isDown == ((held_ & bit) != 0)) return;
  held_ ^= bit;
  if (held_ == bit && isDown) SetCapture(h_);
  Event e;
  e.type = isDown ? Event::Press : Event::Release;
  e.button = n;
  send(std::move(e));
  if (held_) return;
  if (GetCapture() == h_) ReleaseCapture();
  RECT r{};
  GetClientRect(h_, &r);
  const auto w = static_cast<float>(r.right) / scale_, h = static_cast<float>(r.bottom) / scale_;
  if (x_ < 0 || y_ < 0 || x_ >= w || y_ >= h) x_ = y_ = kAway;
}

void Window::letButtonsGo() {
  for (int n = 0; n < 3; n++) {
    if (held_ >> n & 1) button(n, false);
  }
}

// ---- keyboard -----------------------------------------------------------------------

Window::Answer Window::keyed(UINT m, WPARAM wp, LPARAM lp) {
  const bool isDown = m == WM_KEYDOWN || m == WM_SYSKEYDOWN, system = m == WM_SYSKEYDOWN || m == WM_SYSKEYUP;
  const bool repeat = isDown && (lp & 1 << 30);
  if (wp == VK_PROCESSKEY || (system && (wp == VK_F4 || wp == VK_SPACE))) return {};
  if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU) {
    touched();
    return 0;
  }
  if (wp == VK_F12 || (system && wp == VK_RETURN)) {
    if (isDown && !repeat) toggleFull();
    return 0;
  }
  Event e;
  e.type = isDown ? Event::KeyDown : Event::KeyUp;
  e.key = layoutKey(wp);
  e.code = placeKey(lp);
  e.repeat = repeat;
  if (!e.key && !e.code) return {};
  send(std::move(e));
  return 0;
}

void Window::typed(wchar_t c) {
  if (IS_HIGH_SURROGATE(c)) {
    half_ = c;
    return;
  }
  std::wstring s(1, c);
  if (IS_LOW_SURROGATE(c)) s.insert(s.begin(), half_);
  half_ = 0;
  if (c < 32 || c == 127 || !ui_->focus()) return;
  Event e;
  e.type = Event::Text;
  e.text = win::utf8(s);
  send(std::move(e));
}

void Window::showCursor() {
  if (const Cursor c = ui_->cursor(); c != cursor_) {
    cursor_ = c;
    if (held_ || tracked_) SetCursor(shape(c));
  }
  // An input method would keep the letters that are shortcuts for itself.
  if (const bool typing = ui_->focus() != 0; typing != typing_) {
    typing_ = typing;
    ImmAssociateContextEx(h_, nullptr, typing ? IACE_DEFAULT : 0);
  }
}

// ---- files and links from another program -------------------------------------------

void Window::acceptDrops() {
  DropSink s;
  s.enter = [this](bool link) {
    enter([this, link] {
      ui_->cancelDrag();
      ui_->setExternalDrag(true);
      if (link) ui_->beginDrag({kDragUrl, {}, std::string()});
      else ui_->beginDrag({kDragTracks, {}, DragTracks{}});
    });
  };
  s.over = [this](POINT p) {
    at(p);
    send({});
    enter([this] { droppable_ = ui_->canDrop(); });
    return droppable_;
  };
  s.leave = [this] {
    x_ = y_ = kAway;
    dirty_ = true;
    enter([this] {
      ui_->setExternalDrag(false);
      ui_->cancelDrag();
      ui_->mouseLeft();
    });
  };
  s.drop = [this](POINT p, Dropped what) { dropped(p, std::move(what)); };
  const auto target = makeDropTarget(std::move(s));
  RegisterDragDrop(h_, target.Get());
}

void Window::dropped(POINT p, Dropped what) {
  SetForegroundWindow(h_);  // the keyboard follows the files
  const auto letGo = [this, p](DragData data) {
    at(p);
    enter([this, data = std::move(data)] {
      ui_->cancelDrag();
      ui_->setExternalDrag(true);
      ui_->beginDrag(data);
    });
    Event e;
    e.type = Event::Drop;
    send(std::move(e));
  };
  if (!what.url.empty()) {
    letGo({kDragUrl, what.url, what.url});
    return;
  }
  app_->workers.run([files = std::move(what.files)] { return tracksOf(files); },
                    [letGo](std::vector<TrackPtr> tracks) { letGo({kDragTracks, {}, DragTracks{std::move(tracks), nullptr}}); });
}

}  // namespace omapp
