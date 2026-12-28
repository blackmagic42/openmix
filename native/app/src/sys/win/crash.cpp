#include "sys/win/crash.h"

#include "sys/win/win.h"

#include <dbghelp.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>

#include "sys/sys.h"
#include "sys/tasks.h"

namespace omapp::win {

namespace {

constexpr DWORD kEnded = 0xE04F4D01;  // ours: the program ended itself
constexpr size_t kPath = 1024;

wchar_t folderPath[kPath];
EXCEPTION_POINTERS* cause = nullptr;
DWORD causeThread = 0;

// On a thread of its own: the one that crashed may have no stack left. No
// memory is allocated before the dump is written, the heap may be damaged.
DWORD WINAPI writeDump(void*) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t path[kPath + 40];
  swprintf_s(path, L"%s\\crash-%04d%02d%02d-%02d%02d%02d.dmp", folderPath, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
  const HMODULE lib = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  const auto write = lib ? reinterpret_cast<decltype(&MiniDumpWriteDump)>(reinterpret_cast<void*>(GetProcAddress(lib, "MiniDumpWriteDump"))) : nullptr;
  bool written = false;
  const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION info{causeThread, cause, FALSE};
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
    written = write && write(GetCurrentProcess(), GetCurrentProcessId(), file, type, &info, nullptr, nullptr);
    CloseHandle(file);
  }
  const EXCEPTION_RECORD& e = *cause->ExceptionRecord;
  HMODULE module = nullptr;
  wchar_t name[kPath] = L"?";
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(e.ExceptionAddress), &module);
  if (module) GetModuleFileNameW(module, name, static_cast<DWORD>(kPath));
  logLine(format("crash: 0x%08lx at %s+0x%llx, thread %lu%s", static_cast<unsigned long>(e.ExceptionCode), sys::fileName(utf8(name)).c_str(),
                 static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(e.ExceptionAddress) - reinterpret_cast<uintptr_t>(module)),
                 static_cast<unsigned long>(causeThread), written ? "" : ", no dump"));
  return 0;
}

LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
  static std::atomic<bool> once{false};
  if (once.exchange(true)) return EXCEPTION_CONTINUE_SEARCH;
  cause = e;
  causeThread = GetCurrentThreadId();
  if (const HANDLE thread = CreateThread(nullptr, 0, writeDump, nullptr, 0, nullptr)) {
    WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
  }
  return EXCEPTION_CONTINUE_SEARCH;  // Windows keeps its own report
}

[[noreturn]] void ended() {
  RaiseException(kEnded, EXCEPTION_NONCONTINUABLE, 0, nullptr);
  std::_Exit(3);
}

}  // namespace

void watchCrashes(const std::string& folder) {
  wcsncpy_s(folderPath, wide(folder).c_str(), _TRUNCATE);
  SetUnhandledExceptionFilter(crashed);
  std::signal(SIGABRT, [](int) { ended(); });  // an exception nobody caught, on any thread
  _set_purecall_handler(ended);
  _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { ended(); });
  // What a stack overflow leaves to the lines above.
  ULONG stack = 64 * 1024;
  SetThreadStackGuarantee(&stack);
}

}  // namespace omapp::win
