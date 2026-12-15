# Umbra battery: estimate the level once the scale's gauge freezes on sleep

- **Status:** Open (built and shipping in the 1.3.0 betas; blob format frozen; the frozen-vs-last-live check at a sleep below 100 % and the first full calibration run are still outstanding)
- **Area:** radio
- **First decided:** 2026-10-30 · **Last changed:** 2026-12-15
- **Boards:** all (Umbra in partner mode only)

## Context

Once an Umbra has slept, its reported battery percent stops updating until
the scale restarts (power cycle, or plugging or unplugging the charger).
Every client sees the same stale value, so it is the scale's own gauge, and
the pack then dies "suddenly" at an unchanged reading. Partner mode sends
the Umbra to sleep with Apollo's screensaver and its button sits in the drip
tray, so a manual power cycle is not a practical workaround. Reported to
the vendor ([issue](#sources)).

## Decision

`core::ScaleBatteryEstimate`, Umbra-only, gated on partner mode (only a
partner Umbra sleeps; other scales may report inaccurate levels but never
stale ones):

- Two states only. LIVE: show the reported value as-is, charging or not.
  STALE: from the moment Apollo sends the sleep frame until a reading
  DIFFERS from the stored last-live value (a frozen gauge cannot change).
  The sleep timer is never consulted ([why not the timer or charging
  detection](#alternatives-and-dead-ends)).
- Estimate while stale = last-live % minus drain rate x days stale, floored
  at 0, fed to the normal low-battery warning and marked `~`.
- Drain rate is a user setting on the Umbra's Device settings page, with an
  optional user-armed calibration that measures the next stale period (or
  the current one, when armed while already stale) up to the scale's next
  restart and offers the result; a reading under 48 h or under 10 % of drop
  leaves the run on and asks the user (keep going, use the figure so far,
  start over, cancel), and
  a run whose ending reading could not be timed for want of a clock is
  reported as incomplete, never guessed at
  ([how](#dd-calibration), [why not
  auto-learned](#alternatives-and-dead-ends)).
- Time counts only after a real NTP sync this boot (the schedule's gate); no
  trusted clock = never goes stale.
- Persisted only at live/stale transitions and session ends, never per
  reading ([a live gauge flickers +-1](#evidence)), through `persist_for`
  under the roles lock ([constants and blob](#constants)).

## Consequences

- The blob format is FROZEN: a live calibration run depends on it
  ([the armed run](#evidence)).
- The sleep note is set BEFORE the sleep frame goes out, because the Umbra
  may drop the link on receipt and the disconnect callback must find it.
- Open: the +-1 frozen-vs-last-live check at a sleep below 100 %; an Apollo
  reboot while the Umbra is connected and awake may let it sleep unmarked
  (unproven); the first complete calibration result.

---

## Details

### Design detail

<a id="dd-calibration"></a>
Calibration: arm, use the scale, restart it the next day or later (its button,
or the charger: both restart it). The run starts at the last-live % when the
scale goes stale and ends on the first reading that differs from it. Armed
while the gauge is already stale, the run starts on the spot from that stale
period's own stamp and frozen value ([why](#ev-armed-stale)). That
reading is the measurement when it is below the start (drop = start minus
reading, over the time from going stale to the reading); two or more
ABOVE the start the scale came back charged and the pack is taken to have
died when last seen, the original "use until empty" arithmetic.

A changed reading does not by itself end a run
([why](#ev-short-not-ended)):

- One point either side of the start is gauge flicker and is ignored
  outright: nothing ends, nothing is asked, the gauge stays as it was.
- A reading under the guard rails (span under 48 h or drop under 10 %) is
  held for the session's readout and the run stays on, counting from its
  original stale stamp. The user is shown the figures so far and asked, once
  per session: Keep going, Use it (store the rate those figures give,
  `calibration_rate_from`, and end the run), Start over (re-arm: the level
  in hand goes live and a new run starts at the next sleep) or Cancel run. In the blob the question is the too-short result
  with `cal_running` still set (handed out as `kCalibrationShortAsk`), so
  the layout is unchanged and an older build shows its plain "incomplete".
- The first reading past both guard rails is the measurement.
- A scale that comes back charged ends the run, because what the pack does
  next is another discharge, and its figure is offered whatever the span.
  Only one charged before it was seen again at all (no span) has no figure;
  that card offers Start over.
- A scale seen charging (two or more above a level already weighed in the
  same session) ends the run on that level: a real measurement, not the
  ran-flat guess.
- Start over from the card needs what Start needs (clock, sleep not Off) and
  the scale connected, so there is a level to start from; otherwise the run
  is kept and a toast says so. A card answered after its run has ended
  touches nothing: the finished result is offered next.

A run may not start above 95 % (`kCalibrationMaxStartPct`): a recharge is
recognised by reading two or more above the start, so a run started near
full would come back from flat-and-recharged reading the same as it started,
which is also what a stuck gauge reads, and the run would be lost in
silence. The UI refuses Start with the reason; the engine also leaves an
armed run waiting if the scale was charged up before the sleep that would
have started it. The margin under 98 allows for a charge that stops short.

The guard rails only decide when a run finishes by itself; they squelch
false endings and never throw a run away. Anything short of them that needs
a decision is put to the user with its figures.
A calibration is in one phase at a time: idle, armed, running, or reading
held (for want of a clock, below, or as too little to measure, above). The stored flags give the first three; a level in hand, kept in RAM for
the current connection only, makes a running run "ending held". Every way out
of a run goes through one function (`finish_run`), and however a run ends
with a restart in hand (scored, failed, cancelled) the gauge goes live at
that level.

Starting needs the clock too: the UI refuses Start, with a modal saying why,
unless WiFi and time sync are on and a sync has landed this boot. Armed
without one, a run would wait in silence (a clockless sleep is never stamped
stale). Cancel is never gated, and a run already armed is left alone if the
clock goes away later.

Ending held: scoring needs the ending reading and a trusted clock in the same
connection. With no clock the reading is held and the gauge stays stale.
Then, whichever comes first:

- a clock: the run is scored from the level in hand (the link thread's 100 ms
  loop runs `on_hold_tick`, so NTP landing a few seconds after the Umbra
  connects scores it without waiting for the scale to report again);
- about 30 minutes of connected time without one
  (`kCalibrationClockGraceTicks`), or Apollo putting the scale to sleep
  without one: the run fails and says the clock was missing
  (`kCalibrationNoClock`; in the blob it is the too-short result with
  `cal_hours` = `kCalibrationNoClockHours`, so the layout is unchanged);
- a plain link drop: the held level is dropped with the session and the run
  goes on. The next connection's reading holds again, and the grace count
  carries over, so short offline sessions still add up to the failure.

While an ending is held the readout shows the reading in hand, not the frozen
value's estimate. A run that fails because the scale is put to sleep without
a clock leaves the gauge live at that level: with no clock a sleep is never
stamped stale, and the level in hand is the best figure there is. Once a run
has seen the restart, later session ends no longer move "last seen", which
the came-back-charged rule uses as the moment the pack ran flat. A stored
state no phase covers is repaired at load, including "armed on an already
stale gauge" from a build before v1.5, which starts the run.

A held level never crosses a session, so a run is never scored from a reading
older than the connection the clock arrived in, and it is never scored as a
full drain for want of a clock ([why](#ev-no-clock)). The hold costs three
RAM-only bytes in the engine's existing padding.
The measured drop and hours are persisted with the pending result
in the blob's former reserved bytes and shown in the Store / Discard modal.
The ending reading must be fresh: an Umbra that charged for an hour before
its next session reads high and the rate comes out low (MANUAL says so).
Disabled while the scale's sleep is Off, because with sleep Off the value
keeps moving and the state flips live at once.

<a id="constants"></a>

| Constant | Value |
|---|---|
| Drain rate default | 15 %/day (stock battery ~6 to 7 days; [bench drain](#evidence)) |
| Drain rate range | 1 to 30 %/day |
| Calibration guard rails | span >= 48 h and drop >= 10 % (`kCalibrationMinSpanS`, `kCalibrationMinDropPct`); below them the run stays on and the user is asked |
| Blob (`sbatest` / `sbatest2`) | 20 bytes: rate + state + FNV-1a tag of the scale's MAC ([why tagged](#alternatives-and-dead-ends)); bytes 17..19 = the pending result's drop % and hours since v1.4.0 (zeros before) |
| Host test | `make test-battery` |

### Evidence

Bench facts, 2026-10-30: drain is calendar-dominated (15 or 45 min/day of
use both die in 10 to 12 days on an upgraded battery, about 8 %/day);
readings while charging are inflated (a drained scale reads 28 % the moment
it is plugged in; unplugged at "75 %" it reconnected at 51 %); plug-in and
unplug both restart the scale; live readings flicker 35/34/35.

A calibration run armed at 7 %/day on the bench X-8: `stale at 100 %` at
15:18:12 on 2026-10-30, the estimate held `~100 %` through two reboots.

<a id="ev-armed-stale"></a>
Armed into a frozen gauge (issue #18): on the bench Umbra a run armed with the
gauge frozen at 35 % only set the armed flag, because a run started only at
the live-to-stale transition. The doze that night could not start it, the
restart two days later logged `live again (35% -> 22%)` with no calibration
line, and the arm was left waiting for another cycle. A woken Umbra reports
its frozen value and looks healthy, so nothing told the user. The stamp and
frozen value are already in the blob, so the measurement is as good as one
started at the sleep. Not built, and not planned: catching a PAIRED Umbra
that sleeps on its own while Apollo is away, which would freeze the gauge
without the engine noticing (the second half of issue #18, closed as won't
fix on 2026-12-15). Whether a paired Umbra does that at all was never
checked on the bench (it needs Apollo powered off for over an hour with the
Umbra connected).

<a id="ev-short-not-ended"></a>**A changed reading is not a restart.** On
the bench X 8" (2026-12-07) a run started when the Umbra was put to sleep at
55 %; woken 17.9 h later, not restarted, it reported 56 %. The engine took
the changed value as a restart, scored a -1 % drop and reported the run
incomplete. Whether the Umbra's gauge was frozen at 56 or live and rested is
not known, and the rule no longer depends on it: a reading is weighed
against the start whatever the gauge is doing, and too little to measure
leaves the run on.

A known limit of arming into a stale gauge: the engine learns a scale has
restarted only from a reading that differs, so a scale that slept, restarted
and still reads the same value is taken as frozen. A run armed then ends at
the first tick with a 1 % drop and is reported incomplete; arming again
works, the gauge being live by then. Telling the two apart would need new
persisted state, which the frozen blob has no room for.

<a id="ev-no-clock"></a>
No clock at the ending reading (code review of issue #18, 2026-12-02): the
old rule scored any ending reading without a clock as a full drain, the whole
start value over the time to the last sighting. A run armed at a frozen 35 %
that came back at 22 % before the clock synced would have offered a rate from
35 %, not 13 %. Derived from the code and covered by the host test; not seen
on the bench.

### Alternatives and dead ends

- Awake-minutes models and auto-learning from the %-curve: rejected (the
  gauge plateaus at 100 % for an hour or more).
- Staying connected through the saver: rejected (shortens the charge
  interval).
- Deciding staleness from the sleep timer: rejected; the design must work
  for every timer value.
- No-clock handling, three cuts on 2026-12-02 before the rewrite: fail the
  run when the session ends (a link drop inside the NTP race cost a multi-day
  run); a grace that reset each session (an offline unit with short sessions
  never failed); a hold that survived the session (the next session scored
  the previous one's reading, wrong if the scale was charged in between or
  re-frozen by a doze).
- Charging detection / distrust of plugged-in readings: dropped
  the same day for the two-state model.
- A separate `sdrain` key: folded into the blob with a MAC tag so a blob
  left behind for another scale is ignored (d4037be).

### History

- 2026-10-30: design settled; core engine (f7a9ca7), wired to the partner Umbra + settings (9b9e56e), review fixes incl. MAC-tagged blob (d4037be), persist under the roles lock of issue #6 (8e11974), one `~` (2f17262); issue #5 opened.
- 2026-11-01: shipped in v1.3.0-beta.1 (9f8379e).
- 2026-11-13: a run ends at any restart and uses the restart reading when it is below the start; guard rails 24 h / 10 %; drop + hours persisted in the reserved bytes and shown in the modal (issue #12). Before, only a full drain measured and the ending reading was ignored.
- 2026-11-17: guard rails loosened to 12 h / 3 %: the 24 h / 10 % floors rejected a real 9 % over 48 h run on the bench Umbra (4 %/day) and a morning-to-morning run minutes short of a day.
- 2026-12-02: a run armed while the gauge is already stale starts at once from that stale period (issue #18, first half); before, it waited for a restart and another sleep. An ending reading with no clock is held for a grace of about 30 minutes of connected time and fails the run, saying why, if no clock arrives; before, it was scored as a full drain. Start is refused, with a modal saying why, unless the clock has synced this boot (the schedule's `ntp_ready()` test): armed without one, a run waited in silence, because a clockless sleep is never stamped stale. Cancel is never gated. The same day the calibration half of the engine was rewritten around one explicit phase and a single finish path, after three rounds of review each found a bug in the previous fix: the phase had been spread over two flags, a counter and a zero test, and a held reading could cross sessions or outlive a doze.
- 2026-12-07: a run may not start above 95 %, so a full-drain run can always see its recharge.
- 2026-12-07: a short reading no longer ends a run: one point off the start is ignored, anything else under the guard rails leaves the run on and asks the user, once per session, with the figure so far theirs to take; a charged scale ends the run with its figure offered whatever the span. With that, the guard rails went to 48 h / 10 % (from 12 h / 3 %); the 9 % / 48 h bench run that the old 10 % floor rejected is now asked about, and completes if kept going.
- 2026-12-15: the second half of issue #18 (a paired Umbra sleeping on its own while Apollo is away) is closed as won't fix: the calibration works well enough without it, and the bench check it waited on was never run. After such a sleep the frozen value can still read as live until the next sleep Apollo sends.

### Sources

- Commits f7a9ca7, 9b9e56e, d4037be, 8e11974, 2f17262, 9f8379e; tag v1.3.0-beta.1.
- Issue #5 (the vendor report and this estimate); issue #6 (the roles lock); issue #12 (restart-reading calibration).
- `include/core/scale_battery_estimate.h`, `tools/scale_battery_test.cpp`, `src/platform_esp32/umbra_partner.cpp`.
