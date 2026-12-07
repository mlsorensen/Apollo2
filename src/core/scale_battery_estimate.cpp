#include "core/scale_battery_estimate.h"

#include "core/system.h"

namespace core {

namespace {
constexpr std::time_t kSecondsPerDay = 24 * 60 * 60;

int clamp_rate(int r) {
  if (r < kScaleDrainMinPctPerDay) return kScaleDrainMinPctPerDay;
  if (r > kScaleDrainMaxPctPerDay) return kScaleDrainMaxPctPerDay;
  return r;
}

uint32_t mac_tag(const char* mac) {
  uint32_t h = 2166136261u;
  for (const char* c = mac != nullptr ? mac : ""; *c != '\0'; ++c) {
    h ^= static_cast<uint8_t>(*c);
    h *= 16777619u;
  }
  return h;
}

void put32(uint8_t* q, uint32_t v) {
  for (int i = 0; i < 4; ++i) q[i] = static_cast<uint8_t>(v >> (8 * i));
}

uint32_t get32(const uint8_t* q) {
  return static_cast<uint32_t>(q[0]) | static_cast<uint32_t>(q[1]) << 8 |
         static_cast<uint32_t>(q[2]) << 16 | static_cast<uint32_t>(q[3]) << 24;
}
}  // namespace

// ---------------------------------------------------------------------------
// The gauge: live or stale.
// ---------------------------------------------------------------------------

void ScaleBatteryEstimate::load(const ScaleBatteryState& s) {
  s_ = s;
  s_.rate = static_cast<uint8_t>(clamp_rate(s_.rate));
  // A stored state can only be idle, armed or running (see cal_phase): a run
  // needs a stale period to measure, and a running run is an armed one.
  if (s_.cal_running) s_.cal_armed = true;
  const bool stale = s_.have_live && s_.stale_since != 0;
  if (s_.cal_running && !stale) s_.cal_running = false;
  clear_hold();
  // Armed on a gauge that was already stale, by a build that waited for the
  // next sleep (before v1.5): the run starts now, as arm() starts it today.
  if (s_.cal_armed && !s_.cal_running && stale) start_run();
  // One line per boot, so the stored state can be read from the log.
  if (s_.have_live)
    core::logf("ScaleBattery: loaded %s at %d%%, rate %d%%/day, calibration %s (start %d%%)\n",
               stale ? "stale" : "live", s_.live_pct, s_.rate,
               s_.cal_running ? "running" : s_.cal_armed ? "armed" : "idle", s_.cal_start_pct);
  dirty_ = false;
}

void ScaleBatteryEstimate::go_live(int pct) {
  s_.stale_since = 0;
  s_.live_pct = static_cast<uint8_t>(pct);
  dirty_ = true;
}

void ScaleBatteryEstimate::on_reading(int pct, std::time_t now) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  if (!s_.have_live) {
    s_.have_live = true;
    go_live(pct);
    return;
  }
  if (s_.stale_since == 0) {
    // Live and moving: RAM only. The value is persisted when it goes stale.
    s_.live_pct = static_cast<uint8_t>(pct);
    return;
  }
  // Stale. Once this session holds a reading, a value that flickers back to
  // the frozen one is still a reading to weigh.
  const bool held = held_pct_ != kNotHeld;
  if (!s_.cal_running) {
    // A frozen gauge cannot change, so a changed value means it is live again.
    if (pct != s_.live_pct) go_live_from_run(pct);
    return;
  }
  // A run is on (its start level is live_pct). One point either side of the
  // start is gauge flicker, on a frozen gauge or a live one: it says nothing,
  // so it neither ends the run nor asks anything.
  const int off = pct - s_.cal_start_pct;
  if (!held && off >= -1 && off <= 1) return;
  if (now <= 0) {
    // A level already weighed as too little is only refreshed for the readout:
    // losing the clock afterwards must not start a wait that could fail the run.
    const bool weighed = held && grace_ticks_ == 0;
    if (!held)
      core::logf("ScaleBattery: calibration reading held, no clock yet (%d%% -> %d%%)\n",
                 s_.live_pct, pct);
    held_pct_ = static_cast<uint8_t>(pct);  // the level in hand; the gauge stays stale
    if (!weighed && grace_ticks_ == 0) grace_ticks_ = 1;  // non-zero = waiting for a clock
    return;
  }
  weigh_reading(pct, now);
}

