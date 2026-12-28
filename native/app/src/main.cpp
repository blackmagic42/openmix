// OpenMix for Windows: the command line, one copy at a time, then the window
// (owner: app).
//
//   OpenMix.exe [--data DIR] [--folder DIR] [--no-sound] [--trace [NAMES]]
//     --data      settings, library and log somewhere else than in %APPDATA%\OpenMix
//     --folder    shown at the start instead of the last one
//     --no-sound  a silent sound card, for the tests
//     --trace     detailed traces in openmix-trace.log, all or some of them:
//                 audio,deck,engine,load,midi,phone,cloud,vst,picture
//   OpenMix.exe --analyse
//     the analysis of the tracks, which the application runs beside itself
//   OpenMix.exe --erase-data [--data DIR]
//     what OpenMix keeps on this PC goes, without a window: 0 = done (the uninstaller)
#include "window/win/window.h"

#include <ole2.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <string_view>

#include "sys/trace.h"
#include "sys/win/crash.h"
#include "view/privacy.h"

using namespace omapp;

namespace {

std::string fullPath(const wchar_t* path) {
  std::wstring out(GetFullPathNameW(path, 0, nullptr, nullptr), L'\0');
  out.resize(GetFullPathNameW(path, static_cast<DWORD>(out.size()), out.data(), nullptr));
  return win::utf8(out);
}

AppOptions optionsOf(int count, wchar_t** args) {
  AppOptions o;
  const std::string roaming = sys::place(sys::Place::AppData);
  o.dataDir = sys::join(roaming, "OpenMix");
  o.electronCache = sys::join(sys::join(roaming, "Turbo Mix"), "turbo-mix-cache.json");
  for (int i = 1; i < count; i++) {
    const std::wstring_view a = args[i];
    if (a == L"--data" && i + 1 < count) o.dataDir = fullPath(args[++i]);
    else if (a == L"--folder" && i + 1 < count) o.libraryFolder = fullPath(args[++i]);
    else if (a == L"--no-sound") o.engine.nullDevice = true;
    else if (a == L"--trace") {
      const bool named = i + 1 < count && std::wstring_view(args[i + 1]).substr(0, 2) != L"--";
      o.traces = traceBits(named ? win::utf8(args[++i]) : std::string());
      if (!o.traces) o.traces = kAllTraces;  // too much is better than nothing for a name badly written
    }
  }
  o.tempDir = sys::join(o.dataDir, "temp");
  o.helper = sys::exePath();
  o.engine.dataDir = o.dataDir;
  o.engine.maxPcmBytes = sys::physicalMemory() / 5 * 2;
  o.engine.nullConfig.sampleRate = 48000;
  o.engine.nullConfig.channels = 2;
  o.engine.nullConfig.blockFrames = 480;
  o.engine.nullConfig.realtime = true;
  return o;
}

enum class Copy { First, Second, Stuck };

// Two copies would write over each other's library: the second one shows the first, or waits for it to end.
Copy claim(uint64_t data) {
  const HANDLE mutex = CreateMutexW(nullptr, TRUE, win::wide(format("Local\\OpenMix-%016llx", static_cast<unsigned long long>(data))).c_str());
  if (!mutex || GetLastError() != ERROR_ALREADY_EXISTS) return Copy::First;  // kept until the process ends
  for (int i = 0; i < 100; i++) {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, kWindowClass, nullptr)) != nullptr;) {
      if (reinterpret_cast<uintptr_t>(GetPropW(h, kWindowData)) != data || !IsWindowVisible(h)) continue;
      if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
      SetForegroundWindow(h);
      return Copy::Second;
    }
    const DWORD r = WaitForSingleObject(mutex, 100);
    if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) return Copy::First;
  }
  return Copy::Stuck;
}

int fail(const std::string& text) {
  MessageBoxW(nullptr, win::wide(text).c_str(), L"OpenMix", MB_OK | MB_ICONERROR);
  return 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int show) {
  int count = 0;
  wchar_t** const args = CommandLineToArgvW(GetCommandLineW(), &count);
  SetErrorMode(SEM_FAILCRITICALERRORS);  // no box for a drive without a disc
  if (count > 1 && std::wstring_view(args[1]) == L"--analyse") return runHelper();
  const bool erase = count > 1 && std::wstring_view(args[1]) == L"--erase-data";
  AppOptions options = optionsOf(count, args);
  LocalFree(args);

  setLanguage(sys::language());
  sys::makeDirs(options.dataDir);
  win::watchCrashes(options.dataDir);
  const uint64_t data = makeId(sys::lower(options.dataDir));
  const Copy copy = claim(data);
  if (erase) return copy == Copy::First && eraseData(options.dataDir) ? 0 : 1;
  if (copy == Copy::Second) return 0;
  if (copy == Copy::Stuck) return fail(std::string(tr("app_already_running")));

  SetCurrentProcessExplicitAppUserModelID(L"org.openmix.app");
  if (FAILED(OleInitialize(nullptr))) return fail(tr("app_start_failed", {{"error", "OleInitialize"}}));
  std::string error;
  const bool ok = Window().run(std::move(options), show, data, &error);
  OleUninitialize();
  return ok ? 0 : fail(tr("app_start_failed", {{"error", error}}));
}
