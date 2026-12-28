#include "plugins/plugins.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <utility>

#include "plugins/discovery.h"
#include "sys/trace.h"
#include "view/app.h"

namespace omapp {
namespace {

static_assert(kMasterSlot == om::kMasterInsert && kPluginSlots == om::kNumInsertSlots);

const char* say(const char* fr, const char* en) { return french() ? fr : en; }
bool valid(int i) { return i >= 0 && i < kPluginSlots; }
std::string keyOf(int i) { return "vstSlot" + std::to_string(i); }
std::string where(int i) {
  return i == kMasterSlot ? "Master" : std::string(say("Platine ", "Deck ")) + std::to_string(i + 1);
}

bool same(const Plugin& a, const Plugin& b) {
  return a.uid == b.uid && sys::samePath(a.path, b.path);
}

bool addRoot(om::EnginePolicy& policy, const std::string& path) {
  if (path.empty() || path.find('\0') != std::string::npos) return false;
  om::EnginePolicy candidate;
  candidate.vstRoots.push_back(path);
  if (!om::policyAllowsVst(candidate, sys::join(path, "probe.vst3"))) return false;
  for (const auto& dir : policy.vstRoots) if (sys::samePath(dir, path)) return false;
  policy.vstRoots.push_back(path);
  return true;
}

om::EnginePolicy roots(const Settings& settings) {
  om::EnginePolicy p;
  const char* common = std::getenv("CommonProgramFiles");
  addRoot(p, sys::join(common && *common ? common : "C:\\Program Files\\Common Files", "VST3"));
  if (const char* local = std::getenv("LOCALAPPDATA")) addRoot(p, sys::join(local, "Programs\\Common\\VST3"));
  const auto& extra = settings.json("vstFolders");
  if (extra.isArray()) for (const auto& v : extra.items()) addRoot(p, v.asString());
  return p;
}

struct Slot {
  Plugin plugin;
  std::string state, fault;
  double mix = 1, wet = 1, lateUntil = 0;
  int latency = 0;
  bool loading = false, loaded = false, refused = false, editing = false, saving = false;
  uint64_t generation = 0;
  bool healthy() const { return loaded && fault.empty(); }
  void clear() {
    const auto next = generation + 1;
    *this = Slot{};
    generation = next;
  }
};

}  // namespace

std::string scanReply(const Json& request) {
  const auto& input = request["plugins"];
  if (!input.isArray() || input.size() > 4096) return R"({"ok":false,"error":"badRequest"})";
  std::vector<std::string> paths;
  for (const auto& item : input.items()) {
    const auto& path = item.asString();
    om::EnginePolicy check;
    check.vstFiles.push_back(path);
    if (path.empty() || path.find('\0') != std::string::npos || !om::policyAllowsVst(check, path))
      return R"({"ok":false,"error":"badRequest"})";
    paths.push_back(path);
  }
  Json answer = Json::object(), plugins = Json::array(), errors = Json::array();
  if (!paths.empty()) {
    const auto results = om::scanVstPluginsDetailed(paths);
    if (results.empty()) return R"({"ok":false,"error":"scanFailed"})";
    for (const auto& result : results) {
      if (!result.error.empty() || result.crashed || result.timedOut) {
        Json error = Json::object();
        error.set("path", Json::string(result.path));
        error.set("error", Json::string(result.error));
        error.set("crashed", Json::boolean(result.crashed));
        error.set("timedOut", Json::boolean(result.timedOut));
        errors.push(std::move(error));
        continue;
      }
      for (const auto& p : result.plugins) plugins.push(vst::encode({p.path, p.uid, p.name, p.vendor}));
    }
  }
  answer.set("ok", Json::boolean(true));
  answer.set("plugins", std::move(plugins));
  answer.set("errors", std::move(errors));
  return om::json::stringify(answer);
}

struct Plugins::State {
  explicit State(App& a) : app(a), client(a.mix.client) {}
  App& app;
  EngineClient& client;
  std::array<Slot, kPluginSlots> slots;
  std::vector<Plugin> catalog;
  om::EnginePolicy policy;
  bool started = false, on = false, stopping = false;
  std::shared_ptr<std::atomic<bool>> scanCancel;
  std::shared_ptr<int> life = std::make_shared<int>(0);
  std::weak_ptr<int> token() const { return life; }

  void cancelScan() {
    if (scanCancel) scanCancel->store(true);
    scanCancel.reset();
  }

  void applyPolicy() {
    if (auto* engine = client.engine()) engine->setPolicy(on ? policy : om::EnginePolicy{});
  }

