#ifndef WALI_MAIN_V1_SERVO_BENCH_H_
#define WALI_MAIN_V1_SERVO_BENCH_H_

#include "wali_servo_controller.h"

#include <esp_log.h>

// Unloaded calibration harness. Its provisional narrow limits are deliberately
// separate from the uncalibrated production table. No startup angle is sent.
class WaliServoBench {
public:
    WaliServoBench() : controller_(BenchChannels(), false) {}

    bool Initialize() {
        const bool ready = controller_.Initialize();
        ESP_LOGW(kTag, "Bench CH0 selected: double=next, hold=reference/ramp/stop, triple=stop");
        return ready;
    }

    void SelectNextChannel() {
        if (controller_.Busy() || controller_.Referenced(selected_)) {
            ESP_LOGW(kTag, "Stop selected channel before changing connector");
            return;
        }
        selected_ = (selected_ + 1) % kWaliServoChannels.size();
        stage_ = 0;
        ESP_LOGW(kTag, "Bench selected CH%u; connect only one unloaded servo",
                 kWaliServoChannels[selected_].channel);
    }

    void StartSingleChannelTest() {
        if (controller_.Busy() || controller_.Faulted()) {
            ESP_LOGW(kTag, "Bench rejected: busy or I2C fault");
            return;
        }
        const auto& c = kWaliServoChannels[selected_];
        if (!controller_.Referenced(selected_)) {
            stage_ = 0;
        }
        if (stage_ == 0) {
            if (controller_.RequestReference(selected_, 90)) {
                stage_ = 1;
                ESP_LOGW(kTag, "CH%u reference queued; next hold ramps only 2 degrees", c.channel);
            }
        } else if (stage_ == 1) {
            if (controller_.RequestMove(selected_, 92, 500, true)) {
                stage_ = 2;
                ESP_LOGI(kTag, "CH%u ramp queued: 90 -> 91 -> 92 -> 91 -> 90", c.channel);
            }
        } else {
            Stop();
        }
    }

    void Stop() {
        controller_.RequestStop();
        stage_ = 0;
    }

private:
    static constexpr const char* kTag = "WaliServoBench";
    WaliServoController controller_;
    uint8_t selected_ = 0;
    uint8_t stage_ = 0;

    static std::array<WaliServoChannelConfig, 9> BenchChannels() {
        auto result = kWaliServoChannels;
        for (auto& c : result) {
            c.minimum = 88;
            c.maximum = 92;
            c.neutral = 90;
            c.calibrated = true;  // Explicit unloaded bench permission only.
        }
        return result;
    }
};

#endif  // WALI_MAIN_V1_SERVO_BENCH_H_
