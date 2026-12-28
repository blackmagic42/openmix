// Downloads and web search. The interface owns the queue and the results.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "cloud/yt_account.h"
#include "cloud/ytdlp.h"
#include "ui/widgets.h"

namespace omapp {

class App;

class Downloads {
 public:
  explicit Downloads(App& app);
  ~Downloads();
  Downloads(const Downloads&) = delete;
  Downloads& operator=(const Downloads&) = delete;

  void start();
  void stop();
  void update();  // before each picture, even while a dialog is open
  void add(const std::string& url, int deck = -1, const std::string& folder = {});
  void button();
  std::string label() const;
  bool busy() const;
  void cancel();
  static bool isLink(const std::string& text);

  // ---- settings ----
  YtAccount& account() { return account_; }
  std::string status() const;
  void install();
  bool installing() const { return installing_; }
  std::string destination() const;
  void selectFolder(const std::string& path);
  void refreshFolders();

  // ---- web search ----
  struct Hit {
    std::string url, title, author, id;
    double seconds = 0;
    bool soundCloud = false, drm = false;
  };
  using Results = std::vector<Hit>;
  std::function<void(const std::string& text, std::function<void(Results, const std::string& error)>)> searchSoundCloud;
  struct Panel {
    bool open = false, youtube = true, soundCloud = true;
    std::string query, message;
    Results rows;
    std::vector<std::string> folders;
    Scroll scroll;
    Rect bounds;
  } panel;
  void openSearch(const std::string& text);
  void closeSearch();
  void search();

 private:
  using Route = YtAccount::Route;
  struct Job {
    std::string url, folder;
    int deck = -1;
    uint32_t deckRequest = 0;
    Route route = Route::Anonymous;
    bool triedAccount = false, triedBrowser = false, triedWindow = false;
  };
  void ensure(std::function<void(bool)> done);
  void resolved(bool available);
  void next();
  void launch();
  void completed(ytdlp::Download result);
  void retry(Route route);
  void loginForJob(const std::string& lead);
  void failed(const std::string& error);
  void searchYoutube(uint64_t number, const std::string& query);
  void received(uint64_t number, bool soundCloud, Results rows, const std::string& error);

  App& app_;
  YtAccount account_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  ytdlp::Program program_;
  sys::CancelFlag setupCancel_, jobCancel_, searchCancel_;
  std::thread downloadThread_;
  std::vector<std::function<void(bool)>> waiting_;
  bool checking_ = false, installing_ = false, running_ = false;
  int installQuestion_ = 0;
  std::deque<Job> queue_;
  Job current_;
  ytdlp::Progress progress_;
  double nextAt_ = 0;
  uint64_t jobId_ = 0, searchId_ = 0, foldersId_ = 0;
  Results youtubeRows_, soundCloudRows_;
  std::string youtubeError_, soundCloudError_;
  bool waitingYoutube_ = false, waitingSoundCloud_ = false;
};

void searchPanel(App& app);
float downloadSettingsHeight(App& app);
void downloadSettings(App& app, Ui& u, const Rect& r);

}  // namespace omapp
