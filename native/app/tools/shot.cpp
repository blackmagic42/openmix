// Runs the interface off screen with a silent sound card, from the command line:
// pictures of it, tests of what the mouse and the keyboard do, times (owner: app).
//
//   openmix_shot [size W H] [scale S] [data DIR] [folder DIR] [lang fr] [decks N] then, in order:
//     load D FILE   play D   wait SECONDS   analysed SECONDS (at most)   active D
//     move X Y   click X Y   double X Y   right X Y   drag X Y X2 Y2   wheel X Y NOTCHES   key NAME   text WORDS
//     gamepad N ROW COLUMN MODE   select N DECK   side N R (1 = R2, -1 = L2)
//     studio   settings   help   state   bench PICTURES   shot FILE.png
//     twins (the places with the same name: none is right)
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <map>
#include <thread>

#include "control/controllers.h"
#include "gfx/win/d3d11.h"
#include "gfx/win/png.h"
#include "sys/win/win.h"
#include "view/app.h"

using namespace omapp;

namespace {

double realTime() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

const std::map<std::string, int> kKeys = {
    {"space", key::Space}, {"enter", key::Enter}, {"escape", key::Escape}, {"up", key::Up}, {"down", key::Down}, {"left", key::Left}, {"right", key::Right},
    {"pageup", key::PageUp}, {"pagedown", key::PageDown}, {"home", key::Home}, {"end", key::End}, {"tab", key::Tab}, {"delete", key::Delete}, {"backspace", key::Backspace},
    {"f1", key::F1}, {"f2", key::F2}, {"f3", key::F3}, {"f4", key::F4}, {"f5", key::F5}, {"f6", key::F6}, {"f7", key::F7}, {"f8", key::F8}, {"f9", key::F9}};

struct Stage {
  float width = 1720, height = 990, scale = 1;
  std::string folder, language = "fr";
  int decks = 0;
  AppOptions options;
  Host host;
  std::unique_ptr<TextEngine> text;
  std::unique_ptr<DrawList> list;
  std::unique_ptr<Ui> u;
  std::unique_ptr<Renderer> renderer;
  std::unique_ptr<App> app;

  int px(float v) const { return static_cast<int>(std::lround(v * scale)); }

  bool open() {
    std::string err;
    host.wake = [] {};
    host.frame = true;
    if (options.dataDir.empty()) options.dataDir = sys::join(sys::exeFolder(), "shot-data");
    options.tempDir = sys::join(options.dataDir, "temp");
    options.helper = sys::exePath();
    options.libraryFolder = folder;
    options.engine.nullDevice = true;
    options.engine.nullConfig.sampleRate = 48000;
    options.engine.nullConfig.channels = 2;
    options.engine.nullConfig.blockFrames = 480;
    options.engine.nullConfig.realtime = true;
    text = createTextEngine(&err);
    if (text) renderer = createD3D11Renderer(nullptr, px(width), px(height), &err);
    if (!renderer) return fail(err);
    list = std::make_unique<DrawList>(*text);
    u = std::make_unique<Ui>(*list);
    u->resize(width, height, scale);
    // The language is a setting: it is there before the start.
    sys::makeDirs(options.dataDir);
    MainQueue queue;
    Saver saver(queue);
    Settings s(saver);
    s.open(sys::join(options.dataDir, "settings.json"));
    s.setText("lang", language);
    s.setText("ownFolder", sys::join(options.dataDir, "OpenMix"));
    saver.finish();
    app = std::make_unique<App>(*u, host, options);
    if (!app->start(&err)) return fail(err);
    app->setRenderer(renderer.get());
    if (decks) app->setDeckCount(decks);
    picture();
    return true;
  }
  static bool fail(const std::string& err) {
    std::printf("%s\n", err.c_str());
    return false;
  }

