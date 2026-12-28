// What the phone console does to the decks, and what it is told about them.
#include <cmath>
#include <memory>
#include <string>

#include "booth.h"
#include "control/controllers.h"
#include "om/json.h"
#include "om_test.h"
#include "phone/remote.h"

using namespace omapp;

namespace {

bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

om::json::Value read(const std::string& text) {
  om::json::Value v;
  std::string error;
  OM_CHECK(om::json::parse(text, v, &error));
  return v;
}

struct Console : Booth {
  Remote phone{app};
  Console() { app.controllers = std::make_unique<Controllers>(app); }  // asleep: no real device
  void send(const std::string& text) { phone.command(read(text), "192.168.1.20"); }
  om::json::Value deck(int d) { return read(phone.state())["decks"].at(static_cast<size_t>(d)); }
  double low(int d) { return app.deck(d).eqLow; }
};

}  // namespace

OM_TEST(phone_moves_every_control) {
  Console t;
  const double before = t.app.deck(0).volume;
  t.send(R"({"action":"vol","deck":1,"value":0.4})");
  t.send(R"({"action":"filter","deck":1,"value":-0.5})");
  t.send(R"({"action":"trim","deck":1,"value":0.3})");
  t.send(R"({"action":"eq","deck":1,"band":"high","value":0.1})");
  t.send(R"({"action":"eq","deck":1,"band":"mid","value":0.2})");
  t.send(R"({"action":"eq","deck":1,"band":"low","value":-0.3})");
  t.send(R"({"action":"tempo","deck":1,"value":1.05})");
  t.send(R"({"action":"mvol","value":0.6})");
  t.send(R"({"action":"xf","value":0.2})");
  const Deck& k = t.app.deck(1);
  OM_CHECK(near(k.volume, 0.4) && near(k.color, -0.5) && near(k.trim, 0.3) && near(k.eqHigh, 0.1) && near(k.eqMid, 0.2) && near(k.eqLow, -0.3) && near(k.tempo, 1.05));
  OM_CHECK(near(t.app.mix.masterVolume, 0.6) && near(t.app.mix.crossfader, 0.2));
  const om::json::Value seen = t.deck(1);
  OM_CHECK(near(seen["vol"].asNumber(-1), 0.4) && near(seen["filter"].asNumber(-1), -0.5) && near(seen["trim"].asNumber(-1), 0.3));
  OM_CHECK(near(seen["eqh"].asNumber(-1), 0.1) && near(seen["eqm"].asNumber(-1), 0.2) && near(seen["eql"].asNumber(-1), -0.3) && near(seen["tempo"].asNumber(-1), 1.05));
  OM_CHECK(t.app.deck(0).volume == before && t.app.deck(0).eqLow == 0);  // the other deck keeps its own

  t.send(R"({"action":"vol","deck":7,"value":0.1})");  // anything else is ignored
  t.send(R"({"action":"vol","deck":1.5,"value":0.1})");
  t.send(R"({"action":"vol","deck":1})");
  t.send(R"({"action":"vol","deck":1,"value":"loud"})");
  t.send(R"({"action":"eq","deck":1,"band":"all","value":1})");
  t.send(R"(["vol"])");
  OM_CHECK(near(k.volume, 0.4) && near(k.eqLow, -0.3));
}

OM_TEST(phone_sends_the_bass_to_one_deck) {
  Console t;
  const auto bass = [&](int d) { t.send("{\"action\":\"bass\",\"deck\":" + std::to_string(d) + "}"); };
  t.app.deck(1).setEq(om::EqBand::Low, 0.25);
  bass(0);  // the others lose theirs
  OM_CHECK(t.low(0) == 0 && t.low(1) == -1 && t.low(2) == -1);
  OM_CHECK(!t.deck(0)["bassKilled"].asBool() && t.deck(1)["bassKilled"].asBool());
  bass(1);  // and get it back as it was
  OM_CHECK(t.low(0) == -1 && near(t.low(1), 0.25));
  bass(1);  // twice is once
  OM_CHECK(t.low(0) == -1 && near(t.low(1), 0.25));
  t.app.deck(0).setEq(om::EqBand::Low, 0.5);  // turned up by hand since its cut
  bass(1);
  OM_CHECK(t.low(0) == -1 && near(t.low(1), 0.25));
  bass(0);
  OM_CHECK(near(t.low(0), 0.5) && t.low(1) == -1);

  Console u;
  u.app.deck(0).setEq(om::EqBand::Low, -1);  // turned down by hand: it comes back too
  u.send(R"({"action":"bass","deck":0})");
  OM_CHECK(u.low(0) == 0 && u.low(1) == -1);
}

OM_TEST(phone_starts_and_leaves_loops) {
  Console t;
  t.send(R"({"action":"pad","deck":0,"mode":"loop","value":7})");
  om::json::Value seen = t.deck(0);
  OM_CHECK(seen["loopOn"].asBool() && near(seen["loopBeats"].asNumber(0), 4));
  OM_CHECK(near(seen["loopEnd"].asNumber(0) - seen["loopStart"].asNumber(0), 2));  // where the phone shows it
  t.send(R"({"action":"pad","deck":0,"mode":"loop","value":2})");
  OM_CHECK(!t.app.deck(0).looping && !t.deck(0)["loopOn"].asBool());
  t.send(R"({"action":"pad","deck":0,"mode":"hotcue","value":3})");
  OM_CHECK(t.deck(0)["cues"].at(3).asBool() && !t.deck(0)["cues"].at(2).asBool());
}

OM_TEST(phone_forgets_the_waveform_of_the_previous_track) {
  Console t;
  OM_CHECK(t.deck(0)["wstamp"].asNumber(-1) == 0);
  const auto wave = std::make_shared<WaveData>();
  wave->duration = 240;
  t.app.deck(0).wave = wave;
  OM_CHECK(t.deck(0)["wstamp"].asNumber(-1) == 1);
  OM_CHECK(near(read(t.phone.wave(0))["duration"].asNumber(0), 240) && read(t.phone.wave(0))["rate"].asNumber(0) > 0);
  t.app.deck(0).wave.reset();  // another track, still being read
  OM_CHECK(t.deck(0)["wstamp"].asNumber(-1) == 2);
  OM_CHECK(read(t.phone.wave(0))["stamp"].asNumber(-1) == 2 && !read(t.phone.wave(0)).has("rate"));
  OM_CHECK(t.deck(0)["wstamp"].asNumber(-1) == 2);
  t.app.deck(0).wave = wave;
  OM_CHECK(t.deck(0)["wstamp"].asNumber(-1) == 3 && read(t.phone.wave(0))["stamp"].asNumber(-1) == 3);
}
