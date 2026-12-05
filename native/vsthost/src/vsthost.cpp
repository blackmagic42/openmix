// OpenMix VST3 host — Node-API module (Windows).
//
// Hosts VST3 effect plugins as INSERTS on the decks. The audio itself never
// crosses JavaScript: each insert slot shares a ring buffer (a
// SharedArrayBuffer) with an AudioWorklet in the page. The worklet writes
// 128-frame blocks in, this module's real-time thread runs the plugin on
// them and writes the processed blocks out; the worklet plays them back a
// fixed number of blocks later. That fixed latency is reported to the
// engine, which reads the track that much ahead so the beat grid stays in
// sync (the same mechanism as the keylock transposer).
//
// Threads:
//  - the HOST thread: a Win32 message loop. Every VST3 call except
//    process() is made from it (the SDK requires a single "UI" thread),
//    and the plugin editors live there. Tasks only run from the top of its
//    loop, never from inside plugin code (see HostThread).
//  - the AUDIO thread: MMCSS "Pro Audio" priority. While a plugin is
//    active it polls the rings every 0.5 ms (high-resolution waitable
//    timer); with no active plugin it sleeps on an event.
//  - the calling JS thread (a Web Worker with Node) only posts tasks to the
//    host thread and waits for their result, never longer than a time-out.
//    A plugin whose own window waits for the user meanwhile (licence,
//    activation, "locate missing samples"…, on the host thread or on a
//    thread of its own) is not hung: the call waits for it, and tells the
//    page about once a second.
//  - plugin scans run on a short-lived thread of their own, so a module
//    that hangs while loading cannot block the inserts (a scan waits for a
//    module's licence or nag dialog the same way).
//
// Safety: every call into plugin code runs under SEH. A fault marks the
// plugin as crashed and it is never called again (not even to unload it:
// a crashed plugin is left in memory until OpenMix closes); the windows it
// left disabled or on screen are put right (recoverWindows). A process()
// call that does not return marks the deck's slot as hung for the session.
// A plugin's DLL, once an insert was made from it, stays loaded until
// OpenMix closes (see CachedModule). A plugin whose page went away while
// the host was busy is unloaded as soon as it answers again (releaseLater).
//
// Editors: a frame window per plugin view, sized by the plugin (resizeView,
// checkSizeConstraint when the user drags a border), at the scale of its
// screen (IPlugViewContentScaleSupport, else a DPI-unaware window that
// Windows enlarges), the keyboard passed on to the plugin's own window, and
// re-opened where it was closed.
//
// Shared ring layout (per slot), see RING_* below:
//   Int32 header[16]: [0] blocks written by the worklet, [1] blocks
//   processed here, [2] flags, [3] underruns (worklet), [4] block frames,
//   [5] ring blocks, [6] channels; Float32 header[8] = deck BPM (0 = none)
//   then the input ring and the output ring (ringBlocks × 2 ch × frames).

#define NOMINMAX
#include <windows.h>
#include <avrt.h>
#include <malloc.h>
#include <napi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/moduleinfo/moduleinfoparser.h"

#include "public.sdk/source/common/memorystream.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/keycodes.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

constexpr int API_VERSION = 3;
constexpr int MAX_SLOTS = 8;
constexpr int RING_HDR_INTS = 16;
constexpr int H_IN = 0, H_OUT = 1, H_FLAGS = 2, H_UNDER = 3, H_FRAMES = 4, H_BLOCKS = 5, H_CH = 6, H_BPM = 8;
constexpr UINT WM_OM_TASK = WM_APP + 1;     // a task was queued
constexpr UINT WM_OM_PING = WM_APP + 2;     // the host thread answers again
constexpr UINT WM_OM_CRASHED = WM_APP + 3;  // wParam = slot whose process() faulted
constexpr UINT WM_OM_LATENCY = WM_APP + 4;  // wParam = slot whose latency changed
constexpr UINT WM_OM_CLOSE = WM_APP + 5;    // wParam = slot whose editor window was closed
constexpr unsigned kEventKinds = 3;         // WM_OM_CRASHED … WM_OM_CLOSE

// Time-outs (ms). Loading and opening an editor can legitimately be slow
// (big sample libraries). A plugin window waiting for the user is not
// counted: the call waits for it, up to `dialog` in all.
struct Timeouts {
  DWORD load = 60000;
  DWORD editor = 30000;
  DWORD scan = 30000;   // one module (shell plugins load slowly)
  DWORD state = 10000;
  DWORD shortOp = 5000;
  DWORD quiesce = 2000;  // waiting for process() to return
  DWORD dialog = 600000;
};
Timeouts gTimeouts;

// Test options (harness only): editors open off-screen without being
// activated; a screen scale to pretend (0 = the real one)
std::atomic<bool> gEditorsOffscreen{false};
std::atomic<float> gEditorScale{0.f};

// ---------------------------------------------------------------------------
// Atomic access to the shared ring header (plain int32 in shared memory)
// ---------------------------------------------------------------------------
inline int32_t loadAcq(volatile int32_t* p) {
  int32_t v = *p;
  MemoryBarrier();
  return v;
}
inline void storeRel(volatile int32_t* p, int32_t v) {
  MemoryBarrier();
  *p = v;
  MemoryBarrier();
}

// ---------------------------------------------------------------------------
// SEH guard: runs plugin code and catches a hardware fault (access
// violation, stack overflow, an exception the plugin let escape…) instead
// of letting it take the whole renderer down. The __try lives in a function
// without C++ objects (MSVC rule); C++ locals in the guarded code are not
// destroyed after a fault, so no lock may be held across guarded code.
// ---------------------------------------------------------------------------
struct Fault {
  DWORD code = 0;
  void* address = nullptr;
};

int captureFault(EXCEPTION_POINTERS* ep, Fault* f) {
  if (f && ep && ep->ExceptionRecord) {
    f->code = ep->ExceptionRecord->ExceptionCode;
    f->address = ep->ExceptionRecord->ExceptionAddress;
  }
  return EXCEPTION_EXECUTE_HANDLER;
}

int sehRun(void (*fn)(void*), void* ctx, Fault* f) {
  __try {
    fn(ctx);
    return 1;
  } __except (captureFault(GetExceptionInformation(), f)) {
    return 0;
  }
}

// Set on a thread whenever a fault was caught there (the host thread then
// puts its windows right from the top of its loop: see recoverWindows)
thread_local bool tFaultCaught = false;

template <class F>
bool guarded(F&& f, Fault* fault = nullptr) {
  using Fn = std::remove_reference_t<F>;
  Fault local;
  Fault* out = fault ? fault : &local;
  void* ctx = const_cast<void*>(static_cast<const void*>(std::addressof(f)));
  int ok = sehRun([](void* c) { (*static_cast<Fn*>(c))(); }, ctx, out);
  if (!ok) {
    tFaultCaught = true;
    if (out->code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
  }
  return ok != 0;
}

HMODULE moduleOf(const void* addr) {
  HMODULE m = nullptr;
  if (addr) {
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       static_cast<LPCWSTR>(addr), &m);
  }
  return m;
}

// ---------------------------------------------------------------------------
// Per-monitor DPI (Windows 10 1607+). Looked up at run time, so the module
// still loads where these are missing: everything then counts as 96 DPI.
// ---------------------------------------------------------------------------
struct DpiApi {
  decltype(&SetThreadDpiAwarenessContext) setThreadCtx = nullptr;
  decltype(&GetThreadDpiAwarenessContext) threadCtx = nullptr;
  decltype(&GetWindowDpiAwarenessContext) windowCtx = nullptr;
  decltype(&GetAwarenessFromDpiAwarenessContext) awareness = nullptr;
  decltype(&GetDpiForWindow) forWindow = nullptr;
  decltype(&AdjustWindowRectExForDpi) adjust = nullptr;
  DpiApi() {
    HMODULE u = GetModuleHandleW(L"user32.dll");
    if (!u) return;
    setThreadCtx = reinterpret_cast<decltype(setThreadCtx)>(GetProcAddress(u, "SetThreadDpiAwarenessContext"));
    threadCtx = reinterpret_cast<decltype(threadCtx)>(GetProcAddress(u, "GetThreadDpiAwarenessContext"));
    windowCtx = reinterpret_cast<decltype(windowCtx)>(GetProcAddress(u, "GetWindowDpiAwarenessContext"));
    awareness = reinterpret_cast<decltype(awareness)>(GetProcAddress(u, "GetAwarenessFromDpiAwarenessContext"));
    forWindow = reinterpret_cast<decltype(forWindow)>(GetProcAddress(u, "GetDpiForWindow"));
    adjust = reinterpret_cast<decltype(adjust)>(GetProcAddress(u, "AdjustWindowRectExForDpi"));
  }
};

const DpiApi& dpiApi() {
  static const DpiApi api;
  return api;
}

UINT windowDpi(HWND h) {
  UINT v = (h && dpiApi().forWindow) ? dpiApi().forWindow(h) : 0;
  return v ? v : 96;
}

// -1 unknown, 0 DPI-unaware, 1 system-aware, 2 per-monitor aware
int windowAwareness(HWND h) {
  const DpiApi& d = dpiApi();
  if (!h || !d.windowCtx || !d.awareness) return -1;
  return static_cast<int>(d.awareness(d.windowCtx(h)));
}

// Window size for a client area of w × h, at the window's own DPI
SIZE frameSizeFor(HWND h, int w, int ht) {
  RECT rc{0, 0, w, ht};
  const DWORD style = static_cast<DWORD>(GetWindowLongW(h, GWL_STYLE));
  const DWORD ex = static_cast<DWORD>(GetWindowLongW(h, GWL_EXSTYLE));
  if (dpiApi().adjust) dpiApi().adjust(&rc, style, FALSE, ex, windowDpi(h));
  else AdjustWindowRectEx(&rc, style, FALSE, ex);
  return {rc.right - rc.left, rc.bottom - rc.top};
}

// Runs window code in a DPI awareness of its own (a window's, so that a
// DPI-unaware editor is sized in its own 96-DPI units). The host loop puts
// the thread's own awareness back after a fault skipped the destructor.
class DpiScope {
 public:
  explicit DpiScope(HWND h) {
    const DpiApi& d = dpiApi();
    if (h && d.setThreadCtx && d.windowCtx) prev_ = d.setThreadCtx(d.windowCtx(h));
  }
  explicit DpiScope(DPI_AWARENESS_CONTEXT ctx) {
    if (ctx && dpiApi().setThreadCtx) prev_ = dpiApi().setThreadCtx(ctx);
  }
  ~DpiScope() {
    if (prev_) dpiApi().setThreadCtx(prev_);
  }
  DpiScope(const DpiScope&) = delete;
  DpiScope& operator=(const DpiScope&) = delete;

 private:
  DPI_AWARENESS_CONTEXT prev_ = nullptr;
};

// Host-thread events that touch plugins (defined with the plugin lifecycle)
void onHostEvent(UINT msg, int slot);

const wchar_t kEditorClass[] = L"OpenMixVstEditor";  // the editor frames

// A window of plugin code is on screen on a thread (a dialog, a menu, a
// file browser…): a visible top-level window other than the editor frames
BOOL CALLBACK findShownWindow(HWND w, LPARAM found) {
  if (!IsWindowVisible(w)) return TRUE;
  wchar_t cls[64] = {};
  if (GetClassNameW(w, cls, 64) && !wcscmp(cls, kEditorClass)) return TRUE;
  *reinterpret_cast<bool*>(found) = true;
  return FALSE;
}

bool pluginWindowShown(DWORD tid = GetCurrentThreadId()) {
  bool found = false;
  if (tid) EnumThreadWindows(tid, findShownWindow, reinterpret_cast<LPARAM>(&found));
  return found;
}

// The same on any other thread of this process: a plugin's own UI thread
// (a licence dialog shown there while its call on the host thread waits for
// it), a scan thread… The renderer itself has no window on screen (the
// browser process draws OpenMix's). The host thread's own windows are left
// out: they count only while their message loop answers (dialogOpen).
struct OtherWindowScan {
  DWORD pid = 0, skipTid = 0;
  bool found = false;
};

BOOL CALLBACK findOtherThreadWindow(HWND w, LPARAM p) {
  auto* scan = reinterpret_cast<OtherWindowScan*>(p);
  if (!IsWindowVisible(w)) return TRUE;
  DWORD pid = 0;
  const DWORD tid = GetWindowThreadProcessId(w, &pid);
  if (pid != scan->pid || tid == scan->skipTid) return TRUE;
  wchar_t cls[64] = {};
  if (GetClassNameW(w, cls, 64) && !wcscmp(cls, kEditorClass)) return TRUE;
  scan->found = true;
  return FALSE;
}

bool otherThreadWindowShown(DWORD hostTid) {
  OtherWindowScan scan;
  scan.pid = GetCurrentProcessId();
  scan.skipTid = hostTid;
  EnumWindows(findOtherThreadWindow, reinterpret_cast<LPARAM>(&scan));
  return scan.found;
}

// A waiting caller looks again every kWaitSliceMs, and tells its JS side
// (Wait::tick) every kWaitTickMs
constexpr DWORD kWaitSliceMs = 250;
constexpr DWORD kWaitTickMs = 1000;

// ---------------------------------------------------------------------------
// Host thread: Win32 message loop + task queue (message-only window).
//
// Tasks run one after another, and only from the top of the loop. Plugin
// code running on this thread (a task, or a message for one of its windows)
// may run a message loop of its own: a modal dialog (licence, activation,
// "locate missing samples", a preset file browser), a popup menu, a window
// being dragged… That loop delivers our messages too, and a task run from
// there would call into, or even unload, the plugin whose code is still on
// the stack. So tasks posted meanwhile wait until that plugin code returns,
// and so do the events that touch plugins (crash, latency, editor closed).
//
// A caller never waits longer than its time-out: a task that has not started
// by then is skipped, and while one is still running or held back the host
// thread counts as stalled: new calls fail at once instead of queueing
// behind it, until the thread is back at the top of its loop.
//
// Except for a plugin window that waits for the user: while plugin code
// runs a message loop of its own, that loop also answers the pings a
// waiting caller posts (they are only counted there); with a window of that
// plugin on screen, the host knows a dialog is open, not hung. A window a
// plugin shows from a thread of its own (while its call waits for it) counts
// too. A patient caller then waits for it (up to gTimeouts.dialog in all)
// instead of reporting a time-out.
// ---------------------------------------------------------------------------
class HostThread {
 public:
  enum Result { kDone, kTimeout, kBusy, kStopped, kFault };

