// The application: everything a gesture can do, whoever makes it - the mouse,
// the keyboard, a MIDI controller, a gamepad or a phone (owner: app).
//
// The views (top_bar, waves, deck_panel, mixer_panel, library_panel) are
// functions that draw a part of the window from here and call these actions;
// they keep nothing themselves.
#pragma once

#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "model/analyser.h"
#include "model/browser.h"
#include "model/library.h"
#include "model/mix.h"
#include "model/settings.h"
#include "model/text.h"
#include "phone/phone.h"
#include "sys/tasks.h"
#include "ui/ui.h"
#include "ui/widgets.h"

namespace omapp {

class Controllers;
class SoundCloud;
class Downloads;
class Separator;
class Plugins;
class Session;
namespace studio { class Editor; }

constexpr int kPads = 10;
enum class PadMode : uint8_t { Jump, Loop, Cue, Key, Fx, Sampler };
constexpr int kPadModes = 6;
constexpr double kTempoRanges[3] = {0.06, 0.16, 0.5};  // the last one is WIDE
constexpr double kPadJumps[kPads] = {-2, -1, -0.5, -0.25, -0.125, 0.125, 0.25, 0.5, 1, 2};  // bars
constexpr double kPadLoops[kPads] = {0, 0, 0, 0, 0, 1, 2, 4, 8, 16};                        // beats; IN, OUT and EXIT before
constexpr int kPadKeys[kPads] = {-5, -4, -3, -2, -1, 1, 2, 3, 4, 5};                        // semitones

// The effects held on the pads.
struct PadFx {
  const char* label;
  enum Kind : uint8_t { Roll, Unit, Brake, Backspin } kind;
  Mix::PadPreset preset;
  double dry;  // level of the track while it is held
};
extern const std::array<PadFx, kPads> kPadFx;

// What the drags of the interface carry.
enum DragKind : unsigned { kDragTracks = 1, kDragUrl = 2 };
struct DragTracks {
  std::vector<TrackPtr> tracks;
  std::shared_ptr<Playlist> from;  // null: not from a playlist
};

// What the interface knows of a deck, besides its state in the mix.
struct DeckView {
  TrackPtr track;         // on the deck
  TrackPtr coming;        // being read
  std::string notice;     // shown instead of the title: loading, error
  std::string file;       // what the deck plays: its own file, or a copy of it
  std::string temporary;  // the file converted for `track`, "" = its own
  std::string comingFile;  // and for `coming`
  std::string comingCopy;  // `coming`, in the cache of SoundCloud
  uint32_t request = 0;   // of the last load
  double askedAt = 0;     // when its file was asked for
  uint32_t scRequest = 0;  // of SoundCloud: `coming` is being fetched
  std::function<void(bool ok)> restored;  // the session waits for `coming`
  std::vector<TrackPtr> queue;

  PadMode padMode = PadMode::Jump;
  double padScale = 1;       // strength of the jumps and loops, ½ and ×2
  double tempoRange = 0.16;
  std::array<double, kPads> padUntil{};  // end of the light of a press
  std::array<Color, kPads> padColor{};
  int fxHeld = -1;           // effect held on a pad
  std::array<uint8_t, kPads> cuePlayers{};  // who set or used each cue, one bit per player
  int loopPlayer = -1;       // who holds the loop, -1 = nobody
  bool cueHeld = false;
  double shakeUntil = 0;
  Meter meter;
  bool stemsLoading = false;
  std::string stemsTried;    // the file whose stems were last prepared without being asked for
  double cutVolume = -1;     // level before CUT, -1 = not cut
};

struct Sample {
  std::string path, name;
  enum State : uint8_t { Empty, Loading, Ready, Missing } state = Empty;
  uint32_t voice = 0;
};

struct AppOptions {
  std::string dataDir;        // settings, library
  std::string tempDir;        // files made for the engine
  std::string helper;         // this program, for the analysis; "" = none
  std::string electronCache;  // of the Electron version, taken over at the first start
  std::string libraryFolder;  // shown at the start instead of the last one
  om::EngineOptions engine;
  uint32_t traces = 0;        // sys/trace.h; 0 = what the settings say
  bool openDevice = true;
};

// The window, for the interface.
struct Host {
  std::function<void()> wake;  // any thread: something waits for the interface
  bool maximized = false, focused = true;
  bool frame = false;          // the views draw the buttons of the window
  int hotButton = 0;           // 1 minimize, 2 maximize, 3 close: under the mouse
  int pressedButton = 0;
};

class App {
 public:
  App(Ui& ui, Host& host, AppOptions options);
  ~App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Opens the settings, the library and the engine; false when the engine cannot start.
  bool start(std::string* err);
  void stop();
  void setRenderer(Renderer* r);  // null while there is none

