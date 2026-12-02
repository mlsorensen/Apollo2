#pragma once

#include <cstdint>
#include <vector>

// Host display backend: drives LVGL into an in-memory framebuffer and writes
// it out as a PNG. This is the "screen" half of the simulator. The on-device
// build will have a parallel backend that pushes the same LVGL output to the
// real RGB panel instead. The UI layer talks to neither directly.
//
// We render at LV_COLOR_DEPTH 16 (RGB565) to match the real panel, so colors
// in the PNG reflect what the hardware will actually show. The LVGL display
// handle is kept as an opaque pointer so this header stays free of LVGL types.

namespace host {

// Hold the LVGL tick at `ms` for a render whose picture shows time since boot
// (Stats > Info's Uptime), so the render does not depend on how long the sim
// has been running. unpin_tick() lets the clock run on from that value; pin
// only forwards, the tick must never go back.
void pin_tick(uint32_t ms);
void unpin_tick();

class PngDisplay {
 public:
  PngDisplay(int width, int height);
  ~PngDisplay();

  PngDisplay(const PngDisplay&) = delete;
  PngDisplay& operator=(const PngDisplay&) = delete;

  // Synchronously render the active LVGL screen into the framebuffer.
  void render_frame();

  // Write the most recently rendered frame to `path` as a PNG. Returns false
  // on write failure. Call render_frame() first.
  bool save_png(const char* path) const;

  // Called by the LVGL flush callback (file-local in the .cpp) to deposit the
  // finished RGB565 frame. Not intended for external use.
  void absorb_frame(const uint8_t* rgb565, int width, int height);

 private:
  int width_;
  int height_;
  void* display_;                    // lv_display_t* (opaque here)
  std::vector<uint8_t> render_buf_;  // RGB565 buffer LVGL draws into
  std::vector<uint8_t> rgb888_;      // converted, ready for PNG encoding
};

}  // namespace host
