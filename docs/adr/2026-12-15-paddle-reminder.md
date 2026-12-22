# Paddle reminder: an alarm once the paddle has been on for five minutes, repeating every minute

- **Status:** Open (run on a device as v1.6.0-beta.1 and passed; the length of the machine's own cleaning cycle against the 300 s is not recorded)
- **Area:** ux
- **First decided:** 2026-12-15 · **Last changed:** 2026-12-21
- **Boards:** all with a wired paddle (the sense line is the input); the chime half only where there is a speaker

## Context

With Auto shot the machine stops on its own, so nothing prompts the hand back
to the paddle and it is easy to leave flipped (issue #19). The Micra does not
pull a shot past 60 s, so a paddle that has been on for five minutes is never
a shot in progress.

## Decision

- **The clock follows the physical paddle**, from the flip, for as long as it
  reads on, whatever the shot phase. A flush or backflush that Apollo drives
  closes the line without the paddle moving and never counts.
- **First alarm at 300 s, then every 60 s** until someone taps Silence or
  flips the paddle back. The first interval is long so that it cannot be a
  shot; after that it is an alarm, not a hint, and it [keeps
  coming](#alternatives-and-dead-ends).
- **Silence lasts for that hold only.** The paddle going off clears the banner
  at once and clears the silence, and the next hold waits the full 300 s
  again.
- **One row, `Settings > Micra > Controls > Paddle reminder`**, a tap cycling
  Banner + chime (default) / Banner / Chime / Off, and Banner / Off where
  there is no speaker. The row sits under the chime rows because the chime
  follows Chime volume; at volume Off only the banner shows.
- **The banner is a card on the top layer**, where the toast goes, with the
  one Silence button. It shows on every tab.
- **Each alarm wakes the screen** when the banner is enabled, so an unanswered
  alarm holds the backlight up. Chime-only leaves the screen alone.
- **The chime is its own cue**: a falling fourth, two notes, about a second,
  so it is not taken for a warm-up melody and stays tolerable on repeat. It
  never cuts a warm-up melody short.

## Consequences

- The latch is pure core (`core::PaddleReminder`) with a host test
  (`make test-reminder`); `App::paddle_reminder_tick()` feeds it on every
  refresh whatever the setting says, so switching the setting on mid-hold
  picks up the state as it is.
- NVS `padrem` is an ADD (bit 0 banner, bit 1 chime, absent = 3). The values
  are stored and never change meaning. It is not a per-unit key, so it
  travels in the settings backup.
- [Memory](#design-detail): about 24 bytes in `App`, no task, no buffer. The
  banner's widgets exist only while it shows.
- The banner is not drawn over the idle artwork, which is its own screen; the
  alarm's wake brings Home back and the banner with it.
- Controls now holds eight rows on a P4 with a speaker, one more than an
  800x480 page shows, so the last row (Boiler temperature) is a scroll away.
- Left open: the machine's own cleaning cycle, started from its app, asks for
  the paddle and cycles the pump. If a cycle holds the paddle on past 300 s
  the reminder will sound during it. It has not been timed.

---

## Details

### Design detail

| What | Where | Cost |
|---|---|---|
| Latch (three flags and a timestamp) and the mode | `App` members | 9 bytes plus padding |
| Banner pointer, two Settings widget pointers | `App`, `SettingsWidgets` | 12 bytes |
| Controls row (row, button, label) | LVGL's existing pool, paddle boards | three widgets, for the life of the page |
| Banner (card, label, button) | LVGL's existing pool | only while it shows |
| The cue's two notes | flash | none in RAM |

Constants: `kPaddleReminderMs` = 300 s, `kPaddleReminderRepeatMs` = 60 s
(`include/core/paddle_reminder.h`).

### Evidence

`make test-reminder` covers: a 60 s shot never fires; the first fire at 300 s
and the 60 s repeats; off clears and re-arms the full interval; silence holds
until the paddle goes off; the 49-day clock wrap; the stored setting's
sanitising. Simulator renders `paddle_reminder_{800x480,1280x720,320x240}`
show the banner, and `micra_controls_800x480` the row. v1.6.0-beta.1 was run
on a device and the reminder passed (2026-12-21); no measurements were taken.
The machine's cleaning cycle has not been timed, which keeps this record Open.

### Alternatives and dead ends

- Repeating on the same 300 s interval (the issue's first wording, and how it
  was first built): changed before release. A reminder that has already been
  missed once is too easy to miss again at five-minute spacing.
- Waking the screen on the first alarm only and letting the chime carry the
  repeats: passed over; an alarm that can be heard but not seen is worse than
  a lit screen.
- Counting from the end of the shot instead of the flip: needs a shot to have
  been recognised, and a paddle left on after a manual run or a rinse is the
  same mistake.
- A line inside a Home card: against the row alignment rule
  (`2026-11-01-home-cards-share-rows.md`).

### History

- 2026-12-15: issue #19 opened with a 300 s interval repeating at 300 s.
- 2026-12-18: the repeat shortened to 60 s, and every alarm wakes the screen.
- 2026-12-21: passed on a device as v1.6.0-beta.1; released in v1.6.0.

### Sources

- Issue #19.
- `include/core/paddle_reminder.h`, `tools/paddle_reminder_test.cpp`,
  `src/ui/app.cpp` (`paddle_reminder_tick`, `show_reminder_banner`,
  `cycle_paddle_reminder`), `src/ui/settings_tab.cpp`, `src/core/sound.cpp`
  (`kPaddleReminder`), `src/platform_esp32/config.cpp` (`padrem`).
