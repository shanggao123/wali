#ifndef WALI_MAIN_V1_SERVO_CONFIG_H_
#define WALI_MAIN_V1_SERVO_CONFIG_H_

#include <array>
#include <cstdint>

struct WaliServoChannelConfig {
    uint8_t channel;
    char name[32];
    uint8_t minimum;
    uint8_t maximum;
    uint8_t neutral;
    bool calibrated;
    uint16_t step_ms = 500;
};

// User-confirmed ranges: CH7 is right arm; CH8 is left arm.
// Saved NVS configuration takes precedence over these defaults.
inline constexpr std::array<WaliServoChannelConfig, 9> kWaliServoChannels = {{
    {0, "右眼上下", 95, 115, 95, true},
    {1, "左眼上下", 95, 115, 95, true},
    {2, "右眼眉毛", 90, 160, 160, true},
    {3, "左眼眉毛", 40, 120, 40, true},
    {4, "头部左右转", 90, 180, 140, true},
    {5, "脖子上下动", 50, 120, 90, true},
    {6, "头部上下动", 90, 180, 90, true},
    {7, "右手", 30, 180, 105, true, 100},
    {8, "左手", 70, 180, 115, true, 100},
}};

// Physical direction of increasing commanded angle, confirmed by the user.
// Kept outside the persisted configuration to preserve the NVS v1 layout.
inline constexpr std::array<const char*, 9> kWaliServoIncreasingDirection = {{
    "眼睛向下",
    "眼睛向上",
    "眉毛关闭",
    "眉毛打开",
    "向右转",
    "脖子抬起",
    "低头",
    "未确认",
    "未确认",
}};

#endif  // WALI_MAIN_V1_SERVO_CONFIG_H_
