// What the application finds when it starts: data to erase, the library and the mixes of the Electron version.
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>

#include "cloud/soundcloud.h"
#include "om/recorder.h"
#include "om_test.h"
#include "stage.h"
#include "sys/tasks.h"
#include "sys/win/win.h"
#include "view/app.h"
#include "view/privacy.h"

#include <dpapi.h>

using namespace omapp;

namespace {

struct Place {
  std::string root, data, old;
  explicit Place(const char* name) : root((std::filesystem::temp_directory_path() / name).string()), data(sys::join(root, "data")), old(sys::join(root, "old")) {
    sys::removeTree(root);
    sys::makeDirs(data);
    sys::makeDirs(old);
  }
  ~Place() { sys::removeTree(root); }

  static void write(const std::string& dir, const std::string& name, std::string_view text = "x") {
    sys::makeDirs(dir);
    OM_CHECK(sys::writeFile(sys::join(dir, name), text));
  }
  static bool has(const std::string& dir, const std::string& name) { return sys::exists(sys::join(dir, name)); }
  static void mix(const std::string& dir, const std::string& name) {
    write(sys::join(dir, "recordings"), name, om::wavHeader(om::RecFormat::S16, 48000, 2, 4000) + std::string(4000, '\0'));
  }
  void oldLibrary() const { write(old, "library.json", R"({"C:\\Music\\a.mp3":{"bpm":124},"C:\\Music\\b.mp3":{"bpm":90}})"); }
};

// One start of the application, without a sound card nor a window.
struct Start {
  Stage stage;
  Host host;
  App app;

  static AppOptions options(const Place& p) {
    AppOptions o;
    o.dataDir = o.engine.dataDir = p.data;
    o.tempDir = sys::join(p.data, "temp");
    o.electronCache = sys::join(p.old, "library.json");
    o.openDevice = false;
    o.engine.nullDevice = o.engine.nullConfig.realtime = true;
    return o;
  }
  explicit Start(const Place& p) : app(stage.u, host, options(p)) {
    std::string error;
    OM_CHECK(app.start(&error));
  }
  // What comes from the other threads: false when it did not come in `seconds`.
  template <class F>
  bool comes(F&& seen, double seconds = 5) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!seen() && std::chrono::steady_clock::now() < end) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      app.picture();
    }
    return seen();
  }
  bool says(const std::string& words) const { return app.message() && app.message()->text.find(words) != std::string::npos; }
};

}  // namespace

OM_TEST(erasing_keeps_the_mixes_and_the_music) {
  const Place p("openmix-start-1");
  Place::write(p.data, "library.jsonl");
  Place::write(p.data, "settings.json");
  Place::write(sys::join(p.data, "stems"), "a.wav");
  Place::write(sys::join(p.data, "bin"), "yt-dlp.exe");
  Place::write(sys::join(p.data, "music"), "a.mp3");
  Place::mix(p.data, "Samedi.wav");
  OM_CHECK(!wipeIfAsked(p.data) && Place::has(p.data, "library.jsonl"));  // not asked

  Place::write(p.data, "wipe-pending", sys::join(p.data, "music") + "\n" + sys::join(p.root, "elsewhere") + "\n");
  OM_CHECK(wipeIfAsked(p.data));
  OM_CHECK(!Place::has(p.data, "library.jsonl") && !Place::has(p.data, "settings.json") && !Place::has(p.data, "stems") && !Place::has(p.data, "wipe-pending"));
  OM_CHECK(Place::has(sys::join(p.data, "bin"), "yt-dlp.exe") && Place::has(sys::join(p.data, "music"), "a.mp3"));
  OM_CHECK(Place::has(sys::join(p.data, "recordings"), "Samedi.wav"));
  OM_CHECK(!wipeIfAsked(p.data));  // once
}