  bool suspect(int i, const std::string& path) const {
    for (const auto& v : app.settings.json("nativeVstSuspects").items())
      if (v["deck"].asNumber(-1) == i && sys::samePath(v["path"].asString(), path)) return true;
    return false;
  }

  void mark(int i, const std::string& path, bool bad) {
    if (path.empty()) return;
    Json list = Json::array();
    const auto& old = app.settings.json("nativeVstSuspects");
    for (const auto& v : old.items()) {
      if (v["path"].asString().empty()) continue;
      if (v["deck"].asNumber(-1) == i && sys::samePath(v["path"].asString(), path)) continue;
      list.push(v);
    }
    if (bad) {
      Json item = Json::object();
      item.set("deck", Json::number(i));
      item.set("path", Json::string(path));
      list.push(std::move(item));
    }
    app.settings.set("nativeVstSuspects", std::move(list));
  }

  void persist(int i) {
    const auto& s = slots[i];
    if (!s.loaded) return;
    Json j = Json::object();
    j.set("plugin", vst::encode(s.plugin));
    j.set("mix", Json::number(s.mix));
    j.set("wet", Json::number(s.wet));
    j.set("state", Json::string(s.state));
    app.settings.set(keyOf(i), std::move(j));
  }

  void capture(int i) {
    auto& s = slots[i];
    if (!s.healthy() || s.saving || !client.engine()) return;
    s.saving = true;
    client.request(Cmd("vst.getState").num("deck", i), [this, guard = token(), i, gen = s.generation](const Json& r) {
      if (guard.expired() || slots[i].generation != gen) return;
      auto& slot = slots[i];
      slot.saving = false;
      const auto& blob = r["state"].asString();
      if (!slot.healthy() || !r["ok"].asBool() || blob.empty()) return;
      // Settings::open reads at most 16 MiB for the whole application.
      if (blob.size() > (2u << 20)) {
        app.flash(say("État VST3 trop volumineux", "VST3 state too large"));
        return;
      }
      slot.state = blob;
      persist(i);
    }, 15);
  }

  void remove(int i, bool forget) {
    auto& s = slots[i];
    if ((s.loaded || s.loading) && client.engine()) {
      client.send(Cmd("vst.mix").num("deck", i).num("mix", 0));
      client.send(Cmd("vst.unload").num("deck", i));
    }
    s.clear();
    if (forget) app.settings.set(keyOf(i), Json::null());
  }

  void install(int i, Plugin p, std::string blob, double mix, double wet) {
    if (!on || stopping || !client.engine() || p.path.empty() || p.path.find('\0') != std::string::npos ||
        !om::policyAllowsVst(policy, p.path)) {
      app.flash(say("VST3 indisponible ou dossier non autorisé", "VST3 unavailable or folder not allowed"));
      return;
    }
    auto& s = slots[i];
    s.clear();
    s.plugin = std::move(p);
    s.loading = true;
    s.mix = std::clamp(mix, 0.0, 1.0);
    s.wet = s.mix > 0 ? s.mix : (wet > 0 && wet <= 1 ? wet : 1);
    s.state = std::move(blob);
    mark(i, s.plugin.path, true);
    Cmd command("vst.load");
    command.num("deck", i).str("path", s.plugin.path).str("uid", s.plugin.uid);
    if (!s.state.empty()) command.str("state", s.state);
    if (s.mix == 0) client.send(Cmd("vst.mix").num("deck", i).num("mix", 0));
    client.request(command, [this, guard = token(), i, gen = s.generation](const Json& r) {
      if (guard.expired() || slots[i].generation != gen) return;
      auto& slot = slots[i];
      slot.loading = false;
      const auto& code = r["code"].asString();
      if (!r["ok"].asBool()) {
        if (code == "notAllowed" || code == "notFound" || code == "latency" || code == "load_failed")
          mark(i, slot.plugin.path, false);
        client.send(Cmd("vst.unload").num("deck", i));
        slot.fault = r["error"].asString();
        if (slot.fault.empty()) slot.fault = code.empty() ? say("Échec du chargement", "Load failed") : code;
        logLine("[vst] " + slot.plugin.name + " not loaded: " + slot.fault);
        app.flash(slot.plugin.name + " — " + slot.fault);
        return;
      }
      slot.loaded = true;
      if (!r["name"].asString().empty()) slot.plugin.name = r["name"].asString();
      slot.latency = static_cast<int>(r["latency"].asNumber(0));
      if (slot.fault.empty()) mark(i, slot.plugin.path, false);
      client.send(Cmd("vst.mix").num("deck", i).num("mix", slot.mix));
      persist(i);
      if (!slot.state.empty() && r.has("stateRestored") && !r["stateRestored"].asBool())
        app.flash(slot.plugin.name + say(" — état refusé", " — state rejected"));
      else if (!stopping && slot.state.empty()) capture(i);
    }, 680);
  }

