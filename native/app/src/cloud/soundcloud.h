// SoundCloud accounts, library and playback. All calls and callbacks on the interface thread.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "model/library.h"
#include "phone/phone.h"

namespace omapp {

class App;

// How the tokens are kept on the disk, installed before start; false = they are not.
extern std::function<bool(std::string_view, std::string&)> scSeal, scUnseal;

class SoundCloud {
 public:
  explicit SoundCloud(App& app);
  ~SoundCloud();
  SoundCloud(const SoundCloud&) = delete;
  SoundCloud& operator=(const SoundCloud&) = delete;

  void start();
  void stop();
  void update();  // sign-in cookie check and deferred cache maintenance

  // ---- accounts ----
  struct Account {
    std::string id, name;
    bool expired = false, owner = false;
  };
  std::vector<Account> accounts() const;
  bool signingIn() const;
  void signIn();
  void signOut(const std::string& id);
  void setOwner(const std::string& id);

  // ---- library ----
  void showRoot();
  const std::string& title() const;  // of the list on screen
  void open(const TrackPtr& row);
  bool up();
  void search(const std::string& text);
  void openLink(const std::string& url);
  static bool isLink(const std::string& url);

  // ---- playback ----
  uint32_t fetch(const TrackPtr& t, std::function<void(double part)> progress,
                 std::function<void(const std::string& path, const std::string& error)> done);
  void cancel(uint32_t request);
  bool artwork(const TrackPtr& t, float uv[4]);
  void wantPreview(const TrackPtr& t);

  // ---- phone ----
  void guestSearch(const std::string& query, std::function<void(bool, std::vector<Phone::Hit>)> done);
  void resolveTrack(const std::string& url, std::function<void(TrackPtr)> done);
  bool artworkUrl(const std::string& url, float uv[4]);

  // ---- playback cache ----
  void usage(std::function<void(uint64_t bytes, int tracks)> done);
  void clearCopies(std::function<void()> done);

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
};

float soundCloudSettingsHeight(App& app);
void soundCloudSettings(App& app, Ui& u, const Rect& r);

}  // namespace omapp
