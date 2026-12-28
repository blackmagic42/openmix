// Phone console, audience requests and the address of this computer. All App
// calls are on the interface thread; only parsing and cached text use HTTP threads.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "model/library.h"
#include "phone/requests.h"
#include "sys/net.h"
#include "ui/widgets.h"

namespace omapp {

class App;

class Phone {
 public:
  explicit Phone(App& app);
  ~Phone();
  Phone(const Phone&) = delete;
  Phone& operator=(const Phone&) = delete;

  void start(int port = 8722, bool loopbackOnly = false);  // from App::start(); returns at once
  void stop();
  void update();             // interface thread, from App::update()

  int count() const;         // votes and messages, on the button of the top bar
  bool down() const;         // the port could not be opened
  std::string problem() const;  // why, for the DJ
  void toggle();             // opens or closes the panel of the requests

  // Filled by the SoundCloud part; null until then. All on the interface thread.
  struct Hit { std::string name, artist, url, artistUrl, artwork; double seconds = 0; bool drm = false; };
  std::function<void(const std::string& query, std::function<void(bool ok, std::vector<Hit>)> done)> search;
  std::function<void(const std::string& url, std::function<void(TrackPtr)> done)> openLink;  // null track = failed
  std::function<bool(const std::string& url, float uv[4])> artwork;  // false while there is none

  struct Network {
    std::string name, address;
  };
  struct Info {
    bool ok = false;
    std::string error, url, iface;
    std::vector<Network> candidates;
  };
  Info info() const;
  void retry();  // bind again when down, and discover the addresses again
  void selectNetwork(const std::string& name);  // empty = automatic

  bool panelOpen() const { return open_; }
  void closePanel() { open_ = false; }
  Scroll& panelScroll() { return scroll_; }
  GuestSnapshot snapshot() const;
  void clear();
  TrackPtr ownTrack(const std::string& name) const;
  void loadRequest(const GuestVote& vote);
  std::string requestError(const std::string& name) const;

 private:
  struct Impl;
  std::shared_ptr<Impl> impl_;
  bool open_ = false;
  Scroll scroll_;
};

// The panel of the requests, drawn after the panels of the mix and before the dialogs; nothing when it is closed.
void requestsPanel(App& app);
// The line of the settings: address for the phones, network, retry.
float phoneSettingsHeight(App& app);
void phoneSettings(App& app, Ui& u, Rect r);

// Kept separate from the server so the DNS-rebinding and Origin rules are
// testable without opening a socket.
bool phoneHostOk(std::string_view host, bool local, std::string_view computer);
bool phoneOriginOk(std::string_view host, std::string_view origin, bool originPresent);

}  // namespace omapp
