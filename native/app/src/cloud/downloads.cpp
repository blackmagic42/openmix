#include "cloud/downloads.h"

#include "view/app.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace omapp {

namespace {

std::string trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t\r\n\v\f");
  if (first == std::string_view::npos) return {};
  return std::string(text.substr(first, text.find_last_not_of(" \t\r\n\v\f") - first + 1));
}

bool authError(const std::string& message) {
  for (const char* part : {"sign in", "confirm your age", "age-restricted", "age restricted", "inappropriate for some users", "--cookies", "login required"}) {
    if (message.find(part) != std::string::npos) return true;
  }
  return false;
}

bool browserError(const std::string& message) {
  for (const char* part : {"failed to decrypt", "dpapi", "app-bound", "app bound", "cookie database", "cookies database"}) {
    if (message.find(part) != std::string::npos) return true;
  }
  const size_t copy = message.find("could not copy "), find = message.find("could not find ");
  return (copy != std::string::npos && message.find("cookie", copy) != std::string::npos) ||
         (find != std::string::npos && message.find("cookies", find) != std::string::npos);
}

sys::CancelFlag freshFlag() { return std::make_shared<std::atomic<bool>>(false); }

void interrupt(const sys::CancelFlag& flag) {
  if (flag) flag->store(true);
}

int percentage(double value) { return static_cast<int>(std::round(std::clamp(value, 0.0, 100.0))); }

// A saved path may have been edited outside the application. A prefix alone
// does not keep a path with a parent component inside the music folder.
bool safeFolder(const App& owner, const std::string& path) {
  if (!owner.isOwn(path) || path.find('\0') != std::string::npos) return false;
  for (size_t at = 0; at < path.size();) {
    const size_t end = std::min(path.find_first_of("/\\", at), path.size());
    const std::string_view part(path.data() + at, end - at);
    if (!part.empty() && (part.back() == '.' || part.back() == ' ')) return false;
    at = end + 1;
  }
  return true;
}

}  // namespace

// ---- lifetime and installation ---------------------------------------------
Downloads::Downloads(App& app) : app_(app), account_(app) {}
Downloads::~Downloads() { stop(); }

void Downloads::start() {
  if (!*alive_ || checking_ || setupCancel_) return;
  account_.start();
  checking_ = true;
  setupCancel_ = freshFlag();
  app_.workers.run([dir = app_.options.dataDir, custom = app_.settings.text("ytdlpPath"), flag = setupCancel_] {
    return ytdlp::find(dir, custom, flag);
  }, [this, alive = alive_](ytdlp::Program found) {
    if (!*alive) return;
    checking_ = false;
    program_ = std::move(found);
    if (program_.ok()) resolved(true);
    else if (!waiting_.empty()) ensure({});
  });
}

void Downloads::stop() {
  if (!*alive_) return;
  *alive_ = false;
  interrupt(setupCancel_);
  interrupt(jobCancel_);
  interrupt(searchCancel_);
  account_.stop();
  waiting_.clear();
  queue_.clear();
  running_ = false;
  if (downloadThread_.joinable()) downloadThread_.join();
}

void Downloads::update() {
  if (!*alive_) return;
  account_.update();
  if (installQuestion_ && !app_.ui.dialogOpen(installQuestion_)) {
    installQuestion_ = 0;
    resolved(false);
  }
  if (!running_ && !queue_.empty() && app_.now() >= nextAt_ && account_.state().ready) next();
}

std::string Downloads::status() const {
  if (installing_) return std::string(tr("ytdlp_installing"));
  if (checking_) return "…";
  if (!program_.ok()) return std::string(tr("ytdlp_status_none"));
  return tr("ytdlp_status_ok", {{"v", program_.version}, {"src", tr(program_.source == "openmix" ? "ytdlp_src_openmix" : "ytdlp_src_system")},
                                {"dir", app_.browser->ownFolder}});
}

void Downloads::ensure(std::function<void(bool)> done) {
  if (!*alive_) return;
  if (program_.ok() && !installing_) {
    if (done) done(true);
    return;
  }
  if (done) waiting_.push_back(std::move(done));
  if (checking_ || installing_ || installQuestion_ || waiting_.empty()) return;
  const auto alive = alive_;
  installQuestion_ = app_.choose("yt-dlp", std::string(tr("ytdlp_install_confirm")), {
    {std::string(tr("ok")), [this, alive] {
      if (!*alive) return;
      installQuestion_ = 0;
      install();
    }},
    {std::string(tr("cancel")), [this, alive] {
      if (!*alive) return;
      installQuestion_ = 0;
      resolved(false);
    }}
  });
}

void Downloads::resolved(bool available) {
  auto callbacks = std::exchange(waiting_, {});
  for (auto& callback : callbacks) callback(available);
}

