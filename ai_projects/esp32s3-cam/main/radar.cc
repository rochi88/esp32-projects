#include "radar.h"

#include "driver/gpio.h"
#include "sdkconfig.h"

void radar_init() {
#if CONFIG_WATCH_RADAR_GPIO >= 0
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << CONFIG_WATCH_RADAR_GPIO;
  io.mode = GPIO_MODE_INPUT;
  // Pull toward "no motion" so a disconnected sensor reads idle.
#if CONFIG_WATCH_RADAR_ACTIVE_HIGH
  io.pull_down_en = GPIO_PULLDOWN_ENABLE;
#else
  io.pull_up_en = GPIO_PULLUP_ENABLE;
#endif
  gpio_config(&io);
#endif
}

bool radar_motion() {
#if CONFIG_WATCH_RADAR_GPIO >= 0
  const int level = gpio_get_level(static_cast<gpio_num_t>(CONFIG_WATCH_RADAR_GPIO));
#if CONFIG_WATCH_RADAR_ACTIVE_HIGH
  return level == 1;
#else
  return level == 0;
#endif
#else
  return false;
#endif
}
