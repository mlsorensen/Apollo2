#pragma once

#include <lvgl.h>

#include <cstddef>
#include <functional>

// Shared UI widget factories. Centralizes our tweaks to LVGL's defaults so every
// screen stays consistent (and we don't repeat per-widget overrides).

namespace ui {

// Press-feedback hook: every make_button() button calls this on LV_EVENT_PRESSED
// (the moment the button activates — a scroll passing over a button never
// presses it). App points it at core::ISound so audio boards click; nullptr
// (the default) disables it. Evaluated at event time, so it can be set before
// or after buttons are built.
void set_button_press_hook(std::function<void()> hook);

// Fire the press hook manually — for buttons NOT built by make_button (e.g.
// the tabview's own tab-bar buttons) that should still give press feedback.
void play_button_press();

// Our button: an LVGL button with the default theme's (unthemed, blueish) drop
// shadow removed. Use this instead of lv_button_create everywhere.
lv_obj_t* make_button(lv_obj_t* parent);

// A round +/- stepper button: `size`x`size` circle on the card color, centered
// `symbol` glyph in `font`. Shared by Settings and Home.
lv_obj_t* make_step_button(lv_obj_t* parent, const char* symbol, int size,
                           const lv_font_t* font);

// The compiled-in Montserrat nearest to `px * ui::scale()` (ties round up).
// Layout code asks for its tier's design size and high-DPI boards (scale > 1)
// get the next-larger face automatically. Identity at scale 1.0 for the sizes
// the UI uses (every design size is in the compiled-in set).
const lv_font_t* font_dp(int px);
// The same face as font_dp(px) plus the average sign (U+00D8, "\xC3\x98"),
// which LVGL's built-in Montserrat lacks: a one-glyph font per size that falls
// back to the built-in one (src/ui/avg_font.c, tools/gen_avg_font.py).
const lv_font_t* font_avg_dp(int px);

// Change-detecting setters for the periodic update paths. LVGL's setters
// invalidate UNCONDITIONALLY — lv_label_set_text reallocs + invalidates even
// for identical text, and style sets mark a refresh even for the same value.
// The 2Hz App::refresh() re-sets dozens of Home widgets; on the S3's software
// renderer the resulting no-op invalidations doubled every ~500ms render pass
// (~130ms vs ~60ms — the visible scroll-graph "pumping", profiled 2026-07).
// These skip the set when nothing changed. Null-safe (no-op on null).
void set_text(lv_obj_t* label, const char* text);
void set_bg_color(lv_obj_t* obj, uint32_t hex);
void set_text_color(lv_obj_t* obj, uint32_t hex);
void set_border_color(lv_obj_t* obj, uint32_t hex);

// A scale's advertised name made readable: "BOOKOO_THEMIS" -> "Bookoo Themis",
// "LUNAR-A1B2" -> "Lunar" (the serial suffix after '-' dropped). Writes at most
// n-1 chars + NUL into out; returns out.
const char* friendly_scale_name(const char* adv, char* out, size_t n);

}  // namespace ui
