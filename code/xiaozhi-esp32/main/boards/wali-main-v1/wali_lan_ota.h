#ifndef WALI_LAN_OTA_H_
#define WALI_LAN_OTA_H_

#include <freertos/semphr.h>
#include "../../../../wali_cloud_client.h"
#include "application.h"
#include "assets.h"
#include "board.h"
#include "config.h"
#include "display.h"
#include "wali_lan_ota_page.h"
#include "wali_ota_status.h"
#if WALI_ENABLE_MOTOR_WEB
#include "wali_motor_web.h"
#endif
#if WALI_ENABLE_SERVO_WEB
#include "wali_servo_web.h"
#endif

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_http_server.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <cJSON.h>
#include <wifi_manager.h>

// A local trigger only. The existing XiaoZhi OTA downloader writes the image and
// selects the next OTA slot; the normal activation URL remains unchanged.
class WaliLanOta {
public:
    void AttachDisplay(WaliStatusDisplay* display) {
        progress_.Attach(display);
        Ota::SetUpgradeObserver([this](Ota::UpgradePhase phase, int percent, const char* reason) {
            if (phase == Ota::UpgradePhase::Downloading) {
                upgrade_started_.store(true);
#if WALI_ENABLE_SERVO_WEB
                if (servo_web_)
                    servo_web_->PrepareForUpgrade();
#endif
            } else if (phase == Ota::UpgradePhase::Failed) {
                upgrade_started_.store(false);
#if WALI_ENABLE_SERVO_WEB
                if (servo_web_)
                    servo_web_->FinishUpgrade();
#endif
            }
#if WALI_ENABLE_MOTOR_WEB
            if (motor_web_ && phase == Ota::UpgradePhase::Downloading &&
                !motor_web_->GetSnapshot().inhibited && !motor_web_->PrepareForUpgrade())
                ESP_LOGE(kTag, "Cannot confirm motor zero during native OTA");
            if (motor_web_ && phase == Ota::UpgradePhase::Failed)
                motor_web_->FinishUpgrade();
#endif
            progress_.Update(phase, percent, reason);
            if (phase == Ota::UpgradePhase::Failed) {
                Application::GetInstance().Schedule(
                    []() { Application::GetInstance().SetDeviceState(kDeviceStateIdle); });
            }
        });
    }
    void PollBootResult() { progress_.PollBootResult(); }
    bool IsUpgrading() const {
        return upgrade_started_.load() ||
               Application::GetInstance().GetDeviceState() == kDeviceStateUpgrading;
    }
    void StartCloud() {
        static const char marker[] = "WALI_CLOUD_OTA_V1|wali-main-v1|1|";
        ESP_LOGI(kTag, "%s", marker);
        cloud_signal_ = xSemaphoreCreateBinary();
        if (!cloud_signal_)
            return;
        cloud_.Start(
            "wali-main-v1", "mainboard", "xiaozhi", &upgrade_started_,
            [this]() {
#if WALI_ENABLE_MOTOR_WEB
                if (motor_web_ && motor_web_->GetSnapshot().busy)
                    return false;
#endif
                if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle)
                    return false;
#if WALI_ENABLE_SERVO_WEB
                if (servo_web_ && servo_web_->GetSnapshot().busy)
                    return false;
#endif
                return true;
            },
            [this]() {
                cloud_begin_ok_ = false;
                Application::GetInstance().Schedule([this]() {
                    auto& app = Application::GetInstance();
                    if (app.GetDeviceState() == kDeviceStateIdle &&
                        app.SetDeviceState(kDeviceStateUpgrading)) {
                        app.GetAudioService().Stop();
                        cloud_begin_ok_ = true;
                    }
                    xSemaphoreGive(cloud_signal_);
                });
                xSemaphoreTake(cloud_signal_, portMAX_DELAY);
                return cloud_begin_ok_ && StopServosForUpgrade();
            },
            [this]() {
#if WALI_ENABLE_MOTOR_WEB
                if (motor_web_)
                    motor_web_->FinishUpgrade();
#endif
#if WALI_ENABLE_SERVO_WEB
                if (servo_web_)
                    servo_web_->FinishUpgrade();
#endif
                Application::GetInstance().Schedule([]() {
                    auto& app = Application::GetInstance();
                    app.GetAudioService().Start();
                    app.SetDeviceState(kDeviceStateIdle);
                });
            },
            [this](const char* phase, int percent, const char* error) {
                if (strcmp(phase, "downloading") == 0)
                    progress_.Update(Ota::UpgradePhase::Downloading, percent);
                else if (strcmp(phase, "validating") == 0)
                    progress_.Update(Ota::UpgradePhase::Validating, percent);
                else if (strcmp(phase, "rebooting") == 0)
                    progress_.Update(Ota::UpgradePhase::Rebooting, percent);
                else if (strcmp(phase, "failed") == 0)
                    progress_.Update(Ota::UpgradePhase::Failed, percent, error);
            });
    }
    void SetRobotStatusProvider(std::function<std::string()> provider) {
        robot_status_provider_ = std::move(provider);
    }
