// Minimal SH1106 / SSD1306 128x64 I2C driver (page addressing, which both
// controllers share). Uses the IDF >= 5.4 i2c_master driver, the same one
// esp32-camera uses for SCCB, so the two can coexist.
#pragma once

#include "esp_err.h"
#include "gfx.h"

esp_err_t oled_init();
bool oled_ok();
esp_err_t oled_show(const Canvas& c);
