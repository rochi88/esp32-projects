#pragma once

#include "esp_err.h"

// Capture format used everywhere: QVGA RGB565 in PSRAM. RGB565 (not JPEG)
// so the AI gets raw pixels; JPEG is encoded on demand for the web stream and
// alert snapshots.
constexpr int kFrameWidth = 320;
constexpr int kFrameHeight = 240;

esp_err_t camera_init();
