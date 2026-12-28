// Separation requests, the single Demucs queue and delivery to the decks.
#include "stems/separator.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "model/text.h"
#include "view/app.h"

namespace omapp {

namespace {

struct Lookup {
  StemSet set;
  bool found = false;
};

struct Separation {
  StemSet set;
  std::string error;
};

std::string nth(int deck) {
  return std::to_string(deck + 1);
}

}  // namespace

Separator::Separator(App& app)
    : app_(app),
      cache_(std::make_shared<StemsCache>(app.options.dataDir, app.options.electronCache)),
      demucs_(app.settings.text("demucsPython")),
      alive_(std::make_shared<bool>(true)),
      capGb_(app.settings.number("stemsCacheGB", kStemsDefaultGb)) {
  progress_.fill(-1);
  if (!(std::isfinite(capGb_) && capGb_ > 0)) capGb_ = kStemsDefaultGb;
}

Separator::~Separator() {
  stop();
}

void Separator::start() {
  if (started_) return;
  started_ = true;
  const std::shared_ptr<StemsCache> cache = cache_;
  const std::shared_ptr<bool> alive = alive_;
  const double cap = capGb_;
  app_.workers.run([cache, cap] { cache->prune(cap); });
  demucs_.find([this, alive](const DemucsInfo& found) {
    app_.main.post([this, alive, found] {
      if (!*alive || found.python.empty()) return;
      app_.settings.setText("demucsPython", found.python);
    });
  });
}

void Separator::stop() {
  if (!*alive_) return;
  *alive_ = false;
  demucs_.stop();
  queue_.clear();
  running_.reset();
  for (int deck = 0; deck < kDecks; deck++) {
    const size_t slot = static_cast<size_t>(deck);
    requests_[slot]++;
    sources_[slot].clear();
    ready_[slot].clear();
    progress_[slot] = -1;
    app_.at(deck).stemsLoading = false;
  }
}

bool Separator::current(int deck, uint32_t request, const std::string& source) const {
  if (deck < 0 || deck >= kDecks || !*alive_) return false;
  const size_t slot = static_cast<size_t>(deck);
  return requests_[slot] == request && sources_[slot] == source && app_.at(deck).file == source &&
         app_.at(deck).track && app_.deck(deck).loaded;
}

void Separator::ensure(int deck, std::function<void()> ready, bool quiet) {
  if (deck < 0 || deck >= kDecks || !*alive_) return;
  DeckView& view = app_.at(deck);
  if (!app_.deck(deck).loaded || !view.track || view.file.empty()) {
    if (!quiet) app_.flash(std::string(tr("stems_need_track")));
    return;
  }
  if (app_.deck(deck).stemsReady) {
    if (ready) ready();
    return;
  }
  const std::string source = view.file;
  const size_t slot = static_cast<size_t>(deck);
  if (view.stemsLoading && sources_[slot] == source) {
    if (ready) ready_[slot].push_back(std::move(ready));
    if (quiet) return;
    quiet_[slot] = false;  // it is wanted now
    app_.flash(tr("stems_deck_running", {{"n", nth(deck)}}));
    return;
  }
  const uint32_t request = ++requests_[slot];
  sources_[slot] = source;
  ready_[slot].clear();
  if (ready) ready_[slot].push_back(std::move(ready));
  progress_[slot] = -1;
  quiet_[slot] = quiet;
  view.stemsLoading = true;
  if (!quiet) app_.flash(std::string(tr("stems_running")));
  lookup(deck, request, source);
}

bool Separator::busy(int deck) const {
  return deck >= 0 && deck < kDecks && app_.at(deck).stemsLoading;
}

double Separator::progress(int deck) const {
  return deck >= 0 && deck < kDecks && busy(deck) ? progress_[static_cast<size_t>(deck)] : -1;
}

void Separator::forget(int deck) {
  if (deck < 0 || deck >= kDecks) return;
  const size_t slot = static_cast<size_t>(deck);
  requests_[slot]++;
  sources_[slot].clear();
  ready_[slot].clear();
  progress_[slot] = -1;
  app_.at(deck).stemsLoading = false;
}

void Separator::lookup(int deck, uint32_t request, const std::string& source) {
  const std::shared_ptr<StemsCache> cache = cache_;
  const std::shared_ptr<bool> alive = alive_;
  app_.workers.run(
      [cache, source] {
        Lookup out;
        out.found = cache->find(source, out.set);
        return out;
      },
      [this, alive, deck, request, source](Lookup result) {
        if (!*alive) return;
        if (result.found) {
          deliver(deck, request, source, result.set);
          return;
        }
        // A deck that moved on no longer wants the callback, but the set is
        // still worth making once for the next time this file is played.
        enqueue(deck, request, source);
      });
}

void Separator::enqueue(int deck, uint32_t request, const std::string& source) {
  // Every deck keeps its own waiting job: one Demucs run fills the cache once,
  // then finished() delivers that set to every deck waiting for the same file.
  auto job = std::make_shared<Job>();
  job->deck = deck;
  job->request = request;
  job->source = source;
  job->folder = cache_->folder(source);
  job->temporary = sys::join(cache_->root(), "tmp-" + stemsHash(source));
  queue_.push_back(std::move(job));
  pump();
}

void Separator::pump() {
  if (running_ || queue_.empty() || !*alive_) return;
  running_ = queue_.front();
  queue_.pop_front();
  run(running_);
}

void Separator::run(const std::shared_ptr<Job>& job) {
  cache_->setActive(job->folder, true);
  const std::shared_ptr<bool> alive = alive_;
  // Another deck may have made this set since it was looked up.
  app_.workers.run(
      [cache = cache_, source = job->source] {
        Lookup out;
        out.found = cache->find(source, out.set);
        return out;
      },
      [this, job, alive](Lookup result) {
        if (!*alive || running_ != job) return;
        if (result.found) finished(job, result.set);
        else separate(job);
      });
}

void Separator::separate(const std::shared_ptr<Job>& job) {
  const std::shared_ptr<bool> alive = alive_;
  demucs_.find([this, job, alive](const DemucsInfo& python) {
    app_.main.post([this, job, alive, python] {
      if (!*alive || running_ != job) return;
      if (python.python.empty()) {
        failed(job->deck, job->request, job->source, std::string(tr("stems_demucs_missing")));
        cache_->setActive(job->folder, false);
        running_.reset();
        pump();
        return;
      }
      // Demucs must not race the removal of the previous output folder.
      app_.workers.run(
          [cache = cache_, job] {
            sys::makeDirs(cache->root());
            cache->remove(job->folder);
            cache->remove(job->temporary);
            sys::Entry source;
            return sys::info(job->source, source) ? source : sys::Entry{};
          },
          [this, job, alive](sys::Entry sourceInfo) {
            if (!*alive || running_ != job) return;
            job->sourceInfo = sourceInfo;
            demucs_.separate(
                job->source, job->temporary,
                [this, job, alive](double fraction) {
                  app_.main.post([this, job, alive, fraction] {
                    if (!*alive || running_ != job) return;
                    const size_t slot = static_cast<size_t>(job->deck);
                    progress_[slot] = fraction;
                    for (const auto& waiting : queue_) {
                      if (waiting->source == job->source) progress_[static_cast<size_t>(waiting->deck)] = fraction;
                    }
                  });
                },
                [this, job, alive](const DemucsResult& result) {
                  app_.main.post([this, job, alive, result] {
                    if (!*alive || running_ != job) return;
                    if (!result.ok()) {
                      const std::string why = result.error.empty() ? std::string(tr("stems_demucs_failed")) : result.error;
                      cache_->setActive(job->folder, false);
                      failed(job->deck, job->request, job->source, why);
                      app_.workers.run([cache = cache_, temporary = job->temporary] { cache->remove(temporary); });
                      running_.reset();
                      pump();
                      return;
                    }
                    app_.workers.run(
                        [cache = cache_, job] {
                          Separation out;
                          out.set = cache->files(job->folder);
                          const std::string model = sys::join(job->temporary, "htdemucs");
                          std::vector<sys::Entry> entries;
                          sys::list(model, entries);
                          std::string made;
                          for (const sys::Entry& entry : entries) {
                            if (entry.dir) {
                              made = entry.path;
                              break;
                            }
                          }
                          if (made.empty()) made = sys::join(model, sys::withoutExtension(sys::fileName(job->source)));
                          if (job->sourceInfo.path.empty() || !sys::makeDirs(job->folder)) {
                            out.error = "cache";
                            return out;
                          }
                          for (size_t i = 0; i < kStemNames.size(); i++) {
                            const std::string from = sys::join(made, std::string(kStemNames[i]) + ".wav");
                            if (!sys::moveFile(from, out.set.paths[i]) && !sys::copyFile(from, out.set.paths[i])) {
                              out.error = std::string(kStemNames[i]);
                              return out;
                            }
                          }
                          cache->remove(job->temporary);
                          cache->noteUse(job->folder, job->sourceInfo, wavDuration(out.set.paths[0]));
                          return out;
                        },
                        [this, job, alive](Separation result) {
                          if (*alive) finished(job, result.set);
                        });
                  });
                });
          });
    });
  });
}

void Separator::finished(const std::shared_ptr<Job>& job, const StemSet& set) {
  if (!*alive_ || running_ != job) return;
  cache_->setActive(job->folder, false);
  bool complete = true;
  for (const std::string& path : set.paths) complete = complete && sys::exists(path);
  if (!complete) {
    failed(job->deck, job->request, job->source, std::string(tr("stems_demucs_failed")));
  } else {
    deliver(job->deck, job->request, job->source, set);
    for (auto it = queue_.begin(); it != queue_.end();) {
      const std::shared_ptr<Job> waiting = *it;
      if (waiting->source == job->source) {
        deliver(waiting->deck, waiting->request, waiting->source, set);
        it = queue_.erase(it);
      } else {
        ++it;
      }
    }
  }
  running_.reset();
  const std::shared_ptr<StemsCache> cache = cache_;
  const double cap = capGb_;
  app_.workers.run([cache, cap] { cache->prune(cap); });
  pump();
}

void Separator::deliver(int deck, uint32_t request, const std::string& source, const StemSet& set) {
  if (!current(deck, request, source)) return;
  StemsRequest load;
  for (size_t i = 0; i < set.paths.size(); i++) load.paths[i] = set.paths[i];
  progress_[static_cast<size_t>(deck)] = 1;
  load.ready = [this, deck, request, source] {
    if (!current(deck, request, source)) return;
    const size_t slot = static_cast<size_t>(deck);
    app_.at(deck).stemsLoading = false;
    progress_[slot] = 1;
    std::vector<std::function<void()>> done;
    done.swap(ready_[slot]);
    for (auto& fn : done) {
      if (fn) fn();
    }
    if (!quiet_[slot]) app_.flash(tr("stems_ready", {{"n", nth(deck)}}));
  };
  load.failed = [this, deck, request, source](const std::string& error) {
    failed(deck, request, source, error);
  };
  app_.mix.loadStems(deck, std::move(load));
}

void Separator::failed(int deck, uint32_t request, const std::string& source, const std::string& error) {
  if (!current(deck, request, source)) return;
  const size_t slot = static_cast<size_t>(deck);
  ready_[slot].clear();
  progress_[slot] = -1;
  app_.at(deck).stemsLoading = false;
  if (quiet_[slot]) logLine("stems: deck " + nth(deck) + ": " + error);
  else app_.flash(tr("stems_separation_error", {{"error", error}}), 8);
}

void Separator::moved(std::vector<std::pair<std::string, std::string>> files) {
  app_.workers.run([cache = cache_, alive = alive_, files = std::move(files)] {
    for (const auto& [from, to] : files) {
      if (*alive) cache->moved(from, to);
    }
  });
}

double Separator::capGb() const {
  return capGb_;
}

void Separator::setCapGb(double gb) {
  capGb_ = std::isfinite(gb) && gb > 0 ? gb : kStemsDefaultGb;
  app_.settings.setNumber("stemsCacheGB", capGb_);
  const std::shared_ptr<StemsCache> cache = cache_;
  const std::shared_ptr<bool> alive = alive_;
  const double cap = capGb_;
  app_.workers.run([cache, alive, cap] {
    if (*alive) cache->prune(cap);
  });
}

void Separator::usage(std::function<void(uint64_t bytes, int tracks)> done) {
  const std::shared_ptr<StemsCache> cache = cache_;
  const std::shared_ptr<bool> alive = alive_;
  app_.workers.run([cache] { return cache->usage(true); }, [alive, done = std::move(done)](StemsUsage result) mutable {
    if (*alive && done) done(result.bytes, result.tracks);
  });
}

void Separator::clear(std::function<void()> done) {
  const std::shared_ptr<StemsCache> cache = cache_;
  const std::shared_ptr<bool> alive = alive_;
  app_.workers.run([cache, alive, main = &app_.main, done = std::move(done)]() mutable {
    cache->clear();
    if (done) main->post([alive, done = std::move(done)] {
      if (*alive) done();
    });
  });
}

}  // namespace omapp
