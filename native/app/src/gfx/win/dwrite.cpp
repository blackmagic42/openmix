// Text of the native app on Windows: DirectWrite shapes a line (kerning,
// ligatures, any script, fallback fonts for the titles of tracks) and
// rasterizes its glyphs in one 8-bit atlas (owner: app).
#include <windows.h>
#include <wrl/client.h>

#include <dwrite_2.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "gfx/gfx.h"

using Microsoft::WRL::ComPtr;

namespace omapp {

namespace {

constexpr int kAtlasWidth = 1024;
constexpr int kAtlasFirstHeight = 1024;
constexpr int kAtlasMaxHeight = 8192;
constexpr uint64_t kKeepFrames = 900;  // a line of text unused for that many frames is forgotten

uint64_t hashBytes(uint64_t h, const void* data, size_t n) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  while (n >= 8) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    h = (h ^ v) * 0x9e3779b97f4a7c15ull;
    h ^= h >> 32;
    p += 8;
    n -= 8;
  }
  uint64_t v = n;
  for (size_t i = 0; i < n; i++) v = (v << 8) | p[i];
  h = (h ^ v) * 0x9e3779b97f4a7c15ull;
  return h ^ (h >> 29);
}

// Receives the glyph runs of a text layout.
class Collector final : public IDWriteTextRenderer {
 public:
  Collector(std::vector<TextRun::Glyph>& out, std::unordered_map<IDWriteFontFace*, uint32_t>& ids, std::vector<ComPtr<IDWriteFontFace>>& faces)
      : out_(out), ids_(ids), faces_(faces) {}

  HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* run,
                                         const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override {
    if (!first_) {
      first_ = true;
      baseline_ = y;
    }
    const auto known = ids_.find(run->fontFace);
    uint32_t id;
    if (known != ids_.end()) {
      id = known->second;
    } else {
      id = static_cast<uint32_t>(faces_.size());
      faces_.emplace_back(run->fontFace);  // kept: the pointer stays the identity of the font
      ids_.emplace(run->fontFace, id);
    }
    const bool rtl = (run->bidiLevel & 1) != 0;
    float pen = x;
    for (UINT32 i = 0; i < run->glyphCount; i++) {
      const float advance = run->glyphAdvances ? run->glyphAdvances[i] : 0;
      if (rtl) pen -= advance;
      float gx = pen;
      float gy = y - baseline_;
      if (run->glyphOffsets) {
        gx += rtl ? -run->glyphOffsets[i].advanceOffset : run->glyphOffsets[i].advanceOffset;
        gy -= run->glyphOffsets[i].ascenderOffset;
      }
      out_.push_back({id, run->glyphIndices[i], gx, gy, run->fontEmSize});
      if (!rtl) pen += advance;
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* off) override {
    *off = TRUE;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) override {
    *m = {1, 0, 0, 1, 0, 0};
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* v) override {
    *v = 1;
    return S_OK;
  }
  // Lives on the stack of shape(): no counting.
  ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) || iid == __uuidof(IDWriteTextRenderer)) {
      *out = this;
      return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
  }

 private:
  std::vector<TextRun::Glyph>& out_;
  std::unordered_map<IDWriteFontFace*, uint32_t>& ids_;
  std::vector<ComPtr<IDWriteFontFace>>& faces_;
  bool first_ = false;
  float baseline_ = 0;
};

