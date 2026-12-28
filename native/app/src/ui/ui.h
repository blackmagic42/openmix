// Immediate-mode interface: the views are walked again for every picture and
// every event, there is no tree of widgets to keep up to date (owner: app).
//
// One walk = one PASS. A pass carries at most one event. The widget under the
// mouse is known from the previous pass, so an event is preceded by a pass
// that only looks for it; both run as soon as the event arrives, without
// waiting for the next picture. The picture itself is a pass without event.
#pragma once

#include <any>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "gfx/gfx.h"

namespace omapp {

using Id = uint64_t;
constexpr Id makeId(std::string_view name, uint64_t a = 0, uint64_t b = 0) {
  uint64_t h = 1469598103934665603ull;
  for (char c : name) h = (h ^ static_cast<uint8_t>(c)) * 1099511628211ull;
  for (uint64_t v : {a, b}) h = ((h ^ v) * 0x9e3779b97f4a7c15ull) ^ (h >> 29);
  return h ? h : 1;
}

// Keys: the upper-case letter or the digit, or one of these.
namespace key {
enum : int {
  None = 0, Backspace = 8, Tab = 9, Enter = 13, Escape = 27, Space = 32, Comma = ',', Minus = '-', Period = '.', Plus = '+',
  Left = 256, Right, Up, Down, Home, End, PageUp, PageDown, Insert, Delete,
  F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12
};
}

struct Event {
  enum Type : uint8_t { None, Press, Release, Wheel, KeyDown, KeyUp, Text, Drop };
  Type type = None;
  int button = 0;       // 0 left, 1 right, 2 middle
  float wheel = 0;      // notches, up = positive
  float sideways = 0;   // ... of the other wheel or of two fingers, right = positive
  int key = 0;          // of the current layout
  int code = 0;         // the key at this place on a US keyboard
  bool repeat = false;
  std::string text;     // UTF-8
};

struct Hit {
  bool hover = false;
  bool pressed = false;   // the left button went down on it, in this pass
  bool held = false;      // ... and is not up yet
  bool released = false;  // it came up, wherever the mouse is
  bool clicked = false;   // it came up on it
  bool doubleClicked = false;  // second press
  bool rightClicked = false;
  bool rightHeld = false; // the right button went down on it and is not up yet
  bool moved = false;     // held, and the mouse left the place of the press (3 px)
  float dx = 0, dy = 0;   // movement since the last pass while held
};

enum class Cursor : uint8_t { Arrow, Hand, Text, SizeAll, SizeWE, No };

// What is being dragged. `kind` is a bit chosen by the views.
struct DragData {
  unsigned kind = 0;
  std::string label;
  std::any value;
};
struct DropHit {
  bool over = false;     // something it accepts is above
  bool dropped = false;  // and has just been let go
  const DragData* data = nullptr;
};

struct MenuItem {
  std::string label;
  std::function<void()> run;
  bool disabled = false;
  bool checked = false;
  Color color{};       // a dot before the label
  std::string hint;    // right side
};
inline MenuItem menuSeparator() { return {}; }

class Ui {
 public:
  explicit Ui(DrawList& list) : d(list) {}

  DrawList& d;
  double now = 0;    // s, any origin
  float dt = 0;      // s since the last picture
  float mx = -1, my = -1;
  bool shift = false, ctrl = false, alt = false;
  Rect screen;

  // ---- driver (window)
  using Walk = std::function<void()>;
  void resize(float w, float h, float scale);
  void mouseMoved(float x, float y) { mx = x, my = y; }
  void mouseLeft() { mx = my = -1e6f; }
  // Runs the event through the views at once; false when nobody used it.
  bool event(const Event& e, const Walk& walk, double t);
  void picture(const Walk& walk, double t);
  Cursor cursor() const { return cursor_; }
  bool busy() const { return active_ != 0 || rightActive_ != 0; }

  // ---- widgets
  Hit hit(Id id, const Rect& r);
  // Keeps the mouse away from what is under a panel of the same layer or below.
  void block(Id id, const Rect& r) { hit(id, r); }
  float wheel(Id id, const Rect& r, float* sideways = nullptr);  // notches scrolled above it in this pass
  bool active(Id id) const { return active_ == id; }
  void release() { active_ = 0; }
  float pressX() const { return pressX_; }
  float pressY() const { return pressY_; }
  double grab = 0;  // for the widget that is held: its value when it was pressed
  void setCursor(Cursor c) { cursorNext_ = c; }
  void tip(const Hit& h, std::string_view text);
  // Moves a value towards its target; the views' only animation.
  float ease(Id id, float target, float seconds);

