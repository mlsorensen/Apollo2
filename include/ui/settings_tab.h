#pragma once

#include "core/dose.h"

#include <lvgl.h>

#include "core/scale.h"  // ScaleSettingDesc / kMaxScaleSettings (row slots)
#include "ui/screen.h"

// Settings tab: an lv_menu drill-in, grouped by device with short leaf pages
// under each (short = little to no scrolling, the whole point of the split):
//   - Micra  -> Bluetooth (scan/save/connect/forget/auto-connect)
//               | Controls (Brew + Boiler) | Cleaning | Schedule
//   - Scale  -> Bluetooth (scan/save/connect/forget) | Settings (Target weight)
//   - Device -> Display (brightness/theme/units) | Time & date | WiFi
//               | Backup (settings to/from the card; card-capable boards)
// ui::App owns it — builds the frame here, navigates pages, and (re)populates the
// scan lists. lv_menu provides the page stack + back navigation so we don't
// hand-roll it.

namespace ui {

// Navigation targets (a page each). select_settings_section() loads the page;
// the sim + the post-theme-rebuild restore use these.
enum SettingsSection {
  kSectionMicra = 0,       // Micra chooser (Bluetooth | Controls | Cleaning | Schedule)
  kSectionMicraBt,         // Micra > Bluetooth (connection + auto connect)
  kSectionMicraControls,   // Micra > Controls (Brew + Steam Boiler)
  kSectionMicraCleaning,   // Micra > Cleaning (flush settings + backflush)
  kSectionMicraSchedule,   // Micra > Schedule (the switches)
  kSectionMicraScheduleTimes,  // Micra > Schedule > Configure schedule (the times)
  kSectionScale,           // Scale chooser
  kSectionScaleBt,         // Scale > Bluetooth
  kSectionScaleSettings,   // Scale > Shot settings (target/review/graph)
  kSectionScaleDevice,     // Scale > Device settings (stored on the scale)
  kSectionScaleDisplay,    // Scale > Display (battery style, graph look, bench placement)
  kSectionDevice,          // Device chooser (Display | Time & date | WiFi)
  kSectionDeviceDisplay,   // Device > Display (brightness/dim/theme/units/sound)
  kSectionDeviceTime,      // Device > Time & date (clock + calendar steppers)
  kSectionDeviceWifi,      // Device > WiFi (enable/setup/timezone/NTP)
  kSectionDeviceBackup,    // Device > Backup (settings to/from the card)
  kSectionDeviceStorage,   // Device > Storage (the card: state, identity, space, Mount)
  kSectionCount
};

struct SettingsWidgets {
  lv_obj_t* menu = nullptr;
  lv_obj_t* root_page = nullptr;
  lv_obj_t* micra_page = nullptr;           // chooser: Bluetooth | Controls | Cleaning | Schedule
  lv_obj_t* micra_bt_page = nullptr;        // connection + auto connect
  lv_obj_t* micra_controls_page = nullptr;  // brew + boiler
  lv_obj_t* micra_cleaning_page = nullptr;  // flush settings + backflush
                                            // (paddle-capable boards only)
  lv_obj_t* micra_schedule_page = nullptr;  // scheduled on / standby: the switches
  lv_obj_t* micra_schedule_times_page = nullptr;  // ...> Configure schedule: the times

