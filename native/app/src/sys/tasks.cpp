#include "sys/tasks.h"

#include <cstdarg>
#include <cstdio>

#include "sys/sys.h"

namespace omapp {

void MainQueue::setWake(std::function<void()> wake) {
  std::lock_guard<std::mutex> lock(m_);
  wake_ = std::move(wake);
}

void MainQueue::post(std::function<void()> fn) {
  std::function<void()> wake;
  {
    std::lock_guard<std::mutex> lock(m_);
    items_.push_back(std::move(fn));
    if (items_.size() == 1) wake = wake_;
  }
  if (wake) wake();
}

bool MainQueue::run() {
  std::vector<std::function<void()>> items;
  {
    std::lock_guard<std::mutex> lock(m_);
    items.swap(items_);
  }
  for (auto& fn : items) fn();
  return !items.empty();
}

void Workers::run(std::function<void()> work) {
  std::lock_guard<std::mutex> lock(m_);
  if (stop_) return;
  queue_.push_back(std::move(work));
  if (idle_ < static_cast<int>(queue_.size()) && static_cast<int>(threads_.size()) < count_) {
    threads_.emplace_back([this] { loop(); });
  }
  cv_.notify_one();
}

void Workers::stop() {
  {
    std::lock_guard<std::mutex> lock(m_);
    stop_ = true;
    queue_.clear();
  }
  cv_.notify_all();
  for (auto& t : threads_) t.join();
  threads_.clear();
}

void Workers::loop() {
  sys::lowerThreadPriority();
  for (;;) {
    std::function<void()> work;
    {
      std::unique_lock<std::mutex> lock(m_);
      idle_++;
      cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
      idle_--;
      if (stop_) return;
      work = std::move(queue_.front());
      queue_.pop_front();
    }
    work();
  }
}

Saver::File& Saver::file(const std::string& path) {
  for (File& f : files_) {
    if (f.path == path) return f;
  }
  return files_.emplace_back(File{path, {}, {}});
}

void Saver::wake() {
  if (!thread_.joinable()) thread_ = std::thread([this] { loop(); });
  cv_.notify_all();
}

void Saver::write(const std::string& path, std::function<std::string()> make) {
  std::lock_guard<std::mutex> lock(m_);
  if (stop_) return;
  File& f = file(path);
  f.make = std::move(make);
  f.tail.clear();
  wake();
}

void Saver::append(const std::string& path, std::string_view text) {
  std::lock_guard<std::mutex> lock(m_);
  if (stop_) return;
  file(path).tail += text;
  wake();
}

void Saver::loop() {
  sys::lowerThreadPriority();
  std::unique_lock<std::mutex> lock(m_);
  for (;;) {
    cv_.wait(lock, [this] { return stop_ || !files_.empty(); });
    if (files_.empty()) return;
    // A moment for the changes that follow, or for the disk that refused.
    if (!stop_) cv_.wait_for(lock, std::chrono::milliseconds(failing_ ? 30000 : 500), [this] { return stop_; });
    const bool last = stop_;  // nothing is added after that: this turn has everything
    std::vector<File> work;
    work.swap(files_);
    lock.unlock();
    std::vector<File> refused;
    for (File& f : work) {
      if (f.make) {
        if (!sys::writeFile(f.path, f.make())) {
          refused.push_back(std::move(f));
          continue;
        }
        f.make = nullptr;
      }
      if (!f.tail.empty() && !sys::appendFile(f.path, f.tail)) refused.push_back(std::move(f));
    }
    lock.lock();
    for (File& f : refused) {
      File& later = file(f.path);
      if (later.make) continue;  // replaced meanwhile
      f.tail += later.tail;
      later = std::move(f);
    }
    if (const bool failing = !refused.empty(); failing != failing_) {
      failing_ = failing;
      main_.post([this, failing] {
        if (onState) onState(failing);
      });
    }
    if (last) return;
  }
}

bool Saver::finish() {
  {
    std::lock_guard<std::mutex> lock(m_);
    stop_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
  return files_.empty();
}

namespace {
constexpr uint64_t kLogMost = uint64_t{2} << 20;  // bytes: then these lines go to a second file, which replaces the one before
std::mutex logMutex;
std::string logPath;
uint64_t logSize = 0;
}  // namespace

void setLogFile(const std::string& path) {
  std::lock_guard<std::mutex> lock(logMutex);
  logPath = path;
  sys::Entry file;
  logSize = sys::info(path, file) ? file.size : 0;
}

void logLine(const std::string& text) {
  std::lock_guard<std::mutex> lock(logMutex);
  if (logPath.empty()) return;
  if (logSize > kLogMost) {
    const std::string before = sys::withoutExtension(logPath) + ".old.log";
    sys::removeFile(before);
    sys::moveFile(logPath, before);
    logSize = 0;
  }
  sys::appendLog(logPath, text);
  logSize += text.size() + 26;  // with the date and the end of the line
}

std::string format(const char* fmt, ...) {
  va_list args;
  va_start(args, fmt);
  va_list again;
  va_copy(again, args);
  const int n = std::vsnprintf(nullptr, 0, fmt, args);
  va_end(args);
  std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) std::vsnprintf(s.data(), s.size() + 1, fmt, again);
  va_end(again);
  return s;
}

}  // namespace omapp
