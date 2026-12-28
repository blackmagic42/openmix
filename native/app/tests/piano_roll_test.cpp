#include "om_test.h"
#include "stage.h"
#include "studio/piano_roll.h"

#include <cmath>

using namespace omapp;
using namespace omapp::studio;

namespace {
struct RollFixture {
  Stage stage{830, 400};
  Desk desk;
  PianoRoll roll;
  int changes = 0, auditions = 0, heard = -1, located = -1, undos = 0, redos = 0;
  bool keys = true;

  RollFixture() {
    desk.project.channels.resize(2);
    desk.project.channels[0].id = "first";
    desk.project.channels[1].id = "second";
    desk.project.patterns.resize(1);
    desk.project.pattern().id = "pattern";
    desk.changed = [this] { ++changes; };
    desk.audition = [this](int pitch, int, double) { heard = pitch; ++auditions; };
    desk.locate = [this](int tick) { located = tick; };
    desk.undo = [this] { ++undos; };
    desk.redo = [this] { ++redos; };
    stage.view = [this] { roll.draw(stage.u, stage.u.screen, desk, keys); };
    stage.picture();
  }
  std::vector<Note>& notes() { return desk.project.pattern().notes; }
  Vec2 at(double tick, int pitch = 60) const { return roll.place(tick, pitch); }
  void click(double tick, int pitch = 60, int button = 0) {
    const auto p = at(tick, pitch);
    stage.click(p.x, p.y, button);
  }
  void drag(double t0, int p0, double t1, int p1, int button = 0) {
    const auto a = at(t0, p0), b = at(t1, p1);
    stage.drag(a.x, a.y, b.x, b.y, button);
  }
  void ctrl(int keyCode) {
    stage.u.ctrl = true;
    OM_CHECK(stage.key(keyCode));
    stage.u.ctrl = false;
  }
};
}  // namespace

OM_TEST(piano_roll_draw_move_resize_slice_and_erase) {
  RollFixture f;
  f.click(29);
  OM_CHECK(f.notes().size() == 1);
  OM_CHECK(f.notes()[0].tick == kStep && f.notes()[0].length == kStep);
  OM_CHECK(f.notes()[0].selected && f.heard == 60 && f.changes == 1);
  f.drag(29, 60, 77, 63);
  OM_CHECK(f.notes()[0].tick == 72 && f.notes()[0].pitch == 63);
  OM_CHECK(f.changes == 2 && f.heard == 63);
  f.drag(94, 63, 142, 63);
  OM_CHECK(f.notes()[0].length == 72 && f.changes == 3);
  f.desk.tool = Tool::Slice;
  f.click(97, 63);
  OM_CHECK(f.notes().size() == 2 && f.changes == 4);
  OM_CHECK(f.notes()[0].length == 24 && f.notes()[1].tick == 96 && f.notes()[1].length == 48);
  f.click(100, 63, 1);
  OM_CHECK(f.notes().size() == 1 && f.changes == 5);
  f.desk.tool = Tool::Delete;
  f.click(75, 63);
  OM_CHECK(f.notes().empty() && f.changes == 6);
}

OM_TEST(piano_roll_right_button_erases_on_its_way) {
  RollFixture f;
  f.notes() = {{0, 0, 24, 60, 90}, {0, 24, 24, 60, 90}, {0, 48, 24, 60, 90}, {0, 72, 24, 64, 90}};
  const auto from = f.at(2);
  f.stage.press(from.x, from.y, 1);
  OM_CHECK(f.notes().size() == 3);  // as soon as it goes down
  f.stage.move(f.at(30).x, from.y);
  OM_CHECK(f.notes().size() == 2 && f.changes == 0);
  f.stage.move(f.at(60).x, from.y);
  f.stage.release(1);
  OM_CHECK(f.notes().size() == 1 && f.notes()[0].pitch == 64);
  OM_CHECK(f.changes == 1 && f.auditions == 0);
  f.stage.move(f.at(75, 64).x, f.at(75, 64).y);
  OM_CHECK(f.notes().size() == 1);
}

