// The library: its lists, the tree of the folders and of the playlists on the
// left, the tracks. Tracks are dragged from here to the decks, the playlists and
// the folders of the music of OpenMix.
#include <algorithm>
#include <cmath>
#include <string>

#include "cloud/downloads.h"
#include "cloud/soundcloud.h"
#include "control/controllers.h"
#include "model/keys.h"
#include "view/app.h"

namespace omapp {
namespace {

using Mode = Browser::Mode;
using Later = std::function<void()>;  // what replaces the list or the tree waits for the end of its walk

constexpr float kToolbar = 45, kTree = 210, kNode = 22, kHeader = 23, kRow = 24;

// ---- toolbar ------------------------------------------------------------------------------

float tabs(App& app, float x, float y) {
  struct Tab {
    Mode mode;
    std::string_view label;
  };
  const Tab list[] = {{Mode::Files, tr("tab_files")}, {Mode::SoundCloud, tr("tab_soundcloud")}, {Mode::History, tr("tab_history")}, {Mode::Playlists, tr("tab_playlists")}};
  Ui& u = app.ui;
  const Font font = ui(11.5f, 600);
  float widths[std::size(list)], total = 4;
  for (size_t i = 0; i < std::size(list); i++) {
    widths[i] = std::ceil(u.d.width(list[i].label, font)) + 24;
    total += widths[i] + 2;
  }
  u.d.box({x, y, total, 31}, theme::kBg2, theme::kBorder, 7);
  Rect r{x + 3, y + 3, 0, 25};
  for (size_t i = 0; i < std::size(list); i++) {
    r.w = widths[i];
    const bool on = app.browser->mode() == list[i].mode;
    const Hit h = u.hit(makeId("library-tab", i), r);
    if (on) u.d.box(r, theme::kAccent);
    else if (h.hover) u.d.box(r, theme::kPanel3);
    u.d.text(r, list[i].label, font, on ? theme::kWhite : fade(theme::kText, h.hover ? 1.0f : 0.6f), Align::Center);
    if (h.hover) u.setCursor(Cursor::Hand);
    if (h.clicked) {
      app.downloads->closeSearch();
      app.browser->setMode(list[i].mode);
    }
    r.x = r.right() + 2;
  }
  return x + total;
}

struct Action {
  const char* key;  // its label
  const char* tip;
  uint32_t icon;
  void (*run)(App&);
  std::string label = {};  // instead of that of the key
};

// The last ones keep only their icon when there is no room. Returns where the next thing goes.
float actions(App& app, const Rect& room) {
  const Browser& b = *app.browser;
  Action list[8];
  size_t n = 0;
  if (b.mode() == Mode::Playlists) {
    if (b.playlist()) {
      list[n++] = {"back_to_playlists", "back_to_playlists", 0xE72B, [](App& a) { a.browser->closePlaylist(); }};
      list[n++] = {"play_active_deck_label", "play_active_deck_title", 0xE768, [](App& a) { a.playPlaylist(a.browser->playlist()); }};
    }
    list[n++] = {"new_playlist", "new_playlist", 0xE710, [](App& a) { a.newPlaylist({}); }};
    list[n++] = {"import_rekordbox_label", "import_rekordbox_title", 0xE896, [](App& a) { a.importRekordboxXml(); }};
  } else if (b.mode() == Mode::History) {
    list[n++] = {"history_clear_label", "history_clear_label", 0xE74D, [](App& a) { a.clearHistory(); }};
  }
  list[n++] = {"music_folder", "choose_music_folder", 0xED41, [](App& a) { a.chooseMusicFolder(); }};
  if (b.mode() == Mode::Files && app.isOwn(b.folder())) {
    list[n++] = {"dl_newdir_btn", "dl_newdir_here_title", 0xE710, [](App& a) { a.newFolder(a.browser->folder()); }};
  }
  list[n++] = {"ytdlp_button", "ytdlp_button_title", 0xE71B, [](App& a) { a.downloads->button(); }, app.downloads->label()};
  list[n++] = {"web_search_button", "web_search_button_title", 0xE721, [](App& a) { a.downloads->openSearch(a.list.search); }};
  const auto textOf = [&](size_t i) { return plain(list[i].label.empty() ? tr(list[i].key) : std::string_view(list[i].label)); };

  Ui& u = app.ui;
  ButtonStyle s;
  float widths[std::size(list)], total = -8;
  for (size_t i = 0; i < n; i++) {
    widths[i] = std::ceil(u.d.width(textOf(i), s.font)) + 42;
    total += widths[i] + 8;
  }
  for (size_t i = n; i-- > 0 && total > room.w;) {
    total -= widths[i] - 28;
    widths[i] = 28;
  }

  Rect r = room;
  for (size_t i = 0; i < n; i++) {
    r.w = widths[i];
    Hit h;
    const bool pressed = button(u, makeId("library-action", makeId(list[i].key)), r, "", s, false, &h);
    u.d.icon({r.x + (r.w > 28 ? 11.0f : 7.0f), r.y, 14, r.h}, list[i].icon, 13, s.text);
    if (r.w > 28) u.d.text({r.x + 31, r.y, r.w - 32, r.h}, textOf(i), s.font, s.text);
    u.tip(h, plain(tr(list[i].tip)));
    if (pressed) list[i].run(app);
    r.x = r.right() + 8;
  }
  return r.x;
}

void search(App& app, const Rect& r) {
  Ui& u = app.ui;
  const Id id = makeId("search");
  // Down goes to the list; Enter looks in the whole catalogue of SoundCloud, or opens its link.
  if (u.focus() == id && u.keyPressed(key::Down)) u.setFocus(0);
  if (u.focus() == id && u.keyPressed(key::Enter)) {
    u.setFocus(0);
    const std::string& typed = app.list.search;
    if (const size_t from = typed.find_first_not_of(" \t"); from != std::string::npos) {
      const std::string text = typed.substr(from, typed.find_last_not_of(" \t") - from + 1);
      app.downloads->closeSearch();
      app.browser->setSearch({});  // the results are not filtered again
      if (SoundCloud::isLink(text)) app.soundCloud->openLink(text);
      else app.soundCloud->search(text);
    }
  }
  TextFieldStyle s;
  s.placeholder = tr("app_help_search");
  if (textField(u, id, r, app.list.search, s)) app.browser->setSearch(app.list.search);
  if (app.list.search.empty() && u.focus() != id) u.d.icon({r.right() - 26, r.y, 20, r.h}, 0xE721, 12, theme::kFaint);
}

ButtonStyle answerStyle() {
  ButtonStyle s;
  s.font = ui(11, 600);
  s.border = theme::kAccent;
  return s;
}

// To read the message in full, with its button.
float statusWidth(App& app) {
  const App::Message* const m = app.message();
  const float text = std::ceil(app.ui.d.width(m ? m->text : app.durable(), ui(11.5f))) + 1;
  return m && !m->action.empty() ? text + 8 + buttonWidth(app.ui, m->action, answerStyle(), 10) : text;
}

void statusLine(App& app, Rect r) {
  Ui& u = app.ui;
  Later run;
  const App::Message* const m = app.message();
  if (m && !m->action.empty()) {
    const ButtonStyle s = answerStyle();
    const float w = std::min(buttonWidth(u, m->action, s, 10), r.w * 0.5f);
    if (button(u, makeId("status-action"), r.cutRight(w, 8), m->action, s)) run = m->run;
  }
  const std::string& text = m ? m->text : app.durable();
  const Font font = ui(11.5f);
  const Hit h = u.hit(makeId("status"), r);
  u.d.text(r, text, font, m || h.hover ? theme::kText : theme::kDim);
  if (h.hover && !text.empty()) {
    u.setCursor(Cursor::Hand);
    if (u.d.width(text, font) > r.w) u.tip(h, text);
  }
  if (h.clicked && !text.empty()) {
    app.copyStatus();
  } else if (run) {
    app.flash({}, 0);  // answered
    run();
  }
}

void toolbar(App& app, Rect r) {
  const float left = tabs(app, r.x + 10, r.y + 8) + 8;
  Rect line{r.x, r.y + 9, r.w - 10, 28};
  const float usual = std::clamp(r.w * 0.17f, 150.0f, 293.0f), field = std::round(std::clamp(r.w * 0.14f, 150.0f, 240.0f));
  const float end = actions(app, {left, line.y, line.right() - usual - field - 16 - left, line.h});
  // A long message pushes the search aside, except from under the hand that uses it.
  float& status = app.list.status;
  const Rect box{line.right() - status - 8 - field, line.y, field, line.h};
  if (app.ui.focus() != makeId("search") && !box.contains(app.ui.mx, app.ui.my)) status = statusWidth(app);
  status = std::clamp(status, usual, std::max(usual, line.right() - end - field - 8));
  statusLine(app, line.cutRight(status, 8));
  search(app, line.cutRight(field, 8));
}

// ---- tree ---------------------------------------------------------------------------------

struct Tree {
  App& app;
  Rect view;
  float y;
  TreeNode* toggled = nullptr;
  TreeNode* activated = nullptr;
  Later dropped;
};

int nodesOf(const std::vector<std::unique_ptr<TreeNode>>& nodes) {
  int n = static_cast<int>(nodes.size());
  for (const auto& c : nodes) n += c->open ? nodesOf(c->children) : 0;
  return n;
}

bool isDrive(const std::string& path) { return path.size() <= 3; }

uint32_t iconOf(const TreeNode& n) {
  switch (n.kind) {
    case TreeNode::Kind::SoundCloud: return 0xE753;
    case TreeNode::Kind::ScAccount: return 0xE77B;
    case TreeNode::Kind::Playlists: case TreeNode::Kind::Playlist: return 0xE90B;
    case TreeNode::Kind::Folder: break;
  }
  return isDrive(n.id) ? 0xEDA2 : 0xED41;
}

// What it does with what is let go on it.
Later dropOn(App& app, const TreeNode& n, const DragData& data) {
  if (n.kind == TreeNode::Kind::Folder) return [&app, path = n.id, data] { app.moveInto(path, data); };
  const auto* const drag = std::any_cast<DragTracks>(&data.value);
  if (!drag) return {};
  std::vector<TrackPtr> tracks = drag->tracks;
  std::erase_if(tracks, [](const TrackPtr& t) { return !t->playable(); });
  if (tracks.empty()) return {};
  if (n.kind == TreeNode::Kind::Playlists) return [&app, tracks] { app.newPlaylist(tracks); };
  return [&app, p = app.library.playlist(n.id), tracks] {
    if (p) app.addTo(p, tracks);
  };
}

// An account of SoundCloud: the DJ's own, or signed out when a friend leaves.
void accountMenu(App& app, const std::string& id) {
  const auto& accounts = app.soundCloud->accounts();
  const auto a = std::find_if(accounts.begin(), accounts.end(), [&](const auto& x) { return x.id == id; });
  if (a == accounts.end()) return;
  std::vector<MenuItem> items;
  if (!a->owner) items.push_back({std::string(plain(tr("sc_owner_menu"))), [&app, id] { app.soundCloud->setOwner(id); }});
  items.push_back({std::string(plain(tr("remove_account_label", {{"name", a->name}}))), [&app, id] { app.soundCloud->signOut(id); }});
  app.ui.menu(app.ui.mx, app.ui.my, std::move(items));
}

void treeNode(Tree& tree, TreeNode& n, int level, const Rect& r) {
  App& app = tree.app;
  Ui& u = app.ui;
  DrawList& d = u.d;
  using Kind = TreeNode::Kind;
  const auto kind = static_cast<uint64_t>(n.kind);
  const bool chosen = app.browser->current(n);
  const bool nothing = (n.listed && n.children.empty()) || n.kind == Kind::Playlist;

  const Hit h = u.hit(makeId(n.id, kind, 1), r);
  Rect line = r;
  line.cutLeft(6 + 14 * static_cast<float>(level));
  const Rect arrow = line.cutLeft(14, 3);
  const Hit a = nothing ? Hit{} : u.hit(makeId(n.id, kind, 2), arrow);
  const bool hover = h.hover || a.hover;

  if (chosen) {
    d.box(r, theme::kSelect);
    d.box({r.x, r.y, 2, r.h}, theme::kAccent);
  } else if (hover) {
    d.box(r, theme::kPanel2);
  }
  const float x = std::round(arrow.cx()), y = std::round(arrow.cy());
  const Color mark = a.hover ? theme::kWhite : theme::kFaint;
  if (nothing) d.disc({x, y}, 1, theme::kFaint);
  else if (n.open) d.triangle({x - 3.5f, y - 2}, {x + 3.5f, y - 2}, {x, y + 2.5f}, mark);
  else d.triangle({x - 2, y - 3.5f}, {x - 2, y + 3.5f}, {x + 2.5f, y}, mark);

  d.icon(line.cutLeft(14, 5), iconOf(n), 12, chosen ? theme::kWhite : theme::kDim);
  line.cutRight(8);
  const Font font = ui(12);
  d.text(line, n.label, font, chosen ? theme::kWhite : theme::kText);
  if (d.width(n.label, font) > line.w) u.tip(h, n.label);

  if (hover) u.setCursor(Cursor::Hand);
  if (a.pressed) tree.toggled = &n;
  if (h.pressed) tree.activated = &n;
  if (h.rightClicked && n.kind == Kind::Playlist) {
    if (const auto p = app.library.playlist(n.id)) app.playlistMenu(p);
  } else if (h.rightClicked && n.kind == Kind::Folder && app.isOwn(n.id)) {
    app.folderMenu(n.id);
  } else if (h.rightClicked && n.kind == Kind::ScAccount) {
    accountMenu(app, n.id);
  }

  const bool own = n.kind == Kind::Folder && app.isOwn(n.id);
  if (!own && n.kind != Kind::Playlist && n.kind != Kind::Playlists) return;
  const DropHit drop = u.drop(makeId(n.id, kind, 3), r, own ? kDragTracks | kDragUrl : kDragTracks);
  if (drop.over) d.box(r, fade(theme::kAccent, 0.3f), theme::kAccent);
  if (drop.dropped) tree.dropped = dropOn(app, n, *drop.data);
}

void treeNodes(Tree& tree, std::vector<std::unique_ptr<TreeNode>>& nodes, int level) {
  for (const auto& n : nodes) {
    const Rect r{tree.view.x, tree.y, tree.view.w, kNode};
    tree.y += kNode;
    if (r.bottom() > tree.view.y && r.y < tree.view.bottom()) treeNode(tree, *n, level, r);
    if (n->open) treeNodes(tree, n->children, level + 1);
  }
}

void treePanel(App& app, Rect r) {
  Ui& u = app.ui;
  u.d.box(r, theme::kBg2);
  u.d.box(r.cutRight(1), theme::kBorder);
  u.d.pushClip(r);
  const float height = static_cast<float>(nodesOf(app.browser->tree)) * kNode + 8;
  Tree tree{app, r, r.y + 4 - scrollArea(u, makeId("library-tree"), r, height, app.list.tree, 3 * kNode)};
  treeNodes(tree, app.browser->tree, 0);
  u.d.popClip();

  if (tree.toggled) {
    app.browser->toggle(*tree.toggled);
  } else if (tree.activated) {
    app.downloads->closeSearch();
    app.browser->activate(*tree.activated);
  } else if (tree.dropped) {
    tree.dropped();
  }
}

// ---- tracks -------------------------------------------------------------------------------

struct Columns {
  Rect number, preview, title, artist, bpm, key, duration, added;

