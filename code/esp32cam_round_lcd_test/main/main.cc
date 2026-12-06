#include "esp_log.h"
#include "eye/eye_manager.h"
#include "eye/eye_player.h"
#include "eye/sharingan_catalog.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "mainboard/mainboard_comm.h"
#include "nvs_flash.h"
#include "ota/ota_manager.h"
#include "platform/local_web.h"
#include "storage/resource_store.h"
#include <cstdlib>
#include "../../wali_cloud_client.h"

extern "C" void app_main(void) {
  eye::InitPlayer();
  if (!eye::ShowSharinganMorph(11, 11, 0, 0))
    abort();
  if (!eye::StartSequence(eye::kSharinganIds, eye::kSharinganCount, 2400, true,
                          90, true))
    abort();
  ESP_LOGI("WaliSubboard",
           "Sharingan-only startup: rotating motifs with continuous morphing");

  static storage::ResourceStore resources;
  const bool resources_ready = resources.Init();
  if (resources_ready)
    eye::SetAssetStore(&resources);
  else
    ESP_LOGE("WaliSubboard",
             "Resource partitions unavailable; embedded eyes remain active");

  QueueHandle_t commands = xQueueCreate(1, sizeof(mainboard::EyeCommand));
  if (commands == nullptr) {
    ESP_LOGE("WaliSubboard", "Cannot create eye command queue");
    abort();
  }
  mainboard::Start(commands, eye::IsAvailable);

  esp_err_t nvs_status = nvs_flash_init();
  if (nvs_status == ESP_ERR_NVS_NO_FREE_PAGES ||
      nvs_status == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_status = nvs_flash_erase();
    if (nvs_status == ESP_OK)
      nvs_status = nvs_flash_init();
  }
  bool web_ready = false;
  if (resources_ready && nvs_status == ESP_OK) {
    web_ready = platform::StartLocalWeb(&resources);
  }
  if (!web_ready) {
    ESP_LOGE("WaliSubboard",
             "Local update webpage unavailable; eyes remain active (NVS: %s)",
             esp_err_to_name(nvs_status));
  } else if (!ota::ValidateRunningApplication()) {
    ESP_LOGE("WaliSubboard", "Could not validate OTA application");
  }
  static const char marker[] = "WALI_CLOUD_OTA_V1|wali-eyes-v1|1|";
  ESP_LOGI("WaliSubboard", "%s", marker);
  static wali_cloud::Client cloud;
  if (web_ready) cloud.Start("wali-eyes-v1", "cam", "esp32cam_round_lcd_test", &wali_cloud::subboard_upgrading,
              [](){return true;}, [](){return true;}, [](){},
              [](const char* phase,int percent,const char* error){ESP_LOGI("WaliCloud","%s %d%% %s",phase,percent,error);});
  eye::RunManager(commands);
}
