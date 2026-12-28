#include "cloud/soundcloud.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include "cloud/pages.h"
#include "cloud/sc_cache.h"
#include "gfx/picture.h"
#include "sys/webview.h"
#include "view/app.h"

namespace omapp {

// Installed before start, like the providers of the YouTube account.
std::function<bool(std::string_view, std::string&)> scSeal, scUnseal;

namespace {

using Rows = std::vector<TrackPtr>;

sys::CancelFlag newFlag() { return std::make_shared<std::atomic<bool>>(false); }

std::string messageFor(const ScResult& result) {
  if (result.expired || result.error == "login") return std::string(tr("sc_reconnect_account_fallback"));
  if (result.error == "drm") return std::string(tr("drm_protected_title"));
  if (result.error == "subscription") return std::string(tr("preview_30s_connect"));
  if (result.error == "disk") return std::string(tr("app_file_busy"));
  if (result.error == "bad-url") return std::string(tr("sc_paste_link_hint"));
  if (result.error == "rate") return std::string(tr("app_sc_rate"));
  if (result.error == "blocked" || result.error == "no-stream" || result.error == "not-found") return std::string(tr("app_sc_unavailable"));
  return tr("app_sc_failed", {{"code", result.status ? std::to_string(result.status) : result.error}});
}

TrackPtr trackRow(const ScTrack& source, const std::string& accountId) {
  Track row;
  row.kind = Track::Kind::SoundCloud;
  row.key = "sc:" + source.id;
  row.name = source.name;
  row.scId = source.id;
  row.account = accountId;
  row.artwork = source.artwork;
  row.waveform = source.waveform;
  row.url = source.permalink;
  row.duration = source.fullDuration > 0 ? source.fullDuration : source.duration;
  row.addedAt = source.addedAt;
  row.drm = source.drm;
  row.snippet = source.snipped;
  return finish(std::move(row));
}

Rows makeRows(const ScList& source, const std::string& accountId) {
  Rows rows;
  rows.reserve(source.playlists.size() + source.tracks.size());
  for (const auto& item : source.playlists) {
    Track row;
    row.kind = item.likes ? Track::Kind::ScLikes : Track::Kind::ScPlaylist;
    row.account = accountId;
    row.name = item.likes ? std::string(tr("app_sc_likes")) : item.name;
    row.url = item.permalink;
    row.key = "sc:" + accountId + ":" + (item.likes ? "likes" : item.permalink);
    row.count = item.count;
    rows.push_back(finish(std::move(row)));
  }
  for (const auto& item : source.tracks) rows.push_back(trackRow(item, accountId));
  return rows;
}

// ---- Published waveform ----

std::string bluePreview(const std::vector<double>& samples) {
  if (samples.empty()) return {};
  const double peak = *std::max_element(samples.begin(), samples.end());
  if (!(peak > 0) || !std::isfinite(peak)) return {};
  constexpr size_t width = 150;
  constexpr double height = 26;
  std::string bytes;
  bytes.reserve(width * 5);
  const auto byte = [](double value) { return static_cast<char>(static_cast<unsigned char>(std::lround(value))); };
  for (size_t x = 0; x < width; ++x) {
    const size_t first = x * samples.size() / width;
    const size_t last = std::max(first + 1, (x + 1) * samples.size() / width);
    double amplitude = 0;
    for (size_t i = first; i < last; ++i) amplitude = std::max(amplitude, samples[i]);
    // Cubic contrast keeps the breaks visible on heavily limited masters.
    const double r = std::pow(amplitude / peak, 3.0);
    const char h = byte(255 * std::max(1.0 / (height * 0.48), r));
    bytes += h;
    bytes += h;
    bytes += byte(40 + 140 * r);
    bytes += byte(110 + 110 * r);
    bytes += byte(230 + 25 * r);
  }
  return bytes;
}

}  // namespace

struct SoundCloud::Impl : std::enable_shared_from_this<SoundCloud::Impl> {
  explicit Impl(App& owner) : app(owner), cache(std::make_shared<ScCache>(owner.options.dataDir)) {}

