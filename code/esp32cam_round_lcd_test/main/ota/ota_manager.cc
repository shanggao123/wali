#include "ota/ota_manager.h"
#include <cstring>
#include "esp_app_desc.h"
#include "esp_log.h"

namespace ota {
static const char* TAG = "WaliOta";
static constexpr char kProjectName[] = "esp32cam_round_lcd_test";

bool FirmwareUpdate::Begin(size_t image_size) {
  target_ = esp_ota_get_next_update_partition(nullptr);
  if (target_ == nullptr || image_size < 1024 || image_size > target_->size)
    return false;
  if (esp_ota_begin(target_, image_size, &handle_) != ESP_OK) {
    target_ = nullptr;
    return false;
  }
  open_ = true;
  return true;
}

bool FirmwareUpdate::Write(const uint8_t* bytes, size_t size) {
  return open_ && bytes != nullptr && size != 0 &&
         esp_ota_write(handle_, bytes, size) == ESP_OK;
}

bool FirmwareUpdate::Finish() {
  if (!open_) return false;
  open_ = false;
  if (esp_ota_end(handle_) != ESP_OK) return false;
  esp_app_desc_t description{};
  if (esp_ota_get_partition_description(target_, &description) != ESP_OK ||
      strncmp(description.project_name, kProjectName,
              sizeof(description.project_name)) != 0) {
    ESP_LOGE(TAG, "Rejected image from another project");
    return false;
  }
  if (esp_ota_set_boot_partition(target_) != ESP_OK) return false;
  ESP_LOGI(TAG, "Firmware accepted in %s", target_->label);
  return true;
}

void FirmwareUpdate::Abort() {
  if (open_) esp_ota_abort(handle_);
  open_ = false;
}

bool ValidateRunningApplication() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t state{};
  if (esp_ota_get_state_partition(running, &state) != ESP_OK ||
      state != ESP_OTA_IMG_PENDING_VERIFY)
    return true;
  if (esp_ota_mark_app_valid_cancel_rollback() != ESP_OK) return false;
  ESP_LOGI(TAG, "New OTA application validated in %s", running->label);
  return true;
}
}  // namespace ota
