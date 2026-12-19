#include "ui/settings_tab.h"

#include <string>

#include <cstdio>

#include "core/schedule.h"

#include "ui/theme.h"
#include "ui/timezones.h"
#include "ui/widgets.h"

namespace {

// A muted group heading inside a menu page ("Connection", "Brew", ...).
void section_label(lv_obj_t* parent, const char* text, const lv_font_t* font) {
  lv_obj_t* l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(l, font, 0);
}

// Lay out a menu page as a padded vertical column (the page itself scrolls).
void page_column(lv_obj_t* page, bool compact, int row_gap) {
  lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(page, ui::dp(compact ? 8 : 12), 0);
  lv_obj_set_style_pad_row(page, row_gap, 0);
  // OPAQUE page background (same color as the screen, so visually identical):
  // a transparent scrollable forces LVGL to re-render every layer beneath it
  // on each scroll frame — the bulk of the settings-scroll CPU cost.
  lv_obj_set_style_bg_color(page, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
}

// Connection panel (saved row + Scan + status + results list), shared by Micra
// and Scale. `out_setup` is the Micra-only token "Setup" button — pass nullptr to
// omit it (scales need no token). The list sizes to content so the page scrolls.
// `out_prefs` (optional) receives an empty container just under the saved row
// for link preferences: they belong with the saved device, and putting them
// after the results list would let a scan push them off-screen.
void build_connection_panel(lv_obj_t* panel, const lv_font_t* font, int btn_h,
                            lv_obj_t** out_saved_row, lv_obj_t** out_saved_label,
                            lv_obj_t** out_setup, lv_obj_t** out_connect,
                            lv_obj_t** out_connect_label, lv_obj_t** out_forget,
                            lv_obj_t** out_prefs, lv_obj_t** out_scan,
                            lv_obj_t** out_status, lv_obj_t** out_list,
                            const char* scan_hint) {
  // Saved name + action buttons inline. The name (no "Saved:" prefix) may wrap to
  // two lines on compact — that's fine.
  *out_saved_row = lv_obj_create(panel);
  lv_obj_remove_style_all(*out_saved_row);
  lv_obj_set_width(*out_saved_row, lv_pct(100));
  lv_obj_set_height(*out_saved_row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(*out_saved_row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(*out_saved_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                        LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(*out_saved_row, ui::dp(6), 0);
  lv_obj_add_flag(*out_saved_row, LV_OBJ_FLAG_HIDDEN);

  *out_saved_label = lv_label_create(*out_saved_row);
  lv_obj_set_style_text_color(*out_saved_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(*out_saved_label, font, 0);
  lv_obj_set_flex_grow(*out_saved_label, 1);

  if (out_setup != nullptr) {
    *out_setup = ui::make_button(*out_saved_row);
    lv_obj_set_height(*out_setup, btn_h);
    lv_obj_set_style_bg_color(*out_setup, lv_color_hex(ui::theme::accent()), 0);
    lv_obj_t* setup_lbl = lv_label_create(*out_setup);
    lv_label_set_text(setup_lbl, "Setup");
    lv_obj_set_style_text_color(setup_lbl, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(setup_lbl, font, 0);
    lv_obj_center(setup_lbl);
  }

  *out_connect = ui::make_button(*out_saved_row);
  lv_obj_set_height(*out_connect, btn_h);
  lv_obj_set_style_bg_color(*out_connect, lv_color_hex(ui::theme::accent()), 0);
  *out_connect_label = lv_label_create(*out_connect);
  lv_label_set_text(*out_connect_label, "Disconnect");
  lv_obj_set_style_text_color(*out_connect_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(*out_connect_label, font, 0);
  lv_obj_center(*out_connect_label);
  lv_obj_add_flag(*out_connect, LV_OBJ_FLAG_HIDDEN);

  *out_forget = ui::make_button(*out_saved_row);
  lv_obj_set_height(*out_forget, btn_h);
  lv_obj_set_style_bg_color(*out_forget, lv_color_hex(ui::theme::alert()), 0);
  lv_obj_t* forget_lbl = lv_label_create(*out_forget);
  lv_label_set_text(forget_lbl, "Forget");
  lv_obj_set_style_text_color(forget_lbl, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(forget_lbl, font, 0);
  lv_obj_center(forget_lbl);

  if (out_prefs != nullptr) {
    *out_prefs = lv_obj_create(panel);
    lv_obj_remove_style_all(*out_prefs);
    lv_obj_set_width(*out_prefs, lv_pct(100));
    lv_obj_set_height(*out_prefs, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(*out_prefs, LV_FLEX_FLOW_COLUMN);
    // Inherit the page's row gap so extra rows sit on the same rhythm as the
    // panel's own children rather than butting together.
    lv_obj_set_style_pad_row(*out_prefs, lv_obj_get_style_pad_row(panel, LV_PART_MAIN), 0);
  }

  *out_scan = ui::make_button(panel);
  lv_obj_set_width(*out_scan, lv_pct(100));
  lv_obj_set_height(*out_scan, btn_h);
  lv_obj_set_style_bg_color(*out_scan, lv_color_hex(ui::theme::accent()), 0);
  lv_obj_t* btn_lbl = lv_label_create(*out_scan);
  lv_label_set_text(btn_lbl, LV_SYMBOL_REFRESH "  Scan");
  lv_obj_set_style_text_color(btn_lbl, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(btn_lbl, font, 0);
  lv_obj_center(btn_lbl);

  *out_status = lv_label_create(panel);
  lv_label_set_text(*out_status, scan_hint);
  // Full width so long status lines ("No machines found - ...") WRAP instead
  // of overflowing the page as one clipped line.
  lv_obj_set_width(*out_status, lv_pct(100));
  lv_obj_set_style_text_color(*out_status, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(*out_status, font, 0);

  *out_list = lv_obj_create(panel);
  lv_obj_remove_style_all(*out_list);
  lv_obj_set_width(*out_list, lv_pct(100));
  lv_obj_set_height(*out_list, LV_SIZE_CONTENT);  // page scrolls, not the list
  lv_obj_set_flex_flow(*out_list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(*out_list, ui::dp(6), 0);
}

// One settings row: a left-aligned label and a right-aligned control slot.
// Every row is at least `row_h` tall — the STANDARD row height the layout
// chose (seven rows fill an 800x480 page) — and the controls are sized to fit
// it (btn_size == row_h), never the other way round, so a switch row and a
// stepper row sit the same distance apart. Only a two-line value (the boiler's
// "Level 3" over "131 C") may grow a row past it.
lv_obj_t* make_setting_row(lv_obj_t* parent, const char* label,
                           const lv_font_t* font, int row_h) {
  lv_obj_t* row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(row, lv_pct(100));
  // A FIXED height, not a minimum on a content-sized row: with the latter the
  // flex track is the content band and a 29 px switch would sit centred in
  // the top of a 46 px row. Rows whose value is two lines re-size themselves
  // to content (make_inline_stepper with a sub label, value_row).
  lv_obj_set_height(row, row_h);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_t* lbl = lv_label_create(row);
  lv_label_set_text(lbl, label);
  lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(lbl, font, 0);
  return row;
}

// A [-] value [+] control for the right of a setting row. Value is a small
// vertical stack (value + optional sub) so the boiler can show "Level 3" with
// "131 C" tight beneath it. symbol_font sizes the +/- glyphs.
void make_inline_stepper(lv_obj_t* row, const lv_font_t* text_font,
                         const lv_font_t* symbol_font, int btn_size,
                         lv_obj_t** out_minus, lv_obj_t** out_value,
                         lv_obj_t** out_plus, lv_obj_t** out_sub) {
  lv_obj_t* grp = lv_obj_create(row);
  lv_obj_remove_style_all(grp);
  lv_obj_remove_flag(grp, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(grp, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(grp, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(grp, ui::dp(4), 0);

  *out_minus = ui::make_step_button(grp, LV_SYMBOL_MINUS, btn_size, symbol_font);

  lv_obj_t* stack = lv_obj_create(grp);
  lv_obj_remove_style_all(stack);
  lv_obj_remove_flag(stack, LV_OBJ_FLAG_SCROLLABLE);
  // Content-wide with a floor, never fixed: a fixed box clipped "30 min" at
  // the P4-5's 1.5x scale once the buttons shrank to the standard row (the
  // font did not). The buttons move only for a value wider than the floor.
  lv_obj_set_size(stack, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_style_min_width(stack, btn_size * 3 / 2, 0);
  lv_obj_set_flex_flow(stack, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(stack, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);

  *out_value = lv_label_create(stack);
  lv_obj_set_style_text_align(*out_value, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(*out_value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(*out_value, text_font, 0);

  if (out_sub != nullptr) {
    lv_obj_set_height(row, LV_SIZE_CONTENT);  // two lines: taller than the standard row
    *out_sub = lv_label_create(stack);
    lv_obj_set_style_text_color(*out_sub, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(*out_sub, text_font, 0);
  }

  *out_plus = ui::make_step_button(grp, LV_SYMBOL_PLUS, btn_size, symbol_font);
}

// A [-] |=====----| value [+] control: a slider flanked by step buttons, with
// the value read out on the right. The slider is for getting somewhere fast,
// the buttons for landing on an exact value — dragging a thin bar on glass is
// fiddly, and this setting is one people nudge. The slider grows into whatever
// the row has spare (flex_grow 1) so it works at every UI scale from the
// 800x480 boards up to the X 8".
void make_inline_slider(lv_obj_t* row, const lv_font_t* text_font,
                        const lv_font_t* symbol_font, int btn_size,
                        lv_obj_t** out_minus, lv_obj_t** out_slider,
                        lv_obj_t** out_value, lv_obj_t** out_plus) {
  lv_obj_t* grp = lv_obj_create(row);
  lv_obj_remove_style_all(grp);
  lv_obj_remove_flag(grp, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_height(grp, LV_SIZE_CONTENT);
  lv_obj_set_flex_grow(grp, 1);          // take the row's spare width
  lv_obj_set_style_pad_left(grp, ui::dp(12), 0);
  lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(grp, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(grp, ui::dp(8), 0);

  *out_minus = ui::make_step_button(grp, LV_SYMBOL_MINUS, btn_size, symbol_font);

  lv_obj_t* sl = lv_slider_create(grp);
  lv_slider_set_range(sl, 0, 100);
  lv_obj_set_flex_grow(sl, 1);
  lv_obj_set_height(sl, ui::dp(10));
  // Touch target: the bar is deliberately thin, so pad the hit area out to a
  // finger rather than fattening the graphic.
  lv_obj_set_ext_click_area(sl, ui::dp(14));
  lv_obj_set_style_bg_color(sl, lv_color_hex(ui::theme::rail()), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_MAIN);
  lv_obj_set_style_bg_color(sl, lv_color_hex(ui::theme::accent()), LV_PART_INDICATOR);
  lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(sl, lv_color_hex(ui::theme::text()), LV_PART_KNOB);
  lv_obj_set_style_pad_all(sl, ui::dp(6), LV_PART_KNOB);
  *out_slider = sl;

  *out_value = lv_label_create(grp);
  lv_obj_set_width(*out_value, ui::dp(46));   // fixed: "Off".."100 %" must not jitter
  lv_obj_set_style_text_align(*out_value, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_set_style_text_color(*out_value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(*out_value, text_font, 0);

  *out_plus = ui::make_step_button(grp, LV_SYMBOL_PLUS, btn_size, symbol_font);
}

// Device > Display: how the UI looks and sounds. Brightness only where the
// backlight can dim, button sounds only on boards with a speaker (omitted rows
// leave their pointers null; App guards on them).
void build_device_display_rows(lv_obj_t* page, const lv_font_t* text_font,
                               const lv_font_t* symbol_font, int btn_size,
                               bool with_brightness, bool with_sound,
                               ui::SettingsWidgets& out) {
  if (with_brightness) {
    lv_obj_t* rb = make_setting_row(page, "Brightness", text_font, btn_size);
    make_inline_stepper(rb, text_font, symbol_font, btn_size, &out.brightness_minus,
                        &out.brightness_value, &out.brightness_plus, nullptr);
  } else {
    out.brightness_minus = out.brightness_plus = out.brightness_value = nullptr;
  }

  // Screen dim: tap cycles Off / 15 min / 30 min. On every board — on/off-only
  // backlights just switch off instead of dimming.
  lv_obj_t* rd = make_setting_row(page, "Screen timeout", text_font, btn_size);
  out.dim_btn = ui::make_button(rd);
  lv_obj_set_height(out.dim_btn, btn_size);
  lv_obj_set_style_pad_hor(out.dim_btn, ui::dp(14), 0);
  lv_obj_set_style_bg_color(out.dim_btn, lv_color_hex(ui::theme::card()), 0);
  out.dim_value = lv_label_create(out.dim_btn);
  lv_obj_set_style_text_color(out.dim_value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.dim_value, text_font, 0);
  lv_obj_center(out.dim_value);

  // Idle-screen style: what the timeout shows — bouncing logo, the dimmed UI,
  // or lights out. Hidden while Screen timeout is Off (see App's sync of
  // saver_row).
  out.saver_row = make_setting_row(page, "Idle screen", text_font, btn_size);
  out.saver_btn = ui::make_button(out.saver_row);
  lv_obj_set_height(out.saver_btn, btn_size);
  lv_obj_set_style_pad_hor(out.saver_btn, ui::dp(14), 0);
  lv_obj_set_style_bg_color(out.saver_btn, lv_color_hex(ui::theme::card()), 0);
  out.saver_value = lv_label_create(out.saver_btn);
  lv_obj_set_style_text_color(out.saver_value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.saver_value, text_font, 0);
  lv_obj_center(out.saver_value);

  lv_obj_t* rt = make_setting_row(page, "Theme", text_font, btn_size);
  out.theme_btn = ui::make_button(rt);
  lv_obj_set_style_bg_color(out.theme_btn, lv_color_hex(ui::theme::card()), 0);
  out.theme_value = lv_label_create(out.theme_btn);
  lv_obj_set_style_text_color(out.theme_value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.theme_value, text_font, 0);
  lv_obj_center(out.theme_value);

  lv_obj_t* ru = make_setting_row(page, "Fahrenheit", text_font, btn_size);
  out.units_switch = lv_switch_create(ru);
  lv_obj_set_size(out.units_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));

  // Button-press click, only on boards with a speaker (core::ISound).
  if (with_sound) {
    lv_obj_t* rs = make_setting_row(page, "Button sounds", text_font, btn_size);
    out.click_sound_switch = lv_switch_create(rs);
    lv_obj_set_size(out.click_sound_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
  } else {
    out.click_sound_switch = nullptr;
  }

  lv_obj_t* rp = make_setting_row(page, "Performance overlay", text_font, btn_size);
  out.perf_overlay_switch = lv_switch_create(rp);
  lv_obj_set_size(out.perf_overlay_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));

  // Detailed log: the per-minute perf/heap lines and other housekeeping in
  // the log ring (events are always logged). Also sizes the ring at boot.
  lv_obj_t* rdl = make_setting_row(page, "Detailed log", text_font, btn_size);
  out.detailed_log_switch = lv_switch_create(rdl);
  lv_obj_set_size(out.detailed_log_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
}

// A bare dropdown for a time/date field: tier font on the button AND the popup
// list (which does not inherit it — same lesson as the timezone dropdown), a
// bounded list height so long option sets (minutes, years) stay scrollable.
// App owns the options + selection.
lv_obj_t* make_field_dropdown(lv_obj_t* parent, const lv_font_t* font, int width,
                              bool compact) {
  lv_obj_t* dd = lv_dropdown_create(parent);
  lv_dropdown_set_options(dd, "");
  lv_obj_set_style_text_font(dd, font, 0);
  lv_obj_set_width(dd, width);
  if (lv_obj_t* list = lv_dropdown_get_list(dd)) {
    lv_obj_set_style_text_font(list, font, 0);
    lv_obj_set_style_max_height(list, ui::dp(compact ? 160 : 320), 0);
  }
  return dd;
}

// The right-side container a dropdown row packs its fields into.
lv_obj_t* make_field_group(lv_obj_t* row) {
  lv_obj_t* grp = lv_obj_create(row);
  lv_obj_remove_style_all(grp);
  lv_obj_remove_flag(grp, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(grp, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(grp, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(grp, ui::dp(6), 0);
  return grp;
}

// Device > Time & date: Time (hour/minute) + Date (month/day/year) as dropdown
// rows, 24-hour format, timezone. NTP overwrites the clock whenever WiFi is
// on; the dropdowns are the offline path (shot history needs a real date).
// Timezone lives HERE, not under WiFi: it also governs how stored shot
// timestamps display, so it's a time preference that merely feeds NTP too.
void build_device_time_rows(lv_obj_t* page, const lv_font_t* text_font,
                            int btn_size, bool compact,
                            ui::SettingsWidgets& out) {
  lv_obj_t* rt = make_setting_row(page, "Time", text_font, btn_size);
  lv_obj_t* tg = make_field_group(rt);
  out.hour_dd = make_field_dropdown(tg, text_font, ui::dp(compact ? 92 : 128), compact);
  out.minute_dd = make_field_dropdown(tg, text_font, ui::dp(compact ? 66 : 92), compact);

  lv_obj_t* rd = make_setting_row(page, "Date", text_font, btn_size);
  lv_obj_t* dg = make_field_group(rd);
  out.month_dd = make_field_dropdown(dg, text_font, ui::dp(compact ? 74 : 100), compact);
  out.day_dd = make_field_dropdown(dg, text_font, ui::dp(compact ? 62 : 84), compact);
  out.year_dd = make_field_dropdown(dg, text_font, ui::dp(compact ? 82 : 112), compact);

  lv_obj_t* rc = make_setting_row(page, "24-hour", text_font, btn_size);
  out.clock_mode_switch = lv_switch_create(rc);
  lv_obj_set_size(out.clock_mode_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));

  lv_obj_t* rtz = make_setting_row(page, "Timezone", text_font, btn_size);
  out.tz_dropdown = lv_dropdown_create(rtz);
  std::string opts;
  for (int i = 0; i < ui::kTimezoneCount; ++i) {
    if (i) opts += '\n';
    opts += ui::kTimezones[i].label;
  }
  lv_dropdown_set_options(out.tz_dropdown, opts.c_str());
  lv_obj_set_style_text_font(out.tz_dropdown, text_font, 0);
  // The dropdown's default width comes from LVGL's DPI constant (not dp-scaled)
  // — on the scaled 5" the selected label ran under the arrow. Size it for the
  // widest label ("Athens / Helsinki") at this tier's font.
  lv_obj_set_width(out.tz_dropdown, ui::dp(compact ? 170 : 240));
  // The popup LIST is a separate object that does NOT inherit the button's
  // style — unstyled it renders at the 14px default (tiny at 1.5x). Give it
  // the tier font and enough height that a good stretch of zones shows.
  if (lv_obj_t* tz_list = lv_dropdown_get_list(out.tz_dropdown)) {
    lv_obj_set_style_text_font(tz_list, text_font, 0);
    lv_obj_set_style_max_height(tz_list, ui::dp(compact ? 180 : 360), 0);
  }
}

// Device > WiFi: enable + status + setup/forget + NTP. (Timezone lives on the
// Time & date page — it's a time preference, not a network one.)
void build_device_wifi_rows(lv_obj_t* page, const lv_font_t* text_font,
                            int btn_size, ui::SettingsWidgets& out) {
  lv_obj_t* rw = make_setting_row(page, "Enable", text_font, btn_size);
  out.wifi_switch = lv_switch_create(rw);
  lv_obj_set_size(out.wifi_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));

  lv_obj_t* rst = make_setting_row(page, "Status", text_font, btn_size);
  out.wifi_status = lv_label_create(rst);
  lv_obj_set_style_text_color(out.wifi_status, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.wifi_status, text_font, 0);
  lv_label_set_text(out.wifi_status, "Off");

  // Address: the IP with how it was assigned, and beneath it, smaller and
  // muted, the gateway and mask the network actually applied. Shown only
  // while connected (App hides the row otherwise) so the page stays short.
  out.wifi_addr_row = make_setting_row(page, "Address", text_font, btn_size);
  lv_obj_t* col = lv_obj_create(out.wifi_addr_row);
  lv_obj_remove_style_all(col);
  lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_row(col, ui::dp(2), 0);
  out.wifi_addr_value = lv_label_create(col);
  lv_obj_set_style_text_color(out.wifi_addr_value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.wifi_addr_value, text_font, 0);
  lv_label_set_text(out.wifi_addr_value, "");
  out.wifi_addr_sub = lv_label_create(col);
  lv_obj_set_style_text_color(out.wifi_addr_sub, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.wifi_addr_sub, ui::font_dp(14), 0);
  lv_label_set_text(out.wifi_addr_sub, "");
  lv_obj_add_flag(out.wifi_addr_row, LV_OBJ_FLAG_HIDDEN);

  // Set up / Forget buttons share a row (mirrors the connection panel's actions).
  lv_obj_t* rb = lv_obj_create(page);
  lv_obj_remove_style_all(rb);
  lv_obj_remove_flag(rb, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(rb, lv_pct(100));
  lv_obj_set_height(rb, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(rb, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(rb, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(rb, ui::dp(6), 0);

  out.wifi_setup_btn = ui::make_button(rb);
  lv_obj_set_flex_grow(out.wifi_setup_btn, 1);
  lv_obj_set_height(out.wifi_setup_btn, btn_size);
  lv_obj_set_style_bg_color(out.wifi_setup_btn, lv_color_hex(ui::theme::accent()), 0);
  lv_obj_t* su = lv_label_create(out.wifi_setup_btn);
  lv_label_set_text(su, "Set up WiFi");
  lv_obj_set_style_text_color(su, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(su, text_font, 0);
  lv_obj_center(su);

  out.wifi_forget_btn = ui::make_button(rb);
  lv_obj_set_height(out.wifi_forget_btn, btn_size);
  lv_obj_set_style_bg_color(out.wifi_forget_btn, lv_color_hex(ui::theme::alert()), 0);
  lv_obj_t* fg = lv_label_create(out.wifi_forget_btn);
  lv_label_set_text(fg, "Forget");
  lv_obj_set_style_text_color(fg, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(fg, text_font, 0);
  lv_obj_center(fg);

  lv_obj_t* rnt = make_setting_row(page, "Auto time (NTP)", text_font, btn_size);
  out.ntp_switch = lv_switch_create(rnt);
  lv_obj_set_size(out.ntp_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));

  // Check for updates (needs WiFi + NTP, so it lives with them). Cycle button:
  // Off / On boot / Daily / Hourly. App hides the row when no update source is
  // wired.
  out.update_check_row = make_setting_row(page, "Check for updates", text_font, btn_size);
  out.update_check_btn = ui::make_button(out.update_check_row);
  lv_obj_set_height(out.update_check_btn, btn_size);
  lv_obj_set_style_pad_hor(out.update_check_btn, ui::dp(14), 0);
  lv_obj_set_style_bg_color(out.update_check_btn, lv_color_hex(ui::theme::card()), 0);
  out.update_check_value = lv_label_create(out.update_check_btn);
  lv_label_set_text(out.update_check_value, "On boot");
  // Match the other cycle buttons (Screen timeout, Idle screen). Without this
  // the label falls back to LVGL's default font and renders visibly smaller
  // than every neighbouring button.
  lv_obj_set_style_text_font(out.update_check_value, text_font, 0);
  lv_obj_center(out.update_check_value);

  // Beta channel opt-in. Only meaningful when checks are on at all, so App
  // hides this row whenever the cadence above reads Off (and when no update
  // source is wired).
  out.beta_row = make_setting_row(page, "Beta updates", text_font, btn_size);
  out.beta_switch = lv_switch_create(out.beta_row);
  lv_obj_set_size(out.beta_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
}

// Controls the App greys out (set_clickable) read at 40 % while disabled — the
// action_row idiom, applied per widget rather than to a container, which would
// make the S3's renderer blend the whole subtree as a layer every frame.
void dim_when_disabled(lv_obj_t* obj) {
  lv_obj_set_style_opa(obj, LV_OPA_40, LV_STATE_DISABLED);
}

lv_obj_t* make_switch(lv_obj_t* row, int btn_size) {
  lv_obj_t* sw = lv_switch_create(row);
  lv_obj_set_size(sw, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
  dim_when_disabled(sw);
  return sw;
}

// A full-width row holding two setting rows side by side (48 % each), so two
// short settings share one line on the wide tiers. Compact stacks them: the
// caller passes the page itself and each half becomes a normal 100 % row.
lv_obj_t* split_row(lv_obj_t* page, bool compact) {
  if (compact) return page;
  lv_obj_t* row = lv_obj_create(page);
  lv_obj_remove_style_all(row);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  return row;
}
lv_obj_t* split_half(lv_obj_t* split, const char* label, const lv_font_t* font,
                     bool compact, int row_h) {
  lv_obj_t* half = make_setting_row(split, label, font, row_h);
  if (!compact) lv_obj_set_width(half, lv_pct(48));
  return half;
}

// Micra > Schedule: scheduled on / standby (core::ScheduleConfig), on TWO
// pages so neither scrolls. The Schedule page is a list of switches, one per
// line — Auto-standby when idle (+ its minutes), Show auto-standby timer,
// Enable schedules, Same every day, Smart Warm-up (+ its lead) — and a
// "Configure schedule" entry that drills into the times:
// the weekday chip strip and the selected day's own switch (per-day mode
// only), the On at / Off at pickers, a range slider that shows the same
// window, and Copy times to. App fills the dropdowns (the hour list follows
// the 12/24 h preference, like Time & date) and keeps the pickers, the slider
// and the entry's summary agreeing.
lv_obj_t* root_entry(lv_obj_t* menu, lv_obj_t* root_page, lv_obj_t* target,
                     const char* label, const lv_font_t* font, int btn_h,
                     lv_obj_t** out_value = nullptr);

// [sw] [-] value [+] on the right of a setting row (Smart Warm-up, Auto-standby).
// Compact: the label and that group don't share 300 px, so the group drops to
// its own line under the label, still hugging the right.
void make_switch_stepper(lv_obj_t* row, const lv_font_t* font, const lv_font_t* symbol_font,
                         int btn_size, bool compact, lv_obj_t** out_sw, lv_obj_t** out_minus,
                         lv_obj_t** out_value, lv_obj_t** out_plus) {
  lv_obj_t* grp = lv_obj_create(row);
  lv_obj_remove_style_all(grp);
  lv_obj_remove_flag(grp, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(grp, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  if (compact) {
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(row, ui::dp(4), 0);
    lv_obj_set_width(grp, lv_pct(100));
  }
  lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(grp, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(grp, ui::dp(12), 0);
  *out_sw = make_switch(grp, btn_size);
  make_inline_stepper(grp, font, symbol_font, btn_size, out_minus, out_value, out_plus, nullptr);
  dim_when_disabled(*out_minus);
  dim_when_disabled(*out_plus);
  dim_when_disabled(*out_value);
}

void build_micra_schedule_rows(lv_obj_t* menu, lv_obj_t* page, lv_obj_t* times_page,
                               const lv_font_t* font, const lv_font_t* symbol_font,
                               int btn_size, int btn_h, bool compact,
                               ui::SettingsWidgets& out) {
  // The switch list has room to breathe: a page built for eleven controls now
  // holds six rows, so more air between them than the default column.
  lv_obj_set_style_pad_row(page, ui::dp(compact ? 10 : 20), 0);

  // Auto-standby first: independent of the schedule below (App gates it on a
  // paired Micra only — no clock, no master switch). No group headings: the
  // row names carry it, and the page keeps its air.
  //   Auto-standby when idle [sw] [-] 30 min [+]
  //   Show auto-standby timer [sw]        (the countdown on the Home MICRA card)
  make_switch_stepper(make_setting_row(page, "Auto-standby when idle", font, btn_size), font,
                      symbol_font, btn_size, compact, &out.sched_standby_switch,
                      &out.sched_standby_minus, &out.sched_standby_value,
                      &out.sched_standby_plus);
  out.sched_timer_switch =
      make_switch(make_setting_row(page, "Show auto-standby timer", font, btn_size), btn_size);
  // Auto-standby counts from a SHOT, which the device only sees through a
  // wired paddle or the scale's detector: say so when it has neither.
  out.sched_asb_status = lv_label_create(page);
  lv_obj_set_width(out.sched_asb_status, lv_pct(100));
  lv_label_set_long_mode(out.sched_asb_status, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(out.sched_asb_status, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.sched_asb_status, font, 0);
  lv_label_set_text(out.sched_asb_status,
                    "Needs a wired paddle, or a paired scale in Shot detect mode.");
  lv_obj_add_flag(out.sched_asb_status, LV_OBJ_FLAG_HIDDEN);

  // The timed on / standby rows. They grey out without a paired Micra or a
  // trusted clock; the manual says why (the page has no room for a line).
  // Enable schedules [sw]: the master switch for the TIMES, named for what it
  // switches so it doesn't read as the master of the whole page.
  out.sched_enable_switch =
      make_switch(make_setting_row(page, "Enable schedules", font, btn_size), btn_size);
  // Same every day [sw]
  out.sched_same_switch =
      make_switch(make_setting_row(page, "Same every day", font, btn_size), btn_size);
  // Smart Warm-up [sw] [-] 8 min [+]: start early so the boilers are there on
  // time. One setting for the week.
  make_switch_stepper(make_setting_row(page, "Smart Warm-up", font, btn_size), font, symbol_font,
                      btn_size, compact, &out.sched_warm_switch, &out.sched_warm_minus,
                      &out.sched_warm_value, &out.sched_warm_plus);
  // Configure schedule   6:30 AM - 9:00 AM  >   (the summary is dropped on the
  // compact tier: the label, a window and the chevron don't share 276 px).
  out.sched_config_row = root_entry(menu, page, times_page, "Configure schedule", font,
                                    btn_h, compact ? nullptr : &out.sched_config_value);

  // --- Configure schedule ---------------------------------------------------
  // Groups (week / day / window) get air between them; the leaf itself has
  // fewer rows than before, so nothing needs to sit tight.
  lv_obj_set_style_pad_row(times_page, ui::dp(compact ? 8 : 16), 0);

  // [Mon][Tue]...[Sun]: which day the rows below edit. Equal widths, one line.
  {
    static const char* const kShort[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    static const char* const kTiny[7] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    lv_obj_t* strip = lv_obj_create(times_page);
    lv_obj_remove_style_all(strip);
    lv_obj_remove_flag(strip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(strip, lv_pct(100));
    lv_obj_set_height(strip, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(strip, ui::dp(compact ? 4 : 8), 0);
    out.sched_day_row = strip;
    for (int d = 0; d < 7; ++d) {
      lv_obj_t* chip = ui::make_button(strip);
      lv_obj_set_flex_grow(chip, 1);
      lv_obj_set_height(chip, ui::dp(compact ? 30 : 44));
      lv_obj_set_style_pad_hor(chip, ui::dp(4), 0);
      lv_obj_set_style_bg_color(chip, lv_color_hex(ui::theme::card()), 0);
      // The selected chip is outlined; App colors the outline/fill/text for
      // the four states (selected x day on/off).
      lv_obj_set_style_border_width(chip, ui::dp(2), 0);
      lv_obj_set_style_border_color(chip, lv_color_hex(ui::theme::card()), 0);
      lv_obj_set_style_border_opa(chip, LV_OPA_COVER, 0);
      dim_when_disabled(chip);
      lv_obj_t* l = lv_label_create(chip);
      lv_label_set_text(l, compact ? kTiny[d] : kShort[d]);
      lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(l, font, 0);
      lv_obj_center(l);
      out.sched_day_chips[d] = chip;
      out.sched_day_labels[d] = l;
    }
  }

  // Day enabled [sw]: the selected day takes part in the schedule.
  out.sched_day_enable_row = make_setting_row(times_page, "Day enabled", font, btn_size);
  out.sched_day_enable_switch = make_switch(out.sched_day_enable_row, btn_size);

  // On at [hh][mm]      Off at [hh][mm]
  {
    lv_obj_t* split = split_row(times_page, compact);
    if (!compact) lv_obj_set_style_pad_top(split, ui::dp(8), 0);
    const int hour_w = ui::dp(compact ? 92 : 128);
    const int min_w = ui::dp(compact ? 66 : 84);
    lv_obj_t* ron = split_half(split, "On at", font, compact, btn_size);
    lv_obj_t* gon = make_field_group(ron);
    out.sched_on_hour_dd = make_field_dropdown(gon, font, hour_w, compact);
    out.sched_on_min_dd = make_field_dropdown(gon, font, min_w, compact);
    lv_obj_t* roff = split_half(split, "Off at", font, compact, btn_size);
    lv_obj_t* goff = make_field_group(roff);
    out.sched_off_hour_dd = make_field_dropdown(goff, font, hour_w, compact);
    out.sched_off_min_dd = make_field_dropdown(goff, font, min_w, compact);
    for (lv_obj_t* dd : {out.sched_on_hour_dd, out.sched_on_min_dd, out.sched_off_hour_dd,
                         out.sched_off_min_dd}) {
      dim_when_disabled(dd);
    }
  }

  // The window as a bar across the day: both ends drag. Wrapped so the knobs
  // at 00:00 / 23:55 stay inside the page instead of clipping at its edge.
  {
    lv_obj_t* wrap = lv_obj_create(times_page);
    lv_obj_remove_style_all(wrap);
    lv_obj_remove_flag(wrap, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(wrap, lv_pct(100));
    lv_obj_set_height(wrap, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(wrap, ui::dp(12), 0);
    lv_obj_set_style_pad_top(wrap, ui::dp(compact ? 8 : 20), 0);
    lv_obj_set_style_pad_bottom(wrap, ui::dp(compact ? 6 : 10), 0);
    lv_obj_t* sl = lv_slider_create(wrap);
    // RANGE mode must be set BEFORE the range/values: lv_bar ignores a start
    // value (and resets it on set_range) in any other mode.
    lv_slider_set_mode(sl, LV_SLIDER_MODE_RANGE);
    lv_slider_set_range(sl, 0, core::kScheduleSlotsPerDay - 1);
    lv_obj_set_width(sl, lv_pct(100));
    lv_obj_set_height(sl, ui::dp(10));
    lv_obj_set_ext_click_area(sl, ui::dp(14));
    lv_obj_set_style_bg_color(sl, lv_color_hex(ui::theme::rail()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, lv_color_hex(ui::theme::accent()), LV_PART_INDICATOR);
    lv_obj_set_style_radius(sl, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, lv_color_hex(ui::theme::text()), LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, ui::dp(6), LV_PART_KNOB);
    dim_when_disabled(sl);
    out.sched_slider = sl;

    // Hour axis under the bar: a tick every 3 h, labelled every 6 h, so noon
    // has a place. Same side padding as the bar so 0 % and 100 % line up
    // with the track's ends (percent x is of the parent's content width).
    lv_obj_t* axis = lv_obj_create(times_page);
    lv_obj_remove_style_all(axis);
    lv_obj_remove_flag(axis, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(axis, lv_pct(100));
    lv_obj_set_height(axis, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(axis, ui::dp(12), 0);
    lv_obj_set_style_pad_bottom(axis, ui::dp(compact ? 0 : 6), 0);
    const lv_font_t* axis_font = ui::font_dp(14);
    for (int i = 0; i <= 8; ++i) {  // every 3 h
      const bool major = i % 2 == 0;
      lv_obj_t* tick = lv_obj_create(axis);
      lv_obj_remove_style_all(tick);
      lv_obj_set_size(tick, ui::dp(2), ui::dp(major ? 8 : 5));
      lv_obj_set_style_bg_color(tick, lv_color_hex(ui::theme::muted()), 0);
      lv_obj_set_style_bg_opa(tick, LV_OPA_COVER, 0);
      lv_obj_set_pos(tick, lv_pct(i * 25 / 2), 0);
      lv_obj_set_style_translate_x(tick, lv_pct(-50), 0);
      if (major) {
        lv_obj_t* l = lv_label_create(axis);
        lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::muted()), 0);
        lv_obj_set_style_text_font(l, axis_font, 0);
        lv_obj_set_pos(l, lv_pct(i * 25 / 2), ui::dp(9));
        // Centre on the tick, except the ends, which hug the edges.
        lv_obj_set_style_translate_x(l, lv_pct(i == 0 ? 0 : i == 8 ? -100 : -50), 0);
        out.sched_axis_labels[i / 2] = l;  // App fills the text (12/24 h)
      }
    }
  }

  // Copy times to [All days v] [Copy]: the edited day's window onto another
  // day (or all of them). Per-day mode only; App shows/hides it.
  {
    out.sched_copy_row = make_setting_row(times_page, "Copy times to", font, btn_size);
    lv_obj_t* grp = make_field_group(out.sched_copy_row);
    lv_obj_set_style_pad_column(grp, ui::dp(10), 0);
    out.sched_copy_dd = make_field_dropdown(grp, font, ui::dp(compact ? 130 : 190), compact);
    lv_dropdown_set_options(out.sched_copy_dd,
                            "All days\nMonday\nTuesday\nWednesday\nThursday\nFriday"
                            "\nSaturday\nSunday");
    dim_when_disabled(out.sched_copy_dd);
    out.sched_copy_btn = ui::make_button(grp);
    lv_obj_set_height(out.sched_copy_btn, btn_size);
    lv_obj_set_style_pad_hor(out.sched_copy_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.sched_copy_btn, lv_color_hex(ui::theme::card()), 0);
    dim_when_disabled(out.sched_copy_btn);
    lv_obj_t* l = lv_label_create(out.sched_copy_btn);
    lv_label_set_text(l, "Copy");
    lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_center(l);
  }
}

// A tappable card row "<label>   <glyph>" that runs an action instead of
// drilling into a page (Restart display, Lock for cleaning, Backflush). The
// caller adds the CLICKED handler; App greys it via set_clickable where the
// action isn't always available.
lv_obj_t* action_row(lv_obj_t* page, const char* label, const char* symbol,
                     const lv_font_t* font, int btn_h) {
  lv_obj_t* cont = lv_menu_cont_create(page);
  lv_obj_set_style_bg_color(cont, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(cont, ui::dp(8), 0);
  lv_obj_set_style_pad_all(cont, ui::dp(10), 0);
  lv_obj_set_height(cont, btn_h);
  lv_obj_add_flag(cont, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_opa(cont, LV_OPA_40, LV_STATE_DISABLED);

  lv_obj_t* lbl = lv_label_create(cont);
  lv_label_set_text(lbl, label);
  lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(lbl, font, 0);
  lv_obj_set_flex_grow(lbl, 1);

  lv_obj_t* glyph = lv_label_create(cont);
  lv_label_set_text(glyph, symbol);
  lv_obj_set_style_text_color(glyph, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(glyph, font, 0);
  return cont;
}

// A navigation entry: a card row "<label>  [value]  ›" that drills into
// `target`. `out_value` (optional) receives a muted label before the chevron
// for a one-line summary of what the page holds. Returns the row so the caller
// can grey it (set_clickable) like any other control.
lv_obj_t* root_entry(lv_obj_t* menu, lv_obj_t* root_page, lv_obj_t* target,
                     const char* label, const lv_font_t* font, int btn_h,
                     lv_obj_t** out_value) {
  lv_obj_t* cont = lv_menu_cont_create(root_page);
  lv_obj_set_style_bg_color(cont, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(cont, ui::dp(8), 0);
  lv_obj_set_style_pad_all(cont, ui::dp(10), 0);
  lv_obj_set_style_pad_column(cont, ui::dp(12), 0);
  lv_obj_set_height(cont, btn_h);
  dim_when_disabled(cont);

  lv_obj_t* lbl = lv_label_create(cont);
  lv_label_set_text(lbl, label);
  lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(lbl, font, 0);
  lv_obj_set_flex_grow(lbl, 1);

  if (out_value != nullptr) {
    lv_obj_t* v = lv_label_create(cont);
    lv_label_set_text(v, "");
    lv_obj_set_style_text_color(v, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(v, font, 0);
    *out_value = v;
  }

  lv_obj_t* chev = lv_label_create(cont);
  lv_label_set_text(chev, LV_SYMBOL_RIGHT);
  lv_obj_set_style_text_color(chev, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(chev, font, 0);

  lv_menu_set_load_page_event(menu, cont, target);
  // lv_menu's cont is not a ui::make_button — give it press feedback by hand.
  lv_obj_add_event_cb(
      cont, [](lv_event_t*) { ui::play_button_press(); }, LV_EVENT_PRESSED, nullptr);
  return cont;
}

// Device > Backup: settings to/from the removable card. The card carries the
// shot history already; NVS is what a hardware swap loses, so this is the one
// place that copies it. Both directions are explicit — the status line says
// what is actually on the card, and App greys Restore when there is nothing
// to restore (or the backup is newer than this firmware).
void build_device_backup_rows(lv_obj_t* page, const lv_font_t* text_font,
                              int btn_h, int row_h, ui::SettingsWidgets& out) {
  section_label(page, "On the card", text_font);
  out.backup_status = lv_label_create(page);
  lv_label_set_text(out.backup_status, "");
  lv_obj_set_width(out.backup_status, lv_pct(100));
  lv_label_set_long_mode(out.backup_status, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(out.backup_status, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.backup_status, text_font, 0);

  section_label(page, "Settings", text_font);
  out.backup_btn =
      action_row(page, "Back up to card", LV_SYMBOL_SD_CARD, text_font, btn_h);
  out.restore_btn =
      action_row(page, "Restore from card", LV_SYMBOL_DOWNLOAD, text_font, btn_h);
}

// A "label | value + muted sub-line" row (the WiFi Address row's shape).
lv_obj_t* value_row(lv_obj_t* page, const char* label, const lv_font_t* text_font,
                    int row_h, lv_obj_t** value, lv_obj_t** sub) {
  lv_obj_t* row = make_setting_row(page, label, text_font, row_h);
  lv_obj_set_height(row, LV_SIZE_CONTENT);  // value + sub-line: taller than the standard row
  lv_obj_t* col = lv_obj_create(row);
  lv_obj_remove_style_all(col);
  lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
  lv_obj_set_style_pad_row(col, ui::dp(2), 0);
  *value = lv_label_create(col);
  lv_obj_set_style_text_color(*value, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(*value, text_font, 0);
  lv_label_set_text(*value, "");
  *sub = lv_label_create(col);
  lv_obj_set_style_text_color(*sub, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(*sub, ui::font_dp(14), 0);
  lv_label_set_text(*sub, "");
  return row;
}

void build_device_storage_rows(lv_obj_t* page, const lv_font_t* text_font, int btn_size,
                               ui::SettingsWidgets& out) {
  // Status + the one action. The button's label is Mount or Unmount depending
  // on the state (App flips it); greyed while a mount/unmount is in flight.
  lv_obj_t* rs = make_setting_row(page, "SD card", text_font, btn_size);
  lv_obj_t* right = lv_obj_create(rs);
  lv_obj_remove_style_all(right);
  lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(right, ui::dp(14), 0);
  out.storage_status_value = lv_label_create(right);
  lv_obj_set_style_text_color(out.storage_status_value, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(out.storage_status_value, text_font, 0);
  lv_label_set_text(out.storage_status_value, "");
  out.storage_mount_btn = ui::make_button(right);
  lv_obj_set_style_opa(out.storage_mount_btn, LV_OPA_40, LV_STATE_DISABLED);
  lv_obj_set_height(out.storage_mount_btn, btn_size);
  lv_obj_set_style_pad_hor(out.storage_mount_btn, ui::dp(14), 0);
  lv_obj_set_style_bg_color(out.storage_mount_btn, lv_color_hex(ui::theme::card()), 0);
  out.storage_mount_label = lv_label_create(out.storage_mount_btn);
  lv_obj_set_style_text_color(out.storage_mount_label, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(out.storage_mount_label, text_font, 0);
  lv_label_set_text(out.storage_mount_label, "Mount");
  lv_obj_center(out.storage_mount_label);

  out.storage_card_row =
      value_row(page, "Card", text_font, btn_size, &out.storage_card_value, &out.storage_card_sub);
  out.storage_space_row =
      value_row(page, "Space", text_font, btn_size, &out.storage_space_value, &out.storage_space_sub);
  lv_obj_add_flag(out.storage_card_row, LV_OBJ_FLAG_HIDDEN);
  lv_obj_add_flag(out.storage_space_row, LV_OBJ_FLAG_HIDDEN);
  // Why there is a button at all (the slot is not watched continuously).
  lv_obj_t* hint = lv_label_create(page);
  lv_obj_set_width(hint, lv_pct(100));
  lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(hint, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(hint, ui::font_dp(14), 0);
  lv_label_set_text(hint,
                    "The card is checked at startup and when you tap Mount. "
                    "Unmount before removing a card; a card pulled while mounted "
                    "stays unmounted until Mount or a restart.");
}

}  // namespace

namespace ui {

void build_settings_tab(lv_obj_t* parent, const ScreenProfile& screen,
                        bool with_brightness, bool with_sound,
                        bool with_wired_paddle, bool with_paddle_wiring, bool with_backup,
                        SettingsWidgets& out) {
  const bool compact = is_compact(screen);
  const bool xl = is_xl(screen);
  const lv_font_t* font = ui::font_dp(compact ? 14 : xl ? 28 : 20);
  const lv_font_t* symbol_font = ui::font_dp(compact ? 20 : 28);
  // The standard setting-row height and gap, chosen so SEVEN rows fill a
  // page below the header on the wide tier (800x480: 80 px header + 24 px
  // page padding leaves 376; 7 x 46 + 6 x 8 = 370) and on XL (1024x600: 108
  // + 24 leaves 468; 7 x 58 + 6 x 10 = 466). Every control on a row is sized
  // from row_h (owner, 2026-11-07: controls fit the row, not rows the
  // controls), so pages with a mix of switches and steppers stay even.
  const int row_h = ui::dp(compact ? 36 : xl ? 58 : 46);
  const int row_gap = ui::dp(compact ? 8 : xl ? 10 : 8);
  const int btn_size = row_h;
  // Match Home's action-button height so nav rows and connection buttons don't
  // read as cramped on the wider boards.
  const int btn_h = ui::dp(compact ? 40 : xl ? 92 : 64);

  lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(parent, 0, 0);

  // Fresh widgets -> stale change-detection is a lie. `out` persists across
  // rebuilds (theme change, scale pair/forget), and if a refresh ran between
  // the trigger and the deferred rebuild, the counts already "match" — the
  // scan lists would stay empty and the stepper labels would keep LVGL's
  // default "Text" forever. Reset so the first update repopulates everything.
  out.last_count = -1;
  out.last_scanning = false;
  out.scan_done = false;
  out.scale_last_count = -1;
  out.scale_last_scanning = false;
  out.scale_scan_done = false;

  lv_obj_t* menu = lv_menu_create(parent);
  out.menu = menu;
  lv_obj_set_size(menu, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(menu, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(menu, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(menu, 0, 0);

  // lv_menu's default header back button is a near-invisible faint arrow on our
  // dark bg. Restyle it into a clear accent chip with a bright arrow + "Back",
  // and brighten the header title.
  if (lv_obj_t* hdr = lv_menu_get_main_header(menu)) {
    lv_obj_set_style_bg_color(hdr, lv_color_hex(ui::theme::bg()), 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_text_color(hdr, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(hdr, font, 0);
    // The back button is pulled out of the header's layout (IGNORE_LAYOUT below),
    // so it can't grow the header itself — give the header room for a btn_h-tall
    // button plus a little breathing space.
    lv_obj_set_style_min_height(hdr, btn_h + ui::dp(16), 0);
    // The page title is the header's 2nd child ([0]=back button). Center it
    // across the full header (the back button floats over the left, below).
    if (lv_obj_get_child_count(hdr) >= 2) {
      lv_obj_t* title = lv_obj_get_child(hdr, 1);
      lv_obj_set_flex_grow(title, 1);
      lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    }
  }
  if (lv_obj_t* back = lv_menu_get_main_header_back_button(menu)) {
    // lv_menu's own widget — press feedback by hand (like the tab buttons).
    lv_obj_add_event_cb(
        back, [](lv_event_t*) { ui::play_button_press(); }, LV_EVENT_PRESSED, nullptr);
    // Pull the back button out of the header's flex flow and pin it left, so the
    // centered title isn't pushed off-center by it.
    lv_obj_add_flag(back, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_set_height(back, btn_h);
    lv_obj_align(back, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(ui::theme::accent()), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(back, ui::dp(8), 0);
    lv_obj_set_style_pad_hor(back, ui::dp(12), 0);
    lv_obj_set_style_pad_ver(back, ui::dp(8), 0);
    // Center the arrow + "Back" label as a row (the button is btn_h tall now, so
    // without this its children sit at the top-left corner).
    lv_obj_set_flex_flow(back, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(back, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(back, ui::dp(4), 0);
    // The arrow is an image child; recolor it bright. Add a "Back" label too.
    for (uint32_t i = 0; i < lv_obj_get_child_count(back); ++i) {
      lv_obj_t* ch = lv_obj_get_child(back, i);
      lv_obj_set_style_image_recolor(ch, lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_image_recolor_opa(ch, LV_OPA_COVER, 0);
    }
    lv_obj_t* back_lbl = lv_label_create(back);
    lv_label_set_text(back_lbl, "Back");
    lv_obj_set_style_text_color(back_lbl, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(back_lbl, font, 0);
  }

  // --- Leaf pages (the actual content) -------------------------------------
  out.micra_bt_page = lv_menu_page_create(menu, "Bluetooth");
  out.micra_controls_page = lv_menu_page_create(menu, "Controls");
  out.micra_schedule_page = lv_menu_page_create(menu, "Schedule");
  out.micra_schedule_times_page = lv_menu_page_create(menu, "Configure schedule");
  out.scale_bt_page = lv_menu_page_create(menu, "Bluetooth");
  out.scale_settings_page = lv_menu_page_create(menu, "Shot settings");
  out.scale_device_page = lv_menu_page_create(menu, "Device settings");
  out.scale_display_page = lv_menu_page_create(menu, "Display");
  out.device_display_page = lv_menu_page_create(menu, "Display");
  out.device_time_page = lv_menu_page_create(menu, "Time & date");
  out.device_wifi_page = lv_menu_page_create(menu, "WiFi");
  if (with_backup) out.device_backup_page = lv_menu_page_create(menu, "Backup");
  if (with_backup) out.device_storage_page = lv_menu_page_create(menu, "Storage");
  page_column(out.micra_bt_page, compact, row_gap);
  page_column(out.micra_controls_page, compact, row_gap);
  page_column(out.micra_schedule_page, compact, row_gap);
  page_column(out.micra_schedule_times_page, compact, row_gap);
  page_column(out.scale_bt_page, compact, row_gap);
  page_column(out.scale_settings_page, compact, row_gap);
  page_column(out.scale_device_page, compact, row_gap);
  page_column(out.scale_display_page, compact, row_gap);
  page_column(out.device_display_page, compact, row_gap);
  page_column(out.device_time_page, compact, row_gap);
  page_column(out.device_wifi_page, compact, row_gap);
  if (out.device_backup_page != nullptr) page_column(out.device_backup_page, compact, row_gap);
  if (out.device_storage_page != nullptr) page_column(out.device_storage_page, compact, row_gap);

  // Micra > Bluetooth: connection, and the one preference about it
  lv_obj_t* micra_bt_prefs = nullptr;
  build_connection_panel(out.micra_bt_page, font, btn_h, &out.saved_row,
                         &out.saved_label, &out.setup_btn, &out.connect_btn,
                         &out.connect_label, &out.forget_btn, &micra_bt_prefs,
                         &out.scan_btn, &out.status, &out.list,
                         "Tap Scan to find your machine");
  {
    // Connect to the saved machine at power-up. ON by default (the natural
    // expectation for a dedicated remote); turn off when another controller
    // needs the Micra's single BLE slot. It lives on this page because it is a
    // fact about the link, not about the coffee.
    lv_obj_t* ra = make_setting_row(micra_bt_prefs, "Auto connect", font, row_h);
    out.auto_connect_switch = lv_switch_create(ra);
    lv_obj_set_size(out.auto_connect_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
  }
  // Micra > Controls: how the machine behaves + brew + steam boiler
  {
    // Paddle harness in use. OFF = "unwired": shots are detected from the
    // scale's weight stream instead of paddle edges. Only offered where the
    // paddle hardware exists — other boards are permanently unwired.
    if (with_wired_paddle) {
      lv_obj_t* rw = make_setting_row(out.micra_controls_page, "Wired paddle", font, row_h);
      out.wired_paddle_switch = lv_switch_create(rw);
      lv_obj_set_size(out.wired_paddle_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
    } else {
      out.wired_paddle_switch = nullptr;
    }
    // Which paddle wiring the unit carries (P4 boards, which have two native
    // pin sets): Auto polls and drives both, as every unit shipped; Apollo
    // Link or Opto cable leaves the other set an open input, so a dead pin on
    // it can't hold the paddle closed. Tap cycles the three.
    if (with_wired_paddle && with_paddle_wiring) {
      lv_obj_t* rp = make_setting_row(out.micra_controls_page, "Paddle wiring", font, row_h);
      out.paddle_wiring_btn = ui::make_button(rp);
      lv_obj_set_height(out.paddle_wiring_btn, btn_size);
      lv_obj_set_style_pad_hor(out.paddle_wiring_btn, ui::dp(14), 0);
      lv_obj_set_style_bg_color(out.paddle_wiring_btn, lv_color_hex(ui::theme::card()), 0);
      out.paddle_wiring_value = lv_label_create(out.paddle_wiring_btn);
      lv_obj_set_style_text_color(out.paddle_wiring_value, lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(out.paddle_wiring_value, font, 0);
      lv_obj_center(out.paddle_wiring_value);
    }
    // Chime when the machine reaches temperature (audio boards only): the
    // melody row picks WHICH tune (Off / Blue / Pink / ...), the volume row
    // its level (Off / 25% / 50% / 75% / 100%); both audition as you tap so
    // the choice is made by ear.
    if (with_sound) {
      lv_obj_t* rm = make_setting_row(out.micra_controls_page, "Chime melody", font, row_h);
      out.chime_mel_btn = ui::make_button(rm);
      lv_obj_set_height(out.chime_mel_btn, btn_size);
      lv_obj_set_style_pad_hor(out.chime_mel_btn, ui::dp(14), 0);
      lv_obj_set_style_bg_color(out.chime_mel_btn, lv_color_hex(ui::theme::card()), 0);
      out.chime_mel_value = lv_label_create(out.chime_mel_btn);
      lv_obj_set_style_text_color(out.chime_mel_value, lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(out.chime_mel_value, font, 0);
      lv_obj_center(out.chime_mel_value);
      // Chime volume: slider + [-]/[+] + readout. The scale is a plain linear
      // 0-100; sound.cpp turns it into amplitude on a dB curve, so equal steps
      // here are equal steps by ear (see kChimeRangeDb).
      lv_obj_t* rc = make_setting_row(out.micra_controls_page, "Chime volume", font, row_h);
      make_inline_slider(rc, font, symbol_font, btn_size, &out.chime_vol_minus,
                         &out.chime_vol_slider, &out.chime_vol_value,
                         &out.chime_vol_plus);
    } else {
      out.chime_vol_minus = out.chime_vol_slider = nullptr;
      out.chime_vol_value = out.chime_vol_plus = nullptr;
      out.chime_mel_btn = out.chime_mel_value = nullptr;
    }
    // Paddle reminder (issue #19): what happens when the paddle has been left
    // flipped for five minutes. Under the chime rows because it shares their
    // volume; paddle boards only, since it needs the sense line. Tap cycles.
    if (with_wired_paddle) {
      lv_obj_t* rr = make_setting_row(out.micra_controls_page, "Paddle reminder", font, row_h);
      out.paddle_reminder_btn = ui::make_button(rr);
      lv_obj_set_height(out.paddle_reminder_btn, btn_size);
      lv_obj_set_style_pad_hor(out.paddle_reminder_btn, ui::dp(14), 0);
      lv_obj_set_style_bg_color(out.paddle_reminder_btn, lv_color_hex(ui::theme::card()), 0);
      out.paddle_reminder_value = lv_label_create(out.paddle_reminder_btn);
      lv_obj_set_style_text_color(out.paddle_reminder_value, lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(out.paddle_reminder_value, font, 0);
      lv_obj_center(out.paddle_reminder_value);
    } else {
      out.paddle_reminder_btn = out.paddle_reminder_value = nullptr;
    }
  }
  // Micra > Cleaning: everything that runs water through the group on purpose —
  // the post-shot auto-flush, its delay, and the backflush sequence. All of it
  // needs the wired relay, so the whole page only exists on paddle-capable
  // boards (the chooser entry is omitted otherwise).
  if (with_wired_paddle) {
    out.micra_cleaning_page = lv_menu_page_create(menu, "Cleaning");
    page_column(out.micra_cleaning_page, compact, row_gap);
    // Every row here drives the group through the paddle relay, so without
    // the harness switched on none of it can act: App shows this line and
    // greys the rows (not just Backflush, which used to be the only one).
    out.clean_status = lv_label_create(out.micra_cleaning_page);
    lv_obj_set_width(out.clean_status, lv_pct(100));
    lv_label_set_long_mode(out.clean_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(out.clean_status, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(out.clean_status, font, 0);
    lv_label_set_text(out.clean_status,
                      "Needs the wired paddle: turn on Settings > Micra > Controls > "
                      "Wired paddle (with the harness fitted).");
    lv_obj_add_flag(out.clean_status, LV_OBJ_FLAG_HIDDEN);
    // Post-shot auto-flush: tap cycles Off / 3 / 6 / 9 / 15 s.
    lv_obj_t* rf = make_setting_row(out.micra_cleaning_page, "Auto flush", font, row_h);
    out.flush_btn = ui::make_button(rf);
    lv_obj_set_style_opa(out.flush_btn, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_height(out.flush_btn, btn_size);
    lv_obj_set_style_pad_hor(out.flush_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.flush_btn, lv_color_hex(ui::theme::card()), 0);
    out.flush_value = lv_label_create(out.flush_btn);
    lv_obj_set_style_text_color(out.flush_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.flush_value, font, 0);
    lv_obj_center(out.flush_value);
    // Cup-off -> flush pause: tap cycles 5 / 10 / 15 s. Only meaningful
    // (and only shown — App manages the HIDDEN flag) while the flush is on.
    out.flush_delay_row = make_setting_row(out.micra_cleaning_page, "Flush delay", font, row_h);
    out.flush_delay_btn = ui::make_button(out.flush_delay_row);
    lv_obj_set_style_opa(out.flush_delay_btn, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_height(out.flush_delay_btn, btn_size);
    lv_obj_set_style_pad_hor(out.flush_delay_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.flush_delay_btn, lv_color_hex(ui::theme::card()), 0);
    out.flush_delay_value = lv_label_create(out.flush_delay_btn);
    lv_obj_set_style_text_color(out.flush_delay_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.flush_delay_value, font, 0);
    lv_obj_center(out.flush_delay_value);
    // The backflush sequence itself (opens its own full-screen mode).
    out.backflush_btn = action_row(out.micra_cleaning_page, "Backflush cleaning",
                                   LV_SYMBOL_LOOP, font, btn_h);
  } else {
    out.micra_cleaning_page = nullptr;
    out.clean_status = nullptr;
    out.flush_btn = out.flush_value = nullptr;
    out.flush_delay_row = out.flush_delay_btn = out.flush_delay_value = nullptr;
    out.backflush_btn = nullptr;
  }

  // Micra > Schedule: scheduled on / standby (every board: it needs only the
  // clock and the link).
  build_micra_schedule_rows(menu, out.micra_schedule_page, out.micra_schedule_times_page,
                            font, symbol_font, btn_size, btn_h, compact, out);

  // No group headings (owner, 2026-11-07): the row names carry the group, and
  // seven rows then fit an 800x480 page without scrolling.
  {
    lv_obj_t* r = make_setting_row(out.micra_controls_page, "Brew temperature", font, row_h);
    make_inline_stepper(r, font, symbol_font, btn_size, &out.brew_minus,
                        &out.brew_value, &out.brew_plus, nullptr);
  }
  {
    lv_obj_t* r1 = make_setting_row(out.micra_controls_page, "Boiler enable", font, row_h);
    out.steam_switch = lv_switch_create(r1);
    lv_obj_set_size(out.steam_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
    lv_obj_t* r2 = make_setting_row(out.micra_controls_page, "Boiler temperature", font, row_h);
    make_inline_stepper(r2, font, symbol_font, btn_size, &out.boiler_minus,
                        &out.boiler_value, &out.boiler_plus, &out.boiler_sub);
  }

  // Scale > Bluetooth: connection. Two slots: the ESPRESSO scale (the panel's
  // own saved row, given a role caption) and the BENCH scale (a second row of
  // the same shape), with "Swap roles" between them. Every save goes through
  // Scan -> tap a result -> the Espresso / Bench modal (App).
  build_connection_panel(out.scale_bt_page, font, btn_h, &out.scale_saved_row,
                         &out.scale_saved_label, nullptr, &out.scale_connect_btn,
                         &out.scale_connect_label, &out.scale_forget_btn, nullptr,
                         &out.scale_scan_btn, &out.scale_status, &out.scale_list,
                         "Tap Scan to find your scale");
  {
    auto role_caption = [&](lv_obj_t* row, const char* role) {
      lv_obj_t* cap = lv_label_create(row);
      lv_label_set_text(cap, role);
      lv_obj_set_style_text_color(cap, lv_color_hex(ui::theme::muted()), 0);
      lv_obj_set_style_text_font(cap, ui::font_dp(14), 0);
      lv_obj_set_width(cap, ui::dp(84));
      lv_obj_move_to_index(cap, 0);
    };
    if (!compact) role_caption(out.scale_saved_row, "ESPRESSO");
    // The bench row: a copy of the saved row's shape.
    out.bench_saved_row = lv_obj_create(out.scale_bt_page);
    lv_obj_remove_style_all(out.bench_saved_row);
    lv_obj_set_width(out.bench_saved_row, lv_pct(100));
    lv_obj_set_height(out.bench_saved_row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(out.bench_saved_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(out.bench_saved_row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(out.bench_saved_row, ui::dp(6), 0);
    lv_obj_add_flag(out.bench_saved_row, LV_OBJ_FLAG_HIDDEN);
    out.bench_saved_label = lv_label_create(out.bench_saved_row);
    lv_obj_set_style_text_color(out.bench_saved_label, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.bench_saved_label, font, 0);
    lv_obj_set_flex_grow(out.bench_saved_label, 1);
    out.bench_connect_btn = ui::make_button(out.bench_saved_row);
    lv_obj_set_height(out.bench_connect_btn, btn_h);
    lv_obj_set_style_bg_color(out.bench_connect_btn, lv_color_hex(ui::theme::accent()), 0);
    out.bench_connect_label = lv_label_create(out.bench_connect_btn);
    lv_label_set_text(out.bench_connect_label, "Disconnect");
    lv_obj_set_style_text_color(out.bench_connect_label, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.bench_connect_label, font, 0);
    lv_obj_center(out.bench_connect_label);
    out.bench_forget_btn = ui::make_button(out.bench_saved_row);
    lv_obj_set_height(out.bench_forget_btn, btn_h);
    lv_obj_set_style_bg_color(out.bench_forget_btn, lv_color_hex(ui::theme::alert()), 0);
    lv_obj_t* bf = lv_label_create(out.bench_forget_btn);
    lv_label_set_text(bf, "Forget");
    lv_obj_set_style_text_color(bf, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(bf, font, 0);
    lv_obj_center(bf);
    if (!compact) role_caption(out.bench_saved_row, "BENCH");
    // Scan + Swap roles share one row: Scan grows to fill it, Swap sits at
    // the right and is hidden (so Scan is full-width, as before) until both
    // slots are saved.
    lv_obj_t* scan_row = lv_obj_create(out.scale_bt_page);
    lv_obj_remove_style_all(scan_row);
    lv_obj_remove_flag(scan_row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_width(scan_row, lv_pct(100));
    lv_obj_set_height(scan_row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(scan_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(scan_row, ui::dp(6), 0);
    lv_obj_set_parent(out.scale_scan_btn, scan_row);
    lv_obj_set_width(out.scale_scan_btn, 0);
    lv_obj_set_flex_grow(out.scale_scan_btn, 1);
    out.scale_swap_btn = ui::make_button(scan_row);
    lv_obj_set_height(out.scale_swap_btn, btn_h);
    lv_obj_set_style_pad_hor(out.scale_swap_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.scale_swap_btn, lv_color_hex(ui::theme::card()), 0);
    lv_obj_t* sw = lv_label_create(out.scale_swap_btn);
    lv_label_set_text(sw, LV_SYMBOL_LOOP "  Swap roles");
    lv_obj_set_style_text_color(sw, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(sw, font, 0);
    lv_obj_center(sw);
    lv_obj_add_flag(out.scale_swap_btn, LV_OBJ_FLAG_HIDDEN);
    // Order: espresso row, bench row, Scan + Swap, then the results.
    lv_obj_move_to_index(out.bench_saved_row, 1);
    lv_obj_move_to_index(scan_row, 2);
  }
  // Scale > Settings: target weight + flow-graph options
  {
    lv_obj_t* r = make_setting_row(out.scale_settings_page, "Target", font, row_h);
    // Between the label and the stepper: "Learned drip 2.6 g" + Reset (issue
    // #7). The auto-stop fires at target minus this learned value; after a
    // change of beans the learner chases the new tail at half the error per
    // shot, so the user can see what it holds and put it back to default.
    {
      lv_obj_t* grp = lv_obj_create(r);
      lv_obj_remove_style_all(grp);
      lv_obj_remove_flag(grp, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_set_height(grp, LV_SIZE_CONTENT);
      lv_obj_set_flex_grow(grp, 1);
      lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(grp, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_left(grp, ui::dp(24), 0);
      lv_obj_set_style_pad_column(grp, ui::dp(10), 0);
      out.target_learned = lv_label_create(grp);
      lv_label_set_text(out.target_learned, "");
      lv_obj_set_style_text_color(out.target_learned, lv_color_hex(ui::theme::muted()), 0);
      lv_obj_set_style_text_font(out.target_learned, font, 0);
      out.target_reset_btn = ui::make_button(grp);
      lv_obj_set_height(out.target_reset_btn, btn_size);
      lv_obj_set_style_pad_hor(out.target_reset_btn, ui::dp(14), 0);
      lv_obj_set_style_bg_color(out.target_reset_btn, lv_color_hex(ui::theme::card()), 0);
      lv_obj_t* l = lv_label_create(out.target_reset_btn);
      lv_label_set_text(l, "Reset");
      lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(l, font, 0);
      lv_obj_center(l);
      if (compact) lv_obj_add_flag(grp, LV_OBJ_FLAG_HIDDEN);
    }
    make_inline_stepper(r, font, symbol_font, btn_size, &out.target_minus,
                        &out.target_value, &out.target_plus, nullptr);
    // How long the frozen shot-review graph lingers before auto-resetting.
    lv_obj_t* rr = make_setting_row(out.scale_settings_page, "Review hold", font, row_h);
    make_inline_stepper(rr, font, symbol_font, btn_size, &out.review_minus,
                        &out.review_value, &out.review_plus, nullptr);
    // Detect-mode preinfusion lead-in: how far before the first drip the shot
    // actually started (lever-on -> water through the puck).
    lv_obj_t* rl = make_setting_row(out.scale_settings_page, "Detect lead-in", font, row_h);
    make_inline_stepper(rl, font, symbol_font, btn_size, &out.lead_minus,
                        &out.lead_value, &out.lead_plus, nullptr);

    // Dose from the bench scale: the Record switch, then the container
    // weights (a portafilter, a dosing cup) captured from the bench scale.
    // Record subtracts the heaviest stored container lighter than the
    // reading; a container under 50 g is refused (it could be a dose).
    lv_obj_t* rd = make_setting_row(out.scale_settings_page, "Record dose", font, row_h);
    out.dose_switch_row = rd;
    out.dose_switch = lv_switch_create(rd);
    lv_obj_set_size(out.dose_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
    // A default dose (its own switch, off by default): staged for every
    // shot when nothing was recorded — for a constant daily dose, or no
    // bench scale. The value controls exist only while the switch is on
    // (owner, 2026-11-02: no "Off" notch at the bottom of a stepper).
    out.dose_def_row = make_setting_row(out.scale_settings_page, "Default dose", font, row_h);
    make_switch_stepper(out.dose_def_row, font, symbol_font, btn_size, compact,
                        &out.dose_def_switch, &out.dose_def_minus, &out.dose_def_value,
                        &out.dose_def_plus);
    for (int i = 0; i < core::kMaxDoseContainers; ++i) {
      char title[16];
      std::snprintf(title, sizeof(title), "Container %d", i + 1);
      lv_obj_t* rc = make_setting_row(out.scale_settings_page, title, font, row_h);
      out.dose_container_row[i] = rc;
      lv_obj_t* grp = lv_obj_create(rc);
      lv_obj_remove_style_all(grp);
      lv_obj_remove_flag(grp, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_set_size(grp, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
      lv_obj_set_flex_flow(grp, LV_FLEX_FLOW_ROW);
      lv_obj_set_flex_align(grp, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
      lv_obj_set_style_pad_column(grp, ui::dp(10), 0);
      out.dose_container_value[i] = lv_label_create(grp);
      lv_label_set_text(out.dose_container_value[i], "--");
      lv_obj_set_style_text_color(out.dose_container_value[i], lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(out.dose_container_value[i], font, 0);
      auto button = [&](const char* text, uint32_t bg) {
        lv_obj_t* b = ui::make_button(grp);
        lv_obj_set_height(b, btn_size);
        lv_obj_set_style_pad_hor(b, ui::dp(14), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
        lv_obj_t* l = lv_label_create(b);
        lv_label_set_text(l, text);
        lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
        lv_obj_set_style_text_font(l, font, 0);
        lv_obj_center(l);
        return b;
      };
      out.dose_capture_btn[i] = button("Capture", ui::theme::accent());
      out.dose_clear_btn[i] = button(LV_SYMBOL_CLOSE, ui::theme::card());
      lv_obj_add_flag(out.dose_clear_btn[i], LV_OBJ_FLAG_HIDDEN);
    }
  }

  // Scale > Display: how the scales SHOW — Apollo's own preferences, none of
  // them sent to a scale. Battery display (moved off Device settings, which
  // is now purely the scale's own rows), the graph's look (moved off Shot
  // settings, which is now purely shot behaviour), and where the bench scale
  // lives on Home.
  {
    lv_obj_t* rb = make_setting_row(out.scale_display_page, "Battery display", font, row_h);
    out.sbatt_btn = ui::make_button(rb);
    lv_obj_set_height(out.sbatt_btn, btn_size);
    lv_obj_set_style_pad_hor(out.sbatt_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.sbatt_btn, lv_color_hex(ui::theme::card()), 0);
    out.sbatt_value = lv_label_create(out.sbatt_btn);
    lv_obj_set_style_text_color(out.sbatt_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.sbatt_value, font, 0);
    lv_obj_center(out.sbatt_value);
    // Shot-graph line smoothing: tap cycles Off / Light / Medium / Strong.
    lv_obj_t* rs2 = make_setting_row(out.scale_display_page, "Smoothing", font, row_h);
    out.smooth_btn = ui::make_button(rs2);
    lv_obj_set_height(out.smooth_btn, btn_size);
    lv_obj_set_style_pad_hor(out.smooth_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.smooth_btn, lv_color_hex(ui::theme::card()), 0);
    out.smooth_value = lv_label_create(out.smooth_btn);
    lv_obj_set_style_text_color(out.smooth_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.smooth_value, font, 0);
    lv_obj_center(out.smooth_value);
    lv_obj_t* rn = make_setting_row(out.scale_display_page, "Drop negative g/s", font, row_h);
    out.drop_neg_flow_switch = lv_switch_create(rn);
    lv_obj_set_size(out.drop_neg_flow_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
    lv_obj_t* rs = make_setting_row(out.scale_display_page, "Oscilloscope graph", font, row_h);
    out.scope_graph_switch = lv_switch_create(rs);
    lv_obj_set_size(out.scope_graph_switch, btn_size + ui::dp(8), btn_size / 2 + ui::dp(6));
    // Shot-graph X-window growth: tap cycles Snap / Smooth / Continuous.
    lv_obj_t* rg = make_setting_row(out.scale_display_page, "Window growth", font, row_h);
    out.xgrow_btn = ui::make_button(rg);
    lv_obj_set_height(out.xgrow_btn, btn_size);
    lv_obj_set_style_pad_hor(out.xgrow_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.xgrow_btn, lv_color_hex(ui::theme::card()), 0);
    out.xgrow_value = lv_label_create(out.xgrow_btn);
    lv_obj_set_style_text_color(out.xgrow_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.xgrow_value, font, 0);
    lv_obj_center(out.xgrow_value);
    // Bench scale on Home: tap cycles In the scale card / Beside the graph.
    // Hidden until a bench scale is saved (App::update_scale_view).
    out.bench_home_row = make_setting_row(out.scale_display_page, "Bench scale on Home", font, row_h);
    out.bench_home_btn = ui::make_button(out.bench_home_row);
    lv_obj_set_height(out.bench_home_btn, btn_size);
    lv_obj_set_style_pad_hor(out.bench_home_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.bench_home_btn, lv_color_hex(ui::theme::card()), 0);
    out.bench_home_value = lv_label_create(out.bench_home_btn);
    lv_obj_set_style_text_color(out.bench_home_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.bench_home_value, font, 0);
    lv_obj_center(out.bench_home_value);
    lv_obj_add_flag(out.bench_home_row, LV_OBJ_FLAG_HIDDEN);
  }

  // Scale > Device settings: the settings the scale itself stores. Built to
  // the maximum slot count; update_scale_view() fills labels/values from the
  // saved model's descriptors and shows/hides per state (pairing hint /
  // connect prompt / live rows), so nothing here needs to know models.
  {
    // Scale [Espresso]: which saved scale the rows below address. Shown
    // only with both slots saved (App::update_scale_view).
    out.dev_slot_row = make_setting_row(out.scale_device_page, "Scale", font, row_h);
    out.dev_slot_btn = ui::make_button(out.dev_slot_row);
    lv_obj_set_height(out.dev_slot_btn, btn_size);
    lv_obj_set_style_pad_hor(out.dev_slot_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.dev_slot_btn, lv_color_hex(ui::theme::card()), 0);
    out.dev_slot_value = lv_label_create(out.dev_slot_btn);
    lv_label_set_text(out.dev_slot_value, "Espresso");
    lv_obj_set_style_text_color(out.dev_slot_value, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.dev_slot_value, font, 0);
    lv_obj_center(out.dev_slot_value);
    lv_obj_add_flag(out.dev_slot_row, LV_OBJ_FLAG_HIDDEN);

    out.scale_dev_hint = lv_label_create(out.scale_device_page);
    lv_label_set_text(out.scale_dev_hint, "Pair a scale to adjust its settings");
    lv_obj_set_style_text_color(out.scale_dev_hint, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(out.scale_dev_hint, font, 0);
    lv_obj_set_width(out.scale_dev_hint, lv_pct(100));
    lv_label_set_long_mode(out.scale_dev_hint, LV_LABEL_LONG_WRAP);
    out.scale_dev_connect_row =
        make_setting_row(out.scale_device_page, "Connect to adjust", font, row_h);
    out.scale_dev_connect_btn = ui::make_button(out.scale_dev_connect_row);
    lv_obj_set_height(out.scale_dev_connect_btn, btn_size);
    lv_obj_set_style_pad_hor(out.scale_dev_connect_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.scale_dev_connect_btn, lv_color_hex(ui::theme::accent()), 0);
    out.scale_dev_connect_label = lv_label_create(out.scale_dev_connect_btn);
    lv_label_set_text(out.scale_dev_connect_label, "Connect");
    lv_obj_set_style_text_color(out.scale_dev_connect_label, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.scale_dev_connect_label, font, 0);
    lv_obj_center(out.scale_dev_connect_label);
    for (int i = 0; i < core::kMaxScaleSettings; ++i) {
      lv_obj_t* row = make_setting_row(out.scale_device_page, "", font, row_h);
      out.scale_dev_rows[i] = row;
      out.scale_dev_labels[i] = lv_obj_get_child(row, 0);
      out.scale_dev_btns[i] = ui::make_button(row);
      lv_obj_set_height(out.scale_dev_btns[i], btn_size);
      lv_obj_set_style_pad_hor(out.scale_dev_btns[i], ui::dp(14), 0);
      lv_obj_set_style_bg_color(out.scale_dev_btns[i], lv_color_hex(ui::theme::card()), 0);
      lv_obj_set_style_opa(out.scale_dev_btns[i], LV_OPA_40, LV_STATE_DISABLED);
      out.scale_dev_values[i] = lv_label_create(out.scale_dev_btns[i]);
      lv_obj_set_style_text_color(out.scale_dev_values[i], lv_color_hex(ui::theme::text()), 0);
      lv_obj_set_style_text_font(out.scale_dev_values[i], font, 0);
      lv_obj_center(out.scale_dev_values[i]);
      lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
    }
    // Battery estimate (partner-mode Umbra): the drain rate the estimate runs
    // on, and the one-shot calibration that measures it. Greyed while the
    // scale's sleep is Off (App::update_scale_view).
    out.scale_drain_row = make_setting_row(out.scale_device_page, "Battery drain per day", font, row_h);
    make_inline_stepper(out.scale_drain_row, font, symbol_font, btn_size, &out.scale_drain_minus,
                        &out.scale_drain_value, &out.scale_drain_plus, nullptr);
    lv_obj_set_style_opa(out.scale_drain_minus, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_opa(out.scale_drain_plus, LV_OPA_40, LV_STATE_DISABLED);
    out.scale_cal_row = make_setting_row(out.scale_device_page, "Calibrate drain", font, row_h);
    out.scale_cal_btn = ui::make_button(out.scale_cal_row);
    lv_obj_set_height(out.scale_cal_btn, btn_size);
    lv_obj_set_style_pad_hor(out.scale_cal_btn, ui::dp(14), 0);
    lv_obj_set_style_bg_color(out.scale_cal_btn, lv_color_hex(ui::theme::card()), 0);
    lv_obj_set_style_opa(out.scale_cal_btn, LV_OPA_40, LV_STATE_DISABLED);
    out.scale_cal_label = lv_label_create(out.scale_cal_btn);
    lv_label_set_text(out.scale_cal_label, "Start");
    lv_obj_set_style_text_color(out.scale_cal_label, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(out.scale_cal_label, font, 0);
    lv_obj_center(out.scale_cal_label);
    lv_obj_add_flag(out.scale_drain_row, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(out.scale_cal_row, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(out.scale_dev_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(out.scale_dev_connect_row, LV_OBJ_FLAG_HIDDEN);
  }

  // Device leaves
  build_device_display_rows(out.device_display_page, font, symbol_font, btn_size,
                            with_brightness, with_sound, out);
  build_device_time_rows(out.device_time_page, font, btn_size, compact, out);
  build_device_wifi_rows(out.device_wifi_page, font, btn_size, out);
  if (out.device_backup_page != nullptr)
    build_device_backup_rows(out.device_backup_page, font, btn_h, row_h, out);
  if (out.device_storage_page != nullptr)
    build_device_storage_rows(out.device_storage_page, font, btn_size, out);

  // --- Chooser pages: short nav lists under each root entry -----------------
  out.micra_page = lv_menu_page_create(menu, "Micra");
  out.scale_page = lv_menu_page_create(menu, "Scale");
  out.device_page = lv_menu_page_create(menu, "Apollo");
  page_column(out.micra_page, compact, row_gap);
  page_column(out.scale_page, compact, row_gap);
  page_column(out.device_page, compact, row_gap);
  root_entry(menu, out.micra_page, out.micra_bt_page, "Bluetooth", font, btn_h);
  root_entry(menu, out.micra_page, out.micra_controls_page, "Controls", font, btn_h);
  if (out.micra_cleaning_page != nullptr)
    root_entry(menu, out.micra_page, out.micra_cleaning_page, "Cleaning", font, btn_h);
  root_entry(menu, out.micra_page, out.micra_schedule_page, "Schedule", font, btn_h);
  root_entry(menu, out.scale_page, out.scale_bt_page, "Bluetooth", font, btn_h);
  root_entry(menu, out.scale_page, out.scale_settings_page, "Shot settings", font, btn_h);
  root_entry(menu, out.scale_page, out.scale_device_page, "Device settings", font, btn_h);
  root_entry(menu, out.scale_page, out.scale_display_page, "Display", font, btn_h);
  root_entry(menu, out.device_page, out.device_display_page, "Display", font, btn_h);
  root_entry(menu, out.device_page, out.device_time_page, "Time & date", font, btn_h);
  root_entry(menu, out.device_page, out.device_wifi_page, "WiFi", font, btn_h);
  if (out.device_backup_page != nullptr)
    root_entry(menu, out.device_page, out.device_backup_page, "Backup", font, btn_h);
  if (out.device_storage_page != nullptr)
    root_entry(menu, out.device_page, out.device_storage_page, "Storage", font, btn_h);

  // --- Root page: Micra / Scale / Device -----------------------------------
  out.root_page = lv_menu_page_create(menu, "Settings");
  page_column(out.root_page, compact, row_gap);
  root_entry(menu, out.root_page, out.micra_page, "Micra", font, btn_h);
  root_entry(menu, out.root_page, out.scale_page, "Scale", font, btn_h);
  root_entry(menu, out.root_page, out.device_page, "Apollo", font, btn_h);

  // Root-level action row (not a drill-in). Same card styling as the entries,
  // an action glyph instead of a chevron.
  //
  // There used to be a "Restart display" row here too — an escape hatch for the
  // RGB panel's shifted/ghosted raster. That bug was root-caused and fixed
  // (the driver's bounce-buffer parity latch), so the manual escape hatch is
  // gone from the UI. The machinery behind it is deliberately KEPT in case the
  // workaround is ever needed again: Display::rgb_resync() (still called as the
  // post-boot backstop in device main) and App::set_restart_handler(), which
  // device main still wires. Re-adding the row is one action_row() call plus
  // its LV_EVENT_CLICKED binding in App.
  out.clean_lock_btn = action_row(out.root_page, "Lock display for cleaning",
                                  LV_SYMBOL_TINT, font, btn_h);

  lv_menu_set_page(menu, out.root_page);
}

lv_obj_t* settings_section_page(const SettingsWidgets& w, int section) {
  switch (section) {
    case kSectionMicra:         return w.micra_page;
    case kSectionMicraBt:       return w.micra_bt_page;
    case kSectionMicraControls: return w.micra_controls_page;
    case kSectionMicraCleaning: return w.micra_cleaning_page;
    case kSectionMicraSchedule: return w.micra_schedule_page;
    case kSectionMicraScheduleTimes: return w.micra_schedule_times_page;
    case kSectionScale:         return w.scale_page;
    case kSectionScaleBt:       return w.scale_bt_page;
    case kSectionScaleSettings: return w.scale_settings_page;
    case kSectionScaleDevice:   return w.scale_device_page;
    case kSectionScaleDisplay:  return w.scale_display_page;
    case kSectionDevice:        return w.device_page;
    case kSectionDeviceDisplay: return w.device_display_page;
    case kSectionDeviceTime:    return w.device_time_page;
    case kSectionDeviceWifi:    return w.device_wifi_page;
    case kSectionDeviceBackup:  return w.device_backup_page;
    case kSectionDeviceStorage: return w.device_storage_page;
    default:                    return w.root_page;
  }
}

void settings_select_section(SettingsWidgets& w, int section) {
  if (w.menu == nullptr) return;
  lv_obj_t* page = settings_section_page(w, section);
  lv_menu_set_page(w.menu, page != nullptr ? page : w.root_page);
}

void settings_go_root(SettingsWidgets& w) {
  if (w.menu == nullptr || w.root_page == nullptr) return;
  if (lv_menu_get_cur_main_page(w.menu) == w.root_page) return;
  lv_menu_clear_history(w.menu);
  lv_menu_set_page(w.menu, w.root_page);  // depth 1 again: Back hides itself
}

}  // namespace ui
