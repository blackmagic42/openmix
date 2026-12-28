// XInput 1.4 and Sony HID, sampled together every 4 ms. Empty XInput ports
// are only probed by the two-second discovery pass: that call is slow.
#include "sys/gamepad.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

#include "sys/tasks.h"
#include "sys/win/win.h"

#include <Xinput.h>
#include <hidsdi.h>
#include <setupapi.h>

namespace omapp::sys {
namespace {

constexpr size_t kQueueSize = 512;
constexpr float kDeadzone = 0.18f;

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

float signedAxis(SHORT value) {
  return value < 0 ? static_cast<float>(value) / 32768.0f : static_cast<float>(value) / 32767.0f;
}

float hidAxis(uint8_t value) { return std::clamp((static_cast<float>(value) - 127.5f) / 127.5f, -1.0f, 1.0f); }

class SampleQueue {
 public:
  bool push(const GamepadSample& sample) {
    const size_t write = write_.load(std::memory_order_relaxed);
    const size_t next = (write + 1) % kQueueSize;
    if (next == read_.load(std::memory_order_acquire)) return false;
    samples_[write] = sample;
    write_.store(next, std::memory_order_release);
    return true;
  }
  bool pop(GamepadSample& sample) {
    const size_t read = read_.load(std::memory_order_relaxed);
    if (read == write_.load(std::memory_order_acquire)) return false;
    sample = samples_[read];
    read_.store((read + 1) % kQueueSize, std::memory_order_release);
    return true;
  }

 private:
  std::array<GamepadSample, kQueueSize> samples_{};
  std::atomic<size_t> read_{0}, write_{0};
};

using XInputStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);

struct Device {
  enum class Kind : uint8_t { None, XInput, Hid } kind = Kind::None;
  int slot = 0, port = 0, sony = 0;  // sony: 1 = DS4, 2 = DualSense
  std::string path, name;
  HANDLE handle = INVALID_HANDLE_VALUE, event = nullptr;
  OVERLAPPED overlapped{};
  bool pending = false;
  std::array<uint8_t, 1024> report{};
  GamepadSample last;
};

}  // namespace

struct Gamepads::Impl {
  std::function<void()> wake;
  std::thread thread;
  std::mutex mutex;
  std::condition_variable cv;
  std::atomic<bool> running{false};
  SampleQueue queue;
  std::array<Device, kGamepadSlots> devices_{};
  std::vector<GamepadEndpoint> published;
  std::atomic<uint64_t> revision{0};
  HMODULE xinput = nullptr;
  XInputStateFn getState = nullptr, getStateEx = nullptr;

  int freeSlot() const {
    for (int i = 0; i < kGamepadSlots; i++) {
      if (devices_[static_cast<size_t>(i)].kind == Device::Kind::None) return i;
    }
    return -1;
  }

  bool activeXInput(int port) const {
    return std::any_of(devices_.begin(), devices_.end(), [&](const Device& d) { return d.kind == Device::Kind::XInput && d.port == port; });
  }

  void publishEndpoints() {
    std::vector<GamepadEndpoint> next;
    for (const Device& d : devices_) {
      if (d.kind != Device::Kind::None) next.push_back({d.slot, d.name});
    }
    bool changed = next.size() != published.size();
    for (size_t i = 0; !changed && i < next.size(); i++) changed = next[i].index != published[i].index || next[i].name != published[i].name;
    if (!changed) return;
    {
      std::lock_guard lock(mutex);
      published = std::move(next);
    }
    revision.fetch_add(1, std::memory_order_release);
    if (wake) wake();
  }

  void closeHid(Device& d) {
    if (d.handle != INVALID_HANDLE_VALUE) {
      if (d.pending) CancelIoEx(d.handle, &d.overlapped);
      CloseHandle(d.handle);
    }
    if (d.event) CloseHandle(d.event);
    d.handle = INVALID_HANDLE_VALUE;
    d.event = nullptr;
    d.pending = false;
  }

