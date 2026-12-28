#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <set>
#include <utility>

#include "plugins/plugins.h"
#include "sys/sys.h"

namespace omapp::vst {

inline Json encode(const Plugin& p) {
  Json j = Json::object();
  j.set("path", Json::string(p.path));
  j.set("uid", Json::string(p.uid));
  j.set("name", Json::string(p.name));
  j.set("vendor", Json::string(p.vendor));
  return j;
}

inline Plugin decode(const Json& j) {
  Plugin p{j["path"].asString(), j["uid"].asString(), j["name"].asString(), j["vendor"].asString()};
  if (!j["error"].asString().empty() || p.path.find('\0') != std::string::npos || sys::extension(p.path) != "vst3") return {};
  if (p.name.empty()) p.name = sys::withoutExtension(sys::fileName(p.path));
  return p;
}

inline std::vector<Plugin> catalog(const Json& entries, const om::EnginePolicy& policy) {
  std::vector<Plugin> out;
  std::set<std::pair<std::string, std::string>> seen;
  if (!entries.isArray()) return out;
  for (const auto& entry : entries.items()) {
    Plugin p = decode(entry);
    if (p.path.empty() || !om::policyAllowsVst(policy, p.path)) continue;
    std::string key = sys::lower(p.path);
    std::replace(key.begin(), key.end(), '/', '\\');
    if (seen.emplace(key, p.uid).second) out.push_back(std::move(p));
  }
  std::stable_sort(out.begin(), out.end(), [](const Plugin& a, const Plugin& b) {
    return sys::sortKey(a.name) < sys::sortKey(b.name);
  });
  return out;
}

struct Discovery {
  Json entries = Json::array();
  size_t failed = 0;
  size_t completed = 0;
  std::string error;
};

// A fresh process for each module. A fault in a DLL cannot take the rest
// of the catalog with it. All waits and filesystem walks are worker-only.
inline bool inspect(const std::string& exe, const std::string& path, const std::atomic<bool>& cancel, Discovery& result) {
  struct Reply {
    std::mutex mutex;
    std::condition_variable changed;
    bool exited = false;
    int code = -1;
    Json data;
  };
  auto reply = std::make_shared<Reply>();
  sys::ProcessOptions opt;
  opt.exe = exe;
  opt.args = {"--analyse"};
  opt.errorLine = [](const std::string&) {};
  opt.line = [reply](const std::string& line) {
    if (line.size() > 8 * 1024 * 1024) return;
    Json j;
    std::string error;
    if (!om::json::parse(line, j, &error) || !j.has("ok")) return;
    std::lock_guard lock(reply->mutex);
    reply->data = std::move(j);
  };
  opt.exit = [reply](int code) {
    std::lock_guard lock(reply->mutex);
    reply->code = code;
    reply->exited = true;
    reply->changed.notify_one();
  };
  auto process = sys::start(opt, &result.error);
  if (!process) {
    if (result.error.empty()) result.error = "VST3 helper unavailable";
    return false;
  }
  std::string request = "{\"plugins\":[";
  om::json::appendQuoted(request, path);
  if (!process->write(request + "]}\n")) {
    process->kill();
    return false;
  }
  process->closeInput();
  using namespace std::chrono;
  const auto deadline = steady_clock::now() + seconds(40);
  std::unique_lock lock(reply->mutex);
  while (!reply->exited && !cancel.load() && steady_clock::now() < deadline)
    reply->changed.wait_for(lock, milliseconds(50));
  if (!reply->exited) {
    lock.unlock();
    process->kill();
    return false;
  }
  const auto& j = reply->data;
  if (reply->code != 0 || !j["ok"].asBool() || !j["plugins"].isArray()) {
    if (j["error"].asString() == "badRequest") result.error = "VST3 helper protocol unavailable";
    return false;
  }
  for (const auto& item : j["plugins"].items()) {
    Plugin p = decode(item);
    if (!p.path.empty() && sys::samePath(p.path, path)) {
      p.path = path;
      result.entries.push(encode(p));
    }
  }
  return j["errors"].size() == 0;
}

inline Discovery discover(const std::string& exe, const om::EnginePolicy& policy, const std::atomic<bool>& cancel) {
  namespace fs = std::filesystem;
  Discovery result;
  std::set<std::string> seen;
  std::vector<std::string> pending = policy.vstRoots;
  while (!pending.empty() && !cancel.load() && result.error.empty()) {
    const std::string dir = std::move(pending.back());
    pending.pop_back();
    if (!seen.insert(sys::lower(dir)).second) continue;
    std::vector<sys::Entry> children;
    if (!sys::list(dir, children)) {
      if (sys::exists(dir)) ++result.failed;
      continue;
    }
    for (const auto& e : children) {
      if (cancel.load() || !result.error.empty()) break;
      std::error_code ec;
      const fs::path path(std::u8string(e.path.begin(), e.path.end()));
      const auto resolved = fs::canonical(path, ec);
      if (ec) continue;
      const auto bytes = resolved.u8string();
      const std::string real(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      if (!sys::samePath(real, e.path)) continue;  // junction or symbolic link
      if (sys::extension(e.path) == "vst3") {
        // A directory ending in .vst3 is one bundle, not a search root.
        if (!om::policyAllowsVst(policy, e.path) || !seen.insert(sys::lower(e.path)).second) continue;
        if (inspect(exe, e.path, cancel, result)) ++result.completed;
        else ++result.failed;
      } else if (e.dir) {
        pending.push_back(e.path);
      }
    }
  }
  return result;
}

}  // namespace omapp::vst