  struct Login {
    Account info;
    std::string token, sealed;
  };
  struct Identity {
    std::string id, key = "anonyme", own;
    ScRequest request;
  };
  struct Job {
    std::string account;
    sys::CancelFlag flag;
  };
  struct Playback : ScResult {
    ScCopy copy;
    bool stored = false;
  };
  enum class Page { Accounts, Mine, Likes, Link, Search };
  struct View {
    Page page = Page::Accounts;
    std::string id, title, status;
    Rows rows;
    bool dated = false;
  };

  App& app;
  std::shared_ptr<ScCache> cache;
  std::shared_ptr<ScApi> api = std::make_shared<ScApi>();
  sys::CancelFlag stopped = newFlag(), browsing, loginFlag;
  std::vector<Login> users;
  std::map<std::string, View> folders;
  View current, beforeSearch;
  std::map<uint32_t, Job> jobs;
  uint32_t sequence = 0;
  std::unique_ptr<sys::WebWindow> window;
  bool started = false, ready = false, reading = false, validating = false, waitingRoot = false;
  double pollAt = 0, sweepAt = 0;
  std::map<std::string, double> images;
  std::set<std::string> waves, checked;
  int pictures = 0, running = 0;
  bool checking = false;

  Login* find(const std::string& id) {
    for (auto& user : users) if (user.info.id == id) return &user;
    return nullptr;
  }

  Login* ownerAccount() {
    for (auto& user : users) if (user.info.owner) return &user;
    return nullptr;
  }

  Identity identity(const std::string& id, const sys::CancelFlag& flag) {
    Identity result;
    result.request.cancel = flag;
    Login* const user = id.empty() ? ownerAccount() : find(id);
    if (!user) return result;
    result.id = user->info.id;
    result.own = "id:" + result.id;
    if (!user->info.expired && !user->token.empty()) {
      result.key = result.own;
      result.request.token = user->token;
    }
    return result;
  }

  // ---- Accounts ----

  void save() {
    Json entries = Json::array();
    for (const auto& user : users) {
      Json item = Json::object();
      item.set("id", Json::string(user.info.id));
      item.set("name", Json::string(user.info.name));
      item.set("owner", Json::boolean(user.info.owner));
      item.set("token", Json::string(user.sealed));
      entries.push(std::move(item));
    }
    app.settings.set("scAccounts", std::move(entries));
  }

  void expire(const Identity& who, const ScResult& result) {
    if (!result.expired || who.request.token.empty()) return;
    auto* user = find(who.id);
    if (!user || user->token != who.request.token) return;
    user->info.expired = true;
    user->token.clear();
    user->sealed.clear();
    folders.erase(who.id);
    save();
    rebuildTree();
  }

  std::string nameOf(const Login& user) const {
    return user.info.name.empty() ? tr("sc_account_default_name", {{"n", static_cast<int>(&user - users.data()) + 1}}) : user.info.name;
  }

  Rows accountRows() const {
    Rows rows;
    for (const auto& user : users) {
      Track row;
      row.kind = Track::Kind::ScAccount;
      row.account = user.info.id;
      row.path = row.account;
      row.key = "sc:acct:" + row.account;
      row.name = nameOf(user);
      if (user.info.expired) row.name += tr("sc_account_reconnect_suffix");
      rows.push_back(finish(std::move(row)));
    }
    return rows;
  }

  void rebuildTree() {
    if (!app.browser) return;
    app.browser->refreshTree();
    auto& rootNode = *app.browser->tree.front();
    rootNode.children.clear();
    rootNode.listed = true;
    if (users.size() < 2) return;
    for (const auto& row : accountRows()) {
      auto node = std::make_unique<TreeNode>();
      node->kind = TreeNode::Kind::ScAccount;
      node->id = row->account;
      node->label = row->name;
      node->listed = true;
      rootNode.children.push_back(std::move(node));
    }
  }

  void selectOwner(const std::string& id) {
    const auto* chosen = find(id);
    if (!chosen) return;
    for (auto& user : users) user.info.owner = user.info.id == id;
    save();
    app.flash(tr("sc_owner_set", {{"name", nameOf(*chosen)}}));
  }