  // --- Micra > Schedule (core::ScheduleConfig; App owns the values) --------
  // Two pages so neither scrolls: the Schedule page holds one switch per line
  // (Enabled, Same every day, Smart Warm-up, Auto-standby) and a "Configure
  // schedule" entry; that page holds the day chips, the day's own switch, the
  // On at / Off at pickers, the range bar and Copy times to. Every schedule
  // control dims + stops taking touches while the page is gated (no paired
  // Micra, or no trusted NTP time) — silently; the manual says why.
  lv_obj_t* sched_enable_switch = nullptr;     // master on/off
  lv_obj_t* sched_same_switch = nullptr;       // "Same every day"
  lv_obj_t* sched_standby_switch = nullptr;    // Auto-standby: standby N min after the
  lv_obj_t* sched_standby_minus = nullptr;     // last shot (needs only a paired Micra)
  lv_obj_t* sched_standby_value = nullptr;
  lv_obj_t* sched_standby_plus = nullptr;
  lv_obj_t* sched_timer_switch = nullptr;      // "Show auto-standby timer" on the Home card
  lv_obj_t* sched_asb_status = nullptr;        // why auto-standby can't see shots (hidden when it can)
  lv_obj_t* sched_config_row = nullptr;        // "Configure schedule  <window>  >" entry
  lv_obj_t* sched_config_value = nullptr;      // the window summary (nullptr on compact)
  lv_obj_t* sched_day_row = nullptr;           // the Mon..Sun chip strip (hidden
  lv_obj_t* sched_day_chips[7] = {};           // while Same every day is on). Tap
  lv_obj_t* sched_day_labels[7] = {};          // selects the day the rows below edit
  lv_obj_t* sched_day_enable_row = nullptr;    // "Day enabled  [switch]": the selected
  lv_obj_t* sched_day_enable_switch = nullptr; // day takes part (hidden likewise)
  lv_obj_t* sched_on_hour_dd = nullptr;        // On at / Off at: hour + 5-min dropdowns
  lv_obj_t* sched_on_min_dd = nullptr;
  lv_obj_t* sched_off_hour_dd = nullptr;
  lv_obj_t* sched_off_min_dd = nullptr;
  lv_obj_t* sched_slider = nullptr;            // LV_SLIDER_MODE_RANGE, 0..287 (5-min slots)
  lv_obj_t* sched_axis_labels[5] = {};         // hour axis under the slider (0/6/12/18/24)
  lv_obj_t* sched_copy_row = nullptr;          // per-day: "Copy times to [day] [Copy]"
  lv_obj_t* sched_copy_dd = nullptr;           // 0 = all days, 1..7 = Mon..Sun
  lv_obj_t* sched_copy_btn = nullptr;
  lv_obj_t* sched_warm_switch = nullptr;       // warm-up lead on/off
  lv_obj_t* sched_warm_minus = nullptr;        // ...and its minutes stepper
  lv_obj_t* sched_warm_value = nullptr;
  lv_obj_t* sched_warm_plus = nullptr;
  int sched_edit_day = 0;                      // chip selection, 0 = Monday (UI state only)
  lv_obj_t* scale_page = nullptr;           // chooser: Bluetooth | Shot | Device | Display
  lv_obj_t* scale_bt_page = nullptr;        // connection (both slots)
  lv_obj_t* scale_settings_page = nullptr;  // shot settings (target/review/lead-in)
  lv_obj_t* scale_device_page = nullptr;    // device settings (stored on the scale)
  lv_obj_t* scale_display_page = nullptr;   // how the scales show: battery, graph, bench

  // Scale > Device settings > the scale picker ("Scale: Espresso / Bench"),
  // shown only with both slots saved; dev_slot is which one the rows below
  // address (core::ScaleSlot as int).
  lv_obj_t* dev_slot_row = nullptr;
  lv_obj_t* dev_slot_btn = nullptr;
  lv_obj_t* dev_slot_value = nullptr;
  int dev_slot = 0;
  // Scale > Display > "Bench scale on Home" (row hidden without a bench scale).
  lv_obj_t* bench_home_row = nullptr;
  lv_obj_t* bench_home_btn = nullptr;
  lv_obj_t* bench_home_value = nullptr;