  // How a caller waits (see call())
  struct Wait {
    bool patient = false;  // waits for a plugin window that waits for the user
    // called about once a second from the waiting thread: a plugin window
    // waits for the user (dialog), and this call's own task is the one
    // running (running: that window is most likely its plugin's, not one
    // the call is queued behind); false = stop waiting (the caller goes away)
    std::function<bool(bool dialog, bool running)> tick;
  };

  struct Job {
    std::function<void(Job&)> fn;
    std::mutex m;
    std::condition_variable cv;
    int state = 0;  // 0 queued, 1 running, 2 finished, 3 skipped
    bool faulted = false;
    bool abandoned = false;  // the caller gave up waiting
    bool committed = false;

    // Called by a task right before it makes its result visible (installs a
    // plugin…): false = the caller already gave up, undo instead.
    bool commit() {
      std::lock_guard<std::mutex> lk(m);
      if (abandoned) return false;
      committed = true;
      return true;
    }
  };

  using FaultHandler = void (*)(const Fault&, HWND);
  using Hook = void (*)();

  ~HostThread() {
    // the thread lives as long as the process; never std::terminate at exit
    if (thread_.joinable()) thread_.detach();
  }

  // onFault: a fault in a window procedure run by the loop. From the top of
  // the loop (no plugin code on the stack): onIdle after every message,
  // onRecover after a fault was caught on the thread.
  bool start(FaultHandler onFault, Hook onIdle, Hook onRecover) {
    if (hwnd_) return true;
    if (thread_.joinable()) thread_.join();  // (a previous start that failed: already ended)
    onFault_ = onFault;
    onIdle_ = onIdle;
    onRecover_ = onRecover;
    std::promise<void> ready;
    auto fut = ready.get_future();
    thread_ = std::thread([this, &ready] { run(ready); });
    fut.wait();
    return hwnd_ != nullptr;
  }

  HWND hwnd() const { return hwnd_; }
  DWORD tid() const { return tid_; }
  bool stalled() const { return stalled_.load(); }
  bool onThread() const { return GetCurrentThreadId() == tid_; }
  // (diagnostics) tasks and pings that arrived while plugin code was running
  uint32_t heldTasks() const { return heldTasks_.load(); }
  uint32_t heldPings() const { return heldPings_.load(); }
  // the thread's own DPI awareness (-1 unknown, 0 unaware, 1 system, 2 per monitor)
  int dpiAwareness() const { return dpiAwareness_.load(); }

  // A plugin's own message loop answered lately, with one of its windows on
  // screen (a dialog, a menu…), still there: that window waits for the user
  bool dialogOpen() const {
    const ULONGLONG t = lastPump_.load();
    return t != 0 && GetTickCount64() - t < kPumpFreshMs && pluginWindowShown(tid_);
  }

  // … or one of a plugin's windows on another thread (see otherThreadWindowShown)
  bool waitsForUser() const { return dialogOpen() || otherThreadWindowShown(tid_); }

  // Wakes the thread up (back at the top of its loop, it answers again)
  void wake() {
    if (hwnd_) PostMessageW(hwnd_, WM_OM_PING, 0, 0);
  }

  // Runs f(job) on the host thread; waits at most `ms` (see Wait).
  template <class F>
  Result call(F f, DWORD ms, const Wait* wait = nullptr) {
    auto job = std::make_shared<Job>();
    job->fn = std::move(f);
    if (onThread()) {
      // (no caller runs on the host thread: it would wait for itself)
      job->state = 1;
      const int outer = depth_++;
      bool ok = guarded([&] { job->fn(*job); });
      depth_ = outer;
      return ok ? kDone : kFault;
    }
    if (!hwnd_) return kStopped;
    if (stalled_.load()) return kBusy;
    {
      std::lock_guard<std::mutex> lk(m_);
      q_.push_back(job);
    }
    if (!PostMessageW(hwnd_, WM_OM_TASK, 0, 0)) {
      std::lock_guard<std::mutex> lk(job->m);
      job->state = 3;
      return kStopped;
    }
    const bool patient = wait && wait->patient;
    const ULONGLONG t0 = GetTickCount64();
    ULONGLONG lastTick = t0;
    ULONGLONG since = t0;  // the time-out counts from here (see below)
    bool sawDialog = false;
    std::unique_lock<std::mutex> lk(job->m);
    for (;;) {
      const ULONGLONG waited = GetTickCount64() - since;
      const ULONGLONG left = waited < ms ? ms - waited : 0;
      const DWORD slice =
          static_cast<DWORD>(std::max<ULONGLONG>(1, std::min<ULONGLONG>(kWaitSliceMs, left ? left : kWaitSliceMs)));
      if (job->cv.wait_for(lk, std::chrono::milliseconds(slice), [&] { return job->state == 2; })) break;
      const ULONGLONG now = GetTickCount64();
      const bool running = job->state == 1;
      // (a strict caller never waits for a window)
      const bool dialog = patient && (dialogOpen() || otherThreadWindowShown(tid_));
      // (patient: the time the user spends in a plugin window is not
      // counted, only the plugin's own time before and after it, from when
      // the window was seen gone)
      if (dialog || sawDialog) since = now;
      sawDialog = dialog;
      bool giveUp = now - since >= ms || (patient && now - t0 >= std::max<ULONGLONG>(ms, gTimeouts.dialog));
      if (!giveUp && wait && wait->tick && now - lastTick >= kWaitTickMs) {
        lastTick = now;
        lk.unlock();
        const bool go = wait->tick(dialog, running);
        lk.lock();
        if (job->state == 2) break;
        giveUp = !go;
      }
      if (giveUp) {
        if (job->committed) {
          // past its point of no return: only bookkeeping is left
          job->cv.wait(lk, [&] { return job->state == 2; });
          break;
        }
        if (job->state == 0) job->state = 3;
        job->abandoned = true;
        lk.unlock();
        stalled_ = true;
        // wakes the thread up: back at the top of its loop, it answers
        // again. Posted even with a ping said to be pending (it may have
        // been answered just before stalled_ was set, or lost)
        wake();
        return kTimeout;
      }
      // answered at once from the top of the loop, and from inside plugin
      // code only by a message loop of its own (keeps dialogOpen() fresh)
      ping();
    }
    return job->faulted ? kFault : kDone;
  }

 private:
  static constexpr DWORD kPumpFreshMs = 1500;  // dialogOpen()
  static constexpr DWORD kPingLostMs = 1000;   // ping()

  static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

  // Our message delivered from inside plugin code: its own message loop
  // runs; with one of its windows on screen, that window waits for the user
  void notePump() {
    if (pluginWindowShown()) lastPump_ = GetTickCount64();
  }

  // One ping in the queue at most (a hung thread never floods it). One not
  // answered within kPingLostMs may have been removed without being
  // dispatched (some plugins' loops empty the queue): posted again.
  void ping() {
    const ULONGLONG now = GetTickCount64();
    if (pingPending_.load() && now - pingAt_.load() < kPingLostMs) return;
    pingAt_ = now;
    pingPending_ = true;
    if (!PostMessageW(hwnd_, WM_OM_PING, 0, 0)) pingPending_ = false;
  }

  // Back to the thread's own DPI awareness (plugin code changed it, or a
  // fault skipped a DpiScope destructor)
  void resetDpi() {
    if (dpiCtx_ && dpiApi().setThreadCtx) dpiApi().setThreadCtx(dpiCtx_);
  }

  // Runs the queued tasks. Called from inside plugin code (its own message
  // loop) it does nothing: the tasks then run once that code has returned,
  // from the task loop below or from the top of the message loop.
  void drain() {
    if (depth_ > 0) {
      heldTasks_++;
      return;
    }
    for (;;) {
      std::shared_ptr<Job> job;
      {
        std::lock_guard<std::mutex> lk(m_);
        if (q_.empty()) return;
        job = q_.front();
        q_.pop_front();
      }
      {
        std::lock_guard<std::mutex> lk(job->m);
        if (job->state == 3) continue;
        job->state = 1;
      }
      depth_ = 1;
      bool ok = guarded([&] { job->fn(*job); });
      depth_ = 0;
      lastPump_ = 0;  // (out of plugin code: no dialog of it is open)
      resetDpi();
      {
        std::lock_guard<std::mutex> lk(job->m);
        job->faulted = !ok;
        job->state = 2;
      }
      job->cv.notify_all();
      // out of plugin code: what it held back, and the host answers again
      // (a ping that plugin's loop removed unanswered is posted again)
      flushEvents();
      stalled_ = false;
      pingPending_ = false;
    }
  }

  // A plugin event for a slot: handled now from the top of the loop, held
  // back while plugin code runs (it may be that slot's plugin)
  void event(UINT msg, WPARAM slot) {
    const unsigned kind = msg - WM_OM_CRASHED;
    if (kind >= kEventKinds || slot >= 32) return;
    if (depth_ > 0) {
      events_[kind] |= 1u << slot;
      notePump();
      return;
    }
    depth_ = 1;
    onHostEvent(msg, static_cast<int>(slot));
    depth_ = 0;
  }

  void flushEvents() {
    // (a few rounds at most: handling an event can raise another one)
    for (int round = 0; round < 4 && depth_ == 0; round++) {
      bool any = false;
      for (unsigned kind = 0; kind < kEventKinds; kind++) {
        uint32_t bits = events_[kind];
        events_[kind] = 0;
        for (unsigned i = 0; bits; i++, bits >>= 1) {
          if (!(bits & 1)) continue;
          any = true;
          event(WM_OM_CRASHED + kind, i);
        }
      }
      if (!any) return;
    }
  }

  void run(std::promise<void>& ready) {
    tid_ = GetCurrentThreadId();
    if (dpiApi().threadCtx) {
      dpiCtx_ = dpiApi().threadCtx();
      if (dpiApi().awareness) dpiAwareness_ = static_cast<int>(dpiApi().awareness(dpiCtx_));
    }
    OleInitialize(nullptr);  // some plugin editors use drag & drop / COM
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"OpenMixVstHostTasks";
    RegisterClassW(&wc);
    hwnd_ = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (hwnd_) SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    ready.set_value();
    if (!hwnd_) return;
    // Plugin editors run their window procedures from this loop: a fault in
    // one of them disables that plugin instead of killing the renderer. The
    // loop never ends (a WM_QUIT posted by a plugin is ignored): the thread
    // lives as long as the process.
    for (;;) {
      MSG msg{};
      BOOL got = 0;
      Fault fault;
      bool ok = guarded(
          [&] {
            // Plugin code may run in here: messages sent by other threads
            // are delivered inside GetMessageW, and every window but ours
            // belongs to a plugin (a thread timer too: hwnd = null). Only
            // our own messages are handled outside plugin code.
            depth_ = 1;
            got = GetMessageW(&msg, nullptr, 0, 0);
            if (got > 0) {
              if (msg.hwnd == hwnd_) depth_ = 0;
              TranslateMessage(&msg);
              DispatchMessageW(&msg);
            }
          },
          &fault);
      depth_ = 0;
      lastPump_ = 0;
      resetDpi();
      if (!ok && onFault_) {
        depth_ = 1;
        guarded([&] { onFault_(fault, msg.hwnd); });
        depth_ = 0;
        resetDpi();
      }
      if (got < 0) Sleep(1);
      // back at the top: what plugin code held back meanwhile
      guarded([&] { flushEvents(); });
      depth_ = 0;
      if (onIdle_) {
        depth_ = 1;  // (it may call plugins)
        guarded([&] { onIdle_(); });
        depth_ = 0;
        lastPump_ = 0;
        resetDpi();
      }
      guarded([&] { drain(); });
      depth_ = 0;
      if (tFaultCaught && onRecover_) {
        // a fault was caught on this thread: the modal loops it went
        // through are unwound by now
        tFaultCaught = false;
        guarded([&] { onRecover_(); });
        tFaultCaught = false;
      }
      stalled_ = false;
      pingPending_ = false;  // (see drain)
    }
  }

  std::thread thread_;
  DWORD tid_ = 0;
  HWND hwnd_ = nullptr;
  std::mutex m_;
  std::deque<std::shared_ptr<Job>> q_;
  std::atomic<bool> stalled_{false};
  std::atomic<bool> pingPending_{false};
  std::atomic<ULONGLONG> pingAt_{0};    // when the pending ping was posted
  std::atomic<ULONGLONG> lastPump_{0};  // a plugin's loop answered, a window of it shown (dialogOpen)
  FaultHandler onFault_ = nullptr;
  Hook onIdle_ = nullptr;
  Hook onRecover_ = nullptr;
  // host thread only: plugin code on the stack (0 = top of the loop), and
  // the events held back meanwhile (one bit per slot and kind)
  int depth_ = 0;
  uint32_t events_[kEventKinds] = {};
  DPI_AWARENESS_CONTEXT dpiCtx_ = nullptr;
  std::atomic<int> dpiAwareness_{-1};
  std::atomic<uint32_t> heldTasks_{0};
  std::atomic<uint32_t> heldPings_{0};
};

HostThread gHost;

// ---------------------------------------------------------------------------
// Parameter edits from the plugin's editor → audio thread
// ---------------------------------------------------------------------------
class ComponentHandler : public IComponentHandler {
 public:
  ParameterChangeTransfer* transfer = nullptr;
  int slot = -1;

  tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
  tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
    if (transfer) transfer->addChange(id, v, 0);
    return kResultOk;
  }
  tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
  tresult PLUGIN_API restartComponent(int32 flags) override {
    // read the new latency later, from the host thread
    if ((flags & kLatencyChanged) && gHost.hwnd()) PostMessageW(gHost.hwnd(), WM_OM_LATENCY, slot, 0);
    return kResultOk;
  }
  tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
    if (FUnknownPrivate::iidEqual(iid, IComponentHandler::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
      *obj = static_cast<IComponentHandler*>(this);
      return kResultOk;
    }
    *obj = nullptr;
    return kNoInterface;
  }
  uint32 PLUGIN_API addRef() override { return 1; }
  uint32 PLUGIN_API release() override { return 1; }
};

// Editor window frame: lets the plugin resize its own window. VST3 sizing
// contract: the host resizes the window, then calls onSize in the same call.
class PlugFrame : public IPlugFrame {
 public:
  HWND hwnd = nullptr;
  bool resizing = false;  // inside resizeView: WM_SIZE leaves onSize to it
  bool resized = false;   // set by every resizeView (see WM_DPICHANGED)

  tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override {
    if (!hwnd || !r || r->getWidth() <= 0 || r->getHeight() <= 0) return kInvalidArgument;
    resized = true;
    if (resizing) {
      // asked again from inside onSize: the outer call applies it
      pending_ = *r;
      hasPending_ = true;
      return kResultTrue;
    }
    resizing = true;
    ViewRect want = *r;
    for (int round = 0; round < 4; round++) {
      {
        DpiScope dpi(hwnd);  // (a DPI-unaware editor: in its own units)
        SIZE sz = frameSizeFor(hwnd, std::min<int32>(want.getWidth(), 16384), std::min<int32>(want.getHeight(), 16384));
        SetWindowPos(hwnd, nullptr, 0, 0, sz.cx, sz.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      }
      hasPending_ = false;
      if (view) view->onSize(&want);
      if (!hasPending_) break;
      want = pending_;
    }
    resizing = false;
    return kResultTrue;
  }
  tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
    if (FUnknownPrivate::iidEqual(iid, IPlugFrame::iid) || FUnknownPrivate::iidEqual(iid, FUnknown::iid)) {
      *obj = static_cast<IPlugFrame*>(this);
      return kResultOk;
    }
    *obj = nullptr;
    return kNoInterface;
  }
  uint32 PLUGIN_API addRef() override { return 1; }
  uint32 PLUGIN_API release() override { return 1; }

 private:
  ViewRect pending_;
  bool hasPending_ = false;
};

// The host as plugins see it (some show its name, or check it)
class OpenMixHostApplication : public HostApplication {
 public:
  tresult PLUGIN_API getName(String128 name) override {
    static const char16 kName[] = u"OpenMix";
    std::memcpy(name, kName, sizeof(kName));
    return kResultTrue;
  }
};

// ---------------------------------------------------------------------------
// One loaded plugin. Created and destroyed on the host thread; the audio
// thread only uses it while its slot is active. A crashed or hung plugin's
// Inst is never freed (the plugin may still hold pointers into it).
// ---------------------------------------------------------------------------
struct Inst {
  VST3::Hosting::Module::Ptr module;
  IPtr<PlugProvider> provider;
  IPtr<IComponent> component;
  IPtr<IAudioProcessor> processor;
  IPtr<IEditController> controller;
  HostProcessData data;
  ParameterChanges inChanges;
  ParameterChangeTransfer transfer;
  ComponentHandler handler;
  ProcessContext context{};
  int32 inCh = 2, outCh = 2;
  int32 latency = 0;
  bool processing = false;  // setActive(true) + setProcessing(true) done
  HMODULE hmod = nullptr;   // the plugin's code (to attribute faults and windows)
  HMODULE dll = nullptr;    // the DLL its factory came from (the same one, but for shell plugins)
  std::string name;
  std::string path;         // its file (where its editor was last placed)

  // editor (host thread)
  IPtr<IPlugView> view;
  IPtr<IPlugViewContentScaleSupport> scale;  // set when the view scales itself
  PlugFrame frame;
  HWND editor = nullptr;
  HWND lastFocus = nullptr;  // the plugin's window that had the keyboard
  bool focusing = false;     // passing the keyboard on to it (WM_SETFOCUS)
  bool resizable = false;    // the user may resize it (IPlugView::canResize)
};

// ---------------------------------------------------------------------------
// One insert slot (one per deck)
// ---------------------------------------------------------------------------
struct Slot {
  int index = 0;

  // control state: short critical sections only, never across plugin calls
  std::mutex ctl;
  uint64_t owner = 0;    // JS environment (page worker) using the slot
  int busy = 0;          // operations that keep the slot inactive meanwhile
  Inst* inst = nullptr;  // swapped only while the audio thread is out of it
  uint32_t gen = 0;      // bumped whenever inst changes
  // its plugin is unloaded as soon as the host answers again: the page that
  // used it went away while the host was busy (a plugin window waited for
  // the user). Never active meanwhile; cleared when inst changes.
  std::atomic<bool> releaseLater{false};
  std::atomic<bool> loaded{false};
  std::atomic<bool> crashed{false};  // a fault was caught: never call it again
  std::atomic<bool> hung{false};     // process() did not return: unusable
  std::atomic<bool> editorOpen{false};
  std::atomic<int32_t> latency{0};
  std::atomic<bool> latencyChanged{false};

  // audio thread handshake
  std::atomic<bool> active{false};      // the audio thread may run the plugin
  std::atomic<bool> inProcess{false};   // the audio thread is inside the slot
  std::atomic<int64_t> processSince{0}; // QPC ticks when process() started (0 = not in it)

  // shared ring: pointer swaps and block copies only (the audio thread
  // never holds it while the plugin runs)
  std::mutex ring;
  volatile int32_t* hdr = nullptr;
  float* inRing = nullptr;
  float* outRing = nullptr;
  int32_t frames = 128, blocks = 0;
  uint32_t processed = 0;
  uint32_t ringGen = 0;
  napi_ref ringRef = nullptr;  // keeps the SharedArrayBuffer alive
  uint64_t ringEnv = 0;        // environment that created ringRef

  // where the editor was closed last: it opens there again for the same
  // plugin (host thread)
  POINT editorPos{};
  bool editorPosValid = false;
  std::string editorPath;
  HWND closeReq = nullptr;  // editor window closed by the user (WM_OM_CLOSE)
};

HANDLE gWake = nullptr;  // auto-reset: a slot became active
std::thread gAudio;
std::atomic<bool> gRunning{false};
bool gStarted = false;   // host + audio threads running (guarded by gLifecycle)
std::mutex gLifecycle;   // init / shutdown / environment teardown
double gSampleRate = 48000;
int32 gBlock = 128;
Slot gSlots[MAX_SLOTS];
struct SlotIndexInit {
  SlotIndexInit() {
    for (int i = 0; i < MAX_SLOTS; i++) gSlots[i].index = i;
  }
} gSlotIndexInit;
IPtr<HostApplication> gHostApp;
LARGE_INTEGER gQpcFreq{};
std::atomic<HWND> gOwner{nullptr};          // OpenMix's window (init, openEditor)
std::atomic<bool> gReleasePending{false};   // a slot has releaseLater set

// diagnostics (debugInfo())
std::atomic<uint64_t> gAudioWakeups{0};
std::atomic<uint32_t> gEnvCleanups{0};
std::atomic<uint32_t> gOrphansFreed{0};
std::atomic<uint32_t> gAbandonedCount{0};
std::atomic<uint32_t> gReleasedLater{0};
std::atomic<uint32_t> gRecoveries{0};
std::atomic<uint32_t> gWindowsClosed{0};

struct AudioThreadHolder {
  ~AudioThreadHolder() {
    if (gAudio.joinable()) gAudio.detach();
  }
} gAudioHolder;

// JS environments (one per page worker that loaded this module)
struct EnvData {
  uint64_t id = 0;
  bool inited = false;
};
std::mutex gEnvLock;
std::set<uint64_t> gLiveEnvs;
std::atomic<uint64_t> gNextEnvId{1};

bool envAlive(uint64_t id) {
  std::lock_guard<std::mutex> lk(gEnvLock);
  return gLiveEnvs.count(id) != 0;
}

// Caller holds s.ctl. The audio thread may run the slot only when a healthy
// plugin is loaded, a ring is attached and no operation is in progress
// (never a plugin left behind by a page that went away: releaseLater).
void refreshActive(Slot& s) {
  bool attached;
  {
    std::lock_guard<std::mutex> rl(s.ring);
    attached = s.hdr != nullptr;
  }
  bool on = s.inst && s.inst->processing && attached && !s.crashed && !s.hung && s.busy == 0 && !s.releaseLater;
  s.active.store(on);
  if (on && gWake) SetEvent(gWake);
}

// Keeps the audio thread out of the slot's plugin. false = process() did
// not return in time (the slot is then marked hung).
bool beginOp(Slot& s) {
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    s.busy++;
    s.active.store(false);
  }
  ULONGLONG t0 = GetTickCount64();
  while (s.inProcess.load()) {
    if (GetTickCount64() - t0 > gTimeouts.quiesce) {
      s.hung = true;
      return false;
    }
    Sleep(1);
  }
  return true;
}

void endOp(Slot& s) {
  std::lock_guard<std::mutex> lk(s.ctl);
  s.busy--;
  refreshActive(s);
}

bool stuckInProcess(const Slot& s) {
  int64_t since = s.processSince.load();
  if (!since || !gQpcFreq.QuadPart) return false;
  LARGE_INTEGER now;
  QueryPerformanceCounter(&now);
  return (now.QuadPart - since) > 2 * gQpcFreq.QuadPart;
}

// ---------------------------------------------------------------------------
// Audio thread
// ---------------------------------------------------------------------------
int safeProcess(IAudioProcessor* p, ProcessData* d) {
  __try {
    return p->process(*d) == kResultOk ? 1 : 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return -1;
  }
}

// ring → plugin input bus (stereo; a mono bus gets the average)
void copyIn(Slot& s, Inst& in, int idx) {
  const int32_t F = s.frames;
  const float* src = s.inRing + static_cast<size_t>(idx) * 2 * F;
  if (in.inCh >= 2) {
    auto& ins = in.data.inputs[0];
    std::memcpy(ins.channelBuffers32[0], src, F * sizeof(float));
    std::memcpy(ins.channelBuffers32[1], src + F, F * sizeof(float));
    for (int32 c = 2; c < in.inCh; c++) std::memset(ins.channelBuffers32[c], 0, F * sizeof(float));
  } else if (in.inCh == 1) {
    auto& ins = in.data.inputs[0];
    for (int32_t i = 0; i < F; i++) ins.channelBuffers32[0][i] = 0.5f * (src[i] + src[F + i]);
  }
}

// plugin output bus → ring (the dry block after a fault)
void copyOut(Slot& s, Inst& in, int idx, bool dry) {
  const int32_t F = s.frames;
  float* out = s.outRing + static_cast<size_t>(idx) * 2 * F;
  if (dry) {
    std::memcpy(out, s.inRing + static_cast<size_t>(idx) * 2 * F, 2 * F * sizeof(float));
    return;
  }
  auto& outs = in.data.outputs[0];
  if (in.outCh >= 2) {
    std::memcpy(out, outs.channelBuffers32[0], F * sizeof(float));
    std::memcpy(out + F, outs.channelBuffers32[1], F * sizeof(float));
  } else if (in.outCh == 1) {
    std::memcpy(out, outs.channelBuffers32[0], F * sizeof(float));
    std::memcpy(out + F, outs.channelBuffers32[0], F * sizeof(float));
  }
}

int runPlugin(Slot& s, Inst& in, float bpm) {
  // tempo of the deck for tempo-synced effects (delays, LFOs…)
  in.context.sampleRate = gSampleRate;
  in.context.state = ProcessContext::kPlaying | ProcessContext::kSystemTimeValid;
  if (bpm > 20.f && bpm < 400.f) {
    in.context.state |= ProcessContext::kTempoValid | ProcessContext::kTimeSigValid | ProcessContext::kProjectTimeMusicValid;
    in.context.tempo = bpm;
    in.context.timeSigNumerator = 4;
    in.context.timeSigDenominator = 4;
    in.context.projectTimeMusic = static_cast<double>(in.context.projectTimeSamples) / gSampleRate * bpm / 60.0;
  }
  in.inChanges.clearQueue();
  in.transfer.transferChangesTo(in.inChanges);
  in.data.numSamples = s.frames;
  LARGE_INTEGER t;
  QueryPerformanceCounter(&t);
  s.processSince.store(t.QuadPart ? t.QuadPart : 1);
  int r = safeProcess(in.processor, &in.data);
  s.processSince.store(0);
  in.context.projectTimeSamples += s.frames;
  return r;
}

bool serviceSlot(Slot& s) {
  // handshake with beginOp(): inProcess first, then re-check active
  s.inProcess.store(true);
  if (!s.active.load()) {
    s.inProcess.store(false);
    return false;
  }
  Inst* in = s.inst;
  bool did = false;
  for (int n = 0; n < 64; n++) {
    int idx;
    uint32_t gen;
    float bpm;
    {
      std::unique_lock<std::mutex> rl(s.ring, std::try_to_lock);
      if (!rl.owns_lock() || !s.hdr) break;
      int32_t written = loadAcq(&s.hdr[H_IN]);
      // way behind (stalled plugin, sleep…): skip to the present
      if (static_cast<int32_t>(written - static_cast<int32_t>(s.processed)) > s.blocks - 2)
        s.processed = static_cast<uint32_t>(written) - 1;
      if (static_cast<int32_t>(written - static_cast<int32_t>(s.processed)) <= 0) break;
      idx = static_cast<int>(s.processed % static_cast<uint32_t>(s.blocks));
      gen = s.ringGen;
      copyIn(s, *in, idx);
      std::memcpy(&bpm, const_cast<int32_t*>(&s.hdr[H_BPM]), sizeof(float));
    }
    int r = runPlugin(s, *in, bpm);
    {
      std::lock_guard<std::mutex> rl(s.ring);
      if (s.hdr && s.ringGen == gen) {
        copyOut(s, *in, idx, r < 0);
        s.processed++;
        storeRel(&s.hdr[H_OUT], static_cast<int32_t>(s.processed));
      }
    }
    did = true;
    if (r < 0) {
      // the plugin faulted: never call it again (the worklet plays dry)
      s.crashed = true;
      s.active = false;
      if (gHost.hwnd()) PostMessageW(gHost.hwnd(), WM_OM_CRASHED, s.index, 0);
      break;
    }
    if (!s.active.load()) break;
  }
  s.inProcess.store(false);
  return did;
}

void audioLoop() {
  DWORD taskIndex = 0;
  HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
  if (!mmcss) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!timer) timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
  while (gRunning) {
    gAudioWakeups.fetch_add(1, std::memory_order_relaxed);
    bool did = false, any = false;
    for (auto& s : gSlots) {
      if (!s.active.load()) continue;
      any = true;
      did |= serviceSlot(s);
    }
    if (did) continue;
    if (any) {
      LARGE_INTEGER due;
      due.QuadPart = -5000;  // 0.5 ms (100 ns units, relative)
      SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
      WaitForSingleObject(timer, 5);
    } else {
      // nothing to process: sleep until a slot becomes active (no wake-ups,
      // so laptops can reach deep idle states)
      WaitForSingleObject(gWake, 1000);
    }
  }
  CloseHandle(timer);
  if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
}

// ---------------------------------------------------------------------------
// Plugin lifecycle (host thread only)
// ---------------------------------------------------------------------------
std::vector<Inst*> gAbandoned;  // crashed plugins, kept as they are

