#pragma once

#include <cstdint>

// "The paddle is still flipped" latch behind the paddle reminder (issue #19).
// With auto-stop the shot ends on its own, so the paddle is easy to leave on;
// this notices. Pure domain logic like core::ReadyChime — no platform, no UI —
// so the host test (tools/paddle_reminder_test.cpp, `make test-reminder`)
// drives the same code the device runs.
//
// Rules:
//   - The clock starts when the PHYSICAL paddle reads on and runs for as long
//     as it stays on, whatever the shot phase. A flush or backflush Apollo
//     drives never counts: those close the line without the paddle moving.
//   - It fires once the paddle has been on for kPaddleReminderMs, then again
//     every kPaddleReminderRepeatMs, until it is silenced or the paddle is
//     flipped back.
//   - silence() quiets it for the rest of THIS hold; the paddle going off
//     clears that, so the next flip is reminded again.
//
// What a fire does (banner, chime, both, nothing) is the caller's setting; the
// latch is fed regardless, so turning the setting on mid-hold picks up the
// state as it is.

namespace core {

// The Micra will not pull a shot past 60 s, so five minutes of paddle-on is
// never a shot in progress.
inline constexpr uint32_t kPaddleReminderMs = 300u * 1000u;

// Once it has fired it is an alarm, not a hint: it comes round every minute
// until someone silences it or flips the paddle back.
inline constexpr uint32_t kPaddleReminderRepeatMs = 60u * 1000u;

// The stored setting ("padrem"): bit 0 = banner, bit 1 = chime. The values
// are stored, so they never change meaning.
enum class PaddleReminderMode : uint8_t {
  kOff = 0,
  kBanner = 1,
  kChime = 2,
  kBannerChime = 3,
};

inline constexpr PaddleReminderMode kPaddleReminderDefault =
    PaddleReminderMode::kBannerChime;

// A stored value from anywhere (an older build, a restored file) to a mode.
inline PaddleReminderMode sanitize_paddle_reminder(int v) {
  return (v < 0 || v > 3) ? kPaddleReminderDefault
                          : static_cast<PaddleReminderMode>(v);
}
inline bool paddle_reminder_banner(PaddleReminderMode m) {
  return (static_cast<uint8_t>(m) & 1u) != 0;
}
inline bool paddle_reminder_chime(PaddleReminderMode m) {
  return (static_cast<uint8_t>(m) & 2u) != 0;
}

class PaddleReminder {
 public:
  // Feed the physical paddle level (BrewSnapshot::paddle_pressed) and a
  // monotonic clock. Returns true on the single poll where a reminder is due
  // and not silenced — the moment to chime.
  bool update(bool paddle_on, uint32_t now_ms) {
    if (!paddle_on) {
      on_ = false;
      due_ = false;
      silenced_ = false;
      return false;
    }
    if (!on_) {  // the flip: start counting
      on_ = true;
      since_ms_ = now_ms;
      return false;
    }
    // Unsigned difference: correct across the 49-day wrap of the clock.
    // The first fire waits the full interval; after it, the short repeat.
    const uint32_t wait = due_ ? kPaddleReminderRepeatMs : kPaddleReminderMs;
    if (now_ms - since_ms_ < wait) return false;
    since_ms_ = now_ms;  // the next repeat counts from this one
    due_ = true;
    return !silenced_;
  }

  // The banner should be up: a reminder has fired during this hold and nobody
  // silenced it.
  bool showing() const { return on_ && due_ && !silenced_; }

  // The banner's button. Holds until the paddle goes off.
  void silence() { silenced_ = true; }

 private:
  bool on_ = false;        // the paddle read on at the last poll
  bool due_ = false;       // a reminder has fired during this hold
  bool silenced_ = false;  // quieted until the paddle goes off
  uint32_t since_ms_ = 0;  // the flip, then each fire
};

}  // namespace core
