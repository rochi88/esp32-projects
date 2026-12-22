// Pure image helpers (no ESP-IDF dependencies) so they can be unit-tested on
// the host: see test/host_test.cc.
#pragma once

#include <cstddef>
#include <cstdint>

// Convert a big-endian RGB565 frame (esp32-camera's byte order: high byte
// first) to an n x n 8-bit grayscale square. The largest centred square of the
// source is box-averaged down to n x n, so aspect ratio is preserved and every
// source pixel in the crop contributes.
void rgb565_to_gray_square(const uint8_t* src, int w, int h, uint8_t* dst, int n);

// Shift unsigned grayscale into the int8 range the quantized model expects.
void gray_to_int8(const uint8_t* src, int8_t* dst, size_t len);