#if WALI_ENABLE_MOTOR_WEB
    void AttachMotorWeb(WaliMotorWeb* web) { motor_web_ = web; }
#endif
#if WALI_ENABLE_SERVO_WEB
    void AttachServoWeb(WaliServoWeb* web) { servo_web_ = web; }
#endif
    void Start() {
        if (server_ != nullptr) {
            return;
        }
        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        config.server_port = 8080;
        config.ctrl_port = 32770;
        config.stack_size = 6144;
        config.max_uri_handlers = 18;
        if (httpd_start(&server_, &config) != ESP_OK) {
            ESP_LOGE(kTag, "Cannot start LAN OTA server");
            return;
        }
        const httpd_uri_t status = {
            .uri = "/wali/ota/status", .method = HTTP_GET, .handler = Status, .user_ctx = this};
        const httpd_uri_t prepare = {
            .uri = "/wali/ota/prepare", .method = HTTP_POST, .handler = Prepare, .user_ctx = this};
        const httpd_uri_t start = {
            .uri = "/wali/ota/start", .method = HTTP_POST, .handler = Upgrade, .user_ctx = this};
        const httpd_uri_t page = {
            .uri = "/", .method = HTTP_GET, .handler = Page, .user_ctx = this};
        const httpd_uri_t upload = {
            .uri = "/wali/ota/upload", .method = HTTP_POST, .handler = Upload, .user_ctx = this};
        const httpd_uri_t robot_status = {
            .uri = "/wali/status", .method = HTTP_GET, .handler = RobotStatus, .user_ctx = this};
        const httpd_uri_t cloud_config = {.uri = "/wali/cloud/config",
                                          .method = HTTP_POST,
                                          .handler = CloudConfig,
                                          .user_ctx = this};
        const httpd_uri_t assets_status = {.uri = "/wali/assets/status",
                                           .method = HTTP_GET,
                                           .handler = AssetsStatus,
                                           .user_ctx = this};
        const httpd_uri_t assets_update = {.uri = "/wali/assets/update",
                                           .method = HTTP_POST,
                                           .handler = AssetsUpdate,
                                           .user_ctx = this};
        if (httpd_register_uri_handler(server_, &status) != ESP_OK ||
            httpd_register_uri_handler(server_, &prepare) != ESP_OK ||
            httpd_register_uri_handler(server_, &start) != ESP_OK ||
            httpd_register_uri_handler(server_, &page) != ESP_OK ||
            httpd_register_uri_handler(server_, &upload) != ESP_OK ||
            httpd_register_uri_handler(server_, &robot_status) != ESP_OK ||
            httpd_register_uri_handler(server_, &cloud_config) != ESP_OK ||
            httpd_register_uri_handler(server_, &assets_status) != ESP_OK ||
            httpd_register_uri_handler(server_, &assets_update) != ESP_OK
#if WALI_ENABLE_MOTOR_WEB
            || (motor_web_ && !motor_web_->Register(server_, &upgrade_started_))
#endif
#if WALI_ENABLE_SERVO_WEB
            || (servo_web_ && !servo_web_->Register(server_, &upgrade_started_))
#endif
        ) {
            ESP_LOGE(kTag, "Cannot register LAN OTA handlers");
            httpd_stop(server_);
            server_ = nullptr;
            return;
        }
        ESP_LOGI(kTag, "LAN OTA page: http://%s:8080/",
                 WifiManager::GetInstance().GetIpAddress().c_str());
    }