  void accept(Login value) {
    // An account of the Electron version keeps the id the library knows it by (a UUID).
    if (!find(value.info.id)) {
      for (const auto& user : users) {
        if (user.info.name != value.info.name || user.info.id.find('-') == std::string::npos) continue;
        value.info.id = user.info.id;
        break;
      }
    }
    const auto id = value.info.id;
    const auto name = value.info.name;
    const auto* previous = ownerAccount();
    const bool hadOwner = previous != nullptr;
    const std::string previousName = previous && !previous->info.name.empty() ? previous->info.name : std::string(tr("sc_owner_unnamed"));
    auto* same = find(id);
    const bool ask = !users.empty() && (!hadOwner || !same);
    value.info.owner = same ? same->info.owner : users.empty();
    if (same) *same = std::move(value);
    else users.push_back(std::move(value));
    save();
    folders.erase(id);
    checked.clear();
    app.workers.run([disk = cache, id] { disk->welcome(id); });
    rebuildTree();
    app.flash(tr("sc_account_added", {{"name", name}}));
    browse(Page::Mine, id, {});
    if (!ask) return;
    const auto body = hadOwner ? tr("sc_owner_body_switch", {{"name", name}, {"owner", previousName}}) : tr("sc_owner_body", {{"name", name}});
    app.choose(tr("sc_owner_title", {{"name", name}}), body,
               {{std::string(tr("sc_owner_yes")), [weak = weak_from_this(), id] {
                   if (auto self = weak.lock(); self && !self->stopped->load()) self->selectOwner(id);
                 }},
                {std::string(tr("sc_owner_no")), nullptr}},
               false, true);
  }

  void dismiss(const sys::CancelFlag& flag) {
    if (flag != loginFlag || flag->exchange(true)) return;
    reading = validating = false;
    loginFlag.reset();
    window.reset();
  }

  void poll() {
    if (!window || !loginFlag || reading || validating || stopped->load()) return;
    reading = true;
    pollAt = app.now() + 1;
    window->cookies("https://soundcloud.com/", [weak = weak_from_this(), flag = loginFlag](std::vector<sys::WebCookie> cookies) {
      const auto self = weak.lock();
      if (!self || flag->load() || self->stopped->load()) return;
      self->reading = false;
      for (const auto& cookie : cookies) {
        const auto domain = sys::lower(cookie.domain);
        if (cookie.name != "oauth_token" || cookie.value.empty() || (domain != "soundcloud.com" && domain != ".soundcloud.com")) continue;
        if (cookie.expires > 0 && cookie.expires <= sys::unixTime()) continue;
        self->validating = true;
        self->app.workers.run([service = self->api, flag, token = cookie.value] {
          Login value;
          const auto profile = service->me({token, flag});
          if (!profile.ok() || flag->load()) return value;
          value.info.id = profile.userId;
          value.info.name = profile.username.empty() ? "SoundCloud" : profile.username;
          value.token = token;
          std::string encrypted;
          try {
            if (scSeal && scSeal(token, encrypted) && !encrypted.empty()) value.sealed = base64(encrypted);
          } catch (...) {
            value.sealed.clear();
          }
          return value;
        }, [weak, flag](Login value) {
          const auto state = weak.lock();
          if (!state || flag->load() || state->stopped->load() || !state->window) return;
          state->window->clear([weak, flag, value = std::move(value)] {
            if (auto live = weak.lock(); live && !flag->load() && !live->stopped->load()) {
              live->app.main.post([weak, flag, value] {
                const auto active = weak.lock();
                if (!active || flag->load() || active->stopped->load()) return;
                active->dismiss(flag);
                if (value.info.id.empty()) active->app.flash(std::string(tr("app_sc_login_failed")));
                else {
                  active->accept(value);
                  if (value.sealed.empty()) active->app.flash(std::string(tr("app_sc_memory_only")));
                }
              });
            }
          });
        });
        break;
      }
    });
  }

  // ---- Browser ----

  void display(View next) {
    current = std::move(next);
    app.list.search.clear();
    app.browser->setSearch({});
    app.browser->showSoundCloud(current.rows, current.dated, current.status);
    app.browser->select(0);
  }

