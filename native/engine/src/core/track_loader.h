// Loading of a track from its file (owner: host). ONE decode, inside the
// engine process, feeds all a deck needs: its PCM stream (PcmStore: the very
// samples the renderer's chunks would give), the waveform at both zoom
// levels, the colour bands, the beat grid and the key. The track itself never
// crosses a process any more.
//
// Two to four threads decode the files, in the order they were asked for: a
// deck can play as soon as its first chunk is stored, and neither a file of
// several hours nor a drive that wakes up holds the next track up. Two others
// work below normal priority: one works out the tempo and the key, so a load
// never waits for the analysis of another one, and one reads the separated
// stems. Only our own bounds-checked readers run here: a third-party codec
// never enters the engine process (SPEC.md §7.4).
//
// Events of one load, in this order (SPEC.md §15.5):
//   file.open {loadId, frames, sampleRate, sourceRate, channels, bits, format}
//                          the stream exists: deck.load may name it
//   pcm.done  {loadId}     every chunk is stored
//   file.wave {loadId}     the arrays are ready: take()
//   file.done {loadId, tempo, key, imported}   (null: not asked, or not found)
// or, at any point before file.done, pcm.error {loadId, error, message}: what
// a deck already uses stays loaded. A cancelled load ends without a word.
//
// A separated set gives three streams at the rate of the deck's track and
// aligned to it (stem_set.h), bass and other merged: file.open {..., lag} for
// each, then pcm.done for each, or pcm.error for the three.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "om/analysis.h"
#include "om/engine.h"
#include "om/json.h"
#include "om/pcm.h"
#include "om/waveform.h"

namespace om {
namespace core {

struct TrackLoadRequest {
  uint32_t loadId = 0;           // chosen by the page, as for pcm.begin
  uint32_t epoch = 0;            // connection of the page that asks (0 = the current one)
  std::string path;              // UTF-8, checked by the main process
  PcmKind kind = PcmKind::Track;
  int sampleRate = 0;            // rate of the stream, 0 = the rate of the device
  bool begun = false;            // pcm.begin was sent (a reload): fill that stream
  bool bands = true, tempo = true, key = true;
  TempoRange range;
  std::vector<double> imported;  // beat grid of another program, to align on the audio (seconds)
};
// Parses {"loadId", "epoch", "path", "kind", "sampleRate", "begun", "bands",
// "tempo", "key", "range":[lo, hi], "imported":[...]}.
bool parseTrackLoad(std::string_view text, TrackLoadRequest& out, std::string* err);

struct StemLoadRequest {
  uint32_t loadIds[3] = {0, 0, 0};  // vocals, drums, bass (with other)
  uint32_t epoch = 0;
  std::string paths[4];             // vocals, drums, bass, other: UTF-8, checked by the main process
  uint32_t track = 0;               // stream of the deck's track, still being filled or not
  bool begun = false;               // pcm.begin was sent for the three (a reload): fill them
  bool aligned = false;             // the lag is known (a reload): the track is not needed
  int64_t lag = 0;                  // frames: stem[k + lag] plays with track[k]
};
// Parses {"kind":"stems", "loadIds":[3], "epoch", "paths":[4], "track", "begun", "lag"}.
bool parseStemLoad(std::string_view text, StemLoadRequest& out, std::string* err);

class TrackLoader {
 public:
  struct Hooks {
    std::function<int()> deviceRate;
    std::function<void(const char* name, json::Value fields)> event;  // called on every thread of the loader
    std::function<void(const char* route, const char* cmd)> job;      // test seam (EngineOptions::jobHook)
    int patienceMs = 10000;  // stems: longest wait for the track without any progress of its stream
  };
  TrackLoader(PcmStore& pcm, Hooks hooks);
  ~TrackLoader();
  TrackLoader(const TrackLoader&) = delete;
  TrackLoader& operator=(const TrackLoader&) = delete;

  void start();  // the threads (not in manual mode)
  void stop();   // cancels every load and joins the threads
  void drain();  // manual mode: runs the queued loads on the caller's thread

  // Host JS thread. Queues a load, never touches the disk; false + err when refused.
  bool post(std::string_view json, std::string* err);
  bool post(TrackLoadRequest request, std::string* err);
  bool post(StemLoadRequest request, std::string* err);
  void cancel(uint32_t loadId);  // waiting, being decoded or being analysed (one stem: its whole set)
  void reset();                  // a new page: cancels everything, forgets the arrays
  // Moves one array out; false when there is none (not loaded, given already).
  bool take(uint32_t loadId, TrackArray which, TrackArrayData& out);

 private:
  enum Route { Decode, Stems, Analysis, RouteCount };  // in the order drain() serves them
  struct Job {
    std::vector<uint32_t> loadIds;  // the streams it fills
    uint32_t epoch = 0;
    std::atomic<bool> cancel{false};
    TrackLoadRequest request;       // route Decode, then Analysis
    std::unique_ptr<TrackAnalyzer> analyzer;
    StemLoadRequest stems;          // route Stems
  };
  using JobPtr = std::shared_ptr<Job>;
  struct Arrays {
    uint32_t loadId = 0;
    int left = 0;  // arrays not taken yet
    TrackArrayData data[static_cast<int>(TrackArray::Count)];
  };

  bool enqueue(JobPtr job, Route route, std::string* err);
  bool next(Route route, JobPtr& out);
  void run(const JobPtr& job, Route route);
  void decode(Job& job);
  void analyse(Job& job);
  void readStems(Job& job);
  bool measureLag(Job& job, const TrackBuffer& track, int64_t& lag);
  void store(Job& job, WaveformEnvelope wave);
  void fail(Job& job, const char* error, const std::string& message);
  void finished(const JobPtr& job);
  void loop(Route route);

  PcmStore& pcm_;
  const Hooks hooks_;
  std::mutex m_;
  std::condition_variable cv_[RouteCount];
  std::deque<JobPtr> queue_[RouteCount];  // guarded by m_
  std::vector<JobPtr> jobs_;              // every load not finished yet, guarded by m_
  std::deque<Arrays> arrays_;             // oldest first, guarded by m_
  bool run_ = false;                      // guarded by m_
  std::vector<std::thread> threads_;
};

}  // namespace core
}  // namespace om
