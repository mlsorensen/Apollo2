// Host check for the BrewController's paddle paths — plain asserts: the paddle
// breaker, the Auto shot baseline, and the wired shot modes (issue #20).
//   make test-paddle
// Builds with g++ against src/core/brew_controller.cpp + shot_detector.cpp
// (the core headers are LVGL/Arduino-free by rule). The scenarios replay what
// the owner's X-8 logged the night its GPIO5 died (raw flips at tens per
// second, then OFF/ON pairs inside one second) against what hands do: a
// manual backflush, flush-flush-shot, a quick flick or three.

#include <cassert>
#include <cstdarg>
#include <cstdio>

#include "core/brew_controller.h"

using namespace core;

namespace core {
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
}
uint32_t now_ms() { return 0; }
bool log_detail() { return false; }
}  // namespace core

namespace {

int g_fail = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);    \
      ++g_fail;                                                         \
    }                                                                   \
  } while (0)

struct FakePaddle : public IPaddle {
  bool level = false;   // what sensed() returns (true = paddle closed)
  bool driven = false;  // the machine's line as last driven
  int drive_true = 0, drive_false = 0;
  bool owned = true;
  int own_true = 0, own_false = 0;
  bool available() const override { return true; }
  bool sensed() override { return level; }
  void drive(bool closed) override {
    driven = closed;
    if (closed) ++drive_true; else ++drive_false;
  }
  void own(bool o) override {
    owned = o;
    if (o) ++own_true; else ++own_false;
  }
};

struct FakeScale : public IScale {
  bool connected = true;
  float weight = 0.0f;
  uint32_t seq = 0;
  ScaleSnapshot snapshot() const override {
    ScaleSnapshot snap{};
    snap.name = "fake";
    snap.connected = connected;
    snap.weight_g = weight;
    snap.seq = seq;
    return snap;
  }
  ScaleFeatures features() const override { return ScaleFeatures{}; }
  bool defer_tare = false;  // true = the command is counted but lands later (or never)
  int tares = 0;
  void tare() override {
    ++tares;
    if (!defer_tare) weight = 0.0f;
  }
  int device_setting_count() const override { return 0; }
  ScaleSettingDesc device_setting(int) const override { return ScaleSettingDesc{}; }
  int device_setting_value(int) const override { return -1; }
  void set_device_setting(int, int) override {}
  ScaleBatteryInfo battery_info() const override { return ScaleBatteryInfo{}; }
  void set_battery_drain_rate(int) override {}
  void set_battery_calibration(bool) override {}
  int take_battery_calibration_result() override { return -1; }
};

// One rig per scenario: controller in Manual mode with the wired relay on
// (the path where every accepted ON edge closes the machine's line).
struct Rig {
  FakePaddle pad;
  FakeScale scale;
  BrewController bc{pad, scale};
  uint32_t t = 1000;
  explicit Rig(ShotMode mode = ShotMode::kManual, int flush_s = 3) {
    bc.seed(36.0f, static_cast<int>(mode), 2.0f, 30, /*wired=*/true, flush_s, 3, 2.0f, 3);
    // Boot safety: the first stable level is adopted without an edge.
    run(500);
  }
  // Advance `ms` with the paddle held at its current level, polling every 25 ms
  // (the controller's own sense cadence).
  void run(uint32_t ms) {
    for (uint32_t end = t + ms; t < end; t += 25) bc.poll(t);
  }
  // A live scale: `w` reported as a fresh reading every 100 ms for `ms`.
  void feed(float w, uint32_t ms) {
    scale.weight = w;
    for (uint32_t end = t + ms; t < end; t += 25) {
      if (t % 100 == 0) ++scale.seq;
      bc.poll(t);
    }
  }
  // Espresso landing: `from` rising at `gps` for `ms`, 10 fresh readings a second.
  float pour(float from, float gps, uint32_t ms) {
    const uint32_t t0 = t;
    for (uint32_t end = t + ms; t < end; t += 25) {
      if (t % 100 == 0) {
        scale.weight = from + gps * static_cast<float>(t - t0) / 1000.0f;
        ++scale.seq;
      }
      bc.poll(t);
    }
    return scale.weight;
  }
  ShotPhase phase() const { return bc.snapshot().phase; }
  void set(bool level, uint32_t hold_ms) {
    pad.level = level;
    run(hold_ms);
  }
  // A real edge with a visible bounce: the new level, one poll back at the
  // old one, then the new level held. At a 25 ms poll a ~1 ms contact bounce
  // is seen about one edge in 25; the backflush scenario shows one in five,
  // five times worse than reality.
  void bounce_to(bool level, uint32_t hold_ms) {
    pad.level = level;
    run(25);
    pad.level = !level;
    run(25);
    pad.level = level;
    run(hold_ms);
  }
  // The dying pad: the raw level changes between every poll.
  void chatter(uint32_t ms) {
    for (uint32_t end = t + ms; t < end; t += 25) {
      pad.level = !pad.level;
      bc.poll(t);
    }
  }
  bool tripped() const { return bc.snapshot().paddle_tripped; }
};