  void root() {
    if (stopped->load()) return;
    if (browsing) browsing->store(true);
    if (!ready) {
      waitingRoot = true;
      app.browser->showSoundCloud({}, false, std::string(tr("sc_connecting")));
      return;
    }
    if (users.size() == 1 && !users.front().info.expired) {
      browse(Page::Mine, users.front().info.id, {});
      return;
    }
    View next;
    next.rows = accountRows();
    next.title = tr("sc_accounts_title");
    next.status = users.empty() ? std::string(tr("sc_no_account_status")) : tr("sc_accounts_status", {{"n", users.size()}});
    display(std::move(next));
  }

  void browse(Page page, const std::string& id, const std::string& text) {
    if (stopped->load()) return;
    waitingRoot = false;
    if (browsing) browsing->store(true);
    browsing = newFlag();
    const auto who = identity(id, browsing);
    if (page == Page::Search && current.page != Page::Search) beforeSearch = current;
    const auto status = page == Page::Search ? tr("sc_searching", {{"query", text}}) :
        std::string(tr(page == Page::Mine ? "sc_fetching_playlists" : page == Page::Likes ? "sc_fetching_likes" : "sc_connecting"));
    if (app.browser->mode() != Browser::Mode::SoundCloud) app.browser->showSoundCloud({}, false, status);
    else app.status(status);
    app.workers.run([service = api, page, who, text] {
      ScList result;
      if (page == Page::Mine) result = service->playlists(who.request);
      else if (page == Page::Likes) result = service->likes(who.request);
      else if (page == Page::Search) result = service->search(text, who.request);
      else result = service->resolve(text, who.request);
      return result;
    }, [weak = weak_from_this(), page, who, text](ScList result) {
      const auto self = weak.lock();
      if (!self || self->stopped->load() || who.request.cancel->load() || self->app.browser->mode() != Browser::Mode::SoundCloud) return;
      if (!result.ok()) {
        self->expire(who, result);
        self->app.status(tr("sc_error", {{"error", messageFor(result)}}));
        return;
      }
      View next;
      next.page = result.folders ? Page::Mine : page;
      next.id = who.id;
      next.rows = makeRows(result, who.id);
      next.dated = std::any_of(next.rows.begin(), next.rows.end(), [](const TrackPtr& row) { return row->addedAt > 0 && row->addedAt <= 8.64e15; });
      const size_t count = next.rows.size();
      if (page == Page::Mine) {
        next.title = tr("sc_user_playlists_title", {{"user", result.username}});
        next.status = tr("sc_user_playlists_status", {{"n", count}, {"user", result.username}});
      } else if (page == Page::Likes) {
        // Two DJs: say whose likes these are.
        next.title = self->users.size() > 1 && !result.username.empty() ? tr("sc_user_likes_title", {{"user", result.username}}) : std::string(tr("app_sc_likes"));
        next.status = tr("sc_likes_status", {{"n", count}});
      } else if (page == Page::Search) {
        next.title = tr("sc_search_title", {{"query", text}});
        next.status = tr("sc_search_results", {{"n", count}, {"query", text}});
      } else {
        next.title = result.folders ? tr("sc_user_playlists_title", {{"user", result.title}}) : result.title;
        next.status = tr("sc_playlist_status", {{"n", count}, {"title", next.title}});
      }
      if (result.folders) self->folders[who.id] = next;
      self->display(std::move(next));
    });
  }