// A crashed plugin: none of its code is called again (no release, no
// terminate, no FreeLibrary). Only its editor window is destroyed, so its UI
// stops receiving messages.
void abandonEditor(Slot& s, Inst* in) {
  if (!in) return;
  in->view.take();  // never released
  in->scale.take();
  in->frame.hwnd = nullptr;
  in->lastFocus = nullptr;
  HWND h = in->editor;
  in->editor = nullptr;
  s.editorOpen = false;
  if (h) {
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    guarded([&] { DestroyWindow(h); });
  }
}

void abandonInst(Slot& s, Inst* in) {
  if (!in) return;
  abandonEditor(s, in);
  in->processor.take();
  in->controller.take();
  in->component.take();
  in->provider.take();
  new VST3::Hosting::Module::Ptr(std::move(in->module));  // keeps the DLL loaded
  gAbandoned.push_back(in);
  gAbandonedCount++;
}

void markCrashed(Slot& s) {
  std::lock_guard<std::mutex> lk(s.ctl);
  s.crashed = true;
  refreshActive(s);
}

// Closes a plugin's editor; false = the plugin faulted while doing so (the
// editor is then abandoned)
bool closeEditorOf(Slot& s, Inst* in, bool crashed) {
  if (!in || (!in->editor && !in->view)) return true;
  if (crashed) {
    abandonEditor(s, in);
    return true;
  }
  // its place, for the next time it opens (not while minimized)
  RECT wr;
  if (in->editor && !IsIconic(in->editor) && GetWindowRect(in->editor, &wr)) {
    s.editorPos = {wr.left, wr.top};
    s.editorPosValid = true;
    s.editorPath = in->path;
  }
  bool ok = guarded([&] {
    in->scale = nullptr;
    if (in->view) {
      in->view->setFrame(nullptr);
      in->view->removed();
      in->view = nullptr;
    }
  });
  if (!ok) {
    abandonEditor(s, in);
    return false;
  }
  HWND h = in->editor;
  in->editor = nullptr;
  in->frame.hwnd = nullptr;
  in->lastFocus = nullptr;
  s.editorOpen = false;
  if (h) {
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    guarded([&] { DestroyWindow(h); });
  }
  return true;
}

// Closes the editor of the slot's current plugin
void closeEditorOnHost(Slot& s) {
  Inst* in = s.inst;
  if (in && !closeEditorOf(s, in, s.crashed.load())) markCrashed(s);
}

// Unloads a healthy plugin (already taken out of its slot); every plugin
// call is guarded. If one faults, what is left of the plugin is abandoned.
void destroyInst(Slot& s, Inst* in) {
  if (!in) return;
  if (!closeEditorOf(s, in, false)) {
    abandonInst(s, in);
    return;
  }
  bool ok = guarded([&] {
    if (in->processing) {
      in->processor->setProcessing(false);
      in->component->setActive(false);
      in->processing = false;
    }
  });
  if (!ok) {
    abandonInst(s, in);
    return;
  }
  in->data.unprepare();
  ok = guarded([&] {
    if (in->controller) in->controller->setComponentHandler(nullptr);
    in->processor = nullptr;
    in->controller = nullptr;
    in->component = nullptr;
    in->provider = nullptr;  // terminates and disconnects component/controller
    in->module = nullptr;    // (the DLL stays loaded: see CachedModule)
  });
  if (!ok) {
    abandonInst(s, in);
    return;
  }
  delete in;
}

// Takes the plugin out of the slot. "" = done (or nothing loaded),
// "hung" = its process() did not return and it cannot be touched.
std::string unloadOnHost(Slot& s) {
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    if (!s.inst) return "";
    if (s.hung) return "hung";
  }
  if (!beginOp(s)) {
    endOp(s);
    return "hung";
  }
  Inst* in;
  bool crashed;
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    in = s.inst;
    crashed = s.crashed.load();
    s.inst = nullptr;
    s.gen++;
    s.releaseLater = false;
    s.loaded = false;
    s.latency = 0;
    s.crashed = false;  // the next plugin starts clean
  }
  endOp(s);
  if (crashed) abandonInst(s, in);
  else destroyInst(s, in);
  return "";
}

std::string normalizeUid(const std::string& u) {
  std::string out;
  for (char c : u) {
    if (std::isxdigit(static_cast<unsigned char>(c))) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
  }
  return out;
}

// A plugin's DLL: the file itself (VST 3.0 layout) or, in a bundle,
// Contents/x86_64-win/<name>.vst3. Handing the SDK's loader the DLL itself
// also spares it the bundle path, which it would mis-convert when a folder
// name is not plain ASCII (a user folder such as C:\Users\Hélène\…).
std::string pluginDll(const std::string& path) {
  try {
    const std::filesystem::path p = std::filesystem::u8path(path);
    std::error_code ec;
    if (!std::filesystem::is_directory(p, ec)) return path;
    const std::filesystem::path dll = p / "Contents" / "x86_64-win" / p.filename();
    if (!std::filesystem::is_regular_file(dll, ec)) return path;  // (the SDK says what is missing)
    return dll.u8string();
  } catch (...) {
    return path;
  }
}

// Loads a plugin's DLL with its own folder in the DLL search path, so the
// libraries it ships next to itself are found (LoadLibraryW, which the SDK
// uses, does not look there). Returns that extra reference, to free once
// the SDK has loaded the module, or nullptr. Runs plugin code (DllMain).
HMODULE preloadDll(const std::string& dll) {
  std::wstring w;
  try {
    // (backslashes: with forward ones the DLL's folder is not searched)
    w = std::filesystem::u8path(dll).lexically_normal().wstring();
  } catch (...) {
    return nullptr;
  }
  HMODULE m = LoadLibraryExW(w.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
  if (!m) m = LoadLibraryExW(w.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  return m;
}

// The SDK's module loader, after preloadDll
VST3::Hosting::Module::Ptr loadModule(const std::string& path, std::string& err) {
  const std::string dll = pluginDll(path);
  HMODULE pre = preloadDll(dll);
  auto module = VST3::Hosting::Module::create(dll, err);
  if (pre) FreeLibrary(pre);  // (the SDK's own reference keeps it loaded)
  return module;
}

// An audio effect of a plugin file, as a scan lists it
struct Found {
  std::string path, name, vendor, uid, subCategories;
};

// Plugin modules stay loaded once an insert was made from them, until
// OpenMix closes (a reload is then instant). Many plugins leave window
// classes, timers or threads behind when their DLL is unloaded: the next
// DLL mapped at that address would run into code that is gone, and the
// renderer is then ended by Control Flow Guard, which no fault handler can
// catch. Keyed by DLL path; never emptied (nor destroyed at exit).
struct CachedModule {
  VST3::Hosting::Module::Ptr module;
  std::vector<Found> classes;  // its audio effects (a scan then loads nothing)
};
std::mutex gModulesLock;

std::map<std::wstring, CachedModule>& loadedModules() {
  static auto* modules = new std::map<std::wstring, CachedModule>();
  return *modules;
}

std::wstring moduleKey(const std::string& path) {
  std::wstring k;
  try {
    k = std::filesystem::u8path(pluginDll(path)).lexically_normal().wstring();
  } catch (...) {
    k.assign(path.begin(), path.end());
  }
  if (!k.empty()) CharLowerBuffW(k.data(), static_cast<DWORD>(k.size()));
  return k;
}

// Creates and starts the plugin (runs under SEH). "" = ready.
std::string createInst(Inst& in, const std::string& path, const std::string& uid) {
  std::string err;
  const std::wstring key = moduleKey(path);
  {
    std::lock_guard<std::mutex> lk(gModulesLock);
    auto it = loadedModules().find(key);
    if (it != loadedModules().end()) in.module = it->second.module;
  }
  if (!in.module) {
    auto module = loadModule(path, err);
    if (!module) return err.empty() ? "cannot load module" : err;
    std::vector<Found> classes;
    for (auto& ci : module->getFactory().classInfos()) {
      if (ci.category() == kVstAudioEffectClass)
        classes.push_back({path, ci.name(), ci.vendor(), ci.ID().toString(), ci.subCategoriesString()});
    }
    std::lock_guard<std::mutex> lk(gModulesLock);
    loadedModules()[key] = {module, std::move(classes)};
    in.module = module;
  }
  auto factory = in.module->getFactory();
  // its DLL, known before its plugin code runs (a crash in initialize():
  // see recoverWindows), from the factory's code
  if (factory.get()) in.dll = in.hmod = moduleOf(*reinterpret_cast<void* const*>(factory.get().get()));
  VST3::Hosting::ClassInfo chosen;
  bool found = false;
  const std::string want = normalizeUid(uid);
  for (auto& ci : factory.classInfos()) {
    if (ci.category() != kVstAudioEffectClass) continue;
    if (want.empty() || normalizeUid(ci.ID().toString()) == want) {
      chosen = ci;
      found = true;
      break;
    }
  }
  if (!found) return "no audio effect in this plugin";
  in.provider = owned(new PlugProvider(factory, chosen, true));
  if (!in.provider->initialize()) return "plugin failed to initialize";
  in.component = in.provider->getComponentPtr();
  in.controller = in.provider->getControllerPtr();
  FUnknownPtr<IAudioProcessor> processor(in.component);
  if (!in.component || !processor) return "not an audio processor";
  in.processor = processor;
  // (the component's own code: another DLL than the factory's for shell plugins)
  if (HMODULE m = moduleOf(*reinterpret_cast<void* const*>(in.component.get()))) in.hmod = m;

  // stereo in, stereo out (main buses only; side-chains stay off)
  int32 nIn = in.component->getBusCount(kAudio, kInput);
  int32 nOut = in.component->getBusCount(kAudio, kOutput);
  if (nOut < 1) return "plugin has no audio output";
  std::vector<SpeakerArrangement> inArr(nIn, SpeakerArr::kStereo), outArr(nOut, SpeakerArr::kStereo);
  in.processor->setBusArrangements(nIn ? inArr.data() : nullptr, nIn, outArr.data(), nOut);
  for (int32 i = 0; i < nIn; i++) in.component->activateBus(kAudio, kInput, i, i == 0);
  for (int32 i = 0; i < nOut; i++) in.component->activateBus(kAudio, kOutput, i, i == 0);
  BusInfo bi{};
  in.inCh = (nIn && in.component->getBusInfo(kAudio, kInput, 0, bi) == kResultOk) ? bi.channelCount : 0;
  in.outCh = in.component->getBusInfo(kAudio, kOutput, 0, bi) == kResultOk ? bi.channelCount : 2;

  ProcessSetup setup{kRealtime, kSample32, gBlock, gSampleRate};
  if (in.processor->setupProcessing(setup) != kResultOk) return "plugin refused the sample rate / block size";
  if (in.controller) {
    in.handler.transfer = &in.transfer;
    in.controller->setComponentHandler(&in.handler);
  }
  int32 nParams = in.controller ? in.controller->getParameterCount() : 0;
  in.transfer.setMaxParameters(std::max<int32>(nParams, 16));
  in.inChanges.setMaxParameters(std::max<int32>(nParams, 16));
  in.data.prepare(*in.component, gBlock, kSample32);
  in.data.inputParameterChanges = &in.inChanges;
  in.data.processContext = &in.context;
  in.context = ProcessContext{};
  in.name = chosen.name();
  in.component->setActive(true);
  in.processor->setProcessing(true);
  in.processing = true;
  in.latency = static_cast<int32>(in.processor->getLatencySamples());
  return "";
}

struct LoadResult {
  bool ok = false;
  std::string error, code, name;
  int32 latency = 0, inputs = 0, outputs = 0;
};

LoadResult loadFail(const std::string& error, const char* code) {
  LoadResult r;
  r.error = error;
  r.code = code;
  return r;
}

LoadResult loadOnHost(Slot& s, const std::string& path, const std::string& uid, HostThread::Job& job) {
  if (unloadOnHost(s) == "hung" || s.hung)
    return loadFail("the previous plugin on this deck is not responding: restart OpenMix", "hung");
  Inst* in = new Inst();
  in->handler.slot = s.index;
  in->path = path;
  std::string err;
  if (!guarded([&] { err = createInst(*in, path, uid); })) {
    abandonInst(s, in);
    return loadFail("the plugin crashed while loading", "crashed");
  }
  if (!err.empty()) {
    destroyInst(s, in);
    return loadFail(err, "load_failed");
  }
  // the caller gave up (time-out): undo instead of installing it
  if (!job.commit()) {
    destroyInst(s, in);
    return loadFail("the plugin is not responding", "timeout");
  }
  LoadResult r;
  r.ok = true;
  r.name = in->name;
  r.latency = in->latency;
  r.inputs = in->inCh;
  r.outputs = in->outCh;
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    s.inst = in;
    s.gen++;
    s.releaseLater = false;
    s.crashed = false;
    s.loaded = true;
    s.latency = in->latency;
    s.latencyChanged = false;
    refreshActive(s);
  }
  return r;
}

// ---------------------------------------------------------------------------
// Editor window (host thread)
// ---------------------------------------------------------------------------
// A fault in plugin code called from an editor's window procedure: the
// plugin is switched off, and its editor is torn down from the top of the
// host loop (not from inside its own window procedure)
void editorFault(Slot& s) {
  markCrashed(s);
  if (gHost.hwnd()) PostMessageW(gHost.hwnd(), WM_OM_CRASHED, s.index, 0);
}

// A key for IPlugView::onKeyDown / onKeyUp: VST3 key code, or the character
// it types (without Ctrl / Alt), and the modifiers
struct VstKey {
  char16 ch = 0;
  int16 code = 0;
  int16 mods = 0;
};

bool vstKey(WPARAM vk, LPARAM lp, VstKey& k) {
  static const struct {
    UINT vk;
    int16 code;
  } kMap[] = {{VK_BACK, KEY_BACK}, {VK_TAB, KEY_TAB}, {VK_CLEAR, KEY_CLEAR}, {VK_PAUSE, KEY_PAUSE},
              {VK_ESCAPE, KEY_ESCAPE}, {VK_SPACE, KEY_SPACE}, {VK_PRIOR, KEY_PAGEUP}, {VK_NEXT, KEY_PAGEDOWN},
              {VK_END, KEY_END}, {VK_HOME, KEY_HOME}, {VK_LEFT, KEY_LEFT}, {VK_UP, KEY_UP},
              {VK_RIGHT, KEY_RIGHT}, {VK_DOWN, KEY_DOWN}, {VK_SELECT, KEY_SELECT}, {VK_PRINT, KEY_PRINT},
              {VK_SNAPSHOT, KEY_SNAPSHOT}, {VK_INSERT, KEY_INSERT}, {VK_DELETE, KEY_DELETE}, {VK_HELP, KEY_HELP},
              {VK_MULTIPLY, KEY_MULTIPLY}, {VK_ADD, KEY_ADD}, {VK_SEPARATOR, KEY_SEPARATOR},
              {VK_SUBTRACT, KEY_SUBTRACT}, {VK_DECIMAL, KEY_DECIMAL}, {VK_DIVIDE, KEY_DIVIDE},
              {VK_NUMLOCK, KEY_NUMLOCK}, {VK_SCROLL, KEY_SCROLL}, {VK_SHIFT, KEY_SHIFT},
              {VK_CONTROL, KEY_CONTROL}, {VK_MENU, KEY_ALT}, {VK_APPS, KEY_CONTEXTMENU},
              {VK_MEDIA_PLAY_PAUSE, KEY_MEDIA_PLAY}, {VK_MEDIA_STOP, KEY_MEDIA_STOP},
              {VK_MEDIA_PREV_TRACK, KEY_MEDIA_PREV}, {VK_MEDIA_NEXT_TRACK, KEY_MEDIA_NEXT},
              {VK_VOLUME_UP, KEY_VOLUME_UP}, {VK_VOLUME_DOWN, KEY_VOLUME_DOWN},
              {VK_LWIN, KEY_SUPER}, {VK_RWIN, KEY_SUPER}};
  k = VstKey{};
  if (GetKeyState(VK_SHIFT) < 0) k.mods |= kShiftKey;
  if (GetKeyState(VK_MENU) < 0) k.mods |= kAlternateKey;
  if (GetKeyState(VK_CONTROL) < 0) k.mods |= kCommandKey;
  if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) k.mods |= kControlKey;
  if (vk == VK_RETURN) {
    k.code = (lp & (1 << 24)) ? KEY_ENTER : KEY_RETURN;  // (extended: the keypad's)
    return true;
  }
  if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) k.code = static_cast<int16>(KEY_NUMPAD0 + (vk - VK_NUMPAD0));
  else if (vk >= VK_F1 && vk <= VK_F12) k.code = static_cast<int16>(KEY_F1 + (vk - VK_F1));
  else if (vk >= VK_F13 && vk <= VK_F24) k.code = static_cast<int16>(KEY_F13 + (vk - VK_F13));
  for (const auto& m : kMap) {
    if (k.code || m.vk != vk) continue;
    k.code = m.code;
    if (vk == VK_SPACE) k.ch = u' ';
  }
  if (k.code) return true;
  BYTE state[256];
  if (!GetKeyboardState(state)) return false;
  state[VK_CONTROL] = state[VK_LCONTROL] = state[VK_RCONTROL] = 0;
  state[VK_MENU] = state[VK_LMENU] = state[VK_RMENU] = 0;
  WCHAR buf[4];
  // (flag 4: the keyboard state, dead keys included, is left unchanged)
  const int n = ToUnicode(static_cast<UINT>(vk), static_cast<UINT>((lp >> 16) & 0xFF), state, buf, 4, 0x4);
  if (n != 1 || buf[0] < 0x20) return false;
  k.ch = static_cast<char16>(buf[0]);
  return true;
}

