idf_component_register(
  SRCS
    "main.cc"
    "camera.cc"
    "detector.cc"
    "events.cc"
    "gfx.cc"
    "image_ops.cc"
    "net.cc"
    "notifier.cc"
    "radar.cc"
    "rgb_led.cc"
    "sh1106.cc"
    "status_light.cc"
    "watcher.cc"
    "web.cc"
  INCLUDE_DIRS "."
  PRIV_REQUIRES
    esp_driver_gpio esp_driver_i2c esp_driver_rmt esp_http_client esp_http_server esp_netif
    esp_timer esp_wifi esp-tls mbedtls nvs_flash
  EMBED_FILES "../model/person_detect.tflite"
)
