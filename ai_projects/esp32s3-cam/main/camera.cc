#include "camera.h"

#include "esp_camera.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char* TAG = "camera";

esp_err_t camera_init() {
  camera_config_t cfg = {};
  cfg.pin_pwdn = CONFIG_WATCH_CAM_PWDN;
  cfg.pin_reset = CONFIG_WATCH_CAM_RESET;
  cfg.pin_xclk = CONFIG_WATCH_CAM_XCLK;
  cfg.pin_sccb_sda = CONFIG_WATCH_CAM_SIOD;
  cfg.pin_sccb_scl = CONFIG_WATCH_CAM_SIOC;
  cfg.pin_d7 = CONFIG_WATCH_CAM_D7;
  cfg.pin_d6 = CONFIG_WATCH_CAM_D6;
  cfg.pin_d5 = CONFIG_WATCH_CAM_D5;
  cfg.pin_d4 = CONFIG_WATCH_CAM_D4;
  cfg.pin_d3 = CONFIG_WATCH_CAM_D3;
  cfg.pin_d2 = CONFIG_WATCH_CAM_D2;
  cfg.pin_d1 = CONFIG_WATCH_CAM_D1;
  cfg.pin_d0 = CONFIG_WATCH_CAM_D0;
  cfg.pin_vsync = CONFIG_WATCH_CAM_VSYNC;
  cfg.pin_href = CONFIG_WATCH_CAM_HREF;
  cfg.pin_pclk = CONFIG_WATCH_CAM_PCLK;
  cfg.xclk_freq_hz = 20000000;
  cfg.ledc_timer = LEDC_TIMER_0;
  cfg.ledc_channel = LEDC_CHANNEL_0;
  cfg.pixel_format = PIXFORMAT_RGB565;
  cfg.frame_size = FRAMESIZE_QVGA;
  cfg.jpeg_quality = 12;
  cfg.fb_count = 2;
  cfg.fb_location = CAMERA_FB_IN_PSRAM;
  cfg.grab_mode = CAMERA_GRAB_LATEST;  // always analyse the freshest frame
  cfg.sccb_i2c_port = 1;               // OLED owns I2C port 0

  esp_err_t err = esp_camera_init(&cfg);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "esp_camera_init failed: %s", esp_err_to_name(err));
    return err;
  }

  sensor_t* s = esp_camera_sensor_get();
  if (s) {
    ESP_LOGI(TAG, "sensor PID 0x%04x", s->id.PID);
#if CONFIG_WATCH_CAM_VFLIP
    s->set_vflip(s, 1);
#endif
#if CONFIG_WATCH_CAM_HMIRROR
    s->set_hmirror(s, 1);
#endif
    if (s->id.PID == OV3660_PID) {
      // OV3660 comes up dark and oversaturated with defaults.
      s->set_brightness(s, 1);
      s->set_saturation(s, -2);
    }
  }
  return ESP_OK;
}