// Plugin calls made from here are guarded (editorFault)
LRESULT CALLBACK editorProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  auto* s = reinterpret_cast<Slot*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  Inst* in = s ? s->inst : nullptr;
  if (!s || !in || in->editor != h || s->crashed) {
    // (being created or closed, or its plugin was switched off)
    if (msg == WM_CLOSE) {
      DestroyWindow(h);
      return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
  }
  IPlugView* view = in->view;  // (null while the plugin attaches to it)
  switch (msg) {
    case WM_SIZE:
      // resized by the user (a size the plugin asked for: resizeView calls
      // onSize itself)
      if (view && in->resizable && !in->frame.resizing && wp != SIZE_MINIMIZED) {
        ViewRect r(0, 0, LOWORD(lp), HIWORD(lp));
        if (!guarded([&] { view->onSize(&r); })) editorFault(*s);
      }
      return 0;
    case WM_SIZING: {
      // the user drags a border: the plugin picks the closest size it supports
      auto* r = reinterpret_cast<RECT*>(lp);
      if (!view || !in->resizable || !r) break;
      const SIZE nc = frameSizeFor(h, 0, 0);  // borders + title bar
      ViewRect vr(0, 0, std::max<LONG>(1, r->right - r->left - nc.cx), std::max<LONG>(1, r->bottom - r->top - nc.cy));
      if (!guarded([&] { view->checkSizeConstraint(&vr); })) {
        editorFault(*s);
        return TRUE;
      }
      const LONG w = std::max<LONG>(1, vr.getWidth()) + nc.cx, ht = std::max<LONG>(1, vr.getHeight()) + nc.cy;
      if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r->left = r->right - w;
      else r->right = r->left + w;
      if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r->top = r->bottom - ht;
      else r->bottom = r->top + ht;
      return TRUE;
    }
    case WM_DPICHANGED: {
      // moved to a screen with another scale: a plugin that scales itself
      // redraws at it (and resizes itself); the frame keeps its client size
      const RECT* to = reinterpret_cast<const RECT*>(lp);
      in->frame.resized = false;
      if (view && in->scale) {
        IPlugViewContentScaleSupport* css = in->scale;
        const float factor = LOWORD(wp) / 96.f;
        if (!guarded([&] { css->setContentScaleFactor(factor); })) {
          editorFault(*s);
          return 0;
        }
      }
      RECT cr;
      GetClientRect(h, &cr);
      const SIZE sz = frameSizeFor(h, cr.right, cr.bottom);
      UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
      if (in->frame.resized) flags |= SWP_NOSIZE;
      if (!to) flags |= SWP_NOMOVE;
      SetWindowPos(h, nullptr, to ? to->left : 0, to ? to->top : 0, sz.cx, sz.cy, flags);
      return 0;
    }
    case WM_ACTIVATE: {
      const bool on = LOWORD(wp) != WA_INACTIVE;
      if (!on) {
        // the plugin's window that has the keyboard gets it back next time
        HWND f = GetFocus();
        if (f && IsChild(h, f)) in->lastFocus = f;
      }
      if (view && !guarded([&] { view->onFocus(on); })) {
        editorFault(*s);
        return 0;
      }
      break;  // (activated: DefWindowProc gives the frame the keyboard → WM_SETFOCUS)
    }
    case WM_SETFOCUS: {
      // the keyboard goes on to the plugin's own window (its text fields…);
      // a window that gives it straight back (from inside that) keeps it here
      if (in->focusing) return 0;
      HWND to = in->lastFocus && IsWindow(in->lastFocus) && IsChild(h, in->lastFocus) ? in->lastFocus : GetWindow(h, GW_CHILD);
      if (to && IsWindowVisible(to) && IsWindowEnabled(to)) {
        in->focusing = true;
        SetFocus(to);
        in->focusing = false;
      }
      return 0;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
      // the frame itself has the keyboard (the plugin's window took none):
      // VST3 key events, which the plugin uses or leaves
      VstKey k;
      if (view && vstKey(wp, lp, k)) {
        const bool down = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
        tresult r = kResultFalse;
        if (!guarded([&] { r = down ? view->onKeyDown(k.ch, k.code, k.mods) : view->onKeyUp(k.ch, k.code, k.mods); })) {
          editorFault(*s);
          return 0;
        }
        if (r == kResultTrue) return 0;
      }
      break;  // (Alt+F4, Alt+Space…)
    }
    case WM_CLOSE:
      // closed from the top of the host loop: this can come from inside
      // plugin code (its dialog's message loop), never remove a view there
      s->closeReq = h;
      PostMessageW(gHost.hwnd(), WM_OM_CLOSE, s->index, 0);
      return 0;
    case WM_DESTROY:
      // destroyed from outside (its owner window went away…): the view is
      // removed from the top of the host loop
      in->editor = nullptr;
      in->frame.hwnd = nullptr;
      in->lastFocus = nullptr;
      s->editorOpen = false;
      s->closeReq = h;
      PostMessageW(gHost.hwnd(), WM_OM_CLOSE, s->index, 0);
      break;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

void registerEditorClass() {
  static bool registered = false;
  if (registered) return;
  WNDCLASSW wc{};
  wc.lpfnWndProc = editorProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
  wc.lpszClassName = kEditorClass;
  registered = RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

// Where an editor opens: where it was closed last time (same plugin, still
// on a screen), else over the middle of OpenMix's window, else of the main
// screen. remembered: that point is the top-left corner, not the middle.
POINT editorAnchor(const Slot& s, const Inst& in, HWND owner, bool& remembered) {
  const bool offscreen = gEditorsOffscreen.load();
  remembered = false;
  if (s.editorPosValid && s.editorPath == in.path &&
      (offscreen || MonitorFromPoint({s.editorPos.x + 40, s.editorPos.y + 10}, MONITOR_DEFAULTTONULL))) {
    remembered = true;
    return s.editorPos;
  }
  if (offscreen) return {-30000, -30000};
  RECT r;
  if (owner && !IsIconic(owner) && GetWindowRect(owner, &r)) return {(r.left + r.right) / 2, (r.top + r.bottom) / 2};
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi))
    return {(mi.rcWork.left + mi.rcWork.right) / 2, (mi.rcWork.top + mi.rcWork.bottom) / 2};
  return {200, 200};
}

// The frame's size for a view of vr (in the frame's own DPI units)
void sizeEditor(HWND h, const ViewRect& vr) {
  DpiScope dpi(h);
  const SIZE sz = frameSizeFor(h, std::min<int32>(vr.getWidth(), 16384), std::min<int32>(vr.getHeight(), 16384));
  SetWindowPos(h, nullptr, 0, 0, sz.cx, sz.cy, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Puts the frame at its place, inside one screen (in this thread's units,
// like the anchor)
void moveEditor(HWND h, POINT at, bool remembered) {
  RECT wr;
  if (!GetWindowRect(h, &wr)) return;
  const LONG w = wr.right - wr.left, ht = wr.bottom - wr.top;
  LONG x = remembered ? at.x : at.x - w / 2, y = remembered ? at.y : at.y - ht / 2;
  MONITORINFO mi{};
  mi.cbSize = sizeof(mi);
  if (!gEditorsOffscreen.load() && GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi)) {
    const RECT& wa = mi.rcWork;
    x = std::max(wa.left, std::min(x, wa.right - w));
    y = std::max(wa.top, std::min(y, wa.bottom - ht));
  }
  SetWindowPos(h, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Why an editor did not open: { message, code } (code for the interface)
struct EditorError {
  std::string error;
  const char* code = "";
};

EditorError editorFail(const char* error, const char* code) {
  EditorError e;
  e.error = error;
  e.code = code;
  return e;
}

// "" error = open
EditorError openEditorOnHost(Slot& s, HWND owner) {
  Inst* in;
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    in = s.inst;
    if (!in) return editorFail("no plugin loaded", "no_plugin");
    if (s.crashed || s.hung) return editorFail("the plugin crashed", "crashed");
  }
  const bool offscreen = gEditorsOffscreen.load();
  if (in->editor) {
    // already open: back to the front (restored if minimized)
    ShowWindow(in->editor, IsIconic(in->editor) ? SW_RESTORE : (offscreen ? SW_SHOWNA : SW_SHOW));
    if (!offscreen) SetForegroundWindow(in->editor);
    return {};
  }
  if (!in->controller) return editorFail("this plugin has no editor", "no_editor");
  IPtr<IPlugView> view;
  IPtr<IPlugViewContentScaleSupport> css;
  std::string err;
  bool ok = guarded([&] {
    view = owned(in->controller->createView(ViewType::kEditor));
    if (!view) {
      err = "this plugin has no editor";
      return;
    }
    if (view->isPlatformTypeSupported(kPlatformTypeHWND) != kResultTrue) {
      err = "editor not supported on Windows";
      view = nullptr;
      return;
    }
    css = FUnknownPtr<IPlugViewContentScaleSupport>(view);
  });
  // (a fault: none of the plugin's objects is released)
  auto crashed = [&] {
    view.take();
    css.take();
    markCrashed(s);
    return editorFail("the plugin crashed", "crashed");
  };
  // (the view was not attached: the window destroyed — with what the
  // plugin may have put in it — and the view released)
  auto failed = [&](HWND h, const char* error, const char* code) {
    if (!guarded([&] {
          if (h) DestroyWindow(h);
          css = nullptr;
          view = nullptr;
        }))
      return crashed();
    return editorFail(error, code);
  };
  if (!ok) return crashed();
  if (!err.empty()) return editorFail(err.c_str(), "no_editor");
  registerEditorClass();
  const std::string utf8 = in->name + " \xE2\x80\x94 OpenMix";
  std::wstring title(MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, title.data(), static_cast<int>(title.size()));
  // (an owned window has no taskbar button to come back from: no minimize)
  const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN | (owner ? 0 : WS_MINIMIZEBOX);
  bool remembered = false;
  const POINT at = editorAnchor(s, *in, owner, remembered);
  auto createFrame = [&] {
    return CreateWindowExW(0, kEditorClass, title.c_str(), style, at.x, at.y, 1, 1, owner, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
  };

  // 1. The frame, hidden, where it opens: that screen's scale is the one the
  // plugin draws at (IPlugViewContentScaleSupport, set before attached())
  HWND h = createFrame();
  if (!h) return failed(nullptr, "cannot create the editor window", "editor_failed");
  const float forced = gEditorScale.load();
  const float factor = forced > 0.f ? forced : windowDpi(h) / 96.f;
  bool scaled = false;
  if (!guarded([&] { scaled = css && css->setContentScaleFactor(factor) == kResultTrue; })) {
    DestroyWindow(h);
    return crashed();
  }
  if (!scaled && std::abs(factor - 1.f) > 0.01f && windowAwareness(h) == DPI_AWARENESS_PER_MONITOR_AWARE &&
      dpiApi().setThreadCtx) {
    // a plugin that does not scale itself, on a scaled screen: Windows
    // enlarges its window instead (a little blurry, but the right size)
    DestroyWindow(h);
    {
      DpiScope dpi(DPI_AWARENESS_CONTEXT_UNAWARE);
      h = createFrame();
    }
    if (!h) return failed(nullptr, "cannot create the editor window", "editor_failed");
  }
  ViewRect vr{};
  bool resizable = false;
  if (!guarded([&] {
        if (view->getSize(&vr) != kResultTrue || vr.getWidth() <= 0 || vr.getHeight() <= 0) vr = ViewRect(0, 0, 640, 400);
        resizable = view->canResize() == kResultTrue;
      })) {
    DestroyWindow(h);
    return crashed();
  }
  if (resizable) {
    // a sizing border (no maximize button: the plugin decides which sizes it supports)
    SetWindowLongW(h, GWL_STYLE, static_cast<LONG>(style | WS_THICKFRAME));
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
  }
  sizeEditor(h, vr);
  moveEditor(h, at, remembered);

  // 2. The plugin draws in it
  SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&s));
  in->editor = h;
  in->frame.hwnd = h;
  in->frame.resized = false;
  in->resizable = resizable;
  in->lastFocus = nullptr;
  in->focusing = false;
  tresult attached = kResultFalse;
  ok = guarded([&] {
    DpiScope dpi(h);  // (its own windows get the frame's DPI awareness)
    view->setFrame(&in->frame);
    attached = view->attached(h, kPlatformTypeHWND);
    if (attached != kResultTrue) view->setFrame(nullptr);
  });
  if (!ok) {
    in->view = std::move(view);
    in->scale = std::move(css);
    markCrashed(s);
    abandonEditor(s, in);
    return editorFail("the plugin crashed", "crashed");
  }
  if (attached != kResultTrue) {
    in->editor = nullptr;
    in->frame.hwnd = nullptr;
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    return failed(h, "the editor refused to open", "editor_failed");
  }
  in->view = std::move(view);
  if (scaled) {
    in->scale = std::move(css);
  } else if (!guarded([&] { css = nullptr; })) {
    css.take();
    markCrashed(s);
    abandonEditor(s, in);
    return editorFail("the plugin crashed", "crashed");
  }
  s.editorOpen = true;
  // (resized by the plugin while it attached: centred again)
  if (in->frame.resized && !remembered) moveEditor(h, at, false);

  // 3. Shown: WM_SIZE, and once activated WM_ACTIVATE / WM_SETFOCUS (the
  // plugin's onSize / onFocus run, its window gets the keyboard)
  if (!guarded([&] { ShowWindow(h, offscreen ? SW_SHOWNA : SW_SHOWNORMAL); }) || s.crashed) {
    markCrashed(s);
    abandonEditor(s, in);
    return editorFail("the plugin crashed", "crashed");
  }
  return {};
}

// State = component state + controller state, framed with 32-bit lengths.
// ok=false: crashed / nothing loaded.
bool getStateOnHost(Slot& s, std::string& out, std::string& err) {
  Inst* in;
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    in = s.inst;
    if (!in || !in->component) {
      err = "no plugin loaded";
      return false;
    }
    if (s.crashed || s.hung) {
      err = "the plugin crashed";
      return false;
    }
  }
  auto* comp = new MemoryStream();
  auto* ctrl = new MemoryStream();
  bool ok = guarded([&] {
    in->component->getState(comp);
    if (in->controller) in->controller->getState(ctrl);
  });
  if (!ok) {
    // the streams may still be referenced by the faulty plugin: leaked
    markCrashed(s);
    abandonEditor(s, in);
    err = "the plugin crashed";
    return false;
  }
  auto put = [&out](MemoryStream& m) {
    uint32_t n = static_cast<uint32_t>(m.getSize());
    out.append(reinterpret_cast<const char*>(&n), 4);
    out.append(m.getData(), n);
  };
  put(*comp);
  put(*ctrl);
  comp->release();
  ctrl->release();
  return true;
}

bool setStateOnHost(Slot& s, const std::string& blob, std::string& err) {
  if (blob.size() < 8) {
    err = "bad state";
    return false;
  }
  uint32_t n1;
  std::memcpy(&n1, blob.data(), 4);
  if (4ull + n1 + 4 > blob.size()) {
    err = "bad state";
    return false;
  }
  uint32_t n2;
  std::memcpy(&n2, blob.data() + 4 + n1, 4);
  if (8ull + n1 + n2 > blob.size()) {
    err = "bad state";
    return false;
  }
  Inst* in;
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    in = s.inst;
    if (!in || !in->component) {
      err = "no plugin loaded";
      return false;
    }
    if (s.crashed || s.hung) {
      err = "the plugin crashed";
      return false;
    }
  }
  // the plugin's process() never runs while its state is replaced
  if (!beginOp(s)) {
    endOp(s);
    err = "the plugin is not responding";
    return false;
  }
  auto* comp = new MemoryStream(const_cast<char*>(blob.data() + 4), n1);
  auto* comp2 = new MemoryStream(const_cast<char*>(blob.data() + 4), n1);
  auto* ctrl = new MemoryStream(const_cast<char*>(blob.data() + 8 + n1), n2);
  bool ok = guarded([&] {
    in->component->setState(comp);
    if (in->controller) {
      in->controller->setComponentState(comp2);
      if (n2) in->controller->setState(ctrl);
    }
  });
  if (!ok) {
    s.crashed = true;  // (refreshed by endOp)
    endOp(s);
    abandonEditor(s, in);
    err = "the plugin crashed";
    return false;
  }
  comp->release();
  comp2->release();
  ctrl->release();
  endOp(s);
  return true;
}

// Plugin's latency changed (restartComponent): read it on the host thread
void onLatencyChanged(int index) {
  if (index < 0 || index >= MAX_SLOTS) return;
  Slot& s = gSlots[index];
  Inst* in;
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    in = s.inst;
    if (!in || s.crashed || s.hung) return;
  }
  int32 lat = 0;
  if (!guarded([&] { lat = static_cast<int32>(in->processor->getLatencySamples()); })) {
    markCrashed(s);
    abandonEditor(s, in);
    return;
  }
  in->latency = lat;
  s.latency = lat;
  s.latencyChanged = true;
}

