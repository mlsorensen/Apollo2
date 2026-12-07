// Host check for core::ScaleBatteryEstimate — plain asserts, no framework.
//   make test-battery
// Builds with g++ against src/core/scale_battery_estimate.cpp only.

#include <cstdarg>
#include <cstdio>

#include "core/scale_battery_estimate.h"

using namespace core;

namespace core {
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  std::vprintf(fmt, ap);
  va_end(ap);
}
}  // namespace core

namespace {

constexpr std::time_t kT0 = 1'790'000'000;  // 2026-09
constexpr std::time_t kHour = 3600;
constexpr std::time_t kDay = 24 * kHour;
constexpr char kMac[] = "aa:bb:cc:dd:ee:01";

int checks = 0;
#define CHECK(x)                                                        \
  do {                                                                  \
    ++checks;                                                           \
    if (!(x)) {                                                         \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
      return 1;                                                         \
    }                                                                   \
  } while (0)

ScaleBatteryEstimate with_rate(int rate) {
  ScaleBatteryEstimate e;
  e.set_rate(rate);
  e.take_dirty();
  return e;
}

int test_no_reading() {
  ScaleBatteryEstimate e;
  CHECK(!e.view(kT0).valid);
  e.on_session_end(true, kT0);  // a sleep before any reading: nothing to freeze
  CHECK(e.state().stale_since == 0);
  CHECK(!e.view(kT0).valid);
  return 0;
}

int test_live_flicker_is_ram_only() {
  ScaleBatteryEstimate e;
  e.on_reading(35);
  CHECK(e.take_dirty());  // the first reading is worth keeping
  for (int i = 0; i < 20; ++i) e.on_reading(i % 2 ? 34 : 35);
  CHECK(!e.take_dirty());
  const ScaleBatteryView v = e.view(kT0);
  CHECK(v.valid && !v.estimated && v.pct == 34);  // live: the latest reading
  return 0;
}

int test_sleep_freezes_and_estimates() {
  ScaleBatteryEstimate e = with_rate(10);
  e.on_reading(80);
  e.on_reading(79);
  e.on_session_end(true, kT0);
  CHECK(e.take_dirty());
  CHECK(e.state().stale_since == kT0);
  CHECK(e.state().live_pct == 79);
  // Waking: the frozen value repeats, still stale.
  e.on_reading(79);
  ScaleBatteryView v = e.view(kT0 + 2 * kDay);
  CHECK(v.valid && v.estimated && v.pct == 59);
  v = e.view(kT0 + 2 * kDay + 12 * kHour);
  CHECK(v.pct == 54);
  // Floored at zero.
  CHECK(e.view(kT0 + 30 * kDay).pct == 0);
  // Later sleeps don't move the stale point.
  e.on_session_end(true, kT0 + kDay);
  CHECK(e.state().stale_since == kT0);
  CHECK(e.state().last_seen == kT0 + kDay);
  return 0;
}

int test_rate_setting() {
  ScaleBatteryEstimate e;
  CHECK(e.rate() == kScaleDrainDefaultPctPerDay);
  e.set_rate(8);
  CHECK(e.rate() == 8 && e.take_dirty());
  e.set_rate(8);
  CHECK(!e.take_dirty());  // unchanged: nothing to persist
  e.set_rate(99);
  CHECK(e.rate() == kScaleDrainMaxPctPerDay);
  e.set_rate(0);
  CHECK(e.rate() == kScaleDrainMinPctPerDay);
  return 0;
}

int test_disconnect_without_sleep_stays_live() {
  ScaleBatteryEstimate e;
  e.on_reading(60);
  e.on_session_end(false, kT0);
  CHECK(e.state().stale_since == 0);
  CHECK(!e.view(kT0 + kDay).estimated);
  return 0;
}

int test_changed_value_goes_live() {
  // Covers the charge restart (any direction: 85 frozen -> 28 plugged in, or
  // up to 100 after a charge Apollo slept through) and the sleep-Off case.
  ScaleBatteryEstimate e;
  e.on_reading(85);
  e.on_session_end(true, kT0);
  e.on_reading(85);
  CHECK(e.view(kT0 + kDay).estimated);
  e.take_dirty();
  e.on_reading(28);
  CHECK(e.take_dirty());
  const ScaleBatteryView v = e.view(kT0 + kDay);
  CHECK(v.valid && !v.estimated && v.pct == 28);
  CHECK(e.state().stale_since == 0);
  return 0;
}

int test_no_clock() {
  ScaleBatteryEstimate e;
  e.on_reading(70);
  e.on_session_end(true, 0);  // untrusted: never goes stale
  CHECK(e.state().stale_since == 0);
  e.on_session_end(true, kT0);
  // Stale, but now unknown: hold the last-live value.
  const ScaleBatteryView v = e.view(0);
  CHECK(v.valid && v.estimated && v.pct == 70);
  return 0;
}

int test_calibration() {
  ScaleBatteryEstimate e;
  e.on_reading(95);
  e.arm();
  CHECK(e.armed());
  CHECK(e.take_calibration_result() == kCalibrationNone);
  e.on_session_end(true, kT0);  // goes stale at 95: the run starts
  CHECK(e.state().cal_running && e.state().cal_start_pct == 95);
  for (int d = 1; d <= 12; ++d) {
    e.on_reading(95);  // frozen every morning
    e.on_session_end(true, kT0 + d * kDay);
  }
  // Dead after day 12's session; plugged in later — the changed reading ends
  // it. Plugged-in readings are inflated, but 23 is still below the start, so
  // it is taken as the measurement: 72 % over the 15 days to this reading.
  CHECK(e.take_calibration_result() == kCalibrationNone);
  e.on_reading(23, kT0 + 15 * kDay);
  CHECK(e.state().cal_result == 5);  // pending, so a reboot keeps it
  CHECK(e.calibration_drop_pct() == 72 && e.calibration_hours() == 15 * 24);
  e.take_dirty();
  CHECK(e.take_calibration_result() == 5);
  CHECK(e.take_dirty());                    // handing it out is persisted
  CHECK(e.take_calibration_result() == kCalibrationNone);  // once
  CHECK(!e.armed() && !e.state().cal_running);
  return 0;
}

// A helper for the no-clock cases: a run armed live at `start` %, gone stale
// at t0, with one later session so the scale was last seen three days on.
static ScaleBatteryEstimate running_from(int start, std::time_t t0) {
  ScaleBatteryEstimate e;
  e.on_reading(start, t0);
  e.arm();
  e.on_session_end(true, t0);
  e.on_reading(start);
  e.on_session_end(true, t0 + 3 * kDay);
  return e;
}

int test_calibration_ending_without_clock() {
  // The ending reading comes with no trusted clock: it is held back, and the
  // gauge stays stale, until the clock is there in the same connection.
  {
    ScaleBatteryEstimate e = running_from(95, kT0);
    e.on_reading(23);  // now = 0: NTP late
    CHECK(e.take_calibration_result() == kCalibrationNone);
    CHECK(e.calibration_end_held());
    CHECK(e.armed() && e.state().cal_running && e.state().stale_since != 0);
    CHECK(e.state().live_pct == 95);
    e.on_reading(23);  // still no clock
    CHECK(e.take_calibration_result() == kCalibrationNone);
    e.on_reading(23, kT0 + 15 * kDay);  // a reading after the sync: scored as usual
    CHECK(e.calibration_drop_pct() == 72 && e.calibration_hours() == 15 * 24);
    CHECK(e.take_calibration_result() == 5);
    CHECK(!e.armed() && !e.calibration_end_held());
    CHECK(e.state().stale_since == 0 && e.state().live_pct == 23);
  }
  // NTP lands a few seconds after the scale: the grace tick scores the run
  // from the level in hand, without waiting for the scale to report again.
  {
    ScaleBatteryEstimate e = running_from(60, kT0);
    e.on_reading(50);
    for (int i = 0; i < 30; ++i) e.on_hold_tick(0);
    CHECK(e.take_calibration_result() == kCalibrationNone);
    e.on_hold_tick(kT0 + 2 * kDay);
    CHECK(!e.calibration_end_held());
    CHECK(e.calibration_drop_pct() == 10 && e.take_calibration_result() == 5);
    CHECK(e.state().stale_since == 0 && e.state().live_pct == 50);
  }
  // The level scored is the latest one read while held, not the first.
  {
    ScaleBatteryEstimate e = running_from(60, kT0);
    e.on_reading(51);
    e.on_reading(50);
    e.on_hold_tick(kT0 + 2 * kDay);
    CHECK(e.calibration_drop_pct() == 10 && e.state().live_pct == 50);
  }
  // Fully offline and connected: the grace runs out. The run fails and says
  // why; it is never scored as a full drain. The gauge goes live at the level
  // in hand, since the restart is known.
  {
    ScaleBatteryEstimate e = running_from(95, kT0);
    e.on_reading(60);
    for (int i = 0; i < kCalibrationClockGraceTicks - 1; ++i) e.on_hold_tick(0);
    CHECK(e.armed() && e.state().cal_running);  // still inside the grace
    e.on_hold_tick(0);
    CHECK(!e.calibration_end_held() && !e.armed() && !e.state().cal_running);
    CHECK(e.calibration_hours() == kCalibrationNoClockHours && e.calibration_drop_pct() == 0);
    CHECK(e.state().cal_result == kCalibrationTooShort);  // what the blob stores
    CHECK(e.state().stale_since == 0 && e.state().live_pct == 60);
    CHECK(e.take_calibration_result() == kCalibrationNoClock);
    CHECK(e.take_calibration_result() == kCalibrationNone);
  }
  // A plain link drop inside the grace: the run is kept and the held level is
  // dropped with the session. The grace count carries over, so short offline
  // sessions still add up to the failure.
  {
    ScaleBatteryEstimate e = running_from(50, kT0);
    e.on_reading(40);
    for (int i = 0; i < kCalibrationClockGraceTicks - 5; ++i) e.on_hold_tick(0);
    e.on_session_end(false, 0);
    CHECK(e.armed() && e.state().cal_running && !e.calibration_end_held());
    for (int i = 0; i < 100; ++i) e.on_hold_tick(0);  // nothing held: not counted
    CHECK(e.armed() && e.state().cal_running);
    e.on_reading(40);
    for (int i = 0; i < 4; ++i) e.on_hold_tick(0);
    CHECK(e.armed() && e.state().cal_running);
    e.on_hold_tick(0);  // the grace, added up over both sessions, is spent
    CHECK(e.take_calibration_result() == kCalibrationNoClock);
  }
  // ... and a clock in the next session scores it from THAT session's reading.
  // Charged in between: the old held 40 must not be scored as a 10 % drop.
  {
    ScaleBatteryEstimate e = running_from(50, kT0);
    e.on_reading(40);                // restarted, no clock: held
    e.on_session_end(false, 0);      // link drop
    e.on_hold_tick(kT0 + 3 * kDay);  // clock is back, but nothing read yet
    CHECK(e.armed() && e.state().cal_running);
    CHECK(e.take_calibration_result() == kCalibrationNone);
    e.on_reading(100, kT0 + 3 * kDay);  // this session's reading: came back charged
    CHECK(e.calibration_drop_pct() == 50 && e.calibration_hours() == 72);
    CHECK(e.take_calibration_result() == 17);  // 50 % over the 3 days to "last seen"
  }
  // We put the scale to sleep with the ending still held and no clock: not a
  // sync race, and its gauge re-freezes, so the run fails there and then.
  {
    ScaleBatteryEstimate e = running_from(50, kT0);
    e.on_reading(40);
    e.on_session_end(true, 0);
    CHECK(!e.armed() && !e.state().cal_running && !e.calibration_end_held());
    CHECK(e.state().stale_since == 0 && e.state().live_pct == 40);
    CHECK(e.take_calibration_result() == kCalibrationNoClock);
    // Two days on it reports the re-frozen 40: just a live reading, no result.
    e.on_reading(40, kT0 + 4 * kDay);
    CHECK(e.take_calibration_result() == kCalibrationNone);
  }
  // The clock arrives and the session ends before a grace tick runs: scored,
  // and the session's own end does not move "last seen" under the run.
  {
    ScaleBatteryEstimate e = running_from(50, kT0);
    e.on_reading(40);
    e.on_session_end(true, kT0 + 4 * kDay);
    CHECK(e.calibration_drop_pct() == 10 && e.calibration_hours() == 96);
    CHECK(e.take_calibration_result() == 3);  // 2.5, rounded
    CHECK(e.state().stale_since == static_cast<uint32_t>(kT0 + 4 * kDay));  // asleep again
    CHECK(e.state().live_pct == 40);
  }
  // A scale that comes back CHARGED with no clock is held like any other and
  // scored by the came-back-charged rule once the clock arrives.
  {
    ScaleBatteryEstimate e = running_from(40, kT0);
    e.on_reading(100);
    CHECK(e.calibration_end_held() && e.armed());
    e.on_hold_tick(kT0 + 5 * kDay);
    CHECK(e.calibration_drop_pct() == 40 && e.calibration_hours() == 72);
    CHECK(e.take_calibration_result() == 13);
  }
  // The gauge flickers back to the start value before the clock arrives: a
  // reading is in hand, so it is weighed (a 0 drop: too little, the run goes
  // on and the user is asked).
  {
    ScaleBatteryEstimate e = running_from(30, kT0);
    e.on_reading(25);
    e.on_reading(30);
    e.on_hold_tick(kT0 + 4 * kDay);
    CHECK(e.calibration_end_held() && e.armed() && e.state().cal_running);
    CHECK(e.state().stale_since == static_cast<uint32_t>(kT0));
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    // Weighed: later ticks have nothing to wait for and never fail the run.
    for (int i = 0; i < kCalibrationClockGraceTicks + 5; ++i) e.on_hold_tick(0);
    CHECK(e.armed() && e.take_calibration_result() == kCalibrationNone);
  }
  // One point off the start with no clock is flicker: not even held.
  {
    ScaleBatteryEstimate e = running_from(30, kT0);
    e.on_reading(29);
    e.on_reading(31);
    CHECK(!e.calibration_end_held() && e.state().cal_running);
    CHECK(e.view(kT0 + 3 * kDay).estimated);
  }
  // Cancel while an ending is held: nothing fails later, and the gauge goes
  // live at the level in hand.
  {
    ScaleBatteryEstimate e = running_from(95, kT0);
    e.on_reading(90);
    e.disarm();
    CHECK(!e.armed() && !e.calibration_end_held());
    CHECK(e.state().stale_since == 0 && e.state().live_pct == 90);
    for (int i = 0; i < kCalibrationClockGraceTicks + 5; ++i) e.on_hold_tick(0);
    CHECK(e.take_calibration_result() == kCalibrationNone);
  }
  // A stored state that claims a run with nothing to measure is brought back
  // to "armed"; a running run is always an armed one.
  {
    ScaleBatteryState st;
    st.have_live = true;
    st.live_pct = 70;
    st.cal_running = true;  // but not stale, and the armed flag is missing
    ScaleBatteryEstimate e;
    e.load(st);
    CHECK(!e.state().cal_running && e.armed());
    st.stale_since = static_cast<uint32_t>(kT0);
    st.cal_start_pct = 70;
    e.load(st);
    CHECK(e.state().cal_running && e.armed());
  }
  // Stored by a build that waited for the next sleep: armed on a gauge that
  // was already stale. The run starts at load, so the next restart scores it.
  {
    ScaleBatteryState st;
    st.have_live = true;
    st.live_pct = 35;
    st.stale_since = static_cast<uint32_t>(kT0);
    st.last_seen = static_cast<uint32_t>(kT0);
    st.cal_armed = true;
    ScaleBatteryEstimate e;
    e.load(st);
    CHECK(e.state().cal_running && e.state().cal_start_pct == 35 && !e.dirty());
    e.on_reading(22, kT0 + 4 * kDay);
    CHECK(e.calibration_drop_pct() == 13 && e.take_calibration_result() == 3);
  }
  // Armed again while an ending is held: the level in hand goes live and the
  // new arm waits for the next sleep; it does not re-run the old stale period.
  {
    ScaleBatteryEstimate e = running_from(60, kT0);
    e.on_reading(50);
    e.arm();
    CHECK(e.armed() && !e.state().cal_running && !e.calibration_end_held());
    CHECK(e.state().stale_since == 0 && e.state().live_pct == 50);
  }
  // A below-start reading with a clock that stepped back behind the stale
  // stamp measures nothing: too little, never a full drain. The run goes on.
  {
    ScaleBatteryEstimate e = running_from(60, kT0);
    e.on_reading(55, kT0 - kHour);
    CHECK(e.calibration_drop_pct() == 0 && e.state().cal_running);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
  }
  // Came back charged with no clock, link drop, then a clocked session with
  // no battery reading at all: that session must not move "last seen", or the
  // flat-when-last-seen span would grow past the recharge.
  {
    ScaleBatteryEstimate e = running_from(40, kT0);  // last seen at kT0 + 1 day
    e.on_reading(100);                               // recharged, no clock: held
    e.on_session_end(false, 0);
    e.on_session_end(false, kT0 + 9 * kDay);         // connected and dropped, nothing read
    e.on_reading(100, kT0 + 10 * kDay);
    CHECK(e.calibration_drop_pct() == 40 && e.calibration_hours() == 72);
  }
  // While an ending is held the readout shows the real reading in hand, not
  // the frozen value's estimate.
  {
    ScaleBatteryEstimate e = running_from(60, kT0);
    e.on_reading(6);
    const ScaleBatteryView v = e.view(0);
    CHECK(v.valid && v.pct == 6 && !v.estimated);
  }

  ScaleBatteryEstimate e;
  // Armed at 80 and came back charged to 100: the reading is above the
  // start, so the pack is taken to have died when last seen: 80 % / 10 days.
  e.on_reading(80);
  e.arm();
  e.on_session_end(true, kT0 + 20 * kDay);
  e.on_reading(80);
  e.on_session_end(true, kT0 + 30 * kDay);
  e.on_reading(100, kT0 + 31 * kDay);
  CHECK(e.calibration_drop_pct() == 80 && e.calibration_hours() == 10 * 24);
  CHECK(e.take_calibration_result() == 8);
  // Armed at 95 and charged back to exactly 95 while Apollo wasn't looking:
  // the frozen value repeats, and the first real tick down is one point off
  // the start: flicker, so the run just goes on.
  e.on_reading(95);
  e.arm();
  e.on_session_end(true, kT0 + 40 * kDay);
  e.on_reading(95, kT0 + 52 * kDay);
  CHECK(e.take_calibration_result() == kCalibrationNone);
  e.on_reading(94, kT0 + 52 * kDay);
  CHECK(e.take_calibration_result() == kCalibrationNone);
  CHECK(e.state().cal_running && e.view(kT0 + 52 * kDay).estimated);
  return 0;
}

int test_calibration_from_restart_reading() {
  // Owner's case: armed at 95 %, the scale restarted (re-pairing, or its
  // button) after 13.8 days and reads 2 % live: 93 % over 13.8 days = 6.7.
  ScaleBatteryEstimate e;
  e.on_reading(95);
  e.arm();
  e.on_session_end(true, kT0);
  e.on_reading(95);
  e.on_session_end(true, kT0 + 13 * kDay);
  const std::time_t end = kT0 + 13 * kDay + 19 * kHour;
  e.on_reading(2, end);
  CHECK(e.calibration_drop_pct() == 93 && e.calibration_hours() == 13 * 24 + 19);
  CHECK(e.take_calibration_result() == 7);
  CHECK(!e.armed() && e.state().stale_since == 0 && e.state().live_pct == 2);
  // Re-armed from the live 2 %: the next run measures from there.
  e.arm();
  CHECK(e.calibration_drop_pct() == 0 && e.calibration_hours() == 0);
  e.on_session_end(true, end + kHour);
  CHECK(e.state().cal_running && e.state().cal_start_pct == 2);
  return 0;
}

int test_calibration_guard_rails() {
  // Exactly at both limits: accepted (10 % over 48 h = 5 %/day).
  {
    ScaleBatteryEstimate e = running_from(95, kT0);
    e.on_reading(85, kT0 + 2 * kDay);
    CHECK(e.take_calibration_result() == 5);
    CHECK(!e.armed() && e.state().stale_since == 0);
  }
  // Under 48 h, whatever the drop: the run is NOT ended. The level is held
  // for the readout, the stale stamp the run counts from is kept, and the
  // question is raised with how far the run has got.
  {
    ScaleBatteryEstimate e;
    e.on_reading(95);
    e.arm();
    e.on_session_end(true, kT0);
    e.take_dirty();
    e.on_reading(65, kT0 + 11 * kHour);
    CHECK(e.armed() && e.state().cal_running && e.calibration_end_held());
    CHECK(e.state().stale_since == static_cast<uint32_t>(kT0) && e.state().live_pct == 95);
    CHECK(e.state().cal_result == kCalibrationTooShort);  // what the blob stores
    CHECK(e.take_dirty());                                // so a reboot still asks
    CHECK(e.calibration_drop_pct() == 30 && e.calibration_hours() == 11);
    const ScaleBatteryView v = e.view(kT0 + 11 * kHour);
    CHECK(v.valid && v.pct == 65 && !v.estimated);  // the real reading, while connected
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    CHECK(e.take_calibration_result() == kCalibrationNone);  // once
    CHECK(calibration_rate_from(e.calibration_drop_pct(), e.calibration_hours()) ==
          kScaleDrainMaxPctPerDay);  // 30 % in 11 h, clamped: the user's to take or not
    // Keep going: later short readings in this session hold the level and ask
    // nothing more.
    e.on_reading(57, kT0 + 40 * kHour);
    CHECK(e.take_calibration_result() == kCalibrationNone && e.state().cal_running);
    // The session ends: the held level goes with it, the run and its start
    // stay, and the readout is the estimate again.
    e.on_session_end(true, kT0 + 41 * kHour);
    CHECK(!e.calibration_end_held() && e.state().cal_running);
    CHECK(e.state().stale_since == static_cast<uint32_t>(kT0));
    CHECK(e.state().last_seen == static_cast<uint32_t>(kT0 + 41 * kHour));
    CHECK(calibration_rate_from(9, 48) == 5 && calibration_rate_from(0, 48) == 0 &&
          calibration_rate_from(9, 0) == 0 && calibration_rate_from(1, 2000) == 1);
    CHECK(e.view(kT0 + 41 * kHour).estimated);
    // The next session's short reading asks again, with its own figures.
    e.on_reading(56, kT0 + 42 * kHour);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    CHECK(e.calibration_drop_pct() == 39 && e.calibration_hours() == 42);
    e.on_session_end(true, kT0 + 43 * kHour);
    // The first reading past both limits is the measurement, from the
    // original start: 45 % over 48 h.
    e.on_reading(50, kT0 + 2 * kDay);
    CHECK(e.calibration_drop_pct() == 45 && e.calibration_hours() == 48);
    CHECK(e.take_calibration_result() == 23);
    CHECK(!e.armed() && e.state().stale_since == 0 && e.state().live_pct == 50);
  }
  // Under 10 % of drop, however long: asked, not ended. The bench run of
  // 2026-11-17 (9 % over 48.1 h) is this case since the limits went to
  // 10 % / 48 h; kept going, it completes at the next point down.
  {
    ScaleBatteryEstimate e;
    e.on_reading(45);
    e.arm();
    e.on_session_end(true, kT0);
    e.on_reading(36, kT0 + 173122);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    CHECK(e.calibration_drop_pct() == 9 && e.calibration_hours() == 48);
    e.on_reading(35, kT0 + 3 * kDay);
    CHECK(e.calibration_drop_pct() == 10 && e.take_calibration_result() == 3);
  }
  // This morning's case (2026-12-07): asleep at 55, woken 18 h later reading
  // 56. One point is flicker: nothing ends, nothing is asked, and the gauge
  // stays as it was.
  {
    ScaleBatteryEstimate e;
    e.on_reading(55);
    e.arm();
    e.on_session_end(true, kT0);
    e.take_dirty();
    e.on_reading(56, kT0 + 64547);
    e.on_reading(54, kT0 + 64547);
    CHECK(e.take_calibration_result() == kCalibrationNone);
    CHECK(e.state().cal_running && !e.calibration_end_held() && !e.take_dirty());
    CHECK(e.view(kT0 + 64547).estimated);
    // Two points down is a reading: weighed (too little yet), then asked.
    e.on_reading(53, kT0 + 64547);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    // With a reading in hand, a flicker back to the start is weighed too.
    e.on_reading(55, kT0 + 64547);
    CHECK(e.view(kT0 + 64547).pct == 55 && !e.view(kT0 + 64547).estimated);
  }
  // Cancel after the question: the run ends, the gauge goes live at the level
  // in hand, and no stale "incomplete" is left to report.
  {
    ScaleBatteryEstimate e = running_from(80, kT0);
    e.on_reading(75, kT0 + 4 * kDay);
    e.disarm();  // before the UI even took the question
    CHECK(!e.armed() && e.state().stale_since == 0 && e.state().live_pct == 75);
    CHECK(e.take_calibration_result() == kCalibrationNone);
  }
  // Start over after the question: the level in hand goes live and the new
  // run waits for the next sleep, starting from the level it then has.
  {
    ScaleBatteryEstimate e = running_from(80, kT0);
    e.on_reading(75, kT0 + 4 * kDay);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    e.arm();
    CHECK(e.armed() && !e.state().cal_running && e.state().stale_since == 0);
    e.on_reading(74);
    e.on_session_end(true, kT0 + 4 * kDay + kHour);
    CHECK(e.state().cal_running && e.state().cal_start_pct == 74);
    CHECK(e.state().stale_since == static_cast<uint32_t>(kT0 + 4 * kDay + kHour));
  }
  // A question raised but not yet shown survives a reboot, and is not raised
  // twice for the reading that follows.
  {
    ScaleBatteryEstimate e = running_from(80, kT0);
    e.on_reading(75, kT0 + 4 * kDay);
    uint8_t blob[kScaleBatteryBlobLen];
    pack_scale_battery(e.state(), kMac, blob);
    ScaleBatteryState st;
    CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &st));
    ScaleBatteryEstimate b;
    b.load(st);
    CHECK(b.state().cal_running && b.calibration_drop_pct() == 5);
    b.on_reading(74, kT0 + 4 * kDay);
    CHECK(b.take_calibration_result() == kCalibrationShortAsk);
    CHECK(b.take_calibration_result() == kCalibrationNone);
  }
  // Came back charged inside the guard rails: a charged pack cannot be
  // carried on from, so the run ends, with its figure offered all the same
  // (60 % over the day to "last seen", clamped).
  {
    ScaleBatteryEstimate e;
    e.on_reading(60);
    e.arm();
    e.on_session_end(true, kT0);
    e.on_session_end(true, kT0 + kDay);
    e.on_reading(100, kT0 + kDay + kHour);
    CHECK(e.calibration_drop_pct() == 60 && e.calibration_hours() == 24);
    CHECK(e.take_calibration_result() == kScaleDrainMaxPctPerDay);
    CHECK(!e.armed() && e.state().stale_since == 0 && e.state().live_pct == 100);
  }
  // Review cases (2026-12-07).
  // Kept going, then put on the charger in the same session: the scale is
  // charging in view, so the run ends on the level it had before the charge
  // (3 % over 20 h), not as "ran flat", and not with no figure.
  {
    ScaleBatteryEstimate e;
    e.on_reading(55);
    e.arm();
    e.on_session_end(true, kT0);
    e.on_reading(52, kT0 + 20 * kHour);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    e.on_reading(53, kT0 + 20 * kHour);  // flicker around the level in hand
    CHECK(e.state().cal_running);
    e.on_reading(55, kT0 + 20 * kHour + 600);  // two above the 53 in hand
    CHECK(!e.armed() && e.state().stale_since == 0 && e.state().live_pct == 55);
    CHECK(e.calibration_drop_pct() == 2 && e.calibration_hours() == 20);
    CHECK(e.take_calibration_result() == 2);  // 2 % in 20 h
  }
  // A level weighed as too little, then the clock goes away (WiFi or time
  // sync switched off): neither a later reading nor our own sleep command
  // may fail the run as "no clock".
  {
    ScaleBatteryEstimate e = running_from(80, kT0);
    e.on_reading(75, kT0 + 4 * kDay);
    CHECK(e.take_calibration_result() == kCalibrationShortAsk);
    e.on_reading(74, 0);
    for (int i = 0; i < kCalibrationClockGraceTicks + 5; ++i) e.on_hold_tick(0);
    CHECK(e.state().cal_running && e.view(0).pct == 74);
    e.on_session_end(true, 0);
    CHECK(e.state().cal_running && !e.calibration_end_held());
    CHECK(e.take_calibration_result() == kCalibrationNone);
  }
  // A question stored before a reboot does not pin its figures: the next
  // reading refreshes them.
  {
    ScaleBatteryEstimate e = running_from(80, kT0);
    e.on_reading(77, kT0 + 4 * kDay);
    ScaleBatteryEstimate b;
    b.load(e.state());
    b.on_reading(72, kT0 + 5 * kDay);
    CHECK(b.calibration_drop_pct() == 8 && b.calibration_hours() == 120);
    CHECK(b.take_calibration_result() == kCalibrationShortAsk);
  }
  // Too full to start from: a run armed live and then charged up before the
  // sleep stays armed and starts at a later sleep, once the level allows.
  {
    ScaleBatteryEstimate e;
    e.on_reading(90);
    CHECK(e.start_level_pct() == 90);
    e.arm();
    e.on_reading(100);
    CHECK(e.start_level_pct() == 100);
    e.on_session_end(true, kT0);
    CHECK(e.armed() && !e.state().cal_running);
    e.on_reading(kCalibrationMaxStartPct);  // used down to the limit: live again
    e.on_session_end(true, kT0 + kDay);
    CHECK(e.state().cal_running && e.state().cal_start_pct == kCalibrationMaxStartPct);
    CHECK(e.state().stale_since == static_cast<uint32_t>(kT0 + kDay));
  }
  {
    ScaleBatteryEstimate e;
    CHECK(e.start_level_pct() == -1);
    e.on_reading(kCalibrationMaxStartPct);
    e.arm();
    e.on_session_end(true, kT0);
    CHECK(e.state().cal_running && e.state().cal_start_pct == kCalibrationMaxStartPct);
  }
  // Charged before it was seen again at all: no span, so no figure.
  {
    ScaleBatteryEstimate e;
    e.on_reading(60);
    e.arm();
    e.on_session_end(true, kT0);
    e.on_reading(100, kT0 + kHour);
    CHECK(e.take_calibration_result() == kCalibrationTooShort && !e.armed());
  }
  return 0;
}

