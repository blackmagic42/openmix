// Controls in the style of OpenMix (owner: app).
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "ui/theme.h"
#include "ui/ui.h"

namespace omapp {

struct ButtonStyle {
  Font font = ui(12, 600);
  Color top = rgb(0x15171c), bottom = rgb(0x15171c), border = rgb(0x262a31), text = rgb(0xb8c0cc);
  Color hoverTop = rgb(0x1b1e25), hoverBottom = rgb(0x1b1e25), hoverBorder = rgb(0x363c47), hoverText = rgb(0xb8c0cc);
  Color pressed = rgb(0x22262e);
  Color on = theme::kAccent, onText = theme::kWhite;
  float radius = 0;
  float opacity = 1;     // at rest
  bool onPress = false;  // acts when the button goes down (transport, pads)
};

// True when it is used. `on` = lit.
bool button(Ui& u, Id id, const Rect& r, std::string_view label, const ButtonStyle& s = {}, bool on = false, Hit* out = nullptr);
float buttonWidth(Ui& u, std::string_view label, const ButtonStyle& s = {}, float padding = 12);

// A push button that repeats while it is held: number of steps to do now.
struct Repeater {
  Id id = 0;
  double next = 0;
  int count = 0;
};
int repeatButton(Ui& u, Repeater& state, Id id, const Rect& r, std::string_view label, const ButtonStyle& s, double delay = 0.38,
                 double period = 0.075, Hit* out = nullptr);

bool checkbox(Ui& u, Id id, const Rect& r, bool& on);
// On / off switch of the settings.
bool toggle(Ui& u, Id id, const Rect& r, bool& on);

// A box that opens a list; `chosen` runs when another entry is picked.
struct SelectStyle {
  Font font = ui(11.5f);
  Color bg = theme::kPanel2, border = theme::kBorder2, text = theme::kText, hover = theme::kAccent;
  bool chevron = false;  // the lists of the Studio
};
void select(Ui& u, Id id, const Rect& r, const std::vector<std::string>& items, int selected, std::function<void(int)> chosen,
            const SelectStyle& s = {});

struct TextFieldStyle {
  Font font = ui(12);
  std::string_view placeholder;
  bool password = false;
  size_t maxLength = 1000;
};
// True when the text changed.
bool textField(Ui& u, Id id, const Rect& r, std::string& value, const TextFieldStyle& s = {});

// Rotary knob, -1..1, 0 at the top: vertical drag, double click = `reset`. True when it moved.
struct KnobStyle {
  Color mark = theme::kAccent;
  float size = 22;
  double reset = 0;
};
bool knob(Ui& u, Id id, const Rect& r, double& v, const KnobStyle& s = {});

// Channel fader (0 at the bottom), and the crossfader (0 on the left, .5 = magnet).
bool channelFader(Ui& u, Id id, const Rect& r, double& v, Color color);
bool crossFader(Ui& u, Id id, const Rect& r, double& v);

// Level with its own fall: `state` is kept by the caller.
struct Meter {
  float level = 0;
  double clipUntil = 0;
  void feed(float peak, double now, float dt, float clipAt = 0.99f);
};
void meterVertical(Ui& u, const Rect& r, const Meter& m);
void meterHorizontal(Ui& u, const Rect& r, const Meter& m);

// Vertical scrolling of a view: wheel, thumb. `content` = full height; returns the offset to draw at.
struct Scroll {
  float target = 0;
  float at = 0;
  void to(float y, float viewport, float content);  // brings a line into view
};
float scrollArea(Ui& u, Id id, const Rect& view, float content, Scroll& s, float step = 100);

}  // namespace omapp
