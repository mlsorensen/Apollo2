// Host check of the Felicita driver's frame decode (make test-felicita).
// The ounce frames are the ones captured on an Arc for issue #17; we have no
// Felicita on the bench, so these are the driver's only regression evidence.
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "core/scale_driver.h"
#include "core/system.h"

namespace core {
uint32_t now_ms() { return 0; }
void sleep_ms(uint32_t) {}
void logf(const char*, ...) {}
bool log_detail() { return false; }
void set_log_detail(bool) {}
std::shared_ptr<IScaleDriver> make_felicita_driver();
}  // namespace core

namespace {

struct Sink : core::IScaleSink {
  float w = 0.0f;
  int weights = 0;
  void on_weight(float grams) override { w = grams; ++weights; }
  void on_timer(uint32_t) override {}
  void on_battery(int) override {}
  void on_device_setting(int, int) override {}
};

int g_fail = 0;

void expect(core::IScaleDriver& d, const char* what, const uint8_t (&frame)[18],
            float want_g, float tol) {
  Sink s;
  d.on_notify(frame, sizeof(frame), s);
  const bool ok = s.weights == 1 && std::fabs(s.w - want_g) <= tol;
  std::printf("%s %-34s -> %.2f g (want %.2f)\n", ok ? "ok  " : "FAIL", what,
              static_cast<double>(s.w), static_cast<double>(want_g));
  if (!ok) ++g_fail;
}

}  // namespace

int main() {
  auto d = core::make_felicita_driver();

  // Gram mode (an Arc at zero, and a made-up 36.50 g / -12.34 g in the same layout).
  const uint8_t g_zero[18] = {0x01, 0x02, 0x2b, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
                              0x20, 0x67, 0x43, 0xe3, 0x4f, 0x22, 0x8c, 0x0d, 0x0a};
  const uint8_t g_pos[18] = {0x01, 0x02, 0x2b, 0x30, 0x30, 0x33, 0x36, 0x35, 0x30,
                             0x20, 0x67, 0x43, 0xe3, 0x4f, 0x22, 0x8c, 0x0d, 0x0a};
  const uint8_t g_neg[18] = {0x01, 0x02, 0x2d, 0x30, 0x30, 0x31, 0x32, 0x33, 0x34,
                             0x20, 0x67, 0x43, 0xe3, 0x4f, 0x22, 0x8c, 0x0d, 0x0a};
  expect(*d, "grams +000000", g_zero, 0.0f, 0.001f);
  expect(*d, "grams +003650", g_pos, 36.50f, 0.001f);
  expect(*d, "grams -001234", g_neg, -12.34f, 0.001f);

  // Ounce mode, captured (issue #17). The first two are an object that reads
  // 33.1 g in gram mode, one 0.002 oz step apart.
  const uint8_t oz_a[18] = {0x01, 0x02, 0x2b, 0x30, 0x31, 0x31, 0x36, 0x38, 0x30,
                            0x6f, 0x7a, 0x43, 0x43, 0x3c, 0x22, 0x98, 0x0d, 0x0a};
  const uint8_t oz_b[18] = {0x01, 0x02, 0x2b, 0x30, 0x31, 0x31, 0x36, 0x36, 0x30,
                            0x6f, 0x7a, 0x43, 0x85, 0x3b, 0x22, 0x98, 0x0d, 0x0a};
  const uint8_t oz_c[18] = {0x01, 0x02, 0x2b, 0x30, 0x32, 0x31, 0x34, 0x32, 0x30,
                            0x6f, 0x7a, 0x43, 0xda, 0x5e, 0x22, 0x98, 0x0d, 0x0a};
  const uint8_t oz_neg[18] = {0x01, 0x02, 0x2d, 0x30, 0x39, 0x36, 0x36, 0x34, 0x30,
                              0x6f, 0x7a, 0x43, 0x88, 0x75, 0x22, 0x98, 0x0d, 0x0a};
  const uint8_t oz_zero[18] = {0x01, 0x02, 0x2b, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
                               0x6f, 0x7a, 0x43, 0xe3, 0x4f, 0x22, 0x98, 0x0d, 0x0a};
  const uint8_t oz_nzero[18] = {0x01, 0x02, 0x2d, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30,
                                0x6f, 0x7a, 0x43, 0xe3, 0x4f, 0x22, 0x98, 0x0d, 0x0a};
  expect(*d, "ounces +011680 (the 33.1 g object)", oz_a, 33.1f, 0.06f);
  expect(*d, "ounces +011660 (one step lower)", oz_b, 33.1f, 0.06f);
  expect(*d, "ounces +021420", oz_c, 60.72f, 0.01f);
  expect(*d, "ounces -096640", oz_neg, -273.97f, 0.01f);
  expect(*d, "ounces +000000", oz_zero, 0.0f, 0.001f);
  expect(*d, "ounces -000000", oz_nzero, 0.0f, 0.001f);

  // Switching back to grams mid-session resumes the gram scale at once.
  expect(*d, "grams again after ounces", g_pos, 36.50f, 0.001f);

  // A malformed digit or a short frame yields no weight.
  uint8_t bad[18];
  for (int i = 0; i < 18; ++i) bad[i] = g_pos[i];
  bad[5] = 'x';
  Sink s;
  d->on_notify(bad, sizeof(bad), s);
  d->on_notify(g_pos, 17, s);
  if (s.weights != 0) {
    std::printf("FAIL malformed/short frame produced a weight\n");
    ++g_fail;
  }

  if (g_fail != 0) {
    std::printf("felicita: %d check(s) FAILED\n", g_fail);
    return 1;
  }
  std::printf("felicita: all checks passed\n");
  return 0;
}
