#include "om_test.h"
#include "stage.h"
#include "studio/editor_main.h"
#include "studio/kit.h"

using namespace omapp;
using namespace omapp::studio;

namespace {
Project emptyStudio() {
  Project p;
  p.channels.push_back(sampleChannel("kit:kick", "Kick", kChannelColors[0]));
  p.channels.push_back(synthChannel("bass", "Bass", kChannelColors[1]));
  p.patterns.resize(1);
  p.pattern().id = "first";
  p.pattern().name = "First";
  p.pattern().bars = 2;
  return p;
}

struct StudioFixture {
  Stage stage{1400, 800};
  Editor editor{emptyStudio()};
  bool keys = true;
  StudioFixture() {
    stage.view = [this] { editor.draw(stage.u, stage.u.screen, keys); };
    stage.picture();
  }
  Project& project() { return editor.desk().project; }
  std::vector<Note>& notes() { return project().pattern().notes; }
  std::vector<Clip>& clips() { return project().song.clips; }
  size_t heard() const { return editor.sequence().notes.size(); }
  void ctrl(int k) {
    stage.u.ctrl = true;
    OM_CHECK(stage.key(k));
    stage.u.ctrl = false;
  }
  // The middle of something the Studio has just drawn.
  Vec2 at(std::string_view name, int a = 0, int b = 0) const {
    const Rect r = editor.where(name, a, b);
    OM_CHECK(!r.empty());
    return {r.cx(), r.cy()};
  }
  void click(std::string_view name, int a = 0, int b = 0, int button = 0) {
    const Vec2 p = at(name, a, b);
    stage.click(p.x, p.y, button);
  }
  // Over the steps of a channel, without letting go.
  void stroke(int channel, int from, int to, int button = 0) {
    const Vec2 a = at("step", channel, from), b = at("step", channel, to);
    stage.drag(a.x, a.y, b.x, b.y, button);
  }
};
}  // namespace

OM_TEST(studio_editor_transport_and_keyboard) {
  StudioFixture f;
  auto& desk = f.editor.desk();
  OM_CHECK(!f.editor.playing());
  OM_CHECK(f.editor.sequence().length == 2 * kBar);
  f.editor.update(1);
  OM_CHECK(desk.patternTick < 0);  // no playhead when it is stopped
  OM_CHECK(f.stage.key(key::Space));
  OM_CHECK(f.editor.playing());
  f.editor.update(1.5);
  OM_CHECK_NEAR(desk.patternTick, kBeat, .001);
  OM_CHECK(desk.songTick < 0);
  desk.locate(2 * kBar - kBeat);
  f.editor.update(2.5);
  OM_CHECK_NEAR(desk.patternTick, kBeat, .001);
  f.editor.play(false);
  f.editor.update(5);
  OM_CHECK(!f.editor.playing());
  OM_CHECK(desk.patternTick < 0);
  OM_CHECK(f.stage.key(key::Space));  // from the start again
  OM_CHECK_NEAR(desk.patternTick, 0, .001);
  OM_CHECK(f.stage.key(key::Home));
  OM_CHECK(!f.editor.playing());
  f.keys = false;
  OM_CHECK(!f.stage.key(key::Space));
  OM_CHECK(!f.editor.playing());
  f.click("play");
  OM_CHECK(f.editor.playing());
  f.click("stop");
  OM_CHECK(!f.editor.playing());
}

OM_TEST(studio_editor_step_stroke_is_one_change) {
  StudioFixture f;
  f.stroke(0, 0, 3);
  OM_CHECK(f.notes().size() == 4 && f.heard() == 4);
  for (int i = 0; i < 4; ++i) {
    const auto& n = f.notes()[static_cast<size_t>(i)];
    OM_CHECK(n.tick == i * kStep && n.channel == 0 && n.pitch == f.project().channels[0].root);
  }
  f.ctrl('Z');
  OM_CHECK(f.notes().empty() && f.heard() == 0);
  f.ctrl('Y');
  OM_CHECK(f.heard() == 4);
  f.click("step", 0, 1);  // a second click puts it out
  OM_CHECK(f.heard() == 3);
  f.stroke(0, 3, 0, 1);  // the right button erases, step 1 stays out
  OM_CHECK(f.notes().empty());
  f.ctrl('Z');
  OM_CHECK(f.heard() == 3);
  f.click("step", 1, 0);
  OM_CHECK(f.heard() == 4 && f.notes().back().channel == 1);
  OM_CHECK(f.editor.desk().channel == 0);  // the instrument on the table stays
  f.ctrl('Y');
  OM_CHECK(f.heard() == 4);
}