private:
    static constexpr char kTag[] = "WaliLanOta";
    static constexpr char kImageMarker[] = "WALI_MAIN_V1_OTA_IMAGE";
    httpd_handle_t server_ = nullptr;
    char pin_[7] = {};
    int64_t pin_expires_us_ = 0;
    unsigned failed_attempts_ = 0;
    std::atomic<bool> upgrade_started_{false};
    WaliOtaStatus progress_;
#if WALI_ENABLE_MOTOR_WEB
    WaliMotorWeb* motor_web_ = nullptr;
#endif
    wali_cloud::Client cloud_;
    SemaphoreHandle_t cloud_signal_ = nullptr;
    bool cloud_begin_ok_ = false;
    static esp_err_t AssetsStatus(httpd_req_t* req) {
        if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle)
            return Reply(req, "503 Service Unavailable", "{\"error\":\"wait until idle\"}");
        auto& assets = Assets::GetInstance();
        void* data = nullptr;
        size_t size = 0;
        cJSON* index = assets.GetAssetData("index.json", data, size)
                           ? cJSON_ParseWithLength(static_cast<const char*>(data), size)
                           : nullptr;
        cJSON* result = cJSON_CreateObject();
        if (!result) {
            cJSON_Delete(index);
            return Reply(req, "503 Service Unavailable", "{}");
        }
        cJSON_AddBoolToObject(result, "assets_valid", assets.partition_valid());
        const auto* partition =
            esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "assets");
        uint32_t header[3]{};
        if (partition && esp_partition_read(partition, 0, header, sizeof(header)) == ESP_OK) {
            cJSON_AddNumberToObject(result, "assets_checksum", header[1]);
            cJSON_AddNumberToObject(result, "assets_length", header[2] + sizeof(header));
        }
        cJSON_AddBoolToObject(result, "wake_running",
                              Application::GetInstance().GetAudioService().IsWakeWordRunning());
        const auto* models = cJSON_GetObjectItemCaseSensitive(index, "srmodels");
        const auto* custom = cJSON_GetObjectItemCaseSensitive(index, "multinet_model");
        if (cJSON_IsString(models))
            cJSON_AddStringToObject(result, "srmodels", models->valuestring);
        if (cJSON_IsObject(custom))
            cJSON_AddItemToObject(result, "multinet_model", cJSON_Duplicate(custom, true));
        char* json = cJSON_PrintUnformatted(result);
        cJSON_Delete(index);
        cJSON_Delete(result);
        const auto err =
            Reply(req, json ? "200 OK" : "503 Service Unavailable", json ? json : "{}");
        cJSON_free(json);
        return err;
    }
    static esp_err_t AssetsUpdate(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        char pin[16]{};
        if (httpd_req_get_hdr_value_str(req, "X-Wali-Pin", pin, sizeof(pin)) != ESP_OK ||
            !self->CheckPin(pin))
            return Reply(req, "403 Forbidden", "{\"error\":\"invalid or expired code\"}");
        if (req->content_len <= 0 || req->content_len > 256)
            return Reply(req, "400 Bad Request", "{\"error\":\"invalid request size\"}");
        char body[257]{};
        int offset = 0;
        while (offset < req->content_len) {
            const int n = httpd_req_recv(req, body + offset, req->content_len - offset);
            if (n <= 0)
                return Reply(req, "400 Bad Request", "{\"error\":\"incomplete request\"}");
            offset += n;
        }
        auto* root = cJSON_ParseWithOpts(body, nullptr, true);
        const char* value = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root, "url"));
        bool valid = cJSON_IsObject(root) && value && strlen(value) > 7 && strlen(value) <= 180 &&
                     strncmp(value, "http://", 7) == 0 && !strchr(value, '@') &&
                     !strchr(value, '#');
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(value); valid && *p;
             ++p)
            valid = *p > 32 && *p < 127;
        const std::string url = valid ? value : "";
        cJSON_Delete(root);
        if (!valid)
            return Reply(req, "400 Bad Request", "{\"error\":\"expected local HTTP assets URL\"}");
        if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle)
            return Reply(req, "409 Conflict", "{\"error\":\"wait until conversation is idle\"}");
        bool expected = false;
        if (!self->upgrade_started_.compare_exchange_strong(expected, true))
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade busy\"}");
        if (!self->StopServosForUpgrade()) {
            self->upgrade_started_.store(false);
            return Reply(req, "409 Conflict", "{\"error\":\"cannot confirm actuator stop\"}");
        }
        // Commit before scheduling the reboot. The existing startup downloader runs
        // before models are applied or audio is initialized, so no live mmap is replaced.
        nvs_handle_t handle = 0;
        esp_err_t saved = nvs_open("assets", NVS_READWRITE, &handle);
        if (saved == ESP_OK) {
            saved = nvs_set_str(handle, "download_url", url.c_str());
            if (saved == ESP_OK)
                saved = nvs_commit(handle);
            nvs_close(handle);
        }
        if (saved != ESP_OK) {
            self->upgrade_started_.store(false);
#if WALI_ENABLE_MOTOR_WEB
            if (self->motor_web_)
                self->motor_web_->FinishUpgrade();
#endif
#if WALI_ENABLE_SERVO_WEB
            if (self->servo_web_)
                self->servo_web_->FinishUpgrade();
#endif
            return Reply(req, "500 Internal Server Error",
                         "{\"error\":\"cannot save assets URL\"}");
        }
        self->ConsumePin();
        const auto err =
            Reply(req, "202 Accepted", "{\"message\":\"assets download scheduled after reboot\"}");
        Application::GetInstance().Schedule([]() { Application::GetInstance().Reboot(); });
        return err;
    }
    static esp_err_t CloudConfig(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        if (self->upgrade_started_.load())
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade busy\"}");
        char pin[16]{};
        if (httpd_req_get_hdr_value_str(req, "X-Wali-Pin", pin, sizeof(pin)) != ESP_OK ||
            !self->CheckPin(pin))
            return Reply(req, "403 Forbidden", "{\"error\":\"invalid code\"}");
        if (req->content_len <= 0 || req->content_len > 256)
            return Reply(req, "400 Bad Request", "{}");
        char body[257]{};
        int offset = 0;
        while (offset < req->content_len) {
            int n = httpd_req_recv(req, body + offset, req->content_len - offset);
            if (n <= 0)
                return ESP_FAIL;
            offset += n;
        }
        auto* root = cJSON_Parse(body);
        bool ok = wali_cloud::SaveConfig(wali_cloud::String(root, "device_id").c_str(),
                                         wali_cloud::String(root, "token").c_str());
        cJSON_Delete(root);
        if (ok)
            self->ConsumePin();
        return Reply(req, ok ? "200 OK" : "400 Bad Request",
                     ok ? "{\"success\":true}" : "{\"error\":\"invalid config or NVS failure\"}");
    }
    std::function<std::string()> robot_status_provider_;
    static esp_err_t RobotStatus(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        const auto json = self->robot_status_provider_ ? self->robot_status_provider_() : "";
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return json.empty()
                   ? Reply(req, "503 Service Unavailable", "{\"error\":\"status unavailable\"}")
                   : Reply(req, "200 OK", json.c_str());
    }
    void UploadFailed(const char* reason) {
#if WALI_ENABLE_MOTOR_WEB
        if (motor_web_)
            motor_web_->FinishUpgrade();
#endif
        progress_.Update(Ota::UpgradePhase::Failed, 0, reason);
        Application::GetInstance().Schedule(
            []() { Application::GetInstance().SetDeviceState(kDeviceStateIdle); });
    }
