// Demucs on this PC: which Python can run it, and one separation process
// (owner: app). No interface code here; callbacks arrive on a process thread
// unless the answer was already known.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace omapp {

struct DemucsState;

struct PythonCandidate {
  std::string exe;
  std::vector<std::string> args;
  bool operator==(const PythonCandidate&) const = default;
};

// Standard installs newest first, then the launcher and the PATH, as the
// Electron version did. Only paths, nothing is started here.
std::vector<PythonCandidate> pythonCandidates();

// The last tqdm percentage of a line, as 0..1; `previous` when there is none.
// The system process reader already splits stderr on both \n and \r.
double demucsProgress(const std::string& line, double previous = -1);

struct DemucsInfo {
  std::string python;
  bool cuda = false;
};

struct DemucsResult {
  int code = -1;
  std::string error;  // last useful stderr line, at most 140 characters
  bool ok() const { return code == 0; }
};

class Demucs {
 public:
  explicit Demucs(std::string remembered = {});
  ~Demucs();
  Demucs(const Demucs&) = delete;
  Demucs& operator=(const Demucs&) = delete;

  // The remembered interpreter is tested again. Concurrent callers share one
  // search and all receive the answer. Importing torch can take a while: each
  // candidate is left 90 seconds, in a process, never in a waiting worker.
  void find(std::function<void(const DemucsInfo&)> done);
  DemucsInfo info() const;
  void forget();  // an interpreter that disappeared is searched for again

  // python -m demucs -n htdemucs -o `output` `file`; UTF-8 is forced because
  // accents in a title used to break Demucs's console on Windows.
  void separate(const std::string& file, const std::string& output,
                std::function<void(double)> progress, std::function<void(const DemucsResult&)> done);
  void stop();  // kills every child; no callback after it

 private:
  std::shared_ptr<DemucsState> state_;
};

}  // namespace omapp
