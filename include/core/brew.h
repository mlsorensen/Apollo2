#pragma once

#include <cstdint>

#include "core/paddle.h"

// Core port for brew-by-weight: paddle interception + automatic shot stop.
//
// IMPORTANT: stays free of LVGL/Arduino/BLE/SDL like the other core ports.
//
// Two ways into the shot lifecycle, selected by ShotMode (+ the wired-paddle
// setting):
//   WIRED (the harness fitted and "Wired paddle" on; kAuto or kManual) — the
//   device sits in the Micra's paddle circuit (the 4.3C's isolated DO/DI, or a
//   relay on plain-GPIO boards; core::IPaddle). The paddle says when a shot
//   starts and ends, a connected scale makes it a tracked shot (plot, settle,
//   review, history), and the mode only decides who stops it: the weight in
//   kAuto, the person in kManual (the stop_hint flash says when).
//   DETECTOR (no harness; kDetect) — a weight-stream detector
//   (core::ShotDetector) infers shot start/end from the scale alone. No
//   auto-stop; the stop_hint flash stands in. Where the paddle HARDWARE exists
//   but the setting is off, the paddle is still relayed pass-through — sense +
//   drive, no timer/phase involvement.
//
// The WIRED shot lifecycle in kAuto (core::BrewController):
//   Idle -> (paddle ON edge, shot mode armed, scale connected) Brewing: tare,
//   ESP shot timer starts, graph resets -> target-overshoot reached (or manual
//   paddle OFF): line opened, timer stops -> Review: graph frozen for reading,
//   dismissed by the Reset button or a timeout -> Idle.
// The physical paddle is relayed EDGE-triggered regardless of the shot
// machinery — an ON edge starts the machine, an OFF edge stops it; an
// automation-initiated stop just leaves the line open until the user's next
// edge — with ONE exception: during kReview an ON edge is swallowed (machine
// stays off) and review_reject_seq ticks so the UI can flash the Reset
// button. Automation only re-arms from kIdle, so relaying there would
// silently run a manual shot when the user expected an auto one.
//
// In kManual the same phases run from the same edges with no tare (the shot is
// net of start_weight_g), nothing is ever refused or swallowed (an ON edge in
// kReview dismisses it and starts the next shot), and only the paddle ends the
// shot. With no scale connected at the flip there is a timer and no phases.
//
// The UNWIRED lifecycle drives the SAME phases from the detector: a confirmed
// detection enters kBrewing with a retroactive timer start (honest duration
// despite the confirm delay); flow-cease stops the timer and enters kSettling
// -> kReview exactly like a paddle cut.
//
// In EVERY mode, a run shorter than the minimum-shot gate (~8s) never reaches
// settle/review — that's a flush/rinse, not a shot, and it drops silently back
// to kIdle (unwired additionally requires a few grams of net gain).

