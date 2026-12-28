// Drawing layer of the native app: colours, rectangles, fonts, waveforms and a
// draw list that a backend turns into GPU calls. Nothing here knows Windows:
// d3d11.cpp (GPU) and dwrite.cpp (text) are the Windows backends (owner: app).
//
// Everything is given in LOGICAL units (96 dpi pixels, like CSS); the draw
// list multiplies by the scale of the window and snaps the boxes to whole
// pixels, so that borders stay sharp at 125 % and 150 %.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace omapp {

struct Vec2 {
  float x = 0;
  float y = 0;
};

struct Rect {
  float x = 0;
  float y = 0;
  float w = 0;
  float h = 0;

  float right() const { return x + w; }
  float bottom() const { return y + h; }
  float cx() const { return x + w * 0.5f; }
  float cy() const { return y + h * 0.5f; }
  bool empty() const { return !(w > 0 && h > 0); }
  bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
  Rect inset(float d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
  Rect inset(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
  Rect moved(float dx, float dy) const { return {x + dx, y + dy, w, h}; }

  // Cuts a slice off one side and returns it; what is left (minus `gap`) stays here.
  Rect cutTop(float d, float gap = 0) {
    Rect r{x, y, w, d};
    y += d + gap;
    h -= d + gap;
    return r;
  }
  Rect cutBottom(float d, float gap = 0) {
    Rect r{x, y + h - d, w, d};
    h -= d + gap;
    return r;
  }
  Rect cutLeft(float d, float gap = 0) {
    Rect r{x, y, d, h};
    x += d + gap;
    w -= d + gap;
    return r;
  }
  Rect cutRight(float d, float gap = 0) {
    Rect r{x + w - d, y, d, h};
    w -= d + gap;
    return r;
  }
  // A box of a given size, centred here.
  Rect centered(float bw, float bh) const { return {x + (w - bw) * 0.5f, y + (h - bh) * 0.5f, bw, bh}; }
};

inline Rect intersect(const Rect& a, const Rect& b) {
  const float x0 = std::max(a.x, b.x);
  const float y0 = std::max(a.y, b.y);
  const float x1 = std::min(a.right(), b.right());
  const float y1 = std::min(a.bottom(), b.bottom());
  return {x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
}

// 0xAARRGGBB, not premultiplied.
struct Color {
  uint32_t v = 0;
  float a() const { return static_cast<float>(v >> 24) / 255.0f; }
  bool visible() const { return (v >> 24) != 0; }
};
constexpr Color rgb(uint32_t hex) { return Color{0xff000000u | hex}; }
constexpr Color rgba(uint32_t hex, float a) {
  return Color{(static_cast<uint32_t>(a * 255.0f + 0.5f) << 24) | (hex & 0xffffffu)};
}
inline Color fade(Color c, float k) {
  const float a = static_cast<float>(c.v >> 24) * std::clamp(k, 0.0f, 1.0f);
  return Color{(static_cast<uint32_t>(a + 0.5f) << 24) | (c.v & 0xffffffu)};
}
Color mix(Color a, Color b, float t);  // t = 0 gives a, 1 gives b

// ---------------------------------------------------------------------------
// Text
// ---------------------------------------------------------------------------
enum class Face : uint8_t { Ui, Display, Icons, Mono };  // Segoe UI, Bahnschrift, Segoe MDL2 Assets, Consolas
enum class Align : uint8_t { Left, Center, Right };

struct Font {
  Face face = Face::Ui;
  uint16_t weight = 400;  // CSS weights
  float size = 12;        // logical px
  float spacing = 0;      // CSS letter-spacing, logical px
};
inline Font ui(float size, int weight = 400, float spacing = 0) { return {Face::Ui, static_cast<uint16_t>(weight), size, spacing}; }
inline Font display(float size, int weight = 700, float spacing = 0) { return {Face::Display, static_cast<uint16_t>(weight), size, spacing}; }
inline Font mono(float size, int weight = 400, float spacing = 0) { return {Face::Mono, static_cast<uint16_t>(weight), size, spacing}; }

// A shaped line of text, in device pixels, from the start of its baseline.
struct TextRun {
  struct Glyph {
    uint32_t face;   // font face of the text engine
    uint16_t index;  // glyph in that face
    float x;
    float y;
    float size;  // em size in device pixels (a fallback font may have its own)
  };
  std::vector<Glyph> glyphs;
  float width = 0;
  float ascent = 0;
  float descent = 0;
  uint64_t used = 0;
};

// Where a rasterized glyph is in the atlas (texels), and its offset from the pen.
struct AtlasGlyph {
  int16_t x = 0;
  int16_t y = 0;
  int16_t w = 0;
  int16_t h = 0;
  int16_t ox = 0;
  int16_t oy = 0;
};

// Shapes and rasterizes text; the atlas is one 8-bit coverage texture.
class TextEngine {
 public:
  virtual ~TextEngine() = default;
  virtual void setScale(float scale) = 0;                                // device pixels per logical unit
  virtual const TextRun& shape(std::string_view utf8, const Font& f) = 0;  // cached
  virtual const AtlasGlyph* glyph(uint32_t face, uint16_t index, float size, int quarter) = 0;
  virtual void endFrame() = 0;                                           // forgets what was not used for a while
  // Atlas for the renderer: `version` changes when a texel changed.
  virtual const uint8_t* atlas(int* width, int* height, uint32_t* version, int* dirtyTop, int* dirtyBottom) = 0;
  virtual void atlasUploaded() = 0;
};
std::unique_ptr<TextEngine> createTextEngine(std::string* err);

// ---------------------------------------------------------------------------
// Waveforms: the envelope and the colour bands of a track, with every level of
// zoom prepared once (each level halves the previous one), so that the pixel
// shader reads two or three values per pixel whatever the zoom.
// ---------------------------------------------------------------------------
struct WaveData {
  struct Level {
    uint32_t first;
    uint32_t count;
  };
  // Envelope: pairs (top, bottom), int8, full scale 127.
  std::vector<int8_t> env;
  std::vector<Level> envLevels;
  double envPerSecond = 0;
  // Bands: quadruples (low, mid, high, 0), half floats.
  std::vector<uint16_t> bands;
  std::vector<Level> bandLevels;
  double bandsPerSecond = 0;
  double duration = 0;
  uint64_t id = 0;  // unique, for the renderer's cache
};
// `fineTop`/`fineBottom`: int8 at `finePerSecond`; bands: float at `bandsPerSecond` (any may be null).
std::shared_ptr<WaveData> buildWave(const int8_t* fineTop, const int8_t* fineBottom, size_t fineCount, double finePerSecond,
                                    const float* low, const float* mid, const float* high, size_t bandCount, double bandsPerSecond,
                                    double duration);

enum class Palette : uint8_t { Rgb = 0, Club, BlueOrange, Neon, Mono };

// One waveform on screen: `t0` is the track time at the left edge of `rect`.
struct WaveView {
  Rect rect;
  std::shared_ptr<const WaveData> data;
  double t0 = 0;
  double secondsPerUnit = 0;  // track seconds per logical unit
  float split = 0;            // logical x: before it `alphaPlayed`, after it `alphaAhead`
  float alphaPlayed = 1;
  float alphaAhead = 0.5f;
  float amplitude = 0.47f;    // share of the height for a full-scale peak
  Palette palette = Palette::Rgb;
};

// ---------------------------------------------------------------------------
// Draw list
// ---------------------------------------------------------------------------
enum class Shape : uint32_t { Box = 0, Soft, Shadow, Glyph, Image, Segment, Ring, Triangle, Preview, Wave };

// One shape = one instance of the GPU quad (64 bytes, shared with shaders.hlsl).
struct Quad {
  float rect[4];  // x0 y0 x1 y1, device pixels
  float clip[4];
  float p[4];
  uint32_t c[4];  // fill, second fill, border, shape | flags << 8
};
static_assert(sizeof(Quad) == 64);

struct DrawCmd {
  uint32_t first;
  uint32_t count;
  int32_t wave;  // index in DrawList::waves(), -1 = plain quads
};

enum Layer : int { kLayerMain = 0, kLayerOver, kLayerPopup, kLayerTip, kLayerCount };

class DrawList {
 public:
  explicit DrawList(TextEngine& text) : text_(text) {}

  void reset(float scale, int widthPx, int heightPx);
  float scale() const { return scale_; }
  TextEngine& textEngine() { return text_; }

  // Everything drawn after setLayer(n) is above the lower layers, whatever the order of the calls.
  void setLayer(int layer) { layer_ = std::clamp(layer, 0, kLayerCount - 1); }
  int layer() const { return layer_; }

  void pushClip(const Rect& r);
  void popClip();
  Rect clip() const;  // logical
  void pushAlpha(float a);
  void popAlpha();

  // Boxes, snapped to whole pixels.
  void box(const Rect& r, Color fill, float radius = 0) { box(r, fill, fill, {}, 0, radius); }
  void box(const Rect& r, Color fill, Color border, float radius = 0, float borderWidth = 1) { box(r, fill, fill, border, borderWidth, radius); }
  void box(const Rect& r, Color top, Color bottom, Color border, float borderWidth, float radius, bool horizontal = false);
  void outline(const Rect& r, Color border, float width = 1, float radius = 0) { box(r, {}, {}, border, width, radius); }
  // A box that moves smoothly: exact coverage at its fractional edges.
  void soft(const Rect& r, Color fill);
  // CSS box-shadow (the box itself is not cut out); `inner` = inset.
  void shadow(const Rect& r, Color c, float blur, float dx = 0, float dy = 0, float spread = 0, float radius = 0, bool inner = false);
  // Around the box only: for a frame laid over something that must stay readable.
  void glow(const Rect& r, Color c, float blur);
  void dashes(const Rect& r, Color c, float width = 1);
  void line(Vec2 a, Vec2 b, Color c, float width = 1);  // round ends
  // Arc of circle, angles in turns, 0 = top, clockwise. A full ring by default.
  void ring(Vec2 c, float radius, float width, Color color, float from = 0, float to = 1);
  void disc(Vec2 c, float radius, Color color);
  void triangle(Vec2 a, Vec2 b, Vec2 c, Color color);

  // Text on one line. `r` places it (vertically centred like a CSS line box).
  float text(const Rect& r, std::string_view s, const Font& f, Color c, Align align = Align::Left, bool ellipsis = true);
  float width(std::string_view s, const Font& f);  // logical units
  // An icon of the system's icon font, centred in r.
  void icon(const Rect& r, uint32_t codepoint, float size, Color c);

  // RGBA picture of the renderer's image atlas (texels), little waveform of its preview texture.
  void image(const Rect& r, const float uv[4], float radius = 0, float alpha = 1);
  void preview(const Rect& r, int slot, int columns, float split, float alphaPlayed, float alphaAhead);
  void wave(const WaveView& v);

  // Result, for the renderer.
  struct Bucket {
    std::vector<Quad> quads;
    std::vector<DrawCmd> cmds;
  };
  const std::array<Bucket, kLayerCount>& buckets() const { return buckets_; }
  const std::vector<WaveView>& waves() const { return waves_; }
  int widthPx() const { return widthPx_; }
  int heightPx() const { return heightPx_; }

 private:
  Quad& push(Shape shape, float x0, float y0, float x1, float y1, int wave = -1);
  float snap(float v) const { return std::floor(v * scale_ + 0.5f); }
  uint32_t color(Color c) const { return alpha_ >= 1 ? c.v : fade(c, alpha_).v; }
  void glyphs(const TextRun& run, float penX, float baseline, uint32_t rgba, size_t count);

  TextEngine& text_;
  float scale_ = 1;
  int widthPx_ = 0;
  int heightPx_ = 0;
  int layer_ = 0;
  float alpha_ = 1;
  std::vector<float> alphas_;
  struct Clip {
    float x0, y0, x1, y1;
  };
  Clip clip_{};
  std::vector<Clip> clips_;
  std::array<Bucket, kLayerCount> buckets_;
  std::vector<WaveView> waves_;
};

// ---------------------------------------------------------------------------
// Renderer
// ---------------------------------------------------------------------------
class Renderer {
 public:
  virtual ~Renderer() = default;
  virtual std::string adapterName() const = 0;
  virtual bool software() const = 0;
  virtual void resize(int widthPx, int heightPx) = 0;
  // Handle that is signalled when the next frame may be drawn (null off screen).
  virtual void* frameHandle() const = 0;
  // Draws and shows the list. false = the GPU was lost (create a new renderer).
  virtual bool present(DrawList& list, bool vsync) = 0;
  virtual uint32_t presented() const = 0;  // number of the last picture given to the screen, from 1
  // The last picture known to have been seen, 0 = none yet.
  struct Seen {
    uint32_t picture = 0;
    uint32_t refresh = 0;  // number of the refresh of the screen that showed it
    double ago = 0;        // s
  };
  virtual Seen seen() const = 0;
  // Off-screen: draws and reads the picture back (BGRA, top down).
  virtual bool capture(DrawList& list, std::vector<uint8_t>& bgra) = 0;
  // Prepares a waveform on the GPU; any thread (a loader calls it before the deck shows it).
  virtual void prepareWave(const std::shared_ptr<const WaveData>& wave) = 0;
  // Little waveforms of the library: a slot per key, `rgb` 0xRRGGBB and top/bottom 0..1 per column.
  virtual int previewSlot(uint64_t key, bool* fresh) = 0;
  virtual void setPreview(int slot, const uint32_t* rgb, const float* top, const float* bottom, int columns) = 0;
  // Pictures (covers): RGBA texels put in the image atlas; uv = x0 y0 x1 y1 in texels.
  virtual bool imageSlot(uint64_t key, float uv[4]) = 0;
  virtual bool setImage(uint64_t key, const uint8_t* rgba, int width, int height, float uv[4]) = 0;
};
constexpr int kPreviewColumns = 256;  // widest little waveform
constexpr int kImageSize = 128;       // side of a picture slot

}  // namespace omapp
