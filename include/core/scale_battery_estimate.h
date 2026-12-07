#pragma once

#include <cstdint>
#include <ctime>

// Battery estimate for a scale whose own gauge FREEZES after it sleeps. Pure
// domain logic: no clock, no storage, no transport — the caller feeds it
// readings, session ends and the Unix time, and persists state() when
// take_dirty() says so.
//
// Why (Acaia Umbra, owner, 2026-10-30): once the Umbra has slept its battery
// percent stops updating until the scale restarts (a power cycle, or plugging /
// unplugging the charger). Every client sees the same stale value, so the
// gauge itself stops. The pack then dies "suddenly" at an unchanged reading.
//
// Rules, settled with the owner:
//   - LIVE or STALE, nothing else. A live reading is shown as reported, charging
//     or not — no charge detection, no distrust of plugged-in values.
//   - The scale goes STALE when we send it to sleep (a session that ends with
//     the sleep command). It goes LIVE again on the first reading that differs
//     from the stored last-live value: a frozen gauge cannot change, so a
//     changed value proves the scale restarted. The sleep timer is NOT
//     consulted — with the timer Off the scale stays up, its value moves and
//     the first changed reading flips it back to live.
//   - Stale estimate = last-live % - rate (%/day) x days since going stale,
//     floored at 0. It feeds the normal low-battery warning, marked estimated.
//   - Nothing is persisted per reading (a live gauge flickers 35/34/35): only
//     the transitions and session ends dirty the state.
//   - Calibration, armed by the user. One phase at a time:
//       idle -> armed -> running (-> reading held) -> idle, with a result.
//     ARMED waits for the gauge to go stale; armed while it is already stale,
//     the run starts on the spot from that period's own stamp and value.
//     RUNNING measures from that stamp: start = the last-live % when it went
//     stale, end = a reading that is enough to measure (usually after the
//     scale restarted: its button, or a charger plug-in).
//     Weighing a reading during a run (owner, 2026-12-07): a changed value
//     does not by itself end it.
//       - one point either side of the start: gauge flicker, ignored outright;
//       - two or more ABOVE the start: the scale came back charged, the pack is
//         taken to have run flat when it was last seen, and the run ends;
//       - otherwise drop = start - reading over the time since going stale.
//         Past BOTH guard rails (kCalibrationMinSpanS, kCalibrationMinDropPct:
//         48 h and 10 %) that is the result, offered Store / Discard. Under
//         them the run STAYS ON from its original start: the level is held for
//         this session's readout and the user is asked, once per session,
//         what to do (kCalibrationShortAsk: keep going, use the figure so far,
//         start over, cancel). The rails can be high because a short reading
//         no longer costs the run. A run is never ended as too short: a
//         charged scale ends it with its figure offered whatever the span
//         (what the pack does next is another discharge), and only one charged
//         before it was seen again at all has no figure ("too short"). A
//         scale seen CHARGING (two or more above a level already weighed in
//         this session) ends the run on that level, a real measurement.
//     Arming is the UI's to gate (disabled while the scale's sleep is Off, or
//     with no synced clock). A pending result is part of the persisted state.
//     HELD FOR A CLOCK (owner, 2026-12-02): weighing needs the reading AND a
//     trusted clock in the same connection. With no clock the reading is
//     held and the gauge stays stale. Then, whichever comes first:
//       - a clock: the run is scored from the level in hand;
//       - kCalibrationClockGraceTicks of connected time without one, or us
//         putting the scale to sleep without one: the run FAILS and says the
//         clock was missing (kCalibrationNoClock), never a guessed drain;
//       - a plain link drop: the held level is dropped and the run goes on;
//         the next connection's reading holds again, and the grace count
//         carries over (RAM only, so a reboot starts it again).
//     However a run ends with a restart in hand (scored, failed, cancelled),
//     the gauge goes live at that level.
//   - No trusted clock (now == 0 — the caller passes 0 until a real sync, not
//     a seeded guess): never go stale, and a stale estimate holds at its
//     last-live value rather than guessing.
//   - The persisted blob carries a tag of the scale's MAC: one written for a
//     different scale (an older build, rolled back to, can leave it behind
//     when the slot is re-saved) is ignored on load.