class DWriteEngine final : public TextEngine {
 public:
  bool init(std::string* err) {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), reinterpret_cast<IUnknown**>(factory_.GetAddressOf())))) {
      if (err) *err = "DirectWrite is not available";
      return false;
    }
    if (SUCCEEDED(factory_->CreateTypography(&figures_))) figures_->AddFontFeature({DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1});
    atlas_.assign(static_cast<size_t>(kAtlasWidth) * kAtlasFirstHeight, 0);
    atlasHeight_ = kAtlasFirstHeight;
    return true;
  }

  void setScale(float scale) override {
    if (scale == scale_) return;
    scale_ = scale;
    formats_.clear();
    runs_.clear();
  }

  const TextRun& shape(std::string_view utf8, const Font& f) override {
    struct {
      uint32_t face, weight;
      float size, spacing;
    } key{static_cast<uint32_t>(f.face), f.weight, f.size, f.spacing};
    const uint64_t h = hashBytes(hashBytes(0x51ed270b7a3f1c2dull, &key, sizeof key), utf8.data(), utf8.size());
    TextRun& run = runs_[h];
    if (run.used == 0) build(run, utf8, f, hashBytes(1, &key, sizeof key));
    run.used = frame_;
    return run;
  }

  const AtlasGlyph* glyph(uint32_t face, uint16_t index, float size, int quarter) override {
    const uint64_t key = (static_cast<uint64_t>(face) << 48) | (static_cast<uint64_t>(index) << 32) |
                         (static_cast<uint64_t>(static_cast<uint32_t>(size * 64.0f + 0.5f)) << 2) | static_cast<uint64_t>(quarter);
    const auto it = glyphs_.find(key);
    if (it != glyphs_.end()) return &it->second;
    AtlasGlyph g;
    rasterize(face, index, size, quarter, g);
    return &glyphs_.emplace(key, g).first->second;
  }

  void endFrame() override {
    frame_++;
    if (full_) {
      // The atlas is as big as it may be: emptied between two frames, then filled again on demand.
      full_ = false;
      glyphs_.clear();
      std::fill(atlas_.begin(), atlas_.end(), static_cast<uint8_t>(0));
      shelves_.clear();
      nextShelf_ = 0;
      touch(0, atlasHeight_);
    }
    if (frame_ % 300 == 0) {
      for (auto it = runs_.begin(); it != runs_.end();) {
        if (it->second.used + kKeepFrames < frame_) it = runs_.erase(it);
        else ++it;
      }
    }
  }

  const uint8_t* atlas(int* width, int* height, uint32_t* version, int* dirtyTop, int* dirtyBottom) override {
    *width = kAtlasWidth;
    *height = atlasHeight_;
    *version = version_;
    *dirtyTop = dirtyTop_;
    *dirtyBottom = dirtyBottom_;
    return atlas_.data();
  }
  void atlasUploaded() override {
    dirtyTop_ = 1 << 30;
    dirtyBottom_ = 0;
  }

 private:
  struct Format {
    ComPtr<IDWriteTextFormat> format;
    float ascent = 0;
    float descent = 0;
  };

  Format& format(const Font& f, uint64_t key) {
    Format& out = formats_[key];
    if (out.format) return out;
    const wchar_t* family = f.face == Face::Display ? L"Bahnschrift" : f.face == Face::Icons ? L"Segoe MDL2 Assets"
                            : f.face == Face::Mono  ? L"Consolas"
                                                    : L"Segoe UI";
    // CSS picks the nearest heavier face: 800 in Segoe UI is its Black (900).
    int weight = f.weight;
    if (f.face == Face::Ui && weight > 700) weight = 900;
    if (f.face == Face::Display && weight > 700) weight = 700;
    const float size = std::max(1.0f, f.size * scale_);  // a view may have no room left for its text
    factory_->CreateTextFormat(family, nullptr, static_cast<DWRITE_FONT_WEIGHT>(weight), DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                               L"en-us", &out.format);
    if (!out.format) {
      factory_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us",
                                 &out.format);
    }
    if (!out.format) return out;
    out.format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    // Height of a CSS line: the metrics of the font itself, whatever the fallback of a character.
    ComPtr<IDWriteFontCollection> fonts;
    ComPtr<IDWriteFontFamily> found;
    ComPtr<IDWriteFont> font;
    UINT32 at = 0;
    BOOL exists = FALSE;
    out.ascent = size * 1.079f;
    out.descent = size * 0.251f;
    if (SUCCEEDED(factory_->GetSystemFontCollection(&fonts)) && SUCCEEDED(fonts->FindFamilyName(family, &at, &exists)) && exists &&
        SUCCEEDED(fonts->GetFontFamily(at, &found)) &&
        SUCCEEDED(found->GetFirstMatchingFont(static_cast<DWRITE_FONT_WEIGHT>(weight), DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, &font))) {
      DWRITE_FONT_METRICS m;
      font->GetMetrics(&m);
      out.ascent = size * m.ascent / m.designUnitsPerEm;
      out.descent = size * m.descent / m.designUnitsPerEm;
    }
    return out;
  }

  void build(TextRun& run, std::string_view utf8, const Font& f, uint64_t formatKey) {
    Format& fm = format(f, formatKey);
    run.ascent = fm.ascent;
    run.descent = fm.descent;
    wide_.resize(utf8.size() + 1);
    const int n = utf8.empty() ? 0
                               : MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide_.data(), static_cast<int>(wide_.size()));
    // A tab or a line break of a tag would start another line.
    for (int i = 0; i < n; i++) {
      if (wide_[static_cast<size_t>(i)] < 32) wide_[static_cast<size_t>(i)] = L' ';
    }
    ComPtr<IDWriteTextLayout> layout;
    if (n <= 0 || FAILED(factory_->CreateTextLayout(wide_.data(), static_cast<UINT32>(n), fm.format.Get(), 100000.0f, 1000.0f, &layout))) return;
    // The digits of Bahnschrift have the width of each: a time that runs would shake.
    if (f.face == Face::Display && figures_) layout->SetTypography(figures_.Get(), {0, static_cast<UINT32>(n)});
    if (f.spacing != 0) {
      ComPtr<IDWriteTextLayout1> layout1;
      if (SUCCEEDED(layout.As(&layout1))) layout1->SetCharacterSpacing(0, f.spacing * scale_, 0, {0, static_cast<UINT32>(n)});
    }
    Collector collect(run.glyphs, faceIds_, faces_);
    layout->Draw(nullptr, &collect, 0, 0);
    DWRITE_TEXT_METRICS m;
    if (SUCCEEDED(layout->GetMetrics(&m))) run.width = m.widthIncludingTrailingWhitespace;
  }

  void rasterize(uint32_t face, uint16_t index, float size, int quarter, AtlasGlyph& out) {
    if (face >= faces_.size()) return;
    DWRITE_GLYPH_RUN run{};
    const FLOAT advance = 0;
    run.fontFace = faces_[face].Get();
    run.fontEmSize = size;
    run.glyphCount = 1;
    run.glyphIndices = &index;
    run.glyphAdvances = &advance;
    ComPtr<IDWriteGlyphRunAnalysis> analysis;
    // Small sizes: snapped vertically by the font's instructions, horizontal bars stay sharp.
    const DWRITE_GRID_FIT_MODE fit = size < 20 ? DWRITE_GRID_FIT_MODE_ENABLED : DWRITE_GRID_FIT_MODE_DISABLED;
    if (FAILED(factory_->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, DWRITE_MEASURING_MODE_NATURAL, fit,
                                                DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, static_cast<float>(quarter) * 0.25f, 0, &analysis))) {
      return;
    }
    RECT b{};
    if (FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &b))) return;
    const int w = b.right - b.left;
    const int h = b.bottom - b.top;
    if (w <= 0 || h <= 0 || w > 512 || h > 512) return;
    int x = 0;
    int y = 0;
    if (!place(w + 1, h + 1, x, y)) return;
    pixels_.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
    if (FAILED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &b, pixels_.data(), static_cast<UINT32>(pixels_.size())))) return;
    for (int row = 0; row < h; row++) {
      std::memcpy(&atlas_[static_cast<size_t>(y + row) * kAtlasWidth + static_cast<size_t>(x)], &pixels_[static_cast<size_t>(row) * static_cast<size_t>(w)],
                  static_cast<size_t>(w));
    }
    touch(y, y + h);
    out.x = static_cast<int16_t>(x);
    out.y = static_cast<int16_t>(y);
    out.w = static_cast<int16_t>(w);
    out.h = static_cast<int16_t>(h);
    out.ox = static_cast<int16_t>(b.left);
    out.oy = static_cast<int16_t>(b.top);
  }

  // Shelves: rows of glyphs of about the same height.
  bool place(int w, int h, int& x, int& y) {
    const int height = (h + 3) & ~3;
    for (Shelf& s : shelves_) {
      if (s.h >= height && s.h <= height + 8 && s.x + w <= kAtlasWidth) {
        x = s.x;
        y = s.y;
        s.x += w;
        return true;
      }
    }
    if (nextShelf_ + height > atlasHeight_) {
      if (atlasHeight_ * 2 > kAtlasMaxHeight) {
        full_ = true;
        return false;
      }
      // Growing downwards keeps the places already given valid.
      atlasHeight_ *= 2;
      atlas_.resize(static_cast<size_t>(kAtlasWidth) * static_cast<size_t>(atlasHeight_), 0);
      touch(0, atlasHeight_);
    }
    shelves_.push_back({nextShelf_, height, w});
    x = 0;
    y = nextShelf_;
    nextShelf_ += height;
    return true;
  }

  void touch(int top, int bottom) {
    version_++;
    dirtyTop_ = std::min(dirtyTop_, top);
    dirtyBottom_ = std::max(dirtyBottom_, bottom);
  }

  struct Shelf {
    int y;
    int h;
    int x;
  };

  ComPtr<IDWriteFactory2> factory_;
  ComPtr<IDWriteTypography> figures_;
  float scale_ = 1;
  uint64_t frame_ = 1;
  std::unordered_map<uint64_t, Format> formats_;
  std::unordered_map<uint64_t, TextRun> runs_;
  std::unordered_map<uint64_t, AtlasGlyph> glyphs_;
  std::unordered_map<IDWriteFontFace*, uint32_t> faceIds_;
  std::vector<ComPtr<IDWriteFontFace>> faces_;
  std::vector<wchar_t> wide_;
  std::vector<uint8_t> pixels_;
  std::vector<uint8_t> atlas_;
  int atlasHeight_ = 0;
  std::vector<Shelf> shelves_;
  int nextShelf_ = 0;
  bool full_ = false;
  uint32_t version_ = 1;
  int dirtyTop_ = 0;
  int dirtyBottom_ = kAtlasFirstHeight;
};

}  // namespace

std::unique_ptr<TextEngine> createTextEngine(std::string* err) {
  auto e = std::make_unique<DWriteEngine>();
  if (!e->init(err)) return nullptr;
  return e;
}

}  // namespace omapp
