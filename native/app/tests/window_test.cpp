// What the window counts on: the instants of the pictures, the keys, the digits.
#include <cmath>
#include <memory>
#include <string>

#include "om_test.h"
#include "ui/ui.h"
#include "window/pace.h"
#include "window/win/keys.h"

using namespace omapp;

namespace {

// A screen, and a system that shows each picture `delay` refreshes after it took it.
struct Screen {
  double period, origin;
  int delay;
  uint32_t given = 0;
  Pace pace;

  // Draws `after` seconds after the refresh number n; returns the error of the instant that was foreseen, in refreshes.
  double draw(int n, double after) {
    const double shown = pace.next(origin + n * period + after);
    pace.given(++given);
    return (shown - (origin + (n + 1 + delay) * period)) / period;
  }
  void tell(uint32_t picture, int n) { pace.seen(picture, 1000 + static_cast<uint32_t>(n), origin + n * period); }
};

}  // namespace

OM_TEST(pace_steps_from_refresh_to_refresh) {
  Screen s{1.0 / 60, 100, 1};
  s.pace.refresh(s.origin, s.period);
  double worst = 0;
  for (int i = 0; i < 600; i++) worst = std::max(worst, std::fabs(s.draw(i, 0.0005 + 0.003 * std::fabs(std::sin(i * 1.7)))));
  OM_CHECK_NEAR(worst, 0, 1e-6);
  // Late by most of a refresh, then a refresh without a picture.
  OM_CHECK_NEAR(s.draw(600, 0.015), 0, 1e-6);
  OM_CHECK_NEAR(s.draw(601, 0.001), 0, 1e-6);
  OM_CHECK_NEAR(s.draw(603, 0.001), 0, 1e-6);
  OM_CHECK(s.pace.passed() == 2);
}

OM_TEST(pace_learns_the_delay) {
  Screen s{1.0 / 60, 5, 0};  // full screen: nothing between the picture and the screen
  s.pace.refresh(s.origin, s.period);
  for (int i = 0; i < 20; i++) {
    s.draw(i, 0.001);
    s.tell(s.given, i + 1);
  }
  OM_CHECK(s.pace.delay() == 0);
  OM_CHECK_NEAR(s.draw(20, 0.001), 0, 1e-3);
}

OM_TEST(pace_follows_another_rate) {
  Screen s{1.0 / 143.98, 50, 1};  // while the main screen is at 60
  s.pace.refresh(s.origin, 1.0 / 60);
  for (int i = 0; i < 400; i++) {
    s.draw(i, 0.0005);
    if (i % 32 == 31) s.tell(s.given - 2, i);
  }
  OM_CHECK_NEAR(s.pace.period(), s.period, 1e-6);
  double worst = 0;
  for (int i = 400; i < 800; i++) worst = std::max(worst, std::fabs(s.draw(i, 0.0005)));
  OM_CHECK_NEAR(worst, 0, 0.01);
}

OM_TEST(keys_by_layout_and_by_place) {
  const auto press = [](int scan, bool extended = false) { return static_cast<LPARAM>(scan) << 16 | static_cast<LPARAM>(extended) << 24; };
  OM_CHECK(placeKey(press(0x10)) == 'Q');  // an A on a French keyboard
  OM_CHECK(placeKey(press(0x2C)) == 'Z');
  OM_CHECK(placeKey(press(0x02)) == '1');
  OM_CHECK(placeKey(press(0x0B)) == '0');
  OM_CHECK(placeKey(press(0x39)) == key::Space);
  OM_CHECK(placeKey(press(0x44)) == key::F10);
  OM_CHECK(placeKey(press(0x57)) == key::F11);
  OM_CHECK(placeKey(press(0x4B, true)) == key::None);  // an arrow, not the 4 of the pad
  OM_CHECK(layoutKey(VK_F10) == key::F10);
  OM_CHECK(layoutKey(VK_NUMPAD5) == '5');
  OM_CHECK(layoutKey(VK_LEFT) == key::Left);
  OM_CHECK(layoutKey('A') == 'A');
  OM_CHECK(layoutKey(VK_LWIN) == key::None);
}

OM_TEST(digits_of_the_display_have_one_width) {
  std::string err;
  const std::unique_ptr<TextEngine> text = createTextEngine(&err);
  OM_CHECK(text != nullptr);
  if (!text) return;
  const float thin = text->shape("11:11.1", display(14)).width, wide = text->shape("08:08.8", display(14)).width;
  OM_CHECK(thin > 0);
  OM_CHECK(std::fabs(thin - wide) < 0.01f);  // a time that runs does not shake
}