void test_chatter_trips() {
  std::printf("chatter trips the breaker\n");
  Rig r;
  r.chatter(1000);
  CHECK(r.tripped());
  CHECK(r.bc.snapshot().paddle_trip_seq == 1);
  CHECK(!r.pad.driven);         // the line is open
  CHECK(r.pad.own_false == 1);  // the Link handed the paddle back
  CHECK(!r.pad.owned);
  // Tripped: a clean, held ON edge does nothing, cleaning is refused.
  const int drives = r.pad.drive_true;
  r.set(false, 500);
  r.set(true, 2000);
  CHECK(r.pad.drive_true == drives);
  CHECK(!r.pad.driven);
  CHECK(!r.bc.snapshot().clean_ready);
  r.bc.toggle_manual_flush();
  CHECK(!r.pad.driven);
  CHECK(!r.bc.start_backflush());
  r.set(false, 500);
}

void test_backflush_never_trips() {
  std::printf("manual backflush (10 x 5 s on / 5 s off, bouncy) never trips\n");
  Rig r;
  for (int i = 0; i < 10; ++i) {
    if (i % 5 == 0) r.bounce_to(true, 5000); else r.set(true, 5000);
    if (i % 5 == 2) r.bounce_to(false, 5000); else r.set(false, 5000);
  }
  CHECK(!r.tripped());
  CHECK(r.pad.drive_true == 10);   // every ON edge reached the machine
  CHECK(r.pad.drive_false >= 10);
  CHECK(r.pad.own_false == 0);
}

void test_flush_flush_shot() {
  std::printf("flush, flush, shot never trips\n");
  Rig r;
  r.set(true, 1500);
  r.set(false, 1000);
  r.set(true, 1500);
  r.set(false, 1000);
  r.set(true, 30000);
  r.set(false, 1000);
  CHECK(!r.tripped());
  CHECK(r.pad.drive_true == 3);
}

void test_short_pulses() {
  std::printf("three quick flicks pass, four trip\n");
  {
    Rig r;
    for (int i = 0; i < 3; ++i) {
      r.set(true, 200);
      r.set(false, 1000);
    }
    CHECK(!r.tripped());
    CHECK(r.pad.drive_true == 3);
  }
  {
    Rig r;
    for (int i = 0; i < 4; ++i) {
      r.set(true, 200);
      r.set(false, 1000);
    }
    CHECK(r.tripped());
    CHECK(!r.pad.driven);
  }
  {
    // The window: four flicks spread over more than a minute do not add up.
    Rig r;
    for (int i = 0; i < 4; ++i) {
      r.set(true, 200);
      r.set(false, 25000);
    }
    CHECK(!r.tripped());
  }
}

void test_trip_mid_cleaning() {
  std::printf("a trip mid-backflush and mid-flush opens the line at once\n");
  {
    Rig r;
    CHECK(r.bc.start_backflush());
    CHECK(r.pad.driven);
    CHECK(r.bc.snapshot().backflush_active);
    r.chatter(1000);
    CHECK(r.tripped());
    CHECK(!r.pad.driven);
    CHECK(!r.bc.snapshot().backflush_active);
    // ...and the pulses do not resume: the sequence is gone, the line stays open.
    r.pad.level = false;
    r.run(20000);
    CHECK(!r.pad.driven);
  }
  {
    Rig r;
    r.bc.toggle_manual_flush();
    CHECK(r.pad.driven);
    CHECK(r.bc.snapshot().flush_running);
    r.chatter(1000);
    CHECK(r.tripped());
    CHECK(!r.pad.driven);
    CHECK(!r.bc.snapshot().flush_running);
  }
  {
    // Mid-shot (Manual, line held by the user's flip): the shot ends, line opens.
    Rig r;
    r.set(true, 5000);
    CHECK(r.pad.driven);
    r.chatter(1000);
    CHECK(r.tripped());
    CHECK(!r.pad.driven);
    CHECK(r.bc.snapshot().phase == ShotPhase::kIdle);
  }
}

