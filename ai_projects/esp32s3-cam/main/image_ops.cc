#include "image_ops.h"

namespace {

inline uint8_t luma_be565(const uint8_t* px) {
  const uint8_t hb = px[0];
  const uint8_t lb = px[1];
  const uint32_t r5 = hb >> 3;
  const uint32_t g6 = ((hb & 0x07) << 3) | (lb >> 5);
  const uint32_t b5 = lb & 0x1F;
  const uint32_t r = (r5 << 3) | (r5 >> 2);
  const uint32_t g = (g6 << 2) | (g6 >> 4);
  const uint32_t b = (b5 << 3) | (b5 >> 2);
  // ITU-R BT.601 weights scaled to 256 (77 + 150 + 29 = 256).
  return static_cast<uint8_t>((77 * r + 150 * g + 29 * b) >> 8);
}

}  // namespace

void rgb565_to_gray_square(const uint8_t* src, int w, int h, uint8_t* dst, int n) {
  const int side = w < h ? w : h;
  const int x0 = (w - side) / 2;
  const int y0 = (h - side) / 2;

  for (int oy = 0; oy < n; ++oy) {
    const int sy0 = y0 + oy * side / n;
    int sy1 = y0 + (oy + 1) * side / n;
    if (sy1 <= sy0) sy1 = sy0 + 1;
    for (int ox = 0; ox < n; ++ox) {
      const int sx0 = x0 + ox * side / n;
      int sx1 = x0 + (ox + 1) * side / n;
      if (sx1 <= sx0) sx1 = sx0 + 1;

      uint32_t sum = 0;
      for (int sy = sy0; sy < sy1; ++sy) {
        const uint8_t* row = src + (static_cast<size_t>(sy) * w + sx0) * 2;
        for (int sx = sx0; sx < sx1; ++sx, row += 2) sum += luma_be565(row);
      }
      const uint32_t count = static_cast<uint32_t>((sy1 - sy0) * (sx1 - sx0));
      dst[oy * n + ox] = static_cast<uint8_t>((sum + count / 2) / count);
    }
  }
}

void gray_to_int8(const uint8_t* src, int8_t* dst, size_t len) {
  for (size_t i = 0; i < len; ++i) dst[i] = static_cast<int8_t>(static_cast<int>(src[i]) - 128);
}
