#pragma once

#include "core/scale.h"

// Host stand-in for a Bluetooth scale. On the device this role is played by the
// NimBLE ScaleLink; here it returns canned state so the scale-aware UI can be
// designed and rendered on a laptop. Setters let the simulator render specific
// states (connected vs not).

namespace host {

class FakeScale : public core::IScale {
 public:
  core::ScaleSnapshot snapshot() const override {
    return core::ScaleSnapshot{
        .name = bench_ ? "BOOKOO_SC_U400037" : lunar_ ? "LUNAR-A1B2" : umbra_ ? "UMBRA-7F3A"
                                                                       : "BOOKOO_THEMIS",
        .connected = connected_,
        .weight_g = bench_ ? bench_weight_ : 36.4f,
        .timer_ms = 27000,
        .battery_valid = true,
        .battery_pct = bench_ ? 84 : battery_estimated_ ? 41 : 78,
        .battery_estimated = !bench_ && battery_estimated_,
        .seq = 1,
    };
  }
  core::ScaleFeatures features() const override {
    return core::ScaleFeatures{.tare = true,
                               .flow = true,
                               .timer = true,
                               .battery = true,
                               .battery_low_pct = 15,
                               .sleep = umbra_};
  }
  void tare() override {}

  // On-scale settings, canned per persona: the Bookoo exposes its buzzer
  // volume (Off/1-3, the vendor app's range), the Umbra a Beep on/off — both
  // with an auto-off timer.
  int device_setting_count() const override {
    return lunar_ ? 4 : 2;  // mirrors AcaiaDriver: the Umbra has no Unit row
  }
  core::ScaleSettingDesc device_setting(int i) const override {
    static constexpr const char* kOnOff[] = {"Off", "On"};
    static constexpr const char* kBookooOff[] = {"5 min", "10 min", "15 min",
                                                 "20 min", "30 min"};
    static constexpr const char* kUmbraSleep[] = {"Off", "1 min", "5 min",
                                                  "10 min", "30 min"};
    static constexpr const char* kLunarSleep[] = {"Off",    "5 min",  "10 min",
                                                  "20 min", "30 min", "60 min"};
    static constexpr const char* kModes[] = {"1 - Weighing",  "2 - Dual display",
                                             "3 - Pour over", "4 - Espresso",
                                             "5 - Espr + timer", "6 - Auto-tare"};
    static constexpr const char* kBeepVol[] = {"Off", "1", "2", "3"};
    if (i == 0)
      return lunar_ ? core::ScaleSettingDesc{"Beep", kBeepVol, 4,
                                             /*read_only=*/false,
                                             /*writable_count=*/2,
                                             /*nonzero_confirms=*/true}
             : umbra_ ? core::ScaleSettingDesc{"Beep", kOnOff, 2}
                      : core::ScaleSettingDesc{"Beep", kBeepVol, 4};
    if (i == 1)
      return lunar_ ? core::ScaleSettingDesc{"Auto sleep", kLunarSleep, 6}
             : umbra_ ? core::ScaleSettingDesc{"Auto sleep", kUmbraSleep, 5}
                      : core::ScaleSettingDesc{"Auto-off", kBookooOff, 5};
    if (i == 2 && lunar_) {
      static constexpr const char* kUnits[] = {"g", "oz"};
      return core::ScaleSettingDesc{"Unit", kUnits, 2};
    }
    if (i == 3 && lunar_)
      return core::ScaleSettingDesc{"Mode", kModes, 6, /*read_only=*/true};
    return core::ScaleSettingDesc{};
  }
  int device_setting_value(int i) const override {
    return (i >= 0 && i < 4) ? setting_value_[i] : -1;
  }
  void set_device_setting(int i, int v) override {
    if (i >= 0 && i < 4 && v >= 0 && v < device_setting(i).option_count)
      setting_value_[i] = v;
  }

  // The partner Umbra's battery estimate (Apollo-side rows; Umbra persona).
  core::ScaleBatteryInfo battery_info() const override {
    if (!umbra_ || bench_) return core::ScaleBatteryInfo{};
    return core::ScaleBatteryInfo{.supported = true,
                                  .rate_pct_per_day = drain_,
                                  .armed = armed_,
                                  .sleep_off = setting_value_[1] == 0,
                                  .cal_drop_pct = last_cal_ > 0 ? 62 : last_cal_ == -3 ? 4 : 0,
                                  .cal_hours = last_cal_ > 0 ? 213 : last_cal_ == -3 ? 18 : 0,
                                  .level_pct = cal_level_};
  }
  void set_battery_drain_rate(int pct_per_day) override { drain_ = pct_per_day; }
  void set_battery_calibration(bool armed) override { armed_ = armed; }
  int take_battery_calibration_result() override {
    const int r = cal_result_;
    cal_result_ = -1;
    if (r != -1) last_cal_ = r;  // the measurement stays readable, as on the link
    return r;
  }

  void set_connected(bool c) { connected_ = c; }
  // Render poses: the battery shown as an estimate (a frozen Umbra gauge), a
  // finished calibration waiting for its Store / Discard modal.
  void set_battery_estimated(bool e) { battery_estimated_ = e; }
  void set_calibration_result(int pct_per_day) { cal_result_ = pct_per_day; }
  void set_calibration_level(int pct) { cal_level_ = pct; }  // what a run would start from
  // Bench persona: the counter scale (a Bookoo Ultra with a milk jug on it).
  void set_bench(bool b) { bench_ = b; }
  void set_bench_weight(float g) { bench_weight_ = g; }  // dose poses: a loaded portafilter
  // Umbra persona: sleep-capable scale, for rendering the "Sleeping" Home state.
  void set_umbra(bool u) { umbra_ = u; }
  // Lunar persona: Acaia with a Unit row + the read-only weighing-mode row.
  void set_lunar(bool l) {
    lunar_ = l;
    setting_value_[0] = l ? 2 : 3;  // Beep: Lunar volume 2 (doc default) vs gear 3
  }

 private:
  bool connected_ = true;
  bool umbra_ = false;
  bool lunar_ = false;
  bool bench_ = false;
  float bench_weight_ = 412.5f;
  bool battery_estimated_ = false;
  bool armed_ = false;
  int drain_ = 15;
  int cal_result_ = -1;
  int last_cal_ = -1;
  int cal_level_ = 62;
  int setting_value_[4] = {3, 2, 0, 3};  // Beep / Auto-off / Unit g / Mode 4
};

}  // namespace host
