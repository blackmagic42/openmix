// The folder of the music of OpenMix. Files are only moved, renamed and thrown
// in the recycle bin inside it; a track that comes from elsewhere is moved into
// it, never copied. The playlists, the history and the decks follow the files.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>

#include "cloud/downloads.h"
#include "stems/separator.h"
#include "view/app.h"

namespace omapp {

using sys::samePath;
using sys::within;

namespace {

constexpr int kFolderLevels = 3;
constexpr size_t kMaxFolders = 300, kMaxFollowed = 5000;

std::string words(std::string_view key) { return std::string(plain(tr(key))); }

// "House/Deep: 90's" -> "House\Deep_ 90's"
std::string folderPath(const std::string& text) {
  std::string out;
  for (size_t at = 0; at <= text.size();) {
    const size_t end = std::min(text.find_first_of("/\\", at), text.size());
    const std::string part = text.substr(at, end - at);
    if (part.find_first_not_of(" .") != std::string::npos) out = sys::join(out, safeName(part, 80));
    at = end + 1;
  }
  return out;
}

// What a worker did with files and folders.
struct Result {
  Moves files;  // each track, and where it is now
  std::vector<std::pair<std::string, std::string>> folders;
  std::string error;  // key of a sentence, of the last thing refused
};

Track folderRow(const std::string& path) {
  Track t;
  t.kind = Track::Kind::Folder;
  t.path = path;
  return t;
}

void moveFolder(const std::string& from, const std::string& to, Result& r) {
  if (sys::exists(to) && !samePath(from, to)) {
    r.error = "dl_name_taken";
    return;
  }
  // Its tracks are listed before: what is known of each one follows it.
  std::vector<sys::Entry> tracks;
  const std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
    std::vector<sys::Entry> entries;
    if (depth > 8 || !sys::list(dir, entries)) return;
    for (sys::Entry& e : entries) {
      if (tracks.size() >= kMaxFollowed) return;
      if (e.dir) walk(e.path, depth + 1);
      else if (isAudio(e.name)) tracks.push_back(std::move(e));
    }
  };
  walk(from, 0);
  if (!sys::moveFile(from, to)) {
    r.error = "app_file_busy";
    return;
  }
  r.folders.emplace_back(from, to);
  for (const sys::Entry& e : tracks) {
    sys::Entry now = e;
    now.path = to + e.path.substr(from.size());
    r.files.emplace_back(trackOf(e), trackOf(now));
  }
}

// Byte for byte: a name and a size are not enough to throw a track away.
bool sameContent(const std::string& a, const std::string& b) {
  const auto open = [](const std::string& path) { return std::unique_ptr<std::FILE, int (*)(std::FILE*)>(sys::openFile(path), std::fclose); };
  const auto x = open(a), y = open(b);
  if (!x || !y) return false;
  std::vector<char> p(size_t{1} << 18), q(p.size());
  for (;;) {
    const size_t n = std::fread(p.data(), 1, p.size(), x.get());
    if (std::fread(q.data(), 1, q.size(), y.get()) != n || std::memcmp(p.data(), q.data(), n) != 0) return false;
    if (n < p.size()) return !std::ferror(x.get()) && !std::ferror(y.get());
  }
}

void moveTrack(const TrackPtr& t, const std::string& dir, Result& r) {
  sys::Entry file, there;
  if (!isAudio(t->path)) {
    r.error = "dl_place_not_audio";
    return;
  }
  if (samePath(sys::folderOf(t->path), dir)) {
    r.error = "app_already_there";
    return;
  }
  if (!sys::info(t->path, file) || file.dir) {
    r.error = "app_file_busy";
    return;
  }
  std::string to = sys::join(dir, sys::fileName(t->path));
  if (sys::info(to, there) && !there.dir && there.size == file.size && sameContent(t->path, to)) {
    // The same file is already there: this one is one too many.
    if (sys::recycle(t->path)) r.files.emplace_back(t, trackOf(there));
    else r.error = "app_file_busy";
    return;
  }
  const std::string name = sys::withoutExtension(sys::fileName(to)), extension = sys::fileName(to).substr(name.size());
  for (int n = 2; sys::exists(to) && n < 1000; n++) to = sys::join(dir, name + " (" + std::to_string(n) + ")" + extension);
  if (sys::moveFile(t->path, to) && sys::info(to, there)) r.files.emplace_back(t, trackOf(there));
  else r.error = "app_file_busy";
}

}  // namespace

