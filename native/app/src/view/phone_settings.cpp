// Phone address and network choice in the settings page.
#include <algorithm>
#include <string>
#include <vector>

#include "phone/phone.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

float phoneSettingsHeight(App& app) {
  return app.phone && app.phone->info().candidates.size() > 1 ? 62.0f : 32.0f;
}

void phoneSettings(App& app, Ui& u, Rect r) {
  if (!app.phone) return;
  Phone& phone = *app.phone;
  const Phone::Info info = phone.info();
  Rect line = r.cutTop(28);
  const std::string action = std::string(tr(info.ok ? "remote_refresh" : "remote_retry"));
  Hit refresh;
  if (button(u, makeId("set remote"), line.cutRight(buttonWidth(u, action), 12), action, {}, false, &refresh)) phone.retry();
  const std::string address = info.ok ? tr("remote_url_label", {{"url", info.url}}) : info.error == "EADDRINUSE"
                                                                                         ? std::string(tr("remote_err_inuse"))
                                                                                         : tr("remote_err_other", {{"code", info.error.empty() ? "?" : info.error}});
  const Hit hit = u.hit(makeId("remote address"), line);
  u.d.text(line, address, ui(12), info.ok ? theme::kDim : rgb(0xff8a5c));
  u.tip(hit, tr("remote_hint"));
  if (info.candidates.size() <= 1) return;

  std::vector<std::string> networks{tr("remote_net_auto", {{"name", info.candidates.front().name}})};
  for (const Phone::Network& network : info.candidates) networks.push_back(network.name + " — " + network.address);
  int selected = 0;
  for (size_t i = 0; i < info.candidates.size(); i++) {
    if (info.candidates[i].name == info.iface) selected = static_cast<int>(i) + 1;
  }
  Rect choice = r.cutTop(28, 4);
  const Hit box = u.hit(makeId("remote network area"), choice);
  select(u, makeId("set remote network"), choice.cutLeft(std::min(420.0f, choice.w)), networks, selected, [&](int i) {
    phone.selectNetwork(i == 0 ? std::string() : info.candidates[static_cast<size_t>(i - 1)].name);
  });
  u.tip(box, tr("remote_net_title"));
}

}  // namespace omapp
