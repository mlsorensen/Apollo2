#pragma once

#include <lvgl.h>

#include "core/battery.h"
#include "core/brew.h"
#include "core/clock.h"
#include "core/machine.h"
#include "core/network.h"
#include "core/scale.h"
#include "core/shot_store.h"
#include "ui/screen.h"

// Home tab: built once, then updated in place from new snapshots (no rebuild).
// Top bar carries the connection status (left) and battery (right). Below, the
// layout depends on whether a scale is configured (scale_enabled, decided at
// build time):
//   - no scale: the two big temperature cards + power button (the classic Home).
//   - scale:    smaller brew/boiler temps + the live scale (weight, target, tare,
//               shot timer/button), plus a flow-rate graph on the larger screens.
// ui::App owns it and rebuilds when a scale is paired/forgotten.

namespace ui {

struct HomeWidgets {
  lv_obj_t* status_dot = nullptr;     // top-left (compact / no-scale top bar)
  lv_obj_t* status_label = nullptr;
  lv_obj_t* battery_label = nullptr;  // top-right, or rail tray on large scale layout
  lv_obj_t* clock_label = nullptr;    // top-right, or rail tray on large scale layout
  lv_obj_t* wifi_label = nullptr;     // WiFi glyph in the tray (hidden when WiFi is off)
  bool compact = false;               // compact tray: battery shows icon only (no %), wifi inline
  // Per-device status shown in the panel headers of the large scale-aware layout
  // (null on compact / no-scale, where the single top-bar status is used instead).
  lv_obj_t* micra_status_dot = nullptr;
  lv_obj_t* micra_status_label = nullptr;
  lv_obj_t* micra_timer_label = nullptr;  // MICRA header, after the caption: the
                                          // auto-standby countdown (hidden unless live)
  int scale_batt_style = 0;               // scale battery: 0 icon, 1 percent, 2 both
  lv_obj_t* scale_status_dot = nullptr;
  lv_obj_t* scale_status_label = nullptr;
  lv_obj_t* shot_timer_label = nullptr;  // scale panel: shot timer (scale.timer_ms)
  lv_obj_t* target_minus = nullptr;      // scale panel: target-weight steppers
  lv_obj_t* target_plus = nullptr;
  lv_obj_t* brew_value = nullptr;
  lv_obj_t* brew_set = nullptr;
  lv_obj_t* boiler_value = nullptr;
  lv_obj_t* boiler_set = nullptr;
  // Inline set-point steppers flanking the set label (large screens, no-scale
  // layout only; null otherwise). Wired to the same brew_adjust/boiler_adjust.
  lv_obj_t* brew_minus = nullptr;
  lv_obj_t* brew_plus = nullptr;
  lv_obj_t* boiler_minus = nullptr;
  lv_obj_t* boiler_plus = nullptr;
  lv_obj_t* power_btn = nullptr;
  // Power-toggle pending window: set by App::toggle_power. The Micra answers
  // mode reads stale for a beat after a command and the poll is 1 s, so the
  // visible state lags a tap by ~1-3 s — long enough to read as "nothing
  // happened" and invite a second tap. While pending the button is disabled
  // and reads "Working..."; update_home releases it when the REPORTED power
  // changes, the link leaves Connected, or the deadline passes (a swallowed
  // command must never lock the button out).
  uint32_t power_pending_until = 0;               // lv_tick deadline; 0 = idle
  core::Power power_pending_from = core::Power::Off;  // reported power at tap
  lv_obj_t* power_label = nullptr;
  // Manual group flush, beside Standby on the large layouts (the compact tier
  // has no room — its actions row is already Power + Tare). Null elsewhere;
  // update_home hides it on boards without the drive line (BrewSnapshot::relay)
  // and flips it to a "Stop" affordance while the flush runs.
  lv_obj_t* flush_btn = nullptr;
  lv_obj_t* flush_label = nullptr;