  // The event of this pass, until something uses it.
  const Event* pending() const { return used_ ? nullptr : e_; }
  void use() { used_ = true; }
  bool keyPressed(int k) {
    if (used_ || !e_ || e_->type != Event::KeyDown || e_->key != k) return false;
    used_ = true;
    return true;
  }

  // ---- focus (text fields)
  Id focus() const { return focus_; }
  void setFocus(Id id, bool selectAll = false);  // 0 = none
  void keepFocus() { focusSeen_ = true; }        // called by the field that has it, in every pass
  struct Edit {
    size_t caret = 0, anchor = 0;  // byte offsets
    float scroll = 0;
    double since = 0;              // last change: the caret starts to blink from here
    bool selectAll = false;
  };
  Edit edit;

  // ---- drag and drop
  void beginDrag(DragData data);
  const DragData* dragging() const { return dragging_ ? &drag_ : nullptr; }
  void cancelDrag() { dragging_ = false; }
  DropHit drop(Id id, const Rect& r, unsigned kinds);
  // Drags that come from another window: `beginDrag`, then mouseMoved, then an Event::Drop.
  void setExternalDrag(bool on) { externalDrag_ = on; }
  // True when the last pass found somewhere to drop what is being dragged.
  bool canDrop() const { return dragging_ && dropHot_ != 0; }

  // ---- menus and dialogs, above everything, drawn by overlays() at the end of the walk
  void menu(float x, float y, std::vector<MenuItem> items, float minWidth = 230);
  // A list under a box; `chosen` gets the index.
  void dropdown(Id owner, const Rect& box, std::vector<std::string> items, int selected, std::function<void(int)> chosen);
  bool menuOpen() const { return !menus_.empty(); }
  Id menuOwner() const { return menus_.empty() ? 0 : menus_.back().owner; }
  void closeMenus() { menus_.clear(); }
  // `draw` fills the screen; the last one is on top. Escape calls `cancel`, then closes it.
  int dialog(std::function<void(Ui&)> draw, std::function<void()> cancel = {});
  void closeDialog();
  bool dialogOpen() const { return !dialogs_.empty(); }
  bool dialogOpen(int id) const;  // the one that dialog() opened
  void overlays();

  // For the tests: what asked for the mouse, for the wheel and for drops in the last pass.
  using Places = std::vector<std::pair<Id, Rect>>;
  Places* places = nullptr;

 private:
  struct Menu {
    Id owner = 0;
    float x = 0, y = 0, w = 0;
    Rect avoid;  // a dropdown opens above it when there is no room below
    std::vector<MenuItem> items;
    int selected = -1;
    bool list = false;  // a dropdown: denser
    float scroll = 0;
    bool fresh = true;
  };
  struct Dialog {
    int id = 0;
    std::function<void(Ui&)> draw;
    std::function<void()> cancel;
  };
  void pass(const Event* e, const Walk& walk);
  void drawMenu();
  void drawTip();
  void drawDrag();

  const Event* e_ = nullptr;
  bool used_ = false;
  Id hot_ = 0, hotNext_ = 0;
  int hotLayer_ = -1;
  Id wheelHot_ = 0, wheelNext_ = 0;
  int wheelLayer_ = -1;
  Id active_ = 0, rightActive_ = 0;
  bool activeSeen_ = false, rightSeen_ = false;
  float lastX_ = 0, lastY_ = 0;
  float pressX_ = 0, pressY_ = 0;
  bool moved_ = false;
  Id clickId_ = 0;
  double clickAt_ = -10;
  double pictured_ = 0;  // instant of the last picture
  float clickX_ = 0, clickY_ = 0;
  bool double_ = false;
  Cursor cursor_ = Cursor::Arrow, cursorNext_ = Cursor::Arrow;

  Id focus_ = 0;
  bool focusSeen_ = false;

  bool dragging_ = false, externalDrag_ = false;
  DragData drag_;
  Id dropHot_ = 0, dropNext_ = 0;
  int dropLayer_ = -1;

  std::string tip_;
  double tipSince_ = 0;

  std::vector<Menu> menus_;
  std::vector<Dialog> dialogs_;
  int dialogIds_ = 0;
  std::unordered_map<Id, float> eased_;
};

// Different places with the same name: what is done to one is done to the other.
std::vector<std::pair<Rect, Rect>> twins(Ui::Places places);

// Lines of `text` that fit in `width`; explicit line feeds are kept.
std::vector<std::string> wrapText(DrawList& d, std::string_view text, const Font& f, float width);

}  // namespace omapp
