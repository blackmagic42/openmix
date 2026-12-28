// The lists of the library: folders of the PC, playlists, history, SoundCloud
// (owner: app). A folder is read by a worker; the list shows what it had until
// the new one is ready.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "model/library.h"
#include "model/settings.h"

namespace omapp {

struct TreeNode {
  enum class Kind : uint8_t { SoundCloud, ScAccount, Playlists, Playlist, Folder };
  Kind kind = Kind::Folder;
  std::string id;  // path, playlist or account
  std::string label;
  bool open = false;
  bool listed = false;   // its children are known
  bool listing = false;
  std::vector<std::unique_ptr<TreeNode>> children;
};

class Browser {
 public:
  enum class Mode : uint8_t { Files, SoundCloud, History, Playlists };

  Browser(Library& library, Settings& settings, Workers& workers);
  ~Browser() { ++*scanId_; }

  // Folder of the tracks made by OpenMix (downloads), first of the roots.
  std::string ownFolder;
  std::function<void(const std::string& message)> onStatus;  // durable message of the status line
  std::function<void()> onList;                              // another list of tracks
  // SoundCloud: filled by its own part; `row` is a row or a tree node's account.
  std::function<void()> onSoundCloudRoot;
  std::function<void(const TrackPtr& row)> onSoundCloudRow;

  // ---- what is shown
  Mode mode() const { return mode_; }
  const std::string& folder() const { return folder_; }  // "" = the roots
  const std::shared_ptr<Playlist>& playlist() const { return playlist_; }
  const std::vector<TrackPtr>& rows() const { return rows_; }
  size_t trackCount() const { return tracks_; }
  std::string cutNote() const;  // the folder has more tracks than the list shows; "" = all are there
  bool scanning() const { return scanning_; }
  bool showsAdded() const { return (mode_ == Mode::Playlists && playlist_) || (mode_ == Mode::SoundCloud && dated_); }

  int selected() const { return selected_; }
  TrackPtr selectedTrack() const { return selected_ >= 0 && selected_ < static_cast<int>(rows_.size()) ? rows_[static_cast<size_t>(selected_)] : nullptr; }
  void select(int index);
  void selectKey(const std::string& key);
  void move(int delta);

  Sort sort() const;
  void toggleSort(Column by);  // ascending, descending, then the order of the list
  const std::string& search() const { return search_; }
  void setSearch(const std::string& text);

  // ---- navigation
  void setMode(Mode m);
  void openFolder(const std::string& path, const std::string& select = {});  // `select`: key of the row to choose there
  void showRoots();
  void up();
  void enter(const TrackPtr& row);  // a folder, a playlist...
  void openPlaylist(const std::shared_ptr<Playlist>& p);
  void closePlaylist();
  void refresh();                   // the same list, read again
  void listChanged();               // the open playlist or the history changed
  // Rows made by the SoundCloud part.
  void showSoundCloud(std::vector<TrackPtr> rows, bool dated, const std::string& status);

  // ---- tree
  std::vector<std::unique_ptr<TreeNode>> tree;
  void toggle(TreeNode& n);
  void activate(TreeNode& n);
  bool current(const TreeNode& n) const;
  void refreshTree();     // the playlists or the accounts changed
  void readPlaces();      // a drive came or went (a worker asks: some take seconds to answer)
  void refreshFolders();  // the folders already read changed on the disk

 private:
  struct Scan {
    std::vector<TrackPtr> rows;
    size_t tracks = 0;
    bool truncated = false;
    bool ok = false;
  };
  static Scan scan(const std::string& dir, const std::shared_ptr<std::atomic<int>>& id, int mine);
  void show(std::vector<TrackPtr> items);
  void arrange(bool keepSelection);
  void roots();
  void listNode(TreeNode& n);
  void reveal(const std::string& path);
  TreeNode* node(const std::string& path);

  Library& library_;
  Settings& settings_;
  Workers& workers_;
  std::vector<sys::Root> places_;  // the usual folders, the drives
  Mode mode_ = Mode::Files;
  std::string folder_;
  std::shared_ptr<Playlist> playlist_;
  std::vector<TrackPtr> items_;  // the whole list, in its own order
  std::vector<TrackPtr> rows_;   // searched and sorted
  size_t tracks_ = 0;
  int selected_ = -1;
  std::string search_;
  Sort sort_, soundCloudSort_{Column::Added, false};
  bool dated_ = false;
  bool scanning_ = false;
  bool cut_ = false;  // more tracks in the folder than in the list
  std::shared_ptr<std::atomic<int>> scanId_ = std::make_shared<std::atomic<int>>(0);
  std::string revealing_;
};

}  // namespace omapp
