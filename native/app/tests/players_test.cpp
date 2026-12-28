// Who set a cue and who holds a loop: what the pads and the knobs are coloured with.
#include "booth.h"
#include "om_test.h"

using namespace omapp;

namespace {

struct Desk : Booth {
  unsigned cue(int i) { return app.at(0).cuePlayers[static_cast<size_t>(i)]; }
  int loop() { return app.at(0).loopPlayer; }
};

}  // namespace

OM_TEST(players_share_the_cues_they_use) {
  Desk t;
  t.app.padPress(0, 2, PadMode::Cue, 1);
  OM_CHECK(isSet(t.app.deck(0).hotCues[2]) && t.cue(2) == 0b0010);
  t.app.padPress(0, 2, PadMode::Cue, 0);  // another one uses it
  OM_CHECK(t.cue(2) == 0b0011);
  t.app.padPress(0, 2, PadMode::Cue);  // the mouse changes nothing
  OM_CHECK(t.cue(2) == 0b0011);
  t.app.padClear(0, 2, PadMode::Cue);
  OM_CHECK(!isSet(t.app.deck(0).hotCues[2]) && t.cue(2) == 0);
  t.app.padPress(0, 2, PadMode::Cue);
  OM_CHECK(isSet(t.app.deck(0).hotCues[2]) && t.cue(2) == 0);
}

OM_TEST(players_hold_the_loop_they_started) {
  Desk t;
  OM_CHECK(t.loop() == -1);
  t.app.padPress(0, 7, PadMode::Loop, 3);
  OM_CHECK(t.app.deck(0).looping && t.loop() == 3);
  t.app.padPress(0, 6, PadMode::Loop, 1);  // another size, another player
  OM_CHECK(t.app.deck(0).looping && t.loop() == 1);
  t.app.padPress(0, 6, PadMode::Loop, 2);  // the same size: over
  OM_CHECK(!t.app.deck(0).looping && t.loop() == -1);
  t.app.padPress(0, 8, PadMode::Loop, 0);
  t.app.padPress(0, 3, PadMode::Loop, 2);
  OM_CHECK(!t.app.deck(0).looping && t.loop() == -1);
  t.app.padPress(0, 8, PadMode::Loop);
  OM_CHECK(t.app.deck(0).looping && t.loop() == -1);
}