namespace core {

// How shots start/stop (BrewSnapshot::mode; the Home pill cycles it).
//   kAuto   — wired only: paddle edges run the shot, weight auto-stop.
//   kDetect — the weight-stream detector infers start/end; no auto-stop (the
//             stop_hint flash stands in). Unwired only.
//   kManual — the person runs the shot. Wired: timed on the paddle edges and
//             tracked when the scale is connected. Unwired: nothing armed, the
//             scale's own timer shows.
// A wired rig offers kAuto and kManual, an unwired one kDetect and kManual. A
// stored mode the rig doesn't offer is read as one it does (kAuto -> kDetect
// unwired, kDetect -> kManual wired), which snapshot() reports; the stored
// value stays.
enum class ShotMode : uint8_t { kManual = 0, kAuto = 1, kDetect = 2 };

// Cleaning cycles, both of which need the wired relay (there is no other way
// to run the group). Backflush = detergent in a blind filter, pushed through
// the three-way valve by pulsing the group; the pause between pulses is what
// does the work, so the cycle count and timings are fixed rather than tunable.
// Each pulse RUNS for the auto-flush duration (BrewSnapshot::flush_s) so a
// single setting controls every timed group run — and so a machine with
// preinfusion/prebrew, which restarts on every pulse and can swallow a short
// one entirely, can be given longer pulses by raising Auto flush.
constexpr int kBackflushCycles = 10;
constexpr uint32_t kBackflushOffMs = 3000;
// The Home "Flush" button and the backflush pulses both run for the same time
// as the post-shot auto-flush (BrewSnapshot::flush_s), so there's one duration
// to reason about. With auto-flush switched Off there's no duration to borrow,
// so they fall back to this.
constexpr int kManualFlushDefaultS = 3;
// Cup-off -> auto-flush pause when nothing is stored (seconds). 3 s was too
// short to get the cup clear and a hand out of the way (owner, 2026-10-16).
constexpr int kFlushDelayDefaultS = 5;

// The run time those three share: the auto-flush setting, or the fallback.
inline uint32_t flush_run_ms(int flush_s) {
  return static_cast<uint32_t>(flush_s > 0 ? flush_s : kManualFlushDefaultS) * 1000u;
}

// Where the shot machinery is in its lifecycle (BrewSnapshot::phase).
enum class ShotPhase : uint8_t {
  kIdle,      // ready — the next paddle ON edge / detection starts a shot
  kBrewing,   // automated shot running: monitoring weight toward the target
  kSettling,  // shot stopped; graph still live for a few seconds so the drip
              // tail settles to zero before the freeze (no new shot can arm)
  kReview,    // graph frozen for review until reset/timeout
};

// The shot machinery is always active — wired boards relay the paddle,
// everything else runs the detector — so there is no "unavailable" state.
struct BrewSnapshot {
  bool  paddle_hw;        // paddle hardware exists on this board (the Settings
                          // "Wired paddle" toggle is only built when it does)
  bool  wired_setting;    // the raw "Wired paddle" user setting (drives the
                          // Settings switch; paddle_wired below is the effect)
  bool  paddle_wired;     // paddle edges are the shot-phase source right now:
                          // paddle_hw && the user setting (the same as relay).
                          // False = detector-driven (see the header comment)
  bool  paddle_pressed;   // the physical paddle is currently engaged (wired only)
  bool  brewing;          // the line is held closed (machine running via us)
  bool  cleaning;         // a manual flush or backflush sequence is running
  ShotPhase phase;        // shot lifecycle (see above)
  ShotMode mode;          // EFFECTIVE start/stop mode (kAuto only when wired)
  uint32_t shot_ms;       // ESP-timed shot duration; holds after stop
  bool  baseline_set;     // starting weight confirmed post-tare, or (kManual)
                          // no jump in progress (kBrewing and kSettling only;
                          // the UI re-clears the graph here to shed the
                          // cup-placement spike + its inflated Y axis)
  float start_weight_g;   // shot baseline weight. ~0 in kAuto (post-tare);
                          // otherwise untared (see shot_untared) — the UI
                          // subtracts it so the plot shows shot grams. In a
                          // wired kManual shot it moves with a cup placed,
                          // lifted or tared, so the net weight does not
  float target_weight_g;  // stop target (kAuto), else what stop_hint aims at
  float overshoot_g;      // current learned drip/lag compensation (the relay's)
  float hint_overshoot_g; // the same for the stop hint (reaction time
                          // included); the UI shows whichever the effective
                          // mode stops on
  int   review_hold_s;    // how long kReview lingers before auto-dismissing
  int   detect_lead_in_s; // detect-mode preinfusion lead-in (seconds): how far
                          // before the detector's flow onset the shot actually
                          // started (lever-on -> first drip). Backdates the
                          // timer and the shot plot origin.
  uint32_t review_reject_seq;  // ticks per paddle ON edge swallowed in kReview
                               // (UI flashes the Reset button on a change)
  uint32_t scale_refuse_seq;   // ticks per paddle ON edge refused because the
                               // armed mode (Auto shot / Shot detect) needs the
                               // scale and it isn't connected — the machine
                               // stays off; the UI pops "connect the scale or
                               // pick Manual mode". Standby wake flips are
                               // never refused (no shot involved).
  bool  stop_hint;        // no auto-stop (kDetect, wired kManual): the shot has reached the
                          // point where the auto-stop WOULD fire (target -
                          // overshoot, led by ~250ms of current flow for human
                          // reaction time) — the UI flashes "stop the shot now".
                          // Latches true until the shot ends.
  int   flush_s;          // auto-flush run time in seconds (0 = off). Needs
                          // the wired relay: after a finished shot, when the
                          // scale sees the cup come off, wait a beat and run
                          // the group for this long to rinse the puck's surface.
  int   flush_delay_s;    // cup-off -> flush pause (seconds; user setting)