int test_calibration_flicker_above_start_is_not_a_charge() {
  // Owner's case (2026-11-13): stale at 46, restarted days later with no
  // charge, the live gauge reads 47 (+-1 flicker). That is a ~0 drop, not a
  // full drain: too short, never "46 % over the span".
  ScaleBatteryEstimate e;
  e.on_reading(46);
  e.arm();
  e.on_session_end(true, kT0);
  e.on_reading(46);
  e.on_session_end(true, kT0 + 2 * kDay);
  e.on_reading(47, kT0 + 2 * kDay + kHour);
  CHECK(e.take_calibration_result() == kCalibrationNone);  // flicker: the run goes on
  CHECK(e.state().cal_running);
  // Two above is a charge: the full-drain arithmetic, 46 % / 2 days.
  ScaleBatteryEstimate f;
  f.on_reading(46);
  f.arm();
  f.on_session_end(true, kT0 + 10 * kDay);
  f.on_reading(46);
  f.on_session_end(true, kT0 + 12 * kDay);
  f.on_reading(48, kT0 + 12 * kDay + kHour);
  CHECK(f.take_calibration_result() == 23);
  CHECK(f.calibration_drop_pct() == 46 && f.calibration_hours() == 48);
  return 0;
}

int test_calibration_pending_detail_round_trip() {
  ScaleBatteryEstimate e;
  e.on_reading(95);
  e.arm();
  e.on_session_end(true, kT0);
  e.on_reading(35, kT0 + 6 * kDay);  // 60 % / 6 days
  uint8_t blob[kScaleBatteryBlobLen];
  pack_scale_battery(e.state(), kMac, blob);
  ScaleBatteryState s;
  CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &s));
  CHECK(s.cal_result == 10 && s.cal_drop == 60 && s.cal_hours == 6 * 24);
  // A pre-v1.4 blob has zeros there: no detail, the result still stands.
  blob[17] = blob[18] = blob[19] = 0;
  CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &s));
  CHECK(s.cal_result == 10 && s.cal_drop == 0 && s.cal_hours == 0);
  return 0;
}

