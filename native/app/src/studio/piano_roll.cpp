#include "studio/piano_roll.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace omapp::studio {
namespace {
constexpr float kKeys = 46, kRuler = 16, kVelocity = 54;
constexpr int kLow = 12, kHigh = 119;
constexpr Id kRoll = makeId("studio-piano-roll");
constexpr bool kBlack[] = {false,true,false,true,false,false,true,false,true,false,true,false};
int rounded(double t, int snap) { return static_cast<int>(std::floor(t / snap + 0.5)) * snap; }  // half a step goes to the right, on both sides of zero
int floored(double t, int snap) { return static_cast<int>(std::floor(t / snap + 0.00001)) * snap; }
}

struct PianoRoll::State {
  enum class Drag { None, Move, Resize, Band, Paint, Erase, Velocity };
  struct Start { size_t index; Note note; };
  Drag drag = Drag::None;
  std::vector<Start> starts;
  std::vector<Note> clipboard;
  std::string patternId, channelId;
  std::array<std::string, 128> names{};
  std::array<std::string, (kMaxBars + 2) * 4> ruler{};
  int channel = -1, length = 0, lastDur = kStep, lastVel = 100;
  int pitch0 = 60, heard = -1, next = 0;
  double px = 0.3, scroll = 0, tick0 = 0, hover = 0;
  float row = 12, vertical = 0, x0 = 0, y0 = 0, row0 = 0, lastX = 0, lastY = 0;
  Rect grid, area;
  bool dirty = false, right = false, fitted = false, additive = false;

