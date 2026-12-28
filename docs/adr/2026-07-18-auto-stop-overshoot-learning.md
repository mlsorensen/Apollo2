# Auto-stop fires at target minus a learned overshoot, taught only by target-triggered stops

- **Status:** Open (the rules stand; what left the 2026-11-29 shot with a stale baseline is unproven, a tare landing after the deadline being the suspect)
- **Area:** radio
- **First decided:** 2026-07-18 · **Last changed:** 2026-12-27
- **Boards:** all with a paddle drive (the hint variant on every board)

## Context

The Micra exposes no brew start/stop over BLE, so brew-by-weight means
Apollo drives the paddle line itself and cuts it on weight. The cup keeps
filling after the cut (drip tail plus relay and scale latency), so the stop
must come early by an amount that depends on grind, basket and flow. The
pattern is inherited from an earlier relay controller: trigger at target
minus overshoot, adapt the overshoot from each shot's settled weight.

## Decision

`core::BrewController`:

- Auto-stop when `weight - start >= target - overshoot_g_`; the relay stop
  has [no flow term](#alternatives-and-dead-ends).
- `start` is the baseline: the reading at the flip when the scale is already
  zeroed, otherwise a tare is sent and the baseline is taken when the reading
  snaps to zero or at a 2.5 s deadline, whichever is first ([why
  2.5 s](#ev-late-tare)). A tare that never lands leaves the cup's weight as
  the baseline, and the stop still comes at the target.
- **A stale baseline is replaced by the scale's own zero**: when the shot's
  total sits 2 g or more below zero while the scale reads between -0.5 and
  5 g, on three or more fresh readings spanning 500 ms, `start` becomes 0
  and that shot teaches nothing. With the baseline inside the zero band the
  two tests exclude each other, so the rule cannot act on a healthy shot
  ([the shot that showed the hole](#ev-late-tare), [what was tried
  first](#alternatives-and-dead-ends)).
- **An Auto shot is ended at 60 s** (`kAutoShotLimitMs`): the line opens and
  the shot goes through settle and review like a paddle cut, teaching
  nothing. The machine ends a brew by itself before then, so a shot still
  open has missed its stop. Manual shots have no limit.
- Every shot logs its baseline (`Brew: tare sent`, `Brew: baseline N g
  (tare landed | deadline, tare not seen, N ms after the flip)`, `Brew:
  scale zeroed mid-shot`), so a missed stop can be read from the ring.
- At the settle freeze, `learn_overshoot` absorbs half of `err = settled -
  target`, clamps to 0 to 8 g and persists past a 0.05 g dead-band
  ([constants](#constants), [why not every
  shot](#alternatives-and-dead-ends)).
- Only TARGET-TRIGGERED stops teach: the relay cut (`auto_stopped_`) teaches
  `overshoot_g_`; a shot without auto-stop (Detect, or wired Manual) where
  the stop HINT fired teaches a separate `hint_overshoot_g_`, which also contains the user's reaction time
  ([why two](#alternatives-and-dead-ends)). A shot the user simply chose to
  stop teaches nothing in any mode.
- The settle ENDS when the drips stop, not on a fixed timer, and requires
  fresh samples so a stalled stream cannot read as "settled" ([why not a
  fixed 3 s](#alternatives-and-dead-ends), [why two calm windows](#ev-calm)).
- The learner runs at the freeze, independent of History. Deleting a shot
  from History does not undo what it taught.
- **The learned value is visible and resettable** (issue #7): Shot settings
  shows "Learned drip N g" on the Target row (the relay's overshoot in Auto,
  the hint's otherwise, i.e. whichever the effective mode stops on) with a
  Reset behind a confirm. `IBrewController::reset_learning()` puts BOTH
  estimates back to `kOvershootDefaultG` through the existing persisters:
  values only, no new NVS key. It sits on the Target row, not a row of its
  own, because the page already scrolls at 800x480.

## Consequences

- Fail-open rule from the original design: if the scale drops mid-shot the
  line is never stranded (a 4 s blind grace, then the shot ends).
- The starting paddle flip still closes the line at once; it does not wait
  for the tare. Whether to wait is open until the baseline log lines have
  shown real tare delays ([open question](#ev-late-tare)).
- Known wrong outcome, fail-safe: tare lost, the cup lifted for more than
  half a second and put back. The lift reads as a zeroing, and the shot
  stops when the cup returns, without teaching.
- After the rule fires the readout, review and saved weight are right, but
  the graph and the saved trace keep the cup-weight plateau and the cliff
  to zero. Clearing them needs a signal to the UI; not built.
- What dripped before a late zero is not counted (the scale zeroed it away),
  so that shot runs heavy by that much.
- The evidence count reuses the settle test's three counters; brewing and
  settling are exclusive phases and `end_shot()` re-arms them. The rule's
  own state is one flag.
- Half the error per shot means a drip tail that moves by a few grams takes
  three or four shots to chase ([short shots after a bean
  change](#ev-bean-change)); Reset is the way out, and the row shows when
  it is worth taking.
- The sim's fake controller reports 2.6 g so the manual's screenshot shows
  a learned value rather than the default.

---

## Details

### Design detail

<a id="constants"></a>

| Constant | Value |
|---|---|
| Default overshoot (NVS `ovshoot`), hint overshoot (NVS `hintovs`) | 2.0 g each |
| Learn rate (`kOvershootLearnRate`) | 0.5 of the error per shot |
| Clamp (`kOvershootMaxG`) | 0 to 8 g |
| NVS dead-band (`kOvershootPersistEpsG`) | 0.05 g, measured against what is on flash |
| Settle: ceiling / floor / window / calm windows / rate | 3 s / 1 s / 500 ms / 2 / 0.2 g/s |
| Minimum shot before settle or learning (`kMinShotMs`) | 8 s |
| Stop hint lead (`kStopHintLeadS`) | 0.25 s of current flow |
| Baseline deadline after a tare (`kBaselineDelayMs`) / zero band (`kPreTaredG`) | 2.5 s (1.2 s until 2026-11-29) / ±0.5 g |
| Stale baseline: total below / scale reads under / evidence (`kStaleNetG`, `kStaleZeroMaxG`, `kStaleSamples`, `kStaleHoldMs`) | -2 g / 5 g / 3 fresh readings over 500 ms |
| Auto shot time limit (`kAutoShotLimitMs`) | 60 s |

`err = settled - target` is positive when the shot overshot. The settle
ends on the drips stopping because the weight at its end is what the
learner grades against; a shot blown past the target but stopped by hand
still teaches nothing.

### Evidence

<a id="ev-bean-change"></a>
Observed 2026-11-03/04: after a bean change slowed shots from ~35 s to
~42 s, a 52 g target landed 48.9, 47.1 and 49.7 g. A learner tracking tail
variance shows up as short shots while it chases.

<a id="ev-late-tare"></a>
2026-11-29, bench X 8" with a partner Umbra as the espresso scale, cup set
down un-tared: the ring shows `paddle ON edge (phase 0)`, `shot timer
started`, then no stop; the weight on Home passed the 52 g target, the
machine's own limit ended the brew, and the shot stayed open for 444 s
until the paddle was flipped back (`paddle OFF edge (phase 1)`, saved as
-361.5 g: the scale's zero had been taken with the cup on). The auto-flush
could not arm while the phase was still brewing. What that proves: Auto
was armed, the scale stayed connected, and the stop test never fired, so
the baseline was far above zero. What it does NOT prove: that the tare
landed after the 1.2 s deadline, or why; nothing logged the baseline then
and the saved trace keeps only the last 600 samples. The log lines above
exist to settle it at the next occurrence. A partner Umbra gets its tare
once (one command slot), a directly connected scale twice.

One mechanism is in the code, not yet reproduced on the bench: the Acaia
driver holds any step into the -0.5 to -20 g band for up to 1000 ms (the
auto-zero excursion hold), so a tare that lands slightly negative keeps the
published weight at the cup's for another second, and with the command's
own latency that raced the 1.2 s deadline. It is why the deadline is now
2.5 s. A partner Umbra's weights do not pass through that driver, so it
does not explain the 2026-11-29 shot.

<a id="ev-calm"></a>
0.2 g/s over a 500 ms window is 0.1 g, one LSB on a 0.1 g scale, so a
single calm window is noise-dominated; two consecutive ones make the test
mean "settled".

### Alternatives and dead ends

- A flow term in the auto-stop itself (as the hint has): we confirmed
  the relay stop is target minus the learned offset only.
- One shared overshoot for relay and hint: the two fought each other on a
  wired rig running Detect.
- Writing the estimate to NVS every shot: converged, it jitters by
  hundredths of a gram, finer than the scale resolves.
- Carrying a one-sample drop that lands at zero (built first, 2026-11-29,
  removed after review the same day): one glitched zero reading on a
  healthy shot moved the baseline and stopped the shot early, a lifted and
  replaced cup did the same, both taught the learner, and a zero arriving
  in two steps was missed.
- Any sudden drop, without the landing test: a knocked cup dips and comes
  back, and the rebound would count as espresso.
- Keeping the baseline unset until the zero is seen: turns every lost tare,
  which stops correctly today, into a shot that runs to the time limit.
- Waiting for the tare before closing the line: not rejected, deferred. It
  still needs a timeout branch, and the delay to design it around is
  unmeasured.
- A fixed 3 s settle: too short learns from a still-filling cup, too long
  waits on a scale that stopped moving.

### History

- 2026-07-18: brew-by-weight shipped on the 4.3C, 50 %/shot, 0 to 8 g clamp (59999de).
- 2026-07-21: 8 s minimum-shot gate made universal (6e6319d).
- 2026-07-27: drip-stop settle, separate hint overshoot, NVS dead-band (0d099bd).
- 2026-11-04: short shots after a bean change observed; issue #7 opened (target v1.4.0).
- 2026-11-07: "Learned drip" readout + Reset on the Target row (issue #7, feat/v1.4 for v1.4.0).
- 2026-11-29: a shot ran past its target to the machine's limit; baseline log lines, a mid-shot tare carry and the 60 s Auto limit added (feat/v1.4 for v1.4.0). The carry was replaced the same day by the stale-baseline rule and the deadline went from 1.2 s to 2.5 s. What made that shot's baseline stale is unproven.
- 2026-12-27: wired Manual shots are tracked and teach the hint overshoot like Detect shots (issue #20).

### Sources

- Commits 59999de, 6e6319d, 0d099bd; issue #7.
- `include/core/brew.h` (`kOvershootDefaultG`, `reset_learning`),
  `include/core/brew_controller.h`, `src/core/brew_controller.cpp`,
  `src/platform_esp32/config.cpp`; `tools/paddle_breaker_test.cpp`
  (`make test-paddle`); `src/ui/app.cpp` (`sync_learned_drip`,
  `open_reset_learning_modal`); MANUAL.md "Shot settings".
