// What the editors of the Studio (the arrangement, the piano roll, the sample
// editor) share: the project they change in place, the tool in the hand, and
// what they tell the Studio, which keeps the steps of the undo, saves the
// project and gives the engine what to play (owner: app).
//
// An editor is a class that keeps only what its picture needs (zoom, scroll,
// the gesture in progress, what was copied) and has one function, draw(),
// called in every pass of the toolkit: it draws and handles the mouse, and the
// keys when `keys` is true.
#pragma once

#include <functional>

#include "studio/project.h"
#include "ui/widgets.h"

namespace omapp::studio {

enum class Tool : uint8_t { Draw, Paint, Slice, Delete, Select, Mute };

constexpr float kNotch = 100;  // px that a notch of the wheel scrolls, as in a browser

struct Desk {
  Project project;
  size_t channel = 0;  // the selected one: in the piano roll, the sample editor and the instrument panel
  Tool tool = Tool::Draw;
  // Heard now, in ticks: in the pattern on the table, or in the song. -1 = it is not what plays.
  double patternTick = -1, songTick = -1;

  std::function<void()> changed;                           // a change is finished: one step of the undo
  // A note of `channel` at once, `velocity` 1 .. 127.
  std::function<void(int pitch, int velocity, double seconds)> audition;
  std::function<void(int tick)> locate;                    // moves the playhead
  std::function<void()> undo, redo;                        // they replace `project`: keep no reference into it
};

namespace color {
constexpr Color kBack = rgb(0x0b0c0f), kSurface = rgb(0x121419), kRaised = rgb(0x1a1d24), kInset = rgb(0x08090b);
constexpr Color kText = rgb(0xd7dbe6), kDim = rgb(0x8a92a4), kFaint = rgb(0x565d6d);
constexpr Color kPlay = rgb(0x43d17a), kWarn = rgb(0xffb547);
constexpr Color kLine = rgba(0xffffff, 0.07f), kLine2 = rgba(0xffffff, 0.13f);
}  // namespace color

}  // namespace omapp::studio