std::vector<std::string> foldersBelow(const std::string& root) {
  std::vector<std::string> out;
  const std::function<void(const std::string&, int)> walk = [&](const std::string& dir, int depth) {
    std::vector<sys::Entry> entries;
    sys::list(dir, entries);
    std::erase_if(entries, [](const sys::Entry& e) { return !e.dir || e.name[0] == '.'; });
    std::sort(entries.begin(), entries.end(), [](const sys::Entry& a, const sys::Entry& b) { return sys::sortKey(a.name) < sys::sortKey(b.name); });
    for (const sys::Entry& e : entries) {
      if (out.size() >= kMaxFolders) return;
      out.push_back(e.path);
      if (depth < kFolderLevels) walk(e.path, depth + 1);
    }
  };
  walk(root, 1);
  return out;
}

bool App::isOwn(const std::string& path) const { return !path.empty() && !browser->ownFolder.empty() && within(path, browser->ownFolder); }

std::string App::relative(const std::string& path) const {
  const std::string& root = browser->ownFolder;
  if (!isOwn(path)) return sys::fileName(path);
  std::string below = path.substr(std::min(path.size(), root.size()));
  while (!below.empty() && below[0] == '\\') below.erase(0, 1);
  if (below.empty()) return words("dl_native_root");
  for (size_t at = 0; (at = below.find('\\', at)) != std::string::npos;) {
    below.replace(at, 1, " › ");
    at += 5;
  }
  return below;
}

// The files went elsewhere: everything that names them follows.
void App::followed(const Moves& files, const std::vector<std::pair<std::string, std::string>>& folders) {
  library.relocate(files);
  std::unordered_map<std::string, TrackPtr> to;
  for (const auto& [from, now] : files) to[from->key] = now;
  const auto follow = [&](TrackPtr& t) {
    if (const auto found = t ? to.find(t->key) : to.end(); found != to.end()) t = found->second;
  };
  for (DeckView& v : view) {
    follow(v.track);
    for (TrackPtr& t : v.queue) follow(t);
  }
  bool bank = false;
  std::vector<std::pair<std::string, std::string>> paths;
  for (const auto& [from, now] : files) {
    paths.emplace_back(from->path, now->path);
    for (int d = 0; d < kDecks; d++) {
      // Not during a separation, which knows it by its old name.
      if (!separator->busy(d) && samePath(at(d).file, from->path)) at(d).file = now->path;
    }
    if (used_.erase(from->key)) used_[now->key] = true;
    for (Sample& s : samples) {
      if (s.path.empty() || !samePath(s.path, from->path)) continue;
      s.path = now->path;
      bank = true;
    }
  }
  if (bank) saveSamples();
  if (!paths.empty()) separator->moved(std::move(paths));
  std::string here = browser->folder();
  for (const auto& [from, now] : folders) {
    if (within(here, from)) here = now + here.substr(from.size());
  }
  if (browser->mode() == Browser::Mode::Files && here != browser->folder()) browser->openFolder(here);
  else browser->refresh();
  browser->refreshFolders();
}

void App::moveInto(const std::string& folder, const DragData& data) {
  const auto* const drag = std::any_cast<DragTracks>(&data.value);
  if (!drag) {
    if (const auto* const url = std::any_cast<std::string>(&data.value); url && isOwn(folder)) downloads->add(*url, -1, folder);
    return;
  }
  std::vector<TrackPtr> tracks = drag->tracks;
  std::erase_if(tracks, [](const TrackPtr& t) { return t->kind != Track::Kind::File && t->kind != Track::Kind::Folder; });
  if (tracks.empty() || !isOwn(folder)) {
    flash(std::string(tr("dl_drop_no_audio")));
    return;
  }
  workers.run(
      [folder, tracks, root = browser->ownFolder] {
        Result r;
        sys::makeDirs(folder);
        for (const TrackPtr& t : tracks) {
          if (t->kind == Track::Kind::File) {
            moveTrack(t, folder, r);
          } else if (!within(t->path, root) || samePath(t->path, root) || within(folder, t->path)) {
            r.error = "app_folder_not_here";
          } else if (samePath(sys::folderOf(t->path), folder)) {
            r.error = "app_already_there";
          } else {
            moveFolder(t->path, sys::join(folder, sys::fileName(t->path)), r);
          }
        }
        return r;
      },
      [this, folder, asked = tracks.size()](const Result& r) {
        if (!r.files.empty() || !r.folders.empty()) followed(r.files, r.folders);
        if (r.folders.empty() && r.files.empty()) {
          flash(r.error == "dl_place_not_audio" ? std::string(tr(r.error)) : tr("dl_place_failed", {{"error", tr(r.error)}}), 6);
        } else if (r.folders.size() == 1 && asked == 1) {
          flash(tr("dl_dir_moved", {{"name", sys::fileName(r.folders[0].first)}, {"dest", relative(folder)}}));
        } else if (r.files.size() == 1) {
          flash(tr("dl_place_moved", {{"name", r.files[0].second->name}}));
        } else {
          flash(tr("dl_place_many", {{"n", r.files.size()}, {"dest", relative(folder)}}));
        }
      });
}