  Ui& ui;
  Host& host;
  const AppOptions options;
  MainQueue main;
  Workers workers{main, 4};
  Saver saver{main};
  Settings settings{saver};
  Library library{main, workers, saver};
  Mix mix{main, workers};
  std::unique_ptr<Browser> browser;
  std::unique_ptr<Analyser> analyser;
  std::unique_ptr<SoundCloud> soundCloud;
  std::unique_ptr<Downloads> downloads;      // and the search on the web
  std::unique_ptr<Separator> separator;      // of the stems
  std::unique_ptr<Plugins> plugins;
  std::unique_ptr<studio::Editor> studioEditor;
  bool studioOpen = false, studioPinned = false;  // pinned: its row stays among the waveforms
  std::unique_ptr<Controllers> controllers;  // MIDI and gamepads
  std::unique_ptr<Phone> phone;              // console on a phone, requests of the audience
  std::unique_ptr<Session> session;          // the decks as they were left
  Renderer* renderer = nullptr;

  // ---- one picture
  // Everything that waited, the state of the engine; before each picture and each gesture.
  void update();
  void input(const Event& e);  // a gesture: done at once, in the same block of the engine
  void picture();              // draws in ui.d
  void letGo();                // the window lost the keyboard: the keys held are released
  // The whole interface (a pass of the toolkit). `shown` = instant of the
  // engine's clock at which this picture will be seen.
  void walk();
  double shown = 0;
  bool animated() const;  // something moves: a picture is wanted at every refresh
  bool isCaption(float x, float y) const;  // the empty part of the top bar, which moves the window
  std::array<Rect, 3> windowButtons{};
  std::vector<Rect> barItems;  // what can be pressed in the top bar

  // ---- messages
  void status(const std::string& text);  // stays
  void flash(const std::string& text, double seconds = 4);
  void offer(const std::string& text, const std::string& action, std::function<void()> run);  // 20 s
  struct Message {
    std::string text, action;
    std::function<void()> run;
    double until = 0;
  };
  const std::string& durable() const { return durable_; }
  const Message* message() const { return now_ < message_.until ? &message_ : nullptr; }
  void copyStatus();

  // ---- dialogs (dialogs.cpp)
  void ask(const std::string& title, const std::string& text, std::function<void(const std::string&)> done);
  // The first answer is put forward: Enter gives it, unless it destroys something (`danger`) or deserves
  // a thought (`careful`). Returns the dialog it opened.
  int choose(const std::string& title, const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> answers,
             bool danger = false, bool careful = false);
  void showHelp();
  void showSettings();
  void openStudio(bool on);
  void pinStudio(bool on);
  // The boxes of the system, away from the interface, which keeps moving.
  void pickFiles(const std::string& title, const sys::FileFilter& filter, bool several, std::function<void(std::vector<std::string>)> done);
  void pickFolder(const std::string& title, const std::string& start, std::function<void(std::string)> done);

  // ---- decks (app_deck.cpp)
  std::array<DeckView, kDecks> view;
  std::array<Sample, kPads> samples;
  int active = 0;
  int deckCount = 4;
  Deck& deck(int d) { return mix.decks[static_cast<size_t>(d)]; }
  const Deck& deck(int d) const { return mix.decks[static_cast<size_t>(d)]; }
  DeckView& at(int d) { return view[static_cast<size_t>(d)]; }
  void setActive(int d);
  void setDeckCount(int n);
  void pressedIn(int d, const Rect& r);  // a press anywhere in a part of the deck makes it the active one

  void play(int d);
  void cueDown(int d);
  void cueUp(int d);
  void sync(int d);
  void toggleMaster(int d);
  void setTempo(int d, double rate);  // by hand: the sync lets go, but the leader takes the whole mix along
  void nudgeBpm(int d, double delta);  // of the deck, or of the leader of its group
  void scaleTempo(int d, double factor);
  void nudgeMasterBpm(int direction);
  double masterBpm() const;           // 0 = none
  int tempoMaster() const;            // the deck whose tempo is that of the mix, -1 = none
  double cleanTempo(int d) const;
  void putTempo(int d, double rate);
  double setMixTempo(int m, double rate);  // the BPM reached
  double heardBpm(int d) const;       // 0 = unknown
  void cycleTempoRange(int d);
  void setTempoRange(int d, double range);
  void askBpm(int d);

  void gridHere(int d);
  void gridScale(int d, double factor);
  void gridShift(int d, double seconds);
  void gridTune(int d, double bpm);
  void gridSaved(int d);  // after the shifts

