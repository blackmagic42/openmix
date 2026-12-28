#include "ui/widgets.h"

#include <algorithm>
#include <cmath>

#include "sys/sys.h"

namespace omapp {

// ---- buttons ---------------------------------------------------------------------

bool button(Ui& u, Id id, const Rect& r, std::string_view label, const ButtonStyle& s, bool on, Hit* out) {
  const Hit h = u.hit(id, r);
  if (out) *out = h;
  Color top = s.top, bottom = s.bottom, border = s.border, text = s.text;
  if (on) {
    top = bottom = border = s.on;
    text = s.onText;
  } else if (h.held && (h.hover || s.onPress)) {
    top = bottom = s.pressed;
    border = s.hoverBorder;
    text = s.hoverText;
  } else if (h.hover) {
    top = s.hoverTop;
    bottom = s.hoverBottom;
    border = s.hoverBorder;
    text = s.hoverText;
  }
  if (h.hover) u.setCursor(Cursor::Hand);
  u.d.pushAlpha(on || h.hover ? 1.0f : s.opacity);
  u.d.box(r, top, bottom, border, 1, s.radius);
  if (!label.empty()) u.d.text(r, label, s.font, text, Align::Center);
  u.d.popAlpha();
  return s.onPress ? h.pressed : h.clicked;
}

float buttonWidth(Ui& u, std::string_view label, const ButtonStyle& s, float padding) {
  return std::ceil(u.d.width(label, s.font)) + padding * 2;
}

int repeatButton(Ui& u, Repeater& state, Id id, const Rect& r, std::string_view label, const ButtonStyle& s, double delay, double period,
                 Hit* out) {
  ButtonStyle style = s;
  style.onPress = true;
  Hit h;
  const bool pressed = button(u, id, r, label, style, false, &h);
  if (out) *out = h;
  if (pressed) {
    state = {id, u.now + delay, 1};
    return 1;
  }
  if (state.id != id) return 0;
  if (!h.held) {
    state.id = 0;
    return 0;
  }
  int steps = 0;
  while (u.now >= state.next && steps < 8) {
    state.next += period;
    state.count++;
    steps++;
  }
  if (steps == 8) state.next = u.now + period;  // the pictures were late: no burst
  return steps;
}

bool checkbox(Ui& u, Id id, const Rect& r, bool& on) {
  const Hit h = u.hit(id, r);
  const Rect box = r.centered(14, 14);
  u.d.box(box, on ? theme::kAccent : theme::kInset, on || h.hover ? theme::kAccent : theme::kBorder2, 2);
  if (on) {
    u.d.line({box.x + 3.5f, box.cy()}, {box.x + 6, box.bottom() - 4}, theme::kWhite, 1.6f);
    u.d.line({box.x + 6, box.bottom() - 4}, {box.right() - 3.5f, box.y + 4}, theme::kWhite, 1.6f);
  }
  if (h.hover) u.setCursor(Cursor::Hand);
  if (h.clicked) on = !on;
  return h.clicked;
}

bool toggle(Ui& u, Id id, const Rect& r, bool& on) {
  const Hit h = u.hit(id, r);
  const Rect box = r.centered(34, 18);
  const float k = u.ease(id, on ? 1.0f : 0.0f, 0.12f);
  u.d.box(box, mix(theme::kInset, theme::kAccent, k), h.hover ? theme::kAccent : theme::kBorder2, 9);
  u.d.disc({box.x + 9 + 16 * k, box.cy()}, 6, mix(theme::kDim, theme::kWhite, k));
  if (h.hover) u.setCursor(Cursor::Hand);
  if (h.clicked) on = !on;
  return h.clicked;
}

void select(Ui& u, Id id, const Rect& r, const std::vector<std::string>& items, int selected, std::function<void(int)> chosen,
            const SelectStyle& s) {
  const Hit h = u.hit(id, r);
  const bool open = u.menuOwner() == id;
  u.d.box(r, s.bg, h.hover || open ? s.hover : s.border);
  Rect in = r.inset(s.chevron ? 9.0f : 6.0f, 0);
  const Rect arrow = in.cutRight(8, s.chevron ? 4.0f : 3.0f);
  const float cy = std::round(arrow.cy());
  if (s.chevron) {
    const Vec2 tip{arrow.cx(), cy + 1.3f};
    u.d.line({tip.x - 2.5f, cy - 1.2f}, tip, theme::kDim, 1.25f);
    u.d.line(tip, {tip.x + 2.5f, cy - 1.2f}, theme::kDim, 1.25f);
  } else {
    u.d.triangle({arrow.x + 0.5f, cy - 2}, {arrow.right() - 0.5f, cy - 2}, {arrow.cx(), cy + 2.5f}, theme::kDim);
  }
  if (selected >= 0 && selected < static_cast<int>(items.size())) u.d.text(in, items[static_cast<size_t>(selected)], s.font, s.text);
  if (h.hover) u.setCursor(Cursor::Hand);
  if (h.pressed) u.dropdown(id, r, items, selected, std::move(chosen));
}

// ---- text field ------------------------------------------------------------------

namespace {
size_t nextChar(std::string_view s, size_t i) {
  if (i >= s.size()) return s.size();
  i++;
  while (i < s.size() && (static_cast<uint8_t>(s[i]) & 0xC0) == 0x80) i++;
  return i;
}
size_t prevChar(std::string_view s, size_t i) {
  if (i == 0) return 0;
  i--;
  while (i > 0 && (static_cast<uint8_t>(s[i]) & 0xC0) == 0x80) i--;
  return i;
}
bool wordChar(char c) { return static_cast<uint8_t>(c) >= 0x80 || std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }
size_t wordLeft(std::string_view s, size_t i) {
  while (i > 0 && !wordChar(s[i - 1])) i--;
  while (i > 0 && wordChar(s[i - 1])) i--;
  return i;
}
size_t wordRight(std::string_view s, size_t i) {
  while (i < s.size() && wordChar(s[i])) i++;
  while (i < s.size() && !wordChar(s[i])) i++;
  return i;
}
}  // namespace

bool textField(Ui& u, Id id, const Rect& r, std::string& value, const TextFieldStyle& s) {
  const Hit h = u.hit(id, r);
  const Rect in = r.inset(10, 1);
  if (h.hover) u.setCursor(Cursor::Text);

  std::string stars;
  auto shown = [&]() -> const std::string& {
    if (!s.password) return value;
    stars.clear();
    for (size_t i = 0; i < value.size(); i = nextChar(value, i)) stars += "\xE2\x80\xA2";
    return stars;
  };
  // Horizontal place of a byte of `value`.
  auto place = [&](size_t byte) {
    if (!s.password) return u.d.width(std::string_view(value).substr(0, byte), s.font);
    size_t n = 0;
    for (size_t i = 0; i < byte; i = nextChar(value, i)) n++;
    return u.d.width(std::string_view(shown()).substr(0, n * 3), s.font);
  };
  auto byteAt = [&](float x) {
    size_t best = 0;
    float off = 1e9f;
    for (size_t i = 0;; i = nextChar(value, i)) {
      const float gap = std::fabs(place(i) - x);
      if (gap > off) break;
      off = gap;
      best = i;
      if (i >= value.size()) break;
    }
    return best;
  };

  if (h.pressed && u.focus() != id) u.setFocus(id);
  const bool focused = u.focus() == id;
  bool changed = false;
  if (focused) {
    Ui::Edit& e = u.edit;
    u.keepFocus();
    if (e.selectAll) {
      e.selectAll = false;
      e.anchor = 0;
      e.caret = value.size();
    }
    e.caret = std::min(e.caret, value.size());
    e.anchor = std::min(e.anchor, value.size());
    if (h.doubleClicked) {
      e.anchor = wordLeft(value, byteAt(u.mx - in.x + e.scroll));
      e.caret = wordRight(value, e.anchor);
      while (e.caret > e.anchor && !wordChar(value[e.caret - 1])) e.caret--;
    } else if (h.pressed || (h.held && h.moved && h.dx != 0)) {
      e.caret = byteAt(u.mx - in.x + e.scroll);
      if (h.pressed && !u.shift) e.anchor = e.caret;
      e.since = u.now;
    }

    const auto from = [&] { return std::min(e.caret, e.anchor); };
    const auto to = [&] { return std::max(e.caret, e.anchor); };
    auto replace = [&](std::string_view with) {
      std::string clean;
      for (char c : with)
        if (static_cast<uint8_t>(c) >= 32 && c != 127) clean += c;
      const size_t a = from(), kept = value.size() - (to() - a);
      if (kept + clean.size() > s.maxLength) {
        size_t n = s.maxLength > kept ? s.maxLength - kept : 0;
        while (n > 0 && n < clean.size() && (static_cast<uint8_t>(clean[n]) & 0xC0) == 0x80) n--;
        clean.resize(std::min(n, clean.size()));
      }
      if (a == to() && clean.empty()) return;
      value.replace(a, to() - a, clean);
      e.caret = e.anchor = a + clean.size();
      changed = true;
    };
    const Event* ev = u.pending();
    if (ev && ev->type == Event::Text) {
      replace(ev->text);
      e.since = u.now;
      u.use();
    } else if (ev && ev->type == Event::KeyDown) {
      bool used = true;
      auto go = [&](size_t at) {
        e.caret = at;
        if (!u.shift) e.anchor = at;
      };
      switch (ev->key) {
        case key::Left: go(!u.shift && e.caret != e.anchor ? from() : u.ctrl ? wordLeft(value, e.caret) : prevChar(value, e.caret)); break;
        case key::Right: go(!u.shift && e.caret != e.anchor ? to() : u.ctrl ? wordRight(value, e.caret) : nextChar(value, e.caret)); break;
        case key::Home: go(0); break;
        case key::End: go(value.size()); break;
        case key::Backspace:
          if (e.caret == e.anchor) e.anchor = u.ctrl ? wordLeft(value, e.caret) : prevChar(value, e.caret);
          replace({});
          break;
        case key::Delete:
          if (e.caret == e.anchor) e.anchor = u.ctrl ? wordRight(value, e.caret) : nextChar(value, e.caret);
          replace({});
          break;
        case key::Escape:
        case key::Enter:
        case key::Tab: used = false; break;
        default:
          if (u.ctrl && !u.alt) {
            if (ev->key == 'A') {
              e.anchor = 0;
              e.caret = value.size();
            } else if ((ev->key == 'C' || ev->key == 'X') && from() != to() && !s.password) {
              sys::setClipboardText(value.substr(from(), to() - from()));
              if (ev->key == 'X') replace({});
            } else if (ev->key == 'V') {
              replace(sys::clipboardText());
            }
          } else if (ev->key >= key::F1) {
            used = false;
          }
      }
      e.since = u.now;
      if (used) u.use();
    }
  }

  u.d.box(r, theme::kInset, focused ? theme::kAccent : theme::kBorder2);
  if (focused) u.d.outline(r.inset(-2), rgba(0x2fb9f5, 0.18f), 2);
  u.d.pushClip(in);
  if (focused) {
    Ui::Edit& e = u.edit;
    const float x = place(e.caret);
    e.scroll = std::clamp(e.scroll, x - in.w + 2, x);
    e.scroll = std::clamp(e.scroll, 0.0f, std::max(0.0f, place(value.size()) - in.w + 2));
    if (e.caret != e.anchor) {
      const float a = place(std::min(e.caret, e.anchor)), b = place(std::max(e.caret, e.anchor));
      u.d.box({in.x + a - e.scroll, in.cy() - 8, b - a, 16}, rgba(0x2d7df1, 0.5f));
    }
    u.d.text({in.x - e.scroll, in.y, 4000, in.h}, shown(), s.font, theme::kText, Align::Left, false);
    if (std::fmod(u.now - e.since, 1.0) < 0.55) u.d.box({in.x + x - e.scroll, in.cy() - 7, 1, 14}, theme::kWhite);
  } else if (!value.empty()) {
    u.d.text(in, shown(), s.font, theme::kText);
  }
  if (value.empty() && !s.placeholder.empty()) u.d.text(in, s.placeholder, s.font, theme::kFaint);
  u.d.popClip();
  return changed;
}

// ---- knobs and faders --------------------------------------------------------------

bool knob(Ui& u, Id id, const Rect& r, double& v, const KnobStyle& s) {
  const Hit h = u.hit(id, r);
  const double before = v;
  if (h.pressed) u.grab = v;
  if (h.doubleClicked) {
    v = u.grab = s.reset;
  } else if (h.held && h.dy != 0) {
    v = std::clamp(u.grab + (u.pressY() - u.my) * 0.012, -1.0, 1.0);
    if (std::fabs(v) < 0.07) v = 0;
  }
  if (h.hover) u.setCursor(Cursor::Hand);
  const Vec2 c{r.cx(), r.cy()};
  const float radius = s.size / 2;
  u.d.disc(c, radius, h.hover || h.held ? rgb(0x4a5162) : rgb(0x2a2e37));
  u.d.disc(c, radius - 1, rgb(0x17191f));
  const double a = v * 135 * 3.14159265358979 / 180;
  const float sn = static_cast<float>(std::sin(a)), cs = static_cast<float>(std::cos(a));
  const float r0 = radius - 2.5f, r1 = radius - 8.5f;
  u.d.line({c.x + sn * r1, c.y - cs * r1}, {c.x + sn * r0, c.y - cs * r0}, s.mark, 2);
  return v != before;
}

bool channelFader(Ui& u, Id id, const Rect& r, double& v, Color color) {
  const Hit h = u.hit(id, r);
  const double before = v;
  if (h.pressed || (h.held && h.dy != 0)) v = std::clamp(1.0 - (u.my - r.y - 7) / (r.h - 14), 0.0, 1.0);
  if (h.hover) u.setCursor(Cursor::Hand);
  u.d.box({r.cx() - 1.5f, r.y + 2, 3, r.h - 4}, rgb(0x050609), rgb(0x1c2029));
  for (int i = 1; i < 10; i++) {
    const float y = r.y + 7 + (r.h - 14) * static_cast<float>(i) / 10;
    const float w = i == 5 ? 5.0f : 3.0f;
    u.d.box({r.x + 1, y, w, 1}, theme::kHairline);
    u.d.box({r.right() - 1 - w, y, w, 1}, theme::kHairline);
  }
  const float y = r.y + 7 + (r.h - 14) * static_cast<float>(1 - v);
  u.d.box({r.cx() - 1.5f, y, 3, r.bottom() - 2 - y}, fade(color, 0.55f));
  const Rect thumb{r.x + 2, y - 6.5f, r.w - 4, 13};
  u.d.shadow(thumb, rgba(0, 0.6f), 5, 0, 2);
  u.d.box(thumb, rgb(0xeef1f7), rgb(0xb7c0d2), {}, 0, 0);
  u.d.box({thumb.x, y - 1, thumb.w, 2}, rgb(0x232833));
  return v != before;
}

bool crossFader(Ui& u, Id id, const Rect& r, double& v) {
  const Hit h = u.hit(id, r);
  const double before = v;
  if (h.doubleClicked) {
    v = 0.5;
  } else if (h.pressed || (h.held && h.dx != 0)) {
    v = std::clamp((u.mx - r.x - 9.0) / (r.w - 18), 0.0, 1.0);
    if (std::fabs(v - 0.5) < 0.035) v = 0.5;
  }
  if (h.hover) u.setCursor(Cursor::Hand);
  u.d.box({r.x + 2, r.cy() - 1.5f, r.w - 4, 3}, rgb(0x050609), rgb(0x1c2029));
  u.d.box({r.cx() - 1, r.y + 3, 2, r.h - 6}, theme::kBorder2);
  const float x = r.x + 9 + (r.w - 18) * static_cast<float>(v);
  const Rect thumb{x - 11, r.y + 2, 22, r.h - 4};
  u.d.shadow(thumb, rgba(0, 0.6f), 5, 0, 2);
  u.d.box(thumb, rgb(0xeef1f7), rgb(0xb7c0d2), {}, 0, 0);
  u.d.box({x - 1, thumb.y, 2, thumb.h}, rgb(0x232833));
  return v != before;
}

// ---- meters ------------------------------------------------------------------------

void Meter::feed(float peak, double now, float dt, float clipAt) {
  level = std::max(peak, level * std::pow(0.9f, dt * 60));
  if (level < 1e-4f) level = 0;
  if (peak >= clipAt) clipUntil = now + 0.7;
}

void meterVertical(Ui& u, const Rect& r, const Meter& m) {
  Rect bar = r;
  const Rect clip = bar.cutTop(4, 2);
  u.d.box(clip, u.now < m.clipUntil ? rgb(0xff2222) : rgb(0x3a1114));
  u.d.box(bar, theme::kInset);
  const float h = bar.h * std::min(1.0f, m.level);
  if (h <= 0) return;
  // The gradient belongs to the whole scale: only its lower part shows.
  const float knee = bar.bottom() - bar.h * 0.7f, top = bar.bottom() - h;
  const Rect low{bar.x, std::max(top, knee), bar.w, bar.bottom() - std::max(top, knee)};
  u.d.box(low, mix(rgb(0x1d5fd0), rgb(0x2d7df1), low.h / (bar.h * 0.7f)), rgb(0x1d5fd0), {}, 0, 0);
  if (top < knee) {
    const Rect high{bar.x, top, bar.w, knee - top};
    u.d.box(high, mix(rgb(0x2d7df1), rgb(0x9cc4ff), high.h / (bar.h * 0.3f)), rgb(0x2d7df1), {}, 0, 0);
  }
}

void meterHorizontal(Ui& u, const Rect& r, const Meter& m) {
  Rect bar = r;
  const Rect clip = bar.cutRight(6, 2);
  u.d.box(clip, u.now < m.clipUntil ? rgb(0xff2222) : rgb(0x3a1114));
  u.d.box(bar, theme::kInset);
  const float w = bar.w * std::min(1.0f, m.level);
  if (w <= 0) return;
  const float knee = bar.w * 0.7f, first = std::min(w, knee);
  u.d.box({bar.x, bar.y, first, bar.h}, rgb(0x1d5fd0), mix(rgb(0x1d5fd0), rgb(0x2d7df1), first / knee), {}, 0, 0, true);
  if (w > knee)
    u.d.box({bar.x + knee, bar.y, w - knee, bar.h}, rgb(0x2d7df1), mix(rgb(0x2d7df1), rgb(0x9cc4ff), (w - knee) / (bar.w - knee)), {}, 0, 0, true);
}

// ---- scrolling -----------------------------------------------------------------------

void Scroll::to(float y, float viewport, float content) {
  target = std::clamp(y, 0.0f, std::max(0.0f, content - viewport));
}

float scrollArea(Ui& u, Id id, const Rect& view, float content, Scroll& s, float step) {
  const float range = std::max(0.0f, content - view.h);
  s.target = std::clamp(s.target - u.wheel(id, view) * step, 0.0f, range);
  if (range > 0) {
    const Rect track{view.right() - 9, view.y, 9, view.h};
    const float len = std::max(24.0f, view.h * view.h / content), room = view.h - len;
    const int layer = u.d.layer();
    u.d.setLayer(std::max<int>(layer, kLayerOver));
    const Id bar = makeId("scrollbar", id);
    const Hit h = u.hit(bar, track);
    if (h.pressed) {
      const float top = view.y + room * s.at / range;
      if (u.my < top || u.my > top + len) s.target = std::clamp((u.my - view.y - len / 2) / room * range, 0.0f, range);
      u.grab = s.target;
    } else if (h.held && h.dy != 0) {
      s.at = s.target = std::clamp(static_cast<float>(u.grab) + (u.my - u.pressY()) / room * range, 0.0f, range);
    }
    const float y = view.y + room * std::clamp(s.at / range, 0.0f, 1.0f);
    u.d.box({track.x + 2, y + 1, 5, len - 2}, h.hover || h.held ? rgb(0x3a4358) : rgb(0x2a3145), 2.5f);
    u.d.setLayer(layer);
  }
  s.at += (s.target - s.at) * (1 - std::exp(-u.dt / 0.045f));
  if (std::fabs(s.target - s.at) < 0.4f) s.at = s.target;
  s.at = std::clamp(s.at, 0.0f, range);
  // Whole pixels: the lines of text stay sharp.
  return std::round(s.at * u.d.scale()) / u.d.scale();
}

}  // namespace omapp