void ScaleBatteryEstimate::on_session_end(bool slept, std::time_t now) {
  if (held_pct_ != kNotHeld) {
    // A held reading never outlives its session: the level in hand belongs to
    // this connection only.
    const int pct = held_pct_;
    if (now > 0) {
      // A level waiting for a clock is weighed now (the clock arrived between
      // two grace ticks): that can end the run. A level held as too short was
      // weighed when it was read. Either way it does not outlive the session.
      if (grace_ticks_ != 0) weigh_reading(pct, now);
      held_pct_ = kNotHeld;
      asked_ = false;  // the next session's short reading asks again, with its own figures
    } else if (slept && grace_ticks_ != 0) {
      // We are putting the scale to sleep and there is still no clock: this
      // is not a sync race. Its gauge re-freezes now, so no later reading
      // could be tied to this restart either. The gauge is left LIVE at the
      // level in hand: with no clock a sleep is never stamped stale (the
      // engine's standing rule), and that level is the best figure there is.
      fail_run_no_clock();
      go_live_from_run(pct);
    } else {
      // A link drop, or a level already weighed as too little: the run goes
      // on, and a grace count is kept.
      held_pct_ = kNotHeld;
      asked_ = false;
    }
  }
  if (now <= 0) return;  // no trusted clock: nothing to timestamp
  // "Last seen" is when a pack that came back charged is taken to have run
  // flat, so it must not move while this run has a reading waiting for a
  // clock (dropped by a link drop, the wait carries over).
  if (!(s_.cal_running && grace_ticks_ != 0)) s_.last_seen = static_cast<uint32_t>(now);
  if (slept && s_.have_live && s_.stale_since == 0) {
    s_.stale_since = static_cast<uint32_t>(now);
    core::logf("ScaleBattery: stale at %d%%\n", s_.live_pct);
    // Armed, then charged up before this sleep: too full to start from (see
    // kCalibrationMaxStartPct). It stays armed and starts at a later sleep.
    if (cal_phase() == CalPhase::kArmed) {
      if (s_.live_pct <= kCalibrationMaxStartPct) start_run();
      else core::logf("ScaleBattery: calibration waits, %d%% is too full to start from\n",
                      s_.live_pct);
    }
  }
  dirty_ = true;
}

ScaleBatteryView ScaleBatteryEstimate::view(std::time_t now) const {
  ScaleBatteryView v;
  if (!s_.have_live) return v;
  v.valid = true;
  v.pct = s_.live_pct;
  if (held_pct_ != kNotHeld) {  // a real reading is in hand: show it, not the estimate
    v.pct = held_pct_;
    return v;
  }
  if (s_.stale_since == 0) return v;
  v.estimated = true;
  if (now <= static_cast<std::time_t>(s_.stale_since)) return v;
  const std::time_t elapsed = now - static_cast<std::time_t>(s_.stale_since);
  const std::time_t used = s_.rate * elapsed / kSecondsPerDay;
  v.pct = used >= s_.live_pct ? 0 : s_.live_pct - static_cast<int>(used);
  return v;
}

void ScaleBatteryEstimate::set_rate(int pct_per_day) {
  const int r = clamp_rate(pct_per_day);
  if (r == s_.rate) return;
  s_.rate = static_cast<uint8_t>(r);
  dirty_ = true;
}

// ---------------------------------------------------------------------------
// Calibration: idle -> armed -> running (-> reading held) -> idle, with a result.
// Every way out of a run goes through finish_run(). A reading is HELD for one
// of two reasons: no clock to weigh it with yet (grace_ticks_ != 0), or
// weighed and found too little to measure (grace_ticks_ == 0; the run goes on).
// ---------------------------------------------------------------------------

ScaleBatteryEstimate::CalPhase ScaleBatteryEstimate::cal_phase() const {
  if (s_.cal_running) return held_pct_ != kNotHeld ? CalPhase::kEndHeld : CalPhase::kRunning;
  return s_.cal_armed ? CalPhase::kArmed : CalPhase::kIdle;
}

void ScaleBatteryEstimate::start_run() {
  s_.cal_armed = true;
  s_.cal_running = true;
  s_.cal_start_pct = s_.live_pct;
  clear_hold();
  dirty_ = true;
}

void ScaleBatteryEstimate::clear_hold() {
  held_pct_ = kNotHeld;
  grace_ticks_ = 0;
  asked_ = false;
}

void ScaleBatteryEstimate::end_run() {
  s_.cal_armed = false;
  s_.cal_running = false;
  clear_hold();
  dirty_ = true;
}

