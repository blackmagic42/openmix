#include "window/win/window.h"

#include <dbt.h>
#include <dwmapi.h>
#include <ole2.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#include "gfx/win/d3d11.h"
#include "sys/trace.h"

namespace omapp {

namespace {
constexpr double kAtRest = 0.25, kTyping = 0.1;  // between two pictures when nothing moves; the caret blinks
}

double Window::seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// ---- opening and closing ------------------------------------------------------------

bool Window::run(AppOptions options, int show, uintptr_t data, std::string* err) {
  if (!open(std::move(options), show, data, err)) {
    close();
    return false;
  }
  wokenAt_ = seconds();  // what the opening asked for waited for its end
  while (!closing_) {
    // A flood of messages does not hold the pictures back.
    MSG m;
    for (const double end = seconds() + 0.004; !closing_ && seconds() < end && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE);) {
      if (m.message == WM_QUIT) closing_ = true;
      TranslateMessage(&m);
      DispatchMessageW(&m);
    }
    if (!closing_) step();
  }
  close();
  return true;
}

bool Window::open(AppOptions options, int show, uintptr_t data, std::string* err) {
  const double from = seconds();
  text_ = createTextEngine(err);
  if (!text_) return false;
  list_ = std::make_unique<DrawList>(*text_);
  ui_ = std::make_unique<Ui>(*list_);

  WNDCLASSEXW c{};
  c.cbSize = sizeof c;
  c.lpfnWndProc = proc;
  c.hInstance = GetModuleHandleW(nullptr);
  c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
  c.hIconSm = static_cast<HICON>(LoadImageW(c.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
  c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  c.lpszClassName = kWindowClass;
  RegisterClassExW(&c);
  // Hidden until its first picture; the engine needs it as the owner of the windows of the plugins.
  if (!CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, kWindowClass, L"OpenMix", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800, nullptr, nullptr,
                       c.hInstance, this)) {
    *err = format("CreateWindowEx %lu", GetLastError());
    return false;
  }
  SetPropW(h_, kWindowData, reinterpret_cast<HANDLE>(data));
  win::setMainWindow(h_);

  RECT r{};
  GetClientRect(h_, &r);
  renderer_ = createD3D11Renderer(h_, r.right, r.bottom, err);
  if (!renderer_) return false;
  fit();

  host_.frame = true;
  host_.wake = [this] {
    if (woken_.exchange(true)) return;
    wokenAt_ = seconds();
    if (!PostMessageW(h_, kWake, 0, 0)) woken_ = false;
  };
  options.engine.ownerWindow = reinterpret_cast<uintptr_t>(h_);
  app_ = std::make_unique<App>(*ui_, host_, std::move(options));
  if (!app_->start(err)) return false;
  app_->setRenderer(renderer_.get());
  running_ = true;
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
  acceptDrops();
  place(show);
  logLine(format("[window] open in %.0f ms, %s%s", (seconds() - from) * 1000, renderer_->adapterName().c_str(), renderer_->software() ? ", software" : ""));
  return true;
}

void Window::close() {
  stopPulse();
  if (running_) {
    savePlace();
    running_ = false;
    waiting_.clear();
    ShowWindow(h_, SW_HIDE);
    RevokeDragDrop(h_);
    keepAwake(false);
    logLine(format("[window] %llu pictures, %llu refreshes missed, slowest wake %.1f ms", static_cast<unsigned long long>(pictures_),
                   static_cast<unsigned long long>(missed_), slowestWake_ * 1000));
  }
  if (app_) app_->setRenderer(nullptr);
  renderer_.reset();
  if (app_) app_->stop();
  win::setMainWindow(nullptr);
  if (h_) DestroyWindow(h_);
  app_.reset();
}

void Window::askToClose() {
  if (ui_->dialogOpen(question_)) return;
  if (!playing()) {
    closing_ = true;
    return;
  }
  if (IsIconic(h_)) ShowWindowAsync(h_, SW_RESTORE);
  question_ = app_->choose(std::string(tr("app_quit_title")), std::string(tr(app_->recording ? "app_quit_recording" : "app_quit_playing")),
                           {{std::string(tr("app_quit")), [this] { closing_ = true; }}, {std::string(tr("cancel")), nullptr}}, true);
  dirty_ = true;
}

bool Window::playing() const {
  return app_->recording || std::any_of(app_->mix.decks.begin(), app_->mix.decks.end(), [](const Deck& k) { return k.playing; });
}

// No sleep, no screen saver and no shut down in the middle of a set.
void Window::keepAwake(bool on) {
  if (on == awake_) return;
  awake_ = on;
  SetThreadExecutionState(ES_CONTINUOUS | (on ? ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED : 0));
  if (on) ShutdownBlockReasonCreate(h_, win::wide(tr("app_shutdown")).c_str());
  else ShutdownBlockReasonDestroy(h_);
}

// ---- messages -----------------------------------------------------------------------

LRESULT CALLBACK Window::proc(HWND h, UINT m, WPARAM wp, LPARAM lp) noexcept {
  if (m == WM_NCCREATE) {
    auto* const made = static_cast<Window*>(reinterpret_cast<const CREATESTRUCTW*>(lp)->lpCreateParams);
    made->h_ = h;
    SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(made));
  }
  auto* const w = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  if (!w) return DefWindowProcW(h, m, wp, lp);
  if (m == WM_NCDESTROY) {
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    w->h_ = nullptr;
    w->closing_ = true;
    return DefWindowProcW(h, m, wp, lp);
  }
  Answer a = w->life(m, wp, lp);
  if (!a) a = w->frame(m, wp, lp);
  if (!a) a = w->input(m, wp, lp);
  return a ? *a : DefWindowProcW(h, m, wp, lp);
}