  // Scale > Device settings: the settings the SCALE stores (beep, auto-off —
  // core::ScaleSettingDesc). One tap-to-cycle row per descriptor slot;
  // update_scale_view() populates + shows/hides per model and state.
  lv_obj_t* scale_dev_hint = nullptr;         // "Pair a scale..." (none saved)
  lv_obj_t* scale_dev_connect_row = nullptr;  // saved but offline: connect prompt
  lv_obj_t* scale_dev_connect_btn = nullptr;
  lv_obj_t* scale_dev_connect_label = nullptr;
  lv_obj_t* scale_dev_rows[core::kMaxScaleSettings] = {};
  lv_obj_t* scale_dev_labels[core::kMaxScaleSettings] = {};  // row name labels
  lv_obj_t* scale_dev_btns[core::kMaxScaleSettings] = {};    // cycle buttons
  lv_obj_t* scale_dev_values[core::kMaxScaleSettings] = {};  // value labels
  // Battery estimate rows (a partner-mode Umbra only: its gauge freezes after
  // it sleeps, so Apollo estimates). Apollo-side settings, not the scale's.
  lv_obj_t* scale_drain_row = nullptr;    // "Battery drain per day" [-] 15% [+]
  lv_obj_t* scale_drain_minus = nullptr;
  lv_obj_t* scale_drain_value = nullptr;
  lv_obj_t* scale_drain_plus = nullptr;
  lv_obj_t* scale_cal_row = nullptr;      // "Calibrate drain" [Start | Cancel]
  lv_obj_t* scale_cal_btn = nullptr;
  lv_obj_t* scale_cal_label = nullptr;
  lv_obj_t* device_page = nullptr;          // chooser: Display | Time & date | WiFi
  lv_obj_t* device_display_page = nullptr;  // brightness/dim/theme/units/sound
  lv_obj_t* device_time_page = nullptr;     // clock + calendar steppers
  lv_obj_t* device_wifi_page = nullptr;     // enable/status/setup/timezone/NTP

  // --- Micra connection (Bluetooth) ---------------------------------------
  lv_obj_t* saved_row = nullptr;    // "Saved: <name>  [Setup/Connect] [Forget]"
  lv_obj_t* saved_label = nullptr;
  lv_obj_t* setup_btn = nullptr;    // token WiFi setup — shown if no token yet
  lv_obj_t* connect_btn = nullptr;  // Connect/Disconnect — shown once tokened
  lv_obj_t* connect_label = nullptr;
  lv_obj_t* forget_btn = nullptr;
  lv_obj_t* scan_btn = nullptr;
  lv_obj_t* status = nullptr;
  lv_obj_t* list = nullptr;  // container the result rows are added to
  int last_count = -1;       // change detection so the list only rebuilds on change
  bool last_scanning = false;
  bool scan_done = false;    // a scan has finished (shows "none found" vs the hint)

  // --- Scale connection (mirrors the Micra rows; no token) -----------------
  // Two saved rows, one per slot, each "<ROLE>  <name>  [Connect] [Forget]",
  // and a "Swap roles" row between them that shows once both are saved.
  lv_obj_t* scale_saved_row = nullptr;      // the ESPRESSO slot
  lv_obj_t* scale_saved_label = nullptr;
  lv_obj_t* scale_connect_btn = nullptr;
  lv_obj_t* scale_connect_label = nullptr;
  lv_obj_t* scale_forget_btn = nullptr;
  lv_obj_t* bench_saved_row = nullptr;      // the BENCH slot
  lv_obj_t* bench_saved_label = nullptr;
  lv_obj_t* bench_connect_btn = nullptr;
  lv_obj_t* bench_connect_label = nullptr;
  lv_obj_t* bench_forget_btn = nullptr;
  lv_obj_t* scale_swap_btn = nullptr;       // "Swap roles"
  lv_obj_t* scale_scan_btn = nullptr;
  lv_obj_t* scale_status = nullptr;
  lv_obj_t* scale_list = nullptr;
  int scale_last_count = -1;
  bool scale_last_scanning = false;
  bool scale_scan_done = false;

