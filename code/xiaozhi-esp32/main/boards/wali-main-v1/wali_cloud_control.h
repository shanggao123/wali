#pragma once
#include <network_interface.h>
#include <sys/time.h>
#include <wifi_manager.h>
#include <memory>
#include <mutex>
#include "../../../../wali_cloud_client.h"
#include "wali_motor_web.h"
#include "wali_servo_web.h"
#include "wali_subboard_link.h"

// Independent control and telemetry tasks; neither blocks XiaoZhi's audio/main loop.
// The network callback only copies into a bounded queue. The existing servo task
// owns all I2C output and independently enforces the cloud heartbeat deadline.
class WaliCloudControl {
public:
    void Start(NetworkInterface* network, WaliServoWeb* servo, WaliMotorWeb* motor,
               WaliSubboardLink* subboard, std::function<bool()> upgrading) {
        network_ = network;
        servo_ = &servo->Controller();
        motor_ = motor;
        subboard_ = subboard;
        upgrading_ = std::move(upgrading);
        frames_ = xQueueCreate(4, sizeof(char*));
        if (!frames_)
            return;
        if (xTaskCreate(RunEntry, "wali_control", 16384, this, 3, nullptr) != pdPASS ||
            xTaskCreate(TelemetryEntry, "wali_telemetry", 12288, this, 2, nullptr) != pdPASS)
            ESP_LOGE("WaliControl", "Cannot create control tasks");
    }
    void Disconnect() {
        online_.store(false);
        if (servo_)
            servo_->CancelCloud();
        if (motor_)
            motor_->Stop();
    }
    void AddStatus(cJSON* root) {
        cJSON* cloud = cJSON_AddObjectToObject(root, "cloud_control");
        cJSON_AddBoolToObject(cloud, "connected", online_.load());
        cJSON_AddBoolToObject(cloud, "telemetry_ready", telemetry_ready_.load());
        cJSON_AddBoolToObject(cloud, "configured", configured_.load());
        cJSON_AddStringToObject(cloud, "protocol", "wali-control-v1");
    }

private:
    NetworkInterface* network_ = nullptr;
    WaliServoController* servo_ = nullptr;
    WaliMotorWeb* motor_ = nullptr;
    WaliSubboardLink* subboard_ = nullptr;
    std::function<bool()> upgrading_;
    QueueHandle_t frames_ = nullptr;
    std::unique_ptr<WebSocket> socket_;
    std::atomic<bool> online_{false}, telemetry_ready_{false}, dirty_{false}, configured_{false};
    std::mutex session_mutex_;
    std::string session_;
    wali_cloud::Config config_{};
    struct History {
        std::string id, state, error;
        uint64_t digest = 0;
    };
    std::array<History, 32> history_{};
    size_t next_history_ = 0;
    History* active_ = nullptr;
    History* stop_ = nullptr;
    bool stop_wheels_only_ = false;
    bool sent_running_ = false;
    int64_t last_seen_ = 0, stop_deadline_ = 0;