OM_TEST(studio_editor_rack_shows_one_bar) {
  StudioFixture f;
  const Rect bars = f.editor.where("bars");
  OM_CHECK(!bars.empty());
  f.stage.click(bars.right() - 6, bars.cy());  // the second one
  f.click("step", 0, 2);
  OM_CHECK(f.notes().size() == 1);
  OM_CHECK(f.notes()[0].tick == kBar + 2 * kStep);
  f.stage.click(bars.x + 6, bars.cy());
  f.click("step", 0, 2);
  OM_CHECK(f.notes().size() == 2);
  OM_CHECK(f.notes()[1].tick == 2 * kStep);
}

OM_TEST(studio_editor_song_clip_and_history) {
  StudioFixture f;
  f.click("step", 0, 0);
  OM_CHECK(f.stage.key('L'));
  OM_CHECK(f.project().songMode);
  OM_CHECK(f.heard() == 0);
  const auto point = f.editor.place(kBar + kStep, 2);
  f.stage.click(point.x, point.y);
  OM_CHECK(f.clips().size() == 1);
  OM_CHECK(f.clips().front().track == 2);
  OM_CHECK(f.clips().front().start == kBar);
  OM_CHECK(f.editor.sequence() == flattenSong(f.project()));
  OM_CHECK(f.heard() == 1);
  f.editor.play(true);
  f.editor.desk().locate(kBar + kStep);
  OM_CHECK_NEAR(f.editor.desk().songTick, kBar + kStep, .001);
  OM_CHECK_NEAR(f.editor.desk().patternTick, kStep, .001);
  f.editor.play(false);
  OM_CHECK(f.stage.key('0'));
  OM_CHECK(f.heard() == 0);
  f.ctrl('Z');
  OM_CHECK(f.heard() == 1);
  f.ctrl('Z');
  OM_CHECK(f.clips().empty());
  f.ctrl('Y');
  OM_CHECK(f.clips().size() == 1);
  const auto after = f.editor.place(4 * kBar, 2), before = f.editor.place(0, 2);
  f.stage.drag(after.x, after.y, before.x, before.y, 1);  // the right button erases what it meets
  OM_CHECK(f.clips().empty());
  f.ctrl('Z');
  OM_CHECK(f.clips().size() == 1);
}

OM_TEST(studio_editor_patterns_and_piano_history) {
  StudioFixture f;
  f.click("step", 0, 0);
  f.click("pattern-copy");
  OM_CHECK(f.project().patterns.size() == 2);
  OM_CHECK(f.project().current == 1);
  OM_CHECK(f.project().pattern().id != f.project().patterns[0].id);
  OM_CHECK(f.heard() == 1);
  OM_CHECK(f.stage.key(key::F7));
  f.ctrl('A');
  OM_CHECK(f.stage.key(key::Delete));
  OM_CHECK(f.heard() == 0);
  OM_CHECK(f.project().patterns[0].notes.size() == 1);
  f.ctrl('Z');
  OM_CHECK(f.heard() == 1);
  f.ctrl('Z');
  OM_CHECK(f.project().patterns.size() == 1);
  OM_CHECK(f.project().current == 0);
  f.ctrl('Y');
  OM_CHECK(f.project().patterns.size() == 2);
  OM_CHECK(f.stage.key(key::F4));
  OM_CHECK(f.project().patterns.size() == 3);
  OM_CHECK(f.heard() == 0);
  f.click("pattern", 0);  // in the browser
  OM_CHECK(f.project().current == 0);
  OM_CHECK(f.heard() == 1);
  f.click("pattern-delete");
  OM_CHECK(f.project().patterns.size() == 2);
  f.click("pattern-new");
  OM_CHECK(f.project().patterns.size() == 3 && f.project().current == 2);
}

// Delete goes to the canvas that was used last.
OM_TEST(studio_editor_keys_follow_the_hand) {
  StudioFixture f;
  f.click("step", 0, 0);
  const auto clip = f.editor.place(kStep, 0);
  f.stage.click(clip.x, clip.y);
  OM_CHECK(f.clips().size() == 1 && f.clips()[0].selected);
  OM_CHECK(f.stage.key(key::Tab));  // the piano roll
  OM_CHECK(f.editor.where("step", 0, 0).empty());
  f.ctrl('A');
  OM_CHECK(f.stage.key(key::Delete));
  OM_CHECK(f.notes().empty() && f.clips().size() == 1);
  OM_CHECK(f.stage.key(key::F5));  // the arrangement
  OM_CHECK(f.stage.key(key::Delete));
  OM_CHECK(f.clips().empty());
}