  // Scale target weight stepper (grams)
  lv_obj_t* target_minus = nullptr;
  lv_obj_t* target_plus = nullptr;
  lv_obj_t* target_value = nullptr;
  float target_g = 36.0f;
  // On the Target row (no row of its own: the page already scrolls at
  // 800x480): the learned drip the stop compensates for, and its Reset
  // (confirm modal). Hidden on the compact layout.
  lv_obj_t* target_learned = nullptr;
  lv_obj_t* target_reset_btn = nullptr;
  float learned_g = -1.0f;  // last value shown (the label is rewritten on change only)
  // Shot-review hold stepper (seconds the frozen graph lingers before auto-reset)
  lv_obj_t* review_minus = nullptr;
  lv_obj_t* review_plus = nullptr;
  lv_obj_t* review_value = nullptr;
  int review_hold_s = 30;
  // Detect lead-in stepper (seconds of preinfusion before the detector's flow
  // onset; backdates detect-mode shots to lever-on)
  lv_obj_t* lead_minus = nullptr;
  lv_obj_t* lead_plus = nullptr;
  // Shot settings > Dose: the Record switch and three container rows
  // (value, Capture from the bench scale, Clear).
  lv_obj_t* dose_switch_row = nullptr;
  lv_obj_t* dose_switch = nullptr;
  lv_obj_t* dose_def_row = nullptr;      // "Default dose": [switch] - 18.0 g +
  lv_obj_t* dose_def_switch = nullptr;   //   the value controls exist only while on
  lv_obj_t* dose_def_minus = nullptr;
  lv_obj_t* dose_def_value = nullptr;
  lv_obj_t* dose_def_plus = nullptr;
  lv_obj_t* dose_container_row[core::kMaxDoseContainers] = {};
  lv_obj_t* dose_container_value[core::kMaxDoseContainers] = {};
  lv_obj_t* dose_capture_btn[core::kMaxDoseContainers] = {};
  lv_obj_t* dose_clear_btn[core::kMaxDoseContainers] = {};
  lv_obj_t* lead_value = nullptr;
  int detect_lead_in_s = 3;
  // Shot-graph smoothing cycle button (Off / Light / Medium / Strong)
  lv_obj_t* smooth_btn = nullptr;
  lv_obj_t* smooth_value = nullptr;
  lv_obj_t* drop_neg_flow_switch = nullptr;  // on = clamp negative g/s on the graph
  lv_obj_t* scope_graph_switch = nullptr;    // on = oscilloscope sweep, off = scroll
  // Shot-graph X-window growth cycle button (Snap / Smooth / Continuous)
  lv_obj_t* xgrow_btn = nullptr;
  lv_obj_t* xgrow_value = nullptr;
  lv_obj_t* sbatt_btn = nullptr;    // Scale > Device settings > Battery display
  lv_obj_t* sbatt_value = nullptr;  // (Apollo's own preference: Icon / Percent / Icon + %)
  lv_obj_t* perf_overlay_switch = nullptr;   // on = show LVGL FPS/CPU overlay
  lv_obj_t* detailed_log_switch = nullptr;   // on = steady-state chatter in the log ring
  lv_obj_t* clean_lock_btn = nullptr;        // 30 s touch lockout for wiping the screen
  lv_obj_t* auto_connect_switch = nullptr;   // Micra > Bluetooth: connect to the
                                             // saved machine at boot
  lv_obj_t* chime_vol_minus = nullptr;       // Micra > Controls: warm-up chime
  lv_obj_t* chime_vol_slider = nullptr;      // level. Slider + [-]/[+] + readout
  lv_obj_t* chime_vol_value = nullptr;       // over a LINEAR 0-100 scale (0 =
  lv_obj_t* chime_vol_plus = nullptr;        // Off); audio boards only
  lv_obj_t* chime_mel_btn = nullptr;         // Micra > Controls: warm-up chime
  lv_obj_t* chime_mel_value = nullptr;       // melody cycle (Off / Blue / Pink
                                             // / ...); audio boards only
  lv_obj_t* paddle_reminder_btn = nullptr;   // Micra > Controls: Banner + chime /
  lv_obj_t* paddle_reminder_value = nullptr; // Banner / Chime / Off (paddle boards)
  lv_obj_t* paddle_wiring_btn = nullptr;     // Micra > Controls: Auto / Apollo Link /
  lv_obj_t* paddle_wiring_value = nullptr;   // Opto cable (P4 boards with both sets)
  lv_obj_t* wired_paddle_switch = nullptr;   // Micra: paddle harness in use (off =
                                             // detector-driven "unwired" shots);
                                             // only built on paddle-capable boards
  lv_obj_t* clean_status = nullptr;          // Micra > Cleaning: "needs the wired paddle"
                                             // line (hidden while the relay is available)
  lv_obj_t* flush_btn = nullptr;             // Micra: auto-flush cycle (Off / 3 s / 6 s);
  lv_obj_t* flush_value = nullptr;           // only built on paddle-capable boards
  lv_obj_t* flush_delay_row = nullptr;       // Micra: cup-off -> flush pause cycle
  lv_obj_t* flush_delay_btn = nullptr;       // (3/6/9/15 s); row hidden while the
  lv_obj_t* flush_delay_value = nullptr;     // flush itself is Off
  lv_obj_t* backflush_btn = nullptr;         // Micra > Cleaning: opens the
                                             // backflush screen