// A fault in a window procedure run by the host thread's message loop:
// find the plugin it belongs to (by code address, else by window).
void onDispatchFault(const Fault& f, HWND hwnd) {
  HMODULE m = moduleOf(f.address);
  HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
  for (auto& s : gSlots) {
    Inst* in = s.inst;
    if (!in) continue;
    if ((m && (in->hmod == m || in->dll == m)) || (root && in->editor == root)) {
      markCrashed(s);
      abandonEditor(s, in);
    }
  }
}

// Plugin events, from the top of the host loop (see HostThread::event)
void onHostEvent(UINT msg, int index) {
  if (index < 0 || index >= MAX_SLOTS) return;
  Slot& s = gSlots[index];
  switch (msg) {
    case WM_OM_CRASHED:
      // (unless that plugin was replaced meanwhile: a new one starts clean)
      if (s.crashed) abandonEditor(s, s.inst);
      break;
    case WM_OM_LATENCY:
      onLatencyChanged(index);
      break;
    case WM_OM_CLOSE: {
      // (only the window that was closed: not the editor of a plugin that
      // replaced it meanwhile)
      HWND closed = s.closeReq;
      s.closeReq = nullptr;
      if (s.inst && (!s.inst->editor || s.inst->editor == closed)) closeEditorOnHost(s);
      break;
    }
  }
}

// From the top of the host loop: unloads the plugins left behind by a page
// that went away while the host was busy (see releaseSlots). A hung one
// stays: it cannot be touched.
void releasePending() {
  if (!gReleasePending.exchange(false)) return;
  for (auto& s : gSlots) {
    if (!s.releaseLater.load()) continue;
    if (unloadOnHost(s).empty()) gReleasedLater++;
  }
}

INT_PTR CALLBACK inertDialogProc(HWND, UINT, WPARAM, LPARAM) { return FALSE; }

// A crashed plugin's windows still on screen on this thread
struct DeadWindowScan {
  std::vector<HMODULE> dead;  // modules no healthy plugin uses
  std::vector<HWND> found;
};

// The window's code (a dialog's: its dialog procedure) is a dead module's
bool deadWindow(HWND w, const DeadWindowScan& scan, bool& dialog) {
  wchar_t cls[64] = {};
  GetClassNameW(w, cls, 64);
  if (!wcscmp(cls, kEditorClass)) return false;
  dialog = !wcscmp(cls, L"#32770");
  const void* proc = reinterpret_cast<const void*>(GetWindowLongPtrW(w, dialog ? DWLP_DLGPROC : GWLP_WNDPROC));
  const HMODULE m = moduleOf(proc);
  return m && std::find(scan.dead.begin(), scan.dead.end(), m) != scan.dead.end();
}

// From now on only system code handles its messages
void detachWindow(HWND w, bool dialog) {
  if (dialog) SetWindowLongPtrW(w, DWLP_DLGPROC, reinterpret_cast<LONG_PTR>(&inertDialogProc));
  else SetWindowLongPtrW(w, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&DefWindowProcW));
}

BOOL CALLBACK findDeadWindow(HWND w, LPARAM p) {
  auto* scan = reinterpret_cast<DeadWindowScan*>(p);
  bool dialog = false;
  if (IsWindowVisible(w) && w != gHost.hwnd() && deadWindow(w, *scan, dialog)) scan->found.push_back(w);
  return TRUE;
}

BOOL CALLBACK detachDeadChild(HWND w, LPARAM p) {
  bool dialog = false;
  if (deadWindow(w, *reinterpret_cast<DeadWindowScan*>(p), dialog)) detachWindow(w, dialog);
  return TRUE;
}

// After a fault was caught on the host thread, from the top of its loop
// (the modal loops the fault went through are unwound). A dialog or message
// box of the faulty plugin ended without re-enabling the window it was
// modal to, OpenMix's or an editor's: enabled again. Its windows left on
// screen (that dialog…) are dead: their code (and their child windows')
// is detached, so no plugin code runs any more, and they are destroyed
// (they would stay above the window that owns them, OpenMix's).
void recoverWindows() {
  gRecoveries++;
  HWND owner = gOwner.load();
  if (owner && IsWindow(owner) && !IsWindowEnabled(owner)) EnableWindow(owner, TRUE);
  DeadWindowScan scan;
  std::vector<HMODULE> healthy;
  auto add = [](std::vector<HMODULE>& v, const Inst* in) {
    if (in->hmod) v.push_back(in->hmod);
    if (in->dll && in->dll != in->hmod) v.push_back(in->dll);
  };
  for (auto& s : gSlots) {
    Inst* in = s.inst;
    if (!in) continue;
    if (s.crashed) {
      add(scan.dead, in);
      continue;
    }
    add(healthy, in);
    if (in->editor && IsWindow(in->editor) && !IsWindowEnabled(in->editor)) EnableWindow(in->editor, TRUE);
  }
  for (const Inst* in : gAbandoned) add(scan.dead, in);
  // (a module a healthy plugin still uses: its windows may be that plugin's)
  scan.dead.erase(std::remove_if(scan.dead.begin(), scan.dead.end(),
                                 [&](HMODULE m) { return std::find(healthy.begin(), healthy.end(), m) != healthy.end(); }),
                  scan.dead.end());
  if (scan.dead.empty()) return;
  EnumThreadWindows(GetCurrentThreadId(), findDeadWindow, reinterpret_cast<LPARAM>(&scan));
  // (all detached first: one owned by another is destroyed with it)
  for (HWND w : scan.found) {
    bool dialog = false;
    deadWindow(w, scan, dialog);
    detachWindow(w, dialog);
    EnumChildWindows(w, detachDeadChild, reinterpret_cast<LPARAM>(&scan));
  }
  for (HWND w : scan.found) {
    if (!IsWindow(w)) continue;
    DestroyWindow(w);
    gWindowsClosed++;
  }
}

