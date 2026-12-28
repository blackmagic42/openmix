// The sample editor's geometry and mouse/keyboard gestures, without a device.
#include <cmath>
#include <cstddef>
#include <memory>
#include <string>

#include "om_test.h"
#include "stage.h"
#include "studio/sample_editor.h"

using namespace omapp;
using namespace omapp::studio;

namespace {

struct Synthetic {
  SoundPtr sound;
  std::shared_ptr<const Peaks> peaks;

  explicit Synthetic(size_t frames = 1000, int rate = 1000) {
    auto made = std::make_shared<Sound>();
    made->rate = rate;
    made->left.resize(frames);
    // A zero crossing at every frame makes snapping deterministic too. The
    // slow envelope gives the peak buckets distinct, finite values.
    for (size_t i = 0; i < frames; i++) {
      const float envelope = 0.25f + 0.5f * static_cast<float>(i % 100) / 99.0f;
      made->left[i] = (i & 1) ? envelope : -envelope;
    }
    sound = made;
    peaks = std::make_shared<Peaks>(buildPeaks(*made));
  }

  SampleEditor::Source source() const { return {sound, peaks}; }
};

Desk deskWithChannel() {
  Desk desk;
  desk.project.channels.resize(1);
  desk.channel = 0;
  desk.project.channels[0].root = 47;
  desk.project.channels[0].color = 0x2fb9f5;
  return desk;
}

constexpr Rect kEditorRect{10, 20, 600, 180};
constexpr float kBodyY = 110;
constexpr float kFadeY = kEditorRect.y + 18 + 8;

}  // namespace

OM_TEST(sample_editor_info_handles_inverted_short_and_empty_sounds) {
  const Synthetic synthetic;
  SampleEdit edit;
  edit.start = 0.2;
  edit.end = 0.7;
  OM_CHECK(SampleEditor::info(*synthetic.sound, edit) == "200 ms → 700 ms (500 ms)");

  // A plain SampleEdit can be changed directly by a caller. An inverted
  // interval must fall back to the whole sound, never wrap a size_t range.
  edit.start = 0.8;
  edit.end = 0.2;
  OM_CHECK(SampleEditor::info(*synthetic.sound, edit) == "0 ms → 1.000 s (1.000 s)");

  const Synthetic shortSound(10, 1000);
  OM_CHECK(SampleEditor::info(*shortSound.sound, SampleEdit{}) == "0 ms → 10 ms (10 ms)");
  const Sound empty;
  OM_CHECK(SampleEditor::info(empty, SampleEdit{}).empty());
  Sound invalidRate;
  invalidRate.rate = 0;
  invalidRate.left.assign(100, 0);
  OM_CHECK(SampleEditor::info(invalidRate, SampleEdit{}).empty());
}

OM_TEST(sample_editor_missing_source_and_reduced_dimensions_are_safe) {
  SampleEditor editor;
  Desk desk = deskWithChannel();
  int changes = 0, auditions = 0;
  desk.changed = [&] { changes++; };
  desk.audition = [&](int, int, double) { auditions++; };
  Rect rect = kEditorRect;
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, rect, desk, {}, "No readable sample", true); };
  stage.picture();
  stage.click(300, kBodyY);
  stage.wheel(300, kBodyY, 1);
  OM_CHECK(!stage.key(key::Space));
  OM_CHECK(changes == 0 && auditions == 0);

  // Empty and tiny rectangles must not fit, divide by zero, or draw outside
  // their bounds. A valid source exercises more of the reduced-size path.
  const Synthetic synthetic;
  rect = {};
  stage.view = [&] { editor.draw(stage.u, rect, desk, synthetic.source(), "", true); };
  stage.picture();
  rect = {0, 0, 7, 5};
  stage.picture();
  stage.click(2, 3);
  OM_CHECK(std::isfinite(editor.x(0)));
  OM_CHECK(std::isfinite(editor.x(static_cast<double>(synthetic.sound->frames()))));
  OM_CHECK(changes == 0);
}

OM_TEST(sample_editor_alt_drag_moves_trim_without_touching_source) {
  const Synthetic synthetic;
  SampleEditor editor;
  Desk desk = deskWithChannel();
  int changes = 0;
  desk.changed = [&] { changes++; };
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, kEditorRect, desk, synthetic.source(), "", true); };
  stage.picture();

  stage.u.alt = true;  // exact pointer position, not the nearby zero crossing
  stage.drag(editor.x(0), kBodyY, editor.x(320), kBodyY);
  stage.u.alt = false;
  SampleEdit& edit = desk.project.channels[0].edit;
  OM_CHECK_NEAR(edit.start, 0.320, 0.002);
  OM_CHECK(edit.end == 1);
  OM_CHECK(changes == 1);
  OM_CHECK(synthetic.sound->left.size() == 1000);
  OM_CHECK(synthetic.sound->left[0] == -0.25f);

  stage.u.alt = true;
  stage.drag(editor.x(1000), kBodyY, editor.x(800), kBodyY);
  stage.u.alt = false;
  OM_CHECK_NEAR(edit.end, 0.800, 0.002);
  OM_CHECK(changes == 2);
  const auto range = editRange(*synthetic.sound, edit);
  OM_CHECK(range.second - range.first >= kShortestSample);
}