int test_calibration_old_tail() {
  // (kept as the old ending of test_calibration: the pending result is handed
  // out once and persisted)
  ScaleBatteryEstimate e;
  e.on_reading(95);
  e.arm();
  e.on_session_end(true, kT0);
  for (int d = 1; d <= 12; ++d) {
    e.on_reading(95);
    e.on_session_end(true, kT0 + d * kDay);
  }
  e.on_reading(23, kT0 + 15 * kDay);
  CHECK(e.state().cal_result == 5);  // pending, so a reboot keeps it
  e.take_dirty();
  CHECK(e.take_calibration_result() == 5);  // 72 % / 15 days = 4.8
  CHECK(e.take_dirty());                    // handing it out is persisted
  CHECK(e.take_calibration_result() == kCalibrationNone);  // once
  CHECK(!e.armed() && !e.state().cal_running);
  return 0;
}

int test_calibration_too_short_is_asked() {
  // Armed, slept once, restarted an hour later well down: too soon to
  // measure. The user is asked; the run is not thrown away.
  ScaleBatteryEstimate e;
  e.on_reading(95);
  e.arm();
  e.on_session_end(true, kT0);
  e.on_reading(30, kT0 + kHour);
  CHECK(e.take_calibration_result() == kCalibrationShortAsk);
  CHECK(e.armed() && e.state().cal_running);
  // A clock that went backwards reads the same way.
  ScaleBatteryEstimate f;
  f.on_reading(95);
  f.arm();
  f.on_session_end(true, kT0 + kDay);
  ScaleBatteryState s = f.state();
  s.last_seen = static_cast<uint32_t>(kT0);
  f.load(s);
  f.on_reading(40, kT0);
  CHECK(f.take_calibration_result() == kCalibrationShortAsk);
  CHECK(f.calibration_drop_pct() == 0 && f.calibration_hours() == 0);
  return 0;
}