void ScaleBatteryEstimate::finish_run(int result, int drop, uint16_t hours) {
  s_.cal_result = static_cast<int8_t>(result);
  s_.cal_drop = static_cast<uint8_t>(drop < 0 ? 0 : drop > 100 ? 100 : drop);
  s_.cal_hours = hours;
  end_run();
}

void ScaleBatteryEstimate::go_live_from_run(int pct) {
  core::logf("ScaleBattery: live again (%d%% -> %d%%)\n", s_.live_pct, pct);
  go_live(pct);
}

void ScaleBatteryEstimate::weigh_reading(int pct, std::time_t now) {
  // A reading not clearly above the start is a measurement (one above it is
  // flicker, a ~0 drop, not a charge). Two or more above it, the scale came
  // back charged and the pack is taken to have run flat when last seen.
  // A clock at or before the stale stamp (it stepped back) measures nothing.
  const std::time_t stale = static_cast<std::time_t>(s_.stale_since);
  // A level already weighed in this session, and now one two or more above
  // it: the scale is charging in view. The run ends on the level it had
  // before the charge, a real measurement, not on a guess that it ran flat.
  const bool weighed = held_pct_ != kNotHeld && grace_ticks_ == 0;
  const bool charging = weighed && pct >= held_pct_ + 2;
  const bool charged = charging || pct >= s_.cal_start_pct + 2;
  std::time_t span = 0;
  int drop = 0;
  if (charging) {
    if (now > stale) span = now - stale;
    drop = s_.cal_start_pct - held_pct_;
  } else if (charged) {
    span = static_cast<std::time_t>(s_.last_seen) - stale;
    drop = s_.cal_start_pct;
  } else if (now > stale) {
    span = now - stale;
    drop = s_.cal_start_pct - pct;
  }
  if (drop < 0) drop = 0;
  // Hours are capped one short of kCalibrationNoClockHours, the failure mark.
  std::time_t h = span > 0 ? span / 3600 : 0;
  if (h >= kCalibrationNoClockHours) h = kCalibrationNoClockHours - 1;
  const uint16_t hours = static_cast<uint16_t>(h);
  const bool enough = span >= kCalibrationMinSpanS && drop >= kCalibrationMinDropPct;
  if (!enough && !charged) {
    // Too little to measure yet. The run is NOT ended: the level is held for
    // this session's readout, the gauge keeps the stale stamp the run counts
    // from, and the user is asked what to do, once per session (see
    // kCalibrationShortAsk).
    held_pct_ = static_cast<uint8_t>(pct);
    grace_ticks_ = 0;  // weighed: no longer waiting for a clock
    if (asked_) return;
    asked_ = true;
    core::logf("ScaleBattery: calibration at %d%% over %lds, too little yet: asking\n", drop,
               static_cast<long>(span));
    s_.cal_result = kCalibrationTooShort;  // with cal_running still set = the question
    s_.cal_drop = static_cast<uint8_t>(drop);
    s_.cal_hours = hours;
    dirty_ = true;
    return;
  }
  // The run ends here: measured, or charged. A charged pack cannot be carried
  // on from (what it does next is another discharge), so its figure is
  // offered whatever the span, for the user to store or discard. Only one
  // with no span at all (charged before it was seen again) has no figure.
  const int rate = span > 0 && drop > 0
      ? clamp_rate(static_cast<int>((drop * kSecondsPerDay + span / 2) / span))
      : kCalibrationTooShort;
  core::logf("ScaleBattery: calibration %d%% over %lds -> %d%%/day\n", drop,
             static_cast<long>(span), rate);
  finish_run(rate, drop, hours);
  go_live_from_run(pct);
}

void ScaleBatteryEstimate::fail_run_no_clock() {
  core::logf("ScaleBattery: calibration failed, no clock after the scale came back\n");
  finish_run(kCalibrationTooShort, 0, kCalibrationNoClockHours);
}

void ScaleBatteryEstimate::on_hold_tick(std::time_t now) {
  // Only a level waiting for a clock has anything to wait for.
  if (cal_phase() != CalPhase::kEndHeld || grace_ticks_ == 0) return;
  const int pct = held_pct_;
  if (now > 0) {  // the clock arrived inside the grace
    weigh_reading(pct, now);
    return;
  }
  if (grace_ticks_ < kCalibrationClockGraceTicks) {  // counts from 1
    ++grace_ticks_;
    return;
  }
  fail_run_no_clock();  // connected this long with no clock: give up, and say why
  go_live_from_run(pct);
}