    static void RunEntry(void* context) { static_cast<WaliCloudControl*>(context)->Run(); }
    static void TelemetryEntry(void* context) {
        static_cast<WaliCloudControl*>(context)->TelemetryLoop();
    }
    std::string Session() {
        std::lock_guard<std::mutex> lock(session_mutex_);
        return session_;
    }
    static uint64_t Digest(const char* raw) {
        uint64_t hash = 14695981039346656037ULL;
        for (auto* p = reinterpret_cast<const unsigned char*>(raw); *p; ++p) {
            hash ^= *p;
            hash *= 1099511628211ULL;
        }
        return hash;
    }
    static bool Identifier(const std::string& value) {
        if (value.empty() || value.size() > 64)
            return false;
        for (unsigned char c : value)
            if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') &&
                c != '-' && c != '_')
                return false;
        return true;
    }
    static double Timestamp(const std::string& value) {
        // Server emits UTC RFC3339; never use local timezone for expiry checks.
        if (value.size() < 20 || value[4] != '-' || value[7] != '-' || value[10] != 'T' ||
            value[13] != ':' || value[16] != ':')
            return 0;
        for (size_t i = 0; i < 19; ++i)
            if (i != 4 && i != 7 && i != 10 && i != 13 && i != 16 &&
                (value[i] < '0' || value[i] > '9'))
                return 0;
        int y, m, d, h, minute, second;
        if (sscanf(value.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &m, &d, &h, &minute, &second) !=
                6 ||
            y < 2020 || y > 2100 || m < 1 || m > 12 || d < 1 || h > 23 || minute > 59 ||
            second > 59)
            return 0;
        auto leap = [](int year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); };
        const int months[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        if (d > months[m - 1] + (m == 2 && leap(y)))
            return 0;
        int days = 0;
        for (int year = 1970; year < y; ++year)
            days += 365 + leap(year);
        for (int month = 1; month < m; ++month)
            days += months[month - 1] + (month == 2 && leap(y));
        size_t pos = 19;
        double fraction = 0, scale = .1;
        if (value[pos] == '.') {
            ++pos;
            if (pos == value.size() || value[pos] < '0' || value[pos] > '9')
                return 0;
            while (pos < value.size() && value[pos] >= '0' && value[pos] <= '9') {
                fraction += (value[pos++] - '0') * scale;
                scale *= .1;
            }
        }
        if (value.substr(pos) != "+00:00" && value.substr(pos) != "Z")
            return 0;
        return (double(days + d - 1) * 86400) + h * 3600 + minute * 60 + second + fraction;
    }
    bool Send(cJSON* message) {
        char* raw = cJSON_PrintUnformatted(message);
        const bool ok = raw && socket_ && socket_->Send(std::string(raw));
        cJSON_free(raw);
        if (!ok)
            Disconnect();
        return ok;
    }
    void Ack(History& record, const char* state, const char* error = "") {
        record.state = state;
        record.error = error;
        cJSON* message = cJSON_CreateObject();
        cJSON_AddNumberToObject(message, "schema_version", 1);
        cJSON_AddStringToObject(message, "command_id", record.id.c_str());
        cJSON_AddStringToObject(message, "session_id", Session().c_str());
        cJSON_AddStringToObject(message, "state", state);
        cJSON_AddStringToObject(message, "error", error);
        Send(message);
        cJSON_Delete(message);
        dirty_.store(true);
    }
    void Receive(const char* data, size_t length, bool binary) {
        if (binary || !length || length > 24576 || memchr(data, '\0', length)) {
            Disconnect();
            return;
        }
        char* copy = static_cast<char*>(malloc(length + 1));
        if (!copy) {
            Disconnect();
            return;
        }
        memcpy(copy, data, length);
        copy[length] = 0;
        if (xQueueSend(frames_, &copy, 0) != pdTRUE) {
            free(copy);
            Disconnect();
        }
    }
    std::array<WaliServoChannelConfig, 9> Channels() {
        const auto state = servo_->GetSnapshot();
        std::array<WaliServoChannelConfig, 9> channels;
        for (size_t i = 0; i < channels.size(); ++i)
            channels[i] = state.channels[i].config;
        return channels;
    }
    void Process(const char* raw) {
        cJSON* root = cJSON_ParseWithOpts(raw, nullptr, true);
        if (!cJSON_IsObject(root)) {
            cJSON_Delete(root);
            Disconnect();
            return;
        }
        const auto type = wali_cloud::String(root, "type");
        const auto session = wali_cloud::String(root, "session_id");
        if (type == "control.hello") {
            int schema;
            if (!Session().empty() || !Identifier(session) ||
                !WaliInteger(root, "schema_version", 1, 1, schema)) {
                Disconnect();
            } else {
                std::lock_guard<std::mutex> lock(session_mutex_);
                session_ = session;
                servo_->CloudHeartbeat();
                last_seen_ = esp_timer_get_time();
                dirty_.store(true);
            }
        } else if (type == "protocol.error") {
            Disconnect();
        } else if (session == Session() && !session.empty() && type == "pong") {
            last_seen_ = esp_timer_get_time();
            servo_->CloudHeartbeat();
        } else if (type == "ack.received") {
            // ACKs are serialized on one reliable TCP stream; never enqueue again.
        } else {
            Command(root, raw);
        }
        cJSON_Delete(root);
    }
    void Command(cJSON* root, const char* raw) {
        int schema;
        const auto id = wali_cloud::String(root, "command_id");
        if (!Identifier(id) || !WaliInteger(root, "schema_version", 1, 1, schema) ||
            wali_cloud::String(root, "device_id") != config_.id || Session().empty() ||
            wali_cloud::String(root, "session_id") != Session() ||
            !Identifier(wali_cloud::String(root, "robot_id"))) {
            Disconnect();
            return;
        }
        const uint64_t digest = Digest(raw);
        for (auto& record : history_) {
            if (record.id != id)
                continue;
            if (record.digest != digest) {
                Disconnect();
                return;
            }
            Ack(record, record.state.c_str(), record.error.c_str());
            return;
        }
        auto& record = history_[next_history_++ % history_.size()];
        if (&record == active_ || &record == stop_) {
            Disconnect();
            return;
        }
        record = {id, "", "", digest};
        timeval now{};
        gettimeofday(&now, nullptr);
        const double stamp = double(now.tv_sec) + now.tv_usec / 1000000.0;
        const double created = Timestamp(wali_cloud::String(root, "created_at"));
        const double expires = Timestamp(wali_cloud::String(root, "expires_at"));
        if (!created || expires <= created || expires - created > 3.01 || stamp > expires ||
            stamp < created - 1) {
            Ack(record, "rejected", "expired_or_clock_not_synchronized");
            return;
        }
        const auto type = wali_cloud::String(root, "type");
        auto* payload = cJSON_GetObjectItemCaseSensitive(root, "payload");
        if (type == "control.stop") {
            const auto behavior = wali_cloud::String(payload, "behavior");
            if (stop_ || (behavior != "disable_pwm" && behavior != "wheels_zero")) {
                Ack(record, "rejected", "stop_pending_or_behavior_not_supported");
                return;
            }
            stop_ = &record;
            stop_wheels_only_ = behavior == "wheels_zero";
            stop_deadline_ = esp_timer_get_time() + 1500000;
            motor_->Stop();
            if (!stop_wheels_only_)
                servo_->RequestStop();
            Ack(record, "accepted");
            Ack(record, "running");
            return;
        }
        if (type != "action.execute" || active_ || stop_ || !telemetry_ready_.load() ||
            upgrading_()) {
            Ack(record, "rejected", "unsupported_command_or_device_busy");
            return;
        }
        WaliActionPlan plan;
        if (!WaliParsePlan(payload, Channels(), plan)) {
            Ack(record, "rejected", "plan_or_calibration_invalid");
            return;
        }
        if (!motor_->AcquireCloud()) {
            Ack(record, "rejected", "motor_local_control_or_fault");
            return;
        }
        if (upgrading_() || !servo_->RequestCloudPlan(plan)) {
            motor_->ReleaseCloud();
            Ack(record, "rejected", "servo_busy_unreferenced_or_fault");
            return;
        }
        active_ = &record;
        sent_running_ = false;
        Ack(record, "accepted");
    }
    void Poll() {
        if (active_) {
            const auto state = servo_->GetSnapshot();
            const auto value = state.cloud_state;
            if (value != WaliServoController::CloudState::Queued) {
                if (!sent_running_) {
                    Ack(*active_, "running");
                    sent_running_ = true;
                }
                if (value == WaliServoController::CloudState::Completed ||
                    value == WaliServoController::CloudState::Cancelled ||
                    value == WaliServoController::CloudState::Failed) {
                    Ack(*active_,
                        value == WaliServoController::CloudState::Completed   ? "completed"
                        : value == WaliServoController::CloudState::Cancelled ? "cancelled"
                                                                              : "failed",
                        value == WaliServoController::CloudState::Completed
                            ? ""
                            : "local_stop_disconnect_deadline_or_driver_fault");
                    active_ = nullptr;
                    motor_->ReleaseCloud();
                }
            }
        }
        if (stop_) {
            const auto motor = motor_->GetSnapshot();
            const auto servo = servo_->GetSnapshot();
            bool outputs = false;
            for (const auto& channel : servo.channels)
                outputs |= channel.active;
            if (!motor.busy && !motor.fault &&
                (stop_wheels_only_ || (!servo.busy && !outputs && !servo.fault))) {
                Ack(*stop_, "completed");
                stop_ = nullptr;
            } else if (esp_timer_get_time() >= stop_deadline_) {
                Ack(*stop_, "failed", "cannot_confirm_stopped_outputs");
                stop_ = nullptr;
            }
        }
    }
    void Run() {
        for (;;) {
            wali_cloud::Config next{};
            if (!wali_cloud::LoadConfig(next) || !WifiManager::GetInstance().IsConnected() ||
                time(nullptr) < 1700000000) {
                configured_.store(wali_cloud::LoadConfig(next));
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }
            configured_.store(true);
            {
                std::lock_guard<std::mutex> lock(session_mutex_);
                config_ = next;
                session_.clear();
            }
            history_ = {};
            next_history_ = 0;
            active_ = stop_ = nullptr;
            telemetry_ready_.store(false);
            socket_ = network_->CreateWebSocket(3);
            if (socket_) {
                socket_->SetReceiveBufferSize(2048);
                socket_->SetHeader("Authorization", (std::string("Bearer ") + next.token).c_str());
                socket_->OnData([this](const char* data, size_t size, bool binary) {
                    Receive(data, size, binary);
                });
                socket_->OnDisconnected([this]() { Disconnect(); });
                online_.store(true);
                const auto url =
                    std::string("wss://api.hdlbot.cn/api/v1/devices/") + next.id + "/control";
                if (socket_->Connect(url.c_str())) {
                    int64_t ping = 0, config_check = 0;
                    last_seen_ = esp_timer_get_time();
                    while (online_.load() && socket_->IsConnected() &&
                           esp_timer_get_time() - last_seen_ < 6000000) {
                        char* frame = nullptr;
                        if (xQueueReceive(frames_, &frame, pdMS_TO_TICKS(20)) == pdTRUE) {
                            Process(frame);
                            free(frame);
                        }
                        if (!Session().empty() && esp_timer_get_time() - ping >= 1000000) {
                            cJSON* message = cJSON_CreateObject();
                            cJSON_AddStringToObject(message, "type", "ping");
                            cJSON_AddStringToObject(message, "session_id", Session().c_str());
                            Send(message);
                            cJSON_Delete(message);
                            ping = esp_timer_get_time();
                        }
                        Poll();
                        if (esp_timer_get_time() - config_check >= 5000000) {
                            wali_cloud::Config current{};
                            if (!wali_cloud::LoadConfig(current) || strcmp(current.id, next.id) ||
                                strcmp(current.token, next.token))
                                break;
                            config_check = esp_timer_get_time();
                        }
                        if (!WifiManager::GetInstance().IsConnected())
                            break;
                    }
                }
            }
            Disconnect();
            socket_.reset();
            telemetry_ready_.store(false);
            // Wait for the existing actuator task to discard the previous plan.
            while (servo_->CloudActive())
                vTaskDelay(pdMS_TO_TICKS(20));
            motor_->ReleaseCloud();
            char* frame = nullptr;
            while (xQueueReceive(frames_, &frame, 0) == pdTRUE)
                free(frame);
            {
                std::lock_guard<std::mutex> lock(session_mutex_);
                session_.clear();
            }
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
    bool Telemetry(const std::string& session, const wali_cloud::Config& config) {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddNumberToObject(root, "schema_version", 1);
        cJSON_AddStringToObject(root, "control_session_id", session.c_str());
        auto* caps = cJSON_AddObjectToObject(root, "capabilities");
        cJSON_AddNumberToObject(caps, "control_schema", 1);
        cJSON_AddBoolToObject(caps, "servo_action", true);
        cJSON_AddBoolToObject(caps, "motor_timed", false);
        cJSON_AddBoolToObject(root, "wifi_connected", WifiManager::GetInstance().IsConnected());
        const auto state = servo_->GetSnapshot();
        const auto motor = motor_->GetSnapshot();
        const char* source = upgrading_() || state.inhibited || motor.inhibited ? "ota"
                             : state.fault || !state.ready || motor.fault       ? "fault"
                             : servo_->CloudActive()                            ? "cloud"
                             : state.busy || motor.busy                         ? "local"
                                                                                : "idle";
        cJSON_AddStringToObject(root, "control_source", source);
        const auto channels = Channels();
        cJSON* calibration = cJSON_CreateObject();
        cJSON_AddStringToObject(calibration, "version",
                                WaliCalibrationVersion(WaliCalibrationHash(channels)).c_str());
        auto* list = cJSON_AddArrayToObject(calibration, "channels");
        for (const auto& c : channels) {
            if (!c.calibrated)
                continue;
            auto* item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "channel", c.channel);
            cJSON_AddNumberToObject(item, "minimum", c.minimum);
            cJSON_AddNumberToObject(item, "maximum", c.maximum);
            cJSON_AddNumberToObject(item, "preset", c.neutral);
            cJSON_AddNumberToObject(item, "ms_per_degree", c.step_ms);
            cJSON_AddItemToArray(list, item);
        }
        if (cJSON_GetArraySize(list))
            cJSON_AddItemToObject(root, "calibration", calibration);
        else
            cJSON_Delete(calibration);
        auto* sub = cJSON_AddObjectToObject(root, "subboard");
        cJSON_AddBoolToObject(sub, "uart_reachable", subboard_->IsOnline());
        const auto info = subboard_->GetNetworkInfo();
        if (info.reported) {
            cJSON_AddBoolToObject(sub, "wifi_connected", info.mode != WALI_NET_OFFLINE);
            if (!info.ip.empty())
                cJSON_AddStringToObject(sub, "ip_address", info.ip.c_str());
        }
        auto* app = esp_app_get_description();
        cJSON_AddStringToObject(root, "firmware_sha",
                                wali_cloud::Hex(app->app_elf_sha256, 32).c_str());
        char* body = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (!body)
            return false;
        const auto url =
            std::string(wali_cloud::Url()) + "/api/v1/devices/" + config.id + "/telemetry";
        esp_http_client_config_t cfg{};
        cfg.url = url.c_str();
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
        cfg.disable_auto_redirect = true;
        cfg.timeout_ms = 3000;
        auto http = esp_http_client_init(&cfg);
        bool ok = false;
        if (http) {
            esp_http_client_set_method(http, HTTP_METHOD_POST);
            esp_http_client_set_header(http, "Authorization",
                                       (std::string("Bearer ") + config.token).c_str());
            esp_http_client_set_header(http, "Content-Type", "application/json");
            esp_http_client_set_post_field(http, body, strlen(body));
            ok = esp_http_client_perform(http) == ESP_OK &&
                 esp_http_client_get_status_code(http) == 200;
            esp_http_client_cleanup(http);
        }
        cJSON_free(body);
        return ok;
    }
    void TelemetryLoop() {
        int64_t last = 0;
        for (;;) {
            const bool due = dirty_.exchange(false) || esp_timer_get_time() - last >= 5000000;
            std::string session;
            wali_cloud::Config config;
            {
                std::lock_guard<std::mutex> lock(session_mutex_);
                session = session_;
                config = config_;
            }
            if (due && online_.load() && !session.empty()) {
                last = esp_timer_get_time();
                const bool ok = Telemetry(session, config);
                if (session == Session())
                    telemetry_ready_.store(ok);
            }
            vTaskDelay(pdMS_TO_TICKS(200));
        }
    }
};