void test_reset() {
  std::printf("reset: re-trips under flicker, holds when quiet, paddle works again\n");
  Rig r;
  r.chatter(1000);
  CHECK(r.tripped());
  r.bc.reset_paddle_breaker();
  CHECK(!r.tripped());
  CHECK(r.pad.own_true == 1);
  CHECK(r.pad.owned);
  r.chatter(2000);  // still flickering -> trips again at once
  CHECK(r.tripped());
  CHECK(r.bc.snapshot().paddle_trip_seq == 2);
  CHECK(!r.pad.driven);
  // Quiet line, reset, a normal flip: the machine runs again.
  r.pad.level = false;
  r.run(1000);
  r.bc.reset_paddle_breaker();
  CHECK(!r.tripped());
  const int drives = r.pad.drive_true;
  r.set(true, 3000);
  CHECK(r.pad.driven);
  CHECK(r.pad.drive_true == drives + 1);
  r.set(false, 500);
  CHECK(!r.pad.driven);
  CHECK(!r.tripped());
  r.bc.reset_paddle_breaker();  // not tripped: a no-op
  CHECK(r.pad.own_true == 2);
}

// Reviewer's case (2026-11-03): a trip that lands on a backflush phase
// boundary used to fall through poll_clean's phase logic after cancel_shot
// had ended the cycle, logging a new pulse and leaving backflush_on set.
void test_trip_on_backflush_boundary() {
  std::printf("a trip landing on a backflush phase boundary leaves no stale pulse state\n");
  for (uint32_t lead = 0; lead <= 400; lead += 25) {
    Rig r;
    CHECK(r.bc.start_backflush());
    // The first pulse is flush_s (3 s) long; start the chatter so the 10th
    // rejected pulse lands around the boundary, sweeping across it.
    r.pad.level = false;
    r.run(3000 - 400 + lead);
    r.chatter(600);
    CHECK(r.tripped());
    CHECK(!r.pad.driven);
    CHECK(!r.bc.snapshot().backflush_active);
    CHECK(!r.bc.snapshot().backflush_on);
    r.pad.level = false;
    r.run(8000);
    CHECK(!r.pad.driven);
    CHECK(!r.bc.snapshot().backflush_on);
  }
}

void test_boot_adoption_is_not_a_pulse() {
  std::printf("boot with the paddle left ON adopts the level without counting\n");
  FakePaddle pad;
  FakeScale scale;
  BrewController bc{pad, scale};
  bc.seed(36.0f, static_cast<int>(ShotMode::kManual), 2.0f, 30, true, 3, 3, 2.0f, 3);
  pad.level = true;
  for (uint32_t t = 1000; t < 3000; t += 25) bc.poll(t);
  CHECK(!bc.snapshot().paddle_tripped);
  CHECK(!pad.driven);  // no surprise auto-start
}

