#include "net.h"

#include <cstdlib>
#include <cstring>
#include <ctime>

#include "app_state.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "sdkconfig.h"

static const char* TAG = "net";

static void on_event(void*, esp_event_base_t base, int32_t id, void* data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    g_state.net = NetMode::kConnecting;
    g_state.ip = 0;
    ESP_LOGW(TAG, "disconnected, retrying");
    esp_wifi_connect();
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    auto* ev = static_cast<ip_event_got_ip_t*>(data);
    g_state.ip = ev->ip_info.ip.addr;
    g_state.net = NetMode::kStation;
    ESP_LOGI(TAG, "got ip " IPSTR, IP2STR(&ev->ip_info.ip));
  }
}

void net_start() {
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());

  setenv("TZ", CONFIG_WATCH_TZ, 1);
  tzset();

  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&init));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, nullptr));

  wifi_config_t cfg = {};
  if (std::strlen(CONFIG_WATCH_WIFI_SSID) > 0) {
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
  } else {
    esp_netif_t* ap = esp_netif_create_default_wifi_ap();
    std::strncpy(reinterpret_cast<char*>(cfg.ap.ssid), CONFIG_WATCH_AP_SSID, sizeof(cfg.ap.ssid));
    cfg.ap.ssid_len = std::strlen(CONFIG_WATCH_AP_SSID);
    std::strncpy(reinterpret_cast<char*>(cfg.ap.password), CONFIG_WATCH_AP_PASSWORD,
                 sizeof(cfg.ap.password));
    cfg.ap.max_connection = 4;
    cfg.ap.authmode = std::strlen(CONFIG_WATCH_AP_PASSWORD) >= 8 ? WIFI_AUTH_WPA2_PSK
                                                                 : WIFI_AUTH_OPEN;
    cfg.ap.channel = 6;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    esp_netif_ip_info_t ip;
    esp_netif_get_ip_info(ap, &ip);
    g_state.ip = ip.ip.addr;
    g_state.net = NetMode::kAccessPoint;
    ESP_LOGI(TAG, "access point \"%s\" at " IPSTR, CONFIG_WATCH_AP_SSID, IP2STR(&ip.ip));
  }
}
