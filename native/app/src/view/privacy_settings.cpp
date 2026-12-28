// What is kept on this PC, in the settings page, and how to make it forget.
#include "view/privacy.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "cloud/downloads.h"
#include "cloud/sc_cache.h"
#include "cloud/soundcloud.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

namespace {

constexpr const char* kMarker = "wipe-pending";  // in the data folder
constexpr float kLine = 18, kButton = 28;

struct Sizes {
  uint64_t library = 0, browser = 0, logs = 0;
};

struct PrivacyState {
  App* owner = nullptr;
  Sizes sizes;
  uint64_t copies = 0;  // of SoundCloud
  uint64_t old = 0;     // left by the Electron version, measured once
  bool oldAsked = false;
  int tracks = 0;
  double asked = -100;
  float height = 360;  // as it was drawn last
  bool clearing = false, pruning = false;
};

PrivacyState& stateOf(App& app) {
  static PrivacyState state;
  if (state.owner != &app) state = PrivacyState{&app};
  return state;
}

uint64_t sizeOf(const std::string& dir, int depth = 0) {
  std::vector<sys::Entry> inside;
  if (depth > 8 || !sys::list(dir, inside)) return 0;
  uint64_t bytes = 0;
  for (const sys::Entry& e : inside) bytes += e.dir ? sizeOf(e.path, depth + 1) : e.size;
  return bytes;
}

Sizes measure(const std::string& dataDir) {
  Sizes s;
  std::vector<sys::Entry> inside;
  sys::list(dataDir, inside);
  for (const sys::Entry& e : inside) {
    const std::string ext = sys::extension(e.name);
    if (e.dir && e.name.rfind("web-", 0) == 0) s.browser += sizeOf(e.path);
    else if (!e.dir && e.name.rfind("library", 0) == 0) s.library += e.size;
    else if (!e.dir && (ext == "log" || ext == "dmp")) s.logs += e.size;
  }
  return s;
}

void askSizes(App& app, PrivacyState& state) {
  if (app.now() - state.asked < 5) return;
  state.asked = app.now();
  app.workers.run([dir = app.options.dataDir] { return measure(dir); }, [&app, &state](const Sizes& sizes) {
    if (state.owner == &app) state.sizes = sizes;
  });
  if (!app.soundCloud) return;
  app.soundCloud->usage([&app, &state](uint64_t bytes, int tracks) {
    if (state.owner != &app) return;
    state.copies = bytes;
    state.tracks = tracks;
  });
}

void askOldSize(App& app, PrivacyState& state) {
  if (state.oldAsked || app.options.electronCache.empty()) return;
  state.oldAsked = true;
  app.workers.run([dir = sys::folderOf(app.options.electronCache)] { return sizeOf(dir); }, [&app, &state](uint64_t bytes) {
    if (state.owner == &app) state.old = bytes;
  });
}

// A sentence, and on its right what can be done about it: true when it is asked for.
bool line(Ui& u, Rect& rest, std::string_view text, std::string_view action = {}, bool on = false, Color color = {}) {
  const Font font = ui(12);
  const float width = action.empty() ? 0 : buttonWidth(u, action);
  const std::vector<std::string> said = wrapText(u.d, text, font, std::max(120.0f, rest.w - (action.empty() ? 0 : width + 16)));
  const float tall = kLine * static_cast<float>(said.size());
  Rect r = rest.cutTop(std::max(tall, action.empty() ? 0 : kButton), 8);
  bool asked = false;
  if (!action.empty()) {
    ButtonStyle style;
    if (color.a() > 0) style.text = style.border = style.hoverBorder = style.hoverText = color;
    asked = button(u, makeId("privacy", makeId(action)), r.cutRight(width, 16).centered(width, kButton), action, style, on) && !on;
  }
  r = r.centered(r.w, tall);
  for (const std::string& s : said) u.d.text(r.cutTop(kLine), s, font, theme::kDim);
  return asked;
}

void forgetSignIns(App& app) {
  app.choose(std::string(tr("privacy_forget_signins_title")), std::string(tr("privacy_forget_signins_text")),
             {{std::string(tr("privacy_forget_signins_ok")), [&app] {
                 const std::vector<SoundCloud::Account> accounts = app.soundCloud->accounts();
                 for (const SoundCloud::Account& a : accounts) app.soundCloud->signOut(a.id);
                 app.downloads->account().logout();
                 app.downloads->account().forgetBrowser();
                 app.flash(std::string(tr("privacy_forget_signins_done")));
               }},
              {std::string(tr("cancel")), nullptr}},
             true);
}

void prune(App& app, PrivacyState& state) {
  state.pruning = true;
  app.library.pruneMissing([&app, &state](const Library::Pruned& p) {
    if (state.owner != &app) return;
    state.pruning = false;
    state.asked = -100;
    app.browser->listChanged();
    app.flash(tr("privacy_prune_missing_done", {{"removed", p.removed}, {"kept", p.kept}, {"unknown", p.unknown}}), 10);
  });
}

// Everything goes when OpenMix starts again: nothing has a file open then.
void wipe(App& app) {
  app.choose(std::string(tr("privacy_wipe_title")), std::string(tr("privacy_wipe_detail")),
             {{std::string(tr("privacy_wipe_ok")), [&app] {
                 const std::string kept = app.browser->ownFolder + "\n" + app.downloads->destination() + "\n";
                 app.workers.run([path = sys::join(app.options.dataDir, kMarker), kept] { return sys::writeFile(path, kept); }, [&app](bool written) {
                   app.choose(std::string(tr("privacy_title")), std::string(tr(written ? "privacy_wipe_manual" : "app_file_busy")),
                              {{std::string(tr("ok")), nullptr}});
                 });
               }},
              {std::string(tr("cancel")), nullptr}},
             true);
}

}  // namespace

