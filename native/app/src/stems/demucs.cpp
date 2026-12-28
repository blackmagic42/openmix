// Demucs processes: portable process management, no interface state.
#include "stems/demucs.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>

#include "sys/sys.h"

namespace omapp {

namespace {

constexpr auto kImportTimeout = std::chrono::seconds(90);

std::string asciiLower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

// The numeric ordering of the original puts Python 3.12 before Python 3.9.
int naturalCompare(const std::string& a, const std::string& b) {
  size_t x = 0, y = 0;
  while (x < a.size() && y < b.size()) {
    if (a[x] >= '0' && a[x] <= '9' && b[y] >= '0' && b[y] <= '9') {
      size_t xe = x, ye = y;
      while (xe < a.size() && a[xe] >= '0' && a[xe] <= '9') xe++;
      while (ye < b.size() && b[ye] >= '0' && b[ye] <= '9') ye++;
      size_t xs = x, ys = y;
      while (xs + 1 < xe && a[xs] == '0') xs++;
      while (ys + 1 < ye && b[ys] == '0') ys++;
      if (xe - xs != ye - ys) return xe - xs < ye - ys ? -1 : 1;
      const int cmp = a.compare(xs, xe - xs, b, ys, ye - ys);
      if (cmp != 0) return cmp;
      x = xe;
      y = ye;
      continue;
    }
    const char ac = static_cast<char>(a[x] >= 'A' && a[x] <= 'Z' ? a[x] - 'A' + 'a' : a[x]);
    const char bc = static_cast<char>(b[y] >= 'A' && b[y] <= 'Z' ? b[y] - 'A' + 'a' : b[y]);
    if (ac != bc) return ac < bc ? -1 : 1;
    x++;
    y++;
  }
  if (x == a.size() && y == b.size()) return 0;
  return x == a.size() ? -1 : 1;
}

std::string trim(std::string s) {
  const size_t first = s.find_first_not_of(" \t\r\n");
  if (first == std::string::npos) return {};
  const size_t last = s.find_last_not_of(" \t\r\n");
  return s.substr(first, last - first + 1);
}

// A process can finish on its own reader thread: never join that thread there.
void letGo(std::unique_ptr<sys::Process> child) {
  if (!child) return;
  std::thread([process = std::move(child)]() mutable {
    process->kill();
    process.reset();
  }).detach();
}

// The callbacks of a process hold the Probe or the Run that owns it: whoever
// finishes takes the process out, or neither is ever freed.
struct Probe {
  std::mutex m;
  std::condition_variable cv;
  std::unique_ptr<sys::Process> child;
  std::vector<std::string> lines;
  bool finished = false;

  ~Probe() {
    cv.notify_all();
    letGo(std::move(child));
  }
};

struct Run {
  std::mutex m;
  std::unique_ptr<sys::Process> child;
  std::function<void(double)> progress;
  std::function<void(const DemucsResult&)> done;
  std::string lastError;
  double fraction = -1;
  bool finished = false;

  ~Run() { letGo(std::move(child)); }
};

}  // namespace

struct DemucsState {
  explicit DemucsState(std::string saved) : remembered(std::move(saved)) {}