int test_calibration_armed_while_stale_starts_at_once() {
  // The bench case (issue #18): the gauge froze at 35 %, the run was armed
  // two days into that stale period, the scale was dozed again that night and
  // restarted two days later reading 22 %. The run counts from the freeze.
  ScaleBatteryEstimate e;
  e.on_reading(35);
  e.on_session_end(true, kT0);
  e.on_reading(35);                       // woken: still the frozen value
  e.arm();                                // armed into the frozen gauge
  CHECK(e.armed() && e.state().cal_running && e.state().cal_start_pct == 35);
  CHECK(e.state().stale_since == static_cast<uint32_t>(kT0));
  e.on_session_end(true, kT0 + 2 * kDay); // the doze that night changes nothing
  CHECK(e.state().cal_running && e.state().cal_start_pct == 35);
  CHECK(e.state().stale_since == static_cast<uint32_t>(kT0));
  e.on_reading(22, kT0 + 4 * kDay);       // restarted: 13 % over 4 days
  CHECK(e.calibration_drop_pct() == 13 && e.calibration_hours() == 4 * 24);
  CHECK(e.take_calibration_result() == 3);
  CHECK(!e.armed());
  // Armed while stale, then it comes back charged before any further session:
  // nothing to measure, and the user is told rather than left armed.
  e.on_reading(90);
  e.on_session_end(true, kT0 + 10 * kDay);
  e.arm();
  e.on_reading(100, kT0 + 10 * kDay + kHour);
  CHECK(e.take_calibration_result() == kCalibrationTooShort);
  // Armed while live still waits for the sleep.
  e.arm();
  CHECK(e.armed() && !e.state().cal_running);
  e.on_reading(95);  // used down from full: 100 % would be too full to start from
  e.on_session_end(true, kT0 + 11 * kDay);
  CHECK(e.state().cal_running && e.state().cal_start_pct == 95);
  return 0;
}