  void picture() {
    app->shown = app->mix.now();
    app->picture();
  }
  bool wait(double seconds, const std::function<bool()>& done = {}) {
    const double end = realTime() + seconds;
    while (realTime() < end) {
      picture();
      if (done && done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(done ? 1 : 8));
    }
    return !done;
  }

  void event(Event::Type type, int button = 0) {
    Event e;
    e.type = type;
    e.button = button;
    app->input(e);
  }
  void click(float x, float y, int button = 0) {
    u->mouseMoved(x, y);
    event(Event::Press, button);
    event(Event::Release, button);
    picture();
  }
  void drag(float x, float y, float x2, float y2, bool letGo) {
    u->mouseMoved(x, y);
    event(Event::Press);
    for (int i = 1; i <= 8; i++) {
      u->mouseMoved(x + (x2 - x) * static_cast<float>(i) / 8, y + (y2 - y) * static_cast<float>(i) / 8);
      picture();
      std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    if (letGo) event(Event::Release);
    picture();
  }
  void press(const std::string& name) {
    Event e;
    const auto known = kKeys.find(name);
    e.key = known != kKeys.end() ? known->second : name.empty() ? 0 : name[0] >= 'a' && name[0] <= 'z' ? name[0] - 32 : name[0];
    e.code = e.key;
    e.type = Event::KeyDown;
    app->input(e);
    e.type = Event::KeyUp;
    app->input(e);
    picture();
  }
  void write(const std::string& words) {
    Event e;
    e.type = Event::Text;
    e.text = words;
    app->input(e);
    picture();
  }

  bool load(int d, const std::string& file) {
    sys::Entry entry;
    if (!sys::info(file, entry)) return fail("no file " + file);
    const double from = realTime();
    app->load(d, trackOf(entry));
    if (!wait(30, [&] { return app->deck(d).loaded && !app->at(d).coming; })) return state(), fail("not loaded: " + file);
    const double ready = realTime();
    const bool drawn = wait(30, [&] { return app->deck(d).wave != nullptr; });
    std::printf("deck %d: ready in %.0f ms, waveform in %.0f ms%s\n", d + 1, (ready - from) * 1000, (realTime() - from) * 1000, drawn ? "" : " (none)");
    return true;
  }
  void state() const {
    for (int d = 0; d < kDecks; d++) {
      const Deck& k = app->deck(d);
      std::printf("deck %d: %s%s %s at %.3f of %.2f s, %.2f BPM x %.4f, volume %.2f%s%s%s\n", d + 1, k.loaded ? "" : "empty ", k.playing ? "playing" : "stopped",
                  app->nameOf(d).c_str(), k.currentTime(), k.duration, k.bpm(), k.tempo, k.volume, k.synced ? ", synced" : "", k.looping ? ", loop" : "", k.pfl ? ", phones" : "");
    }
    const App::Message* const m = app->message();
    std::printf("status: %s\nmessage: %s\nlist: %zu rows, row %d\n", app->durable().c_str(), m ? m->text.c_str() : "", app->browser->rows().size(), app->browser->selected());
  }
  void twins() {
    Ui::Places places;
    u->places = &places;
    picture();
    u->places = nullptr;
    const auto found = omapp::twins(places);
    std::printf("%zu places, %zu twins\n", places.size(), found.size());
    for (const auto& [a, b] : found) std::printf("  %g %g %g x %g   and   %g %g %g x %g\n", a.x, a.y, a.w, a.h, b.x, b.y, b.w, b.h);
  }
  void bench(int pictures) {
    double total = 0, worst = 0;
    for (int i = 0; i < pictures; i++) {
      const double t = realTime();
      picture();
      const double spent = realTime() - t;
      total += spent;
      worst = std::max(worst, spent);
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    std::printf("%d pictures: %.3f ms on average, %.3f ms at worst\n", pictures, total / pictures * 1000, worst * 1000);
  }
  bool shot(const std::string& file) {
    std::vector<uint8_t> bgra;
    std::string err;
    picture();
    if (!renderer->capture(*list, bgra)) return fail("no picture");
    if (!writePng(file, bgra.data(), px(width), px(height), &err)) return fail(err);
    std::printf("%s\n", file.c_str());
    return true;
  }
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc > 1 && std::wcscmp(argv[1], L"--analyse") == 0) return runHelper();
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  Stage s;
  int at = 1;
  const auto word = [&] { return at < argc ? win::utf8(argv[at++]) : std::string(); };
  const auto number = [&] { return std::atof(word().c_str()); };
  const auto place = [&] { return static_cast<float>(number()); };
  const auto option = [&](const std::string& name) {
    if (name == "size") s.width = place(), s.height = place();
    else if (name == "scale") s.scale = place();
    else if (name == "data") s.options.dataDir = word();
    else if (name == "folder") s.folder = word();
    else if (name == "lang") s.language = word();
    else if (name == "decks") s.decks = static_cast<int>(number());
    else return false;
    return true;
  };
  std::string verb = word();
  while (option(verb)) verb = word();
  if (!s.open()) return 1;

  bool ok = true;
  for (; ok && !verb.empty(); verb = word()) {
    App& app = *s.app;
    if (verb == "load") {
      const int d = static_cast<int>(number());
      ok = s.load(d, word());
    } else if (verb == "play") {
      app.play(static_cast<int>(number()));
      s.picture();
    } else if (verb == "active") {
      app.setActive(static_cast<int>(number()));
    } else if (verb == "wait") {
      s.wait(number());
    } else if (verb == "analysed") {
      s.wait(number(), [&] { return app.analyser->remaining() == 0; });
    } else if (verb == "move") {
      const float x = place(), y = place();
      s.u->mouseMoved(x, y);
      s.picture();
    } else if (verb == "click" || verb == "double" || verb == "right") {
      const float x = place(), y = place();
      s.click(x, y, verb == "right" ? 1 : 0);
      if (verb == "double") s.click(x, y);
    } else if (verb == "drag" || verb == "hold") {
      const float x = place(), y = place(), x2 = place(), y2 = place();
      s.drag(x, y, x2, y2, verb == "drag");
    } else if (verb == "wheel") {
      const float x = place(), y = place();
      s.u->mouseMoved(x, y);
      Event e;
      e.type = Event::Wheel;
      e.wheel = place();
      app.input(e);
    } else if (verb == "key") {
      s.press(word());
    } else if (verb == "text") {
      s.write(word());
    } else if (verb == "gamepad") {
      GamepadManager& pads = app.controllers->gamepads();
      const int player = static_cast<int>(number()) - 1, row = static_cast<int>(number()), column = static_cast<int>(number());
      const auto mode = static_cast<GamepadPadMode>(static_cast<int>(number()));
      pads.update(player, "Xbox Controller", {}, app.now());
      if (GamepadPlayer* const p = pads.player(player)) p->cur = {row, column}, p->mode = mode;
      s.picture();
    } else if (verb == "side") {
      GamepadPlayer* const p = app.controllers->gamepads().player(static_cast<int>(number()) - 1);
      const int side = static_cast<int>(number());
      if (p) app.controllers->gamepadDeck().gamepadSide(*p, side);
      s.picture();
    } else if (verb == "select") {
      const int player = static_cast<int>(number()) - 1;
      app.selectDeck(static_cast<int>(number()), player);
      s.picture();
    } else if (verb == "studio") {
      app.openStudio(!app.studioOpen);
    } else if (verb == "settings") {
      app.showSettings();
    } else if (verb == "help") {
      app.showHelp();
    } else if (verb == "state") {
      s.state();
    } else if (verb == "twins") {
      s.twins();
    } else if (verb == "bench") {
      s.bench(static_cast<int>(number()));
    } else if (verb == "shot") {
      ok = s.shot(word());
    } else {
      ok = Stage::fail("unknown: " + verb);
    }
  }
  s.app->setRenderer(nullptr);
  s.app->stop();
  return ok ? 0 : 1;
}
