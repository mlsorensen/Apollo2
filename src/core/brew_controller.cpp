#include "core/brew_controller.h"

#include <cmath>

#include "core/system.h"

namespace core {

namespace {
// Wrap-safe "a has reached b" for uint32 millis.
bool reached(uint32_t now, uint32_t deadline) {
  return static_cast<int32_t>(now - deadline) >= 0;
}
}  // namespace

void BrewController::poll(uint32_t now_ms) {
  last_now_ms_ = now_ms;

  // Cleaning owns the drive line exclusively while it runs — the shot
  // machinery and the auto-flush are skipped entirely, so nothing can reach
  // in and change the line mid-cycle. poll_clean hands the line back on its
  // way out (paddle takeover, completion, cancel).
  if (clean_ != CleanMode::kOff) {
    poll_clean(now_ms);
    if (clean_ != CleanMode::kOff) return;
  }

  if (relay()) {
    poll_wired(now_ms);
  } else {
    poll_unwired(now_ms);
  }

  // (The drip tail of a Manual shot keeps following jumps too, in poll_wired: a
  // cup lifted early must not become the shot's final weight.)
  // --- Settle: keep the graph live for the drip tail, then freeze into review.
  if (phase_ == ShotPhase::kSettling) {
    const ScaleSnapshot s = scale_.snapshot();
    if (!s.connected) {
      phase_ = ShotPhase::kIdle;  // scale gone -> nothing left to review
    } else if (manual_in_flight() && !baseline_set_
                   // The cup is being moved: wait for the scale, not forever.
                   ? reached(now_ms, settle_until_ms_ + kJumpSettleExtraMs)
                   : settled(now_ms, s) || reached(now_ms, settle_until_ms_)) {
      // Overshoot learning (apollo-style): the stop happened overshoot early;
      // the drips have now settled, so the miss vs target is exactly the error
      // in that estimate. Only TARGET-TRIGGERED stops teach — a stop the user
      // chose says nothing about drip lag, so a bare manual paddle cut is
      // ignored in both modes.
      //   - auto_stopped_: the relay cut it. Teaches overshoot_g_.
      //   - hint_fired_:   no auto-stop (kDetect, wired kManual), and we had
      //                    told the user to stop before it ended, so the stop
      //                    was target-driven. Teaches
      //                    hint_overshoot_g_ — a different number, see the
      //                    field comment.
      if (baseline_set_) {
        const float err = (s.weight_g - start_g_) - target_g_;  // + = overshot
        if (auto_stopped_) {
          // A shot whose baseline was replaced mid-shot stopped on a total
          // that may be missing its first drips: it teaches nothing.
          if (!rebased_)
            learn_overshoot(overshoot_g_, overshoot_saved_, err, persist_overshoot_);
        } else if (hint_fired_) {
          learn_overshoot(hint_overshoot_g_, hint_overshoot_saved_, err,
                          persist_hint_overshoot_);
        }
      }
      phase_ = ShotPhase::kReview;
      review_until_ms_ = now_ms + static_cast<uint32_t>(review_hold_s_) * 1000u;
      // Arm the auto-flush on a real shot's freeze: the settled weight is the
      // reference the cup-off drop is judged against. Any mode with the relay
      // qualifies. Not while the line is held: the user flipped back on during
      // the drip tail and is running the machine.
      if (flush_s_ > 0 && relay() && !driving_) {
        flush_state_ = FlushState::kArmed;
        flush_ref_g_ = s.weight_g;
        flush_armed_ms_ = now_ms;
        // After a target auto-stop the physical paddle is typically still ON
        // (the relay opened, not the user) — snapshot the level so poll_flush
        // cancels on a fresh edge, not on the leftover level.
        flush_paddle_ref_ = paddle_on_;
      }
    }
  }

  // --- Review auto-dismiss.
  if (phase_ == ShotPhase::kReview && reached(now_ms, review_until_ms_)) {
    phase_ = ShotPhase::kIdle;
  }

  // --- Post-shot auto-flush (needs the relay; armed on review entry above).
  poll_flush(now_ms);
}

void BrewController::poll_flush(uint32_t now_ms) {
  if (flush_state_ == FlushState::kOff) return;
  // A new shot starting (any mode) or losing the wired relay cancels the
  // sequence — the flush only runs into a quiet, cup-less drip tray.
  if (!relay() || phase_ == ShotPhase::kBrewing || phase_ == ShotPhase::kSettling) {
    cancel_flush();
    return;
  }
  // Paddle activity BEFORE the run cancels by EDGE against the level
  // snapshotted at arming (after a target auto-stop the paddle is naturally
  // still ON — the level alone says nothing). Flipping that leftover paddle
  // back OFF is routine cleanup, tolerated while armed/waiting. An OFF->ON
  // flip is the user reaching for the machine — cancel explicitly, because
  // the review swallows that edge so the kBrewing check above never sees it.
  // Once the flush RUNS the paddle is out of it: sense_paddle_edge drops the
  // edge (the cleanup flip used to race the run starting and kill it), and
  // the Home button's Stop is the way to end it early.
  if (paddle_on_ != flush_paddle_ref_) {
    flush_paddle_ref_ = paddle_on_;
    if (paddle_on_ && flush_state_ != FlushState::kRunning) {
      cancel_flush();
      return;
    }
  }

  switch (flush_state_) {
    case FlushState::kArmed: {
      // Watch for the cup coming off — through review and a grace window past
      // it (the review may time out or be Reset before the cup moves).
      if (reached(now_ms, flush_armed_ms_ + kFlushWatchMs)) {
        flush_state_ = FlushState::kOff;
        return;
      }
      const ScaleSnapshot s = scale_.snapshot();
      if (!s.connected) {
        flush_state_ = FlushState::kOff;  // blind — can't judge a cup-off
        return;
      }
      if (flush_ref_g_ - s.weight_g >= kFlushCupDropG) {
        flush_state_ = FlushState::kDelay;
        flush_at_ms_ = now_ms + static_cast<uint32_t>(flush_delay_s_) * 1000u;
        logf("Brew: cup off (-%.0fg) -> flush in %ds\n",
             static_cast<double>(flush_ref_g_ - s.weight_g), flush_delay_s_);
      }
      break;
    }
    case FlushState::kDelay:
      if (reached(now_ms, flush_at_ms_)) {
        // A machine known to be in standby would treat the closed line as its
        // wake switch (no water) — skip rather than surprise-power it on.
        if (standby_ && standby_()) {
          flush_state_ = FlushState::kOff;
          return;
        }
        set_drive(true);
        flush_state_ = FlushState::kRunning;
        flush_off_ms_ = now_ms + static_cast<uint32_t>(flush_s_) * 1000u;
        logf("Brew: auto-flush running (%ds)\n", flush_s_);
      }
      break;
    case FlushState::kRunning:
      if (reached(now_ms, flush_off_ms_)) {
        set_drive(false);
        flush_state_ = FlushState::kOff;
        logf("Brew: auto-flush done\n");
      }
      break;
    default:
      break;
  }
}

bool BrewController::can_clean() const {
  if (!relay() || tripped_) return false;
  // A closed line on a standby machine is its WAKE switch — no water moves.
  // Running a cleaning cycle there would silently power the machine on and
  // pulse a dry group; make the user turn it on first.
  if (standby_ && standby_()) return false;
  return phase_ != ShotPhase::kBrewing && phase_ != ShotPhase::kSettling;
}

void BrewController::poll_clean(uint32_t now_ms) {
  // Losing the drive line (the "Wired paddle" setting flipped mid-cycle) ends
  // cleaning safely — end_clean opens the line if we were holding it.
  if (!relay()) {
    end_clean();
    return;
  }

  // A physical paddle flip is the user taking the machine back. Stop the
  // sequence and honor their level immediately — the edge is consumed here, so
  // the shot path never sees it (an ON flip during cleaning aborts the clean;
  // it does not also start a shot. The next flip runs normally).
  const int edge = sense_paddle_edge(now_ms);
  if (edge >= 0) {
    logf("Brew: paddle edge during cleaning -> cancelled\n");
    end_clean();
    set_drive(edge == 1);
    return;
  }
  // The breaker can trip inside sense_paddle_edge (cancel_shot -> end_clean):
  // the cycle is over, and the phase logic below must not start a new pulse.
  if (clean_ == CleanMode::kOff) return;

  if (clean_ == CleanMode::kManual) {
    if (reached(now_ms, clean_until_ms_)) {
      logf("Brew: manual flush done\n");
      end_clean();
    }
    return;
  }

  // Backflush: alternate run/pause until the cycles are used up. Each phase
  // boundary is a single drive change, so a missed poll just makes a phase a
  // few ms long — never a stuck line.
  if (!reached(now_ms, clean_until_ms_)) return;
  if (bf_on_) {
    set_drive(false);
    bf_on_ = false;
    if (bf_cycle_ >= kBackflushCycles) {
      clean_ = CleanMode::kOff;
      bf_done_ = true;  // the UI shows "complete" instead of "cancelled"
      logf("Brew: backflush complete\n");
      return;
    }
    clean_until_ms_ = now_ms + kBackflushOffMs;
  } else {
    ++bf_cycle_;
    set_drive(true);
    bf_on_ = true;
    clean_until_ms_ = now_ms + flush_run_ms(flush_s_);
    logf("Brew: backflush cycle %d/%d\n", bf_cycle_, kBackflushCycles);
  }
}

void BrewController::end_clean() {
  if (clean_ == CleanMode::kOff) return;
  clean_ = CleanMode::kOff;
  bf_on_ = false;
  if (driving_) {
    set_drive(false);
  }
}

void BrewController::toggle_manual_flush() {
  if (clean_ == CleanMode::kManual) {  // tapping again stops it early
    end_clean();
    logf("Brew: manual flush stopped\n");
    return;
  }
  if (flush_state_ == FlushState::kRunning) {  // "Stop" on the post-shot flush
    cancel_flush();
    logf("Brew: auto-flush stopped\n");
    return;
  }
  if (clean_ == CleanMode::kBackflush) return;  // the sequence owns the line
  if (!can_clean()) return;
  cancel_shot();  // clears any review/auto-flush and opens the line first
  // Same run time as the post-shot auto-flush — one duration to reason about.
  clean_ = CleanMode::kManual;
  clean_until_ms_ = last_now_ms_ + flush_run_ms(flush_s_);
  set_drive(true);
  logf("Brew: manual flush running (%ums)\n",
       static_cast<unsigned>(flush_run_ms(flush_s_)));
}

bool BrewController::start_backflush() {
  if (!can_clean()) return false;
  cancel_shot();  // clears any review/auto-flush and opens the line first
  clean_ = CleanMode::kBackflush;
  bf_cycle_ = 1;
  bf_on_ = true;
  bf_done_ = false;
  // Drive the first pulse HERE rather than waiting for the next poll, so the
  // Go button gives instant feedback.
  clean_until_ms_ = last_now_ms_ + flush_run_ms(flush_s_);
  set_drive(true);
  logf("Brew: backflush started (%d cycles, %ums on)\n", kBackflushCycles,
       static_cast<unsigned>(flush_run_ms(flush_s_)));
  return true;
}

void BrewController::cancel_backflush() {
  if (clean_ != CleanMode::kBackflush) return;
  end_clean();
  bf_done_ = false;  // cancelled, not completed
  logf("Brew: backflush cancelled at cycle %d\n", bf_cycle_);
}

void BrewController::cancel_flush() {
  if (flush_state_ == FlushState::kRunning && driving_) {
    // We closed the line for the flush: open it, whatever the paddle's level
    // (flips are ignored mid-run, so a paddle that is ON never took the line).
    set_drive(false);
  }
  flush_state_ = FlushState::kOff;
}

int BrewController::sense_paddle_edge(uint32_t now_ms) {
  if (!reached(now_ms, last_sense_ms_ + kSensePeriodMs)) return -1;
  last_sense_ms_ = now_ms;
  // Glitch filter: the raw level must hold kSenseStablePolls consecutive
  // polls before it becomes an edge (see the constant's comment — phantom
  // edge pairs from machine-wake EMI start unintended shots).
  const bool raw = paddle_.sensed();
  if (raw != sense_candidate_) {
    // The previous candidate never held long enough to be accepted: a
    // rejected pulse. Counted for the breaker (hands never make these; a
    // failing pad makes them by the dozen). Not before the boot adoption —
    // the first poll's candidate is just the initial field value.
    if (sensed_once_ && sense_stable_ < kSenseStablePolls)
      breaker_note(reject_count_, reject_win_ms_, now_ms, kBreakerRejectTrip, "rejected");
    sense_candidate_ = raw;
    sense_stable_ = 1;
  } else if (sense_stable_ < kSenseStablePolls) {
    ++sense_stable_;
  }
  const bool on = (sense_stable_ >= kSenseStablePolls) ? sense_candidate_ : paddle_on_;
  if (!sensed_once_) {
    // Boot safety: adopt the first STABLE level WITHOUT acting on it. If the
    // ESP rebooted mid-shot with the paddle left on, the machine stays off
    // until the user makes a fresh edge — no surprise auto-start.
    if (sense_stable_ >= kSenseStablePolls) {
      sensed_once_ = true;
      paddle_on_ = on;
    }
    return -1;
  }
  if (on == paddle_on_) return -1;
  paddle_on_ = on;
  // An ON that goes OFF again inside kBreakerShortMs is the second breaker
  // signature (see the header): an ON period no hand produces. Only the
  // ON->OFF width counts — a brisk OFF->ON after a long ON is a person
  // reaching for the next shot. Counted before the tripped check so a reset
  // under continuing flicker re-trips at once.
  if (!on && last_edge_ms_ != 0 && now_ms - last_edge_ms_ < kBreakerShortMs)
    breaker_note(short_count_, short_win_ms_, now_ms, kBreakerShortTrip, "short");
  last_edge_ms_ = now_ms;
  if (tripped_) return -1;  // the level is tracked, the edge goes to nobody
  if (flush_state_ == FlushState::kRunning) {
    // The post-shot auto-flush owns the line while it runs. The level is
    // tracked but the edge goes to nobody: an OFF must not open the line under
    // the flush, an ON must not start a shot into it. Wired and pass-through
    // paths both sense through here, so this covers either.
    logf("Brew: paddle %s edge ignored (auto-flush running)\n", on ? "ON" : "OFF");
    return -1;
  }
  // Every ACCEPTED edge is logged (the raw pin is not): a paddle mystery
  // always comes down to which edges the controller acted on and when.
  logf("Brew: paddle %s edge (phase %d)\n", on ? "ON" : "OFF",
       static_cast<int>(phase_));
  return on ? 1 : 0;
}

void BrewController::poll_wired(uint32_t now_ms) {
  // Before the edge: an OFF is judged on the weight as it stands.
  bool fresh = false;
  if (manual_in_flight()) fresh = hold_net_across_jumps(now_ms);
  else detector_.reset();

  // --- Paddle relay: edge-triggered, unconditional (the user is in charge).
  {
    const int edge = sense_paddle_edge(now_ms);
    if (edge >= 0) {
      const bool on = edge == 1;
      const bool manual = eff_mode() == ShotMode::kManual;
      // Manual never holds a flip back: a frozen review is simply over.
      if (on && manual && phase_ == ShotPhase::kReview) phase_ = ShotPhase::kIdle;
      if (on && phase_ == ShotPhase::kReview) {
        // Swallow the ON edge while the frozen review is up: the user almost
        // certainly expects the NEXT (auto) shot, but automation only re-arms
        // from kIdle — relaying here would silently run a MANUAL shot. The
        // machine stays off; the UI flashes the Reset button (review_reject_seq)
        // to say "dismiss the review first". The matching OFF edge then falls
        // through to the branch below, which is a harmless no-op here.
        ++review_reject_seq_;
      } else if (on && standby_ && standby_()) {
        // The machine is connected and in standby: this flip is its WAKE
        // switch (the Micra powers on; no water moves). Drive the line through
        // so the wake happens, but skip the timer + shot automation — there is
        // no shot to time or tare for. The OFF edge below is then a no-op for
        // the (never-started) timer, and the NEXT flip — machine now on —
        // runs as a normal shot.
        set_drive(true);
      } else if (on && phase_ == ShotPhase::kIdle &&
                 eff_mode() == ShotMode::kAuto && !scale_.snapshot().connected) {
        // Auto shot is armed but the scale isn't connected: the user expects a
        // tracked, auto-stopped shot and would only notice the missing scale
        // mid-pour. Refuse the start — the machine stays off — and tick the
        // counter so the UI says why (connect the scale or pick Manual mode).
        // Deliberate untracked runs still have escapes: the Flush button, or
        // Manual mode. The matching OFF edge below is a harmless no-op.
        ++scale_refuse_seq_;
        logf("Brew: shot refused (Auto shot needs the scale connected)\n");
      } else if (on && manual && phase_ == ShotPhase::kSettling) {
        // Back on within the drip tail of a tracked Manual shot: run the
        // machine, but leave the finished shot's time and weight to its review.
        set_drive(true);
      } else if (on) {
        set_drive(true);
        timer_.start(now_ms);  // ESP times every shot, automated or not
        logf("Brew: shot timer started\n");
        if (manual && phase_ == ShotPhase::kIdle) {
          // A connected scale makes it a tracked shot; without one the timer
          // is all there is. No tare: the shot is measured from the weight now.
          const ScaleSnapshot s0 = scale_.snapshot();
          if (s0.connected) {
            phase_ = ShotPhase::kBrewing;
            auto_stopped_ = false;
            blind_since_ms_ = 0;
            rebased_ = false;
            stop_hint_ = false;
            hint_fired_ = false;  // per-shot: only THIS shot's hint may teach
            stop_hint_over_ = 0;
            stop_hint_seq_ = s0.seq;
            detector_.reset();
            detector_.sample(now_ms, s0.weight_g);  // the first jump is judged from here
            start_g_ = s0.weight_g;
            baseline_set_ = true;
            logf("Brew: manual shot tracked (baseline %.1f g)\n",
                 static_cast<double>(start_g_));
          }
        }
        if (phase_ == ShotPhase::kIdle && eff_mode() == ShotMode::kAuto) {
          const ScaleSnapshot s0 = scale_.snapshot();
          if (s0.connected) {
            phase_ = ShotPhase::kBrewing;
            auto_stopped_ = false;
            hint_fired_ = false;  // per-shot: only THIS shot's hint may teach
            blind_since_ms_ = 0;
            rebased_ = false;
            stale_clear();
            if (in_zero_band(s0.weight_g)) {
              // Scale already reads ~0 (tared with the cup on — the natural
              // flow): baseline is confirmed instantly, no mid-shot tare, no
              // graph hold, no dropped samples at the start of the trace.
              start_g_ = s0.weight_g;
              baseline_set_ = true;
              logf("Brew: baseline %.1f g (scale already zeroed)\n",
                   static_cast<double>(start_g_));
            } else {
              // Fallback for a forgotten tare: zero the scale now and hold the
              // baseline (and the graph) until the command settles.
              logf("Brew: tare sent (scale reads %.1f g)\n",
                   static_cast<double>(s0.weight_g));
              scale_.tare();
              baseline_set_ = false;
              baseline_at_ms_ = now_ms + kBaselineDelayMs;
              start_g_ = 0.0f;
            }
          }
        }
      } else {
        set_drive(false);
        timer_.stop(now_ms);
        if (phase_ == ShotPhase::kBrewing) {  // manual cut -> settle
          const ScaleSnapshot s = scale_.snapshot();
          if (manual && s.connected && s.weight_g - start_g_ < kMinShotG) {
            // Nothing landed on the scale: a flush, or a shot into a cup that
            // stands beside it. A long one keeps its time on screen.
            logf("Brew: manual run under %.0f g -> not a tracked shot\n",
                 static_cast<double>(kMinShotG));
            if (timer_.elapsed_ms(now_ms) < kMinShotMs) timer_.reset();
            phase_ = ShotPhase::kIdle;
            stop_hint_ = false;
          } else {
            end_shot(now_ms, now_ms);
          }
        }
      }
    }
  }

  // --- Tracked Manual shot: the person stops it.
  if (phase_ == ShotPhase::kBrewing && eff_mode() == ShotMode::kManual) {
    poll_manual_shot(now_ms, fresh);
    return;
  }

  // --- Automated shot: baseline then stop-at-target.
  // Time limit first, whatever the scale says: the machine ends a brew on its
  // own before this, so an Auto shot still open here has missed its stop for
  // some reason the weight math cannot see. Open the line and end the shot
  // like a paddle cut (settle, review, auto-flush; no overshoot learning).
  // The physical paddle is left ON, exactly as after a target stop.
  if (phase_ == ShotPhase::kBrewing && timer_.elapsed_ms(now_ms) >= kAutoShotLimitMs) {
    logf("Brew: shot time limit (%us) -> stopped\n",
         static_cast<unsigned>(kAutoShotLimitMs / 1000u));
    set_drive(false);
    timer_.stop(now_ms);
    auto_stopped_ = false;
    blind_since_ms_ = 0;
    end_shot(now_ms, now_ms);
  }
  if (phase_ == ShotPhase::kBrewing) {
    const ScaleSnapshot s = scale_.snapshot();
    if (!s.connected) {
      // Scale went dark mid-shot. A transient BLE blip (supervision timeout +
      // fast reconnect — machine vibration can cause one) must NOT kill the
      // shot: fly blind for a grace period and resume seamlessly on reconnect
      // (the tare survives a link blip, so the baseline stays valid). Only a
      // sustained loss cancels the automation — the machine keeps running
      // either way; the user still owns the paddle.
      stale_clear();  // the evidence must be continuous: never across a gap
      if (blind_since_ms_ == 0) {
        blind_since_ms_ = now_ms;
      } else if (reached(now_ms, blind_since_ms_ + kBlindGraceMs)) {
        phase_ = ShotPhase::kIdle;
        timer_.stop(last_now_ms_);
        blind_since_ms_ = 0;
      }
    } else if (!baseline_set_) {
      blind_since_ms_ = 0;
      stale_clear();
      // Confirm the instant the tare visibly lands (weight snaps to ~0 — a
      // notify or two, typically 100-300ms), so the graph hold is barely
      // noticeable. The deadline is only the dropped-command fallback: past it,
      // whatever the scale reads becomes the baseline and the math still works
      // (a tare that lands later still is caught by the stale-baseline rule).
      const bool zeroed = in_zero_band(s.weight_g);
      if (zeroed || reached(now_ms, baseline_at_ms_)) {
        start_g_ = s.weight_g;
        baseline_set_ = true;
        logf("Brew: baseline %.1f g (%s, %u ms after the flip)\n",
             static_cast<double>(start_g_),
             zeroed ? "tare landed" : "deadline, tare not seen",
             static_cast<unsigned>(timer_.elapsed_ms(now_ms)));
      }
    } else {
      blind_since_ms_ = 0;
      // Stale baseline: the deadline latched a real weight (the cup) and the
      // scale was zeroed afterwards — a tare that landed late, or one pressed
      // on the scale. The shot's total then sits well below zero while the
      // scale itself reads about zero, a state no healthy shot can be in:
      // with the baseline inside the zero band the two tests exclude each
      // other. Seen on fresh readings for kStaleHoldMs, the scale's own zero
      // becomes the baseline. A glitched sample, a stalled stream and a
      // partly unloaded pan (reading well above zero) never satisfy it.
      if (s.weight_g - start_g_ <= -kStaleNetG && s.weight_g > -kPreTaredG &&
          s.weight_g < kStaleZeroMaxG) {
        if (settle_mark_ms_ == 0) {
          settle_mark_ms_ = now_ms | 1u;  // 0 means "not counting"
          settle_mark_seq_ = s.seq;
          settle_calm_ = 1;
        } else if (s.seq != settle_mark_seq_) {
          settle_mark_seq_ = s.seq;
          if (settle_calm_ < 255) ++settle_calm_;
        }
        if (settle_calm_ >= kStaleSamples && now_ms - settle_mark_ms_ >= kStaleHoldMs) {
          logf("Brew: scale zeroed after the baseline (reads %.1f g, baseline was "
               "%.1f g, %u ms after the flip) -> baseline 0\n",
               static_cast<double>(s.weight_g), static_cast<double>(start_g_),
               static_cast<unsigned>(timer_.elapsed_ms(now_ms)));
          start_g_ = 0.0f;
          rebased_ = true;  // this shot's result says nothing about drip lag
          stale_clear();
        }
      } else {
        stale_clear();
      }
      if (s.weight_g - start_g_ >= target_g_ - overshoot_g_) {
        set_drive(false);
        timer_.stop(now_ms);
        auto_stopped_ = true;
        end_shot(now_ms, now_ms);
      }
    }
  }
}

// People flip first and then put the cup down or tare, and lift the cup before
// the paddle is off. None of it is espresso: across a jump the shot's net weight
// stands still at what it was just before, and the baseline takes the
// difference until the scale is at rest again (baseline_set_ is false meanwhile,
// so the UI holds the plot). If the scale then reads as if nothing had happened
// — a cup lifted and put back, a bad reading — the old baseline stands and
// nothing is lost; otherwise what dripped in between is.
//
// The detector only keeps the samples here (and the flow rate the stop hint
// leads by); it classifies nothing, the paddle alone ends the shot.
bool BrewController::hold_net_across_jumps(uint32_t now_ms) {
  const ScaleSnapshot s = scale_.snapshot();
  // One look per scale update: a stalled stream must not read as a jump later.
  if (!s.connected || s.seq == stop_hint_seq_) return false;
  stop_hint_seq_ = s.seq;
  const float w = s.weight_g;
  if (detector_.has_sample()) {
    float ref_g;
    uint32_t ref_ms;
    if (baseline_set_) {
      detector_.sample_before(now_ms, kJumpWindowMs, &ref_g, &ref_ms);
      const float d = w - ref_g;
      const float limit = kJumpG + kJumpGps * static_cast<float>(now_ms - ref_ms) / 1000.0f;
      // A tare of any size: the reading snaps to zero. Espresso never falls, and
      // on its way up from below zero it does not cover this in the window.
      // The first reading after it may already hold a few drops.
      const bool zeroed = w > -kPreTaredG && w < kJumpRestG &&
                          (d < -kJumpRestG || d > limit - kJumpG + kPreTaredG);
      if (d > limit || d < -limit || zeroed || w - start_g_ < -kJumpRestG) {
        const float held = ref_g - start_g_;
        logf("Brew: weight jumped %+.1f g -> shot held at %.1f g\n",
             static_cast<double>(d), static_cast<double>(held));
        settle_mark_g_ = start_g_;
        settle_mark_ms_ = ref_ms;
        baseline_set_ = false;
        baseline_at_ms_ = now_ms + kJumpSettleMs;
        start_g_ = w - held;
        detector_.reset();  // the flow rate restarts on this side of the jump
      }
    } else {
      detector_.sample_before(now_ms, 0, &ref_g, &ref_ms);  // the last reading
      const float d = w - ref_g;
      start_g_ += d;
      if (d > kJumpRestG || d < -kJumpRestG) baseline_at_ms_ = now_ms + kJumpSettleMs;
      if (reached(now_ms, baseline_at_ms_)) {
        const float held = w - start_g_;
        const float net = w - settle_mark_g_;  // as if nothing had happened
        float flow_s = static_cast<float>(now_ms - settle_mark_ms_) / 1000.0f;
        if (flow_s > kJumpMaxFlowS) flow_s = kJumpMaxFlowS;
        // Resting near zero with a baseline that was not: a tare, whatever fits.
        const bool tared = (settle_mark_g_ > kJumpRestG || settle_mark_g_ < -kJumpRestG) &&
                           w > -kPreTaredG && w < kStaleZeroMaxG;
        if (!tared && net >= held - kJumpRestG &&
            net <= held + 1.0f + kJumpGps * flow_s) {
          start_g_ = settle_mark_g_;
        } else {
          hint_fired_ = false;  // drips were lost: the result teaches nothing
        }
        logf("Brew: scale at rest -> shot at %.1f g\n", static_cast<double>(w - start_g_));
        baseline_set_ = true;
        stale_clear();  // the drip test starts over
      }
      detector_.reset();
    }
  }
  detector_.sample(now_ms, w);
  return true;
}

// A wired Manual shot with the scale connected. The paddle says when it starts
// and ends; the weight only tells the person when to stop.
void BrewController::poll_manual_shot(uint32_t now_ms, bool fresh) {
  const ScaleSnapshot s = scale_.snapshot();
  if (!s.connected) {
    // Same grace as Auto shot for a radio blip. After it the shot is no longer
    // tracked, but the person is still timing it: the timer runs on until the
    // paddle goes off.
    if (blind_since_ms_ == 0) {
      blind_since_ms_ = now_ms;
    } else if (reached(now_ms, blind_since_ms_ + kBlindGraceMs)) {
      logf("Brew: manual shot lost the scale -> timer only\n");
      phase_ = ShotPhase::kIdle;
      stop_hint_ = false;
      hint_fired_ = false;
      blind_since_ms_ = 0;
    }
    return;
  }
  blind_since_ms_ = 0;
  if (timer_.elapsed_ms(now_ms) >= kManualTrackLimitMs) {
    // The paddle was left on. A shot in flight keeps the screen awake and the
    // scale up, so it cannot stay open; the line is the user's and stays.
    logf("Brew: manual shot open for %us -> tracking ended\n",
         static_cast<unsigned>(kManualTrackLimitMs / 1000u));
    hint_fired_ = false;  // nobody answered the hint: it teaches nothing
    if (s.weight_g - start_g_ >= kMinShotG) {
      timer_.stop(now_ms);
      end_shot(now_ms, now_ms);
    } else {
      phase_ = ShotPhase::kIdle;  // the timer runs on
      stop_hint_ = false;
    }
    return;
  }
  if (fresh && baseline_set_) vote_stop_hint(s);
}

void BrewController::poll_unwired(uint32_t now_ms) {
  // Pass-through relay (paddle hardware present, the "Wired paddle" setting
  // off): keep sensing and driving the line so the physical
  // paddle still runs the machine; only the SHOT PHASES come from the
  // detector instead of the edges. No timer, no tare, no auto-stop from
  // edges. An ON edge during review dismisses it (the machine must not be
  // blocked here — the wired path's swallow protects its armed automation,
  // which doesn't apply); the detector then re-arms from kIdle and catches
  // the new shot from the weight stream.
  if (paddle_.available()) {
    const int edge = sense_paddle_edge(now_ms);
    if (edge == 1) {
      // First ON edge of this boot with "Wired paddle" OFF: a real harness is
      // fitted and the user is not getting the timer, Auto shot or cleaning.
      // Tick once so the UI can point at the switch; the flip itself is
      // relayed below exactly as before (the hint never blocks the machine).
      if (!wired_paddle_ && !wired_hint_fired_) {
        wired_hint_fired_ = true;
        ++wired_hint_seq_;
        logf("Brew: paddle seen with Wired paddle OFF -> hint\n");
      }
      // A flip on a standby machine is its WAKE switch (no water moves) —
      // never refused, same as the wired path.
      const bool wake_only = standby_ && standby_();
      if (!wake_only && eff_mode() == ShotMode::kDetect &&
          !scale_.snapshot().connected) {
        // Shot detect is armed but blind: the pass-through would run a shot
        // the user thinks is being detected and reviewed. Refuse — the
        // machine stays off — and tick the counter so the UI says why.
        // Manual mode keeps the raw pass-through; OFF edges always relay,
        // so stopping is never blocked.
        ++scale_refuse_seq_;
        logf("Brew: shot refused (Shot detect needs the scale connected)\n");
      } else {
        if (phase_ == ShotPhase::kReview) phase_ = ShotPhase::kIdle;
        set_drive(true);
      }
    } else if (edge == 0) {
      set_drive(false);
    }
  }

  // No paddle edges for the shot machinery: the weight-stream detector
  // supplies start/stop and the shared phase machinery does the rest. The
  // detector only runs while it can matter — armed-and-idle (looking for a
  // start) or brewing (looking for the end); settle/review keep it reset so
  // drips can't re-trigger.
  const bool armed = phase_ == ShotPhase::kIdle && eff_mode() == ShotMode::kDetect;
  if (!armed && phase_ != ShotPhase::kBrewing) {
    detector_.reset();  // settle/review, or detection disarmed
    return;
  }
  const ScaleSnapshot s = scale_.snapshot();
  const ShotDetector::Status st = detector_.poll(now_ms, s.weight_g, s.connected);

  if (armed) {
    if (st.event == ShotDetector::Event::kStarted) {
      phase_ = ShotPhase::kBrewing;
      auto_stopped_ = false;
      blind_since_ms_ = 0;
      stop_hint_ = false;
      hint_fired_ = false;  // per-shot: only THIS shot's hint may teach
      stop_hint_over_ = 0;
      stop_hint_seq_ = s.seq;
      // Delta-based baseline — no tare, so it's confirmed instantly. (During
      // preinfusion nothing lands in the cup, so the flow-onset baseline is
      // also the lever-on baseline.)
      start_g_ = st.start_weight_g;
      baseline_set_ = true;
      // Retroactive on two counts: the detector's flow onset (the confirm
      // delay), plus the user's preinfusion lead-in back to lever-on. Honest
      // duration, and wired parity — a wired timer starts at paddle-on too.
      const uint32_t lead = static_cast<uint32_t>(detect_lead_in_s_) * 1000u;
      timer_.start(st.start_ms >= lead ? st.start_ms - lead : 0);
      logf("Brew: unwired shot detected (timer backdated %ums)\n",
           static_cast<unsigned>(now_ms - st.start_ms + lead));
    }
    return;
  }

  // --- kBrewing: stop-early hint + end detection.
  poll_stop_hint(s);
  if (st.event == ShotDetector::Event::kEnded) {
    timer_.stop(st.end_ms);  // the shot ended when flow ceased, not at confirm
    const float net = st.end_weight_g - start_g_;
    if (net >= kMinShotG) {
      logf("Brew: unwired shot ended (%.1fs, %.1fg)\n",
           static_cast<double>(timer_.elapsed_ms(now_ms)) / 1000.0,
           static_cast<double>(net));
      // Settle is timed from st.end_ms, when flow actually ceased — the
      // detector only confirms it ~kEndSustainMs later, and that wait has
      // already done part of the settling for us.
      end_shot(now_ms, st.end_ms);  // duration gate (kMinShotMs) applies in there
    } else {
      // A splash/bump, not espresso. Silent idle; the timer resets (not
      // stops) so the display doesn't advertise the discarded detection's
      // duration as a real shot time.
      logf("Brew: unwired detection under %.1fg -> discarded\n",
           static_cast<double>(net));
      discard_run();
    }
  } else if (st.event == ShotDetector::Event::kAborted) {
    discard_run();  // blackout/runaway — nothing honest to review
  }
}

// Stop-early hint: nobody cuts the line for this shot, so when the auto-stop
// math says "now" — target minus overshoot, led by the user's reaction time in
// grams of current flow — latch the flag; the UI turns it into the flashing
// "flip the paddle" signal. Latched so one shot signals exactly once. The
// threshold must hold for two CONSECUTIVE scale updates before latching — one
// glitched notify (or a cup nudge) would otherwise both fire the signal early
// and burn the shot's only chance at it.
void BrewController::poll_stop_hint(const ScaleSnapshot& s) {
  if (!s.connected || s.seq == stop_hint_seq_) return;
  stop_hint_seq_ = s.seq;
  vote_stop_hint(s);
}

void BrewController::vote_stop_hint(const ScaleSnapshot& s) {
  if (!stop_hint_) {
    const bool over = s.weight_g - start_g_ >=
                      target_g_ - hint_overshoot_g_ -
                          detector_.current_flow_gps() * kStopHintLeadS;
    stop_hint_over_ = over ? static_cast<uint8_t>(stop_hint_over_ + 1) : 0;
    if (stop_hint_over_ >= 2) {
      stop_hint_ = true;
      hint_fired_ = true;  // this stop is target-driven: it may teach
      logf("Brew: stop hint at %.1fg (flow %.1f g/s)\n",
           static_cast<double>(s.weight_g - start_g_),
           static_cast<double>(detector_.current_flow_gps()));
    }
  }
}

void BrewController::discard_run() {
  phase_ = ShotPhase::kIdle;
  timer_.reset();
  stop_hint_ = false;
}

// Has the drip tail stopped? Measures the weight change over consecutive
// kSettleWindowMs windows and calls it settled once kSettleCalmWindows of them
// come in under kSettleRateGps. Deliberately generous: the point is "the cup
// isn't meaningfully filling any more", not a perfectly flat reading, which on
// a 0.1g scale would mean waiting out quantization noise.
//
// Two guards keep it honest. The floor stops a momentary flat spot right at
// cutoff from freezing before the tail has even started, and the seq check
// requires the window to contain FRESH samples — a stalled BLE stream also
// holds the weight perfectly still, and freezing on that would grade the
// overshoot learner against a stale reading.
bool BrewController::settled(uint32_t now_ms, const ScaleSnapshot& s) {
  if (settle_mark_ms_ == 0) {  // open the first window
    settle_mark_ms_ = now_ms;
    settle_mark_g_ = s.weight_g;
    settle_mark_seq_ = s.seq;
    return false;
  }
  if (now_ms - settle_mark_ms_ < kSettleWindowMs) return false;

  const float d = s.weight_g - settle_mark_g_;
  const float span_s = static_cast<float>(now_ms - settle_mark_ms_) / 1000.0f;
  const float rate = (d < 0.0f ? -d : d) / span_s;
  const bool fresh = s.seq != settle_mark_seq_;
  if (fresh && rate < kSettleRateGps) {
    if (settle_calm_ < 255) ++settle_calm_;
  } else {
    settle_calm_ = 0;
  }
  settle_mark_ms_ = now_ms;
  settle_mark_g_ = s.weight_g;
  settle_mark_seq_ = s.seq;
  return settle_calm_ >= kSettleCalmWindows && reached(now_ms, settle_floor_ms_);
}

// Absorb a fraction of the error, clamp, and persist only on a move worth
// storing. Converged, the estimate jitters by hundredths of a gram every shot;
// writing each of those to NVS would record a change finer than the scale can
// resolve. The dead-band is measured against what is actually on flash, so a
// slow one-way drift still gets saved once it adds up.
void BrewController::learn_overshoot(float& est, float& saved, float err,
                                     const std::function<void(float)>& persist) {
  float next = est + kOvershootLearnRate * err;
  if (next < 0.0f) next = 0.0f;
  if (next > kOvershootMaxG) next = kOvershootMaxG;
  est = next;
  const float moved = next > saved ? next - saved : saved - next;
  if (persist && moved >= kOvershootPersistEpsG) {
    saved = next;
    persist(next);
  }
}

void BrewController::reset_learning() {
  logf("Brew: learned overshoot reset (relay %.1f g, hint %.1f g -> %.1f g)\n",
       static_cast<double>(overshoot_g_), static_cast<double>(hint_overshoot_g_),
       static_cast<double>(kOvershootDefaultG));
  overshoot_g_ = overshoot_saved_ = kOvershootDefaultG;
  hint_overshoot_g_ = hint_overshoot_saved_ = kOvershootDefaultG;
  if (persist_overshoot_) persist_overshoot_(kOvershootDefaultG);
  if (persist_hint_overshoot_) persist_hint_overshoot_(kOvershootDefaultG);
}

void BrewController::end_shot(uint32_t now_ms, uint32_t end_ms) {
  stop_hint_ = false;  // the shot is over; the signal must not outlive it
  // Universal flush gate: a run this short — manual paddle cut, auto-stop, or
  // detector-ended alike — is the user flushing/rinsing, not pulling a shot.
  // No settle, no review, no overshoot learning; the timer resets so the
  // discarded run's time doesn't display as a real shot's.
  const uint32_t dur = timer_.elapsed_ms(now_ms);
  if (dur < kMinShotMs) {
    logf("Brew: %.1fs run under the shot minimum -> discarded (flush?)\n",
         static_cast<double>(dur) / 1000.0);
    discard_run();
    return;
  }
  phase_ = ShotPhase::kSettling;
  settle_until_ms_ = end_ms + kSettleMs;      // ceiling, from the REAL end
  settle_floor_ms_ = end_ms + kSettleFloorMs;
  settle_mark_ms_ = 0;  // 0 = the rate window opens on the next poll
  settle_calm_ = 0;
}

BrewSnapshot BrewController::snapshot() const {
  return BrewSnapshot{
      .paddle_hw = paddle_.available(),
      .wired_setting = wired_paddle_,
      .paddle_wired = relay(),
      .paddle_pressed = paddle_on_,
      .brewing = driving_,
      .cleaning = clean_ != CleanMode::kOff,
      .phase = phase_,
      .mode = eff_mode(),
      .shot_ms = timer_.elapsed_ms(last_now_ms_),
      .baseline_set = baseline_set_,
      .start_weight_g = start_g_,
      .target_weight_g = target_g_,
      .overshoot_g = overshoot_g_,
      .hint_overshoot_g = hint_overshoot_g_,
      .review_hold_s = review_hold_s_,
      .detect_lead_in_s = detect_lead_in_s_,
      .review_reject_seq = review_reject_seq_,
      .scale_refuse_seq = scale_refuse_seq_,
      .stop_hint = stop_hint_,
      .flush_s = flush_s_,
      .flush_delay_s = flush_delay_s_,
      .relay = relay(),
      .clean_ready = can_clean(),
      .flush_running = clean_ == CleanMode::kManual ||
                       flush_state_ == FlushState::kRunning,
      .backflush_active = clean_ == CleanMode::kBackflush,
      .backflush_on = bf_on_,
      .backflush_cycle = clean_ == CleanMode::kBackflush ? bf_cycle_ : 0,
      .backflush_phase_ms =
          (clean_ == CleanMode::kBackflush &&
           static_cast<int32_t>(clean_until_ms_ - last_now_ms_) > 0)
              ? clean_until_ms_ - last_now_ms_
              : 0,
      .backflush_done = bf_done_,
      .wired_hint_seq = wired_hint_seq_,
      .scale_known = scale_known(),
      .paddle_tripped = tripped_,
      .paddle_trip_seq = trip_seq_,
      .paddle_wiring_choice = paddle_.wiring_selectable(),
      .paddle_wiring = paddle_.wiring(),
  };
}

void BrewController::set_target_weight_g(float grams) {
  target_g_ = grams;
  if (persist_target_) persist_target_(grams);
}

void BrewController::set_shot_mode(ShotMode mode) {
  if (mode == mode_) return;
  mode_ = mode;
  if (persist_mode_) persist_mode_(static_cast<int>(mode));
  // Any mode switch during an in-flight shot cancels to idle: the old mode's
  // half-shot state and held drive line don't translate, and a running timer must
  // never linger past the switch (e.g. an armed shot left ticking forever). This
  // covers both path changes (edge<->detector) and within-path flips.
  if (timer_.running() || phase_ != ShotPhase::kIdle || driving_) cancel_shot();
  logf("Brew: shot mode %d\n", static_cast<int>(mode));
}

void BrewController::dismiss_review() {
  if (phase_ == ShotPhase::kReview) phase_ = ShotPhase::kIdle;
}

void BrewController::set_review_hold_s(int seconds) {
  if (seconds < 5) seconds = 5;
  if (seconds > 120) seconds = 120;
  review_hold_s_ = seconds;
  if (persist_review_) persist_review_(seconds);
}

void BrewController::set_detect_lead_in_s(int seconds) {
  if (seconds < 0) seconds = 0;
  if (seconds > 10) seconds = 10;
  if (seconds == detect_lead_in_s_) return;
  detect_lead_in_s_ = seconds;
  if (persist_lead_in_) persist_lead_in_(seconds);
  logf("Brew: detect lead-in %ds\n", seconds);
}

void BrewController::set_flush_s(int seconds) {
  if (seconds < 0) seconds = 0;
  // Headroom over the UI's longest choice (15 s): this duration also drives
  // the manual flush and the backflush pulses, which need to outlast a
  // machine's preinfusion.
  if (seconds > 30) seconds = 30;
  if (seconds == flush_s_) return;
  flush_s_ = seconds;
  if (persist_flush_) persist_flush_(seconds);
  if (seconds == 0) cancel_flush();  // includes stopping an in-flight run
  logf("Brew: auto-flush %ds\n", seconds);
}

void BrewController::set_flush_delay_s(int seconds) {
  if (seconds < 1) seconds = 1;
  if (seconds > 60) seconds = 60;
  if (seconds == flush_delay_s_) return;
  flush_delay_s_ = seconds;
  if (persist_flush_delay_) persist_flush_delay_(seconds);
  logf("Brew: auto-flush delay %ds\n", seconds);
}

void BrewController::cancel_shot() {
  end_clean();     // a cleaning cycle holds the line too (and outranks a shot)
  cancel_flush();  // before driving_: a running flush holds the line too
  if (driving_) {
    set_drive(false);
  }
  detector_.reset();
  timer_.reset();  // a cancelled half-shot's time must not display as a real one
  phase_ = ShotPhase::kIdle;
  stop_hint_ = false;
  hint_fired_ = false;  // a cancelled shot teaches nothing
}

void BrewController::set_drive(bool closed) {
  if (closed && tripped_) return;  // the breaker holds the line open, whoever asks
  paddle_.drive(closed);
  driving_ = closed;
}

void BrewController::breaker_note(uint8_t& count, uint32_t& win_ms, uint32_t now_ms,
                                  uint8_t trip_at, const char* what) {
  if (win_ms == 0 || reached(now_ms, win_ms + kBreakerWindowMs)) {
    win_ms = now_ms;  // a fresh fixed window (lenient at the boundary, on purpose)
    count = 0;
  }
  if (count < 255) ++count;
  if (!tripped_ && count >= trip_at) trip_breaker(what);
}

void BrewController::trip_breaker(const char* what) {
  tripped_ = true;
  ++trip_seq_;
  logf("Brew: PADDLE BREAKER TRIPPED (%s: %u rejected / %u short pulses in the window) "
       "-> drive opened, paddle released\n",
       what, static_cast<unsigned>(reject_count_), static_cast<unsigned>(short_count_));
  cancel_shot();  // ends a cleaning cycle, a flush or a shot; opens the line
  paddle_.own(false);  // a Link hands the paddle back to the machine in copper
}

void BrewController::reset_paddle_breaker() {
  if (!tripped_) return;
  tripped_ = false;
  reject_count_ = short_count_ = 0;
  reject_win_ms_ = short_win_ms_ = 0;
  last_edge_ms_ = 0;
  paddle_.own(true);
  logf("Brew: paddle breaker reset by the user\n");
}

void BrewController::set_paddle_wiring(PaddleWiring w) {
  if (w == paddle_.wiring()) return;
  cancel_shot();  // the pins behind the line are about to change
  paddle_.set_wiring(w);
  if (persist_wiring_) persist_wiring_(static_cast<int>(w));
  logf("Brew: paddle wiring %d\n", static_cast<int>(w));
}

void BrewController::set_wired_paddle(bool on) {
  if (on == wired_paddle_) return;
  wired_paddle_ = on;
  if (persist_wired_) persist_wired_(on);
  // Wiring the paddle is what Auto shot was waiting for: Shot detect (the
  // default) moves to it. A Manual the user chose stays. Only on this flip —
  // a unit already wired with kDetect stored runs as Manual (eff_mode).
  if (on && relay() && mode_ == ShotMode::kDetect) {
    mode_ = ShotMode::kAuto;
    if (persist_mode_) persist_mode_(static_cast<int>(mode_));
    logf("Brew: Shot detect -> Auto shot (paddle wired)\n");
  }
  // A mode flip mid-anything cancels to idle: the two modes' in-flight state
  // (tare baselines vs detector candidates, frozen reviews) doesn't translate.
  // driving_ matters independently of phase — a MANUAL wired shot (and the
  // blind-abort path) holds the line closed while phase sits at kIdle, and
  // poll_unwired would never open it again.
  if (phase_ != ShotPhase::kIdle || driving_) cancel_shot();
  logf("Brew: wired paddle %s\n", on ? "ON" : "OFF");
}

}  // namespace core
