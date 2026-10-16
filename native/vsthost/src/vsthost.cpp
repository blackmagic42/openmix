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
//  - plugin scans run on a short-lived thread of their own, so a module
//    that hangs while loading cannot block the inserts.
//
// Safety: every call into plugin code runs under SEH. A fault marks the
// plugin as crashed and it is never called again (not even to unload it:
// a crashed plugin is left in memory until OpenMix closes). A process()
// call that does not return marks the deck's slot as hung for the session.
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
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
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
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

constexpr int API_VERSION = 2;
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
// (first-run activation dialogs, big sample libraries).
struct Timeouts {
  DWORD load = 60000;
  DWORD editor = 30000;
  DWORD scan = 30000;   // one module (shell plugins load slowly)
  DWORD state = 10000;
  DWORD shortOp = 5000;
  DWORD quiesce = 2000;  // waiting for process() to return
};
Timeouts gTimeouts;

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

template <class F>
bool guarded(F&& f, Fault* fault = nullptr) {
  using Fn = std::remove_reference_t<F>;
  Fault local;
  Fault* out = fault ? fault : &local;
  void* ctx = const_cast<void*>(static_cast<const void*>(std::addressof(f)));
  int ok = sehRun([](void* c) { (*static_cast<Fn*>(c))(); }, ctx, out);
  if (!ok && out->code == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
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

// Host-thread events that touch plugins (defined with the plugin lifecycle)
void onHostEvent(UINT msg, int slot);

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
// ---------------------------------------------------------------------------
class HostThread {
 public:
  enum Result { kDone, kTimeout, kBusy, kStopped, kFault };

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

  ~HostThread() {
    // the thread lives as long as the process; never std::terminate at exit
    if (thread_.joinable()) thread_.detach();
  }

  bool start(FaultHandler onFault) {
    if (hwnd_) return true;
    if (thread_.joinable()) thread_.join();  // (a previous start that failed: already ended)
    onFault_ = onFault;
    std::promise<void> ready;
    auto fut = ready.get_future();
    thread_ = std::thread([this, &ready] { run(ready); });
    fut.wait();
    return hwnd_ != nullptr;
  }

  HWND hwnd() const { return hwnd_; }
  bool stalled() const { return stalled_.load(); }
  bool onThread() const { return GetCurrentThreadId() == tid_; }
  // (diagnostics) tasks and pings that arrived while plugin code was running
  uint32_t heldTasks() const { return heldTasks_.load(); }
  uint32_t heldPings() const { return heldPings_.load(); }

  // Runs f(job) on the host thread; waits at most `ms`.
  template <class F>
  Result call(F f, DWORD ms) {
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
    std::unique_lock<std::mutex> lk(job->m);
    if (!job->cv.wait_for(lk, std::chrono::milliseconds(ms), [&] { return job->state == 2; })) {
      if (job->committed) {
        // past its point of no return: only bookkeeping is left
        job->cv.wait(lk, [&] { return job->state == 2; });
      } else {
        if (job->state == 0) job->state = 3;
        job->abandoned = true;
        lk.unlock();
        stalled_ = true;
        // (wakes the thread up: back at the top of its loop, it answers again)
        PostMessageW(hwnd_, WM_OM_PING, 0, 0);
        return kTimeout;
      }
    }
    return job->faulted ? kFault : kDone;
  }

 private:
  static LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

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
      {
        std::lock_guard<std::mutex> lk(job->m);
        job->faulted = !ok;
        job->state = 2;
      }
      job->cv.notify_all();
      // out of plugin code: what it held back, and the host answers again
      flushEvents();
      stalled_ = false;
    }
  }

  // A plugin event for a slot: handled now from the top of the loop, held
  // back while plugin code runs (it may be that slot's plugin)
  void event(UINT msg, WPARAM slot) {
    const unsigned kind = msg - WM_OM_CRASHED;
    if (kind >= kEventKinds || slot >= 32) return;
    if (depth_ > 0) {
      events_[kind] |= 1u << slot;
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
      if (!ok && onFault_) {
        depth_ = 1;
        guarded([&] { onFault_(fault, msg.hwnd); });
        depth_ = 0;
      }
      if (got < 0) Sleep(1);
      // back at the top: what plugin code held back meanwhile
      guarded([&] {
        flushEvents();
        drain();
      });
      depth_ = 0;
      stalled_ = false;
    }
  }

  std::thread thread_;
  DWORD tid_ = 0;
  HWND hwnd_ = nullptr;
  std::mutex m_;
  std::deque<std::shared_ptr<Job>> q_;
  std::atomic<bool> stalled_{false};
  FaultHandler onFault_ = nullptr;
  // host thread only: plugin code on the stack (0 = top of the loop), and
  // the events held back meanwhile (one bit per slot and kind)
  int depth_ = 0;
  uint32_t events_[kEventKinds] = {};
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

// Editor window frame: lets the plugin resize its own window
class PlugFrame : public IPlugFrame {
 public:
  HWND hwnd = nullptr;
  tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override {
    if (!hwnd || !r) return kResultFalse;
    RECT rc{0, 0, r->getWidth(), r->getHeight()};
    AdjustWindowRectEx(&rc, GetWindowLongW(hwnd, GWL_STYLE), FALSE, GetWindowLongW(hwnd, GWL_EXSTYLE));
    SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (view) view->onSize(r);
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
  HMODULE hmod = nullptr;   // the plugin's DLL (to attribute faults)
  std::string name;

  // editor (host thread)
  IPtr<IPlugView> view;
  PlugFrame frame;
  HWND editor = nullptr;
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

// diagnostics (debugInfo())
std::atomic<uint64_t> gAudioWakeups{0};
std::atomic<uint32_t> gEnvCleanups{0};
std::atomic<uint32_t> gOrphansFreed{0};
std::atomic<uint32_t> gAbandonedCount{0};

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
// plugin is loaded, a ring is attached and no operation is in progress.
void refreshActive(Slot& s) {
  bool attached;
  {
    std::lock_guard<std::mutex> rl(s.ring);
    attached = s.hdr != nullptr;
  }
  bool on = s.inst && s.inst->processing && attached && !s.crashed && !s.hung && s.busy == 0;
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
  in->frame.hwnd = nullptr;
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
  bool ok = guarded([&] {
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
    in->module = nullptr;    // ExitDll + FreeLibrary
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

// Creates and starts the plugin (runs under SEH). "" = ready.
std::string createInst(Inst& in, const std::string& path, const std::string& uid) {
  std::string err;
  in.module = VST3::Hosting::Module::create(path, err);
  if (!in.module) return err.empty() ? "cannot load module" : err;
  auto factory = in.module->getFactory();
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
  in.hmod = moduleOf(*reinterpret_cast<void* const*>(in.component.get()));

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
    s.crashed = false;
    s.loaded = true;
    s.latency = in->latency;
    s.latencyChanged = false;
    refreshActive(s);
  }
  return r;
}

// Editor window
LRESULT CALLBACK editorProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  auto* s = reinterpret_cast<Slot*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  Inst* in = s ? s->inst : nullptr;
  switch (msg) {
    case WM_SIZE:
      if (in && in->view && !s->crashed && in->view->canResize() == kResultTrue) {
        ViewRect r(0, 0, LOWORD(lp), HIWORD(lp));
        in->view->onSize(&r);
      }
      return 0;
    case WM_CLOSE:
      // closed from the top of the host loop: this can come from inside
      // plugin code (its dialog's message loop), never remove a view there
      if (s && in && in->editor == h) PostMessageW(gHost.hwnd(), WM_OM_CLOSE, s->index, 0);
      else DestroyWindow(h);
      return 0;
  }
  return DefWindowProcW(h, msg, wp, lp);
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
  if (in->editor) {
    ShowWindow(in->editor, SW_SHOWNORMAL);
    SetForegroundWindow(in->editor);
    return {};
  }
  if (!in->controller) return editorFail("this plugin has no editor", "no_editor");
  IPtr<IPlugView> view;
  std::string err;
  ViewRect vr{};
  bool resizable = false;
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
    if (view->getSize(&vr) != kResultTrue || vr.getWidth() <= 0) vr = ViewRect(0, 0, 640, 400);
    resizable = view->canResize() == kResultTrue;
  });
  if (!ok) {
    view.take();
    markCrashed(s);
    return editorFail("the plugin crashed", "crashed");
  }
  if (!err.empty()) return editorFail(err.c_str(), "no_editor");
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = editorProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"OpenMixVstEditor";
    RegisterClassW(&wc);
    registered = true;
  }
  DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
  if (resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
  RECT rc{0, 0, vr.getWidth(), vr.getHeight()};
  AdjustWindowRectEx(&rc, style, FALSE, 0);
  std::string utf8 = in->name + " \xE2\x80\x94 OpenMix";
  std::wstring title(MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, title.data(), static_cast<int>(title.size()));
  HWND h = CreateWindowExW(0, L"OpenMixVstEditor", title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                           rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!h) {
    if (!guarded([&] { view = nullptr; })) {
      view.take();
      markCrashed(s);
    }
    return editorFail("cannot create the editor window", "editor_failed");
  }
  SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&s));
  in->editor = h;
  in->frame.hwnd = h;
  tresult attached = kResultFalse;
  ok = guarded([&] {
    view->setFrame(&in->frame);
    attached = view->attached(h, kPlatformTypeHWND);
    if (attached != kResultTrue) {
      view->setFrame(nullptr);
      view = nullptr;
    }
  });
  if (!ok) {
    in->view = std::move(view);
    markCrashed(s);
    abandonEditor(s, in);
    return editorFail("the plugin crashed", "crashed");
  }
  if (attached != kResultTrue) {
    in->editor = nullptr;
    in->frame.hwnd = nullptr;
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    DestroyWindow(h);
    return editorFail("the editor refused to open", "editor_failed");
  }
  in->view = std::move(view);
  s.editorOpen = true;
  // (showing it sends WM_SIZE: the plugin's onSize runs)
  if (!guarded([&] { ShowWindow(h, SW_SHOWNORMAL); })) {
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
    if ((m && in->hmod == m) || (root && in->editor == root)) {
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
    case WM_OM_CLOSE:
      closeEditorOnHost(s);
      break;
  }
}

LRESULT CALLBACK HostThread::wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  auto* self = reinterpret_cast<HostThread*>(GetWindowLongPtrW(h, GWLP_USERDATA));
  switch (msg) {
    case WM_OM_TASK:
      if (self) self->drain();
      return 0;
    case WM_OM_PING:
      // (delivered by a plugin's own message loop while its code still
      // runs: the host does not answer yet)
      if (self && self->depth_ == 0) self->stalled_ = false;
      else if (self) self->heldPings_++;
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
struct Found {
  std::string path, name, vendor, uid, subCategories;
};

struct ScanResult {
  std::vector<Found> found;
  std::string error;
  std::string source;  // "moduleinfo" | "module"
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
    *holder = VST3::Hosting::Module::create(path, err);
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

ScanResult scanOne(const std::string& path, DWORD timeoutMs) {
  ScanResult r;
  if (scanModuleInfo(path, r.found)) {
    r.source = "moduleinfo";
    return r;
  }
  auto job = std::make_shared<ScanJob>();
  try {
    std::thread(scanThread, job, path).detach();
  } catch (...) {
    r.error = "cannot start the scan";
    return r;
  }
  std::unique_lock<std::mutex> lk(job->m);
  if (!job->cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return job->done; })) {
    // the module hangs: its thread is left behind, the scan goes on
    r.timedOut = true;
    r.source = "module";
    r.error = "the plugin did not respond";
    return r;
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

// Frees what environment `envId` left in the slots (page reload, worker
// end…): its rings (their SharedArrayBuffers die with it) and its plugins.
// onlyOrphans: what environments that no longer exist left behind instead.
// Caller holds gLifecycle.
void releaseSlots(uint64_t envId, napi_env env, bool onlyOrphans) {
  for (auto& s : gSlots) {
    bool ring, plugin;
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
      gHost.call([ps](HostThread::Job&) { unloadOnHost(*ps); }, gTimeouts.shortOp * 2);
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
  }
  EnvData* ed = envData(env);
  std::lock_guard<std::mutex> lk(gLifecycle);
  if (!gStarted) {
    gSampleRate = rate;
    gBlock = block;
    QueryPerformanceFrequency(&gQpcFreq);
    if (!gWake) gWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!gHost.start(onDispatchFault)) {
      throwError(env, "cannot start the VST host thread", "stopped");
      return env.Undefined();
    }
    auto r = gHost.call(
        [](HostThread::Job&) {
          gHostApp = owned(new HostApplication());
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

// scanOne(path[, timeoutMs]) → { plugins, source, error?, crashed?, timedOut? }
Napi::Value ScanOne(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  if (info.Length() < 1 || !info[0].IsString()) {
    Napi::TypeError::New(env, "scanOne(path)").ThrowAsJavaScriptException();
    return env.Undefined();
  }
  std::string path = info[0].As<Napi::String>().Utf8Value();
  DWORD ms = info.Length() > 1 && info[1].IsNumber() ? std::max<DWORD>(100, info[1].ToNumber().Uint32Value()) : gTimeouts.scan;
  ScanResult r = scanOne(path, ms);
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

// load(slot, path, uid) → { ok, name, latency, inputs, outputs } | { ok:false, error, code }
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
  auto r = gHost.call([s, path, uid, res](HostThread::Job& job) { *res = loadOnHost(*s, path, uid, job); },
                      gTimeouts.load);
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

Napi::Value Unload(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (!gStarted) return Napi::Boolean::New(env, true);
  auto out = std::make_shared<std::string>();
  auto r = gHost.call([s, out](HostThread::Job&) { *out = unloadOnHost(*s); }, gTimeouts.shortOp * 2);
  if (!hostOk(env, r)) return env.Undefined();
  if (*out == "hung") {
    throwError(env, "the plugin is not responding", "hung");
    return env.Undefined();
  }
  return Napi::Boolean::New(env, true);
}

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
  }
  auto res = std::make_shared<EditorError>();
  auto r = gHost.call([s, owner, res](HostThread::Job&) { *res = openEditorOnHost(*s, owner); }, gTimeouts.editor);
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

Napi::Value CloseEditor(const Napi::CallbackInfo& info) {
  Napi::Env env = info.Env();
  Slot* s = slotArg(info);
  if (!s) return env.Undefined();
  if (!gStarted) return Napi::Boolean::New(env, true);
  auto r = gHost.call([s](HostThread::Job&) { closeEditorOnHost(*s); }, gTimeouts.shortOp);
  if (!hostOk(env, r)) return env.Undefined();
  return Napi::Boolean::New(env, true);
}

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
  auto r = gHost.call([s, out](HostThread::Job&) { out->ok = getStateOnHost(*s, out->blob, out->err); },
                      gTimeouts.state);
  if (!hostOk(env, r)) return env.Undefined();
  if (!out->ok) {
    throwError(env, out->err, s->crashed ? "crashed" : "no_plugin");
    return env.Undefined();
  }
  return Napi::Buffer<char>::Copy(env, out->blob.data(), out->blob.size());
}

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
  auto r = gHost.call([s, blob, out](HostThread::Job&) { out->ok = setStateOnHost(*s, *blob, out->err); },
                      gTimeouts.state);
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
