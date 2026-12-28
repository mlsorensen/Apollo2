#pragma once

#include <cstdint>
#include <functional>

#include "core/brew.h"
#include "core/paddle.h"
#include "core/scale.h"
#include "core/shot_detector.h"
#include "core/shot_timer.h"

namespace core {

// The brew-by-weight state machine (see brew.h for the lifecycle). Pure logic
// over the IPaddle + IScale ports; the caller pumps poll(now_ms) from its main
// loop (a few ms cadence — paddle sensing is internally throttled) and wires
// the persister callbacks to whatever config store the platform has.
//
// Single-threaded by design: poll() and every setter/snapshot() must run on the
// same task (the device loop / UI task). IScale::snapshot() is internally
// thread-safe against its BLE task; IScale::tare() only sets a flag.
class BrewController : public IBrewController {
 public:
  BrewController(IPaddle& paddle, IScale& scale)
      : paddle_(paddle), scale_(scale) {}

  // Wire before the loop starts (all optional).
  // Returns true when the machine is KNOWN to be connected and not brewing-
  // capable (standby/off). The Micra treats a paddle flip in that state as its
  // wake switch — it powers on, no water moves — so the controller passes the
  // level through to the machine but skips the shot timer + automation.
  void set_standby_provider(std::function<bool()> p) { standby_ = std::move(p); }
  // A scale is PAIRED (saved on this unit), connected or not. Without one the
  // effective mode is kManual: Shot detect could never see a shot and Auto
  // could never stop one, and the pass-through relay must not refuse a flip
  // "because the scale is missing" when there is no scale to miss. The stored
  // mode is untouched and returns the moment a scale is paired. Unset = known.
  void set_scale_known_provider(std::function<bool()> p) { scale_known_ = std::move(p); }
  void set_target_persister(std::function<void(float)> p) { persist_target_ = std::move(p); }
  void set_shot_mode_persister(std::function<void(int)> p) { persist_mode_ = std::move(p); }
  void set_overshoot_persister(std::function<void(float)> p) { persist_overshoot_ = std::move(p); }
  void set_hint_overshoot_persister(std::function<void(float)> p) { persist_hint_overshoot_ = std::move(p); }
  void set_review_hold_persister(std::function<void(int)> p) { persist_review_ = std::move(p); }
  void set_detect_lead_in_persister(std::function<void(int)> p) { persist_lead_in_ = std::move(p); }
  void set_wired_paddle_persister(std::function<void(bool)> p) { persist_wired_ = std::move(p); }
  void set_flush_persister(std::function<void(int)> p) { persist_flush_ = std::move(p); }
  void set_flush_delay_persister(std::function<void(int)> p) { persist_flush_delay_ = std::move(p); }
  void set_paddle_wiring_persister(std::function<void(int)> p) { persist_wiring_ = std::move(p); }

  // Seed from persisted config at boot (does not re-persist). `mode` is the
  // persisted ShotMode as an int (clamped here so a stale NVS value is safe).
  void seed(float target_g, int mode, float overshoot_g, int review_hold_s,
            bool wired_paddle, int flush_s, int flush_delay_s,
            float hint_overshoot_g, int detect_lead_in_s) {
    target_g_ = target_g;
    mode_ = (mode < 0 || mode > 2) ? ShotMode::kDetect : static_cast<ShotMode>(mode);
    overshoot_g_ = overshoot_g;
    overshoot_saved_ = overshoot_g;
    hint_overshoot_g_ = hint_overshoot_g;
    hint_overshoot_saved_ = hint_overshoot_g;
    review_hold_s_ = review_hold_s;
    wired_paddle_ = wired_paddle;
    flush_s_ = flush_s;
    flush_delay_s_ = (flush_delay_s < 1) ? kFlushDelayDefaultS : flush_delay_s;
    detect_lead_in_s_ =
        (detect_lead_in_s < 0 || detect_lead_in_s > 10) ? 3 : detect_lead_in_s;
  }