OM_TEST(piano_roll_paint_band_and_channel_isolation) {
  RollFixture f;
  f.notes().push_back({1, 0, 24, 60, 80});
  f.desk.tool = Tool::Paint;
  f.drag(2, 60, 75, 60);
  OM_CHECK(f.notes().size() == 5 && f.changes == 1);
  for (int i = 0; i < 4; ++i) {
    const auto& n = f.notes()[static_cast<size_t>(i + 1)];
    OM_CHECK(n.tick == i * kStep && n.selected && n.channel == 0);
  }
  f.desk.tool = Tool::Select;
  f.drag(25, 62, 70, 59);
  OM_CHECK(!f.notes()[1].selected && f.notes()[2].selected && f.notes()[3].selected && !f.notes()[4].selected);
  OM_CHECK(f.changes == 1);
  f.stage.key(key::Delete);
  OM_CHECK(f.notes().size() == 3 && f.changes == 2);
  f.ctrl('A');
  f.stage.key(key::Backspace);
  OM_CHECK(f.notes().size() == 1 && f.notes()[0].channel == 1 && f.notes()[0].velocity == 80);
}

OM_TEST(piano_roll_velocity_chord_and_selection) {
  RollFixture f;
  f.notes() = {{0, 48, 24, 60, 90}, {0, 48, 24, 64, 70}, {1, 48, 24, 60, 55}};
  const float x = f.at(48).x;
  f.stage.drag(x, 355, x, 396);
  OM_CHECK(f.notes()[0].velocity == 1 && f.notes()[1].velocity == 1);
  OM_CHECK(f.notes()[2].velocity == 55 && f.changes == 1);
  f.click(51, 64);
  f.stage.click(x, 350);
  OM_CHECK(f.notes()[0].velocity == 1 && f.notes()[1].velocity == 127);
  OM_CHECK(f.changes == 2);
  f.stage.click(f.at(120).x, 375);
  OM_CHECK(f.changes == 2);
}

OM_TEST(piano_roll_clipboard_quantize_and_keyboard_routing) {
  RollFixture f;
  f.stage.u.alt = true;
  f.click(39);
  f.stage.u.alt = false;
  OM_CHECK(f.notes()[0].tick == 39);
  f.ctrl('Q');
  OM_CHECK(f.notes()[0].tick == 48);
  f.ctrl('D');
  OM_CHECK(f.notes().size() == 2 && f.notes()[1].tick == 72);
  OM_CHECK(!f.notes()[0].selected && f.notes()[1].selected);
  f.ctrl(key::Up);
  OM_CHECK(f.notes()[1].pitch == 72 && f.notes()[0].pitch == 60);
  f.stage.key(key::Right);
  OM_CHECK(f.notes()[1].tick == 96);
  f.ctrl('X');
  OM_CHECK(f.notes().size() == 1);
  f.desk.channel = 1;
  f.stage.picture();
  const auto pos = f.at(148);
  f.stage.move(pos.x, pos.y);
  f.ctrl('V');
  OM_CHECK(f.notes().size() == 2 && f.notes()[1].channel == 1);
  OM_CHECK(f.notes()[1].tick == 144 && f.notes()[1].pitch == 72);
  f.ctrl('Z');
  f.ctrl('Y');
  OM_CHECK(f.undos == 1 && f.redos == 1);
  f.keys = false;
  OM_CHECK(!f.stage.key(key::Delete));
  OM_CHECK(f.notes().size() == 2);
}

OM_TEST(piano_roll_audition_ruler_and_zoom) {
  RollFixture f;
  const auto p = f.at(192, 62);
  f.stage.click(20, p.y);
  OM_CHECK(f.heard == 62 && f.auditions == 1 && f.notes().empty());
  f.stage.click(p.x + 2, 8);
  OM_CHECK(f.located == 192);
  f.desk.project.songMode = true;
  f.stage.click(f.at(96).x, 8);
  OM_CHECK(f.located == 192);
  const float width = f.at(288).x - p.x;
  f.stage.u.ctrl = true;
  f.stage.wheel(p.x, p.y, 1);
  f.stage.u.ctrl = false;
  OM_CHECK_NEAR(f.at(192).x, p.x, 0.01);
  OM_CHECK(f.at(288).x - f.at(192).x > width);
  const float row = f.at(192, 60).y - f.at(192, 61).y;
  f.stage.u.alt = true;
  f.stage.wheel(p.x, p.y, 2);
  f.stage.u.alt = false;
  OM_CHECK(f.at(192, 60).y - f.at(192, 61).y > row);
  f.stage.u.shift = true;
  f.stage.wheel(p.x, p.y, -1);
  f.stage.u.shift = false;
  OM_CHECK(f.at(192).x < p.x && f.changes == 0);
  const float x = f.at(192).x;
  f.stage.wheel(p.x, p.y, 0, -0.25f);  // two fingers to the left
  OM_CHECK_NEAR(f.at(192).x, x + 25, 0.02);
}