void Downloads::install() {
  if (!*alive_ || checking_ || installing_ || installQuestion_) return;
  installing_ = true;
  setupCancel_ = freshFlag();
  app_.flash(std::string(tr("ytdlp_installing")));
  app_.workers.run([dir = app_.options.dataDir, flag = setupCancel_] {
    return ytdlp::install(dir, flag);
  }, [this, alive = alive_](ytdlp::Installation result) {
    if (!*alive) return;
    installing_ = false;
    if (result.program.ok()) {
      program_ = std::move(result.program);
      app_.flash(tr("ytdlp_installed", {{"v", program_.version}}));
    } else {
      app_.flash(tr("ytdlp_install_failed", {{"error", result.error}}));
    }
    resolved(program_.ok());
  });
}

// ---- destination -----------------------------------------------------------
std::string Downloads::destination() const {
  const std::string chosen = app_.settings.text("downloadFolder");
  return safeFolder(app_, chosen) ? chosen : app_.browser->ownFolder;
}

void Downloads::selectFolder(const std::string& path) {
  if (safeFolder(app_, path)) app_.settings.setText("downloadFolder", path);
}

void Downloads::refreshFolders() {
  const uint64_t number = ++foldersId_;
  const std::string root = app_.browser->ownFolder;
  if (root.empty()) return;
  app_.workers.run([root] { return foldersBelow(root); }, [this, alive = alive_, root, number](std::vector<std::string> paths) {
    if (!*alive || number != foldersId_ || root != app_.browser->ownFolder) return;
    paths.insert(paths.begin(), root);
    panel.folders = std::move(paths);
    const std::string chosen = destination();
    if (std::none_of(panel.folders.begin(), panel.folders.end(), [&](const std::string& path) { return sys::samePath(path, chosen); })) {
      selectFolder(root);
    }
  });
}

// ---- queue -----------------------------------------------------------------
bool Downloads::isLink(const std::string& text) {
  const std::string url = trimmed(text);
  const std::string prefix = sys::lower(std::string_view(url).substr(0, 8));
  const size_t start = prefix == "https://" ? 8u : prefix.starts_with("http://") ? 7u : 0u;
  if (!start || url.size() <= start || url.find_first_of("/?#", start) == start) return false;
  for (char c : url) {
    if (static_cast<unsigned char>(c) <= 32 || c == '\x7f' || c == '\\') return false;
  }
  return true;
}

bool Downloads::busy() const { return running_ || !queue_.empty(); }

std::string Downloads::label() const {
  if (!busy()) return std::string(tr("ytdlp_button"));
  std::string out = tr("ytdlp_button_busy", {{"pct", percentage(progress_.percent)}});
  const size_t waiting = queue_.size() - (!running_ && !queue_.empty() ? 1u : 0u);
  if (waiting) out += " (+" + std::to_string(waiting) + ")";
  return out;
}

void Downloads::button() {
  if (!*alive_) return;
  const auto alive = alive_;
  if (busy()) {
    app_.choose(std::string(tr("ytdlp_button")), std::string(tr("ytdlp_cancel_confirm")), {
      {std::string(tr("ok")), [this, alive, id = jobId_] { if (*alive && id == jobId_) cancel(); }},
      {std::string(tr("cancel")), nullptr}
    });
    return;
  }
  const std::string clip = trimmed(sys::clipboardText());
  const std::string folder = destination();
  app_.ask(tr("ytdlp_prompt_dest", {{"dir", app_.relative(folder)}}), isLink(clip) ? clip : std::string(),
           [this, alive, folder](const std::string& url) { if (*alive) add(url, -1, folder); });
}

void Downloads::add(const std::string& url, int deck, const std::string& folder) {
  if (!*alive_) return;
  if (!isLink(url)) {
    app_.flash(std::string(tr("ytdlp_bad_url")));
    return;
  }
  const bool waiting = busy();
  Job job;
  job.url = trimmed(url);
  job.folder = folder.empty() ? destination() : safeFolder(app_, folder) ? folder : app_.browser->ownFolder;
  if (deck >= 0 && deck < app_.deckCount) {
    job.deck = deck;
    job.deckRequest = app_.at(deck).request;
  }
  queue_.push_back(std::move(job));
  if (waiting) app_.flash(tr("ytdlp_queued", {{"n", queue_.size()}}));
  else if (account_.state().ready) next();
}

void Downloads::cancel() {
  if (!*alive_ || !busy()) return;
  queue_.clear();
  interrupt(jobCancel_);
  // A killed helper still owns its temporary jar until both pipes close.
  if (!downloadThread_.joinable()) {
    ++jobId_;
    running_ = false;
    current_ = {};
  }
  app_.flash(std::string(tr("ytdlp_cancelled")));
}

