#include "status_light.h"

namespace {

constexpr Rgb kOff{0, 0, 0};
constexpr Rgb kRed{255, 0, 0};
constexpr Rgb kGreen{0, 255, 0};
constexpr Rgb kBlue{0, 0, 255};
constexpr Rgb kCyan{0, 255, 255};
constexpr Rgb kMagenta{255, 0, 255};
constexpr Rgb kOrange{255, 90, 0};
constexpr Rgb kWhite{255, 255, 255};

constexpr uint32_t kConnectedShowMs = 2000;

// True for the first `on_ms` of every `period_ms`.
bool blip(uint32_t now_ms, uint32_t on_ms, uint32_t period_ms) {
  return now_ms % period_ms < on_ms;
}

uint8_t scale(uint8_t v, int percent) {
  if (v == 0 || percent <= 0) return 0;
  const int s = v * percent / 100;
  return static_cast<uint8_t>(s < 1 ? 1 : (s > 255 ? 255 : s));
}

}  // namespace

Rgb status_light(const LightInput& in, uint32_t now_ms) {
  if (in.fault) return blip(now_ms, 500, 1000) ? kMagenta : kOff;
  if (in.present) return !in.armed || blip(now_ms, 125, 250) ? kRed : kOff;
  if (in.wifi == WifiLight::kBooting) return kWhite;

  const bool camera_busy = in.streaming || in.ai_active;
  switch (in.wifi) {
    case WifiLight::kConnecting:
      if (blip(now_ms, 250, 1000)) return kBlue;
      break;
    case WifiLight::kAccessPoint:
      if (blip(now_ms, 250, 2000)) return kOrange;
      break;
    case WifiLight::kConnected:
      if (now_ms - in.wifi_since_ms < kConnectedShowMs) return kBlue;
      if (!camera_busy && blip(now_ms, 60, 5000)) return kBlue;  // idle heartbeat
      break;
    default:
      break;
  }

  if (in.streaming) return kCyan;
  if (in.ai_active) return kGreen;
  return kOff;
}

Rgb dim(Rgb c, int percent) {
  return {scale(c.r, percent), scale(c.g, percent), scale(c.b, percent)};
}
