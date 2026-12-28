// The piano roll: the notes of the selected channel in the pattern on the
// table, with the keyboard, the ruler and the velocities (owner: app).
// Port of src/js/studio/pianoroll.js.
#pragma once

#include <memory>

#include "studio/editor.h"

namespace omapp::studio {

class PianoRoll {
 public:
  PianoRoll();
  ~PianoRoll();
  PianoRoll(const PianoRoll&) = delete;
  PianoRoll& operator=(const PianoRoll&) = delete;

  void draw(Ui& u, const Rect& r, Desk& desk, bool keys);

  // Where the last picture shows the start of a tick on the line of a pitch
  // (the middle of its height); may be out of sight.
  Vec2 place(double tick, int pitch) const;

 private:
  struct State;
  std::unique_ptr<State> s_;
};

}  // namespace omapp::studio
