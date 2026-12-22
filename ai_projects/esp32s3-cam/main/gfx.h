// 128x64 1-bit canvas in SH1106/SSD1306 page layout. Pure logic, no ESP-IDF
// dependencies, unit-tested on the host (test/host_test.cc).
#pragma once

#include <cstdint>

class Canvas {
 public:
  static constexpr int kWidth = 128;
  static constexpr int kHeight = 64;
  static constexpr int kPages = kHeight / 8;

  void clear();
  void pixel(int x, int y, bool on);
  bool get(int x, int y) const;

  // 5x7 font on a 6x8 cell. Returns the x just past the last glyph.
  int text(int x, int y, const char* s, bool inverted = false);
  void rect(int x, int y, int w, int h, bool fill);
  // Horizontal bar: outline w x h, filled to fraction (0..1).
  void bar(int x, int y, int w, int h, float fraction);
  // Draw a gw x gh grayscale image scaled (nearest) into w x h using 4x4
  // ordered (Bayer) dithering, so the 1-bit panel shows shading.
  void gray_dither(int x, int y, int w, int h, const uint8_t* gray, int gw, int gh);

  // Page-major buffer: byte (page * kWidth + x), bit (y % 8). Sent as-is.
  const uint8_t* data() const { return buf_; }

 private:
  uint8_t buf_[kWidth * kPages] = {};
};
