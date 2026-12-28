#pragma once

#include <algorithm>
#include <cmath>
#include <utility>
#include "studio/editor.h"

namespace omapp::studio {

class Arrangement {
  static constexpr int limit = kSongBars * kBar;
  static constexpr Id id = makeId("studio-arrangement");
  enum class Drag { None, Move, Resize, Paint, Erase, Band, Ruler };
  struct Start { size_t index; Clip clip; };
  Drag drag = Drag::None;
  std::vector<Start> starts;
  std::vector<Clip> clipboard;
  Rect area{}, grid{};
  double px = 0, scroll = 0, initialTick = 0, hover = 0;
  float height = 44, vertical = 0, x0 = 0, y0 = 0, row0 = 0, lastX = 0, lastY = 0;
  int initialTrack = 0, hoverTrack = 0, next = 0, anchor = 0;
  bool dirty = false, right = false, additive = false;

  float x(double tick) const { return grid.x + static_cast<float>((tick - scroll) * px); }
  float y(int track) const { return grid.y + static_cast<float>(track) * height - vertical; }
  double tick(float a) const { return scroll + (a - grid.x) / px; }
  int track(float b) const { return static_cast<int>(std::floor((b - grid.y + vertical) / height)); }
  static int nearest(double t, int snap) { return static_cast<int>(std::floor(t / snap + 0.5)) * snap; }
  static int floorTo(double t, int snap) { return std::max(0, static_cast<int>(std::floor(t / snap + 0.00001)) * snap); }
  static void clear(Song& song) { for (auto& c : song.clips) c.selected = false; }
  static void notify(Desk& desk) { if (desk.changed) desk.changed(); }
  static bool split(Song& song, size_t i, int at) {
    auto& c = song.clips[i];
    const int end = c.start + c.length;
    if (at <= c.start || at >= end) return false;
    Clip tail = newClip(c.track, c.pattern, at, end - at);
    tail.mute = c.mute;
    c.length = at - c.start;
    song.clips.push_back(std::move(tail));
    return true;
  }
  static bool add(Project& p, int row, int at) {
    if (row < 0 || row >= kSongTracks || at > limit - kStep) return false;
    p.song.clips.push_back(newClip(row, p.pattern().id, at, p.pattern().length()));
    return true;
  }
  size_t hit(const Song& song, float a, float b) const {
    if (grid.contains(a, b)) {
      const int row = track(b);
      for (size_t i = song.clips.size(); i-- > 0;) {
        const auto& c = song.clips[i];
        if (row == c.track && a >= x(c.start) && a < x(c.start + c.length)) return i;
      }
    }
    return song.clips.size();
  }
  bool edge(const Clip& c, float a) const { return c.length * px > 14 && a > x(c.start + c.length) - 7; }
  void erase(Song& song, float a, float b) {
    const auto i = hit(song, a, b);
    if (i < song.clips.size()) {
      song.clips.erase(song.clips.begin() + static_cast<std::ptrdiff_t>(i));
      dirty = true;
    }
  }
  void layout(Ui& u, Rect r, const Project& p) {
    area = r;
    grid = {r.x + 136, r.y + 24, r.w - 136, r.h - 24};
    if (px == 0) {
      const int bars = std::clamp(songLength(p) / kBar + 4, 16, 64);
      px = std::clamp((grid.w - 12.) / (bars * kBar), .006, 1.2);
      height = std::clamp(std::floor(grid.h / kSongTracks), 36.f, 64.f);
    }
    float sideways = 0;
    const float w = u.wheel(id, area, &sideways);
    scroll += sideways * kNotch / px;
    if (w) {
      if (u.ctrl) {
        const double at = tick(u.mx);
        px = std::clamp(px * std::pow(1.2, w), .006, 1.2);
        scroll = at - (u.mx - grid.x) / px;
      } else if (u.alt) height = std::clamp(height + 4 * w, 24.f, 96.f);
      else if (u.shift) scroll -= w * kNotch / px;
      else vertical -= w * kNotch;
    }
    scroll = std::clamp(scroll, 0., std::max(0., limit - grid.w / px));
    vertical = std::clamp(vertical, 0.f, std::max(0.f, kSongTracks * height - grid.h));
    if (area.contains(u.mx, u.my)) {
      hover = std::max(0., tick(u.mx));
      hoverTrack = std::clamp(track(u.my), 0, kSongTracks - 1);
    }
  }
  void down(Ui& u, Desk& desk, const Hit& h) {
    auto& p = desk.project;
    auto& song = p.song;
    auto& clips = song.clips;
    x0 = lastX = u.mx;
    y0 = lastY = u.my;
    initialTick = tick(x0);
    initialTrack = track(y0);
    row0 = (y0 - grid.y + vertical) / height;
    right = h.rightClicked;
    dirty = false;
    starts.clear();
    const int snap = u.alt ? 1 : std::max(1, song.snap);
    anchor = floorTo(initialTick, snap);
    if (y0 < grid.y) {
      if (x0 < grid.x) return;
      if (h.doubleClicked) {
        song.loopStart = song.loopEnd = 0;
        notify(desk);
      } else drag = Drag::Ruler;
      return;
    }
    if (initialTrack < 0 || initialTrack >= kSongTracks) return;
    if (x0 < grid.x) {
      auto& tr = song.tracks[static_cast<size_t>(initialTrack)];
      if (x0 > grid.x - 24) tr.solo = !tr.solo;
      else if (x0 > grid.x - 44) tr.mute = !tr.mute;
      else return;
      notify(desk);
      return;
    }
    if (right || desk.tool == Tool::Delete) { drag = Drag::Erase; erase(song, x0, y0); return; }
    const auto i = hit(song, x0, y0);
    additive = u.ctrl || u.shift;
    if (i < clips.size()) {
      auto& c = clips[i];
      if (desk.tool == Tool::Slice) {
        if (split(song, i, nearest(initialTick, snap))) notify(desk);
        return;
      }
      if (desk.tool == Tool::Mute) { c.mute = !c.mute; notify(desk); return; }
      if (h.doubleClicked && openPattern) { openPattern(c.pattern); return; }
      if (additive) c.selected = !c.selected;
      else if (!c.selected) { clear(song); c.selected = true; }
      drag = edge(c, x0) ? Drag::Resize : Drag::Move;
    } else if (additive || desk.tool == Tool::Select) {
      drag = Drag::Band;
      if (!additive) clear(song);
    } else if (desk.tool == Tool::Draw || desk.tool == Tool::Paint) {
      clear(song);
      if (!add(p, initialTrack, anchor)) return;
      clips.back().selected = true;
      dirty = true;
      next = anchor + clips.back().length;
      drag = desk.tool == Tool::Paint ? Drag::Paint : Drag::Move;
    }
    for (size_t j = 0; j < clips.size(); ++j) if (clips[j].selected) starts.push_back({j, clips[j]});
  }
  void move(Ui& u, Desk& desk) {
    auto& p = desk.project;
    auto& song = p.song;
    auto& clips = song.clips;
    const int snap = u.alt ? 1 : std::max(1, song.snap);
    const double t = tick(u.mx);
    const int row = track(u.my);
    const int dt = nearest(t - initialTick, snap);
    if (drag == Drag::Ruler && (dirty || std::abs(u.mx - x0) > 4)) {
      const int end = nearest(t, snap);
      song.loopStart = std::clamp(std::min(anchor, end), 0, limit - kBeat);
      song.loopEnd = std::max(anchor, end);
      if (song.loopEnd - song.loopStart < kBeat) song.loopEnd = song.loopStart + std::max(kBeat, snap);
      song.loopEnd = std::min(song.loopEnd, limit);
      dirty = true;
    } else if (drag == Drag::Erase) erase(song, u.mx, u.my);
    else if (drag == Drag::Paint) {
      while (next <= t + .00001 && add(p, initialTrack, next)) next += clips.back().length;
    } else if (drag == Drag::Band) {
      for (auto& c : clips) c.selected = c.start < std::max(t, initialTick) && c.start + c.length > std::min(t, initialTick) && c.track >= std::min(row, initialTrack) && c.track <= std::max(row, initialTrack);
      if (additive) for (const auto& s : starts) if (s.index < clips.size()) clips[s.index].selected = true;
    } else if (drag == Drag::Move || drag == Drag::Resize) {
      for (const auto& s : starts) {
        if (s.index >= clips.size() || clips[s.index].id != s.clip.id) continue;
        auto& c = clips[s.index];
        if (drag == Drag::Move) {
          const int at = std::clamp(s.clip.start + dt, 0, limit - kStep);
          const int tr = std::clamp(s.clip.track + row - initialTrack, 0, kSongTracks - 1);
          dirty |= c.start != at || c.track != tr;
          c.start = at;
          c.track = tr;
        } else {
          const int minimum = u.alt ? kStep : std::min(snap, s.clip.length);
          const int len = std::min(std::max(minimum, s.clip.length + dt), limit);
          dirty |= c.length != len;
          c.length = len;
        }
      }
    }
    lastX = u.mx;
    lastY = u.my;
  }
  void keyboard(Ui& u, Desk& desk) {
    const auto* event = u.pending();
    if (!event || event->type != Event::KeyDown || u.busy() || u.focus() || u.dialogOpen() || u.menuOpen()) return;
    const int k = event->key;
    auto& p = desk.project;
    auto& song = p.song;
    auto& clips = song.clips;
    const int snap = std::max(1, song.snap);
    int first = limit, end = 0, top = kSongTracks;
    bool allMuted = true, changed = false;
    for (const auto& c : clips) if (c.selected) {
      first = std::min(first, c.start);
      end = std::max(end, c.start + c.length);
      top = std::min(top, c.track);
      allMuted &= c.mute;
    }
    const bool any = top < kSongTracks;
    const auto remove = [&] { changed = std::erase_if(clips, [](const Clip& c) { return c.selected; }) != 0; };
    const auto paste = [&](const std::vector<Clip>& source, int at, int row) {
      for (auto c : source) {
        c.track += row;
        c.start += at;
        if (!p.find(c.pattern) || c.track >= kSongTracks || c.start > limit - kStep) continue;
        if (!changed) clear(song);
        c.id = newId();
        c.selected = true;
        clips.push_back(std::move(c));
        changed = true;
      }
    };
    if (k == key::Delete || k == key::Backspace) remove();
    else if (u.ctrl && k == 'Z') {
      if (u.shift) { if (desk.redo) desk.redo(); }
      else if (desk.undo) desk.undo();
      reset();
    } else if (u.ctrl && k == 'Y') {
      if (desk.redo) desk.redo();
      reset();
    } else if (u.ctrl && k == 'A') { for (auto& c : clips) c.selected = true; }
    else if (u.ctrl && (k == 'C' || k == 'X' || k == 'D' || k == 'B')) {
      if (any) {
        std::vector<Clip> copies;
        for (auto c : clips) if (c.selected) { c.start -= first; c.track -= top; copies.push_back(std::move(c)); }
        if (k == 'C' || k == 'X') clipboard = std::move(copies);
        else paste(copies, first + ((end - first + snap - 1) / snap) * snap, top);
        if (k == 'X') remove();
      }
    } else if (u.ctrl && k == 'V') paste(clipboard, floorTo(hover, snap), hoverTrack);
    else if (u.ctrl && k == 'E') {
      const int at = nearest(desk.songTick >= 0 ? desk.songTick : hover, snap);
      const size_t count = clips.size();
      for (size_t i = 0; i < count; ++i) if (!any || clips[i].selected) changed |= split(song, i, at);
    } else if (u.ctrl && k == 'L') {
      if (any) { song.loopStart = first; song.loopEnd = end; changed = true; }
    } else if (!u.ctrl && k == '0') {
      for (auto& c : clips) if (c.selected) { c.mute = !allMuted; changed = true; }
    } else if (!u.ctrl && (k == key::Left || k == key::Right || k == key::Up || k == key::Down)) {
      const int dt = k == key::Left ? -snap : k == key::Right ? snap : 0;
      const int dr = k == key::Up ? -1 : k == key::Down ? 1 : 0;
      for (auto& c : clips) if (c.selected) {
        const int at = std::clamp(c.start + dt, 0, limit - kStep);
        const int row = std::clamp(c.track + dr, 0, kSongTracks - 1);
        changed |= c.start != at || c.track != row;
        c.start = at;
        c.track = row;
      }
    } else return;
    u.use();
    if (changed) notify(desk);
  }
  void paint(Ui& u, const Desk& desk) const {
    const auto& p = desk.project;
    const auto& song = p.song;
    auto& d = u.d;
    const bool hasLoop = song.loopEnd > song.loopStart;
    const bool solo = std::any_of(song.tracks.begin(), song.tracks.end(), [](const SongTrack& tr) { return tr.solo; });
    const double barWidth = px * kBar;
    d.pushClip(area);
    d.box(area, rgb(0x0f1116));
    d.pushClip({area.x, grid.y, area.w, grid.h});
    for (int i = 0; i < kSongTracks; ++i) {
      const float top = y(i);
      if (top > area.bottom() || top + height < grid.y) continue;
      d.box({grid.x, top, grid.w, height}, i % 2 ? rgb(0x121419) : rgb(0x14171d));
      d.box({area.x, top + height - 1, area.w, 1}, rgba(0xffffff, .05f));
    }
    const int unit = barWidth >= 220 ? kStep : barWidth >= 56 ? kBeat : kBar;
    for (int t = floorTo(scroll, unit); t <= limit && x(t) <= grid.right(); t += unit) {
      if (x(t) < grid.x) continue;
      const bool bar = t % kBar == 0;
      if (bar && barWidth < 14 && t / kBar % 4 != 0) continue;
      const Color line = bar ? rgba(0xffffff, t / kBar % 4 == 0 ? .20f : .10f) : rgba(0xffffff, t % kBeat == 0 ? .055f : .03f);
      d.box({x(t), grid.y, 1, grid.h}, line);
    }
    if (hasLoop) d.box({x(song.loopStart), grid.y, static_cast<float>((song.loopEnd - song.loopStart) * px), grid.h}, rgba(0x2fb9f5, .07f));
    d.pushClip(grid);
    for (const auto& c : song.clips) {
      if (c.track < 0 || c.track >= kSongTracks) continue;
      const Rect box{x(c.start), y(c.track) + 2, std::max(3.f, static_cast<float>(c.length * px) - 1), height - 5};
      if (intersect(box, grid).empty()) continue;
      const auto& tr = song.tracks[static_cast<size_t>(c.track)];
      const bool off = c.mute || tr.mute || (solo && !tr.solo);
      const Color ink = rgb(patternColor(p, c.pattern));
      const auto* pattern = p.find(c.pattern);
      d.box(box, fade(ink, off ? .28f : .26f));
      const Color titleInk = fade(ink, off ? .4f : 1.f);
      d.box({box.x, box.y, box.w, 12}, titleInk);
      d.box({box.x, box.y, 2, box.h}, titleInk);
      if (pattern && box.w > 18 && box.h > 20) {
        int low = 127, high = 0;
        for (const auto& n : pattern->notes) { low = std::min(low, n.pitch); high = std::max(high, n.pitch); }
        const float span = static_cast<float>(std::max(12, high - low + 1));
        const float body = box.h - 15;
        const int len = pattern->length();
        const int first = std::max(0, static_cast<int>(scroll) - c.start) / len * len;
        d.pushClip(intersect(grid, {box.x, box.y + 12, box.w, box.h - 12}));
        const Color noteInk = fade(ink, off ? .35f : .9f);
        for (int rep = first; rep < c.length && x(c.start + rep) < grid.right(); rep += len) {
          for (const auto& n : pattern->notes) {
            if (rep + n.tick >= c.length) continue;
            const float a = x(c.start + rep + n.tick);
            if (a > grid.right()) continue;
            const float w = std::max(1.5f, static_cast<float>(std::min(n.length, c.length - rep - n.tick) * px) - .5f);
            const float b = box.y + 13 + (1 - (n.pitch - low + .5f) / span) * body;
            d.box({a, b, w, 1.5f}, noteInk);
          }
        }
        d.popClip();
      }
      if (box.w > 30) {
        const float left = std::max(box.x, grid.x);
        d.text({left + 5, box.y, std::max(0.f, box.right() - left - 7), 12}, pattern ? pattern->name : "?", ui(9.5f, 600), rgb(0x0b0d12));
      }
      if (c.selected) d.outline(box.inset(.75f), rgb(0xffffff), 1.5f);
    }
    d.popClip();
    for (int i = 0; i < kSongTracks; ++i) {
      const float top = y(i);
      if (top > area.bottom() || top + height < grid.y) continue;
      const auto& tr = song.tracks[static_cast<size_t>(i)];
      d.box({area.x, top, 135, height - 1}, rgb(0x181b22));
      d.text({area.x + 10, top, 82, height}, tr.name, ui(10.5f, 600), color::kText);
      for (int j = 0; j < 2; ++j) {
        const bool on = j ? tr.solo : tr.mute;
        const Rect button{grid.x - (j ? 22.f : 42.f), top + height / 2 - 8, 16, 16};
        d.box(button, on ? (j ? rgb(0x7bd96a) : color::kWarn) : rgba(0xffffff, .06f));
        d.text(button, j ? "S" : "M", ui(9, 700), on ? rgb(0x0b0d12) : color::kDim, Align::Center);
      }
    }
    d.popClip();
    d.box({area.x, area.y, area.w, 24}, rgb(0x0f1116));
    d.box({area.x, grid.y - 1, area.w, 1}, rgba(0xffffff, .08f));
    if (hasLoop) {
      const float left = std::max(grid.x, x(song.loopStart));
      d.box({left, grid.y - 6, std::max(2.f, x(song.loopEnd) - left), 5}, rgba(0x2fb9f5, .55f));
    }
    const int every = barWidth >= 34 ? 1 : barWidth >= 16 ? 2 : barWidth >= 8 ? 4 : 8;
    for (int b = std::max(0, static_cast<int>(std::floor(scroll / kBar))); b * kBar <= limit && x(b * kBar) <= grid.right(); ++b) {
      const float a = x(b * kBar);
      if (a < grid.x - 1) continue;
      const bool numbered = b % every == 0;
      d.box({a, numbered ? area.y + 4 : grid.y - 7, 1, numbered ? 20.f : 7.f}, rgba(0xffffff, .25f));
      if (numbered) d.text({a + 4, area.y, 40, 20}, std::to_string(b + 1), ui(10), color::kDim);
    }
    d.box({area.x, area.y, 135, 23}, rgb(0x0f1116));
    if (desk.songTick >= 0) {
      const float a = x(desk.songTick);
      if (a >= grid.x && a <= area.right()) {
        d.box({a, area.y, 1, area.h}, rgb(0xffffff));
        d.triangle({a - 5, area.y}, {a + 6, area.y}, {a + .5f, area.y + 7}, rgb(0xffffff));
      }
    }
    if (drag == Drag::Band) {
      const float left = x(initialTick), top = grid.y + row0 * height - vertical;
      const Rect band{std::min(left, lastX), std::min(top, lastY), std::abs(lastX - left), std::abs(lastY - top)};
      d.box(band, rgba(0xffffff, .08f), rgba(0xffffff, .8f));
    }
    d.popClip();
  }