  void setKey(int d, int semitones);
  void keySync(int d);
  void toggleKeylock(int d);

  void padPress(int d, int i, PadMode mode, int player = -1);
  void padRelease(int d, int i, PadMode mode);
  void padClear(int d, int i, PadMode mode);
  void setPadMode(int d, PadMode mode);
  void scalePads(int d, double factor);
  std::string padLabel(int d, int i, PadMode mode) const;
  void jump(int d, double bars);
  void loop(int d, double beats);
  void loopIn(int d);
  void loopOut(int d);
  void loopHalve(int d);
  void loopDouble(int d);

  // A hand on the record: `t` = position of the track.
  void scratchStart(int d);
  void scratchMove(int d, double t);
  void scratchEnd(int d, bool snap);
  void jumpTo(int d, double t);  // on the overview; at the same place of the bar when the DJ wants it

  // ---- mixer (app_mixer.cpp)
  void setVolume(int d, double v);
  void selectDeck(int d, int player = -1);  // SEL: the player's effect goes on that deck
  bool selected(int d, int player = -1) const;
  Color selectColor(int d) const;
  int fxShown = 0;                          // unit shown by the rack
  Color fxColor(int unit) const;
  int fxReference(int unit) const;
  void nextFxType(int unit, int step = 1);
  void nextFxBeats(int unit, int step = 1);
  void nextFxLevel(int unit);
  void toggleFx(int unit);
  void nextMasterFxBeats(int step = 1);
  void nextMasterFxLevel();
  void toggleMasterFx();
  void setFxType(int unit, om::FxType t);
  void setMasterFxType(om::FxType t);
  void assignFx(int unit, int deck);
  Meter masterMeter;

  // ---- tracks (app_load.cpp)
  void load(int d, const TrackPtr& t, bool autoplay = false);
  // For the session: says nothing, and the track does not count as played.
  void restore(int d, const TrackPtr& t, std::function<void(bool ok)> done);
  void loadSelected();
  void unload(int d);
  void enqueue(int d, const TrackPtr& t);
  void clearQueue(int d);
  void drop(int d, const DragData& data);  // tracks or a link let go on a deck
  void setHotCue(int d, int i, double t);
  std::string nameOf(int d) const;         // title of the deck
  bool usedTonight(const TrackPtr& t) const { return used_.count(t->key) != 0; }
  void analyseAgain(const TrackPtr& t);

  void assignSamples(int first);
  void playSample(int i);
  void retrySamples();

  void stemPress(int d, int group);  // 0 vocals, 1 drums, 2 the rest
  bool stemAudible(int d, int group) const;

  // ---- library (app_library.cpp)
  void chooseMusicFolder();
  void addTo(const std::shared_ptr<Playlist>& p, const std::vector<TrackPtr>& tracks);
  void moveInPlaylist(const std::shared_ptr<Playlist>& p, const TrackPtr& track, const TrackPtr& place);
  void newPlaylist(std::vector<TrackPtr> tracks);
  void playPlaylist(const std::shared_ptr<Playlist>& p);  // on the active deck, the rest in its queue
  void exportPlaylist(const std::shared_ptr<Playlist>& p);
  void trackMenu(const TrackPtr& t);
  void playlistMenu(const std::shared_ptr<Playlist>& p);
  void importRekordboxXml();
  void importRekordboxGrids();
  void analyseEverythingAgain();
  void clearHistory();
  void playlistsChanged();

  // ---- folder of the music of OpenMix (app_folder.cpp)
  bool isOwn(const std::string& path) const;
  std::string relative(const std::string& path) const;  // "House › Deep"
  void moveInto(const std::string& folder, const DragData& data);
  void newFolder(const std::string& parent, std::function<void(const std::string& made)> then = {});
  void rename(const std::string& path, bool folder);
  void trash(const std::string& path, bool folder);
  void folderMenu(const std::string& path);

  // Picture of a track: false while there is none (it is asked for).
  bool cover(const TrackPtr& t, float uv[4]);
  int preview(const TrackPtr& t, int* columns);  // slot of the little waveform, -1 = none

  // ---- sound (app_audio.cpp)
  struct Output {
    std::string name;
    int nameIndex = 0;
    int channels = 0;
    bool isDefault = false;
  };
  std::vector<Output> outputs;
  void openAudio();
  void openPhones(bool announce);
  std::string audioLine() const;       // "OpenMix C++": device, period, latency
  void refreshOutputs();
  static constexpr int kPhonesAuto = -2;
  void chooseOutput(int index);        // -1 = the default one
  void choosePhones(int index);        // kPhonesAuto, -1 = outputs 3 and 4 of the master
  int chosenOutput() const;
  int chosenPhones() const;
  int phonesCard() const;              // the one they are on, -1 = the master's
  bool recording = false;
  double recordSeconds = 0;
  void toggleRecording();

