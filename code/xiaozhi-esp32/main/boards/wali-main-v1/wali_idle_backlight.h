#ifndef WALI_IDLE_BACKLIGHT_H_
#define WALI_IDLE_BACKLIGHT_H_

#include <esp_check.h>
#include <esp_log.h>
#include <algorithm>
#include <cstdint>
#include <mutex>
#include "backlight.h"

// Keep nominal brightness and NVS owned by Backlight. Idle dimming only caps
// physical output; it never calls SetBrightness or changes the saved setting.
class WaliIdleBacklight : public PwmBacklight {
public:
    WaliIdleBacklight(gpio_num_t pin, bool inverted, uint8_t idle_limit)
        : PwmBacklight(pin, inverted), idle_limit_(std::min<uint8_t>(idle_limit, 100)) {
        const esp_timer_create_args_t args = {
            .callback = [](void* arg) { static_cast<WaliIdleBacklight*>(arg)->Fade(); },
            .arg = this,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "wali_idle_light",
            .skip_unhandled_events = true,
        };
        ESP_ERROR_CHECK(esp_timer_create(&args, &fade_timer_));
    }
    ~WaliIdleBacklight() {
        if (fade_timer_) {
            esp_timer_stop(fade_timer_);
            esp_timer_delete(fade_timer_);
        }
    }
    void SetIdleDimmed(bool dimmed) {
        std::lock_guard<std::mutex> lock(mutex_);
        const uint8_t target = dimmed ? idle_limit_ : 100;
        if (target == target_limit_)
            return;
        target_limit_ = target;
        if (!esp_timer_is_active(fade_timer_))
            ESP_ERROR_CHECK(esp_timer_start_periodic(fade_timer_, 10000));
        ESP_LOGI("WaliBacklight", "%s", dimmed ? "Idle dimming" : "Restoring normal brightness");
    }

protected:
    void SetBrightnessImpl(uint8_t brightness) override {
        std::lock_guard<std::mutex> lock(mutex_);
        nominal_ = brightness;
        Apply();
    }

private:
    std::mutex mutex_;
    esp_timer_handle_t fade_timer_ = nullptr;
    uint8_t nominal_ = 0, current_limit_ = 100, target_limit_ = 100;
    const uint8_t idle_limit_;
    void Apply() { PwmBacklight::SetBrightnessImpl(std::min(nominal_, current_limit_)); }
    void Fade() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (current_limit_ < target_limit_)
            ++current_limit_;
        else if (current_limit_ > target_limit_)
            --current_limit_;
        Apply();
        if (current_limit_ == target_limit_)
            esp_timer_stop(fade_timer_);
    }
};

class WaliScreenIdleTimer {
public:
    explicit WaliScreenIdleTimer(uint64_t timeout_us) : timeout_us_(timeout_us) {}
    void Touch(uint64_t now_us) { last_activity_us_ = now_us; }
    bool ShouldDim(uint64_t now_us, bool idle_allowed) {
        if (!idle_allowed)
            Touch(now_us);
        return idle_allowed && now_us >= last_activity_us_ &&
               now_us - last_activity_us_ >= timeout_us_;
    }

private:
    const uint64_t timeout_us_;
    uint64_t last_activity_us_ = 0;
};
#endif
