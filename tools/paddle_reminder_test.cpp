// Host check for core::PaddleReminder — plain asserts, no framework.
//   make test-reminder
// Header-only: builds with g++ against include/ alone.

#include <cstdio>

#include "core/paddle_reminder.h"

using namespace core;

namespace {

int checks = 0;
#define CHECK(x)                                                        \
  do {                                                                  \
    ++checks;                                                           \
    if (!(x)) {                                                         \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
      return 1;                                                         \
    }                                                                   \
  } while (0)

constexpr uint32_t kPoll = 500;  // App::refresh cadence

// Poll at the refresh cadence from `t` for `ms`, paddle at `on`. Counts fires.
struct Rig {
  PaddleReminder r;
  uint32_t t = 1000;
  int run(bool on, uint32_t ms) {
    int fires = 0;
    for (uint32_t end = t + ms; t != end; t += kPoll)
      if (r.update(on, t)) ++fires;
    return fires;
  }
};

int test_a_shot_never_fires() {
  Rig g;
  CHECK(g.run(true, 60 * 1000) == 0);  // the longest shot the Micra pulls
  CHECK(!g.r.showing());
  CHECK(g.run(false, 10 * 1000) == 0);
  CHECK(!g.r.showing());
  return 0;
}

int test_fires_at_the_interval_and_repeats() {
  Rig g;
  CHECK(g.run(true, kPaddleReminderMs) == 0);  // one poll short of 300 s
  CHECK(!g.r.showing());
  CHECK(g.run(true, kPoll) == 1);              // 300 s on
  CHECK(g.r.showing());
  CHECK(g.run(true, kPaddleReminderRepeatMs - kPoll) == 0);
  CHECK(g.r.showing());                        // the banner stays up between
  CHECK(g.run(true, kPoll) == 1);              // 360 s: the repeat is 60 s
  CHECK(g.run(true, 5 * kPaddleReminderRepeatMs) == 5);
  return 0;
}

int test_flipping_back_clears_and_rearms() {
  Rig g;
  CHECK(g.run(true, kPaddleReminderMs + kPoll) == 1);
  CHECK(g.run(false, kPoll) == 0);
  CHECK(!g.r.showing());                       // gone at once
  // The next hold counts from its own flip, not from the old one.
  CHECK(g.run(true, kPaddleReminderMs) == 0);  // the full 300 s again, not 60
  CHECK(g.run(true, kPoll) == 1);
  return 0;
}

int test_off_before_the_interval_restarts_the_count() {
  Rig g;
  CHECK(g.run(true, kPaddleReminderMs - 10 * 1000) == 0);
  CHECK(g.run(false, kPoll) == 0);
  CHECK(g.run(true, kPaddleReminderMs) == 0);  // 290 s + 300 s, never 300 held
  CHECK(!g.r.showing());
  return 0;
}

int test_silence_holds_until_the_paddle_goes_off() {
  Rig g;
  CHECK(g.run(true, kPaddleReminderMs + kPoll) == 1);
  g.r.silence();
  CHECK(!g.r.showing());
  CHECK(g.run(true, 4 * kPaddleReminderMs) == 0);  // no repeat while silenced
  CHECK(!g.r.showing());
  CHECK(g.run(false, kPoll) == 0);
  CHECK(g.run(true, kPaddleReminderMs) == 0);  // re-armed by the flip, and
  CHECK(g.run(true, kPoll) == 1);              // back to the full interval
  CHECK(g.r.showing());
  return 0;
}

int test_silence_before_the_first_fire_is_cleared_by_off() {
  Rig g;
  g.r.silence();  // nothing showing; must not poison the next hold
  CHECK(g.run(false, kPoll) == 0);
  CHECK(g.run(true, kPaddleReminderMs + kPoll) == 1);
  return 0;
}

int test_clock_wrap() {
  Rig g;
  g.t = 0xFFFFFFFFu - 100 * 1000 + 1;  // 100 s before the 49-day wrap,
                                        // on the poll grid
  CHECK(g.run(true, kPaddleReminderMs) == 0);
  CHECK(g.run(true, kPoll) == 1);
  CHECK(g.run(true, kPaddleReminderRepeatMs - kPoll) == 0);
  CHECK(g.run(true, kPoll) == 1);              // and the repeat after it
  return 0;
}

int test_stored_setting() {
  CHECK(sanitize_paddle_reminder(0) == PaddleReminderMode::kOff);
  CHECK(sanitize_paddle_reminder(3) == PaddleReminderMode::kBannerChime);
  CHECK(sanitize_paddle_reminder(-1) == kPaddleReminderDefault);
  CHECK(sanitize_paddle_reminder(4) == kPaddleReminderDefault);
  CHECK(paddle_reminder_banner(PaddleReminderMode::kBanner));
  CHECK(!paddle_reminder_chime(PaddleReminderMode::kBanner));
  CHECK(paddle_reminder_chime(PaddleReminderMode::kChime));
  CHECK(!paddle_reminder_banner(PaddleReminderMode::kChime));
  CHECK(paddle_reminder_banner(PaddleReminderMode::kBannerChime));
  CHECK(paddle_reminder_chime(PaddleReminderMode::kBannerChime));
  return 0;
}

}  // namespace

int main() {
  int (*tests[])() = {
      test_a_shot_never_fires,
      test_fires_at_the_interval_and_repeats,
      test_flipping_back_clears_and_rearms,
      test_off_before_the_interval_restarts_the_count,
      test_silence_holds_until_the_paddle_goes_off,
      test_silence_before_the_first_fire_is_cleared_by_off,
      test_clock_wrap,
      test_stored_setting,
  };
  for (auto t : tests)
    if (t() != 0) return 1;
  std::printf("paddle reminder: %d checks passed\n", checks);
  return 0;
}