  // --- Drive line + cleaning (see the kBackflush* constants) ---------------
  bool  relay;            // the drive line is usable: paddle hardware + the
                          // "Wired paddle" setting
  bool  clean_ready;      // a flush/backflush could START right now: relay,
                          // machine not in standby, no shot in flight
  bool  flush_running;    // a flush the Home button can Stop is running: its
                          // own manual flush, or the post-shot auto-flush
  bool  backflush_active; // the backflush sequence is running
  bool  backflush_on;     // its current phase (true = group running, false = pause)
  int   backflush_cycle;  // 1..kBackflushCycles while active (0 otherwise)
  uint32_t backflush_phase_ms;  // ms left in the current on/off phase
  bool  backflush_done;   // the last sequence ran to completion (cleared when
                          // the next one starts, or on cancel)
  // --- Hints ------------------------------------------------------------
  uint32_t wired_hint_seq;     // ticks ONCE per boot, on the first paddle ON
                               // edge relayed while "Wired paddle" is OFF: the
                               // firmware just saw a real harness, so the UI
                               // tells the user the switch exists (timer, Auto
                               // shot, cleaning all wait behind it)
  bool  scale_known;      // a scale is paired (saved), connected or not. With
                          // none, the effective mode is kManual whatever is
                          // stored: nothing could detect or stop a shot
  // --- Paddle breaker ----------------------------------------------------
  bool  paddle_tripped;   // the sense input flickered on its own (see
                          // BrewController's breaker): the drive line is held
                          // open and every drive is refused until
                          // reset_paddle_breaker(); on an Apollo Link the
                          // paddle has been handed back to the machine
  uint32_t paddle_trip_seq;  // ticks per trip (the UI opens the modal on a change)
  // --- Paddle wiring (P4 boards with both native sets) -------------------
  bool  paddle_wiring_choice;   // the board offers Auto / Apollo Link / Opto cable
  PaddleWiring paddle_wiring;   // the unit's setting (kAuto where there is no choice)
};

// True when the ESP-side shot timer is the authoritative shot-time source:
// wired (paddle edges drive it), or the detector is armed. Manual-unwired has
// no edge source at all, so displays fall back to the scale's built-in timer.
// One definition — the label writer (update_home) and the fast 10Hz writer
// (pump_scale_chart) must never disagree.
inline bool esp_shot_timer(const BrewSnapshot& b) {
  return b.paddle_wired || b.mode == ShotMode::kDetect;
}

// True while a shot is in flight: running, or stopped but still capturing the
// drip tail (kSettling) — the window where the live weight stream must not be
// disturbed. Taring would shift the baseline the stop/overshoot math runs on;
// dropping the scale link would blind it.
inline bool shot_in_flight(const BrewSnapshot& b) {
  return b.phase == ShotPhase::kBrewing || b.phase == ShotPhase::kSettling;
}

// Only an Auto shot tares: every other shot is measured from the weight it
// started at, cup included.
inline bool shot_untared(const BrewSnapshot& b) {
  return !b.paddle_wired || b.mode == ShotMode::kManual;
}

// The scale may be tared right now. An Auto or detected shot measures against
// a fixed baseline; a wired Manual one follows a tare (the shot's weight holds).
inline bool tare_allowed(const BrewSnapshot& b) {
  return !shot_in_flight(b) || (b.paddle_wired && b.mode == ShotMode::kManual);
}

// What comes off a raw reading to get shot grams (0 where the shot was tared).
inline float shot_tare_g(const BrewSnapshot& b) {
  return shot_untared(b) ? b.start_weight_g : 0.0f;
}

// True while the weight readout should show shot grams rather than the raw
// reading: an untared shot from its start through the settle tail. kReview
// excluded: the frozen readout is written once at the freeze (already net).
// One definition — the label writer (update_home) and the fast writer
// (pump_scale_chart) must never disagree.
inline bool shows_net_weight(const BrewSnapshot& b) {
  return shot_untared(b) && shot_in_flight(b);
}

class IBrewController {
 public:
  virtual ~IBrewController() = default;

