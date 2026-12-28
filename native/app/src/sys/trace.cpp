#include "sys/trace.h"

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "sys/sys.h"
#include "sys/tasks.h"

namespace omapp {

std::atomic<uint32_t> traceMask{0};

namespace {

constexpr std::string_view kNames[] = {"audio", "deck", "engine", "load", "midi", "phone", "cloud", "vst", "picture"};
static_assert(std::size(kNames) == static_cast<size_t>(Trace::Count));

constexpr size_t kWaiting = 20000;                  // lines: more than that and the disk does not follow
constexpr size_t kLongest = 600;                    // bytes of a line: the state of a plugin takes thousands
constexpr uint64_t kFileMost = uint64_t{8} << 20;   // bytes, then the .old.log

struct Line {
  double at;
  Trace kind;
  std::string text;
};

// Cut between two characters.
void shorten(std::string& s) {
  if (s.size() <= kLongest) return;
  const size_t whole = s.size();
  size_t n = kLongest;
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
  s.resize(n);
  s += "... (" + std::to_string(whole) + " bytes)";
}

class Writer {
 public:
  ~Writer() { end(); }

  void begin(const std::string& path) {
    std::lock_guard lock(m_);
    if (thread_.joinable()) return;
    path_ = path;
    sys::Entry file;
    size_ = sys::info(path, file) ? file.size : 0;
    stop_ = false;
    thread_ = std::thread([this] { loop(); });
  }

  void end() {
    std::thread last;
    {
      std::lock_guard lock(m_);
      stop_ = true;
      last.swap(thread_);
    }
    cv_.notify_all();
    if (last.joinable()) last.join();
  }

  void add(Line line) {
    std::lock_guard lock(m_);
    if (stop_) return;
    if (lines_.size() >= kWaiting) {
      lost_++;
      return;
    }
    lines_.push_back(std::move(line));
  }

 private:
  void loop() {
    sys::lowerThreadPriority();
    std::unique_lock lock(m_);
    for (bool last = false; !last;) {
      cv_.wait_for(lock, std::chrono::milliseconds(250), [this] { return stop_; });
      last = stop_;
      std::vector<Line> lines;
      lines.swap(lines_);
      const uint64_t lost = std::exchange(lost_, 0);
      lock.unlock();
      write(lines, lost);
      lock.lock();
    }
  }

  void write(const std::vector<Line>& lines, uint64_t lost) {
    std::string text;
    for (const Line& l : lines) {
      const sys::Date t = sys::localDate(l.at);
      text += format("%04d-%02d-%02d %02d:%02d:%02d.%03d ", t.year, t.month, t.day, t.hour, t.minute, t.second,
                     static_cast<int>((l.at - std::floor(l.at)) * 1000));
      text += '[';
      text += traceName(l.kind);
      text += "] ";
      text += l.text;
      text += "\r\n";
    }
    if (lost) text += "(" + std::to_string(lost) + " lines lost: the disk did not follow)\r\n";
    if (text.empty()) return;
    if (size_ > kFileMost) {
      const std::string before = sys::withoutExtension(path_) + ".old.log";
      sys::removeFile(before);
      sys::moveFile(path_, before);
      size_ = 0;
    }
    if (sys::appendFile(path_, text)) size_ += text.size();
  }

  std::mutex m_;
  std::condition_variable cv_;
  std::vector<Line> lines_;
  std::thread thread_;
  std::string path_;     // of the thread while it runs
  uint64_t size_ = 0;    // same
  uint64_t lost_ = 0;
  bool stop_ = true;
};

Writer& writer() {
  static Writer w;
  return w;
}

}  // namespace

std::string_view traceName(Trace kind) { return kNames[static_cast<size_t>(kind)]; }

uint32_t traceBits(std::string_view names) {
  if (names.empty() || names == "all") return kAllTraces;
  uint32_t bits = 0;
  while (!names.empty()) {
    const size_t comma = names.find(',');
    const std::string_view name = names.substr(0, comma);
    names = comma == std::string_view::npos ? std::string_view() : names.substr(comma + 1);
    size_t i = 0;
    while (i < std::size(kNames) && kNames[i] != name) i++;
    if (i == std::size(kNames)) return 0;
    bits |= uint32_t{1} << i;
  }
  return bits;
}

void setTraces(uint32_t bits, const std::string& path) {
  if (bits) writer().begin(path);
  traceMask.store(bits & kAllTraces);
  if (!bits) writer().end();
}

void traceLine(Trace kind, std::string text) {
  shorten(text);
  writer().add({sys::unixTime(), kind, std::move(text)});
}

}  // namespace omapp
