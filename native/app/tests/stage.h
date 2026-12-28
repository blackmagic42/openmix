// An interface that nobody sees, for the tests of what the mouse and the keys
// do in a view (owner: app). Its texts have a width but no letters.
//
//   Stage s(800, 400);
//   s.view = [&] { roll.draw(s.u, s.u.screen, desk, true); };
//   s.picture();                       // first: the views learn their places
//   s.drag(100, 50, 160, 50);
//   OM_CHECK(desk.project.pattern().notes.size() == 1);
//
// The keys held (Ctrl, Shift, Alt) are s.u.ctrl, s.u.shift and s.u.alt.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <tuple>

#include "ui/ui.h"

namespace omapp {

class BlindText final : public TextEngine {
 public:
  void setScale(float scale) override { scale_ = scale; }
  const TextRun& shape(std::string_view utf8, const Font& f) override {
    TextRun& run = runs_[{std::string(utf8), f.size}];
    run.width = static_cast<float>(utf8.size()) * f.size * 0.5f * scale_;
    run.ascent = f.size * scale_;
    run.descent = f.size * 0.25f * scale_;
    return run;
  }
  const AtlasGlyph* glyph(uint32_t, uint16_t, float, int) override { return nullptr; }
  void endFrame() override {}
  const uint8_t* atlas(int* width, int* height, uint32_t* version, int* dirtyTop, int* dirtyBottom) override {
    *width = *height = *dirtyTop = *dirtyBottom = 0;
    *version = 0;
    return nullptr;
  }
  void atlasUploaded() override {}

 private:
  std::map<std::pair<std::string, float>, TextRun> runs_;
  float scale_ = 1;
};

struct Stage {
  BlindText text;
  DrawList list{text};
  Ui u{list};
  std::function<void()> view;
  double t = 1;

  explicit Stage(float w = 800, float h = 400) {
    u.resize(w, h, 1);
    u.mouseLeft();
  }

  void picture() {
    t += 1.0 / 60;
    u.picture(walk(), t);
  }
  void move(float x, float y) {
    u.mouseMoved(x, y);
    picture();
  }
  // True when the view used it.
  bool send(const Event& e) {
    t += 0.01;
    return u.event(e, walk(), t);
  }
  void press(float x, float y, int button = 0) {
    u.mouseMoved(x, y);
    Event e;
    e.type = Event::Press;
    e.button = button;
    send(e);
  }
  void release(int button = 0) {
    Event e;
    e.type = Event::Release;
    e.button = button;
    send(e);
  }
  // Long after the previous one: two clicks are not a double click.
  void click(float x, float y, int button = 0) {
    t += 1;
    press(x, y, button);
    release(button);
    picture();
  }
  void doubleClick(float x, float y) {
    click(x, y);
    press(x, y);
    release();
    picture();
  }
  void drag(float x, float y, float x2, float y2, int button = 0) {
    t += 1;
    press(x, y, button);
    for (int i = 1; i <= 8; i++) move(x + (x2 - x) * static_cast<float>(i) / 8, y + (y2 - y) * static_cast<float>(i) / 8);
    release(button);
    picture();
  }
  void wheel(float x, float y, float notches, float sideways = 0) {
    u.mouseMoved(x, y);
    Event e;
    e.type = Event::Wheel;
    e.wheel = notches;
    e.sideways = sideways;
    send(e);
    picture();
  }
  bool key(int k) {
    Event e;
    e.type = Event::KeyDown;
    e.key = e.code = k;
    const bool used = send(e);
    e.type = Event::KeyUp;
    send(e);
    picture();
    return used;
  }
  // What a keyboard types in the field that has the focus.
  bool type(std::string_view letters) {
    Event e;
    e.type = Event::Text;
    e.text = letters;
    const bool used = send(e);
    picture();
    return used;
  }

 private:
  Ui::Walk walk() {
    return [this] {
      if (view) view();
      u.overlays();
    };
  }
};

}  // namespace omapp
