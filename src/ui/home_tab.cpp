#include "ui/home_tab.h"

#include <cmath>
#include <cstdio>
#ifdef ESP_PLATFORM
#include <esp_heap_caps.h>
#endif

#include "core/dose.h"
#include "core/system.h"
#include <cstring>

#include "ui/theme.h"
#include "ui/units.h"
#include "ui/widgets.h"

namespace {

using ui::HomeWidgets;  // used by the flow-graph paint helpers below

void format_now(char* out, size_t n, float c, bool f) {
  std::snprintf(out, n, "%.1f %s", ui::temp_disp(c, f), ui::temp_unit(f));
}

// Flow strip chart. The plot scrolls right->left by wall-clock time (see
// flow_graph_tick) over kFlowWindowS seconds. The Y axis auto-ranges (per-mode
// default/floor, grows to the window peak, shrinks back with hysteresis).
constexpr int kFlowWindowS = 45;       // seconds spanned by the full plot width
// Pixels scrolled per re-blit. The whole-plot copy is the cost, so scrolling N px
// at 1/N the cadence keeps the same average speed for ~1/N the CPU (chunkier
// motion). 1 = smoothest/most expensive; bump to trade smoothness for CPU.
constexpr int kFlowStepPx = 1;
// We derive flow ourselves as the rate of weight gain (scales reliably stream
// weight, not flow). Measure it over this window of the weight history so per-
// sample jitter averages out instead of producing a spiky line.
// 750ms window: ~7 scale events at the Bookoo's 10Hz — enough that any real
// flow spans multiple resolution steps (no fake zero-dips down to ~0.13 g/s),
// while reacting twice as fast as the earlier 1.5s window.
constexpr uint32_t kFlowRateWindowMs = 750;   // trailing derivative window
constexpr uint32_t kFlowHistSampleMs = 50;    // weight-history sampling cadence
constexpr float kFlowMinSpanS = 0.4f;         // need this much history for a rate
constexpr uint32_t kShotSampleMs = 100;       // shot-plot cadence == scale event rate
constexpr uint32_t kShotMinWindowMs = 15000;   // shot plot's smallest X window
constexpr uint32_t kShotWindowStepMs = 15000;  // window grows in snaps (stable mapping
                                               // between snaps -> cheap edge painting):
                                               // 15s -> 30s -> 45s -> 60s, wide enough
                                               // that the rescale stays infrequent
constexpr uint32_t kShotMaxWindowMs = 60000;   // then the window slides
constexpr uint32_t kShotSlideStepMs = 2000;   // past the cap, the slide also snaps
// Window-growth styles (IDisplaySettings::shot_window_growth): 0 = Snap (the
// stepped windows above, painted incrementally), 1 = Smooth (the same steps,
// each eased over kShotTweenMs), 2 = Continuous (the default: window ==
// elapsed past the minimum, so the trace always fills the width; past the cap
// the start slides continuously). ANY mapping change is a full canvas
// repaint, so Smooth pays for ~kShotTweenMs per step and Continuous for the
// whole shot past 15 s — both rate-capped to one remap per kShotRemapMinMs
// (motion is sub-pixel per frame anyway; this is the perf knob).
constexpr uint32_t kShotTweenMs = 1500;
constexpr uint32_t kShotRemapMinMs = 50;
// Oscilloscope mode: blank columns kept just ahead of the write head so the sweep
// point reads clearly (fresh trace behind it, gap in front).
constexpr int kFlowScopeGapPx = 4;

// Modes: 0 = flow rate (g/s), 1 = weight (g), 2 = the BENCH scale's weight (g)
// — the swap card's BENCH side (or a bench-only setup). Each has a unit + a
// default axis full-scale, which is also the floor the axis shrinks back to.
const char* flow_unit(int mode) { return mode == 0 ? "g/s" : "g"; }
float flow_default_max(int mode) {
  return mode == 2 ? 30.0f : mode == 1 ? 10.0f : 6.0f;
}

// Smallest "nice" axis >= v for the mode (a multiple of 3 so the labels at
// thirds stay whole), floored at the mode default. The bench scale ranges
// from a cup of beans to a full milk jug: its step grows with the value (30 g
// to 300, 150 g to 1500, then 750) so the labels stay round at every size.
float flow_nice_max(int mode, float v) {
  const float floor = flow_default_max(mode);
  if (v <= floor) return floor;
  float step;
  if (mode == 2) step = v <= 300.0f ? 30.0f : v <= 1500.0f ? 150.0f : 750.0f;
  else step = (mode == 1) ? 15.0f : 3.0f;  // multiples of 3 -> clean thirds
  return step * std::ceil(v / step);
}

// "No data" marker for a ring column (the series' scale was disconnected
// when that column was written): the pen lifts over it instead of plotting 0.
constexpr float kFlowNoData = -1.0e30f;
inline bool flow_gap(float v) { return v <= -1.0e29f || std::isnan(v); }

// Map a value to a canvas row against the current axis: 0 = top = ymax, h-1 = 0.
// Returns a float row: the fractional part carries sub-pixel position, which the
// anti-aliased segment renderer turns into edge coverage instead of a whole-pixel
// jump (a hard 1px line visibly "steps" as the plot scrolls).
float flow_row(float v, int h, float ymax) {
  if (v < 0.0f) v = 0.0f;
  float frac = (ymax > 0.0f) ? v / ymax : 0.0f;
  if (frac > 1.0f) frac = 1.0f;
  float y = (1.0f - frac) * static_cast<float>(h - 1);
  if (y < 0.0f) y = 0.0f;
  if (y > static_cast<float>(h - 1)) y = static_cast<float>(h - 1);
  return y;
}

// Alpha-blend src over dst in RGB565 (a = 0..255). Integer per-channel mix; cheap
// enough for the few edge pixels per column the AA renderer touches.
uint16_t blend565(uint16_t dst, uint16_t src, uint8_t a) {
  const uint32_t sr = (src >> 11) & 0x1F, sg = (src >> 5) & 0x3F, sb = src & 0x1F;
  const uint32_t dr = (dst >> 11) & 0x1F, dg = (dst >> 5) & 0x3F, db = dst & 0x1F;
  const uint32_t r = (sr * a + dr * (255 - a)) / 255;
  const uint32_t g = (sg * a + dg * (255 - a)) / 255;
  const uint32_t b = (sb * a + db * (255 - a)) / 255;
  return static_cast<uint16_t>((r << 11) | (g << 5) | b);
}

// Repaint one canvas column to the background + a mid gridline (half scale) so the
// sweep leaves a clean grid behind it. Writes the RGB565 buffer directly
// (lv_canvas_set_px is far too slow per-pixel).
void clear_flow_column(HomeWidgets& w, int x) {
  const uint16_t bg = lv_color_to_u16(lv_color_hex(ui::theme::card()));
  const uint16_t grid = lv_color_to_u16(lv_color_hex(ui::theme::scrollbar()));
  uint16_t* col = w.flow_buf + x;
  for (int y = 0; y < w.flow_h; ++y) col[y * w.flow_stride] = bg;
  for (int t = 1; t <= 2; ++t) {  // gridlines at 1/3 and 2/3 of full scale
    const int gy = w.flow_h * t / 3;
    if (gy >= 0 && gy < w.flow_h) col[gy * w.flow_stride] = grid;
  }
}

// Trace colors. Bright = the accent; dim = the accent faded toward the plot
// background, used for the aged (previous-sweep) trace in oscilloscope mode so the
// fresh sweep edge stands out against it.
uint16_t flow_bright_color() {
  return lv_color_to_u16(lv_color_hex(ui::theme::accent()));
}
uint16_t flow_dim_color() {
  const lv_color_t a = lv_color_hex(ui::theme::accent());
  const lv_color_t bg = lv_color_hex(ui::theme::card());
  return lv_color_to_u16(lv_color_mix(a, bg, 100));  // ~40% accent over the bg
}
// The bench series' colours, the same two tones in the theme's bench role.
uint16_t bench_bright_color() {
  return lv_color_to_u16(lv_color_hex(ui::theme::bench()));
}
uint16_t bench_dim_color() {
  const lv_color_t a = lv_color_hex(ui::theme::bench());
  const lv_color_t bg = lv_color_hex(ui::theme::card());
  return lv_color_to_u16(lv_color_mix(a, bg, 100));
}

// Fill the area under the line in column x with a translucent wash of the trace
// color (~40% over the plot background). Painted after the column clear and
// before the line, so the line's AA feather blends onto the fill seamlessly.
// Gridline rows get the wash blended over the gridline color so the grid stays
// readable through the fill. `prev_y` is the series' pen row (-1 = up): the
// espresso trace keeps it in flow_prev_y, the bench trace in bench_prev_y.
void fill_flow_below(HomeWidgets& w, int x, float yf, uint16_t trace_color, float prev_y) {
  const float y0f = (prev_y < 0.0f) ? yf : prev_y;
  const float b = (y0f < yf ? yf : y0f);  // bottom of the line span at this column
  int start = static_cast<int>(b) + 1;
  if (start < 0) start = 0;
  if (start >= w.flow_h) return;
  // Composited over whatever the column holds — the cleared background, a
  // gridline, or the OTHER series' wash where two scales share the plot —
  // so a second fill never covers a first line. Over a cleared column this
  // is the same ~40% wash as before.
  uint16_t* col = w.flow_buf + x;
  for (int yy = start; yy < w.flow_h; ++yy) {
    uint16_t* px = col + static_cast<size_t>(yy) * w.flow_stride;
    *px = blend565(*px, trace_color, 102);
  }
}
void fill_flow_below(HomeWidgets& w, int x, float yf, uint16_t trace_color) {
  fill_flow_below(w, x, yf, trace_color, w.flow_prev_y);
}

// Draw the flow line into column x in `color`: a vertical run joining the previous
// pen row to the new one, so consecutive samples connect into a continuous line.
// Anti-aliased: the run covers [lo, hi] with a half-pixel of feather each side,
// and each row is painted at its fractional coverage (blended over what's already
// in the column). Sub-pixel motion then reads as intensity easing instead of the
// line snapping a whole pixel per step.
void draw_flow_segment(HomeWidgets& w, int x, float yf, uint16_t color, float prev_y) {
  // Line thickness: the trace reads as ~2*halfwidth px (solid core + one
  // feathered row each side). Scaled so the trace keeps its physical weight on
  // high-DPI panels.
  const float kHalfWidth = 1.25f * ui::scale();
  const float y0f = (prev_y < 0.0f) ? yf : prev_y;
  const float a = (y0f < yf ? y0f : yf) - kHalfWidth;
  const float b = (y0f < yf ? yf : y0f) + kHalfWidth;
  uint16_t* col = w.flow_buf + x;
  int lo = static_cast<int>(a);      // first candidate row (a >= -0.75 -> lo >= -1)
  int hi = static_cast<int>(b + 1.0f);
  if (lo < 0) lo = 0;
  if (hi >= w.flow_h) hi = w.flow_h - 1;
  for (int yy = lo; yy <= hi; ++yy) {
    // Coverage of pixel row [yy-0.5, yy+0.5] by the span [a, b], 0..1.
    float ov = (b < yy + 0.5f ? b : yy + 0.5f) - (a > yy - 0.5f ? a : yy - 0.5f);
    if (ov <= 0.0f) continue;
    if (ov > 1.0f) ov = 1.0f;
    uint16_t* px = col + static_cast<size_t>(yy) * w.flow_stride;
    if (ov >= 0.996f) {
      *px = color;
    } else {
      *px = blend565(*px, color, static_cast<uint8_t>(ov * 255.0f + 0.5f));
    }
  }
}
void draw_flow_segment(HomeWidgets& w, int x, float yf, uint16_t color) {
  draw_flow_segment(w, x, yf, color, w.flow_prev_y);
}

// Update the three dynamic Y labels (max, 2max/3, max/3, top->down) on a
// rescale — the left axis for the active series, and in beside mode the
// right axis for the bench series.
void set_flow_ylabels(HomeWidgets& w) {
  for (int i = 0; i < 3; ++i) {
    if (w.flow_ylabels[i] != nullptr) {
      const float v = w.flow_ymax * static_cast<float>(3 - i) / 3.0f;
      lv_label_set_text_fmt(w.flow_ylabels[i], "%d", static_cast<int>(v + 0.5f));
    }
    if (w.flow_ylabels_r[i] != nullptr) {
      const float v = w.bench_ymax * static_cast<float>(3 - i) / 3.0f;
      lv_label_set_text_fmt(w.flow_ylabels_r[i], "%d", static_cast<int>(v + 0.5f));
    }
  }
}

// Width of `text` with every digit replaced by the font's widest digit, so
// readings with the same digit count measure the same and a box sized from
// it only moves when the digit count does (a box that twitched by a pixel
// or two with each reading — owner, 2026-11-04).
int32_t shaped_width(const lv_font_t* font, const char* text) {
  static const lv_font_t* s_font = nullptr;  // the widest digit, per font
  static char s_wide = '8';
  if (font != s_font) {
    s_font = font;
    int best = 0;
    for (char d = '0'; d <= '9'; ++d) {
      const char one[2] = {d, 0};
      lv_point_t sz;
      lv_text_get_size(&sz, one, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
      if (sz.x > best) { best = sz.x; s_wide = d; }
    }
  }
  char shape[32];
  size_t i = 0;
  for (; text[i] != 0 && i + 1 < sizeof(shape); ++i)
    shape[i] = (text[i] >= '0' && text[i] <= '9') ? s_wide : text[i];
  shape[i] = 0;
  lv_point_t sz;
  lv_text_get_size(&sz, shape, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
  return sz.x;
}

void set_width_if_changed(lv_obj_t* obj, int32_t width) {
  if (lv_obj_get_style_width(obj, LV_PART_MAIN) != width) lv_obj_set_width(obj, width);
}

// The legend's rows are dot, value, unit. The values sit right-aligned in
// ONE box shared by both rows, sized to the wider reading's shape and never
// narrower than the mode's usual widest reading ("88.8" in g/s, "888.8" in
// g), so the decimal points and last digits line up and the units start at
// the same x: the two "g" stand in a column and the unit never shifts while
// the number grows into the room on its left (owner, 2026-11-05).
void update_flow_legend(HomeWidgets& w) {
  if (w.flow_value_label == nullptr) return;
  const bool bench_active = w.flow_mode == 2;
  char v1[16], v2[16];
  const float v = bench_active ? w.legend_bench_g : (w.flow_mode == 1 ? w.legend_g : w.legend_gps);
  // Frozen review in g/s: the value is the shot's average (set_review_avg_flow)
  // and carries the average sign. shot_exact_fit marks the frozen plot.
  const bool review_avg = w.flow_mode == 0 && w.flow_shot_plot && w.shot_exact_fit;
  if (v < 0.0f) std::snprintf(v1, sizeof(v1), "--");
  else std::snprintf(v1, sizeof(v1), review_avg ? "\xC3\x98 %.1f" : "%.1f", static_cast<double>(v));
  const lv_font_t* font = lv_obj_get_style_text_font(w.flow_value_label, LV_PART_MAIN);
  int32_t width = shaped_width(font, v1);
  const int32_t floor1 = shaped_width(font, w.flow_mode == 0 ? "88.8" : "888.8");
  if (floor1 > width) width = floor1;
  if (w.flow_value_label2 != nullptr) {
    if (w.legend_bench_g < 0.0f) std::snprintf(v2, sizeof(v2), "--");
    else std::snprintf(v2, sizeof(v2), "%.1f", static_cast<double>(w.legend_bench_g));
    if (!w.bench_legend_hidden) {  // a hidden row doesn't size the shared box
      const int32_t w2 = shaped_width(font, v2);
      const int32_t floor2 = shaped_width(font, "888.8");
      if (w2 > width) width = w2;
      if (floor2 > width) width = floor2;
    }
  }
  set_width_if_changed(w.flow_value_label, width);
  ui::set_text(w.flow_value_label, v1);
  ui::set_text(w.flow_unit_label, flow_unit(w.flow_mode));
  if (w.flow_legend_dot != nullptr)
    ui::set_bg_color(w.flow_legend_dot,
                     bench_active ? ui::theme::bench() : ui::theme::accent());
  if (w.flow_value_label2 != nullptr) {
    set_width_if_changed(w.flow_value_label2, width);
    ui::set_text(w.flow_value_label2, v2);
    ui::set_text(w.flow_unit_label2, "g");
  }
  if (w.flow_legend_dot2 != nullptr) ui::set_bg_color(w.flow_legend_dot2, ui::theme::bench());
}

// The value ring for the current mode (weight in g, flow rate in g/s, or the
// bench weight in g).
float* flow_active_ring(HomeWidgets& w) {
  if (w.flow_mode == 2) return w.bench_weights;
  return (w.flow_mode == 1) ? w.flow_weights : w.flow_flows;
}

// Paint column x of the live sweep from the rings: the bench series first
// (beside mode: under the espresso trace, against bench_ymax) then the active
// series against flow_ymax. A column whose series has no data lifts that pen.
// `dim` = the aged previous sweep in scope mode.
void paint_flow_column(HomeWidgets& w, int x, bool dim) {
  clear_flow_column(w, x);
  // Both fills first, then both lines, so neither line hides under the
  // other's wash (the fills composite, see fill_flow_below).
  const bool overlay = w.bench_overlay && w.bench_weights != nullptr && w.flow_mode != 2;
  float by = -1.0f;
  uint16_t bc = 0;
  if (overlay) {
    const float bv = w.bench_weights[x];
    if (!flow_gap(bv)) {
      by = flow_row(bv, w.flow_h, w.bench_ymax);
      bc = dim ? bench_dim_color() : bench_bright_color();
      fill_flow_below(w, x, by, bc, w.bench_prev_y);
    }
  }
  const float* ring = flow_active_ring(w);
  const float v = ring != nullptr ? ring[x] : kFlowNoData;
  float y = -1.0f;
  uint16_t c = 0;
  if (!flow_gap(v)) {
    y = flow_row(v, w.flow_h, w.flow_ymax);
    const bool bench_series = w.flow_mode == 2;
    c = bench_series ? (dim ? bench_dim_color() : bench_bright_color())
                     : (dim ? flow_dim_color() : flow_bright_color());
    fill_flow_below(w, x, y, c, w.flow_prev_y);
  }
  if (overlay) {
    if (by >= 0.0f) draw_flow_segment(w, x, by, bc, w.bench_prev_y);
    w.bench_prev_y = by;  // -1 = gap: pen up
  }
  if (y >= 0.0f) draw_flow_segment(w, x, y, c, w.flow_prev_y);
  w.flow_prev_y = y;
}

// Scope mode: blank the gap just ahead of the write head at column c.
void clear_flow_scope_gap(HomeWidgets& w, int c) {
  for (int g = 1; g <= kFlowScopeGapPx; ++g) {
    int gc = c + g;
    if (gc >= w.flow_w) gc -= w.flow_w;
    clear_flow_column(w, gc);
  }
}

// Redraw the whole plot from the value rings at the current axes — used when
// an axis rescales or the unit toggles (the pixels already drawn are at the old
// scale / other unit). Column x maps to screen-x in both styles; in scope mode the
// oldest sample sits just after the cursor, so we lift the pens there to avoid a
// false vertical line across the newest/oldest seam.
void redraw_flow_from_ring(HomeWidgets& w) {
  const float* ring = flow_active_ring(w);
  const int seam = w.flow_scope_mode ? (w.flow_cursor + 1) % w.flow_w : -1;
  w.flow_prev_y = -1;
  w.bench_prev_y = -1;
  for (int x = 0; x < w.flow_w; ++x) {
    if (x == seam) {  // pen up: don't connect across the sweep seam
      w.flow_prev_y = -1;
      w.bench_prev_y = -1;
    }
    // Scope mode: columns past the cursor belong to the previous sweep -> dim them.
    paint_flow_column(w, x, w.flow_scope_mode && x > w.flow_cursor);
  }
  // Leave the pens at the LIVE head, not the ring's last column. In scope mode
  // the last column is the previous sweep's tail (usually ~0): a mid-sweep
  // rescale that returned with the pen there made the next painted column draw
  // a phantom vertical stab down to zero (baked into the canvas, absent from
  // the ring — the "line to zero and back" artifact).
  if (w.flow_scope_mode) {
    const float v = ring != nullptr ? ring[w.flow_cursor] : kFlowNoData;
    w.flow_prev_y = flow_gap(v) ? -1 : flow_row(v, w.flow_h, w.flow_ymax);
    if (w.bench_overlay && w.bench_weights != nullptr) {
      const float bv = w.bench_weights[w.flow_cursor];
      w.bench_prev_y = flow_gap(bv) ? -1 : flow_row(bv, w.flow_h, w.bench_ymax);
    }
  }
}

// Peak of a ring, ignoring no-data columns.
float ring_peak(const float* ring, int n) {
  float m = 0.0f;
  if (ring == nullptr) return m;
  for (int x = 0; x < n; ++x)
    if (!flow_gap(ring[x]) && ring[x] > m) m = ring[x];
  return m;
}

// Invalidate `n` plot columns starting at screen-column c0 (wrapping past the right
// edge), mapped to the canvas's absolute box. In scope mode n is tiny, so LVGL
// renders + flushes only that band instead of the whole plot.
void invalidate_flow_span(HomeWidgets& w, int c0, int n) {
  if (w.flow_canvas == nullptr || n <= 0) return;
  if (n > w.flow_w) n = w.flow_w;
  lv_area_t box;
  lv_obj_get_coords(w.flow_canvas, &box);
  while (n > 0) {
    const int start = ((c0 % w.flow_w) + w.flow_w) % w.flow_w;
    int run = w.flow_w - start;  // stop at the right edge; the loop handles the wrap
    if (run > n) run = n;
    lv_area_t a = {box.x1 + start, box.y1, box.x1 + start + run - 1, box.y2};
    lv_obj_invalidate_area(w.flow_canvas, &a);
    c0 = start + run;
    n -= run;
  }
}

// The styled (empty) flow-graph card. The canvas that fills it is created later
// by populate_flow_graph — only once every sibling exists and the layout is
// final, so the content box we measure is the real one. Returns the card.
// `right_axis`: leave room for the bench series' own Y labels on the right
// (beside mode: two series, two scales).
lv_obj_t* make_flow_graph_card(lv_obj_t* parent, bool right_axis = false) {
  lv_obj_t* card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(card, lv_pct(100));
  lv_obj_set_flex_grow(card, 1);  // hero: take the vertical space left over
  lv_obj_set_style_bg_color(card, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, ui::dp(16), 0);
  lv_obj_set_style_pad_left(card, ui::dp(30), 0);    // Y labels
  lv_obj_set_style_pad_bottom(card, ui::dp(22), 0);  // X labels
  lv_obj_set_style_pad_top(card, ui::dp(18), 0);
  lv_obj_set_style_pad_right(card, ui::dp(right_axis ? 36 : 12), 0);
  return card;
}

// A small coloured dot (a legend swatch, a status light).
lv_obj_t* make_dot(lv_obj_t* parent, int size, uint32_t color) {
  lv_obj_t* dot = lv_obj_create(parent);
  lv_obj_remove_style_all(dot);
  lv_obj_set_size(dot, size, size);
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(dot, lv_color_hex(color), 0);
  return dot;
}

// A flow-rate (g/s) sweep graph: a canvas we paint one column at a time as time
// passes (see flow_graph_tick), with static X/Y axis labels drawn once. Cheap to
// animate — only the new column is repainted per step, not the whole plot. Must
// be called after the tab's layout is final (see make_flow_graph_card).
void populate_flow_graph(lv_obj_t* card, HomeWidgets& out) {
  int pw = lv_obj_get_content_width(card);
  int ph = lv_obj_get_content_height(card);
  if (pw < 16) pw = 16;
  if (ph < 16) ph = 16;

  const uint32_t stride_bytes = lv_draw_buf_width_to_stride(pw, LV_COLOR_FORMAT_RGB565);
  ui::flow_buf_alloc(out, stride_bytes * static_cast<size_t>(ph));
  // Evidence for "the graph is just an empty box" (owner, X-8, 2026-11-01,
  // after switching Bench scale on Home): the size the card had at build
  // and whether the canvas got its buffer. A 16x16 means the layout wasn't
  // final; a null buffer means the LVGL pool refused ~pw*ph*2 bytes.
  if (core::log_detail() || out.flow_buf == nullptr)
    core::logf("graph: canvas %dx%d (%u B) %s\n", pw, ph,
               static_cast<unsigned>(stride_bytes * static_cast<size_t>(ph)),
               out.flow_buf != nullptr ? "ok" : "NO BUFFER");
  if (out.flow_buf == nullptr) return;  // OOM: no graph (flow_canvas stays null)

  lv_obj_t* canvas = lv_canvas_create(card);
  lv_canvas_set_buffer(canvas, out.flow_buf, pw, ph, LV_COLOR_FORMAT_RGB565);
  lv_obj_align(canvas, LV_ALIGN_TOP_LEFT, 0, 0);  // fills the content box
  out.flow_canvas = canvas;
  out.flow_w = pw;
  out.flow_h = ph;
  out.flow_stride = static_cast<int>(stride_bytes / sizeof(uint16_t));
  out.flow_prev_y = -1;
  out.bench_prev_y = -1;
  out.flow_tick = 0;
  out.flow_accum_ms = 0;
  // The series on show: the espresso trace in g/s, or — on the BENCH side of
  // the swap card / a bench-only setup — the bench weight (mode 2). Beside
  // mode overlays the bench series on the espresso trace instead.
  out.flow_mode_saved = 0;
  out.flow_mode = (out.bench_only || (out.bench_mode == 0 && out.bench_side)) ? 2 : 0;
  out.bench_overlay = out.bench_enabled && !out.bench_only && out.bench_mode == 1;
  out.flow_ymax = flow_default_max(out.flow_mode);
  out.bench_ymax = flow_default_max(2);
  // Live-sweep pacing. Raw = the kFlowWindowS design window spread over the
  // plot width. When that lands NEAR LVGL's refresh period (the 800x480
  // boards: ~60ms/px vs the 33ms refresh grid), the two clocks alias — the
  // move/stall pattern of presented frames drifts phase and repeats at ~1Hz,
  // perceived as rhythmic "pumping" of the scroll. Quantizing the pace to an
  // exact multiple of the refresh period (1px per N refreshes) removes the
  // beat entirely; boards whose raw pace is already below 1.5 periods (the
  // 5"/7B: ~41/47ms) keep it — a forced 33 would visibly change their scroll
  // speed. The labels are derived from the ACTUAL resulting window below.
  {
    const uint32_t raw = static_cast<uint32_t>(kFlowWindowS) * 1000u /
                         static_cast<uint32_t>(pw);
    const uint32_t refr = LV_DEF_REFR_PERIOD;
    uint32_t px_ms = raw;
    if (raw >= refr + refr / 2)
      px_ms = ((raw + refr / 2) / refr) * refr;  // nearest multiple of refr
    out.flow_px_ms = px_ms < 1 ? 1 : px_ms;
    out.flow_win_s = static_cast<int>(
        (static_cast<uint64_t>(pw) * out.flow_px_ms + 500) / 1000);
  }
  out.flow_weights = static_cast<float*>(lv_malloc(static_cast<size_t>(pw) * sizeof(float)));
  out.flow_flows = static_cast<float*>(lv_malloc(static_cast<size_t>(pw) * sizeof(float)));
  // The bench ring only where a bench scale is drawn (modes 2 / overlay): one
  // more float per column (~2.6 KB at 800x480) from the same pool.
  const bool want_bench_ring = out.bench_enabled;
  out.bench_weights = want_bench_ring ? static_cast<float*>(
                                            lv_malloc(static_cast<size_t>(pw) * sizeof(float)))
                                      : nullptr;
  if (out.flow_weights == nullptr || out.flow_flows == nullptr ||
      (want_bench_ring && out.bench_weights == nullptr)) {  // OOM: tick no-ops
    core::logf("graph: ring allocation failed (%d columns, bench ring %s)\n", pw,
               want_bench_ring ? "wanted" : "not wanted");
    if (out.flow_weights != nullptr) lv_free(out.flow_weights);
    if (out.flow_flows != nullptr) lv_free(out.flow_flows);
    if (out.bench_weights != nullptr) lv_free(out.bench_weights);
    out.flow_weights = out.flow_flows = out.bench_weights = nullptr;
    return;
  }
  for (int x = 0; x < pw; ++x) {
    out.flow_weights[x] = out.flow_flows[x] = kFlowNoData;
    if (out.bench_weights != nullptr) out.bench_weights[x] = kFlowNoData;
  }

  for (int x = 0; x < pw; ++x) clear_flow_column(out, x);  // background + gridlines

  // Legend chip in the plot's top-left corner (clear of the Y-label column,
  // which sits in the left margin): a coloured dot + the unit per series. Tap
  // flips the espresso trace g/s <-> g, re-scaling and redrawing the existing
  // trace in the new unit; the bench entry is always grams.
  // The top-left block is a column: the dose chip (when there is a dose)
  // ABOVE the legend, both boxes flush left. Two boxes because they are two
  // controls — the x on the chip clears the dose, a tap on the legend flips
  // the unit — and because each box starting at the left edge keeps the
  // longest line (the review's "in / out / ratio") clear of the bench axis
  // in the beside layout (owner, 2026-11-01).
  lv_obj_t* legend_row = lv_obj_create(card);
  lv_obj_remove_style_all(legend_row);
  lv_obj_remove_flag(legend_row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(legend_row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(legend_row, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(legend_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_row(legend_row, ui::dp(4), 0);
  lv_obj_align(legend_row, LV_ALIGN_TOP_LEFT, ui::dp(6), ui::dp(6));
  lv_obj_t* btn = lv_button_create(legend_row);
  lv_obj_remove_style_all(btn);
  lv_obj_set_style_bg_color(btn, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(btn, LV_OPA_70, 0);
  lv_obj_set_style_radius(btn, ui::dp(8), 0);
  lv_obj_set_style_pad_hor(btn, ui::dp(12), 0);
  lv_obj_set_style_pad_ver(btn, ui::dp(7), 0);
  lv_obj_set_style_pad_column(btn, ui::dp(8), 0);
  lv_obj_set_size(btn, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  // Two entries (beside the graph) stack one per row, dots and values
  // flush left.
  lv_obj_t* entry1 = btn;
  if (out.bench_overlay) {
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);  // rows flush left: the dots line up (owner)
    lv_obj_set_style_pad_row(btn, ui::dp(2), 0);
    lv_obj_set_style_pad_ver(btn, ui::dp(4), 0);
    auto entry = [&]() {
      lv_obj_t* e = lv_obj_create(btn);
      lv_obj_remove_style_all(e);
      lv_obj_remove_flag(e, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_add_flag(e, LV_OBJ_FLAG_EVENT_BUBBLE);  // the tap reaches the button
      lv_obj_set_size(e, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(e, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(e, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_column(e, ui::dp(8), 0);
      return e;
    };
    entry1 = entry();
  }
  // A legend row: dot, the reading right-aligned in the shared value box,
  // the unit left-aligned a fixed gap after it (see update_flow_legend).
  auto legend_labels = [&](lv_obj_t* row, lv_obj_t*& value, lv_obj_t*& unit) {
    value = lv_label_create(row);
    lv_obj_set_style_text_color(value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(value, ui::font_dp(20), 0);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    unit = lv_label_create(row);
    lv_obj_set_style_text_color(unit, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(unit, ui::font_dp(20), 0);
    lv_obj_set_style_margin_left(unit, -ui::dp(3), 0);  // value-to-unit gap narrower than dot-to-value
  };
  out.flow_legend_dot = make_dot(entry1, ui::dp(10), ui::theme::accent());
  legend_labels(entry1, out.flow_value_label, out.flow_unit_label);
  // The espresso row's value can carry the average sign (shot review).
  lv_obj_set_style_text_font(out.flow_value_label, ui::font_avg_dp(20), 0);
  out.flow_unit_btn = btn;
  if (out.bench_overlay) {
    lv_obj_t* entry2 = lv_obj_create(btn);
    lv_obj_remove_style_all(entry2);
    lv_obj_remove_flag(entry2, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(entry2, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(entry2, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(entry2, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(entry2, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(entry2, ui::dp(8), 0);
    out.flow_legend_dot2 = make_dot(entry2, ui::dp(10), ui::theme::bench());
    legend_labels(entry2, out.flow_value_label2, out.flow_unit_label2);
  }
  update_flow_legend(out);

  // The dose chip, above the legend: same shell, no dot (the legend's
  // amber dot already names the bench series; the ratio is amber itself —
  // owner, 2026-11-01), built up by set_dose_chip (in -> placeholder out ->
  // out + ratio). Hidden until a dose is staged; only its x is a control
  // (the chip body is inert, so a tap meant for the legend that lands high
  // does nothing).
  {
    lv_obj_t* chip = lv_obj_create(legend_row);
    lv_obj_remove_style_all(chip);
    lv_obj_remove_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
    // Clickable with no handler: the body swallows a tap. Since the plot under
    // it takes taps (pause), a miss beside the x must not fall through to it.
    lv_obj_move_to_index(chip, 0);  // on top of the legend
    lv_obj_set_style_bg_color(chip, lv_color_hex(ui::theme::bg()), 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_70, 0);
    lv_obj_set_style_radius(chip, ui::dp(8), 0);
    lv_obj_set_style_pad_hor(chip, ui::dp(12), 0);
    lv_obj_set_style_pad_ver(chip, ui::dp(7), 0);
    lv_obj_set_style_pad_column(chip, ui::dp(8), 0);
    lv_obj_set_size(chip, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(chip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(chip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    auto label = [&](uint32_t color, int size) {
      lv_obj_t* l = lv_label_create(chip);
      lv_label_set_text(l, "");
      lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
      lv_obj_set_style_text_font(l, ui::font_dp(size), 0);
      return l;
    };
    const int chip_font = 20;  // the legend stacks beside the graph, so the chip keeps its size
    out.dose_in_label = label(ui::theme::text(), chip_font);
    out.dose_out_label = label(ui::theme::muted(), chip_font);
    lv_obj_set_style_pad_left(out.dose_out_label, ui::dp(6), 0);
    out.dose_ratio_label = label(ui::theme::bench(), chip_font);
    lv_obj_set_style_pad_left(out.dose_ratio_label, ui::dp(6), 0);
    out.dose_x_label = label(ui::theme::muted(), 14);
    lv_label_set_text(out.dose_x_label, LV_SYMBOL_CLOSE);
    lv_obj_add_flag(out.dose_x_label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(out.dose_x_label, ui::dp(12));  // a thumb-sized target
    lv_obj_add_flag(chip, LV_OBJ_FLAG_HIDDEN);
    out.dose_chip = chip;
    out.dose_chip_state = 0;
  }

  // Four Y labels (0, max/3, 2max/3, max) in the left margin, aligned to the plot
  // rows. The top three are dynamic (updated on rescale); the bottom "0" is static.
  auto make_ylabel = [&](int y, bool right) {
    lv_obj_t* l = lv_label_create(card);
    lv_obj_set_style_text_color(l, lv_color_hex(right ? ui::theme::bench() : ui::theme::muted()), 0);
    lv_obj_set_style_text_font(l, ui::font_dp(14), 0);
    if (right) lv_obj_align(l, LV_ALIGN_TOP_RIGHT, ui::dp(30), y - ui::dp(8));
    else lv_obj_align(l, LV_ALIGN_TOP_LEFT, ui::dp(-26), y - ui::dp(8));
    return l;
  };
  for (int t = 0; t < 3; ++t) out.flow_ylabels[t] = make_ylabel(ph * t / 3, false);  // max..max/3
  lv_label_set_text(make_ylabel(ph, false), "0");                                     // bottom, static
  if (out.bench_overlay) {
    // The bench series' own axis on the right, in the bench colour so the
    // two scales can't be read against the wrong line.
    for (int t = 0; t < 3; ++t) out.flow_ylabels_r[t] = make_ylabel(ph * t / 3, true);
    out.flow_ylabel_r0 = make_ylabel(ph, true);
    lv_label_set_text(out.flow_ylabel_r0, "0");
  }
  set_flow_ylabels(out);

  // Static X age labels (window..now) below the plot — meaningful only in scroll
  // mode, where screen-x maps to a fixed age (right edge = now).
  for (int t = 0; t <= 3; ++t) {
    lv_obj_t* xl = lv_label_create(card);
    const int secs = out.flow_win_s * (3 - t) / 3;
    if (secs == 0) lv_label_set_text(xl, "now");
    else lv_label_set_text_fmt(xl, "%ds", secs);
    lv_obj_set_style_text_color(xl, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(xl, ui::font_dp(14), 0);
    int x = pw * t / 3;
    if (t == 3) x -= ui::dp(24);
    else if (t > 0) x -= ui::dp(12);
    lv_obj_align(xl, LV_ALIGN_TOP_LEFT, x, ph + ui::dp(4));
    out.flow_xlabels[t] = xl;
  }

  // Scope-mode alternative: a single centered "<window> s" caption (x no longer maps
  // to age there — the sweep gap marks "now"). Hidden until scope mode is active.
  out.flow_xspan_label = lv_label_create(card);
  lv_label_set_text_fmt(out.flow_xspan_label, "%d s window", out.flow_win_s);
  lv_obj_set_style_text_color(out.flow_xspan_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.flow_xspan_label, ui::font_dp(14), 0);
  lv_obj_align(out.flow_xspan_label, LV_ALIGN_TOP_LEFT, pw / 2 - ui::dp(44), ph + ui::dp(4));
  lv_obj_add_flag(out.flow_xspan_label, LV_OBJ_FLAG_HIDDEN);

#ifndef ESP_PLATFORM
  // Sim only: seed a representative espresso flow curve into the rings so the graph
  // reads at a glance in the rendered PNGs. On hardware the plot starts empty. Weight
  // is the running integral of the flow rate, so a toggle to g renders coherently.
  const float dt = static_cast<float>(kFlowWindowS) / static_cast<float>(pw);  // s/column
  float wsum = 0.0f;  // accumulated weight (g)
  for (int x = 0; x < pw; ++x) {
    const float t = x / static_cast<float>(pw - 1);
    float f;  // g/s
    if (t < 0.18f) f = 2.7f * (t / 0.18f);          // pre-infuse ramp
    else if (t < 0.82f) f = 2.7f - 0.5f * ((t - 0.18f) / 0.64f);  // gentle decline
    else f = 2.2f * (1.0f - (t - 0.82f) / 0.18f);   // taper to 0
    wsum += f * dt;
    out.flow_flows[x] = f;
    out.flow_weights[x] = wsum;
    // Bench: a jug on the counter — a plateau, a pour, a second plateau.
    if (out.bench_weights != nullptr) {
      const float jug = 412.5f;
      out.bench_weights[x] = t < 0.35f   ? jug
                             : t < 0.55f ? jug + 180.0f * ((t - 0.35f) / 0.20f)
                                         : jug + 180.0f;
    }
  }
  if (out.bench_weights != nullptr) {
    out.bench_ymax = flow_nice_max(2, ring_peak(out.bench_weights, pw));
    if (out.flow_mode == 2) out.flow_ymax = out.bench_ymax;
    set_flow_ylabels(out);
  }
  // The legend's live values: a mid-shot column (the newest is the taper's 0).
  out.legend_gps = out.flow_flows[pw / 2];
  out.legend_g = out.flow_weights[pw / 2];
  out.legend_bench_g = out.bench_weights != nullptr ? out.bench_weights[pw - 1] : -1.0f;
  update_flow_legend(out);
  redraw_flow_from_ring(out);
#endif
}

const char* battery_icon(int pct) {
  if (pct >= 90) return LV_SYMBOL_BATTERY_FULL;
  if (pct >= 65) return LV_SYMBOL_BATTERY_3;
  if (pct >= 40) return LV_SYMBOL_BATTERY_2;
  if (pct >= 15) return LV_SYMBOL_BATTERY_1;
  return LV_SYMBOL_BATTERY_EMPTY;
}

// The level icon; "~" in front when the level is an estimate (a partner
// Umbra's frozen gauge) and the icon is all there is — with the percent
// beside it, the percent carries the one "~".
void set_batt_icon(lv_obj_t* label, int pct, bool estimated) {
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%s%s", estimated ? "~" : "", battery_icon(pct));
  ui::set_text(label, buf);
}

// The full-width power button at the bottom (both layouts).
void build_power_button(lv_obj_t* parent, int btn_h, const lv_font_t* btn_font,
                        ui::HomeWidgets& out) {
  out.power_btn = ui::make_button(parent);
  lv_obj_set_width(out.power_btn, lv_pct(100));
  lv_obj_set_height(out.power_btn, btn_h);
  lv_obj_set_style_radius(out.power_btn, ui::dp(14), 0);
  out.power_label = lv_label_create(out.power_btn);
  lv_obj_set_style_text_color(out.power_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.power_label, btn_font, 0);
  lv_obj_center(out.power_label);
}

// Power + Flush side by side (large layouts), mirroring the SCALE card's
// Connect + Tare pair. Both grow equally; update_home hides Flush — and lets
// Power take the whole row back — on boards with no drive line.
void build_micra_actions(lv_obj_t* parent, int btn_h, const lv_font_t* btn_font,
                         int gap, ui::HomeWidgets& out) {
  lv_obj_t* row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, gap, 0);

  build_power_button(row, btn_h, btn_font, out);
  lv_obj_set_width(out.power_btn, 0);
  lv_obj_set_flex_grow(out.power_btn, 1);

  out.flush_btn = ui::make_button(row);
  lv_obj_set_height(out.flush_btn, btn_h);
  lv_obj_set_width(out.flush_btn, 0);
  lv_obj_set_flex_grow(out.flush_btn, 1);
  lv_obj_set_style_radius(out.flush_btn, ui::dp(14), 0);
  lv_obj_set_style_opa(out.flush_btn, LV_OPA_40, LV_STATE_DISABLED);
  out.flush_label = lv_label_create(out.flush_btn);
  lv_obj_set_style_text_color(out.flush_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.flush_label, btn_font, 0);
  lv_obj_center(out.flush_label);
}

// A Tare button (icon + label). Returns it (the caller sizes/places it).
void build_tare_button(lv_obj_t* parent, const lv_font_t* font, ui::HomeWidgets& out) {
  out.tare_btn = ui::make_button(parent);
  lv_obj_set_style_bg_color(out.tare_btn, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_radius(out.tare_btn, ui::dp(14), 0);
  lv_obj_set_style_opa(out.tare_btn, LV_OPA_40, LV_STATE_DISABLED);  // scale gone / shot running
  out.tare_label = lv_label_create(out.tare_btn);
  lv_label_set_text(out.tare_label, LV_SYMBOL_LOOP "  Tare");
  lv_obj_set_style_text_color(out.tare_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.tare_label, font, 0);
  lv_obj_center(out.tare_label);
}

// ---- Large scale-aware layout: MICRA / SCALE device panels -----------------
// Two side-by-side cards replace the old top bar + brew/boiler/scale readout row.
// Each carries its OWN status line (so "Disconnected" is unambiguous), and the
// clock/battery move to the rail tray (see build_rail_tray). This whole section
// is large-screen + scale-enabled only; compact and the no-scale classic layout
// are untouched.

// A flex-column card that fills its share of the panel row.
lv_obj_t* make_panel_card(lv_obj_t* parent, int pad) {
  lv_obj_t* card = lv_obj_create(parent);
  lv_obj_remove_style_all(card);
  lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_height(card, lv_pct(100));
  lv_obj_set_flex_grow(card, 1);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                        LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_all(card, pad, 0);
  lv_obj_set_style_pad_row(card, pad, 0);
  lv_obj_set_style_bg_color(card, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, ui::dp(16), 0);
  return card;
}

// Panel header: caption on the left, a status dot on the right, with status text
// beside the dot unless out_status is null (compact cards are too narrow for it —
// the dot color carries the state there).
// `out_aux` (optional) receives a second muted caption-font label right after
// the caption — the MICRA card's auto-standby countdown — hidden until filled.
void make_panel_header(lv_obj_t* card, const char* caption, const lv_font_t* cap_font,
                       const lv_font_t* status_font, lv_obj_t** out_dot,
                       lv_obj_t** out_status, lv_obj_t** out_aux = nullptr) {
  lv_obj_t* hdr = lv_obj_create(card);
  lv_obj_remove_style_all(hdr);
  lv_obj_remove_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(hdr, lv_pct(100));
  lv_obj_set_height(hdr, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);

  lv_obj_t* cap_parent = hdr;
  if (out_aux != nullptr) {
    cap_parent = lv_obj_create(hdr);
    lv_obj_remove_style_all(cap_parent);
    lv_obj_remove_flag(cap_parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(cap_parent, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(cap_parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cap_parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(cap_parent, ui::dp(10), 0);
  }
  lv_obj_t* cap = lv_label_create(cap_parent);
  lv_label_set_text(cap, caption);
  lv_obj_set_style_text_color(cap, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(cap, cap_font, 0);
  if (out_aux != nullptr) {
    lv_obj_t* aux = lv_label_create(cap_parent);
    lv_label_set_text(aux, "");
    lv_obj_set_style_text_color(aux, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(aux, cap_font, 0);
    lv_obj_add_flag(aux, LV_OBJ_FLAG_HIDDEN);
    *out_aux = aux;
  }

  lv_obj_t* sg = lv_obj_create(hdr);
  lv_obj_remove_style_all(sg);
  lv_obj_remove_flag(sg, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(sg, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(sg, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(sg, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(sg, ui::dp(8), 0);

  lv_obj_t* dot = lv_obj_create(sg);
  lv_obj_remove_style_all(dot);
  lv_obj_set_size(dot, ui::dp(12), ui::dp(12));
  lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
  *out_dot = dot;

  if (out_status != nullptr) {
    lv_obj_t* st = lv_label_create(sg);
    lv_obj_set_style_text_color(st, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(st, status_font, 0);
    *out_status = st;
  }
}

// A [-] value [+] stepper group: the two buttons flank a centered value label
// (the set point / target). Returns the label + buttons for updates + wiring.
void make_stepper_group(lv_obj_t* parent, int btn_size, const lv_font_t* symbol_font,
                        const lv_font_t* label_font, lv_obj_t** out_label,
                        lv_obj_t** out_minus, lv_obj_t** out_plus) {
  lv_obj_t* g = lv_obj_create(parent);
  lv_obj_remove_style_all(g);
  lv_obj_remove_flag(g, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(g, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(g, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(g, ui::dp(3), 0);
  // Sit a little below the value it adjusts: the value row gets breathing
  // room and the stepper shares the slack above the action buttons instead.
  lv_obj_set_style_margin_top(g, ui::dp(8), 0);
  *out_minus = ui::make_step_button(g, LV_SYMBOL_MINUS, btn_size, symbol_font);
  lv_obj_t* lbl = lv_label_create(g);
  // Fixed (not btn-relative) so the buttons hug the value at 14pt instead of
  // floating out; wide enough for the widest set value ("120 g" / "93.0°").
  lv_obj_set_width(lbl, ui::dp(46));  // stable width so the buttons don't shift on digit changes
  lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(lbl, label_font, 0);
  *out_plus = ui::make_step_button(g, LV_SYMBOL_PLUS, btn_size, symbol_font);
  *out_label = lbl;
}

// The two-column body of a device panel: columns fill it equally, packed to the
// top (so captions across both panels align) and centered horizontally.
lv_obj_t* make_panel_body(lv_obj_t* card) {
  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_flex_grow(row, 1);
  // The columns centre in the body; this matches the steppers' top margin so
  // the value row holds its place and only the steppers sit lower.
  lv_obj_set_style_pad_top(row, ui::dp(8), 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                        LV_FLEX_ALIGN_START);
  return row;
}

// One centered column (caption over value, then optional steppers below). Fills
// half the body. Returns the column so the caller can drop steppers into it.
lv_obj_t* make_panel_column(lv_obj_t* body, const char* caption, const lv_font_t* cap_font,
                            const lv_font_t* val_font, lv_obj_t** out_val) {
  lv_obj_t* col = lv_obj_create(body);
  lv_obj_remove_style_all(col);
  lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_grow(col, 1);
  lv_obj_set_height(col, lv_pct(100));
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(col, ui::dp(6), 0);
  lv_obj_t* cap = lv_label_create(col);
  lv_label_set_text(cap, caption);
  lv_obj_set_style_text_color(cap, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(cap, cap_font, 0);
  lv_obj_t* val = lv_label_create(col);
  lv_obj_set_style_text_color(val, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(val, val_font, 0);
  *out_val = val;
  return col;
}

// A small, muted sub-label (set point / target shown under a value). Returns it.
lv_obj_t* add_sub_label(lv_obj_t* parent, const lv_font_t* font) {
  lv_obj_t* l = lv_label_create(parent);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(l, font, 0);
  return l;
}

// A compact stat block: a "CAPTION ....... value" line (caption + value aligned on
// the same baseline), with a small grey sub-value (set point / target) right-
// aligned just beneath the value when out_sub is non-null. Blocks flex-grow so the
// card distributes them evenly. Returns the value label.
lv_obj_t* add_stat_row(lv_obj_t* card, const char* caption, const lv_font_t* cap_font,
                       const lv_font_t* val_font, lv_obj_t** out_sub) {
  lv_obj_t* outer = lv_obj_create(card);
  lv_obj_remove_style_all(outer);
  lv_obj_remove_flag(outer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(outer, lv_pct(100));
  lv_obj_set_flex_grow(outer, 1);
  lv_obj_set_flex_flow(outer, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(outer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END,
                        LV_FLEX_ALIGN_CENTER);  // block centered vertically; sub right-aligned

  lv_obj_t* line = lv_obj_create(outer);
  lv_obj_remove_style_all(line);
  lv_obj_remove_flag(line, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(line, lv_pct(100));
  lv_obj_set_height(line, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);  // caption + value share one line
  lv_obj_t* cap = lv_label_create(line);
  lv_label_set_text(cap, caption);
  lv_obj_set_style_text_color(cap, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(cap, cap_font, 0);
  lv_obj_t* val = lv_label_create(line);
  lv_obj_set_style_text_color(val, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(val, val_font, 0);

  if (out_sub != nullptr) *out_sub = add_sub_label(outer, cap_font);
  return val;
}

// Compact MICRA card: dot-only header + stacked BREW / STEAM rows, each with the
// set point in small grey beneath the live value (no steppers — adjust in Settings).
void build_compact_micra_card(lv_obj_t* parent, int pad, const lv_font_t* cap_font,
                              const lv_font_t* val_font, ui::HomeWidgets& out) {
  lv_obj_t* card = make_panel_card(parent, pad);
  make_panel_header(card, "MICRA", cap_font, cap_font, &out.micra_status_dot, nullptr,
                    &out.micra_timer_label);
  out.brew_value = add_stat_row(card, "BREW", cap_font, val_font, &out.brew_set);
  out.boiler_value = add_stat_row(card, "STEAM", cap_font, val_font, &out.boiler_set);
}

// Compact SCALE card: dot-only header + WEIGHT (with the target in small grey
// beneath, read-only — adjust in Scale settings) and TIMER.
void build_compact_scale_card(lv_obj_t* parent, int pad, const lv_font_t* cap_font,
                              const lv_font_t* val_font, ui::HomeWidgets& out) {
  lv_obj_t* card = make_panel_card(parent, pad);
  make_panel_header(card, "SCALE", cap_font, cap_font, &out.scale_status_dot, nullptr);
  out.scale_weight = add_stat_row(card, "WEIGHT", cap_font, val_font, &out.scale_target);
  out.shot_timer_label = add_stat_row(card, "TIMER", cap_font, val_font, nullptr);
}

// MICRA panel: two centered temperature columns (BREW / STEAM), each caption ->
// live value -> [-] set [+], with the power/standby button along the bottom
// (each device's controls live in its own card — no bottom action bar).
void build_micra_panel(lv_obj_t* parent, const lv_font_t* cap_font,
                       const lv_font_t* status_font, const lv_font_t* val_font,
                       const lv_font_t* set_font, int btn_size,
                       const lv_font_t* symbol_font, int pad, int action_h,
                       const lv_font_t* action_font, ui::HomeWidgets& out) {
  lv_obj_t* card = make_panel_card(parent, pad);
  make_panel_header(card, "MICRA", cap_font, status_font, &out.micra_status_dot,
                    &out.micra_status_label, &out.micra_timer_label);
  lv_obj_t* body = make_panel_body(card);
  lv_obj_t* bcol = make_panel_column(body, "BREW", cap_font, val_font, &out.brew_value);
  make_stepper_group(bcol, btn_size, symbol_font, set_font, &out.brew_set,
                     &out.brew_minus, &out.brew_plus);
  lv_obj_t* scol = make_panel_column(body, "STEAM", cap_font, val_font, &out.boiler_value);
  make_stepper_group(scol, btn_size, symbol_font, set_font, &out.boiler_set,
                     &out.boiler_minus, &out.boiler_plus);
  // Center the clusters in the body so the card's slack splits above and below
  // them — breathing room against the header AND the action button.
  lv_obj_set_flex_align(bcol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_flex_align(scol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  build_micra_actions(card, action_h, action_font, pad, out);
}

// SCALE panel: centered WEIGHT + TIMER columns, with the target stepper tucked
// under the weight column (same caption/value/stepper pattern as MICRA), and
// Connect/Disconnect + Tare side by side along the bottom.
void build_scale_panel(lv_obj_t* parent, const lv_font_t* cap_font,
                       const lv_font_t* status_font, const lv_font_t* big_font,
                       const lv_font_t* set_font, int btn_size,
                       const lv_font_t* symbol_font, int pad, int action_h,
                       const lv_font_t* action_font, ui::HomeWidgets& out) {
  lv_obj_t* card = make_panel_card(parent, pad);
  make_panel_header(card, "SCALE", cap_font, status_font, &out.scale_status_dot,
                    &out.scale_status_label);
  // Scale battery to the right of the status text (same flex group as the
  // dot + status): the percent in the caption's small font, so it reads like
  // the "SCALE" label, then the level icon at the status size. update_home
  // shows/colors them per the Battery display setting when the connected
  // scale reports a level.
  out.scale_batt_pct_label = lv_label_create(lv_obj_get_parent(out.scale_status_dot));
  lv_obj_set_style_text_font(out.scale_batt_pct_label, cap_font, 0);
  lv_obj_set_style_text_color(out.scale_batt_pct_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_add_flag(out.scale_batt_pct_label, LV_OBJ_FLAG_HIDDEN);
  out.scale_batt_label = lv_label_create(lv_obj_get_parent(out.scale_status_dot));
  lv_obj_set_style_text_font(out.scale_batt_label, status_font, 0);
  lv_obj_set_style_text_color(out.scale_batt_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_add_flag(out.scale_batt_label, LV_OBJ_FLAG_HIDDEN);
  lv_obj_t* body = make_panel_body(card);
  lv_obj_t* wcol = make_panel_column(body, "WEIGHT", cap_font, big_font, &out.scale_weight);
  make_stepper_group(wcol, btn_size, symbol_font, set_font, &out.scale_target,
                     &out.target_minus, &out.target_plus);
  lv_obj_set_flex_align(wcol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);  // centered like the MICRA columns
  lv_obj_t* tcol = make_panel_column(body, "TIMER", cap_font, big_font, &out.shot_timer_label);
  lv_obj_set_flex_align(tcol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  // Shot button in the stepper's slot under the timer: shot-mode cycle
  // (Auto shot / Shot detect / Manual — Auto only with a wired paddle), or
  // Reset while a finished shot is up for review. Always shown — every board
  // has shot machinery now (paddle relay or detector); sized to line up with
  // the stepper.
  out.shot_btn = ui::make_button(tcol);
  lv_obj_set_size(out.shot_btn, LV_SIZE_CONTENT, btn_size);
  lv_obj_set_style_margin_top(out.shot_btn, ui::dp(8), 0);  // level with the steppers
  lv_obj_set_style_pad_hor(out.shot_btn, ui::dp(14), 0);
  lv_obj_set_style_radius(out.shot_btn, btn_size / 2, 0);
  // Outlined like the step buttons sharing this row (card fill + ring), so the
  // stepper slot reads as one family; update_home colors the ring + text by
  // state instead of flooding the fill.
  lv_obj_set_style_bg_color(out.shot_btn, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_border_width(out.shot_btn, ui::dp(2), 0);
  lv_obj_set_style_border_color(out.shot_btn, lv_color_hex(ui::theme::scrollbar()), 0);
  lv_obj_set_style_opa(out.shot_btn, LV_OPA_40, LV_STATE_DISABLED);
  out.shot_btn_label = lv_label_create(out.shot_btn);
  lv_label_set_text(out.shot_btn_label, "Auto shot");
  lv_obj_set_style_text_color(out.shot_btn_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.shot_btn_label, set_font, 0);
  lv_obj_center(out.shot_btn_label);

  // Connect/Disconnect + Tare side by side at the card's bottom. For a
  // sleep-capable scale (Umbra) the connect toggle doubles as sleep/wake:
  // disconnecting lets it doze off, connecting wakes it.
  lv_obj_t* acts = lv_obj_create(card);
  lv_obj_remove_style_all(acts);
  lv_obj_remove_flag(acts, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(acts, lv_pct(100));
  lv_obj_set_height(acts, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(acts, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(acts, pad, 0);

  out.scale_connect_btn = ui::make_button(acts);
  lv_obj_set_height(out.scale_connect_btn, action_h);
  lv_obj_set_width(out.scale_connect_btn, 0);
  lv_obj_set_flex_grow(out.scale_connect_btn, 1);
  lv_obj_set_style_radius(out.scale_connect_btn, ui::dp(14), 0);
  out.scale_connect_label = lv_label_create(out.scale_connect_btn);
  lv_obj_set_style_text_color(out.scale_connect_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.scale_connect_label, action_font, 0);
  lv_obj_center(out.scale_connect_label);
  lv_obj_set_style_opa(out.scale_connect_btn, LV_OPA_40, LV_STATE_DISABLED);  // shot running

  build_tare_button(acts, action_font, out);
  // On the card surface the neutral buttons use the rail tone (card-on-card is
  // invisible); update_home colors the connect button by state.
  lv_obj_set_style_bg_color(out.tare_btn, lv_color_hex(ui::theme::rail()), 0);
  lv_obj_set_height(out.tare_btn, action_h);
  lv_obj_set_width(out.tare_btn, 0);
  lv_obj_set_flex_grow(out.tare_btn, 1);
  // The card itself, for the swap mode's show/hide.
  out.scale_card = card;
}

// ---- Bench scale -----------------------------------------------------------

// A neutral action button in a card's bottom row (the espresso card's
// Disconnect/Tare shape), returning the label through `out_label`.
lv_obj_t* make_card_action(lv_obj_t* acts, const char* text, const lv_font_t* font,
                           int action_h, lv_obj_t** out_label) {
  lv_obj_t* b = ui::make_button(acts);
  lv_obj_set_height(b, action_h);
  lv_obj_set_width(b, 0);
  lv_obj_set_flex_grow(b, 1);
  lv_obj_set_style_radius(b, ui::dp(14), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(ui::theme::rail()), 0);
  lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
  lv_obj_t* l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_center(l);
  if (out_label != nullptr) *out_label = l;
  return b;
}

// One pill of the ESPRESSO | BENCH switch.
lv_obj_t* make_pill(lv_obj_t* seg, const char* text, const lv_font_t* font, uint32_t color,
                    lv_obj_t** out_label) {
  lv_obj_t* b = ui::make_button(seg);
  lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_pad_hor(b, ui::dp(12), 0);
  lv_obj_set_style_pad_ver(b, ui::dp(7), 0);
  lv_obj_set_style_radius(b, ui::dp(14), 0);
  lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
  // The pill is caption-sized; the thumb isn't. Catch taps well around it.
  // (An extended click area only counts inside the parents' rectangles, so
  // the pill's own height is what really sets the target: keep it.)
  lv_obj_set_ext_click_area(b, ui::dp(10));
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, 0);  // show_bench_side fills the active one
  lv_obj_t* l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_center(l);
  *out_label = l;
  return b;
}

// Replace a panel header's caption with the ESPRESSO | BENCH switch (swap
// mode). `hdr` is the header row make_panel_header built: child 0 = caption,
// child 1 = the status group. `idx` = which card's copy of the switch.
void add_segmented_switch(lv_obj_t* hdr, int idx, const lv_font_t* cap_font,
                          HomeWidgets& out) {
  lv_obj_add_flag(lv_obj_get_child(hdr, 0), LV_OBJ_FLAG_HIDDEN);  // the caption
  lv_obj_t* seg = lv_obj_create(hdr);
  lv_obj_remove_style_all(seg);
  lv_obj_remove_flag(seg, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(seg, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(seg, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_all(seg, ui::dp(2), 0);
  lv_obj_set_style_radius(seg, ui::dp(14), 0);
  lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(seg, lv_color_hex(ui::theme::rail()), 0);
  out.seg_espresso[idx] = make_pill(seg, "ESPRESSO", cap_font, ui::theme::accent(),
                                    &out.seg_espresso_label[idx]);
  out.seg_bench[idx] = make_pill(seg, "BENCH", cap_font, ui::theme::bench(),
                                 &out.seg_bench_label[idx]);
  lv_obj_move_to_index(seg, 0);
}

// Battery labels (percent + icon) after a header's status text, the espresso
// card's shape; update_home shows/colours them per the Battery display setting.
void add_bench_battery(lv_obj_t* status_group, const lv_font_t* cap_font,
                       const lv_font_t* status_font, HomeWidgets& out) {
  out.bench_batt_pct_label = lv_label_create(status_group);
  lv_obj_set_style_text_font(out.bench_batt_pct_label, cap_font, 0);
  lv_obj_set_style_text_color(out.bench_batt_pct_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_add_flag(out.bench_batt_pct_label, LV_OBJ_FLAG_HIDDEN);
  out.bench_batt_label = lv_label_create(status_group);
  lv_obj_set_style_text_font(out.bench_batt_label, status_font, 0);
  lv_obj_set_style_text_color(out.bench_batt_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_add_flag(out.bench_batt_label, LV_OBJ_FLAG_HIDDEN);
}

// The BENCH card: header (caption or the switch; status dot, optional text,
// battery), a hero weight with the scale's name under it, and the actions —
// Disconnect + Tare in the panel slot, Tare alone beside the graph (its
// Connect lives in Settings; the beside card is the readout).
// set_font / btn_size / symbol_font size the default-dose stepper: the
// caller picks a smaller button where the card is short (beside the graph
// at 800x480).
lv_obj_t* build_bench_panel(lv_obj_t* parent, const lv_font_t* cap_font,
                            const lv_font_t* status_font, const lv_font_t* val_font,
                            const lv_font_t* set_font, int btn_size,
                            const lv_font_t* symbol_font, int pad, int action_h,
                            const lv_font_t* action_font, bool with_status_text,
                            bool with_connect, bool with_switch, HomeWidgets& out) {
  lv_obj_t* card = make_panel_card(parent, pad);
  make_panel_header(card, "BENCH", cap_font, status_font, &out.bench_status_dot,
                    with_status_text ? &out.bench_status_label : nullptr);
  lv_obj_t* sg = lv_obj_get_parent(out.bench_status_dot);
  add_bench_battery(sg, cap_font, status_font, out);
  if (with_switch) add_segmented_switch(lv_obj_get_child(card, 0), 1, cap_font, out);

  lv_obj_t* body = make_panel_body(card);
  // Dose block: the Record control. Outlined (amber) while the reading is a
  // dose candidate, filled once recorded, invisible otherwise; its caption
  // is the scale's name when dormant (set_bench_dose).
  auto make_block = [&](lv_obj_t* parent) {
    lv_obj_t* blk = lv_obj_create(parent);
    lv_obj_remove_style_all(blk);
    lv_obj_remove_flag(blk, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(blk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_radius(blk, ui::dp(12), 0);
    lv_obj_set_style_border_width(blk, 0, 0);
    lv_obj_set_style_border_color(blk, lv_color_hex(ui::theme::bench()), 0);
    lv_obj_set_style_bg_color(blk, lv_color_hex(ui::theme::bench()), 0);
    lv_obj_set_style_bg_opa(blk, LV_OPA_TRANSP, 0);
    return blk;
  };
  auto make_labels = [&](lv_obj_t* parent, bool name_first) {
    for (int i = 0; i < 2; ++i) {
      if ((i == 0) == name_first) {
        out.bench_name = lv_label_create(parent);
        lv_label_set_text(out.bench_name, "");
        lv_obj_set_style_text_font(out.bench_name, cap_font, 0);
        lv_obj_set_style_text_color(out.bench_name, lv_color_hex(ui::theme::muted()), 0);
      } else {
        out.bench_weight = lv_label_create(parent);
        lv_label_set_text(out.bench_weight, "-- g");
        lv_obj_set_style_text_font(out.bench_weight, val_font, 0);  // = the other card values
        lv_obj_set_style_text_color(out.bench_weight, lv_color_hex(ui::theme::text()), 0);
      }
    }
  };
  out.bench_dose_state = 0;
  out.bench_dose_on_caption = !with_connect;
  if (with_connect) {
    // Panel slot (swap / bench-only): ONE panel column like the MICRA and
    // SCALE cards' — the scale's name on the caption line, the weight on
    // the value line, the dose stepper on the stepper line — so every row
    // lines up across the cards (owner, 2026-11-01). The outline is NOT in
    // the flow: a layout-ignoring object sized over the caption + value
    // after layout and drawn behind them (the labels aren't clickable, so
    // a tap on the text reaches it).
    lv_obj_t* col = lv_obj_create(body);
    lv_obj_remove_style_all(col);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, lv_pct(100));
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, ui::dp(6), 0);  // = make_panel_column
    out.bench_block = make_block(col);
    lv_obj_add_flag(out.bench_block, LV_OBJ_FLAG_IGNORE_LAYOUT);
    make_labels(col, /*name_first=*/true);
    make_stepper_group(col, btn_size, symbol_font, set_font, &out.bench_dose_value,
                       &out.bench_dose_minus, &out.bench_dose_plus);
    out.bench_dose_group = lv_obj_get_parent(out.bench_dose_value);
    // The stepper's SLOT stays when the stepper isn't shown (the group keeps
    // its height; App hides its children): the rows above must not move
    // when the dose feature is off. Centred like the MICRA columns.
    lv_obj_set_height(out.bench_dose_group, btn_size);
    for (uint32_t i = 0; i < lv_obj_get_child_count(out.bench_dose_group); ++i)
      lv_obj_add_flag(lv_obj_get_child(out.bench_dose_group, i), LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  } else {
    // Beside the graph (the graph's height): the weight with the name under
    // it in a block that IS the flow, and the dose stepper takes the name's
    // line while it shows (App hides one or the other; set_bench_dose gives
    // the outline its padding only while it draws). Every px counts here —
    // 800x480 leaves ~65 px of body for a 34 px weight and a 32 px stepper —
    // so the card's row gap is 8 dp, not the panels' 12.
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* blk = make_block(body);
    lv_obj_set_size(blk, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(blk, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(blk, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(blk, ui::dp(16), 0);
    lv_obj_set_style_pad_row(blk, ui::dp(4), 0);
    out.bench_block = blk;
    make_labels(blk, /*name_first=*/false);
    lv_obj_set_style_pad_row(card, ui::dp(8), 0);
    // The weight sits a little higher than the layout puts it, into the
    // header gap, so the stepper gets air under the value (owner) — only
    // while the stepper is on the line: the body clips its children, and
    // the outline's top would go with it (set_bench_dose).
    lv_obj_set_style_translate_y(blk, -ui::dp(5), 0);
    lv_obj_set_style_pad_top(body, 0, 0);
    make_stepper_group(body, btn_size, symbol_font, set_font, &out.bench_dose_value,
                       &out.bench_dose_minus, &out.bench_dose_plus);
    out.bench_dose_group = lv_obj_get_parent(out.bench_dose_value);
    lv_obj_set_style_margin_top(out.bench_dose_group, 0, 0);
    lv_obj_add_flag(out.bench_dose_group, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_t* acts = lv_obj_create(card);
  lv_obj_remove_style_all(acts);
  lv_obj_remove_flag(acts, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(acts, lv_pct(100));
  lv_obj_set_height(acts, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(acts, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(acts, pad, 0);
  if (with_connect)
    out.bench_connect_btn =
        make_card_action(acts, "Disconnect", action_font, action_h, &out.bench_connect_label);
  out.bench_tare_btn = make_card_action(acts, LV_SYMBOL_LOOP "  Tare", action_font, action_h,
                                        nullptr);
  out.bench_card = card;
  return card;
}

}  // namespace

namespace ui {

void flow_buf_alloc(HomeWidgets& w, size_t bytes) {
  w.flow_buf = nullptr;
  w.flow_buf_in_pool = false;
#ifdef ESP_PLATFORM
  w.flow_buf = static_cast<uint16_t*>(
      heap_caps_aligned_alloc(64, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (w.flow_buf != nullptr) return;
#endif
  w.flow_buf = static_cast<uint16_t*>(lv_malloc(bytes));  // the pool (host sim; no PSRAM)
  w.flow_buf_in_pool = w.flow_buf != nullptr;
}

void flow_buf_free(HomeWidgets& w) {
  if (w.flow_buf == nullptr) return;
#ifdef ESP_PLATFORM
  if (!w.flow_buf_in_pool) heap_caps_free(w.flow_buf);
  else lv_free(w.flow_buf);
#else
  lv_free(w.flow_buf);
#endif
  w.flow_buf = nullptr;
}

void set_bench_dose(HomeWidgets& w, int state, float dose_g) {
  if (w.bench_block == nullptr) return;
  char cap[40];
  if (state == 1) std::snprintf(cap, sizeof(cap), "Record %.1f g", static_cast<double>(dose_g));
  else if (state == 2)
    std::snprintf(cap, sizeof(cap), LV_SYMBOL_OK "  %.1f g recorded", static_cast<double>(dose_g));
  if (state != 0) ui::set_text(w.bench_name, cap);
  if (state != 0 && !w.bench_dose_on_caption && !lv_obj_has_flag(w.bench_card, LV_OBJ_FLAG_HIDDEN)) {
    // Panel column: the outline is a layout-ignoring box behind the caption
    // and value; fit it to them (the weight's width changes per reading).
    // Not while the card is hidden: flex skips hidden items, so the labels
    // sit wherever they last were (App refits when the side shows).
    lv_obj_t* col = lv_obj_get_parent(w.bench_block);
    lv_obj_update_layout(col);
    lv_area_t n, v, c;
    lv_obj_get_coords(w.bench_name, &n);
    lv_obj_get_coords(w.bench_weight, &v);
    lv_obj_get_content_coords(col, &c);
    const int ph = ui::dp(12), pt = ui::dp(3), pb = ui::dp(4);
    const int wdt = std::max(lv_area_get_width(&n), lv_area_get_width(&v)) + 2 * ph;
    lv_obj_set_size(w.bench_block, wdt, (v.y2 - n.y1 + 1) + pt + pb);
    lv_obj_set_pos(w.bench_block, ((c.x1 + c.x2 + 1) / 2 - c.x1) - wdt / 2, (n.y1 - c.y1) - pt);
  }
  if (state == w.bench_dose_state) return;
  w.bench_dose_state = state;
  // Dormant: no border, no fill, muted caption (update_home restores the
  // scale's name on its next pass). Candidate: amber outline + faint fill.
  // Recorded: a deeper fill.
  lv_obj_set_style_border_width(w.bench_block, state == 0 ? 0 : ui::dp(2), 0);
  if (w.bench_dose_on_caption) {  // beside the graph: outline padding + the
    lv_obj_set_style_pad_top(w.bench_block, state == 0 ? 0 : ui::dp(2), 0);  // centred block
    lv_obj_set_style_pad_bottom(w.bench_block, state == 0 ? 0 : ui::dp(6), 0);  // only with the
    lv_obj_set_style_translate_y(w.bench_block, state == 0 ? -ui::dp(5) : 0, 0);  // outline
  }
  lv_obj_set_style_bg_opa(w.bench_block, state == 0 ? LV_OPA_TRANSP
                                         : state == 1 ? LV_OPA_10 : LV_OPA_30, 0);
  lv_obj_set_style_text_color(w.bench_name,
                              lv_color_hex(state == 0 ? ui::theme::muted() : ui::theme::bench()), 0);
  if (state == 0) ui::set_text(w.bench_name, "");  // the name comes back on the next update
}

void log_bench_card_geometry(HomeWidgets& w) {
  if (!core::log_detail() || w.bench_card == nullptr || lv_obj_get_child_count(w.bench_card) < 3) return;
  lv_obj_update_layout(w.bench_card);  // the stepper / caption were just shown or hidden
  lv_obj_t* body = lv_obj_get_child(w.bench_card, 1);
  lv_area_t b; lv_obj_get_coords(body, &b);
  // The lowest edge among the body's children against the body's bottom:
  // > 0 is clipped (LVGL clips children to the parent's rectangle, gap or
  // no gap below it).
  int low = b.y1;
  // The panel column's children are what can overflow; the beside card's
  // body holds the block and the stepper directly.
  lv_obj_t* holder = w.bench_dose_on_caption ? body : lv_obj_get_child(body, 0);
  for (uint32_t i = 0; i < lv_obj_get_child_count(holder); ++i) {
    lv_obj_t* c = lv_obj_get_child(holder, i);
    if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN) || lv_obj_has_flag(c, LV_OBJ_FLAG_IGNORE_LAYOUT)) continue;
    lv_area_t a; lv_obj_get_coords(c, &a);
    if (a.y2 > low) low = a.y2;
  }
  core::logf("home: bench card h=%d body=%d clipped=%d stepper=%d caption=%d\n",
             static_cast<int>(lv_obj_get_height(w.bench_card)), static_cast<int>(lv_area_get_height(&b)),
             static_cast<int>(low - b.y2),
             w.bench_dose_group != nullptr &&
                     !lv_obj_has_flag(w.bench_dose_on_caption ? w.bench_dose_group
                                                              : lv_obj_get_child(w.bench_dose_group, 0),
                                      LV_OBJ_FLAG_HIDDEN) ? 1 : 0,
             w.bench_name != nullptr && !lv_obj_has_flag(w.bench_name, LV_OBJ_FLAG_HIDDEN) ? 1 : 0);
}

void set_dose_chip(HomeWidgets& w, int state, float in_g, float out_g, bool is_default) {
  if (w.dose_chip == nullptr) return;
  if (state == 0) {
    if (w.dose_chip_state != 0) lv_obj_add_flag(w.dose_chip, LV_OBJ_FLAG_HIDDEN);
    w.dose_chip_state = 0;
    return;
  }
  char b[24];
  // "in" was weighed on the bench scale; "set" is the default-dose setting.
  std::snprintf(b, sizeof(b), is_default ? "%.1f g set" : "%.1f g in", static_cast<double>(in_g));
  ui::set_text(w.dose_in_label, b);
  if (state == 1) {
    ui::set_text(w.dose_out_label, "");
    ui::set_text(w.dose_ratio_label, "");
  } else if (state == 2) {
    ui::set_text(w.dose_out_label, "--.- g out");
    ui::set_text(w.dose_ratio_label, "");
  } else {
    std::snprintf(b, sizeof(b), "%.1f g out", static_cast<double>(out_g));
    ui::set_text(w.dose_out_label, b);
    const float r = core::brew_ratio(out_g, in_g);
    if (r > 0.0f) std::snprintf(b, sizeof(b), "1:%.1f", static_cast<double>(r));
    else b[0] = '\0';
    ui::set_text(w.dose_ratio_label, b);
  }
  if (state != w.dose_chip_state) {
    w.dose_chip_state = state;
    lv_obj_remove_flag(w.dose_chip, LV_OBJ_FLAG_HIDDEN);
    // The out / ratio labels only take room once they have text; the x
    // shows while the dose can still be cleared (before the shot spends it).
    if (state == 1) lv_obj_remove_flag(w.dose_x_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(w.dose_x_label, LV_OBJ_FLAG_HIDDEN);
    if (state >= 2) lv_obj_remove_flag(w.dose_out_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(w.dose_out_label, LV_OBJ_FLAG_HIDDEN);
    if (state == 3) lv_obj_remove_flag(w.dose_ratio_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(w.dose_ratio_label, LV_OBJ_FLAG_HIDDEN);
  }
}

void build_rail_tray(lv_obj_t* rail, const lv_font_t* font, HomeWidgets& out) {
  // The caller switches the rail to SPACE_BETWEEN, so the three tab buttons spread
  // down the rail and this tray anchors the bottom — the previously-dead middle
  // space is reclaimed as tab spacing instead of a void. The tray is a plain object
  // (not lv_button), so the tabview — which counts/indexes tabs by button class —
  // ignores it entirely.
  lv_obj_t* tray = lv_obj_create(rail);
  lv_obj_remove_style_all(tray);
  lv_obj_remove_flag(tray, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(tray, lv_pct(100));
  lv_obj_set_height(tray, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(tray, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(tray, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(tray, ui::dp(4), 0);

  out.clock_label = lv_label_create(tray);
  lv_obj_set_style_text_color(out.clock_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.clock_label, font, 0);

  out.battery_label = lv_label_create(tray);
  lv_obj_set_style_text_color(out.battery_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.battery_label, font, 0);

  out.wifi_label = lv_label_create(tray);  // WiFi glyph; update_home shows/hides + colors it
  lv_obj_set_style_text_font(out.wifi_label, font, 0);
  lv_obj_add_flag(out.wifi_label, LV_OBJ_FLAG_HIDDEN);
}

void build_bottom_tray(lv_obj_t* bar, const lv_font_t* font, HomeWidgets& out) {
  // Compact tray: the tab bar runs along the bottom. The tab buttons flex-grow to
  // fill the bar (App sizes them), so this tray — a plain, non-grow object the
  // tabview ignores for tab counting — gets pushed to the right. Clock over battery,
  // stacked, right-aligned (fits the ~44px bar at this font).
  lv_obj_t* tray = lv_obj_create(bar);
  lv_obj_remove_style_all(tray);
  lv_obj_remove_flag(tray, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(tray, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(tray, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(tray, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END,
                        LV_FLEX_ALIGN_END);

  out.clock_label = lv_label_create(tray);
  lv_obj_set_style_text_color(out.clock_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.clock_label, font, 0);

  // Space is tight on the compact bottom bar, so WiFi + battery share one row below
  // the clock. The battery shows just its level icon (no %) — the icon shape plus
  // the red (low) coloring reads well enough at this size.
  lv_obj_t* icons = lv_obj_create(tray);
  lv_obj_remove_style_all(icons);
  lv_obj_remove_flag(icons, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(icons, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(icons, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(icons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(icons, ui::dp(6), 0);

  out.wifi_label = lv_label_create(icons);  // WiFi glyph; update_home shows/hides + colors it
  lv_obj_set_style_text_font(out.wifi_label, font, 0);
  lv_obj_add_flag(out.wifi_label, LV_OBJ_FLAG_HIDDEN);

  out.battery_label = lv_label_create(icons);
  lv_obj_set_style_text_color(out.battery_label, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.battery_label, font, 0);
}

void build_home_tab(lv_obj_t* parent, const ScreenProfile& screen, bool scale_enabled,
                    bool bench_enabled, int bench_mode, HomeWidgets& out) {
  const bool compact = is_compact(screen);
  const bool xl = is_xl(screen);
  // Scale-aware with EITHER scale saved. The compact tier (the internal 2")
  // never shows the bench scale, so there it follows the espresso one only.
  if (compact) bench_enabled = false;
  const bool any_scale = scale_enabled || bench_enabled;
  out.scale_enabled = any_scale;
  out.bench_enabled = bench_enabled;
  out.bench_only = bench_enabled && !scale_enabled;
  out.bench_mode = bench_mode == 1 ? 1 : 0;
  out.bench_side = false;
  out.compact = compact;

  // HomeWidgets is reused across rebuilds, and build() frees the old widgets. Null
  // every optional pointer up front so the layout branch that runs leaves the rest
  // null (not dangling) — update_home / pump_scale_chart null-check these. Without
  // this, forgetting a scale (rebuild scale-aware -> no-scale) crashes on the stale
  // flow_chart / scale_* pointers (LoadProhibited).
  out.brew_minus = out.brew_plus = out.boiler_minus = out.boiler_plus = nullptr;
  out.brew_set = out.boiler_set = nullptr;
  out.scale_weight = out.scale_target = nullptr;
  out.tare_btn = out.tare_label = nullptr;
  out.flush_btn = out.flush_label = nullptr;  // large layouts only
  out.scale_connect_btn = out.scale_connect_label = nullptr;
  out.scale_batt_label = out.scale_batt_pct_label = nullptr;
  out.status_dot = out.status_label = nullptr;
  out.micra_status_dot = out.micra_status_label = out.micra_timer_label = nullptr;
  out.scale_status_dot = out.scale_status_label = nullptr;
  out.shot_timer_label = out.target_minus = out.target_plus = nullptr;
  // Built only by build_scale_panel. Missing from this list, Forget (scale-
  // aware -> classic rebuild) left it dangling and App::build attached its
  // click handler to the freed object — heap corruption, panic inside
  // lv_event_add (P4 coredump, 2026-10-17).
  out.shot_btn = out.shot_btn_label = nullptr;
  // All flow-graph widgets: only the large scale-aware layout builds them, so null
  // every one here. Otherwise a scale-aware -> no-scale rebuild leaves these pointing
  // at objects lv_obj_clean already freed, and apply_flow_xaxis_labels / update_home
  // dereference them (LoadProhibited on forget-scale).
  out.flow_canvas = nullptr;  // flow_buf is freed by App before each rebuild
  out.flow_unit_btn = out.flow_unit_label = out.flow_value_label = nullptr;
  out.flow_legend_dot = out.flow_legend_dot2 = out.flow_unit_label2 = out.flow_value_label2 = nullptr;
  out.flow_xspan_label = nullptr;
  for (lv_obj_t*& yl : out.flow_ylabels) yl = nullptr;
  for (lv_obj_t*& yl : out.flow_ylabels_r) yl = nullptr;
  out.flow_ylabel_r0 = nullptr;
  out.bench_legend_hidden = false;
  for (lv_obj_t*& xl : out.flow_xlabels) xl = nullptr;
  // Bench scale widgets: large scale-aware layout only (bench_weights is
  // freed by App before each rebuild, with the other rings).
  out.scale_card = out.bench_card = nullptr;
  out.bench_weight = out.bench_name = out.bench_block = nullptr;
  out.bench_dose_state = 0;
  out.bench_dose_group = out.bench_dose_value = out.bench_dose_minus = out.bench_dose_plus = nullptr;
  out.bench_dose_on_caption = false;
  out.dose_chip = out.dose_in_label = out.dose_out_label = out.dose_ratio_label =
      out.dose_x_label = nullptr;
  out.dose_chip_state = 0;
  out.bench_status_dot = out.bench_status_label = nullptr;
  out.bench_batt_label = out.bench_batt_pct_label = nullptr;
  out.bench_tare_btn = out.bench_connect_btn = out.bench_connect_label = nullptr;
  for (int i = 0; i < 2; ++i) {
    out.seg_espresso[i] = out.seg_bench[i] = nullptr;
    out.seg_espresso_label[i] = out.seg_bench_label[i] = nullptr;
  }
  out.bench_overlay = false;

  const int pad = ui::dp(compact ? 8 : xl ? 28 : 20);
  const int gap = ui::dp(compact ? 6 : xl ? 22 : 16);
  const int card_pad = ui::dp(compact ? 8 : xl ? 24 : 16);
  const int btn_h = ui::dp(compact ? 40 : xl ? 92 : 64);
  const lv_font_t* sub_font = ui::font_dp(compact ? 14 : xl ? 28 : 20);
  const lv_font_t* btn_font = ui::font_dp(compact ? 14 : xl ? 28 : 20);

  lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(parent, pad, 0);
  lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(parent, gap, 0);

  // No top bar in any layout now: status lives in card headers, clock/battery in a
  // tray (built by App — bottom bar on compact, side rail on large).

  // --- Compact Home: MICRA (+ SCALE) card(s) + actions; clock/battery live in the
  // bottom-bar tray. No on-Home steppers — temp/target adjust stay in Settings. ---
  if (compact) {
    const lv_font_t* c_cap = ui::font_dp(14);
    lv_obj_t* cards = lv_obj_create(parent);
    lv_obj_remove_style_all(cards);
    lv_obj_remove_flag(cards, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(cards, lv_pct(100));
    lv_obj_set_flex_grow(cards, 1);
    lv_obj_set_flex_flow(cards, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(cards, gap, 0);

    if (scale_enabled) {
      // Two half-width cards with stacked readout rows (narrow -> smaller value).
      build_compact_micra_card(cards, card_pad, c_cap, ui::font_dp(20), out);
      build_compact_scale_card(cards, card_pad, c_cap, ui::font_dp(20), out);
    } else {
      // One full-width MICRA card: BREW / STEAM columns, each with the set point in
      // small grey beneath the value (room for a bigger value at full width).
      lv_obj_t* card = make_panel_card(cards, card_pad);
      make_panel_header(card, "MICRA", c_cap, sub_font, &out.micra_status_dot,
                        &out.micra_status_label, &out.micra_timer_label);
      lv_obj_t* body = make_panel_body(card);
      lv_obj_t* bcol = make_panel_column(body, "BREW", c_cap, ui::font_dp(28),
                                         &out.brew_value);
      lv_obj_set_flex_align(bcol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                            LV_FLEX_ALIGN_CENTER);  // center the cluster vertically
      out.brew_set = add_sub_label(bcol, c_cap);
      lv_obj_t* scol = make_panel_column(body, "STEAM", c_cap, ui::font_dp(28),
                                         &out.boiler_value);
      lv_obj_set_flex_align(scol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                            LV_FLEX_ALIGN_CENTER);
      out.boiler_set = add_sub_label(scol, c_cap);
    }

    // Actions: Power (under MICRA, left) then Tare (under SCALE, right); just Power
    // when there's no scale.
    lv_obj_t* actions = lv_obj_create(parent);
    lv_obj_remove_style_all(actions);
    lv_obj_remove_flag(actions, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(actions, lv_pct(100));
    lv_obj_set_height(actions, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, gap, 0);
    build_power_button(actions, btn_h, btn_font, out);
    lv_obj_set_width(out.power_btn, 0);
    lv_obj_set_flex_grow(out.power_btn, 1);
    if (scale_enabled) {
      build_tare_button(actions, btn_font, out);
      lv_obj_set_flex_grow(out.tare_btn, 1);
      lv_obj_set_height(out.tare_btn, btn_h);
    }
    return;
  }

  // Shared large-screen panel sizing (the MICRA / SCALE cards + their steppers).
  const lv_font_t* panel_cap = ui::font_dp(14);
  const lv_font_t* panel_status = sub_font;                       // 20 wide / 28 xl
  // One value size for EVERY card value — the MICRA temps, the SCALE weight +
  // timer and the bench weight — so nothing reads as a bigger hero than the
  // rest and the value rows + steppers line up across the panels.
  const lv_font_t* panel_val = ui::font_dp(xl ? 32 : 28);
  const lv_font_t* panel_set = ui::font_dp(14);
  const int panel_btn = ui::dp(xl ? 54 : 42);
  const lv_font_t* panel_sym = ui::font_dp(xl ? 28 : 20);

  if (!any_scale) {
    // --- Large no-scale Home: one MICRA card as the hero, filling the whole space
    // (no second card to share it), then Power. Bigger value + steppers than the
    // scale-aware panels, and the BREW/STEAM clusters are centered vertically so the
    // card doesn't read as a small strip floating in dead space. ---
    const lv_font_t* hero_val = ui::font_dp(xl ? 48 : 40);
    const lv_font_t* hero_cap = ui::font_dp(xl ? 28 : 20);
    const lv_font_t* hero_set = ui::font_dp(xl ? 24 : 20);
    const int hero_btn = ui::dp(xl ? 64 : 54);
    const lv_font_t* hero_sym = ui::font_dp(28);

    lv_obj_t* row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_flex_grow(row, 1);  // fill the vertical space (no dead spacer)
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);

    lv_obj_t* card = make_panel_card(row, card_pad);
    make_panel_header(card, "MICRA", hero_cap, panel_status, &out.micra_status_dot,
                      &out.micra_status_label, &out.micra_timer_label);
    lv_obj_t* body = make_panel_body(card);
    // BREW / STEAM, each: caption -> big live value -> [-] set [+], centered in the
    // tall card. The set label is widened for the larger set font.
    lv_obj_t* bcol = make_panel_column(body, "BREW", hero_cap, hero_val, &out.brew_value);
    lv_obj_set_flex_align(bcol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(bcol, ui::dp(xl ? 18 : 12), 0);
    make_stepper_group(bcol, hero_btn, hero_sym, hero_set, &out.brew_set,
                       &out.brew_minus, &out.brew_plus);
    lv_obj_set_width(out.brew_set, ui::dp(xl ? 96 : 78));
    lv_obj_t* scol = make_panel_column(body, "STEAM", hero_cap, hero_val, &out.boiler_value);
    lv_obj_set_flex_align(scol, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(scol, ui::dp(xl ? 18 : 12), 0);
    make_stepper_group(scol, hero_btn, hero_sym, hero_set, &out.boiler_set,
                       &out.boiler_minus, &out.boiler_plus);
    lv_obj_set_width(out.boiler_set, ui::dp(xl ? 96 : 78));

    build_micra_actions(parent, btn_h, btn_font, gap, out);
    return;
  }

  // Large scale-aware screens: the upper half is two device panels (MICRA /
  // SCALE), each carrying its own status + controls — power inside MICRA,
  // Connect/Tare inside SCALE (no bottom action bar) — and the flow graph is
  // the entire lower half. Clock/battery live in the rail tray (build_rail_tray).
  const int action_h = ui::dp(xl ? 56 : 48);  // in-card action buttons (power/connect/tare)
  // Tighter padding than the generic card_pad: each card now stacks header +
  // value/stepper body + an action button inside its half of the screen.
  const int panel_pad = ui::dp(xl ? 16 : 12);
  lv_obj_t* panels = lv_obj_create(parent);
  lv_obj_remove_style_all(panels);
  lv_obj_remove_flag(panels, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(panels, lv_pct(100));
  // 7:5 with the graph card below — a shade over half for the cards so their
  // content breathes (~35 px moved out of the graph at 800x480). On a wide
  // screen with MORE logical height than the 800x480 design (the X 8" is
  // 800x500), the cards keep exactly their design height and the graph takes
  // every extra pixel — so panels gets a fixed height there and the graph
  // card stays the only grower.
  const int design_flex_h = ui::dp(480) - 2 * pad - gap;  // panels+graph at design
  if (!xl && screen.height > ui::dp(480)) {
    lv_obj_set_height(panels, design_flex_h * 7 / 12);
  } else {
    lv_obj_set_flex_grow(panels, 7);
  }
  lv_obj_set_flex_flow(panels, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(panels, gap, 0);
  build_micra_panel(panels, panel_cap, panel_status, panel_val, panel_set, panel_btn,
                    panel_sym, panel_pad, action_h, btn_font, out);
  if (out.bench_only) {
    // No espresso scale: the bench card takes the SCALE slot alone (status
    // text, Disconnect + Tare, no switch) and the graph shows it in grams.
    build_bench_panel(panels, panel_cap, panel_status, panel_val, panel_set, panel_btn,
                      panel_sym, panel_pad, action_h, btn_font,
                      /*with_status_text=*/true, /*with_connect=*/true,
                      /*with_switch=*/false, out);
  } else {
    build_scale_panel(panels, panel_cap, panel_status, panel_val, panel_set, panel_btn,
                      panel_sym, panel_pad, action_h, btn_font, out);
    if (bench_enabled && out.bench_mode == 0) {
      // Swap mode: both cards in the slot, the switch on each header, the
      // status text dropped for the switch's width (the dot carries the
      // state, as on the compact cards). The bench card starts hidden.
      lv_obj_t* scale_hdr = lv_obj_get_child(out.scale_card, 0);
      add_segmented_switch(scale_hdr, 0, panel_cap, out);
      // The switch makes the header ~12 dp taller than the caption it
      // replaces, and the card's height is fixed by the panel row: without
      // this the body overflows under the action row and the stepper row and
      // shot pill lose their bottoms (owner's X-8, 2026-11-01). The 16 dp
      // the steppers sit lower by (see make_stepper_group / build_scale_panel)
      // is the slack: on the swap card they sit where the values' row ends.
      // The MICRA card takes the same shape — its header set to the switch
      // header's height, the same slack out of its body — so BREW / STEAM /
      // WEIGHT / TIMER, the values and the steppers share lines (owner).
      auto flatten = [](lv_obj_t* stepper_btn) {
        if (stepper_btn == nullptr) return;
        lv_obj_t* stepper = lv_obj_get_parent(stepper_btn);
        lv_obj_set_style_margin_top(stepper, 0, 0);
        lv_obj_t* col = lv_obj_get_parent(stepper);
        lv_obj_set_style_pad_top(lv_obj_get_parent(col), 0, 0);
      };
      flatten(out.target_minus);
      flatten(out.brew_minus);
      flatten(out.boiler_minus);
      if (out.shot_btn != nullptr) lv_obj_set_style_margin_top(out.shot_btn, 0, 0);
      lv_obj_add_flag(out.scale_status_label, LV_OBJ_FLAG_HIDDEN);
      out.scale_status_label = nullptr;
      build_bench_panel(panels, panel_cap, panel_status, panel_val, panel_set, panel_btn,
                        panel_sym, panel_pad, action_h, btn_font,
                        /*with_status_text=*/false, /*with_connect=*/true,
                        /*with_switch=*/true, out);
      lv_obj_add_flag(out.bench_card, LV_OBJ_FLAG_HIDDEN);
      flatten(out.bench_dose_minus);
      lv_obj_update_layout(scale_hdr);
      lv_obj_t* micra_hdr = lv_obj_get_child(lv_obj_get_child(panels, 0), 0);
      lv_obj_set_height(micra_hdr, lv_obj_get_height(scale_hdr));
    }
  }

  // The flow graph fills the (slightly smaller) lower half. The card is created
  // here for correct flex order, but its canvas is sized only once the layout
  // is final (populate_flow_graph below). Beside mode: the lower row splits
  // 2:1 between the graph and the bench card.
  const bool beside = bench_enabled && !out.bench_only && out.bench_mode == 1;
  lv_obj_t* graph_card;
  if (beside) {
    lv_obj_t* lower = lv_obj_create(parent);
    lv_obj_remove_style_all(lower);
    lv_obj_remove_flag(lower, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(lower, lv_pct(100));
    lv_obj_set_flex_grow(lower, 5);  // the other side of the 7:5 split
    lv_obj_set_flex_flow(lower, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(lower, gap, 0);
    graph_card = make_flow_graph_card(lower, /*right_axis=*/true);
    lv_obj_set_height(graph_card, lv_pct(100));
    lv_obj_set_width(graph_card, 0);
    lv_obj_set_flex_grow(graph_card, 2);
    // The card is the graph's height: at 800x480 its body (~65 px) holds
    // the weight plus a 32 dp stepper, no more; the X boards' extra height
    // (500 logical) takes the panel-size button.
    const bool tall = screen.height > ui::dp(480);
    build_bench_panel(lower, panel_cap, panel_status, panel_val, panel_set,
                      tall ? panel_btn : ui::dp(32), tall ? panel_sym : ui::font_dp(16),
                      panel_pad, action_h, btn_font,
                      /*with_status_text=*/false, /*with_connect=*/false,
                      /*with_switch=*/false, out);
    lv_obj_set_flex_grow(out.bench_card, 1);
  } else {
    graph_card = make_flow_graph_card(parent);
    lv_obj_set_flex_grow(graph_card, 5);  // the other side of the 7:5 split
  }

  // Everything's in place: resolve the final layout, then size + paint the graph
  // to the card's real content box.
  lv_obj_update_layout(parent);
  populate_flow_graph(graph_card, out);
  // Evidence for the swap card's clipped stepper / pill (owner, X-8,
  // 2026-11-01; the sim doesn't reproduce it): the SCALE card's slot and the
  // heights its header, body and action row got, plus where the shot pill
  // ends against the action row's top. Detailed log only.
  if (core::log_detail() && out.scale_card != nullptr && lv_obj_get_child_count(out.scale_card) >= 3) {
    lv_obj_t* hdr = lv_obj_get_child(out.scale_card, 0);
    lv_obj_t* body = lv_obj_get_child(out.scale_card, 1);
    lv_obj_t* acts = lv_obj_get_child(out.scale_card, 2);
    // overflow = how far the columns' children (the steppers, the shot pill)
    // run past the bottom edge: > 0 is exactly the clipped amount. Measured
    // on the COLUMNS — lv_obj_get_scroll_bottom sees direct children only,
    // and the body's are the columns, which are sized to it (always 0).
    int overflow = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(body); ++i) {
      const int o = static_cast<int>(lv_obj_get_scroll_bottom(lv_obj_get_child(body, i)));
      if (o > overflow) overflow = o;
    }
    core::logf("home: scale card h=%d hdr=%d body=%d overflow=%d acts=%d y=%d; swap=%d\n",
               static_cast<int>(lv_obj_get_height(out.scale_card)), static_cast<int>(lv_obj_get_height(hdr)),
               static_cast<int>(lv_obj_get_height(body)), overflow,
               static_cast<int>(lv_obj_get_height(acts)), static_cast<int>(lv_obj_get_y(acts)),
               out.bench_enabled && out.bench_mode == 0 ? 1 : 0);
  }
  // Swap mode starts on the ESPRESSO side: paint the pills to match.
  if (bench_enabled && out.bench_mode == 0 && !out.bench_only) show_bench_side(out, false);
}

// "<power> 27 min" after the MICRA caption while an auto-standby count runs;
// minutes are rounded up so it never reads 0 while still armed.
void set_micra_standby_timer(HomeWidgets& w, int remaining_s) {
  if (w.micra_timer_label == nullptr) return;
  const bool hidden = lv_obj_has_flag(w.micra_timer_label, LV_OBJ_FLAG_HIDDEN);
  if (remaining_s < 0) {
    if (!hidden) lv_obj_add_flag(w.micra_timer_label, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  char t[24];
  const int mins = (remaining_s + 59) / 60;
  if (mins >= 1) std::snprintf(t, sizeof(t), LV_SYMBOL_POWER " %d min", mins);
  else std::snprintf(t, sizeof(t), LV_SYMBOL_POWER " <1 min");
  ui::set_text(w.micra_timer_label, t);
  if (hidden) lv_obj_remove_flag(w.micra_timer_label, LV_OBJ_FLAG_HIDDEN);
}

// Beside mode only (the row and axis exist nowhere else): hide or show the
// bench legend row and the right-hand axis together, and re-fit the legend's
// shared value box (the hidden row no longer sizes it).
static void set_bench_legend_hidden(HomeWidgets& w, bool hidden) {
  if (w.flow_legend_dot2 == nullptr || hidden == w.bench_legend_hidden) return;
  w.bench_legend_hidden = hidden;
  auto vis = [hidden](lv_obj_t* o) {
    if (o == nullptr) return;
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  };
  vis(lv_obj_get_parent(w.flow_legend_dot2));  // the row: dot + value + unit
  for (lv_obj_t* yl : w.flow_ylabels_r) vis(yl);
  vis(w.flow_ylabel_r0);
  update_flow_legend(w);
}

void update_home(HomeWidgets& w, const core::MachineSnapshot& state,
                 const core::BatteryState& battery, const core::WallTime& clock,
                 bool clock_24h, bool fahrenheit, const core::ScaleSnapshot& scale,
                 const core::ScaleFeatures& scale_features, bool scale_connect_enabled,
                 const core::BrewSnapshot& brew, core::NetState net, bool heating,
                 const core::ScaleSnapshot* bench, const core::ScaleFeatures* bench_features,
                 bool bench_connect_enabled) {
  const bool connected = state.link == core::Link::Connected;
  const bool on = state.power == core::Power::On;

  // Bench card: readout, name, status, battery, Tare/Connect. No shot lockout
  // anywhere here — the bench scale plays no part in a shot.
  if (w.bench_card != nullptr && bench != nullptr) {
    char wb[16];
    if (bench->connected) std::snprintf(wb, sizeof(wb), "%.1f g", static_cast<double>(bench->weight_g));
    else std::snprintf(wb, sizeof(wb), "-- g");
    ui::set_text(w.bench_weight, wb);
    char nb[32];
    if (w.bench_dose_state == 0) {  // the dose block owns the caption otherwise
      ui::friendly_scale_name(bench->name, nb, sizeof(nb));
      if (!w.bench_dose_on_caption)  // the panel column's caption line, like BREW / WEIGHT
        for (char* q = nb; *q != '\0'; ++q)
          if (*q >= 'a' && *q <= 'z') *q = static_cast<char>(*q - 'a' + 'A');
      ui::set_text(w.bench_name, nb);
    }
    const char* btxt;
    uint32_t bdot;
    if (bench->connected) {
      btxt = "Connected";
      bdot = ui::theme::ok();
    } else if (bench_connect_enabled) {
      btxt = "Connecting...";
      bdot = ui::theme::warn();
    } else if (bench_features != nullptr && bench_features->sleep) {
      btxt = "Sleeping";
      bdot = ui::theme::muted();
    } else {
      btxt = "Disconnected";
      bdot = ui::theme::muted();
    }
    ui::set_bg_color(w.bench_status_dot, bdot);
    if (w.bench_status_label != nullptr) ui::set_text(w.bench_status_label, btxt);
    if (w.bench_batt_label != nullptr) {
      const bool have = bench->connected && bench->battery_valid;
      const bool show_pct = have && w.scale_batt_style != 0;
      const bool show_icon = have && w.scale_batt_style != 1;
      const int low = bench_features != nullptr ? bench_features->battery_low_pct : 15;
      const uint32_t color =
          have && bench->battery_pct <= low ? ui::theme::alert() : ui::theme::muted();
      auto show = [](lv_obj_t* o, bool on_) {
        if (o == nullptr || on_ != lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
        if (on_) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
      };
      if (show_pct) {
        char sb[8];
        std::snprintf(sb, sizeof(sb), "%s%d%%", bench->battery_estimated ? "~" : "", bench->battery_pct);
        ui::set_text(w.bench_batt_pct_label, sb);
        ui::set_text_color(w.bench_batt_pct_label, color);
      }
      if (show_icon) {
        set_batt_icon(w.bench_batt_label, bench->battery_pct,
                      bench->battery_estimated && !show_pct);
        ui::set_text_color(w.bench_batt_label, color);
      }
      show(w.bench_batt_pct_label, show_pct);
      show(w.bench_batt_label, show_icon);
    }
    if (w.bench_tare_btn != nullptr) {
      if (bench->connected) lv_obj_remove_state(w.bench_tare_btn, LV_STATE_DISABLED);
      else lv_obj_add_state(w.bench_tare_btn, LV_STATE_DISABLED);
    }
    // The BENCH pills grey out from a shot's start through its review: the
    // shot plot owns the graph and the espresso card must stay in view.
    for (int i = 0; i < 2; ++i) {
      if (w.seg_bench[i] == nullptr) continue;
      if (brew.phase != core::ShotPhase::kIdle) lv_obj_add_state(w.seg_bench[i], LV_STATE_DISABLED);
      else lv_obj_remove_state(w.seg_bench[i], LV_STATE_DISABLED);
    }
    // Beside the graph, the same span hides the bench legend row and its
    // right axis: no bench trace is drawn, and the bench card next to the
    // plot already shows the weight.
    set_bench_legend_hidden(w, brew.phase != core::ShotPhase::kIdle);
    if (w.bench_connect_btn != nullptr) {
      const bool connecting = bench_connect_enabled && !bench->connected;
      ui::set_text(w.bench_connect_label, connecting            ? "Connecting..."
                                          : bench_connect_enabled ? "Disconnect"
                                                                  : "Connect");
      ui::set_bg_color(w.bench_connect_btn,
                       bench_connect_enabled ? ui::theme::rail() : ui::theme::accent());
      if (connecting) lv_obj_add_state(w.bench_connect_btn, LV_STATE_DISABLED);
      else lv_obj_remove_state(w.bench_connect_btn, LV_STATE_DISABLED);
    }
  }

  // Temperatures: real values when connected, placeholders otherwise. The set point
  // is always compact ("93.0°" — the live value above/beside it carries the unit),
  // whether it's a stepper's value (large) or a grey sub-value (compact).
  char buf[24];
  if (connected) {
    format_now(buf, sizeof(buf), state.brew_temp_c, fahrenheit);
    ui::set_text(w.brew_value, buf);
    if (w.brew_set != nullptr) {
      std::snprintf(buf, sizeof(buf), "%.1f°",
                    static_cast<double>(ui::temp_disp(state.brew_target_c, fahrenheit)));
      ui::set_text(w.brew_set, buf);
    }
    if (state.steam_enabled) {
      format_now(buf, sizeof(buf), state.boiler_temp_c, fahrenheit);
      ui::set_text(w.boiler_value, buf);
      if (w.boiler_set != nullptr) {
        std::snprintf(buf, sizeof(buf), "%.0f°",
                      static_cast<double>(ui::temp_disp(state.boiler_target_c, fahrenheit)));
        ui::set_text(w.boiler_set, buf);
      }
    } else {
      ui::set_text(w.boiler_value, "Off");
      if (w.boiler_set != nullptr) ui::set_text(w.boiler_set, "");
    }
  } else {
    ui::set_text(w.brew_value, "--");
    if (w.brew_set != nullptr) ui::set_text(w.brew_set, "--");
    ui::set_text(w.boiler_value, "--");
    if (w.boiler_set != nullptr) ui::set_text(w.boiler_set, "--");
  }

  // Scale readout (scale-aware layout only). Frozen during shot review exactly
  // like pump_scale_chart's writer — this refresh-path write was overwriting
  // the held final weight with the live reading every 500ms, which broke the
  // freeze the moment the cup came off the scale.
  if (w.scale_weight != nullptr) {
    const bool weight_frozen = brew.phase == core::ShotPhase::kReview;
    if (!weight_frozen) {
      char wb[16];
      if (scale.connected) {
        // Untared shots show shot grams (net of the weight they started at)
        // while one runs/settles, matching the shot plot. Same
        // predicate as pump_scale_chart's fast writer.
        const float shown =
            scale.weight_g -
            (core::shows_net_weight(brew) ? brew.start_weight_g : 0.0f);
        std::snprintf(wb, sizeof(wb), "%.1f g", static_cast<double>(shown));
      } else {
        std::snprintf(wb, sizeof(wb), "-- g");
      }
      ui::set_text(w.scale_weight, wb);
    }
    char tb[16];
    // Every layout now labels this "TARGET" (a stepper's value on large screens, a
    // read-only row on compact), so it's just the number of grams.
    std::snprintf(tb, sizeof(tb), "%.0f g", static_cast<double>(brew.target_weight_g));
    ui::set_text(w.scale_target, tb);

    // Shot timer (scale panel): the ESP-side timer when it is the authoritative
    // source (core::esp_shot_timer — shared with pump_scale_chart's 10Hz
    // writer), else the scale's built-in timer.
    if (w.shot_timer_label != nullptr) {
      char sb[16];
      if (core::esp_shot_timer(brew)) {
        std::snprintf(sb, sizeof(sb), "%.1f s",
                      static_cast<double>(brew.shot_ms) / 1000.0);
      } else if (scale.connected) {
        std::snprintf(sb, sizeof(sb), "%.1f s",
                      static_cast<double>(scale.timer_ms) / 1000.0);
      } else {
        std::snprintf(sb, sizeof(sb), "-- s");
      }
      ui::set_text(w.shot_timer_label, sb);
    }

    // Shot button (under the timer): Reset while a finished shot is frozen for
    // review; otherwise the shot-mode toggle (accent = armed, grey = off).
    // DISABLED while a shot runs/settles — a mid-shot mode flip wouldn't cancel
    // the running automation (the paddle is the mid-shot escape), and a tap
    // during settling could land on Reset the instant it appears.
    if (w.shot_btn != nullptr && w.stop_flash_count <= 0) {
      // (While the stop-early flash runs, it owns the button's look.)
      const bool review = brew.phase == core::ShotPhase::kReview;
      const bool active = brew.phase == core::ShotPhase::kBrewing ||
                          brew.phase == core::ShotPhase::kSettling;
      // The mode pill: "Auto shot" (paddle edges + weight auto-stop, wired
      // rigs only), "Shot detect" (weight-stream detection), or "Manual".
      const bool armed = brew.mode != core::ShotMode::kManual;
      const char* label = brew.mode == core::ShotMode::kAuto     ? "Auto shot"
                          : brew.mode == core::ShotMode::kDetect ? "Shot detect"
                                                                 : "Manual";
      ui::set_text(w.shot_btn_label, review ? "Reset" : label);
      // State lives in the outline + text: accent = automation armed, warn =
      // Reset, neutral ring = manual/busy (the fill stays card(), see build).
      const uint32_t ring = review   ? ui::theme::warn()
                            : active ? ui::theme::scrollbar()
                            : armed  ? ui::theme::accent()
                                     : ui::theme::scrollbar();
      ui::set_border_color(w.shot_btn, ring);
      const uint32_t txt = review   ? ui::theme::warn()
                           : active ? ui::theme::muted()
                           : armed  ? ui::theme::accent()
                                    : ui::theme::text();
      ui::set_text_color(w.shot_btn_label, txt);
      if (active) {
        lv_obj_add_state(w.shot_btn, LV_STATE_DISABLED);
      } else {
        lv_obj_remove_state(w.shot_btn, LV_STATE_DISABLED);
      }
    }

    // The flow graph is fed separately by App::pump_scale_chart() at the scale's
    // native rate (much faster than this 2 Hz update), so it's smooth.
  }

  // Micra status: text + dot color from link + power. Shown in the top-bar status
  // (compact / no-scale) or the MICRA panel header (large scale-aware).
  const char* status = "Disconnected";
  uint32_t dot = ui::theme::muted();
  switch (state.link) {
    // Both of these mean "setup isn't finished"; they differ only in how far it
    // got, and the next action is the same for both (the Power button becomes
    // "Set up" and jumps to Settings > Micra > Bluetooth). "Token needed" used
    // to leak the BLE auth token at users, who have no way to know what that is.
    case core::Link::Unconfigured: status = "Not set up"; dot = ui::theme::muted(); break;
    case core::Link::NeedsToken:   status = "Setup unfinished"; dot = ui::theme::warn(); break;
    case core::Link::Disconnected: status = "Disconnected"; dot = ui::theme::alert(); break;
    case core::Link::Connecting:   status = "Connecting..."; dot = ui::theme::warn(); break;
    case core::Link::Connected:
      status = heating ? "Heating" : on ? "Ready" : "Standby";
      dot = on ? (heating ? ui::theme::warn() : ui::theme::ok()) : ui::theme::warn();
      break;
  }
  // While the heating pulse runs, its timer owns the dot colors — writing the
  // steady color here would stomp the "off" half of every blink.
  const bool pulse = w.heat_pulse_timer != nullptr;
  if (w.status_label != nullptr) {
    ui::set_text(w.status_label, status);
    if (!pulse) ui::set_bg_color(w.status_dot, dot);
  }
  // Panel/card dots + optional status text. Compact card headers are dot-only
  // (label null), so the dot is set independently of the label.
  if (w.micra_status_dot != nullptr && !pulse)
    ui::set_bg_color(w.micra_status_dot, dot);
  if (w.micra_status_label != nullptr) {
    // Header caption is already "MICRA", so drop the wordy Unconfigured hint.
    const char* mtxt = state.link == core::Link::Unconfigured ? "Not set up" : status;
    ui::set_text(w.micra_status_label, mtxt);
  }
  // Scale status, sleep-aware: a deliberately-disconnected sleep-capable scale
  // (Umbra) is dozing but still connectable — show it "Sleeping" (calm, muted),
  // never as a missing device. With the link enabled but down we're actively
  // retrying, so that reads "Connecting...".
  const char* scale_txt;
  uint32_t scale_dot;
  if (scale.connected) {
    scale_txt = "Connected";
    scale_dot = ui::theme::ok();
  } else if (scale_connect_enabled) {
    scale_txt = "Connecting...";
    scale_dot = ui::theme::warn();
  } else if (scale_features.sleep) {
    scale_txt = "Sleeping";
    scale_dot = ui::theme::muted();
  } else {
    scale_txt = "Disconnected";
    scale_dot = ui::theme::muted();
  }
  if (w.scale_status_dot != nullptr)
    ui::set_bg_color(w.scale_status_dot, scale_dot);
  if (w.scale_status_label != nullptr)
    ui::set_text(w.scale_status_label, scale_txt);

  // Scale battery beside the status, when reported: the level icon, the
  // percent, or both (Settings > Scale > Device settings > Battery display).
  if (w.scale_batt_label != nullptr) {
    const bool have = scale.connected && scale.battery_valid;
    const bool show_pct = have && w.scale_batt_style != 0;
    const bool show_icon = have && w.scale_batt_style != 1;
    const uint32_t color = have && scale.battery_pct <= scale_features.battery_low_pct
                               ? ui::theme::alert() : ui::theme::muted();
    auto show = [](lv_obj_t* o, bool on) {
      if (o == nullptr || on != lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
      if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    };
    if (show_pct) {
      char sb[8];
      std::snprintf(sb, sizeof(sb), "%s%d%%", scale.battery_estimated ? "~" : "", scale.battery_pct);
      ui::set_text(w.scale_batt_pct_label, sb);
      ui::set_text_color(w.scale_batt_pct_label, color);
    }
    if (show_icon) {
      set_batt_icon(w.scale_batt_label, scale.battery_pct, scale.battery_estimated && !show_pct);
      ui::set_text_color(w.scale_batt_label, color);
    }
    show(w.scale_batt_pct_label, show_pct);
    show(w.scale_batt_label, show_icon);
  }

  // In-card scale actions: the connect toggle mirrors the link switch (accent =
  // "will connect/wake"); Tare needs a live link. Both lock out while a shot
  // is in flight — a mid-shot tare would shift the baseline the stop math runs
  // on, and a deliberate disconnect would blind it (an inadvertent drop is
  // already survived by core's blind grace, and reconnecting is automatic, so
  // neither button is needed mid-shot). Recomputed from the live snapshot on
  // every refresh, never latched: however a shot ends — target, paddle cut, or
  // a scale blackout aborting it in core — the buttons free up on the next tick.
  const bool shot = core::shot_in_flight(brew);
  if (w.tare_btn != nullptr) {
    if (scale.connected && !shot)
      lv_obj_remove_state(w.tare_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(w.tare_btn, LV_STATE_DISABLED);
  }
  if (w.scale_connect_btn != nullptr) {
    // Enabled but not yet connected = a connect in flight: say so on the
    // button and take it out of play (Settings keeps its Disconnect for
    // calling a hunt off).
    const bool connecting = scale_connect_enabled && !scale.connected;
    ui::set_text(w.scale_connect_label,
                 connecting ? "Connecting..." : scale_connect_enabled ? "Disconnect" : "Connect");
    ui::set_bg_color(w.scale_connect_btn, scale_connect_enabled ? ui::theme::rail() : ui::theme::accent());
    if (shot || connecting)
      lv_obj_add_state(w.scale_connect_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(w.scale_connect_btn, LV_STATE_DISABLED);
  }

  // Clock (top-right): "14:30" (24h) or "2:30 PM" (12h); dashes until set.
  if (clock.valid) {
    char cb[12];
    if (clock_24h) {
      std::snprintf(cb, sizeof(cb), "%d:%02d", clock.hour, clock.minute);
    } else {
      const int h12 = (clock.hour % 12 == 0) ? 12 : clock.hour % 12;
      std::snprintf(cb, sizeof(cb), "%d:%02d %s", h12, clock.minute,
                    clock.hour < 12 ? "AM" : "PM");
    }
    ui::set_text(w.clock_label, cb);
  } else {
    ui::set_text(w.clock_label, clock_24h ? "--:--" : "--:-- --");
  }

  // Battery / power (top-right):
  //   USB power (voltage at/above threshold, or no cell) -> USB symbol
  //   on battery                                         -> percent + level icon
  //   nothing known                                      -> blank
  char bb[24];
  if (battery.usb) {
    ui::set_text(w.battery_label, LV_SYMBOL_USB);
    ui::set_text_color(w.battery_label, ui::theme::muted());
  } else if (battery.present) {
    // Compact: icon only (space is tight); larger screens also show the percent.
    if (w.compact) {
      std::snprintf(bb, sizeof(bb), "%s", battery_icon(battery.percent));
    } else {
      std::snprintf(bb, sizeof(bb), "%d%% %s", battery.percent, battery_icon(battery.percent));
    }
    ui::set_text(w.battery_label, bb);
    ui::set_text_color(w.battery_label, battery.percent < 15 ? ui::theme::alert() : ui::theme::muted());
  } else {
    ui::set_text(w.battery_label, "");
  }

  // WiFi glyph: hidden when WiFi is off; muted while connecting, normal when
  // connected, alert-colored on a failed attempt. (Only present in the trays.)
  if (w.wifi_label != nullptr) {
    if (net == core::NetState::Disabled) {
      if (!lv_obj_has_flag(w.wifi_label, LV_OBJ_FLAG_HIDDEN))
        lv_obj_add_flag(w.wifi_label, LV_OBJ_FLAG_HIDDEN);
    } else {
      if (lv_obj_has_flag(w.wifi_label, LV_OBJ_FLAG_HIDDEN))
        lv_obj_remove_flag(w.wifi_label, LV_OBJ_FLAG_HIDDEN);
      ui::set_text(w.wifi_label, LV_SYMBOL_WIFI);
      uint32_t color = ui::theme::muted();       // Connecting
      if (net == core::NetState::Connected) color = ui::theme::text();
      else if (net == core::NetState::Failed) color = ui::theme::alert();
      ui::set_text_color(w.wifi_label, color);
    }
  }

  // Action button: it names the ACTION, not the link state — the status line
  // above already spells the state out, and the old state labels ("Connecting
  // ...", "Set up in Settings") no longer fit beside Flush. In every transient
  // or not-yet-set-up state the action is simply unavailable, so the button
  // reads "Connect" and is disabled.
  // EXCEPTION: the compact scale layout's card header is dot-only (no status
  // text anywhere), so there the button keeps the fuller wording — nothing
  // else would tell the user what's happening. Its row is Power + Tare, the
  // same width as before, so the long labels still fit.
  const bool has_status_text =
      w.micra_status_label != nullptr || w.status_label != nullptr;
  // Neutral fill: card() on the classic layouts (button sits on the bg), rail()
  // when the button lives inside the MICRA card (card-on-card is invisible).
  const uint32_t pow_neutral =
      (w.scale_enabled && !w.compact) ? ui::theme::rail() : ui::theme::card();
  // Release a pending power toggle: answered (the reported power changed),
  // link lost (nothing left to wait on), or timed out.
  if (w.power_pending_until != 0 &&
      (state.link != core::Link::Connected ||
       state.power != w.power_pending_from ||
       static_cast<int32_t>(lv_tick_get() - w.power_pending_until) >= 0)) {
    w.power_pending_until = 0;
  }
  switch (state.link) {
    case core::Link::Connected:
      if (w.power_pending_until != 0) {
        // Tap acknowledged, machine hasn't reported the change yet: hold the
        // button disabled so the lag can't read as "didn't work" and invite
        // a second (state-undoing) tap.
        lv_obj_add_state(w.power_btn, LV_STATE_DISABLED);
        ui::set_bg_color(w.power_btn, pow_neutral);
        ui::set_text(w.power_label, LV_SYMBOL_REFRESH "  Working...");
        break;
      }
      lv_obj_remove_state(w.power_btn, LV_STATE_DISABLED);
      ui::set_bg_color(w.power_btn, on ? pow_neutral : ui::theme::accent());
      ui::set_text(w.power_label,
                        on ? LV_SYMBOL_POWER "  Standby" : LV_SYMBOL_POWER "  Turn On");
      break;
    case core::Link::Disconnected:  // configured + tokened, just not connected -> connect
      lv_obj_remove_state(w.power_btn, LV_STATE_DISABLED);
      ui::set_bg_color(w.power_btn, ui::theme::accent());
      ui::set_text(w.power_label, LV_SYMBOL_REFRESH "  Connect");
      break;
    case core::Link::NeedsToken:
    case core::Link::Unconfigured:
      // Setup incomplete: make the button the WAY IN, not a greyed-out verb.
      // It previously read a disabled "Connect", which names an action the user
      // can't take and doesn't say what to do instead. Tapping now opens
      // Settings > Micra > Bluetooth (see App::toggle_power). It says WHAT it
      // sets up: a bare "Set up" read as the first thing to do, when WiFi is
      // the better first step (the welcome screen says so).
      lv_obj_remove_state(w.power_btn, LV_STATE_DISABLED);
      ui::set_bg_color(w.power_btn, ui::theme::accent());
      ui::set_text(w.power_label, LV_SYMBOL_BLUETOOTH "  Pair Micra");
      break;
    case core::Link::Connecting:
    default:
      lv_obj_add_state(w.power_btn, LV_STATE_DISABLED);
      ui::set_bg_color(w.power_btn, pow_neutral);
      ui::set_text(w.power_label, has_status_text
                                      ? LV_SYMBOL_REFRESH "  Connect"
                                      : LV_SYMBOL_REFRESH "  Connecting...");
      break;
  }

  // Flush (manual group rinse), beside Standby. Only boards with the drive
  // line have it at all — elsewhere the button is hidden and Power keeps the
  // whole row. While the flush runs it becomes a loud "Stop": the pump is
  // running and stopping it must be the obvious next tap.
  if (w.flush_btn != nullptr) {
    if (!brew.relay) {
      if (!lv_obj_has_flag(w.flush_btn, LV_OBJ_FLAG_HIDDEN))
        lv_obj_add_flag(w.flush_btn, LV_OBJ_FLAG_HIDDEN);
    } else {
      if (lv_obj_has_flag(w.flush_btn, LV_OBJ_FLAG_HIDDEN))
        lv_obj_remove_flag(w.flush_btn, LV_OBJ_FLAG_HIDDEN);
      if (brew.flush_running) {
        lv_obj_remove_state(w.flush_btn, LV_STATE_DISABLED);
        ui::set_bg_color(w.flush_btn, ui::theme::alert());
        ui::set_text(w.flush_label, LV_SYMBOL_STOP "  Stop");
      } else {
        // Backflush owns the line while it runs, and a shot in flight blocks a
        // flush — clean_ready covers both (plus a standby machine).
        if (brew.clean_ready && !brew.backflush_active)
          lv_obj_remove_state(w.flush_btn, LV_STATE_DISABLED);
        else
          lv_obj_add_state(w.flush_btn, LV_STATE_DISABLED);
        ui::set_bg_color(w.flush_btn, pow_neutral);
        ui::set_text(w.flush_label, LV_SYMBOL_TINT "  Flush");
      }
    }
  }
}

namespace {

// One pulse step of the shot-button attention flash. Alternates a warn fill
// with the button's normal outlined look, then restores + self-deletes. The
// 2 Hz update_home may repaint the label color mid-flash; the next 130 ms step
// simply reasserts it, and the final step restores the review state's colors.
void shot_flash_cb(lv_timer_t* t) {
  auto* w = static_cast<ui::HomeWidgets*>(lv_timer_get_user_data(t));
  const bool dead = w->shot_btn == nullptr || w->shot_flash_count <= 0;
  if (!dead) {
    --w->shot_flash_count;
    const bool lit = (w->shot_flash_count & 1) != 0;
    lv_obj_set_style_bg_color(
        w->shot_btn, lv_color_hex(lit ? ui::theme::warn() : ui::theme::card()), 0);
    lv_obj_set_style_text_color(
        w->shot_btn_label, lv_color_hex(lit ? ui::theme::bg() : ui::theme::warn()), 0);
  }
  if (dead || w->shot_flash_count == 0) {
    if (w->shot_flash_timer == t) w->shot_flash_timer = nullptr;
    lv_timer_delete(t);
  }
}

// One pulse of the stop-early flash: the shot button (idle mid-shot) alternates
// a warn "Stop" fill and its normal card look. Silent — flash_stop_hint plays
// the one audible cue up front (a click per pulse read as nagging beeps).
// update_home skips the button's styling while the countdown runs, so the
// pulses aren't overwritten; its next pass after the countdown repaints (and
// re-disables) the normal state.
void stop_flash_cb(lv_timer_t* t) {
  auto* w = static_cast<ui::HomeWidgets*>(lv_timer_get_user_data(t));
  const bool dead = w->shot_btn == nullptr || w->stop_flash_count <= 0;
  if (!dead) {
    --w->stop_flash_count;
    const bool lit = (w->stop_flash_count & 1) != 0;
    lv_label_set_text(w->shot_btn_label, "Stop");
    lv_obj_set_style_bg_color(
        w->shot_btn, lv_color_hex(lit ? ui::theme::warn() : ui::theme::card()), 0);
    lv_obj_set_style_text_color(
        w->shot_btn_label, lv_color_hex(lit ? ui::theme::bg() : ui::theme::warn()), 0);
  }
  if (dead || w->stop_flash_count == 0) {
    // Always end on the resting fill: update_home styles the border/text but
    // NEVER the bg (it assumes card()), so a warn fill left behind here would
    // stick — and with review's warn text on it, render the label invisible.
    if (w->shot_btn != nullptr)
      lv_obj_set_style_bg_color(w->shot_btn, lv_color_hex(ui::theme::card()), 0);
    if (w->stop_flash_timer == t) w->stop_flash_timer = nullptr;
    lv_timer_delete(t);
  }
}

// One step of the heating pulse: the Micra status dot(s) breathe between the
// warn color and muted until set_heating_pulse(false) deletes the timer. Runs
// forever (heating lasts minutes); update_home skips dot styling while the
// timer exists so the 2 Hz refresh can't stomp the dark half of the blink.
void heat_pulse_cb(lv_timer_t* t) {
  auto* w = static_cast<ui::HomeWidgets*>(lv_timer_get_user_data(t));
  w->heat_pulse_lit = !w->heat_pulse_lit;
  const uint32_t c = w->heat_pulse_lit ? ui::theme::warn() : ui::theme::muted();
  if (w->status_dot != nullptr) ui::set_bg_color(w->status_dot, c);
  if (w->micra_status_dot != nullptr) ui::set_bg_color(w->micra_status_dot, c);
}

}  // namespace

void set_heating_pulse(HomeWidgets& w, bool on) {
  if (on == (w.heat_pulse_timer != nullptr)) return;
  if (on) {
    w.heat_pulse_timer = lv_timer_create(heat_pulse_cb, 500, &w);
    // Paint the lit state now, not half a second from now — the status text
    // already flipped to "Heating" this frame (and sim renders capture it).
    w.heat_pulse_lit = false;
    heat_pulse_cb(w.heat_pulse_timer);
  } else {
    lv_timer_delete(w.heat_pulse_timer);
    w.heat_pulse_timer = nullptr;
    // update_home's next pass repaints the steady-state dot color.
  }
}

void flash_shot_button(HomeWidgets& w) {
  if (w.shot_btn == nullptr) return;
  w.shot_flash_count = 6;  // 3 warn pulses
  if (w.shot_flash_timer == nullptr)
    w.shot_flash_timer = lv_timer_create(shot_flash_cb, 130, &w);
}

void flash_stop_hint(HomeWidgets& w) {
  if (w.shot_btn == nullptr) return;
  // Mid-shot the button sits DISABLED, whose 40% style opacity muted the warn
  // pulses badly — lift the state for the flash. Taps stay inert either way
  // (App::shot_button ignores kBrewing/kSettling); update_home re-disables on
  // its first pass after the countdown ends.
  lv_obj_remove_state(w.shot_btn, LV_STATE_DISABLED);
  ui::play_button_press();  // one audible cue; the pulses themselves are silent
  // A strobe, not a blink: ~5Hz for ~3s reads as urgent in peripheral vision
  // (the whole point — the user is watching the cup, not the screen).
  w.stop_flash_count = 30;  // 15 warn strobes over ~3s
  if (w.stop_flash_timer == nullptr)
    w.stop_flash_timer = lv_timer_create(stop_flash_cb, 100, &w);
}

void cancel_stop_flash(HomeWidgets& w) {
  w.stop_flash_count = 0;
  if (w.stop_flash_timer != nullptr) {
    lv_timer_delete(w.stop_flash_timer);
    w.stop_flash_timer = nullptr;
  }
  // The cancel can land on a lit frame — restore the resting fill here, since
  // update_home only ever styles the border/text on top of an assumed card()
  // bg (a stuck warn fill made review's warn-on-warn label unreadable).
  if (w.shot_btn != nullptr)
    lv_obj_set_style_bg_color(w.shot_btn, lv_color_hex(ui::theme::card()), 0);
}

void reset_flow_graph(HomeWidgets& w) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_weights == nullptr ||
      w.flow_flows == nullptr || w.flow_w <= 0)
    return;
  for (int x = 0; x < w.flow_w; ++x) {
    w.flow_weights[x] = kFlowNoData;  // not 0: an empty plot draws nothing
    w.flow_flows[x] = kFlowNoData;
    if (w.bench_weights != nullptr) w.bench_weights[x] = kFlowNoData;
    clear_flow_column(w, x);
  }
  w.flow_prev_y = -1;
  w.bench_prev_y = -1;
  w.flow_tick = 0;      // restart the scroll clock cleanly on the next tick
  w.flow_accum_ms = 0;
  w.flow_cursor = 0;    // scope sweep restarts at the left edge
  w.flow_ymax = flow_default_max(w.flow_mode);
  w.bench_ymax = flow_default_max(2);
  set_flow_ylabels(w);
  w.flow_blanked = true;
  lv_obj_invalidate(w.flow_canvas);
}

void reset_flow_history(HomeWidgets& w) {
  w.flow_hist_n = 0;  // rate reads 0 for ~kFlowMinSpanS while it re-warms
  w.flow_hist_head = 0;
  w.flow_hist_last_ms = 0;
  w.flow_dl_n = 0;    // smoothing delay line: reprime off the next real sample
}

// Sample the weight into the rate history and return the current flow rate
// (trailing-window derivative + drop-negative policy — see the kFlowHist*
// comment in the header). Shared by the live sweep and the shot plot. The
// window adapts to the OBSERVED stream rate: ~5 updates wide, floored at
// kFlowRateWindowMs (fast scales) so slow scales don't re-admit quantization
// dips.
static float update_flow_rate(HomeWidgets& w, const core::ScaleSnapshot& scale,
                              uint32_t now) {
  const float rw = scale.weight_g;
  // Stream-rate EMA, fed by seq ticks (true update rate, not value changes).
  if (scale.seq != w.flow_seq_seen) {
    if (w.flow_seq_seen != 0 && w.flow_evt_last_ms != 0) {
      const uint32_t dt = now - w.flow_evt_last_ms;
      if (dt > 0 && dt < 2000)
        w.flow_evt_interval_ms += 0.2f * (static_cast<float>(dt) - w.flow_evt_interval_ms);
    }
    w.flow_seq_seen = scale.seq;
    w.flow_evt_last_ms = now;
  }
  uint32_t window_ms = static_cast<uint32_t>(5.0f * w.flow_evt_interval_ms);
  if (window_ms < kFlowRateWindowMs) window_ms = kFlowRateWindowMs;
  if (window_ms > 3000) window_ms = 3000;  // history ring holds 3.2s

  if (w.flow_hist_n == 0 || now - w.flow_hist_last_ms >= kFlowHistSampleMs) {
    w.flow_hist_t[w.flow_hist_head] = now;
    w.flow_hist_w[w.flow_hist_head] = rw;
    w.flow_hist_head = (w.flow_hist_head + 1) % ui::HomeWidgets::kFlowHistCap;
    if (w.flow_hist_n < ui::HomeWidgets::kFlowHistCap) ++w.flow_hist_n;
    w.flow_hist_last_ms = now;
  }
  float rf = 0.0f;
  int ref = -1;
  for (int i = 0; i < w.flow_hist_n; ++i) {
    const int idx = (w.flow_hist_head - w.flow_hist_n + i +
                     2 * ui::HomeWidgets::kFlowHistCap) %
                    ui::HomeWidgets::kFlowHistCap;
    ref = idx;
    if (now - w.flow_hist_t[idx] <= window_ms) break;
  }
  if (ref >= 0) {
    const float span_s = (now - w.flow_hist_t[ref]) / 1000.0f;
    if (span_s >= kFlowMinSpanS) rf = (rw - w.flow_hist_w[ref]) / span_s;
  }
  if (w.flow_drop_negative) { if (rf < 0.0f) rf = 0.0f; }
  else if (rf < 0.0f) rf = -rf;   // show outflow as positive activity when not dropping
  return rf;
}

// ---- Shot plot (dynamic X) --------------------------------------------------
// While a shot runs, the plot maps TIME to X: window = clamp(elapsed,
// kShotMinWindowMs, kShotMaxWindowMs) across the full width, so a young shot
// gets maximum horizontal resolution and the trace compresses as it lengthens;
// past the cap the window slides. Fully redrawn per sample (~7Hz).

// Snapped time->x mapping (see kShotWindowStepMs): stable between snaps so
// painting is incremental almost always.
static uint32_t shot_window_of(uint32_t elapsed) {
  if (elapsed <= kShotMinWindowMs) return kShotMinWindowMs;
  const uint32_t win =
      ((elapsed + kShotWindowStepMs - 1) / kShotWindowStepMs) * kShotWindowStepMs;
  return win > kShotMaxWindowMs ? kShotMaxWindowMs : win;
}
static uint32_t shot_tstart_of(uint32_t elapsed, uint32_t window) {
  if (elapsed <= window) return 0;
  return ((elapsed - window + kShotSlideStepMs - 1) / kShotSlideStepMs) *
         kShotSlideStepMs;  // sliding (past the cap) also snaps
}

// Exact fit: window = elapsed (floored at min_window, capped), the start
// sliding unsnapped past the cap. The frozen review's mapping (min 1 s) and
// the Continuous growth style's (min kShotMinWindowMs) — so a shot that ends
// in Continuous re-fits seamlessly into review.
static void shot_fit_mapping(uint32_t elapsed, uint32_t min_window,
                             uint32_t* window, uint32_t* t_start) {
  uint32_t win = elapsed;
  if (win < min_window) win = min_window;
  if (win > kShotMaxWindowMs) win = kShotMaxWindowMs;
  *window = win;
  *t_start = elapsed > win ? elapsed - win : 0;
}

static uint32_t lerp_u32(uint32_t a, uint32_t b, float f) {
  const float d = static_cast<float>(b >= a ? b - a : a - b) * f;
  return b >= a ? a + static_cast<uint32_t>(d) : a - static_cast<uint32_t>(d);
}

// The Smooth style's eased mapping at `now`: smoothstep between the mapping in
// force when the snap target last changed and that target.
static void shot_tween_at(const HomeWidgets& w, uint32_t now, uint32_t* window,
                          uint32_t* t_start) {
  const uint32_t dt = now - w.shot_tw_t0;
  float u = dt >= kShotTweenMs
                ? 1.0f
                : static_cast<float>(dt) / static_cast<float>(kShotTweenMs);
  u = u * u * (3.0f - 2.0f * u);
  *window = lerp_u32(w.shot_tw_from_win, w.shot_tw_to_win, u);
  *t_start = lerp_u32(w.shot_tw_from_ts, w.shot_tw_to_ts, u);
}

// The LIVE plot's time->x mapping under the window-growth style (see
// kShotTweenMs). Smooth keeps the snap targets but eases each change; a
// retarget mid-ease restarts from the mapping currently displayed, which is
// what turns the 2 s slide steps past the cap into a near-continuous scroll.
// Idempotent for a given `now`, so tick and redraw_full may both call it.
static void shot_live_mapping(HomeWidgets& w, uint32_t now, uint32_t* window,
                              uint32_t* t_start) {
  if (w.shot_xgrow == 2) {
    shot_fit_mapping(w.shot_elapsed_ms, kShotMinWindowMs, window, t_start);
    return;
  }
  const uint32_t win = shot_window_of(w.shot_elapsed_ms);
  const uint32_t ts = shot_tstart_of(w.shot_elapsed_ms, win);
  if (w.shot_xgrow != 1) {
    *window = win;
    *t_start = ts;
    return;
  }
  if (w.shot_tw_to_win == 0) {  // first mapping of the shot: nothing to ease from
    w.shot_tw_from_win = w.shot_tw_to_win = win;
    w.shot_tw_from_ts = w.shot_tw_to_ts = ts;
    w.shot_tw_t0 = now;
  } else if (win != w.shot_tw_to_win || ts != w.shot_tw_to_ts) {
    shot_tween_at(w, now, &w.shot_tw_from_win, &w.shot_tw_from_ts);
    w.shot_tw_to_win = win;
    w.shot_tw_to_ts = ts;
    w.shot_tw_t0 = now;
  }
  shot_tween_at(w, now, window, t_start);
}

// Physical slot of logical shot sample i (0 = oldest stored, shot_n-1 =
// newest). THE ring-index convention — every reader goes through this so a
// layout change can't drift one code path out of sync with the others.
static int shot_sample_idx(const HomeWidgets& w, int i) {
  return (w.shot_head - w.shot_n + i + 2 * ui::HomeWidgets::kShotCap) %
         ui::HomeWidgets::kShotCap;
}

// The newest stored sample's shot-time (0 when empty).
static uint32_t shot_t_last(const HomeWidgets& w) {
  if (w.shot_n == 0) return 0;
  return w.shot_ts[shot_sample_idx(w, w.shot_n - 1)];
}

// Logical sample i (0..shot_n-1) of `vals`, smoothed by the draw-time
// symmetric kernel in smooth_w (neighbors clamped at the ends). Stored samples
// stay RAW: review re-renders at whatever level is set, and CSV export ships
// the unfiltered series. The display lag (shot_display_time) is sized off
// smooth_hw so a painted sample's neighbors already exist — that is what makes
// the smoothing stable, since painted columns are never revisited.
static float shot_val(const HomeWidgets& w, const float* vals, int i) {
  if (w.smooth_hw <= 0) return vals[shot_sample_idx(w, i)];
  float acc = 0.0f;
  for (int d = -w.smooth_hw; d <= w.smooth_hw; ++d) {
    int j = i + d;
    if (j < 0) j = 0;
    if (j >= w.shot_n) j = w.shot_n - 1;
    acc += w.smooth_w[d < 0 ? -d : d] * vals[shot_sample_idx(w, j)];
  }
  return acc;
}

// Paint columns x0..x1 under the given mapping, advancing the sample cursor
// (w.shot_si) and the pen (w.flow_prev_y) — callable incrementally. Columns
// past t_limit (the one-event-behind display time; see shot_plot_tick) or past
// the recorded samples stay bare.
static void shot_plot_paint_columns(HomeWidgets& w, int x0, int x1, uint32_t window,
                                    uint32_t t_start, uint32_t t_limit) {
  const float* vals = (w.flow_mode == 1) ? w.shot_weights : w.shot_flows;
  auto sample_idx = [&w](int i) { return shot_sample_idx(w, i); };
  const uint16_t bright = flow_bright_color();
  uint32_t t_last = w.shot_n > 0 ? w.shot_ts[sample_idx(w.shot_n - 1)] : 0;
  if (t_last > t_limit) t_last = t_limit;
  for (int x = x0; x <= x1; ++x) {
    const uint32_t t =
        t_start + static_cast<uint32_t>(static_cast<uint64_t>(window) *
                                        static_cast<uint32_t>(x) /
                                        static_cast<uint32_t>(w.flow_w - 1));
    clear_flow_column(w, x);
    if (w.shot_n == 0 || t > t_last) {
      w.flow_prev_y = -1.0f;  // beyond the recorded trace: bare grid
      continue;
    }
    while (w.shot_si + 1 < w.shot_n && w.shot_ts[sample_idx(w.shot_si + 1)] <= t)
      ++w.shot_si;
    const int i0 = sample_idx(w.shot_si);
    float v = shot_val(w, vals, w.shot_si);
    if (w.shot_si + 1 < w.shot_n) {  // linear interpolation to the next sample
      const int i1 = sample_idx(w.shot_si + 1);
      const uint32_t t0 = w.shot_ts[i0], t1 = w.shot_ts[i1];
      if (t1 > t0 && t >= t0) {
        const float f = static_cast<float>(t - t0) / static_cast<float>(t1 - t0);
        const float v1 = shot_val(w, vals, w.shot_si + 1);
        v = v + (v1 - v) * f;
      }
    }
    const float y = flow_row(v, w.flow_h, w.flow_ymax);
    fill_flow_below(w, x, y, bright);
    draw_flow_segment(w, x, y, bright);
    w.flow_prev_y = y;
  }
}

// The column of shot-time `t` under a mapping.
static int shot_col_of(const HomeWidgets& w, uint32_t t, uint32_t window,
                       uint32_t t_start) {
  const uint32_t t_rel = t > t_start ? t - t_start : 0;
  int x = static_cast<int>(static_cast<uint64_t>(t_rel) *
                           static_cast<uint32_t>(w.flow_w - 1) / window);
  if (x > w.flow_w - 1) x = w.flow_w - 1;
  return x;
}


// One-event-behind display time: the edge animates toward the LAST-received
// sample instead of jumping when each new one arrives — smooth growth for a
// fixed lag of ~2.2 STORED-sample intervals (imperceptible for espresso).
// ALWAYS capped strictly BEFORE the second-newest sample: painted columns are
// final (x_painted only moves forward, they're never revisited), so both their
// interpolation endpoints must have COMPLETE smoothing kernels — a column at
// time t interpolates samples si..si+1 and shot_val(si+1) needs si+2. Capping
// at the newest sample let the edge paint one-sided-smoothed values under BLE
// jitter, leaving a permanent kink per occurrence (visible at medium/strong).
// The wall-clock lag does the smooth event-behind animation; the sample cap is
// the data-availability guard (a stall just pauses the edge).
//
// The lag is sized off the STORED cadence (shot_store_interval_ms), NOT the
// raw event rate: the ring stores at most one sample per kShotSampleMs, so on
// a fast scale (Umbra: ~20Hz, delivered in bursts per BLE connection event)
// an event-rate lag clamps to less than the storage interval and the edge
// alternates between gliding and waiting on the sample cap — the
// half-smooth/half-jerky motion. Keeping the lag past the stored cadence
// makes the wall clock the binding constraint the whole shot.
static uint32_t shot_display_time(const HomeWidgets& w) {
  float interval = w.shot_store_interval_ms;
  if (interval < static_cast<float>(kShotSampleMs))
    interval = static_cast<float>(kShotSampleMs);
  // A wider kernel reaches further ahead, so the lag has to cover it: hw+1.2
  // intervals, floored at the 2.2 that sizes the edge animation. Off/Light/
  // Medium (hw <= 1) therefore keep exactly today's timing; only Strong pays.
  float lag_iv = static_cast<float>(w.smooth_hw) + 1.2f;
  if (lag_iv < 2.2f) lag_iv = 2.2f;
  uint32_t lag = static_cast<uint32_t>(lag_iv * interval);
  if (lag < 150) lag = 150;
  if (lag > 1200) lag = 1200;
  uint32_t t = w.shot_elapsed_ms > lag ? w.shot_elapsed_ms - lag : 0;
  uint32_t t_safe = 0;
  // Data-availability cap. A column interpolates si..si+1 and shot_val(si+1)
  // reaches smooth_hw further, so the newest usable sample is hw+1 back from
  // the head — head-2 at hw=1 (as before), head-3 at hw=2.
  const int back = w.smooth_hw + 1;
  if (w.shot_n >= back + 1) {
    const int idx2 = (w.shot_head - back + 2 * ui::HomeWidgets::kShotCap) %
                     ui::HomeWidgets::kShotCap;
    const uint32_t ts2 = w.shot_ts[idx2];
    t_safe = ts2 > 0 ? ts2 - 1 : 0;
  }
  if (t > t_safe) t = t_safe;
  return t;
}

// Full repaint: re-fit the Y axis over the visible samples, repaint everything,
// stamp the mapping, whole-canvas invalidate. Used on window snaps, rescales,
// and the mode toggle; the per-frame path is incremental (shot_plot_tick).
// t_limit caps how far the trace draws (the display lag); UINT32_MAX = all.
static void shot_plot_redraw_full(HomeWidgets& w, uint32_t t_limit) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_w <= 1) return;
  uint32_t window, t_start;
  if (w.shot_exact_fit) {
    // Frozen review: the window IS the shot (plus lead-in/settle), so the
    // trace fills the width — no snapping, no dead-grid tail. Past the ring's
    // coverage the window pins to the cap and the start slides, unsnapped.
    shot_fit_mapping(w.shot_elapsed_ms, 1000, &window, &t_start);
  } else {
    shot_live_mapping(w, lv_tick_get(), &window, &t_start);
  }
  w.shot_map_window_ms = window;
  w.shot_map_tstart_ms = t_start;

  const float* vals = (w.flow_mode == 1) ? w.shot_weights : w.shot_flows;
  auto sample_idx = [&w](int i) { return shot_sample_idx(w, i); };
  // Y range over the visible samples (grow immediately, shrink with the same
  // half-scale hysteresis as the sweep so the axis doesn't pulse).
  float wmax = 0.0f;
  for (int i = 0; i < w.shot_n; ++i) {
    const int idx = sample_idx(i);
    if (w.shot_ts[idx] < t_start) continue;
    if (vals[idx] > wmax) wmax = vals[idx];
  }
  const float want = flow_nice_max(w.flow_mode, wmax);
  if (want > w.flow_ymax || (want < w.flow_ymax && wmax < w.flow_ymax * 0.5f)) {
    w.flow_ymax = want;
    set_flow_ylabels(w);
  }

  w.shot_si = 0;
  w.flow_prev_y = -1.0f;
  shot_plot_paint_columns(w, 0, w.flow_w - 1, window, t_start, t_limit);
  // The painted frontier: never past the newest sample (see shot_display_time).
  uint32_t t_edge = t_limit < w.shot_elapsed_ms ? t_limit : w.shot_elapsed_ms;
  const uint32_t t_last = shot_t_last(w);
  if (t_edge > t_last) t_edge = t_last;
  w.shot_x_painted = shot_col_of(w, t_edge, window, t_start);
  lv_obj_invalidate(w.flow_canvas);

  // Caption only when the rounded seconds change: Smooth/Continuous remap
  // (and land here) many times a second, and a label rewrite invalidates it.
  const int secs = static_cast<int>((window + 500) / 1000);
  if (w.flow_xspan_label != nullptr && secs != w.shot_caption_s) {
    w.shot_caption_s = secs;
    lv_label_set_text_fmt(w.flow_xspan_label, "%u s window",
                          static_cast<unsigned>(secs));
  }
}

// Reset the growth-style state for a fresh live plot: the ease restarts from
// nothing, the remap rate cap is open, the caption rewrites on first paint.
static void shot_reset_growth(HomeWidgets& w) {
  w.shot_tw_from_win = w.shot_tw_to_win = 0;
  w.shot_tw_from_ts = w.shot_tw_to_ts = 0;
  w.shot_tw_t0 = 0;
  w.shot_remap_tick = 0;
  w.shot_caption_s = -1;
}

void begin_shot_plot(HomeWidgets& w, float baseline_g) {
  if (w.flow_canvas == nullptr) return;
  reset_flow_graph(w);
  w.flow_shot_plot = true;
  w.shot_exact_fit = false;  // live plot: back to the snapped windows
  w.unwired_ring = false;    // wired shot takes the arrays (relative stamps)
  w.shot_baseline_g = baseline_g;
  w.shot_n = 0;
  w.shot_head = 0;
  w.shot_t0 = lv_tick_get();
  w.shot_elapsed_ms = 0;
  w.shot_last_sample_ms = 0;
  w.shot_store_interval_ms = 150.0f;  // re-learn the stored cadence per shot
  w.shot_x_painted = -1;  // first tick paints full
  w.shot_si = 0;
  w.shot_map_window_ms = 0;
  w.shot_map_tstart_ms = 0;
  w.shot_stall_since = 0;
  shot_reset_growth(w);
  // X labels: the shot plot's x maps time-from-shot-start, so the scroll
  // style's age ticks would lie — show the single window caption regardless
  // of the sweep style.
  for (lv_obj_t* l : w.flow_xlabels)
    if (l != nullptr) lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
  if (w.flow_xspan_label != nullptr) {
    lv_obj_remove_flag(w.flow_xspan_label, LV_OBJ_FLAG_HIDDEN);
    w.shot_caption_s = static_cast<int>(kShotMinWindowMs / 1000);
    lv_label_set_text_fmt(w.flow_xspan_label, "%u s window",
                          static_cast<unsigned>(w.shot_caption_s));
  }
}

void end_shot_plot(HomeWidgets& w) {
  if (!w.flow_shot_plot) return;
  w.flow_shot_plot = false;
  w.shot_exact_fit = false;
  reset_flow_graph(w);  // back to the live sweep on a fresh grid
  // The review's frozen values (the average flow, the final weight) end with
  // it: "--" until the live feed writes the next reading, which never comes
  // if the scale went away during the review.
  w.legend_gps = w.legend_g = -1.0f;
  update_flow_legend(w);
  if (w.flow_xspan_label != nullptr)
    lv_label_set_text_fmt(w.flow_xspan_label, "%d s window", w.flow_win_s);
  apply_flow_xaxis_labels(w);  // restore the labels for the active sweep style
}

void shot_plot_tick(HomeWidgets& w, const core::ScaleSnapshot& scale,
                    const core::ScaleSnapshot* bench) {
  if (!w.flow_shot_plot || w.flow_canvas == nullptr || w.flow_buf == nullptr ||
      w.flow_w <= 1)
    return;
  if (!scale.connected) return;  // controller cancels the shot; App ends the plot
  const uint32_t now = lv_tick_get();
  const float rw = scale.weight_g - w.shot_baseline_g;  // shot grams (see field)
  const float rf = update_flow_rate(w, scale, now);  // keep the rate window fed every call
  w.shot_elapsed_ms = now - w.shot_t0;

  // Sample storage is event-locked: record when the scale actually publishes
  // (whatever its stream rate), capped at kShotSampleMs spacing so a fast
  // scale can't outrun the ring's 60s coverage.
  bool full = w.shot_x_painted < 0;
  if (scale.seq != w.shot_seq_seen) {
    w.shot_seq_seen = scale.seq;
    // The legend's live values: the scroll path feeds them per step, but it
    // isn't running during a shot (the owner's X-8, 2026-11-02: g/s frozen).
    w.legend_g = rw;
    w.legend_gps = flow_gap(rf) ? -1.0f : rf;
    w.legend_bench_g = bench != nullptr && bench->connected ? bench->weight_g : -1.0f;
    update_flow_legend(w);
    if (w.shot_n == 0 || now - w.shot_last_sample_ms >= kShotSampleMs) {
      if (w.shot_n > 0) {  // track the achieved storage cadence (sizes the edge lag)
        const uint32_t dt = now - w.shot_last_sample_ms;
        if (dt < 2000)
          w.shot_store_interval_ms +=
              0.2f * (static_cast<float>(dt) - w.shot_store_interval_ms);
      }
      w.shot_last_sample_ms = now;
      w.shot_weights[w.shot_head] = rw;
      w.shot_flows[w.shot_head] = rf;
      w.shot_ts[w.shot_head] = w.shot_elapsed_ms;
      w.shot_head = (w.shot_head + 1) % ui::HomeWidgets::kShotCap;
      if (w.shot_n < ui::HomeWidgets::kShotCap) ++w.shot_n;
      const float want = flow_nice_max(w.flow_mode, (w.flow_mode == 1) ? rw : rf);
      if (want > w.flow_ymax) {  // Y grows on the new sample
        w.flow_ymax = want;
        set_flow_ylabels(w);
        full = true;
      }
    }
  }

  // Painting runs every call (not per event): the edge chases the one-behind
  // display time, so it glides a column or two per frame instead of jumping a
  // whole event-interval span at once. Full repaint only when the mapping
  // snaps or the Y axis grew.
  uint32_t window, t_start;
  shot_live_mapping(w, now, &window, &t_start);
  if (window != w.shot_map_window_ms || t_start != w.shot_map_tstart_ms) {
    // Snap remaps are rare (one per step) and always taken. Smooth and
    // Continuous move the mapping every frame — a full repaint each — so they
    // are rate-capped (kShotRemapMinMs); a capped frame paints incrementally
    // under the painted, slightly stale mapping, which is harmless.
    if (w.shot_xgrow == 0 || now - w.shot_remap_tick >= kShotRemapMinMs) {
      full = true;
    } else {
      window = w.shot_map_window_ms;
      t_start = w.shot_map_tstart_ms;
    }
  }
  const uint32_t t_disp = shot_display_time(w);
  if (full) {
    shot_plot_redraw_full(w, t_disp);
    w.shot_remap_tick = now;
    w.shot_stall_since = 0;  // a full repaint re-derives the frontier
    return;
  }
  const int x_new = shot_col_of(w, t_disp, window, t_start);
  if (x_new > w.shot_x_painted) {
    shot_plot_paint_columns(w, w.shot_x_painted + 1, x_new, window, t_start, t_disp);
    invalidate_flow_span(w, w.shot_x_painted + 1, x_new - w.shot_x_painted);
    w.shot_x_painted = x_new;
    w.shot_stall_since = 0;
  } else if (w.shot_stall_since == 0) {
    w.shot_stall_since = now;
  } else if (now - w.shot_stall_since > 2000) {
    // Self-heal watchdog: a live shot's frontier should never sit still for 2s
    // (even pre-infusion advances columns with time). A rare un-diagnosed
    // wedge froze the chart mid-shot with the stream healthy — a full repaint
    // re-derives ALL frontier state (mapping, sample cursor, pen, frontier)
    // from scratch, turning any such wedge into a <=2s hiccup.
    w.shot_stall_since = 0;
    shot_plot_redraw_full(w, t_disp);
  }
}

void rebase_shot_plot(HomeWidgets& w, float baseline_g) {
  if (!w.flow_shot_plot || w.flow_canvas == nullptr) return;
  // Keep the unbroken run of samples up to now: what lies before the last jump
  // was weighed without the cup, or before the tare.
  constexpr float kJumpG = 5.0f;  // kStepAbortG's spirit: not flow at 10 Hz
  int kept = w.shot_n > 0 ? 1 : 0;
  while (kept < w.shot_n) {
    const float d = w.shot_weights[shot_sample_idx(w, w.shot_n - kept)] -
                    w.shot_weights[shot_sample_idx(w, w.shot_n - kept - 1)];
    if (d > kJumpG || d < -kJumpG) break;
    ++kept;
  }
  w.shot_n = kept;  // the head stays: the kept samples are the newest
  const float delta = w.shot_baseline_g - baseline_g;
  for (int i = 0; i < w.shot_n; ++i) w.shot_weights[shot_sample_idx(w, i)] += delta;
  w.shot_baseline_g = baseline_g;
  // Re-fit the Y axis from scratch (the jump had blown it up) and repaint.
  w.shot_si = 0;
  w.shot_x_painted = -1;
  w.flow_ymax = flow_default_max(w.flow_mode);
  set_flow_ylabels(w);
  shot_plot_redraw_full(w, shot_display_time(w));
}

void finish_shot_plot(HomeWidgets& w) {
  if (!w.flow_shot_plot) return;
  // The edge runs one event interval behind while live — flush the trailing
  // sliver so the frozen review plot shows the complete shot, window fitted
  // to the shot instead of the live snaps.
  w.shot_exact_fit = true;
  shot_plot_redraw_full(w, UINT32_MAX);
}

void unwired_ring_tick(HomeWidgets& w, const core::ScaleSnapshot& scale) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_w <= 1) return;
  if (w.flow_shot_plot) return;  // review owns the arrays (rebased) — don't feed
  const uint32_t now = lv_tick_get();
  if (!w.unwired_ring) {
    // (Re)start the capture: after a review the arrays hold rebased leftovers.
    w.unwired_ring = true;
    w.shot_n = 0;
    w.shot_head = 0;
    w.shot_last_sample_ms = 0;
  }
  if (!scale.connected) return;  // gap in the ring; the detector aborts long ones
  // Event-locked storage at <=kShotSampleMs, exactly like shot_plot_tick. The
  // rate is computed only when a sample is actually stored (<=10Hz) — the live
  // sweep already fed the shared history this pass, so an every-call
  // recomputation would be pure redundancy at loop() rate.
  if (scale.seq == w.shot_seq_seen) return;
  w.shot_seq_seen = scale.seq;
  if (w.shot_n > 0 && now - w.shot_last_sample_ms < kShotSampleMs) return;
  const float rf = update_flow_rate(w, scale, now);
  w.shot_last_sample_ms = now;
  w.shot_weights[w.shot_head] = scale.weight_g;
  w.shot_flows[w.shot_head] = rf;
  w.shot_ts[w.shot_head] = now;  // ABSOLUTE — review_shot_plot rebases
  w.shot_head = (w.shot_head + 1) % ui::HomeWidgets::kShotCap;
  if (w.shot_n < ui::HomeWidgets::kShotCap) ++w.shot_n;
}

// Shared by enter_shot_plot_live / review_shot_plot: trim the absolute-stamped
// unwired ring to [t_start, t_end] and rebase the kept samples in place
// (absolute -> shot-relative, raw -> shot grams). The kept samples are a
// chronological suffix, so dropping the old ones is just shrinking shot_n —
// the head stays put and the (head - n + i) indexing still works. Returns the
// kept count.
//
// The pre-onset sanitize: t_start is lever-on, flow onset is t_start +
// lead_in_ms, and during preinfusion nothing lands in the cup — every
// pre-onset sample should read ~= baseline_g. A tare or cup placement inside
// the lead-in window breaks that (the detector's own baseline is safe — its
// flow window + step gates keep it tare-clean — but the ring is raw history),
// and painting it would put a huge cliff on the plot and blow up the Y fit.
// So the back-fill starts after the LAST pre-onset sample that deviates more
// than kLeadInSaneG from the baseline; the trace just begins a little later.
struct ShotRingRebase {
  int first;  // first kept logical index (under the PRE-rebase shot_n/head)
  int kept;   // samples rebased; the caller sets shot_n
};
static ShotRingRebase shot_ring_rebase(HomeWidgets& w, uint32_t t_start,
                                       uint32_t t_end, uint32_t lead_in_ms,
                                       float baseline_g) {
  constexpr float kLeadInSaneG = 5.0f;  // kStepAbortG's spirit: not scale noise
  auto sample_idx = [&w](int i) { return shot_sample_idx(w, i); };
  int first = w.shot_n;  // first kept logical index
  for (int i = 0; i < w.shot_n; ++i) {
    if (static_cast<int32_t>(w.shot_ts[sample_idx(i)] - t_start) >= 0) {
      first = i;
      break;
    }
  }
  for (int i = first; i < w.shot_n; ++i) {
    const int idx = sample_idx(i);
    if (w.shot_ts[idx] - t_start >= lead_in_ms) break;  // flow onset reached
    const float dev = w.shot_weights[idx] - baseline_g;
    if (dev > kLeadInSaneG || dev < -kLeadInSaneG) first = i + 1;
  }
  int kept = 0;
  for (int i = first; i < w.shot_n; ++i) {
    const int idx = sample_idx(i);
    if (static_cast<int32_t>(w.shot_ts[idx] - t_end) > 0) break;
    w.shot_ts[idx] -= t_start;           // absolute -> shot-relative
    w.shot_weights[idx] -= baseline_g;   // untared baseline -> shot grams
    ++kept;
  }
  return {first, kept};
}

void enter_shot_plot_live(HomeWidgets& w, uint32_t t_start, uint32_t lead_in_ms,
                          float baseline_g) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_w <= 1) return;
  const uint32_t now = lv_tick_get();
  // Rebase everything from t_start through now — nothing newer exists, so
  // unlike the review path the head never moves: the kept samples stay the
  // newest and shot_plot_tick keeps appending after them.
  w.shot_n = shot_ring_rebase(w, t_start, now, lead_in_ms, baseline_g).kept;
  w.unwired_ring = false;      // arrays are shot-relative now
  w.shot_baseline_g = baseline_g;  // subsequent appends stay in shot grams

  // Enter the LIVE shot-plot state: snapped windows (not the review fit), the
  // frontier restarts from a full back-fill paint, and the feeder hands over
  // to shot_plot_tick. shot_seq_seen and shot_last_sample_ms are deliberately
  // KEPT — the ring feeder maintained both on this same clock, so the
  // event-locking and the storage-cadence cap stay continuous.
  w.flow_shot_plot = true;
  w.shot_exact_fit = false;
  w.shot_t0 = t_start;
  w.shot_elapsed_ms = now - t_start;
  w.shot_store_interval_ms = 150.0f;  // re-learn (the ring never tracked it)
  w.shot_si = 0;
  w.shot_x_painted = -1;
  w.shot_map_window_ms = 0;
  w.shot_map_tstart_ms = 0;
  w.shot_stall_since = 0;
  shot_reset_growth(w);
  for (lv_obj_t* l : w.flow_xlabels)
    if (l != nullptr) lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
  if (w.flow_xspan_label != nullptr)
    lv_obj_remove_flag(w.flow_xspan_label, LV_OBJ_FLAG_HIDDEN);
  // Re-fit the axis from scratch: the live sweep may have left it elevated,
  // and redraw_full's shrink hysteresis would otherwise keep that scale.
  w.flow_ymax = flow_default_max(w.flow_mode);
  set_flow_ylabels(w);
  shot_plot_redraw_full(w, shot_display_time(w));  // back-fill, live edge lag
}

void review_shot_plot(HomeWidgets& w, uint32_t t_start, uint32_t t_end,
                      uint32_t lead_in_ms, float baseline_g) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_w <= 1) return;
  const ShotRingRebase r =
      shot_ring_rebase(w, t_start, t_end, lead_in_ms, baseline_g);
  // Head sits after the last KEPT sample now (anything newer than t_end is
  // discarded by walking the head back over it — computed under the pre-rebase
  // shot_n/head, so before shot_n shrinks). kept == 0 (scale dark the whole
  // shot) still freezes — a bare grid — so the review UX stays coherent.
  if (r.kept > 0)
    w.shot_head =
        (shot_sample_idx(w, r.first + r.kept - 1) + 1) % ui::HomeWidgets::kShotCap;
  w.shot_n = r.kept;
  w.unwired_ring = false;  // arrays are shot-relative until the next ring start

  // Enter the frozen shot-plot state and paint once, complete (no display lag).
  w.flow_shot_plot = true;
  w.shot_exact_fit = true;  // window = the shot, not the live snaps
  w.shot_t0 = t_start;
  w.shot_elapsed_ms = t_end - t_start;
  w.shot_si = 0;
  w.shot_x_painted = -1;
  w.shot_map_window_ms = 0;
  w.shot_map_tstart_ms = 0;
  w.shot_stall_since = 0;
  for (lv_obj_t* l : w.flow_xlabels)
    if (l != nullptr) lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
  if (w.flow_xspan_label != nullptr)
    lv_obj_remove_flag(w.flow_xspan_label, LV_OBJ_FLAG_HIDDEN);
  // Re-fit the axis from scratch: the live sweep may have left it elevated,
  // and redraw_full's shrink hysteresis would otherwise keep that scale.
  w.flow_ymax = flow_default_max(w.flow_mode);
  set_flow_ylabels(w);
  shot_plot_redraw_full(w, UINT32_MAX);
}

void set_review_avg_flow(HomeWidgets& w, float gps) {
  // Only on the frozen shot plot: without it the legend would show an average
  // with nothing marking it as one.
  if (!w.flow_shot_plot || !w.shot_exact_fit) return;
  w.legend_gps = gps < 0.0f ? -1.0f : gps;
  update_flow_legend(w);
}

int export_shot_series(const HomeWidgets& w, core::ShotSample* out, int max) {
  int n = w.shot_n < max ? w.shot_n : max;
  for (int i = 0; i < n; ++i) {
    const int idx = shot_sample_idx(w, i);
    out[i].t_ms = w.shot_ts[idx];
    out[i].weight_g = w.shot_weights[idx];
    out[i].flow_gps = w.shot_flows[idx];
  }
  return n;
}

// Smoothing levels. Light and Medium stay 3-point and differ only in how hard
// they average; Strong widens to 5-point, so it is both smoother AND further
// behind. Capping at 5 is deliberate: half-width 2 is the most the shot plot's
// existing 2.2-interval lag can absorb without the edge animation changing for
// the lower levels. Weights are centre, +-1, +-2 and must sum to 1 over the
// full symmetric span (w0 + 2*w1 + 2*w2 == 1).
struct SmoothLevel {
  int hw;
  float w[HomeWidgets::kSmoothMaxHw + 1];
};
static constexpr SmoothLevel kSmoothLevels[] = {
    {0, {1.00f, 0.00f, 0.00f}},  // Off    — raw, no lag
    {1, {0.70f, 0.15f, 0.00f}},  // Light  — 3-point, unchanged
    {1, {0.50f, 0.25f, 0.00f}},  // Medium — 3-point, unchanged
    {2, {0.28f, 0.22f, 0.14f}},  // Strong — 5-point
};

void set_shot_smoothing(HomeWidgets& w, int level) {
  const SmoothLevel& s = kSmoothLevels[level & 3];
  w.smooth_hw = s.hw;
  for (int i = 0; i <= HomeWidgets::kSmoothMaxHw; ++i) w.smooth_w[i] = s.w[i];
  w.flow_dl_n = 0;  // span changed: reprime rather than mix two kernel widths
  // Repaint an on-screen shot plot in place (frozen review, or mid-shot — the
  // live edge briefly runs unlagged, then resumes normally).
  //
  // The live sweep is deliberately NOT repainted: already-painted columns keep
  // the old kernel and the new one applies from here on, so the boundary
  // scrolls left over the window and you can see both settings side by side on
  // the same data. That is the point — it is the only way to actually compare
  // levels — so the asymmetry with the shot plot is intended, not an
  // oversight. (It is also the only option as built: the live ring stores
  // post-filter values, so there is no raw history to re-derive from. Adding
  // parallel raw rings would allow an instant repaint; that was considered and
  // rejected in favour of the side-by-side comparison.)
  if (w.flow_shot_plot) shot_plot_redraw_full(w, UINT32_MAX);
}

void set_shot_window_growth(HomeWidgets& w, int mode) {
  w.shot_xgrow = mode < 0 ? 0 : (mode > 2 ? 2 : mode);
  // A live plot re-derives its mapping on the next tick; the ease restarts
  // from nothing so a mid-shot switch never interpolates between styles.
  w.shot_tw_from_win = w.shot_tw_to_win = 0;
  w.shot_tw_from_ts = w.shot_tw_to_ts = 0;
  w.shot_tw_t0 = 0;
}

// Push one live sample pair into the delay line and return the kernel-weighted
// centre — the sample smooth_hw steps back. Called once per scroll step (NOT
// per frame: the sweep advances far slower than the render loop, and advancing
// the line per frame would race the plot). hw = 0 is the identity.
static void flow_smooth_push(HomeWidgets& w, float rw, float rf, float* out_w,
                             float* out_f) {
  const int span = 2 * w.smooth_hw + 1;
  if (span <= 1) {
    *out_w = rw;
    *out_f = rf;
    return;
  }
  if (w.flow_dl_n < span) {  // cold: prime flat so the trace doesn't ramp from 0
    for (int i = 0; i < span; ++i) {
      w.flow_dl_w[i] = rw;
      w.flow_dl_f[i] = rf;
    }
    w.flow_dl_n = span;
  } else {
    for (int i = 0; i + 1 < span; ++i) {
      w.flow_dl_w[i] = w.flow_dl_w[i + 1];
      w.flow_dl_f[i] = w.flow_dl_f[i + 1];
    }
    w.flow_dl_w[span - 1] = rw;
    w.flow_dl_f[span - 1] = rf;
  }
  float aw = 0.0f, af = 0.0f;
  for (int d = -w.smooth_hw; d <= w.smooth_hw; ++d) {
    const float k = w.smooth_w[d < 0 ? -d : d];
    aw += k * w.flow_dl_w[w.smooth_hw + d];
    af += k * w.flow_dl_f[w.smooth_hw + d];
  }
  *out_w = aw;
  *out_f = af;
}

void flow_graph_tick(HomeWidgets& w, const core::ScaleSnapshot& scale,
                     const core::ScaleSnapshot* bench, bool hold) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_weights == nullptr ||
      w.flow_flows == nullptr || w.flow_w <= 0)
    return;
  // `hold` = the user paused the graph (issue #16): the rings, the cursor and
  // the rate window keep running exactly as live, but no pixel, label or
  // legend is touched, so the picture on screen stays put. flow_graph_resume
  // repaints from the rings, and the trace carries on with the paused stretch
  // drawn in.

  // Both rings are fed whenever their scale is connected, whichever side of
  // the swap card shows — so switching sides reveals the full history, not a
  // hole for the time spent on the other side. The sweep runs while the
  // series ON SHOW has data (or, beside the graph, either does).
  const bool esp_on = scale.connected;
  const bool bench_on = w.bench_weights != nullptr && bench != nullptr && bench->connected;
  // The sweep runs — and keeps feeding every connected scale's ring — while
  // EITHER scale is up, even if the side on show has nothing to draw (an
  // empty grid then; the other scale's history is intact when it comes
  // back on show). Only with nothing connected does the plot blank and
  // idle until a scale reconnects.
  if (!esp_on && !bench_on) {
    if (hold) {  // keep the held picture; App ends the pause, then this blanks it
      w.flow_tick = lv_tick_get();  // no backlog of steps for the outage
      return;
    }
    if (!w.flow_blanked) {
      reset_flow_graph(w);
      reset_flow_history(w);  // reconnect weights won't relate to these samples
      w.legend_gps = w.legend_g = w.legend_bench_g = -1.0f;  // "--", like the plot
      update_flow_legend(w);
    }
    return;
  }
  w.flow_blanked = false;
  if (!esp_on) reset_flow_history(w);  // the rate window must not span a gap

  const uint32_t now = lv_tick_get();
  if (w.flow_tick == 0) {  // first call: start the clock, nothing to advance yet
    w.flow_tick = now;
    return;
  }
  w.flow_accum_ms += now - w.flow_tick;
  w.flow_tick = now;
  // One "step" scrolls kFlowStepPx pixels and triggers one whole-plot re-blit, so
  // its time budget is kFlowStepPx pixels' worth (same average speed, fewer
  // blits). Pace comes from populate_flow_graph's refresh-quantized flow_px_ms
  // (the anti-"pumping" quantization); fall back to the raw computation if a
  // stale HomeWidgets ever arrives without it.
  const uint32_t px_ms =
      w.flow_px_ms > 0 ? w.flow_px_ms
                       : static_cast<uint32_t>(kFlowWindowS) * 1000u /
                             static_cast<uint32_t>(w.flow_w);
  const uint32_t ms_per_step = static_cast<uint32_t>(kFlowStepPx) * px_ms;
  if (ms_per_step == 0) return;

  // Flow = trailing-window derivative over the time-stamped weight history
  // (update_flow_rate — shared with the shot plot). A rising weight is real
  // flow; a falling one (cup removed) is negative, handled per drop-negative.
  // With the espresso scale away its columns are no-data (pen up), never 0.
  float rw = kFlowNoData, rf = kFlowNoData;
  if (esp_on) {
    const float rrw = scale.weight_g;  // g (signed; the scale streams weight, not flow)
    const float rrf = update_flow_rate(w, scale, now);
    // Smooth on the way IN, gated on a step actually happening this frame — the
    // delay line advances with the plot, not with the render loop. What lands in
    // the ring is therefore already filtered, which keeps the Y auto-range, the
    // mode toggle and every redraw-from-ring path consistent with no extra work.
    rw = rrw;
    rf = rrf;
    if (w.flow_accum_ms >= ms_per_step) flow_smooth_push(w, rrw, rrf, &rw, &rf);
  }
  const float bw = bench_on ? bench->weight_g : kFlowNoData;  // bench weight, raw

  const int scope_start = w.flow_cursor;  // for the scope-mode partial invalidation
  bool scope_wrapped = false;             // a wrap forces a full re-blit (dim redraw)
  int steps = 0;
  if (!w.flow_scope_mode) {
    // Scroll: shift the plot + both rings left by ALL accumulated steps in ONE
    // memmove, then paint the vacated right-edge columns. Per-step shifting
    // re-moved the whole ~half-MB canvas once per step — at >1 step/frame
    // (routine at 20fps) that doubled the dominant PSRAM cost of this path
    // for identical output (profiled on the 5": pump ~6ms/frame, mostly here).
    while (w.flow_accum_ms >= ms_per_step && steps < w.flow_w) {
      w.flow_accum_ms -= ms_per_step;
      ++steps;
    }
    if (steps > 0) {
      int px = steps * kFlowStepPx;
      if (px > w.flow_w) px = w.flow_w;
      for (int y = 0; !hold && y < w.flow_h; ++y) {
        uint16_t* row = w.flow_buf + static_cast<size_t>(y) * w.flow_stride;
        std::memmove(row, row + px, static_cast<size_t>(w.flow_w - px) * sizeof(uint16_t));
      }
      std::memmove(w.flow_weights, w.flow_weights + px,
                   static_cast<size_t>(w.flow_w - px) * sizeof(float));
      std::memmove(w.flow_flows, w.flow_flows + px,
                   static_cast<size_t>(w.flow_w - px) * sizeof(float));
      if (w.bench_weights != nullptr)
        std::memmove(w.bench_weights, w.bench_weights + px,
                     static_cast<size_t>(w.flow_w - px) * sizeof(float));
      for (int x = w.flow_w - px; x < w.flow_w; ++x) {
        w.flow_weights[x] = rw;
        w.flow_flows[x] = rf;
        if (w.bench_weights != nullptr) w.bench_weights[x] = bw;
        if (!hold) paint_flow_column(w, x, false);
      }
    }
  } else {
    // Scope: advance a wrapping write head, paint only its column bright + a blank gap
    // ahead. On wrap, re-draw the finished sweep dim so the fresh edge stands out.
    while (w.flow_accum_ms >= ms_per_step && steps < w.flow_w) {
      w.flow_accum_ms -= ms_per_step;
      ++steps;
      for (int i = 0; i < kFlowStepPx; ++i) {
        int c = w.flow_cursor + 1;
        if (c >= w.flow_w) c = 0;
        w.flow_cursor = c;
        w.flow_weights[c] = rw;
        w.flow_flows[c] = rf;
        if (w.bench_weights != nullptr) w.bench_weights[c] = bw;
        if (hold) continue;
        if (c == 0) {  // wrapped: age the just-finished sweep to dim, pen up for the new
          redraw_flow_from_ring(w);
          scope_wrapped = true;
          w.flow_prev_y = -1;
          w.bench_prev_y = -1;
        }
        paint_flow_column(w, c, false);
        clear_flow_scope_gap(w, c);  // blank gap just ahead of the head
      }
    }
  }
  if (steps == 0 || hold) return;
  // The legend's live values follow the plot's steps on both paths (the
  // scope branch used to be left out).
  w.legend_g = flow_gap(rw) ? -1.0f : rw;
  w.legend_gps = flow_gap(rf) ? -1.0f : rf;
  w.legend_bench_g = flow_gap(bw) ? -1.0f : bw;
  update_flow_legend(w);

  // Auto-range the Y axis: grow immediately to fit the window's peak; shrink back
  // toward the mode default only once the peak drops below half scale (hysteresis,
  // so it settles instead of flip-flopping at a threshold). On a change, redraw the
  // whole plot from the ring (existing pixels are at the old scale). The bench
  // overlay's right axis ranges the same way on its own ring.
  const float wmax = ring_peak(flow_active_ring(w), w.flow_w);
  const float want = flow_nice_max(w.flow_mode, wmax);
  const bool grow = want > w.flow_ymax;
  const bool shrink = want < w.flow_ymax && wmax < w.flow_ymax * 0.5f;
  bool rescaled = false;
  if (grow || shrink) {
    w.flow_ymax = want;
    rescaled = true;
  }
  if (w.bench_overlay && w.bench_weights != nullptr && w.flow_mode != 2) {
    const float bmax = ring_peak(w.bench_weights, w.flow_w);
    const float bwant = flow_nice_max(2, bmax);
    if (bwant > w.bench_ymax || (bwant < w.bench_ymax && bmax < w.bench_ymax * 0.5f)) {
      w.bench_ymax = bwant;
      rescaled = true;
    }
  }
  if (rescaled) {
    redraw_flow_from_ring(w);
    set_flow_ylabels(w);
  }

  if (!w.flow_scope_mode || rescaled || scope_wrapped) {
    // Scroll shifts everything; a rescale/wrap redrew everything: re-blit the whole plot.
    lv_obj_invalidate(w.flow_canvas);
  } else {
    // Scope: only the columns written this tick (+ the gap ahead) changed.
    invalidate_flow_span(w, scope_start + 1, steps * kFlowStepPx + kFlowScopeGapPx);
  }
}

// Re-fit the axis to the active ring's peak and repaint — after a mode change
// (the unit toggle, the ESPRESSO | BENCH switch).
static void refit_flow_axis(HomeWidgets& w);

void flow_graph_resume(HomeWidgets& w) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_weights == nullptr ||
      w.flow_flows == nullptr || w.flow_shot_plot)
    return;
  // The rings ran on while the picture was held: repaint all of it at a
  // freshly fitted scale. The next tick writes the legend and carries on.
  if (w.bench_overlay && w.bench_weights != nullptr && w.flow_mode != 2)
    w.bench_ymax = flow_nice_max(2, ring_peak(w.bench_weights, w.flow_w));
  refit_flow_axis(w);
  if (w.flow_scope_mode && !w.flow_blanked) clear_flow_scope_gap(w, w.flow_cursor);
}

void set_flow_paused_hint(HomeWidgets& w, bool on) {
  // The pill hangs off whichever x-axis label the sweep style shows: right of
  // the "N s window" caption (scope), or in the free middle of the age ticks
  // (scroll). It is a child of that label, created for the pause and deleted
  // after it, so nothing in the card moves and no widget pointer is kept.
  lv_obj_t* hosts[] = {w.flow_xspan_label, w.flow_xlabels[1]};
  for (lv_obj_t* h : hosts) {
    if (h == nullptr) continue;
    while (lv_obj_get_child_count(h) > 0) lv_obj_delete(lv_obj_get_child(h, 0));
    lv_obj_remove_flag(h, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  }
  if (!on) return;
  lv_obj_t* host = w.flow_scope_mode ? w.flow_xspan_label : w.flow_xlabels[1];
  if (host == nullptr) return;
  lv_obj_add_flag(host, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_t* pill = lv_label_create(host);
  lv_label_set_text(pill, "PAUSED");
  lv_obj_set_style_text_font(pill, ui::font_dp(14), 0);
  lv_obj_set_style_text_color(pill, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_color(pill, lv_color_hex(ui::theme::warn()), 0);
  lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_pad_hor(pill, ui::dp(7), 0);
  lv_obj_add_flag(pill, LV_OBJ_FLAG_IGNORE_LAYOUT);
  lv_obj_remove_flag(pill, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_update_layout(host);  // the offsets below need both real widths
  if (w.flow_scope_mode) {
    // Right of the caption's text (an OUT_ align is not honoured for a child).
    lv_obj_align(pill, LV_ALIGN_LEFT_MID, lv_obj_get_width(host) + ui::dp(8), 0);
  } else {
    // Centre it between the 1/3 and 2/3 ticks: half a tick spacing right of
    // this label's left edge (the label sits dp(12) left of its tick).
    lv_obj_align(pill, LV_ALIGN_LEFT_MID,
                 ui::dp(12) + w.flow_w / 6 - lv_obj_get_width(pill) / 2, 0);
  }
}

static void refit_flow_axis(HomeWidgets& w) {
  if (w.flow_blanked) {
    w.flow_ymax = flow_default_max(w.flow_mode);
    set_flow_ylabels(w);
    lv_obj_invalidate(w.flow_canvas);
    return;
  }
  w.flow_ymax = flow_nice_max(w.flow_mode, ring_peak(flow_active_ring(w), w.flow_w));
  set_flow_ylabels(w);
  redraw_flow_from_ring(w);
  lv_obj_invalidate(w.flow_canvas);
}

void toggle_flow_mode(HomeWidgets& w) {
  if (w.flow_canvas == nullptr || w.flow_buf == nullptr || w.flow_weights == nullptr ||
      w.flow_flows == nullptr)
    return;
  if (w.flow_mode == 2) return;  // the BENCH side is grams, full stop
  w.flow_mode ^= 1;
  w.flow_mode_saved = w.flow_mode;
  // Both rings are kept live by flow_graph_tick, so the existing trace survives the
  // switch: re-scale the axis to the now-active quantity's window peak and redraw in
  // the new unit (unless blanked — leave the empty grid until the scale reconnects).
  update_flow_legend(w);
  if (w.flow_shot_plot) {
    // The shot plot redraws wholesale from its own samples (works frozen in
    // review too): re-fit the axis for the new quantity and repaint.
    w.flow_ymax = flow_default_max(w.flow_mode);
    set_flow_ylabels(w);
    shot_plot_redraw_full(w, UINT32_MAX);
    return;
  }
  refit_flow_axis(w);
}

void show_bench_side(HomeWidgets& w, bool bench) {
  if (!w.bench_enabled || w.bench_only || w.bench_mode != 0 || w.bench_card == nullptr ||
      w.scale_card == nullptr)
    return;
  w.bench_side = bench;
  // One card in the panel slot at a time: hidden objects leave the flex row.
  if (bench) {
    lv_obj_add_flag(w.scale_card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(w.bench_card, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(w.bench_card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(w.scale_card, LV_OBJ_FLAG_HIDDEN);
  }
  // The pills: the active one filled in its colour, the other bare.
  for (int i = 0; i < 2; ++i) {
    if (w.seg_espresso[i] != nullptr) {
      lv_obj_set_style_bg_opa(w.seg_espresso[i], bench ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
      ui::set_text_color(w.seg_espresso_label[i],
                         bench ? ui::theme::muted() : ui::theme::bg());
    }
    if (w.seg_bench[i] != nullptr) {
      lv_obj_set_style_bg_opa(w.seg_bench[i], bench ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
      ui::set_text_color(w.seg_bench_label[i], bench ? ui::theme::bg() : ui::theme::muted());
    }
  }
  // The graph follows the card: bench grams on the BENCH side, the espresso
  // unit it had before on the ESPRESSO side. While the shot plot owns the
  // canvas (App refuses the BENCH side then; the snap back to ESPRESSO at a
  // shot's start arrives before begin_shot_plot) the mode is left alone — the
  // shot plot reads it for its axis and unit.
  if (w.flow_canvas == nullptr || w.bench_weights == nullptr || w.flow_shot_plot) return;
  const int want = bench ? 2 : w.flow_mode_saved;
  if (want == w.flow_mode) return;
  if (w.flow_mode != 2) w.flow_mode_saved = w.flow_mode;
  w.flow_mode = want;
  w.flow_prev_y = -1;
  update_flow_legend(w);
  refit_flow_axis(w);
}

void set_flow_drop_negative(HomeWidgets& w, bool on) {
  w.flow_drop_negative = on;
  if (w.flow_flows == nullptr) return;
  // The g/s ring was recorded under the old policy — clear it so the trace doesn't
  // mix clamped and unclamped history. The weight ring is unaffected.
  for (int x = 0; x < w.flow_w; ++x) w.flow_flows[x] = kFlowNoData;
  if (w.flow_mode == 0 && !w.flow_blanked) {  // g/s shown -> redraw the now-empty plot
    w.flow_ymax = flow_default_max(0);
    set_flow_ylabels(w);
    redraw_flow_from_ring(w);
    lv_obj_invalidate(w.flow_canvas);
  }
}

void apply_flow_xaxis_labels(HomeWidgets& w) {
  const bool scope = w.flow_scope_mode;
  for (lv_obj_t* xl : w.flow_xlabels) {
    if (xl == nullptr) continue;
    if (scope) lv_obj_add_flag(xl, LV_OBJ_FLAG_HIDDEN);   // age ticks lie in scope mode
    else lv_obj_remove_flag(xl, LV_OBJ_FLAG_HIDDEN);
  }
  if (w.flow_xspan_label != nullptr) {
    if (scope) lv_obj_remove_flag(w.flow_xspan_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(w.flow_xspan_label, LV_OBJ_FLAG_HIDDEN);
  }
}

void set_flow_scope_mode(HomeWidgets& w, bool on) {
  w.flow_scope_mode = on;
  apply_flow_xaxis_labels(w);
  if (w.flow_weights == nullptr || w.flow_flows == nullptr) return;
  // Scroll and scope index the ring/pixels differently, so the existing trace can't
  // carry over — reset to an empty grid and let the tick refill it in the new style.
  w.flow_cursor = 0;
  w.flow_prev_y = -1;
  w.bench_prev_y = -1;
  w.flow_tick = 0;
  w.flow_accum_ms = 0;
  w.flow_blanked = false;
  w.flow_ymax = flow_default_max(w.flow_mode);
  w.bench_ymax = flow_default_max(2);
  for (int x = 0; x < w.flow_w; ++x) {
    w.flow_weights[x] = kFlowNoData;
    w.flow_flows[x] = kFlowNoData;
    if (w.bench_weights != nullptr) w.bench_weights[x] = kFlowNoData;
    clear_flow_column(w, x);
  }
  set_flow_ylabels(w);
  if (w.flow_canvas != nullptr) lv_obj_invalidate(w.flow_canvas);
}

}  // namespace ui
