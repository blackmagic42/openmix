#include "window/win/drop.h"

#include <shellapi.h>
#include <shlobj.h>

#include <atomic>

using Microsoft::WRL::ComPtr;

namespace omapp {

namespace {

bool isLink(const std::string& s) { return s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0; }

// What the other program gives in this format, as a block of memory.
struct Content {
  STGMEDIUM medium{};
  bool ok = false;
  Content(IDataObject* data, CLIPFORMAT format) {
    FORMATETC f{format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
    ok = data->GetData(&f, &medium) == S_OK && medium.tymed == TYMED_HGLOBAL && medium.hGlobal;
  }
  ~Content() { ReleaseStgMedium(&medium); }
  Content(const Content&) = delete;
  Content& operator=(const Content&) = delete;
};

bool has(IDataObject* data, CLIPFORMAT format) {
  FORMATETC f{format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  return data->QueryGetData(&f) == S_OK;
}

std::string textOf(IDataObject* data, CLIPFORMAT format) {
  const Content c(data, format);
  if (!c.ok) return {};
  std::string out;
  if (const auto* const text = static_cast<const wchar_t*>(GlobalLock(c.medium.hGlobal))) {
    out = win::utf8({text, wcsnlen(text, GlobalSize(c.medium.hGlobal) / sizeof(wchar_t))});
    GlobalUnlock(c.medium.hGlobal);
  }
  return out.substr(0, out.find_first_of("\r\n"));
}

class Target final : public IDropTarget {
 public:
  explicit Target(DropSink sink) : sink_(std::move(sink)), url_(static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_INETURLW))) {}

  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    *out = id == IID_IUnknown || id == IID_IDropTarget ? this : nullptr;
    if (!*out) return E_NOINTERFACE;
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++count_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG left = --count_;
    if (!left) delete this;
    return left;
  }

  STDMETHODIMP DragEnter(IDataObject* data, DWORD, POINTL at, DWORD* effect) override {
    link_ = !has(data, CF_HDROP) && isLink(linkOf(data));
    inside_ = link_ || has(data, CF_HDROP);
    if (inside_) sink_.enter(link_);
    answer(at, effect);
    return S_OK;
  }
  STDMETHODIMP DragOver(DWORD, POINTL at, DWORD* effect) override {
    answer(at, effect);
    return S_OK;
  }
  STDMETHODIMP DragLeave() override {
    if (inside_) sink_.leave();
    inside_ = false;
    return S_OK;
  }
  STDMETHODIMP Drop(IDataObject* data, DWORD, POINTL at, DWORD* effect) override {
    answer(at, effect);
    Dropped d;
    if (inside_ && *effect != DROPEFFECT_NONE) {
      if (link_) d.url = linkOf(data);
      else d.files = filesOf(data);
    }
    if (inside_) sink_.leave();
    inside_ = false;
    if (!d.url.empty() || !d.files.empty()) sink_.drop({at.x, at.y}, std::move(d));
    return S_OK;
  }

 private:
  void answer(POINTL at, DWORD* effect) {
    // The files stay where they are, whatever the other program would do of a "move".
    const DWORD allowed = *effect & DROPEFFECT_COPY ? DROPEFFECT_COPY : *effect & DROPEFFECT_LINK;
    *effect = inside_ && sink_.over({at.x, at.y}) ? allowed : DROPEFFECT_NONE;
  }
  std::string linkOf(IDataObject* data) const {
    const std::string url = textOf(data, url_);
    return url.empty() ? textOf(data, CF_UNICODETEXT) : url;
  }
  static std::vector<std::string> filesOf(IDataObject* data) {
    std::vector<std::string> out;
    const Content c(data, CF_HDROP);
    if (!c.ok) return out;
    const auto drop = static_cast<HDROP>(c.medium.hGlobal);
    const UINT n = DragQueryFileW(drop, 0xffffffff, nullptr, 0);
    for (UINT i = 0; i < n; i++) {
      std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
      if (DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()) + 1)) out.push_back(win::utf8(path));
    }
    return out;
  }

  std::atomic<ULONG> count_{1};
  const DropSink sink_;
  const CLIPFORMAT url_;
  bool inside_ = false, link_ = false;
};

}  // namespace

ComPtr<IDropTarget> makeDropTarget(DropSink sink) {
  ComPtr<IDropTarget> target;
  target.Attach(new Target(std::move(sink)));
  return target;
}

}  // namespace omapp
