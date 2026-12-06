#pragma once
// Shared ESP-IDF client. Credentials are a single atomic NVS blob, never literals.
#include <esp_app_desc.h>
#include <esp_app_format.h>
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <cJSON.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <psa/crypto.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <ctime>
#include <functional>
#include <string>

namespace wali_cloud {
inline std::atomic<bool> subboard_upgrading{false};
struct Config {
    char id[65]{};
    char token[96]{};
};
inline const char* Url() { return "https://api.hdlbot.cn"; }
inline std::string String(cJSON* o, const char* key) {
    const char* s = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, key));
    return s ? s : "";
}
inline bool SaveConfig(const char* id, const char* token) {
    if (!id || !token || strlen(id) < 1 || strlen(id) > 64 || strlen(token) < 32 ||
        strlen(token) > 95)
        return false;
    for (const char* p = id; *p; ++p)
        if (!(isalnum(static_cast<unsigned char>(*p)) || *p == '_' || *p == '-'))
            return false;
    for (const char* p = token; *p; ++p)
        if (!(isalnum(static_cast<unsigned char>(*p)) || *p == '_' || *p == '-'))
            return false;
    Config cfg{};
    strcpy(cfg.id, id);
    strcpy(cfg.token, token);
    nvs_handle_t n{};
    if (nvs_open("wali_cloud", NVS_READWRITE, &n) != ESP_OK)
        return false;
    bool ok = nvs_set_blob(n, "config", &cfg, sizeof(cfg)) == ESP_OK && nvs_commit(n) == ESP_OK;
    nvs_close(n);
    return ok;
}
inline bool LoadConfig(Config& cfg) {
    nvs_handle_t n{};
    size_t size = sizeof(cfg);
    if (nvs_open("wali_cloud", NVS_READONLY, &n) != ESP_OK)
        return false;
    bool ok = nvs_get_blob(n, "config", &cfg, &size) == ESP_OK && size == sizeof(cfg);
    nvs_close(n);
    return ok && cfg.id[64] == 0 && cfg.token[95] == 0 && cfg.id[0] && cfg.token[0];
}
inline std::string Hex(const uint8_t* bytes, size_t n) {
    static const char* chars = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; ++i) {
        out[2 * i] = chars[bytes[i] >> 4];
        out[2 * i + 1] = chars[bytes[i] & 15];
    }
    return out;
}
struct Record {
    char task[33]{};
    char elf[65]{};
    char version[33]{};
    char phase[20]{};
    char error[80]{};
};
class Client {
public:
    using Phase = std::function<void(const char*, int, const char*)>;
    void Start(const char* board, const char* type, const char* project, std::atomic<bool>* lock,
               std::function<bool()> ready, std::function<bool()> begin, std::function<void()> end,
               Phase phase) {
        board_ = board;
        type_ = type;
        project_ = project;
        lock_ = lock;
        ready_ = ready;
        begin_ = begin;
        end_ = end;
        phase_ = phase;
        // Used by both server validation and device verification of the target image.
        marker_ = std::string("WALI_CLOUD_OTA_V1|") + board + "|1|";
        if (!started_ && xTaskCreate(Run, "wali_cloud", 12288, this, 3, nullptr) == pdPASS)
            started_ = true;
    }

private:
    bool started_ = false, registered_ = false;
    Config cfg_{};
    Record record_{};
    const char *board_ = nullptr, *type_ = nullptr, *project_ = nullptr;
    std::string marker_;
    std::atomic<bool>* lock_ = nullptr;
    std::function<bool()> ready_, begin_;
    std::function<void()> end_;
    Phase phase_;
    int64_t last_progress_ = 0;
    static void Run(void* ctx) { static_cast<Client*>(ctx)->Loop(); }
    std::string Path(const char* suffix) {
        return std::string("/api/v1/devices/") + cfg_.id + suffix;
    }
    esp_http_client_handle_t Http(const std::string& path, const char* body = nullptr) {
        std::string url = std::string(Url()) + path;
        esp_http_client_config_t config{};
        config.url = url.c_str();
        config.timeout_ms = 10000;
        config.crt_bundle_attach = esp_crt_bundle_attach;
        config.disable_auto_redirect = true;
        config.buffer_size = 2048;
        auto http = esp_http_client_init(&config);
        if (!http)
            return nullptr;
        std::string auth = std::string("Bearer ") + cfg_.token;
        esp_http_client_set_header(http, "Authorization", auth.c_str());
        if (body) {
            esp_http_client_set_method(http, HTTP_METHOD_POST);
            esp_http_client_set_header(http, "Content-Type", "application/json");
            esp_http_client_set_post_field(http, body, strlen(body));
        }
        return http;
    }
    bool Request(const std::string& path, cJSON* body, cJSON** response = nullptr) {
        char* encoded = body ? cJSON_PrintUnformatted(body) : nullptr;
        auto http = Http(path, encoded);
        bool ok = false;
        std::string data;
        if (http && esp_http_client_open(http, encoded ? strlen(encoded) : 0) == ESP_OK) {
            bool wrote = !encoded || esp_http_client_write(http, encoded, strlen(encoded)) ==
                                         static_cast<int>(strlen(encoded));
            if (wrote && esp_http_client_fetch_headers(http) >= 0) {
                int status = esp_http_client_get_status_code(http);
                char buffer[512];
                int count = 0;
                while ((count = esp_http_client_read(http, buffer, sizeof(buffer))) > 0 &&
                       data.size() + count <= 8192)
                    data.append(buffer, count);
                ok = count == 0 && status >= 200 && status < 300;
                if (ok && response) {
                    *response = cJSON_Parse(data.c_str());
                    ok = *response != nullptr;
                }
            }
        }
        if (http)
            esp_http_client_cleanup(http);
        if (encoded)
            cJSON_free(encoded);
        return ok;
    }
    bool Persist() {
        nvs_handle_t n{};
        if (nvs_open("wali_cloud", NVS_READWRITE, &n) != ESP_OK)
            return false;
        bool ok = nvs_set_blob(n, "pending", &record_, sizeof(record_)) == ESP_OK &&
                  nvs_commit(n) == ESP_OK;
        nvs_close(n);
        return ok;
    }
    void LoadRecord() {
        nvs_handle_t n{};
        size_t size = sizeof(record_);
        if (nvs_open("wali_cloud", NVS_READONLY, &n) == ESP_OK) {
            if (nvs_get_blob(n, "pending", &record_, &size) != ESP_OK || size != sizeof(record_))
                record_ = {};
            nvs_close(n);
        }
        record_.task[32] = 0;
        record_.elf[64] = 0;
        record_.version[32] = 0;
        record_.phase[19] = 0;
        record_.error[79] = 0;
    }
    void Clear() {
        nvs_handle_t n{};
        bool ok = false;
        if (nvs_open("wali_cloud", NVS_READWRITE, &n) == ESP_OK) {
            esp_err_t err = nvs_erase_key(n, "pending");
            ok = (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND) && nvs_commit(n) == ESP_OK;
            nvs_close(n);
        }
        if (ok)
            record_ = {};
    }
    bool Report(const char* phase, int percent, const char* error = "") {
        if (phase_)
            phase_(phase, percent, error);
        cJSON* body = cJSON_CreateObject();
        cJSON_AddStringToObject(body, "phase", phase);
        cJSON_AddNumberToObject(body, "percent", percent);
        cJSON_AddStringToObject(body, "error", error);
        if (strcmp(phase, "success") == 0) {
            auto* app = esp_app_get_description();
            cJSON_AddStringToObject(body, "elf_sha", Hex(app->app_elf_sha256, 32).c_str());
            cJSON_AddStringToObject(body, "firmware_version", app->version);
        }
        bool ok =
            Request(Path((std::string("/ota/tasks/") + record_.task + "/status").c_str()), body);
        cJSON_Delete(body);
        return ok;
    }
    void Fail(const char* error) {
        strcpy(record_.phase, "failed");
        snprintf(record_.error, sizeof(record_.error), "%s", error);
        Persist();
        if (Report("failed", 0, error))
            Clear();
    }
    void Recover() {
        if (!record_.task[0])
            return;
        cJSON* status = nullptr;
        if (Request(Path((std::string("/ota/tasks/") + record_.task).c_str()), nullptr, &status)) {
            std::string current = String(status, "phase");
            cJSON_Delete(status);
            if (current == "cancelled" || current == "expired" || current == "failed" ||
                current == "success") {
                Clear();
                return;
            }
        }
        if (strcmp(record_.phase, "failed") == 0) {
            if (Report("failed", 0, record_.error))
                Clear();
            return;
        }
        auto* app = esp_app_get_description();
        esp_ota_img_states_t state{};
        if (strcmp(record_.phase, "rebooting") != 0 ||
            Hex(app->app_elf_sha256, 32) != record_.elf ||
            strcmp(app->version, record_.version) != 0) {
            Fail("interrupted_or_rollback");
            return;
        }
        if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) != ESP_OK ||
            state != ESP_OTA_IMG_VALID) {
            Report("boot_check", 100);
            return;
        }
        if (Report("success", 100))
            Clear();
    }
    bool Download(cJSON* task) {
        const auto* target = esp_ota_get_next_update_partition(nullptr);
        auto* size_item = cJSON_GetObjectItemCaseSensitive(task, "size");
        int size = cJSON_IsNumber(size_item) ? size_item->valueint : 0;
        std::string sha = String(task, "sha256"), elf = String(task, "elf_sha"),
                    url = String(task, "download_url");
        if (!target || size < 1024 || static_cast<size_t>(size) > target->size ||
            sha.size() != 64 || elf.size() != 64 || String(task, "board") != board_ ||
            String(task, "project_name") != project_ || String(task, "chip") != "esp32s3" ||
            url != std::string(Url()) + "/api/v1/ota/firmwares/" + String(task, "release_id") +
                       "/download")
            return false;
        auto* protocol = cJSON_GetObjectItemCaseSensitive(task, "protocol");
        auto* schema = cJSON_GetObjectItemCaseSensitive(task, "config_schema");
        if (!cJSON_IsNumber(protocol) || protocol->valuedouble != 1 || !cJSON_IsNumber(schema) ||
            schema->valuedouble != 1)
            return false;
        auto http = Http(url.substr(strlen(Url())));
        if (!http)
            return false;
        esp_ota_handle_t ota = 0;
        bool opened = false, ok = false;
        int total = 0;
        std::string overlap;
        bool marker_found = false;
        psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
        bool hash_ready = psa_hash_setup(&hash, PSA_ALG_SHA_256) == PSA_SUCCESS;
        uint8_t buffer[4096], result[32];
        if (hash_ready && esp_http_client_open(http, 0) == ESP_OK &&
            esp_http_client_fetch_headers(http) == size &&
            esp_http_client_get_status_code(http) == 200 &&
            esp_ota_begin(target, size, &ota) == ESP_OK) {
            opened = true;
            ok = true;
            while (total < size) {
                int count = esp_http_client_read(http, reinterpret_cast<char*>(buffer),
                                                 std::min<int>(sizeof(buffer), size - total));
                if (count <= 0 || psa_hash_update(&hash, buffer, count) != PSA_SUCCESS ||
                    esp_ota_write(ota, buffer, count) != ESP_OK) {
                    ok = false;
                    break;
                }
                overlap.append(reinterpret_cast<char*>(buffer), count);
                if (overlap.find(marker_) != std::string::npos)
                    marker_found = true;
                if (overlap.size() > marker_.size())
                    overlap.erase(0, overlap.size() - marker_.size());
                total += count;
                int percent = static_cast<int>(static_cast<int64_t>(total) * 100 / size);
                if (phase_)
                    phase_("downloading", percent, "");
                if (esp_timer_get_time() - last_progress_ >= 2000000) {
                    last_progress_ = esp_timer_get_time();
                    Report("downloading", percent);
                }
            }
            size_t hash_size = 0;
            ok = ok && psa_hash_finish(&hash, result, sizeof(result), &hash_size) == PSA_SUCCESS &&
                 hash_size == 32;
            esp_app_desc_t app{};
            ok = ok && total == size && marker_found && Hex(result, 32) == sha &&
                 esp_ota_get_partition_description(target, &app) == ESP_OK &&
                 strncmp(app.project_name, project_, sizeof(app.project_name)) == 0 &&
                 strncmp(app.version, record_.version, sizeof(app.version)) == 0 &&
                 Hex(app.app_elf_sha256, 32) == elf;
            if (ok)
                ok = Report("validating", 100);
            if (ok) {
                esp_err_t err = esp_ota_end(ota);
                opened = false;
                ok = err == ESP_OK;
            }
            if (ok) {
                strcpy(record_.phase, "rebooting");
                ok = Persist() && Report("rebooting", 100);
            }
            if (ok)
                ok = esp_ota_set_boot_partition(target) == ESP_OK;
            if (ok && phase_)
                phase_("rebooting", 100, "");
        }
        if (opened)
            esp_ota_abort(ota);
        psa_hash_abort(&hash);
        esp_http_client_cleanup(http);
        return ok;
    }
    void Process(cJSON* task) {
        std::string id = String(task, "task_id"), elf = String(task, "elf_sha"),
                    version = String(task, "version");
        if (id.size() != 32 || elf.size() != 64 || version.size() > 32 ||
            String(task, "phase") != "waiting_idle")
            return;
        record_ = {};
        strcpy(record_.task, id.c_str());
        strcpy(record_.elf, elf.c_str());
        strcpy(record_.version, version.c_str());
        strcpy(record_.phase, "waiting_idle");
        if (!Persist()) {
            record_ = {};
            return;
        }
        auto deadline = cJSON_GetObjectItemCaseSensitive(task, "deadline");
        int64_t stop = esp_timer_get_time() + 300000000;
        int64_t last_heartbeat = 0;
        while (esp_timer_get_time() < stop &&
               (!cJSON_IsNumber(deadline) || time(nullptr) < deadline->valuedouble)) {
            cJSON* current = nullptr;
            if (!Request(Path("/ota/task"), nullptr, &current)) {
                vTaskDelay(pdMS_TO_TICKS(10000));
                continue;
            }
            auto* offered = cJSON_GetObjectItemCaseSensitive(current, "task");
            bool valid =
                String(offered, "task_id") == id && String(offered, "phase") == "waiting_idle";
            cJSON_Delete(current);
            if (!valid) {
                Clear();
                return;
            }
            if (esp_timer_get_time() - last_heartbeat >= 30000000) {
                last_heartbeat = esp_timer_get_time();
                cJSON* hb = cJSON_CreateObject();
                Request(Path("/heartbeat"), hb);
                cJSON_Delete(hb);
            }
            if (ready_()) {
                bool expected = false;
                if (lock_->compare_exchange_strong(expected, true)) {
                    if (!begin_()) {
                        lock_->store(false);
                        Fail("cannot_stop_actuators");
                        end_();
                        return;
                    }
                    strcpy(record_.phase, "downloading");
                    if (!Persist() || !Report("downloading", 0)) {
                        Fail("start_report_failed");
                        end_();
                        lock_->store(false);
                        return;
                    }
                    if (Download(task)) {
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        esp_restart();
                    }
                    Fail("download_or_validation_failed");
                    end_();
                    lock_->store(false);
                    return;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        Fail("idle_timeout");
    }
    void Loop() {
        LoadRecord();
        int count = 0;
        for (;;) {
            Config next{};
            if (!LoadConfig(next) || !esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
                vTaskDelay(pdMS_TO_TICKS(10000));
                continue;
            }
            if (!esp_sntp_enabled()) {
                esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
                esp_sntp_setservername(0, "ntp.aliyun.com");
                esp_sntp_init();
            }
            if (time(nullptr) < 1700000000) {
                vTaskDelay(pdMS_TO_TICKS(10000));
                continue;
            }
            if (strcmp(cfg_.id, next.id) || strcmp(cfg_.token, next.token)) {
                cfg_ = next;
                registered_ = false;
            }
            auto* app = esp_app_get_description();
            if (!registered_) {
                cJSON* body = cJSON_CreateObject();
                cJSON_AddStringToObject(body, "device_id", cfg_.id);
                cJSON_AddStringToObject(body, "device_type", type_);
                cJSON_AddStringToObject(body, "board", board_);
                cJSON_AddStringToObject(body, "firmware_version", app->version);
                cJSON_AddStringToObject(body, "elf_sha", Hex(app->app_elf_sha256, 32).c_str());
                cJSON_AddNumberToObject(body, "protocol", 1);
                cJSON_AddNumberToObject(body, "config_schema", 1);
                registered_ = Request("/api/v1/devices/register", body);
                cJSON_Delete(body);
            }
            if (registered_) {
                if (count++ % 3 == 0) {
                    cJSON* body = cJSON_CreateObject();
                    cJSON_AddStringToObject(body, "firmware_version", app->version);
                    cJSON_AddStringToObject(body, "elf_sha", Hex(app->app_elf_sha256, 32).c_str());
                    esp_netif_ip_info_t ip{};
                    auto netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
                    char address[20]{};
                    if (netif && esp_netif_get_ip_info(netif, &ip) == ESP_OK) {
                        snprintf(address, sizeof(address), IPSTR, IP2STR(&ip.ip));
                        cJSON_AddStringToObject(body, "ip_address", address);
                    }
                    Request(Path("/heartbeat"), body);
                    cJSON_Delete(body);
                }
                if (record_.task[0])
                    Recover();
                else {
                    cJSON* response = nullptr;
                    if (Request(Path("/ota/task"), nullptr, &response)) {
                        auto* task = cJSON_GetObjectItemCaseSensitive(response, "task");
                        if (cJSON_IsObject(task))
                            Process(task);
                    }
                    cJSON_Delete(response);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(10000));
        }
    }
};
}  // namespace wali_cloud