LRESULT CALLBACK HostThread::wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<HostThread*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  switch (msg) {
    case WM_OM_TASK:
      if (self) {
        if (self->depth_ > 0) self->notePump();
        self->drain();
      }
      return 0;
    case WM_OM_PING:
      if (!self) return 0;
      self->pingPending_ = false;
      if (self->depth_ == 0) {
        self->stalled_ = false;
      } else {
        // delivered by a plugin's own message loop while its code still
        // runs: the host does not answer yet, but a window of that plugin
        // may wait for the user (dialogOpen)
        self->heldPings_++;
        self->notePump();
      }
      return 0;
    case WM_OM_CRASHED:
    case WM_OM_LATENCY:
    case WM_OM_CLOSE:
      if (self) self->event(msg, wp);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------------------
// Scanning — one module per call, on a thread of its own. A module whose
// bundle describes its classes (Contents/Resources/moduleinfo.json) is not
// loaded at all.
// ---------------------------------------------------------------------------
struct ScanResult {
  std::vector<Found> found;
  std::string error;
  std::string source;  // "moduleinfo" | "module" | "loaded"
  bool crashed = false;
  bool timedOut = false;
};

bool scanModuleInfo(const std::string& path, std::vector<Found>& out) {
  try {
    auto file = VST3::Hosting::Module::getModuleInfoPath(path);
    if (!file) return false;
    std::ifstream f(std::filesystem::path(*file), std::ios::binary);
    if (!f) return false;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (text.empty() || text.size() > (4u << 20)) return false;
    auto info = Steinberg::ModuleInfoLib::parseJson(text, nullptr);
    if (!info) return false;
    std::vector<Found> list;
    for (auto& c : info->classes) {
      if (c.category != kVstAudioEffectClass) continue;
      std::string uid = normalizeUid(c.cid);
      if (uid.size() != 32) return false;  // unusable description: load the module instead
      std::string subs;
      for (auto& sc : c.subCategories) subs += (subs.empty() ? "" : "|") + sc;
      list.push_back({path, c.name, c.vendor.empty() ? info->factoryInfo.vendor : c.vendor, uid, subs});
    }
    out = std::move(list);
    return true;
  } catch (...) {
    return false;
  }
}

struct ScanJob {
  std::mutex m;
  std::condition_variable cv;
  bool done = false;
  ScanResult result;
};

void scanThread(std::shared_ptr<ScanJob> job, std::string path) {
  HRESULT ole = OleInitialize(nullptr);
  ScanResult r;
  r.source = "module";
  auto* holder = new VST3::Hosting::Module::Ptr();
  std::vector<Found> found;
  std::string error;
  bool ok = guarded([&] {
    std::string err;
    *holder = loadModule(path, err);
    if (!*holder) {
      error = err.empty() ? "cannot load module" : err;
      return;
    }
    auto factory = (*holder)->getFactory();
    for (auto& ci : factory.classInfos()) {
      if (ci.category() != kVstAudioEffectClass) continue;
      found.push_back({path, ci.name(), ci.vendor(), ci.ID().toString(), ci.subCategoriesString()});
    }
  });
  if (ok) ok = guarded([&] { holder->reset(); });  // ExitDll + FreeLibrary
  if (ok) delete holder;                            // (a faulty module stays loaded)
  r.crashed = !ok;
  if (ok) {
    r.found = std::move(found);
    r.error = std::move(error);
  }
  if (SUCCEEDED(ole) && ok) OleUninitialize();
  {
    std::lock_guard<std::mutex> lk(job->m);
    job->result = std::move(r);
    job->done = true;
  }
  job->cv.notify_all();
}

// wait: as for host calls (HostThread::Wait). Patient, the scan waits while
// a window of the module waits for the user (a licence or nag dialog shown
// while it loads: on the scan thread, or on one of its own), up to
// gTimeouts.dialog; only the module's own time counts toward timeoutMs.
ScanResult scanOne(const std::string& path, DWORD timeoutMs, const HostThread::Wait* wait = nullptr) {
  ScanResult r;
  if (scanModuleInfo(path, r.found)) {
    r.source = "moduleinfo";
    return r;
  }
  {
    // already loaded for an insert: what was read then (a second load of
    // a module in use would call its InitDll / ExitDll once more)
    std::lock_guard<std::mutex> lk(gModulesLock);
    auto it = loadedModules().find(moduleKey(path));
    if (it != loadedModules().end()) {
      for (const Found& f : it->second.classes) r.found.push_back({path, f.name, f.vendor, f.uid, f.subCategories});
      r.source = "loaded";
      return r;
    }
  }
  auto job = std::make_shared<ScanJob>();
  try {
    std::thread(scanThread, job, path).detach();
  } catch (...) {
    r.error = "cannot start the scan";
    return r;
  }
  const bool patient = wait && wait->patient;
  const ULONGLONG t0 = GetTickCount64();
  ULONGLONG since = t0, lastTick = t0;
  bool sawDialog = false;
  std::unique_lock<std::mutex> lk(job->m);
  for (;;) {
    const ULONGLONG waited = GetTickCount64() - since;
    const ULONGLONG left = waited < timeoutMs ? timeoutMs - waited : 0;
    const DWORD slice =
        static_cast<DWORD>(std::max<ULONGLONG>(1, std::min<ULONGLONG>(kWaitSliceMs, left ? left : kWaitSliceMs)));
    if (job->cv.wait_for(lk, std::chrono::milliseconds(slice), [&] { return job->done; })) break;
    const ULONGLONG now = GetTickCount64();
    const bool dialog = patient && otherThreadWindowShown(gHost.tid());
    if (dialog || sawDialog) since = now;  // (as in HostThread::call)
    sawDialog = dialog;
    bool giveUp = now - since >= timeoutMs || (patient && now - t0 >= std::max<ULONGLONG>(timeoutMs, gTimeouts.dialog));
    if (!giveUp && wait && wait->tick && now - lastTick >= kWaitTickMs) {
      lastTick = now;
      lk.unlock();
      const bool go = wait->tick(dialog, true);
      lk.lock();
      if (job->done) break;
      giveUp = !go;
    }
    if (giveUp) {
      // the module hangs: its thread is left behind, the scan goes on
      r.timedOut = true;
      r.source = "module";
      r.error = "the plugin did not respond";
      return r;
    }
  }
  return std::move(job->result);
}

// ---------------------------------------------------------------------------
// Rings and JS environments
// ---------------------------------------------------------------------------
// Detaches the slot's ring. `env` = the caller's napi_env when it created the
// reference (it can then be deleted); otherwise the reference is dropped:
// its environment is gone or frees it when it ends.
void detachRing(Slot& s, uint64_t envId, napi_env env) {
  napi_ref ref;
  uint64_t refEnv;
  {
    std::lock_guard<std::mutex> rl(s.ring);
    s.hdr = nullptr;
    s.inRing = s.outRing = nullptr;
    s.ringGen++;
    ref = s.ringRef;
    refEnv = s.ringEnv;
    s.ringRef = nullptr;
    s.ringEnv = 0;
  }
  if (ref && env && refEnv == envId) napi_delete_reference(env, ref);
}

// Unloads the slot's plugin if it is still the one a page left behind (gen)
void releaseOnHost(Slot& s, uint32_t gen) {
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    if (s.gen != gen) return;  // replaced meanwhile: another page's plugin
  }
  unloadOnHost(s);
}

// A page's plugin the host could not unload (busy): switched off now,
// unloaded from the top of the host loop once it answers (releasePending)
void deferRelease(Slot& s, uint32_t gen) {
  {
    std::lock_guard<std::mutex> lk(s.ctl);
    if (s.gen != gen || !s.inst) return;  // (done or replaced meanwhile)
    s.releaseLater = true;
    refreshActive(s);
  }
  gReleasePending = true;
  gHost.wake();
}

// Frees what environment `envId` left in the slots (page reload, worker
// end…): its rings (their SharedArrayBuffers die with it) and its plugins.
// onlyOrphans: what environments that no longer exist left behind instead.
// A plugin is unloaded at once if the host answers, else later (it never
// waits for a plugin window that waits for the user: the page's reload
// would wait with it). Caller holds gLifecycle.
void releaseSlots(uint64_t envId, napi_env env, bool onlyOrphans) {
  for (auto& s : gSlots) {
    bool ring, plugin;
    uint32_t gen = 0;
    {
      std::lock_guard<std::mutex> lk(s.ctl);
      uint64_t ringEnv;
      {
        std::lock_guard<std::mutex> rl(s.ring);
        ringEnv = s.ringEnv;
      }
      if (onlyOrphans) {
        ring = ringEnv && !envAlive(ringEnv);
        plugin = s.owner ? !envAlive(s.owner) : s.inst != nullptr;
      } else {
        ring = envId != 0 && ringEnv == envId;
        plugin = envId != 0 && s.owner == envId;
      }
      if (!ring && !plugin) continue;
      if (plugin) s.owner = 0;
      gen = s.gen;
    }
    if (onlyOrphans) gOrphansFreed++;
    // the audio thread is out of the ring as soon as the pointers are cleared
    if (ring) detachRing(s, envId, onlyOrphans ? nullptr : env);
    {
      std::lock_guard<std::mutex> lk(s.ctl);
      refreshActive(s);
    }
    if (plugin && gStarted && s.loaded.load()) {
      Slot* ps = &s;
      HostThread::Result r = HostThread::kBusy;
      if (!s.releaseLater.load() && !gHost.waitsForUser())
        r = gHost.call([ps, gen](HostThread::Job&) { releaseOnHost(*ps, gen); }, gTimeouts.shortOp * 2);
      if (r != HostThread::kDone) deferRelease(s, gen);
    }
  }
}

void onEnvGone(uint64_t id) {
  gEnvCleanups++;
  {
    std::lock_guard<std::mutex> lk(gEnvLock);
    gLiveEnvs.erase(id);
  }
  std::lock_guard<std::mutex> lk(gLifecycle);
  // the environment is being torn down: its references are not deleted
  // here, it frees them itself
  releaseSlots(id, nullptr, false);
}

// ---------------------------------------------------------------------------
// JavaScript API
// ---------------------------------------------------------------------------
EnvData* envData(Napi::Env env) { return env.GetInstanceData<EnvData>(); }

Slot* slotArg(const Napi::CallbackInfo& info) {
  if (info.Length() < 1 || !info[0].IsNumber()) {
    Napi::TypeError::New(info.Env(), "bad slot").ThrowAsJavaScriptException();
    return nullptr;
  }
  int i = info[0].As<Napi::Number>().Int32Value();
  if (i < 0 || i >= MAX_SLOTS) {
    Napi::RangeError::New(info.Env(), "bad slot").ThrowAsJavaScriptException();
    return nullptr;
  }
  return &gSlots[i];
}

void throwError(Napi::Env env, const std::string& msg, const char* code) {
  Napi::Error e = Napi::Error::New(env, msg);
  e.Set("code", Napi::String::New(env, code));
  e.ThrowAsJavaScriptException();
}

// Why a host-thread call did not run (or faulted): message + code
struct CallFailure {
  const char* error;
  const char* code;
};

CallFailure callFailure(HostThread::Result r) {
  switch (r) {
    case HostThread::kTimeout:
      return {"the plugin is not responding", "timeout"};
    case HostThread::kBusy:
      return {"a VST plugin is not responding", "busy"};
    case HostThread::kFault:
      return {"the plugin crashed", "crashed"};
    default:
      return {"VST host not started", "stopped"};
  }
}

// Host-thread call failures → JS error (false = the call did not run)
bool hostOk(Napi::Env env, HostThread::Result r) {
  if (r == HostThread::kDone) return true;
  CallFailure f = callFailure(r);
  throwError(env, f.error, f.code);
  return false;
}

bool hostStarted(Napi::Env env) {
  if (gStarted) return true;
  throwError(env, "VST host not started", "stopped");
  return false;
}

// How a JS call waits. With a callback (its first function argument,
// onWait), it is patient: a plugin window waiting for the user does not
// time it out, and onWait({ dialog, running }) is called about once a
// second meanwhile, on this thread (it must not call the host): dialog = a
// plugin window waits for the user, running = this call's own task runs
// (else it is queued behind another plugin's code, whose window that is).
// If calling it fails (the worker is being terminated), the call stops
// waiting. Without one, the time-out is strict.
HostThread::Wait jsWait(const Napi::CallbackInfo& info) {
  HostThread::Wait w;
  napi_env env = info.Env();
  for (size_t i = 1; i < info.Length(); i++) {
    if (!info[i].IsFunction()) continue;
    napi_value fn = info[i];
    w.patient = true;
    w.tick = [env, fn](bool dialog, bool running) {
      napi_handle_scope scope;
      if (napi_open_handle_scope(env, &scope) != napi_ok) return false;
      napi_value arg, flag, run, undef, result;
      bool ok = napi_create_object(env, &arg) == napi_ok && napi_get_boolean(env, dialog, &flag) == napi_ok &&
                napi_set_named_property(env, arg, "dialog", flag) == napi_ok &&
                napi_get_boolean(env, running, &run) == napi_ok &&
                napi_set_named_property(env, arg, "running", run) == napi_ok &&
                napi_get_undefined(env, &undef) == napi_ok &&
                napi_call_function(env, undef, fn, 1, &arg, &result) == napi_ok;
      bool pending = false;
      if (!ok && napi_is_exception_pending(env, &pending) == napi_ok && pending) {
        napi_value e;
        napi_get_and_clear_last_exception(env, &e);
      }
      napi_close_handle_scope(env, scope);
      return ok;
    };
    break;
  }
  return w;
}

