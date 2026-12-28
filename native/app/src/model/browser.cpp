#include "model/browser.h"

#include <algorithm>

#include "model/text.h"
#include "sys/sys.h"

namespace omapp {

using sys::samePath;
using sys::within;

namespace {

constexpr int kMaxDepth = 6;
constexpr size_t kMaxTracks = 4000;
constexpr size_t kMaxFolders = 500;

TrackPtr navigation(Track::Kind kind, const std::string& name, const std::string& path, int count = -1) {
  Track t;
  t.kind = kind;
  t.name = name;
  t.path = path;
  t.key = path;
  t.count = count;
  return finish(std::move(t));
}

bool isDrive(const std::string& path) { return path.size() <= 3 && path.size() >= 2 && path[1] == ':'; }

std::vector<sys::Entry> foldersOf(std::vector<sys::Entry>& entries) {
  std::vector<sys::Entry> out;
  for (sys::Entry& e : entries) {
    if (e.dir && e.name[0] != '.' && e.name[0] != '$') out.push_back(std::move(e));
  }
  std::vector<std::pair<std::string, size_t>> order;
  for (size_t i = 0; i < out.size(); i++) order.emplace_back(sys::sortKey(out[i].name), i);
  std::sort(order.begin(), order.end());
  if (order.size() > kMaxFolders) order.resize(kMaxFolders);
  std::vector<sys::Entry> sorted;
  for (const auto& [key, i] : order) sorted.push_back(std::move(out[i]));
  return sorted;
}

}  // namespace

Browser::Browser(Library& library, Settings& settings, Workers& workers) : library_(library), settings_(settings), workers_(workers) {
  const Json& s = settings_.json("libSort");
  sort_ = {sortColumn(s["by"].asString()), s["desc"].asBool()};
  if (sort_.by == Column::Added) sort_ = {};
}

// ---------------------------------------------------------------------------
// The list
// ---------------------------------------------------------------------------

Sort Browser::sort() const {
  if (mode_ == Mode::Playlists && playlist_) return playlist_->sort;
  if (mode_ == Mode::SoundCloud && dated_) return soundCloudSort_;
  return sort_;
}

void Browser::toggleSort(Column by) {
  Sort s = sort();
  if (s.by != by) s = {by, false};
  else if (!s.descending) s.descending = true;
  else s = {};
  if (mode_ == Mode::Playlists && playlist_) {
    playlist_->sort = s;
    library_.save(*playlist_);
  } else if (mode_ == Mode::SoundCloud && dated_) {
    soundCloudSort_ = s;
  } else {
    sort_ = s;
    Json j = Json::object();
    j.set("by", Json::string(sortName(s.by)));
    j.set("desc", Json::boolean(s.descending));
    settings_.set("libSort", std::move(j));
  }
  arrange(true);
}

void Browser::setSearch(const std::string& text) {
  if (search_ == text) return;
  search_ = text;
  arrange(true);
}

void Browser::show(std::vector<TrackPtr> items) {
  items_ = std::move(items);
  tracks_ = static_cast<size_t>(std::count_if(items_.begin(), items_.end(), [](const TrackPtr& t) { return t->playable(); }));
  arrange(true);
  if (onList) onList();
}

void Browser::arrange(bool keepSelection) {
  const TrackPtr old = selectedTrack();
  rows_.clear();
  const std::string wanted = sys::lower(search_);
  for (const TrackPtr& t : items_) {
    if (wanted.empty() || t->lower.find(wanted) != std::string::npos) rows_.push_back(t);
  }
  library_.sort(rows_, sort());
  selected_ = -1;
  if (keepSelection && old) selectKey(old->key);
  if (selected_ < 0 && !rows_.empty()) selected_ = 0;
}

void Browser::select(int index) { selected_ = rows_.empty() ? -1 : std::clamp(index, 0, static_cast<int>(rows_.size()) - 1); }

void Browser::selectKey(const std::string& key) {
  for (size_t i = 0; i < rows_.size(); i++) {
    if (rows_[i]->key == key) {
      selected_ = static_cast<int>(i);
      return;
    }
  }
}

void Browser::move(int delta) { select(std::max(0, selected_) + delta); }

// ---------------------------------------------------------------------------
// Navigation
// ---------------------------------------------------------------------------

Browser::Scan Browser::scan(const std::string& dir, const std::shared_ptr<std::atomic<int>>& id, int mine) {
  Scan s;
  std::vector<sys::Entry> entries;
  if (!sys::list(dir, entries)) return s;
  s.ok = true;
  s.rows.push_back(navigation(Track::Kind::Up, std::string(tr("parent_folder")), {}));
  std::vector<TrackPtr> tracks;
  const std::function<void(const std::vector<sys::Entry>&, int)> walk = [&](const std::vector<sys::Entry>& list, int depth) {
    for (const sys::Entry& e : list) {
      if (tracks.size() >= kMaxTracks) {
        s.truncated = true;
        return;
      }
      if (id->load(std::memory_order_relaxed) != mine) return;
      if (!e.dir) {
        if (isAudio(e.name)) tracks.push_back(trackOf(e));
      } else if (depth < kMaxDepth && e.name[0] != '.' && e.name[0] != '$' && !isDrive(dir)) {
        std::vector<sys::Entry> below;
        if (sys::list(e.path, below)) walk(below, depth + 1);
      }
    }
  };
  walk(entries, 0);
  for (const sys::Entry& f : foldersOf(entries)) s.rows.push_back(navigation(Track::Kind::Folder, f.name, f.path));
  std::sort(tracks.begin(), tracks.end(), [](const TrackPtr& a, const TrackPtr& b) { return a->order < b->order; });
  s.tracks = tracks.size();
  s.rows.insert(s.rows.end(), std::make_move_iterator(tracks.begin()), std::make_move_iterator(tracks.end()));
  return s;
}

void Browser::openFolder(const std::string& path, const std::string& select) {
  mode_ = Mode::Files;
  playlist_.reset();
  const bool same = samePath(folder_, path);
  folder_ = path;
  settings_.setText("folder", path);
  if (!same) search_.clear();
  scanning_ = true;
  if (onStatus) onStatus(tr("scanning_folder", {{"dir", path}}));
  const int mine = ++*scanId_;
  workers_.run([path, id = scanId_, mine] { return scan(path, id, mine); },
               [this, path, select, id = scanId_, mine](Scan s) {
                 if (id->load() != mine) return;  // another folder since (or no browser any more)
                 scanning_ = false;
                 if (!s.ok) {
                   if (onStatus) onStatus(tr("app_folder_unreadable", {{"dir", path}}));
                   showRoots();
                   return;
                 }
                 const size_t n = s.tracks;
                 cut_ = s.truncated;
                 show(std::move(s.rows));
                 if (!select.empty()) selectKey(select);
                 if (onStatus) onStatus(tr("lib_tracks_count", {{"n", n}}) + cutNote());
               });
  reveal(path);
}

std::string Browser::cutNote() const { return cut_ && mode_ == Mode::Files && !folder_.empty() ? tr("scan_truncated_note", {{"n", kMaxTracks}}) : std::string(); }

void Browser::roots() {
  std::vector<TrackPtr> rows;
  rows.push_back(navigation(Track::Kind::SoundCloudRoot, "SoundCloud", "sc:"));
  rows.push_back(navigation(Track::Kind::PlaylistsRoot, std::string(tr("tab_playlists")), "pl:", static_cast<int>(library_.playlists.size())));
  if (!ownFolder.empty()) rows.push_back(navigation(Track::Kind::Root, std::string(tr("app_own_music")), ownFolder));
  for (const sys::Root& r : places_) rows.push_back(navigation(Track::Kind::Root, r.name, r.path));
  show(std::move(rows));
}

void Browser::showRoots() {
  ++*scanId_;
  scanning_ = false;
  mode_ = Mode::Files;
  playlist_.reset();
  folder_.clear();
  search_.clear();
  roots();
  if (onStatus) onStatus(std::string(tr("library_root_hint")));
}

void Browser::up() {
  if (mode_ == Mode::Playlists && playlist_) {
    closePlaylist();
    return;
  }
  if (mode_ == Mode::Files && !folder_.empty()) {
    const std::string from = folder_, above = sys::folderOf(folder_);
    if (above.empty() || samePath(from, ownFolder)) {
      showRoots();
      selectKey(from);
    } else {
      openFolder(above, from);
    }
    return;
  }
  showRoots();
}

void Browser::enter(const TrackPtr& row) {
  if (!row) return;
  switch (row->kind) {
    case Track::Kind::Up: up(); break;
    case Track::Kind::Folder:
    case Track::Kind::Root: openFolder(row->path); break;
    case Track::Kind::SoundCloudRoot: setMode(Mode::SoundCloud); break;
    case Track::Kind::PlaylistsRoot: setMode(Mode::Playlists); break;
    case Track::Kind::HistoryRoot: setMode(Mode::History); break;
    case Track::Kind::Playlist:
      if (auto p = library_.playlist(row->path)) openPlaylist(p);
      break;
    case Track::Kind::ScAccount:
    case Track::Kind::ScPlaylist:
    case Track::Kind::ScLikes:
      if (onSoundCloudRow) onSoundCloudRow(row);
      break;
    case Track::Kind::File:
    case Track::Kind::SoundCloud: break;
  }
}

void Browser::setMode(Mode m) {
  const Mode before = mode_;
  mode_ = m;
  if (before != m) search_.clear();
  switch (m) {
    case Mode::Files:
      if (folder_.empty()) showRoots();
      else openFolder(folder_);
      break;
    case Mode::SoundCloud:
      ++*scanId_;
      scanning_ = false;
      playlist_.reset();
      dated_ = false;
      show({});
      if (onSoundCloudRoot) onSoundCloudRoot();
      break;
    case Mode::History:
      ++*scanId_;
      scanning_ = false;
      playlist_.reset();
      listChanged();
      break;
    case Mode::Playlists:
      ++*scanId_;
      scanning_ = false;
      playlist_.reset();
      listChanged();
      break;
  }
}

void Browser::openPlaylist(const std::shared_ptr<Playlist>& p) {
  ++*scanId_;
  scanning_ = false;
  if (playlist_ != p) search_.clear();
  mode_ = Mode::Playlists;
  playlist_ = p;
  listChanged();
}

void Browser::closePlaylist() {
  const std::string from = playlist_ ? playlist_->id : "";
  playlist_.reset();
  search_.clear();
  listChanged();
  selectKey(from);
}

void Browser::listChanged() {
  if (mode_ == Mode::History) {
    show(library_.history);
    if (onStatus) onStatus(tr("lib_tracks_count", {{"n", tracks_}}));
  } else if (mode_ == Mode::Playlists && playlist_) {
    std::vector<TrackPtr> rows{navigation(Track::Kind::Up, std::string(tr("back_to_playlists")), {})};
    rows.insert(rows.end(), playlist_->tracks.begin(), playlist_->tracks.end());
    show(std::move(rows));
    if (onStatus) onStatus(playlist_->name + " — " + tr("lib_tracks_count", {{"n", tracks_}}));
  } else if (mode_ == Mode::Playlists) {
    std::vector<TrackPtr> rows;
    for (const auto& p : library_.playlists) rows.push_back(navigation(Track::Kind::Playlist, p->name, p->id, static_cast<int>(p->tracks.size())));
    show(std::move(rows));
    if (onStatus) onStatus(tr("app_playlists_count", {{"n", library_.playlists.size()}}));
  }
}

void Browser::refresh() {
  if (mode_ == Mode::Files) {
    if (folder_.empty()) roots();
    else openFolder(folder_);
  } else if (mode_ != Mode::SoundCloud) {
    listChanged();
  }
}

void Browser::showSoundCloud(std::vector<TrackPtr> rows, bool dated, const std::string& status) {
  mode_ = Mode::SoundCloud;
  dated_ = dated;
  show(std::move(rows));
  if (onStatus) onStatus(status);
}

// ---------------------------------------------------------------------------
// Tree
// ---------------------------------------------------------------------------

void Browser::refreshTree() {
  const auto child = [](TreeNode::Kind kind, const std::string& id, const std::string& label) {
    auto n = std::make_unique<TreeNode>();
    n->kind = kind;
    n->id = id;
    n->label = label;
    return n;
  };
  if (tree.empty()) tree.push_back(child(TreeNode::Kind::SoundCloud, "sc:", "SoundCloud"));
  if (tree.size() < 2) {
    tree.push_back(child(TreeNode::Kind::Playlists, "pl:", std::string(tr("tab_playlists"))));
    if (!ownFolder.empty()) tree.push_back(child(TreeNode::Kind::Folder, ownFolder, std::string(tr("app_own_music"))));
  }
  TreeNode& lists = *tree[1];
  lists.listed = true;
  lists.children.clear();
  for (const auto& p : library_.playlists) {
    lists.children.push_back(child(TreeNode::Kind::Playlist, p->id, p->name));
    lists.children.back()->listed = true;
  }
  // The places that are still there keep their branches.
  const size_t fixed = ownFolder.empty() ? 2 : 3;
  std::vector<std::unique_ptr<TreeNode>> before;
  for (size_t i = fixed; i < tree.size(); i++) before.push_back(std::move(tree[i]));
  tree.resize(fixed);
  for (const sys::Root& r : places_) {
    const auto old = std::find_if(before.begin(), before.end(), [&](const auto& n) { return n && n->id == r.path; });
    tree.push_back(old != before.end() ? std::move(*old) : child(TreeNode::Kind::Folder, r.path, r.name));
    tree.back()->label = r.name;
  }
}

void Browser::readPlaces() {
  workers_.run([] { return sys::roots(); },
               [this, id = std::weak_ptr<std::atomic<int>>(scanId_)](std::vector<sys::Root> places) {
                 if (id.expired() || places == places_) return;
                 const bool first = places_.empty();
                 places_ = std::move(places);
                 refreshTree();
                 if (mode_ != Mode::Files) return;
                 if (folder_.empty()) roots();
                 else if (first) reveal(folder_);
               });
}

void Browser::listNode(TreeNode& n) {
  if (n.kind != TreeNode::Kind::Folder || n.listed || n.listing) return;
  n.listing = true;
  workers_.run(
      [path = n.id] {
        std::vector<sys::Entry> entries;
        sys::list(path, entries);
        return foldersOf(entries);
      },
      [this, path = n.id, id = std::weak_ptr<std::atomic<int>>(scanId_)](const std::vector<sys::Entry>& folders) {
        if (id.expired()) return;
        TreeNode* at = node(path);
        if (!at) return;
        at->listing = false;
        at->listed = true;
        // Read again: the branches that are still there keep what they had.
        std::vector<std::unique_ptr<TreeNode>> before;
        before.swap(at->children);
        for (const sys::Entry& f : folders) {
          const auto old = std::find_if(before.begin(), before.end(), [&](const auto& c) { return c && c->id == f.path; });
          at->children.push_back(old != before.end() ? std::move(*old) : std::make_unique<TreeNode>());
          at->children.back()->id = f.path;
          at->children.back()->label = f.name;
        }
        if (!revealing_.empty() && within(revealing_, path)) reveal(revealing_);
      });
}

void Browser::refreshFolders() {
  const std::function<void(TreeNode&)> again = [&](TreeNode& n) {
    if (n.kind != TreeNode::Kind::Folder || !n.listed) return;
    for (const auto& below : n.children) again(*below);
    n.listed = false;
    if (n.open) listNode(n);
  };
  for (const auto& n : tree) again(*n);
}

TreeNode* Browser::node(const std::string& path) {
  const std::function<TreeNode*(std::vector<std::unique_ptr<TreeNode>>&)> find = [&](std::vector<std::unique_ptr<TreeNode>>& list) -> TreeNode* {
    for (const auto& n : list) {
      if (n->id == path) return n.get();
      if (TreeNode* below = find(n->children)) return below;
    }
    return nullptr;
  };
  return find(tree);
}

void Browser::toggle(TreeNode& n) {
  n.open = !n.open;
  if (n.open) listNode(n);
}

void Browser::activate(TreeNode& n) {
  switch (n.kind) {
    case TreeNode::Kind::Folder: openFolder(n.id); break;
    case TreeNode::Kind::Playlists: setMode(Mode::Playlists); break;
    case TreeNode::Kind::Playlist:
      if (auto p = library_.playlist(n.id)) openPlaylist(p);
      break;
    case TreeNode::Kind::SoundCloud: setMode(Mode::SoundCloud); break;
    case TreeNode::Kind::ScAccount:
      if (onSoundCloudRow) onSoundCloudRow(navigation(Track::Kind::ScAccount, n.label, n.id));
      break;
  }
  if (!n.open) toggle(n);
}

bool Browser::current(const TreeNode& n) const {
  switch (n.kind) {
    case TreeNode::Kind::Folder: return mode_ == Mode::Files && !folder_.empty() && samePath(folder_, n.id);
    case TreeNode::Kind::Playlist: return mode_ == Mode::Playlists && playlist_ && playlist_->id == n.id;
    case TreeNode::Kind::Playlists: return mode_ == Mode::Playlists && !playlist_;
    case TreeNode::Kind::SoundCloud: return mode_ == Mode::SoundCloud;
    case TreeNode::Kind::ScAccount: return false;
  }
  return false;
}

// Opens the branches down to a folder; each level waits for the one above to be listed.
void Browser::reveal(const std::string& path) {
  revealing_ = path;
  TreeNode* at = nullptr;
  for (const auto& n : tree) {
    if (n->kind == TreeNode::Kind::Folder && within(path, n->id) && (!at || n->id.size() > at->id.size())) at = n.get();
  }
  while (at && !samePath(at->id, path)) {
    at->open = true;
    if (!at->listed) {
      listNode(*at);
      return;
    }
    TreeNode* next = nullptr;
    for (const auto& n : at->children) {
      if (within(path, n->id)) next = n.get();
    }
    at = next;
  }
  revealing_.clear();
}

}  // namespace omapp
