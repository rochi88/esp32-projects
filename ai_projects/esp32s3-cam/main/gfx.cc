#include "gfx.h"

#include <cstring>

#include "font5x7.h"

namespace {

// 4x4 Bayer matrix, thresholds spread over 0..255.
const uint8_t kBayer4[4][4] = {
    {8, 136, 40, 168},
    {200, 72, 232, 104},
    {56, 184, 24, 152},
    {248, 120, 216, 88},
};

}  // namespace

void Canvas::clear() { std::memset(buf_, 0, sizeof(buf_)); }

void Canvas::pixel(int x, int y, bool on) {
  if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
  uint8_t& b = buf_[(y / 8) * kWidth + x];
  const uint8_t mask = static_cast<uint8_t>(1u << (y % 8));
  b = on ? (b | mask) : (b & ~mask);
}

bool Canvas::get(int x, int y) const {
  if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return false;
  return (buf_[(y / 8) * kWidth + x] >> (y % 8)) & 1;
}

int Canvas::text(int x, int y, const char* s, bool inverted) {
  for (; *s; ++s) {
    unsigned char c = static_cast<unsigned char>(*s);
    if (c < 0x20 || c > 0x7E) c = '?';
    const uint8_t* glyph = kFont5x7[c - 0x20];
    for (int col = 0; col < 6; ++col) {
      const uint8_t bits = col < 5 ? glyph[col] : 0;
      for (int row = 0; row < 8; ++row) {
        const bool on = (bits >> row) & 1;
        pixel(x + col, y + row, on != inverted);
      }
    }
    x += 6;
  }
  return x;
}

void Canvas::rect(int x, int y, int w, int h, bool fill) {
  for (int yy = y; yy < y + h; ++yy) {
    for (int xx = x; xx < x + w; ++xx) {
      const bool edge = yy == y || yy == y + h - 1 || xx == x || xx == x + w - 1;
      if (fill || edge) pixel(xx, yy, true);
    }
  }
}

void Canvas::bar(int x, int y, int w, int h, float fraction) {
  if (fraction < 0) fraction = 0;
  if (fraction > 1) fraction = 1;
  rect(x, y, w, h, false);
  const int inner = static_cast<int>((w - 2) * fraction + 0.5f);
  if (inner > 0) rect(x + 1, y + 1, inner, h - 2, true);
}

void Canvas::gray_dither(int x, int y, int w, int h, const uint8_t* gray, int gw, int gh) {
  for (int yy = 0; yy < h; ++yy) {
    const int sy = yy * gh / h;
    for (int xx = 0; xx < w; ++xx) {
      const int sx = xx * gw / w;
      const uint8_t v = gray[sy * gw + sx];
      pixel(x + xx, y + yy, v > kBayer4[yy & 3][xx & 3]);
    }
  }
}