  void poll(uint32_t now_ms);

  BrewSnapshot snapshot() const override;
  void set_target_weight_g(float grams) override;
  void set_shot_mode(ShotMode mode) override;
  void dismiss_review() override;
  void set_review_hold_s(int seconds) override;
  void set_detect_lead_in_s(int seconds) override;
  void set_wired_paddle(bool on) override;
  void set_flush_s(int seconds) override;
  void set_flush_delay_s(int seconds) override;
  void toggle_manual_flush() override;
  bool start_backflush() override;
  void cancel_backflush() override;
  void reset_paddle_breaker() override;
  void set_paddle_wiring(PaddleWiring w) override;
  void reset_learning() override;

 private:
  // end_ms = when brewing ACTUALLY ceased, which is not always now: the unwired
  // detector confirms the end retroactively, ~kEndSustainMs after the fact, and
  // the drip settle should be timed from the real end rather than the confirm.
  void end_shot(uint32_t now_ms, uint32_t end_ms);
  bool settled(uint32_t now_ms, const ScaleSnapshot& s);
  void learn_overshoot(float& est, float& saved, float err,
                       const std::function<void(float)>& persist);  // Brewing -> Review
  // The wired relay exists and the user says the harness is in use. Gates the
  // pass-through drive line, the auto-flush, and offering kAuto at all.
  bool relay() const { return paddle_.available() && wired_paddle_; }
  // Effective mode: kAuto exists only with the relay and kDetect only without
  // it (with the paddle wired there is nothing to detect). A persisted kAuto
  // without the relay degrades to kDetect, a persisted kDetect with it to
  // kManual: in both the person still stops the shot. The stored value is
  // untouched (NVS keeps its meaning for a rollback). snapshot() reports the
  // same, so the UI and the state machine can never disagree about what's armed.
  ShotMode eff_mode() const {
    if (!scale_known()) return ShotMode::kManual;
    if (relay()) return mode_ == ShotMode::kDetect ? ShotMode::kManual : mode_;
    return mode_ == ShotMode::kAuto ? ShotMode::kDetect : mode_;
  }
  bool scale_known() const { return !scale_known_ || scale_known_(); }
  void poll_wired(uint32_t now_ms);    // paddle edges -> shot phases (kAuto, kManual)
  void poll_manual_shot(uint32_t now_ms, bool fresh);  // a tracked kManual shot while it runs
  // A tracked wired Manual shot is running or dripping out.
  bool manual_in_flight() const {
    return relay() && eff_mode() == ShotMode::kManual &&
           (phase_ == ShotPhase::kBrewing || phase_ == ShotPhase::kSettling);
  }
  // Keep the Manual shot's net weight unbroken across jumps (cup on, cup off,
  // tare). Returns true when a fresh reading was judged.
  bool hold_net_across_jumps(uint32_t now_ms);
  void discard_run();                  // not a shot after all: kIdle, timer cleared
  // The "stop now" hint of a shot the person stops (kManual wired, kDetect).
  void poll_stop_hint(const ScaleSnapshot& s);   // one vote per scale update
  void vote_stop_hint(const ScaleSnapshot& s);
  void poll_unwired(uint32_t now_ms);  // detector-driven phases (+ pass-through relay)
  void poll_flush(uint32_t now_ms);    // post-shot auto-flush (cup-off -> run the group)
  void cancel_flush();                 // any flush state -> idle, line opened if it was running
  void poll_clean(uint32_t now_ms);    // manual flush / backflush sequencing
  void end_clean();                    // any cleaning mode -> off, line opened
  // A cleaning cycle could start right now: the drive line exists, the machine
  // isn't in standby (where a closed line is its wake switch, not water), and
  // no shot is in flight. kReview is fine — cancel_shot dismisses it.
  bool can_clean() const;
  // Debounced paddle edge since the last call: -1 none, 0 OFF, 1 ON. Shared by
  // the wired shot path and the unwired pass-through relay (same glitch filter
  // and boot safety either way).
  int sense_paddle_edge(uint32_t now_ms);
  void cancel_shot();                  // any phase -> kIdle, line opened, timer cleared
  // THE drive choke point: every close/open of the machine's line goes through
  // here, so a tripped breaker can refuse to close it whatever asked (a sense
  // edge, a flush, a backflush pulse, the standby wake-through).
  void set_drive(bool closed);
  // Paddle breaker (owner's spec, 2026-11-03). A sense pad that is failing
  // announces itself hours ahead — the X-8's GPIO5 produced 238 phantom ON
  // edges in two hours, each one a shot start — and nothing a hand does looks
  // like it. Two signatures, either trips:
  //   (1) REJECTED pulses: raw transitions the glitch filter threw away (a
  //       candidate level that changed again before kSenseStablePolls). A
  //       hand's bounce is ~1 ms and invisible at the 25 ms poll; a leaky pad
  //       gives tens per second. kBreakerRejectTrip in kBreakerWindowMs.
  //   (2) SHORT accepted pulses: an accepted ON that goes OFF again less than
  //       kBreakerShortMs later. A flush holds >= 1 s, a shot 20+ s; one
  //       quick flick a person might do, kBreakerShortTrip in a minute nobody.
  // NOT a rate rule on accepted edges — a manual backflush is 10+ ON edges in
  // two minutes and must never trip. Tripped = cancel whatever is running,
  // hold the line open, refuse every drive, hand the paddle back on a Link
  // (IPaddle::own(false)); only reset_paddle_breaker() (the modal's Reset)
  // or a reboot clears it, and it re-trips at once if the flicker goes on.
  void breaker_note(uint8_t& count, uint32_t& win_ms, uint32_t now_ms,
                    uint8_t trip_at, const char* what);
  void trip_breaker(const char* what);