  Columns(Rect r, bool dated) {
    number = r.cutLeft(46);
    preview = r.cutLeft(178);
    if (dated) added = r.cutRight(122);
    duration = r.cutRight(80);
    key = r.cutRight(54);
    bpm = r.cutRight(70);
    artist = r.cutRight(std::min(220.0f, r.w * 0.4f));
    title = r;
  }
};

Rect cell(Rect column, const Rect& row) { return Rect{column.x, row.y, column.w, row.h}.inset(10, 0); }

void header(App& app, const Columns& c, const Rect& r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  d.box(r, theme::kPanel2);
  d.box({r.x, r.bottom() - 1, r.w, 1}, theme::kBorder);
  const Font font = ui(9.5f, 800, 1);
  const Sort sort = app.browser->sort();
  const auto plainHead = [&](const Rect& column, std::string_view label) { d.text(cell(column, r), upper(label), font, theme::kFaint); };
  const auto head = [&](const Rect& column, std::string_view label, Column by) {
    if (column.empty()) return;
    const Rect box = cell(column, r);
    const Hit h = u.hit(makeId("column", static_cast<uint64_t>(by)), {column.x, r.y, column.w, r.h});
    const bool on = sort.by == by;
    const Color color = on ? theme::kAccent : h.hover ? theme::kDim : theme::kFaint;
    const float w = d.text(box, upper(label), font, color);
    if (on) d.text({box.x + w + 4, box.y, 10, box.h}, sort.descending ? "▼" : "▲", ui(8), color, Align::Left, false);
    if (h.hover) u.setCursor(Cursor::Hand);
    u.tip(h, tr("sort_title"));
    if (!h.clicked) return;
    app.browser->toggleSort(by);
    const Sort now = app.browser->sort();
    app.flash(now.by == Column::None ? std::string(tr("sort_original")) : tr("sort_status", {{"col", label}, {"dir", tr(now.descending ? "sort_desc" : "sort_asc")}}));
  };
  plainHead(c.number, "#");
  plainHead(c.preview, tr("col_preview"));
  head(c.title, tr("col_title"), Column::Title);
  head(c.artist, tr("col_artist"), Column::Artist);
  head(c.bpm, "BPM", Column::Bpm);
  head(c.key, "KEY", Column::Key);
  head(c.duration, tr("col_duration"), Column::Duration);
  head(c.added, tr("col_added_at"), Column::Added);
}

uint32_t iconOf(const Track& t) {
  using Kind = Track::Kind;
  switch (t.kind) {
    case Kind::Up: return 0xE74A;
    case Kind::SoundCloudRoot: return 0xE753;
    case Kind::HistoryRoot: return 0xE81C;
    case Kind::PlaylistsRoot: case Kind::Playlist: case Kind::ScPlaylist: return 0xE90B;
    case Kind::ScAccount: return 0xE77B;
    case Kind::ScLikes: return 0xEB51;
    default: return isDrive(t.path) ? 0xEDA2 : 0xED41;
  }
}

struct List {
  App& app;
  Columns columns;
  int navigation;  // rows before the first track
  int masterKey;
  bool opened = false;
  Later dropped;
};

void preview(List& l, const TrackPtr& t, const Rect& row) {
  App& app = l.app;
  DrawList& d = app.ui.d;
  Rect box{l.columns.preview.x + 4, row.y + 1, l.columns.preview.w - 8, row.h - 3};
  float uv[4];
  if (app.cover(t, uv)) d.image(box.cutLeft(box.h, 4), uv, 2);
  int columns = 0;
  const int slot = app.preview(t, &columns);
  if (slot < 0) return;
  d.box(box, theme::kInset, 3);
  d.preview(box, slot, columns, box.x, 1, 1);
}

void numbers(List& l, const TrackPtr& t, const Rect& row, Color color) {
  App& app = l.app;
  Ui& u = app.ui;
  DrawList& d = u.d;
  const Font font = display(12, 400);
  const Rect bpm = cell(l.columns.bpm, row);
  if (t->count >= 0) d.text({bpm.x, bpm.y, l.columns.duration.right() - bpm.x, bpm.h}, tr("lib_bpm_cell_tracks", {{"n", t->count}}), font, color);
  else if (t->kind == Track::Kind::Folder) d.text(bpm, tr("lib_bpm_cell_folder"), font, color);
  if (!t->playable()) return;

  if (const double tempo = app.library.bpmOf(*t); tempo > 0) {
    d.text(bpm, fixed(tempo, 1), font, color);
  } else {
    const KnownPtr k = app.library.known(t->key);
    d.text(bpm, k && k->version > 0 ? "?" : "…", font, theme::kFaint);
  }
  if (const int code = app.library.keyOf(*t); code != kNoKey) {
    const Rect r = cell(l.columns.key, row);
    const int far = keyDistance(code, l.masterKey);
    const bool fits = far == 0 || far == 1;
    d.text(r, camelotLabel(code), fits ? display(12, 700) : font, fits ? theme::kGreen : color);
    u.tip(u.hit(makeId("row-key", static_cast<uint64_t>(row.y)), r), keyName(code));
  }
  if (const double s = app.library.durationOf(*t); s > 0) d.text(cell(l.columns.duration, row), timeText(s), font, color);
  if (l.columns.added.empty()) return;
  const Rect r = cell(l.columns.added, row);
  if (t->addedAt > 0) {
    const sys::Date day = sys::localDate(t->addedAt / 1000);
    char text[16];
    std::snprintf(text, sizeof text, "%02d/%02d/%04d", day.day, day.month, day.year);
    d.text(r, text, font, color);
  } else {
    d.text(r, "—", font, theme::kFaint);
    u.tip(u.hit(makeId("row-date", static_cast<uint64_t>(row.y)), r), tr("playlist_date_unknown"));
  }
}

// The place of a row, for what is let go on it.
void dropOnRow(List& l, int i, const TrackPtr& t, const Rect& r) {
  App& app = l.app;
  Ui& u = app.ui;
  if (!u.dragging()) return;
  const Id id = makeId("row-drop", static_cast<uint64_t>(i));
  const Browser& b = *app.browser;
  const std::string folder = t->kind == Track::Kind::Folder ? t->path : t->kind == Track::Kind::Up && b.mode() == Mode::Files ? sys::folderOf(b.folder()) : std::string();
  DropHit drop;
  if (!folder.empty() && app.isOwn(folder)) {
    drop = u.drop(id, r, kDragTracks | kDragUrl);
    if (drop.dropped) l.dropped = [&app, folder, data = *drop.data] { app.moveInto(folder, data); };
  } else if (t->kind == Track::Kind::Playlist) {
    drop = u.drop(id, r, kDragTracks);
    if (const auto* const drag = drop.dropped ? std::any_cast<DragTracks>(&drop.data->value) : nullptr) {
      l.dropped = [&app, p = app.library.playlist(t->path), tracks = drag->tracks] {
        if (p) app.addTo(p, tracks);
      };
    }
  } else if (const auto* const drag = std::any_cast<DragTracks>(&u.dragging()->value); drag && b.mode() == Mode::Playlists && drag->from == b.playlist() && t->playable()) {
    // It takes the place of this one, which makes room on the side it comes from.
    const TrackPtr moved = drag->tracks[0];
    drop = u.drop(id, r, kDragTracks);
    if (drop.over && moved != t) {
      const std::vector<TrackPtr>& rows = b.rows();
      const bool down = std::find(rows.begin(), rows.begin() + i, moved) != rows.begin() + i;
      u.d.box({r.x, down ? r.bottom() - 2 : r.y, r.w, 2}, theme::kAccent);
    }
    if (drop.dropped) l.dropped = [&app, p = b.playlist(), moved, t] { app.moveInPlaylist(p, moved, t); };
    return;
  }
  if (drop.over) u.d.box(r, fade(theme::kAccent, 0.3f), theme::kAccent);
}

void trackRow(List& l, int i, const TrackPtr& t, const Rect& r) {
  App& app = l.app;
  Ui& u = app.ui;
  DrawList& d = u.d;
  const Browser& b = *app.browser;
  const Hit h = u.hit(makeId("row", static_cast<uint64_t>(i)), r);
  if (h.pressed || h.rightClicked) app.browser->select(i);
  const bool chosen = b.selected() == i;

  if (chosen) {
    d.box(r, fade(rgb(0x2b4a7a), 0.26f));
    d.box(r, fade(theme::kAccent, 0.14f));
    d.box({r.x, r.y, 3, r.h}, theme::kAccent);
  } else if (h.hover) {
    d.box(r, theme::kPanel2);
  } else if (i % 2 == 1) {
    d.box(r, fade(theme::kWhite, 0.012f));
  }
  d.box({r.x, r.bottom() - 1, r.w, 1}, theme::kHairline);

  if (t->drm) d.pushAlpha(0.55f);
  const Rect number = cell(l.columns.number, r);
  if (t->playable()) d.text(number, std::to_string(i - l.navigation + 1), ui(10.5f), chosen ? theme::kWhite : theme::kFaint, Align::Left, false);
  else d.icon({number.x - 2, r.y, 18, r.h}, iconOf(*t), 13, chosen ? theme::kWhite : theme::kDim);

  const Font font = ui(12);
  const bool used = t->playable() && app.usedTonight(t);
  const Color text = used ? theme::kGreen : chosen ? theme::kWhite : theme::kText, second = used ? theme::kGreen : chosen ? theme::kWhite : theme::kDim;
  if (!t->playable()) {
    d.text({l.columns.preview.x + 10, r.y, l.columns.bpm.x - l.columns.preview.x - 20, r.h}, t->name, font, text);
  } else {
    preview(l, t, r);
    const Rect title = cell(l.columns.title, r);
    const std::string& shown = t->title.empty() ? t->name : t->title;
    d.text(title, shown, font, text);
    d.text(cell(l.columns.artist, r), t->artist, font, second);
    if (t->drm) u.tip(h, tr("drm_protected_title"));
    else if (d.width(shown, font) > title.w) u.tip(h, t->name);
  }
  numbers(l, t, r, chosen ? theme::kWhite : theme::kDim);
  if (t->drm) d.popAlpha();

  if (h.hover) u.setCursor(Cursor::Hand);
  if (h.doubleClicked) l.opened = true;
  if (h.rightClicked) {
    if (t->playable()) app.trackMenu(t);
    else if (t->kind == Track::Kind::Folder && app.isOwn(t->path)) app.folderMenu(t->path);
    else if (const auto p = t->kind == Track::Kind::Playlist ? app.library.playlist(t->path) : nullptr) app.playlistMenu(p);
    else if (t->kind == Track::Kind::ScAccount) accountMenu(app, t->account.empty() ? t->path : t->account);
  }
  const bool goes = t->playable() ? !t->drm : t->kind == Track::Kind::Folder && app.isOwn(t->path);
  if (goes && h.held && h.moved && !u.dragging()) {
    u.beginDrag({kDragTracks, t->name, DragTracks{{t}, b.mode() == Mode::Playlists ? b.playlist() : nullptr}});
  }
  dropOnRow(l, i, t, r);
}

// Below the rows, or where they do not take it: the folder or the playlist that is open.
void dropOnList(List& l, const Rect& r) {
  App& app = l.app;
  Ui& u = app.ui;
  const Browser& b = *app.browser;
  const auto* const drag = u.dragging() ? std::any_cast<DragTracks>(&u.dragging()->value) : nullptr;
  DropHit drop;
  if (b.mode() == Mode::Files && app.isOwn(b.folder())) {
    // What it already contains has nothing to do there.
    if (drag && !drag->tracks.empty() && sys::samePath(sys::folderOf(drag->tracks[0]->path), b.folder())) return;
    drop = u.drop(makeId("list-drop"), r, kDragTracks | kDragUrl);
    if (drop.dropped) l.dropped = [&app, folder = b.folder(), data = *drop.data] { app.moveInto(folder, data); };
  } else if (b.mode() == Mode::Playlists && b.playlist() && drag && drag->from != b.playlist()) {
    drop = u.drop(makeId("list-drop"), r, kDragTracks);
    if (drop.dropped) l.dropped = [&app, p = b.playlist(), tracks = drag->tracks] { app.addTo(p, tracks); };
  } else if (!drag) {
    drop = u.drop(makeId("list-drop"), r, kDragUrl);
    if (const auto* const url = drop.dropped ? std::any_cast<std::string>(&drop.data->value) : nullptr) l.dropped = [&app, link = *url] { app.downloads->add(link); };
  }
  if (drop.over) u.d.outline(r, theme::kAccent);
}

void trackList(App& app, Rect r) {
  Ui& u = app.ui;
  const Browser& b = *app.browser;
  const int master = app.mix.master();
  List l{app, Columns(r, b.showsAdded()), 0, master >= 0 ? app.deck(master).heardKey().code : kNoKey};
  header(app, l.columns, r.cutTop(kHeader));

  const std::vector<TrackPtr>& rows = b.rows();
  l.navigation = static_cast<int>(std::partition_point(rows.begin(), rows.end(), [](const TrackPtr& t) { return !t->playable(); }) - rows.begin());
  const float height = static_cast<float>(rows.size()) * kRow;

  auto& list = app.list;
  if (const Id place = makeId(b.folder(), static_cast<uint64_t>(b.mode()), makeId(b.playlist() ? b.playlist()->id : std::string_view())); place != list.place) {
    list.place = place;
    list.followed = 0;
    list.rows = {};
  }
  if (const TrackPtr chosen = b.selectedTrack(); chosen && list.followed != makeId(chosen->key)) {
    list.followed = makeId(chosen->key);
    const float top = static_cast<float>(b.selected()) * kRow;
    if (top < list.rows.target) list.rows.to(top, r.h, height);
    else if (top + kRow > list.rows.target + r.h) list.rows.to(top + kRow - r.h, r.h, height);
  }

  u.d.pushClip(r);
  dropOnList(l, r);
  const float at = scrollArea(u, makeId("library-rows"), r, height, list.rows, 3 * kRow);
  list.first = static_cast<int>(at / kRow);
  list.count = static_cast<int>(std::ceil(r.h / kRow)) + 1;
  const int last = std::min(static_cast<int>(rows.size()), list.first + list.count);
  if (app.controllers) app.controllers->reach.library = r;
  for (int i = list.first; i < last; i++) {
    const Rect row{r.x, r.y + static_cast<float>(i) * kRow - at, r.w, kRow};
    trackRow(l, i, rows[static_cast<size_t>(i)], row);
    if (app.controllers) app.controllers->reach.libraryRows.push_back(row);
  }
  u.d.popClip();
  if (app.analyser) app.analyser->setVisible(list.first, list.count);

  if (l.dropped) l.dropped();
  else if (l.opened) app.loadSelected();
}

}  // namespace

void libraryPanel(App& app, Rect r) {
  DrawList& d = app.ui.d;
  app.ui.block(makeId("library"), r);
  d.box(r, theme::kPanel);
  d.box({r.x, r.y, r.w, 1}, theme::kBorder);
  toolbar(app, r.cutTop(kToolbar));
  d.box({r.x, r.y - 1, r.w, 1}, theme::kHairline);
  treePanel(app, r.cutLeft(kTree));
  if (app.downloads->panel.open) {
    app.downloads->panel.bounds = r;
    searchPanel(app);
  } else {
    trackList(app, r);
  }
}

}  // namespace omapp
