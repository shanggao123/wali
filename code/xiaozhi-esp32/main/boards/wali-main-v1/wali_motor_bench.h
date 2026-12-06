#ifndef WALI_MAIN_V1_MOTOR_BENCH_H_
#define WALI_MAIN_V1_MOTOR_BENCH_H_

#include "config.h"

#if WALI_ENABLE_MOTOR_BENCH_TEST

#include <cstdint>

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_check.h>
#include <esp_log.h>

// This class exists only in the separately compiled motor bench image.
// Construction starts continuous PWM; removing 12 V or flashing the normal
// firmware is the only way to stop it. No voice command controls this output.
class WaliMotorBench {
public:
    WaliMotorBench() {
        static_assert(WALI_MOTOR_BENCH_CHANNEL_MASK >= 1 && WALI_MOTOR_BENCH_CHANNEL_MASK <= 3);
        static_assert(WALI_MOTOR_BENCH_DUTY_PERCENT >= 1 && WALI_MOTOR_BENCH_DUTY_PERCENT <= 100);

        ledc_timer_config_t timer = {};
        timer.speed_mode = LEDC_LOW_SPEED_MODE;
        timer.duty_resolution = LEDC_TIMER_10_BIT;
        timer.timer_num = LEDC_TIMER_1;  // Timer 0 is the display backlight.
        timer.freq_hz = 20000;
        timer.clk_cfg = LEDC_AUTO_CLK;
        ESP_ERROR_CHECK(ledc_timer_config(&timer));

        ConfigureChannel(WALI_MOTOR_A_PWM, LEDC_CHANNEL_1);
        ConfigureChannel(WALI_MOTOR_B_PWM, LEDC_CHANNEL_2);
        SetDuty(LEDC_CHANNEL_1, 0);
        SetDuty(LEDC_CHANNEL_2, 0);

        constexpr uint32_t duty = 1023 * WALI_MOTOR_BENCH_DUTY_PERCENT / 100;
        if constexpr (WALI_MOTOR_BENCH_CHANNEL_MASK & 1) {
            ESP_ERROR_CHECK(gpio_set_level(WALI_MOTOR_A_IN1, 1));
            SetDuty(LEDC_CHANNEL_1, duty);
        }
        if constexpr (WALI_MOTOR_BENCH_CHANNEL_MASK & 2) {
            ESP_ERROR_CHECK(gpio_set_level(WALI_MOTOR_B_IN1, 1));
            SetDuty(LEDC_CHANNEL_2, duty);
        }
        ESP_LOGW("WaliMotorBench", "Continuous PWM active: mask=%d duty=%d%% at 20 kHz",
                 WALI_MOTOR_BENCH_CHANNEL_MASK, WALI_MOTOR_BENCH_DUTY_PERCENT);
    }

private:
    static void ConfigureChannel(gpio_num_t pin, ledc_channel_t channel) {
        ledc_channel_config_t config = {};
        config.gpio_num = pin;
        config.speed_mode = LEDC_LOW_SPEED_MODE;
        config.channel = channel;
        config.intr_type = LEDC_INTR_DISABLE;
        config.timer_sel = LEDC_TIMER_1;
        config.duty = 0;
        config.hpoint = 0;
        ESP_ERROR_CHECK(ledc_channel_config(&config));
    }

    static void SetDuty(ledc_channel_t channel, uint32_t duty) {
        ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty));
        ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, channel));
    }
};

#endif  // WALI_ENABLE_MOTOR_BENCH_TEST
#endif  // WALI_MAIN_V1_MOTOR_BENCH_H_
