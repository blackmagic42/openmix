// The Studio, seen from the application: one Editor, alive while it is hidden
// (owner: app). What is inside: editor_state.h.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "studio/editor.h"

namespace omapp {
class App;
namespace studio {

class Editor {
 public:
  struct State;

  explicit Editor(App& app);  // once the settings are open and the engine runs
  explicit Editor(Project project);  // for the tests: no engine, its clock is update()
  ~Editor();
  Editor(const Editor&) = delete;
  Editor& operator=(const Editor&) = delete;

  Desk& desk();
  const Flat& sequence() const;
  void opened();  // the user comes to it
  void draw(Ui& u, Rect area, bool keys = true);
  // Its waveform under those of the decks: the notes, scrolling under the same playhead.
  void lane(Ui& u, const Rect& r);
  void update(double shown);
  void save();
  void play(bool on);
  bool playing() const;
  void importFiles(const std::vector<std::string>& paths);

  // Centre of a track of the arrangement at a tick, in the last picture.
  Vec2 place(double tick, int track) const;
  // For the tests: a step, a button... of the last picture; empty when it was not drawn.
  Rect where(std::string_view name, int a = 0, int b = 0) const;

 private:
  std::shared_ptr<State> s_;
};

}  // namespace studio
}  // namespace omapp
