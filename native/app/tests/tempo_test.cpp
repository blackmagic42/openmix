// The tempo of the leader is that of the whole mix.
#include <cmath>
#include <memory>

#include "booth.h"
#include "control/controllers.h"
#include "om_test.h"

using namespace omapp;

namespace {

struct Mixed : Booth {
  Mixed() {
    app.controllers = std::make_unique<Controllers>(app);  // asleep: no real device
    const double bpms[kDecks] = {120, 100, 70, 0};
    for (int d = 0; d < kDecks; d++) {
      app.deck(d).loaded = true;
      app.deck(d).grid.bpm = bpms[d];
    }
  }
  double bpm(int d) { return app.deck(d).bpm() * app.deck(d).tempo; }
};

}  // namespace

OM_TEST(master_bpm_moves_every_track) {
  Mixed t;  // all paused, no SYNC: the active deck leads
  t.app.nudgeMasterBpm(1);
  OM_CHECK_NEAR(t.app.masterBpm(), 120.5, 1e-9);
  for (int d = 0; d < 3; d++) OM_CHECK_NEAR(t.bpm(d), 120.5 / (d == 2 && 120.5 / 70 > 1.6 ? 2 : 1), 1e-9);
  OM_CHECK(t.app.deck(3).tempo == 1);  // no BPM: left alone
  OM_CHECK(t.app.deck(1).bpm() == 100 && !t.app.deck(1).synced);
  t.app.nudgeMasterBpm(-1);
  OM_CHECK_NEAR(t.bpm(1), 120, 1e-9);
}

OM_TEST(tempo_fader_of_the_master_moves_every_track) {
  Mixed t;
  t.app.mix.toggleMaster(1);
  t.app.setTempo(1, 1.1);
  OM_CHECK_NEAR(t.bpm(0), 110, 1e-9);
  OM_CHECK_NEAR(t.bpm(1), 110, 1e-9);
  t.app.setTempo(0, 1.05);  // not the leader: alone
  OM_CHECK_NEAR(t.bpm(0), 126, 1e-9);
  OM_CHECK_NEAR(t.bpm(1), 110, 1e-9);
  t.app.nudgeBpm(1, 0.1);
  OM_CHECK_NEAR(t.bpm(0), 110.1, 1e-9);
}

OM_TEST(master_bpm_keeps_the_sync_and_the_jog) {
  Mixed t;
  Deck& k = t.app.deck(1);
  k.setSynced(true);
  k.setSyncBase(1.2, 1.2);
  TempoBends& bends = t.app.controllers->bends();
  bends.begin(1, true);
  bends.set(1, 1.25);
  t.app.nudgeMasterBpm(2);
  bends.release(1);
  OM_CHECK(k.synced);
  OM_CHECK_NEAR(k.syncBase, 1.21, 1e-9);
  OM_CHECK_NEAR(k.tempo, 1.21, 1e-9);
}

OM_TEST(a_nudge_leaves_the_bpm_and_the_zoom_alone) {
  Mixed t;
  t.app.mix.toggleMaster(0);
  Deck& k = t.app.deck(1);
  k.setSynced(true);
  k.setSyncBase(1.2, 1.2);
  k.setTempo(1.2);
  k.playing = t.app.deck(0).playing = true;
  double shown[kDecks];
  for (int d = 0; d < kDecks; d++) shown[d] = t.app.heardBpm(d);
  const double master = t.app.masterBpm();
  TempoBends& bends = t.app.controllers->bends();
  for (const int hand : {0, 1}) {  // the leader, then the one that follows
    const double base = t.app.cleanTempo(hand), other = t.app.deck(1 - hand).tempo;
    bends.begin(hand, true);
    bends.set(hand, base * 1.05);
    OM_CHECK_NEAR(t.app.deck(hand).tempo, base * 1.05, 1e-9);
    OM_CHECK(t.app.deck(1 - hand).tempo == other);
    OM_CHECK_NEAR(t.app.cleanTempo(hand), base, 1e-9);
    OM_CHECK_NEAR(t.app.masterBpm(), master, 1e-9);
    for (int d = 0; d < kDecks; d++) OM_CHECK_NEAR(t.app.heardBpm(d), shown[d], 1e-9);
    bends.release(hand);
    OM_CHECK_NEAR(t.app.deck(hand).tempo, base, 1e-9);
  }
}
