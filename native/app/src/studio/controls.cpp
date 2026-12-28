#include "studio/controls.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iterator>
#include <numbers>
#include <utility>

#include "model/text.h"

namespace omapp::studio {

namespace {

// ---- icons: SVG paths on a grid of 16, turned into short lines once ----------------

struct Source {
  std::string_view lines;  // 1.5 wide
  std::string_view thick;  // 2.4 wide
  std::array<Rect, 3> blocks{};
};

// In the order of Icon.
constexpr Source kSources[] = {
    {},
    {},
    {{}, {}, {{{3.5f, 3.5f, 9, 9}}}},
    {"M2.5 13.5l.8-3.2L10.6 3a1.4 1.4 0 0 1 2 0l.4.4a1.4 1.4 0 0 1 0 2L5.7 12.7zM9.5 4.2l2.3 2.3", {}},
    {"M13.5 2.5c-3 1.6-5.5 4-7 6.3l1.7 1.7c2.3-1.5 4.7-4 6.3-7zM6 9.5c-2 0-3 1.2-3 2.6 0 .8-.6 1.3-1 1.4 2 .6 4.6-.2 5-2.6", {}},
    {"M6 13.5h7.5M3 10.5l6.3-6.9a1.3 1.3 0 0 1 1.9 0l2.1 2.2a1.3 1.3 0 0 1 0 1.8L8.4 12.9a1.5 1.5 0 0 1-2.1 0L3 10.2z", {}},
    {"M2.2 4.5a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M2.2 11.5a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M5.5 5.6L13.5 12M5.5 10.4L13.5 4", {}},
    {"M2.5 5V3.5a1 1 0 0 1 1-1H5M7 2.5h2M11 2.5h1.5a1 1 0 0 1 1 1V5M13.5 7v2M13.5 11v1.5a1 1 0 0 1-1 1H11M9 13.5H7M5 13.5H3.5a1 1 0 0 1-1-1V11M2.5 9V7",
     {}},
    {"M2.5 6.2h2.3L8 3.4v9.2L4.8 9.8H2.5zM10.5 6l3.5 4M14 6l-3.5 4", {}},
    {"M3.5 2.5v5a4.5 4.5 0 0 0 9 0v-5h-3v5a1.5 1.5 0 0 1-3 0v-5zM3.5 5h3M9.5 5h3", {}},
    {"M5.5 3.5L2.5 6.5l3 3M2.5 6.5h7a4 4 0 0 1 0 8H7", {}},
    {"M10.5 3.5l3 3-3 3M13.5 6.5h-7a4 4 0 0 0 0 8H9", {}},
    {"M8 3v10M3 8h10", {}},
    {"M6.5 5.5h6a1 1 0 0 1 1 1v6a1 1 0 0 1-1 1h-6a1 1 0 0 1-1-1v-6a1 1 0 0 1 1-1zM10.5 5.5v-2a1 1 0 0 0-1-1h-6a1 1 0 0 0-1 1v6a1 1 0 0 0 1 1h2", {}},
    {"M2.5 4.5h11M6 4.5v-2h4v2M4 4.5l.6 9h6.8l.6-9M6.6 7v4M9.4 7v4", {}},
    {"M3.5 3.5l9 9M12.5 3.5l-9 9", {}},
    {"M2.7 4h10.6a1.2 1.2 0 0 1 1.2 1.2v5.6a1.2 1.2 0 0 1-1.2 1.2H2.7a1.2 1.2 0 0 1-1.2-1.2V5.2a1.2 1.2 0 0 1 1.2-1.2z"
     "M4 6.5h.01M6.5 6.5h.01M9 6.5h.01M11.5 6.5h.01M4.5 9.5h7",
     {}},
    {"M3.2 2.5h9.6a1.2 1.2 0 0 1 1.2 1.2v8.6a1.2 1.2 0 0 1-1.2 1.2H3.2a1.2 1.2 0 0 1-1.2-1.2V3.7a1.2 1.2 0 0 1 1.2-1.2zM6 2.5v11", {}},
    {"M2.5 4h4M2.5 8h4M2.5 12h4", {}, {{{8.5f, 3, 2, 2}, {11.5f, 7, 2, 2}, {8.5f, 11, 2, 2}}}},
    {"M3 3h10a1 1 0 0 1 1 1v8a1 1 0 0 1-1 1H3a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1zM6 3v10M10 3v10", "M5 3v5M11 3v5"},
    {"M2 3.5h12M2 12.5h12", {}, {{{3, 5.5f, 5, 2.2f}, {7, 8.6f, 6, 2.2f}}}},
    {"M1.5 8h1.5l1.5-4 2 8 2-10 2 8 1.5-3.5h2.5", {}},
    {"M2.5 5a5.5 2.3 0 1 0 11 0a5.5 2.3 0 1 0-11 0M2.5 5v5.5C2.5 11.8 5 12.8 8 12.8C11 12.8 13.5 11.8 13.5 10.5V5", {}},
    {"M6 12V3.5l7-1.5V10M2.4 12a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0M9.4 10a1.8 1.8 0 1 0 3.6 0a1.8 1.8 0 1 0-3.6 0", {}},
    {"M2.5 2.5h4.5v4.5h-4.5zM9 2.5h4.5v4.5H9zM2.5 9h4.5v4.5h-4.5zM9 9h4.5v4.5H9z", {}},
};
static_assert(std::size(kSources) == static_cast<size_t>(Icon::Pattern) + 1);

struct Stroke {
  Vec2 a, b;
  float width;
};

// Reads M L H V C A Z, in capitals or not; the ellipses are never turned.
class PathReader {
 public:
  PathReader(std::string_view path, float width, std::vector<Stroke>& out) : s_(path), width_(width), out_(out) {}