  IPaddle& paddle_;
  IScale& scale_;
  ShotTimer timer_;
  ShotDetector detector_;  // unwired mode's start/stop source; in a wired
                           // Manual shot only the flow rate and last sample
  std::function<bool()> standby_;  // machine known-in-standby (see setter)
  std::function<bool()> scale_known_;  // a scale is paired (see setter)
  std::function<void(float)> persist_target_;
  std::function<void(int)> persist_mode_;
  std::function<void(float)> persist_overshoot_;
  std::function<void(int)> persist_review_;
  std::function<void(int)> persist_lead_in_;
  std::function<void(bool)> persist_wired_;
  std::function<void(int)> persist_flush_;
  std::function<void(int)> persist_flush_delay_;
  std::function<void(int)> persist_wiring_;
  std::function<void(float)> persist_hint_overshoot_;

  ShotPhase phase_ = ShotPhase::kIdle;
  ShotMode mode_ = ShotMode::kDetect;
  bool wired_paddle_ = false;  // user setting; effective only with paddle hardware
                               // (default OFF — a fresh device must not relay the
                               // line until the user says the harness is wired)
  bool stop_hint_ = false;    // manual-stop point reached (see BrewSnapshot)
  uint8_t stop_hint_over_ = 0;   // consecutive scale updates past the hint threshold
  uint32_t stop_hint_seq_ = 0;   // last scale update judged (one vote per notify)
  bool paddle_on_ = false;    // last ACCEPTED level (edge detection)
  bool sensed_once_ = false;  // no edge until the first stable read (boot safety)
  bool sense_candidate_ = false;  // raw level being debounced toward acceptance
  uint8_t sense_stable_ = 0;      // consecutive polls the candidate has held
  bool driving_ = false;      // we currently hold the line closed
  bool auto_stopped_ = false; // this shot was ended by the target (not the paddle)
  float target_g_ = 36.0f;
  // Drip/lag compensation: the shot is stopped overshoot_g_ EARLY, and each
  // auto-stopped shot's settled final weight nudges the estimate (learned, NVS).
  float overshoot_g_ = kOvershootDefaultG;
  // The SAME idea for the unwired stop hint, kept separate on purpose: this one
  // also contains the user's reaction time (hint shown -> they flip the paddle
  // -> drips land), so it is a different number from the relay's drip lag. One
  // shared value would have the two modes fighting each other on a wired rig.
  float hint_overshoot_g_ = kOvershootDefaultG;
  // Last values actually written to NVS. The dead-band compares against these,
  // not the live estimate, so a long slow drift in one direction still gets
  // stored — it just does not write once per shot to record hundredths of a
  // gram the scale cannot resolve.
  float overshoot_saved_ = kOvershootDefaultG;
  float hint_overshoot_saved_ = kOvershootDefaultG;
  bool hint_fired_ = false;  // stop hint shown during THIS shot (gates learning)
  int review_hold_s_ = 30;  // review linger before auto-dismiss (user setting)
  int detect_lead_in_s_ = 3;  // detect-mode preinfusion lead-in (user setting)
  int flush_s_ = 0;         // auto-flush run seconds (0 = off; user setting)
  int flush_delay_s_ = kFlushDelayDefaultS;  // cup-off -> flush pause seconds (user setting)

