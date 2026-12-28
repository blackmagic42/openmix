// The sample editor: the sound of the selected channel, its trim and its fades
// (owner: app). Port of src/js/studio/sample-editor.js.
#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "studio/editor.h"
#include "studio/sample.h"

namespace omapp::studio {

class SampleEditor {
 public:
  SampleEditor();
  ~SampleEditor();
  SampleEditor(const SampleEditor&) = delete;
  SampleEditor& operator=(const SampleEditor&) = delete;

  // The untouched sound of the channel and its peaks, made together on a
  // worker; null while they are being read, or when the channel has none.
  struct Source {
    SoundPtr sound;
    std::shared_ptr<const Peaks> peaks;
  };
  // `empty` is written in the middle when there is no sound.
  void draw(Ui& u, const Rect& r, Desk& desk, const Source& source, std::string_view empty, bool keys);

  // "0 ms → 1.250 s  (1.250 s)": the part that is kept.
  static std::string info(const Sound& s, const SampleEdit& e);

  // Where the last picture shows a frame of the sound; may be out of sight.
  float x(double frame) const;

 private:
  struct State;
  std::unique_ptr<State> s_;
};

}  // namespace omapp::studio
