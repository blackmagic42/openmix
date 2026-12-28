// Audience requests, above the mix and below the dialogs.
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "phone/phone.h"
#include "phone/qr.h"
#include "sys/sys.h"
#include "ui/theme.h"
#include "view/app.h"

namespace omapp {
namespace {

std::string remoteError(const std::string& code) {
  return code == "EADDRINUSE" ? std::string(tr("remote_err_inuse")) : tr("remote_err_other", {{"code", code.empty() ? "?" : code}});
}

void qrBoxes(DrawList& d, const Rect& box, const QrCode& qr) {
  d.box(box, rgb(0xffffff), 6);
  const float room = box.w - 10;
  const float modules = static_cast<float>(qr.size + 2);  // one module of quiet zone, as the original page
  const float scale = std::floor(room / modules);
  if (scale < 1) return;
  const float side = scale * static_cast<float>(qr.size);
  const float x0 = std::round(box.x + 5 + (room - side) / 2), y0 = std::round(box.y + 5 + (room - side) / 2);
  for (int y = 0; y < qr.size; y++) {
    for (int x = 0; x < qr.size; x++) {
      if (qr.dark(x, y)) d.box({x0 + static_cast<float>(x) * scale, y0 + static_cast<float>(y) * scale, scale, scale}, rgb(0x0a0b0e));
    }
  }
}

void section(DrawList& d, Rect& line, std::string_view text) {
  d.text(line.cutTop(24, 2), upper(text), ui(9, 900, 1.6f), rgb(0x5d6780));
}

}  // namespace

void requestsPanel(App& app) {
  if (!app.phone || !app.phone->panelOpen()) return;
  Phone& phone = *app.phone;
  Ui& u = app.ui;
  DrawList& d = u.d;
  if (u.keyPressed(key::Escape)) {
    phone.closePanel();
    return;
  }
  const int previousLayer = d.layer();
  d.setLayer(kLayerOver);
  const float width = std::min(380.0f, u.screen.w - 20), height = std::min(u.screen.h * 0.76f, u.screen.h - 54);
  const Rect panel{std::round(u.screen.right() - width - 10), 44, width, height};
  d.shadow(panel, rgba(0x000000, 0.85f), 40, 0, 20, 0, 10);
  d.box(panel, rgb(0x101318), rgb(0x2a3140), 10);
  u.block(makeId("requests panel"), panel);

  Rect view = panel.inset(10, 10);
  static float content = 0;
  const float top = view.y - scrollArea(u, makeId("requests scroll"), view, content, phone.panelScroll());
  float y = top;
  d.pushClip(view);
  const auto cut = [&](float h, float gap = 0) {
    Rect out{view.x, y, view.w - 8, h};
    y += h + gap;
    return out;
  };

  Rect head = cut(28, 4);
  ButtonStyle small;
  small.font = ui(10, 700);
  if (button(u, makeId("requests close"), head.cutRight(24, 6), "✕", small)) phone.closePanel();
  if (button(u, makeId("requests clear"), head.cutRight(buttonWidth(u, tr("guest_clear_label"), small, 8)), tr("guest_clear_label"), small)) phone.clear();
  d.text(head, upper(tr("guest_panel_title")), ui(10, 900, 0.5f), rgb(0xffd24a));
  d.box(cut(1, 8), rgb(0x232a3a));

  const Phone::Info info = phone.info();
  const std::string guestUrl = info.ok ? info.url + "/guest" : std::string();
  if (info.ok) {
    Rect link = cut(26, 6);
    const Hit hit = u.hit(makeId("guest url"), link);
    d.box(link, hit.hover ? rgb(0x101a24) : rgb(0x0e1219), hit.hover ? theme::kAccent : rgb(0x24405a), 6);
    d.text(link.inset(9, 0), "🔗 " + guestUrl, mono(10.5f), hit.hover ? rgb(0xa5e4ff) : rgb(0x58cbff));
    u.tip(hit, tr("guest_link_title"));
    if (hit.hover) u.setCursor(Cursor::Hand);
    if (hit.clicked) {
      sys::openUrl(guestUrl);
      app.flash(tr("guest_page_opened", {{"url", guestUrl}}));
    }
    if (hit.rightClicked) {
      sys::setClipboardText(guestUrl);
      app.flash(std::string(tr("guest_link_copied")));
    }
    if (info.candidates.size() > 1) {
      std::vector<std::string> networks{tr("remote_net_auto", {{"name", info.candidates.front().name}})};
      for (const Phone::Network& network : info.candidates) networks.push_back(network.name + " — " + network.address);
      int selected = 0;
      for (size_t i = 0; i < info.candidates.size(); i++) {
        if (info.candidates[i].name == info.iface) selected = static_cast<int>(i) + 1;
      }
      select(u, makeId("guest network"), cut(26, 8), networks, selected, [&](int choice) {
        phone.selectNetwork(choice == 0 ? std::string() : info.candidates[static_cast<size_t>(choice - 1)].name);
      });
    }
  }

  if (!info.ok) {
    Rect card = cut(82, 9);
    d.box(card, rgb(0x1a1216), rgb(0x6b2630), 8);
    Rect retry = card.inset(11);
    const Rect buttonBox = retry.cutRight(buttonWidth(u, tr("remote_retry"), small, 8));
    if (button(u, makeId("requests retry"), buttonBox, tr("remote_retry"), small)) phone.retry();
    const std::vector<std::string> lines = wrapText(d, remoteError(info.error), ui(11.5f), retry.w);
    for (size_t i = 0; i < lines.size() && i < 3; i++) d.text(retry.cutTop(18), lines[i], ui(11.5f), rgb(0xff8a5c));
  } else if (const auto qr = qrEncode(guestUrl)) {
    Rect card = cut(118, 9);
    d.box(card, rgb(0x0e1219), rgb(0x232a3a), 8);
    qrBoxes(d, {card.x + 11, card.y + 11, 96, 96}, *qr);
    const std::vector<std::string> lines = wrapText(d, tr("guest_scan_prompt"), ui(12, 600), card.w - 142);
    Rect text{card.x + 120, card.y + 11, card.w - 131, 96};
    const float start = std::max(0.0f, (text.h - static_cast<float>(lines.size()) * 19) / 2);
    text.cutTop(start);
    for (const std::string& line : lines) d.text(text.cutTop(19), line, ui(12, 600), theme::kDim);
  }

  const GuestSnapshot snapshot = phone.snapshot();
  if (snapshot.votes.empty() && snapshot.msgs.empty()) {
    Rect empty = cut(68, 4);
    const std::vector<std::string> lines = wrapText(d, tr("guest_no_requests_yet"), ui(11.5f), empty.w - 12);
    for (const std::string& line : lines) d.text(empty.cutTop(20), line, ui(11.5f), rgb(0x7d879e), Align::Center);
  }
  if (!snapshot.votes.empty()) {
    Rect title = cut(0);
    section(d, title, tr("guest_requests_section", {{"n", snapshot.votes.size()}}));
    y = title.y;
  }
  for (const GuestVote& vote : snapshot.votes) {
    Rect row = cut(44, 2);
    const Hit hit = u.hit(makeId("request", makeId(vote.name)), row);
    const std::string failure = phone.requestError(vote.name);
    d.box(row, !failure.empty() ? rgb(0x1a1216) : hit.hover ? rgb(0x1a1f29) : Color{},
          !failure.empty() ? rgb(0x6b2630) : hit.hover ? rgb(0x2c3444) : Color{}, 6);
    Rect inside = row.inset(7, 7);
    Rect count = inside.cutLeft(38, 9);
    d.box({count.x, count.y + 2, count.w, 26}, rgb(0xf0b62b), 5);
    d.text({count.x, count.y + 2, count.w, 26}, std::to_string(vote.votes) + " ▲", ui(11, 900), theme::kDark, Align::Center);
    const TrackPtr mine = phone.ownTrack(vote.name);
    const std::string art = mine ? mine->artwork : vote.art;
    float uv[4];
    if (!art.empty() && Requests::artworkLink(art) && phone.artwork && phone.artwork(art, uv)) {
      const Rect picture = inside.cutLeft(28, 9);
      d.image(picture, uv, 4);
    }
    if ((mine && mine->kind == Track::Kind::SoundCloud) || (!mine && !vote.url.empty())) {
      const Rect sc = inside.cutRight(22, 7);
      d.box({sc.x, sc.y + 4, sc.w, 20}, theme::kSoundCloud, 2);
      d.text({sc.x, sc.y + 4, sc.w, 20}, "SC", ui(8, 900, 0.5f), theme::kWhite, Align::Center);
    }
    const double bpm = mine ? app.library.bpmOf(*mine) : vote.bpm;
    if (bpm > 0) d.text(inside.cutRight(48, 7), fixed(std::round(bpm * 10) / 10, 1), ui(10.5f, 800), theme::kAccent, Align::Right);
    if (!failure.empty()) d.text(inside.cutRight(18, 5), "⚠", ui(12), rgb(0xff8a5c), Align::Center);
    d.text(inside, vote.name, ui(12, 500), theme::kText);
    u.tip(hit, failure.empty() ? std::string_view(tr(mine || vote.url.empty() ? "guest_click_load_title" : "guest_sc_request_title")) : std::string_view(failure));
    if (hit.hover) u.setCursor(Cursor::Hand);
    if (hit.clicked) phone.loadRequest(vote);
  }
  if (!snapshot.msgs.empty()) {
    Rect title = cut(0);
    section(d, title, tr("guest_messages_section", {{"n", snapshot.msgs.size()}}));
    y = title.y;
  }
  for (auto it = snapshot.msgs.rbegin(); it != snapshot.msgs.rend(); ++it) {
    const std::vector<std::string> lines = wrapText(d, it->msg, ui(11.5f), view.w - 34);
    Rect message = cut(std::max(32.0f, static_cast<float>(lines.size()) * 18 + 14), 3);
    d.box(message, rgb(0x12161d), 5);
    d.box({message.x, message.y, 2, message.h}, rgb(0xffd24a));
    Rect text = message.inset(9, 7);
    for (const std::string& line : lines) d.text(text.cutTop(18), line, ui(11.5f), rgb(0xb9c2d4));
  }

  content = y - top + 2;
  d.popClip();
  d.setLayer(previousLayer);
}

}  // namespace omapp
