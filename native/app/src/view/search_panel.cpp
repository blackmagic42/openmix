// Web search takes the place of the library list. The decks stay within reach.
#include "cloud/downloads.h"
#include "view/app.h"

#include <algorithm>
#include <cmath>

namespace omapp {
namespace {

constexpr float kRow = 43;

// ---- search bar ----
void source(Ui& u, Rect r, std::string_view name, bool& on) {
  const Id id = makeId("web source", makeId(name));
  checkbox(u, id, r.cutLeft(14, 3).centered(14, 14), on);
  const Hit h = u.hit(makeId("web source label", id), r);
  if (h.hover) u.setCursor(Cursor::Hand);
  if (h.clicked) on = !on;
  u.d.text(r, name, ui(11), theme::kDim);
}

void destination(App& app, Rect r) {
  Ui& u = app.ui;
  Downloads& downloads = *app.downloads;
  const auto& paths = downloads.panel.folders;
  const std::string current = downloads.destination();
  const auto label = tr("dl_dest_label");
  u.d.text(r.cutLeft(u.d.width(label, ui(11)), 8), label, ui(11), theme::kDim);
  Hit h;
  const Rect create = r.cutRight(buttonWidth(u, tr("dl_newdir_btn")), 8);
  if (button(u, makeId("web new folder"), create, tr("dl_newdir_btn"), {}, false, &h)) {
    app.newFolder(app.browser->ownFolder, [&app](const std::string& path) {
      if (!app.downloads) return;
      app.downloads->selectFolder(path);
      app.downloads->refreshFolders();
      app.flash(tr("dl_newdir_done", {{"name", app.relative(path)}}));
    });
  }
  u.tip(h, tr("dl_newdir_title"));
  std::vector<std::string> labels;
  int selected = 0;
  for (size_t i = 0; i < paths.size(); ++i) {
    if (sys::samePath(current, paths[i])) selected = static_cast<int>(i);
    if (i == 0) labels.emplace_back(tr("dl_root_option"));
    else labels.push_back(app.relative(paths[i]));
  }
  if (labels.empty()) labels.push_back(app.relative(current));
  // The folder list may be refreshed while the dropdown is open.
  select(u, makeId("web destination"), r, labels, selected, [&app, paths](int index) {
    if (app.downloads && index >= 0 && static_cast<size_t>(index) < paths.size()) {
      app.downloads->selectFolder(paths[static_cast<size_t>(index)]);
    }
  });
  u.tip(u.hit(makeId("web destination"), r), tr("dl_dest_title"));
}

void searchBar(App& app, Rect r) {
  Ui& u = app.ui;
  Downloads& downloads = *app.downloads;
  auto& panel = downloads.panel;
  Hit h;
  if (button(u, makeId("web close"), r.cutRight(26, 8), "✕", {}, false, &h)) downloads.closeSearch();
  u.tip(h, tr("close"));
  const float statusWidth = std::min(r.w * 0.4f, std::max(90.0f, r.w - 980));
  const Rect status = r.cutRight(statusWidth, 8);
  u.d.text(status, panel.message, ui(12), theme::kDim);
  u.tip(u.hit(makeId("web status"), status), panel.message);
  const float folderWidth = u.d.width(tr("dl_dest_label"), ui(11)) + buttonWidth(u, tr("dl_newdir_btn")) + 16;
  destination(app, r.cutRight(folderWidth + std::clamp(r.w - folderWidth - 540, 110.0f, 220.0f), 8));
  const Rect go = r.cutRight(buttonWidth(u, tr("web_search_go")), 8);
  source(u, r.cutRight(90, 8), "SoundCloud", panel.soundCloud);
  source(u, r.cutRight(70, 8), "YouTube", panel.youtube);
  const Id field = makeId("web search query");
  const bool enter = u.focus() == field && !u.dialogOpen() && !u.menuOpen() && u.keyPressed(key::Enter);
  TextFieldStyle style;
  style.font = ui(13);
  style.placeholder = tr("web_search_placeholder");
  textField(u, field, r, panel.query, style);
  if (button(u, makeId("web go"), go, tr("web_search_go")) || enter) downloads.search();
}

// ---- results ----
void resultRow(App& app, const Downloads::Hit& item, size_t index, const Rect& row) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  const Id id = makeId(item.url, index, makeId("web row"));
  const Hit h = u.hit(id, row);
  if (h.hover) d.box(row, theme::kPanel2);
  d.box({row.x, row.bottom() - 1, row.w, 1}, theme::kHairline);
  if (item.drm) d.pushAlpha(0.5f);
  Rect in = row.inset(10, 3);
  const Rect badge = in.cutLeft(26, 8).centered(26, 17);
  d.box(badge, item.soundCloud ? theme::kSoundCloud : rgb(0xc4302b), 2);
  d.text(badge, item.soundCloud ? "SC" : "YT", ui(9, 800), theme::kWhite, Align::Center);
  if (!item.soundCloud && !item.id.empty() && item.id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_") == std::string::npos) {
    const std::string art = "https://i.ytimg.com/vi/" + item.id + "/mqdefault.jpg";
    float uv[4];
    if (app.phone && app.phone->artwork && app.phone->artwork(art, uv)) {
      d.image(in.cutLeft(64, 8).centered(64, 36), uv, 2);
    }
  }
  const float width = 26 + 29 * static_cast<float>(app.deckCount);
  Rect actions = in.cutRight(width, 8).centered(width, 24);
  const Rect duration = in.cutRight(52, 8);
  if (item.seconds > 0) d.text(duration, timeText(item.seconds), display(11, 400), theme::kDim, Align::Right);
  d.text(in.cutTop(19), item.title, ui(12), theme::kText);
  d.text(in, item.author, ui(10.5f), theme::kDim);
  if (item.drm) {
    d.text(actions, tr("web_search_drm"), ui(10), theme::kFaint, Align::Right);
    d.popAlpha();
    u.tip(h, tr("drm_protected_title"));
    return;
  }
  if (h.hover) u.setCursor(Cursor::Hand);
  if (h.held && h.moved && !u.dragging()) u.beginDrag({kDragUrl, item.title, item.url});
  if (h.doubleClicked) app.downloads->add(item.url, app.active);
  ButtonStyle small;
  small.font = ui(11, 700);
  for (int deck = -1; deck < app.deckCount; ++deck) {
    const Id action = makeId("web action", id, static_cast<uint64_t>(deck + 1));
    const std::string label = deck < 0 ? "⬇" : std::to_string(deck + 1);
    Hit pressed;
    if (button(u, action, actions.cutLeft(26, 3), label, small, false, &pressed)) app.downloads->add(item.url, deck);
    if (deck < 0) u.tip(pressed, tr("web_search_dl_title"));
    else u.tip(pressed, tr("web_search_deck_title", {{"n", deck + 1}}));
  }
}

}  // namespace

