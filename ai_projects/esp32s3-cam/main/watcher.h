// Detection policy: decides when the camera should be running inference and
// when a stream of per-frame person scores becomes an alert. Pure logic, no
// ESP-IDF dependencies, unit-tested on the host (test/host_test.cc).
#pragma once

#include <cstdint>

struct WatchConfig {
  float threshold = 0.6f;        // person probability counted as a "hit"
  int confirm_frames = 3;        // consecutive hits to confirm presence (and misses to clear it)
  uint32_t cooldown_ms = 30000;  // minimum gap between two alerts
  uint32_t radar_hold_ms = 10000;  // keep inferring this long after the last radar motion
  bool radar_required = true;    // false: infer continuously, radar is informational only
};

class Watcher {
 public:
  explicit Watcher(const WatchConfig& cfg) : cfg_(cfg) {}

  // Feed the radar's current output level.
  void on_radar(bool motion, uint32_t now_ms);

  // Whether the vision pipeline should be running inference right now.
  bool should_infer(uint32_t now_ms) const;

  // Feed one inference result. Returns true when this frame should raise an
  // alert (presence confirmed, alerts enabled, cooldown elapsed).
  bool on_score(float person, uint32_t now_ms, bool alerts_enabled);

  // Inference paused (radar went quiet): forget partial streaks.
  void idle();

  bool person_present() const { return present_; }

 private:
  WatchConfig cfg_;
  bool motion_seen_ = false;
  bool motion_now_ = false;
  uint32_t last_motion_ms_ = 0;
  int hits_ = 0;
  int misses_ = 0;
  bool present_ = false;
  bool alerted_ever_ = false;
  uint32_t last_alert_ms_ = 0;
};