#if WALI_ENABLE_SERVO_WEB
    WaliServoWeb* servo_web_ = nullptr;
#endif

    bool StopServosForUpgrade() {
#if WALI_ENABLE_MOTOR_WEB
        if (motor_web_ && !motor_web_->PrepareForUpgrade()) {
            motor_web_->FinishUpgrade();
            return false;
        }
#endif
#if WALI_ENABLE_SERVO_WEB
        const bool stopped = !servo_web_ || servo_web_->PrepareForUpgrade();
#if WALI_ENABLE_MOTOR_WEB
        if (!stopped && motor_web_)
            motor_web_->FinishUpgrade();
#endif
        return stopped;
#else
        return true;
#endif
    }

    static esp_err_t Reply(httpd_req_t* req, const char* status, const char* json) {
        httpd_resp_set_status(req, status);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, json);
    }

    static esp_err_t Page(httpd_req_t* req) {
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_sendstr(req, kWaliLanOtaPage);
    }

    bool CheckPin(const char* pin) {
        bool valid = pin && strlen(pin) == 6 && strcmp(pin, pin_) == 0 &&
                     esp_timer_get_time() < pin_expires_us_ && failed_attempts_ < 5;
        if (!valid) {
            failed_attempts_++;
        }
        return valid;
    }

    void ConsumePin() {
        pin_[0] = '\0';
        pin_expires_us_ = 0;
    }

    static esp_err_t Status(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        const auto* app = esp_app_get_description();
        const auto* partition = esp_ota_get_running_partition();
        esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
        const char* state_name = "unknown";
        if (partition && esp_ota_get_state_partition(partition, &ota_state) == ESP_OK) {
            if (ota_state == ESP_OTA_IMG_VALID) {
                state_name = "valid";
            } else if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
                state_name = "pending";
            } else if (ota_state == ESP_OTA_IMG_NEW) {
                state_name = "new";
            } else if (ota_state == ESP_OTA_IMG_INVALID || ota_state == ESP_OTA_IMG_ABORTED) {
                state_name = "invalid";
            }
        }
        char sha[17] = {};
        for (int i = 0; i < 8; ++i) {
            snprintf(sha + i * 2, sizeof(sha) - i * 2, "%02x", app->app_elf_sha256[i]);
        }
        char body[256];
        snprintf(body, sizeof(body),
                 "{\"board\":\"wali-main-v1\",\"image_marker\":\"%s\","
                 "\"version\":\"%s\",\"sha\":\"%s\","
                 "\"partition\":\"%s\",\"ota_state\":\"%s\",\"busy\":%s}",
                 kImageMarker, app->version, sha, partition ? partition->label : "unknown",
                 state_name, self->upgrade_started_.load() ? "true" : "false");
        cJSON* root = cJSON_Parse(body);
        if (!root)
            return Reply(req, "500 Internal Server Error", "{\"error\":\"status unavailable\"}");
        self->progress_.AddJson(root);
        char* json = cJSON_PrintUnformatted(root);
        auto result = json ? Reply(req, "200 OK", json) : ESP_ERR_NO_MEM;
        cJSON_free(json);
        cJSON_Delete(root);
        return result;
    }

    static esp_err_t Prepare(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        if (self->upgrade_started_.load()) {
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade already started\"}");
        }
        snprintf(self->pin_, sizeof(self->pin_), "%06lu",
                 static_cast<unsigned long>(esp_random() % 900000 + 100000));
        self->pin_expires_us_ = esp_timer_get_time() + 120000000;
        self->failed_attempts_ = 0;
        self->progress_.DismissResult();
        std::string message = std::string("OTA PIN ") + self->pin_;
        Application::GetInstance().Schedule([message = std::move(message)]() {
            auto* display = Board::GetInstance().GetDisplay();
            display->SetChatMessage("system", message.c_str());
            display->ShowNotification(message, 120000);
        });
        ESP_LOGI(kTag, "LAN OTA PIN: %s (expires in 120 s)", self->pin_);
        return Reply(req, "200 OK", "{\"message\":\"enter code shown on main display\"}");
    }

    static esp_err_t Upgrade(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        if (self->upgrade_started_.load()) {
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade already started\"}");
        }
        if (req->content_len <= 0 || req->content_len > 256) {
            return Reply(req, "400 Bad Request", "{\"error\":\"invalid request size\"}");
        }
        char body[257] = {};
        int offset = 0;
        while (offset < req->content_len) {
            int received = httpd_req_recv(req, body + offset, req->content_len - offset);
            if (received <= 0) {
                return Reply(req, "400 Bad Request", "{\"error\":\"incomplete request\"}");
            }
            offset += received;
        }
        cJSON* root = cJSON_Parse(body);
        const cJSON* pin = root ? cJSON_GetObjectItemCaseSensitive(root, "pin") : nullptr;
        const cJSON* url = root ? cJSON_GetObjectItemCaseSensitive(root, "url") : nullptr;
        const char* pin_text = cJSON_GetStringValue(pin);
        const char* url_text = cJSON_GetStringValue(url);
        if (!self->CheckPin(pin_text)) {
            cJSON_Delete(root);
            return Reply(req, "403 Forbidden", "{\"error\":\"invalid or expired code\"}");
        }
        if (!url_text || strlen(url_text) > 180 || strncmp(url_text, "http://", 7) != 0 ||
            strchr(url_text, '@') || strchr(url_text, '#')) {
            cJSON_Delete(root);
            return Reply(req, "400 Bad Request", "{\"error\":\"expected HTTP firmware URL\"}");
        }
        std::string firmware_url(url_text);
        cJSON_Delete(root);
        bool expected = false;
        if (!self->upgrade_started_.compare_exchange_strong(expected, true))
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade busy\"}");
        if (!self->StopServosForUpgrade()) {
            self->upgrade_started_.store(false);
            return Reply(req, "409 Conflict", "{\"error\":\"cannot confirm servo PWM stopped\"}");
        }
        self->ConsumePin();
        esp_err_t response = Reply(req, "202 Accepted", "{\"message\":\"upgrade scheduled\"}");
        ESP_LOGI(kTag, "Authorized LAN OTA from %s", firmware_url.c_str());
        Application::GetInstance().Schedule([self, url = std::move(firmware_url)]() {
            if (!Application::GetInstance().UpgradeFirmware(url)) {
                self->upgrade_started_.store(false);
                Application::GetInstance().SetDeviceState(kDeviceStateIdle);
            }
        });
        return response;
    }

    static esp_err_t Upload(httpd_req_t* req) {
        auto* self = static_cast<WaliLanOta*>(req->user_ctx);
        if (self->upgrade_started_.load()) {
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade already started\"}");
        }
        char pin[16] = {};
        if (httpd_req_get_hdr_value_str(req, "X-Wali-Pin", pin, sizeof(pin)) != ESP_OK ||
            !self->CheckPin(pin)) {
            return Reply(req, "403 Forbidden", "{\"error\":\"invalid or expired code\"}");
        }
        const esp_partition_t* partition = esp_ota_get_next_update_partition(nullptr);
        if (!partition || req->content_len < 1024 || req->content_len > partition->size) {
            return Reply(req, "413 Content Too Large", "{\"error\":\"invalid firmware size\"}");
        }
        bool expected = false;
        if (!self->upgrade_started_.compare_exchange_strong(expected, true))
            return Reply(req, "409 Conflict", "{\"error\":\"upgrade busy\"}");
        if (!self->StopServosForUpgrade()) {
            self->upgrade_started_.store(false);
            return Reply(req, "409 Conflict", "{\"error\":\"cannot confirm servo PWM stopped\"}");
        }
        self->ConsumePin();
        constexpr size_t kChunkSize = 4096;
        self->progress_.Update(Ota::UpgradePhase::Downloading, 0);
        Application::GetInstance().Schedule(
            []() { Application::GetInstance().SetDeviceState(kDeviceStateUpgrading); });
        auto* buffer = static_cast<char*>(heap_caps_malloc(kChunkSize, MALLOC_CAP_INTERNAL));
        if (!buffer) {
            self->upgrade_started_.store(false);
            self->UploadFailed("memory");
            return Reply(req, "500 Internal Server Error", "{\"error\":\"out of memory\"}");
        }

        esp_ota_handle_t handle = 0;
        bool begun = false;
        bool marker_found = false;
        size_t marker_match = 0;
        size_t remaining = req->content_len;
        unsigned timeouts = 0;
        int last_percent = 0;
        auto abort = [&](const char* reason) {
            if (begun) {
                esp_ota_abort(handle);
            }
            heap_caps_free(buffer);
            self->upgrade_started_.store(false);
            self->UploadFailed(reason);
        };

        while (remaining > 0) {
            int count =
                httpd_req_recv(req, buffer, remaining < kChunkSize ? remaining : kChunkSize);
            if (count == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 4) {
                continue;
            }
            if (count <= 0) {
                ESP_LOGE(kTag, "Firmware upload interrupted");
                abort("interrupted");
                return ESP_FAIL;
            }
            timeouts = 0;
            if (!begun) {
                if (static_cast<uint8_t>(buffer[0]) != 0xe9) {
                    abort("image_validation");
                    return Reply(req, "400 Bad Request", "{\"error\":\"not an ESP app image\"}");
                }
                esp_err_t err = esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle);
                if (err != ESP_OK) {
                    ESP_LOGE(kTag, "OTA begin failed: %s", esp_err_to_name(err));
                    abort("flash_begin");
                    return Reply(req, "500 Internal Server Error",
                                 "{\"error\":\"OTA begin failed\"}");
                }
                begun = true;
            }
            for (int i = 0; i < count && !marker_found; ++i) {
                if (buffer[i] == kImageMarker[marker_match]) {
                    if (++marker_match == sizeof(kImageMarker) - 1) {
                        marker_found = true;
                    }
                } else {
                    marker_match = buffer[i] == kImageMarker[0] ? 1 : 0;
                }
            }
            esp_err_t err = esp_ota_write(handle, buffer, count);
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "OTA write failed: %s", esp_err_to_name(err));
                abort("flash_write");
                return Reply(req, "500 Internal Server Error", "{\"error\":\"OTA write failed\"}");
            }
            remaining -= count;
            int percent = (req->content_len - remaining) * 100 / req->content_len;
            if (percent != last_percent) {
                last_percent = percent;
                self->progress_.Update(Ota::UpgradePhase::Downloading, percent);
            }
        }
        if (!marker_found) {
            abort("wrong_board");
            return Reply(req, "400 Bad Request", "{\"error\":\"wrong board firmware\"}");
        }
        heap_caps_free(buffer);
        begun = false;  // esp_ota_end releases the handle, including on failure.
        self->progress_.Update(Ota::UpgradePhase::Validating, 100);
        esp_err_t err = esp_ota_end(handle);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "OTA image validation failed: %s", esp_err_to_name(err));
            self->upgrade_started_.store(false);
            self->UploadFailed("image_validation");
            return Reply(req, "400 Bad Request", "{\"error\":\"invalid firmware image\"}");
        }
        err = esp_ota_set_boot_partition(partition);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "OTA boot selection failed: %s", esp_err_to_name(err));
            self->upgrade_started_.store(false);
            self->UploadFailed("boot_select");
            return Reply(req, "500 Internal Server Error",
                         "{\"error\":\"cannot select new firmware\"}");
        }
        ESP_LOGI(kTag, "Browser OTA uploaded %u bytes to %s", req->content_len, partition->label);
        self->progress_.Update(Ota::UpgradePhase::Rebooting, 100);
        esp_err_t response = Reply(req, "202 Accepted", "{\"message\":\"rebooting\"}");
        Application::GetInstance().Schedule([]() { Application::GetInstance().Reboot(); });
        return response;
    }
};

#endif  // WALI_LAN_OTA_H_