// The Auto shot's baseline against a tare that lands late (2026-11-29: a
// partner Umbra's zero showed after the baseline deadline, the baseline
// stayed at the cup's weight and the shot ran to the machine's own limit).
// feed() is a live 10 Hz stream; run() alone is a stalled one.
void test_auto_baseline_and_limit() {
  auto stopped = [](Rig& r) {
    return !r.pad.driven && r.bc.snapshot().phase == ShotPhase::kSettling;
  };
  {
    // The normal flow: cup on, not tared; the tare lands at once.
    Rig r(ShotMode::kAuto);
    r.scale.weight = 200.0f;
    r.set(true, 100);
    CHECK(r.scale.tares == 1);
    CHECK(r.bc.snapshot().phase == ShotPhase::kBrewing);
    r.feed(0.0f, 9000);
    r.feed(33.0f, 200);
    CHECK(r.pad.driven);
    r.feed(34.5f, 200);  // target 36 - overshoot 2
    CHECK(stopped(r));
  }
  {
    // The tare shows 2 s after the flip: inside the deadline, nothing special.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.feed(200.0f, 1900);
    CHECK(!r.bc.snapshot().baseline_set);
    r.feed(0.0f, 200);
    CHECK(r.bc.snapshot().baseline_set);
    r.feed(20.0f, 9000);
    CHECK(r.pad.driven);
    r.feed(34.5f, 200);
    CHECK(stopped(r));
  }
  {
    // The tare lands after the deadline: the stale baseline is replaced by
    // the scale's zero and the stop comes at the target on the raw reading.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.feed(200.0f, 3000);        // deadline passes: baseline = 200
    CHECK(r.bc.snapshot().baseline_set);
    CHECK(r.bc.snapshot().start_weight_g > 199.0f);
    r.feed(0.0f, 400);           // the tare lands; not yet long enough
    CHECK(r.bc.snapshot().start_weight_g > 199.0f);
    r.feed(0.0f, 400);
    CHECK(r.bc.snapshot().start_weight_g == 0.0f);
    r.feed(33.0f, 6000);
    CHECK(r.pad.driven);
    r.feed(34.5f, 200);
    CHECK(stopped(r));
  }
  {
    // The same, landing in two steps with espresso already running.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.feed(200.0f, 3000);
    r.feed(90.0f, 100);
    r.feed(0.8f, 300);
    r.feed(1.6f, 300);
    r.feed(2.4f, 300);
    CHECK(r.bc.snapshot().start_weight_g == 0.0f);
    r.feed(20.0f, 6000);
    CHECK(r.pad.driven);
    r.feed(34.5f, 200);
    CHECK(stopped(r));
  }
  {
    // The tare never lands: the cup's weight stays the baseline, and the
    // stop still comes at the target.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.feed(200.0f, 9000);
    r.feed(233.0f, 200);
    CHECK(r.pad.driven);
    r.feed(234.5f, 200);
    CHECK(stopped(r));
  }
  {
    // Tare lost, then part of the load comes off (a saucer): the reading is
    // nowhere near zero, so the baseline stays and nothing stops.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 215.0f;
    r.set(true, 100);
    r.feed(215.0f, 9000);
    r.feed(150.0f, 3000);
    CHECK(r.pad.driven);
    CHECK(r.bc.snapshot().start_weight_g > 214.0f);
  }
  {
    // A healthy shot: one glitched zero, a glitch that the stream then
    // stalls on, and a knocked cup. None moves the baseline or stops early.
    Rig r(ShotMode::kAuto);
    r.set(true, 100);
    r.feed(0.0f, 9000);
    r.feed(25.0f, 500);
    r.feed(0.0f, 100);           // one bad sample
    r.feed(25.0f, 500);
    CHECK(r.pad.driven);
    r.scale.weight = 0.0f;       // a bad sample, then no fresh ones for 2 s
    r.run(2000);
    r.feed(25.0f, 500);
    r.feed(8.0f, 300);           // knocked: dips and comes back
    r.feed(25.0f, 500);
    r.feed(-30.0f, 1500);        // cup lifted off a tared scale, put back
    r.feed(25.0f, 500);
    CHECK(r.pad.driven);
    CHECK(r.bc.snapshot().start_weight_g == 0.0f);
    r.feed(34.5f, 200);
    CHECK(stopped(r));
  }
  {
    // Deadline baseline, glitch at zero, then the stream stalls: one sample
    // held for seconds is not evidence.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.feed(200.0f, 3000);
    r.scale.weight = 0.0f;
    ++r.scale.seq;
    r.run(3000);
    CHECK(r.bc.snapshot().start_weight_g > 199.0f);
    // ...and neither is zero seen on both sides of a scale blackout.
    r.feed(200.0f, 300);
    r.feed(0.0f, 300);
    r.scale.connected = false;
    r.run(1000);
    r.scale.connected = true;
    r.feed(0.0f, 300);
    CHECK(r.bc.snapshot().start_weight_g > 199.0f);
  }
  {
    // Known wrong outcome, kept fail-safe: tare lost, cup lifted for a
    // second and put back -> the shot stops when the cup returns, and that
    // stop does not teach the learned drip.
    Rig r(ShotMode::kAuto);
    r.scale.defer_tare = true;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.feed(200.0f, 9000);
    r.feed(220.0f, 500);
    r.feed(0.0f, 1000);
    r.feed(220.0f, 200);
    CHECK(stopped(r));
    r.feed(221.0f, 4000);        // settles into review
    CHECK(r.bc.snapshot().phase == ShotPhase::kReview);
    CHECK(r.bc.snapshot().overshoot_g == 2.0f);
  }
  {
    // The time limit: a shot that never reaches its target is ended at 60 s,
    // line open, through settle into review; the paddle is still ON, and
    // flipping it back OFF afterwards is the usual cleanup.
    Rig r(ShotMode::kAuto);
    r.set(true, 100);
    r.feed(0.0f, 58900);
    CHECK(r.pad.driven);
    CHECK(r.bc.snapshot().phase == ShotPhase::kBrewing);
    r.feed(0.0f, 1100);
    CHECK(stopped(r));
    CHECK(r.bc.snapshot().shot_ms >= 60000 && r.bc.snapshot().shot_ms < 60100);
    r.feed(0.0f, 4000);
    CHECK(r.bc.snapshot().phase == ShotPhase::kReview);
    const int drives = r.pad.drive_true;
    r.set(false, 500);
    CHECK(r.pad.drive_true == drives);
    CHECK(!r.pad.driven);
    CHECK(!r.tripped());
  }
  {
    // Manual shots have no limit: the user owns the paddle.
    Rig r(ShotMode::kManual);
    r.set(true, 90000);
    CHECK(r.pad.driven);
  }
  std::printf("auto shot: late, lost and stepped tares, glitches, the 60 s limit\n");
}