  // Scale-aware widgets (null unless scale_enabled):
  bool scale_enabled = false;
  lv_obj_t* scale_weight = nullptr;   // big live weight
  lv_obj_t* scale_target = nullptr;   // "/ 36 g" target sub
  lv_obj_t* tare_btn = nullptr;
  lv_obj_t* tare_label = nullptr;
  // Connect/Disconnect inside the SCALE card (large scale-aware layout only).
  // Toggles the scale link — for a sleep-capable scale (Umbra) "Disconnect"
  // lets it doze off and "Connect" wakes it, so the pair double as sleep/wake.
  lv_obj_t* scale_connect_btn = nullptr;
  lv_obj_t* scale_connect_label = nullptr;
  // Shot button under the TIMER column (large scale layout + paddle boards only):
  // toggles shot mode when idle/brewing, becomes "Reset" during review.
  lv_obj_t* shot_btn = nullptr;
  lv_obj_t* shot_btn_label = nullptr;
  // Attention flash on the shot button (a paddle flip swallowed during review —
  // see BrewSnapshot::review_reject_seq). App owns the timer: it deletes it on
  // rebuild/teardown. flash_shot_button() (re)arms the pulse.
  lv_timer_t* shot_flash_timer = nullptr;
  int shot_flash_count = 0;
  // Stop-early flash on the shot button (unwired shots: BrewSnapshot::stop_hint
  // fired — flip the paddle now; the button is disabled mid-shot, so its slot
  // is free to carry the signal). Same ownership rules as shot_flash_timer;
  // update_home leaves the button alone while stop_flash_count > 0.
  lv_timer_t* stop_flash_timer = nullptr;
  int stop_flash_count = 0;
  // Heating pulse on the Micra status dot(s): a repeating timer alternates the
  // dot between the warn color and muted while core::derive_heating holds.
  // update_home leaves the dot's color alone while the timer exists (the label
  // text/color it still owns). Same ownership rules as shot_flash_timer.
  lv_timer_t* heat_pulse_timer = nullptr;
  bool heat_pulse_lit = false;
  // Scale battery icon in the SCALE header, right of the status text (icon-only
  // level estimate; hidden unless the connected scale reports a level).
  lv_obj_t* scale_batt_label = nullptr;      // the level icon (status font)
  lv_obj_t* scale_batt_pct_label = nullptr;  // the percent (caption font), before the icon

