// The sign-in pages in the WebView2 of Windows, spoken to directly: no SDK, no
// library beside the program. The session is a private one, in memory: each
// window starts from a blank page and nothing of it is left once it is closed.
#include "sys/webview.h"

#include "sys/win/webview2.h"

#include <dwmapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <exception>
#include <utility>

#include "sys/sys.h"
#include "sys/tasks.h"

using Microsoft::WRL::ComPtr;

namespace omapp::sys {

namespace {

using namespace webview2;

constexpr const wchar_t* kClass = L"OpenMix.Web";
constexpr UINT kNoBrowser = WM_APP + 1;  // it cannot start: told once the window is in the hands of its owner
constexpr UINT_PTR kLate = 1;            // timer
constexpr UINT kPatience = 4000;         // ms, for an answer of the browser
constexpr size_t kMostPages = 6;

// ---- with the runtime ---------------------------------------------------------------

template <class I, class Work>
class Handler;

template <class I, class... Args>
class Handler<I, std::function<void(Args...)>> final : public I {
 public:
  explicit Handler(std::function<void(Args...)> work) : work_(std::move(work)) {}

  STDMETHODIMP QueryInterface(REFIID id, void** out) override {
    if (!out) return E_POINTER;
    *out = id == IID_IUnknown || id == __uuidof(I) ? this : nullptr;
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
  STDMETHODIMP Invoke(Args... args) override {
    try {
      work_(args...);
    } catch (const std::exception& e) {
      logLine(std::string("[web] fault: ") + e.what());
    }
    return S_OK;
  }

 private:
  std::atomic<ULONG> count_{1};
  const std::function<void(Args...)> work_;
};

template <class I>
ComPtr<I> on(typename I::Work work) {
  ComPtr<I> made;
  made.Attach(new Handler<I, typename I::Work>(std::move(work)));
  return made;
}

template <class From, class Of>
std::string text(From* from, HRESULT (STDMETHODCALLTYPE Of::*get)(LPWSTR*)) {
  LPWSTR given = nullptr;
  if (FAILED((from->*get)(&given)) || !given) return {};
  std::string out = win::utf8(given);
  CoTaskMemFree(given);
  return out;
}

template <class From, class Of>
bool flag(From* from, HRESULT (STDMETHODCALLTYPE Of::*get)(BOOL*)) {
  BOOL yes = FALSE;
  return SUCCEEDED((from->*get)(&yes)) && yes;
}

// The library of the runtime that Windows keeps up to date, "" without one.
std::wstring runtime() {
  for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
    wchar_t folder[MAX_PATH]{};
    DWORD size = sizeof folder;
    if (RegGetValueW(root, L"SOFTWARE\\Microsoft\\EdgeUpdate\\ClientState\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}", L"EBWebView",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, folder, &size) != ERROR_SUCCESS) {
      continue;
    }
    const std::wstring library = std::wstring(folder) + L"\\EBWebView\\x64\\EmbeddedBrowserWebView.dll";
    if (GetFileAttributesW(library.c_str()) != INVALID_FILE_ATTRIBUTES) return library;
  }
  return {};
}

CreateEnvironment entry() {
  const std::wstring library = runtime();
  const HMODULE module = library.empty() ? nullptr : LoadLibraryExW(library.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  return module ? reinterpret_cast<CreateEnvironment>(GetProcAddress(module, "CreateWebViewEnvironmentWithOptionsInternal")) : nullptr;
}

std::vector<WebCookie> read(CookieList* list) {
  std::vector<WebCookie> out;
  UINT count = 0;
  if (list) list->get_Count(&count);
  for (UINT i = 0; i < count; i++) {
    ComPtr<Cookie> c;
    if (FAILED(list->GetValueAtIndex(i, &c)) || !c) continue;
    WebCookie w;
    w.name = text(c.Get(), &Cookie::get_Name);
    w.value = text(c.Get(), &Cookie::get_Value);
    w.domain = text(c.Get(), &Cookie::get_Domain);
    w.path = text(c.Get(), &Cookie::get_Path);
    if (!flag(c.Get(), &Cookie::get_IsSession)) c->get_Expires(&w.expires);
    w.secure = flag(c.Get(), &Cookie::get_IsSecure);
    w.httpOnly = flag(c.Get(), &Cookie::get_IsHttpOnly);
    out.push_back(std::move(w));
  }
  return out;
}

bool blank(const std::string& url) { return url.empty() || url.starts_with("about:blank"); }

std::string siteOf(const std::string& url) {
  const size_t from = url.find("://");
  if (from == std::string::npos) return {};
  const std::string site = url.substr(from + 3, url.find_first_of("/?#", from + 3) - from - 3);
  return site.substr(site.rfind('@') + 1);
}

// ---- windows ------------------------------------------------------------------------

bool ours(HWND h) {
  DWORD process = 0;
  if (h) GetWindowThreadProcessId(h, &process);
  return process == GetCurrentProcessId();
}

// The windows of one sign-in: the page asked for, then those that it opens
// itself ("Continue with Google"). They share the session.
class Browser : public std::enable_shared_from_this<Browser> {
 public:
  explicit Browser(WebWindowOptions options) : o_(std::move(options)) {}
  ~Browser() { end(); }
  Browser(const Browser&) = delete;
  Browser& operator=(const Browser&) = delete;

  bool open() {
    const HWND window = makeWindow(o_.width, o_.height);
    if (!window) return false;
    const CreateEnvironment create = o_.folder.empty() ? nullptr : entry();
    HRESULT r = HRESULT_FROM_WIN32(ERROR_PRODUCT_UNINSTALLED);
    if (create) {
      r = create(true, 0, win::wide(o_.folder).c_str(), nullptr, on<CreateEnvironmentCompletedHandler>([weak = weak_from_this()](HRESULT result, Environment* made) {
                   if (const auto self = weak.lock()) self->started(result, made);
                 }).Get());
    }
    if (FAILED(r)) PostMessageW(window, kNoBrowser, static_cast<WPARAM>(r), 0);
    return true;
  }

  // Without a word: nobody listens any more.
  void end() {
    over_ = true;
    o_ = {};
    for (const auto& a : asked_) a->done = nullptr;
    asked_.clear();
    while (!pages_.empty()) drop(pages_.back().window);
    private_.Reset();
    environment_.Reset();
  }

  void cookies(const std::string& url, std::function<void(std::vector<WebCookie>)> done) {
    const auto asked = ask(std::move(done));
    const auto manager = cookieManager();
    const HRESULT r = !manager ? E_FAIL : manager->GetCookies(win::wide(url).c_str(), on<GetCookiesCompletedHandler>([weak = weak_from_this(), asked](HRESULT, CookieList* list) {
                        if (const auto self = weak.lock()) self->answer(asked, read(list));
                      }).Get());
    if (FAILED(r)) answer(asked, {});
  }

  void clear(std::function<void()> done) {
    const auto asked = ask([done = std::move(done)](const std::vector<WebCookie>&) { done(); });
    if (const auto manager = cookieManager()) manager->DeleteAllCookies();
    ComPtr<WebView_13> view;
    ComPtr<Profile> profile;
    ComPtr<Profile2> all;
    const bool there = !pages_.empty() && pages_.front().view && SUCCEEDED(pages_.front().view.As(&view)) && SUCCEEDED(view->get_Profile(&profile)) &&
                       SUCCEEDED(profile.As(&all));
    const HRESULT r = !there ? E_FAIL : all->ClearBrowsingDataAll(on<ClearBrowsingDataCompletedHandler>([weak = weak_from_this(), asked](HRESULT) {
                        if (const auto self = weak.lock()) self->answer(asked, {});
                      }).Get());
    if (FAILED(r)) answer(asked, {});
  }

  void focus() {
    if (over_ || pages_.empty()) return;
    const HWND window = pages_.back().window;
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
  }

  // By the user or by the program. The session can still be read after it.
  void close() {
    if (over_) return;
    over_ = true;
    hide();
    if (const auto told = std::exchange(o_.closed, nullptr)) told();
  }

 private:
  struct Page {
    HWND window = nullptr;
    ComPtr<Controller> controller;
    ComPtr<WebView> view;
    int crashes = 0;
  };
  struct Asked {
    std::function<void(std::vector<WebCookie>)> done;
  };

  // ---- questions to the browser: each one gets an answer, even from a browser that has gone

  std::shared_ptr<Asked> ask(std::function<void(std::vector<WebCookie>)> done) {
    const auto asked = asked_.emplace_back(std::make_shared<Asked>(Asked{std::move(done)}));
    if (!pages_.empty()) SetTimer(pages_.front().window, kLate, kPatience, nullptr);
    return asked;
  }

  void answer(const std::shared_ptr<Asked>& asked, std::vector<WebCookie> cookies) {
    std::erase(asked_, asked);
    if (asked_.empty() && !pages_.empty()) KillTimer(pages_.front().window, kLate);
    if (const auto done = std::exchange(asked->done, nullptr)) done(std::move(cookies));
  }

  void giveUp() {
    for (const auto& asked : std::vector(asked_)) answer(asked, {});
  }

  ComPtr<CookieManager> cookieManager() const {
    ComPtr<WebView_2> view;
    ComPtr<CookieManager> manager;
    if (!pages_.empty() && pages_.front().view && SUCCEEDED(pages_.front().view.As(&view))) view->get_CookieManager(&manager);
    return manager;
  }

  // ---- the browser

  void started(HRESULT r, Environment* made) {
    if (over_) return;
    if (SUCCEEDED(r)) r = made ? made->QueryInterface(__uuidof(Environment10), &environment_) : E_POINTER;
    if (SUCCEEDED(r)) r = environment_->CreateCoreWebView2ControllerOptions(&private_);
    if (SUCCEEDED(r)) r = private_->put_IsInPrivateModeEnabled(TRUE);  // else nothing: the session would reach the disk
    if (FAILED(r)) return fail(r);
    browse(pages_.front().window, [weak = weak_from_this()](HRESULT result, WebView* view) {
      const auto self = weak.lock();
      if (!self || self->over_) return;
      if (view) result = view->Navigate(win::wide(self->o_.url).c_str());
      if (FAILED(result)) self->fail(result);
    });
  }

  // Puts a browser in the window. `ready` is called in any case, without a view when there is none.
  void browse(HWND window, std::function<void(HRESULT, WebView*)> ready) {
    const HRESULT r = environment_->CreateCoreWebView2ControllerWithOptions(
        window, private_.Get(), on<CreateControllerCompletedHandler>([weak = weak_from_this(), window, ready](HRESULT result, Controller* made) {
          const auto self = weak.lock();
          Page* const page = self ? self->find(window) : nullptr;
          if (SUCCEEDED(result) && made && !page) made->Close();
          if (SUCCEEDED(result)) result = made && page ? self->fill(*page, made) : E_ABORT;
          ready(result, SUCCEEDED(result) ? ComPtr<WebView>(page->view).Get() : nullptr);
        }).Get());
    if (FAILED(r)) ready(r, nullptr);
  }

  HRESULT fill(Page& page, Controller* made) {
    page.controller = made;
    HRESULT r = made->get_CoreWebView2(&page.view);
    if (SUCCEEDED(r) && !page.view) r = E_POINTER;
    if (FAILED(r)) return r;
    ComPtr<Settings> settings;
    if (SUCCEEDED(page.view->get_Settings(&settings)) && settings) {
      settings->put_IsWebMessageEnabled(FALSE);
      settings->put_IsStatusBarEnabled(FALSE);
      settings->put_AreDevToolsEnabled(FALSE);
      settings->put_AreHostObjectsAllowed(FALSE);
    }
    listen(page);
    layout(page);
    made->put_IsVisible(TRUE);
    if (GetFocus() == page.window) made->MoveFocus(kFocusByProgram);
    return S_OK;
  }

  void listen(const Page& page) {
    const auto weak = weak_from_this();
    const HWND window = page.window;
    Token token = 0;  // they last as long as the page
    page.view->add_NavigationStarting(on<NavigationStartingEventHandler>([weak](WebView*, NavigationStartingEventArgs* e) {
                                        if (const auto self = weak.lock()) self->starting(e);
                                      }).Get(), &token);
    page.view->add_SourceChanged(on<SourceChangedEventHandler>([weak, window](WebView* view, IUnknown*) {
                                   if (const auto self = weak.lock()) self->name(window, view);
                                 }).Get(), &token);
    page.view->add_NavigationCompleted(on<NavigationCompletedEventHandler>([weak](WebView* view, IUnknown*) {
                                         const auto self = weak.lock();
                                         if (!self || self->over_) return;
                                         if (const auto told = self->o_.navigated) told(text(view, &WebView::get_Source));
                                       }).Get(), &token);
    page.view->add_NewWindowRequested(on<NewWindowRequestedEventHandler>([weak](WebView*, NewWindowRequestedEventArgs* e) {
                                        if (const auto self = weak.lock()) self->another(e);
                                      }).Get(), &token);
    // Later: a page is not taken away while it speaks.
    page.view->add_WindowCloseRequested(on<WindowCloseRequestedEventHandler>([window](WebView*, IUnknown*) { PostMessageW(window, WM_CLOSE, 0, 0); }).Get(), &token);
    page.view->add_ProcessFailed(on<ProcessFailedEventHandler>([weak, window](WebView* view, ProcessFailedEventArgs* e) {
                                   if (const auto self = weak.lock()) self->crashed(window, view, e);
                                 }).Get(), &token);
    page.view->add_PermissionRequested(on<PermissionRequestedEventHandler>([](WebView*, PermissionRequestedEventArgs* e) { e->put_State(kDeny); }).Get(), &token);
    if (ComPtr<WebView_4> view; SUCCEEDED(page.view.As(&view))) {
      view->add_DownloadStarting(on<DownloadStartingEventHandler>([](WebView*, DownloadStartingEventArgs* e) { e->put_Cancel(TRUE); }).Get(), &token);
    }
  }

  // ---- what the pages do

  bool allowed(const std::string& url) const { return blank(url) || (o_.allowed ? o_.allowed(url) : url.starts_with("https://")); }

  // Not a page of the sign-in: a link that the user followed goes to their browser.
  static void refuse(const std::string& url, bool followed) {
    logLine("[web] not opened here: " + siteOf(url));
    if (followed && url.starts_with("https://")) openUrl(url);
  }

  void starting(NavigationStartingEventArgs* e) {
    const std::string url = text(e, &NavigationStartingEventArgs::get_Uri);
    if (allowed(url)) return;
    e->put_Cancel(TRUE);
    refuse(url, flag(e, &NavigationStartingEventArgs::get_IsUserInitiated) && !flag(e, &NavigationStartingEventArgs::get_IsRedirected));
  }

  void another(NewWindowRequestedEventArgs* e) {
    e->put_Handled(TRUE);
    if (over_) return;
    const std::string url = text(e, &NewWindowRequestedEventArgs::get_Uri);
    if (!allowed(url)) return refuse(url, flag(e, &NewWindowRequestedEventArgs::get_IsUserInitiated));
    UINT32 width = 520, height = 640;
    ComPtr<WindowFeatures> wish;
    if (SUCCEEDED(e->get_WindowFeatures(&wish)) && wish && flag(wish.Get(), &WindowFeatures::get_HasSize)) {
      wish->get_Width(&width);
      wish->get_Height(&height);
    }
    ComPtr<Deferral> later;
    if (pages_.size() >= kMostPages || FAILED(e->GetDeferral(&later)) || !later) return;
    const HWND window = makeWindow(static_cast<int>(std::clamp(width, 400u, 1000u)), static_cast<int>(std::clamp(height, 480u, 900u)));
    if (!window) {
      later->Complete();
      return;
    }
    browse(window, [weak = weak_from_this(), window, later, request = ComPtr<NewWindowRequestedEventArgs>(e)](HRESULT, WebView* view) {
      if (!view || FAILED(request->put_NewWindow(view))) {
        if (const auto self = weak.lock()) self->drop(window);
      }
      later->Complete();
    });
  }

  // The site is always in sight: a password is only for the right one.
  void name(HWND window, WebView* view) const {
    const std::string site = siteOf(text(view, &WebView::get_Source));
    SetWindowTextW(window, win::wide(site.empty() ? o_.title : o_.title + " – " + site).c_str());
  }

  void crashed(HWND window, WebView* view, ProcessFailedEventArgs* e) {
    int kind = kBrowserExited;
    e->get_ProcessFailedKind(&kind);
    Page* const page = find(window);
    if (kind == kPageExited && page && ++page->crashes < 3) view->Reload();
    else if (kind <= kPageExited) fail(HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED));
  }

  void fail(HRESULT r) {
    if (!over_) {
      over_ = true;
      const std::string error = format("WebView2 %08lx", static_cast<unsigned long>(r));
      logLine("[web] " + error);
      hide();
      if (const auto told = std::exchange(o_.failed, nullptr)) told(error);
    }
    giveUp();
  }

  // ---- windows

  Page* find(HWND window) {
    const auto it = std::find_if(pages_.begin(), pages_.end(), [window](const Page& p) { return p.window == window; });
    return it == pages_.end() ? nullptr : &*it;
  }

  // The first one stays above OpenMix, the others above the first one.
  HWND makeWindow(int width, int height) {
    static const ATOM kind = [] {
      WNDCLASSEXW c{};
      c.cbSize = sizeof c;
      c.lpfnWndProc = proc;
      c.hInstance = GetModuleHandleW(nullptr);
      c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
      c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      c.hbrBackground = CreateSolidBrush(RGB(14, 16, 22));
      c.lpszClassName = kClass;
      return RegisterClassExW(&c);
    }();
    if (!kind) return nullptr;
    const HWND owner = pages_.empty() ? win::mainWindow() : pages_.front().window;
    MONITORINFO screen{};
    screen.cbSize = sizeof screen;
    GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY), &screen);
    const RECT& room = screen.rcWork;
    RECT around = room;
    if (owner && !IsIconic(owner)) GetWindowRect(owner, &around);
    const int dpi = static_cast<int>(owner ? GetDpiForWindow(owner) : GetDpiForSystem());
    const LONG w = std::min<LONG>(MulDiv(width, dpi, 96), room.right - room.left), h = std::min<LONG>(MulDiv(height, dpi, 96), room.bottom - room.top);
    const LONG x = std::clamp((around.left + around.right - w) / 2, room.left, room.right - w);
    const LONG y = std::clamp((around.top + around.bottom - h) / 2, room.top, room.bottom - h);
    const HWND window = CreateWindowExW(0, kClass, win::wide(o_.title).c_str(), (WS_OVERLAPPEDWINDOW & ~WS_MINIMIZEBOX) | WS_CLIPCHILDREN, x, y, w, h, owner, nullptr,
                                        GetModuleHandleW(nullptr), this);
    if (!window) return nullptr;
    pages_.push_back({window, nullptr, nullptr});
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    // Not over another program that the user went to meanwhile.
    if (o_.shown) ShowWindow(window, ours(GetForegroundWindow()) ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE);
    return window;
  }

