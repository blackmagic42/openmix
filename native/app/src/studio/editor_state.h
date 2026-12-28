// The Studio, seen from the inside: what editor.cpp does (transport, history,
// keys, layout) and what editor_panels.cpp draws (rack, instrument, browser,
// help) (owner: app). Port of src/js/studio/studio.js.
#pragma once

#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "studio/controls.h"
#include "studio/editor_arrangement.h"
#include "studio/editor_audio.h"
#include "studio/editor_main.h"
#include "studio/piano_roll.h"

namespace omapp::studio {

struct Editor::State : std::enable_shared_from_this<Editor::State> {
  enum class Page : uint8_t { Rack, Piano, Sample };

  Desk desk;
  Flat flat;
  int longest = 0;  // note of `flat`
  App* app = nullptr;
  std::shared_ptr<EditorAudio> audio;  // null offline
  Arrangement arrangement;
  PianoRoll piano;
  SampleEditor sample;

  // ---- the picture
  Page page = Page::Rack;
  bool browser = true;
  bool onSong = true;  // the editing keys go to the arrangement, not to the panel under it
  int bar = 0;         // shown by the rack
  int help = 0;        // its dialog
  Scroll rackScroll, browserScroll, panelScroll, helpScroll;
  Grip grip;
  struct Naming {
    std::string id, text;
  } naming;                                  // the channel or the pattern whose name is typed
  std::array<uint16_t, kMaxChannels> lit{};  // the steps of `bar` that have a note
  struct Stroke {
    int channel = -1, step = -1;
    bool on = false, right = false, dirty = false;
  } stroke;                                  // steps painted without letting go
  std::map<std::string, Rect> places;        // offline: where the tests click

  // ---- the transport
  bool running = false, following = false;
  bool dirty = false, stale = false;  // not saved; not given to the engine
  double tick = 0, lastShown = -1, saveAt = 0;
  uint32_t pending = 0;
  std::deque<Project> history;
  size_t cursor = 0;

  State(Project initial, App* owner);
  void opened();
  void update(double shown);
  void position();
  void rebuild();  // what the engine plays
  void live();     // a value moves: heard at the next picture, not yet a step of the undo
  void apply(Turn t);
  void mark();
  void save();
  void commit();
  void restore(bool forward);
  void locate(int at);
  void play(bool on);
  void stop();
  double bpmNow() const;
  void flash(const std::string& text);

  // ---- the project
  void mode(bool song);
  void select(size_t channel);
  void show(Page p);
  void choosePattern(size_t index);
  void addPattern(bool copy);
  void dropPattern();
  void setBars(int bars);
  uint32_t nextColor() const;
  void addChannel(Channel channel);
  void dropChannel(size_t index);
  void importFiles(const std::vector<std::string>& paths);
  void askFiles();
  // What a list does to the channel on the table, if it is still there when the
  // answer comes; true = one step of the undo.
  std::function<void(int)> onChannel(std::function<bool(State&, Channel&, int)> run);
  // What a list does when it is answered: the Studio may be gone by then.
  std::function<void(int)> later(std::function<void(State&, int)> run);
  const SampleEditor::Source& source(size_t channel) const;

  // ---- editor.cpp (lane: editor_lane.cpp)
  void keyboard(Ui& u);
  void draw(Ui& u, Rect r, bool keys);
  void toolbar(Ui& u, Rect r);
  void lcd(Ui& u, Rect r);
  void song(Ui& u, Rect r, bool keys);
  void dock(Ui& u, Rect r, bool keys);
  void lane(Ui& u, const Rect& r);

  // ---- editor_panels.cpp
  void rack(Ui& u, Rect r);
  void rackRow(Ui& u, Rect r, size_t index);
  void paint(int step);  // the stroke goes to this step
  bool setStep(size_t channel, int step, bool on);  // true when it changed
  void instrument(Ui& u, Rect r);
  void browse(Ui& u, Rect r);
  void showHelp(Ui& u);
  void drawHelp(Ui& u);
  void rename(Ui& u, const std::string& id, const std::string& name);
  bool typing(Ui& u, const Rect& r, const std::string& id, std::string& name);  // false: it is not this name that is typed

  void at(std::string_view name, const Rect& r, int a = 0, int b = 0);
};

// The strip above a part of the Studio: what is left of it for its controls.
Rect paneHead(Ui& u, const Rect& r);
// "MOTIFS", "CANAUX": the title of a part, after its icon.
void panelTitle(Ui& u, Rect& line, Icon i, std::string_view text);
// A name the project keeps: its first characters.
std::string shortName(std::string_view text);
std::string percent(double v);  // "80 %"
std::string withKey(std::string_view text, std::string_view key);  // a sentence of the table and its key: "Aide (F1)"

}  // namespace omapp::studio
