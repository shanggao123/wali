#include "platform/wifi_network.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mdns.h"
#include "nvs.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

namespace platform {
namespace {
struct Credentials {
  char ssid[33]{};
  char password[64]{};
};
Credentials credentials;
std::mutex status_mutex;
NetworkStatus status;
std::atomic<bool> connected{false};
std::atomic<bool> started{false};
esp_netif_t *station;

void Event(void *, esp_event_base_t base, int32_t id, void *data) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)
    started = true;
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    connected = false;
    std::lock_guard<std::mutex> lock(status_mutex);
    status.connected = false;
    status.ip[0] = '\0';
  }
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    auto *event = static_cast<ip_event_got_ip_t *>(data);
    std::lock_guard<std::mutex> lock(status_mutex);
    snprintf(status.ip, sizeof(status.ip), IPSTR, IP2STR(&event->ip_info.ip));
    status.connected = true;
    connected = true;
    ESP_LOGI("WaliNetwork", "LAN ready: http://%s/ or http://%s.local/",
             status.ip, status.hostname);
  }
}

void Supervisor(void *) {
  unsigned offline_seconds = 0, online_seconds = 0;
  bool ap = false;
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (connected) {
      offline_seconds = 0;
      ++online_seconds;
      // Give users on the recovery page time to read the new LAN IP.
      if (ap && online_seconds >= 60 &&
          esp_wifi_set_mode(WIFI_MODE_STA) == ESP_OK) {
        ap = false;
        std::lock_guard<std::mutex> lock(status_mutex);
        status.recovery_ap = false;
      }
    } else {
      online_seconds = 0;
      ++offline_seconds;
      if (started && offline_seconds % 5 == 1)
        esp_wifi_connect();
      if (!ap && offline_seconds >= 30 &&
          esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK) {
        ap = true;
        std::lock_guard<std::mutex> lock(status_mutex);
        status.recovery_ap = true;
        ESP_LOGW("WaliNetwork",
                 "LAN unavailable; recovery hotspot at http://192.168.4.1/");
      }
    }
  }
}
} // namespace

bool SaveNetwork(const char *ssid, const char *password) {
  if (!ssid || !password)
    return false;
  const size_t ssid_len = strlen(ssid), pass_len = strlen(password);
  if (ssid_len == 0 || ssid_len > 32 || pass_len > 63 ||
      (pass_len && pass_len < 8))
    return false;
  Credentials next{};
  memcpy(next.ssid, ssid, ssid_len);
  memcpy(next.password, password, pass_len);
  nvs_handle_t handle;
  if (nvs_open("wali_network", NVS_READWRITE, &handle) != ESP_OK)
    return false;
  const bool ok =
      nvs_set_blob(handle, "station", &next, sizeof(next)) == ESP_OK &&
      nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

NetworkStatus GetNetworkStatus() {
  std::lock_guard<std::mutex> lock(status_mutex);
  return status;
}

bool StartNetwork(const char *ap_name, const char *ap_password) {
  nvs_handle_t handle;
  if (nvs_open("wali_network", NVS_READONLY, &handle) == ESP_OK) {
    size_t length = sizeof(credentials);
    if (nvs_get_blob(handle, "station", &credentials, &length) != ESP_OK ||
        length != sizeof(credentials) ||
        !memchr(credentials.ssid, 0, sizeof(credentials.ssid)) ||
        !memchr(credentials.password, 0, sizeof(credentials.password)))
      credentials = {};
    nvs_close(handle);
  }
  status.configured = credentials.ssid[0] != '\0';
  memcpy(status.ssid, credentials.ssid, sizeof(status.ssid));
  snprintf(status.hostname, sizeof(status.hostname), "wali-eyes-%s",
           ap_name + 10);
  for (char *p = status.hostname; *p; ++p)
    if (*p >= 'A' && *p <= 'Z')
      *p += 'a' - 'A';
  if (esp_netif_init() != ESP_OK || esp_event_loop_create_default() != ESP_OK)
    return false;
  if (!esp_netif_create_default_wifi_ap())
    return false;
  station = esp_netif_create_default_wifi_sta();
  if (!station || esp_netif_set_hostname(station, status.hostname) != ESP_OK)
    return false;
  wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
  if (esp_wifi_init(&init) != ESP_OK ||
      esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK)
    return false;
  wifi_config_t ap{};
  memcpy(ap.ap.ssid, ap_name, strlen(ap_name));
  ap.ap.ssid_len = strlen(ap_name);
  memcpy(ap.ap.password, ap_password, strlen(ap_password));
  ap.ap.channel = 1;
  ap.ap.max_connection = 2;
  ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
  if (esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, Event,
                                 nullptr) != ESP_OK ||
      esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, Event,
                                 nullptr) != ESP_OK ||
      esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK ||
      esp_wifi_set_config(WIFI_IF_AP, &ap) != ESP_OK)
    return false;
  if (status.configured) {
    wifi_config_t sta{};
    memcpy(sta.sta.ssid, credentials.ssid, strlen(credentials.ssid));
    memcpy(sta.sta.password, credentials.password,
           strlen(credentials.password));
    sta.sta.pmf_cfg.capable = true;
    if (esp_wifi_set_config(WIFI_IF_STA, &sta) != ESP_OK ||
        esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK)
      return false;
  } else {
    status.recovery_ap = true;
    if (esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK)
      return false;
  }
  if (esp_wifi_start() != ESP_OK)
    return false;
  if (mdns_init() == ESP_OK) {
    mdns_hostname_set(status.hostname);
    mdns_instance_name_set("Wali eyes update");
    mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
  } else
    ESP_LOGW("WaliNetwork", "mDNS unavailable; use router-assigned IP");
  return !status.configured || xTaskCreate(Supervisor, "wifi_recovery", 4096,
                                           nullptr, 3, nullptr) == pdPASS;
}
} // namespace platform