OM_TEST(sample_editor_short_sound_keeps_minimum_trim) {
  const Synthetic synthetic(32, 1000);
  SampleEditor editor;
  Desk desk = deskWithChannel();
  int changes = 0;
  desk.changed = [&] { changes++; };
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, kEditorRect, desk, synthetic.source(), "", true); };
  stage.picture();
  stage.u.alt = true;
  stage.drag(editor.x(0), kBodyY, editor.x(20), kBodyY);
  stage.u.alt = false;
  const SampleEdit& edit = desk.project.channels[0].edit;
  OM_CHECK(edit.start == 0 && edit.end == 1);
  OM_CHECK(changes == 0);
  const auto range = editRange(*synthetic.sound, edit);
  OM_CHECK(range.first == 0 && range.second == 32);
}

OM_TEST(sample_editor_fade_handles_change_only_fades) {
  const Synthetic synthetic;
  SampleEditor editor;
  Desk desk = deskWithChannel();
  int changes = 0;
  desk.changed = [&] { changes++; };
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, kEditorRect, desk, synthetic.source(), "", true); };
  stage.picture();

  stage.drag(editor.x(0), kFadeY, editor.x(250), kFadeY);
  SampleEdit& edit = desk.project.channels[0].edit;
  OM_CHECK_NEAR(edit.fadeIn, 0.250, 0.002);
  OM_CHECK(edit.fadeOut == 0);
  OM_CHECK(edit.start == 0 && edit.end == 1);
  OM_CHECK(changes == 1);

  stage.drag(editor.x(1000), kFadeY, editor.x(750), kFadeY);
  OM_CHECK_NEAR(edit.fadeOut, 0.250, 0.002);
  OM_CHECK_NEAR(edit.fadeIn, 0.250, 0.002);
  OM_CHECK(changes == 2);
}

OM_TEST(sample_editor_body_click_and_space_audition_kept_part) {
  const Synthetic synthetic;
  SampleEditor editor;
  Desk desk = deskWithChannel();
  desk.project.channels[0].edit.start = 0.25;
  desk.project.channels[0].edit.end = 0.75;
  int changes = 0, calls = 0;
  int pitch = 0, velocity = 0;
  double seconds = 0;
  desk.changed = [&] { changes++; };
  desk.audition = [&](int p, int v, double s) {
    calls++;
    pitch = p;
    velocity = v;
    seconds = s;
  };
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, kEditorRect, desk, synthetic.source(), "", true); };
  stage.picture();
  stage.click(editor.x(500), kBodyY);
  OM_CHECK(calls == 1 && pitch == 47 && velocity == 100);
  OM_CHECK_NEAR(seconds, 0.5, 1e-9);
  OM_CHECK(stage.key(key::Space));
  OM_CHECK(calls == 2);
  OM_CHECK(changes == 0);
}

OM_TEST(sample_editor_double_click_restores_whole_sound) {
  const Synthetic synthetic;
  SampleEditor editor;
  Desk desk = deskWithChannel();
  desk.project.channels[0].edit.start = 0.2;
  desk.project.channels[0].edit.end = 0.8;
  int changes = 0;
  desk.changed = [&] { changes++; };
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, kEditorRect, desk, synthetic.source(), "", false); };
  stage.picture();
  stage.doubleClick(editor.x(500), kBodyY);
  const SampleEdit& edit = desk.project.channels[0].edit;
  OM_CHECK(edit.start == 0 && edit.end == 1);
  OM_CHECK(changes == 1);
}

OM_TEST(sample_editor_ctrl_wheel_zooms_on_pointer_and_wheel_scrolls) {
  const Synthetic synthetic;
  SampleEditor editor;
  Desk desk = deskWithChannel();
  Stage stage(640, 240);
  stage.view = [&] { editor.draw(stage.u, kEditorRect, desk, synthetic.source(), "", false); };
  stage.picture();

  const float anchor = editor.x(400);
  const float oldEnd = editor.x(1000);
  stage.u.ctrl = true;
  stage.wheel(anchor, kBodyY, 1);
  stage.u.ctrl = false;
  OM_CHECK_NEAR(editor.x(400), anchor, 0.02);
  OM_CHECK(editor.x(1000) > oldEnd);

  const float before = editor.x(400);
  stage.wheel(anchor, kBodyY, -0.25f);  // down: towards the end
  OM_CHECK_NEAR(editor.x(400), before - 25, 0.02);
  stage.wheel(anchor, kBodyY, 0, -0.25f);
  OM_CHECK_NEAR(editor.x(400), before, 0.02);
}