  void run() {
    char c = 0;
    while (skip()) {
      const char next = s_[i_];
      if ((next >= 'a' && next <= 'z') || (next >= 'A' && next <= 'Z')) {
        c = next;
        i_++;
      }
      const bool relative = c >= 'a';
      const Vec2 base = relative ? at_ : Vec2{};
      switch (relative ? c - 32 : c) {
        case 'M':
          at_ = start_ = point(base);
          c = relative ? 'l' : 'L';
          break;
        case 'L': to(point(base)); break;
        case 'H': to({base.x + number(), at_.y}); break;
        case 'V': to({at_.x, base.y + number()}); break;
        case 'C': {
          const Vec2 p = point(base), q = point(base), end = point(base);
          curve(p, q, end);
          break;
        }
        case 'A': {
          const float rx = number(), ry = number();
          number();
          const bool large = number() != 0, sweep = number() != 0;
          arc(rx, ry, large, sweep, point(base));
          break;
        }
        case 'Z': to(start_); break;
        default: return;
      }
    }
  }

 private:
  bool skip() {
    while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == ',')) i_++;
    return i_ < s_.size();
  }
  float number() {
    skip();
    float v = 0;
    const auto r = std::from_chars(s_.data() + i_, s_.data() + s_.size(), v);
    i_ = r.ec == std::errc() ? static_cast<size_t>(r.ptr - s_.data()) : s_.size();
    return v;
  }
  Vec2 point(Vec2 base) {
    const float x = number(), y = number();
    return {base.x + x, base.y + y};
  }
  void to(Vec2 p) {
    out_.push_back({at_, p, width_});
    at_ = p;
  }
  void curve(Vec2 p, Vec2 q, Vec2 end) {
    const Vec2 a = at_;
    for (int i = 1; i <= 8; i++) {
      const float t = static_cast<float>(i) / 8, k = 1 - t;
      const float w0 = k * k * k, w1 = 3 * k * k * t, w2 = 3 * k * t * t, w3 = t * t * t;
      to({w0 * a.x + w1 * p.x + w2 * q.x + w3 * end.x, w0 * a.y + w1 * p.y + w2 * q.y + w3 * end.y});
    }
  }
  // From its two ends to its centre (SVG 1.1, F.6.5).
  void arc(float rx, float ry, bool large, bool sweep, Vec2 end) {
    const Vec2 a = at_;
    const float x = (a.x - end.x) / 2, y = (a.y - end.y) / 2;
    const float over = x * x / (rx * rx) + y * y / (ry * ry);
    if (over > 1) {
      rx *= std::sqrt(over);
      ry *= std::sqrt(over);
    }
    const float low = rx * rx * y * y + ry * ry * x * x;
    const float k = low > 0 ? std::sqrt(std::max(0.0f, (rx * rx * ry * ry - low) / low)) * (large != sweep ? 1.0f : -1.0f) : 0.0f;
    const float cx = k * rx * y / ry, cy = -k * ry * x / rx;
    const float from = std::atan2((y - cy) / ry, (x - cx) / rx);
    float turn = std::atan2((-y - cy) / ry, (-x - cx) / rx) - from;
    constexpr float kTurn = 2 * std::numbers::pi_v<float>;
    if (sweep && turn < 0) turn += kTurn;
    if (!sweep && turn > 0) turn -= kTurn;
    const Vec2 centre{cx + (a.x + end.x) / 2, cy + (a.y + end.y) / 2};
    const int n = std::max(1, static_cast<int>(std::ceil(std::fabs(turn) / 0.35f)));
    for (int i = 1; i < n; i++) {
      const float t = from + turn * static_cast<float>(i) / static_cast<float>(n);
      to({centre.x + rx * std::cos(t), centre.y + ry * std::sin(t)});
    }
    to(end);
  }