// Which mode runs: detection exists only without the wire, Auto only with it.
void test_mode_follows_wiring() {
  std::printf("shot mode follows the wiring\n");
  {
    Rig r(ShotMode::kDetect);  // a unit wired before v1.7 and left on Shot detect
    int wrote = -1;
    r.bc.set_shot_mode_persister([&](int m) { wrote = m; });
    CHECK(r.bc.snapshot().mode == ShotMode::kManual);
    CHECK(r.bc.snapshot().paddle_wired);
    CHECK(wrote == -1);  // read differently, never rewritten
    r.bc.set_wired_paddle(false);
    CHECK(r.bc.snapshot().mode == ShotMode::kDetect);
    CHECK(wrote == -1);
    r.bc.set_wired_paddle(true);  // the flip itself is what moves it
    CHECK(r.bc.snapshot().mode == ShotMode::kAuto);
    CHECK(wrote == static_cast<int>(ShotMode::kAuto));
    r.bc.set_wired_paddle(false);
    CHECK(r.bc.snapshot().mode == ShotMode::kDetect);
  }
  {
    Rig r(ShotMode::kManual);  // chosen by the user: stays
    r.bc.set_wired_paddle(false);
    r.bc.set_wired_paddle(true);
    CHECK(r.bc.snapshot().mode == ShotMode::kManual);
  }
  {
    // No scale saved: Manual, and the paddle still runs the timer.
    Rig r(ShotMode::kAuto);
    r.scale.connected = false;
    r.bc.set_scale_known_provider([] { return false; });
    CHECK(r.bc.snapshot().mode == ShotMode::kManual);
    r.set(true, 3000);
    CHECK(r.pad.driven && r.phase() == ShotPhase::kIdle);
    CHECK(r.bc.snapshot().shot_ms > 2500);
  }
}