  // --- Bench scale (the second slot: a weight readout + its own Tare; every
  // shot role stays on the espresso scale). Built on the large scale-aware
  // layout only; everything here is null otherwise. Two treatments
  // (IDisplaySettings::bench_home_style):
  //   bench_mode 0 "in the scale card": the SCALE panel's caption becomes an
  //     ESPRESSO | BENCH switch and the two cards share the panel slot, one
  //     hidden (bench_side says which shows). A shot starting snaps back to
  //     ESPRESSO (App::show_bench_side).
  //   bench_mode 1 "beside the graph": the lower row splits 2:1, the bench
  //     card beside the graph with a hero weight and its own Tare.
  // A bench scale with NO espresso scale takes the SCALE panel slot alone
  // (bench_only), no switch.
  bool bench_enabled = false;
  bool bench_only = false;
  int bench_mode = 0;
  bool bench_side = false;          // swap mode: the BENCH side is showing
  lv_obj_t* scale_card = nullptr;   // the SCALE panel card (hidden on the bench side)
  lv_obj_t* bench_card = nullptr;
  lv_obj_t* bench_weight = nullptr;  // hero weight
  lv_obj_t* bench_name = nullptr;    // the scale's name under it
  // Dose: the weight + its caption share one block that becomes the Record
  // control (outlined, amber) while the reading is a dose candidate, and a
  // filled "recorded" block once tapped. bench_dose_state: 0 dormant (the
  // scale's name shows), 1 Record offered, 2 recorded.
  lv_obj_t* bench_block = nullptr;
  int bench_dose_state = 0;
  lv_obj_t* bench_status_dot = nullptr;
  lv_obj_t* bench_status_label = nullptr;  // null where the header is dot-only
  lv_obj_t* bench_batt_label = nullptr;
  lv_obj_t* bench_batt_pct_label = nullptr;
  lv_obj_t* bench_tare_btn = nullptr;
  lv_obj_t* bench_connect_btn = nullptr;   // swap mode only (beside: Tare alone)
  // Default-dose stepper under the weight ("Off" / "18.0 g"): the same
  // setting as Settings > Scale > Shot settings > Default dose, reachable
  // from the card so a dose can be dialled without leaving Home. Hidden
  // unless Record dose is active (App::sync_dose_settings_rows).
  bool bench_dose_on_caption = false;  // beside card: the stepper takes the name's line
  lv_obj_t* bench_dose_group = nullptr;
  lv_obj_t* bench_dose_value = nullptr;
  lv_obj_t* bench_dose_minus = nullptr;
  lv_obj_t* bench_dose_plus = nullptr;
  lv_obj_t* bench_connect_label = nullptr;
  // The ESPRESSO | BENCH pills: one pair per header (index 0 on the SCALE
  // card, 1 on the bench card), so whichever card shows carries the switch.
  lv_obj_t* seg_espresso[2] = {nullptr, nullptr};
  lv_obj_t* seg_bench[2] = {nullptr, nullptr};
  lv_obj_t* seg_espresso_label[2] = {nullptr, nullptr};
  lv_obj_t* seg_bench_label[2] = {nullptr, nullptr};
  // Flow-rate strip chart (large screens only). A self-managed lv_canvas: newest
  // sample at the right, the plot scrolls right->left by wall-clock time (see
  // flow_graph_tick) so older data trails off the left. Each step memmoves the
  // buffer left and paints one new column — cheap vs re-rendering the whole
  // polyline. We write flow_buf (an lv_malloc'd RGB565 bitmap, freed by App on
  // rebuild/teardown) DIRECTLY, not via lv_canvas_set_px (far too slow per-pixel).
  // flow_stride is the buffer's row pitch in uint16 units.
  lv_obj_t* flow_canvas = nullptr;
  uint16_t* flow_buf = nullptr;
  int flow_w = 0;             // plot width/height in px (canvas size)
  int flow_h = 0;
  int flow_stride = 0;        // buffer row pitch in pixels (>= flow_w)
  float flow_prev_y = -1.0f;  // previous sample's row, fractional (AA); -1 = pen up
  uint32_t flow_tick = 0;    // last advance timestamp (ms); 0 = uninitialized
  uint32_t flow_accum_ms = 0;  // fractional-pixel time bank
  // Live-sweep pacing, set by populate_flow_graph: ms of wall clock per 1px of
  // sweep, QUANTIZED to a multiple of LVGL's refresh period where the raw
  // interval is close to it (see the quantization comment there — kills the
  // step-vs-refresh aliasing "pumping"), and the ACTUAL window the plot spans
  // at that pace (feeds the x-axis labels, so they never lie about the pace).
  uint32_t flow_px_ms = 0;
  int flow_win_s = 45;
  bool flow_blanked = false;   // true while the plot is cleared (scale disconnected)
  bool flow_buf_in_pool = false;  // the canvas buffer came from lv_malloc (no PSRAM), not PSRAM
  bool flow_drop_negative = true;  // clamp outflow (weight-decreasing) g/s to zero
  // Graph style. false = scroll (whole plot memmoves left each step, newest at the
  // right edge). true = oscilloscope: the trace is stationary and flow_cursor is a
  // write head that advances left->right and wraps, repainting only its own column
  // (+ a small gap ahead) — far cheaper and lower-tearing. In scope mode the rings
  // and pixels are indexed by screen-x with the seam just after flow_cursor.
  bool flow_scope_mode = false;
  int flow_cursor = 0;         // scope write head (screen column); unused in scroll
  // Mode toggle (top-left button) + auto-ranging Y axis. flow_mode 0 = flow (g/s),
  // 1 = weight (g). We shadow the pixels with BOTH raw quantities per column (the
  // scale gives us both every update) so toggling the unit just re-scales and
  // redraws the existing trace instead of discarding it; the active ring also lets
  // us re-scale (redraw at a new flow_ymax) when the window's max crosses a "nice"
  // threshold. flow_y* labels are updated on rescale.
  int flow_mode = 0;
  // Flow rate = trailing-window derivative over a short time-stamped weight
  // history (~1.5s): Δweight/Δtime across the window. Any real flow spans many
  // scale-resolution steps in that window (no fake zero-dips when a reading
  // repeats), and after a stop the rate ramps linearly to zero as the window
  // slides past the edge (no EMA shelf). Ring sampled every ~50ms.
  static constexpr int kFlowHistCap = 64;  // 64 x 50ms = 3.2s of history
  float flow_hist_w[kFlowHistCap] = {};
  uint32_t flow_hist_t[kFlowHistCap] = {};
  int flow_hist_n = 0;                // valid entries
  int flow_hist_head = 0;             // next write slot
  uint32_t flow_hist_last_ms = 0;     // last sample time
  // Stream-rate probe (scales stream at ~2..20Hz): EMA of the interval between
  // scale updates (snapshot.seq ticks). Sizes the derivative window so slow
  // scales still get multiple updates per window.
  uint32_t flow_seq_seen = 0;
  uint32_t flow_evt_last_ms = 0;
  float flow_evt_interval_ms = 100.0f;  // seeded at the Bookoo's 10Hz
  float* flow_weights = nullptr;      // per-column weight (g) ring (freed by App)
  float* flow_flows = nullptr;        // per-column flow rate (g/s) ring (freed by App)
  float flow_ymax = 6.0f;             // current axis full-scale
  lv_obj_t* flow_unit_btn = nullptr;  // the unit chip: a LEGEND (dot + value + unit, x1 or x2)
  lv_obj_t* flow_value_label = nullptr;   // the reading, right-aligned in a shared box
  lv_obj_t* flow_unit_label = nullptr;    // the unit, left-aligned after it
  lv_obj_t* flow_legend_dot = nullptr;    // coloured dot before the value
  lv_obj_t* flow_legend_dot2 = nullptr;   // beside mode: the bench entry
  lv_obj_t* flow_value_label2 = nullptr;
  lv_obj_t* flow_unit_label2 = nullptr;
  lv_obj_t* flow_ylabel_r0 = nullptr;     // beside mode: the right axis's static "0"
  // Beside mode, from a shot's start through its review: the shot plot owns
  // the canvas and draws no bench trace, so the bench legend row and its
  // right axis are hidden (the bench card beside shows the weight). Back at
  // idle with the sweep (owner, 2026-11-18).
  bool bench_legend_hidden = false;
  // The dose chip ABOVE the legend (its own box; only its x is a control):
  // builds up over the shot (see set_dose_chip). Hidden with no dose.
  lv_obj_t* dose_chip = nullptr;
  lv_obj_t* dose_in_label = nullptr;
  lv_obj_t* dose_out_label = nullptr;
  lv_obj_t* dose_ratio_label = nullptr;
  lv_obj_t* dose_x_label = nullptr;
  int dose_chip_state = -1;
  // Live values for the legend's rows (set by flow_graph_tick, formatted by
  // update_flow_legend): the espresso scale in the unit shown, the bench in g.
  float legend_gps = -1.0f;   // < 0 = no data
  float legend_g = -1.0f;
  float legend_bench_g = -1.0f;
  lv_obj_t* flow_ylabels[3] = {nullptr, nullptr, nullptr};  // Y = max, 2max/3, max/3
  // Bench series on the live sweep. A third per-column ring (NaN = no bench
  // data in that column: disconnected). flow_mode 2 = the BENCH side of the
  // swap card: the bench ring alone, in grams, on the left axis, amber. In
  // "beside the graph" mode (bench_overlay) the bench ring is drawn under the
  // espresso trace in grams against its OWN right-hand axis (flow_ylabels_r)
  // while the espresso trace keeps the left axis in its unit.
  float* bench_weights = nullptr;     // per-column bench weight (g) ring (freed by App)
  float bench_ymax = 500.0f;          // the bench series' full-scale
  float bench_prev_y = -1.0f;         // the bench pen row (AA), -1 = up
  bool bench_overlay = false;         // beside mode: both series on one canvas
  int flow_mode_saved = 0;            // the espresso unit to return to from mode 2
  lv_obj_t* flow_ylabels_r[3] = {nullptr, nullptr, nullptr};  // right axis (overlay)
  // X-axis labels. flow_xlabels are the "60s..now" age ticks (scroll only — in scope
  // mode x maps to sweep position, not age, so they'd lie). flow_xspan_label is a
  // single "60 s window" caption shown in scope mode instead.
  lv_obj_t* flow_xlabels[4] = {nullptr, nullptr, nullptr, nullptr};
  lv_obj_t* flow_xspan_label = nullptr;

