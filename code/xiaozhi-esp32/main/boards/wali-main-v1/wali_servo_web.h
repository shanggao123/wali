#ifndef WALI_MAIN_V1_SERVO_WEB_H_
#define WALI_MAIN_V1_SERVO_WEB_H_

#include "wali_servo_controller.h"
#include "wali_servo_page.h"

#include <esp_http_server.h>
#include <cJSON.h>
#include <cmath>

class WaliServoWeb {
public:
    WaliServoWeb() : controller_(kWaliServoChannels) {}
    void Initialize() {
        if (!controller_.Initialize())
            return;
#if WALI_SERVO_BOOT_INITIAL_POSITION
        if (!controller_.RequestStartupPosition()) {
            ESP_LOGW("WaliServoWeb", "Startup servo positioning was not queued");
        }
#endif
    }
    void Stop() { controller_.RequestStop(); }
    void FinishUpgrade() { controller_.SetInhibited(false); }
    WaliServoController::Snapshot GetSnapshot() const { return controller_.GetSnapshot(); }
    WaliServoController& Controller() { return controller_; }

    bool PrepareForUpgrade() {
        controller_.SetInhibited(true);
        for (unsigned i = 0; i < 25; ++i) {
            const auto state = controller_.GetSnapshot();
            bool active = false;
            for (const auto& c : state.channels) {
                active |= c.active;
            }
            if (!state.busy && !active) {
                return true;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        return false;
    }

    bool Register(httpd_handle_t server, std::atomic<bool>* upgrading) {
        upgrading_ = upgrading;
        const httpd_uri_t page = {
            .uri = "/servo", .method = HTTP_GET, .handler = Page, .user_ctx = this};
        const httpd_uri_t status = {
            .uri = "/wali/servo/status", .method = HTTP_GET, .handler = Status, .user_ctx = this};
        const httpd_uri_t action = {
            .uri = "/wali/servo/action", .method = HTTP_POST, .handler = Action, .user_ctx = this};
        return httpd_register_uri_handler(server, &page) == ESP_OK &&
               httpd_register_uri_handler(server, &status) == ESP_OK &&
               httpd_register_uri_handler(server, &action) == ESP_OK;
    }

private:
    WaliServoController controller_;
    std::atomic<bool>* upgrading_ = nullptr;

    static esp_err_t Reply(httpd_req_t* req, const char* status, const char* json) {
        httpd_resp_set_status(req, status);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_sendstr(req, json);
    }
    static esp_err_t Page(httpd_req_t* req) {
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_sendstr(req, kWaliServoPage);
    }

    static esp_err_t Status(httpd_req_t* req) {
        auto* self = static_cast<WaliServoWeb*>(req->user_ctx);
        if (self->upgrading_ && !self->upgrading_->load()) {
            self->controller_.SetInhibited(false);
        }
        const auto state = self->controller_.GetSnapshot();
        cJSON* root = cJSON_CreateObject();
        if (!root) {
            return Reply(req, "503 Service Unavailable", "{\"error\":\"out of memory\"}");
        }
        cJSON_AddBoolToObject(root, "ready", state.ready);
        cJSON_AddBoolToObject(root, "busy", state.busy);
        cJSON_AddBoolToObject(root, "fault", state.fault);
        cJSON_AddBoolToObject(root, "inhibited", state.inhibited);
        cJSON_AddBoolToObject(root, "startup", state.startup);
        cJSON_AddNumberToObject(root, "self_test_channel", state.self_test_channel);
        cJSON_AddNumberToObject(root, "completed", state.completed);
        cJSON_AddStringToObject(root, "result", state.result);
        cJSON_AddBoolToObject(root, "boot_initial_position", WALI_SERVO_BOOT_INITIAL_POSITION);
        cJSON_AddBoolToObject(root, "boot_self_test", WALI_SERVO_BOOT_SELF_TEST);
        cJSON_AddNumberToObject(root, "boot_self_test_step_ms", WALI_SERVO_BOOT_SELF_TEST_STEP_MS);
        cJSON_AddNumberToObject(root, "hold_timeout_ms", WALI_SERVO_HOLD_TIMEOUT_MS);
        cJSON* channels = cJSON_AddArrayToObject(root, "channels");
        if (!channels) {
            cJSON_Delete(root);
            return Reply(req, "503 Service Unavailable", "{\"error\":\"out of memory\"}");
        }
        for (size_t i = 0; i < state.channels.size(); ++i) {
            const auto& s = state.channels[i];
            cJSON* c = cJSON_CreateObject();
            if (!c) {
                cJSON_Delete(root);
                return Reply(req, "503 Service Unavailable", "{\"error\":\"out of memory\"}");
            }
            cJSON_AddItemToArray(channels, c);
            cJSON_AddNumberToObject(c, "index", i);
            cJSON_AddNumberToObject(c, "channel", s.config.channel);
            cJSON_AddStringToObject(c, "name", s.config.name);
            cJSON_AddStringToObject(c, "increasing_direction", kWaliServoIncreasingDirection[i]);
            cJSON_AddNumberToObject(c, "minimum", s.config.minimum);
            cJSON_AddNumberToObject(c, "maximum", s.config.maximum);
            cJSON_AddNumberToObject(c, "neutral", s.config.neutral);
            cJSON_AddNumberToObject(c, "step_ms", s.config.step_ms);
            cJSON_AddBoolToObject(c, "calibrated", s.config.calibrated);
            cJSON_AddBoolToObject(c, "referenced", s.referenced);
            cJSON_AddBoolToObject(c, "active", s.active);
            cJSON_AddNumberToObject(c, "angle", s.commanded_angle);
        }
        char* json = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (!json) {
            return Reply(req, "503 Service Unavailable", "{\"error\":\"out of memory\"}");
        }
        const esp_err_t err = Reply(req, "200 OK", json);
        cJSON_free(json);
        return err;
    }

    static bool Integer(cJSON* root, const char* key, int minimum, int maximum, int& value) {
        const cJSON* item = cJSON_GetObjectItemCaseSensitive(root, key);
        if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
            std::floor(item->valuedouble) != item->valuedouble || item->valuedouble < minimum ||
            item->valuedouble > maximum) {
            return false;
        }
        value = static_cast<int>(item->valuedouble);
        return true;
    }

    static esp_err_t Action(httpd_req_t* req) {
        auto* self = static_cast<WaliServoWeb*>(req->user_ctx);
        char marker[4]{};
        if (httpd_req_get_hdr_value_str(req, "X-Wali-Servo", marker, sizeof(marker)) != ESP_OK ||
            strcmp(marker, "1") != 0) {
            return Reply(req, "403 Forbidden", "{\"error\":\"use the local servo page\"}");
        }
        if (req->content_len <= 0 || req->content_len > 512) {
            return Reply(req, "400 Bad Request", "{\"error\":\"invalid request size\"}");
        }
        char body[513]{};
        int offset = 0;
        while (offset < req->content_len) {
            const int count = httpd_req_recv(req, body + offset, req->content_len - offset);
            if (count <= 0) {
                return Reply(req, "400 Bad Request", "{\"error\":\"incomplete request\"}");
            }
            offset += count;
        }
        cJSON* root = cJSON_ParseWithOpts(body, nullptr, true);
        const char* action =
            root ? cJSON_GetStringValue(cJSON_GetObjectItem(root, "action")) : nullptr;
        if (!cJSON_IsObject(root) || !action) {
            cJSON_Delete(root);
            return Reply(req, "400 Bad Request", "{\"error\":\"invalid JSON action\"}");
        }
        if (strcmp(action, "stop") == 0) {
            self->Stop();
            cJSON_Delete(root);
            return Reply(req, "202 Accepted", "{\"message\":\"stop requested\"}");
        }
        if (self->upgrading_ && self->upgrading_->load()) {
            cJSON_Delete(root);
            return Reply(req, "409 Conflict", "{\"error\":\"固件升级中，舵机已停用\"}");
        }
        self->controller_.SetInhibited(false);
        if (strcmp(action, "connect") == 0) {
            const bool connected = self->controller_.Initialize();
            cJSON_Delete(root);
            return connected ? Reply(req, "200 OK", "{\"message\":\"connected without movement\"}")
                             : Reply(req, "503 Service Unavailable",
                                     "{\"error\":\"舵机板仍未连接，请检查供电、共地和SDA/SCL\"}");
        }
        int index;
        bool accepted = false;
        bool valid = Integer(root, "index", 0, 8, index);
        const auto state = self->controller_.GetSnapshot();
        if (strcmp(action, "group_reference") == 0 || strcmp(action, "group_move") == 0) {
            const bool reference = strcmp(action, "group_reference") == 0;
            cJSON* items = cJSON_GetObjectItem(root, "targets");
            valid = cJSON_IsArray(items) && cJSON_GetArraySize(items) > 0 &&
                    cJSON_GetArraySize(items) <= 9 &&
                    (!reference || cJSON_IsTrue(cJSON_GetObjectItem(root, "confirm")));
            std::array<int, 9> targets;
            targets.fill(-1);
            if (valid) {
                cJSON* item;
                cJSON_ArrayForEach (item, items) {
                    int channel, angle;
                    if (!Integer(item, "index", 0, 8, channel) || targets[channel] != -1 ||
                        (!reference && !Integer(item, "angle", 0, 180, angle))) {
                        valid = false;
                        break;
                    }
                    targets[channel] = reference ? state.channels[channel].config.neutral : angle;
                }
            }
            if (valid)
                accepted = self->controller_.RequestGroup(targets, reference);
        } else if (valid && strcmp(action, "reference") == 0) {
            valid = cJSON_IsTrue(cJSON_GetObjectItem(root, "confirm"));
            if (valid) {
                accepted =
                    self->controller_.RequestReference(index, state.channels[index].config.neutral);
            }
        } else if (valid && strcmp(action, "move") == 0) {
            int angle;
            valid = Integer(root, "angle", 0, 180, angle);
            if (valid) {
                accepted = self->controller_.RequestMove(index, angle,
                                                         state.channels[index].config.step_ms);
            }
        } else if (valid && strcmp(action, "save") == 0) {
            int minimum, maximum, neutral, step;
            const char* name = cJSON_GetStringValue(cJSON_GetObjectItem(root, "name"));
            valid = Integer(root, "minimum", 0, 180, minimum) &&
                    Integer(root, "maximum", 0, 180, maximum) &&
                    Integer(root, "neutral", 0, 180, neutral) &&
                    Integer(root, "step_ms", 100, 1000, step) && minimum <= neutral &&
                    neutral <= maximum && name && strlen(name) < 32;
            if (valid) {
                for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p;
                     ++p) {
                    valid &= *p >= 32 && *p != 127;
                }
            }
            if (valid) {
                WaliServoChannelConfig config{};
                config.channel = kWaliServoChannels[index].channel;
                snprintf(config.name, sizeof(config.name), "%s", name);
                config.minimum = minimum;
                config.maximum = maximum;
                config.neutral = neutral;
                config.step_ms = step;
                config.calibrated = true;
                accepted = self->controller_.RequestConfigure(index, config);
            }
        } else {
            valid = false;
        }
        cJSON_Delete(root);
        if (!valid) {
            return Reply(req, "400 Bad Request",
                         "{\"error\":\"参数无效，请检查角度、范围和名称（最多31字节）\"}");
        }
        if (!accepted) {
            return Reply(req, "409 Conflict",
                         "{\"error\":"
                         "\"无法执行：检查连接、忙状态、保存范围及初始定位；每路缓动最多10秒\"}");
        }
        return Reply(req, "202 Accepted", "{\"message\":\"queued; poll status for result\"}");
    }
};

#endif  // WALI_MAIN_V1_SERVO_WEB_H_
