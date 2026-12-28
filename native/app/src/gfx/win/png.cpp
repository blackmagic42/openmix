#include "gfx/win/png.h"

#include <windows.h>
#include <wrl/client.h>

#include <wincodec.h>

#include <algorithm>

using Microsoft::WRL::ComPtr;

namespace omapp {

namespace {

// COM for the length of a call, whatever the thread already did.
struct ComScope {
  HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~ComScope() {
    if (SUCCEEDED(hr)) CoUninitialize();
  }
};

bool makeFactory(ComPtr<IWICImagingFactory>& f) {
  return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)));
}

}  // namespace

bool writePng(const std::string& path, const uint8_t* bgra, int width, int height, std::string* err) {
  ComScope com;
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  const int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
  std::wstring wide(static_cast<size_t>(std::max(1, n)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), n);
  // The alpha of the window is meaningless: 24-bit picture.
  std::vector<uint8_t> bgr(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
  for (size_t i = 0, count = bgr.size() / 3; i < count; i++) {
    bgr[i * 3] = bgra[i * 4];
    bgr[i * 3 + 1] = bgra[i * 4 + 1];
    bgr[i * 3 + 2] = bgra[i * 4 + 2];
  }
  WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
  const bool ok = makeFactory(factory) && SUCCEEDED(factory->CreateStream(&stream)) &&
                  SUCCEEDED(stream->InitializeFromFilename(wide.c_str(), GENERIC_WRITE)) &&
                  SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) &&
                  SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
                  SUCCEEDED(frame->Initialize(nullptr)) && SUCCEEDED(frame->SetSize(static_cast<UINT>(width), static_cast<UINT>(height))) &&
                  SUCCEEDED(frame->SetPixelFormat(&format)) &&
                  SUCCEEDED(frame->WritePixels(static_cast<UINT>(height), static_cast<UINT>(width) * 3, static_cast<UINT>(bgr.size()), bgr.data())) &&
                  SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
  if (!ok && err) *err = "cannot write " + path;
  return ok;
}

namespace {

// The first picture of a file held in memory.
struct Opened {
  ComPtr<IWICImagingFactory> factory;
  ComPtr<IWICStream> stream;
  ComPtr<IWICBitmapDecoder> decoder;
  ComPtr<IWICBitmapFrameDecode> frame;
  UINT w = 0, h = 0;

  bool open(const uint8_t* data, size_t size) {
    return data && size >= 8 && size <= (64u << 20) && makeFactory(factory) && SUCCEEDED(factory->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromMemory(const_cast<BYTE*>(data), static_cast<DWORD>(size))) &&
           SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) &&
           SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w > 0 && h > 0 && w <= 20000 && h <= 20000;
  }
  bool convert(ComPtr<IWICFormatConverter>& converter, REFGUID format) {
    return SUCCEEDED(factory->CreateFormatConverter(&converter)) &&
           SUCCEEDED(converter->Initialize(frame.Get(), format, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
  }
};

}  // namespace

bool decodePixels(const uint8_t* data, size_t size, int* width, int* height, std::vector<uint8_t>& rgba) {
  ComScope com;
  Opened p;
  ComPtr<IWICFormatConverter> converter;
  if (!p.open(data, size) || p.w > 4096 || p.h > 4096 || !p.convert(converter, GUID_WICPixelFormat32bppRGBA)) return false;
  *width = static_cast<int>(p.w);
  *height = static_cast<int>(p.h);
  rgba.resize(size_t{p.w} * p.h * 4);
  return SUCCEEDED(converter->CopyPixels(nullptr, p.w * 4, static_cast<UINT>(rgba.size()), rgba.data()));
}

bool decodePicture(const uint8_t* data, size_t size, int side, std::vector<uint8_t>& rgba) {
  if (side <= 0) return false;
  ComScope com;
  Opened p;
  if (!p.open(data, size)) return false;
  const UINT w = p.w;
  const UINT h = p.h;
  // Scaled so that the small side fits, then the middle is kept.
  const double k = static_cast<double>(side) / std::min(w, h);
  const UINT sw = std::max<UINT>(static_cast<UINT>(side), static_cast<UINT>(w * k + 0.5));
  const UINT sh = std::max<UINT>(static_cast<UINT>(side), static_cast<UINT>(h * k + 0.5));
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICFormatConverter> converter;
  if (!p.convert(converter, GUID_WICPixelFormat32bppPRGBA) || FAILED(p.factory->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(converter.Get(), sw, sh, WICBitmapInterpolationModeFant))) {
    return false;
  }
  rgba.resize(static_cast<size_t>(side) * static_cast<size_t>(side) * 4);
  const WICRect part{static_cast<INT>((sw - static_cast<UINT>(side)) / 2), static_cast<INT>((sh - static_cast<UINT>(side)) / 2), side, side};
  return SUCCEEDED(scaler->CopyPixels(&part, static_cast<UINT>(side) * 4, static_cast<UINT>(rgba.size()), rgba.data()));
}

}  // namespace omapp
