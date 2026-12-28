#include "ui/app.h"

#include <cmath>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include <lvgl.h>

#include "core/log_ring.h"
#include "core/scale_battery_estimate.h"
#include "core/system.h"
#include "ui/saver_art.h"
#include "ui/shot_card.h"
#include "ui/stats_tab.h"
#include "ui/theme.h"
#include "ui/timezones.h"
#include "ui/units.h"
#include "ui/widgets.h"
#include "version.h"

namespace {

void style_tab_button(lv_obj_t* btn, const lv_font_t* font) {
  lv_obj_set_style_text_font(btn, font, 0);
  lv_obj_set_style_text_color(btn, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
  lv_obj_set_style_radius(btn, ui::dp(10), 0);
  lv_obj_set_style_border_width(btn, 0, 0);
  lv_obj_set_style_shadow_width(btn, 0, 0);  // kill LVGL's default (blue, unthemed) shadow

  lv_obj_set_style_text_color(btn, lv_color_hex(ui::theme::text()), LV_STATE_CHECKED);
  lv_obj_set_style_bg_color(btn, lv_color_hex(ui::theme::accent()), LV_STATE_CHECKED);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, LV_STATE_CHECKED);
  lv_obj_set_style_border_width(btn, 0, LV_STATE_CHECKED);  // kill the theme's blue indicator
  lv_obj_set_style_shadow_width(btn, 0, LV_STATE_CHECKED);
}

void on_power_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_power();
}

void on_tare_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->tare_scale();
}

void on_shot_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->shot_button();
}

// Kept, unbound: the "Restart display" row was removed once the RGB ghost
// raster was root-caused and fixed, but the resync machinery behind it stays
// (see settings_tab.cpp). This is the other half of re-adding the row.
[[maybe_unused]] void on_restart_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->restart_device();
}

void on_clean_lock_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->start_clean_lock();
}

void on_clean_lock_timer(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->clean_lock_tick();
}

void on_flush_clicked_home(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_manual_flush();
}

void on_breaker_reset(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->reset_paddle_breaker();
}

void on_backflush_open(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_backflush();
}
void on_backflush_go(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->backflush_go();
}
void on_backflush_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->backflush_cancel();
}
void on_backflush_back(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->close_backflush();
}
void on_backflush_timer(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->backflush_tick();
}

void on_flow_unit_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_flow_units();
}

void on_flow_graph_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_graph_pause();
}

void on_scan_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->start_scan();
}

void on_result_clicked(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* row = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->save_scanned(static_cast<int>(lv_obj_get_index(row)));
}

void on_forget_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->forget();
}

void on_setup_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_token_setup();
}
void on_connect_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_connection();
}
void on_token_wifi(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->start_token_setup();
}
void on_token_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}
void on_wifi_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cancel_token_setup();
}

lv_obj_t* modal_button(lv_obj_t* parent, const char* label, uint32_t color,
                       lv_event_cb_t cb, void* app) {
  lv_obj_t* b = ui::make_button(parent);
  lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, app);
  lv_obj_t* l = lv_label_create(b);
  lv_label_set_text(l, label);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(l, ui::font_dp(14), 0);
  lv_obj_center(l);
  return b;
}

void on_scale_scan_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->start_scale_scan();
}
void on_scale_result_clicked(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* row = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->save_scanned_scale(static_cast<int>(lv_obj_get_index(row)));
}
void on_scale_forget_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->forget_scale();
}
void on_scale_connect_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_scale_connection();
}
void on_bench_tare_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->tare_bench();
}
void on_dose_block_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->record_dose();
}
void on_dose_chip_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->clear_dose();
}
void on_dose_def_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->set_default_dose_enabled(lv_obj_has_state(static_cast<lv_obj_t*>(lv_event_get_target(e)),
                                                  LV_STATE_CHECKED));
}
void on_dose_def_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->default_dose_adjust(-1);
}
void on_dose_def_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->default_dose_adjust(+1);
}
void on_dose_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->set_dose_enabled(lv_obj_has_state(static_cast<lv_obj_t*>(lv_event_get_target(e)),
                                          LV_STATE_CHECKED));
}
void on_dose_capture_clicked(lv_event_t* e) {
  // user_data = App; the row index rides on the button's user data slot.
  auto* btn = static_cast<lv_obj_t*>(lv_event_get_target(e));
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->capture_dose_container(static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(btn))));
}
void on_dose_clear_clicked(lv_event_t* e) {
  auto* btn = static_cast<lv_obj_t*>(lv_event_get_target(e));
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->clear_dose_container(static_cast<int>(reinterpret_cast<intptr_t>(lv_obj_get_user_data(btn))));
}
void on_bench_connect_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_bench_connection();
}
void on_seg_espresso_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->show_bench_side(false);
}
void on_seg_bench_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->show_bench_side(true);
}
void on_bench_forget_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->forget_bench();
}
void on_scale_swap_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->swap_scale_roles();
}
void on_bench_home_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_bench_home_style();
}
void on_dev_slot_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_dev_slot();
}
void on_dev_connect_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_dev_connection();
}
void on_save_as_espresso(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->save_scanned_scale_to(0);
}
void on_save_as_bench(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->save_scanned_scale_to(1);
}
void on_umbra_pair_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cancel_umbra_pairing();
}
void on_umbra_use_unpaired(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->use_umbra_unpaired();
}
void on_umbra_restart(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->restart_for_umbra();
}
void on_umbra_hold_done(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->release_umbra_hold();
}
void on_umbra_pair_poll(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->poll_umbra_pairing();
}
void on_scale_dev_setting0(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_scale_device_setting(0);
}
void on_scale_dev_setting1(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_scale_device_setting(1);
}
void on_scale_dev_setting2(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_scale_device_setting(2);
}
void on_scale_dev_setting3(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_scale_device_setting(3);
}
void on_drain_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->adjust_battery_drain(-1);
}
void on_drain_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->adjust_battery_drain(1);
}
void on_cal_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->battery_calibration_tapped();
}
void on_cal_arm(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->arm_battery_calibration();
}
void on_cal_store(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->store_battery_calibration(true);
}
void on_cal_discard(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->store_battery_calibration(false);
}
void on_cal_keep(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->answer_short_calibration(0);
}
void on_cal_restart(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->answer_short_calibration(1);
}
void on_cal_use(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->answer_short_calibration(3);
}
void on_cal_again(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->answer_short_calibration(4);
}
void on_cal_stop(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->answer_short_calibration(2);
}
void on_target_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->target_adjust(-1);
}
void on_review_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->review_hold_adjust(-1);
}
void on_review_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->review_hold_adjust(+1);
}
void on_lead_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->detect_lead_in_adjust(-1);
}
void on_lead_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->detect_lead_in_adjust(+1);
}
void on_toast_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_toast();
}
void on_toast_timeout(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->dismiss_toast();
}
void on_reminder_silence(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->silence_paddle_reminder();
}
void on_paddle_reminder_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_paddle_reminder();
}
void on_target_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->target_adjust(+1);
}

void on_history_row(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* row = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
  const uint32_t id =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(row)));
  app->open_shot_card(id);
}

void on_history_filter(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* btn = static_cast<lv_obj_t*>(lv_event_get_current_target(e));
  // Button user data = year*100 + month (0 = All).
  app->set_history_filter(
      static_cast<int>(reinterpret_cast<uintptr_t>(lv_obj_get_user_data(btn))));
}

// year*100 + month (1-12) of a shot's end time, in LOCAL time — the month
// bucket the user saw the shot in.
int shot_month_key(int64_t unix_time) {
  const time_t t = static_cast<time_t>(unix_time);
  struct tm tm;
  localtime_r(&t, &tm);
  return (tm.tm_year + 1900) * 100 + tm.tm_mon + 1;
}

constexpr const char* kMonthNames[12] = {"Jan", "Feb", "Mar", "Apr",
                                         "May", "Jun", "Jul", "Aug",
                                         "Sep", "Oct", "Nov", "Dec"};

// How long "Settings restored" stays up before the reboot takes the screen.
// Without a hold the notice is painted and gone inside a frame — the reboot
// follows immediately — so the one message telling you what just happened is
// unreadable. The overlay swallows touch for its duration, which also stops a
// stray tap writing a stale setting over the freshly restored NVS.
constexpr uint32_t kRestoreHoldMs = 8000;

// Minimum time the "Backing up" / "Restoring" notice stays up. Both operations
// finish in a fraction of a second on a healthy card, so without a floor the
// whole sequence is one flash and you cannot tell what ran — or that anything
// ran at all. Holding the working notice makes the result that follows read as
// the OUTCOME of something rather than as an unexplained dialog.
constexpr uint32_t kWorkingFloorMs = 1500;

// How long the MICRA card's power button stays disabled as "Working..." after
// a power command — from the tap, the schedule, or anything else — unless
// the reported power changes first (HomeWidgets::power_pending_until; a
// deadline, not a hold). A couple of poll rounds past the normal 1-3 s
// confirm, and long enough to cover a stalled request's 5 s watchdog +
// re-dial (the command waits in its mailbox and lands after), so a swallowed
// command can't lock the button and a queued one doesn't flip it back to the
// old state before it lands. One value for every sender (issue #9).
constexpr uint32_t kPowerPendingMs = 12000;

// "12 Sep 2026 08:14" — a card can outlive several firmwares, so the stamp is
// written long-form rather than in the numeric style the Stats cards use.
void format_stamp(char* out, size_t n, int64_t unix_time) {
  const time_t t = static_cast<time_t>(unix_time);
  struct tm tm;
  localtime_r(&t, &tm);
  std::snprintf(out, n, "%d %s %d %02d:%02d", tm.tm_mday, kMonthNames[tm.tm_mon],
                tm.tm_year + 1900, tm.tm_hour, tm.tm_min);
}

void on_shot_modal_close(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}

void on_hist_metric_card(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_reset_stats_modal();
}

void on_info_log_row(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_log_modal();
}

void on_log_modal_close(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}

void on_shot_delete(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_delete_shot_modal();
}

void on_delete_shot_confirm(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->confirm_delete_shot();
}

void on_delete_shot_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}

void on_backup_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_backup_modal();
}
void on_storage_mount_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->toggle_storage_mount();
}
void on_restore_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_restore_modal();
}
void on_backup_wifi_switch(lv_event_t* e) {
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->set_backup_include_wifi(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_backup_token_switch(lv_event_t* e) {
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->set_backup_include_token(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_backup_confirm(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->confirm_backup();
}
void on_restore_confirm(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->confirm_restore();
}
void on_backup_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}
void on_restore_hold_done(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->reboot_after_restore();
}

void on_reset_stats_confirm(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->confirm_reset_stats();
}

void on_reset_stats_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}

void on_reset_learning_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->open_reset_learning_modal();
}
void on_reset_learning_confirm(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->confirm_reset_learning();
}

void on_stats_segment(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* btn = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->select_stats_section(static_cast<int>(lv_obj_get_index(btn)));
}
void on_zoom_in(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->zoom_step(-1);  // shorter window
}
void on_zoom_out(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->zoom_step(+1);  // longer window
}

// Stats chart x-axis windows the zoom button cycles through.
struct ZoomLevel {
  uint32_t window_s;
  const char* label;
};
constexpr ZoomLevel kZooms[] = {
    {30u * 60, "30m"}, {60u * 60, "1h"},   {3u * 3600, "3h"},
    {6u * 3600, "6h"}, {12u * 3600, "12h"}, {24u * 3600, "24h"},
};
constexpr int kZoomCount = static_cast<int>(sizeof(kZooms) / sizeof(kZooms[0]));

// Brew +/- : short click steps 0.1; holding steps 0.5 snapped, throttled to ~2/s
// (LVGL's repeat fires ~10/s, which spun the value too fast).
void on_brew_step(lv_event_t* e, int dir) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  static uint32_t last_repeat = 0;
  constexpr uint32_t kRepeatMs = 500;
  switch (lv_event_get_code(e)) {
    case LV_EVENT_SHORT_CLICKED:
      app->brew_adjust(dir, /*half=*/false);
      break;
    case LV_EVENT_LONG_PRESSED:  // first coarse step when the hold begins
      last_repeat = lv_tick_get();
      app->brew_adjust(dir, /*half=*/true);
      break;
    case LV_EVENT_LONG_PRESSED_REPEAT:
      if (lv_tick_get() - last_repeat >= kRepeatMs) {
        last_repeat = lv_tick_get();
        app->brew_adjust(dir, /*half=*/true);
      }
      break;
    default:
      break;
  }
}
void on_brew_minus(lv_event_t* e) { on_brew_step(e, -1); }
void on_brew_plus(lv_event_t* e) { on_brew_step(e, +1); }
void on_boiler_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->boiler_adjust(-1);
}
void on_boiler_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->boiler_adjust(+1);
}
void on_steam_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->steam_set_enabled(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_brightness_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->brightness_adjust(-1);
}
void on_brightness_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->brightness_adjust(+1);
}

void set_brightness_label(ui::SettingsWidgets& s) {
  if (s.brightness_value == nullptr) return;  // no brightness row on this board
  char b[12];
  std::snprintf(b, sizeof(b), "%d %%", s.brightness);
  lv_label_set_text(s.brightness_value, b);
}

// (Re)fill the hour dropdown's options for the active clock format. Option
// index == hour 0-23 in BOTH formats ("12 AM" sits at index 0), so the
// selection code never maps between them.
void fill_hour_dd(lv_obj_t* dd, bool h24) {
  if (dd == nullptr) return;
  std::string opts;
  char b[8];
  for (int h = 0; h < 24; ++h) {
    if (h24) {
      std::snprintf(b, sizeof(b), "%02d", h);
    } else {
      const int h12 = (h % 12 == 0) ? 12 : h % 12;
      std::snprintf(b, sizeof(b), "%d %s", h12, h < 12 ? "AM" : "PM");
    }
    if (h) opts += '\n';
    opts += b;
  }
  lv_dropdown_set_options(dd, opts.c_str());
}
void set_hour_dd_options(ui::SettingsWidgets& s) { fill_hour_dd(s.hour_dd, s.clock_24h); }

// Minutes on the schedule's 5-minute grid: index * 5 == minute.
void fill_minute5_dd(lv_obj_t* dd) {
  if (dd == nullptr) return;
  std::string opts;
  char b[4];
  for (int m = 0; m < 60; m += core::kScheduleStepMin) {
    std::snprintf(b, sizeof(b), "%02d", m);
    if (m) opts += '\n';
    opts += b;
  }
  lv_dropdown_set_options(dd, opts.c_str());
}

// Day options track the selected month's length (index = day - 1).
void set_day_dd_options(ui::SettingsWidgets& s, int days) {
  if (s.day_dd == nullptr) return;
  std::string opts;
  char b[4];
  for (int d = 1; d <= days; ++d) {
    std::snprintf(b, sizeof(b), "%d", d);
    if (d > 1) opts += '\n';
    opts += b;
  }
  lv_dropdown_set_options(s.day_dd, opts.c_str());
}

// Static option sets: minutes 00-59, month names, years 2024-2099.
void set_static_time_dd_options(ui::SettingsWidgets& s) {
  if (s.minute_dd == nullptr) return;
  std::string opts;
  char b[8];
  for (int m = 0; m < 60; ++m) {
    std::snprintf(b, sizeof(b), "%02d", m);
    if (m) opts += '\n';
    opts += b;
  }
  lv_dropdown_set_options(s.minute_dd, opts.c_str());
  opts.clear();
  for (int m = 0; m < 12; ++m) {
    if (m) opts += '\n';
    opts += kMonthNames[m];
  }
  lv_dropdown_set_options(s.month_dd, opts.c_str());
  opts.clear();
  for (int y = core::kClockBaseYear; y <= 2099; ++y) {
    std::snprintf(b, sizeof(b), "%d", y);
    if (y > core::kClockBaseYear) opts += '\n';
    opts += b;
  }
  lv_dropdown_set_options(s.year_dd, opts.c_str());
}

int days_in_month(int year, int month) {
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month == 2) {
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return leap ? 29 : 28;
  }
  return kDays[month - 1];
}

// Time/date dropdowns: the selected index maps straight to the field value
// (hour index == hour, minute index == minute, month/day are 1-based, year is
// offset from kClockBaseYear).
int dd_selected(lv_event_t* e) {
  auto* dd = static_cast<lv_obj_t*>(lv_event_get_target(e));
  return static_cast<int>(lv_dropdown_get_selected(dd));
}
void on_hour_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->hour_select(dd_selected(e));
}
void on_minute_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->minute_select(dd_selected(e));
}
void on_month_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->month_select(dd_selected(e));
}
void on_day_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->day_select(dd_selected(e));
}
void on_year_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->year_select(dd_selected(e));
}
void on_clock_mode_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_clock_24h(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_units_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_use_fahrenheit(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_drop_neg_flow_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_drop_negative_flow(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_scope_graph_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_scope_graph(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_detailed_log_switch(lv_event_t* e) {
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  static_cast<ui::App*>(lv_event_get_user_data(e))
      ->set_detailed_log(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_perf_overlay_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_perf_overlay(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_click_sound_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_click_sound(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_chime_vol_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->ready_chime_vol_adjust(-1);
}
void on_chime_vol_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->ready_chime_vol_adjust(+1);
}
// Drag: track the value live in the label, but stay silent until the finger
// lifts — auditioning per drag step would machine-gun the speaker.
void on_chime_vol_slider(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sl = static_cast<lv_obj_t*>(lv_event_get_target(e));
  const bool released = lv_event_get_code(e) == LV_EVENT_RELEASED;
  app->set_ready_chime_vol(lv_slider_get_value(sl), /*audition=*/released);
}
void on_chime_mel_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_ready_melody();
}
// --- Micra > Schedule ------------------------------------------------------
bool sw_checked(lv_event_t* e) {
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  return lv_obj_has_state(sw, LV_STATE_CHECKED);
}
void on_sched_enable_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->set_schedule_enabled(sw_checked(e));
}
void on_sched_same_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->set_schedule_same_daily(sw_checked(e));
}
void on_sched_warm_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->set_schedule_warmup(sw_checked(e));
}
void on_sched_standby_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->set_schedule_auto_standby(sw_checked(e));
}
void on_sched_standby_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_auto_standby_adjust(-1);
}
void on_sched_standby_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_auto_standby_adjust(+1);
}
void on_sched_timer_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->set_show_standby_timer(sw_checked(e));
}
void on_sbatt_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_scale_battery_style();
}
void on_sched_day_enable_switch(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->set_schedule_day_enabled(sw_checked(e));
}
// One thunk per weekday chip (the scale-device-setting table trick).
template <int D>
void on_sched_day_chip(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_pick_day(D);
}
void on_sched_on_hour_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_time_select(false, true, dd_selected(e));
}
void on_sched_on_min_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_time_select(false, false, dd_selected(e));
}
void on_sched_off_hour_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_time_select(true, true, dd_selected(e));
}
void on_sched_off_min_dd(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_time_select(true, false, dd_selected(e));
}
// Drag mirrors the knobs into the pickers; the release is what persists.
void on_sched_slider(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  if (lv_event_get_code(e) == LV_EVENT_RELEASED) app->schedule_slider_released();
  else app->schedule_slider_changed();
}
void on_sched_warm_minus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_warmup_adjust(-1);
}
void on_sched_warm_plus(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_warmup_adjust(+1);
}
void on_sched_copy_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->schedule_copy_times();
}
template <int C>
void on_welcome_choice(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->welcome_choose(C);
}
void on_sched_warn_ok(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_schedule_warning(false);
}
void on_sched_warn_never(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_schedule_warning(true);
}
constexpr const char* kDayNames[7] = {"Monday", "Tuesday", "Wednesday", "Thursday",
                                      "Friday", "Saturday", "Sunday"};

void on_wifi_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_wifi_enabled(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_auto_connect_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_auto_connect(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_wired_paddle_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_wired_paddle(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_smooth_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_flow_smooth();
}
void on_xgrow_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_shot_window_growth();
}
void on_flush_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_flush();
}

void on_paddle_wiring_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_paddle_wiring();
}

const char* paddle_wiring_label(core::PaddleWiring w) {
  switch (w) {
    case core::PaddleWiring::kLink: return "Apollo Link";
    case core::PaddleWiring::kCable: return "Opto cable";
    default: return "Auto";
  }
}
void on_flush_delay_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_flush_delay();
}

// Auto-flush run-time choices (seconds; 0 = off). Also the pulse length for
// the Home Flush button and the backflush cycles, so the range runs long
// enough to outlast a machine's preinfusion.
constexpr int kFlushChoices[] = {0, 3, 6, 9, 15};
constexpr int kFlushCount = static_cast<int>(sizeof(kFlushChoices) / sizeof(kFlushChoices[0]));
// Cup-off -> flush pause choices (seconds). A stored value from the old
// 3/6/9/15 list is kept (and shown) until the row is tapped, which wraps
// to the first entry.
constexpr int kFlushDelayChoices[] = {5, 10, 15};
constexpr int kFlushDelayCount =
    static_cast<int>(sizeof(kFlushDelayChoices) / sizeof(kFlushDelayChoices[0]));
// Ready-chime level: a linear 0-100 scale the user drags or steps. It is NOT
// raw amplitude — sound.cpp bends it onto a dB curve so each step is an equal
// change by ear (raw amplitude would put every useful level under 40).
constexpr int kChimeVolStep = 5;

void set_chime_vol_label(ui::SettingsWidgets& s, int percent) {
  if (s.chime_vol_value == nullptr) return;
  if (percent <= 0) {
    lv_label_set_text(s.chime_vol_value, "Off");
  } else {
    char b[8];
    std::snprintf(b, sizeof(b), "%d%%", percent);
    lv_label_set_text(s.chime_vol_value, b);
  }
}

// A board without a speaker shows only the banner half of the setting.
void set_paddle_reminder_label(ui::SettingsWidgets& s, core::PaddleReminderMode m,
                               bool with_sound) {
  if (s.paddle_reminder_value == nullptr) return;
  const bool banner = core::paddle_reminder_banner(m);
  const bool chime = with_sound && core::paddle_reminder_chime(m);
  lv_label_set_text(s.paddle_reminder_value, banner && chime ? "Banner + chime"
                                             : banner        ? "Banner"
                                             : chime         ? "Chime"
                                                             : "Off");
}

void set_chime_mel_label(ui::SettingsWidgets& s, int melody) {
  if (s.chime_mel_value == nullptr) return;
  lv_label_set_text(s.chime_mel_value,
                    melody <= 0                            ? "Off"
                    : melody == core::kReadyMelodyRandom   ? "Random"
                    : core::ready_melody_name(melody - 1));
}

// The variant a melody setting plays RIGHT NOW: Random rolls fresh each call
// (that's the point — a different tune per chime), everything else maps 1..N
// to its table. Callers guarantee melody > 0.
int melody_variant(int melody) {
  if (melody == core::kReadyMelodyRandom)
    return static_cast<int>(lv_rand(0, static_cast<uint32_t>(core::ready_melody_count()) - 1));
  return melody - 1;
}

// The delay row only matters (and only shows) while the flush itself is on.
void set_flush_label(ui::SettingsWidgets& s, int flush_s) {
  if (s.flush_value == nullptr) return;
  if (flush_s <= 0) {
    lv_label_set_text(s.flush_value, "Off");
  } else {
    char b[12];
    std::snprintf(b, sizeof(b), "%d s", flush_s);
    lv_label_set_text(s.flush_value, b);
  }
  if (s.flush_delay_row != nullptr) {
    if (flush_s > 0) {
      lv_obj_remove_flag(s.flush_delay_row, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(s.flush_delay_row, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

void set_flush_delay_label(ui::SettingsWidgets& s, int delay_s) {
  if (s.flush_delay_value == nullptr) return;
  char b[12];
  std::snprintf(b, sizeof(b), "%d s", delay_s);
  lv_label_set_text(s.flush_delay_value, b);
}

// Graph smoothing levels (IDisplaySettings::flow_smooth 0..3). The kernels
// themselves live with the painters in home_tab.cpp (kSmoothLevels).
constexpr const char* kSmoothName[] = {"Off", "Light", "Medium", "Strong"};
// Shot-graph X-window growth (IDisplaySettings::shot_window_growth 0..2); the
// mapping itself lives in home_tab.cpp (shot_live_mapping).
constexpr const char* kWindowGrowthName[] = {"Snap", "Smooth", "Continuous"};
constexpr const char* kScaleBattName[] = {"Icon", "Percent", "Icon + %"};
constexpr const char* kBenchHomeName[] = {"In the scale card", "Beside the graph"};
constexpr const char* kDevSlotName[] = {"Espresso", "Bench"};

// Screen-dim timeout choices (IDisplaySettings::screen_timeout_min).
constexpr int kDimMinutes[] = {0, 1, 5, 15, 30};
constexpr int kDimCount = static_cast<int>(sizeof(kDimMinutes) / sizeof(kDimMinutes[0]));
void on_dim_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_screen_timeout();
}

void set_dim_label(ui::SettingsWidgets& s) {
  if (s.dim_value == nullptr) return;
  if (s.screen_timeout_min <= 0) {
    lv_label_set_text(s.dim_value, "Off");
  } else {
    char b[12];
    std::snprintf(b, sizeof(b), "%d min", s.screen_timeout_min);
    lv_label_set_text(s.dim_value, b);
  }
}

// Idle-screen style (IDisplaySettings::screensaver_style): what the screen
// timeout shows. Order is core::IDisplaySettings::SaverStyle (the device
// splits it across two NVS keys, see Config::screensaver_style()).
//   Lion / Apollo — backlight at the per-board dim floor, that artwork
//          bouncing on black
//   Alternate — the same, taking turns between the artworks every few minutes
//   Dim  — backlight at the same dim floor, the live UI stays on screen (the
//          original screensaver, from before the lion existed)
//   Off  — backlight fully off (set_brightness(0) is a true off, not a minimum)
constexpr const char* kSaverName[] = {"Lion", "Apollo", "Alternate", "Dim", "Off"};
constexpr int kSaverCount = static_cast<int>(sizeof(kSaverName) / sizeof(kSaverName[0]));
static_assert(kSaverCount == core::IDisplaySettings::kSaverStyleCount,
              "kSaverName must follow core::IDisplaySettings::SaverStyle");
// Alternate style: how long each artwork stays up before the other takes over.
constexpr uint32_t kSaverSwapMs = 3u * 60u * 1000u;
void on_saver_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_screensaver_style();
}

// Label + row visibility together: with Screen dim Off there is no timeout,
// so the style row hides (same pattern as Cleaning's Flush delay).
void sync_saver_row(ui::SettingsWidgets& s) {
  if (s.saver_value == nullptr) return;
  const int i = (s.screensaver_style >= 0 && s.screensaver_style < kSaverCount)
                    ? s.screensaver_style
                    : 0;
  lv_label_set_text(s.saver_value, kSaverName[i]);
  if (s.saver_row != nullptr) {
    if (s.screen_timeout_min <= 0)
      lv_obj_add_flag(s.saver_row, LV_OBJ_FLAG_HIDDEN);
    else
      lv_obj_remove_flag(s.saver_row, LV_OBJ_FLAG_HIDDEN);
  }
}

// Bouncing-logo palette: light tones that read on the dimmed panel; the color
// advances on each edge bounce, DVD style.
constexpr uint32_t kSaverColors[] = {0xE8E8E6, 0x2F9BF4, 0xE9B44C,
                                     0xE05A4E, 0x64C7A8, 0xB58CD9};
constexpr int kSaverColorCount =
    static_cast<int>(sizeof(kSaverColors) / sizeof(kSaverColors[0]));

void on_screensaver_timer(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->screensaver_tick();
}
void on_saver_anim_timer(lv_timer_t* t) {
  static_cast<ui::App*>(lv_timer_get_user_data(t))->saver_anim_tick();
}
void on_wifi_setup_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->start_wifi_setup();
}
void on_wifi_forget_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->forget_wifi();
}
void on_tz_dropdown(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* dd = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->timezone_select(lv_dropdown_get_selected(dd));
}
void on_ntp_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_ntp_enabled(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_beta_switch(lv_event_t* e) {
  auto* app = static_cast<ui::App*>(lv_event_get_user_data(e));
  auto* sw = static_cast<lv_obj_t*>(lv_event_get_target(e));
  app->set_beta_updates(lv_obj_has_state(sw, LV_STATE_CHECKED));
}
void on_update_check_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cycle_update_cadence();
}
void on_manual_check_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->manual_update_check();
}
void on_update_later(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->dismiss_modal();
}
void on_update_skip(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->skip_update();
}
void on_update_install(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->request_install();
}

// Release notes come straight from CHANGELOG.md, which uses typographic
// characters (non-breaking hyphens, arrows, bold markers) that LVGL's fonts
// don't all carry. Map the common ones to ASCII and drop the rest, so the
// modal never shows tofu.
std::string sanitize_notes(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  bool line_start = true;
  for (size_t i = 0; i < in.size();) {
    const unsigned char c = in[i];
    if (c < 0x80) {
      if (c == '*' && i + 1 < in.size() && in[i + 1] == '*') { i += 2; continue; }
      if (line_start && c == '#') {  // "### Changes" -> "Changes"
        while (i < in.size() && (in[i] == '#' || in[i] == ' ')) ++i;
        line_start = false;
        continue;
      }
      out += static_cast<char>(c);
      line_start = (c == '\n');
      ++i;
      continue;
    }
    line_start = false;
    const size_t len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : 2;
    const std::string seq = in.substr(i, len);
    if (seq == "‑" || seq == "–") out += '-';
    else if (seq == "—") out += "--";
    else if (seq == "→") out += "->";
    else if (seq == "‘" || seq == "’") out += '\'';
    else if (seq == "“" || seq == "”") out += '"';
    else if (seq == "…") out += "...";
    else if (seq == "×") out += 'x';
    // Angle quotes read as a breadcrumb separator in prose ("Settings › WiFi")
    // but the fonts are ASCII-only and render them as a box (seen on the 4.3C
    // with the v0.14.0-beta.1 notes). Anything NOT in this table passes through
    // and will box the same way — keep release notes to what's mapped here.
    else if (seq == "›") out += '>';
    else if (seq == "‹") out += '<';
    else if (seq == "•") out += '-';
    else out += seq;  // pass through (accents, degree signs — the fonts have them)
    i += len;
  }
  return out;
}
void on_wifi_setup_cancel(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->cancel_wifi_setup();
}
// Show/hide LVGL's performance monitor (FPS/CPU) on the default display. Compiled
// out when the sysmon isn't built, so the toggle just persists a no-op preference.
void apply_perf_overlay(bool on) {
#if LV_USE_PERF_MONITOR
  if (on) lv_sysmon_show_performance(nullptr);
  else lv_sysmon_hide_performance(nullptr);
#else
  (void)on;
#endif
}
// lv_menu fires VALUE_CHANGED on every page navigation; re-seed the clock steppers
// when the Device page comes into view so Hour/Minute show the current time.
void on_menu_page_changed(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->on_settings_page_shown();
}
void on_theme_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->theme_select(/*next=*/-1);
}
// Runs from lv_async_call (after the event handler returns), so it's safe to
// delete the very widget the click came from and rebuild the screen.
void theme_rebuild_cb(void* app) {
  static_cast<ui::App*>(app)->apply_pending_theme();
}

// Deferred UI rebuild after a scale is paired/forgotten (Home swaps between the
// classic and scale-aware layouts). Same lv_async_call safety as the theme path.
void layout_rebuild_cb(void* app) {
  static_cast<ui::App*>(app)->apply_layout_rebuild();
}

void set_theme_label(ui::SettingsWidgets& s) {
  if (s.theme_value != nullptr) lv_label_set_text(s.theme_value, ui::theme::name(s.theme_index));
}

// Switching the main tab (e.g. leaving Settings) commits any pending temp edit.
void on_tab_changed(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->commit_temp_edits();
}
// The tabview only reports VALUE_CHANGED when the tab really changes, so a tap on
// the Settings button while Settings is already up is silent. PRESSED runs before
// the tabview's own CLICKED handler switches tabs, so it can still see which tab
// was active; CLICKED then acts on that.
void on_settings_tab_pressed(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->settings_tab_pressed();
}
void on_settings_tab_clicked(lv_event_t* e) {
  static_cast<ui::App*>(lv_event_get_user_data(e))->settings_tab_clicked();
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

int nearest_steam_level(float c) {
  int best = 0;
  float best_d = 1e9f;
  for (int i = 0; i < 3; ++i) {
    const float d = std::fabs(c - core::kSteamLevelsC[i]);
    if (d < best_d) { best_d = d; best = i; }
  }
  return best;
}

void set_brew_label(ui::SettingsWidgets& s, bool connected, bool f) {
  if (!connected) { lv_label_set_text(s.brew_value, "--"); return; }
  char b[16];
  std::snprintf(b, sizeof(b), "%.1f %s", ui::temp_disp(s.brew_target, f), ui::temp_unit(f));
  lv_label_set_text(s.brew_value, b);
}

void set_boiler_label(ui::SettingsWidgets& s, bool connected, bool f) {
  if (!connected) {
    lv_label_set_text(s.boiler_value, "--");
    if (s.boiler_sub) lv_label_set_text(s.boiler_sub, "");
    return;
  }
  if (!s.steam_enabled) {
    lv_label_set_text(s.boiler_value, "Off");
    if (s.boiler_sub) lv_label_set_text(s.boiler_sub, "");
    return;
  }
  char b[16];
  std::snprintf(b, sizeof(b), "Level %d", s.boiler_level + 1);
  lv_label_set_text(s.boiler_value, b);
  char t[16];
  std::snprintf(t, sizeof(t), "%.0f %s",
                ui::temp_disp(core::kSteamLevelsC[s.boiler_level], f), ui::temp_unit(f));
  if (s.boiler_sub) lv_label_set_text(s.boiler_sub, t);
}

void set_clickable(lv_obj_t* o, bool en) {
  if (o == nullptr) return;
  if (en) {
    lv_obj_remove_state(o, LV_STATE_DISABLED);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
  } else {
    lv_obj_add_state(o, LV_STATE_DISABLED);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);  // DISABLED only dims; also block input
  }
}

// Whether a step is still in range (so we can grey out a stepper at its limit —
// otherwise pressing + at max gives no feedback).
bool brew_can_dec(const ui::SettingsWidgets& s) {
  return s.brew_target > core::kBrewTargetMinC + 0.001f;
}
bool brew_can_inc(const ui::SettingsWidgets& s) {
  return s.brew_target < core::kBrewTargetMaxC - 0.001f;
}
bool boiler_can_dec(const ui::SettingsWidgets& s) { return s.boiler_level > 0; }
bool boiler_can_inc(const ui::SettingsWidgets& s) { return s.boiler_level < 2; }

void set_temp_controls_enabled(ui::SettingsWidgets& s, bool connected) {
  set_clickable(s.brew_minus, connected && brew_can_dec(s));
  set_clickable(s.brew_plus, connected && brew_can_inc(s));
  set_clickable(s.steam_switch, connected);
  const bool boiler_en = connected && s.steam_enabled;  // can't set level when off
  set_clickable(s.boiler_minus, boiler_en && boiler_can_dec(s));
  set_clickable(s.boiler_plus, boiler_en && boiler_can_inc(s));
}

}  // namespace