OM_TEST(studio_editor_sample_import_is_atomic_and_bounded) {
  StudioFixture f;
  f.editor.importFiles({"", "folder/", "C:\\samples\\Kick.one.wav", "sounds/Hat.flac"});
  f.stage.picture();
  const auto& p = f.project();
  OM_CHECK(p.channels.size() == 4);
  OM_CHECK(f.editor.desk().channel == 3);  // the last one is on the table
  OM_CHECK(p.channels[2].name == "Kick.one");
  OM_CHECK(p.channels[2].sound == "file:C:\\samples\\Kick.one.wav");
  OM_CHECK(p.channels[3].name == "Hat");
  OM_CHECK(!p.channels[3].synth);
  f.ctrl('Z');
  OM_CHECK(p.channels.size() == 2);
  OM_CHECK(f.editor.desk().channel == 1);  // the last one that is left
  f.ctrl('Y');
  OM_CHECK(p.channels.size() == 4);
  OM_CHECK(f.editor.desk().channel == 1);
  f.editor.importFiles(std::vector<std::string>(kMaxChannels, "sound.wav"));
  OM_CHECK(p.channels.size() == kMaxChannels);
  f.editor.importFiles({"extra.wav"});
  f.ctrl('Z');
  OM_CHECK(p.channels.size() == 4);
  f.ctrl('S');
  const auto restored = projectFrom(toJson(p));
  OM_CHECK(restored.has_value());
  OM_CHECK(restored->channels.size() == 4);
  OM_CHECK(restored->channels[2].sound == p.channels[2].sound);
}

OM_TEST(studio_editor_instrument_controls_and_undo) {
  StudioFixture f;
  auto& p = f.project();
  f.click("mute", 0);
  OM_CHECK(p.channels[0].mute);
  f.ctrl('Z');
  OM_CHECK(!p.channels[0].mute);
  f.click("channel", 1);
  OM_CHECK(f.editor.desk().channel == 1);
  const auto wave = p.channels[1].patch.wave1;
  f.click("wave1");
  OM_CHECK(f.stage.u.menuOpen());
  OM_CHECK(f.stage.key(key::Down));
  OM_CHECK(f.stage.key(key::Enter));
  OM_CHECK(!f.stage.u.menuOpen());
  OM_CHECK(p.channels[1].patch.wave1 != wave);
  f.ctrl('Z');
  OM_CHECK(p.channels[1].patch.wave1 == wave);
  OM_CHECK(f.editor.desk().channel == 1);
  const float cutoff = p.channels[1].patch.cutoff;
  const Vec2 dial = f.at("cutoff");
  f.stage.drag(dial.x, dial.y, dial.x, dial.y - 40);
  OM_CHECK(p.channels[1].patch.cutoff > cutoff);
  f.ctrl('Z');  // the whole gesture
  OM_CHECK(p.channels[1].patch.cutoff == cutoff);
}

OM_TEST(studio_editor_browser_adds_channels) {
  StudioFixture f;
  const auto& all = f.project().channels;
  f.click("add-synth", 1);
  OM_CHECK(all.size() == 3 && f.editor.desk().channel == 2);
  OM_CHECK(all[2].synth && all[2].preset == kPresets[1]);
  f.click("add-kit", 0);
  OM_CHECK(all.size() == 4 && f.editor.desk().channel == 3);
  OM_CHECK(!all[3].synth && all[3].sound == "kit:" + std::string(kKitSounds[0]));
  f.ctrl('Z');
  f.ctrl('Z');
  OM_CHECK(all.size() == 2);
  OM_CHECK(f.stage.key(key::F8));
  OM_CHECK(f.editor.where("add-synth", 1).empty());
}

OM_TEST(studio_editor_names_are_typed_in_their_place) {
  StudioFixture f;
  const auto& c = f.project().channels[1];
  const Vec2 name = f.at("channel", 1);
  f.stage.doubleClick(name.x, name.y);
  OM_CHECK(f.stage.type("Low L"));
  OM_CHECK(f.stage.key(key::Enter));
  OM_CHECK(c.name == "Low L");
  OM_CHECK(!f.project().songMode);  // a letter in a name is not a shortcut
  f.ctrl('Z');
  OM_CHECK(c.name == "Bass");
  f.stage.doubleClick(name.x, name.y);
  OM_CHECK(f.stage.type("No"));
  OM_CHECK(f.stage.key(key::Escape));
  OM_CHECK(c.name == "Bass");
  OM_CHECK(f.stage.u.focus() == 0);
}
