#include "sys/sys.h"

#include "sys/win/win.h"

#include <knownfolders.h>
#include <psapi.h>
#include <share.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

using Microsoft::WRL::ComPtr;

namespace omapp {

namespace win {

std::wstring wide(std::string_view s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

std::string utf8(std::wstring_view w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

namespace {
std::atomic<HWND> mainHwnd{nullptr};
}
void setMainWindow(HWND h) { mainHwnd = h; }
HWND mainWindow() { return mainHwnd; }

}  // namespace win

namespace sys {

using win::utf8;
using win::wide;

namespace {

struct Handle {
  HANDLE h = nullptr;
  Handle() = default;
  explicit Handle(HANDLE v) : h(v == INVALID_HANDLE_VALUE ? nullptr : v) {}
  ~Handle() { close(); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  void close() {
    if (h) CloseHandle(h);
    h = nullptr;
  }
  explicit operator bool() const { return h != nullptr; }
};

// Beyond 260 characters too.
std::wstring longPath(const std::string& path) {
  std::wstring w = wide(path);
  std::replace(w.begin(), w.end(), L'/', L'\\');
  if (w.size() < 240 || w.rfind(L"\\\\", 0) == 0) return w;
  return L"\\\\?\\" + w;
}

double unixOf(const FILETIME& ft) {
  const uint64_t v = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
  return static_cast<double>(v) / 1e7 - 11644473600.0;
}

}  // namespace

bool list(const std::string& dir, std::vector<Entry>& out) {
  out.clear();
  WIN32_FIND_DATAW f;
  const HANDLE h = FindFirstFileExW(longPath(join(dir, "*")).c_str(), FindExInfoBasic, &f, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
  if (h == INVALID_HANDLE_VALUE) return false;
  do {
    if (f.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) continue;
    // A folder with its own icon is marked system, and VST3 bundles have one: only files are left out.
    if ((f.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) && !(f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    if (f.cFileName[0] == L'.' && (f.cFileName[1] == 0 || (f.cFileName[1] == L'.' && f.cFileName[2] == 0))) continue;
    Entry e;
    e.name = utf8(f.cFileName);
    e.path = join(dir, e.name);
    e.dir = (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    e.size = (static_cast<uint64_t>(f.nFileSizeHigh) << 32) | f.nFileSizeLow;
    e.modified = unixOf(f.ftLastWriteTime);
    out.push_back(std::move(e));
  } while (FindNextFileW(h, &f));
  FindClose(h);
  return true;
}

bool info(const std::string& path, Entry& out) {
  WIN32_FILE_ATTRIBUTE_DATA f{};
  if (path.empty() || !GetFileAttributesExW(longPath(path).c_str(), GetFileExInfoStandard, &f)) return false;
  out.name = fileName(path);
  out.path = path;
  out.dir = (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  out.size = (static_cast<uint64_t>(f.nFileSizeHigh) << 32) | f.nFileSizeLow;
  out.modified = unixOf(f.ftLastWriteTime);
  return true;
}

bool exists(const std::string& path) { return !path.empty() && GetFileAttributesW(longPath(path).c_str()) != INVALID_FILE_ATTRIBUTES; }

bool readFile(const std::string& path, std::string& out, size_t limit) {
  out.clear();
  Handle f(CreateFileW(longPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                       FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
  LARGE_INTEGER size;
  if (!f || !GetFileSizeEx(f.h, &size) || static_cast<uint64_t>(size.QuadPart) > limit) return false;
  out.resize(static_cast<size_t>(size.QuadPart));
  size_t at = 0;
  while (at < out.size()) {
    DWORD n = 0;
    if (!::ReadFile(f.h, out.data() + at, static_cast<DWORD>(std::min<size_t>(out.size() - at, 16u << 20)), &n, nullptr) || n == 0) return false;
    at += n;
  }
  return true;
}

bool writeFile(const std::string& path, std::string_view data) {
  const std::wstring target = longPath(path);
  const std::wstring aside = target + L".tmp";
  {
    Handle f(CreateFileW(aside.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!f) return false;
    size_t at = 0;
    while (at < data.size()) {
      DWORD n = 0;
      if (!::WriteFile(f.h, data.data() + at, static_cast<DWORD>(std::min<size_t>(data.size() - at, 16u << 20)), &n, nullptr) || n == 0) return false;
      at += n;
    }
    if (!FlushFileBuffers(f.h)) return false;
  }
  return MoveFileExW(aside.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool appendFile(const std::string& path, std::string_view data) {
  Handle f(CreateFileW(longPath(path).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!f) return false;
  size_t at = 0;
  while (at < data.size()) {
    DWORD n = 0;
    if (!::WriteFile(f.h, data.data() + at, static_cast<DWORD>(std::min<size_t>(data.size() - at, 16u << 20)), &n, nullptr) || n == 0) return false;
    at += n;
  }
  return FlushFileBuffers(f.h) != 0;
}

bool makeDirs(const std::string& path) {
  const int r = SHCreateDirectoryExW(nullptr, longPath(path).c_str(), nullptr);
  return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

bool moveFile(const std::string& from, const std::string& to) {
  return MoveFileExW(longPath(from).c_str(), longPath(to).c_str(), MOVEFILE_COPY_ALLOWED) != 0;
}

bool copyFile(const std::string& from, const std::string& to) { return CopyFileW(longPath(from).c_str(), longPath(to).c_str(), TRUE) != 0; }

bool removeFile(const std::string& path) { return DeleteFileW(longPath(path).c_str()) != 0; }

bool removeTree(const std::string& dir) {
  const std::wstring at = longPath(dir);
  const DWORD kind = GetFileAttributesW(at.c_str());
  if (kind == INVALID_FILE_ATTRIBUTES) return !dir.empty();
  if (!(kind & FILE_ATTRIBUTE_DIRECTORY)) return removeFile(dir);
  bool all = true;
  if (!(kind & FILE_ATTRIBUTE_REPARSE_POINT)) {
    std::vector<std::string> inside;
    WIN32_FIND_DATAW f;
    const HANDLE h = FindFirstFileW(longPath(join(dir, "*")).c_str(), &f);
    if (h != INVALID_HANDLE_VALUE) {
      do {
        if (std::wstring_view(f.cFileName) != L"." && std::wstring_view(f.cFileName) != L"..") inside.push_back(join(dir, utf8(f.cFileName)));
      } while (FindNextFileW(h, &f));
      FindClose(h);
    }
    for (const std::string& path : inside) all = removeTree(path) && all;
  }
  return RemoveDirectoryW(at.c_str()) != 0 && all;
}

std::FILE* createFile(const std::string& path) {
  std::FILE* f = nullptr;
  return _wfopen_s(&f, longPath(path).c_str(), L"wb") == 0 ? f : nullptr;
}

std::FILE* openFile(const std::string& path) { return _wfsopen(longPath(path).c_str(), L"rb", _SH_DENYNO); }

bool recycle(const std::string& path) {
  if (!exists(path)) return false;
  std::wstring from = wide(path);
  from.push_back(L'\0');  // the list ends with an empty name
  SHFILEOPSTRUCTW op{};
  op.hwnd = win::mainWindow();
  op.wFunc = FO_DELETE;
  op.pFrom = from.c_str();
  op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT |
              FOF_WANTNUKEWARNING;  // Windows asks before erasing for good, on a drive without a bin
  return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

void appendLog(const std::string& path, const std::string& line) {
  Handle f(CreateFileW(longPath(path).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!f) return;
  SYSTEMTIME t;
  GetLocalTime(&t);
  char stamp[40];
  std::snprintf(stamp, sizeof stamp, "%04d-%02d-%02d %02d:%02d:%02d.%03d ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
  const std::string text = stamp + line + "\r\n";
  DWORD n = 0;
  ::WriteFile(f.h, text.data(), static_cast<DWORD>(text.size()), &n, nullptr);
}

std::string fileName(const std::string& path) {
  const size_t i = path.find_last_of("\\/");
  return i == std::string::npos ? path : path.substr(i + 1);
}

std::string folderOf(const std::string& path) {
  size_t end = path.size();
  while (end > 0 && (path[end - 1] == '\\' || path[end - 1] == '/')) end--;
  const size_t i = path.substr(0, end).find_last_of("\\/");
  if (i == std::string::npos) return {};
  return i == 2 && path[1] == ':' ? path.substr(0, 3) : path.substr(0, i);
}

std::string extension(const std::string& path) {
  const std::string name = fileName(path);
  const size_t i = name.rfind('.');
  if (i == std::string::npos || i == 0) return {};
  std::string e = name.substr(i + 1);
  for (char& c : e) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return e;
}

std::string withoutExtension(const std::string& name) {
  const size_t i = name.rfind('.');
  return i == std::string::npos || i == 0 ? name : name.substr(0, i);
}

std::string join(const std::string& dir, const std::string& name) {
  if (dir.empty()) return name;
  const char last = dir.back();
  return last == '\\' || last == '/' ? dir + name : dir + "\\" + name;
}

namespace {
std::string comparable(const std::string& path) {
  size_t end = path.size();
  while (end > 0 && (path[end - 1] == '\\' || path[end - 1] == '/')) end--;
  return lower(std::string_view(path).substr(0, end));
}
}  // namespace

bool samePath(const std::string& a, const std::string& b) { return comparable(a) == comparable(b); }

bool within(const std::string& path, const std::string& dir) {
  const std::string p = lower(path), d = comparable(dir);
  return p.size() >= d.size() && p.compare(0, d.size(), d) == 0 && (p.size() == d.size() || p[d.size()] == '\\' || p[d.size()] == '/');
}

std::string place(Place p) {
  const KNOWNFOLDERID* id = &FOLDERID_RoamingAppData;
  switch (p) {
    case Place::AppData: break;
    case Place::Music: id = &FOLDERID_Music; break;
    case Place::Downloads: id = &FOLDERID_Downloads; break;
    case Place::Desktop: id = &FOLDERID_Desktop; break;
    case Place::Documents: id = &FOLDERID_Documents; break;
  }
  PWSTR w = nullptr;
  std::string s;
  if (SUCCEEDED(SHGetKnownFolderPath(*id, KF_FLAG_DEFAULT, nullptr, &w)) && w) s = utf8(w);
  CoTaskMemFree(w);
  return s;
}

std::string exePath() {
  std::wstring w(32768, L'\0');
  w.resize(GetModuleFileNameW(nullptr, w.data(), static_cast<DWORD>(w.size())));
  return utf8(w);
}

std::string exeFolder() { return folderOf(exePath()); }

std::vector<Root> roots() {
  std::vector<Root> out;
  for (Place p : {Place::Music, Place::Downloads, Place::Desktop, Place::Documents}) {
    const std::string path = place(p);
    if (!path.empty() && exists(path)) out.push_back({fileName(path), path, false});
  }
  const DWORD drives = GetLogicalDrives();
  for (int i = 0; i < 26; i++) {
    if (!(drives & (1u << i))) continue;
    const std::string path = std::string(1, static_cast<char>('A' + i)) + ":\\";
    const UINT type = GetDriveTypeW(wide(path).c_str());
    if (type == DRIVE_CDROM || type == DRIVE_NO_ROOT_DIR) continue;
    wchar_t label[64] = L"";
    // (the name of a network drive that is away takes too long)
    if (type == DRIVE_FIXED || type == DRIVE_REMOVABLE) GetVolumeInformationW(wide(path).c_str(), label, 64, nullptr, nullptr, nullptr, nullptr, 0);
    const std::string name = utf8(label);
    out.push_back({name.empty() ? path.substr(0, 2) : name + " (" + path.substr(0, 2) + ")", path, true});
  }
  return out;
}

// ---------------------------------------------------------------------------
// Shell
// ---------------------------------------------------------------------------
namespace {

template <class Dialog>
bool setUp(ComPtr<Dialog>& d, const std::string& title, const FileFilter* filter, std::wstring store[2]) {
  if (!title.empty()) d->SetTitle(wide(title).c_str());
  if (filter && !filter->patterns.empty()) {
    store[0] = wide(filter->name);
    store[1] = wide(filter->patterns);
    const COMDLG_FILTERSPEC spec[] = {{store[0].c_str(), store[1].c_str()}, {L"*.*", L"*.*"}};
    d->SetFileTypes(2, spec);
  }
  return true;
}

std::string pathOf(IShellItem* item) {
  PWSTR w = nullptr;
  std::string s;
  if (item && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &w)) && w) s = utf8(w);
  CoTaskMemFree(w);
  return s;
}

}  // namespace

namespace {
// The boxes run on a worker, so that the pictures go on behind them.
struct Apartment {
  const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  ~Apartment() {
    if (SUCCEEDED(hr)) CoUninitialize();
  }
};
}  // namespace

std::vector<std::string> openFiles(const std::string& title, const FileFilter& filter, bool several) {
  const Apartment com;
  std::vector<std::string> out;
  ComPtr<IFileOpenDialog> d;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return out;
  std::wstring store[2];
  setUp(d, title, &filter, store);
  DWORD options = 0;
  d->GetOptions(&options);
  d->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | (several ? FOS_ALLOWMULTISELECT : 0));
  if (FAILED(d->Show(win::mainWindow()))) return out;
  ComPtr<IShellItemArray> items;
  DWORD n = 0;
  if (FAILED(d->GetResults(&items)) || FAILED(items->GetCount(&n))) return out;
  for (DWORD i = 0; i < n; i++) {
    ComPtr<IShellItem> item;
    if (SUCCEEDED(items->GetItemAt(i, &item))) out.push_back(pathOf(item.Get()));
  }
  std::erase(out, std::string());
  return out;
}

std::string pickFolder(const std::string& title, const std::string& start) {
  const Apartment com;
  ComPtr<IFileOpenDialog> d;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
  std::wstring store[2];
  setUp(d, title, nullptr, store);
  DWORD options = 0;
  d->GetOptions(&options);
  d->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PICKFOLDERS);
  ComPtr<IShellItem> from;
  if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(wide(start).c_str(), nullptr, IID_PPV_ARGS(&from)))) d->SetFolder(from.Get());
  ComPtr<IShellItem> item;
  if (FAILED(d->Show(win::mainWindow())) || FAILED(d->GetResult(&item))) return {};
  return pathOf(item.Get());
}

std::string saveFile(const std::string& title, const FileFilter& filter, const std::string& name) {
  const Apartment com;
  ComPtr<IFileSaveDialog> d;
  if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
  std::wstring store[2];
  setUp(d, title, &filter, store);
  d->SetFileName(wide(name).c_str());
  const std::string ext = extension(name);
  if (!ext.empty()) d->SetDefaultExtension(wide(ext).c_str());
  ComPtr<IShellItem> item;
  if (FAILED(d->Show(win::mainWindow())) || FAILED(d->GetResult(&item))) return {};
  return pathOf(item.Get());
}

std::string defaultBrowser() {
  wchar_t id[256]{};
  DWORD size = sizeof(id);
  const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice",
                                      L"ProgId", RRF_RT_REG_SZ, nullptr, id, &size);
  return status == ERROR_SUCCESS ? utf8(id) : std::string();
}

void openUrl(const std::string& url) {
  if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) return;
  ShellExecuteW(win::mainWindow(), L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void revealFile(const std::string& path) {
  PIDLIST_ABSOLUTE item = ILCreateFromPathW(wide(path).c_str());
  if (!item) return;
  SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
  ILFree(item);
}

std::string clipboardText() {
  std::string out;
  if (!OpenClipboard(win::mainWindow())) return out;
  if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
    if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
      out = utf8(std::wstring_view(w, wcsnlen(w, GlobalSize(h) / sizeof(wchar_t))));
      GlobalUnlock(h);
    }
  }
  CloseClipboard();
  return out;
}

void setClipboardText(const std::string& text) {
  if (!OpenClipboard(win::mainWindow())) return;
  EmptyClipboard();
  const std::wstring w = wide(text);
  const size_t bytes = (w.size() + 1) * sizeof(wchar_t);
  if (const HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
    if (void* p = GlobalLock(h)) {
      memcpy(p, w.c_str(), bytes);
      GlobalUnlock(h);
      if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
  }
  CloseClipboard();
}

// ---------------------------------------------------------------------------
// Machine
// ---------------------------------------------------------------------------
double unixTime() {
  FILETIME ft;
  GetSystemTimePreciseAsFileTime(&ft);
  return unixOf(ft);
}

Date localDate(double unixSeconds) {
  const uint64_t v = static_cast<uint64_t>((unixSeconds + 11644473600.0) * 1e7);
  const FILETIME ft{static_cast<DWORD>(v), static_cast<DWORD>(v >> 32)};
  SYSTEMTIME utc;
  SYSTEMTIME t;
  if (!FileTimeToSystemTime(&ft, &utc) || !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t)) return {};
  return {t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond};
}

std::string language() {
  wchar_t name[LOCALE_NAME_MAX_LENGTH] = L"";
  ULONG count = 0;
  wchar_t langs[256];
  ULONG size = 256;
  if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, langs, &size) && count > 0) return utf8(langs);
  return GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) ? utf8(name) : "en";
}

uint64_t physicalMemory() {
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof m;
  return GlobalMemoryStatusEx(&m) ? m.ullTotalPhys : 0;
}

uint64_t usedMemory() {
  PROCESS_MEMORY_COUNTERS_EX m{};
  return GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof m) ? m.PrivateUsage : 0;
}

std::string machine() {
  const auto text = [](const wchar_t* key, const wchar_t* value) -> std::string {
    wchar_t s[128];
    DWORD bytes = sizeof s;
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, nullptr, s, &bytes) == ERROR_SUCCESS ? win::utf8(s) : "?";
  };
  std::string cpu = text(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString");
  while (!cpu.empty() && cpu.back() == ' ') cpu.pop_back();
  return "Windows 10.0." + text(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber") + ", " + cpu + ", " +
         std::to_string(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) + " threads, " +
         std::to_string((physicalMemory() + (uint64_t{1} << 29)) >> 30) + " GB";
}

void lowerThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

std::string lower(std::string_view s) {
  bool plain = true;
  for (char c : s) plain = plain && static_cast<unsigned char>(c) < 0x80;
  if (plain) {
    std::string out(s);
    for (char& c : out) {
      if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
  }
  std::wstring w = wide(s);
  CharLowerBuffW(w.data(), static_cast<DWORD>(w.size()));
  return utf8(w);
}

std::string sortKey(std::string_view s) {
  const std::wstring w = wide(s);
  if (w.empty()) return {};
  constexpr DWORD kFlags = LCMAP_SORTKEY | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC;
  const int n = LCMapStringEx(L"fr-FR", kFlags, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr, 0);
  std::string key(static_cast<size_t>(std::max(0, n)), '\0');
  if (n > 0) LCMapStringEx(L"fr-FR", kFlags, w.data(), static_cast<int>(w.size()), reinterpret_cast<LPWSTR>(key.data()), n, nullptr, nullptr, 0);
  return key;
}

// ---------------------------------------------------------------------------
// Helper processes
// ---------------------------------------------------------------------------
namespace {

HANDLE newJob() {
  const HANDLE h = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  SetInformationJobObject(h, JobObjectExtendedLimitInformation, &limits, sizeof limits);
  return h;
}

// Every helper dies with the application, even if it crashes.
HANDLE helperJob() {
  static const HANDLE job = newJob();
  return job;
}

// CommandLineToArgvW rules.
void appendArgument(std::wstring& line, const std::wstring& arg) {
  if (!line.empty()) line += L' ';
  if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
    line += arg;
    return;
  }
  line += L'"';
  size_t slashes = 0;
  for (wchar_t c : arg) {
    if (c == L'\\') {
      slashes++;
      continue;
    }
    line.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
    slashes = 0;
    line += c;
  }
  line.append(slashes * 2, L'\\');
  line += L'"';
}

std::wstring environmentWith(const std::vector<std::pair<std::string, std::string>>& extra) {
  std::wstring block;
  LPWCH env = GetEnvironmentStringsW();
  for (const wchar_t* p = env; p && *p; p += wcslen(p) + 1) {
    const std::wstring_view item(p);
    const size_t eq = item.find(L'=', 1);
    bool replaced = false;
    for (const auto& [k, v] : extra) replaced = replaced || (eq != std::wstring_view::npos && _wcsicmp(wide(k).c_str(), std::wstring(item.substr(0, eq)).c_str()) == 0);
    if (!replaced) block.append(item).push_back(L'\0');
  }
  if (env) FreeEnvironmentStringsW(env);
  for (const auto& [k, v] : extra) block.append(wide(k) + L"=" + wide(v)).push_back(L'\0');
  block.push_back(L'\0');
  return block;
}

class WinProcess final : public Process {
 public:
  ~WinProcess() override {
    kill();
    for (auto& t : threads_) t.join();
  }

  bool begin(const ProcessOptions& o, std::string* err) {
    options_ = o;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    Handle inRead, outWrite, errWrite;
    if (!CreatePipe(&inRead.h, &in_.h, &sa, 0) || !CreatePipe(&out_.h, &outWrite.h, &sa, 1 << 16) || !CreatePipe(&err_.h, &errWrite.h, &sa, 1 << 16)) {
      if (err) *err = "pipe";
      return false;
    }
    for (HANDLE h : {in_.h, out_.h, err_.h}) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
    std::wstring line;
    appendArgument(line, wide(o.exe));
    for (const auto& a : o.args) appendArgument(line, wide(a));
    // Only these three handles are inherited.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> store(size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(store.data());
    HANDLE inherited[] = {inRead.h, outWrite.h, errWrite.h};
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = inRead.h;
    si.StartupInfo.hStdOutput = outWrite.h;
    si.StartupInfo.hStdError = errWrite.h;
    si.lpAttributeList = attributes;
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &size) ||
        !UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr, nullptr)) {
      if (err) *err = "attributes";
      return false;
    }
    std::wstring env = environmentWith(o.env);
    PROCESS_INFORMATION pi{};
    const std::wstring folder = wide(o.folder);
    const BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | BELOW_NORMAL_PRIORITY_CLASS | EXTENDED_STARTUPINFO_PRESENT,
                                   env.data(), folder.empty() ? nullptr : folder.c_str(), &si.StartupInfo, &pi);
    const DWORD code = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (!ok) {
      if (err) *err = "cannot start " + fileName(o.exe) + " (" + std::to_string(code) + ")";
      return false;
    }
    process_.h = pi.hProcess;
    AssignProcessToJobObject(helperJob(), pi.hProcess);
    job_.h = newJob();
    if (job_ && !AssignProcessToJobObject(job_.h, pi.hProcess)) job_.close();
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    inRead.close();
    outWrite.close();
    errWrite.close();
    std::thread errors([this] { read(err_.h, options_.errorLine ? options_.errorLine : options_.line); });
    threads_.emplace_back([this, errors = std::move(errors)]() mutable {
      read(out_.h, options_.line);
      errors.join();
      WaitForSingleObject(process_.h, INFINITE);
      DWORD exitCode = 0;
      GetExitCodeProcess(process_.h, &exitCode);
      if (options_.exit) options_.exit(static_cast<int>(exitCode));
    });
    return true;
  }

  bool running() override { return process_ && WaitForSingleObject(process_.h, 0) == WAIT_TIMEOUT; }

  bool write(std::string_view text) override {
    std::lock_guard<std::mutex> lock(m_);
    while (in_ && !text.empty()) {
      DWORD n = 0;
      if (!::WriteFile(in_.h, text.data(), static_cast<DWORD>(text.size()), &n, nullptr)) return false;
      text.remove_prefix(n);
    }
    return static_cast<bool>(in_);
  }

  void closeInput() override {
    std::lock_guard<std::mutex> lock(m_);
    in_.close();
  }

  void kill() override {
    // With what it started itself: a child left behind would keep the pipes open.
    if (job_) TerminateJobObject(job_.h, 1);
    else if (running()) TerminateProcess(process_.h, 1);
  }

 private:
  static void read(HANDLE h, const std::function<void(const std::string&)>& line) {
    std::string rest;
    char buffer[16384];
    DWORD n = 0;
    while (::ReadFile(h, buffer, sizeof buffer, &n, nullptr) && n > 0) {
      rest.append(buffer, n);
      size_t from = 0;
      for (size_t i; (i = rest.find_first_of("\r\n", from)) != std::string::npos; from = i + 1) {
        if (i > from && line) line(rest.substr(from, i - from));
      }
      rest.erase(0, from);
      if (rest.size() > (64u << 20)) rest.clear();
    }
    if (!rest.empty() && line) line(rest);
  }

  ProcessOptions options_;
  Handle in_, out_, err_, process_, job_;
  std::mutex m_;
  std::vector<std::thread> threads_;
};

}  // namespace

std::unique_ptr<Process> start(const ProcessOptions& options, std::string* err) {
  auto p = std::make_unique<WinProcess>();
  if (!p->begin(options, err)) return nullptr;
  return p;
}

bool readInput(std::string& line) {
  static std::string waiting;
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  for (;;) {
    if (const size_t end = waiting.find('\n'); end != std::string::npos) {
      line = waiting.substr(0, end);
      waiting.erase(0, end + 1);
      return true;
    }
    char b[4096];
    DWORD n = 0;
    if (!in || in == INVALID_HANDLE_VALUE || !::ReadFile(in, b, sizeof b, &n, nullptr) || n == 0) return false;
    waiting.append(b, n);
  }
}

bool writeOutput(std::string_view text) {
  const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  if (!out || out == INVALID_HANDLE_VALUE) return false;
  while (!text.empty()) {
    DWORD n = 0;
    if (!::WriteFile(out, text.data(), static_cast<DWORD>(text.size()), &n, nullptr) || n == 0) return false;
    text.remove_prefix(n);
  }
  return true;
}

std::string findProgram(const std::string& name) {
  std::wstring found(32768, L'\0');
  const std::wstring w = wide(name);
  const DWORD n = SearchPathW(nullptr, w.c_str(), extension(name).empty() ? L".exe" : nullptr, static_cast<DWORD>(found.size()), found.data(), nullptr);
  if (n == 0 || n >= found.size()) return {};
  found.resize(n);
  // The stubs of the Microsoft Store are not programs.
  const std::string path = utf8(found);
  return lower(path).find("\\windowsapps\\") != std::string::npos ? std::string() : path;
}

}  // namespace sys
}  // namespace omapp
