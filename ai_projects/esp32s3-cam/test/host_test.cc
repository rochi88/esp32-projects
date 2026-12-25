// Host-side tests for the hardware-independent modules.
//   make test        (from the project root)
// Pass --render to also print the OLED dashboard mock as ASCII art.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../main/gfx.h"
#include "../main/image_ops.h"
#include "../main/status_light.h"
#include "../main/watcher.h"

static int g_failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    if (!(cond)) {                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
      ++g_failures;                                                    \
    }                                                                  \
  } while (0)

static void put_be565(std::vector<uint8_t>& buf, int idx, int r8, int g8, int b8) {
  const uint16_t p = static_cast<uint16_t>(((r8 >> 3) << 11) | ((g8 >> 2) << 5) | (b8 >> 3));
  buf[idx * 2] = p >> 8;
  buf[idx * 2 + 1] = p & 0xFF;
}

static void test_gray_conversion() {
  const int w = 320, h = 240;
  std::vector<uint8_t> frame(w * h * 2);
  // White everywhere except the 40-pixel side bands cropped away (red).
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const bool band = x < 40 || x >= 280;
      put_be565(frame, y * w + x, 255, band ? 0 : 255, band ? 0 : 255);
    }
  uint8_t out[96 * 96];
  rgb565_to_gray_square(frame.data(), w, h, out, 96);
  bool all_white = true;
  for (uint8_t v : out) all_white &= v == 255;
  CHECK(all_white);  // centre crop excludes the red bands entirely

  // Pure primaries map to BT.601 luma.
  std::vector<uint8_t> one(2);
  uint8_t g;
  put_be565(one, 0, 255, 0, 0);
  rgb565_to_gray_square(one.data(), 1, 1, &g, 1);
  CHECK(g == 76);  // 77*255>>8
  put_be565(one, 0, 0, 255, 0);
  rgb565_to_gray_square(one.data(), 1, 1, &g, 1);
  CHECK(g == 149);
  put_be565(one, 0, 0, 0, 255);
  rgb565_to_gray_square(one.data(), 1, 1, &g, 1);
  CHECK(g == 28);

  // Left half black, right half white within the crop: averaging keeps the edge.
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int v = x < 160 ? 0 : 255;
      put_be565(frame, y * w + x, v, v, v);
    }
  rgb565_to_gray_square(frame.data(), w, h, out, 96);
  CHECK(out[10 * 96 + 0] == 0);
  CHECK(out[10 * 96 + 47] == 0);
  CHECK(out[10 * 96 + 48] == 255);
  CHECK(out[10 * 96 + 95] == 255);

  int8_t q[3];
  const uint8_t src[3] = {0, 128, 255};
  gray_to_int8(src, q, 3);
  CHECK(q[0] == -128 && q[1] == 0 && q[2] == 127);
}

static void test_watcher_radar_gate() {
  WatchConfig cfg;
  cfg.radar_hold_ms = 1000;
  Watcher w(cfg);
  CHECK(!w.should_infer(0));  // never saw motion
  w.on_radar(true, 100);
  CHECK(w.should_infer(100));
  w.on_radar(false, 200);
  CHECK(w.should_infer(1099));
  CHECK(!w.should_infer(1100));

  // Hold window survives the uint32 millis wrap.
  w.on_radar(true, 0xFFFFFF00u);
  w.on_radar(false, 0xFFFFFF10u);
  CHECK(w.should_infer(0x00000100u));

  cfg.radar_required = false;
  Watcher always(cfg);
  CHECK(always.should_infer(0));
}

static void test_watcher_alerts() {
  WatchConfig cfg;
  cfg.threshold = 0.6f;
  cfg.confirm_frames = 3;
  cfg.cooldown_ms = 5000;
  Watcher w(cfg);

  CHECK(!w.on_score(0.9f, 0, true));
  CHECK(!w.on_score(0.9f, 100, true));
  CHECK(w.on_score(0.9f, 200, true));  // third consecutive hit -> alert
  CHECK(w.person_present());
  CHECK(!w.on_score(0.9f, 300, true));  // cooldown
  CHECK(!w.on_score(0.9f, 5199, true));
  CHECK(w.on_score(0.9f, 5200, true));  // cooldown elapsed, still present -> remind

  // A single low frame doesn't clear presence; confirm_frames misses do.
  w.on_score(0.1f, 5300, true);
  CHECK(w.person_present());
  w.on_score(0.1f, 5400, true);
  w.on_score(0.1f, 5500, true);
  CHECK(!w.person_present());

  // Flicker (hit, miss, hit, ...) never confirms.
  Watcher f(cfg);
  bool any = false;
  for (int i = 0; i < 20; ++i) any |= f.on_score(i % 2 ? 0.9f : 0.2f, i * 100, true);
  CHECK(!any);

  // Disarmed: presence is tracked but no alert, and arming later alerts at once.
  Watcher d(cfg);
  for (int i = 0; i < 5; ++i) CHECK(!d.on_score(0.9f, i * 100, false));
  CHECK(d.person_present());
  CHECK(d.on_score(0.9f, 600, true));

  // idle() resets streaks.
  Watcher r(cfg);
  r.on_score(0.9f, 0, true);
  r.on_score(0.9f, 100, true);
  r.idle();
  CHECK(!r.on_score(0.9f, 200, true));
}