  // Auto-flush sequencing (needs the relay; any shot mode). Armed when a real shot freezes into
  // review; a cup-off weight drop starts the delay; then the line runs for
  // flush_s_ and opens again. Before the run, user paddle activity cancels it
  // by EDGE, not level — after a target auto-stop the physical paddle is
  // naturally still ON when the flush arms, and flipping it back OFF is
  // routine cleanup, not a takeover. DURING the run paddle flips are ignored
  // (owner, 2026-10-05: that cleanup flip raced the run starting and cancelled
  // it); the Home button's Stop ends it early instead.
  // Cleaning modes (Home "Flush" / Settings "Backflush cleaning"). They own the
  // drive line EXCLUSIVELY while active: the shot machinery and the auto-flush
  // are skipped entirely, so nothing else can touch the line mid-cycle. A
  // physical paddle flip cancels — the human always outranks the automation.
  enum class CleanMode : uint8_t { kOff, kManual, kBackflush };
  CleanMode clean_ = CleanMode::kOff;
  uint32_t clean_until_ms_ = 0;  // end of the current phase (manual: the cap)
  int bf_cycle_ = 0;             // 1..kBackflushCycles while running
  bool bf_on_ = false;           // current backflush phase (true = running)
  bool bf_done_ = false;         // the last sequence completed

  enum class FlushState : uint8_t { kOff, kArmed, kDelay, kRunning };
  FlushState flush_state_ = FlushState::kOff;
  bool flush_paddle_ref_ = false;  // paddle level last seen by the flush (edge detect)
  float flush_ref_g_ = 0.0f;      // review-entry weight the drop is judged against
  uint32_t flush_armed_ms_ = 0;   // arming time (bounds the post-review watch)
  uint32_t flush_at_ms_ = 0;      // when the delay ends and the run starts
  uint32_t flush_off_ms_ = 0;     // when the run ends

  // Brewing bookkeeping: the baseline weight is (re)read ~2.5s after the tare
  // command so a dropped tare can't fake progress ("confirm starting weight").
  float start_g_ = 0.0f;
  bool baseline_set_ = false;
  uint32_t baseline_at_ms_ = 0;  // Manual: when a jump counts as settled
  // The Auto shot's baseline was replaced by the scale's own zero mid-shot
  // (stale-baseline rule in poll_wired): such a shot never teaches (1 B).
  bool rebased_ = false;