 public:
  std::function<void(std::string)> openPattern;
  Vec2 place(double t, int row) const { return {x(t), y(row) + height / 2}; }
  void reset() { drag = Drag::None; starts.clear(); dirty = false; }
  void draw(Ui& u, Rect r, Desk& desk, bool keys) {
    if (r.w <= 148 || r.h <= 24) return;
    layout(u, r, desk.project);
    if (keys) keyboard(u, desk);
    const Hit h = u.hit(id, area);
    if ((h.pressed || h.rightClicked) && drag == Drag::None) { down(u, desk, h); u.use(); }
    if (drag != Drag::None) {
      const Event* e = u.pending();
      const bool up = right ? (!h.rightHeld || (e && e->type == Event::Release && e->button == 1)) : (h.released || !h.held);
      if ((lastX != u.mx || lastY != u.my) && u.mx > -100000 && u.my > -100000) move(u, desk);
      if (up) {
        const bool locate = drag == Drag::Ruler && !dirty && desk.project.songMode;
        const bool commit = dirty;
        reset();
        if (locate && desk.locate) desk.locate(anchor);
        if (commit) notify(desk);
        if (e && e->type == Event::Release) u.use();
      }
    } else if (h.hover) {
      const auto& song = desk.project.song;
      const auto i = hit(song, u.mx, u.my);
      if (i < song.clips.size()) {
        if (desk.tool == Tool::Slice) u.setCursor(Cursor::SizeWE);
        else if (desk.tool != Tool::Delete && desk.tool != Tool::Mute && edge(song.clips[i], u.mx)) u.setCursor(Cursor::SizeWE);
      }
    }
    paint(u, desk);
  }
};

}  // namespace omapp::studio
