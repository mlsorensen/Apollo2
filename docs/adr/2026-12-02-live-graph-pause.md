# Pausing the live graph: a tap holds the picture while the rings keep recording

- **Status:** Open (built and checked in the simulator; the pause, the release paths and the repaint have not yet been run on a device)
- **Area:** ux
- **First decided:** 2026-12-02 · **Last changed:** 2026-12-02
- **Boards:** all with the large Home layout (the ones with a flow graph)

## Context

The live flow graph sweeps continuously. A shot freezes it for review, but
outside a shot there was no way to hold the trace still to look at it
(issue #16). The graph's pixels live in one buffer the size of the plot
(300 to 620 KB of PSRAM, see
`2026-06-30-flow-graph-rendering-performance.md`), so "keep drawing somewhere
else while the screen holds" is not available without a second buffer.

## Decision

- **A tap on the plot pauses it; a second tap resumes.** No button. The legend
  chip and the dose chip's x keep their own taps. Only the live sweep pauses:
  a tap during a shot, its review, or on a blank grid does nothing.
- **Paused, the picture holds and the data does not stop.** The tick runs in a
  hold mode: the value rings, the write head and the flow-rate window advance
  exactly as live, but no pixel, axis label or legend value is written
  ([why not a second buffer or a restart](#alternatives-and-dead-ends)). On
  release the plot is repainted from the rings at a freshly fitted scale, so
  the trace continues with the paused stretch drawn in. The weight readout
  stays live, and the shot-detect capture ring keeps feeding.
- **The hint is an amber PAUSED pill beside the x-axis caption**, which keeps
  its "N s window" text ([the options looked at](#alternatives-and-dead-ends)).
  In the scrolling style, which has age ticks instead of a caption, the pill
  sits in the free middle between the 1/3 and 2/3 ticks.
- **It releases itself**: after the Review hold time (one setting for both
  freezes), at once when a shot starts or is detected, when the idle screen
  comes up, when the last scale disconnects, and on anything that repaints
  the graph from the rings (the unit switch, the ESPRESSO | BENCH switch, a
  sweep-style or drop-negative change, a Home rebuild).

## Consequences

- Cost: one 4-byte timestamp in `App` (`graph_paused_at_ms_`, 0 = live). The
  pill is a label created for the pause and deleted after it, a child of the
  caption label, so no widget pointer is kept; it comes from LVGL's existing
  PSRAM pool.
- `flow_graph_tick(..., hold)` is the only place that knows about the pause in
  the graph code; `flow_graph_resume()` repaints and `set_flow_paused_hint()`
  owns the pill.
- The last scale disconnecting ends the pause, and the graph blanks as it
  does live: held through an outage, the tick would have recorded the gap as
  a flat line at the reconnect weight.
- The dose chip's body is clickable with no handler, so a tap that misses its
  x is swallowed and does not fall through to the plot and pause it.
- The pill follows the row alignment rule: it is a layout-ignoring child and
  moves nothing in the card.

---

## Details

### Evidence

Simulator renders `home_paused_800x480`, `home_paused_scroll_800x480` and
`home_paused_beside_800x480` show the pill in the default sweep style, the
scrolling style and on the narrow graph beside the bench card. The hold and
repaint logic has no host test (it needs LVGL and a canvas) and has not run on
a device: that is what keeps this record Open.

### Alternatives and dead ends

- Replacing the caption with "paused": rejected, the window length is wanted
  while looking at a held trace.
- Other hints mocked up on the Home render and passed over: an accent outline
  around the card, a tinted card background, a pause glyph in the plot's
  corner (it reads as a button to press), the word "paused" in the caption's
  own size and colour (too easy to miss), and blue or dark pills.
- Restarting the sweep on a fresh grid at release (what the end of a shot
  review does): simpler, but it throws away what happened during the pause.
- A second pixel buffer to keep drawing into: 300 to 620 KB of PSRAM for a
  convenience, against the memory budget rule.
- An `LV_ALIGN_OUT_*` alignment for the pill: not honoured for a child against
  its own parent (the pill landed on top of the caption), hence the measured
  offset.

### History

- 2026-12-02: built for issue #16.

### Sources

- Issue #16.
- `src/ui/home_tab.cpp` (`flow_graph_tick`, `flow_graph_resume`,
  `set_flow_paused_hint`), `src/ui/app.cpp` (`toggle_graph_pause`,
  `end_graph_pause`, `pump_scale_chart`).