  uint32_t settle_until_ms_ = 0;
  uint32_t settle_floor_ms_ = 0;  // earliest the drip test may freeze
  // The three counters below serve kSettling (the drip test) AND, while
  // kBrewing, the stale-baseline rule's evidence count (since-ms / last seq /
  // fresh readings). The phases are exclusive and end_shot() re-arms them, so
  // the rule costs no state of its own (memory budget rule). A held jump in a
  // Manual shot borrows the first two (when it began / the baseline before it);
  // the drip test does not run meanwhile and reopens its window after.
  uint32_t settle_mark_ms_ = 0;   // rate-window start (0 = not yet opened)
  float settle_mark_g_ = 0.0f;
  uint32_t settle_mark_seq_ = 0;  // stream liveness for that window
  uint8_t settle_calm_ = 0;       // consecutive windows under the drip threshold
  void stale_clear() {
    settle_mark_ms_ = 0;
    settle_calm_ = 0;
  }
  static bool in_zero_band(float w) { return w > -kPreTaredG && w < kPreTaredG; }
  uint32_t review_until_ms_ = 0;
  uint32_t review_reject_seq_ = 0;  // paddle ON edges swallowed during kReview
  uint32_t scale_refuse_seq_ = 0;   // ON edges refused: armed mode needs a scale
  uint32_t wired_hint_seq_ = 0;     // first pass-through ON edge with the setting off
  bool wired_hint_fired_ = false;   // once per boot
  uint32_t blind_since_ms_ = 0;  // scale dark since (kBrewing); 0 = seeing it
  // Paddle breaker state (see the method comment). ~20 B of .bss, no heap.
  bool tripped_ = false;
  uint32_t trip_seq_ = 0;
  uint8_t reject_count_ = 0;      // rejected pulses in the current window
  uint32_t reject_win_ms_ = 0;    // that window's start
  uint8_t short_count_ = 0;       // short accepted pulses in the current window
  uint32_t short_win_ms_ = 0;
  uint32_t last_edge_ms_ = 0;     // last ACCEPTED edge (0 = none yet)
  uint32_t last_sense_ms_ = 0;
  uint32_t last_now_ms_ = 0;  // for snapshot()'s elapsed time

