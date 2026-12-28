// The App as the phone pages see it. Every function runs on the interface
// thread; JSON is cached here so the HTTP thread never touches the mix.
#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "om/json.h"

namespace omapp {

class App;
struct WaveData;
struct Track;
using TrackPtr = std::shared_ptr<Track>;

class Remote {
 public:
  explicit Remote(App& app);

  void command(const om::json::Value& body, const std::string& address);
  std::string state();
  const std::string& wave(int deck) const;
  const std::string& library(const std::string& address);
  const std::string& guestLibrary();
  uint64_t libraryStamp() const { return libraryStamp_; }

 private:
  struct WaveCache {
    std::shared_ptr<const WaveData> source;
    uint64_t stamp = 0;
    std::string json = "{\"stamp\":0}";
  };
  struct ServedList {
    std::string address;
    uint64_t stamp = 0;
    std::vector<TrackPtr> rows;
  };

  void refreshWaves();
  void refreshList();
  static std::string waveJson(const WaveData& wave, uint64_t stamp);

  App& app_;
  WaveCache waves_[4];
  uint64_t libraryStamp_ = 0, listHash_ = 0;
  std::string libraryJson_ = "{\"stamp\":0,\"mode\":\"files\",\"title\":\"Library\",\"items\":[]}";
  std::string guestJson_ = "{\"stamp\":0,\"items\":[]}";
  std::deque<std::shared_ptr<const ServedList>> served_;
};

}  // namespace omapp