  State() {
    for (int p = 0; p < static_cast<int>(names.size()); ++p) names[static_cast<size_t>(p)] = pitchName(p);
    for (size_t i = 0; i < ruler.size(); ++i) {
      const int beat = static_cast<int>(i);
      ruler[i] = std::to_string(beat / 4 + 1);
      if (beat % 4) ruler[i] += "." + std::to_string(beat % 4 + 1);
    }
  }
  float x(double t) const { return grid.x + static_cast<float>((t - scroll) * px); }
  float y(int p) const { return grid.y + static_cast<float>(kHigh - p) * row - vertical; }
  double tick(float a) const { return scroll + (a - grid.x) / px; }
  int pitch(float b) const { return kHigh - static_cast<int>(std::floor((b - grid.y + vertical) / row)); }
  bool mine(const Note& n) const { return n.channel == channel; }
  bool selected(const Note& n) const { return mine(n) && n.selected; }
  void clampView() {
    vertical = std::clamp(vertical, 0.f, std::max(0.f, (kHigh - kLow + 1) * row - grid.h));
    scroll = std::clamp(scroll, 0., std::max(0., length + 2 * kBar - grid.w / px));
  }
  void layout(const Rect& r, Desk& desk) {
    auto& p = desk.project.pattern();
    const auto& c = desk.project.channels[desk.channel];
    const bool other = patternId != p.id || channelId != c.id || channel != static_cast<int>(desk.channel);
    area = r;
    grid = {r.x + kKeys, r.y + kRuler, r.w - kKeys, r.h - kRuler - kVelocity};
    if (length != p.length()) {
      length = p.length();
      px = std::clamp((grid.w - 16.) / length, 0.04, 3.);
      scroll = 0;
      fitted = true;
    }
    if (other) {
      const bool first = channel < 0;
      channel = static_cast<int>(desk.channel);
      patternId = p.id;
      channelId = c.id;
      drag = Drag::None;
      starts.clear();
      dirty = false;
      int lo = 128, hi = -1;
      for (auto& n : p.notes) {
        if (!first) n.selected = false;
        if (mine(n)) { lo = std::min(lo, n.pitch); hi = std::max(hi, n.pitch); }
      }
      const int mid = hi < 0 ? 60 : (lo + hi + 1) / 2;
      vertical = static_cast<float>(kHigh - mid) * row - grid.h / 2;
    }
    clampView();
  }
  void wheel(Ui& u) {
    float sideways = 0;
    const float w = u.wheel(kRoll, area, &sideways);
    if (!w && !sideways) return;
    scroll += sideways * kNotch / px;
    if (u.ctrl) {
      const double anchor = tick(u.mx);
      px = std::clamp(px * std::pow(1.2, w), 0.04, 3.);
      scroll = anchor - (u.mx - grid.x) / px;
      fitted = false;
    } else if (u.alt) {
      const float mid = (vertical + grid.h / 2) / row;
      row = std::clamp(row + w, 6.f, 26.f);
      vertical = mid * row - grid.h / 2;
    } else if (u.shift) scroll -= w * kNotch / px;
    else vertical -= w * kNotch;
    clampView();
  }
  size_t hit(const std::vector<Note>& notes, float a, float b) const {
    if (grid.contains(a, b)) {
      const int p = pitch(b);
      for (size_t i = notes.size(); i-- > 0;) {
        const auto& n = notes[i];
        if (mine(n) && n.pitch == p && a >= x(n.tick) && a < x(n.tick) + std::max(3.f, static_cast<float>(n.length * px))) return i;
      }
    }
    return notes.size();
  }
  bool edge(const Note& n, float a) const { return n.length * px > 10 && a > x(n.tick + n.length) - 6; }
  void listen(Desk& desk, int p, int v) {
    heard = p;
    if (desk.audition) desk.audition(p, v, 0.35);
  }
  void clear(std::vector<Note>& notes) const { for (auto& n : notes) if (mine(n)) n.selected = false; }
  void finish(Desk& desk) {
    drag = Drag::None;
    starts.clear();
    if (std::exchange(dirty, false) && desk.changed) desk.changed();
  }
  void velocity(std::vector<Note>& notes, float a, float b) {
    const bool any = std::any_of(notes.begin(), notes.end(), [this](const Note& n) { return selected(n); });
    int at = -1;
    float best = 8.001f;
    for (const auto& n : notes) if (mine(n) && (!any || n.selected)) {
      const float dist = std::abs(x(n.tick) - a);
      if (dist < best) { best = dist; at = n.tick; }
    }
    if (at < 0) return;
    lastVel = std::clamp(static_cast<int>(std::lround((area.bottom() - 4 - b) * 127 / (kVelocity - 8))), 1, 127);
    for (auto& n : notes) if (mine(n) && (!any || n.selected) && n.tick == at && n.velocity != lastVel) {
      n.velocity = lastVel;
      dirty = true;
    }
  }
  void erase(std::vector<Note>& notes, float a, float b) {
    const size_t i = hit(notes, a, b);
    if (i < notes.size()) { notes.erase(notes.begin() + static_cast<std::ptrdiff_t>(i)); dirty = true; }
  }
  void down(Ui& u, Desk& desk, bool secondary) {
    auto& notes = desk.project.pattern().notes;
    right = secondary;
    x0 = lastX = u.mx;
    y0 = lastY = u.my;
    tick0 = tick(x0);
    pitch0 = std::clamp(pitch(y0), kLow, kHigh);
    row0 = (y0 - grid.y + vertical) / row;
    const int snap = u.alt ? 1 : std::max(1, desk.project.snap);
    const int at = std::clamp(floored(tick0, snap), 0, length - 1);
    dirty = false;
    starts.clear();
    if (y0 < grid.y) {
      if (x0 >= grid.x && !desk.project.songMode && desk.locate) desk.locate(at);
      return;
    }
    if (x0 < grid.x) {
      if (y0 < grid.bottom()) listen(desk, pitch0, lastVel);
      return;
    }
    if (y0 >= grid.bottom()) {
      drag = Drag::Velocity;
      velocity(notes, x0, y0);
      return;
    }
    if (secondary || desk.tool == Tool::Delete) { drag = Drag::Erase; erase(notes, x0, y0); return; }
    const size_t i = hit(notes, x0, y0);
    additive = u.ctrl || u.shift;
    if (i < notes.size()) {
      auto& n = notes[i];
      if (desk.tool == Tool::Slice) {
        const int cut = rounded(tick0, snap);
        if (cut > n.tick && cut < n.tick + n.length && cut < length && notes.size() < kMaxNotes) {
          Note rest = n;
          rest.tick = cut;
          rest.length = n.tick + n.length - cut;
          rest.selected = false;
          n.length = cut - n.tick;
          notes.push_back(rest);
          dirty = true;
          finish(desk);
        }
        return;
      }
      if (additive) n.selected = !n.selected;
      else if (!n.selected) { clear(notes); n.selected = true; }
      lastVel = n.velocity;
      lastDur = n.length;
      listen(desk, n.pitch, n.velocity);
      drag = edge(n, x0) ? Drag::Resize : Drag::Move;
    } else if (additive || desk.tool == Tool::Select || desk.tool == Tool::Slice || desk.tool == Tool::Mute) {
      drag = Drag::Band;
    } else {
      if (notes.size() >= kMaxNotes) return;
      clear(notes);
      notes.push_back({channel, at, lastDur, pitch0, lastVel, true});
      dirty = true;
      listen(desk, pitch0, lastVel);
      drag = desk.tool == Tool::Paint ? Drag::Paint : Drag::Move;
      next = at + std::max(desk.project.snap, lastDur);
    }
    for (size_t j = 0; j < notes.size(); ++j) if (selected(notes[j])) starts.push_back({j, notes[j]});
  }
  void move(Ui& u, Desk& desk) {
    auto& notes = desk.project.pattern().notes;
    const double t = tick(u.mx);
    const int p = pitch(u.my);
    const int audible = std::clamp(p, kLow, kHigh);
    const int snap = u.alt ? 1 : std::max(1, desk.project.snap);
    const int delta = rounded(t - tick0, snap);
    if (drag == Drag::Velocity) velocity(notes, u.mx, u.my);
    else if (drag == Drag::Erase) erase(notes, u.mx, u.my);
    else if (drag == Drag::Paint) {
      while (next <= t + 0.00001 && next < length && notes.size() < kMaxNotes) {
        notes.push_back({channel, next, lastDur, audible, lastVel, true});
        next += std::max(desk.project.snap, lastDur);
        dirty = true;
      }
    } else if (drag == Drag::Band) {
      for (auto& n : notes) if (mine(n)) n.selected = n.tick < std::max(t, tick0) && n.tick + n.length > std::min(t, tick0) && n.pitch >= std::min(p, pitch0) && n.pitch <= std::max(p, pitch0);
      if (additive) for (const auto& s : starts) if (s.index < notes.size()) notes[s.index].selected = true;
    } else if (drag == Drag::Move || drag == Drag::Resize) {
      for (const auto& s : starts) {
        if (s.index >= notes.size()) continue;
        auto& n = notes[s.index];
        if (!mine(n)) continue;
        if (drag == Drag::Resize) {
          const int d = std::clamp(s.note.length + delta, std::min(snap, s.note.length), kMaxBars * kBar);
          dirty |= d != n.length;
          n.length = d;
          if (&s == &starts.front()) lastDur = d;
        } else {
          const int at = std::clamp(s.note.tick + delta, 0, length - 1);
          const int tone = std::clamp(s.note.pitch + p - pitch0, kLow, kHigh);
          dirty |= at != n.tick || tone != n.pitch;
          n.tick = at;
          n.pitch = tone;
          if (&s == &starts.front() && tone != heard) listen(desk, tone, n.velocity);
        }
      }
    }
    lastX = u.mx;
    lastY = u.my;
  }
  void mouse(Ui& u, Desk& desk) {
    const Hit h = u.hit(kRoll, area);
    wheel(u);
    if (area.contains(u.mx, u.my)) hover = std::max(0., tick(u.mx));
    if ((h.pressed || h.rightClicked) && drag == Drag::None) {
      down(u, desk, h.rightClicked);
      u.use();
    }
    if (drag != Drag::None) {
      const Event* e = u.pending();
      const bool up = right ? (!h.rightHeld || (e && e->type == Event::Release && e->button == 1)) : (h.released || !h.held);
      if ((lastX != u.mx || lastY != u.my) && u.mx > -100000 && u.my > -100000) move(u, desk);
      if (up) { finish(desk); if (e && e->type == Event::Release) u.use(); }
    } else if (h.hover) {
      const auto& notes = desk.project.pattern().notes;
      const size_t i = hit(notes, u.mx, u.my);
      if (i < notes.size() && edge(notes[i], u.mx)) u.setCursor(Cursor::SizeWE);
    }
  }
  void keyboard(Ui& u, Desk& desk) {
    const auto* e = u.pending();
    if (!e || e->type != Event::KeyDown || drag != Drag::None || u.focus() || u.menuOpen() || u.dialogOpen()) return;
    const int k = e->key;
    if (u.ctrl && (k == 'Z' || k == 'Y')) {
      u.use();
      const auto action = k == 'Y' || u.shift ? desk.redo : desk.undo;
      if (action) action();
      return;
    }
    auto& notes = desk.project.pattern().notes;
    const int snap = std::max(1, desk.project.snap);
    const auto chosen = [this](const Note& n) { return selected(n); };
    const bool any = std::any_of(notes.begin(), notes.end(), chosen);
    bool changed = false;
    const auto paste = [&](int at) {
      for (auto n : clipboard) {
        if (notes.size() >= kMaxNotes) break;
        n.tick += at;
        if (n.tick < 0 || n.tick >= length) continue;
        if (!changed) clear(notes);
        n.channel = channel;
        n.selected = true;
        notes.push_back(n);
        changed = true;
      }
    };
    if (k == key::Delete || k == key::Backspace) changed = std::erase_if(notes, chosen) != 0;
    else if (k == key::Escape) clear(notes);
    else if (u.ctrl && k == 'A') { for (auto& n : notes) if (mine(n)) n.selected = true; }
    else if (u.ctrl && (k == 'C' || k == 'X' || k == 'D' || k == 'B')) {
      if (any) {
        int first = kMaxBars * kBar, end = 0;
        clipboard.clear();
        for (const auto& n : notes) if (selected(n)) {
          first = std::min(first, n.tick);
          end = std::max(end, n.tick + n.length);
          clipboard.push_back(n);
        }
        for (auto& n : clipboard) n.tick -= first;
        if (k == 'X') changed = std::erase_if(notes, chosen) != 0;
        if (k == 'D' || k == 'B') paste(first + ((end - first + snap - 1) / snap) * snap);
      }
    } else if (u.ctrl && k == 'V') paste(floored(hover, snap));
    else if (u.ctrl && (k == 'Q' || k == 'U')) {
      for (auto& n : notes) if (mine(n) && (!any || n.selected)) {
        const int at = std::clamp(rounded(n.tick, snap), 0, length - 1);
        changed |= n.tick != at;
        n.tick = at;
      }
    } else if (k == key::Up || k == key::Down) {
      const int dp = (k == key::Up ? 1 : -1) * (u.shift || u.ctrl ? 12 : 1);
      bool played = false;
      for (auto& n : notes) if (selected(n)) {
        const int p = std::clamp(n.pitch + dp, kLow, kHigh);
        changed |= p != n.pitch;
        n.pitch = p;
        if (!played) { listen(desk, p, n.velocity); played = true; }
      }
    } else if (k == key::Left || k == key::Right) {
      const int dt = (k == key::Right ? 1 : -1) * (u.shift ? kBeat : snap);
      for (auto& n : notes) if (selected(n)) {
        const int at = std::clamp(n.tick + dt, 0, length - 1);
        changed |= at != n.tick;
        n.tick = at;
      }
    } else return;
    u.use();
    if (changed && desk.changed) desk.changed();
  }
  void paint(Ui& u, const Desk& desk) const {
    auto& d = u.d;
    const auto& notes = desk.project.pattern().notes;
    const Color ink = rgb(desk.project.channels[desk.channel].color);
    d.pushClip(area);
    d.box(area, color::kBack);
    d.pushClip({area.x, grid.y, area.w, grid.h});
    for (int p = kHigh; p >= kLow; --p) {
      const float top = y(p);
      if (top + row < grid.y || top > grid.bottom()) continue;
      const bool black = kBlack[p % 12];
      d.box({grid.x, top, grid.w, row}, black ? rgb(0x0d1017) : rgb(0x131722));
      d.box({grid.x, top + row - 1, grid.w, 1}, p % 12 ? rgba(0xffffff, 0.035f) : color::kLine2);
      const Rect keyBox{area.x, top, kKeys - 1, row - 1};
      d.box(keyBox, black ? rgb(0x1b2030) : rgb(0xc9cfdd));
      if (p % 12 == 0 && row >= 9) d.text(keyBox.inset(4, 0), names[static_cast<size_t>(p)], ui(9, 600), color::kBack, Align::Right);
    }
    d.popClip();
    const int snap = std::max(1, desk.project.snap);
    const int fine = snap * px >= 6 ? snap : kStep * px >= 6 ? kStep : kBeat;
    const double end = tick(area.right());
    d.pushClip(grid);
    for (int t = floored(scroll, fine); t <= end; t += fine) {
      const float left = x(t);
      if (left < grid.x || left > grid.right()) continue;
      d.box({left, grid.y, 1, grid.h}, t % kBar == 0 ? rgba(0xffffff, .32f) : t % kBeat == 0 ? color::kLine2 : color::kLine);
    }
    const float finish = std::max(grid.x, x(length));
    if (finish < grid.right()) d.box({finish, grid.y, grid.right() - finish, grid.h}, rgba(0, .5f));
    for (bool own : {false, true}) for (const auto& n : notes) {
      if (mine(n) != own) continue;
      const float left = x(n.tick), top = y(n.pitch), width = std::max(3.f, static_cast<float>(n.length * px) - 1);
      if (left + width < grid.x || left > grid.right() || top + row < grid.y || top > grid.bottom()) continue;
      if (!own) { d.box({left, top + 2, width, row - 4}, rgba(0xffffff, .10f)); continue; }
      const Rect box{left, top + 1, width, row - 2};
      d.box(box, fade(ink, .45f + .55f * static_cast<float>(n.velocity) / 127));
      d.box({left, top + 1, 2, row - 2}, rgba(0, .35f));
      if (n.selected) d.outline(box, rgb(0xffffff), 1.5f);
    }
    if (drag == Drag::Band) {
      const float left = x(tick0), top = grid.y + row0 * row - vertical;
      const Rect band{std::min(left, lastX), std::min(top, lastY), std::abs(lastX - left), std::abs(lastY - top)};
      d.box(band, rgba(0xffffff, .08f), rgba(0xffffff, .8f));
    }
    d.popClip();
    d.box({area.x, area.y, area.w, kRuler}, rgb(0x0b0d13));
    d.box({area.x, grid.bottom(), area.w, kVelocity}, rgb(0x0b0d13));
    d.text({area.x, grid.bottom(), kKeys, kVelocity}, "VEL", ui(9.5f, 700, 0.4f), color::kDim, Align::Center);
    d.pushClip({grid.x, area.y, grid.w, area.h});
    for (int t = floored(scroll, kBeat); t <= end; t += kBeat) {
      const float left = x(t);
      if (left < grid.x - 1 || left > grid.right()) continue;
      const bool bar = t % kBar == 0;
      const int beat = t / kBeat;
      if ((bar || kBeat * px > 26) && beat >= 0 && static_cast<size_t>(beat) < ruler.size())
        d.text({left + 3, area.y, 40, kRuler}, ruler[static_cast<size_t>(beat)], ui(10), color::kDim);
      d.box({left, bar ? area.y : grid.y - 5, 1, bar ? kRuler : 5.f}, color::kFaint);
    }
    d.box({grid.x, grid.bottom(), grid.w, 1}, color::kLine2);
    for (const auto& n : notes) if (mine(n)) {
      const float left = x(n.tick);
      if (left < grid.x - 4 || left > area.right()) continue;
      const float height = static_cast<float>(n.velocity) * (kVelocity - 8) / 127;
      const float top = area.bottom() - 4 - height;
      const Color c = n.selected ? rgb(0xffffff) : ink;
      d.box({left, top, 3, height}, c);
      d.box({left - 1, top - 2, 5, 3}, c);
    }
    const float head = x(desk.patternTick);
    if (desk.patternTick >= 0 && head >= grid.x && head <= grid.right()) d.box({head, area.y, 1, area.h}, rgb(0xffffff));
    d.popClip();
    d.popClip();
  }
};

PianoRoll::PianoRoll() : s_(std::make_unique<State>()) {}
PianoRoll::~PianoRoll() = default;
Vec2 PianoRoll::place(double tick, int pitch) const { return {s_->x(tick), s_->y(pitch) + s_->row / 2}; }
void PianoRoll::draw(Ui& u, const Rect& r, Desk& desk, bool keys) {
  if (r.w <= kKeys + 1 || r.h <= kRuler + kVelocity || desk.channel >= desk.project.channels.size() || desk.project.current >= desk.project.patterns.size()) return;
  s_->layout(r, desk);
  if (keys) s_->keyboard(u, desk);
  if (desk.channel >= desk.project.channels.size() || desk.project.current >= desk.project.patterns.size()) return;
  s_->layout(r, desk);
  s_->mouse(u, desk);
  s_->paint(u, desk);
}

}  // namespace omapp::studio