  std::string_view s_;
  float width_;
  std::vector<Stroke>& out_;
  size_t i_ = 0;
  Vec2 at_{}, start_{};
};

std::vector<std::vector<Stroke>> readIcons() {
  std::vector<std::vector<Stroke>> all;
  for (const Source& source : kSources) {
    std::vector<Stroke>& one = all.emplace_back();
    PathReader(source.lines, 1.5f, one).run();
    PathReader(source.thick, 2.4f, one).run();
  }
  return all;
}

// ---- values ------------------------------------------------------------------------

double positionOf(double v, const DialStyle& s) {
  v = std::clamp(v, s.min, s.max);
  return s.log ? std::log(v / s.min) / std::log(s.max / s.min) : (v - s.min) / (s.max - s.min);
}

double rounded(double v, double step) { return step > 0 ? std::round(v / step) * step : v; }

double valueAt(double p, const DialStyle& s) {
  p = std::clamp(p, 0.0, 1.0);
  return std::clamp(rounded(s.log ? s.min * std::pow(s.max / s.min, p) : s.min + p * (s.max - s.min), s.step), s.min, s.max);
}

Font pickFont() { return ui(10.5f); }

std::string valueText(double v, const DialStyle& s) {
  if (s.text) return s.text(v);
  const double size = std::fabs(v);
  return fixed(v, size >= 100 ? 0 : size >= 10 ? 1 : 2);
}

}  // namespace

void icon(DrawList& d, const Rect& r, Icon i, float size, Color c) {
  static const std::vector<std::vector<Stroke>> all = readIcons();
  const float k = size / 16, x = std::round(r.cx() - size / 2), y = std::round(r.cy() - size / 2);
  if (i == Icon::Play) d.triangle({x + 4.5f * k, y + 2.8f * k}, {x + 13 * k, y + 8 * k}, {x + 4.5f * k, y + 13.2f * k}, c);
  for (const Rect& b : kSources[static_cast<size_t>(i)].blocks) {
    if (!b.empty()) d.soft({x + b.x * k, y + b.y * k, b.w * k, b.h * k}, c);
  }
  for (const Stroke& s : all[static_cast<size_t>(i)]) d.line({x + s.a.x * k, y + s.a.y * k}, {x + s.b.x * k, y + s.b.y * k}, c, s.width * k);
}

float pushWidth(Ui& u, Icon i, std::string_view text, const PushStyle& s) {
  const float image = i == Icon::None ? 0 : s.icon + (text.empty() ? 0.0f : 5.0f);
  return std::ceil(std::max(24.0f, 16 + image + (text.empty() ? 0 : u.d.width(text, s.font))));
}

bool push(Ui& u, Id id, const Rect& r, Icon i, std::string_view text, bool on, std::string_view tip, const PushStyle& s) {
  DrawList& d = u.d;
  const Hit h = u.hit(id, r);
  const Color fill = on ? s.on : h.held && h.hover ? rgb(0x23272f) : s.ghost ? Color{} : color::kRaised;
  const Color border = on ? s.on : h.hover ? rgba(0xffffff, 0.28f) : s.ghost ? Color{} : s.border;
  const Color ink = on ? s.onText : h.hover ? theme::kWhite : s.text;
  if (fill.visible() || border.visible()) d.box(r, fill, border);
  const float words = text.empty() ? 0 : d.width(text, s.font), image = i == Icon::None ? 0 : s.icon, gap = words > 0 && image > 0 ? 5.0f : 0.0f;
  float x = std::max(r.x + 3, r.cx() - (image + gap + words) / 2);
  if (image > 0) icon(d, {x, r.y, image, r.h}, i, image, ink);
  x += image + gap;
  if (words > 0) d.text({x, r.y, r.right() - x, r.h}, text, s.font, ink);
  u.tip(h, tip);
  return h.clicked;
}

