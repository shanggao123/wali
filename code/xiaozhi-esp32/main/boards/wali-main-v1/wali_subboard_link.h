#ifndef WALI_MAIN_V1_SUBBOARD_LINK_H_
#define WALI_MAIN_V1_SUBBOARD_LINK_H_

#include "../../../../wali_uart_protocol.h"
#include "application.h"
#include "config.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>

#include <driver/uart.h>
#include <esp_check.h>
#include <esp_log.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

// One task owns UART1, its parser, and all link state. MCP callbacks enqueue
// requests; optional bench button callbacks never write to the UART directly.
class WaliSubboardLink {
public:
    WaliSubboardLink() : main_session_(esp_random()) {
        uart_config_t config = {};
        config.baud_rate = 115200;
        config.data_bits = UART_DATA_8_BITS;
        config.parity = UART_PARITY_DISABLE;
        config.stop_bits = UART_STOP_BITS_1;
        config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        config.source_clk = UART_SCLK_DEFAULT;
        ESP_ERROR_CHECK(uart_driver_install(UART_NUM_1, 512, 0, 0, nullptr, 0));
        ESP_ERROR_CHECK(uart_param_config(UART_NUM_1, &config));
        ESP_ERROR_CHECK(uart_set_pin(UART_NUM_1, WALI_SUBBOARD_TX, WALI_SUBBOARD_RX,
                                     UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
        ESP_ERROR_CHECK(xTaskCreate(TaskEntry, "wali_subboard", 4096, this, 4, nullptr) == pdPASS
                            ? ESP_OK
                            : ESP_ERR_NO_MEM);
        ESP_LOGI("WaliSubboard", "Framed UART1 ready: TX=GPIO%d RX=GPIO%d", WALI_SUBBOARD_TX,
                 WALI_SUBBOARD_RX);
    }

#if WALI_ENABLE_BENCH_DIAGNOSTICS
    void RequestNextExpression() { manual_requests_.fetch_add(1, std::memory_order_relaxed); }
#endif

    // MCP callbacks run on XiaoZhi's main task. Only enqueue here; the UART
    // task owns framing, retries and ACK processing.
    bool RequestExpression(uint8_t image) {
        if (image < 7 || image > 10 || !online_status_.load(std::memory_order_relaxed)) {
            return false;
        }
        queued_expression_.store(image, std::memory_order_relaxed);
        return true;
    }

    bool IsOnline() const { return online_status_.load(std::memory_order_relaxed); }
    struct NetworkInfo {
        std::string ip;
        uint8_t mode = WALI_NET_OFFLINE;
        bool reported = false;
    };
    NetworkInfo GetNetworkInfo() const {
        std::lock_guard<std::mutex> lock(network_mutex_);
        return IsOnline() ? network_info_ : NetworkInfo{};
    }
    uint8_t DesiredExpression() const {
        return desired_eye_status_.load(std::memory_order_relaxed);
    }
    uint8_t ConfirmedExpression() const {
        return confirmed_eye_status_.load(std::memory_order_relaxed);
    }

private:
    static constexpr char kTag[] = "WaliSubboard";
    void ClearNetworkInfo() {
        std::lock_guard<std::mutex> lock(network_mutex_);
        network_info_ = {};
        last_network_reply_ms_ = 0;
    }

    static void TaskEntry(void* arg) {
        static_cast<WaliSubboardLink*>(arg)->Run();
        vTaskDelete(nullptr);
    }

    static uint8_t EyeForState(DeviceState state) {
        switch (state) {
            case kDeviceStateListening:
                return 8;
            case kDeviceStateConnecting:
                return 9;
            case kDeviceStateSpeaking:
            case kDeviceStateNotifying:
                return 10;
            default:
                return 7;
        }
    }

    void Send(uint8_t type, uint16_t seq, const uint8_t* payload, uint16_t length) {
        uint8_t bytes[WALI_FRAME_MAX_SIZE];
        const size_t size = wali_encode(bytes, sizeof(bytes), type, seq, payload, length);
        if (size == 0 || uart_write_bytes(UART_NUM_1, bytes, size) != static_cast<int>(size)) {
            ESP_LOGW(kTag, "UART write failed: type=%u seq=%u", type, seq);
        }
    }

    void SendHeartbeat(uint32_t now) {
        uint8_t payload[4];
        wali_put_u32(payload, main_session_);
        last_heartbeat_seq_ = ++sequence_;
        Send(WALI_MSG_HEARTBEAT, last_heartbeat_seq_, payload, sizeof(payload));
        last_heartbeat_send_ms_ = now;
    }

    void SendEye(uint32_t now) {
        const uint8_t payload[] = {pending_eye_, 0, 0, 0};  // no transition, no TTL
        Send(WALI_MSG_EYE_SET, pending_eye_seq_, payload, sizeof(payload));
        last_eye_send_ms_ = now;
        ++eye_attempts_;
        ESP_LOGI(kTag, "EYE_SET IMAGE_%02u seq=%u attempt=%u", pending_eye_, pending_eye_seq_,
                 eye_attempts_);
    }

    void HandleFrame(const wali_frame_t& frame, uint32_t now) {
        if (frame.type == WALI_MSG_HEARTBEAT_ACK && frame.length == 4 &&
            frame.seq == last_heartbeat_seq_) {
            const uint32_t session = wali_get_u32(frame.payload);
            if (!online_ || session != sub_session_) {
                ESP_LOGI(kTag, "Subboard online, session=%08lx",
                         static_cast<unsigned long>(session));
                sub_session_ = session;
                confirmed_eye_ = 0;
                confirmed_eye_status_.store(0, std::memory_order_relaxed);
                pending_ = false;
                next_eye_allowed_ms_ = 0;
                ClearNetworkInfo();
            }
            online_ = true;
            online_status_.store(true, std::memory_order_relaxed);
            last_heartbeat_reply_ms_ = now;
            return;
        }
        if (frame.type == WALI_MSG_NET_STATUS && online_ && frame.seq == last_heartbeat_seq_ &&
            wali_net_status_valid(frame.payload, frame.length) &&
            wali_get_u32(frame.payload) == sub_session_) {
            NetworkInfo network;
            network.mode = frame.payload[4];
            network.reported = true;
            if (network.mode != WALI_NET_OFFLINE) {
                char ip[16];
                snprintf(ip, sizeof(ip), "%u.%u.%u.%u", frame.payload[5], frame.payload[6],
                         frame.payload[7], frame.payload[8]);
                network.ip = ip;
            }
            std::lock_guard<std::mutex> lock(network_mutex_);
            network_info_ = network;
            last_network_reply_ms_ = now;
            return;
        }
        if (frame.type == WALI_MSG_ACK && frame.length == 3 && pending_ &&
            frame.seq == pending_eye_seq_ && frame.payload[0] == WALI_MSG_EYE_SET &&
            frame.payload[2] == pending_eye_) {
            if (frame.payload[1] == WALI_ACK_OK) {
                confirmed_eye_ = pending_eye_;
                confirmed_eye_status_.store(confirmed_eye_, std::memory_order_relaxed);
                ESP_LOGI(kTag, "EYE_SET IMAGE_%02u ACK", confirmed_eye_);
            } else {
                ESP_LOGW(kTag, "EYE_SET IMAGE_%02u rejected: status=%u", pending_eye_,
                         frame.payload[1]);
                next_eye_allowed_ms_ = now + 1500;
            }
            pending_ = false;
        }
    }

    void Run() {
        wali_parser_t parser = {};
        wali_frame_t frame = {};
        while (true) {
            const uint32_t now = esp_log_timestamp();
            const uint8_t requested = queued_expression_.exchange(0, std::memory_order_relaxed);
            if (requested >= 7 && requested <= 10) {
                manual_eye_ = requested;
                manual_until_ms_ = now + 15000;
                ESP_LOGI(kTag, "MCP expression: IMAGE_%02u for 15 s", manual_eye_);
            }
#if WALI_ENABLE_BENCH_DIAGNOSTICS
            if (manual_requests_.exchange(0, std::memory_order_relaxed) != 0) {
                manual_eye_ = manual_eye_ == 10 ? 7 : manual_eye_ + 1;
                manual_until_ms_ = now + 15000;
                ESP_LOGI(kTag, "BOOT long press: IMAGE_%02u for 15 s", manual_eye_);
            }
#endif
            const bool manual_active = now < manual_until_ms_;
            const uint8_t desired = manual_active
                                        ? manual_eye_
                                        : EyeForState(Application::GetInstance().GetDeviceState());
            if (desired != desired_eye_) {
                desired_eye_ = desired;
                desired_eye_status_.store(desired, std::memory_order_relaxed);
                pending_ = false;
                next_eye_allowed_ms_ = 0;
                ESP_LOGI(kTag, "Desired eye IMAGE_%02u", desired_eye_);
            }
            if (last_heartbeat_send_ms_ == 0 || now - last_heartbeat_send_ms_ >= 1000) {
                SendHeartbeat(now);
            }
            if (online_ && now - last_heartbeat_reply_ms_ > 3000) {
                online_ = false;
                online_status_.store(false, std::memory_order_relaxed);
                ClearNetworkInfo();
                pending_ = false;
                ESP_LOGW(kTag, "Subboard offline: heartbeat timeout");
            }
            if (last_network_reply_ms_ && now - last_network_reply_ms_ > 3000)
                ClearNetworkInfo();
            if (online_ && !pending_ && desired_eye_ != confirmed_eye_ &&
                now >= next_eye_allowed_ms_) {
                pending_eye_ = desired_eye_;
                pending_eye_seq_ = ++sequence_;
                eye_attempts_ = 0;
                pending_ = true;
            }
            if (online_ && pending_ && (eye_attempts_ == 0 || now - last_eye_send_ms_ >= 400)) {
                if (eye_attempts_ < 3) {
                    SendEye(now);
                } else {
                    ESP_LOGW(kTag, "EYE_SET IMAGE_%02u ACK timeout", pending_eye_);
                    pending_ = false;
                    next_eye_allowed_ms_ = now + 1500;
                }
            }

            uint8_t bytes[32];
            const int count = uart_read_bytes(UART_NUM_1, bytes, sizeof(bytes), pdMS_TO_TICKS(20));
            for (int i = 0; i < count; ++i) {
                if (wali_parser_feed(&parser, bytes[i], &frame)) {
                    HandleFrame(frame, esp_log_timestamp());
                }
            }
        }
    }

    const uint32_t main_session_;
#if WALI_ENABLE_BENCH_DIAGNOSTICS
    std::atomic<unsigned> manual_requests_{0};
#endif
    std::atomic<uint8_t> queued_expression_{0};
    std::atomic<bool> online_status_{false};
    mutable std::mutex network_mutex_;
    NetworkInfo network_info_;
    uint32_t last_network_reply_ms_ = 0;
    std::atomic<uint8_t> desired_eye_status_{0};
    std::atomic<uint8_t> confirmed_eye_status_{0};
    uint16_t sequence_ = 0;
    uint16_t last_heartbeat_seq_ = 0;
    uint16_t pending_eye_seq_ = 0;
    uint32_t sub_session_ = 0;
    uint32_t last_heartbeat_send_ms_ = 0;
    uint32_t last_heartbeat_reply_ms_ = 0;
    uint32_t last_eye_send_ms_ = 0;
    uint32_t next_eye_allowed_ms_ = 0;
    uint32_t manual_until_ms_ = 0;
    uint8_t manual_eye_ = 10;
    uint8_t desired_eye_ = 0;
    uint8_t confirmed_eye_ = 0;
    uint8_t pending_eye_ = 0;
    unsigned eye_attempts_ = 0;
    bool pending_ = false;
    bool online_ = false;
};

#endif  // WALI_MAIN_V1_SUBBOARD_LINK_H_
