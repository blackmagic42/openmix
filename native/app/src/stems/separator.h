// Vocal, drum, bass and other stems for the decks (owner: app). The interface
// thread owns this object; Demucs and the disk stay away from it.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "model/mix.h"
#include "stems/demucs.h"
#include "stems/stems_cache.h"

namespace omapp {

class App;
class Ui;

class Separator {
 public:
  explicit Separator(App& app);
  ~Separator();
  Separator(const Separator&) = delete;
  Separator& operator=(const Separator&) = delete;

  void start();  // sweeps the cache, away from the interface
  void stop();   // ends Demucs; no callback after it

  // The stems of the track of this deck: from the cache, or separated now
  // (minutes; one at a time, the others wait). `ready` when they can be heard,
  // only if the deck still holds the same track. `quiet`: nobody asked, nothing is said.
  void ensure(int deck, std::function<void()> ready, bool quiet = false);
  bool busy(int deck) const;
  double progress(int deck) const;  // 0..1, -1 = not known
  void forget(int deck);            // another track: drop the callback, keep the cache work

  void moved(std::vector<std::pair<std::string, std::string>> files);  // from, to: their stems follow
  double capGb() const;
  void setCapGb(double gb);
  void usage(std::function<void(uint64_t bytes, int tracks)> done);
  void clear(std::function<void()> done);

  // Which interpreter the settings page can announce.
  DemucsInfo python() const { return demucs_.info(); }

 private:
  struct Job {
    int deck = 0;
    uint32_t request = 0;
    std::string source, folder, temporary;
    sys::Entry sourceInfo;
  };

  bool current(int deck, uint32_t request, const std::string& source) const;
  void lookup(int deck, uint32_t request, const std::string& source);
  void enqueue(int deck, uint32_t request, const std::string& source);
  void pump();
  void run(const std::shared_ptr<Job>& job);
  void separate(const std::shared_ptr<Job>& job);
  void deliver(int deck, uint32_t request, const std::string& source, const StemSet& set);
  void failed(int deck, uint32_t request, const std::string& source, const std::string& error);
  void finished(const std::shared_ptr<Job>& job, const StemSet& set);

  App& app_;
  std::shared_ptr<StemsCache> cache_;
  Demucs demucs_;
  std::shared_ptr<bool> alive_;
  std::array<uint32_t, kDecks> requests_{};
  std::array<std::string, kDecks> sources_;
  std::array<std::vector<std::function<void()>>, kDecks> ready_;
  std::array<double, kDecks> progress_{};
  std::array<bool, kDecks> quiet_{};
  std::deque<std::shared_ptr<Job>> queue_;
  std::shared_ptr<Job> running_;
  double capGb_ = kStemsDefaultGb;
  bool started_ = false;
};

// Its part of the settings page.
float stemsSettingsHeight(App& app);
void stemsSettings(App& app, Ui& u, const Rect& r);

}  // namespace omapp
