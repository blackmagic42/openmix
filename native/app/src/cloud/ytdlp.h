// yt-dlp. The program and its output, independent of the interface.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "sys/http.h"
#include "sys/sys.h"

namespace omapp::ytdlp {

struct Program {
  std::string exe, version, source, runtime;
  bool ok() const { return !exe.empty() && !version.empty(); }
};

struct Installation {
  Program program;
  std::string error;
};

// ---- on a worker ----
Program find(const std::string& dataDir, const std::string& custom, const sys::CancelFlag& cancel);
Installation install(const std::string& dataDir, const sys::CancelFlag& cancel,
                     const std::function<void(uint64_t, uint64_t)>& progress = {});

// ---- arguments ----
using Arguments = std::vector<std::string>;
Arguments downloadArgs(const std::string& url, const std::string& folder, const std::string& runtime,
                       const Arguments& cookies = {});
Arguments searchArgs(std::string_view query, int count = 20, const Arguments& cookies = {});
std::string cleanName(std::string_view text);
bool needsSignIn(std::string_view error);

// ---- download output ----
struct File {
  std::string path, uploader, title;
};

struct Progress {
  int item = 1, of = 1;
  double percent = 0;
  std::string title;
};

struct Output {
  Progress progress;
  std::vector<File> files;
  std::string error;
  bool line(std::string_view text);  // true when progress changed
};

// A helper can print on both pipes at once. The caller serializes the lines.
struct Download {
  std::vector<sys::Entry> files;
  std::string error;
  int code = -1;
  bool killed = false;
};
Download download(const Program& program, const std::string& url, const std::string& folder, const Arguments& cookies,
                  const sys::CancelFlag& cancel, const std::function<void(const Progress&)>& progress);

// ---- search output ----
struct Item {
  std::string url, title, author, id;
  double seconds = 0;
};

struct Search {
  std::vector<Item> items;
  std::string error;
  bool killed = false;
};
Search parseSearch(std::string_view text, std::string_view errors);
Search search(const Program& program, const std::string& query, int count, const Arguments& cookies, const sys::CancelFlag& cancel);

}  // namespace omapp::ytdlp