void searchPanel(App& app) {
  if (!app.downloads || !app.downloads->panel.open) return;
  Ui& u = app.ui;
  if (!u.dialogOpen() && !u.menuOpen() && u.keyPressed(key::Escape)) {
    app.downloads->closeSearch();
    return;
  }
  auto& panel = app.downloads->panel;
  Rect r = panel.bounds;
  if (r.empty()) return;
  u.block(makeId("web panel"), r);
  u.d.box(r, theme::kPanel);
  u.d.box(r.cutTop(1), theme::kAccent);
  searchBar(app, r.cutTop(40).inset(10, 6));
  u.d.box(r.cutTop(1), theme::kBorder);
  if (r.empty()) return;
  u.d.pushClip(r);
  const float height = static_cast<float>(panel.rows.size()) * kRow;
  const float offset = scrollArea(u, makeId("web results"), r, height, panel.scroll, 3 * kRow);
  for (size_t i = 0; i < panel.rows.size(); ++i) {
    const Rect row{r.x, r.y + static_cast<float>(i) * kRow - offset, r.w - 9, kRow};
    if (row.y >= r.bottom()) break;
    if (row.bottom() > r.y) resultRow(app, panel.rows[i], i, row);
  }
  u.d.popClip();
}

}  // namespace omapp