  // ---- keyboard (app.cpp)
  void keyboard();

  // ---- state of the views
  double waveWindow = 8;  // seconds of track in a zoomed waveform
  void zoomWaves(double factor);
  Palette palette = Palette::Rgb;
  bool scratchSound = true, keepBar = true, snapRelease = true, largeWaves = false, libraryHidden = false;
  bool diagnostic = false;  // detailed traces (settings)
  void setDiagnostic(bool on);
  void setPalette(const std::string& name);
  struct Drag {                 // a hand on a waveform
    int deck = -1;
    bool overview = false, moving = false, wasPlaying = false, audible = false;
    double from = 0;
    float x = 0;
  } hand;
  Repeater repeat;              // the button held by the mouse
  struct {
    Scroll rows, tree;
    std::string search;
    float status = 0;           // width of the message next to it
    int first = 0, count = 0;   // visible rows
    Id place = 0;               // the list they belong to
    Id followed = 0;            // the selected one that was last brought into view
  } list;

  double now() const { return now_; }

 private:
  void layout(Rect r);
  void engineEvent(const std::string& name, const Json& e);
  void deviceEvent(const Json& e);
  void watchHealth();
  void cardsChanged();
  void recordingEvent(const Json& e);
  void keepRecording(const std::string& path);
  void offerRecording(const char* sentence, const std::string& path, size_t n = 0);
  void findRecordings();
  void openTrackMenu(const TrackPtr& t, const std::vector<std::string>& folders, float x, float y);
  void followed(const Moves& files, const std::vector<std::pair<std::string, std::string>>& folders);
  void ended(int d);
  void bring(int d, const TrackPtr& t, bool autoplay, std::function<void(bool ok)> restored);
  void letComingGo(int d);
  void openFile(int d, const TrackPtr& t, const std::string& path, bool temporary, bool autoplay, uint32_t request);
  void opened(int d, const TrackPtr& t, bool autoplay);
  void analysed(int d, const TrackPtr& t, bool tempo, bool key, const Json& done);
  void loadFailed(int d, const TrackPtr& t, const std::string& error);
  void analysisDone(const TrackPtr& t);
  void loadSample(int i, bool quiet);
  void saveSamples();
  void takeOver();
  void takeAccounts();
  void watchList();
  void prepareStems();
  double snapped(const Deck& k, double t) const;  // on the nearest beat
  int groupLeader(int d) const;
  std::string loopLength(const Deck& k) const;

  std::string durable_;
  Message message_;
  double now_ = 0;
  bool started_ = false;
  struct Health {
    double nextSummary = 0, nextWarning = 0, nextTrace = 0;
    uint64_t xruns = 0;
    uint32_t stalls = 0, lost = 0;
    float load = 0;  // most since the last summary
  } health_;
  std::unordered_map<std::string, bool> used_;    // played or loaded since the start
  std::unordered_map<std::string, int> covers_;   // 1 = asked, 2 = none, 3 = made
  int coversAsked_ = 0;
  std::mutex rendererMutex_;
  bool selected_[om::kNumFxUnits][kDecks] = {};   // decks chosen by each player
  bool selectedMouse_[kDecks] = {};
  struct HeldPad {
    int deck = -1;
    PadMode mode = PadMode::Jump;
  };
  std::array<HeldPad, kPads> keyPads_;            // by F2-F11
  std::string again_;                             // key of the track analysed again by hand
  double samplesTried_ = -10;
  double stemsAt_ = 0;                            // when to look for stems to prepare
  double memoryMessage_ = -100;
  uint64_t listRevision_ = 0;
  double cardsAt_ = 0;                            // when to list the sound cards again, 0 = no need
  std::string outputName_, phonesOpen_;           // the card of the mix; that of the headphones
  bool recordBusy_ = false;
};

// The parts of the window.
void topBar(App& app, Rect r);
void waveRows(App& app, Rect r, float row);
void deckPanel(App& app, int d, Rect r);
void mixerPanel(App& app, Rect r);
void libraryPanel(App& app, Rect r);

// "3:25", "−0:12".
std::string clockText(double seconds);
// 0.5 -> "1/2", 16 -> "16": lengths of the effects.
std::string beatsText(double beats);
// The folders under this one, three levels down; reads the disk.
std::vector<std::string> foldersBelow(const std::string& root);

}  // namespace omapp
