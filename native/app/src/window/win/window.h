// The window of OpenMix: a picture at each refresh of the screen, the gestures
// handled the moment they arrive, no title bar of the system (owner: app).
//
// One thread does it all: window.cpp opens it, runs the messages, makes the
// pictures and closes it; window_frame.cpp has the borders, the buttons, the
// place on the screen and the full screen; window_input.cpp the mouse, the
// keyboard and what is dropped from another program.
#pragma once

#include "sys/win/win.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include "view/app.h"
#include "window/pace.h"
#include "window/win/drop.h"

namespace omapp {

constexpr const wchar_t* kWindowClass = L"OpenMix.Window";
constexpr const wchar_t* kWindowData = L"OpenMix.Data";  // property of the window: the data it works on

class Window {
 public:
  Window() = default;
  ~Window() { close(); }
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  // Opens the application and runs it until it is closed. `show` is what the
  // program that starts it asks for (SW_...). False when it cannot start.
  bool run(AppOptions options, int show, uintptr_t data, std::string* err);

 private:
  using Answer = std::optional<LRESULT>;  // empty: the system answers
  enum : UINT { kWake = WM_APP + 1, kPulse };

  static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) noexcept;
  static double seconds();  // same clock as the engine

  // The interface is never entered twice: what comes while it works - many
  // calls of the system run the messages of the window - waits for its turn.
  // It is not entered before its start nor after its end either.
  template <class Work>
  void enter(Work work) {
    if (!running_) return;
    if (inside_) {
      waiting_.emplace_back(std::move(work));
      return;
    }
    inside_ = true;
    safely(work);
    while (!waiting_.empty()) {
      const std::function<void()> next = std::move(waiting_.front());
      waiting_.pop_front();
      safely(next);
    }
    inside_ = false;
    settle();
  }
  // The music does not stop for a fault of the interface.
  template <class Work>
  void safely(Work& work) {
    try {
      work();
    } catch (const std::exception& e) {
      fault(e.what());
    } catch (...) {
      fault("unknown");
    }
  }

  // ---- window.cpp
  bool open(AppOptions options, int show, uintptr_t data, std::string* err);
  void close();
  Answer life(UINT m, WPARAM wp, LPARAM lp);
  void step();
  void rest(double seconds);
  void tick();
  void picture();
  void follow();
  void composition();
  bool revive();
  void settle();
  void fault(const char* what);
  void askToClose();
  bool playing() const;
  void keepAwake(bool on);
  void startPulse();
  void stopPulse();

  // ---- window_frame.cpp
  Answer frame(UINT m, WPARAM wp, LPARAM lp);
  LRESULT hitTest(LPARAM lp) const;
  void pressed(int button);
  void fit();
  void place(int show);
  void savePlace();
  void toggleFull();
  void coverScreen();
  float dpiScale() const { return static_cast<float>(GetDpiForWindow(h_)) / 96; }

  // ---- window_input.cpp
  Answer input(UINT m, WPARAM wp, LPARAM lp);
  void send(Event e);
  void aim();
  void moved(WPARAM wp, LPARAM lp);
  void button(int n, bool down);
  void letButtonsGo();
  Answer keyed(UINT m, WPARAM wp, LPARAM lp);
  void typed(wchar_t c);
  void touched();
  void showCursor();
  void acceptDrops();
  void dropped(POINT at, Dropped what);
  void at(POINT screen);

  HWND h_ = nullptr;
  std::unique_ptr<TextEngine> text_;
  std::unique_ptr<DrawList> list_;
  std::unique_ptr<Ui> ui_;
  std::unique_ptr<Renderer> renderer_;
  Host host_;
  std::unique_ptr<App> app_;
  bool running_ = false, closing_ = false;
  bool inside_ = false;
  std::deque<std::function<void()>> waiting_;
  int faults_ = 0;
  int question_ = 0;    // the dialog that asks before closing
  bool awake_ = false;  // the PC is kept from sleeping
  double reviveAt_ = 0;

  // Pictures.
  Pace pace_;
  bool ready_ = false;  // the screen can take a picture
  bool dirty_ = true;   // something changed since the last one
  bool moving_ = false;  // the last one was one of a movement
  double drawnAt_ = 0, touchedAt_ = 0;
  int rushed_ = 0;
  double alone_ = 0;     // until then, the pictures follow our own clock
  uint64_t pictures_ = 0, missed_ = 0;
  std::atomic<bool> woken_{false};
  std::atomic<double> wokenAt_{0};
  double slowestWake_ = 0;
  std::thread pulse_;
  std::atomic<bool> pulsing_{false}, pulsed_{false};

  // Frame.
  float scale_ = 1;  // pixels per logical unit
  bool full_ = false, placing_ = false;
  WINDOWPLACEMENT before_{};  // the full screen
  bool frameTracked_ = false;

  // Input.
  float x_ = -1e6f, y_ = -1e6f;  // the mouse, logical
  bool tracked_ = false;
  unsigned held_ = 0;  // buttons, a bit each
  double passedAt_ = 0;
  wchar_t half_ = 0;   // of a character in two parts
  Cursor cursor_ = Cursor::Arrow;
  bool typing_ = true;  // a text field has the keyboard
  bool droppable_ = false;
};

}  // namespace omapp