void App::newFolder(const std::string& parent, std::function<void(const std::string&)> then) {
  ask(tr("dl_newdir_here_prompt", {{"dir", relative(parent)}}), {}, [this, parent, then = std::move(then)](const std::string& answer) {
    const std::string name = folderPath(answer), path = sys::join(parent, name);
    if (name.empty() || !isOwn(path)) return;
    workers.run([path] { return sys::makeDirs(path) && sys::exists(path); }, [this, path, name, then](bool made) {
      if (!made) {
        flash(tr("dl_newdir_failed", {{"error", tr("app_file_busy")}}), 6);
        return;
      }
      browser->refresh();
      browser->refreshFolders();
      if (then) then(path);
      else flash(tr("dl_newdir_made", {{"name", name}}));
    });
  });
}

void App::rename(const std::string& path, bool folder) {
  const std::string file = sys::fileName(path), name = folder ? file : sys::withoutExtension(file), extension = file.substr(name.size());
  ask(std::string(tr("dl_rename_prompt")), name, [this, path, folder, name, extension](const std::string& answer) {
    const std::string wanted = safeName(answer);
    if (wanted == name || !isOwn(path) || samePath(path, browser->ownFolder)) return;
    workers.run(
        [path, folder, to = sys::join(sys::folderOf(path), wanted + extension)] {
          Result r;
          sys::Entry e, now;
          if (folder) {
            moveFolder(path, to, r);
          } else if (sys::exists(to) && !samePath(path, to)) {
            r.error = "dl_name_taken";
          } else if (sys::info(path, e) && sys::moveFile(path, to) && sys::info(to, now)) {
            r.files.emplace_back(trackOf(e), trackOf(now));
          } else {
            r.error = "app_file_busy";
          }
          return r;
        },
        [this, wanted](const Result& r) {
          if (!r.error.empty()) {
            flash(tr("dl_rename_failed", {{"error", tr(r.error)}}), 6);
            return;
          }
          followed(r.files, r.folders);
          flash(tr("dl_renamed", {{"name", wanted}}));
        });
  });
}

void App::trash(const std::string& path, bool folder) {
  if (!isOwn(path) || samePath(path, browser->ownFolder)) return;
  const std::string name = sys::fileName(path);
  choose(words("dl_menu_trash"), tr(folder ? "dl_trash_dir_confirm" : "dl_trash_confirm", {{"name", name}}),
         {{words("dl_menu_trash"),
           [this, path, name] {
             workers.run([path] { return sys::recycle(path); }, [this, path, name](bool done) {
               flash(done ? tr("dl_trashed", {{"name", name}}) : tr("dl_trash_failed", {{"error", tr("app_file_busy")}}));
               if (browser->mode() == Browser::Mode::Files && within(browser->folder(), path)) browser->openFolder(sys::folderOf(path));
               else browser->refresh();
               browser->refreshFolders();
             });
           }},
          {std::string(tr("cancel")), nullptr}},
         true);
}

void App::folderMenu(const std::string& path) {
  std::vector<MenuItem> items;
  const auto add = [&](std::string label, std::function<void()> run) { items.push_back({std::move(label), std::move(run)}); };
  add(words("dl_menu_open"), [this, path] { browser->openFolder(path); });
  add(words("show_in_folder"), [this, path] { workers.run([path] { sys::revealFile(path); }); });
  if (isOwn(path)) {
    const std::string above = sys::folderOf(path), root = browser->ownFolder;
    const bool isRoot = samePath(path, root);
    items.push_back(menuSeparator());
    add(words("dl_menu_newdir"), [this, path] { newFolder(path); });
    add(words("dl_menu_dest"), [this, path] {
      downloads->selectFolder(path);
      flash(tr("dl_dest_set", {{"dir", relative(path)}}));
    });
    if (!isRoot) {
      if (!samePath(above, root)) {
        const DragData one{kDragTracks, {}, DragTracks{{finish(folderRow(path))}, nullptr}};
        const std::string out = tr("dl_menu_out", {{"name", sys::fileName(above)}});
        add(std::string(plain(out)), [this, one, above] { moveInto(sys::folderOf(above), one); });
      }
      items.push_back(menuSeparator());
      add(words("dl_menu_rename"), [this, path] { rename(path, true); });
      add(words("dl_menu_trash"), [this, path] { trash(path, true); });
    }
  }
  ui.menu(ui.mx, ui.my, std::move(items));
}

}  // namespace omapp