void Downloads::next() {
  if (running_ || queue_.empty() || !*alive_) return;
  current_ = std::move(queue_.front());
  queue_.pop_front();
  progress_ = {};
  running_ = true;
  jobCancel_ = freshFlag();
  const uint64_t id = ++jobId_;
  ensure([this, alive = alive_, id](bool ready) {
    if (!*alive || id != jobId_) return;
    if (ready) launch();
    else {
      running_ = false;
      queue_.clear();
      current_ = {};
    }
  });
}

void Downloads::launch() {
  if (!safeFolder(app_, current_.folder)) current_.folder = app_.browser->ownFolder;
  if (!safeFolder(app_, current_.folder)) {
    failed(std::string(tr("app_file_busy")));
    return;
  }
  const auto request = account_.request(current_.url, current_.route);
  const auto alive = alive_;
  const uint64_t id = jobId_;
  MainQueue* const main = &app_.main;
  app_.flash(std::string(tr("ytdlp_started")));
  const auto report = [this, main, alive, id](const ytdlp::Progress& value) {
    main->post([this, alive, id, value] {
      if (!*alive || id != jobId_ || !running_ || jobCancel_->load()) return;
      progress_ = value;
      std::string items;
      if (value.of > 1) items = " (" + std::to_string(value.item) + "/" + std::to_string(value.of) + ")";
      app_.status(tr("ytdlp_progress", {{"pct", percentage(value.percent)}, {"title", value.title.empty() ? "…" : value.title}, {"items", items}}));
    });
  };
  downloadThread_ = std::thread([this, alive, main, id, request, report, job = current_, program = program_, flag = jobCancel_] {
    sys::lowerThreadPriority();
    ytdlp::Download result;
    {
      YtAccount::Session session(request);
      result = ytdlp::download(program, job.url, job.folder, session.args(), flag, report);
      session.finish(!result.killed && result.code != -1 && !flag->load());
    }
    main->post([this, alive, id, result = std::move(result)]() mutable {
      if (!*alive || id != jobId_) return;
      if (downloadThread_.joinable()) downloadThread_.join();
      completed(std::move(result));
    });
  });
}

void Downloads::retry(Route route) {
  current_.route = route;
  if (route == Route::Account) current_.triedAccount = true;
  if (route == Route::Browser) current_.triedBrowser = true;
  queue_.push_front(std::move(current_));
  running_ = false;
  nextAt_ = app_.now() + 0.05;
}

void Downloads::loginForJob(const std::string& lead) {
  account_.login(lead, [this, alive = alive_, id = jobId_](bool ok) {
    if (!*alive || id != jobId_ || !running_) return;
    if (!ok) {
      failed({});
      return;
    }
    current_.triedWindow = true;
    retry(Route::Account);
  });
}

void Downloads::failed(const std::string& error) {
  if (!error.empty()) app_.flash(tr("ytdlp_failed", {{"error", error}}));
  running_ = false;
  current_ = {};
  nextAt_ = app_.now() + 0.05;
}

void Downloads::completed(ytdlp::Download result) {
  account_.update();
  if (jobCancel_->load()) {
    failed({});
    return;
  }
  if (!result.files.empty()) {
    const auto track = trackOf(result.files.front());
    const auto& dir = current_.folder;
    if (result.files.size() > 1) app_.flash(tr("ytdlp_done_many", {{"n", result.files.size()}, {"dir", dir}}));
    else app_.flash(tr("ytdlp_done", {{"name", track->name}, {"dir", dir}}));
    if (app_.browser->mode() == Browser::Mode::Files && sys::samePath(app_.browser->folder(), dir)) app_.browser->refresh();
    const int deck = current_.deck;
    // Do not replace a track the DJ loaded while the download was running.
    if (deck >= 0 && deck < app_.deckCount && app_.at(deck).request == current_.deckRequest) app_.load(deck, track);
    running_ = false;
    current_ = {};
    nextAt_ = app_.now() + 0.05;
    return;
  }
  const std::string error = sys::lower(result.error);
  const bool auth = authError(error);
  const bool unreadable = !auth && current_.route == Route::Browser && browserError(error);
  if (!isYouTubeUrl(current_.url) || (!auth && !unreadable)) {
    failed(result.error);
    return;
  }
  const auto& state = account_.state();
  if (state.signedIn && !current_.triedAccount) {
    app_.flash(std::string(tr("yt_using_account")));
    retry(Route::Account);
    return;
  }
  const std::string lead = unreadable ? tr("yt_browser_cookies_unreadable_lead", {{"browser", state.browserName}})
      : std::string(tr(state.signedIn && current_.triedAccount ? "yt_account_refused_lead" : "yt_auth_needed_lead"));
  if (!current_.triedBrowser && !state.signedIn && !state.browserId.empty() && !unreadable && state.browserConsent != 0) {
    const auto answer = [this, alive = alive_, id = jobId_, detail = result.error](YtAccount::Choice choice) {
      if (!*alive || id != jobId_ || !running_) return;
      if (choice == YtAccount::Choice::Browser) {
        app_.flash(tr("yt_using_browser_cookies", {{"browser", account_.state().browserName}}));
        retry(Route::Browser);
      } else if (choice == YtAccount::Choice::Window && !current_.triedWindow) {
        loginForJob({});
      } else failed(detail);
    };
    if (state.browserConsent == 1) answer(YtAccount::Choice::Browser);
    else account_.askBrowser(lead, answer);
  } else if (!current_.triedWindow) {
    loginForJob(lead);
  } else {
    app_.flash(std::string(tr("yt_auth_still_blocked")));
    failed({});
  }
}