int test_calibration_clamped_and_disarm() {
  // A run that would compute above the range is clamped.
  ScaleBatteryEstimate e;
  e.on_reading(95);
  e.arm();
  e.on_session_end(true, kT0);
  e.on_reading(2, kT0 + 2 * kDay);  // 93 % in two days
  CHECK(e.take_calibration_result() == kScaleDrainMaxPctPerDay);
  e.on_reading(49);
  e.arm();
  e.disarm();
  e.on_session_end(true, kT0 + 2 * kDay + 2 * kHour);
  CHECK(!e.state().cal_running);
  return 0;
}

int test_blob_round_trip() {
  ScaleBatteryEstimate a = with_rate(12);
  a.on_reading(66);
  a.arm();
  a.on_session_end(true, kT0);
  uint8_t blob[kScaleBatteryBlobLen];
  pack_scale_battery(a.state(), kMac, blob);
  ScaleBatteryState s;
  CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &s));
  ScaleBatteryEstimate b;
  b.load(s);
  CHECK(b.rate() == 12);
  const ScaleBatteryView v = b.view(kT0 + kDay);
  CHECK(v.estimated && v.pct == 54);
  CHECK(b.state().cal_running && b.state().cal_start_pct == 66);
  CHECK(b.state().stale_since == kT0 && b.state().last_seen == kT0);
  CHECK(b.state().cal_result == kCalibrationNone);
  // A pending result survives too (the modal outlives a reboot).
  ScaleBatteryState p = s;
  p.cal_result = 9;
  pack_scale_battery(p, kMac, blob);
  CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &s) && s.cal_result == 9);
  p.cal_result = kCalibrationTooShort;
  pack_scale_battery(p, kMac, blob);
  CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &s) && s.cal_result == 0);
  return 0;
}

