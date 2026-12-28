// VST3 management without a device, a scanner process or a third-party DLL.
#include <array>
#include <memory>
#include <string>

#include "om_test.h"
#include "plugins/discovery.h"
#include "plugins/plugins.h"
#include "stage.h"
#include "view/app.h"

using namespace omapp;

namespace {

const Plugin echo{"C:\\OpenMixTest\\Echo.vst3", "0123456789ABCDEF0123456789ABCDEF", "Echo", "Test"};
const Plugin air{"C:\\OpenMixTest\\Air.vst3", "FEDCBA9876543210FEDCBA9876543210", "Air", "Test"};

struct FakeHost final : om::IVstHost {
  bool started = false;
  int loads = 0, editors = 0;
  std::string failure;
  std::array<std::string, kPluginSlots> paths, restored;
  std::array<float, kPluginSlots> levels{1, 1, 1, 1, 1};
  bool start(double, int, std::string*) override { started = true; return true; }
  void stop() override { started = false; }
  bool running() const noexcept override { return started; }
  void reconfigure(double, int) override {}
  void setOwnerWindow(uintptr_t) override {}
  om::VstLoadResult load(int d, const std::string& path, const std::string&, const std::string& state) override {
    ++loads;
    om::VstLoadResult r;
    r.code = failure;
    r.ok = failure.empty();
    if (!r.ok) { r.error = failure; return r; }
    paths[d] = path;
    restored[d] = state;
    r.name = path == echo.path ? echo.name : air.name;
    r.stateRestored = !state.empty();
    r.inputs = r.outputs = 2;
    r.latency = 64;
    return r;
  }
  void unload(int d) override { paths[d].clear(); }
  bool setState(int d, const std::string& state) override { restored[d] = state; return true; }
  std::string getState(int d) override { return paths[d].empty() ? "" : "AQAAAAEAAAAA"; }
  std::string openEditor(int d, uintptr_t) override {
    if (paths[d].empty()) return "empty";
    ++editors;
    return {};
  }
  void closeEditor(int) override {}
  om::VstSlotStatus status(int d) const override {
    om::VstSlotStatus r;
    r.loaded = r.active = !paths[d].empty();
    r.mix = levels[d];
    r.bypassed = r.loaded && r.mix == 0;
    return r;
  }
  uint8_t insertState(int d, uint64_t* late) const noexcept override {
    if (late) *late = 0;
    return paths[d].empty() ? OM_INSERT_NONE : (levels[d] == 0 ? OM_INSERT_BYPASSED : OM_INSERT_ACTIVE);
  }
  void startCallback(double) noexcept override {}
  void setDeadline(float) noexcept override {}
  void setMix(int d, float value) noexcept override { levels[d] = value; }
  void setTransport(int, const om::VstTransport&) noexcept override {}
  uint8_t takeEvents(int) noexcept override { return 0; }
  bool begin(int, const float*, const float*, int) noexcept override { return false; }
  void end(int, float*, float*, int) noexcept override {}
  int latencyFrames(int) const noexcept override { return 0; }
};

struct Fixture {
  Stage stage;
  Host host;
  FakeHost* fake = nullptr;
  AppOptions options() {
    AppOptions o;
    o.openDevice = false;
    o.engine.manual = true;
    o.engine.nullDevice = true;
    o.engine.backends.createVstHost = [this] {
      auto p = std::make_unique<FakeHost>();
      fake = p.get();
      return p;
    };
    return o;
  }
  App app{stage.u, host, options()};
  Plugins plugins{app};
  bool start() {
    std::string error;
    if (!app.mix.start(app.options.engine, [] {}, &error)) return false;
    Json folders = Json::array();
    folders.push(Json::string("C:\\OpenMixTest"));
    app.settings.set("vstFolders", std::move(folders));
    plugins.start();
    return true;
  }
  void pump() {
    for (int n = 0; n < 4; ++n) {
      app.mix.flush();
      app.mix.client.engine()->pump();
      std::array<float, 4096> output{};
      app.mix.client.engine()->render(output.data(), 512);
      app.mix.update();
      plugins.update();
    }
  }
  ~Fixture() { plugins.stop(); app.mix.stop(); }
};

Json eventFor(int slot) {
  Json e = Json::object();
  e.set("deck", Json::number(slot));
  return e;
}

}  // namespace

OM_TEST(plugins_catalog_filters_paths_errors_and_duplicate_classes) {
  om::EnginePolicy policy;
  policy.vstRoots.push_back("C:\\OpenMixTest");
  Json entries = Json::array();
  entries.push(vst::encode(echo));
  entries.push(vst::encode(air));
  entries.push(vst::encode(echo));
  Plugin other = echo;
  other.uid = air.uid;
  entries.push(vst::encode(other));
  other.path = "C:\\Outside\\Bad.vst3";
  entries.push(vst::encode(other));
  other.path = "C:\\OpenMixTest\\Bad.dll";
  entries.push(vst::encode(other));
  other.path = "C:\\OpenMixTest\\Failed.vst3";
  Json failed = vst::encode(other);
  failed.set("error", Json::string("crashed"));
  entries.push(std::move(failed));
  const auto found = vst::catalog(entries, policy);
  OM_CHECK(found.size() == 3);
  OM_CHECK(found.front() == air);
  OM_CHECK(found[1].uid != found[2].uid);
  OM_CHECK(vst::decode(vst::encode(echo)) == echo);
  OM_CHECK(vst::catalog(Json::null(), policy).empty());
}

