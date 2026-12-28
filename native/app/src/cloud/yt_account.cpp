#include "cloud/yt_account.h"

#include "cloud/pages.h"
#include "sys/sys.h"
#include "view/app.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cmath>
#include <map>
#include <mutex>
#include <random>
#include <utility>

namespace omapp {

// Set once before start, on the interface thread. An absent provider leaves
// the session in memory only. Browser detection runs on a worker.
std::function<bool(std::string_view, std::string&)> ytSeal, ytUnseal;
std::function<std::string()> ytBrowserProgId;

namespace {

bool domainOf(std::string_view host, std::string_view suffix) {
  return host == suffix || (host.size() > suffix.size() && host.ends_with(suffix) && host[host.size() - suffix.size() - 1] == '.');
}

std::string hostOf(std::string_view url) {
  const size_t split = url.find("://");
  if (split == std::string_view::npos) return {};
  const std::string scheme = sys::lower(url.substr(0, split));
  if (scheme != "http" && scheme != "https") return {};
  for (char c : url) {
    if (static_cast<unsigned char>(c) <= 32 || c == '\\' || c == '\x7f') return {};
  }
  url.remove_prefix(split + 3);
  auto host = url.substr(0, url.find_first_of("/?#"));
  const size_t colon = host.find(':');
  if (colon != std::string_view::npos) {
    const auto port = host.substr(colon + 1);
    unsigned number = 0;
    const auto parsed = std::from_chars(port.data(), port.data() + port.size(), number);
    if (parsed.ec != std::errc{} || parsed.ptr != port.data() + port.size() || number > 65535u) return {};
    host = host.substr(0, colon);
  }
  if (host.ends_with('.')) host.remove_suffix(1);
  const std::string name = sys::lower(host);
  if (name.starts_with('.') || name.find("..") != std::string::npos || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.") != std::string::npos) return {};
  return name;
}

using Fields = std::array<std::string_view, 7>;

bool fields(std::string_view line, Fields& out) {
  if (line.starts_with("#HttpOnly_")) line.remove_prefix(10);
  if (line.empty() || line.front() == '#' || line.find('\0') != std::string_view::npos || line.find('\r') != std::string_view::npos) return false;
  for (size_t i = 0; i < 6; ++i) {
    const size_t sep = line.find('\t');
    if (sep == std::string_view::npos) return false;
    out[i] = line.substr(0, sep);
    line.remove_prefix(sep + 1);
  }
  out[6] = line;
  return !line.empty() && line.find('\t') == std::string_view::npos && !out[5].empty() && domainOf(sys::lower(out[0]), "youtube.com");
}

std::string cookieKey(std::string_view line) {
  Fields f{};
  if (!fields(line, f)) return {};
  return sys::lower(f[0]) + '\t' + std::string(f[2]) + '\t' + std::string(f[5]);
}

std::string randomName() {
  std::random_device source;
  std::string name = "yt-run-";
  for (int i = 0; i < 16; ++i) {
    const unsigned byte = source() & 255u;
    name += "0123456789abcdef"[byte >> 4];
    name += "0123456789abcdef"[byte & 15u];
  }
  return name + ".txt";
}

std::pair<std::string, std::string> browserInfo() {
  if (!ytBrowserProgId) return {};
  const std::string id = sys::lower(ytBrowserProgId());
  struct BrowserName { const char* prefix; const char* code; const char* name; };
  constexpr BrowserName names[] = {{"chromehtml", "chrome", "Chrome"}, {"msedge", "edge", "Edge"}, {"firefox", "firefox", "Firefox"},
                                   {"brave", "brave", "Brave"}, {"opera", "opera", "Opera"}, {"vivaldi", "vivaldi", "Vivaldi"},
                                   {"chromium", "chromium", "Chromium"}};
  for (const auto& entry : names) {
    if (id.starts_with(entry.prefix)) return {entry.code, entry.name};
  }
  return {};
}

}  // namespace

bool isYouTubeUrl(std::string_view url) {
  const std::string host = hostOf(url);
  return domainOf(host, "youtube.com") || domainOf(host, "youtu.be");
}

// ---- Netscape cookie files -------------------------------------------------
YtJar YtJar::parse(std::string_view input, double now) {
  YtJar jar;
  while (!input.empty()) {
    const size_t end = input.find('\n');
    auto line = input.substr(0, end);
    input.remove_prefix(end == std::string_view::npos ? input.size() : end + 1);
    if (line.ends_with('\r')) line.remove_suffix(1);
    Fields f{};
    if (!fields(line, f)) continue;
    int64_t expiry = 0;
    if (!f[4].empty()) {
      const char* last = f[4].data() + f[4].size();
      const auto parsed = std::from_chars(f[4].data(), last, expiry);
      if (parsed.ec != std::errc{} || parsed.ptr != last) continue;
    }
    // Zero is a session cookie, including the ones yt-dlp writes back.
    if (expiry != 0 && static_cast<double>(expiry) <= now) continue;
    jar.lines.emplace_back(line);
    if (f[5] == "LOGIN_INFO") jar.signedIn = true;
  }
  return jar;
}

YtJar YtJar::fromCookies(const std::vector<sys::WebCookie>& cookies, double now) {
  std::string rows;
  for (const auto& c : cookies) {
    const auto valid = [](const std::string& s) { return s.find_first_of("\t\r\n") == std::string::npos && s.find('\0') == std::string::npos; };
    if (!valid(c.domain) || !valid(c.path) || !valid(c.name) || !valid(c.value) || !domainOf(sys::lower(c.domain), "youtube.com")) continue;
    if (!std::isfinite(c.expires) || c.expires >= 9.22e18 || (c.expires > 0 && c.expires <= now)) continue;
    const auto expiry = c.expires > 0 ? static_cast<int64_t>(std::floor(c.expires)) : int64_t{0};
    if (c.httpOnly) rows += "#HttpOnly_";
    rows += c.domain + (c.domain.starts_with('.') ? "\tTRUE\t" : "\tFALSE\t") + (c.path.empty() ? "/" : c.path);
    rows += (c.secure ? "\tTRUE\t" : "\tFALSE\t") + std::to_string(expiry) + '\t' + c.name + '\t' + c.value + '\n';
  }
  return parse(rows, now);
}

std::string YtJar::text() const {
  std::string out = "# Netscape HTTP Cookie File\n# Exported by OpenMix for yt-dlp — do not share this file\n\n";
  for (const auto& line : lines) out += line + '\n';
  return out;
}

void YtJar::merge(const YtJar& before, const YtJar& after, double now) {
  std::map<std::string, std::string> old, fresh;
  for (const auto& line : before.lines) old[cookieKey(line)] = line;
  for (const auto& line : after.lines) fresh[cookieKey(line)] = line;
  YtJar merged;
  for (const auto& line : lines) {
    const auto key = cookieKey(line);
    const auto was = old.find(key), next = fresh.find(key);
    // Never undo a renewal or deletion made by a different run.
    if (was == old.end() || was->second != line) merged.lines.push_back(line);
    else if (next != fresh.end()) merged.lines.push_back(next->second);
    fresh.erase(key);
  }
  for (const auto& [key, line] : fresh) {
    if (!old.contains(key)) merged.lines.push_back(line);
  }
  *this = parse(merged.text(), now);
}

// ---- storage, on workers only ----------------------------------------------
struct YtAccount::Store {
  std::mutex mutex;
  std::atomic<uint64_t> generation{0};
  std::atomic<bool> browserAllowed{false}, signedIn{false}, hasData{false};
  std::atomic<double> expires{0};
  std::string path, temp;
  YtJar jar;