float segmentsWidth(Ui& u, const std::vector<Segment>& parts, const PushStyle& s) {
  float w = 1;
  for (const Segment& p : parts) w += pushWidth(u, p.icon, p.text, s) - 1;
  return w;
}

int segments(Ui& u, Id id, const Rect& r, const std::vector<Segment>& parts, int on, const PushStyle& s) {
  DrawList& d = u.d;
  const Rect box{r.x, r.y, segmentsWidth(u, parts, s), r.h};
  int used = -1;
  // Neighbours share a line: the lit one comes last, over the others.
  for (const bool lit : {false, true}) {
    float x = box.x;
    for (size_t i = 0; i < parts.size(); i++) {
      const Segment& p = parts[i];
      const Rect part{x, box.y, pushWidth(u, p.icon, p.text, s), box.h};
      x += part.w - 1;
      if ((static_cast<int>(i) == on) != lit) continue;
      const Hit h = u.hit(makeId("segment", id, i), part);
      if (h.clicked) used = static_cast<int>(i);
      const Color border = lit ? s.on : h.hover ? rgba(0xffffff, 0.28f) : s.border;
      d.pushClip(part);
      d.box(box, lit ? s.on : h.held && h.hover ? rgb(0x23272f) : color::kRaised, border);
      if (i > 0) d.box({part.x, part.y, 1, part.h}, border);
      if (i + 1 < parts.size()) d.box({part.right() - 1, part.y, 1, part.h}, border);
      d.popClip();
      const Color ink = lit ? s.onText : h.hover ? theme::kWhite : s.text;
      const float words = p.text.empty() ? 0 : d.width(p.text, s.font), image = p.icon == Icon::None ? 0 : s.icon;
      const float gap = words > 0 && image > 0 ? 5.0f : 0.0f, left = part.cx() - (image + gap + words) / 2;
      if (image > 0) icon(d, {left, part.y, image, part.h}, p.icon, image, ink);
      if (words > 0) d.text({left + image + gap, part.y, words + 2, part.h}, p.text, s.font, ink, Align::Left, false);
      u.tip(h, p.tip);
    }
  }
  return used;
}

float dialWidth(Ui& u, std::string_view label, float size) {
  return label.empty() ? size : std::ceil(std::clamp(u.d.width(upper(label), labelFont()) + 1, size, 72.0f));
}

Turn dial(Ui& u, Grip& g, Id id, const Rect& r, double& v, const DialStyle& s) {
  DrawList& d = u.d;
  const Hit h = u.hit(id, r);
  Turn turn = Turn::None;
  if (h.pressed) {
    g.id = id;
    g.from = v;
    if (h.doubleClicked) {
      v = s.def;
      turn = Turn::Moving;
    }
    g.at = positionOf(v, s);
  }
  if (g.id == id) {
    if (h.held && h.dy != 0) {
      g.at = std::clamp(g.at - h.dy / (u.shift ? 900.0 : 180.0), 0.0, 1.0);
      const double next = valueAt(g.at, s);
      if (next != v) turn = Turn::Moving;
      v = next;
    }
    if (h.released || !h.held) {
      g.id = 0;
      turn = v != g.from ? Turn::Done : Turn::None;
    }
  }
  if (const float notches = u.wheel(id, r); notches != 0 && g.id == 0) {
    double next = valueAt(positionOf(v, s) + notches * (u.shift ? 0.005 : 0.03), s);
    if (s.step > 0 && next == rounded(v, s.step)) next = std::clamp(v + (notches > 0 ? s.step : -s.step), s.min, s.max);
    if (next != v) {
      v = next;
      turn = Turn::Done;
    }
  }

  const float k = s.size / 32;
  const Vec2 c{std::round(r.cx()), s.label.empty() ? std::round(r.cy()) : r.y + s.size / 2};
  const auto angle = static_cast<float>(-0.375 + 0.75 * positionOf(v, s));
  const float origin = s.bipolar ? 0.0f : -0.375f;
  d.ring(c, 13 * k, 2.6f * k, rgba(0xffffff, 0.12f), -0.375f, 0.375f);
  if (std::fabs(angle - origin) > 0.003f) d.ring(c, 13 * k, 2.6f * k, s.ink, std::min(angle, origin), std::max(angle, origin));
  d.disc(c, 8.5f * k, h.hover || g.id == id ? rgb(0x303540) : rgb(0x262a33));
  const float a = angle * 2 * std::numbers::pi_v<float>, sx = std::sin(a) * k, sy = -std::cos(a) * k;
  d.line({c.x + 3.5f * sx, c.y + 3.5f * sy}, {c.x + 8 * sx, c.y + 8 * sy}, rgb(0xe9edf6), 1.8f * k);

  const bool held = g.id == id;
  if (!s.label.empty()) d.text({r.x, r.y + s.size + 2, r.w, 11}, held ? valueText(v, s) : upper(s.label), labelFont(), held ? color::kText : color::kDim, Align::Center);
  if (h.hover && !h.held) u.tip(h, std::string(s.label.empty() ? s.title : s.label) + " : " + valueText(v, s));
  return turn;
}