OM_TEST(plugins_helper_empty_and_invalid_requests_never_scan_a_module) {
  Json request = Json::object(), reply;
  std::string error;
  OM_CHECK(om::json::parse(scanReply(request), reply, &error));
  OM_CHECK(!reply["ok"].asBool());
  request.set("plugins", Json::array());
  OM_CHECK(om::json::parse(scanReply(request), reply, &error));
  OM_CHECK(reply["ok"].asBool() && reply["plugins"].isArray() && reply["plugins"].size() == 0);
  Json invalid = Json::array();
  invalid.push(Json::string("C:\\OpenMixTest\\wrong.dll"));
  request.set("plugins", std::move(invalid));
  OM_CHECK(om::json::parse(scanReply(request), reply, &error));
  OM_CHECK(!reply["ok"].asBool());
}

OM_TEST(plugins_opt_in_master_bypass_editor_and_removal) {
  Fixture f;
  OM_CHECK(f.start());
  auto& p = f.plugins;
  OM_CHECK(!p.enabled());
  p.load(0, echo);
  OM_CHECK(!p.button(0).loading);
  p.setEnabled(true);
  p.load(-1, echo);
  p.load(kPluginSlots, echo);
  p.load(0, {"C:\\Outside\\Bad.vst3", "", "Bad", ""});
  OM_CHECK(!p.button(0).loading);
  p.load(kMasterSlot, echo);
  OM_CHECK(p.button(kMasterSlot).loading);
  OM_CHECK(f.app.settings.json("nativeVstSuspects").size() == 1);
  f.pump();
  OM_CHECK(f.fake && f.fake->loads == 1);
  OM_CHECK(p.button(kMasterSlot).on && !p.button(0).on);
  OM_CHECK(f.app.settings.json("nativeVstSuspects").size() == 0);
  OM_CHECK(f.app.settings.json("vstSlot4")["state"].asString() == "AQAAAAEAAAAA");
  p.openEditor(kMasterSlot);
  p.setBypass(kMasterSlot, true);
  f.pump();
  OM_CHECK(f.fake->editors == 1 && f.fake->levels[kMasterSlot] == 0);
  OM_CHECK(p.button(kMasterSlot).bypassed && !p.button(kMasterSlot).on);
  p.setBypass(kMasterSlot, false);
  f.pump();
  OM_CHECK(f.fake->levels[kMasterSlot] == 1);
  p.unload(kMasterSlot);
  f.pump();
  OM_CHECK(f.fake->paths[kMasterSlot].empty());
  OM_CHECK(f.app.settings.json("vstSlot4").isNull());
  p.menu(0, 10, 10);
  OM_CHECK(f.stage.u.menuOpen());
}

OM_TEST(plugins_restore_state_and_quarantine_faults_per_slot) {
  Fixture f;
  OM_CHECK(f.start());
  auto& p = f.plugins;
  p.setEnabled(true);
  p.load(0, echo);
  p.load(1, echo);
  f.pump();
  OM_CHECK(p.button(0).on && p.button(1).on);
  p.event("vst.late", eventFor(0));
  OM_CHECK(p.button(0).late && !p.button(1).late);
  Json latency = eventFor(1);
  latency.set("refused", Json::boolean(true));
  p.event("vst.latency", latency);
  OM_CHECK(p.button(1).bypassed);
  latency.set("refused", Json::boolean(false));
  p.event("vst.latency", latency);
  OM_CHECK(p.button(1).on);
  p.setBypass(1, true);
  p.event("vst.hung", eventFor(0));
  OM_CHECK(!p.button(0).on && p.button(0).bypassed);
  p.setEnabled(false);
  f.pump();
  OM_CHECK(f.fake && f.fake->paths[0].empty() && f.fake->paths[1].empty());
  const int count = f.fake->loads;
  p.setEnabled(true);
  f.pump();
  OM_CHECK(f.fake->loads == count + 1);
  OM_CHECK(f.fake->paths[0].empty() && f.fake->restored[1] == "AQAAAAEAAAAA");
  OM_CHECK(p.button(1).bypassed);
  p.load(0, echo);
  f.pump();
  OM_CHECK(p.button(0).on && f.app.settings.json("nativeVstSuspects").size() == 0);
  p.event("vst.crashed", eventFor(0));
  p.event("vst.crashed", eventFor(0));
  OM_CHECK(f.app.settings.json("nativeVstSuspects").size() == 1);
}

OM_TEST(plugins_late_replies_cannot_restore_removed_or_replaced_inserts) {
  Fixture f;
  OM_CHECK(f.start());
  auto& p = f.plugins;
  p.setEnabled(true);
  p.load(2, echo);
  p.unload(2);
  p.load(3, echo);
  p.load(3, air);
  f.pump();
  OM_CHECK(!p.button(2).on && !p.button(2).loading);
  OM_CHECK(f.app.settings.json("vstSlot2").isNull());
  OM_CHECK(p.button(3).on && p.button(3).label == air.name);
  OM_CHECK(f.app.settings.json("vstSlot3")["plugin"]["path"].asString() == air.path);
  OM_CHECK(f.fake && f.fake->paths[2].empty() && f.fake->paths[3] == air.path);
}