  void publish() {
    double until = 0;
    for (const auto& line : jar.lines) {
      Fields f{};
      if (!fields(line, f) || f[5] != "LOGIN_INFO") continue;
      int64_t value = 0;
      if (!f[4].empty()) std::from_chars(f[4].data(), f[4].data() + f[4].size(), value);
      if (!value) {
        until = 0;
        break;
      }
      until = std::max(until, static_cast<double>(value));
    }
    expires = until;
    signedIn = jar.signedIn;
    hasData = !jar.lines.empty() || (!path.empty() && sys::exists(path));
  }

  void save() {
    std::string sealed;
    if (!path.empty() && (!ytSeal || !ytSeal(jar.text(), sealed) || sealed.empty() || !sys::writeFile(path, sealed))) {
      sys::removeFile(path);
      logLine("[youtube] sign-in kept in memory only");
    }
    publish();
  }
};

YtAccount::YtAccount(App& owner) : app_(owner), store_(std::make_shared<Store>()) {}
YtAccount::~YtAccount() { stop(); }

void YtAccount::start() {
  if (!app_.options.dataDir.empty()) store_->path = sys::join(app_.options.dataDir, "yt-native.bin");
  store_->temp = app_.options.tempDir.empty() ? app_.options.dataDir : app_.options.tempDir;
  state_.loginConsent = app_.settings.flag("ytLoginConsent", false);
  const auto& consent = app_.settings.json("ytBrowserCookies");
  state_.browserConsent = consent.isBool() ? (consent.asBool() ? 1 : 0) : -1;
  store_->browserAllowed = state_.browserConsent == 1;
  app_.workers.run([store = store_] {
    const auto browser = browserInfo();
    std::lock_guard lock(store->mutex);
    std::string sealed, plainText;
    if (store->generation == 0 && !store->path.empty() && ytUnseal && sys::readFile(store->path, sealed, 4u << 20) && ytUnseal(sealed, plainText)) {
      store->jar = YtJar::parse(plainText, sys::unixTime());
    }
    store->publish();
    return browser;
  }, [this, alive = alive_](const auto& browser) {
    if (!*alive) return;
    state_.browserId = browser.first;
    state_.browserName = browser.second;
    state_.ready = true;
    update();
  });
}

void YtAccount::stop() {
  if (!*alive_) return;
  *alive_ = false;
  ++windowId_;
  window_.reset();
  loginDone_.clear();
  dismissed_ = {};
}

YtAccount::Request YtAccount::request(std::string_view url, Route route, bool search) const {
  Request out{store_, generation_, Route::Anonymous, {}};
  if (!*alive_ || !state_.ready || (search ? !url.empty() : !isYouTubeUrl(url))) return out;
  if (route == Route::Account && state_.signedIn) out.route = route;
  if (!search && route == Route::Browser && state_.browserConsent == 1 && !state_.browserId.empty()) {
    out.route = route;
    out.browser = state_.browserId;
  }
  return out;
}

YtAccount::Session::Session(const Request& request) : request_(request) {
  const auto& store = request_.store;
  if (!store || request_.route == Route::Anonymous || request_.generation != store->generation) return;
  if (request_.route == Route::Browser) {
    if (store->browserAllowed && !request_.browser.empty()) args_ = {"--cookies-from-browser", request_.browser};
    return;
  }
  {
    std::lock_guard lock(store->mutex);
    if (request_.generation != store->generation) return;
    before_ = YtJar::parse(store->jar.text(), sys::unixTime());
  }
  if (!before_.signedIn || store->temp.empty() || !sys::makeDirs(store->temp)) return;
  try {
    file_ = sys::join(store->temp, randomName());
    if (sys::exists(file_) || sys::exists(file_ + ".tmp")) {
      file_.clear();
      return;
    }
    if (sys::writeFile(file_, before_.text()) && request_.generation == store->generation) args_ = {"--cookies", file_};
    else finish(false);
  } catch (...) {
    finish(false);
  }
}

YtAccount::Session::~Session() { finish(false); }

void YtAccount::Session::finish(bool ranToEnd) {
  if (file_.empty()) return;
  const auto& store = request_.store;
  try {
    std::string back;
    if (ranToEnd && request_.generation == store->generation && sys::readFile(file_, back, 4u << 20)) {
      const double now = sys::unixTime();
      const YtJar after = YtJar::parse(back, now);
      std::lock_guard lock(store->mutex);
      if (request_.generation == store->generation && (!after.lines.empty() || back.starts_with("# Netscape HTTP Cookie File"))) {
        store->jar.merge(before_, after, now);
        store->save();
      }
    }
  } catch (...) {
    logLine("[youtube] session update failed");
  }
  sys::removeFile(file_);
  sys::removeFile(file_ + ".tmp");
  file_.clear();
  args_.clear();
}

// ---- consent ---------------------------------------------------------------
void YtAccount::setBrowserConsent(bool allowed) {
  state_.browserConsent = allowed ? 1 : 0;
  store_->browserAllowed = allowed;
  app_.settings.setFlag("ytBrowserCookies", allowed);
}

void YtAccount::disableBrowser() {
  setBrowserConsent(false);
  app_.flash(tr("yt_browser_cookies_off", {{"browser", state_.browserName}}));
}

void YtAccount::forgetBrowser() {
  state_.browserConsent = -1;
  store_->browserAllowed = false;
  app_.settings.set("ytBrowserCookies", Json::null());
}

void YtAccount::questionClosed() {
  question_ = 0;
  dismissed_ = {};
}

void YtAccount::askBrowser(const std::string& lead, std::function<void(Choice)> done) {
  if (question_ || state_.browserId.empty() || !*alive_) {
    if (done && *alive_) done(Choice::Cancel);
    return;
  }
  const std::string name = state_.browserName;
  const auto answer = [this, alive = alive_, done, settings = lead.empty()](Choice choice) {
    if (!*alive) return;
    questionClosed();
    if (choice != Choice::Cancel) setBrowserConsent(choice == Choice::Browser);
    if (settings && choice == Choice::Browser) app_.flash(tr("yt_browser_cookies_on", {{"browser", state_.browserName}}));
    if (done) done(choice);
  };
  dismissed_ = [answer] { answer(Choice::Cancel); };
  std::vector<std::pair<std::string, std::function<void()>>> answers;
  answers.emplace_back(tr("yt_browser_consent_use", {{"browser", name}}), [answer] { answer(Choice::Browser); });
  if (!lead.empty()) answers.emplace_back(std::string(tr("yt_browser_consent_window")), [answer] { answer(Choice::Window); });
  answers.emplace_back(std::string(tr("cancel")), dismissed_);
  const std::string body = (lead.empty() ? std::string() : lead + "\n\n") + tr("yt_browser_consent_body", {{"browser", name}});
  question_ = app_.choose(tr("yt_browser_consent_title", {{"browser", name}}), body, std::move(answers), false, true);
}

void YtAccount::login(const std::string& lead, std::function<void(bool)> done) {
  if (!*alive_) return;
  if (!state_.ready || (question_ && !state_.signingIn)) {
    if (done) done(false);
    return;
  }
  if (done) loginDone_.push_back(std::move(done));
  if (state_.signingIn) {
    if (window_) window_->focus();
    return;
  }
  state_.signingIn = true;
  if (state_.loginConsent && lead.empty()) {
    openLogin();
    return;
  }
  std::string body = lead;
  if (!state_.loginConsent) {
    if (!body.empty()) body += "\n\n";
    body += tr("yt_login_consent_body");
  }
  if (!lead.empty()) body += "\n\n" + std::string(tr("yt_login_resume_note"));
  dismissed_ = [this, alive = alive_] {
    if (!*alive) return;
    questionClosed();
    finishLogin(false);
  };
  const auto accept = [this, alive = alive_] {
    if (!*alive || !state_.signingIn) return;
    questionClosed();
    state_.loginConsent = true;
    app_.settings.setFlag("ytLoginConsent", true);
    openLogin();
  };
  question_ = app_.choose(std::string(tr(state_.loginConsent ? "yt_login_now_title" : "yt_login_consent_title")), body,
                          {{std::string(tr("yt_login_consent_ok")), accept}, {std::string(tr("cancel")), dismissed_}}, false, true);
}

// ---- sign-in window --------------------------------------------------------
void YtAccount::openLogin() {
  if (!state_.loginConsent || app_.options.dataDir.empty()) {
    finishLogin(false);
    return;
  }
  app_.flash(std::string(tr("yt_login_opening")));
  const uint64_t id = ++windowId_;
  pollAt_ = app_.now() + 0.8;
  finishAt_ = 0;
  reading_ = finishing_ = closed_ = false;
  sys::WebWindowOptions options;
  options.title = std::string(tr("yt_login_consent_title"));
  options.url = "https://accounts.google.com/ServiceLogin?service=youtube&continue=https%3A%2F%2Fwww.youtube.com%2F";
  options.folder = sys::join(app_.options.dataDir, "web-youtube");
  options.width = 520;
  options.height = 720;
  options.allowed = youTubePage;
  options.closed = [this, alive = alive_, id] {
    if (!*alive || id != windowId_) return;
    app_.main.post([this, alive, id] {
      if (!*alive || id != windowId_ || finishing_) return;
      closed_ = true;
      if (!reading_) pollCookies(true);  // else the answer on its way decides
    });
  };
  options.failed = [this, alive = alive_, id](const std::string&) {
    if (!*alive || id != windowId_) return;
    app_.main.post([this, alive, id] {
      if (*alive && id == windowId_ && !finishing_) finishLogin(false);
    });
  };
  window_ = sys::openWebWindow(std::move(options));
  if (!window_) finishLogin(false);
}

void YtAccount::pollCookies(bool finalRead) {
  if (!window_ || reading_ || finishing_) return;
  reading_ = true;
  pollAt_ = app_.now() + 0.8;
  window_->cookies("", [this, alive = alive_, id = windowId_, finalRead](std::vector<sys::WebCookie> cookies) {
    if (!*alive || id != windowId_) return;
    reading_ = false;
    auto jar = YtJar::fromCookies(cookies, sys::unixTime());
    if (!jar.signedIn) {
      finishAt_ = 0;
      if (!closed_) return;
      app_.main.post([this, alive, id] {
        if (*alive && id == windowId_) finishLogin(false);
      });
      return;
    }
    if (!finalRead && !closed_) {
      // Let the remaining cookies arrive before closing the session.
      finishAt_ = app_.now() + 2.5;
      return;
    }
    finishing_ = true;
    const uint64_t gen = ++generation_;
    store_->generation = gen;
    app_.workers.run([store = store_, gen, jar = std::move(jar)]() mutable {
      std::lock_guard lock(store->mutex);
      if (gen != store->generation) return false;
      store->jar = std::move(jar);
      store->save();
      return true;
    }, [this, alive, id](bool saved) {
      if (!*alive || id != windowId_) return;
      const auto complete = [this, alive, id, saved] {
        if (!*alive || id != windowId_) return;
        app_.main.post([this, alive, id, saved] {
          if (*alive && id == windowId_) finishLogin(saved);
        });
      };
      if (window_) window_->clear(complete);
      else complete();
    });
  });
}

void YtAccount::finishLogin(bool success) {
  ++windowId_;
  window_.reset();
  reading_ = finishing_ = state_.signingIn = false;
  state_.signedIn = store_->signedIn.load();
  state_.hasData = store_->hasData.load();
  if (!success && !state_.hasData) {
    state_.loginConsent = false;
    app_.settings.set("ytLoginConsent", Json::null());
  }
  app_.flash(std::string(tr(success ? "yt_login_ok" : "yt_login_cancelled")));
  auto callbacks = std::exchange(loginDone_, {});
  for (auto& callback : callbacks) callback(success);
}

void YtAccount::logout() {
  if (!*alive_) return;
  const uint64_t gen = ++generation_;
  store_->generation = gen;
  ++windowId_;
  if (window_) window_->clear([] {});
  window_.reset();
  state_.signingIn = state_.signedIn = state_.hasData = state_.loginConsent = false;
  state_.ready = false;
  app_.settings.set("ytLoginConsent", Json::null());
  auto callbacks = std::exchange(loginDone_, {});
  for (auto& callback : callbacks) callback(false);
  app_.workers.run([store = store_, gen] {
    std::lock_guard lock(store->mutex);
    if (gen != store->generation) return false;
    store->jar = {};
    if (!store->path.empty()) {
      sys::removeFile(store->path);
      sys::removeFile(store->path + ".tmp");
    }
    store->publish();
    return !store->hasData.load();
  }, [this, alive = alive_, gen](bool removed) {
    if (!*alive || gen != generation_) return;
    state_.ready = true;
    update();
    app_.flash(std::string(tr(removed ? "yt_logout_done" : "app_file_busy")));
  });
}

void YtAccount::update() {
  if (!*alive_) return;
  if (state_.ready) {
    const double expiry = store_->expires.load();
    state_.signedIn = store_->signedIn.load() && (!expiry || expiry > sys::unixTime());
    state_.hasData = store_->hasData.load();
  }
  if (question_ && !app_.ui.dialogOpen(question_)) {
    auto cancel = std::move(dismissed_);
    questionClosed();
    if (cancel) cancel();
  }
  if (!window_ || finishing_ || reading_) return;
  if (finishAt_ > 0) {
    if (app_.now() >= finishAt_) pollCookies(true);
  } else if (app_.now() >= pollAt_) pollCookies(false);
}

}  // namespace omapp