void ScaleBatteryEstimate::arm() {
  disarm();  // a run in progress is cancelled first (a level in hand goes live)
  s_.cal_armed = true;
  s_.cal_result = kCalibrationNone;
  s_.cal_drop = 0;
  s_.cal_hours = 0;
  dirty_ = true;
  // Armed into a gauge that is already frozen: the run starts on the spot,
  // from the stamp and value the stale period already holds. Waiting for the
  // next live -> stale transition would wait for a restart AND another sleep,
  // and a woken Umbra reporting its frozen value looks healthy meanwhile
  // (issue #18).
  if (s_.have_live && s_.stale_since != 0) {
    start_run();
    core::logf("ScaleBattery: calibration armed into a frozen gauge, runs from %d%%\n",
               s_.live_pct);
  }
}

void ScaleBatteryEstimate::disarm() {
  if (cal_phase() == CalPhase::kIdle) return;
  // Cancelled with an ending in hand: the restart is known, so the gauge
  // goes live at that level instead of staying an estimate.
  if (held_pct_ != kNotHeld) go_live_from_run(held_pct_);
  // A question not yet put to the user goes with the run it was about.
  if (s_.cal_running && s_.cal_result == kCalibrationTooShort) {
    s_.cal_result = kCalibrationNone;
    s_.cal_drop = 0;
    s_.cal_hours = 0;
  }
  end_run();
}

int calibration_rate_from(int drop_pct, int hours) {
  if (drop_pct <= 0 || hours <= 0 || hours >= kCalibrationNoClockHours) return 0;
  return clamp_rate((drop_pct * 24 + hours / 2) / hours);
}

int ScaleBatteryEstimate::take_calibration_result() {
  int r = s_.cal_result;
  if (r != kCalibrationNone) {
    s_.cal_result = kCalibrationNone;
    dirty_ = true;
  }
  // "Too short" with the run still on is the question, not an ending.
  if (r == kCalibrationTooShort && s_.cal_running) return kCalibrationShortAsk;
  // The reason travels with the result, so the UI needs no second read.
  if (r == kCalibrationTooShort && s_.cal_hours == kCalibrationNoClockHours)
    r = kCalibrationNoClock;
  return r;
}

void pack_scale_battery(const ScaleBatteryState& s, const char* mac,
                        uint8_t out[kScaleBatteryBlobLen]) {
  for (int i = 0; i < kScaleBatteryBlobLen; ++i) out[i] = 0;
  out[0] = static_cast<uint8_t>((s.have_live ? 1 : 0) | (s.cal_armed ? 2 : 0) |
                                (s.cal_running ? 4 : 0));
  out[1] = s.live_pct;
  out[2] = s.cal_start_pct;
  out[3] = static_cast<uint8_t>(s.cal_result + 1);
  put32(out + 4, s.stale_since);
  put32(out + 8, s.last_seen);
  put32(out + 12, mac_tag(mac));
  out[16] = s.rate;
  out[17] = s.cal_drop > 100 ? 100 : s.cal_drop;
  out[18] = static_cast<uint8_t>(s.cal_hours);
  out[19] = static_cast<uint8_t>(s.cal_hours >> 8);
}

bool unpack_scale_battery(const uint8_t* data, int len, const char* mac,
                          ScaleBatteryState* s) {
  if (data == nullptr || len != kScaleBatteryBlobLen) return false;
  if (get32(data + 12) != mac_tag(mac)) return false;
  ScaleBatteryState r;
  r.have_live = (data[0] & 1) != 0;
  r.cal_armed = (data[0] & 2) != 0;
  r.cal_running = (data[0] & 4) != 0;
  r.live_pct = data[1] <= 100 ? data[1] : 100;
  r.cal_start_pct = data[2] <= 100 ? data[2] : 100;
  const int result = static_cast<int>(data[3]) - 1;
  r.cal_result = static_cast<int8_t>(
      result >= kCalibrationNone && result <= kScaleDrainMaxPctPerDay ? result : kCalibrationNone);
  r.stale_since = get32(data + 4);
  r.last_seen = get32(data + 8);
  r.rate = static_cast<uint8_t>(clamp_rate(data[16]));
  r.cal_drop = data[17] <= 100 ? data[17] : 100;
  r.cal_hours = static_cast<uint16_t>(data[18] | (data[19] << 8));
  *s = r;
  return true;
}

}  // namespace core
