// Temporary SoundCloud playback copies. All disk access belongs on a worker.
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "cloud/sc_api.h"

namespace omapp {

struct ScCopy {
  std::string path;
  ScRights rights;
  bool found() const { return !path.empty(); }
};

struct ScUsage {
  uint64_t bytes = 0, freed = 0;
  int tracks = 0;
};

class ScCache {
 public:
  static constexpr uint64_t maxBytes = uint64_t{2} << 30;
  static constexpr double maxAge = 30.0 * 86400000.0;
  static constexpr double recent = 3.0 * 3600000.0;

  explicit ScCache(const std::string& dataDir);

  // key: the account making the request, or anonyme. own: the named account
  // even when expired, or the owner's account when none was named.
  static bool usable(const ScRights& rights, std::string_view mark, std::string_view key);
  static std::string tag(std::string_view key);
  static std::string stemsHash(std::string_view path);

  // ---- playback ----
  // Bracket each load, including simultaneous loads of the same track.
  void begin(const std::string& id);
  void end(const std::string& id);
  ScCopy find(const std::string& id, const std::string& key, const std::string& own, bool noteUse = true);
  ScCopy store(const std::string& id, const std::string& key, const std::string& own,
               const ScAudio& audio, const sys::CancelFlag& cancel);

  // ---- maintenance ----
  void forget(const std::string& accountId, const std::string& name);
  void welcome(const std::string& accountId);  // connected again after forget()
  void startup(const std::map<std::string, std::string>& idsByName = {});
  ScUsage sweep(bool all = false, uint64_t cap = maxBytes);
  ScUsage usage();
  void purgeSession();

 private:
  struct Mark {
    ScRights rights;
    std::string account;
    double at = 0, used = 0;
    uint64_t bytes = 0;
  };

  // The lock covers the choice of a pair and both writes. No network call
  // holds it. Paths below are the audio paths, including the extension.
  std::string pathOf(const std::string& id, const std::string& key = {}) const;
  bool read(const std::string& path, Mark& mark) const;
  bool write(const std::string& path, const Mark& mark) const;
  void touch(const std::string& path, Mark& mark, bool persist);
  void drop(const std::string& path);
  ScCopy lookup(const std::string& id, const std::string& key, const std::string& own, bool noteUse);
  ScUsage maintain(bool starting, bool all, uint64_t cap);

  std::string dir_, stems_, oldStems_;  // stems_: the one StemsCache reads; oldStems_: of a former version
  std::mutex mutex_;
  std::map<std::string, size_t> loading_;
  std::map<std::string, double> used_;
  std::set<std::string> session_;
  std::set<std::string> removed_;
};

}  // namespace omapp
