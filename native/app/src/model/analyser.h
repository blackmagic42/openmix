// Analysis of the library in the background (owner: app): the tempo, the key
// and the little waveform of the tracks of the list, those on screen first.
//
// It runs in helper processes (OpenMix.exe --analyse), one line of JSON per
// request and per reply: a damaged file or a faulty system codec can only kill
// a helper, never the application that plays.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "model/library.h"
#include "sys/sys.h"

namespace omapp {

class Analyser {
 public:
  // `exe` is this application; `temp` receives the files being converted.
  Analyser(Library& library, MainQueue& main, std::string exe, std::string temp);
  ~Analyser() { stop(); }

  std::function<void(const TrackPtr& track)> onDone;

  void watch(std::vector<TrackPtr> tracks);        // the list to work on
  void setVisible(size_t first, size_t count) { first_ = first, visible_ = count; }
  void hurry(const TrackPtr& t, bool again = false);  // before the others; `again`: asked by hand, whatever happened to it
  void rescan();                                   // the range of tempos changed: everything counts again
  // Gives work to the helpers. While a deck plays there is only one, which rests between two files.
  void update(double now, bool playing);
  size_t remaining() const { return remaining_; }
  size_t skipped() const;  // of the list, too long: only analysed when they are loaded
  void stop();

  // A format the engine does not read (m4a, ogg, webm...), as a WAV file of the temporary folder.
  void convert(const std::string& path, std::function<void(const std::string& wav, const std::string& error)> done);

 private:
  struct Lane {
    std::unique_ptr<sys::Process> process;
    int generation = 0;
    TrackPtr job;
    bool tempo = false, key = false, preview = false, urgent = false;
    double started = 0, restUntil = 0, idleSince = 0;
  };
  struct Conversion {
    std::unique_ptr<sys::Process> process;
    std::string wav, reply;
    std::function<void(const std::string& wav, const std::string& error)> done;
  };
  bool wants(const Track& t, bool& tempo, bool& key, bool& preview) const;
  TrackPtr next(Lane& l);
  void give(size_t lane, double now);
  void finished(size_t lane, int generation, const std::string* reply);

  Library& library_;
  MainQueue& main_;
  const std::string exe_, temp_;
  std::vector<Lane> lanes_;
  std::vector<std::unique_ptr<Conversion>> conversions_;
  std::vector<TrackPtr> tracks_;
  size_t from_ = 0;  // nothing left to do before it
  size_t first_ = 0, visible_ = 0;
  size_t remaining_ = 0;
  std::vector<TrackPtr> urgent_;
  std::unordered_set<std::string> failed_, tooLong_, forced_;  // for this session
  double now_ = 0;
  bool playing_ = false;
  int conversionId_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// The other side: answers one request; and the whole life of a helper.
std::string helperReply(const std::string& request);
int runHelper();

}  // namespace omapp
