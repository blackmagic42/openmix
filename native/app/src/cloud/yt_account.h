// YouTube sign-in. Only youtube.com cookies belong to the saved session.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "sys/webview.h"

namespace omapp {

class App;

// Installed before start: how the cookies are kept on the disk (false = they are not), and the browser of this PC.
extern std::function<bool(std::string_view, std::string&)> ytSeal, ytUnseal;
extern std::function<std::string()> ytBrowserProgId;

// ---- Netscape cookie files -------------------------------------------------
struct YtJar {
  std::vector<std::string> lines;
  bool signedIn = false;

  static YtJar parse(std::string_view text, double now);
  static YtJar fromCookies(const std::vector<sys::WebCookie>& cookies, double now);
  std::string text() const;
  // Apply only changes made by this run. Another run may have renewed a cookie meanwhile.
  void merge(const YtJar& before, const YtJar& after, double now);
};

bool isYouTubeUrl(std::string_view url);

// ---- account ---------------------------------------------------------------
class YtAccount {
 public:
  explicit YtAccount(App& owner);
  ~YtAccount();
  YtAccount(const YtAccount&) = delete;
  YtAccount& operator=(const YtAccount&) = delete;

  void start();
  void stop();
  void update();  // interface thread, also while a question is open
  void login(const std::string& lead = {}, std::function<void(bool)> done = {});
  void logout();

  struct State {
    bool ready = false, signedIn = false, hasData = false, signingIn = false;
    std::string browserId, browserName;
    int browserConsent = -1;  // -1 never asked, 0 refused, 1 allowed
    bool loginConsent = false;
  };
  const State& state() const { return state_; }

  enum class Choice : uint8_t { Cancel, Browser, Window };
  void askBrowser(const std::string& lead, std::function<void(Choice)> done);
  void disableBrowser();
  void forgetBrowser();  // the question comes back before its session is used again

  // A snapshot taken on the interface thread. File operations run on the helper thread.
  enum class Route : uint8_t { Anonymous, Account, Browser };
  struct Store;
  struct Request {
    std::shared_ptr<Store> store;
    uint64_t generation = 0;
    Route route = Route::Anonymous;
    std::string browser;
  };
  Request request(std::string_view url, Route route, bool search = false) const;

  class Session {
   public:
    explicit Session(const Request& request);
    ~Session();
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    const std::vector<std::string>& args() const { return args_; }
    void finish(bool ranToEnd);

   private:
    Request request_;
    YtJar before_;
    std::string file_;
    std::vector<std::string> args_;
  };

 private:
  void openLogin();
  void finishLogin(bool success);
  void pollCookies(bool finalRead);
  void setBrowserConsent(bool allowed);
  void questionClosed();

  App& app_;
  State state_;
  std::shared_ptr<Store> store_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::unique_ptr<sys::WebWindow> window_;
  std::vector<std::function<void(bool)>> loginDone_;
  std::function<void()> dismissed_;
  int question_ = 0;
  uint64_t generation_ = 0, windowId_ = 0;
  double pollAt_ = 0, finishAt_ = 0;
  bool reading_ = false, finishing_ = false, closed_ = false;  // `closed_` by hand: what was signed in by then counts
};

}  // namespace omapp