Napi::Value Init(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  if (info.Length() < 1 || !info[0].IsObject()) {
    Napi::TypeError::New(env, "init(options)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  auto opts = info[0].As<Napi::Object>();
  double rate = opts.Has("sampleRate") ? opts.Get("sampleRate").ToNumber().DoubleValue() : 48000;
  int32 block = opts.Has("blockSize") ? opts.Get("blockSize").ToNumber().Int32Value() : 128;
  if (!(rate >= 8000 && rate <= 384000) || block < 16 || block > 4096) {
    Napi::RangeError::New(env, "bad sample rate / block size").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  if (opts.Has("timeouts") && opts.Get("timeouts").IsObject()) {
    auto t = opts.Get("timeouts").As<Napi::Object>();
    auto get = [&t](const char* k, DWORD& v) {
      if (t.Has(k) && t.Get(k).IsNumber()) v = std::max<DWORD>(50, t.Get(k).ToNumber().Uint32Value());
    };
    get("load", gTimeouts.load);
    get("editor", gTimeouts.editor);
    get("scan", gTimeouts.scan);
    get("state", gTimeouts.state);
    get("short", gTimeouts.shortOp);
    get("quiesce", gTimeouts.quiesce);
    get("dialog", gTimeouts.dialog);
  }
  // OpenMix's window (BigInt HWND): enabled again if a plugin's dialog
  // crashed while it was modal to it (recoverWindows)
  if (opts.Has("owner") && opts.Get("owner").IsBigInt()) {
    bool lossless;
    HWND h = reinterpret_cast<HWND>(static_cast<uintptr_t>(opts.Get("owner").As<Napi::BigInt>().Uint64Value(&lossless)));
    if (h && IsWindow(h)) gOwner = h;
  }
  if (opts.Has("test") && opts.Get("test").IsObject()) {
    // (harness only, see gEditorsOffscreen)
    auto t = opts.Get("test").As<Napi::Object>();
    if (t.Has("editorsOffscreen")) gEditorsOffscreen = t.Get("editorsOffscreen").ToBoolean().Value();
    if (t.Has("editorScale") && t.Get("editorScale").IsNumber()) {
      const double f = t.Get("editorScale").ToNumber().DoubleValue();
      gEditorScale = (f >= 0.5 && f <= 4.0) ? static_cast<float>(f) : 0.f;
    }
  }
  EnvData* ed = envData(env);
  std::lock_guard<std::mutex> lk(gLifecycle);
  if (!gStarted) {
    gSampleRate = rate;
    gBlock = block;
    QueryPerformanceFrequency(&gQpcFreq);
    if (!gWake) gWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!gHost.start(onDispatchFault, releasePending, recoverWindows)) {
      throwError(env, "cannot start the VST host thread", "stopped");
      return env.Undefined();
    }
    auto r = gHost.call(
        [](HostThread::Job&) {
          gHostApp = owned(new OpenMixHostApplication());
          PluginContextFactory::instance().setPluginContext(gHostApp);
        },
        gTimeouts.shortOp * 2);
    if (!hostOk(env, r)) return env.Undefined();
    gRunning = true;
    gAudio = std::thread(audioLoop);
    gStarted = true;
  } else {
    // A new page (reload, crash recovery) or a second host: free the slots
    // left behind by an environment that no longer exists, so no slot keeps
    // pointing at a dead page's SharedArrayBuffer. Slots of live
    // environments are left alone.
    releaseSlots(0, nullptr, true);
    bool anyLoaded = false;
    for (auto& s : gSlots) anyLoaded |= s.loaded.load();
    if (!anyLoaded) {
      gSampleRate = rate;
      gBlock = block;
    }
  }
  if (ed) ed->inited = true;
  return Napi::Boolean::New(env, true);
}

Napi::Object foundToJs(Napi::Env env, const Found& f) {
  auto o = Napi::Object::New(env);
  o.Set("path", f.path);
  o.Set("name", f.name);
  o.Set("vendor", f.vendor);
  o.Set("uid", f.uid);
  o.Set("subCategories", f.subCategories);
  return o;
}

// scanOne(path[, timeoutMs][, onWait]) → { plugins, source, error?, crashed?, timedOut? }
// (onWait: see jsWait; running is always true)
Napi::Value ScanOne(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  if (info.Length() < 1 || !info[0].IsString()) {
    Napi::TypeError::New(env, "scanOne(path)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  std::string path = info[0].As<Napi::String>().Utf8Value();
  DWORD ms = info.Length() > 1 && info[1].IsNumber() ? std::max<DWORD>(100, info[1].ToNumber().Uint32Value()) : gTimeouts.scan;
  const HostThread::Wait wait = jsWait(info);
  ScanResult r = scanOne(path, ms, &wait);
  auto o = Napi::Object::New(env);
  auto arr = Napi::Array::New(env, r.found.size());
  for (size_t i = 0; i < r.found.size(); i++) arr.Set(static_cast<uint32_t>(i), foundToJs(env, r.found[i]));
  o.Set("plugins", arr);
  o.Set("source", r.source);
  if (!r.error.empty()) o.Set("error", r.error);
  if (r.crashed) o.Set("crashed", true);
  if (r.timedOut) o.Set("timedOut", true);
  return o;
}

// scan(paths) → plugins (kept for older callers: one module after another)
Napi::Value Scan(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  if (info.Length() < 1 || !info[0].IsArray()) {
    Napi::TypeError::New(env, "scan(paths)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  auto paths = info[0].As<Napi::Array>();
  std::vector<Found> all;
  for (uint32_t i = 0; i < paths.Length(); i++) {
    Napi::Value p = paths.Get(i);
    if (!p.IsString()) continue;
    ScanResult r = scanOne(p.As<Napi::String>().Utf8Value(), gTimeouts.scan);
    all.insert(all.end(), r.found.begin(), r.found.end());
  }
  auto out = Napi::Array::New(env, all.size());
  for (size_t i = 0; i < all.size(); i++) out.Set(static_cast<uint32_t>(i), foundToJs(env, all[i]));
  return out;
}

// attach(slot, Int32Array over the shared ring)
Napi::Value Attach(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (info.Length() < 2 || !info[1].IsTypedArray() ||
      info[1].As<Napi::TypedArray>().TypedArrayType() != napi_int32_array) {
    Napi::TypeError::New(env, "attach(slot, Int32Array)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  auto i32 = info[1].As<Napi::Int32Array>();
  int32_t* base = i32.Data();
  if (i32.ElementLength() < static_cast<size_t>(RING_HDR_INTS)) {
    throwError(env, "bad ring buffer", "bad_ring");
    return env.Undefined();
  }
  int32_t frames = base[H_FRAMES], blocks = base[H_BLOCKS];
  size_t need = (RING_HDR_INTS + static_cast<size_t>(std::max(blocks, 0)) * 2 * std::max(frames, 0) * 2) * 4;
  if (frames != gBlock || blocks < 4 || blocks > 4096 || i32.ByteLength() < need) {
    throwError(env, "bad ring buffer", "bad_ring");
    return env.Undefined();
  }
  EnvData* ed = envData(env);
  uint64_t me = ed ? ed->id : 0;
  napi_ref ref = nullptr;
  if (napi_create_reference(env, info[1], 1, &ref) != napi_ok) {
    throwError(env, "bad ring buffer", "bad_ring");
    return env.Undefined();
  }
  std::lock_guard<std::mutex> lk(s->ctl);
  // the previous ring (same page: freed now; another page: dropped)
  detachRing(*s, me, env);
  {
    std::lock_guard<std::mutex> rl(s->ring);
    s->ringRef = ref;
    s->ringEnv = me;
    s->hdr = base;
    s->frames = frames;
    s->blocks = blocks;
    s->inRing = reinterpret_cast<float*>(base + RING_HDR_INTS);
    s->outRing = s->inRing + static_cast<size_t>(blocks) * 2 * frames;
    s->processed = static_cast<uint32_t>(loadAcq(&base[H_IN]));
    storeRel(&base[H_OUT], static_cast<int32_t>(s->processed));
    s->ringGen++;
  }
  s->owner = me;
  refreshActive(*s);
  return Napi::Boolean::New(env, true);
}

// load(slot, path, uid[, onWait]) → { ok, name, latency, inputs, outputs } | { ok:false, error, code }
// (onWait, here and below: see jsWait)
Napi::Value Load(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (info.Length() < 2 || !info[1].IsString()) {
    Napi::TypeError::New(env, "load(slot, path, uid)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  if (!hostStarted(env)) return env.Undefined();
  std::string path = info[1].As<Napi::String>().Utf8Value();
  std::string uid = info.Length() > 2 && info[2].IsString() ? info[2].As<Napi::String>().Utf8Value() : "";
  EnvData* ed = envData(env);
  {
    std::lock_guard<std::mutex> lk(s->ctl);
    if (ed) s->owner = ed->id;
  }
  auto res = std::make_shared<LoadResult>();
  const HostThread::Wait wait = jsWait(info);
  auto r = gHost.call([s, path, uid, res](HostThread::Job& job) { *res = loadOnHost(*s, path, uid, job); },
                      gTimeouts.load, &wait);
  // (after a time-out the task may still be running and write *res later:
  // it is only read once the task is done)
  LoadResult out;
  if (r == HostThread::kDone) {
    out = *res;
  } else {
    CallFailure f = callFailure(r);
    out = loadFail(r == HostThread::kFault ? "the plugin crashed while loading" : f.error, f.code);
  }
  auto o = Napi::Object::New(env);
  o.Set("ok", out.ok);
  if (!out.ok) {
    o.Set("error", out.error);
    o.Set("code", out.code);
    return o;
  }
  o.Set("name", out.name);
  o.Set("latency", out.latency);
  o.Set("inputs", out.inputs);
  o.Set("outputs", out.outputs);
  return o;
}

// unload(slot[, onWait])
Napi::Value Unload(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (!gStarted) return Napi::Boolean::New(env, true);
  auto out = std::make_shared<std::string>();
  const HostThread::Wait wait = jsWait(info);
  auto r = gHost.call([s, out](HostThread::Job&) { *out = unloadOnHost(*s); }, gTimeouts.shortOp * 2, &wait);
  if (!hostOk(env, r)) return env.Undefined();
  if (*out == "hung") {
    throwError(env, "the plugin is not responding", "hung");
    return env.Undefined();
  }
  return Napi::Boolean::New(env, true);
}

// openEditor(slot[, ownerHwnd: BigInt][, onWait]) → { ok } | { ok:false, error, code }
Napi::Value OpenEditor(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (!hostStarted(env)) return env.Undefined();
  HWND owner = nullptr;
  if (info.Length() > 1 && info[1].IsBigInt()) {
    bool lossless;
    owner = reinterpret_cast<HWND>(static_cast<uintptr_t>(info[1].As<Napi::BigInt>().Uint64Value(&lossless)));
    if (owner && !IsWindow(owner)) owner = nullptr;
    if (owner) gOwner = owner;  // (see recoverWindows)
  }
  auto res = std::make_shared<EditorError>();
  const HostThread::Wait wait = jsWait(info);
  auto r = gHost.call([s, owner, res](HostThread::Job&) { *res = openEditorOnHost(*s, owner); }, gTimeouts.editor,
                      &wait);
  auto o = Napi::Object::New(env);
  if (r != HostThread::kDone) {
    CallFailure f = callFailure(r);
    o.Set("ok", false);
    o.Set("error", f.error);
    o.Set("code", f.code);
    return o;
  }
  o.Set("ok", res->error.empty());
  if (!res->error.empty()) {
    o.Set("error", res->error);
    o.Set("code", res->code);
  }
  return o;
}

// closeEditor(slot[, onWait])
Napi::Value CloseEditor(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (!gStarted) return Napi::Boolean::New(env, true);
  const HostThread::Wait wait = jsWait(info);
  auto r = gHost.call([s](HostThread::Job&) { closeEditorOnHost(*s); }, gTimeouts.shortOp, &wait);
  if (!hostOk(env, r)) return env.Undefined();
  return Napi::Boolean::New(env, true);
}

// getState(slot[, onWait]) → Buffer
Napi::Value GetState(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (!hostStarted(env)) return env.Undefined();
  struct Out {
    bool ok = false;
    std::string blob, err;
  };
  auto out = std::make_shared<Out>();
  const HostThread::Wait wait = jsWait(info);
  auto r = gHost.call([s, out](HostThread::Job&) { out->ok = getStateOnHost(*s, out->blob, out->err); },
                      gTimeouts.state, &wait);
  if (!hostOk(env, r)) return env.Undefined();
  if (!out->ok) {
    throwError(env, out->err, s->crashed ? "crashed" : "no_plugin");
    return env.Undefined();
  }
  return Napi::Buffer<char>::Copy(env, out->blob.data(), out->blob.size());
}

// setState(slot, Buffer[, onWait]) → accepted
Napi::Value SetState(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (info.Length() < 2 || !info[1].IsBuffer()) {
    Napi::TypeError::New(env, "setState(slot, Buffer)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  if (!hostStarted(env)) return env.Undefined();
  auto buf = info[1].As<Napi::Buffer<char>>();
  auto blob = std::make_shared<std::string>(buf.Data(), buf.Length());
  struct Out {
    bool ok = false;
    std::string err;
  };
  auto out = std::make_shared<Out>();
  const HostThread::Wait wait = jsWait(info);
  auto r = gHost.call([s, blob, out](HostThread::Job&) { out->ok = setStateOnHost(*s, *blob, out->err); },
                      gTimeouts.state, &wait);
  if (!hostOk(env, r)) return env.Undefined();
  if (!out->ok && (s->crashed || s->hung)) {
    throwError(env, out->err, s->crashed ? "crashed" : "hung");
    return env.Undefined();
  }
  return Napi::Boolean::New(env, out->ok);
}

// Never calls the plugin (safe to poll)
Napi::Value Status(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  uint32_t processed;
  {
    std::lock_guard<std::mutex> rl(s->ring);
    processed = s->processed;
  }
  auto o = Napi::Object::New(env);
  o.Set("loaded", s->loaded.load());
  o.Set("active", s->active.load());
  o.Set("crashed", s->crashed.load());
  o.Set("hung", s->hung.load() || stuckInProcess(*s));
  o.Set("editorOpen", s->editorOpen.load());
  o.Set("processed", static_cast<double>(processed));
  o.Set("latency", s->latency.load());
  o.Set("latencyChanged", s->latencyChanged.exchange(false));
  o.Set("busy", gHost.stalled());
  o.Set("dialog", gHost.waitsForUser());  // a plugin window waits for the user
  o.Set("releaseLater", s->releaseLater.load());  // a page's plugin left behind, unloaded once the host answers
  return o;
}

// Counters for diagnostics and tests (never calls a plugin)
Napi::Value DebugInfo(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  auto o = Napi::Object::New(env);
  size_t live;
  {
    std::lock_guard<std::mutex> lk(gEnvLock);
    live = gLiveEnvs.size();
  }
  EnvData* ed = envData(env);
  o.Set("env", static_cast<double>(ed ? ed->id : 0));
  o.Set("liveEnvs", static_cast<double>(live));
  o.Set("audioWakeups", static_cast<double>(gAudioWakeups.load()));
  o.Set("envCleanups", static_cast<double>(gEnvCleanups.load()));
  o.Set("orphansFreed", static_cast<double>(gOrphansFreed.load()));
  o.Set("abandoned", static_cast<double>(gAbandonedCount.load()));
  o.Set("stalled", gHost.stalled());
  o.Set("heldTasks", static_cast<double>(gHost.heldTasks()));
  o.Set("heldPings", static_cast<double>(gHost.heldPings()));
  o.Set("dialog", gHost.dialogOpen());
  o.Set("otherThreadWindow", otherThreadWindowShown(gHost.tid()));
  o.Set("hostWindow", pluginWindowShown(gHost.tid()));  // a plugin window shown on the host thread
  o.Set("releasedLater", static_cast<double>(gReleasedLater.load()));
  o.Set("recoveries", static_cast<double>(gRecoveries.load()));
  o.Set("windowsClosed", static_cast<double>(gWindowsClosed.load()));
  HWND owner = gOwner.load();
  o.Set("owner", owner != nullptr);
  o.Set("ownerEnabled", !owner || !IsWindow(owner) || IsWindowEnabled(owner) != FALSE);
  o.Set("dpiAwareness", gHost.dpiAwareness());
  o.Set("started", gStarted);
  return o;
}

// Unloads this page's plugins and detaches its rings. The threads keep
// running (idle) for the next page.
Napi::Value Shutdown(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  EnvData* ed = envData(env);
  std::lock_guard<std::mutex> lk(gLifecycle);
  if (ed) {
    releaseSlots(ed->id, env, false);
    ed->inited = false;
  }
  return env.Undefined();
}

Napi::Object ModuleInit(Napi::Env env, Napi::Object exports) {
  // one EnvData per JS environment (each page worker that loads the module)
  if (!env.GetInstanceData<EnvData>()) {
    auto* ed = new EnvData();
    ed->id = gNextEnvId++;
    env.SetInstanceData<EnvData>(ed);
    {
      std::lock_guard<std::mutex> lk(gEnvLock);
      gLiveEnvs.insert(ed->id);
    }
    // the worker is going away (page reload, worker.terminate()): free its
    // slots before its SharedArrayBuffers can be freed
    uint64_t id = ed->id;
    env.AddCleanupHook([id]() { onEnvGone(id); });
  }
  exports.Set("init", Napi::Function::New(env, Init));
  exports.Set("scan", Napi::Function::New(env, Scan));
  exports.Set("scanOne", Napi::Function::New(env, ScanOne));
  exports.Set("attach", Napi::Function::New(env, Attach));
  exports.Set("load", Napi::Function::New(env, Load));
  exports.Set("unload", Napi::Function::New(env, Unload));
  exports.Set("openEditor", Napi::Function::New(env, OpenEditor));
  exports.Set("closeEditor", Napi::Function::New(env, CloseEditor));
  exports.Set("getState", Napi::Function::New(env, GetState));
  exports.Set("setState", Napi::Function::New(env, SetState));
  exports.Set("status", Napi::Function::New(env, Status));
  exports.Set("shutdown", Napi::Function::New(env, Shutdown));
  exports.Set("debugInfo", Napi::Function::New(env, DebugInfo));
  exports.Set("ringHeaderInts", Napi::Number::New(env, RING_HDR_INTS));
  exports.Set("apiVersion", Napi::Number::New(env, API_VERSION));
  return exports;
}

}  // namespace

NODE_API_MODULE(openmix_vsthost, ModuleInit)
