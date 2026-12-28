// Direct3D 11 backend of the draw list (owner: app). One instanced draw call
// per run of shapes, one per waveform; a flip-model swap chain with a frame
// latency of 1, so that a frame is shown at the next refresh of the screen.
#include "gfx/win/d3d11.h"

#include <windows.h>
#include <wrl/client.h>

#include <d3d11_1.h>
#include <dxgi1_3.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include "quad_ps.h"
#include "quad_vs.h"
#include "wave_ps.h"

using Microsoft::WRL::ComPtr;

namespace omapp {

namespace {

constexpr int kPreviewSlots = 1024;
constexpr int kImageAtlas = 2048;
constexpr int kImageSlots = (kImageAtlas / kImageSize) * (kImageAtlas / kImageSize);

struct FrameConstants {
  float size[2];
  float imageSize[2];
};
struct WaveConstants {
  int32_t envFirst, envCount, envBase;
  float envFrac;
  int32_t bandFirst, bandCount, bandBase;
  float bandFrac;
  float envStep, bandStep, amplitude, split;
  float alphaPlayed, alphaAhead;
  uint32_t palette;
  float unused;
  float low[4], mid[4], high[4];
};
static_assert(sizeof(WaveConstants) % 16 == 0);

struct GpuWave {
  ComPtr<ID3D11ShaderResourceView> env;
  ComPtr<ID3D11ShaderResourceView> bands;
  std::weak_ptr<const WaveData> owner;
};

class D3D11Renderer final : public Renderer {
 public:
  bool init(void* window, int widthPx, int heightPx, std::string* err) {
    const auto fail = [&](const char* what, HRESULT hr) {
      char text[160];
      std::snprintf(text, sizeof text, "Direct3D 11: %s (0x%08lx)", what, static_cast<unsigned long>(hr));
      if (err) *err = text;
      return false;
    };
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3, D3D11_SDK_VERSION, &device_, nullptr, &context_);
    if (FAILED(hr)) {
      // No usable GPU: Windows' software rasterizer draws the same picture.
      hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, 3, D3D11_SDK_VERSION, &device_, nullptr, &context_);
      software_ = true;
    }
    if (FAILED(hr)) return fail("no device", hr);

    ComPtr<IDXGIDevice1> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(device_.As(&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
      DXGI_ADAPTER_DESC d{};
      adapter->GetDesc(&d);
      char name[256] = {};
      WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name, sizeof name - 1, nullptr, nullptr);
      adapterName_ = name;
    }