static void test_canvas(bool render) {
  Canvas c;
  c.clear();
  c.pixel(0, 0, true);
  c.pixel(127, 63, true);
  CHECK(c.data()[0] == 0x01);
  CHECK(c.data()[7 * 128 + 127] == 0x80);
  CHECK(c.get(127, 63) && !c.get(1, 0));
  c.pixel(200, 5, true);  // clipped, no crash

  c.clear();
  const int end = c.text(0, 0, "AB");
  CHECK(end == 12);
  // 'A' column 0 = 0x7E: rows 1..6 lit, row 0 dark.
  CHECK(!c.get(0, 0) && c.get(0, 1) && c.get(0, 6) && !c.get(0, 7));
  CHECK(!c.get(5, 3));  // spacing column

  c.clear();
  c.bar(0, 0, 22, 4, 0.5f);
  CHECK(c.get(1, 1) && c.get(10, 1) && !c.get(12, 1));

  // Dithering a mid-gray patch lights roughly half the pixels.
  c.clear();
  std::vector<uint8_t> gray(96 * 96, 128);
  c.gray_dither(64, 0, 64, 64, gray.data(), 96, 96);
  int lit = 0;
  for (int y = 0; y < 64; ++y)
    for (int x = 64; x < 128; ++x) lit += c.get(x, y);
  CHECK(lit > 64 * 64 * 4 / 10 && lit < 64 * 64 * 6 / 10);

  if (render) {
    c.clear();
    c.text(0, 0, "WATCH ARM");
    c.text(0, 8, "RADAR ON");
    c.text(0, 16, "PERSON 87");
    c.bar(0, 25, 58, 6, 0.87f);
    c.text(0, 32, "ALERTS 3");
    c.text(0, 40, "FPS 4.6");
    c.text(0, 48, "IP .1.42");
    c.text(0, 56, "!PERSON!", true);
    std::vector<uint8_t> grad(96 * 96);
    for (int y = 0; y < 96; ++y)
      for (int x = 0; x < 96; ++x) {
        const int dx = x - 48, dy = y - 40;
        grad[y * 96 + x] = (dx * dx + dy * dy < 400) ? 230 : static_cast<uint8_t>(y * 2);
      }
    c.gray_dither(64, 0, 64, 64, grad.data(), 96, 96);
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 128; ++x) std::putchar(c.get(x, y) ? '#' : '.');
      std::putchar('\n');
    }
  }
}

static void test_status_light() {
  const Rgb off{0, 0, 0}, red{255, 0, 0}, green{0, 255, 0}, blue{0, 0, 255}, cyan{0, 255, 255};
  LightInput in;
  CHECK(status_light(in, 0) == (Rgb{255, 255, 255}));  // booting

  // Connecting blips over the camera colour.
  in.wifi = WifiLight::kConnecting;
  in.ai_active = true;
  CHECK(status_light(in, 100) == blue);
  CHECK(status_light(in, 600) == green);

  // Connected: blue for 2 s, then the camera colour with no blips.
  in.wifi = WifiLight::kConnected;
  in.wifi_since_ms = 10000;
  CHECK(status_light(in, 11999) == blue);
  CHECK(status_light(in, 12000) == green);
  CHECK(status_light(in, 15000) == green);
  in.streaming = true;
  CHECK(status_light(in, 15000) == cyan);

  // Idle heartbeat.
  in.streaming = in.ai_active = false;
  CHECK(status_light(in, 15000) == blue);
  CHECK(status_light(in, 15100) == off);

  // A person outranks Wi-Fi: blinking when armed, steady when disarmed.
  in.present = true;
  in.wifi = WifiLight::kAccessPoint;
  CHECK(status_light(in, 0) == red);
  CHECK(status_light(in, 200) == off);
  in.armed = false;
  CHECK(status_light(in, 200) == red);

  in.fault = true;
  CHECK(status_light(in, 0) == (Rgb{255, 0, 255}));

  CHECK(dim(Rgb{255, 90, 0}, 10) == (Rgb{25, 9, 0}));
  CHECK(dim(Rgb{255, 90, 0}, 1) == (Rgb{2, 1, 0}));
}

int main(int argc, char** argv) {
  const bool render = argc > 1 && std::strcmp(argv[1], "--render") == 0;
  test_gray_conversion();
  test_watcher_radar_gate();
  test_watcher_alerts();
  test_canvas(render);
  test_status_light();
  if (g_failures) {
    std::printf("%d check(s) failed\n", g_failures);
    return 1;
  }
  std::printf("all host tests passed\n");
  return 0;
}