int test_blob_rejects_other_scale_and_garbage() {
  ScaleBatteryEstimate a;
  a.on_reading(50);
  uint8_t blob[kScaleBatteryBlobLen];
  pack_scale_battery(a.state(), kMac, blob);
  ScaleBatteryState s;
  s.live_pct = 77;
  // Left behind for another scale (e.g. a rolled-back build re-saved the slot).
  CHECK(!unpack_scale_battery(blob, kScaleBatteryBlobLen, "aa:bb:cc:dd:ee:02", &s));
  CHECK(s.live_pct == 77);  // untouched
  CHECK(!unpack_scale_battery(blob, 12, kMac, &s));  // wrong length
  CHECK(!unpack_scale_battery(nullptr, kScaleBatteryBlobLen, kMac, &s));
  // Out-of-range bytes degrade to legal values.
  blob[1] = 250;
  blob[3] = 200;
  blob[16] = 0;
  CHECK(unpack_scale_battery(blob, kScaleBatteryBlobLen, kMac, &s));
  CHECK(s.live_pct == 100 && s.cal_result == kCalibrationNone &&
        s.rate == kScaleDrainMinPctPerDay);
  return 0;
}

}  // namespace

int main() {
  int (*tests[])() = {
      test_no_reading,
      test_live_flicker_is_ram_only,
      test_sleep_freezes_and_estimates,
      test_rate_setting,
      test_disconnect_without_sleep_stays_live,
      test_changed_value_goes_live,
      test_no_clock,
      test_calibration,
      test_calibration_ending_without_clock,
      test_calibration_from_restart_reading,
      test_calibration_guard_rails,
      test_calibration_flicker_above_start_is_not_a_charge,
      test_calibration_pending_detail_round_trip,
      test_calibration_old_tail,
      test_calibration_too_short_is_asked,
      test_calibration_armed_while_stale_starts_at_once,
      test_calibration_clamped_and_disarm,
      test_blob_round_trip,
      test_blob_rejects_other_scale_and_garbage,
  };
  for (auto t : tests)
    if (t() != 0) return 1;
  std::printf("scale battery estimate: %d checks passed\n", checks);
  return 0;
}