  void restore() {
    policy = roots(app.settings);
    applyPolicy();
    catalog = vst::catalog(app.settings.json("vstPlugins"), policy);
    for (int i = 0; i < kPluginSlots; ++i) {
      const Json saved = app.settings.json(keyOf(i));
      Plugin p = vst::decode(saved["plugin"]);
      if (p.path.empty()) continue;
      if (suspect(i, p.path)) {
        slots[i].plugin = p;
        slots[i].fault = say("Restauration suspendue", "Restore skipped");
        app.flash(where(i) + " — " + p.name + " — " + slots[i].fault);
        continue;
      }
      install(i, p, saved["state"].asString(), saved["mix"].asNumber(1), saved["wet"].asNumber(1));
    }
  }
};

Plugins::Plugins(App& app) : s_(std::make_unique<State>(app)) {}
Plugins::~Plugins() { s_->cancelScan(); }

void Plugins::start() {
  auto& a = *s_;
  if (a.started) return;
  a.started = true;
  a.stopping = false;
  a.on = a.app.settings.flag("vstEnabled", false);
  if (a.on) a.restore();
}

void Plugins::stop() {
  auto& a = *s_;
  if (!a.started || a.stopping) return;
  a.stopping = true;
  a.cancelScan();
  using namespace std::chrono;
  const auto deadline = steady_clock::now() + milliseconds(1950);
  if (a.on && a.client.engine()) {
    for (int i = 0; i < kPluginSlots; ++i) a.capture(i);
    a.client.flush();
    while (std::any_of(a.slots.begin(), a.slots.end(), [](const Slot& s) { return s.saving; }) && steady_clock::now() < deadline) {
      if (a.app.options.engine.manual) a.client.engine()->pump();
      a.app.mix.update();
      if (!a.app.options.engine.manual) std::this_thread::sleep_for(milliseconds(4));
    }
    for (int i = 0; i < kPluginSlots; ++i) a.remove(i, false);
    a.client.flush();
  }
  a.life = std::make_shared<int>(0);
  a.started = a.on = false;
  a.applyPolicy();
}

bool Plugins::enabled() const { return s_->on; }
void Plugins::setEnabled(bool on) {
  auto& a = *s_;
  if (a.stopping || a.on == on) return;
  a.started = true;
  a.on = on;
  a.app.settings.setFlag("vstEnabled", on);
  if (on) {
    a.restore();
    if (a.catalog.empty() && !a.app.options.helper.empty()) scan();
  } else {
    a.cancelScan();
    for (int i = 0; i < kPluginSlots; ++i) a.remove(i, false);
    a.applyPolicy();
    a.client.flush();
  }
}

const std::vector<Plugin>& Plugins::list() const { return s_->catalog; }
bool Plugins::scanning() const { return !!s_->scanCancel; }
void Plugins::scan() {
  auto& a = *s_;
  if (!a.on || scanning() || a.stopping) return;
  if (a.app.options.helper.empty() || !om::vstSdkAvailable(nullptr)) {
    a.app.flash(say("Scanner VST3 indisponible", "VST3 scanner unavailable"));
    return;
  }
  auto cancel = a.scanCancel = std::make_shared<std::atomic<bool>>(false);
  a.app.workers.run([cancel, exe = a.app.options.helper, policy = a.policy] {
    try { return vst::discover(exe, policy, *cancel); }
    catch (...) { vst::Discovery result; result.error = "VST3 scan failed"; return result; }
  }, [this, guard = a.token(), cancel](vst::Discovery result) {
    if (guard.expired() || cancel->load() || s_->scanCancel != cancel) return;
    s_->scanCancel.reset();
    if (!result.error.empty() || (result.failed && !result.completed)) {
      s_->app.flash(result.error.empty() ? say("Analyse VST3 impossible", "VST3 scan failed") : result.error);
      return;
    }
    s_->catalog = vst::catalog(result.entries, s_->policy);
    Json data = Json::array();
    for (const auto& p : s_->catalog) data.push(vst::encode(p));
    if (om::json::stringify(data).size() <= (2u << 20)) s_->app.settings.set("vstPlugins", std::move(data));
    std::string message = std::to_string(s_->catalog.size()) + say(" effets VST3", " VST3 effects");
    if (result.failed) message += " — " + std::to_string(result.failed) + say(" échecs", " failed");
    s_->app.flash(message);
  });
}

void Plugins::addFolder() {
  if (!enabled() || s_->stopping) return;
  s_->app.pickFolder(say("Dossier VST3", "VST3 folder"), "", [this, guard = s_->token()](std::string dir) {
    if (guard.expired() || !enabled() || dir.empty()) return;
    if (!addRoot(s_->policy, dir)) {
      s_->app.flash(say("Dossier invalide ou déjà ajouté", "Invalid or duplicate folder"));
      return;
    }
    Json folders = s_->app.settings.json("vstFolders");
    if (!folders.isArray()) folders = Json::array();
    folders.push(Json::string(dir));
    s_->app.settings.set("vstFolders", std::move(folders));
    s_->applyPolicy();
    s_->cancelScan();
    scan();
  });
}

void Plugins::load(int i, const Plugin& p) {
  if (!valid(i) || !enabled()) return;
  const auto& s = s_->slots[i];
  const Json saved = s_->app.settings.json(keyOf(i));
  const bool retry = same(p, vst::decode(saved["plugin"]));
  s_->install(i, p, retry ? saved["state"].asString() : "", retry ? saved["mix"].asNumber(1) : s.mix,
              retry ? saved["wet"].asNumber(1) : s.wet);
}
void Plugins::unload(int i) {
  if (valid(i) && enabled()) s_->remove(i, true);
}
void Plugins::openEditor(int i) {
  if (!valid(i) || !enabled()) return;
  auto& s = s_->slots[i];
  if (!s.healthy() || s.editing) return;
  s.editing = true;
  s_->client.request(Cmd("vst.editor").num("deck", i), [this, guard = s_->token(), i, gen = s.generation](const Json& r) {
    if (guard.expired() || s_->slots[i].generation != gen) return;
    s_->slots[i].editing = false;
    if (!r["ok"].asBool()) s_->app.flash(std::string(say("Éditeur indisponible — ", "Editor unavailable — ")) + r["error"].asString());
  }, 640);
}
void Plugins::setBypass(int i, bool on) {
  if (!valid(i) || !enabled()) return;
  auto& s = s_->slots[i];
  if (!s.healthy()) return;
  s.mix = on ? 0 : s.wet;
  s_->client.send(Cmd("vst.mix").num("deck", i).num("mix", s.mix));
  s_->persist(i);
}

void Plugins::event(const std::string& name, const Json& e) {
  const double deck = e["deck"].asNumber(-1);
  if (!enabled() || !(deck >= 0 && deck < kPluginSlots) || deck != static_cast<int>(deck)) return;
  const int i = static_cast<int>(deck);
  auto& s = s_->slots[i];
  if (!s.loaded && !s.loading) return;
  trace(Trace::Vst, [&] { return s.plugin.name + ": " + om::json::stringify(e); });
  if (name == "vst.crashed" || name == "vst.hung") {
    if (!s.fault.empty()) return;
    s.fault = name == "vst.hung" ? say("Bloqué", "Hung") : say("Défaillant", "Crashed");
    s_->mark(i, s.plugin.path, true);
    logLine("[vst] " + s.plugin.name + ", " + where(i) + ": " + name.substr(4));
    s_->app.flash(where(i) + " — " + s.plugin.name + " — " + s.fault);
  } else if (name == "vst.late") {
    s.lateUntil = s_->app.now() + 2;
  } else if (name == "vst.latency") {
    s.latency = static_cast<int>(std::clamp(e["latency"].asNumber(s.latency), 0.0, 10000000.0));
    s.refused = e["refused"].asBool();
    if (s.refused) s_->app.flash(s.plugin.name + say(" — latence excessive", " — excessive latency"));
  }
}

void Plugins::update() {
  if (!enabled() || s_->stopping) return;
  auto* engine = s_->client.engine();
  if (engine && engine->running()) return;
  for (int i = 0; i < kPluginSlots; ++i) {
    auto& s = s_->slots[i];
    if (!s.loaded && !s.loading) continue;
    s_->mark(i, s.plugin.path, true);
    ++s.generation;
    s.loaded = s.loading = s.saving = false;
    s.fault = say("Moteur arrêté", "Engine stopped");
  }
}

Plugins::Button Plugins::button(int i) const {
  Button b;
  if (!valid(i)) return b;
  const auto& s = s_->slots[i];
  b.label = s.plugin.name.empty() ? "VST3" : s.plugin.name;
  b.tip = where(i) + " — " + b.label;
  b.loading = s.loading;
  b.on = enabled() && s.healthy() && !s.refused && s.mix > 0;
  b.bypassed = s.loaded && !b.on;
  b.late = b.on && s.lateUntil > s_->app.now();
  if (!enabled()) b.tip += say(" — désactivé", " — disabled");
  else if (!s.fault.empty()) b.tip += " — " + s.fault;
  else if (s.loading) b.tip += say(" — chargement…", " — loading…");
  else if (s.refused) b.tip += say(" — latence excessive", " — excessive latency");
  else if (s.loaded) {
    b.tip += " — " + std::to_string(s.latency) + say(" échantillons", " samples");
    if (b.bypassed) b.tip += " — Bypass";
    if (b.late) b.tip += say(" — en retard", " — late");
  } else b.tip += say(" — choisir un effet", " — choose an effect");
  return b;
}

void Plugins::menu(int i, float x, float y) {
  if (!valid(i)) return;
  std::vector<MenuItem> items;
  const auto& s = s_->slots[i];
  const auto guard = s_->token();
  auto add = [&](std::string label, std::function<void()> run, bool disabled = false, bool checked = false, std::string hint = {}) {
    items.push_back({std::move(label), [guard, run = std::move(run)] { if (!guard.expired() && run) run(); }, disabled, checked, {}, std::move(hint)});
  };
  add(button(i).tip, {}, true);
  if (!enabled()) {
    add(say("Activer les VST3", "Enable VST3"), [this] { setEnabled(true); });
  } else {
    if (!s.plugin.path.empty()) {
      if (s.healthy()) {
        add(say("Ouvrir l’éditeur", "Open editor"), [this, i] { openEditor(i); }, s.editing);
        add("Bypass", [this, i, on = s.mix != 0] { setBypass(i, on); }, s.refused, s.mix == 0 || s.refused);
        add(say("Enregistrer les réglages", "Save settings"), [this, i] { s_->capture(i); }, s.saving);
      } else if (!s.loading) {
        add(say("Réessayer", "Retry"), [this, i, p = s.plugin] { load(i, p); });
      }
      add(say("Retirer", "Remove"), [this, i] { unload(i); });
    }
    items.push_back(menuSeparator());
    add(scanning() ? say("Analyse…", "Scanning…") : say("Rechercher les VST3", "Scan for VST3"), [this] { scan(); }, scanning());
    add(say("Ajouter un dossier…", "Add folder…"), [this] { addFolder(); });
    if (!list().empty()) items.push_back(menuSeparator());
    for (const auto& p : list()) {
      const bool bad = s_->suspect(i, p.path);
      add(p.name, [this, i, p] { load(i, p); }, s.loading, same(p, s.plugin), (bad ? "⚠ " : "") + p.vendor);
    }
  }
  s_->app.ui.menu(x, y, std::move(items), 290);
}

namespace {
// The shared App declaration is integrated separately. Keep the module and
// its offline tests buildable until the application owns its Plugins instance.
template <class Application>
Plugins* pluginManager(Application& app) {
  if constexpr (requires { app.plugins.get(); }) return app.plugins.get();
  else return nullptr;
}
}  // namespace

float pluginSettingsHeight(App& app) {
  const auto* manager = pluginManager(app);
  return manager ? (manager->enabled() ? 76.f : 38.f) : 0.f;
}
void pluginSettings(App& app, Ui& u, const Rect& r) {
  auto* manager = pluginManager(app);
  if (!manager) return;
  Plugins& p = *manager;
  bool on = p.enabled();
  const float half = std::max(1.f, (r.w - 6.f) * 0.5f);
  if (button(u, makeId("vst.enabled"), {r.x, r.y + 3, r.w, 30}, on ? say("VST3 activés", "VST3 enabled") : say("Activer les VST3", "Enable VST3"), {}, on))
    p.setEnabled(!on);
  if (!p.enabled()) return;
  const std::string label = p.scanning() ? say("Analyse…", "Scanning…") : std::string(say("Rechercher", "Scan")) + " (" + std::to_string(p.list().size()) + ")";
  if (button(u, makeId("vst.scan"), {r.x, r.y + 41, half, 30}, label)) p.scan();
  if (button(u, makeId("vst.folder"), {r.x + half + 6, r.y + 41, half, 30}, say("Ajouter un dossier…", "Add folder…"))) p.addFolder();
}

}  // namespace omapp