  // Protect every deck while a manual clear or an automatic sweep runs.
  void maintain(bool all, std::function<void()> done) {
    std::vector<std::string> held;
    for (const auto& deck : app.view) {
      for (const auto& row : {deck.track, deck.coming}) if (row && !row->scId.empty()) held.push_back(row->scId);
    }
    app.workers.run([disk = cache, held, all, flag = stopped] {
      if (flag->load()) return false;
      for (const auto& id : held) disk->begin(id);
      disk->sweep(all);
      for (const auto& id : held) disk->end(id);
      return true;
    }, [flag = stopped, done = std::move(done)](bool ran) {
      if (ran && !flag->load() && done) done();
    });
  }
};

SoundCloud::SoundCloud(App& app) : impl_(std::make_shared<Impl>(app)) {}
SoundCloud::~SoundCloud() { stop(); }

void SoundCloud::start() {
  const auto state = impl_;
  if (state->started || state->stopped->load()) return;
  state->started = true;
  const auto entries = state->app.settings.json("scAccounts");
  state->app.workers.run([entries, disk = state->cache, flag = state->stopped] {
    std::vector<Impl::Login> users;
    std::map<std::string, std::string> names;
    std::set<std::string> ids;
    bool owner = false;
    for (const auto& entry : entries.items()) {
      if (flag->load()) return users;
      Impl::Login user;
      user.info.id = entry["id"].asString();
      if (user.info.id.empty() || !ids.insert(user.info.id).second) continue;
      user.info.name = entry["name"].asString();
      user.info.owner = !owner && entry["owner"].asBool();
      owner = owner || user.info.owner;
      user.sealed = entry["token"].asString();
      try {
        if (user.sealed.empty() || !scUnseal || !scUnseal(unbase64(user.sealed), user.token)) user.token.clear();
      } catch (...) {
        user.token.clear();
      }
      user.info.expired = user.token.empty();
      if (!user.info.name.empty() && !names.emplace(user.info.name, user.info.id).second) names[user.info.name].clear();
      users.push_back(std::move(user));
    }
    if (!flag->load()) disk->startup(names);
    return users;
  }, [weak = std::weak_ptr<Impl>(state)](std::vector<Impl::Login> users) {
    const auto self = weak.lock();
    if (!self || self->stopped->load()) return;
    self->users = std::move(users);
    self->ready = true;
    self->rebuildTree();
    if (self->waitingRoot && self->app.browser->mode() == Browser::Mode::SoundCloud) self->root();
  });
}

void SoundCloud::stop() {
  auto& state = *impl_;
  if (state.stopped->exchange(true)) return;
  if (state.browsing) state.browsing->store(true);
  if (state.loginFlag) state.loginFlag->store(true);
  state.window.reset();
  for (const auto& pair : state.jobs) pair.second.flag->store(true);
  state.jobs.clear();
  state.users.clear();
  if (state.started) state.app.workers.run([disk = state.cache] { disk->purgeSession(); });
}

void SoundCloud::update() {
  auto& state = *impl_;
  if (state.stopped->load()) return;
  if (state.window && state.app.now() >= state.pollAt) state.poll();
  if (state.sweepAt > 0 && state.app.now() >= state.sweepAt) {
    state.sweepAt = 0;
    state.maintain(false, {});
  }
}

std::vector<SoundCloud::Account> SoundCloud::accounts() const {
  std::vector<Account> result;
  for (const auto& user : impl_->users) result.push_back(user.info);
  return result;
}

bool SoundCloud::signingIn() const { return impl_->window != nullptr; }

void SoundCloud::signIn() {
  auto& state = *impl_;
  if (state.stopped->load() || !state.ready) return;
  if (state.window) {
    state.window->focus();
    return;
  }
  const auto flag = state.loginFlag = newFlag();
  const auto weak = std::weak_ptr<Impl>(impl_);
  sys::WebWindowOptions options;
  options.title = "SoundCloud";
  options.url = "https://soundcloud.com/signin";
  options.folder = sys::join(state.app.options.dataDir, "web-soundcloud");
  options.width = 540;
  options.allowed = soundCloudPage;
  options.navigated = [weak, flag](const std::string&) {
    if (auto self = weak.lock(); self && !flag->load()) self->poll();
  };
  options.closed = [weak, flag] {
    if (auto self = weak.lock(); self && !flag->load()) {
      self->app.main.post([weak, flag] {
        if (auto live = weak.lock(); live && !flag->load()) live->dismiss(flag);
      });
    }
  };
  options.failed = [weak, flag, close = options.closed](const std::string&) {
    if (auto self = weak.lock(); self && !flag->load()) self->app.flash(std::string(tr("app_sc_login_failed")));
    close();
  };
  state.pollAt = state.app.now() + 1;
  state.window = sys::openWebWindow(std::move(options));
  if (!state.window) {
    state.dismiss(flag);
    state.app.flash(std::string(tr("app_sc_login_failed")));
  }
}

void SoundCloud::signOut(const std::string& id) {
  auto& state = *impl_;
  const auto* user = state.find(id);
  if (!user || state.stopped->load()) return;
  const auto removed = user->info;
  if (state.browsing) state.browsing->store(true);
  for (const auto& pair : state.jobs) if (pair.second.account == removed.id) pair.second.flag->store(true);
  std::erase_if(state.users, [&](const Impl::Login& item) { return item.info.id == removed.id; });
  state.save();
  state.folders.clear();
  state.beforeSearch = {};
  state.current = {};
  state.checked.clear();
  state.app.workers.run([disk = state.cache, removed] { disk->forget(removed.id, removed.name); });
  state.rebuildTree();
  if (state.app.browser->mode() == Browser::Mode::SoundCloud) state.root();
  state.app.flash(std::string(tr("sc_account_removed")));
}

void SoundCloud::setOwner(const std::string& id) { impl_->selectOwner(id); }
void SoundCloud::showRoot() { impl_->root(); }
const std::string& SoundCloud::title() const { return impl_->current.title; }

void SoundCloud::open(const TrackPtr& row) {
  if (!row) return;
  const auto id = row->account.empty() ? row->path : row->account;
  if (row->kind == Track::Kind::ScAccount) {
    const auto* user = impl_->find(id);
    if (user && user->info.expired) signIn();
    else if (user) impl_->browse(Impl::Page::Mine, id, {});
  } else if (row->kind == Track::Kind::ScLikes) impl_->browse(Impl::Page::Likes, id, {});
  else if (row->kind == Track::Kind::ScPlaylist) impl_->browse(Impl::Page::Link, id, row->url);
  else if (row->kind == Track::Kind::SoundCloudRoot) showRoot();
}

bool SoundCloud::up() {
  auto& state = *impl_;
  if (state.stopped->load()) return false;
  if (state.browsing) state.browsing->store(true);
  if (state.current.page == Impl::Page::Search && !state.beforeSearch.status.empty()) {
    state.display(state.beforeSearch);
    return true;
  }
  if (state.current.page == Impl::Page::Accounts) return false;
  if (state.current.page != Impl::Page::Mine) {
    const auto found = state.folders.find(state.current.id);
    if (found != state.folders.end()) {
      state.display(found->second);
      return true;
    }
  }
  if (state.users.size() < 2) return false;
  state.root();
  return true;
}

void SoundCloud::search(const std::string& text) {
  if (text.find_first_not_of(" \t\r\n") == std::string::npos) {
    if (impl_->browsing) impl_->browsing->store(true);
    if (impl_->current.page == Impl::Page::Search && !up()) showRoot();
    else if (!impl_->current.status.empty()) impl_->app.status(impl_->current.status);
    return;
  }
  impl_->browse(Impl::Page::Search, impl_->current.id, text);
}

bool SoundCloud::isLink(const std::string& url) { return ScApi::isLink(url); }
void SoundCloud::openLink(const std::string& url) { impl_->browse(Impl::Page::Link, impl_->current.id, url); }

// ---- Playback ----

uint32_t SoundCloud::fetch(const TrackPtr& t, std::function<void(double)> progress,
                           std::function<void(const std::string&, const std::string&)> done) {
  auto& state = *impl_;
  if (state.stopped->load()) return 0;
  do { ++state.sequence; } while (!state.sequence || state.jobs.contains(state.sequence));
  const auto number = state.sequence;
  const auto flag = newFlag();
  const auto who = state.identity(t ? t->account : std::string{}, flag);
  state.jobs.emplace(number, Impl::Job{who.id, flag});
  const auto weak = std::weak_ptr<Impl>(impl_);
  const auto report = [weak, flag, queue = &state.app.main, progress = std::move(progress)](double part) {
    if (!progress || flag->load()) return;
    queue->post([weak, flag, progress, part] {
      if (auto self = weak.lock(); self && !self->stopped->load() && !flag->load()) progress(part);
    });
  };
  const std::string id = t ? t->scId : std::string{};
  state.app.workers.run([service = state.api, disk = state.cache, id, who, report, drm = t && t->drm] {
    Impl::Playback result;
    if (drm || id.empty()) {
      result.error = drm ? "drm" : "not-found";
      return result;
    }
    if (who.request.cancel->load()) return result;
    disk->begin(id);
    struct End {
      ScCache& cache;
      const std::string& key;
      ~End() { cache.end(key); }
    } end{*disk, id};
    result.copy = disk->find(id, who.key, who.own);
    if (!result.copy.found() && !who.request.cancel->load()) {
      const auto audio = service->download(id, who.request, report);
      static_cast<ScResult&>(result) = audio;
      if (audio.ok()) {
        result.copy = disk->store(id, who.key, who.own, audio, who.request.cancel);
        result.stored = result.copy.found();
        if (!result.stored) result.error = "disk";
      }
    }
    return result;
  }, [weak, number, who, t, done = std::move(done)](Impl::Playback result) {
    const auto self = weak.lock();
    if (!self || self->stopped->load() || !self->jobs.erase(number)) return;
    if (who.request.cancel->exchange(true)) {
      if (done) done({}, std::string(tr("sc_account_removed")));
      return;
    }
    self->expire(who, result);
    if (!result.copy.found()) {
      logLine("load: [soundcloud] " + (t ? t->scId : std::string{}) + ": " + result.error + (result.status ? " (" + std::to_string(result.status) + ")" : ""));
      if (done) done({}, messageFor(result));
      return;
    }
    t->snippet = !result.copy.rights.full;
    if (t->snippet) self->app.status(std::string(tr("preview_30s_connect")));
    if (result.stored) {
      self->sweepAt = self->app.now() + 1;
      self->checked.erase(t->key + "|" + who.key);
    }
    if (done) done(result.copy.path, {});
  });
  return number;
}

void SoundCloud::cancel(uint32_t request) {
  auto& jobs = impl_->jobs;
  const auto found = jobs.find(request);
  if (found == jobs.end()) return;
  found->second.flag->store(true);
  jobs.erase(found);
}

// ---- Artwork and small waveforms ----

bool SoundCloud::artwork(const TrackPtr& t, float uv[4]) {
  return t && artworkUrl(t->artwork, uv);
}

bool SoundCloud::artworkUrl(const std::string& url, float uv[4]) {
  auto& state = *impl_;
  if (state.stopped->load() || !state.app.renderer || !ScApi::isCdn(url)) return false;
  const auto key = static_cast<uint64_t>(std::hash<std::string>{}("sc:art:" + url));
  if (state.app.renderer->imageSlot(key, uv)) return true;
  const auto it = state.images.find(url);
  if (state.pictures >= 2 || (it != state.images.end() && (it->second < 0 || it->second > state.app.now()))) return false;
  state.images[url] = -1;
  ++state.pictures;
  state.app.workers.run([service = state.api, flag = state.stopped, url] {
    std::vector<uint8_t> pixels;
    const auto answer = service->artwork(url, flag);
    if (answer.ok() && !flag->load() && !decodePicture(reinterpret_cast<const uint8_t*>(answer.body.data()), answer.body.size(), kImageSize, pixels)) {
      pixels.clear();
    }
    return pixels;
  }, [weak = std::weak_ptr<Impl>(impl_), url, key](const std::vector<uint8_t>& pixels) {
    const auto self = weak.lock();
    if (!self || self->stopped->load()) return;
    --self->pictures;
    float coords[4]{};
    if (!pixels.empty() && self->app.renderer && self->app.renderer->setImage(key, pixels.data(), kImageSize, kImageSize, coords)) {
      self->images.erase(url);
    } else self->images[url] = self->app.now() + 60;
  });
  return false;
}

void SoundCloud::wantPreview(const TrackPtr& t) {
  auto& state = *impl_;
  if (!t || t->kind != Track::Kind::SoundCloud || t->scId.empty() || state.stopped->load() || !state.ready) return;
  const auto known = state.app.library.known(t->key);
  const bool missing = !known || known->preview.empty();
  if (missing && !t->waveform.empty() && state.running < 4 && state.waves.insert(t->key).second) {
    ++state.running;
    state.app.workers.run([service = state.api, flag = state.stopped, url = t->waveform] {
      return bluePreview(service->waveform(url, flag));
    }, [weak = std::weak_ptr<Impl>(impl_), key = t->key](std::string bytes) {
      const auto self = weak.lock();
      if (!self || self->stopped->load()) return;
      --self->running;
      const auto existing = self->app.library.known(key);
      if (bytes.empty() || (existing && !existing->preview.empty())) return;
      self->app.library.edit(key, [&](Known& value) {
        value.preview = std::move(bytes);
        value.quickPreview = true;
        value.seen = sys::unixTime() * 1000.0;
      });
    });
  }
  if (state.checking || t->drm || t->duration > 1800 || !state.app.analyser) return;
  if (!missing && !known->quickPreview && (known->musicKey >= 0 || known->keyFailed || known->bpm <= 0)) return;
  const auto who = state.identity(t->account, state.stopped);
  if (!state.checked.insert(t->key + "|" + who.key).second) return;
  state.checking = true;
  state.app.workers.run([disk = state.cache, id = t->scId, who] {
    return disk->find(id, who.key, who.own, false);
  }, [weak = std::weak_ptr<Impl>(impl_), t, who](ScCopy copy) {
    const auto self = weak.lock();
    if (!self || self->stopped->load()) return;
    self->checking = false;
    if (!copy.found() || !copy.rights.full || !self->app.analyser || (!who.id.empty() && !self->find(who.id))) return;
    // Only the helper sees a file. History and playlists keep the SoundCloud reference.
    auto local = std::make_shared<Track>(*t);
    local->kind = Track::Kind::File;
    local->path = std::move(copy.path);
    local->snippet = false;
    self->app.analyser->hurry(local);
  });
}

// ---- Phone ----

void SoundCloud::guestSearch(const std::string& query, std::function<void(bool, std::vector<Phone::Hit>)> done) {
  auto& state = *impl_;
  if (state.stopped->load()) return;
  state.app.workers.run([service = state.api, flag = state.stopped, query] {
    return service->search(query, {{}, flag});
  }, [flag = state.stopped, done = std::move(done)](ScList result) {
    if (flag->load() || !done) return;
    std::vector<Phone::Hit> hits;
    if (result.ok()) {
      for (const auto& item : result.tracks) {
        if (!ScApi::isLink(item.permalink) || !item.permalink.starts_with("https://")) continue;
        Phone::Hit hit;
        hit.name = item.name;
        hit.artist = item.artist;
        hit.url = item.permalink;
        if (ScApi::isLink(item.artistUrl)) hit.artistUrl = item.artistUrl;
        if (ScApi::isCdn(item.artwork)) hit.artwork = item.artwork;
        hit.seconds = item.duration;
        hit.drm = item.drm;
        hits.push_back(std::move(hit));
      }
    }
    done(result.ok(), std::move(hits));
  });
}

void SoundCloud::resolveTrack(const std::string& url, std::function<void(TrackPtr)> done) {
  auto& state = *impl_;
  if (state.stopped->load()) return;
  const auto who = state.identity(state.current.id, state.stopped);
  state.app.workers.run([service = state.api, who, url] { return service->resolve(url, who.request); },
                        [weak = std::weak_ptr<Impl>(impl_), who, done = std::move(done)](ScList result) {
    const auto self = weak.lock();
    if (!self || self->stopped->load() || !done) return;
    self->expire(who, result);
    if (!result.ok() || result.tracks.empty() || (!who.id.empty() && !self->find(who.id))) done(nullptr);
    else done(trackRow(result.tracks.front(), who.id));
  });
}

// ---- Cache ----

void SoundCloud::usage(std::function<void(uint64_t, int)> done) {
  if (impl_->stopped->load()) return;
  impl_->app.workers.run([disk = impl_->cache] { return disk->usage(); }, [flag = impl_->stopped, done = std::move(done)](ScUsage result) {
    if (!flag->load() && done) done(result.bytes, result.tracks);
  });
}

void SoundCloud::clearCopies(std::function<void()> done) {
  if (!impl_->stopped->load()) impl_->maintain(true, std::move(done));
}

}  // namespace omapp