namespace core {

constexpr int kScaleDrainDefaultPctPerDay = 15;  // stock Umbra: ~6-7 days a charge
constexpr int kScaleDrainMinPctPerDay = 1;
constexpr int kScaleDrainMaxPctPerDay = 30;
// take_calibration_result(): none due / due but unmeasurable / 1..30 %/day.
constexpr int kCalibrationNone = -1;
constexpr int kCalibrationTooShort = 0;
// Handed out by take_calibration_result() only, never stored: a run that
// failed because no clock was available to time its ending reading. In the
// state it is kCalibrationTooShort with cal_hours = kCalibrationNoClockHours.
constexpr int kCalibrationNoClock = -2;
// cal_hours of a run that failed because no clock was available to time the
// reading that ended it (stored with kCalibrationTooShort; handed out as
// kCalibrationNoClock).
constexpr uint16_t kCalibrationNoClockHours = 0xFFFF;
// Handed out by take_calibration_result() only, never stored: a reading showed
// too little to measure and the run is STILL ON. The UI asks: keep going,
// start over, or cancel (calibration_drop_pct() / calibration_hours() say how
// far it has got; calibration_rate_from() turns those into the figure so far,
// which the user may take as it stands). In the state it is
// kCalibrationTooShort with cal_running still set. Asked once per session.
constexpr int kCalibrationShortAsk = -3;
// The drain a run's figures give so far, 1..30 %/day (clamped), or 0 when
// there is nothing to work from.
int calibration_rate_from(int drop_pct, int hours);
// How long an ending waits for a clock, in on_hold_tick() calls: the link
// thread's 100 ms loop, so about 30 minutes of CONNECTED time, added up over
// link drops. A few seconds cover NTP syncing just after the scale connects;
// the rest covers a WiFi outage or a router restart. The level scored is the
// one read in the connection the clock arrives in, never an older one.
constexpr uint16_t kCalibrationClockGraceTicks = 18000;
// Guard rails for a scored run. A reading under either leaves the run on and
// asks the user (kCalibrationShortAsk); it does not end it.
// A run may not START above this level. A pack that runs flat and is
// recharged is recognised by reading two or more above the run's start; a
// run started near full would come back reading the same as it started,
// which is also what a stuck gauge reads, and the full-drain run would be
// lost without a word. The margin below 98 allows for a charge that stops a
// few points short of 100.
constexpr int kCalibrationMaxStartPct = 95;
constexpr long kCalibrationMinSpanS = 48L * 60 * 60;
constexpr int kCalibrationMinDropPct = 10;

// Everything that must survive a reboot (see pack/unpack below).
struct ScaleBatteryState {
  bool have_live = false;      // a reading has ever been seen
  uint8_t live_pct = 0;        // the last live reading
  uint32_t stale_since = 0;    // Unix s when it went stale; 0 = live
  uint32_t last_seen = 0;      // Unix s the scale was last seen (session end)
  uint8_t rate = kScaleDrainDefaultPctPerDay;  // the drain setting, %/day
  bool cal_armed = false;      // the user armed a calibration
  bool cal_running = false;    // armed AND measuring a stale period (the gauge is stale)
  uint8_t cal_start_pct = 0;   // last-live % when that stale period began
  int8_t cal_result = kCalibrationNone;  // a finished run not yet offered
  uint8_t cal_drop = 0;        // that run's measured drop, %
  uint16_t cal_hours = 0;      // ... over this many hours (0 = unknown)
};

struct ScaleBatteryView {
  bool valid = false;
  int pct = 0;
  bool estimated = false;
};

class ScaleBatteryEstimate {
 public:
  void load(const ScaleBatteryState& s);
  const ScaleBatteryState& state() const { return s_; }
  // True once after anything worth persisting changed.
  bool dirty() const { return dirty_; }
  bool take_dirty() {
    const bool d = dirty_;
    dirty_ = false;
    return d;
  }

