#include "sh1106.h"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char* TAG = "oled";
static i2c_master_dev_handle_t s_dev = nullptr;

static esp_err_t send_cmds(const uint8_t* cmds, size_t n) {
  uint8_t buf[32];
  buf[0] = 0x00;  // control byte: command stream
  for (size_t i = 0; i < n; ++i) buf[1 + i] = cmds[i];
  return i2c_master_transmit(s_dev, buf, n + 1, 100);
}

esp_err_t oled_init() {
#if CONFIG_WATCH_OLED_SDA < 0
  return ESP_ERR_NOT_SUPPORTED;
#else
  i2c_master_bus_config_t bus_cfg = {};
  bus_cfg.i2c_port = I2C_NUM_0;
  bus_cfg.sda_io_num = static_cast<gpio_num_t>(CONFIG_WATCH_OLED_SDA);
  bus_cfg.scl_io_num = static_cast<gpio_num_t>(CONFIG_WATCH_OLED_SCL);
  bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  bus_cfg.glitch_ignore_cnt = 7;
  bus_cfg.flags.enable_internal_pullup = true;  // modules usually have their own too
  i2c_master_bus_handle_t bus;
  esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
  if (err != ESP_OK) return err;

  if (i2c_master_probe(bus, CONFIG_WATCH_OLED_ADDR, 100) != ESP_OK) {
    ESP_LOGW(TAG, "no display at 0x%02x on SDA=%d SCL=%d", CONFIG_WATCH_OLED_ADDR,
             CONFIG_WATCH_OLED_SDA, CONFIG_WATCH_OLED_SCL);
    return ESP_ERR_NOT_FOUND;
  }

  i2c_device_config_t dev_cfg = {};
  dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev_cfg.device_address = CONFIG_WATCH_OLED_ADDR;
  dev_cfg.scl_speed_hz = 400000;
  err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
  if (err != ESP_OK) return err;

#if CONFIG_WATCH_OLED_FLIP
  const uint8_t seg = 0xA0, com = 0xC0;
#else
  const uint8_t seg = 0xA1, com = 0xC8;
#endif
  const uint8_t init[] = {
      0xAE,        // display off
      0xD5, 0x80,  // clock divide
      0xA8, 0x3F,  // multiplex 64
      0xD3, 0x00,  // display offset
      0x40,        // start line 0
      0x8D, 0x14,  // SSD1306 charge pump on (ignored by SH1106)
      0x20, 0x02,  // SSD1306 page addressing (ignored by SH1106)
      seg, com,    // orientation
      0xDA, 0x12,  // COM pins
      0x81, 0xCF,  // contrast
      0xD9, 0xF1,  // pre-charge
      0xDB, 0x40,  // VCOMH
      0xA4,        // resume from RAM
      0xA6,        // normal (not inverted)
      0xAF,        // display on
  };
  err = send_cmds(init, sizeof(init));
  if (err == ESP_OK) ESP_LOGI(TAG, "display ready at 0x%02x", CONFIG_WATCH_OLED_ADDR);
  return err;
#endif
}

bool oled_ok() { return s_dev != nullptr; }

esp_err_t oled_show(const Canvas& c) {
  if (!s_dev) return ESP_ERR_INVALID_STATE;
  uint8_t line[1 + Canvas::kWidth];
  line[0] = 0x40;  // control byte: data stream
  const uint8_t col = CONFIG_WATCH_OLED_COL_OFFSET;
  for (int page = 0; page < Canvas::kPages; ++page) {
    const uint8_t addr[] = {static_cast<uint8_t>(0xB0 | page),
                            static_cast<uint8_t>(col & 0x0F),
                            static_cast<uint8_t>(0x10 | (col >> 4))};
    esp_err_t err = send_cmds(addr, sizeof(addr));
    if (err != ESP_OK) return err;
    for (int x = 0; x < Canvas::kWidth; ++x) line[1 + x] = c.data()[page * Canvas::kWidth + x];
    err = i2c_master_transmit(s_dev, line, sizeof(line), 100);
    if (err != ESP_OK) return err;
  }
  return ESP_OK;
}