OM_TEST(folders_with_their_own_icon_are_listed) {
  const Place p("openmix-start-icon");
  const auto mark = [&](const std::string& name, DWORD attributes) {
    OM_CHECK(SetFileAttributesW(omapp::win::wide(sys::join(p.data, name)).c_str(), attributes) != 0);
  };
  Place::write(sys::join(p.data, "Echo.vst3"), "desktop.ini");
  Place::write(sys::join(p.data, "private"), "x");
  Place::write(p.data, "desktop.ini");
  mark("Echo.vst3", FILE_ATTRIBUTE_SYSTEM);
  mark("private", FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
  mark("desktop.ini", FILE_ATTRIBUTE_SYSTEM);
  std::vector<sys::Entry> found;
  OM_CHECK(sys::list(p.data, found) && found.size() == 1 && found[0].dir && found[0].name == "Echo.vst3");
  for (const char* name : {"Echo.vst3", "private", "desktop.ini"}) mark(name, FILE_ATTRIBUTE_NORMAL);
}

OM_TEST(uninstalling_erases_the_same) {
  const Place p("openmix-start-7");
  Place::write(p.data, "library.jsonl");
  Place::write(p.data, "openmix.log");
  Place::write(sys::join(p.data, "sc-cache"), "1.m4a");
  Place::write(sys::join(p.data, "bin"), "yt-dlp.exe");
  Place::write(sys::join(p.data, "music"), "a.mp3");
  const Json folder = Json::string(sys::join(p.data, "music"));
  Place::write(p.data, "settings.json", R"({"lang":"fr","ownFolder":)" + om::json::stringify(folder) + "}");
  OM_CHECK(eraseData(p.data));
  std::vector<sys::Entry> left;
  OM_CHECK(sys::list(p.data, left) && left.size() == 1 && left[0].name == "music" && Place::has(left[0].path, "a.mp3"));

  Place::mix(p.data, "Samedi.wav");
  OM_CHECK(eraseData(p.data) && Place::has(sys::join(p.data, "recordings"), "Samedi.wav"));
  OM_CHECK(!eraseData(sys::join(p.root, "nowhere")));
}

OM_TEST(start_takes_over_the_old_library_once) {
  const Place p("openmix-start-2");
  p.oldLibrary();
  {
    Start first(p);
    OM_CHECK(first.comes([&] { return first.app.settings.flag("electronTaken", false); }));
    OM_CHECK(first.app.library.size() == 2);
    first.app.library.forget("C:\\Music\\a.mp3");
  }
  Start second(p);
  OM_CHECK(second.app.library.size() == 1);
}

OM_TEST(start_does_not_bring_back_what_was_erased) {
  const Place p("openmix-start-3");
  p.oldLibrary();
  Place::write(p.data, "wipe-pending");
  {
    Start first(p);
    OM_CHECK(!first.comes([&] { return !first.app.library.empty(); }, 0.3));
  }
  Start second(p);  // nor the next time
  OM_CHECK(!second.comes([&] { return !second.app.library.empty(); }, 0.3));
}

OM_TEST(start_takes_over_the_old_accounts_once) {
  const Place p("openmix-start-9");
  std::string secret;
  for (int i = 0; i < 32; i++) secret += static_cast<char>(i);
  DATA_BLOB in{32, reinterpret_cast<BYTE*>(secret.data())}, out{};
  OM_CHECK(CryptProtectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out));
  const std::string key = base64("DPAPI" + std::string(reinterpret_cast<const char*>(out.pbData), out.cbData));
  LocalFree(out.pbData);
  // "a sign-in of the old version", sealed with that key by another program (OpenSSL).
  const std::string sealed = "djEwb3Blbm1peCBub25jJJjndXm91w9MICN5skZ6DVqel3gI4Reb+LEg2VED/HorRkBZijN8Ok1gaSg=";
  Place::write(p.old, "Local State", R"({"os_crypt":{"encrypted_key":")" + key + R"("}})");
  Place::write(p.old, "turbo-settings.json", R"({"scAccounts":[{"id":"a-1","name":"Moi","owner":true,"tokenEnc":")" + sealed +
                                                 R"("},{"id":"a-2","name":"Pote","tokenEnc":"djEwAAAA"},{"id":"a-3","name":"Zoe","tokenEnc":")" + sealed + R"("}]})");
  Place::write(p.data, "settings.json", R"({"scAccounts":[{"id":"77","name":"Zoe","owner":false,"token":"new"}]})");  // signed in again meanwhile
  {
    Start first(p);
    const Json& all = first.app.settings.json("scAccounts");
    OM_CHECK(all.size() == 3 && all.at(0)["id"].asString() == "a-3" && all.at(0)["token"].asString() == "new");
    OM_CHECK(all.at(1)["id"].asString() == "a-1" && all.at(1)["owner"].asBool() && all.at(2)["name"].asString() == "Pote");
    std::string token;
    OM_CHECK(scUnseal(unbase64(all.at(1)["token"].asString()), token) && token == "a sign-in of the old version");
    OM_CHECK(all.at(2)["token"].asString().empty());  // unreadable: to sign in again
    first.app.soundCloud->start();
    OM_CHECK(first.comes([&] { return first.app.soundCloud->accounts().size() == 3; }));
    const auto accounts = first.app.soundCloud->accounts();
    OM_CHECK(accounts.size() == 3 && !accounts[1].expired && accounts[1].owner && accounts[2].expired);
    first.app.settings.set("scAccounts", Json::array());  // removed by the DJ
  }
  Start second(p);
  OM_CHECK(second.app.settings.json("scAccounts").size() == 0);
}

