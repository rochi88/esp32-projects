// ESP32-S3 person watcher.
//
//   radar (motion) --> camera QVGA RGB565 --> 96x96 gray --> TFLM person model
//                                         \-> JPEG (live stream / alert snapshot)
//   alert --> PSRAM ring (web UI) + webhook + LED;   status --> 1.3" OLED
//
// Core 1 runs the vision loop; Wi-Fi, HTTP, display and webhook live on core 0.
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app_state.h"
#include "camera.h"
#include "detector.h"
#include "driver/gpio.h"
#include "esp_camera.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gfx.h"
#include "image_ops.h"
#include "img_converters.h"
#include "net.h"
#include "notifier.h"
#include "nvs_flash.h"
#include "radar.h"
#include "rgb_led.h"
#include "sdkconfig.h"
#include "sh1106.h"
#include "watcher.h"
#include "web.h"

AppState g_state;

static const char* TAG = "watcher";

namespace {

constexpr int kJpegQuality = 80;

// Kconfig leaves `bool` options undefined when off; fold them into constants.
#if CONFIG_WATCH_RADAR_REQUIRED
constexpr bool kRadarRequired = CONFIG_WATCH_RADAR_GPIO >= 0;
#else
constexpr bool kRadarRequired = false;
#endif
#if CONFIG_WATCH_ARMED_AT_BOOT
constexpr bool kArmedAtBoot = true;
#else
constexpr bool kArmedAtBoot = false;
#endif

PersonDetector s_detector;

// Latest 96x96 model input, shown dithered on the OLED. Written by the vision
// task, read by the display task; a torn read only garbles one 200 ms frame of
// a thumbnail, so a spinlock-free memcpy is fine.
uint8_t s_gray[kModelSize * kModelSize];
volatile bool s_gray_valid = false;
volatile int64_t s_led_off_at = 0;

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

void led_init() {
#if CONFIG_WATCH_LED_GPIO >= 0
  gpio_reset_pin(static_cast<gpio_num_t>(CONFIG_WATCH_LED_GPIO));
  gpio_set_direction(static_cast<gpio_num_t>(CONFIG_WATCH_LED_GPIO), GPIO_MODE_OUTPUT);
  gpio_set_level(static_cast<gpio_num_t>(CONFIG_WATCH_LED_GPIO), 0);
#endif
}

void led_set(bool on) {
#if CONFIG_WATCH_LED_GPIO >= 0
  gpio_set_level(static_cast<gpio_num_t>(CONFIG_WATCH_LED_GPIO), on ? 1 : 0);
#else
  (void)on;
#endif
}

void vision_task(void*) {
  WatchConfig wc;
  wc.threshold = CONFIG_WATCH_THRESHOLD_PCT / 100.0f;
  wc.confirm_frames = CONFIG_WATCH_CONFIRM_FRAMES;
  wc.cooldown_ms = CONFIG_WATCH_COOLDOWN_S * 1000u;
  wc.radar_hold_ms = CONFIG_WATCH_RADAR_HOLD_S * 1000u;
  wc.radar_required = kRadarRequired;
  Watcher watcher(wc);

  int64_t fps_window_start = esp_timer_get_time();
  int frames = 0;
  bool was_active = false;

  for (;;) {
    const uint32_t now = now_ms();
    const bool motion = radar_motion();
    watcher.on_radar(motion, now);
    const bool infer = watcher.should_infer(now);
    const bool streaming = g_state.stream_clients > 0;
    g_state.radar = motion;
    g_state.active = infer;

    if (infer != was_active) {
      ESP_LOGI(TAG, "AI %s", infer ? "waking (motion)" : "sleeping (no motion)");
      was_active = infer;
    }
    if (!infer) {
      watcher.idle();
      g_state.present = false;
      g_state.score = 0.0f;
    }
    if (!infer && !streaming) {
      g_state.fps = 0.0f;
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) {
      ESP_LOGW(TAG, "frame grab failed");
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    rgb565_to_gray_square(fb->buf, fb->width, fb->height, s_gray, kModelSize);
    s_gray_valid = true;

    bool alert = false;
    float score = 0.0f;
    if (infer) {
      gray_to_int8(s_gray, s_detector.input(), sizeof(s_gray));
      const int64_t t0 = esp_timer_get_time();
      score = s_detector.run();
      g_state.infer_ms = static_cast<int>((esp_timer_get_time() - t0) / 1000);
      if (score >= 0) {
        alert = watcher.on_score(score, now, g_state.armed);
        g_state.score = score;
        g_state.present = watcher.person_present();
      }
    }

    uint8_t* jpg = nullptr;
    size_t jpg_len = 0;
    if (streaming || alert) {
      if (!frame2jpg(fb, kJpegQuality, &jpg, &jpg_len)) jpg = nullptr;
    }
    esp_camera_fb_return(fb);

    if (alert) {
      ++g_state.alerts;
      ESP_LOGW(TAG, "PERSON DETECTED (%.0f%%)", static_cast<double>(score * 100));
      s_led_off_at = esp_timer_get_time() + 3 * 1000000LL;
      led_set(true);
      if (jpg) {
        uint8_t* copy = static_cast<uint8_t*>(malloc(jpg_len));
        if (copy) {
          std::memcpy(copy, jpg, jpg_len);
          notifier_post(events_add(score, copy, jpg_len));
        }
      }
    }
    if (jpg) {
      if (streaming) frame_publish(jpg, jpg_len);
      else free(jpg);
    }

    ++frames;
    const int64_t t = esp_timer_get_time();
    if (t - fps_window_start >= 1000000) {
      g_state.fps = frames * 1e6f / static_cast<float>(t - fps_window_start);
      frames = 0;
      fps_window_start = t;
    }
    if (s_led_off_at && t >= s_led_off_at) {
      led_set(false);
      s_led_off_at = 0;
    }
    vTaskDelay(1);  // let the idle task feed the watchdog
  }
}

void format_ip_tail(char* out, size_t n) {
  const uint32_t ip = g_state.ip;
  switch (g_state.net.load()) {
    case NetMode::kStation:
    case NetMode::kAccessPoint:
      // Last two octets fit the 10-character column; full IP is on the boot screen.
      std::snprintf(out, n, "%s.%lu.%lu", g_state.net == NetMode::kAccessPoint ? "AP" : "IP",
                    static_cast<unsigned long>((ip >> 16) & 0xFF),
                    static_cast<unsigned long>(ip >> 24));
      break;
    case NetMode::kConnecting:
      std::snprintf(out, n, "WIFI...");
      break;
    default:
      std::snprintf(out, n, "NO WIFI");
  }
}

void display_task(void*) {
  Canvas c;
  char line[24];
  int tick = 0;
  uint32_t shown_ip = 0;
  int64_t splash_until = 0;

  for (;; ++tick) {
    const int64_t t = esp_timer_get_time();
    // Show the full address for a few seconds whenever it changes.
    if (g_state.ip != shown_ip) {
      shown_ip = g_state.ip;
      if (shown_ip) splash_until = t + 6 * 1000000LL;
    }

    c.clear();
    if (t < splash_until) {
      c.text(0, 0, "PERSON WATCHER");
      c.text(0, 16, g_state.net == NetMode::kAccessPoint ? "Wi-Fi AP:" : "Open in browser:");
      if (g_state.net == NetMode::kAccessPoint) c.text(0, 26, CONFIG_WATCH_AP_SSID);
      std::snprintf(line, sizeof(line), "http://%lu.%lu.%lu.%lu",
                    static_cast<unsigned long>(shown_ip & 0xFF),
                    static_cast<unsigned long>((shown_ip >> 8) & 0xFF),
                    static_cast<unsigned long>((shown_ip >> 16) & 0xFF),
                    static_cast<unsigned long>(shown_ip >> 24));
      c.text(0, 40, line);
    } else {
      const bool active = g_state.active;
      c.text(0, 0, g_state.armed ? "WATCH ARM" : "WATCH OFF");
      c.text(0, 8, g_state.radar ? "RADAR ON" : "RADAR --");
      if (active) {
        std::snprintf(line, sizeof(line), "PERSON %2d",
                      static_cast<int>(g_state.score * 100 + 0.5f) > 99
                          ? 99
                          : static_cast<int>(g_state.score * 100 + 0.5f));
        c.text(0, 16, line);
        c.bar(0, 25, 58, 6, g_state.score);
      } else {
        c.text(0, 16, "AI SLEEP");
      }
      std::snprintf(line, sizeof(line), "ALERTS %lu", static_cast<unsigned long>(g_state.alerts.load()));
      c.text(0, 32, line);
      std::snprintf(line, sizeof(line), "FPS %.1f", static_cast<double>(g_state.fps.load()));
      c.text(0, 40, line);
      format_ip_tail(line, sizeof(line));
      c.text(0, 48, line);
      if (g_state.present && (tick & 2)) c.text(0, 56, "!PERSON!", true);

      if (s_gray_valid && (active || g_state.stream_clients > 0)) {
        c.gray_dither(64, 0, 64, 64, s_gray, kModelSize, kModelSize);
      } else {
        c.rect(64, 0, 64, 64, false);
        c.text(78, 28, "zzz");
      }
    }
    oled_show(c);
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

void fatal(const char* what) {
  ESP_LOGE(TAG, "%s - restarting in 10 s", what);
  g_state.fault = true;
  if (oled_ok()) {
    Canvas c;
    c.clear();
    c.text(0, 0, "ERROR:");
    c.text(0, 12, what);
    c.text(0, 40, "restart in 10s");
    oled_show(c);
  }
  vTaskDelay(pdMS_TO_TICKS(10000));
  esp_restart();
}

}  // namespace

extern "C" void app_main() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);

  g_state.armed = kArmedAtBoot;
  led_init();
  rgb_led_start();
  radar_init();

  if (oled_init() == ESP_OK) {
    Canvas c;
    c.clear();
    c.text(0, 0, "PERSON WATCHER");
    c.text(0, 16, "camera...");
    oled_show(c);
  } else {
    ESP_LOGW(TAG, "running without display");
  }

  if (camera_init() != ESP_OK) fatal("camera init");
  if (!s_detector.init()) fatal("model init");
  events_init();

  net_start();
  web_start();
  notifier_start();

  xTaskCreatePinnedToCore(vision_task, "vision", 8192, nullptr, 5, nullptr, 1);
  if (oled_ok()) xTaskCreatePinnedToCore(display_task, "display", 4096, nullptr, 2, nullptr, 0);
  ESP_LOGI(TAG, "running: radar GPIO %d, threshold %d%%, %d-frame confirm",
           CONFIG_WATCH_RADAR_GPIO, CONFIG_WATCH_THRESHOLD_PCT, CONFIG_WATCH_CONFIRM_FRAMES);
}
