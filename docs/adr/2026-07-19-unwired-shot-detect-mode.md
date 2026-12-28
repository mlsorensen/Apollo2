# Shot detect (unwired) mode: the weight stream drives the shot state machine

- **Status:** Open (shipped and in daily use; the detector thresholds are untuned guesses, there is no UI escape from a false detection mid-shot, and the manual stopwatch was never built)
- **Area:** radio
- **First decided:** 2026-07-19 · **Last changed:** 2026-12-27
- **Boards:** all

## Context

Brew-by-weight drives `core::BrewController` from paddle edges and needs
the paddle harness. Users without it still want the shot review: timer,
frozen weight, the shot-aligned graph. The Micra exposes no shot state over
local BLE ([what the read characteristic answers](#dd-micra)), so the only
shot signal on an unwired rig is the scale.

## Decision

- A pure-core `ShotDetector` fed from the scale snapshot drives the SAME
  phases (Idle -> Brewing -> Settling -> Review); the phase-keyed freeze,
  review hold and Reset work unchanged. `ShotTimer.start(t)` takes a
  retroactive stamp, so the duration is honest despite the late confirm.
- **Detection is only for a rig without a paddle signal** (issue #20). With
  the paddle wired the paddle says when a shot starts and ends, a connected
  scale makes it a tracked shot, and the mode only decides who stops it. So
  `core::ShotMode` (NVS `shotmd`) offers Auto / Manual wired and Detect /
  Manual unwired.
- The stored mode is read, never rewritten, to fit the rig (`eff_mode()`):
  Auto without the relay runs as Detect, Detect with it runs as Manual (in
  both the person still stops the shot), and no scale paired means Manual
  whatever is stored. The one write: turning Wired paddle ON moves a stored
  Detect to Auto, with a toast. A Manual the user chose stays.
- A wired Manual shot runs the same phases from the paddle edges, with no
  tare, nothing refused and nothing swallowed ([how](#dd-manual)).
- The detector confirms a candidate after a 5 s sustain with 2 g net gain;
  the 8 s minimum-shot gate applies in every mode ([constants](#constants),
  [first bench pass](#evidence)).
- Mid-shot handoff: at confirm the always-on sample ring becomes the LIVE
  shot plot, so graph, net weight and timer show the whole shot at
  detection; "Detect lead-in" (NVS `leadin`) puts t=0 at lever-on, matching
  wired ([how](#dd-handoff)).
- Stop-early hint: the Home pill strobes as the shot nears target minus the
  hint overshoot ([how](#dd-hint)). The relay auto-stop itself uses NO flow
  term.
- No manual start button when a scale is present (a product decision):
  detector only, plus Reset. Auto shot without a scale is refused with a
  toast; Manual mode is the way out ([the override that was
  dropped](#alternatives-and-dead-ends)).

## Consequences

- The hint's overshoot is learned separately from the relay's (see the
  overshoot record); a detected shot the user simply stopped teaches nothing.
- "Connected" means a weight has arrived, so the detector never arms on a
  link without a stream ([history](#history)).
- Open: the shot button is disabled while a shot is active, so a false
  positive can only be ended by a Settings flip or by waiting; the detector
  constants and `kStopHintLeadS` are HW-tuning guesses; [a look-back
  reclassifier](#alternatives-and-dead-ends) is deferred.

---

## Details

### Design detail

<a id="dd-micra"></a>
The Micra's read characteristic answers machineMode, boilers, tankStatus
and the like, with no notifications; nothing in it says a shot is running.

<a id="constants"></a>

| Constant | Value |
|---|---|
| Idle -> Candidate (`kStartFlowGps`) | 0.4 g/s |
| Candidate dies below (`kKeepFlowGps`) | 0.3 g/s |
| Confirm delay (`kSustainMs`) / net gain (`kConfirmNetG`) | 5 s / 2 g |
| Single-sample step = cup placed (`kStepAbortG`) | 5 g |
| End below (`kEndFlowGps`) for (`kEndSustainMs`) | 0.2 g/s / 2 s |
| Cup pulled (`kPullNegG`) | -5 g |
| Tolerated blackout / runaway cap | 4 s / 120 s |
| Minimum shot, all modes (`kMinShotMs`) | 8 s |
| Minimum gain, Detect and wired Manual (`kMinShotG`) | 5 g |
| Detect lead-in (user, NVS `leadin`) | 0 to 10 s, default 3 |

<a id="dd-handoff"></a>
At confirm the always-on sample ring is handed to the LIVE shot plot in
place, trimmed and rebased to the backdated start, so the graph, net weight
and timer snap to the whole shot at detection instead of at review. The
lead-in adds the preinfusion time to the retroactive start.

<a id="dd-hint"></a>
The hint fires when the running shot reaches target minus the hint
overshoot minus 0.25 s of current flow (`kStopHintLeadS`); the Home pill
strobes at ~5 Hz for 3 s with one click up front so it registers in
peripheral vision.

<a id="dd-manual"></a>
A wired Manual shot takes its baseline from the weight at the flip. People
also flip first and then place the cup or tare, and lift the cup before the
paddle is off. So a jump is never espresso (`hold_net_across_jumps`,
`kJump*`): a cup-sized change over the last 0.4 s (more than 15 g plus 5 g/s,
either way), or a tare of any size (a snap to zero from more than 2 g away, or a
net weight below -2 g), holds the shot at its weight
from before and
moves the baseline instead, until 600 ms pass without a 2 g step. If the scale
then reads as if nothing had happened (a cup lifted and put back) the
old baseline stands and nothing is lost; otherwise what dripped in between is,
and the shot teaches nothing. `baseline_set` is false meanwhile, so the UI
holds the plot. The rule runs through the drip tail, where it may delay the
freeze by 2 s at most. Because the shot follows a tare, Home's Tare button
stays live in it.

The detector runs under a Manual shot only for its samples and flow rate; the
paddle alone ends the shot. A run under 8 s is discarded; a longer one that
gained under 5 g is not tracked but keeps its time (a cup beside the scale).
An ON edge in review starts the next shot; one inside the drip tail runs the
machine, leaves the finished shot's time alone and keeps the auto-flush from
arming. A scale lost for more than 4 s ends the tracking and the timer runs on
to the paddle. A paddle still on at 120 s ends the tracking too
(`kManualTrackLimitMs`): a shot in flight keeps the screen awake and the scale
up. With no scale at the flip there is only the timer, as before.

Tried first: one baseline correction at the detector's first confirm. It
missed a cup landing with the first drops, a shot stopped before the confirm,
and the cup lifted before the paddle. Then judging one reading against the
last with a lower limit for falls: a light touch counted on the way up and
not on the way down, and the first light reading of a landing cup stayed in.
So smaller changes are not judged at all: a touch takes back on release what
it added. Known limit: a cup lighter than 15 g put down after the flip and not
tared counts as espresso, and a touch released onto a scale reading zero looks
like a tare, so what it added stays. The reverse too: a pre-tared cup tared
again with under 3 g in it loses those.

### Evidence

- The wired Manual shot, the mode rules and the discard gates are host-tested
  (`make test-paddle`); not yet confirmed on a machine.
- Jump rule, 20,000 simulated Manual shots with random cups, tares and lifts
  (2026-12-27, a throwaway host program, not a scale): no shot lost; with only
  cup placing and taring the error was within 0.1 g for most and 2.7 to 3.1 g
  low at the 5th percentile (a cup moved or tared while espresso ran); with the cup lifted
  early, 0.8 g low at the median. Pressing on the scale mid-shot with up to 60 g
  could cost more (6 g at the 5th percentile, 25 g at worst).
- Built 2026-07-21 on the 4.3C; the first test surfaced a hidden shot
  button, scan starvation while the Micra was Connecting, per-pulse beeps
  (dropped for one click), and a stuck warn fill after a flash cancel; all
  fixed the same day. The sustain was set at 5 s (not 2.5) and the 8 s
  minimum-shot gate made universal in that pass (6e6319d).
- We test unwired on the wired 4.3C by toggling the setting; the
  pass-through still relays the physical paddle (8f0df4f).

### Alternatives and dead ends

- Probing the Micra's read characteristic with speculative setting names
  for a live shot state: proposed 2026-07-19, never run.
- A ~30 s retrospective look-back reclassifier: deferred as later tuning;
  the always-on ring exists to enable it.
- Auto shot without a scale: refused with a toast (4110485). A "Start
  anyway" override was considered and dropped on 2026-10-01 in favour of
  Manual mode as the way out (see the paddle-override record).

### History

- 2026-07-19: designed, the day after paddle-driven brew-by-weight shipped (2026-07-18).
- 2026-07-21: built: detector, wired-paddle toggle, shot-aligned review, stop hint (11046d5); 5 s sustain + 8 s gate (6e6319d); shot-fitted review window (830190c).
- 2026-07-22: pass-through in unwired mode (8f0df4f); merged (1fc9c6b), shipped in v0.4.0 (2026-07-26).
- 2026-07-24: tri-state shot mode `core::ShotMode`, NVS `shotmd` (ded5d27).
- 2026-08-09: live handoff at detection, Detect lead-in, no-scale refusal (4110485), v0.6.0.
- 2026-10-01: no saved scale = Manual (74eef72).
- 2026-10-17: connected = a weight has arrived, for every scale (95f792f).
- 2026-12-27: wired rigs lose Detect and gain tracked Manual shots; Wired paddle ON moves Detect to Auto (issue #20). Until then a wired rig could run the detector, and Manual was a timer only.

### Sources

- Commits 11046d5, 6e6319d, 830190c, 8f0df4f, 1fc9c6b, ded5d27, 4110485, 74eef72, 95f792f; tags v0.4.0, v0.6.0.
- `include/core/shot_detector.h`, `src/core/shot_detector.cpp`, `include/core/brew_controller.h`, `src/core/brew_controller.cpp`.
- Paddle-side rules: `2026-08-24-paddle-override-without-scale.md`.
