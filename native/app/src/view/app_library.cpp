// What can be done with the tracks and the playlists.
#include <algorithm>
#include <cmath>

#include "model/rekordbox.h"
#include "view/app.h"

namespace omapp {

using sys::samePath;

namespace {

constexpr size_t kFlatPlaylists = 8;  // more of them open a second menu
constexpr int kSubfolders = 15;

std::string words(std::string_view key) { return std::string(plain(tr(key))); }

std::string words(std::string_view key, std::initializer_list<TextVar> vars) {
  const std::string s = tr(key, vars);
  return std::string(plain(s));
}

// Asked in capitals: the answer may be typed in any way.
std::string capitals(std::string s) {
  for (char& c : s) c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
  return s;
}

}  // namespace

void App::chooseMusicFolder() {
  pickFolder(words("choose_music_folder"), browser->folder(), [this](const std::string& path) { browser->openFolder(path); });
}

// ---- playlists ----------------------------------------------------------------------------

void App::playlistsChanged() {
  browser->refreshTree();
  browser->listChanged();
}

void App::addTo(const std::shared_ptr<Playlist>& p, const std::vector<TrackPtr>& tracks) {
  std::vector<TrackPtr> added;
  for (const TrackPtr& t : tracks) {
    if (library.add(*p, *t)) added.push_back(t);
  }
  if (added.empty()) {
    flash(words("already_in_playlist"));
    return;
  }
  flash(added.size() == 1 ? tr("added_to_playlist", {{"track", added[0]->name}, {"playlist", p->name}})
                          : tr("app_added_many", {{"n", added.size()}, {"playlist", p->name}}));
  playlistsChanged();
}

// The first move starts an order by hand, from the order that is seen.
void App::moveInPlaylist(const std::shared_ptr<Playlist>& p, const TrackPtr& track, const TrackPtr& place) {
  std::vector<TrackPtr> order = p->tracks;
  library.sort(order, p->sort);
  const auto from = std::find(order.begin(), order.end(), track), to = std::find(order.begin(), order.end(), place);
  if (from == to || from == order.end() || to == order.end()) return;
  if (from < to) std::rotate(from, from + 1, to + 1);
  else std::rotate(to, from, from + 1);
  p->tracks = std::move(order);
  p->sort = {};
  library.save(*p);
  browser->listChanged();
}

void App::newPlaylist(std::vector<TrackPtr> tracks) {
  ask(std::string(tr("new_playlist_name_prompt")), "Playlist " + std::to_string(library.playlists.size() + 1), [this, tracks](const std::string& name) {
    const std::shared_ptr<Playlist> p = library.addPlaylist(name);
    size_t n = 0;
    for (const TrackPtr& t : tracks) n += library.add(*p, *t) ? 1 : 0;
    flash(n == 0   ? tr("playlist_created", {{"name", name}})
          : n == 1 ? tr("added_to_new_playlist", {{"track", tracks[0]->name}, {"playlist", name}})
                   : tr("app_added_many", {{"n", n}, {"playlist", name}}));
    playlistsChanged();
  });
}

void App::playPlaylist(const std::shared_ptr<Playlist>& p) {
  std::vector<TrackPtr> tracks = p->tracks;
  library.sort(tracks, p->sort);
  if (tracks.empty()) {
    flash(words("playlist_empty"));
    return;
  }
  const int d = active;
  load(d, tracks[0], true);
  at(d).queue.assign(tracks.begin() + 1, tracks.end());
  flash(tr("playlist_first_track_queue", {{"name", p->name}, {"n", d + 1}, {"count", tracks.size() - 1}}));
}

void App::playlistMenu(const std::shared_ptr<Playlist>& p) {
  std::vector<MenuItem> items;
  items.push_back({words("play_active_deck_menu"), [this, p] { playPlaylist(p); }});
  items.push_back({words("export_usb_label"), [this, p] { exportPlaylist(p); }});
  items.push_back(menuSeparator());
  items.push_back({words("dl_menu_rename"), [this, p] {
                     ask(std::string(tr("playlist_rename_prompt")), p->name, [this, p](const std::string& name) {
                       p->name = name;
                       library.save(*p);
                       playlistsChanged();
                     });
                   }});
  items.push_back({words("playlist_delete_label"), [this, p] {
                     choose(tr("app_delete_playlist", {{"name", p->name}}), std::string(tr("app_delete_playlist_text")),
                            {{words("playlist_delete_label"),
                              [this, p] {
                                if (browser->playlist() == p) browser->closePlaylist();
                                library.removePlaylist(p->id);
                                playlistsChanged();
                              }},
                             {std::string(tr("cancel")), nullptr}},
                            true);
                   }});
  ui.menu(ui.mx, ui.my, std::move(items));
}

// ---- menu of a track ----------------------------------------------------------------------

void App::trackMenu(const TrackPtr& t) {
  if (!t || !t->playable()) return;
  const float x = ui.mx, y = ui.my;
  if (t->kind != Track::Kind::File) {
    openTrackMenu(t, {}, x, y);
    return;
  }
  // The folders are read first, away from the interface: a sleeping disk takes seconds.
  workers.run([root = browser->ownFolder] { return foldersBelow(root); },
              [this, t, x, y](const std::vector<std::string>& folders) { openTrackMenu(t, folders, x, y); });
}

void App::openTrackMenu(const TrackPtr& t, const std::vector<std::string>& folders, float x, float y) {
  std::vector<MenuItem> items;
  const auto add = [&](std::string label, std::function<void()> run) { items.push_back({std::move(label), std::move(run)}); };
  const auto separate = [&] {
    if (!items.empty() && !items.back().label.empty()) items.push_back(menuSeparator());
  };

  std::vector<MenuItem> into;
  for (const auto& p : library.playlists) into.push_back({words("add_to_playlist_label", {{"name", p->name}}), [this, p, t] { addTo(p, {t}); }});
  if (into.size() > kFlatPlaylists) {
    for (size_t i = 0; i < into.size(); i++) into[i].label = library.playlists[i]->name;
    add(words("app_add_to_playlist"), [this, into, x, y] { ui.menu(x, y, into); });
  } else {
    for (MenuItem& m : into) items.push_back(std::move(m));
  }
  add(words("add_to_new_playlist_label"), [this, t] { newPlaylist({t}); });
  if (const std::shared_ptr<Playlist> p = browser->playlist(); p && browser->mode() == Browser::Mode::Playlists) {
    add(words("remove_from_playlist_label"), [this, p, t] {
      std::erase_if(p->tracks, [&](const TrackPtr& x) { return x->key == t->key; });
      library.save(*p);
      playlistsChanged();
    });
  }

  separate();
  if (usedTonight(t)) add(words("unmark_played_label"), [this, t] { used_.erase(t->key); });
  if (!used_.empty()) {
    add(words("clear_played_label"), [this] {
      ask(std::string(tr("clear_played_confirm")), {}, [this](const std::string& answer) {
        if (capitals(answer) != tr("confirm_word")) return;
        used_.clear();
        flash(words("played_cleared"));
      });
    });
  }
  if (browser->mode() == Browser::Mode::History) {
    add(words("history_remove_label"), [this, t] {
      library.removeFromHistory(t->key);
      browser->listChanged();
      flash(tr("history_removed", {{"name", t->name}}));
    });
    add(words("history_clear_label"), [this] { clearHistory(); });
  }

  if (t->kind == Track::Kind::File) {
    separate();
    add(words("reanalyze_track_label"), [this, t] { analyseAgain(t); });
    add(words("show_in_folder"), [this, t] { workers.run([path = t->path] { sys::revealFile(path); }); });
    separate();
    const std::string root = browser->ownFolder, here = sys::folderOf(t->path);
    const bool own = isOwn(here), atRoot = samePath(here, root);
    const DragData one{kDragTracks, {}, DragTracks{{t}, nullptr}};
    if (own && !atRoot) add(words("dl_menu_out", {{"name", sys::fileName(here)}}), [this, one, here] { moveInto(sys::folderOf(here), one); });
    if (!atRoot) add(words("dl_place_root"), [this, one, root] { moveInto(root, one); });
    int n = 0;
    for (const std::string& f : folders) {
      if (samePath(f, here) || n == kSubfolders) continue;
      n++;
      add(words("dl_place_into", {{"name", relative(f)}}), [this, one, f] { moveInto(f, one); });
    }
    add(words("dl_place_new"), [this, one, root] { newFolder(root, [this, one](const std::string& made) { moveInto(made, one); }); });
    if (own) {
      separate();
      add(words("dl_menu_rename"), [this, t] { rename(t->path, false); });
      add(words("dl_menu_trash"), [this, t] { trash(t->path, false); });
    }
  }
  ui.menu(x, y, std::move(items));
}

void App::clearHistory() {
  if (library.history.empty()) {
    flash(words("history_empty"));
    return;
  }
  choose(std::string(tr("history_clear_title")), tr("history_clear_text", {{"n", library.history.size()}}),
         {{std::string(tr("history_clear_ok")),
           [this] {
             library.clearHistory();
             browser->listChanged();
             flash(words("history_cleared"));
           }},
          {std::string(tr("cancel")), nullptr}},
         true);
}

// ---- export to a USB drive -----------------------------------------------------------------

namespace {

struct ExportTrack {
  std::string path, name;
  double seconds = 0, bpm = 0;
  std::vector<double> beats;
  std::array<double, 10> cues{};
};
struct Exported {
  size_t count = 0, skipped = 0;
  std::string dir, error;  // the file that could not be copied
};

// Files made by an earlier export are replaced, those that are the same are kept.
bool copied(const std::string& from, const std::string& to) {
  sys::Entry a, b;
  if (!sys::info(from, a) || a.dir) return false;
  if (sys::info(to, b)) {
    if (!b.dir && a.size == b.size) return true;
    if (b.dir || !sys::removeFile(to)) return false;
  }
  return sys::copyFile(from, to);
}

Exported exportTo(const std::string& root, const std::string& playlist, const std::vector<ExportTrack>& tracks) {
  Exported r;
  r.dir = sys::join(sys::join(root, "TurboMix"), safeName(playlist));
  if (!sys::makeDirs(r.dir)) {
    r.error = r.dir;
    return r;
  }
  std::string list = "#EXTM3U\r\n";
  Json facts = Json::array();
  for (const ExportTrack& t : tracks) {
    if (!sys::exists(t.path)) {
      r.skipped++;
      continue;
    }
    const std::string file = format("%02d - ", static_cast<int>(r.count) + 1) + safeName(t.name) + "." + sys::extension(t.path);
    if (!copied(t.path, sys::join(r.dir, file))) {
      r.error = file;
      return r;
    }
    r.count++;
    list += "#EXTINF:" + std::to_string(std::llround(t.seconds)) + "," + t.name + "\r\n" + file + "\r\n";
    Json j = Json::object(), beats = Json::array(), cues = Json::array();
    for (const double b : t.beats) beats.push(Json::number(std::round(b * 1e5) / 1e5));
    for (const double c : t.cues) cues.push(isSet(c) ? Json::number(c) : Json::null());
    j.set("file", Json::string(file));
    j.set("name", Json::string(t.name));
    j.set("bpm", t.bpm > 0 ? Json::number(t.bpm) : Json::null());
    j.set("beats", std::move(beats));
    j.set("hotCues", std::move(cues));
    facts.push(std::move(j));
  }
  Json all = Json::object();
  all.set("format", Json::string("turbomix-usb"));
  all.set("version", Json::number(1));
  all.set("playlist", Json::string(playlist));
  all.set("tracks", std::move(facts));
  if (!sys::writeFile(sys::join(r.dir, safeName(playlist) + ".m3u8"), list)) r.error = "m3u8";
  else if (!sys::writeFile(sys::join(r.dir, "turbomix.json"), om::json::stringify(all))) r.error = "turbomix.json";
  return r;
}

}  // namespace

void App::exportPlaylist(const std::shared_ptr<Playlist>& p) {
  std::vector<TrackPtr> ordered = p->tracks;
  library.sort(ordered, p->sort);
  std::vector<ExportTrack> tracks;
  for (const TrackPtr& t : ordered) {
    if (t->kind != Track::Kind::File) continue;
    ExportTrack e{t->path, t->name, library.durationOf(*t), library.bpmOf(*t), {}, {}};
    e.cues.fill(kNone);
    if (const KnownPtr k = library.known(t->key)) {
      e.beats = unpackBeats(k->beats);
      e.cues = k->hotCues;
    }
    tracks.push_back(std::move(e));
  }
  const size_t streamed = ordered.size() - tracks.size();
  const std::string left = streamed ? tr("export_sc_skipped", {{"n", streamed}}) : std::string();
  if (tracks.empty()) {
    flash(words("playlist_empty") + left, 6);
    return;
  }
  pickFolder(words("export_usb_label"), {}, [this, name = p->name, tracks = std::move(tracks), left](const std::string& root) {
    status(tr("export_preparing", {{"name", name}}));
    workers.run([root, name, tracks] { return exportTo(root, name, tracks); }, [this, name, left](const Exported& r) {
      if (!r.error.empty()) {
        flash(tr("playlist_export_error", {{"error", tr("app_copy_failed", {{"name", r.error}})}}), 10);
        return;
      }
      status(tr("export_done", {{"name", name}, {"count", r.count}, {"skipped", r.skipped ? tr("export_done_skipped", {{"n", r.skipped}}) : std::string()}, {"dir", r.dir}}) + left);
      offer(durable(), std::string(tr("show_in_folder")), [this, dir = r.dir] { workers.run([dir] { sys::revealFile(dir); }); });
    });
  });
}

// ---- Rekordbox ------------------------------------------------------------------------------

namespace {

struct Imported {
  enum { Ok, Unreadable, NotAnExport } result = Ok;
  std::vector<std::pair<std::string, std::vector<TrackPtr>>> playlists;
  size_t streamed = 0;
};

Imported readCollection(const std::string& file, const std::string& untitled) {
  Imported r;
  std::string text;
  if (!sys::readFile(file, text)) {
    r.result = Imported::Unreadable;
    return r;
  }
  rekordbox::Collection all;
  if (!rekordbox::readXml(text, untitled, all)) {
    r.result = Imported::NotAnExport;
    return r;
  }
  std::unordered_map<std::string, TrackPtr> made;
  for (const rekordbox::XmlPlaylist& p : all.playlists) {
    std::vector<TrackPtr> tracks;
    for (const std::string& id : p.tracks) {
      const auto found = all.tracks.find(id);
      if (found == all.tracks.end()) continue;
      const rekordbox::XmlTrack& x = found->second;
      if (x.path.empty()) {
        r.streamed++;
        continue;
      }
      TrackPtr& t = made[id];
      if (!t) {
        Track one;
        if (sys::Entry e; sys::info(x.path, e) && !e.dir) one = *trackOf(e);
        else one.path = x.path, one.key = "rb:" + sys::lower(x.path);  // its drive is not here now
        one.name = x.name.empty() ? sys::withoutExtension(sys::fileName(x.path)) : x.name;
        one.bpm = x.bpm;
        one.duration = x.seconds;
        t = finish(std::move(one));
      }
      tracks.push_back(t);
    }
    if (!tracks.empty()) r.playlists.emplace_back(p.name, std::move(tracks));
  }
  return r;
}

}  // namespace

void App::importRekordboxXml() {
  pickFiles(words("import_rekordbox_title"), {"Rekordbox XML", "*.xml"}, false, [this](const std::vector<std::string>& files) {
    if (files.empty()) return;
    status(words("rekordbox_xml_reading"));
    workers.run([file = files[0], untitled = std::string(tr("rekordbox_untitled_node"))] { return readCollection(file, untitled); }, [this](const Imported& r) {
      if (r.result != Imported::Ok || r.playlists.empty()) {
        status(words(r.result == Imported::Unreadable    ? "rekordbox_xml_read_failed"
                     : r.result == Imported::NotAnExport ? "rekordbox_xml_not_export"
                                                         : "rekordbox_import_no_local"));
        return;
      }
      size_t created = 0, updated = 0;
      const double now = std::floor(sys::unixTime() * 1000);
      for (const auto& [name, tracks] : r.playlists) {
        std::shared_ptr<Playlist> p;
        for (const auto& q : library.playlists) {
          if (q->name == name) p = q;
        }
        std::unordered_map<std::string, double> dates;  // a track keeps the day it came
        if (p) {
          updated++;
          for (const TrackPtr& t : p->tracks) dates[sys::lower(t->path)] = t->addedAt;
          p->tracks.clear();
        } else {
          created++;
          p = library.addPlaylist(name);
        }
        std::unordered_map<std::string, bool> there;
        for (const TrackPtr& t : tracks) {
          if (!there.emplace(t->key, true).second) continue;
          Track copy = *t;
          const auto date = dates.find(sys::lower(copy.path));
          copy.addedAt = date != dates.end() ? date->second : now;
          p->tracks.push_back(std::make_shared<Track>(std::move(copy)));
        }
        library.save(*p);
      }
      browser->setMode(Browser::Mode::Playlists);
      playlistsChanged();
      status(tr("rekordbox_imported", {{"created", created}, {"updated", updated}, {"skip", r.streamed ? tr("skip_streaming_tracks", {{"n", r.streamed}}) : std::string()}}));
    });
  });
}

namespace {

// Every analysis file of Rekordbox on this computer, by name of audio file.
using Grids = std::unordered_map<std::string, std::vector<rekordbox::Grid>>;

Grids readGrids() {
  Grids grids;
  const std::string data = sys::join(sys::place(sys::Place::AppData), "Pioneer");
  for (const char* version : {"rekordbox", "rekordbox6"}) {
    std::string dir = sys::join(data, version);
    for (const char* below : {"share", "PIONEER", "USBANLZ"}) dir = sys::join(dir, below);
    std::vector<sys::Entry> groups;
    if (!sys::list(dir, groups)) continue;
    for (const sys::Entry& g : groups) {
      std::vector<sys::Entry> folders;
      if (!g.dir || !sys::list(g.path, folders)) continue;
      for (const sys::Entry& f : folders) {
        std::string bytes;
        rekordbox::Grid grid;
        if (!f.dir || !sys::readFile(sys::join(f.path, "ANLZ0000.DAT"), bytes, size_t{32} << 20) || !rekordbox::readGrid(bytes, grid)) continue;
        std::replace(grid.file.begin(), grid.file.end(), '/', '\\');
        grids[sys::lower(sys::fileName(grid.file))].push_back(std::move(grid));
      }
    }
  }
  return grids;
}

}  // namespace

void App::importRekordboxGrids() {
  status(words("rekordbox_grids_reading"));
  workers.run([] { return readGrids(); }, [this](const Grids& grids) {
    std::unordered_map<std::string, TrackPtr> tracks;
    const auto collect = [&](const std::vector<TrackPtr>& list) {
      for (const TrackPtr& t : list) {
        if (t->kind == Track::Kind::File) tracks.emplace(t->key, t);
      }
    };
    collect(browser->rows());
    for (const auto& p : library.playlists) collect(p->tracks);
    collect(library.history);
    size_t n = 0;
    for (const auto& [key, t] : tracks) {
      const auto found = grids.find(sys::lower(sys::fileName(t->path)));
      if (found == grids.end()) continue;
      // Several files of that name: the one whose last beat is the nearest to the end.
      const double seconds = library.durationOf(*t);
      const auto away = [&](const rekordbox::Grid& g) { return std::fabs(seconds - g.beats.back()); };
      const rekordbox::Grid* best = &found->second[0];
      for (const rekordbox::Grid& g : found->second) {
        if (seconds > 0 && away(g) < away(*best)) best = &g;
      }
      if (seconds > 0 && best->beats.back() > seconds + 3) continue;
      library.edit(key, [&](Known& k) {
        k.version = kAnalysisVersion;
        k.rekordbox = true;
        k.bpm = best->bpm;
        k.beatOffset = best->beats[0];
        k.beats = packBeats(best->beats);
        k.barAnchorAuto = best->barAnchor;
        k.barAnchor.reset();
        k.gridShift.reset();
        k.manual = k.manualBpm = k.manualOffset = k.aligned = false;
      });
      n++;
    }
    status(n ? tr("rekordbox_grids_imported", {{"n", n}}) : words("rekordbox_grids_none"));
    watchList();
  });
}

void App::analyseEverythingAgain() {
  size_t n = 0;
  for (const TrackPtr& t : browser->rows()) {
    if (t->kind != Track::Kind::File) continue;
    n++;
    const KnownPtr k = library.known(t->key);
    if (k && !k->rekordbox && k->version != 0) library.edit(t->key, [](Known& f) { f.version = 0; });
  }
  analyser->rescan();
  status(tr("reanalyze_started", {{"n", n}}));
}

}  // namespace omapp
