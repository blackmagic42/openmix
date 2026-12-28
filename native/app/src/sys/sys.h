// What the application asks the operating system for (owner: app). Portable
// interface: the Windows side is win/sys.cpp. Every path is UTF-8.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace omapp::sys {

// ---- files ------------------------------------------------------------------
struct Entry {
  std::string name;
  std::string path;
  bool dir = false;
  uint64_t size = 0;
  double modified = 0;  // seconds since 1970
};
// Content of a folder, without what is hidden nor the system files, in no order; false when it cannot be read.
bool list(const std::string& dir, std::vector<Entry>& out);
bool info(const std::string& path, Entry& out);
bool exists(const std::string& path);
bool readFile(const std::string& path, std::string& out, size_t limit = size_t{512} << 20);
// Never half a file: written aside, flushed, then put in place.
bool writeFile(const std::string& path, std::string_view data);
bool appendFile(const std::string& path, std::string_view data);  // on the disk when it returns
bool makeDirs(const std::string& path);
bool moveFile(const std::string& from, const std::string& to);  // refuses to replace
bool copyFile(const std::string& from, const std::string& to);  // refuses to replace
bool recycle(const std::string& path);                          // to the recycle bin
bool removeFile(const std::string& path);                       // for good: only what this application made
bool removeTree(const std::string& dir);                        // the same for a folder and all it holds; a link goes, not what it leads to
std::FILE* createFile(const std::string& path);                 // binary, replaces
std::FILE* openFile(const std::string& path);                   // binary, to read
void appendLog(const std::string& path, const std::string& line);

std::string fileName(const std::string& path);   // "track.mp3"
std::string folderOf(const std::string& path);   // "C:\Music", "" for a root
std::string extension(const std::string& path);  // "mp3", lower case
std::string withoutExtension(const std::string& name);
std::string join(const std::string& dir, const std::string& name);
bool samePath(const std::string& a, const std::string& b);     // capitals and a last separator do not count
bool within(const std::string& path, const std::string& dir);  // inside `dir`, or is it

// ---- places -----------------------------------------------------------------
enum class Place { AppData, Music, Downloads, Desktop, Documents };
std::string place(Place p);
std::string exeFolder();
std::string exePath();
struct Root {
  std::string name;
  std::string path;
  bool drive = false;
  bool operator==(const Root&) const = default;
};
std::vector<Root> roots();  // the user's usual folders, then the drives; can wait for a drive that sleeps

// ---- shell (interface thread) -------------------------------------------------
struct FileFilter {
  std::string name;      // "Audio"
  std::string patterns;  // "*.mp3;*.flac"
};
std::vector<std::string> openFiles(const std::string& title, const FileFilter& filter, bool several);
std::string pickFolder(const std::string& title, const std::string& start);
std::string saveFile(const std::string& title, const FileFilter& filter, const std::string& name);
void openUrl(const std::string& url);        // http(s) only
std::string defaultBrowser();                // its ProgId, "" = unknown
void revealFile(const std::string& path);
std::string clipboardText();
void setClipboardText(const std::string& text);

// ---- machine ------------------------------------------------------------------
double unixTime();  // seconds since 1970
struct Date {
  int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
};
Date localDate(double unixSeconds);
std::string language();        // "fr-FR"
uint64_t physicalMemory();     // bytes
uint64_t usedMemory();         // bytes only this process has
std::string machine();         // "Windows 10.0.26100, <processor>, 32 threads, 32 GB"
void lowerThreadPriority();
std::string lower(std::string_view utf8);  // lower case of any language
// Bytes in the order of the names in a list: accents and capitals do not count.
std::string sortKey(std::string_view utf8);

// ---- helper processes -----------------------------------------------------------
// A command started without a window, below normal priority, that ends with
// the application. `line` receives each line it prints (its own thread).
class Process {
 public:
  virtual ~Process() = default;
  virtual bool running() = 0;
  virtual bool write(std::string_view text) = 0;  // its standard input
  virtual void closeInput() = 0;
  virtual void kill() = 0;
};
struct ProcessOptions {
  std::string exe;
  std::vector<std::string> args;
  std::string folder;                                 // working folder, "" = the same
  std::vector<std::pair<std::string, std::string>> env;  // added to ours
  std::function<void(const std::string&)> line;       // standard output
  std::function<void(const std::string&)> errorLine;  // standard error (null: same as `line`)
  std::function<void(int code)> exit;                 // last call
};
std::unique_ptr<Process> start(const ProcessOptions& options, std::string* err);
std::string findProgram(const std::string& name);  // in PATH, "" when absent
// Inside a helper: the next line of its input (false at the end) and its output.
bool readInput(std::string& line);
bool writeOutput(std::string_view text);

}  // namespace omapp::sys
