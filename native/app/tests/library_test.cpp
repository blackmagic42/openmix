// What is remembered, when its file is damaged, emptied or gone.
#include <filesystem>
#include <string>
#include <vector>

#include "model/library.h"
#include "model/settings.h"
#include "om_test.h"

using namespace omapp;

namespace {

struct Folder {
  std::string path, file;
  explicit Folder(const char* name) : path((std::filesystem::temp_directory_path() / name).string()), file(sys::join(path, "library.jsonl")) {
    sys::removeTree(path);
    sys::makeDirs(path);
  }
  ~Folder() { sys::removeTree(path); }

  std::string read(const std::string& name) const {
    std::string text;
    sys::readFile(sys::join(path, name), text);
    return text;
  }
  void write(const std::string& name, std::string_view text) const { OM_CHECK(sys::writeFile(sys::join(path, name), text)); }
  int aside() const {
    std::vector<sys::Entry> all;
    sys::list(path, all);
    int n = 0;
    for (const sys::Entry& e : all) n += e.name.find(".damaged-") != std::string::npos ? 1 : 0;
    return n;
  }
};

// One launch of the application, as far as the library is concerned.
struct Launch {
  MainQueue main;
  Workers workers{main, 1};
  Saver saver{main};
  Library library{main, workers, saver};
  explicit Launch(const Folder& f) { library.open(f.path); }
  void learn(const std::string& key, double bpm) {
    library.edit(key, [&](Known& k) { k.version = kAnalysisVersion, k.bpm = bpm; });
  }
  double bpm(const std::string& key) const {
    const KnownPtr k = library.known(key);
    return k ? k->bpm : 0;
  }
  Library::Issue::Kind issue() const { return library.issue().kind; }
};

// Two tracks and a playlist, then a second launch: the backup is made.
void twoLaunches(const Folder& f) {
  {
    Launch first(f);
    first.learn("a", 120);
    first.learn("b", 130);
    first.library.addPlaylist("Samedi");
  }
  Launch second(f);
  OM_CHECK(second.issue() == Library::Issue::None && second.library.size() == 2);
}

}  // namespace

OM_TEST(library_remembers_and_keeps_a_backup) {
  const Folder f("openmix-library-1");
  {
    Launch first(f);
    OM_CHECK(first.library.empty() && first.issue() == Library::Issue::None && !first.library.readOnly());
    first.learn("a", 120);
    first.learn("a", 121);
    first.learn("b", 130);
    first.library.forget("b");
    first.library.addPlaylist("Samedi");
  }
  {
    Launch second(f);
    OM_CHECK(second.bpm("a") == 121 && second.library.size() == 1);
    OM_CHECK(second.library.playlists.size() == 1 && second.library.playlists[0]->name == "Samedi");
    OM_CHECK(second.issue() == Library::Issue::None);
  }
  OM_CHECK(!f.read("library.jsonl").empty() && f.read("library.jsonl") == f.read("library.jsonl.bak"));
  OM_CHECK(f.aside() == 0);
}

OM_TEST(library_drops_the_line_that_was_being_written) {
  const Folder f("openmix-library-2");
  twoLaunches(f);
  OM_CHECK(sys::appendFile(f.file, "{\"k\":\"c\",\"bpm\":14"));
  {
    Launch third(f);
    OM_CHECK(third.issue() == Library::Issue::None && third.library.size() == 2);
    third.learn("d", 150);
  }
  OM_CHECK(f.read("library.jsonl").find("\"c\"") == std::string::npos);
  Launch fourth(f);
  OM_CHECK(fourth.issue() == Library::Issue::None && fourth.library.size() == 3 && fourth.bpm("d") == 150);
  OM_CHECK(f.aside() == 0);
}

OM_TEST(library_fills_a_damaged_line_from_the_backup) {
  const Folder f("openmix-library-3");
  twoLaunches(f);
  {
    Launch third(f);
    third.learn("c", 140);
  }
  std::string text = f.read("library.jsonl");
  const size_t at = text.find("{\"k\":\"a\"");
  OM_CHECK(at != std::string::npos);
  text.replace(at, 5, "#####");
  f.write("library.jsonl", text);
  {
    Launch fourth(f);
    OM_CHECK(fourth.issue() == Library::Issue::Repaired && !fourth.library.issue().aside.empty());
    OM_CHECK(fourth.bpm("a") == 120 && fourth.bpm("b") == 130 && fourth.bpm("c") == 140);
    OM_CHECK(fourth.library.playlists.size() == 1);
  }
  OM_CHECK(f.aside() == 1);
  Launch fifth(f);
  OM_CHECK(fifth.issue() == Library::Issue::None && fifth.library.size() == 3);
}

// What a power cut leaves: a file with its size and nothing in it, or no size at all.
OM_TEST(library_comes_back_from_its_backup) {
  const Folder f("openmix-library-4");
  twoLaunches(f);
  for (const std::string& left : {std::string(5000, '\0'), std::string(), std::string("not a library\n")}) {
    f.write("library.jsonl", left);
    {
      Launch again(f);
      OM_CHECK(again.issue() == Library::Issue::Restored && again.library.issue().date > 0);
      OM_CHECK(again.library.issue().aside.empty() == left.empty());
      OM_CHECK(again.bpm("a") == 120 && again.bpm("b") == 130 && again.library.playlists.size() == 1);
    }
    OM_CHECK(!f.read("library.jsonl").empty() && f.read("library.jsonl") == f.read("library.jsonl.bak"));
  }
  OM_CHECK(sys::removeFile(f.file));
  {
    Launch again(f);
    OM_CHECK(again.issue() == Library::Issue::Restored && again.library.size() == 2);
  }
  Launch last(f);
  OM_CHECK(last.issue() == Library::Issue::None && last.library.size() == 2);
}

OM_TEST(library_says_when_nothing_is_left) {
  const Folder f("openmix-library-5");
  f.write("library.jsonl", std::string(300, '\0'));
  {
    Launch first(f);
    OM_CHECK(first.issue() == Library::Issue::Lost && first.library.empty() && !first.library.readOnly());
    first.learn("a", 120);
  }
  OM_CHECK(f.aside() == 1);
  Launch second(f);
  OM_CHECK(second.issue() == Library::Issue::None && second.bpm("a") == 120);
}

OM_TEST(settings_come_back_from_their_backup) {
  const Folder f("openmix-settings");
  const std::string file = sys::join(f.path, "settings.json");
  const auto launch = [&](const std::function<void(Settings&)>& body) {
    MainQueue main;
    Saver saver(main);
    Settings s(saver);
    s.open(file);
    body(s);
  };
  launch([](Settings& s) { s.setText("lang", "fr"), s.setText("account", "secret"); });
  OM_CHECK(f.read("settings.json") == f.read("settings.json.bak"));
  for (const std::string& left : {std::string(400, '\0'), std::string(), std::string("{\"lang\":")}) {
    f.write("settings.json", left);
    launch([](Settings& s) { OM_CHECK(s.text("lang") == "fr"); });
    OM_CHECK(f.read("settings.json") == f.read("settings.json.bak"));
  }
  OM_CHECK(sys::removeFile(file));
  launch([](Settings& s) {
    OM_CHECK(s.text("lang") == "fr");
    s.setText("account", "");
  });
  // What is forgotten is not kept in the backup either.
  OM_CHECK(f.read("settings.json.bak").find("secret") == std::string::npos);
  launch([](Settings& s) { OM_CHECK(s.text("lang") == "fr" && s.text("account").empty()); });
}
