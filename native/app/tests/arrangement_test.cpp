#include "om_test.h"
#include "stage.h"
#include "studio/editor_arrangement.h"

#include <cmath>

using namespace omapp;
using namespace omapp::studio;

namespace {
struct ArrangementFixture {
  Stage stage{1000, 400};
  Desk desk;
  Arrangement arrangement;
  int changes = 0;
  bool keys = true;

  ArrangementFixture() {
    desk.project.channels.resize(1);
    desk.project.channels[0].id = "channel";
    desk.project.patterns.resize(1);
    desk.project.pattern().id = "pattern";
    desk.project.pattern().bars = 1;
    desk.changed = [this] { ++changes; };
    stage.view = [this] { arrangement.draw(stage.u, stage.u.screen, desk, keys); };
    stage.picture();
  }
  std::vector<Clip>& clips() { return desk.project.song.clips; }
  Vec2 at(double tick, int track = 0) const { return arrangement.place(tick, track); }
  void add(int track, int start, int length = kBar) {
    clips().push_back(newClip(track, "pattern", start, length));
  }
  void click(double tick, int track = 0, int button = 0) {
    const auto p = at(tick, track);
    stage.click(p.x, p.y, button);
  }
  void drag(double t0, int r0, double t1, int r1, int button = 0) {
    const auto a = at(t0, r0), b = at(t1, r1);
    stage.drag(a.x, a.y, b.x, b.y, button);
  }
};
}  // namespace

OM_TEST(arrangement_draw_and_move_clip) {
  ArrangementFixture f;
  f.desk.tool = Tool::Draw;
  f.click(2, 1);
  OM_CHECK(f.clips().size() == 1);
  OM_CHECK(f.clips()[0].start == 0 && f.clips()[0].track == 1);
  OM_CHECK(f.clips()[0].length == kBar && f.changes == 1);
  f.drag(kStep, 1, kBar + kStep, 2);
  OM_CHECK(f.clips()[0].start == kBar && f.clips()[0].track == 2);
  OM_CHECK(f.changes == 2);
}

OM_TEST(arrangement_resize_clip) {
  ArrangementFixture f;
  f.add(0, 0);
  f.drag(kBar - 1, 0, 2 * kBar - 1, 0);
  OM_CHECK(f.clips().size() == 1);
  OM_CHECK(f.clips()[0].start == 0 && f.clips()[0].length == 2 * kBar);
  OM_CHECK(f.changes == 1);
}

OM_TEST(arrangement_right_button_erases_on_its_way) {
  ArrangementFixture f;
  f.add(0, 0);
  f.add(0, kBar);
  f.add(0, 2 * kBar);
  const auto from = f.at(kStep);
  f.stage.press(from.x, from.y, 1);
  OM_CHECK(f.clips().size() == 2 && f.changes == 0);
  f.stage.move(f.at(kBar + kStep).x, from.y);
  OM_CHECK(f.clips().size() == 1);
  f.stage.move(f.at(2 * kBar + kStep).x, from.y);
  f.stage.release(1);
  OM_CHECK(f.clips().empty() && f.changes == 1);
}

OM_TEST(arrangement_select_band_and_delete) {
  ArrangementFixture f;
  f.add(0, kBar);
  f.add(0, 2 * kBar);
  f.add(0, 4 * kBar);
  f.desk.tool = Tool::Select;
  f.drag(0, 0, 3 * kBar, 0);
  OM_CHECK(f.clips()[0].selected && f.clips()[1].selected && !f.clips()[2].selected);
  OM_CHECK(f.changes == 0);
  f.stage.key(key::Delete);
  OM_CHECK(f.clips().size() == 1 && f.clips()[0].start == 4 * kBar);
  OM_CHECK(f.changes == 1);
}

OM_TEST(arrangement_wheel_scrolls_horizontally) {
  ArrangementFixture f;
  const auto p = f.at(4 * kBar);
  f.stage.u.shift = true;
  f.stage.wheel(p.x, p.y, -1);
  f.stage.u.shift = false;
  const auto shifted = f.at(4 * kBar);
  OM_CHECK(shifted.x < p.x);
  f.stage.wheel(p.x, p.y, 0, 0.5f);
  OM_CHECK_NEAR(f.at(4 * kBar).x, shifted.x - 50, 0.02);
  OM_CHECK(f.changes == 0);
}

OM_TEST(arrangement_wheel_while_dragging_clip) {
  ArrangementFixture f;
  f.add(0, 0);
  const auto p = f.at(kStep);
  f.stage.press(p.x, p.y);
  f.stage.wheel(p.x, p.y, 0, 1);
  OM_CHECK(f.clips()[0].start == 0);
  f.stage.move(p.x + 1, p.y);
  f.stage.release();
  OM_CHECK(f.clips()[0].start == 2 * kBar);
  OM_CHECK(f.changes == 1);
}
