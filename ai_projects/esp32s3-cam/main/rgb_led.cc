#include "rgb_led.h"

#include "sdkconfig.h"

#if CONFIG_WATCH_RGB_GPIO >= 0

#include "app_state.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_tx.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "status_light.h"

static const char* TAG = "rgb";

namespace {

rmt_channel_handle_t s_chan = nullptr;
rmt_encoder_handle_t s_encoder = nullptr;

esp_err_t ws2812_init() {
  rmt_tx_channel_config_t ch = {};
  ch.gpio_num = static_cast<gpio_num_t>(CONFIG_WATCH_RGB_GPIO);
  ch.clk_src = RMT_CLK_SRC_DEFAULT;
  ch.resolution_hz = 10 * 1000 * 1000;  // 0.1 us per tick
  ch.mem_block_symbols = 48;
  ch.trans_queue_depth = 1;
  ESP_RETURN_ON_ERROR(rmt_new_tx_channel(&ch, &s_chan), TAG, "channel");

  rmt_bytes_encoder_config_t enc = {};
  enc.bit0.level0 = 1;
  enc.bit0.duration0 = 3;  // 0.3 us high, 0.9 us low
  enc.bit0.level1 = 0;
  enc.bit0.duration1 = 9;
  enc.bit1.level0 = 1;
  enc.bit1.duration0 = 9;  // 0.9 us high, 0.3 us low
  enc.bit1.level1 = 0;
  enc.bit1.duration1 = 3;
  enc.flags.msb_first = 1;
  ESP_RETURN_ON_ERROR(rmt_new_bytes_encoder(&enc, &s_encoder), TAG, "encoder");
  return rmt_enable(s_chan);
}

// The line idles low between calls (>= 20 ms apart), which latches the colour.
esp_err_t ws2812_write(Rgb c) {
#if CONFIG_WATCH_RGB_ORDER_RGB
  const uint8_t bytes[3] = {c.r, c.g, c.b};
#else
  const uint8_t bytes[3] = {c.g, c.r, c.b};
#endif
  rmt_transmit_config_t tx = {};
  ESP_RETURN_ON_ERROR(rmt_transmit(s_chan, s_encoder, bytes, sizeof(bytes), &tx), TAG, "transmit");
  return rmt_tx_wait_all_done(s_chan, 100);  // `bytes` must outlive the transfer
}

WifiLight wifi_light(NetMode m) {
  switch (m) {
    case NetMode::kConnecting: return WifiLight::kConnecting;
    case NetMode::kStation: return WifiLight::kConnected;
    case NetMode::kAccessPoint: return WifiLight::kAccessPoint;
    default: return WifiLight::kBooting;
  }
}

void rgb_task(void*) {
  LightInput in;
  Rgb shown{};
  bool written = false;  // the LED keeps its colour across a reset, so always write once

  for (;; vTaskDelay(pdMS_TO_TICKS(20))) {
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000);
    in.fault = g_state.fault;
    in.present = g_state.present;
    in.armed = g_state.armed;
    in.streaming = g_state.stream_clients > 0;
    in.ai_active = g_state.active;
    const WifiLight wifi = wifi_light(g_state.net);
    if (wifi != in.wifi) {
      in.wifi = wifi;
      in.wifi_since_ms = now;
    }

    const Rgb c = dim(status_light(in, now), CONFIG_WATCH_RGB_BRIGHTNESS_PCT);
    if (written && c == shown) continue;
    if (ws2812_write(c) == ESP_OK) {
      shown = c;
      written = true;
    }
  }
}

}  // namespace

void rgb_led_start() {
  if (ws2812_init() != ESP_OK) {
    ESP_LOGW(TAG, "running without RGB LED");
    return;
  }
  xTaskCreatePinnedToCore(rgb_task, "rgb", 3072, nullptr, 2, nullptr, 0);
}

#else

void rgb_led_start() {}

#endif
