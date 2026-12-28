// The bar at the top: logo, number of decks, recording, settings, help, and the
// buttons of the window, which has no title bar of the system.
#include <algorithm>
#include <cmath>
#include <string>

#include "control/controllers.h"
#include "studio/editor_main.h"
#include "view/app.h"

namespace omapp {
namespace {

constexpr float kItem = 24;  // height of the buttons

ButtonStyle barButton() {
  ButtonStyle s;
  s.font = ui(11.5f, 800, 1);
  s.top = rgb(0x1d222c);
  s.bottom = rgb(0x161a22);
  s.border = rgb(0x262c38);
  s.text = theme::kDim;
  s.hoverTop = rgb(0x242a36);
  s.hoverBottom = rgb(0x1b2029);
  s.hoverBorder = rgb(0x39434f);
  s.hoverText = theme::kWhite;
  return s;
}

// The items follow each other from the left; the window is not moved from them.
struct Row {
  App& app;
  Rect bar;
  float x = 0;

  float top() const { return std::ceil(bar.y + (bar.h - 1 - kItem) / 2); }
  Rect add(float w) {
    const Rect r{x, top(), std::ceil(w), kItem};
    x = r.right() + 10;
    app.barItems.push_back(r);
    return r;
  }
  void separator() {
    app.ui.d.box({x, top() + 4, 1, 17}, theme::kBorder);
    x += 11;
  }
};

// Drawn here, pressed by way of the system: it shows its window layouts over them.
void windowButtons(App& app, DrawList& d, const Rect& r) {
  const uint32_t glyphs[3] = {0xE921, app.host.maximized ? 0xE923u : 0xE922u, 0xE8BB};
  for (int i = 0; i < 3; i++) {
    const Rect b{r.x + r.w / 3 * static_cast<float>(i), r.y, r.w / 3, r.h - 1};
    app.windowButtons[static_cast<size_t>(i)] = b;
    const bool down = app.host.pressedButton == i + 1;
    const bool lit = app.host.hotButton == i + 1 && (down || app.host.pressedButton == 0);
    if (lit) d.box(b, i == 2 ? fade(rgb(0xc42b1c), down ? 0.85f : 1) : fade(theme::kWhite, down ? 0.05f : 0.08f));
    d.icon(b, glyphs[i], 10, lit ? theme::kWhite : app.host.focused ? theme::kText : theme::kFaint);
  }
}

float lightWidth(Ui& u, std::string_view label) { return std::ceil(24 + std::min(190.0f, u.d.width(upper(label), ui(10, 700, 0.6f)))); }

// A light, green when it is there, and what it stands for. True when it is pressed.
bool lightBox(App& app, Row& row, std::string_view name, std::string_view label, bool on) {
  Ui& u = app.ui;
  const Font font = ui(10, 700, 0.6f);
  const std::string text = upper(label);
  const Rect r = row.add(lightWidth(u, label));
  const Hit h = u.hit(makeId(name), r);
  u.d.box(r, rgb(0x0f1218), rgb(h.hover ? 0x39434f : 0x22272f), 4);
  u.d.disc({r.x + 11, r.cy()}, 3, on ? theme::kGreen : rgb(0x3a4150));
  u.d.text({r.x + 18, r.y, r.w - 24, r.h}, text, font, on ? theme::kText : theme::kFaint);
  if (h.hover) u.setCursor(Cursor::Hand);
  if (u.d.width(text, font) > r.w - 24) u.tip(h, label);
  return h.clicked;
}

void recordButton(App& app, Row& row) {
  Ui& u = app.ui;
  ButtonStyle s = barButton();
  const std::string_view label = "REC";
  const Rect r = row.add(buttonWidth(u, label, s, 11) + 13);
  const Hit h = u.hit(makeId("record"), r);
  const auto wave = static_cast<float>(0.725 + 0.275 * std::cos(u.now * 2 * 3.14159265 / 1.2));
  if (app.recording) {
    u.d.box(r, fade(rgb(0xc62828), wave));
  } else {
    u.d.box(r, h.hover ? s.hoverTop : s.top, h.hover ? s.hoverBottom : s.bottom, h.hover ? s.hoverBorder : s.border, 1, 0);
  }
  u.d.disc({r.x + 14.5f, r.cy()}, 3.5f, app.recording ? theme::kWhite : h.hover ? theme::kRec : rgb(0x8a2c38));
  u.d.text({r.x + 23, r.y, r.w - 24, r.h}, label, s.font, app.recording ? theme::kWhite : theme::kRec);
  if (h.hover) u.setCursor(Cursor::Hand);
  u.tip(h, tr("save_mix"));
  if (h.clicked) app.toggleRecording();
  if (!app.recording) return;
  const Font font = display(13, 700);
  const Rect time{row.x - 2, r.y, 48, r.h};
  u.d.text(time, clockText(app.recordSeconds), font, theme::kRec);
  row.x = time.right() + 8;
}

// The requests of the audience; amber while their page cannot be reached.
void requestsButton(App& app, Row& row) {
  Ui& u = app.ui;
  const int waiting = app.phone ? app.phone->count() : 0;
  const bool down = app.phone && app.phone->down();
  ButtonStyle s = barButton();
  if (down) s.text = rgb(0xff8a5c);
  else if (waiting > 0) s.text = rgb(0xffd24a);
  std::string label(tr("guest_button_label"));
  if (waiting > 0) label += "  " + std::to_string(waiting);
  Hit h;
  if (button(u, makeId("requests"), row.add(buttonWidth(u, label, s, 11)), label, s, false, &h) && app.phone) app.phone->toggle();
  if (!down) {
    u.tip(h, tr("guest_requests_title"));
    return;
  }
  const std::string code = app.phone->problem();
  u.tip(h, code == "EADDRINUSE" ? std::string(tr("remote_err_inuse")) : tr("remote_err_other", {{"code", code.empty() ? "?" : code}}));
}

}  // namespace

void topBar(App& app, Rect r) {
  Ui& u = app.ui;
  DrawList& d = u.d;
  app.barItems.clear();
  d.box({r.x, r.bottom() - 1, r.w, 1}, theme::kBorder);
  if (app.host.frame) windowButtons(app, d, r.cutRight(138, 8));
  else r.cutRight(12);

  Row row{app, r, r.x + 14};
  const Font logo = display(15, 800, 2.5f);
  const float open = d.text({row.x, r.y, 80, r.h - 1}, "OPEN", logo, rgb(0xeef2f8));
  const float mixed = d.text({row.x + open, r.y, 60, r.h - 1}, "MIX", logo, theme::kAccent);
  row.x += std::ceil(open + mixed) + 9;
  row.separator();

  const ButtonStyle s = barButton();
  Hit h;
  const std::string_view decks = app.deckCount == 4 ? tr("label_4decks") : std::string_view("2 DECKS");
  if (button(u, makeId("decks"), row.add(buttonWidth(u, decks, s, 11)), decks, s, false, &h)) app.setDeckCount(app.deckCount == 4 ? 2 : 4);
  u.tip(h, tr("toggle_deckcount"));

  requestsButton(app, row);

  recordButton(app, row);

  // Outlined when it is open, lit when it plays.
  ButtonStyle studio = s;
  if (app.studioOpen) {
    studio.text = theme::kWhite;
    studio.border = studio.hoverBorder = theme::kAccent;
  }
  studio.onText = rgb(0x0b0d12);
  const bool playing = app.studioEditor && app.studioEditor->playing();
  if (button(u, makeId("studio"), row.add(buttonWidth(u, "STUDIO", s, 11)), "STUDIO", studio, playing, &h)) app.openStudio(!app.studioOpen);
  u.tip(h, tr("studio_btn_title"));

  row.separator();
  const std::string device = app.controllers ? app.controllers->midi().device() : std::string();
  if (lightBox(app, row, "controller", device.empty() ? tr("no_controller") : std::string_view(device), !device.empty())) app.showSettings();

  // From the right: help, settings, gamepads.
  Row end{app, r};
  ButtonStyle glyph = s;
  glyph.font = ui(12, 700);
  end.x = r.right() - kItem;
  if (button(u, makeId("help"), end.add(kItem), "?", glyph, false, &h)) app.showHelp();
  u.tip(h, tr("app_help_title"));
  end.x = r.right() - 2 * kItem - 10;
  const Rect gear = end.add(kItem);
  if (button(u, makeId("settings"), gear, "", glyph, false, &h)) app.showSettings();
  d.icon(gear, 0xE713, 13, h.hover ? theme::kWhite : theme::kDim);
  u.tip(h, tr("settings"));
  const size_t count = app.controllers ? app.controllers->gamepadEndpoints().size() : 0;
  const std::string pads = count == 0 ? std::string(tr("no_gamepad")) : count == 1 ? app.controllers->gamepadEndpoints()[0].name : tr("gamepad_count_many", {{"n", count}});
  end.x = gear.x - 10 - lightWidth(u, pads);
  if (end.x > row.x && lightBox(app, end, "gamepad", pads, count > 0)) app.showHelp();
}

}  // namespace omapp
