// The VST3 effects: the list of those of this PC, one place per deck and one on
// the master, their windows, and what is kept from one start to the next
// (owner: app). Interface thread. The plugins run inside the engine; looking
// for them loads their code, so that is done by the helper process.
// Port of src/js/native-engine/vst-host.js and of the menu of src/js/app.js.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "model/client.h"
#include "ui/ui.h"

namespace omapp {

class App;

constexpr int kMasterSlot = 4;  // after the four decks, as in the engine
constexpr int kPluginSlots = 5;

struct Plugin {
  std::string path, uid, name, vendor;
  bool operator==(const Plugin&) const = default;
};

class Plugins {
 public:
  explicit Plugins(App& app);
  ~Plugins();
  Plugins(const Plugins&) = delete;
  Plugins& operator=(const Plugins&) = delete;

  // The list, the folders allowed, then the plugins of the last time; nothing when switched off.
  void start();
  // Keeps the settings of the plugins, which takes two seconds at most.
  void stop();
  void update();  // before every picture
  void event(const std::string& name, const Json& e);  // of the engine: "vst.crashed", "vst.hung", "vst.late", "vst.latency"

  bool enabled() const;
  void setEnabled(bool on);  // at once: everything is unloaded when it goes off

  const std::vector<Plugin>& list() const;
  bool scanning() const;
  void scan();
  void addFolder();  // asks for it, then scans

  void load(int slot, const Plugin& p);
  void unload(int slot);  // by hand: it does not come back at the next start
  void openEditor(int slot);
  void setBypass(int slot, bool on);

  // For the button of a slot in the mixer.
  struct Button {
    std::string label, tip;
    bool on = false;        // a plugin is heard
    bool bypassed = false;  // a plugin is there, bypassed
    bool late = false;      // it does not follow: an amber dot
    bool loading = false;
  };
  Button button(int slot) const;
  void menu(int slot, float x, float y);

 private:
  struct State;
  std::unique_ptr<State> s_;
};

// Its rows of the settings page.
float pluginSettingsHeight(App& app);
void pluginSettings(App& app, Ui& u, const Rect& r);

// In the helper process: looks into {"plugins": [file or folder...]} and gives
// the line to answer.
std::string scanReply(const Json& request);

}  // namespace omapp