void test_manual_shot() {
  std::printf("wired Manual: tracked with the scale, a timer without it\n");
  {
    // Cup on, not tared, 8 s of preinfusion, then flow. Never stopped by us.
    Rig r;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    CHECK(r.pad.driven && r.phase() == ShotPhase::kBrewing);
    CHECK(r.scale.tares == 0);
    CHECK(r.bc.snapshot().start_weight_g == 200.0f);
    r.feed(200.0f, 7900);
    r.pour(200.0f, 2.0f, 15000);  // 30 g
    CHECK(!r.bc.snapshot().stop_hint);
    r.pour(230.0f, 2.0f, 3000);   // 36 g: past target - 2 g - reaction
    CHECK(r.bc.snapshot().stop_hint);
    CHECK(r.pad.driven);          // only the person stops it
    CHECK(shows_net_weight(r.bc.snapshot()));
    r.pad.level = false;
    r.feed(237.0f, 500);
    CHECK(!r.pad.driven && r.phase() == ShotPhase::kSettling);
    CHECK(!r.bc.snapshot().stop_hint);
    const uint32_t ms = r.bc.snapshot().shot_ms;
    CHECK(ms > 25500 && ms < 26500);  // flip to flip
    r.feed(238.0f, 3500);
    CHECK(r.phase() == ShotPhase::kReview);
    CHECK(r.bc.snapshot().hint_overshoot_g > 2.0f);  // 38 g against 36: it taught
    CHECK(r.bc.snapshot().overshoot_g == 2.0f);      // the relay's own did not
    // A flip during the review starts the next shot at once.
    const uint32_t rejects = r.bc.snapshot().review_reject_seq;
    r.pad.level = true;
    r.feed(238.0f, 500);
    CHECK(r.pad.driven && r.phase() == ShotPhase::kBrewing);
    CHECK(r.bc.snapshot().review_reject_seq == rejects);
    CHECK(r.bc.snapshot().start_weight_g == 238.0f);
    CHECK(r.bc.snapshot().shot_ms < 600);
  }
  {
    // Flip first, then the cup, then the tare: the shot counts from the drops.
    Rig r;
    r.set(true, 1000);
    r.feed(120.0f, 100);
    r.feed(200.0f, 2900);
    CHECK(!r.bc.snapshot().stop_hint);  // a cup is not a finished shot
    r.feed(0.0f, 3000);
    r.pour(0.0f, 2.0f, 10000);
    const float base = r.bc.snapshot().start_weight_g;
    CHECK(base > -1.0f && base < 1.0f);
    CHECK(!r.bc.snapshot().stop_hint);
    // A pause in the flow and its return never move the baseline again.
    r.feed(20.0f, 4000);
    r.pour(20.0f, 2.0f, 7500);
    CHECK(r.bc.snapshot().start_weight_g == base);
    CHECK(r.phase() == ShotPhase::kBrewing);
    CHECK(r.bc.snapshot().stop_hint);
  }
  {
    // The same without a tare: the cup is the baseline.
    Rig r;
    r.set(true, 1000);
    r.feed(200.0f, 5000);
    r.pour(200.0f, 2.0f, 10000);
    CHECK(r.bc.snapshot().start_weight_g > 199.0f && r.bc.snapshot().start_weight_g < 201.0f);
    CHECK(!r.bc.snapshot().stop_hint);
  }
  {
    // A short rinse, and a long one that puts no weight on the scale.
    Rig r;
    r.set(true, 3000);
    r.set(false, 500);
    CHECK(r.phase() == ShotPhase::kIdle && r.bc.snapshot().shot_ms == 0);
    r.pad.level = true;
    r.feed(1.0f, 15000);
    CHECK(r.phase() == ShotPhase::kBrewing);
    r.pad.level = false;
    r.feed(1.0f, 500);
    // Long enough to be a pull beside the scale: not tracked, its time stays.
    CHECK(r.phase() == ShotPhase::kIdle);
    CHECK(r.bc.snapshot().shot_ms > 14500);
  }
  {
    // Scale away: never refused, timed, no phases, the time holds after.
    Rig r;
    r.scale.connected = false;
    r.set(true, 20000);
    CHECK(r.pad.driven && r.phase() == ShotPhase::kIdle);
    CHECK(r.bc.snapshot().scale_refuse_seq == 0);
    r.set(false, 1000);
    CHECK(!r.pad.driven);
    CHECK(r.bc.snapshot().shot_ms > 19000 && r.bc.snapshot().shot_ms < 21000);
  }
  {
    // Scale lost mid-shot: a blip is ridden out, a real loss leaves the timer.
    Rig r;
    r.set(true, 5000);
    r.scale.connected = false;
    r.run(2000);
    CHECK(r.phase() == ShotPhase::kBrewing);
    r.scale.connected = true;
    r.run(1000);
    r.scale.connected = false;
    r.run(5000);
    CHECK(r.pad.driven && r.phase() == ShotPhase::kIdle);
    const uint32_t ms = r.bc.snapshot().shot_ms;
    r.run(3000);
    CHECK(r.bc.snapshot().shot_ms == ms + 3000);
    r.set(false, 500);
    CHECK(!r.pad.driven);
  }
  {
    // A flip inside the drip tail runs the machine; the finished shot's time
    // and review are left alone.
    Rig r;
    r.set(true, 100);
    r.pour(0.0f, 2.0f, 15000);
    r.pad.level = false;
    r.feed(30.0f, 200);
    CHECK(r.phase() == ShotPhase::kSettling);
    const uint32_t ms = r.bc.snapshot().shot_ms;
    r.pad.level = true;
    r.feed(30.0f, 4000);
    CHECK(r.pad.driven && r.phase() == ShotPhase::kReview);
    CHECK(r.bc.snapshot().shot_ms == ms);
    r.set(false, 200);
    CHECK(!r.pad.driven && r.phase() == ShotPhase::kReview);
  }
  {
    // The cup lands half a second before the first drops.
    Rig r;
    r.set(true, 7000);
    r.feed(200.0f, 500);
    r.pour(200.0f, 2.0f, 15000);
    const float net = r.scale.weight - r.bc.snapshot().start_weight_g;
    CHECK(net > 28.0f && net < 31.0f);
    CHECK(!r.bc.snapshot().stop_hint);
  }
  {
    // A cup placed late under a shot that only drips is not a 200 g shot...
    Rig r;
    r.set(true, 2000);
    r.feed(200.0f, 10000);
    r.pad.level = false;
    r.feed(200.5f, 500);
    CHECK(r.phase() == ShotPhase::kIdle);
  }
  {
    // ...and a cup tared after the flip does not hide a real one, in steps or
    // with espresso already running.
    Rig r;
    r.scale.weight = 200.0f;
    r.set(true, 3000);
    r.pour(200.0f, 2.0f, 4000);  // 8 g
    r.feed(90.0f, 100);
    r.feed(0.0f, 600);
    r.pour(0.0f, 2.0f, 5000);    // 10 more
    const float net = r.scale.weight - r.bc.snapshot().start_weight_g;
    CHECK(net > 16.5f && net < 18.5f);
    r.pad.level = false;
    r.feed(10.0f, 4000);
    CHECK(r.phase() == ShotPhase::kReview);
  }
  {
    // The cup comes off before the paddle: the shot keeps its weight.
    for (uint32_t gap : {100u, 300u, 2000u}) {
      Rig r;
      r.scale.weight = 200.0f;
      r.set(true, 100);
      r.pour(200.0f, 2.0f, 18000);
      r.feed(80.0f, 100);
      r.feed(0.0f, gap);
      r.pad.level = false;
      r.feed(0.0f, 5000);
      CHECK(r.phase() == ShotPhase::kReview);
      const float net = r.scale.weight - r.bc.snapshot().start_weight_g;
      CHECK(net > 35.0f && net < 37.0f);
    }
    // The same inside the drip tail, just before the freeze would come.
    for (uint32_t gap = 200; gap <= 2800; gap += 100) {
      Rig r;
      r.scale.weight = 200.0f;
      r.set(true, 100);
      r.pour(200.0f, 2.0f, 18000);
      r.pad.level = false;
      r.feed(236.0f, gap);
      if (r.phase() != ShotPhase::kSettling) continue;
      r.feed(80.0f, 100);
      r.feed(0.0f, 4500);
      CHECK(r.phase() == ShotPhase::kReview);
      const float net = r.scale.weight - r.bc.snapshot().start_weight_g;
      CHECK(net > 35.0f && net < 37.0f);
    }
  }
  auto net_of = [](const Rig& r) { return r.scale.weight - r.bc.snapshot().start_weight_g; };
  {
    // The cup lands over several readings, the first of them light.
    Rig r;
    r.set(true, 3000);
    r.feed(0.0f, 1000);
    for (float w : {9.0f, 90.0f, 170.0f, 196.0f, 200.0f}) r.feed(w, 100);
    r.feed(200.0f, 2000);
    CHECK(net_of(r) > -0.5f && net_of(r) < 0.5f);
  }
  {
    // A scale showing 3 g at the flip, tared after it.
    Rig r;
    r.scale.weight = 3.0f;
    r.set(true, 1000);
    r.feed(3.0f, 500);
    r.feed(0.0f, 2000);
    CHECK(net_of(r) > -0.5f && net_of(r) < 0.5f);
  }
  {
    // One tare, whatever the scale showed and however little had landed.
    for (float at : {-30.0f, -14.0f, -8.0f, -5.0f, -3.0f, 3.0f, 8.0f, 14.0f, 30.0f}) {
      Rig r;
      r.scale.weight = at;
      r.set(true, 1000);
      r.feed(at, 1000);
      r.feed(0.0f, 1000);
      CHECK(net_of(r) > -0.5f && net_of(r) < 0.5f);
      r.pour(0.0f, 2.0f, 10000);
      CHECK(net_of(r) > 19.0f && net_of(r) < 20.1f);
    }
    // (Under ~3 g a tare looks like a touch let go: that much is lost.)
    for (float ms : {2500.0f, 5000.0f, 7000.0f, 9000.0f}) {
      Rig r;  // pre-tared cup, tared again with espresso in it
      r.set(true, 100);
      r.pour(0.0f, 2.0f, static_cast<uint32_t>(ms));
      r.feed(0.0f, 100);
      r.pour(0.0f, 2.0f, 5000);
      const float want = 2.0f * ms / 1000.0f + 10.0f;
      CHECK(net_of(r) > want - 2.5f && net_of(r) < want + 0.1f);  // ~1 s of 2 g/s
    }
    Rig r;  // untared and below zero: espresso crossing zero is no tare
    r.scale.weight = -10.0f;
    r.set(true, 100);
    r.pour(-10.0f, 4.0f, 6000);
    CHECK(r.bc.snapshot().start_weight_g == -10.0f);
  }
  {
    // Touches of every size, sudden or slow each way, leave the shot as it was.
    for (float push : {2.0f, 5.0f, 8.0f, 12.0f, 18.0f, 30.0f, 80.0f}) {
      for (float sign : {1.0f, -1.0f}) {
        for (int ramp = 0; ramp < 4; ++ramp) {
          for (uint32_t hold : {100u, 1000u}) {
            Rig r;
            r.scale.weight = 200.0f;
            r.set(true, 100);
            r.pour(200.0f, 2.0f, 10000);
            r.feed(220.0f, 1000);
            const float p = sign * push;
            if (ramp & 1) r.feed(220.0f + p / 2, 100);
            r.feed(220.0f + p, hold);
            if (ramp & 2) r.feed(220.0f + p / 2, 100);
            r.feed(220.0f, 2000);
            // Exact when small; a cup-sized one may cost the drips around it.
            const float slack = push < 15.0f ? 0.1f : 2.0f;
            CHECK(net_of(r) > 20.0f - slack && net_of(r) < 20.1f);
          }
        }
      }
    }
    // A cup lifted for a moment while it runs, and put back.
    Rig r;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.pour(200.0f, 2.0f, 10000);
    r.feed(0.0f, 300);
    r.pour(220.5f, 2.0f, 3000);
    CHECK(r.bc.snapshot().start_weight_g == 200.0f);
  }
  {
    // Cup off right after the paddle, on a hinted stop: the held weight is short
    // of its drips, so it teaches nothing.
    Rig r;
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.pour(200.0f, 2.0f, 17500);
    CHECK(r.bc.snapshot().stop_hint);
    r.pad.level = false;
    r.feed(235.0f, 200);
    r.feed(0.0f, 5000);
    CHECK(r.phase() == ShotPhase::kReview);
    CHECK(r.bc.snapshot().hint_overshoot_g == 2.0f);
  }
  {
    // The settle ends even if the scale never comes to rest, or goes silent.
    for (bool stall : {false, true}) {
      Rig r;
      r.scale.weight = 200.0f;
      r.set(true, 100);
      r.pour(200.0f, 2.0f, 18000);
      r.pad.level = false;
      r.feed(236.0f, 500);
      r.feed(0.0f, 100);
      if (stall) r.run(5500);
      else for (int i = 0; i < 28; ++i) r.feed(i % 2 != 0 ? 0.0f : 50.0f, 200);
      CHECK(r.phase() == ShotPhase::kReview);
    }
  }
  {
    // A stalled stream that resumes higher is espresso, not a cup.
    Rig r;
    r.set(true, 100);
    r.pour(0.0f, 2.0f, 5000);
    r.run(3500);
    r.pour(17.0f, 2.0f, 3000);
    CHECK(r.bc.snapshot().start_weight_g == 0.0f);
  }
  {
    // Back on in the drip tail with auto-flush set: the flush stays out of it.
    Rig r(ShotMode::kManual, 3);
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.pour(200.0f, 2.0f, 15000);
    r.pad.level = false;
    r.feed(230.0f, 300);
    r.pad.level = true;
    r.feed(230.0f, 4000);
    CHECK(r.phase() == ShotPhase::kReview);
    r.feed(0.0f, 12000);
    CHECK(r.pad.driven && !r.bc.snapshot().flush_running);
    r.set(false, 200);
    CHECK(!r.pad.driven);
  }
  {
    // The paddle left on: the shot closes at two minutes, the line stays.
    Rig r;
    r.set(true, 100);
    r.pour(0.0f, 2.0f, 18000);
    r.feed(36.0f, 101000);
    CHECK(r.phase() == ShotPhase::kBrewing);
    r.feed(36.0f, 6000);
    CHECK(r.phase() == ShotPhase::kReview && r.pad.driven);
    CHECK(r.bc.snapshot().hint_overshoot_g == 2.0f);
    Rig e;  // and with nothing in the cup
    e.set(true, 125000);
    CHECK(e.phase() == ShotPhase::kIdle && e.pad.driven);
    CHECK(e.bc.snapshot().shot_ms > 120000);
  }
  {
    // The auto-flush follows a tracked Manual shot once the cup comes off.
    Rig r(ShotMode::kManual, 3);
    r.scale.weight = 200.0f;
    r.set(true, 100);
    r.pour(200.0f, 2.0f, 15000);
    r.pad.level = false;
    r.feed(230.0f, 4500);
    CHECK(r.phase() == ShotPhase::kReview);
    r.feed(0.0f, 3500);
    CHECK(r.pad.driven && r.bc.snapshot().flush_running);
    r.feed(0.0f, 3500);
    CHECK(!r.pad.driven);
  }
}

}  // namespace

int main() {
  test_mode_follows_wiring();
  test_manual_shot();
  test_auto_baseline_and_limit();
  test_chatter_trips();
  test_backflush_never_trips();
  test_flush_flush_shot();
  test_short_pulses();
  test_trip_mid_cleaning();
  test_reset();
  test_trip_on_backflush_boundary();
  test_boot_adoption_is_not_a_pulse();
  if (g_fail != 0) {
    std::printf("paddle breaker: %d FAILED\n", g_fail);
    return 1;
  }
  std::printf("paddle breaker: all checks passed\n");
  return 0;
}