  // --- Brew temp stepper (continuous, tenths) ------------------------------
  lv_obj_t* brew_minus = nullptr;
  lv_obj_t* brew_plus = nullptr;
  lv_obj_t* brew_value = nullptr;
  float brew_target = 0.0f;
  bool brew_dirty = false;  // uncommitted local edit; until set, tracks the machine

  // --- Boiler/steam stepper (3 discrete levels) + on/off switch ------------
  lv_obj_t* steam_switch = nullptr;
  lv_obj_t* boiler_minus = nullptr;
  lv_obj_t* boiler_plus = nullptr;
  lv_obj_t* boiler_value = nullptr;
  lv_obj_t* boiler_sub = nullptr;  // "Level N"
  int boiler_level = 0;            // 0..2 -> kSteamLevelsC
  bool boiler_dirty = false;
  bool steam_enabled = true;
  bool steam_enable_dirty = false;

  // --- Device section ------------------------------------------------------
  lv_obj_t* brightness_minus = nullptr;
  lv_obj_t* brightness_plus = nullptr;
  lv_obj_t* brightness_value = nullptr;
  int brightness = 100;

  // Screen-dim timeout cycle button (Off / 15 min / 30 min)
  lv_obj_t* dim_btn = nullptr;
  lv_obj_t* dim_value = nullptr;
  int screen_timeout_min = 0;

  // Idle-screen style cycle button (Lion / Apollo / Alternate / Dim / Off); the whole row hides while
  // Screen dim is Off — no timeout, nothing to style.
  lv_obj_t* saver_row = nullptr;
  lv_obj_t* saver_btn = nullptr;
  lv_obj_t* saver_value = nullptr;
  int screensaver_style = 0;

  // Time & date dropdowns ("Time" = hour/minute, "Date" = month/day/year; a
  // stepper per field made the page scroll). App owns the options + selection
  // (hour labels depend on 12/24h, day count on the month; shot history needs
  // a real date — NTP sets all of this automatically when WiFi is on, these
  // are the offline path).
  lv_obj_t* hour_dd = nullptr;
  lv_obj_t* minute_dd = nullptr;
  lv_obj_t* month_dd = nullptr;
  lv_obj_t* day_dd = nullptr;
  lv_obj_t* year_dd = nullptr;
  lv_obj_t* clock_mode_switch = nullptr;  // on = 24-hour, off = 12-hour
  lv_obj_t* units_switch = nullptr;       // on = Fahrenheit, off = Celsius
  int set_hour = 12;
  int set_minute = 0;
  int set_year = 2026;  // seed when the clock has no real date yet
  int set_month = 1;
  int set_day = 1;
  bool clock_24h = true;

  lv_obj_t* theme_btn = nullptr;
  lv_obj_t* theme_value = nullptr;
  int theme_index = 0;

