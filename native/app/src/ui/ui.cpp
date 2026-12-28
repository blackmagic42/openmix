#include "ui/ui.h"

#include <algorithm>
#include <cmath>

#include "ui/theme.h"

namespace omapp {

void Ui::resize(float w, float h, float scale) {
  screen = {0, 0, w, h};
  d.textEngine().setScale(scale);
  d.reset(scale, static_cast<int>(std::lround(w * scale)), static_cast<int>(std::lround(h * scale)));
}

void Ui::pass(const Event* e, const Walk& walk) {
  e_ = e;
  used_ = false;
  hotNext_ = wheelNext_ = dropNext_ = 0;
  hotLayer_ = wheelLayer_ = dropLayer_ = -1;
  activeSeen_ = rightSeen_ = focusSeen_ = false;
  cursorNext_ = Cursor::Arrow;
  tip_.clear();
  double_ = false;
  if (e && e->type == Event::Press && e->button == 0) {
    active_ = hot_;
    pressX_ = lastX_ = mx;
    pressY_ = lastY_ = my;
    moved_ = false;
    double_ = hot_ && clickId_ == hot_ && now - clickAt_ < 0.5 && std::fabs(mx - clickX_) < 4 && std::fabs(my - clickY_) < 4;
    clickId_ = double_ ? 0 : hot_;
    clickAt_ = now;
    clickX_ = mx;
    clickY_ = my;
    if (focus_ != hot_) focus_ = 0;
  }
  if (e && e->type == Event::Press && e->button == 1) rightActive_ = hot_;
  if (e && (e->type == Event::Press || e->type == Event::KeyDown || e->type == Event::Wheel)) tipSince_ = 1e18;
  if (active_ && !moved_) moved_ = std::fabs(mx - pressX_) >= 3 || std::fabs(my - pressY_) >= 3;

  d.reset(d.scale(), d.widthPx(), d.heightPx());
  if (places) places->clear();
  walk();

  lastX_ = mx;
  lastY_ = my;
  if (hot_ != hotNext_) {
    tipSince_ = now;
    hot_ = hotNext_;
  }
  wheelHot_ = wheelNext_;
  dropHot_ = dropNext_;
  if (e && e->type == Event::Release && e->button == 0) {
    active_ = 0;
    if (!externalDrag_) dragging_ = false;
  }
  if (e && e->type == Event::Drop) dragging_ = externalDrag_ = false;
  if (e && e->type == Event::Release && e->button == 1) rightActive_ = 0;
  if (active_ && !activeSeen_) active_ = 0;  // its widget is not there any more
  if (rightActive_ && !rightSeen_) rightActive_ = 0;
  if (focus_ && !focusSeen_) focus_ = 0;
  cursor_ = dragging_ ? (canDrop() ? Cursor::Arrow : Cursor::No) : cursorNext_;
  e_ = nullptr;
}

bool Ui::event(const Event& e, const Walk& walk, double t) {
  dt = 0;
  now = t;
  // Nothing moved since the last pass, or the mouse did: who is under it now?
  if (e.type == Event::Press || e.type == Event::Release || e.type == Event::Wheel || e.type == Event::Drop) pass(nullptr, walk);
  pass(&e, walk);
  return used_;
}

void Ui::picture(const Walk& walk, double t) {
  dt = std::clamp(static_cast<float>(t - pictured_), 0.0f, 0.25f);
  now = pictured_ = t;
  pass(nullptr, walk);
}

Hit Ui::hit(Id id, const Rect& r) {
  if (places) places->emplace_back(id, r);
  if (d.layer() >= hotLayer_ && intersect(r, d.clip()).contains(mx, my)) {
    hotNext_ = id;
    hotLayer_ = d.layer();
  }
  Hit h;
  h.held = active_ == id;
  h.hover = hot_ == id && (active_ == 0 || h.held) && !dragging_;
  if (h.held) {
    activeSeen_ = true;
    h.dx = mx - lastX_;
    h.dy = my - lastY_;
    h.moved = moved_;
  }
  h.rightHeld = rightActive_ == id;
  if (h.rightHeld) rightSeen_ = true;
  if (e_ && !used_) {
    if (e_->type == Event::Press && e_->button == 0 && h.held) {
      h.pressed = true;
      h.doubleClicked = double_;
    } else if (e_->type == Event::Press && e_->button == 1 && hot_ == id) {
      h.rightClicked = true;
    } else if (e_->type == Event::Release && e_->button == 0 && h.held) {
      h.released = true;
      h.clicked = hot_ == id && !dragging_;
    }
  }
  return h;
}

float Ui::wheel(Id id, const Rect& r, float* sideways) {
  if (places) places->emplace_back(makeId("wheel", id), r);
  if (d.layer() >= wheelLayer_ && intersect(r, d.clip()).contains(mx, my)) {
    wheelNext_ = id;
    wheelLayer_ = d.layer();
  }
  if (!e_ || used_ || e_->type != Event::Wheel || wheelHot_ != id) return 0;
  used_ = true;
  if (sideways) *sideways = e_->sideways;
  return e_->wheel;
}

void Ui::tip(const Hit& h, std::string_view text) {
  if (h.hover && !h.held) tip_ = text;
}

float Ui::ease(Id id, float target, float seconds) {
  const auto [it, fresh] = eased_.try_emplace(id, target);
  float& v = it->second;
  if (fresh || seconds <= 0) v = target;
  v += (target - v) * (1 - std::exp(-3 * dt / std::max(seconds, 1e-3f)));
  if (std::fabs(target - v) < 1e-3f) v = target;
  return v;
}

void Ui::setFocus(Id id, bool selectAll) {
  focus_ = id;
  focusSeen_ = true;
  edit = {};
  edit.since = now;
  edit.selectAll = selectAll;
}

// ---- drag and drop --------------------------------------------------------------

void Ui::beginDrag(DragData data) {
  if (dragging_) return;
  drag_ = std::move(data);
  dragging_ = true;
}

DropHit Ui::drop(Id id, const Rect& r, unsigned kinds) {
  if (places) places->emplace_back(makeId("drop", id), r);
  if (!dragging_ || !(drag_.kind & kinds)) return {};
  if (d.layer() >= dropLayer_ && intersect(r, d.clip()).contains(mx, my)) {
    dropNext_ = id;
    dropLayer_ = d.layer();
  }
  DropHit h;
  h.data = &drag_;
  h.over = dropHot_ == id;
  h.dropped = h.over && e_ && (externalDrag_ ? e_->type == Event::Drop : e_->type == Event::Release && e_->button == 0);
  return h;
}

// ---- menus and dialogs ------------------------------------------------------------

void Ui::menu(float x, float y, std::vector<MenuItem> items, float minWidth) {
  Menu m;
  m.x = x;
  m.y = y;
  m.w = minWidth;
  m.avoid = {x, y, 0, 0};
  m.items = std::move(items);
  for (const MenuItem& i : m.items) m.w = std::max(m.w, d.width(i.label, ui(12)) + (i.hint.empty() ? 0 : d.width(i.hint, ui(11)) + 16) + 40);
  menus_ = {std::move(m)};
}

void Ui::dropdown(Id owner, const Rect& box, std::vector<std::string> items, int selected, std::function<void(int)> chosen) {
  Menu m;
  m.owner = owner;
  m.x = box.x;
  m.y = box.bottom() + 2;
  m.avoid = box;
  m.w = box.w;
  m.list = true;
  m.selected = selected;
  for (size_t i = 0; i < items.size(); i++) {
    MenuItem it;
    it.label = std::move(items[i]);
    it.checked = static_cast<int>(i) == selected;
    it.run = [chosen, i] { chosen(static_cast<int>(i)); };
    m.w = std::max(m.w, d.width(it.label, ui(11.5f)) + 24);
    m.items.push_back(std::move(it));
  }
  menus_ = {std::move(m)};
}

int Ui::dialog(std::function<void(Ui&)> draw, std::function<void()> cancel) {
  closeMenus();
  focus_ = 0;
  dialogs_.push_back({++dialogIds_, std::move(draw), std::move(cancel)});
  return dialogIds_;
}

bool Ui::dialogOpen(int id) const {
  return std::any_of(dialogs_.begin(), dialogs_.end(), [id](const Dialog& d) { return d.id == id; });
}

void Ui::closeDialog() {
  if (!dialogs_.empty()) dialogs_.pop_back();
  focus_ = 0;
}

void Ui::overlays() {
  d.setLayer(kLayerPopup);
  for (size_t i = 0; i < dialogs_.size(); i++) {
    const int id = dialogs_[i].id;
    block(makeId("dialog", static_cast<uint64_t>(id)), screen);
    wheel(makeId("dialog-wheel", static_cast<uint64_t>(id)), screen);
    const auto draw = dialogs_[i].draw;  // it may close itself
    draw(*this);
    if (i + 1 == dialogs_.size() && dialogs_[i].id == id && menus_.empty() && keyPressed(key::Escape)) {
      const auto cancel = dialogs_[i].cancel;
      closeDialog();
      if (cancel) cancel();
    }
  }
  if (!menus_.empty()) drawMenu();
  d.setLayer(kLayerTip);
  drawDrag();
  drawTip();
  d.setLayer(kLayerMain);
}

void Ui::drawMenu() {
  Menu& m = menus_.back();
  const float rowH = m.list ? 24.0f : 30.0f, sepH = 9, pad = m.list ? 0.0f : 4.0f;
  float h = pad * 2;
  for (const MenuItem& i : m.items) h += i.label.empty() ? sepH : rowH;
  const float maxH = screen.h - 16;
  const float shown = std::min(h, maxH);
  Rect r{std::clamp(m.x, 4.0f, std::max(4.0f, screen.w - m.w - 4)), m.y, m.w, shown};
  if (r.bottom() > screen.h - 4) {
    // Above what opened it when there is more room there.
    const float above = m.avoid.y - 2 - shown;
    r.y = above >= 4 ? above : std::max(4.0f, screen.h - 4 - shown);
  }
  if (m.fresh) {
    m.fresh = false;
    if (m.list && m.selected >= 0 && h > maxH) m.scroll = std::clamp(m.selected * rowH - shown / 2, 0.0f, h - shown);
  }

  const Id blocker = makeId("menu-blocker");
  const Hit outside = hit(blocker, screen);
  if (outside.pressed || outside.rightClicked) {
    use();
    menus_.clear();
    return;
  }
  if (keyPressed(key::Escape)) {
    menus_.clear();
    return;
  }
  const int n = static_cast<int>(m.items.size());
  auto step = [&](int dir) {
    int i = m.selected;
    for (int k = 0; k < n; k++) {
      i = (i + dir + n) % n;
      if (!m.items[static_cast<size_t>(i)].label.empty() && !m.items[static_cast<size_t>(i)].disabled) break;
    }
    m.selected = i;
  };
  if (keyPressed(key::Down)) step(1);
  if (keyPressed(key::Up)) step(m.selected < 0 ? 0 : -1);
  int run = keyPressed(key::Enter) ? m.selected : -1;

  d.shadow(r, rgba(0, 0.55f), 34, 0, 10);
  d.box(r, m.list ? theme::kPanel2 : rgba(0x141822, 0.98f), theme::kBorder2);
  block(makeId("menu-body"), r);
  if (h > shown) m.scroll = std::clamp(m.scroll - wheel(makeId("menu-wheel"), r) * rowH * 2, 0.0f, h - shown);
  d.pushClip(r.inset(1));
  float y = r.y + pad - m.scroll;
  for (int i = 0; i < n; i++) {
    const MenuItem& it = m.items[static_cast<size_t>(i)];
    if (it.label.empty()) {
      d.box({r.x + 8, y + 4, r.w - 16, 1}, theme::kBorder);
      y += sepH;
      continue;
    }
    const Rect row{r.x + 1, y, r.w - 2, rowH};
    y += rowH;
    const Hit k = hit(makeId("menu-item", static_cast<uint64_t>(i)), row);
    if (k.hover && !it.disabled && !m.list) m.selected = -1;
    const bool lit = !it.disabled && (k.hover || (!m.list && m.selected == i));
    if (lit) d.box(row, theme::kHoverBlue);
    else if (m.list && m.selected == i) d.box(row, theme::kSelect);
    Rect in = row.inset(m.list ? 9.0f : 12.0f, 0);
    if (it.color.visible()) {
      d.disc({in.x + 4, in.cy()}, 4, it.color);
      in.cutLeft(8, 8);
    }
    if (it.checked && !m.list) d.icon(in.cutRight(14), 0xE73E, 11, theme::kAccent);
    if (!it.hint.empty()) d.text(in, it.hint, ui(11), theme::kDim, Align::Right);
    d.text(in, it.label, ui(m.list ? 11.5f : 12.0f), it.disabled ? theme::kFaint : lit ? theme::kWhite : theme::kText);
    if (k.clicked && !it.disabled) run = i;
  }
  d.popClip();
  if (run >= 0) {
    const auto action = m.items[static_cast<size_t>(run)].run;
    use();
    menus_.clear();
    if (action) action();
  }
}

void Ui::drawTip() {
  if (tip_.empty() || active_ || dragging_ || !menus_.empty() || now - tipSince_ < 0.5) return;
  const Font f = ui(11.5f);
  const std::vector<std::string> lines = wrapText(d, tip_, f, 360);
  float w = 0;
  for (const std::string& s : lines) w = std::max(w, d.width(s, f));
  const float lineH = 16;
  Rect r{mx + 10, my + 20, w + 18, static_cast<float>(lines.size()) * lineH + 10};
  if (r.right() > screen.w - 4) r.x = std::max(4.0f, screen.w - 4 - r.w);
  if (r.bottom() > screen.h - 4) r.y = std::max(4.0f, my - 8 - r.h);
  d.shadow(r, rgba(0, 0.5f), 12, 0, 3);
  d.box(r, theme::kPanel3, theme::kBorder2);
  float y = r.y + 5;
  for (const std::string& s : lines) {
    d.text({r.x + 9, y, w + 2, lineH}, s, f, theme::kText, Align::Left, false);
    y += lineH;
  }
}

void Ui::drawDrag() {
  if (!dragging_ || externalDrag_ || drag_.label.empty()) return;
  const Font f = ui(12, 600);
  const float w = std::min(320.0f, d.width(drag_.label, f) + 20);
  const Rect r{std::min(mx + 14, screen.w - w - 4), my + 12, w, 26};
  d.shadow(r, rgba(0, 0.5f), 12, 0, 3);
  d.box(r, theme::kPanel3, canDrop() ? theme::kAccent : theme::kBorder2);
  d.text(r.inset(10, 0), drag_.label, f, theme::kText);
}

std::vector<std::pair<Rect, Rect>> twins(Ui::Places places) {
  std::stable_sort(places.begin(), places.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<std::pair<Rect, Rect>> out;
  for (size_t i = 1; i < places.size(); i++) {
    const auto& [id, a] = places[i - 1];
    const auto& [next, b] = places[i];
    if (id == next && (a.x != b.x || a.y != b.y || a.w != b.w || a.h != b.h)) out.emplace_back(a, b);
  }
  return out;
}

std::vector<std::string> wrapText(DrawList& d, std::string_view text, const Font& f, float width) {
  std::vector<std::string> out;
  const float space = d.width("a a", f) - 2 * d.width("a", f);
  size_t at = 0;
  while (at <= text.size()) {
    const size_t nl = std::min(text.find('\n', at), text.size());
    std::string line;
    float w = 0;
    for (size_t p = at; p < nl;) {
      const size_t e = std::min(text.find(' ', p), nl);
      const std::string_view word = text.substr(p, e - p);
      const float ww = d.width(word, f);
      if (!line.empty() && w + space + ww > width) {
        out.push_back(std::move(line));
        line.clear();
        w = 0;
      }
      if (!line.empty()) {
        line += ' ';
        w += space;
      }
      line += word;
      w += ww;
      p = e + 1;
    }
    out.push_back(std::move(line));
    at = nl + 1;
  }
  return out;
}

}  // namespace omapp
