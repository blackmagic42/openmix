// The boxes above the interface: questions, help, settings, and those of the system.
#include <algorithm>
#include <cmath>
#include <iterator>
#include <memory>
#include <utility>

#include "cloud/downloads.h"
#include "cloud/soundcloud.h"
#include "control/controllers.h"
#include "plugins/plugins.h"
#include "stems/separator.h"
#include "ui/theme.h"
#include "view/app.h"
#include "view/gamepad_help.h"
#include "view/privacy.h"

namespace omapp {

namespace {

constexpr float kLine = 18, kAnswer = 28;

// Dims what is behind; the box is in the middle of the window.
Rect box(Ui& u, float w, float h, Color fill, float radius) {
  u.d.box(u.screen, rgba(0x04060a, 0.72f));
  Rect r = u.screen.centered(std::min(w, u.screen.w - 24), std::min(h, u.screen.h - 24));
  r.x = std::round(r.x);
  r.y = std::round(r.y);
  u.d.shadow(r, rgba(0x000000, 0.5f), 40, 0, 12, 0, radius);
  u.d.box(r, fill, theme::kBorder2, radius);
  return r;
}

ButtonStyle outlined(Color c) {
  ButtonStyle s;
  s.text = s.border = s.hoverBorder = s.hoverTop = s.hoverBottom = s.pressed = c;
  s.hoverText = theme::kDark;
  return s;
}

void lines(Ui& u, Rect& r, const std::vector<std::string>& text, const Font& font, Color color) {
  for (const std::string& line : text) u.d.text(r.cutTop(kLine), line, font, color);
}

// ---- questions ------------------------------------------------------------------------

struct Prompt {
  std::string title, text;
  std::function<void(const std::string&)> done;
};

void promptBox(Ui& u, Id field, Prompt& p) {
  constexpr float kWidth = 340;
  const Font font = ui(13, 700);
  const std::vector<std::string> title = wrapText(u.d, p.title, font, kWidth - 44);
  Rect in = box(u, kWidth, 18 + kLine * static_cast<float>(title.size()) + 10 + 30 + 12 + kAnswer + 18, theme::kPanel2, 10).inset(22, 18);
  lines(u, in, title, font, theme::kText);
  in.cutTop(10);
  textField(u, field, in.cutTop(30, 12), p.text);
  Rect foot = in.cutTop(kAnswer);
  const Rect cancelBox = foot.cutRight(buttonWidth(u, tr("cancel")), 8), okBox = foot.cutRight(buttonWidth(u, tr("ok")));
  const bool ok = button(u, makeId("prompt ok"), okBox, tr("ok"), outlined(theme::kAccent)) || u.keyPressed(key::Enter);
  if (button(u, makeId("prompt cancel"), cancelBox, tr("cancel")) || ok) u.closeDialog();
  const size_t from = p.text.find_first_not_of(" \t");
  if (ok && from != std::string::npos) p.done(p.text.substr(from, p.text.find_last_not_of(" \t") - from + 1));
}

struct Question {
  std::string title, text;
  std::vector<std::pair<std::string, std::function<void()>>> answers;
  bool danger = false;   // the first answer destroys something
  bool careful = false;  // Enter does not give it
};

void questionBox(Ui& u, const Question& q) {
  constexpr float kWidth = 460, kInside = kWidth - 44;
  const Font bold = ui(13, 700), font = ui(12);
  const std::vector<std::string> title = wrapText(u.d, q.title, bold, kInside), text = wrapText(u.d, q.text, font, kInside);
  std::vector<float> widths;
  float total = -8;
  for (const auto& [label, run] : q.answers) {
    widths.push_back(buttonWidth(u, label));
    total += widths.back() + 8;
  }
  const auto n = static_cast<float>(q.answers.size());
  const bool stacked = total > kInside;
  const float height = kLine * static_cast<float>(title.size() + text.size()) + 10 + 14 + (stacked ? n * (kAnswer + 6) - 6 : kAnswer);
  Rect in = box(u, kWidth, height + 36, theme::kPanel2, 10).inset(22, 18);
  lines(u, in, title, bold, theme::kText);
  in.cutTop(10);
  lines(u, in, text, font, theme::kDim);
  in.cutTop(14);
  if (!stacked) in.cutLeft(in.w - total);

  size_t chosen = q.answers.size();
  for (size_t i = 0; i < q.answers.size(); i++) {
    const Rect r = stacked ? in.cutTop(kAnswer, 6) : Rect{in.x, in.y, widths[i], kAnswer};
    if (!stacked) in.cutLeft(widths[i], 8);
    const ButtonStyle style = i > 0 ? ButtonStyle{} : outlined(q.danger ? theme::kDanger : theme::kAccent);
    if (button(u, makeId("answer", i), r, q.answers[i].first, style)) chosen = i;
  }
  if (!q.danger && !q.careful && !q.answers.empty() && u.keyPressed(key::Enter)) chosen = 0;
  if (chosen == q.answers.size()) return;
  u.closeDialog();
  if (q.answers[chosen].second) q.answers[chosen].second();
}

// ---- help -------------------------------------------------------------------------------

// The keyboard and the mouse, or the gamepad.
struct HelpPage {
  bool gamepad = false;
  Scroll scroll;
};

void helpBox(App& app, Ui& u, HelpPage& page) {
  static constexpr std::pair<std::string_view, std::string_view> kRows[] = {
      {"app_key_space", "app_help_play"}, {"C", "app_help_cue"},        {"S", "app_help_sync"},      {"app_key_enter", "app_help_load"},
      {"1 – 4", "app_help_deck"},         {"F2 – F11", "app_help_pads"}, {"J  L  H  K  F  M", "app_help_modes"}, {"+  −", "app_help_zoom"},
      {"↑  ↓", "app_help_list"},          {"Ctrl + F", "app_help_search"}, {"F12", "app_help_screen"},  {"F1", "app_help_f1"}};
  constexpr float kKeys = 170, kFrame = 22 + kAnswer + 12 + 14 + kAnswer + 22;
  const Font font = ui(12), small = ui(11);
  const float width = std::min(page.gamepad ? 880.0f : 580.0f, u.screen.w - 24), inside = width - 56;
  std::vector<std::vector<std::string>> rows;
  std::vector<std::string> note;
  float content = 0;
  if (page.gamepad) {
    content = gamepadHelpHeight(app, u, inside);
  } else {
    for (const auto& [keys, sentence] : kRows) {
      rows.push_back(wrapText(u.d, tr(sentence), font, inside - kKeys - 16));
      content += kLine * static_cast<float>(rows.back().size()) + 10;
    }
    note = wrapText(u.d, tr("app_help_mouse"), small, inside);
    content += 14 + kLine * static_cast<float>(note.size());
  }
  const bool outside = u.hit(makeId("help outside"), u.screen).clicked;
  const Rect r = box(u, width, content + kFrame, theme::kPanel, 12);
  u.block(makeId("help body"), r);
  Rect in = r.inset(28, 22);
  Rect head = in.cutTop(kAnswer, 12);
  bool other = false;
  for (const bool pad : {true, false}) {
    const std::string_view name = tr(pad ? "app_help_gamepad" : "app_help_keys");
    if (button(u, makeId("help page", pad ? 1 : 0), head.cutRight(buttonWidth(u, name), 8), name, {}, page.gamepad == pad)) other = page.gamepad != pad;
  }
  u.d.text(head, tr(page.gamepad ? "help_title" : "app_help_title"), ui(16, 700), theme::kText);
  u.d.box({in.x, in.y - 1, in.w, 1}, theme::kBorder);
  const Rect foot = in.cutBottom(kAnswer, 14);
  Rect text{in.x, in.y - scrollArea(u, makeId("help text"), in, content, page.scroll), in.w, content};
  u.d.pushClip(in);
  if (page.gamepad) gamepadHelp(app, u, text);
  for (size_t i = 0; i < rows.size(); i++) {
    Rect line = text.cutTop(kLine * static_cast<float>(rows[i].size()) + 10);
    u.d.box({line.x, line.bottom() - 1, line.w, 1}, theme::kHairline);
    line = line.inset(8, 5);
    Rect keys = line.cutLeft(kKeys);
    u.d.text(keys.cutTop(kLine), tr(kRows[i].first), ui(12, 800), theme::kAccent);
    lines(u, line, rows[i], font, theme::kText);
  }
  text.cutTop(14);
  lines(u, text, note, small, theme::kDim);
  u.d.popClip();
  if (other) page = {!page.gamepad, {}};
  if (button(u, makeId("help close"), Rect(foot).cutRight(buttonWidth(u, tr("close"))), tr("close")) || outside || u.keyPressed(key::Enter) ||
      u.keyPressed(key::F1)) {
    u.closeDialog();
  }
}

// ---- settings -----------------------------------------------------------------------------

struct SettingsPage {
  Scroll scroll;
  float content = 0;  // height, known once it was drawn
};

// A switch and its sentence, which works it too.
bool option(Ui& u, Id id, Rect r, std::string_view label, bool& on, std::string_view hint = {}) {
  const Rect box = r.cutLeft(34, 10);
  bool changed = toggle(u, id, {box.x, box.cy() - 9, 34, 18}, on);
  r.w = std::min(r.w, u.d.width(label, ui(12)));
  const Hit h = u.hit(makeId("option", id), r);
  if (h.hover) u.setCursor(Cursor::Hand);
  if (!hint.empty()) u.tip(h, hint);
  if (h.clicked) {
    on = !on;
    changed = true;
  }
  u.d.text(r, label, ui(12), theme::kText, Align::Left, false);
  return changed;
}

void settingsPage(App& app, Ui& u, SettingsPage& page) {
  Rect r = u.screen;
  r.cutTop(46);  // the bar stays: it holds the window
  u.d.box(r, theme::kPanel);
  r = r.inset(std::max(16.0f, std::round(r.w * 0.06f)), 24);
  Rect head = r.cutTop(kAnswer, 18);
  if (button(u, makeId("settings close"), head.cutRight(buttonWidth(u, tr("close"))), tr("close"), outlined(theme::kAccent))) u.closeDialog();
  u.d.text(head, tr("settings"), ui(16, 700), theme::kText);

  const Id area = makeId("settings");
  const float top = r.y - scrollArea(u, area, r, page.content, page.scroll);
  float y = top;
  u.d.pushClip(r);
  const auto row = [&](std::string_view label, float height) {
    const Rect line{r.x, y, r.w - 16, 20 + height + 12};
    u.d.text({line.x, line.y, line.w, 14}, upper(label), ui(10, 800, 1), theme::kDim);
    u.d.box({line.x, line.bottom() - 1, line.w, 1}, theme::kHairline);
    y = line.bottom() + 14;
    return Rect{line.x, line.y + 20, line.w, height};
  };
  constexpr float kBox = 28;
  const float wide = std::min(420.0f, r.w - 16);
  const auto texts = [](std::initializer_list<std::string_view> keys) {
    std::vector<std::string> out;
    for (const std::string_view k : keys) out.emplace_back(tr(k));
    return out;
  };

  Rect c = row(tr("settings_language"), kBox);
  select(u, makeId("set language"), c.cutLeft(220), {"Français", "English"}, french() ? 0 : 1, [&app](int i) {
    setLanguage(i == 0 ? "fr" : "en");
    app.settings.setText("lang", i == 0 ? "fr" : "en");
    app.browser->tree.resize(1);  // the names of its first branches; the accounts stay
    app.browser->refreshTree();
    app.browser->refresh();
    app.flash(tr("language_changed", {{"lang", i == 0 ? "Français" : "English"}}));
  });

  static constexpr std::string_view kRanges[] = {"68-135", "85-170", "100-200"};
  c = row(tr("settings_bpm_analysis"), kBox);
  const auto range = std::find(std::begin(kRanges), std::end(kRanges), app.library.bpmRange) - std::begin(kRanges);
  select(u, makeId("set range"), c.cutLeft(300, 8), texts({"bpmrange_68_135", "bpmrange_85_170", "bpmrange_100_200"}), static_cast<int>(range % 3), [&app](int i) {
    app.library.bpmRange = kRanges[i];
    app.settings.setText("bpmRange", app.library.bpmRange);
    app.flash(std::string(tr("bpmrange_changed")), 8);
  });
  Hit h;
  if (button(u, makeId("set again"), c.cutLeft(buttonWidth(u, tr("reanalyze_all")), 8), tr("reanalyze_all"), {}, false, &h)) app.analyseEverythingAgain();
  u.tip(h, tr("reanalyze_all_title"));
  if (button(u, makeId("set grids"), c.cutLeft(buttonWidth(u, tr("rekordbox_grids"))), tr("rekordbox_grids"), {}, false, &h)) app.importRekordboxGrids();
  u.tip(h, tr("rekordbox_grids_title"));

  c = row(tr("grid_offset_label"), kBox);
  const double ms = std::round(app.mix.gridOffset * 1000);
  const int less = repeatButton(u, app.repeat, makeId("set offset -"), c.cutLeft(kBox), "−", {}, 0.38, 0.05);
  u.d.text(c.cutLeft(56), (ms > 0 ? "+" : ms < 0 ? "−" : "") + fixed(std::fabs(ms), 0), display(14), theme::kText, Align::Center);
  const int more = repeatButton(u, app.repeat, makeId("set offset +"), c.cutLeft(kBox, 12), "+", {}, 0.38, 0.05);
  u.d.text(c, tr("grid_offset_hint"), ui(12), theme::kDim);
  if (const double now = std::clamp(ms + more - less, -60.0, 60.0); now != ms) {
    app.mix.setGridOffset(now / 1000);
    app.settings.setNumber("gridOffsetMs", now);
    app.flash(tr("grid_offset_changed", {{"ms", fixed(now, 0)}}));
  }

  c = row(tr("settings_behavior"), 24 * 5);
  if (option(u, makeId("set snap"), c.cutTop(24), tr("snaprelease_label"), app.snapRelease)) app.settings.setFlag("snapRelease", app.snapRelease);
  if (option(u, makeId("set bar"), c.cutTop(24), tr("keepbaronjump_label"), app.keepBar, tr("keepbaronjump_title"))) app.settings.setFlag("keepBarOnJump", app.keepBar);
  bool stems = app.settings.flag("autoStems", true), decks = app.settings.flag("restoreSession", false);
  if (option(u, makeId("set stems"), c.cutTop(24), tr("autostems_label"), stems)) app.settings.setFlag("autoStems", stems);
  if (option(u, makeId("set session"), c.cutTop(24), tr("restore_session_label"), decks)) app.settings.setFlag("restoreSession", decks);
  bool detailed = app.diagnostic;
  if (option(u, makeId("set diagnostic"), c.cutTop(24), tr("app_diagnostic"), detailed, tr("app_diagnostic_hint"))) {
    app.settings.setFlag("diagnostic", detailed);
    app.setDiagnostic(detailed);
  }

  static constexpr const char* kPalettes[] = {"rgb", "club", "blueorange", "neon", "mono"};
  c = row(tr("waveform_colors"), kBox);
  select(u, makeId("set palette"), c.cutLeft(wide), texts({"palette_rgb", "palette_club", "palette_blueorange", "palette_neon", "palette_mono"}),
         static_cast<int>(app.palette), [&app](int i) {
           app.setPalette(kPalettes[i]);
           app.settings.setText("wavePalette", kPalettes[i]);
         });

  c = row(tr("wavesize_label"), kBox);
  select(u, makeId("set size"), c.cutLeft(220), texts({"wavesize_normal", "wavesize_large"}), app.largeWaves ? 1 : 0, [&app](int i) {
    app.largeWaves = i == 1;
    app.settings.setText("waveSize", i == 1 ? "grand" : "normal");
  });

  c = row(tr("dl_root_label"), kBox);
  if (button(u, makeId("set folder"), c.cutLeft(buttonWidth(u, tr("dl_root_change")), 12), tr("dl_root_change"))) {
    app.pickFolder(std::string(tr("dl_root_label")), app.browser->ownFolder, [&app](const std::string& dir) {
      app.browser->ownFolder = dir;
      app.settings.setText("ownFolder", dir);
      app.downloads->refreshFolders();
      app.browser->tree.resize(1);
      app.browser->refreshTree();
      app.browser->refresh();
      app.flash(tr("dl_root_changed", {{"dir", dir}}));
    });
  }
  u.d.text(c, app.browser->ownFolder, ui(12), theme::kText);

  c = row(tr("ytdlp_settings_label"), downloadSettingsHeight(app));
  downloadSettings(app, u, c);

  c = row("SoundCloud", soundCloudSettingsHeight(app));
  soundCloudSettings(app, u, c);

  const auto nameOf = [](const App::Output& o) { return o.nameIndex > 0 ? o.name + " (" + std::to_string(o.nameIndex + 1) + ")" : o.name; };
  std::vector<std::string> cards{std::string(tr("default_output"))};
  for (const App::Output& o : app.outputs) cards.push_back(nameOf(o));
  c = row(tr("audio_output"), kBox);
  select(u, makeId("set output"), c.cutLeft(wide), cards, app.chosenOutput() + 1, [&app](int i) { app.chooseOutput(i - 1); });

  const int card = app.phonesCard();
  const bool found = app.chosenPhones() == App::kPhonesAuto && card >= 0 && static_cast<size_t>(card) < app.outputs.size();
  cards[0] = found ? tr("phones_auto_found", {{"name", nameOf(app.outputs[static_cast<size_t>(card)])}}) : std::string(tr("phones_auto"));
  cards.insert(cards.begin() + 1, std::string(tr("phones_master_34")));
  c = row(tr("phones_output"), kBox);
  select(u, makeId("set phones"), c.cutLeft(wide), cards, app.chosenPhones() + 2, [&app](int i) { app.choosePhones(i - 2); });

  c = row(tr("midi_controller"), midiSettingsHeight(app));
  midiSettings(app, u, c);

  c = row(tr("phone_remote"), phoneSettingsHeight(app));
  phoneSettings(app, u, c);

  c = row("Stems", stemsSettingsHeight(app));
  stemsSettings(app, u, c);

  c = row(tr("vst_settings_label"), pluginSettingsHeight(app));
  pluginSettings(app, u, c);

  c = row(tr("settings_audio_engine"), kLine + 24);
  u.d.text(c.cutTop(kLine), "OpenMix C++ — " + app.audioLine(), ui(12), theme::kDim);
  bool precise = app.mix.keylockPrecision;
  if (option(u, makeId("set keylock"), c, tr("keylock_precision_label"), precise, tr("keylock_precision_title"))) {
    app.mix.setKeylockPrecision(precise);
    app.settings.setFlag("keylockPrecision", precise);
  }

  c = row(tr("privacy_title"), privacySettingsHeight(app));
  privacySettings(app, u, c);
  u.d.popClip();
  page.content = y - top;
}

}  // namespace

void App::ask(const std::string& title, const std::string& text, std::function<void(const std::string&)> done) {
  const Id field = makeId("prompt");
  const auto prompt = std::make_shared<Prompt>(Prompt{title, text, std::move(done)});
  ui.dialog([field, prompt](Ui& u) { promptBox(u, field, *prompt); });
  ui.setFocus(field, true);
}

int App::choose(const std::string& title, const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> answers, bool danger,
                bool careful) {
  const auto question = std::make_shared<const Question>(Question{title, text, std::move(answers), danger, careful});
  return ui.dialog([question](Ui& u) { questionBox(u, *question); });
}

void App::showHelp() {
  const auto page = std::make_shared<HelpPage>();
  page->gamepad = controllers && !controllers->gamepadEndpoints().empty();
  ui.dialog([this, page](Ui& u) { helpBox(*this, u, *page); });
}

void App::showSettings() {
  refreshOutputs();
  ui.dialog([this, page = std::make_shared<SettingsPage>()](Ui& u) { settingsPage(*this, u, *page); });
}

void App::pickFiles(const std::string& title, const sys::FileFilter& filter, bool several, std::function<void(std::vector<std::string>)> done) {
  workers.run([title, filter, several] { return sys::openFiles(title, filter, several); }, std::move(done));
}

void App::pickFolder(const std::string& title, const std::string& start, std::function<void(std::string)> done) {
  workers.run([title, start] { return sys::pickFolder(title, start); }, [done = std::move(done)](const std::string& folder) {
    if (!folder.empty()) done(folder);
  });
}

}  // namespace omapp
