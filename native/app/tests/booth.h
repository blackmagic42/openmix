// The whole App without a window nor a sound card, a track of 4 minutes at
// 120 BPM on its first two decks, for the tests of what a gesture does to the mix.
#pragma once

#include <string>

#include "om_test.h"
#include "stage.h"
#include "view/app.h"

namespace omapp {

struct Booth {
  Stage stage;
  Host host;
  static AppOptions options() {
    AppOptions o;
    o.openDevice = false;
    o.engine.manual = o.engine.nullDevice = true;
    return o;
  }
  App app{stage.u, host, options()};
  Booth() {
    std::string error;
    OM_CHECK(app.mix.start(app.options.engine, [] {}, &error));
    for (int d = 0; d < 2; d++) {
      Deck& k = app.deck(d);
      k.loaded = true;
      k.duration = 240;
      k.grid.bpm = 120;
      k.grid.beatOffset = 0;
    }
  }
  ~Booth() { app.mix.stop(); }
};

}  // namespace omapp