Window::Answer Window::life(UINT m, WPARAM wp, LPARAM) {
  switch (m) {
    case kWake:
      woken_ = false;
      slowestWake_ = std::max(slowestWake_, seconds() - wokenAt_);
      dirty_ = true;
      tick();
      return 0;
    case kPulse:
      pulsed_ = false;
      if (renderer_ && !ready_) ready_ = WaitForSingleObject(renderer_->frameHandle(), 0) == WAIT_OBJECT_0;
      if (renderer_ && ready_) picture();
      else tick();
      return 0;
    case WM_ENTERSIZEMOVE:
    case WM_ENTERMENULOOP: startPulse(); return {};
    case WM_PAINT:
      ValidateRect(h_, nullptr);
      dirty_ = true;
      return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE:
      enter([this] { askToClose(); });
      return 0;
    case WM_DEVICECHANGE:
      if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) enter([this] { app_->browser->readPlaces(); });  // a USB stick
      return {};
    case WM_QUERYENDSESSION: return !running_ || !playing();
    case WM_ENDSESSION:
      if (!wp) return 0;
      closing_ = true;
      if (!inside_) close();  // the process ends as soon as this returns
      return 0;
    default: return {};
  }
}

// ---- pictures -----------------------------------------------------------------------

// What there is to do when no message waits: a picture, or nothing for a while.
void Window::step() {
  stopPulse();
  const double now = seconds();
  if ((!renderer_ && !revive()) || IsIconic(h_)) {
    rest(app_->animated() ? 0.016 : 0.1);
    tick();
    return;
  }
  if (!ready_) {
    // Back to the messages first: the picture shows the last of them.
    const HANDLE frame = renderer_->frameHandle();
    const DWORD r = MsgWaitForMultipleObjectsEx(1, &frame, 100, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    if (r == WAIT_OBJECT_0) {
      ready_ = true;
    } else if (r != WAIT_OBJECT_0 + 1) {
      // The screen is off, or its signal got lost.
      if (r == WAIT_FAILED) Sleep(5);
      tick();
      ready_ = seconds() - drawnAt_ > 1;
    }
    return;
  }

  const bool moving = app_->animated() || now - touchedAt_ < 1;
  const double due = drawnAt_ + (ui_->focus() ? kTyping : kAtRest);
  if (!moving && !dirty_ && now < due) {
    rest(due - now);
    return;
  }
  // Nothing holds back the pictures of a window that is not on a screen.
  const double soonest = drawnAt_ + (renderer_->software() ? 1.0 / 30 : pace_.period());
  if ((now < alone_ || renderer_->software()) && now < soonest) {
    rest(soonest - now);
    return;
  }
  rushed_ = now - drawnAt_ < 0.4 * pace_.period() ? rushed_ + 1 : 0;
  if (rushed_ > 3) {
    alone_ = now + 0.5;
    return;
  }
  if (moving && moving_) {
    const double late = std::max(0.0, std::round((now - drawnAt_) / pace_.period()) - 1);
    missed_ += static_cast<uint64_t>(late);
    if (late > 0) trace(Trace::Picture, [&] { return format("%.0f refreshes missed, %.1f ms since the last picture", late, (now - drawnAt_) * 1000); });
  }
  moving_ = moving;
  picture();
}

void Window::rest(double time) {
  MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(std::ceil(std::clamp(time, 0.0, 1.0) * 1000)), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
}

// The music goes on without a picture.
void Window::tick() {
  enter([this] {
    app_->update();
    app_->mix.flush();
  });
}

void Window::picture() {
  if (!running_ || inside_) {
    dirty_ = true;
    return;
  }
  bool lost = false;
  enter([this, &lost] {
    dirty_ = ready_ = false;
    drawnAt_ = seconds();
    aim();
    const double now = app_->mix.now();
    const Renderer::Seen s = renderer_->seen();
    if (s.picture) pace_.seen(s.picture, s.refresh, now - s.ago);
    if (pace_.blind(now)) composition();
    app_->shown = pace_.next(now);
    app_->picture();
    const uint32_t before = renderer_->presented();
    lost = !renderer_->present(*list_, true);
    if (lost) return;
    const uint32_t given = renderer_->presented();
    if (given == before) {
      dirty_ = true;  // the screen was still busy with the last one
      return;
    }
    pace_.given(given);
    pictures_++;
    if (const double took = seconds() - drawnAt_; took > pace_.period()) trace(Trace::Picture, [&] { return format("a picture took %.1f ms", took * 1000); });
  });
  if (!lost) return;
  // The driver was updated or has crashed: the sound does not depend on it.
  app_->setRenderer(nullptr);
  renderer_.reset();
  enter([this] { app_->flash(std::string(tr("app_gpu_lost"))); });
}

bool Window::revive() {
  const double now = seconds();
  if (now < reviveAt_) return false;
  reviveAt_ = now + 0.5;
  RECT r{};
  GetClientRect(h_, &r);
  std::string err;
  renderer_ = createD3D11Renderer(h_, r.right, r.bottom, &err);
  if (!renderer_) return false;
  logLine("[window] graphics card back: " + renderer_->adapterName());
  app_->setRenderer(renderer_.get());
  dirty_ = true;
  ready_ = false;
  return true;
}

// The content follows the edge that is pulled.
void Window::follow() {
  dirty_ = true;
  if (!running_ || !renderer_ || !IsWindowVisible(h_)) return;
  if (!ready_) ready_ = WaitForSingleObject(renderer_->frameHandle(), 50) == WAIT_OBJECT_0;
  if (ready_) picture();
}

// The refreshes of the main screen, until those of ours are known.
void Window::composition() {
  DWM_TIMING_INFO t{};
  t.cbSize = sizeof t;
  if (FAILED(DwmGetCompositionTimingInfo(nullptr, &t)) || !t.qpcRefreshPeriod) return;
  LARGE_INTEGER now, perSecond;
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&perSecond);
  const auto unit = static_cast<double>(perSecond.QuadPart);
  pace_.refresh(app_->mix.now() - static_cast<double>(now.QuadPart - static_cast<LONGLONG>(t.qpcVBlank)) / unit, static_cast<double>(t.qpcRefreshPeriod) / unit);
}

// After each entry in the interface: what it changed that the system must know.
void Window::settle() {
  showCursor();
  keepAwake(playing());
}

void Window::fault(const char* what) {
  if (++faults_ <= 50) logLine(std::string("[window] fault: ") + what);
}

// ---- movement of the window -----------------------------------------------------------

// The system keeps the thread while the window is moved, sized or shows its
// menu: another one asks for the pictures until our loop runs again.
void Window::startPulse() {
  if (pulse_.joinable() || !running_) return;
  pulsing_ = true;
  pulse_ = std::thread([this] {
    while (pulsing_) {
      const double from = seconds();
      if (FAILED(DwmFlush()) || seconds() - from < 0.002) Sleep(10);
      if (!pulsed_.exchange(true) && !PostMessageW(h_, kPulse, 0, 0)) pulsed_ = false;
    }
  });
}

void Window::stopPulse() {
  if (!pulse_.joinable()) return;
  pulsing_ = false;
  pulse_.join();
}

}  // namespace omapp
