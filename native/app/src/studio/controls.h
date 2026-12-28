// The controls of the Studio, smaller than those of the mixer: line icons,
// buttons, dials, numbers, switches (owner: app).
// Port of src/js/studio/controls.js.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "studio/editor.h"

namespace omapp::studio {

namespace color {
constexpr Color kAccent = theme::kAccent, kOnAccent = rgb(0x071018);
constexpr Color kGlow = rgb(0x2fb9f5);  // around what is chosen, or has the keys
}

enum class Icon : uint8_t {
  None, Play, Stop, Pencil, Brush, Eraser, Scissors, Select, Mute, Magnet, Undo, Redo, Plus, Copy, Trash, Close,
  Keyboard, Browser, Rack, Piano, Timeline, Wave, Drum, Song, Pattern,
};
void icon(DrawList& d, const Rect& r, Icon i, float size, Color c);  // in the middle of r

struct PushStyle {
  Color on = color::kAccent, onText = color::kOnAccent;
  Color text = color::kDim, border = color::kLine2;
  Font font = ui(10, 700, 0.4f);
  float icon = 16;
  bool ghost = false;  // no box at rest
};
// True when it is used. The icon comes before the text.
bool push(Ui& u, Id id, const Rect& r, Icon i, std::string_view text, bool on = false, std::string_view tip = {}, const PushStyle& s = {});
float pushWidth(Ui& u, Icon i, std::string_view text, const PushStyle& s = {});

// Buttons joined in one box: the one that is used, else -1.
struct Segment {
  Icon icon = Icon::None;
  std::string text, tip;
};
float segmentsWidth(Ui& u, const std::vector<Segment>& parts, const PushStyle& s = {});
int segments(Ui& u, Id id, const Rect& r, const std::vector<Segment>& parts, int on, const PushStyle& s = {});

// What the hand did to a value in this pass; Done: it let go, one step of the undo.
enum class Turn : uint8_t { None, Moving, Done };

// The gesture in progress on a dial or a number, kept by the view.
struct Grip {
  Id id = 0;
  double at = 0;      // before it is rounded to a step
  double from = 0;    // the value when it was taken
  Id typing = 0;      // the number that is being typed
  std::string text;
};

struct DialStyle {
  double min = 0, max = 1, def = 0, step = 0;
  bool log = false;      // min > 0
  bool bipolar = false;  // filled from the middle
  float size = 30;
  Color ink = color::kAccent;
  std::string_view label;                   // under it, in small capitals
  std::string_view title;                   // of the tip, when there is no label
  std::function<std::string(double)> text;  // the value, as it is read
};
// Up and down, Shift = fine; wheel; double click = `def`.
Turn dial(Ui& u, Grip& g, Id id, const Rect& r, double& v, const DialStyle& s);
float dialWidth(Ui& u, std::string_view label, float size = 30);

struct NumberStyle {
  double min = 0, max = 100, step = 1;
  int decimals = 0;
  Font font = display(13, 700);
  Align align = Align::Right;
  std::function<std::string(double)> name;  // "C4" instead of 60
};
// Dragged like a dial; double click = typed.
Turn number(Ui& u, Grip& g, Id id, const Rect& r, double& v, const NumberStyle& s, std::string_view tip = {});

void pick(Ui& u, Id id, const Rect& r, const std::vector<std::string>& items, int selected, std::function<void(int)> chosen,
          std::string_view tip = {});
float pickWidth(Ui& u, const std::vector<std::string>& items, float most = 150);  // its longest text is read in full
bool flip(Ui& u, Id id, const Rect& r, bool& on, std::string_view tip = {});      // a switch, at the left of r

inline Font labelFont() { return ui(8.5f, 600, 0.425f); }

}  // namespace omapp::studio
