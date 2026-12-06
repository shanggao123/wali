#pragma once
#include <driver/ledc.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>
#include "config.h"
#include "wali_motor_state.h"

class WaliMotorController {
public:
    struct Snapshot {
        bool ready, busy, fault, inhibited;
        int a, b, target_a, target_b;
        uint32_t generation;
        uint32_t owner;
        const char* rejection;
    };
    void Initialize() {
        // Never accept a still-open browser's old commands after a device reboot.
        state_.generation = (esp_random() & 0x7fffffffU) | 1U;
        ledc_timer_config_t timer{};
        timer.speed_mode = LEDC_LOW_SPEED_MODE;
        timer.duty_resolution = LEDC_TIMER_10_BIT;
        timer.timer_num = LEDC_TIMER_1;
        timer.freq_hz = 20000;
        timer.clk_cfg = LEDC_AUTO_CLK;
        bool ok = ledc_timer_config(&timer) == ESP_OK;
        for (int i = 0; i < 2; ++i) {
            ledc_channel_config_t config{};
            config.gpio_num = i == 0 ? WALI_MOTOR_A_PWM : WALI_MOTOR_B_PWM;
            config.speed_mode = LEDC_LOW_SPEED_MODE;
            config.channel = i == 0 ? LEDC_CHANNEL_1 : LEDC_CHANNEL_2;
            config.timer_sel = LEDC_TIMER_1;
            config.duty = 0;
            ok = (ledc_channel_config(&config) == ESP_OK) && ok;
        }
        if (ok)
            ok = Apply({}, true);
        ready_ = ok;
        fault_ = !ok;
        if (ok && xTaskCreate([](void* arg) { static_cast<WaliMotorController*>(arg)->Run(); },
                              "wali_motor", 3072, this, 5, nullptr) != pdPASS) {
            ready_ = false;
            fault_ = true;
        }
        ESP_LOGI("WaliMotor", "Initialized: ready=%d; PWM zero", ready_);
    }
    void SetConnected(bool value) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.SetConnected(value);
        if (!value)
            owner_ = 0;
    }
    void SetInhibited(bool value) {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.SetInhibited(value);
        if (value)
            owner_ = 0;
    }
    void Stop() {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.Stop();
        owner_ = 0;
        ESP_LOGI("WaliMotor", "Stop requested; PWM zero");
    }
    bool AcquireCloud() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!ready_ || fault_ || state_.inhibited || !state_.connected || cloud_blocked_ ||
            state_.target_a || state_.target_b || output_.a || output_.b)
            return false;
        cloud_blocked_ = true;
        return true;
    }
    void ReleaseCloud() {
        std::lock_guard<std::mutex> lock(mutex_);
        cloud_blocked_ = false;
    }
    bool StopForClient(uint32_t client, bool emergency) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (emergency || owner_ == client) {
            state_.Stop();
            owner_ = 0;
        }
        return true;
    }
    bool SetPwm(int a, int b, uint32_t generation, uint32_t client) {
        std::lock_guard<std::mutex> lock(mutex_);
        rejection_ = !ready_                           ? "not_ready"
                     : fault_                          ? "driver_fault"
                     : state_.inhibited                ? "upgrading"
                     : !state_.connected               ? "disconnected"
                     : cloud_blocked_                  ? "cloud_action_active"
                     : generation != state_.generation ? "control_expired"
                     : !client                         ? "invalid_client"
                     : owner_ && owner_ != client      ? "other_controller"
                                                       : "";
        if (*rejection_)
            return false;
        const auto previous = state_.generation;
        if (!state_.SetPwm(a, b, esp_timer_get_time())) {
            rejection_ = previous != state_.generation ? "control_expired" : "invalid_pwm";
            if (previous != state_.generation)
                owner_ = 0;
            return false;
        }
        if (a || b)
            owner_ = client;
        else if (owner_ == client) {
            state_.Stop();
            owner_ = 0;
        }
        return true;
    }
    Snapshot GetSnapshot() {
        std::lock_guard<std::mutex> lock(mutex_);
        return {ready_,
                state_.target_a != 0 || state_.target_b != 0 || output_.a != 0 || output_.b != 0,
                fault_,
                state_.inhibited,
                output_.a,
                output_.b,
                state_.target_a,
                state_.target_b,
                state_.generation,
                owner_,
                rejection_};
    }
    bool PrepareForUpgrade() {
        SetInhibited(true);
        for (int i = 0; i < 25; ++i) {
            const auto state = GetSnapshot();
            if (!state.fault && !state.busy && state.a == 0 && state.b == 0)
                return true;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        return false;
    }

private:
    std::mutex mutex_;
    WaliMotorState state_;
    WaliMotorState::Output output_;
    bool ready_ = false, fault_ = false;
    bool cloud_blocked_ = false;
    uint32_t owner_ = 0;
    const char* rejection_ = "";
    bool Apply(WaliMotorState::Output output, bool force = false) {
        // PWM goes to zero before direction changes. All hardware writes occur in this task.
        bool ok = true;
        for (int i = 0; i < 2; ++i) {
            int duty = i == 0 ? output.a : output.b;
            const int previous = i == 0 ? output_.a : output_.b;
            if (!force && previous == duty)
                continue;
            const auto channel = i == 0 ? LEDC_CHANNEL_1 : LEDC_CHANNEL_2;
            const auto in1 = i == 0 ? WALI_MOTOR_A_IN1 : WALI_MOTOR_B_IN1;
            const auto in2 = i == 0 ? WALI_MOTOR_A_IN2 : WALI_MOTOR_B_IN2;
            auto set_duty = [&](int value) {
                const auto set = ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, value);
                const auto update = ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
                return set == ESP_OK && update == ESP_OK;
            };
            bool channel_ok = true;
            if (force || duty == 0 || (previous > 0) != (duty > 0) ||
                (previous < 0) != (duty < 0)) {
                channel_ok = set_duty(0);
                const auto first = gpio_set_level(in1, duty > 0);
                const auto second = gpio_set_level(in2, duty < 0);
                channel_ok = channel_ok && first == ESP_OK && second == ESP_OK;
            }
            const int magnitude = duty < 0 ? -duty : duty;
            if (channel_ok)
                channel_ok = set_duty(magnitude * 1023 / 100);
            if (!channel_ok) {
                set_duty(0);
                ok = false;
            }
        }
        return ok;
    }
    void Run() {
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                const bool was_active = state_.target_a || state_.target_b;
                const auto output = state_.Tick(esp_timer_get_time());
                if (!state_.target_a && !state_.target_b)
                    owner_ = 0;
                if (fault_ || output.a != output_.a || output.b != output_.b) {
                    if (!fault_ && Apply(output))
                        output_ = output;
                    else {
                        const bool first_fault = !fault_;
                        fault_ = true;
                        state_.Stop();
                        owner_ = 0;
                        if (Apply({}, true))
                            output_ = {};
                        if (first_fault)
                            ESP_LOGE("WaliMotor", "Output failed; motor control locked");
                    }
                }
                if (was_active && !state_.target_a && !state_.target_b)
                    ESP_LOGI("WaliMotor", "Control stream expired; PWM zero requested");
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
};
