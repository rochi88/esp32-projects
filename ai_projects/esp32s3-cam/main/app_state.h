// Live status shared between the vision task, the display task and the web
// server. Single-writer fields as atomics; nothing here needs a lock.
#pragma once

#include <atomic>
#include <cstdint>

enum class NetMode : uint8_t { kOff, kConnecting, kStation, kAccessPoint };

struct AppState {
  std::atomic<bool> armed{true};        // alerts enabled (toggle from web UI)
  std::atomic<bool> fault{false};       // startup failed, about to restart
  std::atomic<bool> radar{false};       // radar output right now
  std::atomic<bool> active{false};      // AI running (radar recently saw motion)
  std::atomic<bool> present{false};     // person confirmed in view
  std::atomic<float> score{0.0f};       // last person probability, 0..1
  std::atomic<float> fps{0.0f};
  std::atomic<int> infer_ms{0};
  std::atomic<uint32_t> alerts{0};
  std::atomic<int> stream_clients{0};
  std::atomic<NetMode> net{NetMode::kOff};
  std::atomic<uint32_t> ip{0};          // IPv4, network byte order (esp_ip4_addr_t.addr)
};

extern AppState g_state;