// ---- web search ------------------------------------------------------------
void Downloads::openSearch(const std::string& text) {
  if (!*alive_) return;
  panel.open = true;
  refreshFolders();
  app_.ui.setFocus(makeId("web search query"), true);
  if (!trimmed(text).empty()) {
    panel.query = text;
    search();
  }
}

void Downloads::closeSearch() {
  panel.open = false;
  if (app_.ui.focus() == makeId("web search query")) app_.ui.setFocus(0);
}

void Downloads::search() {
  const std::string query = trimmed(panel.query);
  if (!*alive_ || query.empty()) return;
  interrupt(searchCancel_);
  searchCancel_ = freshFlag();
  const uint64_t number = ++searchId_;
  panel.rows.clear();
  panel.scroll = {};
  panel.message = tr("web_search_running");
  youtubeRows_.clear();
  soundCloudRows_.clear();
  youtubeError_.clear();
  soundCloudError_.clear();
  waitingYoutube_ = panel.youtube;
  waitingSoundCloud_ = panel.soundCloud && static_cast<bool>(searchSoundCloud);
  if (!waitingYoutube_ && !waitingSoundCloud_) {
    panel.message = tr("web_search_none");
    return;
  }
  if (waitingYoutube_) {
    ensure([this, alive = alive_, number, query](bool ready) {
      if (!*alive || number != searchId_) return;
      if (ready) searchYoutube(number, query);
      else received(number, false, {}, std::string(tr("ytdlp_status_none")));
    });
  }
  if (waitingSoundCloud_) {
    searchSoundCloud(query, [this, alive = alive_, number](Results rows, const std::string& error) {
      if (*alive && number == searchId_) received(number, true, std::move(rows), error);
    });
  }
}

void Downloads::searchYoutube(uint64_t number, const std::string& query) {
  const auto request = account_.request({}, Route::Account, true);
  app_.workers.run([query, request, program = program_, flag = searchCancel_] {
    auto result = ytdlp::search(program, query, 20, {}, flag);
    // A public search never uses the default browser's session.
    if (!flag->load() && !result.killed && ytdlp::needsSignIn(result.error)) {
      YtAccount::Session session(request);
      if (!session.args().empty()) {
        result = ytdlp::search(program, query, 20, session.args(), flag);
        session.finish(!result.killed && !flag->load());
      }
    }
    return result;
  }, [this, alive = alive_, number](const ytdlp::Search& result) {
    if (!*alive || number != searchId_) return;
    Results rows;
    for (const auto& item : result.items) rows.push_back({item.url, item.title, item.author, item.id, item.seconds, false, false});
    received(number, false, std::move(rows), result.error);
  });
}

void Downloads::received(uint64_t number, bool soundCloud, Results rows, const std::string& error) {
  if (number != searchId_) return;
  if (soundCloud) {
    for (auto& hit : rows) {
      hit.soundCloud = true;
      if (!isLink(hit.url)) hit.drm = true;
    }
    soundCloudRows_ = std::move(rows);
    soundCloudError_ = error;
    waitingSoundCloud_ = false;
  } else {
    youtubeRows_ = std::move(rows);
    youtubeError_ = error;
    waitingYoutube_ = false;
  }
  if (waitingYoutube_ || waitingSoundCloud_) return;
  panel.rows.clear();
  for (size_t i = 0; i < 40; ++i) {
    if (i < youtubeRows_.size()) panel.rows.push_back(youtubeRows_[i]);
    if (i < soundCloudRows_.size()) panel.rows.push_back(soundCloudRows_[i]);
  }
  panel.message = panel.rows.empty() ? std::string(tr("web_search_none")) : tr("web_search_count", {{"n", panel.rows.size()}});
  const auto append = [this](const char* source, const std::string& detail, bool first) {
    if (!detail.empty()) panel.message += std::string(first ? " — " : " · ") + tr("web_search_source_error", {{"src", source}, {"error", detail}});
  };
  append("YouTube", youtubeError_, true);
  append("SoundCloud", soundCloudError_, youtubeError_.empty());
}

}  // namespace omapp
