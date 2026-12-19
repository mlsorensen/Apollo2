#pragma once

#include "core/display_settings.h"

namespace platform {

class Display;
class Config;

// Implements core::IDisplaySettings: applies brightness to the backlight (via
// Display) and persists it to NVS (via Config). Keeps Display free of NVS.
class DisplaySettings : public core::IDisplaySettings {
 public:
  DisplaySettings(Display& display, Config& config);

  int brightness() const override;
  void set_brightness(int percent) override;
  bool supports_brightness() const override;
  int screen_timeout_min() const override;
  void set_screen_timeout_min(int minutes) override;
  void set_screensaver(SaverMode mode) override;
  int screensaver_style() const override;
  void set_screensaver_style(int style) override;
  bool flash_write_disturbs_display() const override;
  int theme() const override;
  void set_theme(int index) override;
  bool use_fahrenheit() const override;
  void set_use_fahrenheit(bool on) override;
  bool drop_negative_flow() const override;
  void set_drop_negative_flow(bool on) override;
  bool scope_graph() const override;
  void set_scope_graph(bool on) override;
  int flow_smooth() const override;
  void set_flow_smooth(int level) override;
  int shot_window_growth() const override;
  void set_shot_window_growth(int mode) override;
  int scale_battery_style() const override;
  void set_scale_battery_style(int style) override;
  int bench_home_style() const override;
  void set_bench_home_style(int style) override;
  bool show_standby_timer() const override;
  void set_show_standby_timer(bool on) override;
  bool perf_overlay() const override;
  void set_perf_overlay(bool on) override;
  bool detailed_log() const override;
  void set_detailed_log(bool on) override;
  bool click_sound() const override;
  void set_click_sound(bool on) override;
  int ready_chime_volume() const override;
  void set_ready_chime_volume(int percent) override;
  int ready_chime_melody() const override;
  void set_ready_chime_melody(int melody) override;
  int paddle_reminder() const override;
  void set_paddle_reminder(int mode) override;

 private:
  Display& display_;
  Config& config_;
};

}  // namespace platform
