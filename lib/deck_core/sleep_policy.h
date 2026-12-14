#pragma once
#include <stdint.h>

namespace deck {

// Idle render cadence: launcher animates the mascot at ~5.5 FPS (180 ms),
// while active apps (e.g. SSH) repaint at 1000 ms unless request_render() fires.
inline uint32_t idle_render_interval_ms(int current_app) {
  return (current_app < 0) ? 180u : 1000u;
}

// Idle light-sleep trigger: pwr_light_s == 0 disables idle sleep.
inline bool should_enter_light_sleep(uint32_t idle_ms, uint16_t pwr_light_s) {
  if (pwr_light_s == 0) return false;
  return idle_ms > (uint32_t)pwr_light_s * 1000u;
}

// Debounced sleep-button state machine (active-low BOOT button).
// Returns true when a valid press-and-release (>40 ms) should enter light sleep.
struct SleepBtnState {
  uint32_t down_ms = 0;
  bool ignore_hold = false;

  bool update(bool down, uint32_t now_ms, uint32_t *last_activity_ms = nullptr) {
    if (ignore_hold) {
      if (!down) ignore_hold = false;
      down_ms = 0;
      return false;
    }
    if (down) {
      if (down_ms == 0) {
        down_ms = now_ms;
        if (last_activity_ms) *last_activity_ms = now_ms;
      }
      return false;
    }
    if (down_ms != 0) {
      uint32_t held = now_ms - down_ms;
      down_ms = 0;
      return held > 40;
    }
    return false;
  }

  void on_wake() {
    down_ms = 0;
    ignore_hold = true;
  }
};

}  // namespace deck
