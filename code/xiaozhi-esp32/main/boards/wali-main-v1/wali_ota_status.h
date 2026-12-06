#ifndef WALI_OTA_STATUS_H_
#define WALI_OTA_STATUS_H_

#include <esp_ota_ops.h>
#include <cJSON.h>
#include <mutex>
#include "ota.h"
#include "settings.h"
#include "wali_status_display.h"

// NVS contains only one pending record, committed at phase boundaries.
// Progress stays in RAM; no flash writes per chunk.
class WaliOtaStatus {
public:
    void Attach(WaliStatusDisplay* display) {
        display_ = display;
        Settings settings("wali_ota");
        pending_boot_ = settings.GetString("pending");
    }
    void Update(Ota::UpgradePhase phase, int percent, const char* reason = "") {
        std::lock_guard<std::mutex> lock(mutex_);
        const char* name = phase == Ota::UpgradePhase::Downloading  ? "downloading"
                           : phase == Ota::UpgradePhase::Validating ? "validating"
                           : phase == Ota::UpgradePhase::Rebooting  ? "rebooting"
                                                                    : "failed";
        if (phase == Ota::UpgradePhase::Downloading && phase_ != "downloading") {
            pending_boot_.clear();
            Settings settings("wali_ota", true);
            settings.SetString("pending", "writing");
        }
        if (phase == Ota::UpgradePhase::Rebooting) {
            Settings settings("wali_ota", true);
            settings.SetString("pending", Identity(esp_ota_get_boot_partition()));
        } else if (phase == Ota::UpgradePhase::Failed) {
            Settings settings("wali_ota", true);
            settings.EraseKey("pending");
        }
        phase_ = name;
        percent_ = percent;
        reason_ = reason;
        Present();
    }
    // Called on the application status tick, before taking the LVGL lock.
    void PollBootResult() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_boot_.empty())
            return;
        const auto* running = esp_ota_get_running_partition();
        if (pending_boot_ == "writing") {
            phase_ = "failed";
            reason_ = "interrupted";
        } else if (pending_boot_ != Identity(running)) {
            phase_ = "failed";
            reason_ = "rollback";
        } else {
            esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
            if (esp_ota_get_state_partition(running, &state) != ESP_OK ||
                state != ESP_OTA_IMG_VALID) {
                if (phase_ != "boot_check") {
                    phase_ = "boot_check";
                    percent_ = 100;
                    Present();
                }
                return;
            }
            phase_ = "success";
            percent_ = 100;
        }
        pending_boot_.clear();
        Settings settings("wali_ota", true);
        settings.EraseKey("pending");
        Present();
    }
    void AddJson(cJSON* root) {
        std::lock_guard<std::mutex> lock(mutex_);
        cJSON_AddStringToObject(root, "upgrade_phase", phase_.c_str());
        cJSON_AddNumberToObject(root, "upgrade_percent", percent_);
        cJSON_AddStringToObject(root, "upgrade_error", reason_.c_str());
    }
    void DismissResult() {
        if (display_)
            display_->DismissUpgradeResult();
    }

private:
    std::mutex mutex_;
    WaliStatusDisplay* display_ = nullptr;
    std::string phase_ = "idle", reason_, pending_boot_;
    int percent_ = 0;
    static std::string Identity(const esp_partition_t* partition) {
        esp_app_desc_t app{};
        if (!partition || esp_ota_get_partition_description(partition, &app) != ESP_OK)
            return "unreadable";
        char sha[65]{};
        for (size_t i = 0; i < 32; ++i)
            snprintf(sha + 2 * i, sizeof(sha) - 2 * i, "%02x", app.app_elf_sha256[i]);
        return std::string(partition->label) + ":" + sha;
    }
    void Present() {
        if (display_)
            display_->ShowUpgrade(phase_, percent_, reason_);
        ESP_LOGI("WaliOtaStatus", "%s %d%% %s", phase_.c_str(), percent_, reason_.c_str());
    }
};
#endif