  std::mutex m;
  std::mutex callbacks;
  std::string remembered;
  DemucsInfo found;
  std::vector<std::function<void(const DemucsInfo&)>> waiters;
  std::shared_ptr<Probe> probe;
  std::vector<std::shared_ptr<Run>> runs;
  bool searching = false;
  bool alive = true;
};

namespace {

using NextCandidate = std::shared_ptr<std::function<void(size_t)>>;

void startCandidate(const std::shared_ptr<DemucsState>& state, const std::shared_ptr<std::vector<PythonCandidate>>& candidates,
                    size_t index, const NextCandidate& next);

void answerSearch(const std::shared_ptr<DemucsState>& state, const DemucsInfo& answer) {
  std::vector<std::function<void(const DemucsInfo&)>> done;
  {
    std::lock_guard lock(state->m);
    state->searching = false;
    state->probe.reset();
    done.swap(state->waiters);
  }
  std::lock_guard callbacks(state->callbacks);
  std::lock_guard lock(state->m);
  if (!state->alive) return;
  for (auto& fn : done) fn(answer);
}

void finishCandidate(const std::shared_ptr<DemucsState>& state, const std::shared_ptr<Probe>& probe, size_t index, const NextCandidate& next,
                     int code) {
  DemucsInfo answer;
  {
    std::lock_guard lock(probe->m);
    letGo(std::move(probe->child));
    if (probe->finished) return;
    probe->finished = true;
    probe->cv.notify_all();
    if (code == 0 && !probe->lines.empty()) {
      answer.python = trim(probe->lines.back());
      if (probe->lines.size() > 1) answer.cuda = trim(probe->lines[probe->lines.size() - 2]) == "1";
    }
  }
  {
    std::lock_guard lock(state->m);
    if (!state->alive || state->probe != probe) return;
    if (!answer.python.empty()) {
      state->found = answer;
      state->remembered = answer.python;
    }
  }
  if (answer.python.empty()) {
    {
      std::lock_guard lock(state->m);
      if (state->probe == probe) state->probe.reset();
    }
    (*next)(index + 1);
    return;
  }
  answerSearch(state, answer);
}

void startCandidate(const std::shared_ptr<DemucsState>& state, const std::shared_ptr<std::vector<PythonCandidate>>& candidates,
                    size_t index, const NextCandidate& next) {
  {
    std::lock_guard lock(state->m);
    if (!state->alive) return;
  }
  if (index >= candidates->size()) {
    answerSearch(state, {});
    return;
  }
  const PythonCandidate candidate = (*candidates)[index];
  auto probe = std::make_shared<Probe>();
  {
    std::lock_guard lock(state->m);
    if (!state->alive) return;
    state->probe = probe;
  }
  sys::ProcessOptions options;
  options.exe = candidate.exe;
  options.args = candidate.args;
  options.args.push_back("-c");
  options.args.push_back("import demucs, sys, torch; print(int(torch.cuda.is_available())); print(sys.executable)");
  options.env.push_back({"PYTHONIOENCODING", "utf-8"});
  options.line = [probe](const std::string& line) {
    std::lock_guard lock(probe->m);
    probe->lines.push_back(line);
  };
  options.errorLine = [](const std::string&) {};
  options.exit = [state, probe, index, next](int code) { finishCandidate(state, probe, index, next, code); };
  std::string error;
  std::unique_ptr<sys::Process> child = sys::start(options, &error);
  if (!child) {
    finishCandidate(state, probe, index, next, -1);
    return;
  }
  {
    std::lock_guard lock(probe->m);
    if (probe->finished) {  // already
      letGo(std::move(child));
      return;
    }
    probe->child = std::move(child);
  }

  // Importing torch can take several seconds on a cold start. The timeout has
  // its own process-lifetime thread: none of the four workers ever waits.
  std::thread([state, probe, index, next] {
    std::unique_lock lock(probe->m);
    if (probe->cv.wait_for(lock, kImportTimeout, [&] { return probe->finished; })) return;
    lock.unlock();
    finishCandidate(state, probe, index, next, -1);
  }).detach();
}

void runFinished(const std::shared_ptr<DemucsState>& state, const std::shared_ptr<Run>& run, int code) {
  DemucsResult result;
  {
    std::lock_guard lock(run->m);
    letGo(std::move(run->child));
    if (run->finished) return;
    run->finished = true;
    result.code = code;
    result.error = run->lastError;
  }
  {
    std::lock_guard lock(state->m);
    std::erase(state->runs, run);
  }
  std::lock_guard callbacks(state->callbacks);
  std::lock_guard lock(state->m);
  if (!state->alive) return;
  if (run->done) run->done(result);
}

}  // namespace

std::vector<PythonCandidate> pythonCandidates() {
  std::vector<PythonCandidate> out;
  const auto add = [&out](const std::string& exe, std::vector<std::string> args = {}) {
    const PythonCandidate candidate{exe, std::move(args)};
    if (std::find(out.begin(), out.end(), candidate) == out.end()) out.push_back(candidate);
  };
  const char* const localText = std::getenv("LOCALAPPDATA");
  const char* const homeText = std::getenv("USERPROFILE");
  const std::string local = localText ? localText : "";
  const std::string home = homeText ? homeText : "";
  const std::vector<std::string> dirs{sys::join(local, "Programs\\Python"), sys::join(local, "Python"), "C:\\Program Files", "C:\\"};
  for (const std::string& dir : dirs) {
    std::vector<sys::Entry> entries;
    if (!sys::list(dir, entries)) continue;
    for (const sys::Entry& entry : entries) {
      const std::string name = asciiLower(entry.name);
      if (name.rfind("python3", 0) != 0 && name.rfind("pythoncore-3", 0) != 0) continue;
      const std::string exe = sys::join(sys::join(dir, entry.name), "python.exe");
      if (sys::exists(exe)) add(exe);
    }
  }
  for (const char* folder : {"anaconda3", "miniconda3", "Anaconda3", "Miniconda3"}) {
    const std::string exe = sys::join(sys::join(home, folder), "python.exe");
    if (sys::exists(exe)) add(exe);
  }
  std::sort(out.begin(), out.end(), [](const PythonCandidate& a, const PythonCandidate& b) { return naturalCompare(a.exe, b.exe) > 0; });
  for (const char* version : {"3.13", "3.12", "3.11", "3.10"}) add("py", {std::string("-") + version});
  add("python");
  add("python3");
  return out;
}

double demucsProgress(const std::string& line, double previous) {
  double found = previous;
  for (size_t percent = line.find('%'); percent != std::string::npos; percent = line.find('%', percent + 1)) {
    size_t end = percent;
    while (end > 0 && (line[end - 1] == ' ' || line[end - 1] == '\t')) end--;
    size_t first = end;
    while (first > 0 && ((line[first - 1] >= '0' && line[first - 1] <= '9') || line[first - 1] == '.')) first--;
    if (first == end) continue;
    const std::string number = line.substr(first, end - first);
    char* after = nullptr;
    const double value = std::strtod(number.c_str(), &after);
    if (!after || *after != '\0' || !std::isfinite(value) || value < 0 || value > 100) continue;
    found = value / 100;
  }
  return found;
}

Demucs::Demucs(std::string remembered) : state_(std::make_shared<DemucsState>(std::move(remembered))) {}
Demucs::~Demucs() { stop(); }

DemucsInfo Demucs::info() const {
  std::lock_guard lock(state_->m);
  return state_->found;
}

void Demucs::forget() {
  std::lock_guard lock(state_->m);
  state_->found = {};
  state_->remembered.clear();
}

void Demucs::find(std::function<void(const DemucsInfo&)> done) {
  auto candidates = std::make_shared<std::vector<PythonCandidate>>();
  {
    std::lock_guard callbacks(state_->callbacks);
    std::lock_guard lock(state_->m);
    if (!state_->alive) return;
    if (!state_->found.python.empty()) {
      done(state_->found);
      return;
    }
    state_->waiters.push_back(std::move(done));
    if (state_->searching) return;
    state_->searching = true;
    if (!state_->remembered.empty() && sys::exists(state_->remembered)) candidates->push_back({state_->remembered, {}});
  }
  auto next = std::make_shared<std::function<void(size_t)>>();
  // Weak, or it would hold itself for ever; its callers hold it.
  *next = [state = state_, candidates, self = std::weak_ptr(next)](size_t index) {
    if (const NextCandidate again = self.lock()) startCandidate(state, candidates, index, again);
  };
  // Listing the standard install folders is disk work too: keep it off the caller.
  std::thread([state = state_, candidates, next] {
    std::vector<PythonCandidate> standard = pythonCandidates();
    candidates->insert(candidates->end(), standard.begin(), standard.end());
    (*next)(0);
  }).detach();
}

void Demucs::separate(const std::string& file, const std::string& output, std::function<void(double)> progress,
                      std::function<void(const DemucsResult&)> done) {
  auto run = std::make_shared<Run>();
  run->progress = std::move(progress);
  run->done = std::move(done);
  {
    std::lock_guard lock(state_->m);
    if (!state_->alive) return;
    state_->runs.push_back(run);
  }
  const DemucsInfo python = info();
  if (python.python.empty()) {
    runFinished(state_, run, -1);
    return;
  }
  sys::ProcessOptions options;
  options.exe = python.python;
  options.args = {"-m", "demucs", "-n", "htdemucs", "-o", output, file};
  options.env = {{"PYTHONIOENCODING", "utf-8"}, {"PYTHONUTF8", "1"}};
  options.line = [](const std::string&) {};
  options.errorLine = [state = state_, run](const std::string& line) {
    double fraction = -1;
    {
      std::lock_guard lock(run->m);
      if (run->finished) return;
      const std::string useful = trim(line);
      if (!useful.empty()) run->lastError = useful.substr(0, 140);
      run->fraction = demucsProgress(line, run->fraction);
      fraction = run->fraction;
    }
    if (fraction < 0 || !run->progress) return;
    std::lock_guard callbacks(state->callbacks);
    std::lock_guard lock(state->m);
    if (!state->alive) return;
    run->progress(fraction);
  };
  options.exit = [state = state_, run](int code) { runFinished(state, run, code); };
  std::string error;
  std::unique_ptr<sys::Process> child = sys::start(options, &error);
  if (child) {
    std::lock_guard lock(run->m);
    if (run->finished) letGo(std::move(child));  // already
    else run->child = std::move(child);
  } else {
    {
      std::lock_guard lock(run->m);
      run->lastError = error.empty() ? "python not found" : error.substr(0, 140);
    }
    forget();
    runFinished(state_, run, -1);
  }
}

void Demucs::stop() {
  std::vector<std::shared_ptr<Run>> runs;
  std::shared_ptr<Probe> probe;
  std::lock_guard callbacks(state_->callbacks);
  {
    std::lock_guard lock(state_->m);
    if (!state_->alive) return;
    state_->alive = false;
    state_->waiters.clear();
    probe = state_->probe;
    state_->probe.reset();
    runs = state_->runs;
    state_->runs.clear();
  }
  if (probe) {
    std::lock_guard lock(probe->m);
    probe->finished = true;
    probe->cv.notify_all();
    if (probe->child) probe->child->kill();
  }
  for (const auto& run : runs) {
    std::lock_guard lock(run->m);
    run->finished = true;
    if (run->child) run->child->kill();
  }
}

}  // namespace omapp
