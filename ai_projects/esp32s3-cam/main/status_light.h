// What the on-board RGB LED shows for a given state. Pure logic, no ESP-IDF
// dependencies, unit-tested on the host (test/host_test.cc).
#pragma once

#include <cstdint>

struct Rgb {
  uint8_t r, g, b;
  bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
  bool operator!=(const Rgb& o) const { return !(*this == o); }
};

enum class WifiLight : uint8_t { kBooting, kConnecting, kConnected, kAccessPoint };

struct LightInput {
  bool fault = false;      // startup failed, about to restart
  bool present = false;    // person confirmed in view
  bool armed = true;
  bool streaming = false;  // someone is watching the live stream
  bool ai_active = false;
  WifiLight wifi = WifiLight::kBooting;
  uint32_t wifi_since_ms = 0;  // when `wifi` last changed
};

// Full-brightness colour at `now_ms`. The camera state is the steady colour;
// the Wi-Fi state is short blips on top, so one LED shows both.
Rgb status_light(const LightInput& in, uint32_t now_ms);

// Scale to `percent` brightness; a lit channel never rounds down to off.
Rgb dim(Rgb c, int percent);
