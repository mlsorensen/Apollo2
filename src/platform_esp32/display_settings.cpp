#include "platform_esp32/display_settings.h"

#include "platform_esp32/board_config.h"
#include "platform_esp32/config.h"
#include "platform_esp32/display.h"

namespace platform {

DisplaySettings::DisplaySettings(Display& display, Config& config)
    : display_(display), config_(config) {}

int DisplaySettings::brightness() const { return config_.brightness(); }

void DisplaySettings::set_brightness(int percent) {
  display_.set_brightness(percent);  // live
  config_.set_brightness(percent);   // persist
}

bool DisplaySettings::supports_brightness() const { return board::kSupportsBrightness; }

int DisplaySettings::screen_timeout_min() const { return config_.screen_timeout_min(); }

void DisplaySettings::set_screen_timeout_min(int minutes) {
  config_.set_screen_timeout_min(minutes);
}

void DisplaySettings::set_screensaver(SaverMode mode) {
  // Live backlight only — the persisted preference stays what the user set.
  switch (mode) {
    case SaverMode::kDim:
      // Bouncing-logo saver: dim where the backlight can PWM; boards that can
      // only switch stay at full so the logo remains visible (Blank is the
      // style for going dark on those).
      display_.set_brightness(board::kSupportsBrightness ? board::kSaverDimPercent
                                                         : 100);
      break;
    case SaverMode::kBlank:
      display_.set_brightness(0);  // true off on every backlight path
      break;
    case SaverMode::kOff:
      display_.set_brightness(board::kSupportsBrightness ? config_.brightness() : 100);
      break;
  }
}

bool DisplaySettings::flash_write_disturbs_display() const {
#if defined(BOARD_DISPLAY_RGB)
  return true;  // continuous PSRAM scanout; flash writes stall the bus
#else
  return false;
#endif
}

int DisplaySettings::screensaver_style() const { return config_.screensaver_style(); }

void DisplaySettings::set_screensaver_style(int style) {
  config_.set_screensaver_style(style);
}

int DisplaySettings::theme() const { return config_.theme(); }

void DisplaySettings::set_theme(int index) { config_.set_theme(index); }  // UI applies it

bool DisplaySettings::use_fahrenheit() const { return config_.use_fahrenheit(); }

void DisplaySettings::set_use_fahrenheit(bool on) { config_.set_use_fahrenheit(on); }

bool DisplaySettings::drop_negative_flow() const { return config_.drop_negative_flow(); }

void DisplaySettings::set_drop_negative_flow(bool on) { config_.set_drop_negative_flow(on); }

bool DisplaySettings::scope_graph() const { return config_.scope_graph(); }

void DisplaySettings::set_scope_graph(bool on) { config_.set_scope_graph(on); }

int DisplaySettings::flow_smooth() const { return config_.flow_smooth(); }

void DisplaySettings::set_flow_smooth(int level) { config_.set_flow_smooth(level); }

int DisplaySettings::shot_window_growth() const { return config_.shot_window_growth(); }

void DisplaySettings::set_shot_window_growth(int mode) {
  config_.set_shot_window_growth(mode);
}

int DisplaySettings::scale_battery_style() const { return config_.scale_battery_style(); }

void DisplaySettings::set_scale_battery_style(int style) {
  config_.set_scale_battery_style(style);
}

int DisplaySettings::bench_home_style() const { return config_.bench_home_style(); }

void DisplaySettings::set_bench_home_style(int style) { config_.set_bench_home_style(style); }

bool DisplaySettings::show_standby_timer() const { return config_.show_standby_timer(); }

void DisplaySettings::set_show_standby_timer(bool on) { config_.set_show_standby_timer(on); }

bool DisplaySettings::perf_overlay() const { return config_.perf_overlay(); }

bool DisplaySettings::click_sound() const { return config_.click_sound(); }

void DisplaySettings::set_click_sound(bool on) { config_.set_click_sound(on); }

int DisplaySettings::ready_chime_volume() const { return config_.ready_chime_volume(); }

int DisplaySettings::ready_chime_melody() const { return config_.ready_chime_melody(); }

void DisplaySettings::set_ready_chime_melody(int melody) {
  config_.set_ready_chime_melody(melody);
}

int DisplaySettings::paddle_reminder() const { return config_.paddle_reminder(); }

void DisplaySettings::set_paddle_reminder(int mode) { config_.set_paddle_reminder(mode); }

void DisplaySettings::set_ready_chime_volume(int percent) {
  config_.set_ready_chime_volume(percent);
}

void DisplaySettings::set_perf_overlay(bool on) { config_.set_perf_overlay(on); }
bool DisplaySettings::detailed_log() const { return config_.detailed_log(); }
void DisplaySettings::set_detailed_log(bool on) { config_.set_detailed_log(on); }

}  // namespace platform