float privacySettingsHeight(App& app) { return stateOf(app).height; }

void privacySettings(App& app, Ui& u, const Rect& r) {
  PrivacyState& state = stateOf(app);
  askSizes(app, state);
  askOldSize(app, state);
  Rect rest = r;
  const auto size = [](uint64_t bytes) { return sizeText(static_cast<double>(bytes)); };

  line(u, rest, tr("privacy_intro", {{"dir", app.options.dataDir}}));
  line(u, rest, tr("privacy_usage_library", {{"size", size(state.sizes.library)}}));
  if (line(u, rest, tr("privacy_usage_history", {{"n", app.library.history.size()}}), tr("privacy_clear_history_btn"))) app.clearHistory();
  if (line(u, rest, tr("privacy_usage_sc_cache", {{"size", size(state.copies)}, {"n", state.tracks}, {"max", size(ScCache::maxBytes)}}),
           tr("privacy_clear_sc_btn"), state.clearing)) {
    state.clearing = true;
    app.soundCloud->clearCopies([&app, &state, before = state.copies, size] {
      if (state.owner != &app) return;
      state.clearing = false;
      state.asked = -100;
      app.flash(tr("privacy_clear_sc_done", {{"size", size(before)}}));
    });
  }
  line(u, rest, tr("privacy_usage_browser", {{"size", size(state.sizes.browser)}}));
  line(u, rest, tr("privacy_usage_logs", {{"size", size(state.sizes.logs)}}));
  const size_t accounts = app.soundCloud->accounts().size();
  const bool youtube = app.downloads->account().state().hasData;
  if (line(u, rest, tr("privacy_usage_accounts", {{"sc", accounts}, {"yt", tr(youtube ? "privacy_yes" : "privacy_no")}}), tr("privacy_forget_signins_btn"))) {
    forgetSignIns(app);
  }
  if (line(u, rest, tr("privacy_prune_missing_hint"), tr("privacy_prune_missing_btn"), state.pruning)) prune(app, state);
  if (state.old > 0 && line(u, rest, tr("app_privacy_old", {{"size", size(state.old)}}), tr("show_in_folder"))) {
    app.workers.run([dir = sys::folderOf(app.options.electronCache)] { sys::revealFile(dir); });
  }
  if (line(u, rest, {}, tr("privacy_wipe_btn"), false, theme::kDanger)) wipe(app);
  state.height = rest.y - r.y;
}

bool wipeIfAsked(const std::string& dataDir) {
  const std::string marker = sys::join(dataDir, kMarker);
  if (dataDir.empty() || sys::folderOf(dataDir).empty() || !sys::exists(marker)) return false;
  std::string text;
  std::vector<sys::Entry> inside;
  if (!sys::readFile(marker, text) || !sys::list(dataDir, inside)) return false;
  std::vector<std::string> kept;  // the music, should it be in there
  for (size_t from = 0; from < text.size();) {
    const size_t end = std::min(text.find('\n', from), text.size());
    if (end > from) kept.push_back(text.substr(from, end - from));
    from = end + 1;
  }
  bool all = true;
  for (const sys::Entry& e : inside) {
    // yt-dlp is not something of the user; the mixes that were not given a place are not said to go.
    if (e.name == kMarker || sys::lower(e.name) == "bin" || sys::lower(e.name) == "recordings") continue;
    if (std::any_of(kept.begin(), kept.end(), [&](const std::string& path) { return sys::within(path, e.path); })) continue;
    all = (e.dir ? sys::removeTree(e.path) : sys::removeFile(e.path)) && all;
  }
  if (all) sys::removeFile(marker);  // else again at the next start
  return true;
}

bool eraseData(const std::string& dataDir) {
  const std::string marker = sys::join(dataDir, kMarker);
  std::string kept;
  for (const char* const name : {"settings.json", "settings.json.bak"}) {
    std::string text;
    Json v;
    if (!sys::readFile(sys::join(dataDir, name), text) || !om::json::parse(text, v, nullptr)) continue;
    for (const char* const key : {"ownFolder", "downloadFolder"}) {
      if (v[key].isString()) kept += v[key].asString() + "\n";
    }
  }
  return sys::writeFile(marker, kept) && wipeIfAsked(dataDir) && !sys::exists(marker) && sys::removeTree(sys::join(dataDir, "bin"));
}

}  // namespace omapp
