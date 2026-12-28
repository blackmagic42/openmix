// SoundCloud accounts in the settings page.
#include "cloud/soundcloud.h"

#include <algorithm>
#include <string>

#include "ui/theme.h"
#include "view/app.h"

namespace omapp {

float soundCloudSettingsHeight(App& app) {
  if (!app.soundCloud) return 0;
  return 32.0f * static_cast<float>(app.soundCloud->accounts().size() + 1);
}

void soundCloudSettings(App& app, Ui& u, const Rect& r) {
  if (!app.soundCloud) return;
  SoundCloud& cloud = *app.soundCloud;
  const auto accounts = cloud.accounts();
  const auto expired = std::find_if(accounts.begin(), accounts.end(), [](const SoundCloud::Account& item) { return item.expired; });
  Rect area = r;
  Rect first = area.cutTop(28, 4);
  std::string action(tr(accounts.empty() ? "login" : "sc_add_account"));
  if (expired != accounts.end()) {
    const auto name = expired->name.empty() ? std::string(tr("sc_reconnect_account_fallback")) : expired->name;
    action = tr("sc_reconnect_account", {{"name", name}});
  }
  if (cloud.signingIn()) action = std::string(tr("sc_connecting"));
  const float width = std::min(buttonWidth(u, action), first.w * 0.65f);
  Hit login;
  if (button(u, makeId("set sc login"), first.cutRight(width, 10), action, {}, cloud.signingIn(), &login)) cloud.signIn();
  u.tip(login, action);
  u.d.text(first, tr("sc_accounts_title"), ui(12, 600), theme::kText);

  for (size_t i = 0; i < accounts.size(); ++i) {
    const auto& account = accounts[i];
    const Id item = makeId(account.id);
    Rect line = area.cutTop(28, 4);
    const auto name = account.name.empty() ? tr("sc_account_default_name", {{"n", i + 1}}) : account.name;
    const auto remove = tr("remove_account_label", {{"name", name}});
    Hit forget;
    if (button(u, makeId("set sc remove", item), line.cutRight(30, 6), "×", {}, false, &forget)) {
      cloud.signOut(account.id);
      return;
    }
    u.tip(forget, remove);
    const auto owner = tr("sc_owner_menu");
    const float ownerWidth = std::min(buttonWidth(u, owner), line.w * 0.48f);
    Hit choose;
    if (button(u, makeId("set sc owner", item), line.cutRight(ownerWidth, 10), owner, {}, account.owner, &choose) && !account.owner) {
      cloud.setOwner(account.id);
    }
    u.tip(choose, account.owner ? tr("sc_owner_set", {{"name", name}}) : std::string(owner));
    std::string label = name;
    if (account.expired) label += tr("sc_account_reconnect_suffix");
    const Hit entry = u.hit(makeId("set sc account", item), line);
    u.d.text(line, label, ui(12), account.expired ? rgb(0xff8a5c) : theme::kDim);
    u.tip(entry, label);
    if (entry.clicked && account.expired) cloud.signIn();
  }
}

}  // namespace omapp