  // Latest known state. Cheap, synchronous, no blocking I/O.
  virtual BrewSnapshot snapshot() const = 0;

  // Set the target weight (grams) the shot should stop at. Persisted by the
  // implementation. No-op when !available.
  virtual void set_target_weight_g(float grams) = 0;

  // Select how shots start/stop (see ShotMode). kAuto without a wired paddle
  // behaves as (and reports) kDetect, kDetect with one as kManual. Paddle pass-through keeps working in
  // every mode. Persisted.
  virtual void set_shot_mode(ShotMode mode) = 0;

  // Leave kReview early (the UI's Reset button). No-op outside kReview.
  virtual void dismiss_review() = 0;

  // How long the frozen review lingers before auto-dismissing (seconds). Persisted.
  virtual void set_review_hold_s(int seconds) = 0;

  // Detect-mode preinfusion lead-in (seconds; 0..10). The detector sees the
  // first weight rise; the machine started earlier — this much earlier. Adjust
  // to match the machine's preinfusion. Persisted.
  virtual void set_detect_lead_in_s(int seconds) = 0;

  // The "Wired paddle" setting (only meaningful on boards with paddle hardware;
  // a no-op elsewhere — they are always unwired). Turning it on moves a stored
  // kDetect to kAuto. Flipping it mid-shot cancels to kIdle. Persisted.
  virtual void set_wired_paddle(bool on) = 0;

  // Auto-flush run time in seconds (0 = off; the UI offers Off/3s/6s). Needs
  // the wired relay — without it there is no drive line to flush with. Persisted.
  virtual void set_flush_s(int seconds) = 0;

  // How long after the cup comes off before the flush runs (seconds; the UI
  // offers 3/6/9/15). Persisted.
  virtual void set_flush_delay_s(int seconds) = 0;

  // Manual group flush (the Home "Flush" button): runs the group for flush_s
  // seconds — the same duration as the post-shot auto-flush, or
  // kManualFlushDefaultS when that's Off. Tapping again mid-run stops it early,
  // and a tap while the post-shot auto-flush runs stops that (it does not
  // start a manual one). Otherwise a no-op unless clean_ready.
  virtual void toggle_manual_flush() = 0;

  // Start the backflush cleaning sequence (kBackflushCycles on/off pulses).
  // False when it can't run right now (snapshot().clean_ready says the same,
  // so the UI can disable the entry before the user taps it).
  virtual bool start_backflush() = 0;

  // Stop a running backflush and open the line. Safe to call when idle.
  virtual void cancel_backflush() = 0;

  // Clear a tripped paddle breaker (the modal's Reset): the drive line is
  // usable again and an Apollo Link's paddle is taken back. Trips again at
  // once if the sense input is still flickering. No-op when not tripped.
  virtual void reset_paddle_breaker() = 0;

  // Which paddle wiring this unit carries (Settings > Micra > Controls >
  // Paddle wiring). Cancels any in-flight shot: the pins change. Persisted.
  virtual void set_paddle_wiring(PaddleWiring w) = 0;

  // Settings > Scale > Shot settings > Reset (issue #7): both learned
  // overshoots back to kOvershootDefaultG and persisted so, after a change of
  // beans or grind, the stop stops chasing the old drip tail at half the
  // error per shot. The values only — no new NVS key.
  virtual void reset_learning() = 0;
};

// Where both learners start (and return to on reset_learning).
constexpr float kOvershootDefaultG = 2.0f;

}  // namespace core