    width_ = std::max(1, widthPx);
    height_ = std::max(1, heightPx);
    if (window) {
      ComPtr<IDXGIFactory2> factory;
      if (!adapter || FAILED(hr = adapter->GetParent(IID_PPV_ARGS(&factory)))) return fail("no DXGI factory", hr);
      DXGI_SWAP_CHAIN_DESC1 sd{};
      sd.Width = static_cast<UINT>(width_);
      sd.Height = static_cast<UINT>(height_);
      sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      sd.SampleDesc.Count = 1;
      sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
      sd.BufferCount = 2;
      sd.Scaling = DXGI_SCALING_NONE;
      sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
      sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
      sd.Flags = kSwapFlags;
      ComPtr<IDXGISwapChain1> chain;
      hr = factory->CreateSwapChainForHwnd(device_.Get(), static_cast<HWND>(window), &sd, nullptr, nullptr, &chain);
      if (FAILED(hr)) return fail("no swap chain", hr);
      if (FAILED(hr = chain.As(&chain_))) return fail("no swap chain 2", hr);
      factory->MakeWindowAssociation(static_cast<HWND>(window), DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
      chain_->SetMaximumFrameLatency(1);
      frameHandle_ = chain_->GetFrameLatencyWaitableObject();
      // Seen at the edges of a window that grows, until its next picture.
      const DXGI_RGBA back{11 / 255.0f, 13 / 255.0f, 18 / 255.0f, 1};
      chain_->SetBackgroundColor(&back);
    }
    if (!makeTarget()) return fail("no render target", E_FAIL);

    if (FAILED(hr = device_->CreateVertexShader(g_quad_vs, sizeof g_quad_vs, nullptr, &quadVs_))) return fail("vertex shader", hr);
    if (FAILED(hr = device_->CreatePixelShader(g_quad_ps, sizeof g_quad_ps, nullptr, &quadPs_))) return fail("pixel shader", hr);
    if (FAILED(hr = device_->CreatePixelShader(g_wave_ps, sizeof g_wave_ps, nullptr, &wavePs_))) return fail("waveform shader", hr);
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"RECT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"CLIP", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"PARAM", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"COLORS", 0, DXGI_FORMAT_R32G32B32A32_UINT, 0, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1},
    };
    if (FAILED(hr = device_->CreateInputLayout(layout, 4, g_quad_vs, sizeof g_quad_vs, &layout_))) return fail("input layout", hr);

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&bd, &blend_);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    device_->CreateRasterizerState(&rd, &raster_);
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&smp, &linear_);
    frameCb_ = constantBuffer(sizeof(FrameConstants));
    waveCb_ = constantBuffer(sizeof(WaveConstants));
    makeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, kPreviewColumns, kPreviewSlots * 2, previewTex_, previewSrv_);
    makeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, kImageAtlas, kImageAtlas, imageTex_, imageSrv_);
    if (!frameCb_ || !waveCb_ || !previewSrv_ || !imageSrv_ || !blend_ || !raster_ || !linear_) return fail("resources", E_FAIL);
    previewKeys_.assign(kPreviewSlots, 0);
    previewUse_.assign(kPreviewSlots, 0);
    imageKeys_.assign(kImageSlots, 0);
    imageUse_.assign(kImageSlots, 0);
    return true;
  }

  ~D3D11Renderer() override {
    // The swap chain must be gone for good before the window can have another one.
    if (chain_) {
      target_.Reset();
      targetTex_.Reset();
      chain_.Reset();
      context_->ClearState();
      context_->Flush();
    }
    if (frameHandle_) CloseHandle(frameHandle_);
  }

  std::string adapterName() const override { return adapterName_; }
  bool software() const override { return software_; }
  void* frameHandle() const override { return frameHandle_; }

  void resize(int widthPx, int heightPx) override {
    widthPx = std::max(1, widthPx);
    heightPx = std::max(1, heightPx);
    if (widthPx == width_ && heightPx == height_) return;
    width_ = widthPx;
    height_ = heightPx;
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    target_.Reset();
    targetTex_.Reset();
    if (chain_) chain_->ResizeBuffers(0, static_cast<UINT>(width_), static_cast<UINT>(height_), DXGI_FORMAT_UNKNOWN, kSwapFlags);
    makeTarget();
  }

  bool present(DrawList& list, bool vsync) override {
    if (!chain_ || !draw(list)) return false;
    // Never waits: a screen still busy with the last picture does without this one.
    const HRESULT hr = chain_->Present(vsync ? 1 : 0, vsync ? DXGI_PRESENT_DO_NOT_WAIT : 0);
    return hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET;
  }

  uint32_t presented() const override {
    UINT n = 0;
    if (chain_) chain_->GetLastPresentCount(&n);
    return n;
  }

  Seen seen() const override {
    DXGI_FRAME_STATISTICS s{};
    // The time given is that of the refresh `SyncRefreshCount`.
    if (!chain_ || chain_->GetFrameStatistics(&s) != S_OK || !s.SyncQPCTime.QuadPart || s.PresentRefreshCount != s.SyncRefreshCount) return {};
    LARGE_INTEGER now, perSecond;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&perSecond);
    return {s.PresentCount, s.SyncRefreshCount, static_cast<double>(now.QuadPart - s.SyncQPCTime.QuadPart) / static_cast<double>(perSecond.QuadPart)};
  }

  bool capture(DrawList& list, std::vector<uint8_t>& bgra) override {
    if (!draw(list)) return false;
    D3D11_TEXTURE2D_DESC d{};
    targetTex_->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    d.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> copy;
    if (FAILED(device_->CreateTexture2D(&d, nullptr, &copy))) return false;
    context_->CopyResource(copy.Get(), targetTex_.Get());
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context_->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    const size_t line = static_cast<size_t>(width_) * 4;
    bgra.resize(line * static_cast<size_t>(height_));
    for (int y = 0; y < height_; y++) {
      std::memcpy(&bgra[static_cast<size_t>(y) * line], static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, line);
    }
    context_->Unmap(copy.Get(), 0);
    return true;
  }

  void prepareWave(const std::shared_ptr<const WaveData>& wave) override {
    if (!wave) return;
    {
      std::lock_guard<std::mutex> lock(waveMutex_);
      if (gpuWaves_.count(wave->id)) return;
    }
    // The device may create resources on any thread, only the context is single-threaded.
    GpuWave g;
    g.owner = wave;
    if (!wave->env.empty()) g.env = buffer(wave->env.data(), wave->env.size(), 2, DXGI_FORMAT_R8G8_SNORM);
    if (!wave->bands.empty()) g.bands = buffer(wave->bands.data(), wave->bands.size() * 2, 8, DXGI_FORMAT_R16G16B16A16_FLOAT);
    std::lock_guard<std::mutex> lock(waveMutex_);
    for (auto it = gpuWaves_.begin(); it != gpuWaves_.end();) {
      if (it->second.owner.expired()) it = gpuWaves_.erase(it);
      else ++it;
    }
    gpuWaves_.emplace(wave->id, std::move(g));
  }

  int previewSlot(uint64_t key, bool* fresh) override { return slot(previewKeys_, previewUse_, previewIndex_, key, fresh); }

  void setPreview(int slotIndex, const uint32_t* rgbValues, const float* top, const float* bottom, int columns) override {
    if (slotIndex < 0 || slotIndex >= kPreviewSlots) return;
    columns = std::clamp(columns, 0, kPreviewColumns);
    std::vector<uint32_t> texels(static_cast<size_t>(kPreviewColumns) * 2, 0);
    const auto unit = [](float v) { return static_cast<uint32_t>(std::clamp(std::fabs(v), 0.0f, 1.0f) * 255.0f + 0.5f); };
    for (int i = 0; i < columns; i++) {
      const uint32_t c = rgbValues[i];
      texels[static_cast<size_t>(i)] = 0xff000000u | ((c & 255) << 16) | (c & 0xff00) | ((c >> 16) & 255);
      texels[static_cast<size_t>(kPreviewColumns + i)] = 0xff000000u | (unit(bottom[i]) << 8) | unit(top[i]);
    }
    const D3D11_BOX box{0, static_cast<UINT>(slotIndex) * 2, 0, kPreviewColumns, static_cast<UINT>(slotIndex) * 2 + 2, 1};
    context_->UpdateSubresource(previewTex_.Get(), 0, &box, texels.data(), kPreviewColumns * 4, 0);
  }

  bool imageSlot(uint64_t key, float uv[4]) override {
    const auto it = imageIndex_.find(key);
    if (it == imageIndex_.end()) return false;
    imageUse_[static_cast<size_t>(it->second)] = frame_;
    imageRect(it->second, uv);
    return true;
  }

  bool setImage(uint64_t key, const uint8_t* rgbaPixels, int width, int height, float uv[4]) override {
    if (width != kImageSize || height != kImageSize) return false;
    bool fresh = false;
    const int at = slot(imageKeys_, imageUse_, imageIndex_, key, &fresh);
    if (at < 0) return false;
    const UINT x = static_cast<UINT>(at % (kImageAtlas / kImageSize)) * kImageSize;
    const UINT y = static_cast<UINT>(at / (kImageAtlas / kImageSize)) * kImageSize;
    const D3D11_BOX box{x, y, 0, x + kImageSize, y + kImageSize, 1};
    context_->UpdateSubresource(imageTex_.Get(), 0, &box, rgbaPixels, kImageSize * 4, 0);
    imageRect(at, uv);
    return true;
  }

 private:
  static constexpr UINT kSwapFlags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

  static void imageRect(int at, float uv[4]) {
    const float x = static_cast<float>((at % (kImageAtlas / kImageSize)) * kImageSize);
    const float y = static_cast<float>((at / (kImageAtlas / kImageSize)) * kImageSize);
    uv[0] = x + 0.5f;
    uv[1] = y + 0.5f;
    uv[2] = x + kImageSize - 0.5f;
    uv[3] = y + kImageSize - 0.5f;
  }

  // The slot of a key, or the least recently used one (`fresh`: its content must be given).
  int slot(std::vector<uint64_t>& keys, std::vector<uint64_t>& use, std::unordered_map<uint64_t, int>& index, uint64_t key, bool* fresh) {
    const auto it = index.find(key);
    if (it != index.end()) {
      use[static_cast<size_t>(it->second)] = frame_;
      if (fresh) *fresh = false;
      return it->second;
    }
    size_t best = 0;
    for (size_t i = 1; i < use.size(); i++) {
      if (use[i] < use[best]) best = i;
    }
    if (use[best] == frame_) return -1;  // everything is on screen
    if (keys[best]) index.erase(keys[best]);
    keys[best] = key;
    use[best] = frame_;
    index[key] = static_cast<int>(best);
    if (fresh) *fresh = true;
    return static_cast<int>(best);
  }

  bool makeTarget() {
    if (chain_) {
      if (FAILED(chain_->GetBuffer(0, IID_PPV_ARGS(&targetTex_)))) return false;
    } else {
      D3D11_TEXTURE2D_DESC d{};
      d.Width = static_cast<UINT>(width_);
      d.Height = static_cast<UINT>(height_);
      d.MipLevels = d.ArraySize = 1;
      d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
      d.SampleDesc.Count = 1;
      d.BindFlags = D3D11_BIND_RENDER_TARGET;
      if (FAILED(device_->CreateTexture2D(&d, nullptr, &targetTex_))) return false;
    }
    return SUCCEEDED(device_->CreateRenderTargetView(targetTex_.Get(), nullptr, &target_));
  }

  ComPtr<ID3D11Buffer> constantBuffer(size_t bytes) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = static_cast<UINT>(bytes);
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Buffer> b;
    device_->CreateBuffer(&d, nullptr, &b);
    return b;
  }

  void makeTexture(DXGI_FORMAT format, int width, int height, ComPtr<ID3D11Texture2D>& tex, ComPtr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = static_cast<UINT>(width);
    d.Height = static_cast<UINT>(height);
    d.MipLevels = d.ArraySize = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    tex.Reset();
    srv.Reset();
    if (SUCCEEDED(device_->CreateTexture2D(&d, nullptr, &tex))) device_->CreateShaderResourceView(tex.Get(), nullptr, &srv);
  }

  ComPtr<ID3D11ShaderResourceView> buffer(const void* data, size_t bytes, UINT stride, DXGI_FORMAT format) {
    D3D11_BUFFER_DESC d{};
    d.ByteWidth = static_cast<UINT>(bytes);
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init{data, 0, 0};
    ComPtr<ID3D11Buffer> b;
    ComPtr<ID3D11ShaderResourceView> srv;
    if (FAILED(device_->CreateBuffer(&d, &init, &b))) return srv;
    D3D11_SHADER_RESOURCE_VIEW_DESC v{};
    v.Format = format;
    v.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    v.Buffer.FirstElement = 0;
    v.Buffer.NumElements = static_cast<UINT>(bytes / stride);
    device_->CreateShaderResourceView(b.Get(), &v, &srv);
    return srv;
  }

  void uploadGlyphs(TextEngine& text) {
    int w = 0;
    int h = 0;
    int top = 0;
    int bottom = 0;
    uint32_t version = 0;
    const uint8_t* texels = text.atlas(&w, &h, &version, &top, &bottom);
    if (!glyphSrv_ || h != glyphHeight_) {
      makeTexture(DXGI_FORMAT_R8_UNORM, w, h, glyphTex_, glyphSrv_);
      glyphHeight_ = h;
      top = 0;
      bottom = h;
      glyphVersion_ = 0;
    }
    if (version == glyphVersion_ || !glyphTex_) return;
    top = std::clamp(top, 0, h);
    bottom = std::clamp(bottom, 0, h);
    if (bottom > top) {
      const D3D11_BOX box{0, static_cast<UINT>(top), 0, static_cast<UINT>(w), static_cast<UINT>(bottom), 1};
      context_->UpdateSubresource(glyphTex_.Get(), 0, &box, texels + static_cast<size_t>(top) * static_cast<size_t>(w), static_cast<UINT>(w), 0);
    }
    glyphVersion_ = version;
    text.atlasUploaded();
  }

  template <typename T>
  void write(ID3D11Buffer* b, const T& value) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context_->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    std::memcpy(m.pData, &value, sizeof value);
    context_->Unmap(b, 0);
  }

  bool draw(DrawList& list) {
    if (!target_) return false;
    frame_++;
    uploadGlyphs(list.textEngine());

    size_t total = 0;
    for (const DrawList::Bucket& b : list.buckets()) total += b.quads.size();
    if (total > quadRoom_) {
      quadRoom_ = std::max<size_t>(4096, total * 3 / 2);
      D3D11_BUFFER_DESC d{};
      d.ByteWidth = static_cast<UINT>(quadRoom_ * sizeof(Quad));
      d.Usage = D3D11_USAGE_DYNAMIC;
      d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
      d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
      quads_.Reset();
      if (FAILED(device_->CreateBuffer(&d, nullptr, &quads_))) {
        quadRoom_ = 0;
        return false;
      }
    }
    if (total) {
      D3D11_MAPPED_SUBRESOURCE m{};
      if (FAILED(context_->Map(quads_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return false;
      uint8_t* out = static_cast<uint8_t*>(m.pData);
      for (const DrawList::Bucket& b : list.buckets()) {
        std::memcpy(out, b.quads.data(), b.quads.size() * sizeof(Quad));
        out += b.quads.size() * sizeof(Quad);
      }
      context_->Unmap(quads_.Get(), 0);
    }
    write(frameCb_.Get(), FrameConstants{{static_cast<float>(width_), static_cast<float>(height_)}, {kImageAtlas, kImageAtlas}});

    const float black[4] = {0, 0, 0, 1};
    context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
    context_->ClearRenderTargetView(target_.Get(), black);
    const D3D11_VIEWPORT view{0, 0, static_cast<float>(width_), static_cast<float>(height_), 0, 1};
    context_->RSSetViewports(1, &view);
    context_->RSSetState(raster_.Get());
    context_->OMSetBlendState(blend_.Get(), nullptr, 0xffffffff);
    context_->IASetInputLayout(layout_.Get());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    const UINT stride = sizeof(Quad);
    const UINT offset = 0;
    context_->IASetVertexBuffers(0, 1, quads_.GetAddressOf(), &stride, &offset);
    context_->VSSetShader(quadVs_.Get(), nullptr, 0);
    ID3D11Buffer* constants[] = {frameCb_.Get(), waveCb_.Get()};
    context_->VSSetConstantBuffers(0, 1, constants);
    context_->PSSetConstantBuffers(0, 2, constants);
    ID3D11ShaderResourceView* textures[] = {glyphSrv_.Get(), imageSrv_.Get(), previewSrv_.Get()};
    context_->PSSetShaderResources(0, 3, textures);
    context_->PSSetSamplers(0, 1, linear_.GetAddressOf());

    uint32_t first = 0;
    bool wavePs = true;
    for (const DrawList::Bucket& b : list.buckets()) {
      for (const DrawCmd& cmd : b.cmds) {
        if (cmd.wave >= 0) {
          if (!setWave(list, list.waves()[static_cast<size_t>(cmd.wave)])) continue;
          context_->PSSetShader(wavePs_.Get(), nullptr, 0);
          wavePs = true;
        } else if (wavePs) {
          context_->PSSetShader(quadPs_.Get(), nullptr, 0);
          wavePs = false;
        }
        context_->DrawInstanced(4, cmd.count, 0, first + cmd.first);
      }
      first += static_cast<uint32_t>(b.quads.size());
    }
    list.textEngine().endFrame();
    return true;
  }

  // Level whose values are as wide as a share of a pixel: `perPixel` values of the finest level per pixel.
  static size_t pickLevel(const std::vector<WaveData::Level>& levels, double perPixel, double atMost) {
    size_t l = 0;
    while (l + 1 < levels.size() && perPixel / static_cast<double>(uint64_t{1} << l) >= atMost) l++;
    return l;
  }

  bool setWave(const DrawList& list, const WaveView& v) {
    prepareWave(v.data);
    GpuWave g;
    {
      std::lock_guard<std::mutex> lock(waveMutex_);
      const auto it = gpuWaves_.find(v.data->id);
      if (it == gpuWaves_.end() || !it->second.env) return false;
      g = it->second;
    }
    const WaveData& d = *v.data;
    WaveConstants c{};
    const double secondsPerPx = v.secondsPerUnit / list.scale();
    const float x0 = std::floor(v.rect.x * list.scale() + 0.5f);  // as the quad was snapped
    const double t0 = v.t0 + (static_cast<double>(x0) / list.scale() - v.rect.x) * v.secondsPerUnit;

    const double envPerPx = secondsPerPx * d.envPerSecond;
    const size_t le = pickLevel(d.envLevels, envPerPx, 4.0);
    const double envScale = static_cast<double>(uint64_t{1} << le);
    const double envAt = t0 * d.envPerSecond / envScale;
    c.envFirst = static_cast<int32_t>(d.envLevels[le].first);
    c.envCount = static_cast<int32_t>(d.envLevels[le].count);
    c.envBase = static_cast<int32_t>(std::floor(envAt));
    c.envFrac = static_cast<float>(envAt - std::floor(envAt));
    c.envStep = static_cast<float>(envPerPx / envScale);
    if (g.bands && !d.bandLevels.empty()) {
      const double bandPerPx = secondsPerPx * d.bandsPerSecond;
      const size_t lb = pickLevel(d.bandLevels, bandPerPx, 2.0);
      const double bandScale = static_cast<double>(uint64_t{1} << lb);
      const double bandAt = t0 * d.bandsPerSecond / bandScale;
      c.bandFirst = static_cast<int32_t>(d.bandLevels[lb].first);
      c.bandCount = static_cast<int32_t>(d.bandLevels[lb].count);
      c.bandBase = static_cast<int32_t>(std::floor(bandAt));
      c.bandFrac = static_cast<float>(bandAt - std::floor(bandAt));
      c.bandStep = static_cast<float>(bandPerPx / bandScale);
    }
    c.amplitude = v.rect.h * v.amplitude * list.scale();
    c.split = std::floor(v.split * list.scale() + 0.5f);
    c.alphaPlayed = v.alphaPlayed;
    c.alphaAhead = v.alphaAhead;
    static constexpr float kSets[5][3][3] = {
        {{0.66f, 0.745f, 0.843f}, {0, 0, 0}, {0, 0, 0}},                            // rgb: grey while there are no bands
        {{25, 70, 255}, {255, 170, 70}, {246, 248, 255}},                           // club
        {{40, 115, 255}, {255, 150, 40}, {235, 240, 255}},                          // blue / orange
        {{255, 45, 150}, {80, 255, 160}, {90, 200, 255}},                           // neon
        {{168, 190, 215}, {0, 0, 0}, {0, 0, 0}},                                    // one colour
    };
    const size_t set = static_cast<size_t>(v.palette);
    const float unit = set == 0 ? 1.0f : 1.0f / 255.0f;
    for (size_t i = 0; i < 3; i++) {
      c.low[i] = kSets[set][0][i] * unit;
      c.mid[i] = kSets[set][1][i] * unit;
      c.high[i] = kSets[set][2][i] * unit;
    }
    c.palette = v.palette == Palette::Rgb ? 0u : v.palette == Palette::Club ? 1u : v.palette == Palette::Mono ? 3u : 2u;
    write(waveCb_.Get(), c);
    ID3D11ShaderResourceView* views[] = {g.env.Get(), g.bands.Get()};
    context_->PSSetShaderResources(3, 2, views);
    return true;
  }

  ComPtr<ID3D11Device> device_;
  ComPtr<ID3D11DeviceContext> context_;
  ComPtr<IDXGISwapChain2> chain_;
  HANDLE frameHandle_ = nullptr;
  ComPtr<ID3D11Texture2D> targetTex_;
  ComPtr<ID3D11RenderTargetView> target_;
  ComPtr<ID3D11VertexShader> quadVs_;
  ComPtr<ID3D11PixelShader> quadPs_;
  ComPtr<ID3D11PixelShader> wavePs_;
  ComPtr<ID3D11InputLayout> layout_;
  ComPtr<ID3D11BlendState> blend_;
  ComPtr<ID3D11RasterizerState> raster_;
  ComPtr<ID3D11SamplerState> linear_;
  ComPtr<ID3D11Buffer> frameCb_;
  ComPtr<ID3D11Buffer> waveCb_;
  ComPtr<ID3D11Buffer> quads_;
  size_t quadRoom_ = 0;
  ComPtr<ID3D11Texture2D> glyphTex_;
  ComPtr<ID3D11ShaderResourceView> glyphSrv_;
  int glyphHeight_ = 0;
  uint32_t glyphVersion_ = 0;
  ComPtr<ID3D11Texture2D> previewTex_;
  ComPtr<ID3D11ShaderResourceView> previewSrv_;
  ComPtr<ID3D11Texture2D> imageTex_;
  ComPtr<ID3D11ShaderResourceView> imageSrv_;
  std::vector<uint64_t> previewKeys_;
  std::vector<uint64_t> previewUse_;
  std::unordered_map<uint64_t, int> previewIndex_;
  std::vector<uint64_t> imageKeys_;
  std::vector<uint64_t> imageUse_;
  std::unordered_map<uint64_t, int> imageIndex_;
  std::mutex waveMutex_;
  std::unordered_map<uint64_t, GpuWave> gpuWaves_;
  uint64_t frame_ = 1;
  int width_ = 0;
  int height_ = 0;
  bool software_ = false;
  std::string adapterName_;
};

}  // namespace

std::unique_ptr<Renderer> createD3D11Renderer(void* window, int widthPx, int heightPx, std::string* err) {
  auto r = std::make_unique<D3D11Renderer>();
  if (!r->init(window, widthPx, heightPx, err)) return nullptr;
  return r;
}

}  // namespace omapp