  void remove(Device& d, bool tell) {
    const int slot = d.slot;
    const bool had = d.kind != Device::Kind::None;
    closeHid(d);
    if (had && tell) {
      GamepadSample sample{};
      sample.index = slot;
      sample.connected = false;
      sample.at = steadySeconds();
      queue.push(sample);
      if (wake) wake();
    }
    d.kind = Device::Kind::None;
    d.port = 0;
    d.sony = 0;
    d.path.clear();
    d.name.clear();
    d.last = {};
    d.last.index = slot;
    d.overlapped = {};
  }

  void publish(Device& d, const GamepadSample& state, bool force) {
    const bool buttons = force || state.buttons != d.last.buttons;
    bool stick = false, wasStick = false;
    for (const float axis : state.axes) stick = stick || std::fabs(axis) > kDeadzone;
    for (const float axis : d.last.axes) wasStick = wasStick || std::fabs(axis) > kDeadzone;
    if (!buttons && !stick && !wasStick) return;
    queue.push(state);
    d.last = state;
    if (wake) wake();
  }

  void fromXInput(Device& d, const XINPUT_GAMEPAD& pad, double now) {
    GamepadSample state;
    state.index = d.slot;
    state.connected = true;
    state.at = now;
    auto& b = state.buttons;
    b[0] = (pad.wButtons & XINPUT_GAMEPAD_A) != 0;
    b[1] = (pad.wButtons & XINPUT_GAMEPAD_B) != 0;
    b[2] = (pad.wButtons & XINPUT_GAMEPAD_X) != 0;
    b[3] = (pad.wButtons & XINPUT_GAMEPAD_Y) != 0;
    b[4] = (pad.wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
    b[5] = (pad.wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) != 0;
    b[6] = pad.bLeftTrigger > 127;
    b[7] = pad.bRightTrigger > 127;
    b[8] = (pad.wButtons & XINPUT_GAMEPAD_BACK) != 0;
    b[9] = (pad.wButtons & XINPUT_GAMEPAD_START) != 0;
    b[10] = (pad.wButtons & XINPUT_GAMEPAD_LEFT_THUMB) != 0;
    b[11] = (pad.wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) != 0;
    b[12] = (pad.wButtons & XINPUT_GAMEPAD_DPAD_UP) != 0;
    b[13] = (pad.wButtons & XINPUT_GAMEPAD_DPAD_DOWN) != 0;
    b[14] = (pad.wButtons & XINPUT_GAMEPAD_DPAD_LEFT) != 0;
    b[15] = (pad.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT) != 0;
    // XInputGetStateEx, ordinal 100, is the only public-driver route to Guide.
    b[16] = (pad.wButtons & 0x0400) != 0;
    state.axes = {signedAxis(pad.sThumbLX), -signedAxis(pad.sThumbLY), signedAxis(pad.sThumbRX), -signedAxis(pad.sThumbRY)};
    publish(d, state, d.last.connected == false);
  }

  bool decodeSony(Device& d, DWORD count, double now) {
    if (count < 12) return false;
    const uint8_t* const report = d.report.data();
    int base = -1;
    if (report[0] == 0x01 || report[0] == 0x02) base = 0;  // USB and short reports
    else if (d.sony == 1 && report[0] == 0x11) base = 2;  // DS4 extended Bluetooth report
    else if (d.sony == 2 && report[0] == 0x31) base = 1;  // DualSense extended Bluetooth report
    if (base < 0 || static_cast<size_t>(base + 10) >= count) return false;
    const uint8_t* const r = report + base;
    GamepadSample state;
    state.index = d.slot;
    state.connected = true;
    state.at = now;
    state.axes = {hidAxis(r[1]), -hidAxis(r[2]), hidAxis(r[3]), -hidAxis(r[4])};
    auto& b = state.buttons;
    const uint8_t dpad = r[5] & 15;
    b[12] = dpad <= 1 || dpad == 7;
    b[15] = dpad >= 1 && dpad <= 3;
    b[13] = dpad >= 3 && dpad <= 5;
    b[14] = dpad >= 5 && dpad <= 7;
    b[2] = (r[5] & 0x10) != 0;
    b[0] = (r[5] & 0x20) != 0;
    b[1] = (r[5] & 0x40) != 0;
    b[3] = (r[5] & 0x80) != 0;
    b[4] = (r[6] & 0x01) != 0;
    b[5] = (r[6] & 0x02) != 0;
    b[6] = (r[6] & 0x04) != 0 || r[8] > 127;
    b[7] = (r[6] & 0x08) != 0 || r[9] > 127;
    b[8] = (r[6] & 0x10) != 0;
    b[9] = (r[6] & 0x20) != 0;
    b[10] = (r[6] & 0x40) != 0;
    b[11] = (r[6] & 0x80) != 0;
    b[16] = (r[7] & 0x01) != 0;
    publish(d, state, d.last.connected == false);
    return true;
  }

  void readHid(Device& d, double now) {
    for (;;) {
      if (!d.pending) {
        ResetEvent(d.event);
        d.overlapped = {};
        d.overlapped.hEvent = d.event;
        DWORD count = 0;
        if (ReadFile(d.handle, d.report.data(), static_cast<DWORD>(d.report.size()), &count, &d.overlapped)) {
          if (count == 0) return;
          decodeSony(d, count, now);
          continue;
        }
        const DWORD error = GetLastError();
        if (error != ERROR_IO_PENDING) {
          remove(d, true);
          return;
        }
        d.pending = true;
      }
      DWORD count = 0;
      if (GetOverlappedResult(d.handle, &d.overlapped, &count, FALSE)) {
        d.pending = false;
        if (count == 0) return;
        decodeSony(d, count, now);
        continue;
      }
      const DWORD error = GetLastError();
      if (error == ERROR_IO_INCOMPLETE) return;
      remove(d, true);
      return;
    }
  }

  void addXInput(int port, const XINPUT_STATE& state, double now) {
    const int slot = freeSlot();
    if (slot < 0) return;
    Device& d = devices_[static_cast<size_t>(slot)];
    d.slot = slot;
    d.kind = Device::Kind::XInput;
    d.port = port;
    d.name = "Xbox Controller (XInput)";
    d.last = {};
    d.last.index = slot;
    publishEndpoints();
    fromXInput(d, state.Gamepad, now);
  }

  static int sonyKind(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c); });
    if (path.find("vid_054c") == std::string::npos) return 0;
    if (path.find("pid_05c4") != std::string::npos || path.find("pid_09cc") != std::string::npos || path.find("pid_0ba0") != std::string::npos) return 1;
    if (path.find("pid_0ce6") != std::string::npos || path.find("pid_0df2") != std::string::npos) return 2;
    return 0;
  }

  void addHid(const std::wstring& path, int sony, double now) {
    const std::string narrow = win::utf8(path);
    const auto existing = std::find_if(devices_.begin(), devices_.end(), [&](const Device& d) { return d.kind == Device::Kind::Hid && d.path == narrow; });
    if (existing != devices_.end()) return;
    const int slot = freeSlot();
    if (slot < 0) return;
    HANDLE handle = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return;
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event) {
      CloseHandle(handle);
      return;
    }
    HidD_SetNumInputBuffers(handle, 8);
    Device& d = devices_[static_cast<size_t>(slot)];
    d.slot = slot;
    d.kind = Device::Kind::Hid;
    d.sony = sony;
    d.path = narrow;
    d.handle = handle;
    d.event = event;
    wchar_t product[256]{};
    if (HidD_GetProductString(handle, product, static_cast<ULONG>(sizeof product)) && product[0]) d.name = win::utf8(product);
    if (d.name.empty()) d.name = sony == 1 ? "DualShock 4" : "DualSense";
    d.last = {};
    d.last.index = slot;
    publishEndpoints();
    readHid(d, now);
  }

  void discoverHid(double now) {
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_DEVICEINTERFACE | DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return;
    std::vector<std::string> present;
    for (DWORD index = 0;; index++) {
      SP_DEVICE_INTERFACE_DATA data{};
      data.cbSize = sizeof data;
      if (!SetupDiEnumDeviceInterfaces(set, nullptr, &guid, index, &data)) break;
      DWORD needed = 0;
      SetupDiGetDeviceInterfaceDetailW(set, &data, nullptr, 0, &needed, nullptr);
      if (!needed) continue;
      std::vector<uint8_t> bytes(needed);
      auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(bytes.data());
      detail->cbSize = static_cast<DWORD>(sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W));
      if (!SetupDiGetDeviceInterfaceDetailW(set, &data, detail, needed, nullptr, nullptr)) continue;
      const int sony = sonyKind(win::utf8(detail->DevicePath));
      if (!sony) continue;
      present.push_back(win::utf8(detail->DevicePath));
      addHid(detail->DevicePath, sony, now);
    }
    SetupDiDestroyDeviceInfoList(set);
    for (Device& d : devices_) {
      if (d.kind != Device::Kind::Hid) continue;
      if (std::find(present.begin(), present.end(), d.path) == present.end()) remove(d, true);
    }
  }

  void discoverXInput(double now) {
    for (DWORD port = 0; port < XUSER_MAX_COUNT; port++) {
      if (activeXInput(static_cast<int>(port))) continue;
      XINPUT_STATE state{};
      const XInputStateFn query = getStateEx ? getStateEx : getState;
      if (!query || query(port, &state) != ERROR_SUCCESS) continue;
      addXInput(static_cast<int>(port), state, now);
    }
  }

  void loadXInput() {
    xinput = LoadLibraryW(L"xinput1_4.dll");
    if (!xinput) return;
    getState = reinterpret_cast<XInputStateFn>(reinterpret_cast<void*>(GetProcAddress(xinput, "XInputGetState")));
    getStateEx = reinterpret_cast<XInputStateFn>(reinterpret_cast<void*>(GetProcAddress(xinput, MAKEINTRESOURCEA(100))));
    if (!getState && !getStateEx) {
      FreeLibrary(xinput);
      xinput = nullptr;
    }
  }

  void run() {
    loadXInput();
    double discoveryAt = -1000;
    while (running) {
      const double now = steadySeconds();
      if (now - discoveryAt >= 2) {
        discoveryAt = now;
        discoverXInput(now);
        discoverHid(now);
        publishEndpoints();
      }
      for (Device& d : devices_) {
        if (d.kind == Device::Kind::XInput) {
          XINPUT_STATE state{};
          const XInputStateFn query = getStateEx ? getStateEx : getState;
          if (query(static_cast<DWORD>(d.port), &state) != ERROR_SUCCESS) remove(d, true);
          else fromXInput(d, state.Gamepad, now);
        } else if (d.kind == Device::Kind::Hid) {
          readHid(d, now);
        }
      }
      std::unique_lock lock(mutex);
      cv.wait_for(lock, std::chrono::milliseconds(4), [this] { return !running; });
    }
  }

  void start(std::function<void()> onWake) {
    if (running) return;
    wake = std::move(onWake);
    running = true;
    thread = std::thread([this] { run(); });
  }

  void stop() {
    if (!running) return;
    running = false;
    cv.notify_all();
    if (thread.joinable()) thread.join();
    for (Device& d : devices_) remove(d, false);
    if (xinput) FreeLibrary(xinput);
    xinput = nullptr;
    getState = getStateEx = nullptr;
    wake = {};
  }
};

Gamepads::Gamepads() : impl_(std::make_unique<Impl>()) {}
Gamepads::~Gamepads() { stop(); }
void Gamepads::start(std::function<void()> wake) { impl_->start(std::move(wake)); }
void Gamepads::stop() { impl_->stop(); }
bool Gamepads::next(GamepadSample& sample) { return impl_->queue.pop(sample); }
uint64_t Gamepads::revision() const { return impl_->revision.load(std::memory_order_acquire); }

void Gamepads::endpoints(std::vector<GamepadEndpoint>& out) const {
  std::lock_guard lock(impl_->mutex);
  out = impl_->published;
}

}  // namespace omapp::sys
