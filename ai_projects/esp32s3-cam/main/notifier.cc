#include "notifier.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app_state.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "sdkconfig.h"

static const char* TAG = "notifier";
static QueueHandle_t s_queue;

static void send_alert(uint32_t id) {
  uint8_t* jpg = nullptr;
  size_t len = 0;
  AlertInfo info = {};
  if (!events_copy_jpeg(id, &jpg, &len, &info)) {
    ESP_LOGW(TAG, "alert %lu no longer stored", static_cast<unsigned long>(id));
    return;
  }

  esp_http_client_config_t cfg = {};
  cfg.url = CONFIG_WATCH_WEBHOOK_URL;
  cfg.method = HTTP_METHOD_POST;
  cfg.timeout_ms = 10000;
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t client = esp_http_client_init(&cfg);

  char score[8];
  std::snprintf(score, sizeof(score), "%d", static_cast<int>(info.score * 100 + 0.5f));
#if CONFIG_WATCH_WEBHOOK_JPEG
  char msg[64];
  std::snprintf(msg, sizeof(msg), "Person detected (%s%%), alert #%lu", score,
                static_cast<unsigned long>(info.id));
  esp_http_client_set_header(client, "Content-Type", "image/jpeg");
  // ntfy.sh headers; other receivers just ignore them.
  esp_http_client_set_header(client, "Title", "Person detected");
  esp_http_client_set_header(client, "Message", msg);
  esp_http_client_set_header(client, "Tags", "rotating_light");
  esp_http_client_set_header(client, "Filename", "person.jpg");
  esp_http_client_set_header(client, "X-Person-Score", score);
  esp_http_client_set_post_field(client, reinterpret_cast<const char*>(jpg), len);
#else
  char json[192];
  const uint32_t ip = g_state.ip;
  std::snprintf(json, sizeof(json),
                "{\"event\":\"person\",\"id\":%lu,\"score\":%s,\"epoch\":%lld,"
                "\"snapshot\":\"http://%lu.%lu.%lu.%lu/event?id=%lu\"}",
                static_cast<unsigned long>(info.id), score, static_cast<long long>(info.epoch),
                static_cast<unsigned long>(ip & 0xFF), static_cast<unsigned long>((ip >> 8) & 0xFF),
                static_cast<unsigned long>((ip >> 16) & 0xFF),
                static_cast<unsigned long>(ip >> 24), static_cast<unsigned long>(info.id));
  esp_http_client_set_header(client, "Content-Type", "application/json");
  esp_http_client_set_post_field(client, json, std::strlen(json));
#endif

  const esp_err_t err = esp_http_client_perform(client);
  if (err == ESP_OK) {
    ESP_LOGI(TAG, "alert %lu sent, HTTP %d", static_cast<unsigned long>(id),
             esp_http_client_get_status_code(client));
  } else {
    ESP_LOGW(TAG, "alert %lu failed: %s", static_cast<unsigned long>(id), esp_err_to_name(err));
  }
  esp_http_client_cleanup(client);
  free(jpg);
}

static void notifier_task(void*) {
  uint32_t id;
  for (;;) {
    if (xQueueReceive(s_queue, &id, portMAX_DELAY) != pdTRUE) continue;
    if (g_state.net != NetMode::kStation) {
      ESP_LOGW(TAG, "not on Wi-Fi, alert %lu not sent", static_cast<unsigned long>(id));
      continue;
    }
    send_alert(id);
  }
}

void notifier_start() {
  if (std::strlen(CONFIG_WATCH_WEBHOOK_URL) == 0) return;
  s_queue = xQueueCreate(4, sizeof(uint32_t));
  xTaskCreatePinnedToCore(notifier_task, "notifier", 8192, nullptr, 3, nullptr, 0);
}

void notifier_post(uint32_t alert_id) {
  if (s_queue) xQueueSend(s_queue, &alert_id, 0);
}
