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
  // Stale. A frozen gauge cannot change, so a changed value proves the scale
  // restarted. Once this session has seen that (an ending is held), a value
  // that flickers back to the frozen one is still a live reading.
  const bool held = held_pct_ != kNotHeld;
  if (pct == s_.live_pct && !held) return;
  if (s_.cal_running) {
    if (now <= 0) {
      if (!held)
        core::logf("ScaleBattery: calibration end held, no clock yet (%d%% -> %d%%)\n",
                   s_.live_pct, pct);
      held_pct_ = static_cast<uint8_t>(pct);  // the level in hand; the gauge stays stale
      if (grace_ticks_ == 0) grace_ticks_ = 1;  // non-zero = this run has seen the restart
      return;
    }
    score_run(pct, now);
  }
  go_live_from_run(pct);
}

void ScaleBatteryEstimate::on_session_end(bool slept, std::time_t now) {
  if (held_pct_ != kNotHeld) {
    // An ending held for want of a clock never outlives its session: the level
    // in hand belongs to this connection only.
    const int pct = held_pct_;
    if (now > 0) {
      score_run(pct, now);  // the clock arrived between two grace ticks
      go_live_from_run(pct);
    } else if (slept) {
      // We are putting the scale to sleep and there is still no clock: this
      // is not a sync race. Its gauge re-freezes now, so no later reading
      // could be tied to this restart either. The gauge is left LIVE at the
      // level in hand: with no clock a sleep is never stamped stale (the
      // engine's standing rule), and that level is the best figure there is.
      fail_run_no_clock();
      go_live_from_run(pct);
    } else {
      held_pct_ = kNotHeld;  // a link drop: the run goes on, the grace count is kept
    }
  }
  if (now <= 0) return;  // no trusted clock: nothing to timestamp
  // "Last seen" is when a pack that came back charged is taken to have run
  // flat, so it must not move once this run has seen the scale restart (a
  // held ending dropped by a link drop leaves the run going).
  if (!(s_.cal_running && grace_ticks_ != 0)) s_.last_seen = static_cast<uint32_t>(now);
  if (slept && s_.have_live && s_.stale_since == 0) {
    s_.stale_since = static_cast<uint32_t>(now);
    core::logf("ScaleBattery: stale at %d%%\n", s_.live_pct);
    if (cal_phase() == CalPhase::kArmed) start_run();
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
// Calibration: idle -> armed -> running (-> ending held) -> idle, with a result.
// Every way out of a run goes through finish_run().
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

void ScaleBatteryEstimate::score_run(int pct, std::time_t now) {
  // A reading not clearly above the start is the measurement itself (the
  // scale restarted part-way down; a live gauge flickers +-1, so one above
  // the start is a ~0 drop, not a charge). Two or more above it, the scale
  // came back charged and the pack is taken to have died when last seen.
  // A clock at or before the stale stamp (it stepped back) measures nothing.
  const std::time_t stale = static_cast<std::time_t>(s_.stale_since);
  std::time_t span = 0;
  int drop = 0;
  if (pct >= s_.cal_start_pct + 2) {
    span = static_cast<std::time_t>(s_.last_seen) - stale;
    drop = s_.cal_start_pct;
  } else if (now > stale) {
    span = now - stale;
    drop = s_.cal_start_pct - pct;
  }
  int rate = kCalibrationTooShort;
  if (span >= kCalibrationMinSpanS && drop >= kCalibrationMinDropPct)
    rate = clamp_rate(static_cast<int>((drop * kSecondsPerDay + span / 2) / span));
  core::logf("ScaleBattery: calibration %d%% over %lds -> %d%%/day\n", drop,
             static_cast<long>(span), rate);
  // Hours are capped one short of kCalibrationNoClockHours, the failure mark.
  const std::time_t hours = span > 0 ? span / 3600 : 0;
  finish_run(rate, drop,
             static_cast<uint16_t>(hours >= kCalibrationNoClockHours
                                       ? kCalibrationNoClockHours - 1
                                       : hours));
}

void ScaleBatteryEstimate::fail_run_no_clock() {
  core::logf("ScaleBattery: calibration failed, no clock after the scale came back\n");
  finish_run(kCalibrationTooShort, 0, kCalibrationNoClockHours);
}

void ScaleBatteryEstimate::on_hold_tick(std::time_t now) {
  if (cal_phase() != CalPhase::kEndHeld) return;
  const int pct = held_pct_;
  if (now > 0) {  // the clock arrived inside the grace
    score_run(pct, now);
  } else {
    if (++grace_ticks_ <= kCalibrationClockGraceTicks) return;  // counts from 1
    fail_run_no_clock();  // connected this long with no clock: give up, and say why
  }
  go_live_from_run(pct);  // either way the restart is known and the level is in hand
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
  end_run();
}

int ScaleBatteryEstimate::take_calibration_result() {
  int r = s_.cal_result;
  if (r != kCalibrationNone) {
    s_.cal_result = kCalibrationNone;
    dirty_ = true;
  }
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