  // Every battery reading the scale reports. `now` = trusted Unix time, or 0:
  // it only matters for the reading that ends a calibration run.
  void on_reading(int pct, std::time_t now = 0);
  // A session with the scale ended; `slept` = we sent it the sleep command.
  // `now` = trusted Unix time, or 0.
  void on_session_end(bool slept, std::time_t now);
  // Call ~10x/s while the scale is connected: runs the grace of a calibration
  // ending held for want of a clock (a no-op otherwise). Scores the run the
  // moment `now` is trusted; fails it when kCalibrationClockGraceTicks pass
  // without one.
  void on_hold_tick(std::time_t now);
  bool calibration_end_held() const { return held_pct_ != kNotHeld; }

  // What to show now (`now` as above).
  ScaleBatteryView view(std::time_t now) const;

  int rate() const { return s_.rate; }
  void set_rate(int pct_per_day);  // clamped to the setting's range

  // Calibration. arm() restarts a run; disarm() cancels one.
  void arm();
  void disarm();
  bool armed() const { return s_.cal_armed; }
  // The level a run armed now would start from (the reading in hand, else the
  // last live one), or -1 before any reading. The UI gates Start on it
  // (kCalibrationMaxStartPct).
  int start_level_pct() const {
    return held_pct_ != kNotHeld ? held_pct_ : s_.have_live ? s_.live_pct : -1;
  }
  // A run's news, handed out once: kCalibrationNone, kCalibrationTooShort,
  // kCalibrationNoClock, kCalibrationShortAsk (the run is still on), or the
  // measured rate (1..30 %/day, clamped). The measurement behind it stays
  // readable until the next arm().
  int take_calibration_result();
  int calibration_drop_pct() const { return s_.cal_drop; }
  int calibration_hours() const { return s_.cal_hours; }

 private:
  // The calibration's phase, derived: the stored flags give idle / armed /
  // running, and a level in hand (held_pct_) makes a running run "ending held".
  enum class CalPhase : uint8_t { kIdle, kArmed, kRunning, kEndHeld };
  CalPhase cal_phase() const;
  void go_live(int pct);
  void go_live_from_run(int pct);  // a restart seen while a run was on: logged
  void start_run();
  void clear_hold();
  void end_run();                  // the one place a run stops (flags, hold, grace)
  void finish_run(int result, int drop, uint16_t hours);  // end_run + a result
  // A reading with a clock, during a run: ends the run (measured, or charged)
  // or holds the level as too short and leaves the run on.
  void weigh_reading(int pct, std::time_t now);
  void fail_run_no_clock();

  static constexpr uint8_t kNotHeld = 0xFF;
  ScaleBatteryState s_;
  bool dirty_ = false;
  // RAM only, in the padding after dirty_ (the object stays 24 bytes).
  uint8_t held_pct_ = kNotHeld;  // the reading in hand, this session only
  // on_hold_tick() calls this run has spent waiting for a clock; non-zero
  // while a held level is waiting for one (zero = held as weighed, too little).
  // (As a 15-bit field it still holds kCalibrationClockGraceTicks + 1.)
  uint16_t grace_ticks_ : 15 = 0;
  uint16_t asked_ : 1 = 0;  // this session's "too little yet" question has been raised
};
static_assert(kCalibrationClockGraceTicks + 1 < (1 << 15), "grace count must fit its field");

// The stored form: a fixed byte layout (never the struct's memory layout).
//   [0] flags: bit0 have_live, bit1 cal_armed, bit2 cal_running
//   [1] live %  [2] cal start %  [3] cal_result + 1 (0 = none)
//   [4..7] stale_since LE  [8..11] last_seen LE
//   [12..15] tag: FNV-1a 32 of the scale's MAC string, LE
//   [16] rate %/day  [17] cal drop %  [18..19] cal hours LE (0 = unknown;
//   both were reserved zeros before v1.4.0)
constexpr int kScaleBatteryBlobLen = 20;
void pack_scale_battery(const ScaleBatteryState& s, const char* mac,
                        uint8_t out[kScaleBatteryBlobLen]);
// False (and *s untouched) on a wrong length or a different scale's tag.
bool unpack_scale_battery(const uint8_t* data, int len, const char* mac,
                          ScaleBatteryState* s);

}  // namespace core
