// The draw list and the preparation of the waveforms: portable (owner: app).
#include <atomic>
#include <cstring>

#include "gfx/gfx.h"

namespace omapp {

namespace {

uint32_t floatBits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

// Half float of a value in 0..65504, enough for the bands.
uint16_t halfFloat(float f) {
  if (!(f > 5.97e-8f)) return 0;
  if (f > 65504.0f) f = 65504.0f;
  uint32_t u = floatBits(f);
  const int e = static_cast<int>(u >> 23) - 127;
  if (e < -14) return static_cast<uint16_t>(std::lround(f * 16777216.0f));  // subnormal: units of 2^-24
  const uint32_t rounded = u + 0x1000;                                      // nearest, carries into the exponent
  return static_cast<uint16_t>(((rounded >> 13) - (112u << 10)) & 0x7fff);
}

constexpr float kTurn = 6.2831853f;

}  // namespace

Color mix(Color a, Color b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  uint32_t out = 0;
  for (int shift = 0; shift < 32; shift += 8) {
    const float x = static_cast<float>((a.v >> shift) & 255);
    const float y = static_cast<float>((b.v >> shift) & 255);
    out |= static_cast<uint32_t>(x + (y - x) * t + 0.5f) << shift;
  }
  return Color{out};
}

std::shared_ptr<WaveData> buildWave(const int8_t* fineTop, const int8_t* fineBottom, size_t fineCount, double finePerSecond,
                                    const float* low, const float* mid, const float* high, size_t bandCount, double bandsPerSecond,
                                    double duration) {
  static std::atomic<uint64_t> nextId{1};
  auto w = std::make_shared<WaveData>();
  w->id = nextId.fetch_add(1);
  w->duration = duration;
  if (fineTop && fineBottom && fineCount && finePerSecond > 0) {
    // A two-hour mix would take over 100 MB at the finest level: it starts one or more levels higher.
    size_t skip = 0;
    while ((fineCount >> skip) > (8u << 20)) skip++;
    const size_t step = size_t{1} << skip;
    size_t n = (fineCount + step - 1) / step;
    w->envPerSecond = finePerSecond / static_cast<double>(step);
    w->env.reserve(n * 4 + 64);
    for (size_t i = 0; i < n; i++) {
      int8_t top = 0;
      int8_t bottom = 0;
      for (size_t k = i * step; k < std::min(fineCount, (i + 1) * step); k++) {
        top = std::max(top, fineTop[k]);
        bottom = std::min(bottom, fineBottom[k]);
      }
      w->env.push_back(top);
      w->env.push_back(bottom);
    }
    w->envLevels.push_back({0, static_cast<uint32_t>(n)});
    while (n > 64) {
      const WaveData::Level from = w->envLevels.back();
      const size_t m = (n + 1) / 2;
      const uint32_t first = static_cast<uint32_t>(w->env.size() / 2);
      for (size_t i = 0; i < m; i++) {
        const size_t a = (from.first + i * 2) * 2;
        const bool two = i * 2 + 1 < n;
        w->env.push_back(two ? std::max(w->env[a], w->env[a + 2]) : w->env[a]);
        w->env.push_back(two ? std::min(w->env[a + 1], w->env[a + 3]) : w->env[a + 1]);
      }
      w->envLevels.push_back({first, static_cast<uint32_t>(m)});
      n = m;
    }
  }
  if (low && mid && high && bandCount && bandsPerSecond > 0) {
    // Levels are computed on floats, then stored as half floats.
    std::vector<float> level(bandCount * 3);
    for (size_t i = 0; i < bandCount; i++) {
      level[i * 3] = low[i];
      level[i * 3 + 1] = mid[i];
      level[i * 3 + 2] = high[i];
    }
    w->bandsPerSecond = bandsPerSecond;
    w->bands.reserve(bandCount * 8 + 256);
    size_t n = bandCount;
    for (;;) {
      w->bandLevels.push_back({static_cast<uint32_t>(w->bands.size() / 4), static_cast<uint32_t>(n)});
      for (size_t i = 0; i < n; i++) {
        for (int c = 0; c < 3; c++) w->bands.push_back(halfFloat(level[i * 3 + static_cast<size_t>(c)]));
        w->bands.push_back(0);
      }
      if (n <= 64) break;
      const size_t m = (n + 1) / 2;
      for (size_t i = 0; i < m; i++) {
        for (size_t c = 0; c < 3; c++) {
          const float a = level[i * 2 * 3 + c];
          level[i * 3 + c] = i * 2 + 1 < n ? std::max(a, level[(i * 2 + 1) * 3 + c]) : a;
        }
      }
      n = m;
    }
  }
  return w;
}

// ---------------------------------------------------------------------------
// DrawList
// ---------------------------------------------------------------------------
void DrawList::reset(float scale, int widthPx, int heightPx) {
  scale_ = scale;
  widthPx_ = widthPx;
  heightPx_ = heightPx;
  layer_ = 0;
  alpha_ = 1;
  alphas_.clear();
  clips_.clear();
  clip_ = {0, 0, static_cast<float>(widthPx), static_cast<float>(heightPx)};
  for (Bucket& b : buckets_) {
    b.quads.clear();
    b.cmds.clear();
  }
  waves_.clear();
}

void DrawList::pushClip(const Rect& r) {
  clips_.push_back(clip_);
  clip_.x0 = std::max(clip_.x0, snap(r.x));
  clip_.y0 = std::max(clip_.y0, snap(r.y));
  clip_.x1 = std::max(clip_.x0, std::min(clip_.x1, snap(r.right())));
  clip_.y1 = std::max(clip_.y0, std::min(clip_.y1, snap(r.bottom())));
}

void DrawList::popClip() {
  if (clips_.empty()) return;
  clip_ = clips_.back();
  clips_.pop_back();
}

Rect DrawList::clip() const {
  return {clip_.x0 / scale_, clip_.y0 / scale_, (clip_.x1 - clip_.x0) / scale_, (clip_.y1 - clip_.y0) / scale_};
}

void DrawList::pushAlpha(float a) {
  alphas_.push_back(alpha_);
  alpha_ *= std::clamp(a, 0.0f, 1.0f);
}

void DrawList::popAlpha() {
  if (alphas_.empty()) return;
  alpha_ = alphas_.back();
  alphas_.pop_back();
}

Quad& DrawList::push(Shape shape, float x0, float y0, float x1, float y1, int wave) {
  // Outside the clip: written in a spare quad, nothing is queued.
  static thread_local Quad spare;
  if (x0 >= clip_.x1 || y0 >= clip_.y1 || x1 <= clip_.x0 || y1 <= clip_.y0) return spare;
  Bucket& b = buckets_[static_cast<size_t>(layer_)];
  if (b.cmds.empty() || wave >= 0 || b.cmds.back().wave >= 0) {
    b.cmds.push_back({static_cast<uint32_t>(b.quads.size()), 0, wave});
  }
  b.cmds.back().count++;
  Quad& q = b.quads.emplace_back();
  q.rect[0] = x0;
  q.rect[1] = y0;
  q.rect[2] = x1;
  q.rect[3] = y1;
  q.clip[0] = clip_.x0;
  q.clip[1] = clip_.y0;
  q.clip[2] = clip_.x1;
  q.clip[3] = clip_.y1;
  for (float& p : q.p) p = 0;
  q.c[0] = q.c[1] = q.c[2] = 0;
  q.c[3] = static_cast<uint32_t>(shape);
  return q;
}

void DrawList::box(const Rect& r, Color top, Color bottom, Color border, float borderWidth, float radius, bool horizontal) {
  if (r.empty()) return;
  const float x0 = snap(r.x);
  const float y0 = snap(r.y);
  const float x1 = std::max(x0 + 1, snap(r.right()));
  const float y1 = std::max(y0 + 1, snap(r.bottom()));
  Quad& q = push(Shape::Box, x0, y0, x1, y1);
  q.p[0] = std::min({radius * scale_, (x1 - x0) * 0.5f, (y1 - y0) * 0.5f});
  q.p[1] = borderWidth > 0 && border.visible() ? std::max(1.0f, std::floor(borderWidth * scale_ + 0.01f)) : 0.0f;
  q.c[0] = color(top);
  q.c[1] = color(bottom);
  q.c[2] = color(border);
  if (top.v != bottom.v) q.c[3] |= (horizontal ? 2u : 1u) << 8;
}

void DrawList::soft(const Rect& r, Color fill) {
  if (r.empty()) return;
  const float x0 = r.x * scale_;
  const float y0 = r.y * scale_;
  const float x1 = r.right() * scale_;
  const float y1 = r.bottom() * scale_;
  Quad& q = push(Shape::Soft, std::floor(x0), std::floor(y0), std::ceil(x1), std::ceil(y1));
  q.p[0] = x0;
  q.p[1] = y0;
  q.p[2] = x1;
  q.p[3] = y1;
  q.c[0] = color(fill);
}

void DrawList::shadow(const Rect& r, Color c, float blur, float dx, float dy, float spread, float radius, bool inner) {
  const float x0 = snap(r.x);
  const float y0 = snap(r.y);
  const float x1 = snap(r.right());
  const float y1 = snap(r.bottom());
  const float sigma = std::max(0.01f, blur * 0.5f * scale_);
  const float grow = spread * scale_;
  if (inner) {
    // The hole of an inset shadow: the box minus the spread, moved.
    Quad& q = push(Shape::Shadow, x0, y0, x1, y1);
    q.p[0] = std::max(0.0f, radius * scale_ - grow);
    q.p[1] = sigma;
    q.p[2] = -grow;  // the casting box is bigger or smaller than the quad by this much
    q.c[0] = color(c);
    q.c[1] = floatBits(dx * scale_);
    q.c[2] = floatBits(dy * scale_);
    q.c[3] |= 1u << 8;
    return;
  }
  const float reach = std::ceil(sigma * 2.6f) + 1;
  Quad& q = push(Shape::Shadow, x0 + dx * scale_ - grow - reach, y0 + dy * scale_ - grow - reach, x1 + dx * scale_ + grow + reach,
                 y1 + dy * scale_ + grow + reach);
  q.p[0] = std::max(0.0f, radius * scale_ + (radius > 0 ? grow : 0));
  q.p[1] = sigma;
  q.p[2] = -reach;
  q.c[0] = color(c);
}

void DrawList::glow(const Rect& r, Color c, float blur) {
  const float far = blur * 2;
  for (const Rect& side : {Rect{r.x - far, r.y - far, r.w + far * 2, far}, Rect{r.x - far, r.bottom(), r.w + far * 2, far},
                           Rect{r.x - far, r.y, far, r.h}, Rect{r.right(), r.y, far, r.h}}) {
    pushClip(side);
    shadow(r, c, blur);
    popClip();
  }
}

void DrawList::dashes(const Rect& r, Color c, float width) {
  const float dash = 3 * width, step = 5 * width;
  for (float x = r.x; x < r.right(); x += step) {
    const float w = std::min(dash, r.right() - x);
    box({x, r.y, w, width}, c);
    box({x, r.bottom() - width, w, width}, c);
  }
  for (float y = r.y + step; y < r.bottom() - width; y += step) {
    const float h = std::min(dash, r.bottom() - width - y);
    box({r.x, y, width, h}, c);
    box({r.right() - width, y, width, h}, c);
  }
}

void DrawList::line(Vec2 a, Vec2 b, Color c, float width) {
  const float s = scale_;
  const float half = std::max(0.5f, width * s * 0.5f);
  const float x0 = std::floor(std::min(a.x, b.x) * s - half - 1);
  const float y0 = std::floor(std::min(a.y, b.y) * s - half - 1);
  const float x1 = std::ceil(std::max(a.x, b.x) * s + half + 1);
  const float y1 = std::ceil(std::max(a.y, b.y) * s + half + 1);
  Quad& q = push(Shape::Segment, x0, y0, x1, y1);
  q.p[0] = a.x * s;
  q.p[1] = a.y * s;
  q.p[2] = b.x * s;
  q.p[3] = b.y * s;
  q.c[0] = color(c);
  q.c[1] = floatBits(half);
}

void DrawList::ring(Vec2 c, float radius, float width, Color col, float from, float to) {
  if (to <= from) return;
  const float s = scale_;
  const float out = (radius + width * 0.5f) * s + 1;
  Quad& q = push(Shape::Ring, std::floor(c.x * s - out), std::floor(c.y * s - out), std::ceil(c.x * s + out), std::ceil(c.y * s + out));
  q.p[0] = c.x * s;
  q.p[1] = c.y * s;
  q.p[2] = radius * s;
  q.p[3] = std::max(0.5f, width * s * 0.5f);
  q.c[0] = color(col);
  q.c[1] = floatBits((from + to) * 0.5f * kTurn);
  q.c[2] = floatBits(std::min(1.0f, to - from) * 0.5f * kTurn);
}

void DrawList::disc(Vec2 c, float radius, Color col) {
  const float s = scale_;
  const float out = radius * s + 1;
  Quad& q = push(Shape::Ring, std::floor(c.x * s - out), std::floor(c.y * s - out), std::ceil(c.x * s + out), std::ceil(c.y * s + out));
  q.p[0] = c.x * s;
  q.p[1] = c.y * s;
  q.p[2] = 0;
  q.p[3] = radius * s;
  q.c[0] = color(col);
  q.c[1] = floatBits(0);
  q.c[2] = floatBits(kTurn);
}

void DrawList::triangle(Vec2 a, Vec2 b, Vec2 c, Color col) {
  const float s = scale_;
  const float x0 = std::floor(std::min({a.x, b.x, c.x}) * s - 1);
  const float y0 = std::floor(std::min({a.y, b.y, c.y}) * s - 1);
  const float x1 = std::ceil(std::max({a.x, b.x, c.x}) * s + 1);
  const float y1 = std::ceil(std::max({a.y, b.y, c.y}) * s + 1);
  Quad& q = push(Shape::Triangle, x0, y0, x1, y1);
  q.p[0] = a.x * s;
  q.p[1] = a.y * s;
  q.p[2] = b.x * s;
  q.p[3] = b.y * s;
  q.c[0] = color(col);
  q.c[1] = floatBits(c.x * s);
  q.c[2] = floatBits(c.y * s);
}

void DrawList::glyphs(const TextRun& run, float penX, float baseline, uint32_t rgbaColor, size_t count) {
  for (size_t i = 0; i < count; i++) {
    const TextRun::Glyph& g = run.glyphs[i];
    const float x = penX + g.x;
    // Quarter of pixel steps: even spacing without a texture per position.
    float whole = std::floor(x);
    int quarter = static_cast<int>((x - whole) * 4.0f + 0.5f);
    if (quarter == 4) {
      quarter = 0;
      whole += 1;
    }
    const AtlasGlyph* a = text_.glyph(g.face, g.index, g.size, quarter);
    if (!a || a->w == 0) continue;
    const float gx = whole + a->ox;
    const float gy = std::floor(baseline + g.y + 0.5f) + a->oy;
    Quad& q = push(Shape::Glyph, gx, gy, gx + a->w, gy + a->h);
    q.p[0] = a->x;
    q.p[1] = a->y;
    q.c[0] = rgbaColor;
  }
}

float DrawList::width(std::string_view s, const Font& f) { return s.empty() ? 0.0f : text_.shape(s, f).width / scale_; }

float DrawList::text(const Rect& r, std::string_view s, const Font& f, Color c, Align align, bool ellipsis) {
  if (s.empty()) return 0;
  const TextRun& run = text_.shape(s, f);
  const float room = r.w * scale_;
  const float line = run.ascent + run.descent;
  const float baseline = std::floor(r.y * scale_ + (r.h * scale_ - line) * 0.5f + run.ascent + 0.5f);
  const uint32_t col = color(c);
  if (run.width > room + 0.75f && ellipsis) {
    const TextRun& dots = text_.shape("\xE2\x80\xA6", f);
    // Glyphs whose right edge still leaves room for the dots.
    size_t n = 0;
    while (n < run.glyphs.size()) {
      const float right = n + 1 < run.glyphs.size() ? run.glyphs[n + 1].x : run.width;
      if (right + dots.width > room) break;
      n++;
    }
    const float x = r.x * scale_;
    const float end = n < run.glyphs.size() ? run.glyphs[n].x : run.width;
    glyphs(run, x, baseline, col, n);
    if (dots.width <= room) glyphs(dots, x + end, baseline, col, dots.glyphs.size());
    return r.w;
  }
  float x = r.x * scale_;
  // The letter spacing after the last letter is part of the width, like in CSS.
  if (align == Align::Center) x += (room - run.width) * 0.5f;
  if (align == Align::Right) x += room - run.width;
  glyphs(run, x, baseline, col, run.glyphs.size());
  return run.width / scale_;
}

void DrawList::icon(const Rect& r, uint32_t codepoint, float size, Color c) {
  char utf8[5] = {};
  int n = 0;
  if (codepoint < 0x80) {
    utf8[n++] = static_cast<char>(codepoint);
  } else if (codepoint < 0x800) {
    utf8[n++] = static_cast<char>(0xc0 | (codepoint >> 6));
    utf8[n++] = static_cast<char>(0x80 | (codepoint & 63));
  } else {
    utf8[n++] = static_cast<char>(0xe0 | (codepoint >> 12));
    utf8[n++] = static_cast<char>(0x80 | ((codepoint >> 6) & 63));
    utf8[n++] = static_cast<char>(0x80 | (codepoint & 63));
  }
  text(r, std::string_view(utf8, static_cast<size_t>(n)), Font{Face::Icons, 400, size, 0}, c, Align::Center, false);
}

void DrawList::image(const Rect& r, const float uv[4], float radius, float alpha) {
  Quad& q = push(Shape::Image, snap(r.x), snap(r.y), snap(r.right()), snap(r.bottom()));
  for (int i = 0; i < 4; i++) q.p[i] = uv[i];
  q.c[0] = color(rgba(0xffffff, alpha));
  q.c[1] = floatBits(radius * scale_);
}

void DrawList::preview(const Rect& r, int slot, int columns, float split, float alphaPlayed, float alphaAhead) {
  if (slot < 0 || columns <= 0) return;
  Quad& q = push(Shape::Preview, snap(r.x), snap(r.y), snap(r.right()), snap(r.bottom()));
  q.p[0] = static_cast<float>(slot);
  q.p[1] = static_cast<float>(columns);
  q.p[2] = split * scale_;
  q.c[0] = color(rgba(0xffffff, alphaPlayed));
  q.c[1] = color(rgba(0xffffff, alphaAhead));
}

void DrawList::wave(const WaveView& v) {
  if (!v.data || v.data->envLevels.empty() || v.rect.empty() || !(v.secondsPerUnit > 0)) return;
  Quad& q = push(Shape::Wave, snap(v.rect.x), snap(v.rect.y), snap(v.rect.right()), snap(v.rect.bottom()), static_cast<int>(waves_.size()));
  if (q.c[3] != static_cast<uint32_t>(Shape::Wave)) return;  // out of the clip
  q.c[0] = color(rgb(0xffffff));
  waves_.push_back(v);
}

}  // namespace omapp