namespace ui {

App::~App() {
  stop_screensaver();  // loads the UI screen back if the saver screen is up (sim)
  if (toast_timer_ != nullptr) lv_timer_delete(toast_timer_);
  if (screensaver_timer_ != nullptr) lv_timer_delete(screensaver_timer_);
  if (clean_lock_timer_ != nullptr) lv_timer_delete(clean_lock_timer_);
  if (bf_timer_ != nullptr) lv_timer_delete(bf_timer_);
  if (home_.shot_flash_timer != nullptr) lv_timer_delete(home_.shot_flash_timer);
  if (home_.stop_flash_timer != nullptr) lv_timer_delete(home_.stop_flash_timer);
  if (home_.heat_pulse_timer != nullptr) lv_timer_delete(home_.heat_pulse_timer);
  if (deferred_rebuild_timer_ != nullptr) lv_timer_delete(deferred_rebuild_timer_);
  ui::flow_buf_free(home_);
  if (home_.flow_weights != nullptr) lv_free(home_.flow_weights);
  if (home_.flow_flows != nullptr) lv_free(home_.flow_flows);
  if (home_.bench_weights != nullptr) lv_free(home_.bench_weights);
}

void App::build(core::IMachine& machine, core::IProvisioner& provisioner,
                core::IBattery& battery, core::IDisplaySettings& display,
                core::IClock& clock, core::IHistory& history, core::IScale& scale,
                core::IScale* bench, core::IScaleProvisioner& scale_provisioner,
                core::IBrewController& brew,
                core::INetwork& network, core::ISound& sound, core::IShotStore& shots,
                const ScreenProfile& screen, core::IUpdateSource* updates,
                core::ISettingsBackup* backup,
                core::ISchedule& schedule, core::IDoseSettings* dose) {
  machine_ = &machine;
  updates_ = updates;
  backup_ = backup;
  if (updates_ != nullptr) update_last_seq_ = updates_->check_seq();  // baseline
  shots_ = &shots;
  hist_built_count_ = -1;  // a rebuild recreates the list; force a row refill
  // Shot-record staging lives in the LVGL pool (PSRAM on device) — see the
  // member comment. Allocated once; survives rebuilds.
  if (shot_view_ == nullptr)
    shot_view_ = static_cast<core::ShotRecord*>(lv_malloc(sizeof(core::ShotRecord)));
  if (shot_capture_ == nullptr)
    shot_capture_ = static_cast<core::ShotRecord*>(lv_malloc(sizeof(core::ShotRecord)));
  provisioner_ = &provisioner;
  battery_ = &battery;
  display_ = &display;
  clock_ = &clock;
  history_ = &history;
  scale_ = &scale;
  bench_ = bench;
  scale_provisioner_ = &scale_provisioner;
  brew_ = &brew;
  network_ = &network;
  sound_ = &sound;
  screen_ = screen;
  ui::set_scale(screen.scale);  // before any widget: ui::dp/font_dp read this
  const bool compact = is_compact(screen);
  const bool xl = is_xl(screen);

  ui::theme::set_active(display_->theme());  // pick the palette before any widget is colored

  // Button-press click on audio boards. The hook is read at event time and
  // checks the cached setting, so the switch takes effect immediately.
  click_sound_on_ = display_->click_sound();
  ready_chime_vol_ = display_->ready_chime_volume();
  ready_chime_mel_ = display_->ready_chime_melody();
  paddle_reminder_mode_ = core::sanitize_paddle_reminder(display_->paddle_reminder());
  if (sound_->available()) {
    ui::set_button_press_hook([this] {
      if (click_sound_on_ && sound_ != nullptr) sound_->play(core::Cue::ButtonPress);
    });
  } else {
    ui::set_button_press_hook(nullptr);
  }

  // A rebuild (theme change) recreates everything; drop the old flash timer and
  // flow-graph canvas buffer first so we don't leak them across rebuilds
  // (lv_obj_clean deletes the widgets, but these are heap allocations we own).
  // The toast lives on lv_layer_top (never cleaned by build) and captured the
  // old theme's colors — kill it rather than carry it across.
  dismiss_toast();
  dismiss_reminder_banner();  // same layer; the next refresh puts it back
  if (home_.shot_flash_timer != nullptr) {
    lv_timer_delete(home_.shot_flash_timer);
    home_.shot_flash_timer = nullptr;
    home_.shot_flash_count = 0;
  }
  if (home_.stop_flash_timer != nullptr) {
    lv_timer_delete(home_.stop_flash_timer);
    home_.stop_flash_timer = nullptr;
    home_.stop_flash_count = 0;
  }
  if (home_.heat_pulse_timer != nullptr) {
    lv_timer_delete(home_.heat_pulse_timer);
    home_.heat_pulse_timer = nullptr;
    // heating_ keeps its value: update_heating re-arms the pulse on the first
    // refresh after the rebuild.
  }
  ui::flow_buf_free(home_);
  if (home_.flow_weights != nullptr) {
    lv_free(home_.flow_weights);
    home_.flow_weights = nullptr;
  }
  if (home_.flow_flows != nullptr) {
    lv_free(home_.flow_flows);
    home_.flow_flows = nullptr;
  }
  if (home_.bench_weights != nullptr) {
    lv_free(home_.bench_weights);
    home_.bench_weights = nullptr;
  }

  lv_obj_t* scr = lv_screen_active();
  lv_obj_clean(scr);
  lv_obj_set_style_bg_color(scr, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

  const lv_font_t* tab_font = ui::font_dp(28);  // bigger icons on every tier
  const int rail_pad = ui::dp(compact ? 4 : xl ? 12 : 8);

  lv_obj_t* tv = lv_tabview_create(scr);
  tabview_ = tv;
  lv_obj_add_event_cb(tv, on_tab_changed, LV_EVENT_VALUE_CHANGED, this);  // commit on tab exit
  lv_tabview_set_tab_bar_position(tv, compact ? LV_DIR_BOTTOM : LV_DIR_LEFT);
  lv_tabview_set_tab_bar_size(tv, ui::dp(compact ? 44 : xl ? 120 : 96));
  lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(tv, 0, 0);

  lv_obj_t* content = lv_tabview_get_content(tv);
  lv_obj_set_style_bg_color(content, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(content, LV_OPA_COVER, 0);
  // Don't switch tabs on a content swipe: it fights with scrolling a long Settings
  // page (a vertical drag would flip tabs instead of scrolling). Tabs change via the
  // rail buttons only. (Removing SCROLLABLE from the tabview content disables the
  // swipe gesture; the pages inside each tab keep their own scrolling.)
  lv_obj_remove_flag(content, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t* rail = lv_tabview_get_tab_bar(tv);
  lv_obj_set_style_bg_color(rail, lv_color_hex(ui::theme::rail()), 0);
  lv_obj_set_style_bg_opa(rail, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_all(rail, rail_pad, 0);
  lv_obj_set_style_pad_row(rail, rail_pad, 0);
  lv_obj_set_style_pad_column(rail, rail_pad, 0);

  lv_obj_t* home = lv_tabview_add_tab(tv, LV_SYMBOL_HOME);
  lv_obj_t* settings = lv_tabview_add_tab(tv, LV_SYMBOL_SETTINGS);
  lv_obj_t* stats = lv_tabview_add_tab(tv, LV_SYMBOL_LIST);

  for (uint32_t i = 0; i < lv_tabview_get_tab_count(tv); ++i) {
    lv_obj_t* tb = lv_tabview_get_tab_button(tv, i);
    style_tab_button(tb, tab_font);
    // Tab buttons are the tabview's own (not ui::make_button), so give them the
    // same press feedback by hand.
    lv_obj_add_event_cb(
        tb, [](lv_event_t*) { ui::play_button_press(); }, LV_EVENT_PRESSED, nullptr);
    // Compact: the tab bar is horizontal and shares the row with the clock/battery
    // tray. Grow the buttons so they fill the bar (big touch targets) instead of
    // sitting small with dead space; the non-grow tray labels stay at the right.
    if (compact) lv_obj_set_flex_grow(tb, 1);
  }
  // Re-tapping the Settings tab jumps its drill-in back to the root page (one tap
  // instead of Back, Back, Back to cross from Apollo > Display to Micra > Controls).
  if (lv_obj_t* tb = lv_tabview_get_tab_button(tv, 1)) {
    lv_obj_add_event_cb(tb, on_settings_tab_pressed, LV_EVENT_PRESSED, this);
    lv_obj_add_event_cb(tb, on_settings_tab_clicked, LV_EVENT_CLICKED, this);
  }

  const bool scale_on =
      scale_provisioner_ != nullptr && !scale_provisioner_->saved_name().empty();
  const bool bench_on = bench_saved();
  // Battery display and the bench placement are read before the build: the
  // Home builder sizes the graph's legend/axes by the placement.
  home_.scale_batt_style = display_ != nullptr ? display_->scale_battery_style() : 0;
  if (home_.scale_batt_style < 0 || home_.scale_batt_style > 2) home_.scale_batt_style = 0;
  build_home_tab(home, screen, scale_on, bench_on,
                 display_ != nullptr ? display_->bench_home_style() : 0, home_);
  // Every layout except large-no-scale drops the top bar and moves clock/battery to
  // a tray (visible on every tab). Compact -> a horizontal tray on the bottom tab
  // bar; large scale-aware -> the side rail (tabs spread via SPACE_BETWEEN so the
  // tray anchors the bottom, not a void). Must precede update_home, which populates
  // home_.clock_label / battery_label.
  if (compact) {
    ui::build_bottom_tray(rail, ui::font_dp(14), home_);
  } else {
    lv_obj_set_flex_align(rail, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    // Font 16 (not 20) so a 2-digit 12h clock ("12:55 PM") + "100%" battery fit the
    // narrow rail without clipping (font metrics differ on-device vs sim).
    ui::build_rail_tray(rail, ui::font_dp(16), home_);
  }
  lv_obj_add_event_cb(home_.power_btn, on_power_clicked, LV_EVENT_CLICKED, this);
  if (home_.tare_btn != nullptr)
    lv_obj_add_event_cb(home_.tare_btn, on_tare_clicked, LV_EVENT_CLICKED, this);
  if (home_.scale_connect_btn != nullptr)  // in-card connect toggle (sleep/wake)
    lv_obj_add_event_cb(home_.scale_connect_btn, on_scale_connect_clicked,
                        LV_EVENT_CLICKED, this);
  // Bench card: its own Tare / Connect, and the ESPRESSO | BENCH switch pills
  // on both cards' headers (swap mode).
  if (home_.bench_tare_btn != nullptr)
    lv_obj_add_event_cb(home_.bench_tare_btn, on_bench_tare_clicked, LV_EVENT_CLICKED, this);
  if (home_.bench_connect_btn != nullptr)
    lv_obj_add_event_cb(home_.bench_connect_btn, on_bench_connect_clicked,
                        LV_EVENT_CLICKED, this);
  // The bench card's default-dose stepper: the Settings row's handlers, so
  // both places edit the one setting and both labels follow.
  if (home_.bench_dose_minus != nullptr) {
    lv_obj_add_event_cb(home_.bench_dose_minus, on_dose_def_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(home_.bench_dose_plus, on_dose_def_plus, LV_EVENT_CLICKED, this);
  }
  for (int i = 0; i < 2; ++i) {
    if (home_.seg_espresso[i] != nullptr)
      lv_obj_add_event_cb(home_.seg_espresso[i], on_seg_espresso_clicked, LV_EVENT_CLICKED,
                          this);
    if (home_.seg_bench[i] != nullptr)
      lv_obj_add_event_cb(home_.seg_bench[i], on_seg_bench_clicked, LV_EVENT_CLICKED, this);
  }
  if (home_.flush_btn != nullptr)  // manual group flush (large layouts)
    lv_obj_add_event_cb(home_.flush_btn, on_flush_clicked_home, LV_EVENT_CLICKED, this);
  if (home_.shot_btn != nullptr)
    lv_obj_add_event_cb(home_.shot_btn, on_shot_clicked, LV_EVENT_CLICKED, this);
  if (home_.flow_unit_btn != nullptr)
    lv_obj_add_event_cb(home_.flow_unit_btn, on_flow_unit_clicked, LV_EVENT_CLICKED, this);
  graph_paused_at_ms_ = 0;  // a rebuilt Home starts live (the pill went with the old widgets)
  if (home_.flow_canvas != nullptr) {
    lv_obj_add_flag(home_.flow_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(home_.flow_canvas, on_flow_graph_clicked, LV_EVENT_CLICKED, this);
  }
  if (home_.bench_block != nullptr)
    lv_obj_add_event_cb(home_.bench_block, on_dose_block_clicked, LV_EVENT_CLICKED, this);
  if (home_.dose_x_label != nullptr)  // the x is the only control on the chip
    lv_obj_add_event_cb(home_.dose_x_label, on_dose_chip_clicked, LV_EVENT_CLICKED, this);
  // Inline set-point steppers (large screens): reuse the Settings handlers so Home
  // edits flow through the same brew_adjust/boiler_adjust + deferred-commit path.
  if (home_.brew_minus != nullptr) {
    lv_obj_add_event_cb(home_.brew_minus, on_brew_minus, LV_EVENT_ALL, this);
    lv_obj_add_event_cb(home_.brew_plus, on_brew_plus, LV_EVENT_ALL, this);
    lv_obj_add_event_cb(home_.boiler_minus, on_boiler_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(home_.boiler_plus, on_boiler_plus, LV_EVENT_CLICKED, this);
  }
  // Home weight-target steppers (scale panel) reuse the Settings target handlers.
  if (home_.target_minus != nullptr) {
    lv_obj_add_event_cb(home_.target_minus, on_target_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(home_.target_plus, on_target_plus, LV_EVENT_CLICKED, this);
  }
  battery_state_ = battery_->battery();
  {
    const core::MachineSnapshot msnap = machine_->snapshot();
    update_heating(msnap);
    const core::ScaleSnapshot bsnap = bench_snapshot();
    const core::ScaleFeatures bfeat = bench_features();
    update_home(home_, msnap, battery_state_, clock_->now(),
                clock_->use_24h(), display_->use_fahrenheit(), scale_->snapshot(),
                scale_->features(), scale_connect_enabled(), brew_->snapshot(),
                net_status(), heating_, bench_ != nullptr ? &bsnap : nullptr,
                bench_ != nullptr ? &bfeat : nullptr, bench_connect_enabled());
  }
  update_battery_runtime(battery_state_);

  build_settings_tab(settings, screen, display_->supports_brightness(),
                     sound_->available(), brew_->snapshot().paddle_hw,
                     brew_->snapshot().paddle_wiring_choice, backup_ != nullptr, settings_);
  if (settings_.backup_btn != nullptr)
    lv_obj_add_event_cb(settings_.backup_btn, on_backup_clicked, LV_EVENT_CLICKED, this);
  if (settings_.restore_btn != nullptr)
    lv_obj_add_event_cb(settings_.restore_btn, on_restore_clicked, LV_EVENT_CLICKED, this);
  if (settings_.storage_mount_btn != nullptr)
    lv_obj_add_event_cb(settings_.storage_mount_btn, on_storage_mount_clicked,
                        LV_EVENT_CLICKED, this);
  // lv_menu handles page navigation (root <-> Micra/Scale/Device) itself.
  // Micra connection:
  lv_obj_add_event_cb(settings_.scan_btn, on_scan_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.setup_btn, on_setup_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.connect_btn, on_connect_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.forget_btn, on_forget_clicked, LV_EVENT_CLICKED, this);
  // Scale connection + target:
  lv_obj_add_event_cb(settings_.scale_scan_btn, on_scale_scan_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.scale_connect_btn, on_scale_connect_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.scale_forget_btn, on_scale_forget_clicked, LV_EVENT_CLICKED, this);
  if (settings_.bench_connect_btn != nullptr)
    lv_obj_add_event_cb(settings_.bench_connect_btn, on_bench_connect_clicked, LV_EVENT_CLICKED, this);
  if (settings_.bench_forget_btn != nullptr)
    lv_obj_add_event_cb(settings_.bench_forget_btn, on_bench_forget_clicked, LV_EVENT_CLICKED, this);
  if (settings_.scale_swap_btn != nullptr)
    lv_obj_add_event_cb(settings_.scale_swap_btn, on_scale_swap_clicked, LV_EVENT_CLICKED, this);
  if (settings_.dev_slot_btn != nullptr) {
    settings_.dev_slot = 0;
    lv_obj_add_event_cb(settings_.dev_slot_btn, on_dev_slot_clicked, LV_EVENT_CLICKED, this);
  }
  if (settings_.bench_home_btn != nullptr) {
    const int style = display_ != nullptr ? display_->bench_home_style() : 0;
    lv_label_set_text(settings_.bench_home_value, kBenchHomeName[style == 1 ? 1 : 0]);
    lv_obj_add_event_cb(settings_.bench_home_btn, on_bench_home_clicked, LV_EVENT_CLICKED, this);
  }
  // "On the scale" group: the connect prompt toggles the PICKED slot's link;
  // the value buttons cycle their descriptor slot (one handler per fixed slot).
  if (settings_.scale_dev_connect_btn != nullptr)
    lv_obj_add_event_cb(settings_.scale_dev_connect_btn, on_dev_connect_clicked,
                        LV_EVENT_CLICKED, this);
  static constexpr lv_event_cb_t kDevSettingCbs[core::kMaxScaleSettings] = {
      on_scale_dev_setting0, on_scale_dev_setting1, on_scale_dev_setting2,
      on_scale_dev_setting3};
  for (int i = 0; i < core::kMaxScaleSettings; ++i) {
    if (settings_.scale_dev_btns[i] != nullptr)
      lv_obj_add_event_cb(settings_.scale_dev_btns[i], kDevSettingCbs[i],
                          LV_EVENT_CLICKED, this);
  }
  if (settings_.scale_drain_minus != nullptr) {
    lv_obj_add_event_cb(settings_.scale_drain_minus, on_drain_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.scale_drain_plus, on_drain_plus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.scale_cal_btn, on_cal_clicked, LV_EVENT_CLICKED, this);
  }
  lv_obj_add_event_cb(settings_.target_minus, on_target_minus, LV_EVENT_CLICKED, this);
  if (settings_.target_reset_btn != nullptr)
    lv_obj_add_event_cb(settings_.target_reset_btn, on_reset_learning_clicked, LV_EVENT_CLICKED, this);
  if (settings_.review_minus != nullptr) {
    lv_obj_add_event_cb(settings_.review_minus, on_review_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.review_plus, on_review_plus, LV_EVENT_CLICKED, this);
  }
  if (settings_.lead_minus != nullptr) {
    lv_obj_add_event_cb(settings_.lead_minus, on_lead_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.lead_plus, on_lead_plus, LV_EVENT_CLICKED, this);
  }
  if (settings_.smooth_btn != nullptr) {
    const int level = display_ != nullptr ? display_->flow_smooth() : 1;
    if (settings_.smooth_value != nullptr)
      lv_label_set_text(settings_.smooth_value, kSmoothName[level & 3]);
    ui::set_shot_smoothing(home_, level & 3);
    lv_obj_add_event_cb(settings_.smooth_btn, on_smooth_clicked, LV_EVENT_CLICKED, this);
  }
  if (settings_.sbatt_btn != nullptr) {
    int style = display_ != nullptr ? display_->scale_battery_style() : 0;
    if (style < 0 || style > 2) style = 0;
    lv_label_set_text(settings_.sbatt_value, kScaleBattName[style]);
    lv_obj_add_event_cb(settings_.sbatt_btn, on_sbatt_clicked, LV_EVENT_CLICKED, this);
  }
  if (settings_.xgrow_btn != nullptr) {
    int mode = display_ != nullptr ? display_->shot_window_growth() : 2;
    if (mode < 0 || mode > 2) mode = 2;
    if (settings_.xgrow_value != nullptr)
      lv_label_set_text(settings_.xgrow_value, kWindowGrowthName[mode]);
    ui::set_shot_window_growth(home_, mode);
    lv_obj_add_event_cb(settings_.xgrow_btn, on_xgrow_clicked, LV_EVENT_CLICKED, this);
  }
  lv_obj_add_event_cb(settings_.target_plus, on_target_plus, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.brew_minus, on_brew_minus, LV_EVENT_ALL, this);
  lv_obj_add_event_cb(settings_.brew_plus, on_brew_plus, LV_EVENT_ALL, this);
  lv_obj_add_event_cb(settings_.boiler_minus, on_boiler_minus, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.boiler_plus, on_boiler_plus, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.steam_switch, on_steam_switch, LV_EVENT_VALUE_CHANGED, this);
  if (settings_.brightness_minus != nullptr) {  // absent on boards that can't dim
    lv_obj_add_event_cb(settings_.brightness_minus, on_brightness_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.brightness_plus, on_brightness_plus, LV_EVENT_CLICKED, this);
  }
  if (settings_.dim_btn != nullptr)
    lv_obj_add_event_cb(settings_.dim_btn, on_dim_clicked, LV_EVENT_CLICKED, this);
  if (settings_.saver_btn != nullptr)
    lv_obj_add_event_cb(settings_.saver_btn, on_saver_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.hour_dd, on_hour_dd, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.minute_dd, on_minute_dd, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.month_dd, on_month_dd, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.day_dd, on_day_dd, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.year_dd, on_year_dd, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.clock_mode_switch, on_clock_mode_switch,
                      LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.units_switch, on_units_switch, LV_EVENT_VALUE_CHANGED, this);
  if (settings_.dose_switch != nullptr) {
    lv_obj_add_event_cb(settings_.dose_switch, on_dose_switch, LV_EVENT_VALUE_CHANGED, this);
    if (settings_.dose_def_minus != nullptr) {
      lv_obj_add_event_cb(settings_.dose_def_switch, on_dose_def_switch, LV_EVENT_VALUE_CHANGED, this);
      lv_obj_add_event_cb(settings_.dose_def_minus, on_dose_def_minus, LV_EVENT_CLICKED, this);
      lv_obj_add_event_cb(settings_.dose_def_plus, on_dose_def_plus, LV_EVENT_CLICKED, this);
    }
    for (int i = 0; i < core::kMaxDoseContainers; ++i) {
      lv_obj_set_user_data(settings_.dose_capture_btn[i], reinterpret_cast<void*>(static_cast<intptr_t>(i)));
      lv_obj_set_user_data(settings_.dose_clear_btn[i], reinterpret_cast<void*>(static_cast<intptr_t>(i)));
      lv_obj_add_event_cb(settings_.dose_capture_btn[i], on_dose_capture_clicked, LV_EVENT_CLICKED, this);
      lv_obj_add_event_cb(settings_.dose_clear_btn[i], on_dose_clear_clicked, LV_EVENT_CLICKED, this);
    }
    sync_dose_settings_rows();
  }
  lv_obj_add_event_cb(settings_.drop_neg_flow_switch, on_drop_neg_flow_switch,
                      LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.scope_graph_switch, on_scope_graph_switch,
                      LV_EVENT_VALUE_CHANGED, this);
  if (settings_.clean_lock_btn != nullptr)
    lv_obj_add_event_cb(settings_.clean_lock_btn, on_clean_lock_clicked, LV_EVENT_CLICKED,
                        this);
  if (settings_.auto_connect_switch != nullptr) {
    if (provisioner_ != nullptr && provisioner_->auto_connect())
      lv_obj_add_state(settings_.auto_connect_switch, LV_STATE_CHECKED);
    lv_obj_add_event_cb(settings_.auto_connect_switch, on_auto_connect_switch,
                        LV_EVENT_VALUE_CHANGED, this);
  }
  if (settings_.wired_paddle_switch != nullptr) {  // paddle-capable boards only
    if (brew_ != nullptr && brew_->snapshot().wired_setting)
      lv_obj_add_state(settings_.wired_paddle_switch, LV_STATE_CHECKED);
    lv_obj_add_event_cb(settings_.wired_paddle_switch, on_wired_paddle_switch,
                        LV_EVENT_VALUE_CHANGED, this);
  }
  if (settings_.paddle_wiring_btn != nullptr) {  // P4 boards with both pin sets
    lv_label_set_text(settings_.paddle_wiring_value,
                      paddle_wiring_label(brew_->snapshot().paddle_wiring));
    lv_obj_add_event_cb(settings_.paddle_wiring_btn, on_paddle_wiring_clicked,
                        LV_EVENT_CLICKED, this);
  }
  if (settings_.flush_btn != nullptr) {  // paddle-capable boards only
    set_flush_label(settings_, brew_ != nullptr ? brew_->snapshot().flush_s : 0);
    lv_obj_add_event_cb(settings_.flush_btn, on_flush_clicked, LV_EVENT_CLICKED, this);
  }
  if (settings_.flush_delay_btn != nullptr) {
    set_flush_delay_label(settings_, brew_ != nullptr ? brew_->snapshot().flush_delay_s : core::kFlushDelayDefaultS);
    lv_obj_add_event_cb(settings_.flush_delay_btn, on_flush_delay_clicked,
                        LV_EVENT_CLICKED, this);
  }
  if (settings_.backflush_btn != nullptr)  // paddle-capable boards only
    lv_obj_add_event_cb(settings_.backflush_btn, on_backflush_open, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.perf_overlay_switch, on_perf_overlay_switch,
                      LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.detailed_log_switch, on_detailed_log_switch,
                      LV_EVENT_VALUE_CHANGED, this);
  if (settings_.click_sound_switch != nullptr) {
    if (click_sound_on_) lv_obj_add_state(settings_.click_sound_switch, LV_STATE_CHECKED);
    lv_obj_add_event_cb(settings_.click_sound_switch, on_click_sound_switch,
                        LV_EVENT_VALUE_CHANGED, this);
  }
  if (settings_.chime_mel_btn != nullptr) {  // audio boards only
    set_chime_mel_label(settings_, ready_chime_mel_);
    lv_obj_add_event_cb(settings_.chime_mel_btn, on_chime_mel_clicked,
                        LV_EVENT_CLICKED, this);
  }
  if (settings_.paddle_reminder_btn != nullptr) {  // paddle boards only
    set_paddle_reminder_label(settings_, paddle_reminder_mode_, sound_->available());
    lv_obj_add_event_cb(settings_.paddle_reminder_btn, on_paddle_reminder_clicked,
                        LV_EVENT_CLICKED, this);
  }
  if (settings_.chime_vol_slider != nullptr) {  // audio boards only
    lv_slider_set_value(settings_.chime_vol_slider, ready_chime_vol_, LV_ANIM_OFF);
    set_chime_vol_label(settings_, ready_chime_vol_);
    lv_obj_add_event_cb(settings_.chime_vol_minus, on_chime_vol_minus,
                        LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.chime_vol_plus, on_chime_vol_plus,
                        LV_EVENT_CLICKED, this);
    // VALUE_CHANGED tracks the drag; RELEASED is what auditions the result.
    lv_obj_add_event_cb(settings_.chime_vol_slider, on_chime_vol_slider,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.chime_vol_slider, on_chime_vol_slider,
                        LV_EVENT_RELEASED, this);
  }
  if (settings_.theme_btn != nullptr)
    lv_obj_add_event_cb(settings_.theme_btn, on_theme_clicked, LV_EVENT_CLICKED, this);
  // WiFi (Device section):
  lv_obj_add_event_cb(settings_.wifi_switch, on_wifi_switch, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.wifi_setup_btn, on_wifi_setup_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.wifi_forget_btn, on_wifi_forget_clicked, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(settings_.tz_dropdown, on_tz_dropdown, LV_EVENT_VALUE_CHANGED, this);
  lv_obj_add_event_cb(settings_.ntp_switch, on_ntp_switch, LV_EVENT_VALUE_CHANGED, this);
  if (settings_.update_check_btn != nullptr)
    lv_obj_add_event_cb(settings_.update_check_btn, on_update_check_clicked,
                        LV_EVENT_CLICKED, this);
  if (settings_.beta_switch != nullptr)
    lv_obj_add_event_cb(settings_.beta_switch, on_beta_switch,
                        LV_EVENT_VALUE_CHANGED, this);
  // Micra > Schedule: the working copy is read from the port once; a rebuild
  // keeps it (and the engine's latches — set_config is a no-op on an
  // unchanged config).
  schedule_ = &schedule;
  dose_settings_ = dose;
  if (dose_settings_ != nullptr) {
    const core::DoseConfig dc = dose_settings_->config();
    dose_enabled_ = dc.enabled;
    dose_.set_containers(dc.containers, core::kMaxDoseContainers);
    dose_.set_default_dose(dc.default_dose);
    sync_dose_settings_rows();  // the rows were wired before the port was known
  }
  if (!schedule_loaded_) {
    schedule_cfg_ = schedule_->config();
    schedule_loaded_ = true;
  }
  schedule_engine_.set_config(schedule_cfg_, schedule_inputs(machine_->snapshot()));
  {
    const bool h24 = clock_ != nullptr && clock_->use_24h();
    fill_hour_dd(settings_.sched_on_hour_dd, h24);
    fill_hour_dd(settings_.sched_off_hour_dd, h24);
    fill_minute5_dd(settings_.sched_on_min_dd);
    fill_minute5_dd(settings_.sched_off_min_dd);
    lv_obj_add_event_cb(settings_.sched_enable_switch, on_sched_enable_switch,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_same_switch, on_sched_same_switch,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_day_enable_switch, on_sched_day_enable_switch,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_warm_switch, on_sched_warm_switch,
                        LV_EVENT_VALUE_CHANGED, this);
    static constexpr lv_event_cb_t kDayChipCbs[7] = {
        on_sched_day_chip<0>, on_sched_day_chip<1>, on_sched_day_chip<2>,
        on_sched_day_chip<3>, on_sched_day_chip<4>, on_sched_day_chip<5>,
        on_sched_day_chip<6>};
    for (int d = 0; d < 7; ++d)
      lv_obj_add_event_cb(settings_.sched_day_chips[d], kDayChipCbs[d], LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.sched_on_hour_dd, on_sched_on_hour_dd,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_on_min_dd, on_sched_on_min_dd,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_off_hour_dd, on_sched_off_hour_dd,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_off_min_dd, on_sched_off_min_dd,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_slider, on_sched_slider, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_slider, on_sched_slider, LV_EVENT_RELEASED, this);
    lv_obj_add_event_cb(settings_.sched_warm_minus, on_sched_warm_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.sched_standby_switch, on_sched_standby_switch,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_standby_minus, on_sched_standby_minus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.sched_standby_plus, on_sched_standby_plus, LV_EVENT_CLICKED, this);
    if (display_ != nullptr && display_->show_standby_timer())
      lv_obj_add_state(settings_.sched_timer_switch, LV_STATE_CHECKED);
    lv_obj_add_event_cb(settings_.sched_timer_switch, on_sched_timer_switch,
                        LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(settings_.sched_warm_plus, on_sched_warm_plus, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(settings_.sched_copy_btn, on_sched_copy_clicked, LV_EVENT_CLICKED, this);
    set_schedule_axis_labels(h24);
    schedule_gate_ = -1;  // fresh widgets: restyle on the first refresh
    sync_schedule_controls();
  }
  lv_obj_add_event_cb(settings_.menu, on_menu_page_changed, LV_EVENT_VALUE_CHANGED, this);

  build_stats_tab(stats, screen, stats_);
  for (int i = 0; i < kStatsCount; ++i) {
    lv_obj_add_event_cb(stats_.seg[i], on_stats_segment, LV_EVENT_CLICKED, this);
  }
  lv_obj_add_event_cb(stats_.zoom_in, on_zoom_in, LV_EVENT_CLICKED, this);
  lv_obj_add_event_cb(stats_.zoom_out, on_zoom_out, LV_EVENT_CLICKED, this);
  // (History month-filter buttons are created dynamically in
  // update_history_view and wired there.)
  for (lv_obj_t* c : stats_.hist_metric_cards) {
    if (c != nullptr)
      lv_obj_add_event_cb(c, on_hist_metric_card, LV_EVENT_CLICKED, this);
  }
  if (stats_.info_log_btn != nullptr)
    lv_obj_add_event_cb(stats_.info_log_btn, on_info_log_row, LV_EVENT_CLICKED, this);
  if (stats_.update_btn != nullptr) {
    if (updates_ != nullptr)
      lv_obj_add_event_cb(stats_.update_btn, on_manual_check_clicked,
                          LV_EVENT_CLICKED, this);
    else
      lv_obj_add_flag(stats_.update_btn, LV_OBJ_FLAG_HIDDEN);
  }

  if (brew_ != nullptr) {
    const core::BrewSnapshot b = brew_->snapshot();
    settings_.target_g = b.target_weight_g;
    settings_.review_hold_s = b.review_hold_s;
    settings_.detect_lead_in_s = b.detect_lead_in_s;
  }
  sync_learned_drip();
  update_settings_view();
  update_temp_panels(machine_->snapshot());

  settings_.brightness = display_->brightness();
  set_brightness_label(settings_);
  settings_.screen_timeout_min = display_->screen_timeout_min();
  set_dim_label(settings_);
  settings_.screensaver_style = display_->screensaver_style();
  sync_saver_row(settings_);
  // Idle-dim poll. Created once (build() reruns on theme rebuilds; the timer
  // isn't part of the widget tree, so it survives them).
  if (screensaver_timer_ == nullptr)
    screensaver_timer_ = lv_timer_create(on_screensaver_timer, 250, this);
  settings_.clock_24h = clock_->use_24h();
  if (settings_.clock_24h) lv_obj_add_state(settings_.clock_mode_switch, LV_STATE_CHECKED);
  if (display_->use_fahrenheit()) lv_obj_add_state(settings_.units_switch, LV_STATE_CHECKED);
  const bool drop_neg = display_->drop_negative_flow();
  if (drop_neg) lv_obj_add_state(settings_.drop_neg_flow_switch, LV_STATE_CHECKED);
  home_.flow_drop_negative = drop_neg;
  const bool scope = display_->scope_graph();
  if (scope) lv_obj_add_state(settings_.scope_graph_switch, LV_STATE_CHECKED);
  home_.flow_scope_mode = scope;
  const bool perf = display_->perf_overlay();
  if (perf) lv_obj_add_state(settings_.perf_overlay_switch, LV_STATE_CHECKED);
  if (display_->detailed_log()) lv_obj_add_state(settings_.detailed_log_switch, LV_STATE_CHECKED);
  apply_perf_overlay(perf);  // match the saved preference (LVGL auto-shows it at init)
  if (network_ != nullptr) {
    if (network_->enabled()) lv_obj_add_state(settings_.wifi_switch, LV_STATE_CHECKED);
    if (network_->ntp_enabled()) lv_obj_add_state(settings_.ntp_switch, LV_STATE_CHECKED);
    if (updates_ != nullptr) {
      static const char* kCadence[] = {"Off", "On boot", "Daily", "Hourly"};
      const int m = updates_->check_cadence();
      lv_label_set_text(settings_.update_check_value,
                        kCadence[(m >= 0 && m <= 3) ? m : 1]);
      if (updates_->beta_channel())
        lv_obj_add_state(settings_.beta_switch, LV_STATE_CHECKED);
      sync_beta_row();
    } else {
      lv_obj_add_flag(settings_.update_check_row, LV_OBJ_FLAG_HIDDEN);
      if (settings_.beta_row != nullptr)
        lv_obj_add_flag(settings_.beta_row, LV_OBJ_FLAG_HIDDEN);
    }
    // Select the dropdown row whose POSIX string matches the saved timezone.
    const char* tz = network_->timezone();
    for (int i = 0; i < ui::kTimezoneCount; ++i) {
      if (std::strcmp(tz, ui::kTimezones[i].posix) == 0) {
        lv_dropdown_set_selected(settings_.tz_dropdown, i);
        break;
      }
    }
  }
  ui::apply_flow_xaxis_labels(home_);  // initial x-axis label set (no plot reset)
  seed_time_controls();

  settings_.theme_index = ui::theme::active_index();
  set_theme_label(settings_);
}

void App::update_heating(const core::MachineSnapshot& state) {
  heating_ = core::derive_heating(state, heating_);
  ui::set_heating_pulse(home_, heating_);  // idempotent; re-arms after rebuild
  // Fed on every refresh whether or not the chime is enabled, so the latch
  // always reflects the machine rather than the setting: enabling it on an
  // already-warm machine stays silent instead of firing a warm-up that
  // finished an hour ago.
  const bool ready = ready_chime_.update(state, heating_);
  if (ready && ready_chime_vol_ > 0 && ready_chime_mel_ > 0 && sound_ != nullptr)
    sound_->play(core::ready_melody_playback(melody_variant(ready_chime_mel_),
                                             ready_chime_vol_));
}

void App::refresh() {
  check_umbra_pair_pending();
  poll_battery_calibration();
  if (machine_ != nullptr) {
    const core::MachineSnapshot snap = machine_->snapshot();
    if (battery_ != nullptr) {
      battery_state_ = battery_->battery();
      update_heating(snap);
      const core::ScaleSnapshot bsnap = bench_snapshot();
      const core::ScaleFeatures bfeat = bench_features();
      dose_tick(snap);  // before update_home: a block going dormant gets its name back now
      update_home(home_, snap, battery_state_, clock_->now(), clock_->use_24h(),
                  display_->use_fahrenheit(), scale_->snapshot(), scale_->features(),
                  scale_connect_enabled(), brew_->snapshot(), net_status(), heating_,
                  bench_ != nullptr ? &bsnap : nullptr, bench_ != nullptr ? &bfeat : nullptr,
                  bench_connect_enabled());
      refit_bench_outline();  // the weight text update_home just wrote may have resized
      update_battery_runtime(battery_state_);

      // Critically-low pack (on battery, sustained) -> hand off to deep sleep.
      if (batt_low_handler_ && battery_state_.present &&
          battery_state_.volts > 0.0f && battery_state_.volts <= batt_cutoff_volts_) {
        if (++batt_low_count_ >= 6) {  // ~3 s at the 500 ms refresh -> not a transient sag
          batt_low_count_ = 0;
          batt_low_handler_();
        }
      } else {
        batt_low_count_ = 0;
      }
    }
    update_temp_panels(snap);
    schedule_tick(snap);
    paddle_reminder_tick();
    // The MICRA card's countdown: only while auto-standby is really counting
    // (armed, connected, on, nothing in flight — a shot, review or cleaning
    // restarts the count when it ends, so the number would run to "<1 min"
    // and jump back) and the user asked to see it.
    {
      int remaining_s = -1;
      const core::BrewSnapshot cbs = brew_ != nullptr ? brew_->snapshot() : core::BrewSnapshot{};
      const bool in_use = cbs.phase != core::ShotPhase::kIdle || cbs.cleaning || cbs.brewing;
      if (display_ != nullptr && display_->show_standby_timer() && !in_use &&
          schedule_engine_.auto_standby_armed() && snap.link == core::Link::Connected &&
          snap.power == core::Power::On) {
        remaining_s = static_cast<int>(schedule_engine_.auto_standby_remaining_ms(lv_tick_get()) / 1000u);
      }
      ui::set_micra_standby_timer(home_, remaining_s);
      // The learned drip moves at a shot's settle: keep the Target row's
      // readout honest without a hook into the controller.
      sync_learned_drip();
    }

    // Fresh unit (nothing configured, not opted out) -> the welcome, on the
    // first refresh of every boot (build() is too early for a modal).
    if (!welcome_checked_) {
      welcome_checked_ = true;
      // "Fresh" = no Micra paired: the one step every unit needs. WiFi or a
      // scale alone don't end it, since the screen lists all three.
      const bool fresh = snap.link == core::Link::Unconfigured && provisioner_ != nullptr &&
                         !provisioner_->welcome_seen();
      if (fresh && modal_ == nullptr) open_welcome_modal();
    }

    // Machine seen in configuration/pairing mode (e.g. left there after setting up
    // a token): it can't be used until restarted. Nudge the user once per event
    // instead of silently looping on "Disconnected".
    if (snap.config_mode_seq != config_mode_seen_) {
      config_mode_seen_ = snap.config_mode_seq;
      show_toast("Machine is in pairing mode. Restart it (power off/on) to connect.");
    }

    // WiFi token portal: close it once the token verifies (Connected). A bad
    // token leaves the link in NeedsToken with the portal still up, so the user
    // can paste a corrected token and resubmit; the AP's safety timeout covers a
    // walk-away (we close the modal if the portal ends on its own).
    if (wifi_setup_shown_) {
      if (snap.link == core::Link::Connected) {
        if (provisioner_ != nullptr) provisioner_->stop_token_setup();
        close_modal();
        if (tabview_ != nullptr) lv_tabview_set_active(tabview_, 0, LV_ANIM_ON);  // Home
      } else if (provisioner_ != nullptr && !provisioner_->token_setup_active()) {
        close_modal();  // portal ended on its own (safety timeout)
      }
    }

    // WiFi credential portal: once the station connects with the entered network,
    // close the instructions modal and return to Home. A failed attempt reopens
    // the AP (Network handles that), so the modal stays up for a retry.
    if (wifi_portal_shown_ && network_ != nullptr &&
        network_->status() == core::NetState::Connected) {
      wifi_portal_shown_ = false;
      close_modal();
      if (tabview_ != nullptr) lv_tabview_set_active(tabview_, 0, LV_ANIM_ON);  // Home
    }
  }
  update_settings_view();
  if (tabview_ != nullptr && lv_tabview_get_tab_active(tabview_) == 2) {
    update_stats_view();  // only while the Stats tab is showing
  }
  update_result_poll();  // surface a finished update check (notice / "up to date")
  backup_result_poll();  // ...and a finished settings backup/restore
}

// A press updates the local value AND writes it to the machine right away (the
// link coalesces rapid writes via an atomic, so this isn't BLE spam). "dirty" is
// held until the machine confirms the new value (update_temp_panels) so the
// displayed set-point doesn't flicker back during the write round-trip.
void App::brew_adjust(int dir, bool half) {
  float v = settings_.brew_target;
  if (half) {  // long-press: snap to the next 0.5 grid point in the direction
    v = (dir > 0) ? std::ceil((v + 0.01f) / 0.5f) * 0.5f
                  : std::floor((v - 0.01f) / 0.5f) * 0.5f;
  } else {
    v += dir * 0.1f;
  }
  settings_.brew_target = clampf(v, core::kBrewTargetMinC, core::kBrewTargetMaxC);
  settings_.brew_dirty = true;
  set_brew_label(settings_, true, display_->use_fahrenheit());
  set_temp_controls_enabled(settings_, true);  // re-grey at the new extreme
  sync_home_setpoints(true);
  if (machine_ != nullptr) machine_->set_brew_target(settings_.brew_target);
}

void App::boiler_adjust(int dir) {
  int lvl = settings_.boiler_level + dir;
  lvl = lvl < 0 ? 0 : (lvl > 2 ? 2 : lvl);
  settings_.boiler_level = lvl;
  settings_.boiler_dirty = true;
  set_boiler_label(settings_, true, display_->use_fahrenheit());
  set_temp_controls_enabled(settings_, true);  // re-grey at level 1/3
  sync_home_setpoints(true);
  if (machine_ != nullptr) machine_->set_steam_target(core::kSteamLevelsC[lvl]);
}

void App::steam_set_enabled(bool on) {
  settings_.steam_enabled = on;
  settings_.steam_enable_dirty = true;  // hold until the machine confirms
  set_boiler_label(settings_, true, display_->use_fahrenheit());    // reflect Off / level
  set_temp_controls_enabled(settings_, true);
  sync_home_setpoints(true);
  if (machine_ != nullptr) machine_->set_steam_enabled(on);  // immediate (single toggle)
}

// Mirror the editable set-points onto the Home tab's inline steppers (large
// screens; no-op on compact, where Home has no steppers and update_home owns the
// labels). Same dirty-aware source as the Settings labels, so an edit shows on
// both tabs and the deferred commit still applies on tab exit.
void App::sync_home_setpoints(bool connected) {
  if (home_.brew_minus == nullptr) return;  // compact: no Home steppers
  const bool steam = settings_.steam_enabled;

  const bool f = display_->use_fahrenheit();
  // The large scale-aware panels sit the set point between [-]/[+], so they drop
  // the unit ("93.0°") to fit; the no-scale layout has room for "93.0 °C".
  const bool panel = home_.micra_status_label != nullptr;
  char b[16];
  if (!connected) {
    ui::set_text(home_.brew_set, "--");
  } else if (panel) {
    std::snprintf(b, sizeof(b), "%.1f°", ui::temp_disp(settings_.brew_target, f));
    ui::set_text(home_.brew_set, b);
  } else {
    std::snprintf(b, sizeof(b), "%.1f %s", ui::temp_disp(settings_.brew_target, f),
                  ui::temp_unit(f));
    ui::set_text(home_.brew_set, b);
  }
  if (!connected) {
    ui::set_text(home_.boiler_set, "--");
  } else if (!steam) {
    ui::set_text(home_.boiler_set, "Off");
  } else {
    std::snprintf(b, sizeof(b), panel ? "%.0f°" : "%.0f %s",
                  ui::temp_disp(core::kSteamLevelsC[settings_.boiler_level], f),
                  ui::temp_unit(f));
    ui::set_text(home_.boiler_set, b);
  }

  set_clickable(home_.brew_minus, connected && brew_can_dec(settings_));
  set_clickable(home_.brew_plus, connected && brew_can_inc(settings_));
  set_clickable(home_.boiler_minus, connected && steam && boiler_can_dec(settings_));
  set_clickable(home_.boiler_plus, connected && steam && boiler_can_inc(settings_));
}

void App::brightness_adjust(int dir) {
  int b = settings_.brightness + dir * 10;
  if (b < 10) b = 10;  // never fully dark (can't see to turn it back up)
  if (b > 100) b = 100;
  settings_.brightness = b;
  set_brightness_label(settings_);
  if (display_ != nullptr) display_->set_brightness(b);  // live + persisted
}

void App::seed_time_controls() {
  if (clock_ == nullptr || settings_.hour_dd == nullptr) return;
  const core::WallTime t = clock_->now();
  settings_.set_hour = t.valid ? t.hour : 12;
  settings_.set_minute = t.valid ? t.minute : 0;
  if (t.date_valid) {
    settings_.set_year = t.year;
    settings_.set_month = t.month;
    settings_.set_day = t.day;
  }  // else keep the SettingsWidgets seed defaults — a plausible starting point
  // Rebuild all option sets (hour labels follow 12/24h, day count the month;
  // the static ones are cheap) and select the current values. Programmatic
  // selection fires no VALUE_CHANGED, so nothing loops back into the clock.
  set_hour_dd_options(settings_);
  set_static_time_dd_options(settings_);
  set_day_dd_options(settings_,
                     days_in_month(settings_.set_year, settings_.set_month));
  lv_dropdown_set_selected(settings_.hour_dd, settings_.set_hour);
  lv_dropdown_set_selected(settings_.minute_dd, settings_.set_minute);
  lv_dropdown_set_selected(settings_.month_dd, settings_.set_month - 1);
  lv_dropdown_set_selected(settings_.day_dd, settings_.set_day - 1);
  lv_dropdown_set_selected(settings_.year_dd,
                           settings_.set_year - core::kClockBaseYear);
}

void App::on_settings_page_shown() {
  // Re-seed the Hour/Minute steppers from the live clock whenever the Time & date
  // page is opened, so they reflect the current time instead of the boot-time seed.
  if (settings_.menu == nullptr) return;
  lv_obj_t* cur = lv_menu_get_cur_main_page(settings_.menu);
  if (cur == settings_.device_time_page) {
    seed_time_controls();
  } else if (cur == settings_.micra_schedule_page) {
    sync_schedule_controls();
    // Once per session (or never again, if they said so): the cloud app's own
    // schedule would fight this one for the machine.
    if (!schedule_warned_ && schedule_ != nullptr && !schedule_->cloud_warning_dismissed())
      open_schedule_warning_modal();
  } else if (cur == settings_.micra_schedule_times_page) {
    sync_schedule_controls();
  }
}

void App::hour_select(int idx) {
  settings_.set_hour = idx;  // option index == hour in both clock formats
  if (clock_ != nullptr) clock_->set(settings_.set_hour, settings_.set_minute);
}

void App::minute_select(int idx) {
  settings_.set_minute = idx;
  if (clock_ != nullptr) clock_->set(settings_.set_hour, settings_.set_minute);
}

// Any date selection writes the full date (like the time dropdowns). Day
// re-clamps — and its option list resizes — whenever a month/year change
// shortens the month.
void App::apply_date_selection() {
  const int dim = days_in_month(settings_.set_year, settings_.set_month);
  if (settings_.set_day > dim) settings_.set_day = dim;
  set_day_dd_options(settings_, dim);
  if (settings_.day_dd != nullptr)
    lv_dropdown_set_selected(settings_.day_dd, settings_.set_day - 1);
  if (clock_ != nullptr)
    clock_->set_date(settings_.set_year, settings_.set_month, settings_.set_day);
}

void App::month_select(int idx) {
  settings_.set_month = idx + 1;
  apply_date_selection();
}

void App::day_select(int idx) {
  settings_.set_day = idx + 1;
  apply_date_selection();
}

void App::year_select(int idx) {
  settings_.set_year = core::kClockBaseYear + idx;
  apply_date_selection();
}

void App::set_clock_24h(bool on) {
  settings_.clock_24h = on;
  if (clock_ != nullptr) clock_->set_24h(on);
  set_hour_dd_options(settings_);  // relabel the hour options; index == hour
  if (settings_.hour_dd != nullptr)
    lv_dropdown_set_selected(settings_.hour_dd, settings_.set_hour);
  fill_hour_dd(settings_.sched_on_hour_dd, on);   // the schedule's pickers follow too
  fill_hour_dd(settings_.sched_off_hour_dd, on);
  set_schedule_axis_labels(on);
  sync_schedule_controls();
}

void App::set_use_fahrenheit(bool on) {
  if (display_ != nullptr) display_->set_use_fahrenheit(on);  // persist
  // Repaint temps now (Home, Settings, Stats) instead of waiting for the next tick.
  if (machine_ != nullptr) {
    const core::MachineSnapshot snap = machine_->snapshot();
    update_temp_panels(snap);
    const core::ScaleSnapshot bsnap = bench_snapshot();
    const core::ScaleFeatures bfeat = bench_features();
    update_home(home_, snap, battery_state_, clock_->now(), clock_->use_24h(), on,
                scale_->snapshot(), scale_->features(), scale_connect_enabled(),
                brew_->snapshot(), net_status(), heating_,
                bench_ != nullptr ? &bsnap : nullptr, bench_ != nullptr ? &bfeat : nullptr,
                bench_connect_enabled());
    update_stats_view();
  }
}

void App::set_drop_negative_flow(bool on) {
  if (display_ != nullptr) display_->set_drop_negative_flow(on);  // persist
  end_graph_pause("flow setting", /*repaint=*/false);
  ui::set_flow_drop_negative(home_, on);  // apply + clear the g/s ring
}

void App::set_scope_graph(bool on) {
  if (display_ != nullptr) display_->set_scope_graph(on);  // persist
  end_graph_pause("sweep style", /*repaint=*/false);
  ui::set_flow_scope_mode(home_, on);  // apply + reset the plot to the new style
}

void App::set_click_sound(bool on) {
  click_sound_on_ = on;
  if (display_ != nullptr) display_->set_click_sound(on);  // persist
}

void App::cycle_ready_melody() {
  const int count = core::ready_melody_count();
  // Off -> each melody -> Random -> Off.
  int next;
  if (ready_chime_mel_ == core::kReadyMelodyRandom) next = 0;
  else if (ready_chime_mel_ >= count) next = core::kReadyMelodyRandom;
  else next = ready_chime_mel_ + 1;
  ready_chime_mel_ = next;
  if (display_ != nullptr) display_->set_ready_chime_melody(next);  // persist
  set_chime_mel_label(settings_, next);
  // Audition the WHOLE tune — one note says nothing about a melody. The
  // priority rides one above the real chime's so each tap INTERRUPTS the
  // previous audition (equal priority would be dropped, and a long melody
  // would swallow every tap made while it rings). A muted volume setting
  // still auditions at 50% so the choice is audible; the real chime stays
  // governed by both settings.
  if (next > 0 && sound_ != nullptr) {
    core::Playback p = core::ready_melody_playback(
        melody_variant(next), ready_chime_vol_ > 0 ? ready_chime_vol_ : 50);
    ++p.priority;
    sound_->play(p);
  }
}

// Chime volume. The scale here is a plain linear 0-100 (0 = Off); the audio
// layer maps it onto a dB curve so equal steps sound like equal steps (see
// kChimeRangeDb in sound.cpp). `audition` is false while a slider drag is in
// flight — dragging would otherwise fire a note per pixel.
void App::set_ready_chime_vol(int percent, bool audition) {
  const int v = percent < 0 ? 0 : percent > 100 ? 100 : percent;
  const bool changed = v != ready_chime_vol_;
  ready_chime_vol_ = v;
  set_chime_vol_label(settings_, v);
  if (settings_.chime_vol_slider != nullptr &&
      lv_slider_get_value(settings_.chime_vol_slider) != v) {
    lv_slider_set_value(settings_.chime_vol_slider, v, LV_ANIM_OFF);
  }
  if (!changed && !audition) return;
  if (display_ != nullptr) display_->set_ready_chime_volume(v);  // persist
  // Audition the level you just landed on — one note, so nudging stays quick.
  // Play the SELECTED melody's note (Blue's when the melody is Off, so the
  // level is still audible while choosing). Priority bumped like the melody
  // audition so it cuts through a still-ringing melody preview.
  if (audition && v > 0 && sound_ != nullptr) {
    core::Playback p = core::ready_melody_sample(
        ready_chime_mel_ > 0 ? melody_variant(ready_chime_mel_) : 0, v);
    ++p.priority;
    sound_->play(p);
  }
}

void App::ready_chime_vol_adjust(int dir) {
  set_ready_chime_vol(ready_chime_vol_ + dir * kChimeVolStep, /*audition=*/true);
}

void App::set_detailed_log(bool on) {
  if (display_ != nullptr) display_->set_detailed_log(on);  // persist
  core::set_log_detail(on);  // what gets written changes now; the ring's size at the next boot
  core::logf("log: detailed %s (ring resizes at the next restart)\n", on ? "on" : "off");
}

void App::set_perf_overlay(bool on) {
  if (display_ != nullptr) display_->set_perf_overlay(on);  // persist
  apply_perf_overlay(on);  // show/hide the LVGL sysmon label now
}

void App::theme_select(int idx) {
  const int n = ui::theme::count();
  if (idx < 0) idx = settings_.theme_index + 1;  // tap cycles to the next scheme
  settings_.theme_index = (idx % n + n) % n;
  set_theme_label(settings_);  // instant name feedback before the recolor
  // Defer the recolor: rebuilding the screen here would delete the button that's
  // mid-click. lv_async_call runs it after this handler returns.
  if (!theme_rebuild_pending_) {
    theme_rebuild_pending_ = true;
    lv_async_call(theme_rebuild_cb, this);
  }
}

void App::apply_pending_theme() {
  theme_rebuild_pending_ = false;
  if (display_ != nullptr) display_->set_theme(settings_.theme_index);  // persist
  rebuild();
}

void App::apply_layout_rebuild() {
  layout_rebuild_pending_ = false;
  rebuild();
}

void App::request_layout_rebuild(int section) {
  rebuild_section_ = section;
  if (!layout_rebuild_pending_) {
    layout_rebuild_pending_ = true;
    lv_async_call(layout_rebuild_cb, this);  // safe to rebuild after this handler
  }
}

void App::rebuild() {
  if (machine_ == nullptr) return;  // never built yet
  const int section = rebuild_section_;
  rebuild_section_ = kSectionDeviceDisplay;  // default (the theme button's page)
  // Preserve the section page's scroll position so a rebuild (theme cycling)
  // doesn't bounce the user back to the top each tap.
  int32_t scroll_y = 0;
  if (lv_obj_t* old_page = settings_section_page(settings_, section))
    scroll_y = lv_obj_get_scroll_y(old_page);

  // Pass updates_ back in. build()'s `updates` parameter is defaulted, and
  // omitting it here set updates_ = nullptr on EVERY layout rebuild -- which
  // hid the Info page's "Check for updates" button AND the Settings cadence
  // row, and made manual checks silently no-op, for the rest of the session.
  // Rebuilds fire on theme changes and on scale connect/disconnect, so it
  // looked sporadic. (Automatic checks were unaffected: main.cpp drives those
  // through g_update_check directly, not through the App.)
  build(*machine_, *provisioner_, *battery_, *display_, *clock_, *history_, *scale_,
        bench_, *scale_provisioner_, *brew_, *network_, *sound_, *shots_, screen_, updates_,
        backup_, *schedule_, dose_settings_);
  show_tab(1);                       // back to Settings...
  select_settings_section(section);  // ...on the section that triggered the rebuild

  if (lv_obj_t* new_page = settings_section_page(settings_, section)) {
    lv_obj_update_layout(new_page);  // compute the scroll range first
    lv_obj_scroll_to_y(new_page, scroll_y, LV_ANIM_OFF);
  }
}

void App::scroll_settings_section(int section, int y) {
  if (lv_obj_t* page = settings_section_page(settings_, section)) {
    lv_obj_update_layout(page);
    lv_obj_scroll_to_y(page, y, LV_ANIM_OFF);
  }
}

void App::commit_temp_edits() {
  // Edits are written on each press now; this is just a safety re-assert of the
  // latest value when leaving a screen. We do NOT clear dirty here — that happens
  // on machine confirmation (update_temp_panels), so the value can't revert.
  if (machine_ == nullptr) return;
  if (settings_.brew_dirty) machine_->set_brew_target(settings_.brew_target);
  if (settings_.boiler_dirty)
    machine_->set_steam_target(core::kSteamLevelsC[settings_.boiler_level]);
}

void App::update_temp_panels(const core::MachineSnapshot& s) {
  const bool connected = s.link == core::Link::Connected;
  if (connected) {
    // Track the machine's polled values whenever we're not mid-edit, so an
    // app-side change flows in as the new value/starting point (and the early-
    // connect race where the first read hasn't populated temps self-corrects).
    if (!settings_.steam_enable_dirty) {
      settings_.steam_enabled = s.steam_enabled;
    } else if (s.steam_enabled == settings_.steam_enabled) {
      settings_.steam_enable_dirty = false;  // machine confirmed the toggle
    }
    if (settings_.steam_enabled) lv_obj_add_state(settings_.steam_switch, LV_STATE_CHECKED);
    else lv_obj_remove_state(settings_.steam_switch, LV_STATE_CHECKED);

    // Track the machine's value unless we have an unconfirmed local edit; clear
    // the edit once the machine reports it back (then resume tracking).
    if (!settings_.brew_dirty) {
      settings_.brew_target = s.brew_target_c;
    } else if (std::fabs(s.brew_target_c - settings_.brew_target) < 0.05f) {
      settings_.brew_dirty = false;
    }
    set_brew_label(settings_, true, display_->use_fahrenheit());

    if (!settings_.boiler_dirty) {
      settings_.boiler_level = nearest_steam_level(s.boiler_target_c);
    } else if (nearest_steam_level(s.boiler_target_c) == settings_.boiler_level) {
      settings_.boiler_dirty = false;
    }
    set_boiler_label(settings_, true, display_->use_fahrenheit());  // reflects level + steam on/off
    set_temp_controls_enabled(settings_, true);
    sync_home_setpoints(true);
  } else {
    settings_.brew_dirty = false;
    settings_.boiler_dirty = false;
    settings_.steam_enable_dirty = false;
    set_brew_label(settings_, false, display_->use_fahrenheit());
    set_boiler_label(settings_, false, display_->use_fahrenheit());
    set_temp_controls_enabled(settings_, false);
    sync_home_setpoints(false);
  }
}

void App::show_tab(int index) {
  if (tabview_ != nullptr) lv_tabview_set_active(tabview_, index, LV_ANIM_OFF);
}

void App::toggle_power() {
  if (machine_ == nullptr) return;
  const core::Link link = machine_->snapshot().link;
  // Setup incomplete -> the Power button reads "Set up" (see home_tab.cpp) and
  // is the shortcut into finishing it, rather than a dead greyed-out "Connect".
  // Both states land in the same place: Unconfigured has no machine chosen yet,
  // NeedsToken has one but never completed pairing.
  if (link == core::Link::Unconfigured || link == core::Link::NeedsToken) {
    show_tab(1);  // Settings
    select_settings_section(kSectionMicraBt);
    return;
  }
  if (link == core::Link::Connected) {
    send_power(machine_->snapshot().power != core::Power::On);
    refresh();
    return;
  }
  // Repurposed "Offline" button: when configured but disconnected, a tap starts the
  // BLE connection (mirrors the Settings Connect button). Other states show the
  // button disabled, so this is a defensive no-op for them.
  if (link == core::Link::Disconnected && provisioner_ != nullptr) {
    provisioner_->set_connect_enabled(true);
    refresh();  // reflect Connecting on Home + the Settings Connect/Disconnect button
  }
}

void App::tare_scale() {
  // Refused mid-shot (not in a wired Manual one, see tare_allowed): covers the
  // tap that lands between a shot starting and the next refresh visibly
  // disabling the button.
  if (brew_ != nullptr && !core::tare_allowed(brew_->snapshot())) return;
  if (scale_ != nullptr) scale_->tare();
}

// The bench scale has no shot role, so neither of these is refused mid-shot.
void App::tare_bench() {
  if (bench_ != nullptr) bench_->tare();
  dose_.on_tare();  // zero is the dose base from now, whatever the scale settles at
}

void App::toggle_bench_connection() {
  if (scale_provisioner_ == nullptr || !bench_saved()) return;
  scale_provisioner_->set_connect_enabled(core::ScaleSlot::kBench,
                                          !bench_connect_enabled());
  update_scale_view();
}

void App::show_bench_side(bool bench) {
  end_graph_pause("scale side");  // the switch repaints from the live rings
  // The shot plot owns the graph from a shot's start through its review:
  // the BENCH side waits (update_home greys its pill meanwhile).
  if (bench && brew_ != nullptr && brew_->snapshot().phase != core::ShotPhase::kIdle) return;
  ui::show_bench_side(home_, bench);
  if (bench) refit_bench_outline();  // a card fitted while hidden was fitted to no layout
}

// The panel column's Record outline is fitted over the caption + value
// labels (set_bench_dose); an idempotent refit after anything that moves
// them — a new weight text, the card being shown.
void App::refit_bench_outline() {
  if (home_.bench_dose_state == 0 || home_.bench_dose_on_caption) return;
  ui::set_bench_dose(home_, home_.bench_dose_state,
                     home_.bench_dose_state == 2 ? dose_.pending() : dose_.candidate_dose());
}

// Scale > Device settings addresses the picked slot (the espresso scale
// unless the picker says Bench).
core::IScale* App::dev_scale() const {
  return settings_.dev_slot == 1 && bench_ != nullptr ? bench_ : scale_;
}

void App::adjust_battery_drain(int delta) {
  core::IScale* sc = dev_scale();
  if (sc == nullptr) return;
  const core::ScaleBatteryInfo bi = sc->battery_info();
  if (!bi.supported || bi.sleep_off) return;
  int rate = bi.rate_pct_per_day + delta;
  if (rate < core::kScaleDrainMinPctPerDay) rate = core::kScaleDrainMinPctPerDay;
  if (rate > core::kScaleDrainMaxPctPerDay) rate = core::kScaleDrainMaxPctPerDay;
  sc->set_battery_drain_rate(rate);
  update_scale_view();
}

void App::battery_calibration_tapped() {
  core::IScale* sc = dev_scale();
  if (sc == nullptr) return;
  const core::ScaleBatteryInfo bi = sc->battery_info();
  if (!bi.supported) return;
  if (bi.armed) {  // the button reads Cancel while a run is armed
    sc->set_battery_calibration(false);
    update_scale_view();
    return;
  }
  if (bi.sleep_off) return;
  // No run without a clock (WiFi up, time sync on, a real sync this boot): a
  // sleep with no clock is never stamped, so an armed run would wait in
  // silence, and its ending could not be timed either.
  if (!ntp_ready()) {
    lv_obj_t* card = open_modal(
        "Calibration needs the clock",
        "Apollo times the run with its clock, which is set over WiFi. Check "
        "WiFi and Time sync, wait for the time to appear, then start again.");
    modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_token_cancel, this);
    return;
  }
  // Nor from a nearly full pack: a recharge after running flat would read the
  // same as the start, like a stuck gauge, and the run would be lost.
  if (bi.level_pct > core::kCalibrationMaxStartPct) {
    char body[220];
    std::snprintf(body, sizeof(body),
                  "The scale reads %d%%. Started this full, a run could not tell "
                  "a recharge from a stuck reading. Use the scale until it reads "
                  "%d%% or lower, then start.",
                  bi.level_pct, core::kCalibrationMaxStartPct);
    lv_obj_t* card = open_modal("Too full to calibrate", body);
    modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_token_cancel, this);
    return;
  }
  lv_obj_t* card = open_modal(
      "Calibrate battery drain",
      "Use the scale as usual. Two days or more later, restart it (hold its "
      "button to turn it off and on) or charge it. Apollo measures the drain "
      "up to that restart and offers the result when the scale comes back. "
      "If it has already slept since its last restart, the run counts from "
      "that sleep.");
  lv_obj_t* row = modal_button_row(card);
  modal_button(row, "Start", ui::theme::accent(), on_cal_arm, this);
  modal_button(row, "Cancel", ui::theme::rail(), on_token_cancel, this);
}

void App::arm_battery_calibration() {
  core::IScale* sc = dev_scale();
  if (sc != nullptr) sc->set_battery_calibration(true);
  close_modal();
  update_scale_view();
}

void App::poll_battery_calibration() {
  if (modal_ != nullptr) return;  // offered once nothing else is on screen
  for (core::IScale* sc : {scale_, bench_}) {
    if (sc == nullptr) continue;
    const int rate = sc->take_battery_calibration_result();
    if (rate == core::kCalibrationNone) continue;
    if (rate == core::kCalibrationShortAsk) {
      // Too little to measure yet, and the run is still on: the user chooses.
      // Leaving the card any other way keeps the run going.
      cal_scale_ = sc;
      const core::ScaleBatteryInfo bi = sc->battery_info();
      char span[24];
      if (bi.cal_hours < 1)
        std::snprintf(span, sizeof(span), "under an hour");
      else if (bi.cal_hours < 48)
        std::snprintf(span, sizeof(span), "%d hours", bi.cal_hours);
      else
        std::snprintf(span, sizeof(span), "%d.%d days", bi.cal_hours / 24,
                      (bi.cal_hours % 24) * 10 / 24);
      // The figure so far, the user's to take as it stands (0 = none yet).
      cal_result_ = core::calibration_rate_from(bi.cal_drop_pct, bi.cal_hours);
      char so_far[64] = "";
      if (cal_result_ > 0)
        std::snprintf(so_far, sizeof(so_far), ": about %d%% per day (the setting is %d%%)",
                      cal_result_, bi.rate_pct_per_day);
      char body[300];
      std::snprintf(body, sizeof(body),
                    "The scale has used %d%% in %s%s. A longer run is more "
                    "accurate: if you keep going, it finishes by itself at %d%% over %d "
                    "days. Start over begins a new run at the scale's next sleep.",
                    bi.cal_drop_pct, span, so_far, core::kCalibrationMinDropPct,
                    static_cast<int>(core::kCalibrationMinSpanS / 86400));
      lv_obj_t* card = open_modal("Calibration so far", body);
      lv_obj_t* row = modal_button_row(card);
      modal_button(row, "Keep going", ui::theme::accent(), on_cal_keep, this);
      if (cal_result_ > 0) modal_button(row, "Use it", ui::theme::rail(), on_cal_use, this);
      modal_button(row, "Start over", ui::theme::rail(), on_cal_restart, this);
      modal_button(row, "Cancel run", ui::theme::rail(), on_cal_stop, this);
      return;
    }
    if (rate == core::kCalibrationTooShort || rate == core::kCalibrationNoClock) {
      const bool no_clock = rate == core::kCalibrationNoClock;
      lv_obj_t* card = open_modal(
          "Calibration incomplete",
          no_clock
              ? "Apollo had no clock when the scale came back, so the run could "
                "not be timed. The clock is set over WiFi: check WiFi and Time "
                "sync, then start again."
              : "The scale was charged before there was anything to measure. "
                "Start again.");
      lv_obj_t* row = modal_button_row(card);
      // Nothing to choose between when the clock is the problem; otherwise the
      // next run is one tap away.
      if (!no_clock) {
        cal_scale_ = sc;
        modal_button(row, "Start over", ui::theme::accent(), on_cal_again, this);
      }
      modal_button(row, "OK", ui::theme::rail(), on_cal_keep, this);
      return;
    }
    cal_scale_ = sc;
    cal_result_ = rate;
    const core::ScaleBatteryInfo bi = sc->battery_info();
    char body[200];
    if (bi.cal_hours > 0)
      std::snprintf(body, sizeof(body),
                    "The scale used %d%% in %d.%d days: about %d%% per day. "
                    "The setting is %d%%.",
                    bi.cal_drop_pct, bi.cal_hours / 24, (bi.cal_hours % 24) * 10 / 24, rate,
                    bi.rate_pct_per_day);
    else
      std::snprintf(body, sizeof(body),
                    "The scale was recharged. It drained about %d%% per day; "
                    "the setting is %d%%.",
                    rate, bi.rate_pct_per_day);
    lv_obj_t* card = open_modal("Store measured drain?", body);
    lv_obj_t* row = modal_button_row(card);
    modal_button(row, "Store", ui::theme::accent(), on_cal_store, this);
    modal_button(row, "Discard", ui::theme::rail(), on_cal_discard, this);
    return;
  }
}

void App::answer_short_calibration(int choice) {
  // 0 = keep going / OK (nothing to do), 1 = start over (arming restarts the
  // run), 2 = cancel the run, 3 = take the figure so far as the setting and
  // end the run, 4 = start a new run from the "incomplete" card (its run has
  // already ended).
  core::IScale* sc = cal_scale_;
  cal_scale_ = nullptr;
  cal_result_ = -1;
  close_modal();
  // The card can sit through sessions. If the run has ended meanwhile, its
  // result is waiting and nothing here may touch it.
  const core::ScaleBatteryInfo bi = sc != nullptr ? sc->battery_info() : core::ScaleBatteryInfo{};
  if (sc != nullptr && choice == 4) {
    const bool too_full = bi.level_pct > core::kCalibrationMaxStartPct;
    if (!bi.armed && !bi.sleep_off && ntp_ready() && !too_full)
      sc->set_battery_calibration(true);
    else if (!bi.armed)
      show_toast(too_full ? "The scale is too full to start a calibration from. "
                            "Start once it reads 95% or lower."
                          : "Starting needs the clock set and the scale's sleep on.");
  } else if (sc != nullptr && bi.armed) {
    // A newer question for the same run is answered by this choice too; the
    // figures are read fresh, not from when the card was drawn.
    (void)sc->take_battery_calibration_result();
    const int rate = core::calibration_rate_from(bi.cal_drop_pct, bi.cal_hours);
    if (choice == 1) {
      // A new run needs what Start needs, and the scale in hand for its level
      // (re-armed with the scale away, the old run would simply start again).
      if (sc->snapshot().connected && !bi.sleep_off && ntp_ready() &&
          bi.level_pct <= core::kCalibrationMaxStartPct)
        sc->set_battery_calibration(true);
      else
        show_toast("Start over needs the scale connected, under 96%, and the clock set. "
                   "The run was kept.");
    } else if (choice == 2) {
      sc->set_battery_calibration(false);
    } else if (choice == 3 && rate > 0) {
      sc->set_battery_drain_rate(rate);
      sc->set_battery_calibration(false);
    }
  }
  update_scale_view();
}

void App::store_battery_calibration(bool store) {
  if (store && cal_scale_ != nullptr && cal_result_ >= 0)
    cal_scale_->set_battery_drain_rate(cal_result_);
  cal_scale_ = nullptr;
  cal_result_ = -1;
  close_modal();
  update_scale_view();
}

void App::cycle_scale_device_setting(int index) {
  core::IScale* sc = dev_scale();
  if (sc == nullptr || !sc->snapshot().connected) return;
  // The espresso scale's settings lock mid-shot (a write mid-shot could
  // change what the stop math reads); the bench scale has no shot role.
  if (sc == scale_ && brew_ != nullptr && core::shot_in_flight(brew_->snapshot())) return;
  if (index < 0 || index >= sc->device_setting_count()) return;
  const core::ScaleSettingDesc d = sc->device_setting(index);
  if (d.option_count <= 0 || d.read_only) return;
  const int cur = sc->device_setting_value(index);
  // Cycle only through the WRITABLE options (some values display but can't
  // be set over BLE — writable_count). -1 ("--": not read back yet, or a
  // value we don't offer) starts at the first option rather than guessing.
  const int writable = (d.writable_count > 0 && d.writable_count < d.option_count)
                           ? d.writable_count
                           : d.option_count;
  const int next = (cur < 0 || cur + 1 >= writable) ? 0 : cur + 1;
  sc->set_device_setting(index, next);
  update_scale_view();  // show the optimistic value now, not next refresh
}

void App::cycle_dev_slot() {
  settings_.dev_slot = settings_.dev_slot == 0 ? 1 : 0;
  if (settings_.dev_slot_value != nullptr)
    lv_label_set_text(settings_.dev_slot_value, kDevSlotName[settings_.dev_slot]);
  update_scale_view();
}

void App::toggle_dev_connection() {
  if (settings_.dev_slot == 1) toggle_bench_connection();
  else toggle_scale_connection();
}

void App::cycle_bench_home_style() {
  if (display_ == nullptr) return;
  const int style = display_->bench_home_style() == 1 ? 0 : 1;
  display_->set_bench_home_style(style);
  if (settings_.bench_home_value != nullptr)
    lv_label_set_text(settings_.bench_home_value, kBenchHomeName[style]);
  // Home is built for one placement, so this is a full rebuild — a couple of
  // seconds on the S3. Let the frame with the new label reach the screen
  // first, or the tap looks ignored until the rebuild lands.
  if (deferred_rebuild_timer_ != nullptr) lv_timer_delete(deferred_rebuild_timer_);
  deferred_rebuild_timer_ = lv_timer_create(
      [](lv_timer_t* t) {
        auto* app = static_cast<App*>(lv_timer_get_user_data(t));
        lv_timer_delete(t);
        app->deferred_rebuild_timer_ = nullptr;
        app->request_layout_rebuild(kSectionScaleDisplay);
      },
      250, this);
  lv_timer_set_repeat_count(deferred_rebuild_timer_, 1);
}

void App::cycle_flush() {
  if (brew_ == nullptr) return;
  const int cur = brew_->snapshot().flush_s;
  int i = 0;
  while (i < kFlushCount && kFlushChoices[i] != cur) ++i;
  const int next = kFlushChoices[(i + 1) % kFlushCount];  // unknown value -> wraps to Off
  brew_->set_flush_s(next);
  set_flush_label(settings_, next);  // also shows/hides the delay row
}

void App::toggle_storage_mount() {
  if (shots_ == nullptr || !shots_->supports_mount()) return;
  const core::StorageInfo si = shots_->storage();
  if (si.busy) return;
  if (si.state == core::MediumState::kOk)
    shots_->request_unmount();
  else
    shots_->request_mount();
  refresh();  // show "busy" at once rather than on the next 500 ms tick
}

void App::cycle_flush_delay() {
  if (brew_ == nullptr) return;
  const int cur = brew_->snapshot().flush_delay_s;
  int i = 0;
  while (i < kFlushDelayCount && kFlushDelayChoices[i] != cur) ++i;
  const int next = kFlushDelayChoices[(i + 1) % kFlushDelayCount];
  brew_->set_flush_delay_s(next);
  set_flush_delay_label(settings_, next);
}

void App::cycle_flow_smooth() {
  if (display_ == nullptr) return;
  int level = display_->flow_smooth();
  level = (level + 1) % 4;
  display_->set_flow_smooth(level);
  if (settings_.smooth_value != nullptr)
    lv_label_set_text(settings_.smooth_value, kSmoothName[level]);
  ui::set_shot_smoothing(home_, level);
}

void App::cycle_scale_battery_style() {
  if (display_ == nullptr) return;
  int style = display_->scale_battery_style();
  style = (style < 0 || style > 2) ? 0 : (style + 1) % 3;
  display_->set_scale_battery_style(style);
  if (settings_.sbatt_value != nullptr) lv_label_set_text(settings_.sbatt_value, kScaleBattName[style]);
  home_.scale_batt_style = style;  // the next refresh redraws the card
}

void App::set_show_standby_timer(bool on) {
  if (display_ != nullptr) display_->set_show_standby_timer(on);
  if (!on) ui::set_micra_standby_timer(home_, -1);
}

void App::pose_standby_timer(int remaining_s) { ui::set_micra_standby_timer(home_, remaining_s); }

void App::cycle_shot_window_growth() {
  if (display_ == nullptr) return;
  int mode = display_->shot_window_growth();
  mode = (mode + 1) % 3;
  display_->set_shot_window_growth(mode);
  if (settings_.xgrow_value != nullptr)
    lv_label_set_text(settings_.xgrow_value, kWindowGrowthName[mode]);
  ui::set_shot_window_growth(home_, mode);
}

void App::cycle_screen_timeout() {
  if (display_ == nullptr) return;
  int i = 0;
  while (i < kDimCount && kDimMinutes[i] != settings_.screen_timeout_min) ++i;
  const int mins = kDimMinutes[(i + 1) % kDimCount];  // unknown value -> wraps to Off
  settings_.screen_timeout_min = mins;
  display_->set_screen_timeout_min(mins);
  set_dim_label(settings_);
  sync_saver_row(settings_);  // the style row hides while the timeout is Off
}

void App::cycle_screensaver_style() {
  if (display_ == nullptr) return;
  settings_.screensaver_style = (settings_.screensaver_style + 1) % kSaverCount;
  display_->set_screensaver_style(settings_.screensaver_style);
  sync_saver_row(settings_);
}

void App::screensaver_tick() {
  if (display_ == nullptr) return;
  // A shot is NOT idle. LVGL's inactivity clock only resets on input, so a
  // brew that nobody touches counts as idle and the saver blanks the live shot
  // graph -- the one moment the screen matters most. Harmless at the old 5-min
  // minimum; routine at 1 min, which is why the gate lands with that option.
  // Keep the clock reset (not just the saver suppressed) so the full timeout
  // starts from the END of the shot rather than firing the instant it stops.
  if (brew_ != nullptr && core::shot_in_flight(brew_->snapshot())) {
    lv_display_trigger_activity(nullptr);
  }
  // Nor is a setup portal: while the token or WiFi instructions modal is up
  // the user is on their phone reading the screen's QR/SSID, not touching
  // the glass, and the saver would blank exactly what they need. (The AP
  // itself has its own 5 min auto-close in TokenSetup.)
  if (wifi_setup_shown_ || wifi_portal_shown_) {
    lv_display_trigger_activity(nullptr);
  }
  const int mins = settings_.screen_timeout_min;
  const bool idle = mins > 0 && lv_display_get_inactive_time(nullptr) >=
                                    static_cast<uint32_t>(mins) * 60000u;
  if (idle == screensaver_on_) return;  // touch resets LVGL's inactivity clock
  screensaver_on_ = idle;
  if (idle) {
    // The artworks and Dim all keep the backlight at the per-board dim floor;
    // only Off drops it to zero. What covers the screen is start_screensaver's
    // business (black + artwork, nothing, or black).
    const int style = settings_.screensaver_style;
    const bool lights_out = style == core::IDisplaySettings::kSaverOff;
    display_->set_screensaver(lights_out
                                  ? core::IDisplaySettings::SaverMode::kBlank
                                  : core::IDisplaySettings::SaverMode::kDim);
    start_screensaver(style);
  } else {
    display_->set_screensaver(core::IDisplaySettings::SaverMode::kOff);
    stop_screensaver();
    // Surface an update notice that arrived while the screen was asleep, now
    // that the user has woken it — this is the natural moment to see it.
    if (update_notice_pending_) {
      update_notice_pending_ = false;
      open_update_modal();
    }
  }
}

void App::start_screensaver(int style) {
  stop_screensaver();
  // A full-screen cover on the top layer. Its first job in every style is to
  // swallow the waking tap so it can't press whatever control happens to sit
  // under the finger. The artworks and Off paint it opaque black; Dim leaves
  // it fully transparent so the live UI stays readable at the dimmed
  // backlight -- that IS the screensaver as it was before the lion, and a
  // black screen with the backlight still burning would buy nothing over Off.
  const bool dim_only = style == core::IDisplaySettings::kSaverDim;
  const bool blank = style == core::IDisplaySettings::kSaverOff;
  if (blank || dim_only) {
    // Nothing to draw: lights out, or the UI shows through.
    saver_layer_ = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(saver_layer_);
    lv_obj_set_size(saver_layer_, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(saver_layer_, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(saver_layer_, dim_only ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    lv_obj_add_flag(saver_layer_, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(saver_layer_, LV_OBJ_FLAG_SCROLLABLE);
    return;
  }
  // The artworks get their OWN SCREEN, loaded in place of the UI, rather than
  // a cover on the top layer. LVGL composites the active screen inside every
  // dirty rectangle before painting the top layer over it, so a top-layer
  // saver paid for the Home widgets beneath the drawing's box on every frame
  // -- and that, not the image blit, was the frame cost (4.3C, 2026-09-17:
  // the 60% Apollo ran 13 fps / 60 ms whether blended per frame or blitted
  // pre-baked). Invalidations on an inactive screen are dropped by LVGL, so
  // the UI costs nothing while it is unloaded, and wake is one full redraw
  // -- the same as a tab switch.
  // DEAD END, do not retry: hiding the UI screen with LV_OBJ_FLAG_HIDDEN
  // under a top-layer cover instead (b828884). It BREAKS THE ERASE PATH: the
  // area behind each old position is never repainted, so the trail persists
  // and the panel fills with lions; waking was also visibly slow (seconds),
  // for a reason never pinned down. Both HW-observed on the 4.3C. The graph
  // pause in the flow tick (skipped while the saver is up) still matters: the
  // capture ring keeps being fed either way.
  // A modal (a confirm, the schedule notice) lives on the TOP layer, which
  // LVGL paints over whichever screen is active -- so it would sit on top of
  // the artwork, static, and undo the point of a saver. Park it while the
  // saver screen is up; wake puts it back exactly as it was.
  if (modal_ != nullptr) lv_obj_add_flag(modal_, LV_OBJ_FLAG_HIDDEN);
  saver_prev_screen_ = lv_screen_active();
  saver_screen_ = lv_obj_create(nullptr);
  lv_obj_remove_style_all(saver_screen_);
  lv_obj_set_style_bg_color(saver_screen_, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(saver_screen_, LV_OPA_COVER, 0);
  lv_obj_add_flag(saver_screen_, LV_OBJ_FLAG_CLICKABLE);  // swallows the waking tap
  lv_obj_remove_flag(saver_screen_, LV_OBJ_FLAG_SCROLLABLE);
  lv_screen_load(saver_screen_);

  saver_img_ = lv_image_create(saver_screen_);
  // LVGL quirk (9.5, lv_image.c LV_EVENT_REFR_EXT_DRAW_SIZE): a scaled image
  // pads its invalidation area by the transformed size of its BOX -- which
  // under STRETCH is already the scaled size, so the padding is box*(scale-1)
  // on every side. Harmless when scaling DOWN (negative, clamped to 0), but
  // scaling UP the single 101x192 asset of v0.12.0-v0.12.2 made the lion
  // dirty 437x574 = 251K px per frame on the 720-tall P4 5"/7" and 561x691 =
  // 388K on the 8" -- six to seven times the lion's own box, and the saver
  // regression on those boards (30 -> 12 fps, 75 -> 93% CPU on the 5"). With
  // STRETCH the drawn pixels ARE the box, so no padding is needed: clamp it
  // to zero. Only the stretched fallback in set_saver_art needs it, but it is
  // a no-op for a 1:1 image (ext draw size is already 0), so it is registered
  // once here, BEFORE any align, so the refresh that STRETCH triggers already
  // sees it; user callbacks run after the widget's own handler, so the zero
  // wins. The sim asserts every screensaver render invalidates only its box
  // (src/sim/main.cpp).
  lv_obj_add_event_cb(
      saver_img_,
      [](lv_event_t* e) { *static_cast<int32_t*>(lv_event_get_param(e)) = 0; },
      LV_EVENT_REFR_EXT_DRAW_SIZE, nullptr);
  // Alternate: whichever artwork the idle moment lands on, then take turns. The
  // tick count at the instant the timeout fires is as good as a coin; the
  // sim never poses Alternate, so its renders stay deterministic.
  saver_alternate_ = style == core::IDisplaySettings::kSaverAlternate;
  saver_color_i_ = 0;
  set_saver_art(saver_alternate_ ? static_cast<int>(lv_tick_get() & 1u) : style);
  lv_obj_set_pos(saver_img_, screen_.width / 7, screen_.height / 5);
  // 1 px per frame on every board: at ~30 fps that is ~30 px/s -- a slow
  // drift, but each frame moves by the smallest possible step, which reads
  // smoother than a faster 2-3 px hop (owner, 4.3C bench, 2026-09-17).
  saver_vx_ = 1;
  saver_vy_ = 1;
  saver_anim_ = lv_timer_create(on_saver_anim_timer, 33, this);
}

void App::set_saver_art(int art) {
  if (saver_img_ == nullptr) return;
  if (art < 0 || art >= ui::kSaverArtCount) art = 0;
  saver_art_ = art;
  saver_art_since_ = lv_tick_get();
  // Size the artwork to its share of the screen height (ui::saver_art_height,
  // 60% on every board). Each img_*.h carries one PRESCALED
  // variant per screen tier (240/480/600/720/800), so every board draws it
  // 1:1 -- no transform at all, which is the cheaper path per pixel (a scaled
  // lv_image costs ~0.77us/px vs ~0.39 for solid fills on the 4.3C) AND
  // sidesteps the LVGL padding quirk noted in start_screensaver. A screen
  // height the generator doesn't list falls back to the nearest variant,
  // stretched.
  const int target_h = ui::saver_art_height(screen_.height);
  const ui::ArtMap& map = ui::saver_art_map(static_cast<ui::SaverArt>(art), target_h);
  // A8 map recolored by LVGL per frame. MEASURED and rejected (4.3C bench,
  // 2026-09-17): pre-blending the drawing once per bounce into an opaque
  // RGB565 PSRAM copy (100 KB for Apollo on the 4.3C, 279 KB on the X-8)
  // saved 2 ms of an ~28 ms frame (18|10 -> 16|9) and no fps -- the blend
  // is not where the time goes. Don't bring it back for speed.
  const lv_image_dsc_t* src = ui::saver_art_a8(map);
  lv_obj_set_style_image_recolor(saver_img_, lv_color_hex(kSaverColors[saver_color_i_]), 0);
  lv_obj_set_style_image_recolor_opa(saver_img_, LV_OPA_COVER, 0);
  lv_image_set_src(saver_img_, src);  // same pointer every time; contents changed
  if (core::log_detail())
    core::logf("saver: art %d %dx%d\n", art, map.w, map.h);
  const int src_w = static_cast<int>(src->header.w);
  const int src_h = static_cast<int>(src->header.h);
  // Explicit box + STRETCH rather than lv_image_set_scale() for the fallback:
  // a SCALED lv_image keeps its FULL-SIZE layout box, and LVGL invalidates the
  // box, not the drawn pixels (on the 4.3C that dirtied ~135K px/frame to move
  // a lion covering ~12K). An explicit size makes box == drawn size.
  const int dh = src_h > target_h ? src_h - target_h : target_h - src_h;
  const bool native_fits = dh * 10 <= target_h;  // within 10% of the target
  const int h = native_fits ? src_h : target_h;
  const int w = native_fits ? src_w : src_w * target_h / src_h;
  lv_obj_set_size(saver_img_, w, h);
  if (!native_fits) lv_image_set_inner_align(saver_img_, LV_IMAGE_ALIGN_STRETCH);
  // A swap mid-bounce may land a wider artwork past an edge: pull it back in.
  int x = lv_obj_get_x(saver_img_), y = lv_obj_get_y(saver_img_);
  if (x + w > screen_.width) x = screen_.width - w;
  if (y + h > screen_.height) y = screen_.height - h;
  if (x < 0) x = 0;
  if (y < 0) y = 0;
  lv_obj_set_pos(saver_img_, x, y);
}

void App::stop_screensaver() {
  if (saver_anim_ != nullptr) {
    lv_timer_delete(saver_anim_);
    saver_anim_ = nullptr;
  }
  if (saver_layer_ != nullptr) {
    lv_obj_delete(saver_layer_);
    saver_layer_ = nullptr;
  }
  if (saver_screen_ != nullptr) {
    if (saver_prev_screen_ != nullptr) lv_screen_load(saver_prev_screen_);
    lv_obj_delete(saver_screen_);
    saver_screen_ = nullptr;
    saver_prev_screen_ = nullptr;
    if (modal_ != nullptr) lv_obj_remove_flag(modal_, LV_OBJ_FLAG_HIDDEN);  // parked above
  }
  saver_img_ = nullptr;
}

void App::saver_anim_tick() {
  if (saver_img_ == nullptr) return;
  // Alternate: the other artwork takes over every kSaverSwapMs. Only the image
  // changes -- position, direction and color carry on as they were.
  if (saver_alternate_ && lv_tick_elaps(saver_art_since_) >= kSaverSwapMs) {
    set_saver_art((saver_art_ + 1) % ui::kSaverArtCount);
  }
  // Box == drawn size now (explicit size + STRETCH in set_saver_art).
  const int w = lv_obj_get_width(saver_img_);
  const int h = lv_obj_get_height(saver_img_);
  int x = lv_obj_get_x(saver_img_) + saver_vx_;
  int y = lv_obj_get_y(saver_img_) + saver_vy_;
  bool bounced = false;
  if (x <= 0) { x = 0; saver_vx_ = -saver_vx_; bounced = true; }
  if (x + w >= screen_.width) { x = screen_.width - w; saver_vx_ = -saver_vx_; bounced = true; }
  if (y <= 0) { y = 0; saver_vy_ = -saver_vy_; bounced = true; }
  if (y + h >= screen_.height) { y = screen_.height - h; saver_vy_ = -saver_vy_; bounced = true; }
  if (bounced) {
    saver_color_i_ = (saver_color_i_ + 1) % kSaverColorCount;
    lv_obj_set_style_image_recolor(saver_img_,
                                   lv_color_hex(kSaverColors[saver_color_i_]), 0);
  }
  lv_obj_set_pos(saver_img_, x, y);
}

void App::pose_screensaver() {
  // Sim-only: force the saver on in the configured style (deterministic
  // position from start_screensaver) so a render can show it.
  screensaver_on_ = true;
  start_screensaver(settings_.screensaver_style);
}

void App::open_checking_modal() {
  open_modal("Checking for updates", "Contacting the update server...");
}

void App::open_no_update_modal() {
  char head[96];
  std::snprintf(head, sizeof(head),
                "You're on the latest firmware (v%s).", fw::kVersion);
  lv_obj_t* card = open_modal("No update available", head);
  modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_update_later, this);
}

void App::open_update_modal() {
  if (updates_ == nullptr) return;
  const core::UpdateInfo info = updates_->info();
  if (info.version.empty()) return;

  // The offered version is the headline; the running one is the subtext
  // (one line read "X is available - you have Y" and Y was taken for the offer).
  char title[64];
  std::snprintf(title, sizeof(title), "%s is available", info.version.c_str());
  char head[128];
  std::snprintf(head, sizeof(head),
                info.web_flash ? "You have v%s. This one must be installed from a computer."
                               : "You have v%s.",
                fw::kVersion);
  lv_obj_t* card = open_modal(title, head);

  // Scrollable release notes, same shell as the diagnostic-log viewer.
  lv_obj_t* box = lv_obj_create(card);
  lv_obj_remove_style_all(box);
  lv_obj_set_width(box, lv_pct(100));
  lv_obj_set_height(box, screen_.height * 45 / 100);
  lv_obj_set_style_bg_color(box, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(box, ui::dp(6), 0);
  lv_obj_set_style_pad_all(box, ui::dp(8), 0);
  lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_t* text = lv_label_create(box);
  lv_obj_set_width(text, lv_pct(100));
  lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(text, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(text, ui::font_dp(12), 0);
  const std::string notes = sanitize_notes(info.notes);
  lv_label_set_text(text, notes.empty()
                              ? "(no release notes)"
                              : notes.c_str());

  lv_obj_t* hint = lv_label_create(card);
  lv_obj_set_width(hint, lv_pct(100));
  lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(hint, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(hint, ui::font_dp(12), 0);
  // A web-flash-only release (its flash epoch is above ours: new bootloader or
  // partition table, which OTA can't write) gets the flasher as THE way in and
  // no Install button — an OTA of it would fail and roll back.
  lv_label_set_text(hint, info.web_flash
      ? "It changes Apollo's startup firmware, which can't be updated over "
        "WiFi. Open mlsorensen.github.io/Apollo2 in Chrome or Edge and connect "
        "Apollo with USB - settings are kept. "
        "Turn these notices off under Settings > Apollo > WiFi."
      : "Or install from a computer at "
        "mlsorensen.github.io/Apollo2 - settings are kept. "
        "Turn these notices off under Settings > Apollo > WiFi.");

  // Install now downloads the image and reboots into it (both BLE links are
  // parked for the download); Remind me later re-offers next check; Skip won't
  // offer this version again. The web flasher stays the fallback (hint above).
  lv_obj_t* row = modal_button_row(card);
  lv_obj_t* later = modal_button(row, "Remind me later", ui::theme::rail(),
                                 on_update_later, this);
  lv_obj_t* skip = modal_button(row, "Skip this version", ui::theme::card(),
                                on_update_skip, this);
  lv_obj_t* install = info.web_flash
      ? nullptr
      : modal_button(row, "Install now", ui::theme::accent(), on_update_install, this);
  if (row != card) {
    for (lv_obj_t* b : {later, skip, install}) {
      if (b != nullptr) lv_obj_set_flex_grow(b, 1);
    }
  }
}

void App::request_install() {
  if (updates_ == nullptr) return;
  const core::UpdateInfo info = updates_->info();
  if (info.version.empty() || info.web_flash) { dismiss_modal(); return; }
  dismiss_modal();
  // The download can't run with the full display up (it fragments the DMA pool
  // the hosted radio needs). Hand off to device main, which reboots into the
  // early-boot install mode. Show a brief "restarting" note first.
  lv_obj_t* card = open_modal("Installing update",
      "Apollo will restart to install. The screen goes dark for about "
      "20 seconds - don't power off. It restarts on its own when done.");
  (void)card;
  lv_refr_now(nullptr);  // paint the notice before the handler reboots us
  if (install_handler_) install_handler_(info.version);
}

void App::skip_update() {
  if (updates_ != nullptr) updates_->skip_current();
  dismiss_modal();
}

void App::cycle_update_cadence() {
  if (updates_ == nullptr) return;
  // Off -> On boot -> Daily -> Hourly. The repeating modes only ever fire while
  // the screensaver is up (see main.cpp), so Hourly costs nothing during use.
  const int m = (updates_->check_cadence() + 1) % 4;
  updates_->set_check_cadence(m);
  static const char* kCadence[] = {"Off", "On boot", "Daily", "Hourly"};
  lv_label_set_text(settings_.update_check_value, kCadence[m]);
  sync_beta_row();
}

// The beta switch only means anything while checks are running, so it follows
// the cadence row: visible unless "Check for updates" reads Off. Turning checks
// off does NOT clear the channel — it comes back as the user left it.
void App::sync_beta_row() {
  if (settings_.beta_row == nullptr || updates_ == nullptr) return;
  if (updates_->check_cadence() == 0) {
    lv_obj_add_flag(settings_.beta_row, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_remove_flag(settings_.beta_row, LV_OBJ_FLAG_HIDDEN);
  }
}

void App::set_beta_updates(bool on) {
  if (updates_ != nullptr) updates_->set_beta_channel(on);
}

void App::manual_update_check() {
  if (updates_ == nullptr) return;
  // Needs the internet — no WiFi, nothing to check. Say so instead of spinning
  // on a check that can't reach anything.
  if (network_ == nullptr || network_->status() != core::NetState::Connected) {
    lv_obj_t* card = open_modal("No WiFi",
        "Connect to WiFi first (Settings > Apollo > WiFi), then check for "
        "updates.");
    modal_button(modal_button_row(card), "OK", ui::theme::rail(),
                 on_update_later, this);
    return;
  }
  // Live check, in place — mbedTLS is on PSRAM so TLS no longer starves the
  // radio, no restart needed. Ask the platform to run the fetch (main's loop
  // picks up the request and spawns the task) and watch for the result in
  // update_result_poll(); show a spinner meanwhile.
  manual_check_pending_ = true;
  manual_check_started_ = lv_tick_get();
  updates_->request_check();
  open_checking_modal();
}

// Poll the check task's result (called from the UI refresh). check_seq() bumps
// once per completed check; on a bump we show the outcome — the update modal
// when something's newer, and (for a user-initiated check only) an explicit
// "up to date" notice otherwise. An automatic boot check stays silent when
// there's nothing new.
void App::update_result_poll() {
  if (updates_ == nullptr) return;
  const int seq = updates_->check_seq();
  if (update_last_seq_ < 0) { update_last_seq_ = seq; return; }  // baseline

  // A manual check that never gets to run (WiFi up but no internet, so NTP
  // never syncs and the request stays pending) shouldn't spin forever.
  if (seq == update_last_seq_) {
    if (manual_check_pending_ &&
        lv_tick_elaps(manual_check_started_) > kManualCheckTimeoutMs) {
      manual_check_pending_ = false;
      dismiss_modal();
      lv_obj_t* card = open_modal("Couldn't check",
          "No response from the update server. Check the internet connection "
          "and try again.");
      modal_button(modal_button_row(card), "OK", ui::theme::rail(),
                   on_update_later, this);
    }
    return;
  }
  update_last_seq_ = seq;

  const bool manual = manual_check_pending_;
  manual_check_pending_ = false;
  if (manual) dismiss_modal();  // close the "Checking..." spinner

  // Never interrupt a live shot with a modal; try again on the next poll.
  if (brew_ != nullptr && core::shot_in_flight(brew_->snapshot())) {
    if (manual) manual_check_pending_ = true;
    return;
  }

  // A check that couldn't reach the server (DNS/TLS/network) must NOT read as
  // "up to date". Tell the user we couldn't check (manual only); an automatic
  // boot check stays silent and tries again next boot.
  if (!updates_->last_check_ok()) {
    if (manual) {
      lv_obj_t* card = open_modal("Couldn't check",
          "No response from the update server. Check the internet connection "
          "and try again.");
      modal_button(modal_button_row(card), "OK", ui::theme::rail(),
                   on_update_later, this);
    }
    return;
  }

  const core::UpdateInfo info = updates_->info();
  if (info.available) {
    // A daily/boot notice that lands while the screensaver is up must NOT pop a
    // modal over the saver: it would replace the idle animation and read as the
    // machine waking itself. Defer it — screensaver_tick re-offers it the
    // moment the screen is woken. A manual check (the user is right there) is
    // never deferred.
    if (!manual && screensaver_on_) {
      update_notice_pending_ = true;
      return;
    }
    open_update_modal();
  } else if (manual) {
    open_no_update_modal();  // an explicit request always gets an answer
  }
}

void App::shot_button() {
  if (brew_ == nullptr) return;
  const core::BrewSnapshot b = brew_->snapshot();
  // Guard against a tap sneaking through while the button is disabled mid-shot
  // (state applied on the 2 Hz refresh, so there's a small window).
  if (b.phase == core::ShotPhase::kBrewing || b.phase == core::ShotPhase::kSettling) return;
  if (b.phase == core::ShotPhase::kReview) {
    brew_->dismiss_review();  // back to live monitoring; graph resumes next tick
  } else {
    // Toggle the shot mode: Auto shot <-> Manual with the paddle wired, Shot
    // detect <-> Manual without (see core::ShotMode for why there is no third).
    brew_->set_shot_mode(b.mode != core::ShotMode::kManual ? core::ShotMode::kManual
                         : b.relay                         ? core::ShotMode::kAuto
                                                           : core::ShotMode::kDetect);
  }
  refresh();  // reflect the new button label/color immediately, not at the next 2 Hz
}

void App::cycle_paddle_wiring() {
  if (brew_ == nullptr || settings_.paddle_wiring_value == nullptr) return;
  const int cur = static_cast<int>(brew_->snapshot().paddle_wiring);
  const auto next = static_cast<core::PaddleWiring>((cur + 1) % 3);
  brew_->set_paddle_wiring(next);  // cancels any in-flight shot: the pins change
  lv_label_set_text(settings_.paddle_wiring_value, paddle_wiring_label(next));
  refresh();
}

void App::set_wired_paddle(bool on) {
  if (brew_ == nullptr) return;
  const core::ShotMode was = brew_->snapshot().mode;
  brew_->set_wired_paddle(on);  // cancels any in-flight shot to kIdle
  // Wiring the paddle moves Shot detect to Auto shot: say so, the next flip
  // behaves differently.
  if (on && was == core::ShotMode::kDetect &&
      brew_->snapshot().mode == core::ShotMode::kAuto)
    show_toast("Shot mode is now Auto shot: Apollo stops the shot at the target. "
               "To stop it yourself, switch to Manual on Home.");
  // pump_scale_chart's phase tracking then returns a mid-shot/frozen plot to
  // the live sweep on its next pass; nothing else to clean up here.
  refresh();
}

void App::toggle_flow_units() {
  end_graph_pause("unit switch");  // the switch repaints from the live rings
  ui::toggle_flow_mode(home_);
}

// Pause the live graph to look at it. Only the live sweep pauses: a shot plot
// and its review have their own freeze, and an empty grid has nothing to hold.
void App::toggle_graph_pause() {
  if (graph_paused_at_ms_ != 0) {
    end_graph_pause("tap");
    return;
  }
  if (home_.flow_canvas == nullptr || home_.flow_shot_plot || home_.flow_blanked) return;
  if (brew_ != nullptr && brew_->snapshot().phase != core::ShotPhase::kIdle) return;
  graph_paused_at_ms_ = lv_tick_get() | 1u;  // 0 means live
  ui::set_flow_paused_hint(home_, true);
  ui::play_button_press();
  core::logf("graph: paused\n");
}

void App::end_graph_pause(const char* why, bool repaint) {
  if (graph_paused_at_ms_ == 0) return;
  graph_paused_at_ms_ = 0;
  ui::set_flow_paused_hint(home_, false);
  if (repaint) ui::flow_graph_resume(home_);
  core::logf("graph: resumed (%s)\n", why);
}

void App::pose_graph_pause() {
  graph_paused_at_ms_ = lv_tick_get() | 1u;
  ui::set_flow_paused_hint(home_, true);
}

void App::show_toast(const char* msg) {
  dismiss_toast();
  lv_obj_t* card = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(card);
  lv_obj_set_width(card, lv_pct(88));
  lv_obj_set_height(card, LV_SIZE_CONTENT);
  const bool compact = is_compact(screen_);
  // Above the compact bottom tab bar; over the graph's dead space elsewhere.
  lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -ui::dp(compact ? 50 : 16));
  lv_obj_set_style_bg_color(card, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, ui::dp(10), 0);
  lv_obj_set_style_border_width(card, ui::dp(2), 0);
  lv_obj_set_style_border_color(card, lv_color_hex(ui::theme::warn()), 0);
  lv_obj_set_style_pad_all(card, ui::dp(compact ? 8 : 12), 0);
  lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(card, on_toast_clicked, LV_EVENT_CLICKED, this);
  lv_obj_t* l = lv_label_create(card);
  lv_label_set_text(l, msg);
  lv_obj_set_width(l, lv_pct(100));
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(l, ui::font_dp(compact ? 14 : 16), 0);
  toast_ = card;
  // Long enough to READ, not just notice — the refusal message is two
  // sentences and the reader just looked up from the paddle.
  toast_timer_ = lv_timer_create(on_toast_timeout, 7000, this);
}

// Paddle reminder (issue #19). The latch is fed on every refresh whatever the
// setting says, so turning the setting on mid-hold picks the state up as it is.
void App::paddle_reminder_tick() {
  if (brew_ == nullptr) return;
  const bool fire =
      paddle_reminder_.update(brew_->snapshot().paddle_pressed, lv_tick_get());
  const bool banner = core::paddle_reminder_banner(paddle_reminder_mode_);
  if (fire) {
    if (core::paddle_reminder_chime(paddle_reminder_mode_) && sound_ != nullptr &&
        ready_chime_vol_ > 0)
      sound_->play(core::Cue::PaddleReminder, ready_chime_vol_);
    // Wake the screen so whoever hears the chime can see what it is about.
    // Only at a fire — but fires repeat every minute until Silence or the
    // paddle goes off, so an unanswered alarm keeps the screen up with it.
    if (banner) lv_display_trigger_activity(nullptr);
  }
  // Not over the screensaver: the artworks are their own screen and the top
  // layer would float the card over them. It comes back when the screen does.
  const bool want = banner && paddle_reminder_.showing() && !screensaver_on_;
  if (want && reminder_banner_ == nullptr) show_reminder_banner();
  if (!want && reminder_banner_ != nullptr) dismiss_reminder_banner();
}

void App::show_reminder_banner() {
  dismiss_reminder_banner();
  const bool compact = is_compact(screen_);
  lv_obj_t* card = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(card);
  lv_obj_set_width(card, lv_pct(88));
  lv_obj_set_height(card, LV_SIZE_CONTENT);
  // Where the toast goes: above the compact tab bar, over the graph's dead
  // space elsewhere. Never inside a Home card (the row alignment rule).
  lv_obj_align(card, LV_ALIGN_BOTTOM_MID, 0, -ui::dp(compact ? 50 : 16));
  lv_obj_set_style_bg_color(card, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(card, ui::dp(10), 0);
  lv_obj_set_style_border_width(card, ui::dp(2), 0);
  lv_obj_set_style_border_color(card, lv_color_hex(ui::theme::warn()), 0);
  lv_obj_set_style_pad_all(card, ui::dp(compact ? 8 : 12), 0);
  lv_obj_set_style_pad_column(card, ui::dp(12), 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);  // a tap beside the button stays here
  lv_obj_t* l = lv_label_create(card);
  lv_label_set_text(l, "The paddle is still on. Flip it back.");
  lv_obj_set_flex_grow(l, 1);
  lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(l, ui::font_dp(compact ? 14 : 16), 0);
  modal_button(card, "Silence", ui::theme::rail(), on_reminder_silence, this);
  reminder_banner_ = card;
}

void App::dismiss_reminder_banner() {
  if (reminder_banner_ == nullptr) return;
  lv_obj_delete(reminder_banner_);
  reminder_banner_ = nullptr;
}

// The banner's button: quiet until the paddle goes off; the next flip re-arms.
void App::silence_paddle_reminder() {
  paddle_reminder_.silence();
  // Deleted from its own button's click event, so not synchronously.
  if (reminder_banner_ != nullptr) {
    lv_obj_delete_async(reminder_banner_);
    reminder_banner_ = nullptr;
  }
}

void App::pose_paddle_reminder() { show_reminder_banner(); }

// Banner + chime -> Banner -> Chime -> Off; without a speaker, Banner <-> Off.
void App::cycle_paddle_reminder() {
  using M = core::PaddleReminderMode;
  const bool with_sound = sound_ != nullptr && sound_->available();
  M next;
  if (!with_sound) {
    next = core::paddle_reminder_banner(paddle_reminder_mode_) ? M::kOff : M::kBanner;
  } else {
    switch (paddle_reminder_mode_) {
      case M::kBannerChime: next = M::kBanner; break;
      case M::kBanner:      next = M::kChime; break;
      case M::kChime:       next = M::kOff; break;
      default:              next = M::kBannerChime; break;
    }
  }
  paddle_reminder_mode_ = next;
  if (display_ != nullptr) display_->set_paddle_reminder(static_cast<int>(next));  // persist
  set_paddle_reminder_label(settings_, next, with_sound);
  // Audition the chime on the options that sound it, one above its own
  // priority so each tap interrupts the last (as the melody row does); a
  // muted Chime volume still auditions at 50% so the choice is audible.
  if (core::paddle_reminder_chime(next) && with_sound) {
    core::Playback p = core::cue_playback(core::Cue::PaddleReminder,
                                          ready_chime_vol_ > 0 ? ready_chime_vol_ : 50);
    ++p.priority;
    sound_->play(p);
  }
}

void App::dismiss_toast() {
  // Callable from the timeout timer's own callback — LVGL supports a timer
  // deleting itself mid-callback (same idiom as the flash countdowns).
  if (toast_timer_ != nullptr) {
    lv_timer_delete(toast_timer_);
    toast_timer_ = nullptr;
  }
  if (toast_ != nullptr) {
    lv_obj_delete(toast_);
    toast_ = nullptr;
  }
}

void App::pose_unwired_midshot(uint32_t shot_ms) {
  // Sim-only. Fill the ring exactly as unwired_ring_tick would have — absolute
  // stamps, raw grams (cup on the untared scale) — covering an 11 s quiet
  // baseline, then lever-on at now-shot_ms (9 s by default), flow onset (first
  // drip) 3 s later, a ~2 g/s pour since. Then run the handoff the
  // entering-brew branch runs at detection. A longer shot_ms parks the plot
  // past the 15 s window so the growth styles render squeezed.
  // The sim's lv_tick is nearly 0 at render time, so these absolute stamps
  // wrap negative — fine: every consumer diffs them modularly, exactly like a
  // device tick rollover mid-ring.
  const uint32_t now = lv_tick_get();
  const float baseline = 315.2f;
  const uint32_t t_lever = now - shot_ms, t_onset = t_lever + 3000;
  const uint32_t span_ms = shot_ms + 11000;  // 20 s at the default
  int kN = static_cast<int>(span_ms / 100);  // the ring's 100 ms cadence
  if (kN > ui::HomeWidgets::kShotCap) kN = ui::HomeWidgets::kShotCap;
  for (int i = 0; i < kN; ++i) {
    const uint32_t t = now - span_ms + static_cast<uint32_t>(i + 1) * 100;
    const int32_t since_onset = static_cast<int32_t>(t - t_onset);
    home_.shot_ts[i] = t;
    home_.shot_weights[i] =
        baseline +
        (since_onset > 0 ? 2.0f * static_cast<float>(since_onset) / 1000.0f : 0.0f);
    home_.shot_flows[i] = since_onset > 0 ? 2.0f : 0.0f;
  }
  home_.shot_n = kN;
  home_.shot_head = kN % ui::HomeWidgets::kShotCap;
  home_.unwired_ring = true;
  ui::enter_shot_plot_live(home_, t_lever, 3000, baseline);
}

namespace {
// A finished shot's yield and average flow, shared by the review legend and
// the stored record so the two cannot drift.
float shot_yield_g(const core::BrewSnapshot& b, const core::ScaleSnapshot& s) {
  return s.weight_g - core::shot_tare_g(b);
}
float shot_avg_gps(float yield_g, uint32_t shot_ms) {
  return shot_ms > 0 ? yield_g / (static_cast<float>(shot_ms) / 1000.0f) : 0.0f;
}
}  // namespace

void App::pump_scale_chart() {
  if (scale_ == nullptr) return;

  // Sweep the flow graph left->right by wall-clock time (smooth regardless of the
  // sample rate); flow is derived from the streamed weight. Cheap no-op without a graph.
  const core::ScaleSnapshot snap = scale_->snapshot();

  // Shot lifecycle -> graph: clear the plot when a shot starts (it records exactly
  // one shot), freeze it during review (no ticking = the trace stays put), resume
  // after. The weight readout freezes with it, so pulling the cup during review
  // doesn't wipe the final weight off the display; it goes live again on reset.
  bool graph_frozen = false;
  const bool have_brew = brew_ != nullptr;
  core::BrewSnapshot bsnap{};
  if (have_brew) {
    bsnap = brew_->snapshot();
    // A user pause never outlives the live sweep: a shot (started or
    // detected) takes the graph back at once, before the shot plot begins.
    if (graph_paused_at_ms_ != 0 && bsnap.phase != core::ShotPhase::kIdle)
      end_graph_pause("shot");
    // A paddle flip swallowed during review: point the user at the Reset
    // button (the flip did NOT start the machine — see BrewController).
    if (bsnap.review_reject_seq != brew_reject_seen_) {
      brew_reject_seen_ = bsnap.review_reject_seq;
      ui::flash_shot_button(home_);
    }
    // A paddle flip refused because the armed mode needs the scale (Auto shot
    // / Shot detect with no scale connected): the machine stayed off — say
    // why, on every layout (compact has no shot button to flash). The click
    // gives the flip an audible acknowledgement too.
    if (bsnap.scale_refuse_seq != scale_refuse_seen_) {
      scale_refuse_seen_ = bsnap.scale_refuse_seq;
      ui::play_button_press();
      char tb[128];
      std::snprintf(tb, sizeof(tb),
                    "Shot not started: %s needs the %s. Switch to Manual mode "
                    "to pull without one, or connect a scale.",
                    bsnap.mode == core::ShotMode::kAuto ? "Auto shot" : "Shot detect",
                    bench_saved() ? "espresso scale" : "scale");
      show_toast(tb);
    }
    // A real paddle flip arrived while "Wired paddle" is off (once per boot):
    // the harness is evidently fitted, so say where the switch is. The flip
    // was relayed to the machine regardless; this only names what's missing.
    if (bsnap.wired_hint_seq != wired_hint_seen_) {
      wired_hint_seen_ = bsnap.wired_hint_seq;
      show_toast("Paddle harness detected. Turn on Settings > Micra > Controls > "
                 "Wired paddle for the shot timer, Auto shot and cleaning.");
    }
    // The paddle breaker tripped: the sense input flickered on its own and
    // the controller has opened the drive line for good (see BrewController).
    // A modal, not a toast — this is a hardware fault the person has to look
    // at, and the paddle stays dead (or in copper on a Link) until they Reset.
    if (bsnap.paddle_trip_seq != paddle_trip_seen_) {
      paddle_trip_seen_ = bsnap.paddle_trip_seq;
      ui::play_button_press();
      show_breaker_modal();
    }
    // Stop-early signal (no auto-stop): fire the pill flash once per shot, on the
    // controller's latch going high (see BrewSnapshot::stop_hint).
    if (bsnap.stop_hint && !stop_hint_seen_) ui::flash_stop_hint(home_);
    stop_hint_seen_ = bsnap.stop_hint;
    const bool entering_brew =
        bsnap.phase == core::ShotPhase::kBrewing && shot_phase_ != core::ShotPhase::kBrewing;
    // A wired run that was no shot after all gives the dose it took back: the
    // coffee is still to be pulled. That is a run the paddle ended (or a cancel,
    // which clears the timer); a shot whose scale went away mid-pour still has
    // the line closed here and has spent it.
    if (bsnap.paddle_wired && shot_phase_ == core::ShotPhase::kBrewing &&
        bsnap.phase == core::ShotPhase::kIdle && (bsnap.shot_ms == 0 || !bsnap.brewing) &&
        dose_active()) {
      dose_.restore({shot_dose_g_, shot_dose_src_});
      shot_dose_g_ = 0.0f;
      shot_dose_src_ = core::DoseSource::kNone;
    }
    // The shot STARTING spends the pending dose: it is in the portafilter in
    // the machine by now. Kept for the record and the review chip.
    if (entering_brew) {
      const core::SpentDose spent = dose_active() ? dose_.take_for_shot() : core::SpentDose{};
      shot_dose_g_ = spent.grams;
      shot_dose_src_ = spent.source;
      review_out_g_ = 0.0f;
    }
    // A bench-only unit has no espresso scale to plot a shot from: its graph
    // keeps sweeping the bench weight and the shot plot never starts.
    if (entering_brew && home_.bench_only) {
      // nothing to plot
    } else if (entering_brew) {
      // A shot starting while the BENCH side of the swap card shows: snap
      // back to ESPRESSO so the shot (and its plot) is never hidden.
      if (home_.bench_side) ui::show_bench_side(home_, false);
      if (bsnap.paddle_wired) {
        // Dynamic-X plot owns the canvas for the shot.
        ui::begin_shot_plot(home_, core::shot_tare_g(bsnap));
        // A tare was sent only if the baseline isn't already confirmed (the scale
        // wasn't pre-tared): the old weight samples are then in pre-tare units and
        // must go. Pre-tared shots keep the history -> rate is live from t=0.
        if (!bsnap.baseline_set) ui::reset_flow_history(home_);
      } else {
        // Unwired: the detector confirmed retroactively — pin the shot's retro
        // start on the UI clock (shot_ms is running, so now - shot_ms IS the
        // backdated start incl. the preinfusion lead-in) and hand the always-on
        // ring to the live shot plot: back-filled from pre-detection history,
        // rebased to shot start and shot grams, then fed live exactly like a
        // wired shot.
        unwired_shot_t0_ = lv_tick_get() - bsnap.shot_ms;
        ui::enter_shot_plot_live(
            home_, unwired_shot_t0_,
            static_cast<uint32_t>(bsnap.detect_lead_in_s) * 1000u,
            bsnap.start_weight_g);
      }
      if (core::shot_untared(bsnap))
        last_weight_g_ = -10000.0f;  // force the readout onto the net convention
    } else if (bsnap.paddle_wired && core::shot_in_flight(bsnap) &&
               home_.flow_shot_plot && home_.shot_baseline_g != core::shot_tare_g(bsnap)) {
      // A cup placed, lifted or tared during a Manual shot.
      ui::rebase_shot_plot(home_, core::shot_tare_g(bsnap));
      last_weight_g_ = -10000.0f;
    } else if (home_.flow_shot_plot && bsnap.phase == core::ShotPhase::kIdle) {
      ui::end_shot_plot(home_);  // review dismissed/timed out -> live sweep
    } else if (bsnap.phase == core::ShotPhase::kReview &&
               shot_phase_ != core::ShotPhase::kReview) {
      if (bsnap.paddle_wired) {
        ui::finish_shot_plot(home_);  // flush the display lag before the freeze
      } else {
        if (home_.flow_shot_plot) {
          // The mid-shot handoff already rebased the ring (shot-relative
          // stamps, shot grams) — finish exactly like wired. Re-running
          // review_shot_plot would double-subtract the baseline and
          // double-shift the timestamps.
          ui::finish_shot_plot(home_);
        } else if (home_.bench_only) {
          // no espresso scale: nothing to repaint
        } else {
          // Handoff never happened (no canvas on this layout at detection):
          // the ring still holds absolute stamps and raw grams — one-shot,
          // shot-aligned repaint (through now, so the settle plateau shows).
          ui::review_shot_plot(
              home_, unwired_shot_t0_, lv_tick_get(),
              static_cast<uint32_t>(bsnap.detect_lead_in_s) * 1000u,
              bsnap.start_weight_g);
        }
      }
      // The frozen weight readout must agree with the plot: in an untared shot
      // the raw reading includes the cup — show the shot grams instead. The
      // sentinel forces the live writer to repaint the raw value on dismiss
      // even if the scale reading hasn't moved since the freeze.
      if (core::shot_untared(bsnap) && home_.scale_weight != nullptr && snap.connected) {
        char wb[16];
        std::snprintf(wb, sizeof(wb), "%.1f g",
                      static_cast<double>(snap.weight_g - bsnap.start_weight_g));
        lv_label_set_text(home_.scale_weight, wb);
        last_weight_g_ = -10000.0f;
      }
      // The legend's g/s becomes the shot's average for the review: the same
      // yield-over-shot-time figure capture_shot_record stores.
      // (Shown as "--" where there is nothing to average: no scale, no shot
      // time, or a cup lifted before the freeze. History keeps its own figure.)
      if (!home_.bench_only)
        ui::set_review_avg_flow(
            home_, snap.connected && bsnap.shot_ms > 0
                       ? shot_avg_gps(shot_yield_g(bsnap, snap), bsnap.shot_ms)
                       : -1.0f);
      capture_shot_record(bsnap, snap);  // after the freeze: rings are shot-relative
    }
    // The stop-early flash must not outlive the shot it belongs to: the user
    // already flipped the paddle (that's what ended it) — kill any remaining
    // pulses the moment the phase leaves kBrewing.
    if (shot_phase_ == core::ShotPhase::kBrewing &&
        bsnap.phase != core::ShotPhase::kBrewing) {
      ui::cancel_stop_flash(home_);
      // An aborted unwired shot flips the readout back from net to raw; the
      // sentinel forces that repaint even if the reading hasn't moved. (A
      // normal end goes to kSettling, where the net convention holds until
      // the review freeze writes its own sentinel. Harmless extra repaint
      // for wired shots.)
      last_weight_g_ = -10000.0f;
    }
    shot_phase_ = bsnap.phase;
    // Hold until the post-tare baseline is confirmed (the tare window's readings
    // are garbage — usually a ~200ms blink now); freeze during review. kSettling
    // keeps ticking so the drip tail settles to zero on-screen.
    if (core::shot_in_flight(bsnap) && !bsnap.baseline_set) {
      graph_frozen = true;
    } else if (bsnap.phase == core::ShotPhase::kReview) {
      graph_frozen = true;
    }
  }
  // The pause also ends on its own: after the Review hold time (one setting
  // for both freezes), when the idle screen comes up, or when the last scale
  // goes (the live graph blanks then, and a held one must not record the
  // outage as a flat line at the reconnect weight).
  if (graph_paused_at_ms_ != 0) {
    if (screensaver_on_) {
      end_graph_pause("idle screen");
    } else if (!snap.connected &&
               !(home_.bench_weights != nullptr && bench_snapshot().connected)) {
      // The same test flow_graph_tick blanks on: no scale with a series to draw.
      end_graph_pause("scale gone");
    } else if (lv_tick_get() - graph_paused_at_ms_ >=
               static_cast<uint32_t>(settings_.review_hold_s) * 1000u) {
      end_graph_pause("timeout");
    }
  }
  if (!graph_frozen) {
    // Under the screensaver, stop feeding the VISIBLE graph. Measured on the
    // 4.3C: it invalidated a fixed 622x137 band (85K px) EVERY frame while
    // completely hidden behind the opaque saver -- four times the lion's own
    // 20K, and the real reason the saver cost 128ms/frame. Skipping the draw
    // (rather than hiding the screen) removes the work instead of deferring it
    // to wake, where a redraw backlog cost ~5s.
    //
    // The capture ring keeps running regardless: an unwired shot detected just
    // after wake still needs its lead-in samples to exist.
    const bool feed_ring = have_brew && !bsnap.paddle_wired;
    if (screensaver_on_) {
      if (feed_ring) ui::unwired_ring_tick(home_, snap);
    } else if (home_.flow_shot_plot) {
      const core::ScaleSnapshot bench = bench_snapshot();
      ui::shot_plot_tick(home_, snap, bench_ != nullptr ? &bench : nullptr);
    } else {
      const core::ScaleSnapshot bench = bench_snapshot();
      ui::flow_graph_tick(home_, snap, bench_ != nullptr ? &bench : nullptr,
                          /*hold=*/graph_paused_at_ms_ != 0);
      if (feed_ring) ui::unwired_ring_tick(home_, snap);
    }
  }

  // Bench readout: redraw the moment its snapshot carries a new value (the
  // scale's own notify rate), like the espresso weight below — never frozen,
  // never net of anything.
  if (home_.bench_weight != nullptr && bench_ != nullptr) {
    const core::ScaleSnapshot b = bench_->snapshot();
    if (b.weight_g != last_bench_weight_g_ || b.connected != last_bench_connected_) {
      last_bench_weight_g_ = b.weight_g;
      last_bench_connected_ = b.connected;
      char wb[16];
      if (b.connected) std::snprintf(wb, sizeof(wb), "%.1f g", static_cast<double>(b.weight_g));
      else std::snprintf(wb, sizeof(wb), "-- g");
      lv_label_set_text(home_.bench_weight, wb);
    }
  }

  // Weight readout: redraw the moment the cached snapshot carries a new value, so
  // the display runs at the scale's own notify rate (the snapshot is just the last
  // BLE notify). lv_label_set_text no-ops when the formatted text is unchanged.
  // Frozen during review (like the graph and the stopped timer): the label holds
  // the settled final weight even if the cup is pulled. On dismiss the change
  // check sees live-vs-held differ and the readout resets with the rest.
  const bool weight_frozen = have_brew && bsnap.phase == core::ShotPhase::kReview;
  if (home_.scale_weight != nullptr && !weight_frozen &&
      (snap.weight_g != last_weight_g_ || snap.connected != last_scale_connected_)) {
    last_weight_g_ = snap.weight_g;
    last_scale_connected_ = snap.connected;
    // Untared shots show shot grams (net of the weight they started at) while
    // one runs/settles, matching the shot plot. The change check stays keyed on
    // the RAW reading (net differs by a constant); convention flips are forced
    // by the sentinel writes at shot start/end.
    const float shown =
        snap.weight_g - (have_brew && core::shows_net_weight(bsnap)
                             ? bsnap.start_weight_g
                             : 0.0f);
    char wb[16];
    if (snap.connected) std::snprintf(wb, sizeof(wb), "%.1f g", static_cast<double>(shown));
    else std::snprintf(wb, sizeof(wb), "-- g");
    lv_label_set_text(home_.scale_weight, wb);
  }

  // Shot timer: continuous (ms) value, so redraw on a fixed ~10 Hz cadence that
  // matches its 0.1 s display resolution — faster would render invisible changes.
  // Only while the ESP timer is the source (core::esp_shot_timer, shared with
  // update_home — unwired with detection off shows the scale's own timer).
  if (have_brew && core::esp_shot_timer(bsnap) && home_.shot_timer_label != nullptr) {
    const uint32_t t = lv_tick_get();
    if (t - scale_readout_tick_ >= 100) {
      scale_readout_tick_ = t;
      char sb[16];
      std::snprintf(sb, sizeof(sb), "%.1f s", static_cast<double>(bsnap.shot_ms) / 1000.0);
      lv_label_set_text(home_.shot_timer_label, sb);
    }
  }
}

void App::start_scan() {
  if (provisioner_ == nullptr) return;
  provisioner_->start_scan();
  settings_.last_count = -1;  // force the list to rebuild on next refresh
}

void App::save_scanned(int index) {
  if (provisioner_ == nullptr) return;
  const std::vector<core::ScanResult> results = provisioner_->scan_results();
  if (index < 0 || index >= static_cast<int>(results.size())) return;

  provisioner_->save_device(results[index]);  // saved; no token yet -> NeedsToken
  show_token_modal(/*fetch_failed=*/false);    // prompt the user to enter a token
}

void App::forget() {
  if (provisioner_ == nullptr) return;
  provisioner_->forget();
  settings_.last_count = -1;  // force a refresh of the settings view
}

void App::toggle_connection() {
  if (provisioner_ == nullptr) return;
  provisioner_->set_connect_enabled(!provisioner_->connect_enabled());
  update_settings_view();  // reflect the new label/colour immediately
}

lv_obj_t* App::open_modal(const char* title, const char* body) {
  lv_obj_t* card = open_modal_card(title);

  const bool modal_compact = is_compact(screen_);
  lv_obj_t* b = lv_label_create(card);
  lv_label_set_text(b, body);
  lv_obj_set_width(b, lv_pct(100));
  lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(b, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(b, ui::font_dp(modal_compact ? 14 : 16), 0);
  return card;
}

lv_obj_t* App::modal_button_row(lv_obj_t* card) {
  // Buttons side by side where they fit — stacked buttons sit too close and
  // invite fat-fingering the wrong one. Compact (2") keeps the column.
  if (is_compact(screen_)) return card;
  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, ui::dp(12), 0);
  return row;
}

lv_obj_t* App::open_modal_card(const char* title) {
  close_modal();
  lv_obj_t* bg = lv_obj_create(lv_layer_top());  // full-screen dimmed overlay
  lv_obj_remove_style_all(bg);
  lv_obj_set_size(bg, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(bg, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(bg, LV_OPA_70, 0);
  modal_ = bg;
  // Hide the underlying UI while the modal is up: it's fully covered by the
  // overlay anyway, and not rendering interactive background widgets avoids a
  // pathological LVGL redraw loop (and saves work — nothing behind is visible).
  if (tabview_ != nullptr) lv_obj_add_flag(tabview_, LV_OBJ_FLAG_HIDDEN);

  lv_obj_t* card = lv_obj_create(bg);
  lv_obj_set_width(card, lv_pct(88));
  lv_obj_set_height(card, LV_SIZE_CONTENT);
  lv_obj_center(card);
  lv_obj_set_style_bg_color(card, lv_color_hex(ui::theme::card()), 0);
  lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(card, ui::dp(14), 0);
  lv_obj_set_style_pad_row(card, ui::dp(10), 0);

  // Larger faces on the non-compact tiers: the WiFi/token instructions carry
  // an SSID + URL the user has to read across the room while holding a phone.
  const bool modal_compact = is_compact(screen_);
  lv_obj_t* t = lv_label_create(card);
  lv_label_set_text(t, title);
  // Full width, wrapped and centred: a long title (an update's beta tag on
  // the 2-inch) wraps inside the card instead of running past its edges.
  lv_obj_set_width(t, lv_pct(100));
  lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(t, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(t, ui::font_dp(modal_compact ? 20 : 24), 0);
  return card;
}

// Setup-portal instructions: a scannable WIFI: join QR next to the manual
// steps (kept for anyone who prefers to type — the ssid/url text is the same
// as before the QR existed). Scanning joins the phone to the AP; the captive
// portal DNS then pops the setup page on its own.
lv_obj_t* App::open_join_modal(const char* title, const char* ssid,
                               const char* url, const char* then_line) {
  lv_obj_t* card = open_modal_card(title);
  const bool compact = is_compact(screen_);

  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, ui::dp(compact ? 10 : 16), 0);

  // Standard WiFi-join QR payload (open network). The fixed SSID has no
  // chars that need the format's escaping.
  char wifi[64];
  std::snprintf(wifi, sizeof(wifi), "WIFI:T:nopass;S:%s;;", ssid);
  lv_obj_t* qr = lv_qrcode_create(row);
  lv_qrcode_set_size(qr, ui::dp(compact ? 92 : 128));
  lv_qrcode_set_dark_color(qr, lv_color_black());
  lv_qrcode_set_light_color(qr, lv_color_white());
  lv_qrcode_update(qr, wifi, std::strlen(wifi));
  // Light border = the quiet zone scanners need to find the code on the
  // dark card (the documented lv_qrcode approach).
  lv_obj_set_style_border_color(qr, lv_color_white(), 0);
  lv_obj_set_style_border_width(qr, ui::dp(6), 0);

  // No em-dash: the Montserrat builds only cover ASCII. Compact gets terse
  // copy — the full text wraps to ~8 lines beside the QR and overflows 240px.
  char body[256];
  if (compact) {
    std::snprintf(body, sizeof(body), "Scan to join, or connect to:\n%s\n%s\n%s",
                  ssid, url, then_line);
  } else {
    // The captive page usually pops up on its own after the QR join, but not
    // always (phone-side probe timing), so the address is the fallback for
    // BOTH paths, not just the manual-join one.
    std::snprintf(body, sizeof(body),
                  "Scan with your phone's camera to join. If the setup page "
                  "doesn't open by itself, open: %s\n\nOr join WiFi: %s\n"
                  "and open the same address.\n%s",
                  url, ssid, then_line);
  }
  lv_obj_t* b = lv_label_create(row);
  lv_label_set_text(b, body);
  lv_obj_set_flex_grow(b, 1);
  lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_set_style_text_color(b, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(b, ui::font_dp(compact ? 14 : 16), 0);
  return card;
}

void App::close_modal() {
  if (umbra_pair_timer_ != nullptr) {
    lv_timer_delete(umbra_pair_timer_);
    umbra_pair_timer_ = nullptr;
  }
  umbra_pair_prompt_ = false;
  if (umbra_hold_timer_ != nullptr) {  // prompt left inside its grace period
    lv_timer_delete(umbra_hold_timer_);
    release_umbra_hold();
  }
  if (log_timer_ != nullptr) {  // log viewer: stop tailing before the widgets go
    lv_timer_delete(log_timer_);
    log_timer_ = nullptr;
  }
  log_box_ = nullptr;
  log_label_ = nullptr;
  // NOTE: reboot_timer_ is deliberately NOT torn down here. Once a restore has
  // replaced NVS the reboot is mandatory — the running app still holds the old
  // values in RAM — so the hold must survive anything that closes the notice
  // early (another modal opening over it, a theme rebuild).
  backup_wifi_switch_ = nullptr;  // all three live on the backup modal's card
  backup_token_switch_ = nullptr;
  backup_note_ = nullptr;
  if (modal_ != nullptr) {
    lv_obj_delete(modal_);
    modal_ = nullptr;
  }
  if (tabview_ != nullptr) lv_obj_remove_flag(tabview_, LV_OBJ_FLAG_HIDDEN);  // reveal the UI
  wifi_setup_shown_ = false;
}

// Settings > "Lock display for cleaning": a full-screen opaque overlay on the
// top layer swallows every touch for kCleanLockSecs so the glass can be wiped
// without pressing buttons. Auto-dismisses; there is deliberately no way to
// end it early by touch.
void App::start_clean_lock() {
  if (clean_lock_overlay_ != nullptr) return;  // already locked

  lv_obj_t* bg = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(bg);
  lv_obj_set_size(bg, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(bg, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, 0);
  lv_obj_add_flag(bg, LV_OBJ_FLAG_CLICKABLE);  // eat touches (remove_style_all cleared it)
  lv_obj_set_flex_flow(bg, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(bg, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(bg, ui::dp(8), 0);
  clean_lock_overlay_ = bg;
  // Nothing behind the opaque overlay is visible; don't render it (same
  // reasoning as open_modal).
  if (tabview_ != nullptr) lv_obj_add_flag(tabview_, LV_OBJ_FLAG_HIDDEN);

  const bool compact = is_compact(screen_);
  lv_obj_t* t = lv_label_create(bg);
  lv_label_set_text(t, "Cleaning");
  lv_obj_set_style_text_color(t, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(t, ui::font_dp(compact ? 20 : 24), 0);

  clean_lock_count_ = lv_label_create(bg);
  lv_obj_set_style_text_color(clean_lock_count_, lv_color_hex(ui::theme::accent()), 0);
  lv_obj_set_style_text_font(clean_lock_count_, ui::font_dp(compact ? 40 : 48), 0);

  lv_obj_t* hint = lv_label_create(bg);
  lv_label_set_text(hint, "Touch disabled");
  lv_obj_set_style_text_color(hint, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(hint, ui::font_dp(compact ? 14 : 16), 0);

  clean_lock_t0_ = lv_tick_get();
  clean_lock_shown_s_ = -1;
  clean_lock_tick();  // paint "30" now, not a timer period later
  clean_lock_timer_ = lv_timer_create(on_clean_lock_timer, 250, this);
}

void App::clean_lock_tick() {
  if (clean_lock_overlay_ == nullptr) return;
  const uint32_t elapsed_ms = lv_tick_elaps(clean_lock_t0_);
  if (elapsed_ms >= static_cast<uint32_t>(kCleanLockSecs) * 1000u) {
    end_clean_lock();
    return;
  }
  const int remaining = kCleanLockSecs - static_cast<int>(elapsed_ms / 1000u);
  if (remaining != clean_lock_shown_s_) {
    clean_lock_shown_s_ = remaining;
    lv_label_set_text_fmt(clean_lock_count_, "%d", remaining);
  }
}

void App::end_clean_lock() {
  if (clean_lock_timer_ != nullptr) {
    lv_timer_delete(clean_lock_timer_);
    clean_lock_timer_ = nullptr;
  }
  if (clean_lock_overlay_ != nullptr) {
    lv_obj_delete(clean_lock_overlay_);
    clean_lock_overlay_ = nullptr;
    clean_lock_count_ = nullptr;
  }
  // Reveal the UI again — unless a modal is up (it hides/reveals on its own).
  if (tabview_ != nullptr && modal_ == nullptr)
    lv_obj_remove_flag(tabview_, LV_OBJ_FLAG_HIDDEN);
}

// --- Backflush cleaning (Settings > Micra) ---------------------------------
// A full-screen mode like the cleaning lock, but interactive: it prompts for
// the blind filter, runs core's pulse sequence, and shows the cycle/countdown.
// The sequence itself lives in BrewController — this only starts, cancels, and
// reports it, so a UI teardown can never leave the group running.

void App::open_backflush() {
  if (brew_ == nullptr || bf_overlay_ != nullptr) return;
  close_modal();  // never stack this over another overlay

  const bool compact = is_compact(screen_);
  const bool xl = is_xl(screen_);
  const lv_font_t* body_font = ui::font_dp(compact ? 14 : xl ? 24 : 18);
  const lv_font_t* btn_font = ui::font_dp(compact ? 14 : xl ? 24 : 20);
  const int btn_h = ui::dp(compact ? 38 : xl ? 72 : 54);

  lv_obj_t* bg = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(bg);
  lv_obj_set_size(bg, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(bg, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, 0);
  lv_obj_add_flag(bg, LV_OBJ_FLAG_CLICKABLE);  // swallow taps outside the buttons
  lv_obj_set_flex_flow(bg, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(bg, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_all(bg, ui::dp(compact ? 10 : 24), 0);
  lv_obj_set_style_pad_row(bg, ui::dp(compact ? 6 : 12), 0);
  bf_overlay_ = bg;
  // Nothing behind an opaque overlay is visible; don't render it (same
  // reasoning as open_modal / the cleaning lock).
  if (tabview_ != nullptr) lv_obj_add_flag(tabview_, LV_OBJ_FLAG_HIDDEN);

  lv_obj_t* title = lv_label_create(bg);
  lv_label_set_text(title, "Backflush cleaning");
  lv_obj_set_style_text_color(title, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(title, ui::font_dp(compact ? 20 : xl ? 36 : 28), 0);

  // Cycle counter + phase countdown: the whole point of the running screen, so
  // they get the biggest type on it.
  bf_cycle_label_ = lv_label_create(bg);
  lv_obj_set_style_text_color(bf_cycle_label_, lv_color_hex(ui::theme::accent()), 0);
  lv_obj_set_style_text_font(bf_cycle_label_, ui::font_dp(compact ? 24 : xl ? 48 : 40), 0);

  bf_phase_label_ = lv_label_create(bg);
  lv_obj_set_style_text_color(bf_phase_label_, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(bf_phase_label_, ui::font_dp(compact ? 16 : xl ? 28 : 22), 0);

  bf_msg_ = lv_label_create(bg);
  lv_obj_set_width(bf_msg_, lv_pct(compact ? 96 : 80));
  lv_label_set_long_mode(bf_msg_, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(bf_msg_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(bf_msg_, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(bf_msg_, body_font, 0);

  lv_obj_t* row = lv_obj_create(bg);
  lv_obj_remove_style_all(row);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, ui::dp(compact ? 8 : 16), 0);
  lv_obj_set_style_pad_top(row, ui::dp(compact ? 4 : 10), 0);

  auto big_button = [&](const char* text, uint32_t color, lv_event_cb_t cb,
                        lv_obj_t** out_label) {
    lv_obj_t* b = ui::make_button(row);
    lv_obj_set_height(b, btn_h);
    lv_obj_set_style_pad_hor(b, ui::dp(compact ? 14 : 28), 0);
    lv_obj_set_style_radius(b, ui::dp(12), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, this);
    lv_obj_t* l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(l, btn_font, 0);
    lv_obj_center(l);
    if (out_label != nullptr) *out_label = l;
    return b;
  };
  bf_go_btn_ = big_button("Go", ui::theme::accent(), on_backflush_go, &bf_go_label_);
  bf_cancel_btn_ = big_button("Cancel", ui::theme::alert(), on_backflush_cancel, nullptr);
  // Back always leaves the mode (stopping the sequence on its way out), so the
  // user is never trapped on this screen.
  bf_back_btn_ = big_button("Back", ui::theme::rail(), on_backflush_back, nullptr);

  // Reopening while a sequence runs (left and came back) picks it up live.
  bf_state_ = brew_->snapshot().backflush_active ? kBackflushRunning : kBackflushPrompt;
  if (bf_timer_ == nullptr) bf_timer_ = lv_timer_create(on_backflush_timer, 250, this);
  backflush_tick();  // paint the initial state now, not a tick later
}

void App::close_backflush() {
  if (brew_ != nullptr) brew_->cancel_backflush();  // never leave it running
  if (bf_timer_ != nullptr) {
    lv_timer_delete(bf_timer_);
    bf_timer_ = nullptr;
  }
  if (bf_overlay_ != nullptr) {
    lv_obj_delete(bf_overlay_);
    bf_overlay_ = nullptr;
    bf_msg_ = bf_cycle_label_ = bf_phase_label_ = nullptr;
    bf_go_btn_ = bf_go_label_ = bf_cancel_btn_ = bf_back_btn_ = nullptr;
  }
  if (tabview_ != nullptr && modal_ == nullptr)
    lv_obj_remove_flag(tabview_, LV_OBJ_FLAG_HIDDEN);
}

void App::backflush_go() {
  if (brew_ == nullptr) return;
  if (brew_->snapshot().paddle_tripped) {  // the breaker refuses every drive
    close_backflush();
    show_breaker_modal();
    return;
  }
  if (brew_->start_backflush()) bf_state_ = kBackflushRunning;
  backflush_tick();  // reflect the new state immediately
}

void App::backflush_cancel() {
  if (brew_ != nullptr) brew_->cancel_backflush();
  bf_state_ = kBackflushPrompt;  // back to the prompt, ready to run again
  backflush_tick();
}

void App::backflush_tick() {
  if (bf_overlay_ == nullptr || brew_ == nullptr) return;
  const core::BrewSnapshot b = brew_->snapshot();

  // The sequence ending on its own while we're showing "running" is either
  // completion or a takeover (a paddle flip, or the harness setting going off
  // mid-run) — the two deserve different words.
  if (bf_state_ == kBackflushRunning && !b.backflush_active)
    bf_state_ = b.backflush_done ? kBackflushDone : kBackflushAborted;

  char cycle[32] = "";
  char phase[40] = "";
  const char* msg = "";
  const bool running = bf_state_ == kBackflushRunning;

  switch (bf_state_) {
    case kBackflushRunning:
      std::snprintf(cycle, sizeof(cycle), "Cycle %d of %d", b.backflush_cycle,
                    core::kBackflushCycles);
      std::snprintf(phase, sizeof(phase), "%s  %us",
                    b.backflush_on ? "Running" : "Pause",
                    static_cast<unsigned>((b.backflush_phase_ms + 999) / 1000));
      msg = "Leave the portafilter in place until the cycles finish.";
      break;
    case kBackflushDone:
      msg = "Backflush complete.\nRinse the basket, then run it again with "
            "plain water to clear any detergent.";
      break;
    case kBackflushAborted:
      msg = "Backflush stopped: the paddle was used, or the wired-paddle "
            "setting changed.";
      break;
    case kBackflushPrompt:
    default:
      if (!b.relay) {
        msg = "Backflushing needs the paddle harness. Turn on Wired paddle in "
              "Micra settings first.";
      } else if (!b.clean_ready) {
        msg = "Turn the machine on (and finish any shot) first.";
      } else {
        // Pulse length follows the Auto flush setting, so spell out what THIS
        // machine will actually do. Plain ASCII punctuation only: the bundled
        // Montserrat subset has no em-dash (it renders as a missing-glyph box).
        const uint32_t on_ms = core::flush_run_ms(b.flush_s);
        static char prompt[220];
        std::snprintf(prompt, sizeof(prompt),
                      "Fit the blind filter with cleaning detergent, then tap "
                      "Go.\n\n%d cycles of %us on, %us off. About %us total.\n"
                      "Pulse length follows Auto flush.",
                      core::kBackflushCycles,
                      static_cast<unsigned>(on_ms / 1000),
                      static_cast<unsigned>(core::kBackflushOffMs / 1000),
                      static_cast<unsigned>(core::kBackflushCycles *
                                            (on_ms + core::kBackflushOffMs) / 1000));
        msg = prompt;
      }
      break;
  }

  // Empty labels still occupy a line box; hide them so the idle screens don't
  // carry a gap where the running readout goes.
  auto set_or_hide = [](lv_obj_t* label, const char* text) {
    if (text[0] == '\0') {
      lv_obj_add_flag(label, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_label_set_text(label, text);
      lv_obj_remove_flag(label, LV_OBJ_FLAG_HIDDEN);
    }
  };
  set_or_hide(bf_cycle_label_, cycle);
  set_or_hide(bf_phase_label_, phase);
  lv_label_set_text(bf_msg_, msg);

  // Go and Cancel swap places by state; Back is always available.
  if (running) {
    lv_obj_add_flag(bf_go_btn_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(bf_cancel_btn_, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_remove_flag(bf_go_btn_, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(bf_cancel_btn_, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(bf_go_label_,
                      bf_state_ == kBackflushPrompt ? "Go" : "Run again");
    set_clickable(bf_go_btn_, b.clean_ready);
  }
}

void App::toggle_manual_flush() {
  if (brew_ == nullptr) return;
  if (brew_->snapshot().paddle_tripped) {  // the breaker refuses every drive
    show_breaker_modal();
    return;
  }
  brew_->toggle_manual_flush();
  refresh();  // flip the button to Stop (or back) now, not at the next 2 Hz tick
}

// Spinner shown while the pairing-mode token read runs (gives "it's working"
// feedback). Replaced by success (Home) or the token-choice modal on failure.
// Token-setup prompt: the machine's BLE token is issued by the La Marzocco cloud
// (get it with the lmtoken app) — it can't be read off the machine — so the only
// path is to enter it over WiFi. fetch_failed is kept for call-site symmetry.
void App::show_token_modal(bool /*fetch_failed*/) {
  lv_obj_t* card = open_modal(
      "Set up token",
      "This machine needs its Bluetooth token. Get it with the lmtoken app, "
      "then enter it over WiFi.");
  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_width(row, lv_pct(100));
  lv_obj_set_height(row, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  modal_button(row, "Enter token", ui::theme::accent(), on_token_wifi, this);
  modal_button(row, "Cancel", ui::theme::rail(), on_token_cancel, this);
}

void App::show_wifi_modal() {
  lv_obj_t* card =
      open_join_modal("Enter token over WiFi", provisioner_->setup_ssid(),
                      provisioner_->setup_url(), "then paste your token");
  modal_button(card, "Cancel", ui::theme::rail(), on_wifi_cancel, this);
  wifi_setup_shown_ = true;
}

void App::show_breaker_modal() {
  const core::PaddleWiring w =
      brew_ != nullptr ? brew_->snapshot().paddle_wiring : core::PaddleWiring::kAuto;
  const char* handed =
      w == core::PaddleWiring::kLink
          ? "The paddle has been handed back to the machine, which works as stock."
          : w == core::PaddleWiring::kCable
                ? "The paddle is dead until you reset."
                : "On an Apollo Link the paddle has been handed back to the machine, "
                  "which works as stock; on the opto cable the paddle is dead until "
                  "reset.";
  char body[560];
  std::snprintf(body, sizeof(body),
                "Apollo saw its paddle input flickering on its own: a possible GPIO or "
                "wiring fault. The paddle drive is switched off and every flush and "
                "cleaning cycle is refused until you reset it. %s\n\n"
                "Check the paddle wiring (the wiring guide's \"The sense RC\"), then tap "
                "Reset and watch the next few shots. It trips again at once if the "
                "flicker continues.",
                handed);
  lv_obj_t* card = open_modal("Paddle disconnected", body);
  modal_button(modal_button_row(card), "Reset", ui::theme::accent(), on_breaker_reset, this);
}

void App::reset_paddle_breaker() {
  if (brew_ != nullptr) brew_->reset_paddle_breaker();
  close_modal();
}

void App::open_token_setup() { show_token_modal(/*fetch_failed=*/false); }

void App::start_token_setup() {
  if (provisioner_ == nullptr) return;
  close_modal();
  provisioner_->start_token_setup();
  show_wifi_modal();
}

void App::cancel_token_setup() {
  if (provisioner_ != nullptr) provisioner_->stop_token_setup();
  close_modal();
}

void App::set_wifi_enabled(bool on) {
  if (network_ != nullptr) network_->set_enabled(on);
  update_settings_view();  // refresh the status line right away
}

void App::show_wifi_setup_modal() {
  if (network_ == nullptr) return;
  lv_obj_t* card =
      open_join_modal("Set up WiFi", network_->setup_ssid(), network_->setup_url(),
                      "then enter your home network name + password");
  modal_button(card, "Cancel", ui::theme::rail(), on_wifi_setup_cancel, this);
  wifi_portal_shown_ = true;
}

void App::start_wifi_setup() {
  if (network_ == nullptr) return;
  close_modal();
  network_->begin_setup_portal();
  show_wifi_setup_modal();
}

void App::cancel_wifi_setup() {
  if (network_ != nullptr) network_->stop_setup_portal();
  wifi_portal_shown_ = false;
  close_modal();
}

void App::forget_wifi() {
  if (network_ != nullptr) network_->forget();
  update_settings_view();  // syncs the enable switch off too
}

void App::timezone_select(int index) {
  if (network_ == nullptr || index < 0 || index >= ui::kTimezoneCount) return;
  network_->set_timezone(ui::kTimezones[index].posix);
}

void App::set_ntp_enabled(bool on) {
  if (network_ != nullptr) network_->set_ntp_enabled(on);
}

void App::dismiss_modal() { close_modal(); }

void App::select_settings_section(int section) {
  commit_temp_edits();  // write pending edits from the section we're leaving
  settings_select_section(settings_, section);
  if (section == kSectionDeviceTime) seed_time_controls();  // show the current time
}

void App::settings_tab_pressed() {
  settings_tab_was_active_ = tabview_ != nullptr && lv_tabview_get_tab_active(tabview_) == 1;
}

void App::settings_tab_clicked() {
  if (!settings_tab_was_active_) return;  // arriving from another tab keeps its place
  settings_tab_was_active_ = false;
  if (settings_.menu == nullptr ||
      lv_menu_get_cur_main_page(settings_.menu) == settings_.root_page)
    return;
  commit_temp_edits();  // leaving a leaf page, same as Back or a tab switch
  settings_go_root(settings_);
}

void App::select_stats_section(int section) {
  stats_select_section(stats_, section);
  update_stats_view();
}

void App::set_history_filter(int year_month) {
  if (year_month == stats_.history_filter_ym) return;
  stats_.history_filter_ym = year_month;
  update_history_view();
}

void App::update_history_view() {
  if (shots_ == nullptr || stats_.history_box == nullptr) return;

  // Prerequisites: storage and a real calendar date (records are stamped from
  // now_unix). Without either, the section is a how-to card instead of data.
  if (!shots_->available()) {
    // Distinguish "empty slot" from "card we can't use" — the store probes
    // an unmountable card's boot sector and names its filesystem.
    const core::StorageInfo si = shots_->storage();
    if (si.state == core::MediumState::kBadFormat) {
      char msg[160];
      std::snprintf(msg, sizeof(msg),
                    "This SD card is %s-formatted, which isn't supported.\n"
                    "Reformat it as FAT32 to record shot history.",
                    si.fs_type[0] != '\0' && si.fs_type[0] != '?'
                        ? si.fs_type
                        : "not FAT32");
      ui::history_show_guidance(stats_, msg);
    } else {
      ui::history_show_guidance(
          stats_,
          si.state == core::MediumState::kRemoved || si.state == core::MediumState::kUnmounted
              ? "The SD card is not mounted.\n"
                "Settings > Apollo > Storage > Mount brings it back."
              : "Insert a FAT32-formatted SD card, then Settings > Apollo > Storage > Mount\n"
                "(or restart) to record shot history. Each shot is saved with its graph.");
    }
    return;
  }
  // An unset clock does NOT block viewing — stored shots carry their own
  // timestamps (NTP can take minutes after a cold boot). It only blocks
  // CAPTURE (which gates on now_unix itself); the footer says so below.
  const core::WallTime now_wall = clock_ != nullptr ? clock_->now() : core::WallTime{};
  ui::history_show_content(stats_);

  const int64_t now_unix = clock_ != nullptr ? clock_->now_unix() : 0;
  const core::ShotStats st = shots_->stats(now_unix);
  char b[24];
  std::snprintf(b, sizeof(b), "%d", st.total);
  lv_label_set_text(stats_.hist_stat_total, b);
  // After a stats reset the Total card says so ("Since 6/15/26") — the list
  // below still shows everything, only the headline numbers restarted.
  if (stats_.hist_stat_total_cap != nullptr) {
    const int64_t since = shots_->stats_since();
    if (since > 0) {
      const time_t t = static_cast<time_t>(since);
      struct tm tm;
      localtime_r(&t, &tm);
      char cap[20];
      std::snprintf(cap, sizeof(cap), "Since %d/%d/%02d", tm.tm_mon + 1,
                    tm.tm_mday, (tm.tm_year + 1900) % 100);
      lv_label_set_text(stats_.hist_stat_total_cap, cap);
    } else {
      lv_label_set_text(stats_.hist_stat_total_cap,
                        is_compact(screen_) ? "Shots" : "Total shots");
    }
  }
  if (st.acc_lifetime_pct > 0.0f)
    std::snprintf(b, sizeof(b), "%.1f%%", static_cast<double>(st.acc_lifetime_pct));
  else
    std::snprintf(b, sizeof(b), "-");
  lv_label_set_text(stats_.hist_stat_life, b);
  if (st.acc_30d_pct > 0.0f)
    std::snprintf(b, sizeof(b), "%.1f%%", static_cast<double>(st.acc_30d_pct));
  else
    std::snprintf(b, sizeof(b), "-");
  lv_label_set_text(stats_.hist_stat_30, b);

  // Footer center: normally the browse URL (only while the station is
  // connected — the IP means nothing otherwise). An unset clock takes the
  // slot over as a warning: new shots are NOT being recorded until it's set.
  if (stats_.history_url_label != nullptr) {
    if (!now_wall.date_valid) {
      lv_label_set_text(stats_.history_url_label,
                        "Clock not set - new shots won't be saved");
      lv_obj_set_style_text_color(stats_.history_url_label,
                                  lv_color_hex(ui::theme::alert()), 0);
    } else if (network_ != nullptr &&
               network_->status() == core::NetState::Connected &&
               network_->ip()[0] != '\0') {
      char url[48];
      std::snprintf(url, sizeof(url), "View at http://%s", network_->ip());
      lv_label_set_text(stats_.history_url_label, url);
      lv_obj_set_style_text_color(stats_.history_url_label,
                                  lv_color_hex(ui::theme::muted()), 0);
    } else {
      lv_label_set_text(stats_.history_url_label, "");
    }
    lv_obj_align(stats_.history_url_label, LV_ALIGN_CENTER, 0, 0);  // re-center
  }

  // Capacity footer (updates every pass — the cache is cheap to read). FULL
  // is loud: saves are being dropped and the user should know why.
  if (stats_.history_sd_label != nullptr) {
    const core::StorageInfo si = shots_->storage();
    if (si.total_bytes == 0) {
      lv_label_set_text(stats_.history_sd_label, "");
    } else if (si.full) {
      lv_label_set_text(stats_.history_sd_label,
                        "SD card FULL - shots are not being saved");
      lv_obj_set_style_text_color(stats_.history_sd_label,
                                  lv_color_hex(ui::theme::alert()), 0);
    } else {
      char cap[64];
      auto fmt_gb = [](uint64_t bytes, char* out, size_t n) {
        if (bytes >= 1000000000ull)
          std::snprintf(out, n, "%.1f GB", static_cast<double>(bytes) / 1e9);
        else
          std::snprintf(out, n, "%u MB",
                        static_cast<unsigned>(bytes / 1000000ull));
      };
      char free_s[20], total_s[20];
      fmt_gb(si.free_bytes, free_s, sizeof(free_s));
      fmt_gb(si.total_bytes, total_s, sizeof(total_s));
      std::snprintf(cap, sizeof(cap), "SD card: %s free of %s", free_s, total_s);
      lv_label_set_text(stats_.history_sd_label, cap);
      lv_obj_set_style_text_color(stats_.history_sd_label,
                                  lv_color_hex(ui::theme::muted()), 0);
    }
    lv_obj_align(stats_.history_sd_label, LV_ALIGN_RIGHT_MID, 0, 0);
  }

  // Rebuild the month filter + rows only when the data or filter changed —
  // this runs on the 2 Hz refresh while the tab is visible.
  if (shots_->count() == hist_built_count_ &&
      stats_.history_filter_ym == hist_built_filter_)
    return;
  hist_built_count_ = shots_->count();
  hist_built_filter_ = stats_.history_filter_ym;

  // One pass over the summaries (paged, newest first): collect the distinct
  // months that have shots (for the calendar filter) and the rows matching
  // the active month. The row cap keeps LVGL's widget count sane; the month
  // filter is how a long history stays navigable without deep scrolling.
  constexpr int kMaxRows = 60;
  constexpr int kMaxMonths = 60;  // 5 years of distinct months — plenty
  constexpr int kPage = 16;
  const int filter_ym = stats_.history_filter_ym;
  int months[kMaxMonths];
  int n_months = 0;
  bool filter_month_seen = filter_ym == 0;
  core::ShotSummary page[kPage];
  int offset = 0, rows = 0;
  bool truncated = false;

  ui::history_clear_rows(stats_);
  for (;;) {
    const int n = shots_->list(page, kPage, offset);
    if (n == 0) break;
    offset += n;
    for (int i = 0; i < n; ++i) {
      const core::ShotSummary& s = page[i];
      const int ym = shot_month_key(s.unix_time);
      // Newest-first input keeps this ordered; dedupe against the last entry.
      if (n_months < kMaxMonths && (n_months == 0 || months[n_months - 1] != ym))
        months[n_months++] = ym;
      if (ym == filter_ym) filter_month_seen = true;

      if (filter_ym != 0 && ym != filter_ym) continue;
      if (rows >= kMaxRows) {
        truncated = true;
        continue;  // keep scanning: the month list needs the full history
      }
      char when[40];
      ui::format_shot_datetime(when, sizeof(when), s.unix_time,
                               clock_ != nullptr && clock_->use_24h(),
                               !is_compact(screen_));
      char result_txt[24], diff_txt[16], dur_txt[12], mode_txt[24];
      std::snprintf(dur_txt, sizeof(dur_txt), "%us",
                    static_cast<unsigned>((s.duration_ms + 500) / 1000));
      ui::format_shot_mode_tag(mode_txt, sizeof(mode_txt), s,
                               ui::shot_mode_tag_glyph_only(screen_));
      uint32_t diff_color = ui::theme::muted();
      if (s.target_g > 0.0f) {
        std::snprintf(result_txt, sizeof(result_txt), "%.1f/%.0fg",
                      static_cast<double>(s.final_g),
                      static_cast<double>(s.target_g));
        const float diff = s.final_g - s.target_g;
        std::snprintf(diff_txt, sizeof(diff_txt), "(%+.1f)",
                      static_cast<double>(diff));
        // At-a-glance verdict: within 2 g of target reads good, beyond warns.
        diff_color = (diff < 0 ? -diff : diff) <= 2.0f ? ui::theme::ok()
                                                       : ui::theme::warn();
      } else {
        std::snprintf(result_txt, sizeof(result_txt), "%.1fg",
                      static_cast<double>(s.final_g));
        diff_txt[0] = '\0';
      }
      char ratio_txt[12] = "";
      const float ratio = core::brew_ratio(s.final_g, s.dose_g);
      if (ratio > 0.0f)
        std::snprintf(ratio_txt, sizeof(ratio_txt), "1:%.1f", static_cast<double>(ratio));
      lv_obj_t* row = ui::history_add_row(stats_, when, mode_txt, ratio_txt, result_txt,
                                          diff_txt, diff_color, dur_txt,
                                          screen_);
      lv_obj_set_user_data(row, reinterpret_cast<void*>(static_cast<uintptr_t>(s.id)));
      lv_obj_add_event_cb(row, on_history_row, LV_EVENT_CLICKED, this);
      ++rows;
    }
  }

  // A filter pointing at a month that no longer exists falls back to All.
  if (!filter_month_seen) {
    stats_.history_filter_ym = 0;
    hist_built_filter_ = -1;  // force a rebuild on the next pass
  }

  // Calendar filter: "All" + one button per month with shots, newest first.
  ui::history_clear_filter_buttons(stats_);
  if (stats_.history_filter_list != nullptr) {
    lv_obj_t* all = ui::history_add_filter_button(
        stats_, "All", stats_.history_filter_ym == 0, screen_);
    if (all != nullptr) {
      lv_obj_set_user_data(all, nullptr);  // ym 0
      lv_obj_add_event_cb(all, on_history_filter, LV_EVENT_CLICKED, this);
    }
    for (int i = 0; i < n_months; ++i) {
      char label[16];
      std::snprintf(label, sizeof(label), "%s %d", kMonthNames[months[i] % 100 - 1],
                    months[i] / 100);
      lv_obj_t* btn = ui::history_add_filter_button(
          stats_, label, stats_.history_filter_ym == months[i], screen_);
      if (btn == nullptr) continue;
      lv_obj_set_user_data(btn,
                           reinterpret_cast<void*>(static_cast<uintptr_t>(months[i])));
      lv_obj_add_event_cb(btn, on_history_filter, LV_EVENT_CLICKED, this);
    }
  }

  if (rows == 0) {
    lv_obj_t* none = lv_label_create(stats_.history_list);
    lv_label_set_text(none, filter_ym == 0 ? "No shots recorded yet"
                                           : "No shots in this month");
    lv_obj_set_style_text_color(none, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(none, ui::font_dp(is_compact(screen_) ? 14 : 18), 0);
  } else if (truncated) {
    lv_obj_t* more = lv_label_create(stats_.history_list);
    lv_label_set_text(more, "Showing the latest 60");
    lv_obj_set_style_text_color(more, lv_color_hex(ui::theme::muted()), 0);
    lv_obj_set_style_text_font(more, ui::font_dp(is_compact(screen_) ? 12 : 14), 0);
    lv_obj_set_style_pad_ver(more, ui::dp(8), 0);
  }
}

void App::capture_shot_record(const core::BrewSnapshot& bsnap,
                              const core::ScaleSnapshot& snap) {
  if (shots_ == nullptr || !shots_->available()) return;
  const int64_t now_unix = clock_ != nullptr ? clock_->now_unix() : 0;
  if (now_unix == 0) return;  // no real date -> nothing sane to stamp

  if (shot_capture_ == nullptr) return;
  core::ShotRecord& r = *shot_capture_;
  r.n_samples = ui::export_shot_series(home_, r.samples,
                                       core::ShotRecord::kSampleCap);
  if (r.n_samples < 2) return;  // scale dark the whole shot -> nothing to keep

  // Net of the cup where the shot was not tared: the same convention as the
  // frozen review readout above.
  const float final_g = shot_yield_g(bsnap, snap);
  r.summary.id = 0;  // store-assigned
  r.summary.unix_time = now_unix;
  r.summary.duration_ms = bsnap.shot_ms;
  // Every recorded shot aimed at the target: Auto stopped on it, the others
  // showed the person when to.
  r.summary.target_g = bsnap.target_weight_g;
  r.summary.final_g = final_g;
  r.summary.avg_gps = shot_avg_gps(final_g, bsnap.shot_ms);
  r.summary.mode = bsnap.mode;
  r.summary.wired = bsnap.paddle_wired;
  r.summary.dose_g = shot_dose_g_;
  r.summary.dose_src = static_cast<uint8_t>(shot_dose_src_);
  review_out_g_ = final_g;  // the review chip shows the stored yield, frozen
  shots_->save(r);
  // The History list notices count() changed on its next visible refresh.
}

// --- Settings > Apollo > Backup ---------------------------------------------
// Settings live in NVS, which does not travel with the card the shot history is
// on: swap the hardware and every shot survives while every preference is lost.
// These two buttons copy the settings to the card and back. Both confirm, and
// both confirmations say the thing the user can't see: what plaintext lands on
// a card they may carry around, and that a restore REPLACES rather than merges.


void App::open_backup_modal() {
  if (backup_ == nullptr) return;
  const core::BackupInfo info = backup_->info();
  if (!info.medium_ready) {
    lv_obj_t* card = open_modal("No card", "Insert the memory card to back up "
                                           "your settings.");
    modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_backup_cancel, this);
    return;
  }

  // Both credentials default IN: the point of a backup is a replacement that
  // works. Either can be left out, and the warning above says why you might.
  backup_include_wifi_ = true;
  backup_include_token_ = true;
  const bool compact = is_compact(screen_);
  lv_obj_t* card = open_modal(
      "Back up settings?",
      compact ? "Written to the card as plain text - keep the card safe."
              : "Every setting is written to the card as Apollo2/settings.txt, "
                "in plain text. Anyone with the card can read what it holds.");

  // The switches sit IN the confirmation, not on the page behind it: the choice
  // is about what THIS write puts on the card, and it only means anything next
  // to the sentence explaining why you might say no.
  auto credential_switch = [&](const char* label, lv_event_cb_t cb) {
    lv_obj_t* row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_t* lbl = lv_label_create(row);
    lv_label_set_text(lbl, label);
    lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(lbl, ui::font_dp(compact ? 14 : 16), 0);
    lv_obj_t* sw = lv_switch_create(row);
    lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, this);
    return sw;
  };
  backup_wifi_switch_ = credential_switch("Include WiFi network", on_backup_wifi_switch);
  backup_token_switch_ =
      credential_switch("Include Micra pairing token", on_backup_token_switch);

  // One line under both switches, rewritten as they flip: it names what the
  // replacement will need setting up by hand (see update_backup_note).
  backup_note_ = lv_label_create(card);
  lv_obj_set_width(backup_note_, lv_pct(100));
  lv_label_set_long_mode(backup_note_, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(backup_note_, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(backup_note_, lv_color_hex(ui::theme::muted()), 0);
  lv_obj_set_style_text_font(backup_note_, ui::font_dp(compact ? 12 : 14), 0);
  update_backup_note();

  lv_obj_t* brow = modal_button_row(card);
  modal_button(brow, "Back up", ui::theme::accent(), on_backup_confirm, this);
  modal_button(brow, "Cancel", ui::theme::rail(), on_backup_cancel, this);
}

// Sim only: age the working notice past its floor so a render can show the
// outcome dialog without ticks having to pass.
void App::pose_backup_result() {
  backup_started_ms_ = lv_tick_get() - kWorkingFloorMs - 1;
  backup_result_poll();
}

// Hold expired: paint one last frame (the reboot can land mid-refresh
// otherwise) and go. A REAL reboot — the restored values are read at boot.
void App::reboot_after_restore() {
  reboot_timer_ = nullptr;  // one-shot: LVGL deletes it after this callback
  lv_refr_now(nullptr);
  reboot_device();
}

void App::set_backup_include_wifi(bool on) {
  backup_include_wifi_ = on;
  // Sync the switch too: this is also how the sim poses an opted-out state
  // (a programmatic state change fires no VALUE_CHANGED, so no feedback loop).
  if (backup_wifi_switch_ != nullptr) {
    if (on) lv_obj_add_state(backup_wifi_switch_, LV_STATE_CHECKED);
    else lv_obj_remove_state(backup_wifi_switch_, LV_STATE_CHECKED);
  }
  update_backup_note();
}

void App::set_backup_include_token(bool on) {
  backup_include_token_ = on;
  if (backup_token_switch_ != nullptr) {
    if (on) lv_obj_add_state(backup_token_switch_, LV_STATE_CHECKED);
    else lv_obj_remove_state(backup_token_switch_, LV_STATE_CHECKED);
  }
  update_backup_note();
}

// What a replacement restored from this backup would still need done by hand.
// Silent when both credentials are in — there is nothing to warn about then.
void App::update_backup_note() {
  if (backup_note_ == nullptr) return;
  const bool wifi = backup_include_wifi_, token = backup_include_token_;
  if (wifi && token) {
    lv_label_set_text(backup_note_,
                      "Your WiFi password and pairing token go on the card.");
  } else if (wifi) {
    lv_label_set_text(backup_note_,
                      "Left out: the pairing token. Pair with the machine "
                      "again on the replacement.");
  } else if (token) {
    lv_label_set_text(backup_note_,
                      "Left out: WiFi. Set the network up again on the "
                      "replacement.");
  } else {
    lv_label_set_text(backup_note_,
                      "Left out: WiFi and the pairing token. Set both up again "
                      "on the replacement.");
  }
}

void App::confirm_backup() {
  if (backup_ == nullptr) return;
  backup_->request_backup(backup_include_wifi_, backup_include_token_);
  backup_pending_ = true;
  backup_started_ms_ = lv_tick_get();
  open_modal("Backing up", "Writing settings to the card...");
}

void App::open_restore_modal() {
  if (backup_ == nullptr) return;
  const core::BackupInfo info = backup_->info();
  if (!info.medium_ready || !info.file_present) {
    lv_obj_t* card = open_modal(
        "Nothing to restore",
        info.medium_ready ? "This card has no settings backup on it."
                          : "Insert the memory card holding the backup.");
    modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_backup_cancel, this);
    return;
  }
  char stamp[32];
  format_stamp(stamp, sizeof(stamp), info.saved_unix);

  // Refused, not merged: an older build indexes stored enums into fixed arrays,
  // so a value written by newer firmware can be an out-of-bounds read here.
  if (info.newer_firmware) {
    char body[192];
    std::snprintf(body, sizeof(body),
                  "This backup was written by firmware %s, which is newer than "
                  "the firmware on this Apollo. Update first, then restore.",
                  info.version.c_str());
    lv_obj_t* card = open_modal("Backup is too new", body);
    modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_backup_cancel, this);
    return;
  }

  // Name what the backup leaves out, so "restored" doesn't come as a surprise
  // when the machine won't pair or the network is gone after the restart.
  const char* missing = info.has_wifi && info.has_token ? ""
                        : info.has_token ? "\nIt has no WiFi network - set that "
                                           "up after the restart."
                        : info.has_wifi  ? "\nIt has no pairing token - pair "
                                           "with the machine again after the restart."
                                         : "\nIt has no WiFi network or pairing "
                                           "token - set both up after the restart.";
  char body[384];
  std::snprintf(body, sizeof(body),
                "Replaces every setting on this Apollo with the backup from "
                "%s (firmware %s).\nAnything the backup doesn't cover returns "
                "to its default.%s\n\nApollo restarts when it's done.",
                stamp, info.version.c_str(), missing);
  lv_obj_t* card = open_modal("Restore settings?", body);
  lv_obj_t* brow = modal_button_row(card);
  modal_button(brow, "Restore", ui::theme::warn(), on_restore_confirm, this);
  modal_button(brow, "Cancel", ui::theme::rail(), on_backup_cancel, this);
}

void App::confirm_restore() {
  if (backup_ == nullptr) return;
  backup_->request_restore();
  backup_pending_ = true;
  backup_started_ms_ = lv_tick_get();
  open_modal("Restoring", "Reading settings from the card...");
}

// Watches the port for the outcome of a request and swaps the working modal for
// the result. Called from refresh(), and not before the working notice has had
// its kWorkingFloorMs on screen.
void App::backup_result_poll() {
  if (!backup_pending_ || backup_ == nullptr) return;
  const core::BackupState st = backup_->state();
  if (st == core::BackupState::kBusy || st == core::BackupState::kIdle) return;
  if (lv_tick_elaps(backup_started_ms_) < kWorkingFloorMs) return;  // let it be read
  backup_pending_ = false;
  const bool restore = backup_->last_op() == core::BackupOp::kRestore;
  const std::string detail = backup_->message();

  if (st == core::BackupState::kFailed) {
    lv_obj_t* card = open_modal(restore ? "Restore failed" : "Backup failed",
                                detail.empty() ? "The card could not be read."
                                               : detail.c_str());
    modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_backup_cancel, this);
    return;
  }

  if (restore) {
    // No button: the restart IS the acknowledgement, and a settings-restored
    // device must not keep running with the old values in RAM. It waits
    // kRestoreHoldMs first so the notice can actually be read.
    open_modal("Settings restored", "Apollo is restarting...");
    if (reboot_timer_ == nullptr) {
      reboot_timer_ = lv_timer_create(on_restore_hold_done, kRestoreHoldMs, this);
      lv_timer_set_repeat_count(reboot_timer_, 1);
    }
    return;
  }
  char body[192];
  std::snprintf(body, sizeof(body),
                "%s%sCard contains settings specific to this Micra, and can "
                "be moved to another Apollo device to restore settings.",
                detail.c_str(), detail.empty() ? "" : ".\n");
  lv_obj_t* card = open_modal("Settings backed up", body);
  modal_button(modal_button_row(card), "OK", ui::theme::rail(), on_backup_cancel, this);
  update_settings_view();  // the status line now has a backup to describe
}

void App::open_reset_stats_modal() {
  if (shots_ == nullptr || !shots_->available()) return;
  lv_obj_t* card = open_modal(
      "Reset stats?",
      "The headline stats restart from now. Recorded shots stay on the SD "
      "card untouched.\n(Undo: delete Apollo2/stats_since.txt on a computer.)");
  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, ui::dp(10), 0);
  modal_button(row, "Reset", ui::theme::warn(), on_reset_stats_confirm, this);
  modal_button(row, "Cancel", ui::theme::rail(), on_reset_stats_cancel, this);
}

// Stats > Info > "Diagnostic log": the tail of the in-RAM log ring in a
// scrollable box that LIVE-TAILS — a 1s timer re-snapshots the ring, and the
// view stays pinned to the newest lines unless the user has scrolled up to
// read. (The full ring is at http://<ip>/log.)
void App::open_log_modal() {
  lv_obj_t* card = open_modal("Diagnostic log", "");
  lv_obj_set_width(card, lv_pct(94));  // log lines are wide; use the screen

  lv_obj_t* box = lv_obj_create(card);
  lv_obj_remove_style_all(box);
  lv_obj_set_width(box, lv_pct(100));
  lv_obj_set_height(box, screen_.height * 58 / 100);
  lv_obj_set_style_bg_color(box, lv_color_hex(ui::theme::bg()), 0);
  lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
  lv_obj_set_style_radius(box, ui::dp(6), 0);
  lv_obj_set_style_pad_all(box, ui::dp(8), 0);
  lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_AUTO);

  lv_obj_t* text = lv_label_create(box);
  lv_obj_set_width(text, lv_pct(100));
  lv_label_set_long_mode(text, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(text, lv_color_hex(ui::theme::text()), 0);
  lv_obj_set_style_text_font(text, ui::font_dp(12), 0);

  log_box_ = box;
  log_label_ = text;
  refresh_log_modal();  // paint now, not a timer period later
  log_timer_ = lv_timer_create(
      [](lv_timer_t* t) {
        static_cast<App*>(lv_timer_get_user_data(t))->refresh_log_modal();
      },
      1000, this);

  modal_button(card, "Close", ui::theme::rail(), on_log_modal_close, this);
}

void App::refresh_log_modal() {
  if (log_box_ == nullptr || log_label_ == nullptr) return;
  // A few KB is plenty for on-glass reading and keeps the label's layout
  // cost down; the label copies the text, so the staging buffer is transient.
  constexpr size_t kTailBytes = 4 * 1024;
  char* tail = static_cast<char*>(lv_malloc(kTailBytes));
  if (tail == nullptr) return;
  const size_t n = core::log_ring().snapshot_tail(tail, kTailBytes);
  // Follow the tail only while the user is already at (or near) the bottom —
  // scrolling up to read pauses the auto-scroll until they return.
  const bool follow = lv_obj_get_scroll_bottom(log_box_) <= ui::dp(12);
  ui::set_text(log_label_, n > 0 ? tail : "(log is empty)");  // no-op if unchanged
  lv_free(tail);
  if (follow) {
    lv_obj_update_layout(log_box_);
    lv_obj_scroll_to_y(log_box_, LV_COORD_MAX, LV_ANIM_OFF);
  }
}

// Shot settings > Target > Reset: the learned drip compensation back to its
// default (issue #7). Confirmed, because three or four shots of learning go
// with it; the row shows what the stop currently subtracts so the user can
// judge whether it is chasing an old tail.
void App::open_reset_learning_modal() {
  if (brew_ == nullptr) return;
  char body[224];
  std::snprintf(body, sizeof(body),
                "The drip compensation Apollo learned from your shots goes back to "
                "%.1f g and is relearned from the next auto-stopped shots. Use it "
                "after a change of beans or grind that left shots landing short "
                "or long.",
                static_cast<double>(core::kOvershootDefaultG));
  lv_obj_t* card = open_modal("Reset learning?", body);
  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, ui::dp(10), 0);
  modal_button(row, "Reset", ui::theme::warn(), on_reset_learning_confirm, this);
  modal_button(row, "Cancel", ui::theme::rail(), on_reset_stats_cancel, this);
}

void App::confirm_reset_learning() {
  if (brew_ != nullptr) brew_->reset_learning();
  close_modal();
  sync_learned_drip();
}

// "Learned drip 2.6 g": the overshoot the EFFECTIVE mode stops on — the
// relay's in Auto, the stop hint's otherwise (they are learned apart).
void App::sync_learned_drip() {
  if (settings_.target_learned == nullptr || brew_ == nullptr) return;
  const core::BrewSnapshot b = brew_->snapshot();
  const float g = b.mode == core::ShotMode::kAuto ? b.overshoot_g : b.hint_overshoot_g;
  if (g == settings_.learned_g) return;
  settings_.learned_g = g;
  char buf[32];
  std::snprintf(buf, sizeof(buf), "Learned drip %.1f g", static_cast<double>(g));
  lv_label_set_text(settings_.target_learned, buf);
}

void App::confirm_reset_stats() {
  if (shots_ != nullptr && clock_ != nullptr) {
    const int64_t now = clock_->now_unix();
    if (now != 0) shots_->set_stats_since(now);
  }
  close_modal();
  hist_built_count_ = -1;  // repaint metrics + caption on the next pass
  update_history_view();
}

void App::open_shot_card(uint32_t id) {
  if (shots_ == nullptr || shot_view_ == nullptr ||
      !shots_->read(id, *shot_view_)) return;
  close_modal();
  // Near-full-screen overlay; tap anywhere outside (or on the header) closes.
  lv_obj_t* bg = lv_obj_create(lv_layer_top());
  lv_obj_remove_style_all(bg);
  lv_obj_set_size(bg, lv_pct(100), lv_pct(100));
  lv_obj_set_style_bg_color(bg, lv_color_hex(0x000000), 0);
  lv_obj_set_style_bg_opa(bg, LV_OPA_70, 0);
  lv_obj_add_flag(bg, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(bg, on_shot_modal_close, LV_EVENT_CLICKED, this);
  modal_ = bg;
  if (tabview_ != nullptr) lv_obj_add_flag(tabview_, LV_OBJ_FLAG_HIDDEN);

  lv_obj_t* holder = lv_obj_create(bg);
  lv_obj_remove_style_all(holder);
  lv_obj_add_flag(holder, LV_OBJ_FLAG_EVENT_BUBBLE);  // card taps bubble to bg
  lv_obj_set_size(holder, lv_pct(96), lv_pct(94));
  lv_obj_center(holder);
  lv_obj_t* delete_btn = nullptr;
  ui::build_shot_card(holder, *shot_view_, screen_,
                      clock_ != nullptr && clock_->use_24h(), &delete_btn);
  pending_delete_id_ = id;
  if (delete_btn != nullptr)
    lv_obj_add_event_cb(delete_btn, on_shot_delete, LV_EVENT_CLICKED, this);
}

void App::open_delete_shot_modal() {
  if (shots_ == nullptr) return;
  // open_modal closes the shot-card modal; pending_delete_id_ carries the id.
  lv_obj_t* card = open_modal(
      "Delete this shot?",
      "Removes it from the SD card. The headline stats recalculate without "
      "it. This can't be undone.");
  lv_obj_t* row = lv_obj_create(card);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_column(row, ui::dp(10), 0);
  modal_button(row, "Delete", ui::theme::alert(), on_delete_shot_confirm, this);
  modal_button(row, "Cancel", ui::theme::rail(), on_delete_shot_cancel, this);
}

void App::confirm_delete_shot() {
  if (shots_ != nullptr && pending_delete_id_ != 0)
    shots_->remove(pending_delete_id_);
  pending_delete_id_ = 0;
  close_modal();
  hist_built_count_ = -1;  // rebuild the list + metrics on the next pass
  update_history_view();
}

void App::zoom_step(int dir) {
  int i = stats_.zoom_idx + dir;
  if (i < 0) i = 0;
  if (i >= kZoomCount) i = kZoomCount - 1;  // clamp (no wrap)
  stats_.zoom_idx = i;
  update_stats_view();
}

void App::set_low_battery_handler(float cutoff_volts, std::function<void()> on_critical) {
  batt_cutoff_volts_ = cutoff_volts;
  batt_low_handler_ = std::move(on_critical);
}

void App::update_battery_runtime(const core::BatteryState& b) {
  const uint32_t now = lv_tick_get();

  // --- Ring maintenance (every refresh, to catch the minute boundary) ---
  if (!b.present) {
    batt_hist_count_ = 0;  // USB power / no battery -> no window
    batt_hist_head_ = 0;
    batt_last_sample_ms_ = 0;
  } else if (batt_hist_count_ == 0 || now - batt_last_sample_ms_ >= 60000u) {
    batt_hist_[batt_hist_head_] = {now, b.percent};  // one sample / minute
    batt_hist_head_ = (batt_hist_head_ + 1) % kBattHist;
    if (batt_hist_count_ < kBattHist) ++batt_hist_count_;
    batt_last_sample_ms_ = now;
  }

  // --- Recompute the displayed estimate at most every 5 s (no need to churn it
  //     every 500 ms; the rate comes from ring samples that change once a min). ---
  if (batt_runtime_calc_ms_ != 0 && now - batt_runtime_calc_ms_ < 5000u) return;
  batt_runtime_calc_ms_ = now;

  char* rt = batt_runtime_text_;
  const size_t n = sizeof(batt_runtime_text_);
  if (!b.present) {
    std::snprintf(rt, n, b.usb ? "USB power" : "-");
  } else if (batt_hist_count_ < 2) {
    std::snprintf(rt, n, "Estimating...");
  } else {
    // Rate from ring samples only (oldest vs newest) — a ~10-min average.
    const int oldest = (batt_hist_head_ - batt_hist_count_ + 2 * kBattHist) % kBattHist;
    const int newest = (batt_hist_head_ - 1 + kBattHist) % kBattHist;
    const uint32_t span = batt_hist_[newest].t_ms - batt_hist_[oldest].t_ms;
    const int drop = batt_hist_[oldest].pct - batt_hist_[newest].pct;
    const int cur = batt_hist_[newest].pct;
    if (span < 3u * 60 * 1000) {
      std::snprintf(rt, n, "Estimating...");
    } else if (drop <= 0) {
      std::snprintf(rt, n, ">24h");  // not dropping -> effectively infinite
    } else {
      const uint64_t rem_min =
          static_cast<uint64_t>(cur) * span / (static_cast<uint32_t>(drop) * 60000u);
      if (rem_min >= 24 * 60)
        std::snprintf(rt, n, ">24h");
      else if (rem_min >= 60)
        std::snprintf(rt, n, "%uh %um", static_cast<unsigned>(rem_min / 60),
                      static_cast<unsigned>(rem_min % 60));
      else
        std::snprintf(rt, n, "%um", static_cast<unsigned>(rem_min));
    }
  }
}

void App::update_stats_view() {
  if (history_ == nullptr || stats_.chart == nullptr) return;

  const core::MachineSnapshot snap =
      (machine_ != nullptr) ? machine_->snapshot() : core::MachineSnapshot{};
  const bool connected = snap.link == core::Link::Connected;

  if (stats_.active == kStatsInfo) {
    // Row 0 is THIS remote's firmware; the rest are the machine's Device
    // Information Service fields (read on connect; "-" until populated).
    char rfw[40];
    if (fw::kGitRev[0] != '\0')
      std::snprintf(rfw, sizeof(rfw), "v%s (%s)", fw::kVersion, fw::kGitRev);
    else
      std::snprintf(rfw, sizeof(rfw), "v%s", fw::kVersion);

    // Battery runtime is computed (throttled, ~10-min average) in
    // update_battery_runtime; just display the cached string here.
    // Uptime is time-since-boot off the LVGL tick (wraps at ~49 days).
    char up[20];
    const uint32_t up_s = lv_tick_get() / 1000u;
    if (up_s >= 86400u)
      std::snprintf(up, sizeof(up), "%ud %uh", static_cast<unsigned>(up_s / 86400u),
                    static_cast<unsigned>(up_s % 86400u / 3600u));
    else if (up_s >= 3600u)
      std::snprintf(up, sizeof(up), "%uh %um", static_cast<unsigned>(up_s / 3600u),
                    static_cast<unsigned>(up_s % 3600u / 60u));
    else if (up_s >= 60u)
      std::snprintf(up, sizeof(up), "%um %us", static_cast<unsigned>(up_s / 60u),
                    static_cast<unsigned>(up_s % 60u));
    else
      std::snprintf(up, sizeof(up), "%us", static_cast<unsigned>(up_s));

    // IP only means anything while the station is actually connected; say how
    // it was assigned, since a static one is set (and changed) on the portal.
    char ip[48] = "";
    if (network_ != nullptr && network_->status() == core::NetState::Connected)
      std::snprintf(ip, sizeof(ip), "%s (%s)", network_->ip(),
                    network_->static_ip() ? "static" : "DHCP");
    // NTP: honest "last real sync" (the RTC-provided boot time doesn't count).
    char ntp[24];
    const int nsec = (network_ != nullptr) ? network_->ntp_seconds_since_sync() : -1;
    if (nsec < 0)
      std::snprintf(ntp, sizeof(ntp), "not since boot");
    else if (nsec < 60)
      std::snprintf(ntp, sizeof(ntp), "%ds ago", nsec);
    else if (nsec < 3600)
      std::snprintf(ntp, sizeof(ntp), "%dm ago", nsec / 60);
    else
      std::snprintf(ntp, sizeof(ntp), "%dh ago", nsec / 3600);

    const char* vals[kStatsInfoRows] = {rfw,
                                        batt_runtime_text_,
                                        up,
                                        ip,
                                        ntp,
                                        snap.manufacturer,
                                        snap.model,
                                        snap.serial,
                                        snap.firmware,
                                        snap.software};
    for (int i = 0; i < kStatsInfoRows; ++i) {
      if (stats_.info_val[i] == nullptr) continue;
      const bool have = vals[i] != nullptr && vals[i][0] != '\0';
      lv_label_set_text(stats_.info_val[i], have ? vals[i] : "-");
    }
    return;
  }

  if (stats_.active == kStatsHistory) {
    update_history_view();
    return;
  }

  const ZoomLevel& z = kZooms[stats_.zoom_idx];
  stats_.window_s = z.window_s;
  // Grey the zoom buttons at the ends of the window range (+ = shorter window).
  set_clickable(stats_.zoom_in, stats_.zoom_idx > 0);
  set_clickable(stats_.zoom_out, stats_.zoom_idx < kZoomCount - 1);
  // Tight ranges (start near ambient, not 0) so the curve fills the plot and the
  // 5 drawn Y labels land on round numbers: brew 20/40/60/80/100, steam
  // 20/50/80/110/140.
  stats_.y_min = 20;
  stats_.y_max = (stats_.active == kStatsBoiler) ? 140 : 100;
  stats_.fahrenheit = display_->use_fahrenheit();  // chart stays C; labels convert
  lv_chart_set_range(stats_.chart, LV_CHART_AXIS_PRIMARY_Y, stats_.y_min, stats_.y_max);

  // Set-point reference line: the current target for this boiler (none when
  // disconnected, or for the steam boiler while steam is off).
  if (!connected || (stats_.active == kStatsBoiler && !snap.steam_enabled)) {
    stats_.target = NAN;
  } else {
    stats_.target = (stats_.active == kStatsBoiler) ? snap.boiler_target_c : snap.brew_target_c;
  }

  // Size the chart to ~one bucket per 2 sample intervals so a bucket reliably
  // holds a sample — no sparsity gaps (hence no interpolation, which warped the
  // line as samples shifted buckets). Empty buckets are then real disconnects.
  const uint32_t interval = history_->sample_interval_s();
  int n = (interval > 0) ? static_cast<int>(z.window_s / (interval * 2)) : kStatsPoints;
  if (n < 8) n = 8;
  if (n > kStatsPoints) n = kStatsPoints;
  if (static_cast<int>(lv_chart_get_point_count(stats_.chart)) != n)
    lv_chart_set_point_count(stats_.chart, n);

  float brew[kStatsPoints];
  float boiler[kStatsPoints];
  history_->series(z.window_s, brew, boiler, n);
  const float* data = (stats_.active == kStatsBoiler) ? boiler : brew;

  bool any = false;
  for (int i = 0; i < n; ++i) {
    if (std::isnan(data[i])) {
      lv_chart_set_value_by_id(stats_.chart, stats_.series, i, LV_CHART_POINT_NONE);
    } else {
      lv_chart_set_value_by_id(stats_.chart, stats_.series, i,
                               static_cast<int32_t>(std::lroundf(data[i])));
      any = true;
    }
  }
  if (stats_.empty_label != nullptr) {
    if (any) lv_obj_add_flag(stats_.empty_label, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(stats_.empty_label, LV_OBJ_FLAG_HIDDEN);
  }
  lv_chart_refresh(stats_.chart);
  lv_obj_invalidate(stats_.chart);  // redraw the overlay (axes, set-point, gaps)
}

void App::update_settings_view() {
  update_scale_view();  // refresh the Scale page (independent change-detection)
  sync_schedule_gate();  // Schedule page: paired + NTP (change-detected)

  // Cleaning page: everything on it drives the group through the paddle
  // relay, so with the harness setting off the whole page greys and the line
  // at the top says why (change-detected: this runs every refresh).
  if (settings_.backflush_btn != nullptr && brew_ != nullptr) {
    const bool relay = brew_->snapshot().relay;
    if (settings_.clean_status != nullptr &&
        relay == !lv_obj_has_flag(settings_.clean_status, LV_OBJ_FLAG_HIDDEN)) {
      if (relay) lv_obj_add_flag(settings_.clean_status, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_remove_flag(settings_.clean_status, LV_OBJ_FLAG_HIDDEN);
      set_clickable(settings_.flush_btn, relay);
      set_clickable(settings_.flush_delay_btn, relay);
    }
    set_clickable(settings_.backflush_btn, relay);
  }

  // WiFi status line (Device page): reflect the live connection state.
  if (network_ != nullptr && settings_.wifi_status != nullptr) {
    // The enable switch can change behind the UI's back: the setup portal
    // turns WiFi on when credentials are saved. Sync it here (guarded — a
    // programmatic state change fires no VALUE_CHANGED, so no feedback loop).
    if (settings_.wifi_switch != nullptr) {
      const bool en = network_->enabled();
      if (en != lv_obj_has_state(settings_.wifi_switch, LV_STATE_CHECKED)) {
        if (en) lv_obj_add_state(settings_.wifi_switch, LV_STATE_CHECKED);
        else lv_obj_remove_state(settings_.wifi_switch, LV_STATE_CHECKED);
      }
    }
    char buf[64];
    uint32_t color = ui::theme::muted();
    const bool connected = network_->status() == core::NetState::Connected;
    switch (network_->status()) {
      case core::NetState::Disabled:
        std::snprintf(buf, sizeof(buf), "Off");
        break;
      case core::NetState::Connecting:
        std::snprintf(buf, sizeof(buf), "Connecting" LV_SYMBOL_WIFI);
        break;
      case core::NetState::Connected:
        std::snprintf(buf, sizeof(buf), "Connected to %s", network_->ssid());
        color = ui::theme::ok();
        break;
      case core::NetState::Failed:
        std::snprintf(buf, sizeof(buf), "Connection failed");
        color = ui::theme::alert();
        break;
    }
    ui::set_text(settings_.wifi_status, buf);
    ui::set_text_color(settings_.wifi_status, color);
    // Address row: IP + how it was assigned, gateway and mask beneath. The
    // portal is the only place a static one is entered, so this is where a
    // wrong entry shows up; for DHCP it says what the router handed out.
    if (settings_.wifi_addr_row != nullptr) {
      if (connected) {
        char addr[48], sub[72];
        std::snprintf(addr, sizeof(addr), "%s (%s)", network_->ip(),
                      network_->static_ip() ? "static" : "DHCP");
        std::snprintf(sub, sizeof(sub), "gateway %s  " LV_SYMBOL_BULLET "  mask %s",
                      network_->gateway(), network_->netmask());
        ui::set_text(settings_.wifi_addr_value, addr);
        ui::set_text(settings_.wifi_addr_sub, sub);
        lv_obj_remove_flag(settings_.wifi_addr_row, LV_OBJ_FLAG_HIDDEN);
      } else {
        lv_obj_add_flag(settings_.wifi_addr_row, LV_OBJ_FLAG_HIDDEN);
      }
    }
  }

  // Backup page: say what is actually on the card, and grey Restore when there
  // is nothing to restore (or the backup outranks this firmware).
  if (backup_ != nullptr && settings_.backup_status != nullptr) {
    const core::BackupInfo info = backup_->info();
    char buf[128];
    uint32_t color = ui::theme::muted();
    if (!info.medium_ready) {
      std::snprintf(buf, sizeof(buf), "No card inserted");
    } else if (!info.file_present) {
      std::snprintf(buf, sizeof(buf), "No settings backup on this card");
    } else {
      char stamp[32];
      format_stamp(stamp, sizeof(stamp), info.saved_unix);
      const char* holds = info.has_wifi && info.has_token ? "WiFi and pairing token"
                          : info.has_wifi                  ? "WiFi, no pairing token"
                          : info.has_token                 ? "pairing token, no WiFi"
                                                           : "no WiFi or pairing token";
      std::snprintf(buf, sizeof(buf), "%s  (firmware %s)\n%s\nIncludes %s", stamp,
                    info.version.c_str(), info.board.c_str(), holds);
      color = ui::theme::ok();
    }
    ui::set_text(settings_.backup_status, buf);
    ui::set_text_color(settings_.backup_status, color);
    set_clickable(settings_.backup_btn, info.medium_ready);
    set_clickable(settings_.restore_btn,
                  info.medium_ready && info.file_present && !info.newer_firmware);
  }

  // Storage page: the card's state, identity and space, and the one action.
  if (shots_ != nullptr && settings_.storage_status_value != nullptr) {
    const core::StorageInfo si = shots_->storage();
    const bool mounted = si.state == core::MediumState::kOk;
    const char* status = "No card";
    uint32_t color = ui::theme::muted();
    switch (si.state) {
      case core::MediumState::kOk:        status = si.full ? "Mounted, FULL" : "Mounted";
                                          color = si.full ? ui::theme::alert() : ui::theme::ok(); break;
      case core::MediumState::kBadFormat: status = "Unsupported format"; color = ui::theme::warn(); break;
      case core::MediumState::kRemoved:   status = "Removed"; color = ui::theme::warn(); break;
      case core::MediumState::kUnmounted: status = "Unmounted, safe to remove"; break;
      case core::MediumState::kNone:      break;
    }
    if (si.busy) status = mounted ? "Unmounting..." : "Mounting...";
    ui::set_text(settings_.storage_status_value, status);
    ui::set_text_color(settings_.storage_status_value, color);
    ui::set_text(settings_.storage_mount_label, mounted ? "Unmount" : "Mount");
    set_clickable(settings_.storage_mount_btn, shots_->supports_mount() && !si.busy);

    auto fmt_bytes = [](uint64_t bytes, char* out, size_t n) {
      if (bytes >= 1000000000ull)
        std::snprintf(out, n, "%.1f GB", static_cast<double>(bytes) / 1e9);
      else
        std::snprintf(out, n, "%u MB", static_cast<unsigned>(bytes / 1000000ull));
    };
    if (mounted || si.state == core::MediumState::kBadFormat) {
      char cap[20], sub[48];
      fmt_bytes(si.card_bytes, cap, sizeof(cap));
      if (si.card_bytes > 0 && si.fs_type[0] != '\0')
        std::snprintf(sub, sizeof(sub), "%s, %s", cap, si.fs_type);
      else if (si.fs_type[0] != '\0')
        std::snprintf(sub, sizeof(sub), "%s", si.fs_type);
      else
        sub[0] = '\0';
      ui::set_text(settings_.storage_card_value, si.card[0] != '\0' ? si.card : "SD card");
      ui::set_text(settings_.storage_card_sub, sub);
      lv_obj_remove_flag(settings_.storage_card_row, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(settings_.storage_card_row, LV_OBJ_FLAG_HIDDEN);
    }
    if (mounted && si.total_bytes > 0) {
      char used[20], free_s[20], total[20], sub[48];
      fmt_bytes(si.total_bytes - si.free_bytes, used, sizeof(used));
      fmt_bytes(si.free_bytes, free_s, sizeof(free_s));
      fmt_bytes(si.total_bytes, total, sizeof(total));
      std::snprintf(sub, sizeof(sub), "%s free of %s", free_s, total);
      char usedl[28];
      std::snprintf(usedl, sizeof(usedl), "%s used", used);
      ui::set_text(settings_.storage_space_value, usedl);
      ui::set_text(settings_.storage_space_sub, sub);
      lv_obj_remove_flag(settings_.storage_space_row, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(settings_.storage_space_row, LV_OBJ_FLAG_HIDDEN);
    }
  }

  if (provisioner_ == nullptr) return;

  // Saved-machine row: name + Forget, plus one of: Setup (no token yet) or
  // Connect/Disconnect (tokened) in the same slot.
  const std::string saved = provisioner_->saved_name();
  if (saved.empty()) {
    lv_obj_add_flag(settings_.saved_row, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_remove_flag(settings_.saved_row, LV_OBJ_FLAG_HIDDEN);
    ui::set_text(settings_.saved_label, saved.c_str());
    const bool tokened = provisioner_->has_token();
    if (tokened) {
      lv_obj_add_flag(settings_.setup_btn, LV_OBJ_FLAG_HIDDEN);
      lv_obj_remove_flag(settings_.connect_btn, LV_OBJ_FLAG_HIDDEN);
      const bool on = provisioner_->connect_enabled();
      ui::set_text(settings_.connect_label, on ? "Disconnect" : "Connect");
      ui::set_bg_color(settings_.connect_btn,
                       on ? ui::theme::rail() : ui::theme::accent());
    } else {
      lv_obj_remove_flag(settings_.setup_btn, LV_OBJ_FLAG_HIDDEN);
      lv_obj_add_flag(settings_.connect_btn, LV_OBJ_FLAG_HIDDEN);
    }
  }


  const bool scanning = provisioner_->scanning();
  const std::vector<core::ScanResult> results = provisioner_->scan_results();
  const int count = static_cast<int>(results.size());
  if (settings_.last_scanning && !scanning) settings_.scan_done = true;

  if (scanning) {
    ui::set_text(settings_.status, "Scanning...");
  } else if (count == 0) {
    // A finished-but-empty scan needs to say so — silently reverting to the
    // idle hint reads as "the scan never ran" (user-reported while the scale
    // link had the radio; the scan preempts it now, but the answer can still
    // honestly be "nothing found").
    ui::set_text(settings_.status, settings_.scan_done
                                       ? "No machines found - power it on nearby, "
                                         "then Scan again"
                                       : "Tap Scan to find your machine");
  } else {
    ui::set_text(settings_.status, "Tap a machine to save it");
  }

  // Only rebuild the row list when results actually change (avoids flicker).
  if (count == settings_.last_count && scanning == settings_.last_scanning) return;
  settings_.last_count = count;
  settings_.last_scanning = scanning;

  lv_obj_clean(settings_.list);
  for (int i = 0; i < count; ++i) {
    lv_obj_t* row = ui::make_button(settings_.list);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_style_bg_color(row, lv_color_hex(ui::theme::card()), 0);
    lv_obj_add_event_cb(row, on_result_clicked, LV_EVENT_CLICKED, this);

    lv_obj_t* lbl = lv_label_create(row);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%s   %d dBm", results[i].name, results[i].rssi);
    lv_label_set_text(lbl, buf);
    lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(lbl, ui::font_dp(14), 0);
    lv_obj_center(lbl);
  }
}

// --- Scale settings (Scale page: connection + target weight) ----------------

namespace {
void set_target_label(ui::SettingsWidgets& s) {
  if (s.target_value == nullptr) return;
  char b[16];
  std::snprintf(b, sizeof(b), "%.0f g", static_cast<double>(s.target_g));
  lv_label_set_text(s.target_value, b);
}
void set_review_label(ui::SettingsWidgets& s) {
  if (s.review_value == nullptr) return;
  char b[16];
  std::snprintf(b, sizeof(b), "%d s", s.review_hold_s);
  lv_label_set_text(s.review_value, b);
}
void set_lead_in_label(ui::SettingsWidgets& s) {
  if (s.lead_value == nullptr) return;
  char b[16];
  std::snprintf(b, sizeof(b), "%d s", s.detect_lead_in_s);
  lv_label_set_text(s.lead_value, b);
}
}  // namespace

void App::update_scale_view() {
  if (scale_provisioner_ == nullptr) return;

  // Saved-scale rows, one per slot: role + name + Connect/Disconnect + Forget
  // (no token for scales). "Swap roles" only once both are saved.
  const std::string saved = scale_provisioner_->saved_name();
  if (saved.empty()) {
    lv_obj_add_flag(settings_.scale_saved_row, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_remove_flag(settings_.scale_saved_row, LV_OBJ_FLAG_HIDDEN);
    char fb[32];
    ui::set_text(settings_.scale_saved_label, ui::friendly_scale_name(saved.c_str(), fb, sizeof(fb)));
    lv_obj_remove_flag(settings_.scale_connect_btn, LV_OBJ_FLAG_HIDDEN);
    const bool on = scale_provisioner_->connect_enabled();
    ui::set_text(settings_.scale_connect_label, on ? "Disconnect" : "Connect");
    ui::set_bg_color(settings_.scale_connect_btn,
                     on ? ui::theme::rail() : ui::theme::accent());
  }
  const std::string bench_name = scale_provisioner_->saved_name(core::ScaleSlot::kBench);
  const bool have_bench = bench_ != nullptr && !bench_name.empty();
  if (settings_.bench_saved_row != nullptr) {
    if (!have_bench) {
      lv_obj_add_flag(settings_.bench_saved_row, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_remove_flag(settings_.bench_saved_row, LV_OBJ_FLAG_HIDDEN);
      char fb[32];
      ui::set_text(settings_.bench_saved_label,
                   ui::friendly_scale_name(bench_name.c_str(), fb, sizeof(fb)));
      const bool on = bench_connect_enabled();
      ui::set_text(settings_.bench_connect_label, on ? "Disconnect" : "Connect");
      ui::set_bg_color(settings_.bench_connect_btn, on ? ui::theme::rail() : ui::theme::accent());
    }
  }
  if (settings_.scale_swap_btn != nullptr) {
    if (have_bench && !saved.empty()) lv_obj_remove_flag(settings_.scale_swap_btn, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_.scale_swap_btn, LV_OBJ_FLAG_HIDDEN);
  }
  // Scale > Display > "Bench scale on Home": only with a bench scale saved.
  if (settings_.bench_home_row != nullptr) {
    if (have_bench) lv_obj_remove_flag(settings_.bench_home_row, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_.bench_home_row, LV_OBJ_FLAG_HIDDEN);
  }
  // Scale > Device settings > the picker: only with both slots saved; with
  // one scale the rows address whichever it is.
  if (settings_.dev_slot_row != nullptr) {
    const bool both = have_bench && !saved.empty();
    if (both) lv_obj_remove_flag(settings_.dev_slot_row, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_.dev_slot_row, LV_OBJ_FLAG_HIDDEN);
    if (!both) settings_.dev_slot = (have_bench && saved.empty()) ? 1 : 0;
    if (settings_.dev_slot_value != nullptr)
      ui::set_text(settings_.dev_slot_value, kDevSlotName[settings_.dev_slot]);
  }

  // Scale > Device settings page: discoverable in every state.
  // Nothing saved -> pairing hint; saved but offline -> the model's rows,
  // disabled with "--", plus a Connect prompt; connected -> live values.
  // Recomputed from live state on every refresh (like the Home shot lockout),
  // so no path can leave a row stuck disabled or a stale value shown.
  core::IScale* dsc = dev_scale();
  if (settings_.scale_dev_hint != nullptr && dsc != nullptr) {
    const auto show = [](lv_obj_t* obj, bool on) {
      if (on == lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        if (on)
          lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
        else
          lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
      }
    };
    const bool bench_picked = dsc == bench_ && bench_ != nullptr && settings_.dev_slot == 1;
    const bool have_scale = bench_picked ? have_bench : !saved.empty();
    const bool connected = dsc->snapshot().connected;
    const int count = have_scale ? dsc->device_setting_count() : 0;
    // The espresso scale's rows lock mid-shot; the bench scale's never do.
    const bool shot = !bench_picked && brew_ != nullptr && core::shot_in_flight(brew_->snapshot());
    // The hint covers both empty states: no scale saved, or a scale whose
    // driver exposes nothing (the Varia Aku: weight, tare and battery only —
    // the page read as blank, owner 2026-11-04). The count is known from the
    // saved name, so this holds while disconnected too, and there is nothing
    // to connect FOR.
    show(settings_.scale_dev_hint, !have_scale || count == 0);
    if (!have_scale)
      ui::set_text(settings_.scale_dev_hint, "Pair a scale to adjust its settings");
    else if (count == 0)
      ui::set_text(settings_.scale_dev_hint, "No device settings available for this scale");
    show(settings_.scale_dev_connect_row, have_scale && !connected && count > 0);
    if (have_scale && !connected && count > 0)
      ui::set_text(settings_.scale_dev_connect_label,
                   (bench_picked ? bench_connect_enabled() : scale_provisioner_->connect_enabled())
                       ? "Connecting..." : "Connect");
    for (int i = 0; i < core::kMaxScaleSettings; ++i) {
      const bool vis = i < count;
      show(settings_.scale_dev_rows[i], vis);
      if (!vis) continue;
      const core::ScaleSettingDesc d = dsc->device_setting(i);
      ui::set_text(settings_.scale_dev_labels[i], d.label);
      const int v = connected ? dsc->device_setting_value(i) : -1;
      ui::set_text(settings_.scale_dev_values[i],
                   (v >= 0 && v < d.option_count) ? d.option_labels[v] : "--");
      // Read-only rows (e.g. the Lunar's Mode) drop the button chrome
      // entirely — bare right-aligned text reads as information, while the
      // card-background chip is the affordance for "tap to change".
      if (d.read_only) {
        lv_obj_set_style_bg_opa(settings_.scale_dev_btns[i], LV_OPA_TRANSP, 0);
        lv_obj_remove_state(settings_.scale_dev_btns[i], LV_STATE_DISABLED);
        lv_obj_remove_flag(settings_.scale_dev_btns[i], LV_OBJ_FLAG_CLICKABLE);
      } else {
        lv_obj_set_style_bg_opa(settings_.scale_dev_btns[i], LV_OPA_COVER, 0);
        lv_obj_add_flag(settings_.scale_dev_btns[i], LV_OBJ_FLAG_CLICKABLE);
        if (connected && !shot)
          lv_obj_remove_state(settings_.scale_dev_btns[i], LV_STATE_DISABLED);
        else
          lv_obj_add_state(settings_.scale_dev_btns[i], LV_STATE_DISABLED);
      }
    }
    // Battery estimate rows: a partner-mode Umbra only. Apollo's own settings,
    // so they work offline too; greyed while the scale reports its sleep Off
    // (it never sleeps, so its reading never goes stale).
    const core::ScaleBatteryInfo bi =
        have_scale ? dsc->battery_info() : core::ScaleBatteryInfo{};
    show(settings_.scale_drain_row, bi.supported);
    show(settings_.scale_cal_row, bi.supported);
    if (bi.supported) {
      char rb[8];
      std::snprintf(rb, sizeof(rb), "%d%%", bi.rate_pct_per_day);
      ui::set_text(settings_.scale_drain_value, rb);
      ui::set_text(settings_.scale_cal_label, bi.armed ? "Cancel" : "Start");
      const auto enable = [](lv_obj_t* o, bool on) {
        if (on) lv_obj_remove_state(o, LV_STATE_DISABLED);
        else lv_obj_add_state(o, LV_STATE_DISABLED);
      };
      enable(settings_.scale_drain_minus, !bi.sleep_off);
      enable(settings_.scale_drain_plus, !bi.sleep_off);
      enable(settings_.scale_cal_btn, bi.armed || !bi.sleep_off);  // Cancel stays live
    }
  }

  const bool scanning = scale_provisioner_->scanning();
  const std::vector<core::ScanResult> results = scale_provisioner_->scan_results();
  const int count = static_cast<int>(results.size());
  if (settings_.scale_last_scanning && !scanning) settings_.scale_scan_done = true;

  if (scanning) {
    ui::set_text(settings_.scale_status, "Scanning...");
  } else if (count == 0) {
    ui::set_text(settings_.scale_status, settings_.scale_scan_done
                                             ? "No scales found - wake the scale, "
                                               "then Scan again"
                                             : "Tap Scan to find your scale");
  } else {
    ui::set_text(settings_.scale_status, "Tap a scale to save it");
  }

  if (count == settings_.scale_last_count && scanning == settings_.scale_last_scanning)
    return;
  settings_.scale_last_count = count;
  settings_.scale_last_scanning = scanning;

  lv_obj_clean(settings_.scale_list);
  for (int i = 0; i < count; ++i) {
    lv_obj_t* row = ui::make_button(settings_.scale_list);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_style_bg_color(row, lv_color_hex(ui::theme::card()), 0);
    lv_obj_add_event_cb(row, on_scale_result_clicked, LV_EVENT_CLICKED, this);

    lv_obj_t* lbl = lv_label_create(row);
    char buf[48];
    char fb[32];
    std::snprintf(buf, sizeof(buf), "%s   %d dBm",
                  ui::friendly_scale_name(results[i].name, fb, sizeof(fb)), results[i].rssi);
    lv_label_set_text(lbl, buf);
    lv_obj_set_style_text_color(lbl, lv_color_hex(ui::theme::text()), 0);
    lv_obj_set_style_text_font(lbl, ui::font_dp(14), 0);
    lv_obj_center(lbl);
  }
  set_target_label(settings_);
  set_review_label(settings_);
  set_lead_in_label(settings_);
}

void App::start_scale_scan() {
  if (scale_provisioner_ == nullptr) return;
  scale_provisioner_->start_scan();
  settings_.scale_last_count = -1;  // force the list to rebuild next refresh
}

// A tapped scan result: every save goes through the same choice — which
// slot. Nothing is ever auto-slotted; a one-scale user taps Espresso and
// never sees a bench row.
void App::save_scanned_scale(int index) { open_save_scale_modal(index); }

void App::open_save_scale_modal(int index) {
  if (scale_provisioner_ == nullptr) return;
  const std::vector<core::ScanResult> results = scale_provisioner_->scan_results();
  if (index < 0 || index >= static_cast<int>(results.size())) return;
  pending_scan_index_ = index;
  char body[96];
  char fb[32];
  std::snprintf(body, sizeof(body), "Use %s as which scale?",
                ui::friendly_scale_name(results[index].name, fb, sizeof(fb)));
  lv_obj_t* card = open_modal("Save scale", body);
  lv_obj_t* row = modal_button_row(card);
  modal_button(row, "Cancel", ui::theme::rail(), on_token_cancel, this);
  modal_button(row, "Espresso", ui::theme::accent(), on_save_as_espresso, this);
  if (bench_ != nullptr)
    modal_button(row, "Bench", ui::theme::bench(), on_save_as_bench, this);
}

void App::save_scanned_scale_to(int slot_idx) {
  const int index = pending_scan_index_;
  pending_scan_index_ = -1;
  close_modal();
  if (scale_provisioner_ == nullptr) return;
  const std::vector<core::ScanResult> results = scale_provisioner_->scan_results();
  if (index < 0 || index >= static_cast<int>(results.size())) return;
  const core::ScaleSlot slot = slot_idx == 1 ? core::ScaleSlot::kBench : core::ScaleSlot::kEspresso;
  std::string upper = results[index].name;
  std::transform(upper.begin(), upper.end(), upper.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  if (upper.find("UMBRA") != std::string::npos) {
    // Partner mode, in whichever slot — unless the other slot already has a
    // partner Umbra (one at a time): then it is saved as a plain link.
    if (!scale_provisioner_->save_scale(results[index], slot, true)) {
      scale_provisioner_->save_scale(results[index], slot, false);
      settings_.scale_last_count = -1;
      request_layout_rebuild(kSectionScaleBt);
      show_toast("Only one Umbra can use partner pairing; this one was saved as a "
                 "regular Bluetooth scale.");
      return;
    }
    settings_.scale_last_count = -1;
    request_layout_rebuild(kSectionScaleBt);
    if (scale_provisioner_->partner_ready()) {
      open_umbra_pair_prompt(/*after_restart=*/false);
      return;
    }
    // The partner service registers only at boot (see IScaleProvisioner::
    // partner_ready): one restart, and the next boot owes the pairing prompt.
    scale_provisioner_->set_partner_pair_pending(true);
    lv_obj_t* card = open_modal(
        "Pair with Umbra",
        "Apollo needs to restart once to get ready for the Umbra, then it will "
        "ask you to pair.");
    lv_obj_t* row = modal_button_row(card);
    modal_button(row, "Cancel", ui::theme::rail(), on_umbra_pair_cancel, this);
    modal_button(row, "Use unpaired", ui::theme::card(), on_umbra_use_unpaired, this);
    modal_button(row, "Restart", ui::theme::accent(), on_umbra_restart, this);
  } else {
    scale_provisioner_->save_scale(results[index], slot, false);
    settings_.scale_last_count = -1;
    request_layout_rebuild(kSectionScaleBt);
  }
}

void App::forget_bench() {
  if (scale_provisioner_ == nullptr) return;
  scale_provisioner_->forget(core::ScaleSlot::kBench);
  settings_.scale_last_count = -1;
  settings_.dev_slot = 0;
  request_layout_rebuild(kSectionScaleBt);  // Home loses the bench card
}

void App::swap_scale_roles() {
  if (scale_provisioner_ == nullptr) return;
  // Not mid-shot (or mid-review): the espresso role is what the stop math
  // and the frozen readout run on; moving it under a shot would be wrong
  // even though the links themselves stay connected.
  if (brew_ != nullptr && brew_->snapshot().phase != core::ShotPhase::kIdle) return;
  // A pointer swap underneath (core::ScaleRoles): both links keep their
  // connections, a paired Umbra keeps its session. The rebuild re-reads the
  // roles' names and empties the graph rings, whose history now belongs to
  // the other scale.
  scale_provisioner_->swap_roles();
  settings_.scale_last_count = -1;
  request_layout_rebuild(kSectionScaleBt);
}

void App::open_umbra_pair_prompt(bool after_restart) {
  // After the get-ready restart the user has ALREADY chosen pairing over
  // "Use unpaired" (that modal offered it), so the prompt is just progress:
  // no second choice, no grace period — advertising runs from boot.
  // The retry hint is bench experience: an Umbra blinking magenta does not
  // always take the first advertiser it sees; power-cycling it and holding
  // the button again gets it there.
  if (after_restart) {
    lv_obj_t* card = open_modal(
        "Pairing with Umbra",
        "Hold the Umbra's button until it blinks magenta. Apollo will confirm the "
        "pairing.\nIf it hasn't paired after 30 seconds of blinking magenta, turn "
        "the Umbra off and enter pairing mode again.");
    modal_button(modal_button_row(card), "Cancel", ui::theme::rail(),
                 on_umbra_pair_cancel, this);
    umbra_pair_prompt_ = true;
    umbra_pair_timer_ = lv_timer_create(on_umbra_pair_poll, 250, this);
    return;
  }
  lv_obj_t* card = open_modal(
      "Pair with Umbra",
      "Hold the Umbra's button until it blinks magenta. Apollo will confirm the "
      "pairing, or tap Use unpaired to connect without pairing.\nIf it hasn't "
      "paired after 30 seconds of blinking magenta, turn the Umbra off and "
      "enter pairing mode again.");
  lv_obj_t* row = modal_button_row(card);
  modal_button(row, "Cancel", ui::theme::rail(), on_umbra_pair_cancel, this);
  modal_button(row, "Use unpaired", ui::theme::card(), on_umbra_use_unpaired, this);
  umbra_pair_prompt_ = true;
  umbra_pair_timer_ = lv_timer_create(on_umbra_pair_poll, 250, this);
  // Grace period: an Umbra that is already awake connects the moment Apollo
  // advertises, so hold the partner quiet for 5 s — time to choose "Use
  // unpaired" first. Real pairing needs ~10 s of button-holding anyway, so
  // nothing is lost. close_modal() releases the hold on every exit path.
  if (scale_provisioner_ != nullptr) scale_provisioner_->hold_partner(true);
  umbra_hold_timer_ = lv_timer_create(on_umbra_hold_done, 5000, this);
  lv_timer_set_repeat_count(umbra_hold_timer_, 1);
}

void App::release_umbra_hold() {
  umbra_hold_timer_ = nullptr;  // one-shot: LVGL deletes it after this call
  if (scale_provisioner_ != nullptr) scale_provisioner_->hold_partner(false);
}

void App::restart_for_umbra() { reboot_device(); }

void App::check_umbra_pair_pending() {
  // Once per boot, when nothing else is on screen: the restart for a newly
  // chosen Umbra owes the user its pairing prompt. Cleared on sight, so an
  // ignored prompt never comes back.
  if (umbra_pair_checked_ || modal_ != nullptr || scale_provisioner_ == nullptr) return;
  umbra_pair_checked_ = true;
  if (!scale_provisioner_->partner_pair_pending()) return;
  scale_provisioner_->set_partner_pair_pending(false);
  if (scale_provisioner_->partner_ready()) open_umbra_pair_prompt(/*after_restart=*/true);
}

void App::poll_umbra_pairing() {
  if (!umbra_pair_prompt_ || scale_provisioner_ == nullptr ||
      !scale_provisioner_->partner_pairing_complete())
    return;
  umbra_pair_prompt_ = false;
  if (umbra_pair_timer_ != nullptr) {
    lv_timer_delete(umbra_pair_timer_);
    umbra_pair_timer_ = nullptr;
  }
  close_modal();
}

void App::cancel_umbra_pairing() {
  umbra_pair_prompt_ = false;
  if (umbra_pair_timer_ != nullptr) {
    lv_timer_delete(umbra_pair_timer_);
    umbra_pair_timer_ = nullptr;
  }
  close_modal();
  forget_scale();
}

void App::use_umbra_unpaired() {
  umbra_pair_prompt_ = false;
  if (umbra_pair_timer_ != nullptr) {
    lv_timer_delete(umbra_pair_timer_);
    umbra_pair_timer_ = nullptr;
  }
  close_modal();
  if (scale_provisioner_ == nullptr) return;
  scale_provisioner_->set_partner_pair_pending(false);
  scale_provisioner_->set_partner_mode(false);
  settings_.scale_last_count = -1;
  request_layout_rebuild(kSectionScaleBt);
}

void App::forget_scale() {
  if (scale_provisioner_ == nullptr) return;
  scale_provisioner_->forget(core::ScaleSlot::kEspresso);
  settings_.scale_last_count = -1;
  request_layout_rebuild(kSectionScaleBt);  // Home reverts to the classic layout
}

void App::toggle_scale_connection() {
  if (scale_provisioner_ == nullptr) return;
  // Same mid-shot refusal as tare_scale — also covers the Settings-tab
  // Connect/Disconnect button, which shares this path.
  if (brew_ != nullptr && core::shot_in_flight(brew_->snapshot())) return;
  scale_provisioner_->set_connect_enabled(core::ScaleSlot::kEspresso,
                                          !scale_provisioner_->connect_enabled());
  update_scale_view();
}

void App::target_adjust(int dir) {
  settings_.target_g = clampf(settings_.target_g + dir, 5.0f, 120.0f);
  set_target_label(settings_);
  // Reflect on the Home scale panel immediately (don't wait for the next refresh).
  if (home_.scale_target != nullptr && home_.target_minus != nullptr) {
    char tb[16];
    std::snprintf(tb, sizeof(tb), "%.0f g", static_cast<double>(settings_.target_g));
    lv_label_set_text(home_.scale_target, tb);
  }
  if (brew_ != nullptr) brew_->set_target_weight_g(settings_.target_g);
}

void App::review_hold_adjust(int dir) {
  int v = settings_.review_hold_s + dir * 5;  // 5s steps
  if (v < 5) v = 5;
  if (v > 120) v = 120;
  settings_.review_hold_s = v;
  set_review_label(settings_);
  if (brew_ != nullptr) brew_->set_review_hold_s(v);
}

void App::detect_lead_in_adjust(int dir) {
  int v = settings_.detect_lead_in_s + dir;
  if (v < 0) v = 0;
  if (v > 10) v = 10;
  settings_.detect_lead_in_s = v;
  set_lead_in_label(settings_);
  if (brew_ != nullptr) brew_->set_detect_lead_in_s(v);
}

// --- Settings > Micra > Schedule -------------------------------------------

bool App::ntp_ready() const {
  return network_ != nullptr && network_->enabled() && network_->ntp_enabled() &&
         network_->ntp_seconds_since_sync() >= 0;
}

core::ScheduleInputs App::schedule_inputs(const core::MachineSnapshot& snap) const {
  const core::BrewSnapshot bs = brew_ != nullptr ? brew_->snapshot() : core::BrewSnapshot{};
  return core::ScheduleInputs{
      clock_ != nullptr ? clock_->now() : core::WallTime{},
      ntp_ready(),
      snap.link,
      snap.power,
      brew_ != nullptr ? bs.phase : core::ShotPhase::kIdle,
      bs.cleaning || bs.brewing,  // a flush/backflush, a Manual pull, the auto-flush run
      lv_tick_get()};
}

void App::schedule_tick(const core::MachineSnapshot& snap) {
  if (schedule_ == nullptr) return;
  switch (schedule_engine_.tick(schedule_inputs(snap))) {
    case core::ScheduleAction::TurnOn:      apply_scheduled_power(true, false);  break;
    case core::ScheduleAction::Standby:     apply_scheduled_power(false, false); break;
    case core::ScheduleAction::AutoStandby: apply_scheduled_power(false, true);  break;
    case core::ScheduleAction::None:        break;
  }
}

// ---- Dose from the bench scale ----------------------------------------

namespace {
constexpr uint32_t kDoseStableMsPose = core::kDoseStableMs + 500;  // pose_dose's hold
}  // namespace

void App::dose_tick(const core::MachineSnapshot& snap) {
  if (!dose_active()) {
    if (dose_.pending_source() == core::DoseSource::kRecorded) dose_.clear();
    ui::set_bench_dose(home_, 0, 0.0f);
    ui::set_dose_chip(home_, 0, 0.0f, 0.0f, false);
    return;
  }
  // Without a bench scale the tracker still runs (the default dose, the
  // walk-away clears); it just never sees a reading.
  const bool have_bench = dose_record_active();
  const core::ScaleSnapshot b = have_bench ? bench_->snapshot() : core::ScaleSnapshot{};
  core::DoseInputs in;
  in.bench_g = b.weight_g;
  in.bench_connected = have_bench && b.connected;
  in.bench_up = !have_bench || b.connected;
  // dose_active() already implies an espresso scale is saved (not bench-only).
  in.espresso_up = scale_ == nullptr || scale_->snapshot().connected;
  in.screensaver = screensaver_on_;
  in.power_known = snap.link == core::Link::Connected;
  in.machine_on = snap.power == core::Power::On;
  in.now_ms = lv_tick_get();
  const core::DoseClear why = dose_.tick(in);
  // A Capture tapped while the reading was still moving completes by itself
  // once it holds still, or gives up after its window.
  if (capture_slot_ >= 0) {
    if (dose_.reading_stable()) {
      const int slot = capture_slot_;
      capture_slot_ = -1;
      finish_capture(slot, b.weight_g);
    } else if (static_cast<int32_t>(in.now_ms - capture_deadline_ms_) >= 0) {
      core::logf("dose: capture of container %d cancelled (reading never held still)\n",
                 capture_slot_ + 1);
      capture_slot_ = -1;
      show_toast("Capture cancelled: the scale never held still.");
    }
  }
  if (why != core::DoseClear::None)
    core::logf("dose: pending dose cleared (%s)\n",
               why == core::DoseClear::Screensaver ? "screensaver"
               : why == core::DoseClear::ScaleLost ? "scale lost"
               : why == core::DoseClear::Standby   ? "standby"
                                                   : "expired");

  // The bench card's block: dormant / Record <dose> / recorded.
  const int block_was = home_.bench_dose_state;
  if (!have_bench) ui::set_bench_dose(home_, 0, 0.0f);
  else if (dose_.recorded_showing()) ui::set_bench_dose(home_, 2, dose_.pending());
  else if (dose_.candidate()) ui::set_bench_dose(home_, 1, dose_.candidate_dose());
  else ui::set_bench_dose(home_, 0, 0.0f);
  // Beside the graph the block's caption and the dose stepper share a line.
  if (home_.bench_dose_on_caption && home_.bench_dose_state != block_was) sync_dose_settings_rows();

  // The graph chip builds up: in -> in + placeholder out -> in + out + ratio.
  const core::BrewSnapshot bs = brew_ != nullptr ? brew_->snapshot() : core::BrewSnapshot{};
  const bool is_default = bs.phase == core::ShotPhase::kIdle
                              ? dose_.pending_source() == core::DoseSource::kDefault
                              : shot_dose_src_ == core::DoseSource::kDefault;
  if (bs.phase == core::ShotPhase::kIdle) {
    ui::set_dose_chip(home_, dose_.has_pending() ? 1 : 0, dose_.pending(), 0.0f, is_default);
  } else if (shot_dose_g_ <= 0.0f) {
    ui::set_dose_chip(home_, 0, 0.0f, 0.0f, false);  // a shot without a dose
  } else if (bs.phase == core::ShotPhase::kReview) {
    // The settled yield, FROZEN like the graph: the stored record's final
    // weight when a record was captured, else the readout's net weight at
    // the first review tick.
    // Lifting the cup mid-review must not change it.
    if (review_out_g_ <= 0.0f) {
      const core::ScaleSnapshot s = scale_ != nullptr ? scale_->snapshot() : core::ScaleSnapshot{};
      review_out_g_ = s.weight_g - core::shot_tare_g(bs);
    }
    ui::set_dose_chip(home_, 3, shot_dose_g_, review_out_g_, is_default);
  } else {
    // Running / settling: the yield and ratio grow live with the net weight
    // (owner: "see the ratio growing"); the placeholder until the first gram.
    const core::ScaleSnapshot s = scale_ != nullptr ? scale_->snapshot() : core::ScaleSnapshot{};
    const float out = bs.baseline_set ? s.weight_g - core::shot_tare_g(bs)
                                      : 0.0f;
    if (out >= 1.0f) ui::set_dose_chip(home_, 3, shot_dose_g_, out, is_default);
    else ui::set_dose_chip(home_, 2, shot_dose_g_, 0.0f, is_default);
  }
}

void App::pose_dose(int pose) {
  if (pose <= 0) return;
  if (pose == 5) {  // the default-dose setting, staged, no bench scale needed
    if (dose_settings_ != nullptr) dose_settings_->set_default_dose(18.0f);
    dose_.set_default_dose(18.0f);
    sync_dose_settings_rows();
    dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
    return;
  }
  if (bench_ == nullptr) return;
  if (pose <= 2) {
    // Hold the bench reading still for longer than the stability window.
    core::DoseInputs in;
    in.bench_g = bench_->snapshot().weight_g;
    in.bench_connected = true;
    in.bench_up = true;
    for (uint32_t t = 0; t <= kDoseStableMsPose; t += 100) {
      in.now_ms = t;
      dose_.tick(in);
    }
    if (pose == 2) dose_.record();
  } else {
    shot_dose_g_ = 18.2f;
    if (pose == 4) {
      // The review poses: mark the seeded demo plot as the frozen shot plot so
      // the legend shows the review's average flow (36.4 g over 27 s). Sim
      // only, and only valid for a still render: the demo plot is not a real
      // shot plot, so nothing may pump the graph after this.
      home_.flow_shot_plot = true;
      home_.shot_exact_fit = true;
      ui::set_review_avg_flow(home_, 36.4f / 27.0f);
    }
  }
  dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
}

void App::record_dose() {
  // Only the offered block takes a tap: dormant (nothing dose-sized on the
  // bench) and recorded (no double record) blocks ignore it.
  if (!dose_record_active() || home_.bench_dose_state != 1) return;
  const float d = dose_.record();
  if (d <= 0.0f) {
    // The reading is still moving or isn't dose-sized: the block shouldn't
    // have been offered, but a tap landing on the transition is harmless.
    show_toast("Scale settling...");
    return;
  }
  // No confirmation toast (owner): the block's "recorded" caption and the
  // chip in the graph are the feedback.
  ui::play_button_press();
  core::logf("dose: recorded %.1f g (bench %.1f g)\n", static_cast<double>(d),
             static_cast<double>(bench_->snapshot().weight_g));
  dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
}

void App::clear_dose() {
  if (dose_.has_pending())
    core::logf("dose: %s dose cleared (user)\n",
               dose_.pending_source() == core::DoseSource::kDefault ? "default" : "pending");
  dose_.clear();  // the chip going away is the feedback
  dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
}

void App::set_dose_enabled(bool on) {
  dose_enabled_ = on;
  if (dose_settings_ != nullptr) dose_settings_->set_enabled(on);
  sync_dose_settings_rows();
  dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
}

void App::default_dose_adjust(int dir) {
  if (dose_settings_ == nullptr) return;
  float g = dose_settings_->config().default_dose;
  if (g <= 0.0f) return;  // the switch is off: no value to dial
  g += dir > 0 ? 0.5f : -0.5f;
  if (g < core::kDefaultDoseMinG) g = core::kDefaultDoseMinG;
  if (g > core::kDefaultDoseMaxG) g = core::kDefaultDoseMaxG;
  dose_settings_->set_default_dose(g);
  dose_.set_default_dose(g);
  sync_dose_settings_rows();
  dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
}

// The Default dose switch: on restores the last value (18 g the first time),
// off clears it — the value controls come and go with it.
void App::set_default_dose_enabled(bool on) {
  if (dose_settings_ == nullptr) return;
  const core::DoseConfig dc = dose_settings_->config();
  float g = 0.0f;
  if (on) g = dc.default_dose_last > 0.0f ? dc.default_dose_last : core::kDefaultDoseInitialG;
  dose_settings_->set_default_dose(g);
  dose_.set_default_dose(g);
  sync_dose_settings_rows();
  dose_tick(machine_ != nullptr ? machine_->snapshot() : core::MachineSnapshot{});
}

void App::capture_dose_container(int index) {
  if (dose_settings_ == nullptr || bench_ == nullptr) return;
  const core::ScaleSnapshot b = bench_->snapshot();
  if (!b.connected) {
    show_toast("Connect the bench scale first.");
    return;
  }
  if (!dose_.reading_stable()) {
    // Tapped while the scale is still converging on the new load (a second
    // or two on a Bookoo at 500 g): arm it, dose_tick finishes the capture
    // the moment the reading holds still. Waiting has to work — the toast
    // reads like "wait", so it must not need a second tap.
    capture_slot_ = index;
    capture_deadline_ms_ = lv_tick_get() + 10000;
    return;  // the row fills in by itself; only a cancel gets a toast
  }
  finish_capture(index, b.weight_g);
}

void App::finish_capture(int index, float grams) {
  if (!core::DoseTracker::container_ok(grams)) {
    char t[96];
    std::snprintf(t, sizeof(t),
                  "%.1f g is too light to tell apart from a dose (under %.0f g). Tare it instead.",
                  static_cast<double>(grams), static_cast<double>(core::kContainerMinG));
    core::logf("dose: capture of container %d refused: %.1f g is under the %.0f g floor\n",
               index + 1, static_cast<double>(grams), static_cast<double>(core::kContainerMinG));
    show_toast(t);
    return;
  }
  core::DoseConfig dc = dose_settings_->config();
  const int clash =
      core::DoseTracker::container_clash(dc.containers, core::kMaxDoseContainers, index, grams);
  if (clash >= 0) {
    char t[96];
    std::snprintf(t, sizeof(t),
                  "%.1f g is within %.0f g of container %d: a dose in one could read as the other.",
                  static_cast<double>(grams), static_cast<double>(core::kDoseMaxG), clash + 1);
    core::logf("dose: capture of container %d refused: %.1f g within %.0f g of container %d\n",
               index + 1, static_cast<double>(grams), static_cast<double>(core::kDoseMaxG), clash + 1);
    show_toast(t);
    return;
  }
  dose_settings_->set_container(index, grams);
  core::logf("dose: container %d = %.1f g\n", index + 1, static_cast<double>(grams));
  dc = dose_settings_->config();
  dose_.set_containers(dc.containers, core::kMaxDoseContainers);
  sync_dose_settings_rows();  // the row showing the value is the feedback (owner: no toast)
}

void App::clear_dose_container(int index) {
  if (dose_settings_ == nullptr) return;
  dose_settings_->set_container(index, 0.0f);
  const core::DoseConfig dc = dose_settings_->config();
  dose_.set_containers(dc.containers, core::kMaxDoseContainers);
  sync_dose_settings_rows();
}

void App::sync_dose_settings_rows() {
  // The bench card's stepper first: it exists without the Settings rows
  // (the tab is built after Home) and reads the same setting.
  if (home_.bench_dose_group != nullptr) {
    // Only with a default dose in force: the switch off means no value to
    // dial, and the card shows nothing of it.
    const float g = dose_record_active() ? dose_settings_->config().default_dose : 0.0f;
    const bool show = g > 0.0f;
    char b[16];
    std::snprintf(b, sizeof(b), "%.1f g", static_cast<double>(g));
    lv_label_set_text(home_.bench_dose_value, b);
    // Beside the graph the stepper and the caption share one line: the
    // caption only while a dose is offered / recorded.
    const bool caption_busy = home_.bench_dose_on_caption && home_.bench_dose_state != 0;
    if (home_.bench_dose_on_caption) {
      if (show && !caption_busy) lv_obj_remove_flag(home_.bench_dose_group, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_add_flag(home_.bench_dose_group, LV_OBJ_FLAG_HIDDEN);
    } else {  // panel column: the group keeps its slot, its children come and go
      for (uint32_t i = 0; i < lv_obj_get_child_count(home_.bench_dose_group); ++i) {
        lv_obj_t* c = lv_obj_get_child(home_.bench_dose_group, i);
        if (show) lv_obj_remove_flag(c, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
      }
    }
    if (home_.bench_dose_on_caption && home_.bench_name != nullptr) {
      if (show && !caption_busy) lv_obj_add_flag(home_.bench_name, LV_OBJ_FLAG_HIDDEN);
      else lv_obj_remove_flag(home_.bench_name, LV_OBJ_FLAG_HIDDEN);
    }
    ui::log_bench_card_geometry(home_);
  }
  if (settings_.dose_switch == nullptr || dose_settings_ == nullptr) return;
  // The switch and the default dose mean something with an espresso scale;
  // the container rows only with a bench scale as well.
  const bool show = espresso_saved();
  const bool show_containers = show && bench_saved();
  if (show) lv_obj_remove_flag(settings_.dose_switch_row, LV_OBJ_FLAG_HIDDEN);
  else lv_obj_add_flag(settings_.dose_switch_row, LV_OBJ_FLAG_HIDDEN);
  if (dose_enabled_) lv_obj_add_state(settings_.dose_switch, LV_STATE_CHECKED);
  else lv_obj_remove_state(settings_.dose_switch, LV_STATE_CHECKED);
  const core::DoseConfig dc = dose_settings_->config();
  if (settings_.dose_def_row != nullptr) {
    const bool on = dc.default_dose > 0.0f;
    char b[16];
    std::snprintf(b, sizeof(b), "%.1f g", static_cast<double>(on ? dc.default_dose : dc.default_dose_last));
    lv_label_set_text(settings_.dose_def_value, b);
    if (on) lv_obj_add_state(settings_.dose_def_switch, LV_STATE_CHECKED);
    else lv_obj_remove_state(settings_.dose_def_switch, LV_STATE_CHECKED);
    // The stepper's own group (its value stack is fixed-width, so hiding the
    // three controls alone would leave the switch floating left).
    lv_obj_t* stepper = lv_obj_get_parent(settings_.dose_def_minus);
    if (on) lv_obj_remove_flag(stepper, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(stepper, LV_OBJ_FLAG_HIDDEN);
    if (show && dose_enabled_) lv_obj_remove_flag(settings_.dose_def_row, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_.dose_def_row, LV_OBJ_FLAG_HIDDEN);
  }
  for (int i = 0; i < core::kMaxDoseContainers; ++i) {
    const float g = dc.containers[i];
    char b[16];
    if (g > 0.0f) std::snprintf(b, sizeof(b), "%.1f g", static_cast<double>(g));
    else std::snprintf(b, sizeof(b), "--");
    lv_label_set_text(settings_.dose_container_value[i], b);
    if (g > 0.0f) lv_obj_remove_flag(settings_.dose_clear_btn[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_.dose_clear_btn[i], LV_OBJ_FLAG_HIDDEN);
    // The rows only matter while the feature is on.
    if (show_containers && dose_enabled_) lv_obj_remove_flag(settings_.dose_container_row[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(settings_.dose_container_row[i], LV_OBJ_FLAG_HIDDEN);
  }
}

// Every power command goes through here: the command, and the immediate
// feedback for the command->report lag (the button disables as "Working..."
// until the reported power changes or kPowerPendingMs passes).
void App::send_power(bool on) {
  if (machine_ == nullptr) return;
  home_.power_pending_from = machine_->snapshot().power;
  machine_->set_power(on);
  home_.power_pending_until = lv_tick_get() + kPowerPendingMs;
}

// The Home power button's own path minus the tap: the same command and the
// same "Working..." gate (send_power). The toast is skipped under the
// screensaver — a 06:00 turn-on has nobody to read it, and a notice deferred
// to the next touch would be hours stale.
void App::apply_scheduled_power(bool on, bool auto_standby) {
  if (machine_ == nullptr) return;
  send_power(on);
  // Say WHY when the warm-up lead is what fired: "on" minutes before the
  // scheduled time looks like a bug unless the notice names it.
  char msg[72];
  const core::ScheduleConfig& c = schedule_cfg_;
  const int wd = schedule_engine_.fired_on_weekday();
  if (on && c.warmup() > 0 && wd >= 0) {
    char when[12];
    format_clock_min(when, sizeof(when), c.day(wd).on_min,
                     clock_ != nullptr && clock_->use_24h());
    std::snprintf(msg, sizeof(msg), "Smart Warm-up: on %d min before %s", c.warmup(), when);
  } else if (auto_standby) {
    std::snprintf(msg, sizeof(msg), "Auto-standby: %d min since the last shot",
                  c.auto_standby_min);
  } else {
    std::snprintf(msg, sizeof(msg), "%s", on ? "Schedule: turning the machine on"
                                             : "Schedule: machine to standby");
  }
  core::logf("schedule: %s\n", msg);
  if (!screensaver_on_) show_toast(msg);
}

core::DaySchedule& App::sched_edit_day() {
  return schedule_cfg_.same_every_day ? schedule_cfg_.daily
                                      : schedule_cfg_.days[settings_.sched_edit_day];
}

void App::schedule_commit() {
  if (machine_ != nullptr)
    schedule_engine_.set_config(schedule_cfg_, schedule_inputs(machine_->snapshot()));
  if (schedule_ != nullptr) schedule_->set_config(schedule_cfg_);
}

void App::set_schedule_enabled(bool on) {
  schedule_cfg_.enabled = on;
  schedule_commit();
  sync_schedule_controls();
}

void App::set_schedule_same_daily(bool on) {
  // Leaving "same every day" seeds the week from the daily window, so the
  // per-day rows start from what was in force rather than the defaults.
  if (!on && schedule_cfg_.same_every_day) {
    for (core::DaySchedule& d : schedule_cfg_.days) d = schedule_cfg_.daily;
  }
  schedule_cfg_.same_every_day = on;
  schedule_commit();
  sync_schedule_controls();
}

void App::set_schedule_warmup(bool on) {
  schedule_cfg_.warmup_enabled = on;
  schedule_commit();
  sync_schedule_controls();
}

// A chip tap selects that day for editing; the switch under the strip says
// whether it takes part. (The chips were briefly tristate — tap the selected
// one again to toggle the day — to save a row; the two-page layout has the
// room, and one control per question is easier to discover.)
void App::schedule_pick_day(int weekday) {
  if (weekday < 0 || weekday > 6) return;
  settings_.sched_edit_day = weekday;  // UI state only, nothing to persist
  sync_schedule_controls();
}

void App::set_schedule_day_enabled(bool on) {
  if (schedule_cfg_.same_every_day) return;
  schedule_cfg_.days[settings_.sched_edit_day].enabled = on;
  schedule_commit();
  sync_schedule_controls();
}

void App::set_schedule_auto_standby(bool on) {
  schedule_cfg_.auto_standby_enabled = on;
  schedule_commit();
  sync_schedule_controls();
}

void App::schedule_auto_standby_adjust(int dir) {
  schedule_cfg_.auto_standby_min = static_cast<uint8_t>(core::sanitize_auto_standby_min(
      schedule_cfg_.auto_standby_min + dir * core::kAutoStandbyStepMin));
  schedule_commit();
  sync_schedule_controls();
}

void App::schedule_warmup_adjust(int dir) {
  int v = schedule_cfg_.warmup_min + dir;
  if (v < 0) v = 0;
  if (v > core::kWarmupMaxMin) v = core::kWarmupMaxMin;
  schedule_cfg_.warmup_min = static_cast<uint8_t>(v);
  schedule_commit();
  sync_schedule_controls();
}

// One picker changed. Rebuild that time from its hour/minute halves, then keep
// the window legal: the edited end pushes the other end ahead of it rather
// than being refused (a refusal on a dropdown reads as a broken control).
void App::schedule_time_select(bool off, bool hour, int idx) {
  core::DaySchedule& d = sched_edit_day();
  int on = d.on_min;
  int off_m = d.off_min;
  int& v = off ? off_m : on;
  v = hour ? idx * 60 + (v % 60) : (v / 60) * 60 + idx * core::kScheduleStepMin;
  if (!off && on >= off_m) {
    off_m = on + core::kScheduleStepMin;
    if (off_m > core::kScheduleMaxMin) {
      off_m = core::kScheduleMaxMin;
      on = off_m - core::kScheduleStepMin;
    }
  }
  if (off && off_m <= on) {
    on = off_m - core::kScheduleStepMin;
    if (on < 0) {
      on = 0;
      off_m = core::kScheduleStepMin;
    }
  }
  d.on_min = static_cast<uint16_t>(on);
  d.off_min = static_cast<uint16_t>(off_m);
  schedule_commit();
  sync_schedule_controls();
}

// Range slider: VALUE_CHANGED says nothing about which knob moved, so both
// are read every time. The drag only mirrors into the pickers (no NVS write
// per pixel); the release sanitizes (the knobs can meet) and persists.
void App::schedule_slider_changed() {
  if (settings_.sched_slider == nullptr) return;
  core::DaySchedule& d = sched_edit_day();
  d.on_min = static_cast<uint16_t>(lv_slider_get_left_value(settings_.sched_slider) *
                                   core::kScheduleStepMin);
  d.off_min = static_cast<uint16_t>(lv_slider_get_value(settings_.sched_slider) *
                                    core::kScheduleStepMin);
  lv_dropdown_set_selected(settings_.sched_on_hour_dd, d.on_min / 60);
  lv_dropdown_set_selected(settings_.sched_on_min_dd, (d.on_min % 60) / core::kScheduleStepMin);
  lv_dropdown_set_selected(settings_.sched_off_hour_dd, d.off_min / 60);
  lv_dropdown_set_selected(settings_.sched_off_min_dd, (d.off_min % 60) / core::kScheduleStepMin);
}

void App::schedule_slider_released() {
  schedule_slider_changed();
  core::sanitize_day(sched_edit_day());
  schedule_commit();
  sync_schedule_controls();
}

// The first thing a new unit shows, on EVERY boot until a Micra is paired
// (a power cycle mid-setup must not lose it). Three recommended steps, each
// a button; nothing returns here afterwards, so it is framed as "choose a
// starting point" and the rest lives under Settings. "Later" is this boot
// only; only "Don't show again" persists.
void App::open_welcome_modal() {
  // A step already done drops its button and its line says so, so the screen
  // narrows to what is left (it shows until the Micra is paired).
  const bool wifi_done = network_ != nullptr && network_->ssid()[0] != '\0';
  const bool scale_done = scale_provisioner_ != nullptr && !scale_provisioner_->saved_name().empty();
  char body[420];
  std::snprintf(body, sizeof(body),
                "Three steps are recommended to get started:\n\n"
                "- Set up WiFi: sets the clock over NTP (and enables updates and the schedule)%s\n"
                "- Pair Micra: have your Bluetooth token ready\n"
                "- Pair scale: Acaia, Bookoo, Felicita or Varia, for brew by weight%s\n\n"
                "Choose a starting point; the rest is under Settings.",
                wifi_done ? " -- done" : "", scale_done ? " -- done" : "");
  lv_obj_t* card = open_modal("Welcome to Apollo 2", body);
  // A list reads left-aligned; open_modal's body is centred for prose.
  if (lv_obj_t* b = lv_obj_get_child(card, -1)) lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_LEFT, 0);
  lv_obj_t* row = modal_button_row(card);
  if (!wifi_done)
    modal_button(row, "Set up WiFi", ui::theme::accent(), on_welcome_choice<0>, this);
  modal_button(row, "Pair Micra", wifi_done ? ui::theme::accent() : ui::theme::rail(),
               on_welcome_choice<1>, this);
  if (!scale_done)
    modal_button(row, "Pair scale", ui::theme::rail(), on_welcome_choice<2>, this);
  modal_button(row, "Later", ui::theme::rail(), on_welcome_choice<3>, this);
  modal_button(row, "Don't show again", ui::theme::rail(), on_welcome_choice<4>, this);
}

void App::welcome_choose(int choice) {
  if (choice == 4 && provisioner_ != nullptr) provisioner_->set_welcome_seen(true);
  close_modal();
  if (choice == 0) {
    start_wifi_setup();  // the portal + its QR modal
  } else if (choice == 1 || choice == 2) {
    show_tab(1);
    select_settings_section(choice == 1 ? kSectionMicraBt : kSectionScaleBt);
  }
}

void App::open_schedule_warning_modal() {
  lv_obj_t* card = open_modal(
      "Disable app schedules",
      "If the La Marzocco app has a schedule for this machine, turn it off "
      "there. Two schedules will conflict and cause confusion.");
  lv_obj_t* row = modal_button_row(card);
  modal_button(row, "OK", ui::theme::rail(), on_sched_warn_ok, this);
  modal_button(row, "Don't show again", ui::theme::accent(), on_sched_warn_never, this);
}

void App::dismiss_schedule_warning(bool forever) {
  schedule_warned_ = true;
  if (forever && schedule_ != nullptr) schedule_->set_cloud_warning_dismissed(true);
  close_modal();
}

// "Copy times to": the edited day's window (not its enable flag) onto the
// picked day, or every other day. Per-day mode only; the row is hidden
// otherwise.
void App::schedule_copy_times() {
  if (schedule_cfg_.same_every_day || settings_.sched_copy_dd == nullptr) return;
  const int target = static_cast<int>(lv_dropdown_get_selected(settings_.sched_copy_dd));
  const int from = settings_.sched_edit_day;
  const core::DaySchedule src = schedule_cfg_.days[from];
  char msg[48];
  if (target == 0) {
    for (int d = 0; d < 7; ++d) {
      schedule_cfg_.days[d].on_min = src.on_min;
      schedule_cfg_.days[d].off_min = src.off_min;
    }
    std::snprintf(msg, sizeof(msg), "%s's times copied to every day", kDayNames[from]);
  } else {
    const int d = target - 1;
    schedule_cfg_.days[d].on_min = src.on_min;
    schedule_cfg_.days[d].off_min = src.off_min;
    std::snprintf(msg, sizeof(msg), "%s's times copied to %s", kDayNames[from], kDayNames[d]);
  }
  schedule_commit();
  sync_schedule_controls();
  show_toast(msg);
}

void App::set_schedule_axis_labels(bool h24) {
  static const char* const k12[5] = {"12 AM", "6 AM", "12 PM", "6 PM", "12 AM"};
  static const char* const k24[5] = {"0:00", "6:00", "12:00", "18:00", "24:00"};
  for (int i = 0; i < 5; ++i) ui::set_text(settings_.sched_axis_labels[i], h24 ? k24[i] : k12[i]);
}

// Widgets follow schedule_cfg_ + the chip selection. Programmatic switch,
// dropdown and slider writes fire no VALUE_CHANGED, so nothing loops back.
void App::sync_schedule_controls() {
  ui::SettingsWidgets& s = settings_;
  if (s.sched_slider == nullptr) return;
  const core::ScheduleConfig& c = schedule_cfg_;
  auto set_sw = [](lv_obj_t* sw, bool on) {
    if (sw == nullptr || on == lv_obj_has_state(sw, LV_STATE_CHECKED)) return;
    if (on) lv_obj_add_state(sw, LV_STATE_CHECKED);
    else lv_obj_remove_state(sw, LV_STATE_CHECKED);
  };
  auto set_hidden = [](lv_obj_t* o, bool hidden) {
    if (o == nullptr || hidden == lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (hidden) lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
  };
  set_sw(s.sched_enable_switch, c.enabled);
  set_sw(s.sched_same_switch, c.same_every_day);
  set_sw(s.sched_warm_switch, c.warmup_enabled);
  set_sw(s.sched_standby_switch, c.auto_standby_enabled);

  // Per-day mode: the chip strip + the selected day's own switch.
  set_hidden(s.sched_day_row, c.same_every_day);
  set_hidden(s.sched_day_enable_row, c.same_every_day);
  set_hidden(s.sched_copy_row, c.same_every_day);
  const int edit = s.sched_edit_day;
  if (!c.same_every_day) {
    set_sw(s.sched_day_enable_switch, c.days[edit].enabled);
    // Selected: accent outline. Day on: accent fill (when selected) + normal
    // text. Day off: the whole chip at half opacity with muted text, so a
    // selected-but-off day is a faded, outlined chip.
    for (int d = 0; d < 7; ++d) {
      const bool sel = d == edit;
      const bool on = c.days[d].enabled;
      lv_obj_t* chip = s.sched_day_chips[d];
      ui::set_border_color(chip, sel ? ui::theme::accent() : ui::theme::card());
      ui::set_bg_color(chip, sel && on ? ui::theme::accent() : ui::theme::card());
      ui::set_text_color(s.sched_day_labels[d], on ? ui::theme::text() : ui::theme::muted());
      const lv_opa_t opa = on ? LV_OPA_COVER : LV_OPA_50;
      if (lv_obj_get_style_opa(chip, LV_PART_MAIN) != opa) lv_obj_set_style_opa(chip, opa, 0);
    }
  }

  const core::DaySchedule& d = c.same_every_day ? c.daily : c.days[edit];
  lv_dropdown_set_selected(s.sched_on_hour_dd, d.on_min / 60);
  lv_dropdown_set_selected(s.sched_on_min_dd, (d.on_min % 60) / core::kScheduleStepMin);
  lv_dropdown_set_selected(s.sched_off_hour_dd, d.off_min / 60);
  lv_dropdown_set_selected(s.sched_off_min_dd, (d.off_min % 60) / core::kScheduleStepMin);
  // lv_bar clamps each end against the other (value >= start, start <= value),
  // so the order of the two writes depends on which way the window moved.
  const int32_t on_slot = d.on_min / core::kScheduleStepMin;
  const int32_t off_slot = d.off_min / core::kScheduleStepMin;
  if (on_slot > lv_slider_get_value(s.sched_slider)) {
    lv_slider_set_value(s.sched_slider, off_slot, LV_ANIM_OFF);
    lv_slider_set_left_value(s.sched_slider, on_slot, LV_ANIM_OFF);
  } else {
    lv_slider_set_left_value(s.sched_slider, on_slot, LV_ANIM_OFF);
    lv_slider_set_value(s.sched_slider, off_slot, LV_ANIM_OFF);
  }

  char buf[12];
  std::snprintf(buf, sizeof(buf), "%d min", c.warmup_min);
  ui::set_text(s.sched_warm_value, buf);
  std::snprintf(buf, sizeof(buf), "%d min", c.auto_standby_min);
  ui::set_text(s.sched_standby_value, buf);

  // The "Configure schedule" entry carries the window it leads to, so the
  // switch page still says when the machine comes on without a tap. Per-day
  // mode shows the window too while every day that is on shares it; "Per day"
  // only once they differ.
  if (s.sched_config_value != nullptr) {
    const core::DaySchedule* win = nullptr;
    bool same = true;
    if (c.same_every_day) {
      win = &c.daily;
    } else {
      for (const core::DaySchedule& d : c.days) {
        if (!d.enabled) continue;
        if (win == nullptr) win = &d;
        else if (d.on_min != win->on_min || d.off_min != win->off_min) same = false;
      }
    }
    if (win == nullptr) {
      ui::set_text(s.sched_config_value, "No days on");
    } else if (!same) {
      ui::set_text(s.sched_config_value, "Per day");
    } else {
      const bool h24 = clock_ != nullptr && clock_->use_24h();
      char on_s[12], off_s[12], text[28];
      format_clock_min(on_s, sizeof(on_s), win->on_min, h24);
      format_clock_min(off_s, sizeof(off_s), win->off_min, h24);
      std::snprintf(text, sizeof(text), "%s - %s", on_s, off_s);
      ui::set_text(s.sched_config_value, text);
    }
  }
  apply_schedule_clickable();
}

// "6:30 AM" / "06:30" for a minute of the day, following the clock preference.
void App::format_clock_min(char* out, size_t n, int min_of_day, bool h24) {
  const int h = min_of_day / 60, m = min_of_day % 60;
  if (h24) std::snprintf(out, n, "%02d:%02d", h, m);
  else std::snprintf(out, n, "%d:%02d %s", h % 12 == 0 ? 12 : h % 12, m, h < 12 ? "AM" : "PM");
}

// The gate: a paired Micra AND trusted NTP time. Change-detected — this runs
// from every refresh and restyling ~25 widgets at 2 Hz is real work on the S3.
void App::sync_schedule_gate() {
  if (settings_.sched_enable_switch == nullptr || machine_ == nullptr) return;
  const core::Link link = machine_->snapshot().link;
  const bool paired = link != core::Link::Unconfigured && link != core::Link::NeedsToken;
  // Auto-standby needs a shot source: the wired paddle, or a paired scale
  // (whose detector sees shots in Shot detect mode).
  bool shots = true;
  if (brew_ != nullptr) {
    const core::BrewSnapshot b = brew_->snapshot();
    const bool scale_paired =
        scale_provisioner_ != nullptr && !scale_provisioner_->saved_name().empty();
    shots = (b.paddle_hw && b.wired_setting) || scale_paired;
  }
  const int gate = (paired ? 1 : 0) | (ntp_ready() ? 2 : 0) | (shots ? 4 : 0);
  if (gate == schedule_gate_) return;
  schedule_gate_ = gate;
  if (settings_.sched_asb_status != nullptr) {
    if (shots) lv_obj_add_flag(settings_.sched_asb_status, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(settings_.sched_asb_status, LV_OBJ_FLAG_HIDDEN);
  }
  apply_schedule_clickable();
}

void App::apply_schedule_clickable() {
  ui::SettingsWidgets& s = settings_;
  if (s.sched_slider == nullptr) return;
  // The gate greys everything; Enabled = off greys everything but itself;
  // a selected day that is switched off greys its own window controls.
  const bool gate = (schedule_gate_ & 3) == 3;
  const bool ok = gate && schedule_cfg_.enabled;
  const bool day_on = schedule_cfg_.same_every_day ||
                      schedule_cfg_.days[s.sched_edit_day].enabled;
  const bool win = ok && day_on;
  set_clickable(s.sched_enable_switch, gate);
  set_clickable(s.sched_same_switch, ok);
  set_clickable(s.sched_warm_switch, ok);
  set_clickable(s.sched_config_row, ok);
  // Auto-standby counts from the last shot on the monotonic tick: it needs a
  // paired Micra and nothing else — not the clock, not the master switch.
  const bool paired = (schedule_gate_ & 1) != 0;
  const bool asb = paired && schedule_cfg_.auto_standby_enabled;
  set_clickable(s.sched_standby_switch, paired);
  set_clickable(s.sched_timer_switch, asb);
  set_clickable(s.sched_standby_minus, asb && schedule_cfg_.auto_standby_min > core::kAutoStandbyMinMin);
  set_clickable(s.sched_standby_plus, asb && schedule_cfg_.auto_standby_min < core::kAutoStandbyMaxMin);
  if (asb) lv_obj_remove_state(s.sched_standby_value, LV_STATE_DISABLED);
  else lv_obj_add_state(s.sched_standby_value, LV_STATE_DISABLED);
  for (lv_obj_t* chip : s.sched_day_chips) set_clickable(chip, ok);
  set_clickable(s.sched_day_enable_switch, ok);
  set_clickable(s.sched_on_hour_dd, win);
  set_clickable(s.sched_on_min_dd, win);
  set_clickable(s.sched_off_hour_dd, win);
  set_clickable(s.sched_off_min_dd, win);
  set_clickable(s.sched_slider, win);
  set_clickable(s.sched_copy_dd, win);
  set_clickable(s.sched_copy_btn, win);
  const bool warm = ok && schedule_cfg_.warmup_enabled;
  set_clickable(s.sched_warm_minus, warm && schedule_cfg_.warmup_min > 0);
  set_clickable(s.sched_warm_plus, warm && schedule_cfg_.warmup_min < core::kWarmupMaxMin);
  if (warm) lv_obj_remove_state(s.sched_warm_value, LV_STATE_DISABLED);
  else lv_obj_add_state(s.sched_warm_value, LV_STATE_DISABLED);
}

}  // namespace ui
