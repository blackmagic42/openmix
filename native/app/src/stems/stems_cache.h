// Separated stems on the disk (owner: app). Worker threads only: every lookup
// reads the source and the WAV headers. The old Electron cache is never changed.
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "sys/sys.h"

namespace omapp {

constexpr std::array<std::string_view, 4> kStemNames{"vocals", "drums", "bass", "other"};
constexpr double kStemsDefaultGb = 10;
constexpr double kStemsRecentSeconds = 2 * 3600;  // a deck may still hold the set

// RFC 1321, then the first twelve hexadecimal digits, as the Electron cache.
std::string md5Hex(std::string_view text);
std::string stemsHash(std::string_view sourcePath);
// Seconds from a RIFF/WAVE header, -1 when absent, empty or cut short.
double wavDuration(const std::string& path);
// tqdm's last percentage in one stderr piece, 0..1; `previous` without one.
double stemsProgress(const std::string& line, double previous = -1);

struct StemSet {
  std::string folder;
  std::array<std::string, 4> paths;  // vocals, drums, bass, other
  bool readOnly = false;             // made by Electron: used where it is
};

struct StemsUsage {
  uint64_t bytes = 0;
  int tracks = 0;
};

class StemsCache {
 public:
  // `electronOptions` is the options.electronCache file, not its folder.
  StemsCache(std::string dataDir, std::string electronOptions = {});

  const std::string& root() const { return root_; }
  const std::string& legacyRoot() const { return legacyRoot_; }
  std::string folder(const std::string& source) const;
  StemSet files(const std::string& folder) const;

  // A complete set made from this exact source. A valid legacy set is returned
  // second and is not marked, moved, counted or removed.
  bool find(const std::string& source, StemSet& out);
  void noteUse(const std::string& folder, const sys::Entry& source, double duration);
  void setActive(const std::string& folder, bool active);  // a Demucs run filling it

  // Own cache only. Sweeping drops half-made sets and old temporary output.
  StemsUsage usage(bool tidy = false);
  StemsUsage prune(double capGb = kStemsDefaultGb, bool keepRecent = true);
  void clear();  // the explicit button: recent sets go too, never the legacy cache
  void moved(const std::string& from, const std::string& to);
  void remove(const std::string& folder);  // for good, and only below our own root

  static bool sourceMatches(const sys::Entry& source, uint64_t size, double modifiedMs);

 private:
  struct Item {
    std::string folder;
    uint64_t bytes = 0;
    double used = 0;  // seconds
  };
  bool valid(const std::string& folder, const std::string& source, const sys::Entry& info, StemSet& out);
  std::vector<Item> scan(bool tidy);
  bool active(const std::string& folder) const;

  std::string root_, legacyRoot_;
  mutable std::mutex m_;
  std::vector<std::string> active_;
};

}  // namespace omapp