  // Shot plot (dynamic X): while a shot runs, the graph leaves the sweep and
  // plots time-stamped shot samples with x = t/window, the window growing from
  // kShotMinWindow to the 60s cap as the shot lengthens (in steps, eased steps
  // or continuously — shot_xgrow) — a 30s shot uses the full width at maximum
  // resolution.
  static constexpr int kShotCap = 600;  // 600 x 100ms = the 60s window cap
  float shot_weights[kShotCap] = {};    // g at each sample
  float shot_flows[kShotCap] = {};      // g/s at each sample (post drop-negative)
  uint32_t shot_ts[kShotCap] = {};      // ms since shot_t0
  int shot_n = 0;                       // valid samples (ring past the cap)
  int shot_head = 0;                    // next write slot
  bool flow_shot_plot = false;          // true = shot plot owns the canvas
  uint32_t shot_t0 = 0;                 // lv_tick at shot start
  uint32_t shot_elapsed_ms = 0;         // frozen at review; drives the X window
  uint32_t shot_last_sample_ms = 0;
  // Frozen review: fit the X window to the finished shot exactly instead of
  // the live plot's 15/30/45/60s snaps (those exist only so the mid-shot
  // mapping stays stable for cheap incremental painting — a review repaint is
  // full anyway, and the snapped window left a dead-grid tail). Set by
  // finish_shot_plot/review_shot_plot, cleared when the plot begins/ends.
  bool shot_exact_fit = false;
  // Incremental painting state: while the time->x mapping is stable (Snap
  // style: 15 s window steps), new samples only append right-edge columns; a
  // full repaint happens only on a mapping change or Y rescale (the Smooth
  // and Continuous styles change the mapping every frame while it moves).
  int shot_x_painted = -1;              // rightmost painted column
  int shot_si = 0;                      // sample cursor for the column sweep
  uint32_t shot_map_window_ms = 0;      // mapping of the painted columns
  uint32_t shot_map_tstart_ms = 0;
  // X-window growth style (IDisplaySettings::shot_window_growth; see the
  // kShotTweenMs comment in home_tab.cpp): 0 Snap, 1 Smooth, 2 Continuous.
  // Smooth eases from the mapping in force when the snap target last changed
  // (shot_tw_from_*) to that target (shot_tw_to_*), starting at shot_tw_t0;
  // to_win == 0 means "no mapping yet this shot".
  int shot_xgrow = 2;  // App overwrites from the setting at build
  uint32_t shot_tw_from_win = 0, shot_tw_from_ts = 0;
  uint32_t shot_tw_to_win = 0, shot_tw_to_ts = 0;
  uint32_t shot_tw_t0 = 0;
  uint32_t shot_remap_tick = 0;         // last mapping-driven full repaint (rate cap)
  int shot_caption_s = -1;              // "N s window" as last written (-1 = rewrite)
  uint32_t shot_seq_seen = 0;           // event-locked sampling (snapshot.seq)
  uint32_t shot_stall_since = 0;        // frontier watchdog (0 = advancing)
  // Baseline subtracted from every stored weight sample while the live shot
  // plot runs: 0 for Auto shots (tared at start — raw IS shot grams); the
  // shot's start_weight_g for a wired Manual shot and for an unwired mid-shot
  // entry, where the ring was rebased to shot grams and later appends must
  // match. Set by begin_shot_plot, enter_shot_plot_live and rebase_shot_plot.
  float shot_baseline_g = 0.0f;
  // EMA of the interval between STORED shot samples (>= kShotSampleMs by the
  // storage cap; includes BLE burst effects). Sizes the edge-animation lag so
  // the wall clock — not the newest-sample cap — is always what limits the
  // edge; fast scales (Umbra ~20Hz, bursty) otherwise ride the cap and jerk.
  float shot_store_interval_ms = 150.0f;
  // Symmetric smoothing kernel, shared by the shot plot AND the live sweep —
  // set by App from IDisplaySettings::flow_smooth (see set_shot_smoothing).
  // smooth_hw is the half-width: 0 = off, 1 = 3-point, 2 = 5-point. It doubles
  // as the number of FUTURE samples a smoothed point needs, which is why the
  // shot plot's display lag is derived from it instead of being a constant.
  // smooth_w[0] is the centre weight, [1] the +-1 neighbours, [2] the +-2.
  static constexpr int kSmoothMaxHw = 2;
  int smooth_hw = 1;
  float smooth_w[kSmoothMaxHw + 1] = {0.70f, 0.15f, 0.00f};
  // Live-sweep delay line: the last 2*smooth_hw+1 stepped samples of each
  // series, oldest first. The sweep plots the MIDDLE one, so the trace runs
  // smooth_hw steps behind — that lateness is the point, not a side effect.
  // (The shot plot smooths at draw time over raw stored samples instead; its
  // samples are exported to CSV and re-rendered on review, so they must stay
  // raw. The live ring is display state only, so filtering on the way in is
  // both cheaper and automatically consistent across every redraw path.)
  float flow_dl_w[2 * kSmoothMaxHw + 1] = {};
  float flow_dl_f[2 * kSmoothMaxHw + 1] = {};
  int flow_dl_n = 0;                    // 0 = cold, needs priming
  // Unwired mode: the shot_* arrays double as an ALWAYS-ON sample ring
  // (absolute lv_tick stamps, ~60s at <=10Hz) fed by unwired_ring_tick while
  // the live sweep runs — a shot is detected retroactively, so the data must
  // already exist. enter_shot_plot_live() (or the review_shot_plot() fallback)
  // rebases it in place (absolute -> shot-relative); this flag records which
  // convention the arrays currently hold.
  bool unwired_ring = false;
};

// Build the Home widgets into `parent`, sized for `screen`. `scale_enabled`
// (an espresso scale is saved) selects the scale-aware layout; `bench_enabled`
// adds the bench scale in `bench_mode` (0 in the SCALE card, 1 beside the
// graph), and a bench scale alone is scale-aware too (bench_only). Values are
// set by a following update_home call.
void build_home_tab(lv_obj_t* parent, const ScreenProfile& screen, bool scale_enabled,
                    bool bench_enabled, int bench_mode, HomeWidgets& out);

// Swap-card mode: show the BENCH or the ESPRESSO side (pills + the graph's
// series follow). A no-op outside swap mode.
void show_bench_side(HomeWidgets& w, bool bench);

// Build the clock/battery system tray at the bottom of the side rail (the tab
// bar). Only the large scale-aware Home drops the top bar, so this is called just
// for that case; the labels live in `out` and are updated by update_home every
// refresh, so they stay live on every tab. The tray + its spacer are plain
// objects, so the tabview (which counts/indexes tabs by button class) ignores them.
// The bench card's dose block: state 0 = dormant (scale name), 1 = "Record
// <dose> g" offered, 2 = "<dose> g recorded". Cheap when unchanged.
void set_bench_dose(HomeWidgets& w, int state, float dose_g);
// Detailed log: the bench card's body vs its lowest visible child, AFTER the
// stepper / caption were shown or hidden (the build-time layout has the
// hidden stepper unplaced). clipped > 0 = pixels lost at the body's edge.
void log_bench_card_geometry(HomeWidgets& w);
// The graph's dose chip: 0 hidden, 1 "<in> g in", 2 + a placeholder out,
// 3 "<in> g in  <out> g out  1:<ratio>". A default (not weighed) dose says
// "set" instead of "in".
void set_dose_chip(HomeWidgets& w, int state, float in_g, float out_g, bool is_default);

// The flow graph's canvas buffer (pw x ph RGB565, ~300-620 KB) lives OUTSIDE
// LVGL's pool: on the device it comes straight from PSRAM (64-byte aligned
// for the P4's draw units), so a rebuild into a wider layout never fails for
// want of one contiguous hole in a 1 MB pool (the X-8's "empty box",
// 2026-11-01). The sim uses lv_malloc. Free with flow_buf_free.
void flow_buf_alloc(HomeWidgets& w, size_t bytes);  // sets w.flow_buf (null = failed)
void flow_buf_free(HomeWidgets& w);                 // and nulls it

void build_rail_tray(lv_obj_t* rail, const lv_font_t* font, HomeWidgets& out);

// Compact counterpart: clock + battery pushed to the right of the bottom tab bar
// (the compact tab bar is horizontal). Same "no top bar" treatment as build_rail_tray.
void build_bottom_tray(lv_obj_t* bar, const lv_font_t* font, HomeWidgets& out);

// The MICRA header's auto-standby countdown: seconds left, or -1 to hide it.
void set_micra_standby_timer(HomeWidgets& w, int remaining_s);

// Apply machine + battery + scale state to the built widgets (live, no rebuild).
// scale_features/scale_connect_enabled drive the sleep-aware scale status: a
// disconnected sleep-capable scale shows as "Sleeping", not gone.
// `heating` is the caller's core::derive_heating result (App carries the
// hysteresis bit and drives set_heating_pulse alongside).
// `bench` / `bench_features` / `bench_connect_enabled` describe the bench scale
// (null = none saved): its card's status, battery and Tare follow the same
// rules as the espresso card's, minus the mid-shot lockout (it has no shot role).
void update_home(HomeWidgets& w, const core::MachineSnapshot& state,
                 const core::BatteryState& battery, const core::WallTime& clock,
                 bool clock_24h, bool fahrenheit, const core::ScaleSnapshot& scale,
                 const core::ScaleFeatures& scale_features, bool scale_connect_enabled,
                 const core::BrewSnapshot& brew, core::NetState net, bool heating,
                 const core::ScaleSnapshot* bench = nullptr,
                 const core::ScaleFeatures* bench_features = nullptr,
                 bool bench_connect_enabled = false);

// Scroll the flow strip chart left by however many pixels elapsed wall-clock time
// calls for, painting the new right-edge column(s) with the scale's current flow.
// Called every device-loop iteration (see App::pump_scale_chart); a cheap no-op
// when there's no graph or not enough time has passed for a pixel step. Time-based
// (not per-sample) scrolling keeps it smooth regardless of the sample rate.
// `bench` (null = none) feeds the bench series; the sweep runs while EITHER
// scale is connected.
// `hold` = the graph is paused (issue #16): everything is recorded as live but
// nothing on screen changes; flow_graph_resume() repaints from the rings.
void flow_graph_tick(HomeWidgets& w, const core::ScaleSnapshot& scale,
                     const core::ScaleSnapshot* bench = nullptr, bool hold = false);
// End a pause: repaint the live sweep from its rings (the paused stretch
// included) at a freshly fitted scale. A no-op while a shot plot is up.
void flow_graph_resume(HomeWidgets& w);
// The amber PAUSED pill beside the x-axis caption, shown for a pause. It is a
// child of that label, created and deleted here: no widget pointer is kept.
void set_flow_paused_hint(HomeWidgets& w, bool on);

// Flip the graph between flow rate (g/s) and weight (g). Both quantities are kept
// per column, so the existing trace is re-scaled and redrawn in the new unit rather
// than discarded. Bound to the unit button in the graph's top-left corner.
void toggle_flow_mode(HomeWidgets& w);

// Set whether negative (outflow) g/s is clamped to zero. Clears the g/s ring, since
// its history was recorded under the previous policy; the weight ring is untouched.
void set_flow_drop_negative(HomeWidgets& w, bool on);

// Switch between scroll and oscilloscope (sweep) graph styles. The two index the
// ring/pixels differently, so this resets the plot to an empty grid and starts fresh.
void set_flow_scope_mode(HomeWidgets& w, bool on);

// Show the X-axis labels appropriate to the current style: age ticks in scroll mode,
// a single window-span caption in scope mode. Call after setting flow_scope_mode.
void apply_flow_xaxis_labels(HomeWidgets& w);

// Clear the flow plot back to an empty grid (both value rings + axis reset).
// Used at shot start so the graph records exactly one shot, and by the style
// toggles. A no-op when there's no graph on this layout. Does NOT clear the
// flow-rate history — the weight stream is continuous across a plot clear.
void reset_flow_graph(HomeWidgets& w);

// Clear the flow-rate weight history too — needed when the weight STREAM
// becomes discontinuous (a tare re-zeroes it; a disconnect ends it). The rate
// then reads 0 briefly while the window re-warms.
void reset_flow_history(HomeWidgets& w);

// Enter/leave the shot plot (dynamic X — see the kShot* fields). begin clears
// the plot and starts collecting; end returns the canvas to the live sweep.
void begin_shot_plot(HomeWidgets& w, float baseline_g = 0.0f);
// The running shot's baseline moved (a cup was placed or the scale tared after
// the flip of a Manual shot): put the stored samples on the new one, drop those
// from before the jump, and repaint.
void rebase_shot_plot(HomeWidgets& w, float baseline_g);
void end_shot_plot(HomeWidgets& w);

// Advance the shot plot: sample the scale, grow the X window, redraw. Called
// from the same fast path as flow_graph_tick while a shot runs/settles (the
// review freeze simply stops calling it).
void shot_plot_tick(HomeWidgets& w, const core::ScaleSnapshot& scale,
                    const core::ScaleSnapshot* bench = nullptr);  // bench: the legend's row only

// Flush the one-event-behind display lag (final full paint). Call when the
// shot freezes into review so the frozen plot shows the complete tail.
void finish_shot_plot(HomeWidgets& w);

// Unwired mode's always-on capture: sample (t, weight, flow) into the shot ring
// with ABSOLUTE tick stamps while the live sweep runs, so a retroactively
// detected shot's data already exists at review time. Call from the same fast
// path as flow_graph_tick whenever brew mode is unwired and the plot is live;
// it self-resets when resuming after a review consumed the ring.
void unwired_ring_tick(HomeWidgets& w, const core::ScaleSnapshot& scale);

// Unwired mid-shot handoff: the moment the detector confirms a shot, hand the
// always-on ring to the LIVE shot plot — trim to [t_start, now], rebase in
// place (absolute -> shot-relative, raw -> shot grams via baseline_g), then
// keep feeding through shot_plot_tick exactly like a wired shot. t_start is
// the backdated shot start (lever-on) on the UI clock; lead_in_ms is how much
// of that is preinfusion (flow onset = t_start + lead_in_ms), used to sanitize
// pre-onset samples against tare/cup-placement steps in the ring.
void enter_shot_plot_live(HomeWidgets& w, uint32_t t_start, uint32_t lead_in_ms,
                          float baseline_g);

// Unwired review fallback: one-shot repaint of the ring as a shot-aligned
// frozen plot — x spans t_start to t_end (absolute ticks). baseline_g (the
// detector's untared start weight) is subtracted so weight mode shows shot
// grams; lead_in_ms sanitizes pre-onset samples like enter_shot_plot_live.
// Enters the frozen shot-plot state; leave it via end_shot_plot() as usual.
// Only used when the mid-shot handoff never ran (no canvas at detection) —
// the normal unwired path finishes via finish_shot_plot like wired.
void review_shot_plot(HomeWidgets& w, uint32_t t_start, uint32_t t_end,
                      uint32_t lead_in_ms, float baseline_g);

// Apply a smoothing-kernel weight (0/0.15/0.25/0.33); repaints the shot plot
// if one is on screen (live or frozen in review) so the change shows at once.
// Apply smoothing level 0..3 (Off / Light / Medium / Strong) to both graphs.
void set_shot_smoothing(HomeWidgets& w, int level);

// Apply the shot plot's X-window growth style 0..2 (Snap / Smooth /
// Continuous). Takes effect from the next live tick; no repaint here.
void set_shot_window_growth(HomeWidgets& w, int mode);

// Pulse the shot button a few times in the warn color — "look here first".
// Used when a paddle flip is swallowed during shot review (the button says
// Reset and must be dealt with before the next shot). No-op without a button.
void flash_shot_button(HomeWidgets& w);

// Unwired stop-early signal: pulse the paddle pill "Stop" in the warn color for
// a couple of seconds (with audible clicks on boards that have sound) — the
// running shot has reached the point where the auto-stop would fire; flip the
// physical paddle now. No-op without a pill.
void flash_stop_hint(HomeWidgets& w);

// Kill a stop-early flash mid-countdown (the shot ended — the signal must not
// keep telling the user to stop it). The next update_home repaints the pill.
void cancel_stop_flash(HomeWidgets& w);

// Start/stop the heating pulse on the Micra status dot(s). Idempotent: `on`
// with a live timer / `off` with none are no-ops. When it stops, the next
// update_home repaints the dot to the steady state color.
void set_heating_pulse(HomeWidgets& w, bool on);

// Shot review, legend in g/s: show the shot's average flow (yield over shot
// time, the figure History stores) with the average sign, instead of the last
// live sample, which is the tail of the ramp-down (issue #15). Call at the
// kReview freeze, after finish_shot_plot/review_shot_plot; a no-op unless the
// frozen shot plot is up. end_shot_plot clears it. < 0 = "--".
void set_review_avg_flow(HomeWidgets& w, float gps);

// Copy the stored shot samples (raw, unsmoothed) oldest-first into `out`.
// Call at the kReview freeze, AFTER finish_shot_plot/review_shot_plot: by then
// both wired and unwired rings hold shot-relative timestamps and net grams.
// Returns the number of samples written (<= max).
int export_shot_series(const HomeWidgets& w, core::ShotSample* out, int max);

}  // namespace ui
