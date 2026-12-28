// Work outside the interface thread, and its results (owner: app).
//
// The interface never waits for a disk, a network or a long computation: a
// worker does it, then hands a function back to the interface thread, which
// runs it before the next picture.
#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace omapp {

// Functions to run on the interface thread, posted from any thread.
class MainQueue {
 public:
  // Called on the posting thread when something waits: wakes the window's loop up.
  void setWake(std::function<void()> wake);
  void post(std::function<void()> fn);
  // Interface thread: runs what was posted so far; false when there was nothing.
  bool run();

 private:
  std::mutex m_;
  std::vector<std::function<void()>> items_;
  std::function<void()> wake_;
};

// A few threads below normal priority, first come first served, each started
// when it is needed.
class Workers {
 public:
  Workers(MainQueue& main, int threads) : main_(main), count_(threads) {}
  ~Workers() { stop(); }
  Workers(const Workers&) = delete;
  Workers& operator=(const Workers&) = delete;

  void run(std::function<void()> work);
  // `work` on a worker, then `done(result)` on the interface thread.
  template <class Work, class Done>
  void run(Work work, Done done) {
    run([this, work = std::move(work), done = std::move(done)]() mutable {
      auto result = std::make_shared<decltype(work())>(work());
      main_.post([result, done = std::move(done)]() mutable { done(std::move(*result)); });
    });
  }
  // Forgets the work not started yet and waits for the rest.
  void stop();
  MainQueue& main() { return main_; }

 private:
  void loop();

  MainQueue& main_;
  const int count_;
  std::mutex m_;
  std::condition_variable cv_;
  std::deque<std::function<void()>> queue_;
  std::vector<std::thread> threads_;
  int idle_ = 0;
  bool stop_ = false;
};

// Writes files in the background, in the order of the calls and never half of
// one. The changes made close together leave in one go.
class Saver {
 public:
  explicit Saver(MainQueue& main) : main_(main) {}
  ~Saver() { finish(); }
  Saver(const Saver&) = delete;
  Saver& operator=(const Saver&) = delete;

  // Replaces the file. `make` runs on the thread of the saver; what was waiting for this file is forgotten.
  void write(const std::string& path, std::function<std::string()> make);
  void append(const std::string& path, std::string_view text);
  // Everything on the disk now (at the end); false when something could not be written.
  bool finish();
  // A full disk, a locked file...: tried again until it works. Interface thread.
  std::function<void(bool failing)> onState;

 private:
  struct File {
    std::string path;
    std::function<std::string()> make;
    std::string tail;
  };
  File& file(const std::string& path);
  void wake();
  void loop();

  MainQueue& main_;
  std::mutex m_;
  std::condition_variable cv_;
  std::vector<File> files_;  // guarded by m_
  std::thread thread_;
  bool stop_ = false;
  bool failing_ = false;
};

// One line in the log file of the application (any thread).
void logLine(const std::string& text);
void setLogFile(const std::string& path);

// printf into a string.
std::string format(const char* fmt, ...);

}  // namespace omapp