Turn number(Ui& u, Grip& g, Id id, const Rect& r, double& v, const NumberStyle& s, std::string_view tip) {
  if (g.typing == id) {
    const bool enter = u.keyPressed(key::Enter), escape = !enter && u.keyPressed(key::Escape);
    TextFieldStyle field;
    field.font = s.font;
    field.maxLength = 8;
    textField(u, id, r, g.text, field);
    if (!enter && !escape && u.focus() == id) return Turn::None;
    g.typing = 0;
    if (u.focus() == id) u.setFocus(0);
    if (escape) return Turn::None;
    std::replace(g.text.begin(), g.text.end(), ',', '.');
    double typed = 0;
    if (std::from_chars(g.text.data(), g.text.data() + g.text.size(), typed).ec != std::errc()) return Turn::None;
    typed = std::clamp(rounded(typed, std::pow(10.0, -s.decimals)), s.min, s.max);
    if (typed == v) return Turn::None;
    v = typed;
    return Turn::Done;
  }

  const Hit h = u.hit(id, r);
  Turn turn = Turn::None;
  if (h.pressed) {
    g.id = id;
    g.at = g.from = v;
    if (h.doubleClicked) {
      g.id = 0;
      g.typing = id;
      g.text = fixed(v, s.decimals);
      u.setFocus(id, true);
    }
  }
  if (g.id == id) {
    if (h.held && h.moved && h.dy != 0) {
      g.at = std::clamp(g.at - h.dy / (u.shift ? 12.0 : 3.0) * s.step, s.min, s.max);
      const double next = std::clamp(rounded(g.at, s.step), s.min, s.max);
      if (next != v) turn = Turn::Moving;
      v = next;
    }
    if (h.released || !h.held) {
      g.id = 0;
      turn = v != g.from ? Turn::Done : Turn::None;
    }
  }
  if (const float notches = u.wheel(id, r); notches != 0 && g.id == 0) {
    const double next = std::clamp(rounded(v, s.step) + (notches > 0 ? 1 : -1) * (u.shift ? 1 : 2) * s.step, s.min, s.max);
    if (next != v) {
      v = next;
      turn = Turn::Done;
    }
  }
  const bool lit = h.hover || g.id == id;
  if (lit) u.d.box(r, rgba(0xffffff, 0.06f), 2);
  u.d.text(r.inset(6, 0), s.name ? s.name(v) : fixed(v, s.decimals), s.font, color::kText, s.align, false);
  u.tip(h, tip);
  return turn;
}

void pick(Ui& u, Id id, const Rect& r, const std::vector<std::string>& items, int selected, std::function<void(int)> chosen, std::string_view tip) {
  select(u, id, r, items, selected, std::move(chosen), {pickFont(), color::kRaised, color::kLine2, color::kText, rgba(0xffffff, 0.28f), true});
  if (!tip.empty()) u.tip(u.hit(id, r), tip);
}

float pickWidth(Ui& u, const std::vector<std::string>& items, float most) {
  float w = 0;
  for (const std::string& item : items) w = std::max(w, u.d.width(item, pickFont()));
  return std::min(most, std::ceil(w) + 32);
}

bool flip(Ui& u, Id id, const Rect& r, bool& on, std::string_view tip) {
  const Rect box{r.x, std::round(r.cy() - 8), 30, 16};
  const Hit h = u.hit(id, r);
  if (h.clicked) on = !on;
  const float at = u.ease(id, on ? 1.0f : 0.0f, 0.12f);
  u.d.box(box, mix(color::kRaised, color::kAccent, at), h.hover ? rgba(0xffffff, 0.28f) : mix(color::kLine2, color::kAccent, at));
  u.d.disc({box.x + 8 + 14 * at, box.cy()}, 5, mix(rgb(0x8a92a4), rgb(0x071018), at));
  u.tip(h, tip);
  return h.clicked;
}

}  // namespace omapp::studio