  static constexpr uint32_t kSensePeriodMs = 25;      // paddle poll (edge latency)
  // A level change is accepted only after holding this many consecutive polls
  // (~75ms). Native-GPIO sense wiring (P4: weak pull-up, unshielded harness)
  // picked up phantom OFF/ON edge pairs from the machine's own wake-up
  // pump/solenoid kick — a phantom pair re-closes the line on an awake
  // machine, i.e. an unintended real brew. A hand flip holds for 100s of ms.
  static constexpr uint8_t kSenseStablePolls = 3;
  static constexpr uint32_t kBreakerWindowMs = 60000;  // counting window
  static constexpr uint8_t kBreakerRejectTrip = 10;    // rejected pulses / window
  static constexpr uint8_t kBreakerShortTrip = 4;      // short accepted pulses / window
  static constexpr uint32_t kBreakerShortMs = 500;     // "short" = edges closer than this
  // How long a sent tare may take to show before the reading is taken as the
  // baseline anyway. It must outlast the Acaia driver's 1000 ms auto-zero hold
  // (a tare landing slightly negative is held that long) plus the command's
  // own latency; 1200 ms raced it.
  static constexpr uint32_t kBaselineDelayMs = 2500;
  static constexpr float kPreTaredG = 0.5f;           // |weight| under this = already tared
  // Stale-baseline rule (poll_wired): the shot's total this far below zero
  // while the scale reads between -kPreTaredG and kStaleZeroMaxG, on at least
  // kStaleSamples fresh readings spanning kStaleHoldMs. kStaleNetG must stay
  // above 2 x kPreTaredG, or a healthy shot could satisfy it.
  static constexpr float kStaleNetG = 2.0f;
  static constexpr float kStaleZeroMaxG = 5.0f;
  static constexpr uint32_t kStaleHoldMs = 500;
  static constexpr uint8_t kStaleSamples = 3;
  // An Auto shot still open this long has missed its stop: the machine ends a
  // brew by itself before then. The line opens and the shot ends.
  static constexpr uint32_t kAutoShotLimitMs = 60000;
  // Drip settle before the freeze. The window ENDS when the drips stop, not on
  // a fixed timer: the weight the overshoot learner grades against has to be a
  // settled one, and how long that takes varies per grind/basket/flow. kSettleMs
  // is now only the ceiling. The rate test wants a generous threshold — chasing
  // a perfectly flat reading would just wait out scale noise.
  static constexpr uint32_t kSettleMs = 3000;         // ceiling
  static constexpr uint32_t kSettleFloorMs = 1000;    // never freeze before this
  static constexpr uint32_t kSettleWindowMs = 500;    // drip rate measured over this
  static constexpr uint8_t kSettleCalmWindows = 2;    // consecutive calm windows needed
  // 0.2 g/s over a 500ms window is 0.1g — one LSB on a 0.1g scale, so a single
  // window is noise-dominated; requiring two consecutive ones is what makes the
  // test mean "settled" rather than "one quiet sample".
  static constexpr float kSettleRateGps = 0.2f;
  static constexpr uint32_t kBlindGraceMs = 4000;     // tolerated mid-shot scale blackout
  static constexpr float kOvershootLearnRate = 0.5f;  // fraction of the error absorbed per shot
  static constexpr float kOvershootMaxG = 8.0f;       // sanity clamp (0..max)
  static constexpr float kOvershootPersistEpsG = 0.05f;  // NVS dead-band (half an LSB)
  // Minimum-shot gate, ALL modes (end_shot): a run shorter than this never
  // reaches settle/review — it's a flush/rinse, not a shot, whether it came
  // from a manual paddle cut, the auto-stop, or the detector.
  static constexpr uint32_t kMinShotMs = 8000;
  // Extra gate where the person stops the shot (kDetect, wired kManual): a run
  // that gained less than this is a splash, a bump or a flush, not espresso.
  static constexpr float kMinShotG = 5.0f;
  // Wired Manual, a cup being moved (hold_net_across_jumps): a change over the
  // last kJumpWindowMs of more than kJumpG plus kJumpGps times that span, or a
  // tare (a snap to zero from more than kJumpRestG away, or a net weight below
  // -kJumpRestG). Anything smaller is left to the scale:
  // a touch takes back on release what it added. The hold ends after
  // kJumpSettleMs without a step of kJumpRestG.
  static constexpr uint32_t kJumpWindowMs = 400;
  static constexpr float kJumpG = 15.0f;
  static constexpr float kJumpGps = 5.0f;
  static constexpr float kJumpRestG = 2.0f;
  static constexpr uint32_t kJumpSettleMs = 600;
  static constexpr float kJumpMaxFlowS = 2.0f;
  // Past the settle ceiling a Manual shot waits this long for the scale to come
  // to rest, then freezes on the held weight.
  static constexpr uint32_t kJumpSettleExtraMs = 2000;
  // Wired Manual: a paddle still on after this long was left on (the machine
  // ends a brew by itself around 60 s). The tracking ends; the line stays.
  static constexpr uint32_t kManualTrackLimitMs = 120000;
  // Stop-early hint (person-stopped shots): fire the "flip the paddle now" signal this much
  // BEFORE the auto-stop point, in grams of current flow — the user's reaction
  // time stands in for the relay's instant cut.
  static constexpr float kStopHintLeadS = 0.25f;
  // Auto-flush: the weight drop (vs the review-entry weight) that reads as
  // "cup removed" — well past scale noise, under any cup + espresso.
  static constexpr float kFlushCupDropG = 30.0f;
  // How long past review entry a cup-off can still trigger the flush (the
  // review may auto-dismiss or be Reset first; the flush should still run).
  // The cup-off -> run pause itself is flush_delay_s_ (user setting).
  static constexpr uint32_t kFlushWatchMs = 60000;
};

}  // namespace core
