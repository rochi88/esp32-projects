#include "net.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "app_state.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char* TAG = "net";

namespace {

constexpr uint32_t kFallbackMs = CONFIG_WATCH_WIFI_FALLBACK_S * 1000u;
constexpr uint32_t kRetryMs = 60 * 1000u;

std::atomic<uint32_t> s_sta_ip{0};    // written by on_event, 0 = not connected
std::atomic<bool> s_ap_on{false};     // written by net_task
esp_netif_t* s_ap_netif = nullptr;

uint32_t now_ms() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

void on_event(void*, esp_event_base_t base, int32_t id, void* data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    s_sta_ip = 0;
    const auto* ev = static_cast<wifi_event_sta_disconnected_t*>(data);
    ESP_LOGW(TAG, "disconnected (reason %d)", ev->reason);
    // While the AP is up, net_task paces the retries: each one scans other
    // channels, which would keep interrupting the AP.
    if (!s_ap_on) esp_wifi_connect();
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    const auto* ev = static_cast<ip_event_got_ip_t*>(data);
    s_sta_ip = ev->ip_info.ip.addr;
    ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&ev->ip_info.ip));
  }
}

// Bring up our own access point in `mode` (AP only, or AP + station).
esp_err_t ap_start(wifi_mode_t mode) {
  wifi_config_t cfg = {};
  std::strncpy(reinterpret_cast<char*>(cfg.ap.ssid), CONFIG_WATCH_AP_SSID, sizeof(cfg.ap.ssid));
  cfg.ap.ssid_len = std::strlen(CONFIG_WATCH_AP_SSID);
  std::strncpy(reinterpret_cast<char*>(cfg.ap.password), CONFIG_WATCH_AP_PASSWORD,
               sizeof(cfg.ap.password));
  cfg.ap.max_connection = 4;
  cfg.ap.authmode = std::strlen(CONFIG_WATCH_AP_PASSWORD) >= 8 ? WIFI_AUTH_WPA2_PSK
                                                               : WIFI_AUTH_OPEN;
  cfg.ap.channel = 6;
  esp_err_t err = esp_wifi_set_mode(mode);
  if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
  return err;
}

uint32_t ap_ip() {
  esp_netif_ip_info_t ip = {};
  esp_netif_get_ip_info(s_ap_netif, &ip);
  return ip.ip.addr;
}

bool ap_has_clients() {
  wifi_sta_list_t list = {};
  return esp_wifi_ap_get_sta_list(&list) == ESP_OK && list.num > 0;
}

// Station mode only: opens the fallback AP after kFallbackMs offline, keeps
// retrying the router, and closes the AP once the router is back.
void net_task(void*) {
  uint32_t offline_since = now_ms();
  uint32_t last_retry = 0;

  for (;; vTaskDelay(pdMS_TO_TICKS(500))) {
    const uint32_t now = now_ms();
    const uint32_t ip = s_sta_ip;

    if (ip) {
      offline_since = now;
      if (s_ap_on) {
        const esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err == ESP_OK) {
          s_ap_on = false;
          ESP_LOGI(TAG, "router is back, access point closed");
        } else {
          ESP_LOGW(TAG, "closing access point: %s", esp_err_to_name(err));
        }
      }
      g_state.net = NetMode::kStation;
      g_state.ip = ip;
      continue;
    }

    if (!s_ap_on && now - offline_since >= kFallbackMs) {
      s_ap_on = true;          // stops on_event from reconnecting
      esp_wifi_disconnect();   // abort the attempt in progress
      const esp_err_t err = ap_start(WIFI_MODE_APSTA);
      if (err == ESP_OK) {
        ESP_LOGW(TAG, "no Wi-Fi, opened access point \"%s\"", CONFIG_WATCH_AP_SSID);
      } else {
        ESP_LOGE(TAG, "access point failed: %s", esp_err_to_name(err));
        s_ap_on = false;
        offline_since = now;   // try again after another kFallbackMs
        esp_wifi_connect();
      }
      last_retry = now;
    } else if (s_ap_on && now - last_retry >= kRetryMs) {
      last_retry = now;
      // Don't drop someone who is using the AP.
      if (!ap_has_clients()) esp_wifi_connect();
    }

    g_state.net = s_ap_on ? NetMode::kAccessPoint : NetMode::kConnecting;
    g_state.ip = s_ap_on ? ap_ip() : 0;
  }
}

}  // namespace

void net_start() {
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());

  setenv("TZ", CONFIG_WATCH_TZ, 1);
  tzset();

  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr));

  s_ap_netif = esp_netif_create_default_wifi_ap();

  if (std::strlen(CONFIG_WATCH_WIFI_SSID) > 0) {
    wifi_config_t cfg = {};
    esp_netif_create_default_wifi_sta();
    std::strncpy(reinterpret_cast<char*>(cfg.sta.ssid), CONFIG_WATCH_WIFI_SSID,
                 sizeof(cfg.sta.ssid));
    std::strncpy(reinterpret_cast<char*>(cfg.sta.password), CONFIG_WATCH_WIFI_PASSWORD,
                 sizeof(cfg.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));
    g_state.net = NetMode::kConnecting;
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);  // lower stream latency; camera board is USB-powered anyway

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp);
    ESP_LOGI(TAG, "joining \"%s\"", CONFIG_WATCH_WIFI_SSID);
    xTaskCreatePinnedToCore(net_task, "net", 4096, nullptr, 3, nullptr, 0);
  } else {
    ESP_ERROR_CHECK(ap_start(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_start());
    g_state.ip = ap_ip();
    g_state.net = NetMode::kAccessPoint;
    ESP_LOGI(TAG, "access point \"%s\"", CONFIG_WATCH_AP_SSID);
  }
}