  // --- WiFi (station + NTP time) ---
  lv_obj_t* wifi_switch = nullptr;      // enable/disable joining home WiFi
  lv_obj_t* wifi_status = nullptr;      // "Connected to HomeWiFi" / "Off" / "Connecting"
  lv_obj_t* wifi_addr_row = nullptr;    // Address row (hidden unless connected):
  lv_obj_t* wifi_addr_value = nullptr;  //   "192.168.1.42 (DHCP)"
  lv_obj_t* wifi_addr_sub = nullptr;    //   "gateway 192.168.1.1 · mask 255.255.255.0"
  lv_obj_t* wifi_setup_btn = nullptr;   // "Set up" -> AP credential portal
  lv_obj_t* wifi_forget_btn = nullptr;  // clear saved credentials
  lv_obj_t* tz_dropdown = nullptr;      // timezone picker (POSIX TZ under the
                                        // hood; lives on the Time & date page)
  lv_obj_t* ntp_switch = nullptr;       // sync clock from NTP while connected (default on)
  lv_obj_t* update_check_row = nullptr;     // "Check for updates" cadence row
  lv_obj_t* update_check_btn = nullptr;     // cycle: Off / On boot / Daily
  lv_obj_t* update_check_value = nullptr;   // its label (hidden if no source)
  lv_obj_t* beta_row = nullptr;             // "Beta updates" (hidden if cadence Off)
  lv_obj_t* beta_switch = nullptr;
  lv_obj_t* click_sound_switch = nullptr;  // button-press click (audio boards only)

  // Device > Backup (storage-capable boards only; nullptr elsewhere). Settings
  // travel to replacement hardware on the same card the shot history is on.
  lv_obj_t* device_backup_page = nullptr;
  lv_obj_t* backup_status = nullptr;  // what's on the card right now
  lv_obj_t* backup_btn = nullptr;     // "Back up settings" -> confirm modal
  lv_obj_t* restore_btn = nullptr;    // "Restore settings" -> confirm modal

  // Device > Storage (same boards as Backup). The card is probed once at boot
  // and otherwise only from here (shared SDMMC controller with the P4's radio
  // — see platform/shot_store.h). Status row carries the Mount/Unmount button.
  lv_obj_t* device_storage_page = nullptr;
  lv_obj_t* storage_status_value = nullptr;  // "Mounted" / "No card" / ...
  lv_obj_t* storage_mount_btn = nullptr;     // label flips Mount <-> Unmount
  lv_obj_t* storage_mount_label = nullptr;
  lv_obj_t* storage_card_row = nullptr;      // "SanDisk SC32G" / "29.7 GB, FAT32"
  lv_obj_t* storage_card_value = nullptr;
  lv_obj_t* storage_card_sub = nullptr;
  lv_obj_t* storage_space_row = nullptr;     // "12 MB used" / "29.6 GB free of 29.7 GB"
  lv_obj_t* storage_space_value = nullptr;
  lv_obj_t* storage_space_sub = nullptr;
};

// with_wired_paddle: build the Micra "Wired paddle" switch (paddle-capable
// boards only — elsewhere unwired mode isn't a choice, it's all there is).
// with_backup: build Device > Backup AND Device > Storage (boards with a card slot).
void build_settings_tab(lv_obj_t* parent, const ScreenProfile& screen,
                        bool with_brightness, bool with_sound,
                        bool with_wired_paddle, bool with_paddle_wiring, bool with_backup,
                        SettingsWidgets& out);

// Navigate to a section's page (kSectionMicra / kSectionScale / kSectionDevice).
void settings_select_section(SettingsWidgets& w, int section);

// Jump back to the root page from any depth and drop the page history, so the
// header's Back button disappears (lv_menu_set_page alone PUSHES onto the
// history). Tapping the Settings tab while already on it lands here.
void settings_go_root(SettingsWidgets& w);

// The lv_menu page a section navigates to (nullptr before build). App uses it
// to save/restore a page's scroll position across a theme rebuild.
lv_obj_t* settings_section_page(const SettingsWidgets& w, int section);

}  // namespace ui
