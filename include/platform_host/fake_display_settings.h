#pragma once

#include "core/display_settings.h"

// Host stand-in so the Display settings render in the simulator.

namespace host {

class FakeDisplaySettings : public core::IDisplaySettings {
 public:
  int brightness() const override { return brightness_; }
  void set_brightness(int percent) override { brightness_ = percent; }
  bool supports_brightness() const override { return true; }
  int screen_timeout_min() const override { return screen_timeout_min_; }
  void set_screen_timeout_min(int minutes) override { screen_timeout_min_ = minutes; }
  void set_screensaver(SaverMode) override {}  // no backlight to dim in the sim
  int screensaver_style() const override { return screensaver_style_; }
  void set_screensaver_style(int style) override { screensaver_style_ = style; }
  int theme() const override { return theme_; }
  void set_theme(int index) override { theme_ = index; }
  bool use_fahrenheit() const override { return fahrenheit_; }
  void set_use_fahrenheit(bool on) override { fahrenheit_ = on; }
  bool drop_negative_flow() const override { return drop_negative_flow_; }
  void set_drop_negative_flow(bool on) override { drop_negative_flow_ = on; }
  bool scope_graph() const override { return scope_graph_; }
  void set_scope_graph(bool on) override { scope_graph_ = on; }
  int flow_smooth() const override { return flow_smooth_; }
  void set_flow_smooth(int level) override { flow_smooth_ = level; }
  int shot_window_growth() const override { return shot_window_growth_; }
  void set_shot_window_growth(int mode) override { shot_window_growth_ = mode; }
  int scale_battery_style() const override { return scale_battery_style_; }
  void set_scale_battery_style(int style) override { scale_battery_style_ = style; }
  int bench_home_style() const override { return bench_home_style_; }
  void set_bench_home_style(int style) override { bench_home_style_ = style; }
  bool show_standby_timer() const override { return show_standby_timer_; }
  void set_show_standby_timer(bool on) override { show_standby_timer_ = on; }
  bool perf_overlay() const override { return perf_overlay_; }
  void set_perf_overlay(bool on) override { perf_overlay_ = on; }
  bool detailed_log() const override { return detailed_log_; }
  void set_detailed_log(bool on) override { detailed_log_ = on; }
  bool click_sound() const override { return click_sound_; }
  void set_click_sound(bool on) override { click_sound_ = on; }
  int ready_chime_volume() const override { return ready_chime_volume_; }
  void set_ready_chime_volume(int percent) override { ready_chime_volume_ = percent; }
  int ready_chime_melody() const override { return ready_chime_melody_; }
  void set_ready_chime_melody(int melody) override { ready_chime_melody_ = melody; }
  int paddle_reminder() const override { return paddle_reminder_; }
  void set_paddle_reminder(int mode) override { paddle_reminder_ = mode; }

 private:
  int brightness_ = 80;
  int screen_timeout_min_ = 30;  // matches the device default
  int screensaver_style_ = 0;    // kSaverLion, the device default
  int theme_ = 0;
  bool fahrenheit_ = false;
  bool drop_negative_flow_ = true;
  bool scope_graph_ = true;  // matches the device default
  int flow_smooth_ = 1;      // light
  int shot_window_growth_ = 2;  // continuous, the device default
  int scale_battery_style_ = 0;  // icon, the device default
  int bench_home_style_ = 0;     // in the SCALE card, the device default
  bool show_standby_timer_ = false;
  bool perf_overlay_ = false;
  bool detailed_log_ = false;
  bool click_sound_ = true;
  int ready_chime_volume_ = 50;  // matches the device default
  int ready_chime_melody_ = 1;   // 1 = Blue (device default)
  int paddle_reminder_ = 3;      // banner + chime (device default)
};

}  // namespace host