  void drop(HWND window) {
    const auto it = std::find_if(pages_.begin(), pages_.end(), [window](const Page& p) { return p.window == window; });
    if (it == pages_.end()) return;
    const Page page = std::move(*it);
    pages_.erase(it);
    if (page.controller) page.controller->Close();
    DestroyWindow(page.window);
  }

  void hide() const {
    for (auto page = pages_.rbegin(); page != pages_.rend(); ++page) ShowWindow(page->window, SW_HIDE);
  }

  static void layout(const Page& page) {
    RECT r{};
    if (page.controller && GetClientRect(page.window, &r)) page.controller->put_Bounds(r);
  }

  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) noexcept {
    if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* const browser = reinterpret_cast<Browser*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (m == WM_NCDESTROY) SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    const auto self = browser ? browser->weak_from_this().lock() : nullptr;  // what it calls can let it go
    return self && self->message(h, m, wp, lp) ? 0 : DefWindowProcW(h, m, wp, lp);
  }

  bool message(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    const Page* const page = find(h);
    if (!page) return false;
    switch (m) {
      case WM_SIZE:
        if (wp != SIZE_MINIMIZED) layout(*page);
        return true;
      case WM_MOVE:
        if (page->controller) page->controller->NotifyParentWindowPositionChanged();
        return true;
      case WM_SETFOCUS:
        if (page->controller) page->controller->MoveFocus(kFocusByProgram);
        return true;
      case WM_DPICHANGED: {
        const RECT& r = *reinterpret_cast<const RECT*>(lp);
        SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return true;
      }
      case WM_GETMINMAXINFO: {
        const int dpi = static_cast<int>(GetDpiForWindow(h));
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {MulDiv(360, dpi, 96), MulDiv(400, dpi, 96)};
        return true;
      }
      case WM_TIMER:
        if (wp != kLate) return false;
        giveUp();
        return true;
      case WM_CLOSE:
        if (h == pages_.front().window) close();
        else drop(h);
        return true;
      case kNoBrowser: fail(static_cast<HRESULT>(wp)); return true;
      default: return false;
    }
  }

  WebWindowOptions o_;
  std::vector<Page> pages_;  // the first one is the sign-in
  std::vector<std::shared_ptr<Asked>> asked_;
  ComPtr<Environment10> environment_;
  ComPtr<ControllerOptions> private_;
  bool over_ = false;  // `closed` or `failed` was told
};

class Opened final : public WebWindow {
 public:
  explicit Opened(std::shared_ptr<Browser> browser) : browser_(std::move(browser)) {}
  ~Opened() override { browser_->end(); }
  Opened(const Opened&) = delete;
  Opened& operator=(const Opened&) = delete;
  void cookies(const std::string& url, std::function<void(std::vector<WebCookie>)> done) override { browser_->cookies(url, std::move(done)); }
  void clear(std::function<void()> done) override { browser_->clear(std::move(done)); }
  void focus() override { browser_->focus(); }
  void close() override { browser_->close(); }

 private:
  const std::shared_ptr<Browser> browser_;
};

}  // namespace

std::unique_ptr<WebWindow> openWebWindow(WebWindowOptions options) {
  auto browser = std::make_shared<Browser>(std::move(options));
  if (!browser->open()) return nullptr;
  return std::make_unique<Opened>(std::move(browser));
}

bool webViewAvailable() { return !runtime().empty(); }

}  // namespace omapp::sys
