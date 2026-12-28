#include "om_test.h"
#include "stage.h"
#include "studio/controls.h"

using namespace omapp;
using namespace omapp::studio;

namespace {
struct DialFixture {
  Stage stage;
  Grip grip;
  DialStyle style;
  double value = .5;
  int moving = 0, done = 0;
  DialFixture() {
    style.def = .25;
    stage.view = [this] {
      const Turn turn = dial(stage.u, grip, 1, {20, 20, 40, 40}, value, style);
      if (turn == Turn::Moving) ++moving;
      if (turn == Turn::Done) ++done;
    };
    stage.picture();
  }
};
}  // namespace

OM_TEST(studio_controls_dial_drag_stops_at_max) {
  DialFixture f;
  f.stage.drag(40, 40, 40, -500);
  OM_CHECK(f.value > .5);
  OM_CHECK(f.value <= f.style.max);
  OM_CHECK_NEAR(f.value, f.style.max, .0001);
  OM_CHECK(f.moving > 0);
  OM_CHECK(f.done == 1);
  f.stage.picture();
  OM_CHECK(f.done == 1);
}

OM_TEST(studio_controls_dial_double_click_and_wheel) {
  DialFixture f;
  f.stage.doubleClick(40, 40);
  OM_CHECK(f.value == f.style.def);
  const double before = f.value;
  f.stage.wheel(40, 40, 1);
  OM_CHECK(f.value > before);
}

OM_TEST(studio_controls_number_typing_enter_and_escape) {
  Stage stage;
  Grip grip;
  NumberStyle style;
  double value = 64;
  int done = 0;
  style.max = 255;
  stage.view = [&] {
    if (number(stage.u, grip, 1, {20, 20, 60, 24}, value, style) == Turn::Done) ++done;
  };
  stage.picture();
  stage.doubleClick(50, 32);
  stage.type("128");
  stage.key(key::Enter);
  OM_CHECK(value == 128);
  OM_CHECK(done == 1);
  value = 64;
  stage.doubleClick(50, 32);
  stage.type("128");
  stage.key(key::Escape);
  OM_CHECK(value == 64);
  OM_CHECK(done == 1);
}

OM_TEST(studio_controls_segments_click_once) {
  Stage stage;
  const std::vector<Segment> parts(3);
  int last = -1, used = 0;
  stage.view = [&] {
    const int result = segments(stage.u, 1, {20, 20, 100, 24}, parts, -1);
    if (result >= 0) {
      last = result;
      ++used;
    }
  };
  stage.picture();
  stage.click(55, 32);
  OM_CHECK(last == 1);
  OM_CHECK(used == 1);
  stage.picture();
  stage.picture();
  OM_CHECK(used == 1);
}

OM_TEST(studio_controls_push_and_flip_click_once) {
  Stage stage;
  bool on = false;
  int pushed = 0, flipped = 0;
  stage.view = [&] {
    if (push(stage.u, 1, {20, 20, 80, 24}, Icon::None, "Go")) ++pushed;
    if (flip(stage.u, 2, {20, 60, 80, 24}, on)) ++flipped;
  };
  stage.picture();
  stage.click(60, 32);
  OM_CHECK(pushed == 1);
  stage.click(60, 32);
  OM_CHECK(pushed == 2);
  stage.click(60, 72);
  OM_CHECK(flipped == 1 && on);
  stage.click(60, 72);
  OM_CHECK(flipped == 2 && !on);
  stage.picture();
  OM_CHECK(pushed == 2 && flipped == 2);
}
