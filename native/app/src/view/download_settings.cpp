// Downloads and YouTube sign-in in the settings page.
#include "cloud/downloads.h"
#include "ui/theme.h"
#include "view/app.h"

#include <algorithm>
#include <string>

namespace omapp {

float downloadSettingsHeight(App& app) {
  return app.downloads && !app.downloads->account().state().browserId.empty() ? 94.0f : 62.0f;
}

void downloadSettings(App& app, Ui& u, const Rect& r) {
  if (!app.downloads) return;
  Downloads& downloads = *app.downloads;
  YtAccount& account = downloads.account();
  const auto& state = account.state();
  Rect area = r;

  // ---- program ----
  Rect line = area.cutTop(28, 6);
  const auto install = tr("ytdlp_install_btn");
  ButtonStyle style;
  const bool installing = downloads.installing();
  if (installing) style.opacity = 0.4f;
  if (button(u, makeId("set yt install"), line.cutRight(buttonWidth(u, install), 12), install, style) && !installing) downloads.install();
  const std::string status = downloads.status();
  u.d.text(line, status, ui(12), theme::kDim);
  if (u.d.width(status, ui(12)) > line.w) u.tip(u.hit(makeId("set yt status"), line), status);

  // ---- account ----
  line = area.cutTop(28, 6);
  Hit h;
  if (state.hasData || state.signedIn) {
    const auto out = tr("yt_logout_btn");
    if (button(u, makeId("set yt logout"), line.cutRight(buttonWidth(u, out), 8), out, {}, false, &h)) account.logout();
    u.tip(h, tr("yt_logout_title"));
  }
  const auto login = tr("yt_login_btn");
  ButtonStyle signIn;
  if (!state.ready) signIn.opacity = 0.4f;
  if (button(u, makeId("set yt login"), line.cutRight(buttonWidth(u, login), 12), login, signIn, state.signingIn, &h) && state.ready) {
    account.login();
  }
  u.tip(h, tr("yt_login_title"));
  std::string info;
  if (!state.ready) info = "…";
  else if (state.signedIn) info = tr("yt_account_on");
  else if (state.hasData) info = tr("yt_account_stale");
  else if (!state.browserId.empty() && state.browserConsent == 1) info = tr("yt_account_browser", {{"browser", state.browserName}});
  else info = tr("yt_account_off");
  const auto label = tr("yt_account_label");
  const float width = std::min(u.d.width(label, ui(12)), line.w * 0.55f);
  u.d.text(line.cutLeft(width, 10), label, ui(12), theme::kDim);
  u.d.text(line, info, ui(12), state.hasData && !state.signedIn ? rgb(0xff8a5c) : theme::kDim);
  if (u.d.width(info, ui(12)) > line.w) u.tip(u.hit(makeId("set yt account"), line), info);

  // ---- default browser ----
  if (state.browserId.empty() || !state.ready) return;
  line = area.cutTop(24);
  bool allowed = state.browserConsent == 1;
  bool changed = toggle(u, makeId("set yt browser"), line.cutLeft(34, 10).centered(34, 18), allowed);
  const std::string caption = tr("yt_browser_cookies_label", {{"browser", state.browserName}});
  line.w = std::min(line.w, u.d.width(caption, ui(12)));
  const Hit hit = u.hit(makeId("set yt browser label"), line);
  if (hit.hover) u.setCursor(Cursor::Hand);
  if (hit.clicked) {
    allowed = !allowed;
    changed = true;
  }
  u.d.text(line, caption, ui(12), theme::kText);
  if (!changed) return;
  if (allowed) account.askBrowser({}, {});
  else account.disableBrowser();
}

}  // namespace omapp