OM_TEST(start_offers_the_mixes_without_a_place) {
  const Place p("openmix-start-4");
  Place::mix(p.old, "Ancien.wav");
  {
    Start first(p);
    OM_CHECK(first.comes([&] { return first.says("Ancien.wav"); }));
  }
  Place::mix(p.data, "Nouveau.wav");
  Start second(p);
  OM_CHECK(second.comes([&] { return second.says("Nouveau.wav"); }));
  OM_CHECK(Place::has(sys::join(p.old, "recordings"), "Ancien.wav"));  // only looked at
}

OM_TEST(start_keeps_the_last_five_crashes) {
  const Place p("openmix-start-5");
  const auto name = [](int day) { return "crash-2026120" + std::to_string(day) + "-101500.dmp"; };
  for (int day = 1; day <= 7; day++) Place::write(p.data, name(day));
  Place::write(p.data, "crash-notes.txt");
  const Start start(p);
  for (int day = 1; day <= 7; day++) OM_CHECK(Place::has(p.data, name(day)) == (day > 2));
  OM_CHECK(Place::has(p.data, "crash-notes.txt"));
}

OM_TEST(no_two_widgets_have_the_same_name) {
  const Place p("openmix-start-8");
  Start s(p);
  Ui& u = s.stage.u;
  u.resize(1720, 990, 1);
  Ui::Places places;
  u.places = &places;
  const auto alone = [&](const char* page) {
    s.app.picture();
    const auto found = twins(places);
    for (const auto& [a, b] : found) std::printf("%s: %g %g %g x %g and %g %g %g x %g\n", page, a.x, a.y, a.w, a.h, b.x, b.y, b.w, b.h);
    return places.size() > 100 && found.empty();
  };
  s.app.setDeckCount(2);
  OM_CHECK(alone("2 decks"));
  s.app.setDeckCount(4);
  for (const PadMode m : {PadMode::Jump, PadMode::Loop, PadMode::Cue, PadMode::Key, PadMode::Fx, PadMode::Sampler}) {
    for (int d = 0; d < kDecks; d++) s.app.setPadMode(d, m);
    OM_CHECK(alone("pads"));
  }
  s.app.showSettings();
  OM_CHECK(alone("settings"));
  u.closeDialog();

  s.app.showHelp();
  OM_CHECK(alone("help"));
  Event e;
  u.mouseMoved(860, 500);  // its frame is not a button
  for (const Event::Type type : {Event::Press, Event::Release}) e.type = type, s.app.input(e);
  OM_CHECK(u.dialogOpen());
  u.closeDialog();
  OM_CHECK(!u.dialogOpen());

  s.app.openStudio(true);
  OM_CHECK(alone("studio"));
}

OM_TEST(log_does_not_grow_for_ever) {
  const Place p("openmix-start-6");
  const std::string path = sys::join(p.data, "openmix.log");
  const std::string line(size_t{64} << 10, 'x');
  setLogFile(path);
  for (int i = 0; i < 100; i++) logLine(line);
  setLogFile(path);  // the next session goes on in the same file
  for (int i = 0; i < 20; i++) logLine(line);
  logLine("the last one");
  setLogFile("");
  std::vector<sys::Entry> files;
  OM_CHECK(sys::list(p.data, files) && files.size() == 2);
  for (const sys::Entry& f : files) OM_CHECK(f.size <= (uint64_t{2} << 20) + 2 * line.size());
  std::string text;
  OM_CHECK(sys::readFile(path, text) && text.find("the last one") != std::string::npos);
}
