#include "watcher.h"

void Watcher::on_radar(bool motion, uint32_t now_ms) {
  motion_now_ = motion;
  if (motion) {
    motion_seen_ = true;
    last_motion_ms_ = now_ms;
  }
}

bool Watcher::should_infer(uint32_t now_ms) const {
  if (!cfg_.radar_required) return true;
  if (motion_now_) return true;
  // Unsigned subtraction stays correct across the 49-day millis() wrap.
  return motion_seen_ && (now_ms - last_motion_ms_) < cfg_.radar_hold_ms;
}

bool Watcher::on_score(float person, uint32_t now_ms, bool alerts_enabled) {
  if (person >= cfg_.threshold) {
    ++hits_;
    misses_ = 0;
  } else {
    ++misses_;
    hits_ = 0;
  }
  if (hits_ >= cfg_.confirm_frames) present_ = true;
  if (misses_ >= cfg_.confirm_frames) present_ = false;

  if (!present_ || !alerts_enabled) return false;
  if (alerted_ever_ && (now_ms - last_alert_ms_) < cfg_.cooldown_ms) return false;
  alerted_ever_ = true;
  last_alert_ms_ = now_ms;
  return true;
}

void Watcher::idle() {
  hits_ = 0;
  misses_ = 0;
  present_ = false;
}
