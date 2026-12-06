#pragma once
// Pure bounded plan contract, shared by the receiver, actuator and host tests.
#include <cJSON.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include "wali_servo_config.h"

struct WaliActionStep {
    std::array<int16_t, 9> targets;
    std::array<uint16_t, 9> intervals{};
    uint16_t hold_ms = 0;
};
struct WaliActionPlan {
    std::array<WaliActionStep, 20> steps{};
    uint8_t count = 0;
    enum class End : uint8_t { Hold, Preset, Commanded } end = End::Hold;
    uint32_t duration_ms = 0;
    uint64_t calibration = 0;
};

inline uint64_t WaliCalibrationHash(const std::array<WaliServoChannelConfig, 9>& channels) {
    // Stable snapshot version, not an authentication/signature mechanism.
    uint64_t hash = 14695981039346656037ULL;
    for (const auto& c : channels) {
        for (unsigned value : {unsigned(c.channel), unsigned(c.minimum), unsigned(c.maximum),
                               unsigned(c.neutral), unsigned(c.step_ms), unsigned(c.calibrated)}) {
            for (int byte = 0; byte < 4; ++byte) {
                hash ^= (value >> (byte * 8)) & 255;
                hash *= 1099511628211ULL;
            }
        }
    }
    return hash;
}
inline std::string WaliCalibrationVersion(uint64_t hash) {
    char version[32];
    snprintf(version, sizeof(version), "nvs1-%016llx", static_cast<unsigned long long>(hash));
    return version;
}
inline bool WaliInteger(const cJSON* root, const char* key, int lo, int hi, int& value) {
    const auto* item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsNumber(item) || !std::isfinite(item->valuedouble) ||
        std::floor(item->valuedouble) != item->valuedouble || item->valuedouble < lo ||
        item->valuedouble > hi)
        return false;
    value = static_cast<int>(item->valuedouble);
    return true;
}
inline bool WaliValidatePlan(const WaliActionPlan& plan,
                             const std::array<WaliServoChannelConfig, 9>& channels) {
    if (!plan.count || plan.count > 20 || plan.calibration != WaliCalibrationHash(channels))
        return false;
    uint32_t duration = 0;
    std::array<bool, 9> used{};
    for (unsigned i = 0; i < plan.count; ++i) {
        const auto& step = plan.steps[i];
        uint32_t longest = 0;
        bool any = false;
        if (step.hold_ms > 10000)
            return false;
        for (size_t ch = 0; ch < 9; ++ch) {
            const int target = step.targets[ch];
            if (target == -1)
                continue;
            const auto& c = channels[ch];
            const unsigned speed = step.intervals[ch];
            if (!c.calibrated || c.channel != ch || target < c.minimum || target > c.maximum ||
                !speed || speed > 1000)
                return false;
            const unsigned travel = (c.maximum - c.minimum) * speed;
            if (travel > 10000)
                return false;
            longest = std::max<uint32_t>(longest, travel);
            used[ch] = any = true;
        }
        if (!any)
            return false;
        duration += longest + step.hold_ms;
    }
    if (plan.end != WaliActionPlan::End::Hold) {
        unsigned restore = 0;
        for (size_t ch = 0; ch < 9; ++ch) {
            if (!used[ch])
                continue;
            const auto& c = channels[ch];
            const unsigned travel = (c.maximum - c.minimum) * c.step_ms;
            if (travel > 10000)
                return false;
            restore = std::max(restore, travel);
        }
        duration += restore;
    }
    return duration <= 30000 && duration == plan.duration_ms;
}
inline bool WaliParsePlan(cJSON* payload, const std::array<WaliServoChannelConfig, 9>& channels,
                          WaliActionPlan& result) {
    result = {};
    result.calibration = WaliCalibrationHash(channels);
    const char* version =
        cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(payload, "calibration_version"));
    if (!version || WaliCalibrationVersion(result.calibration) != version)
        return false;
    cJSON* plan = cJSON_GetObjectItemCaseSensitive(payload, "plan");
    cJSON* steps = cJSON_GetObjectItemCaseSensitive(plan, "steps");
    int count = cJSON_GetArraySize(steps), duration;
    if (!cJSON_IsArray(steps) || count < 1 || count > 20 ||
        !WaliInteger(plan, "max_duration_ms", 0, 30000, duration))
        return false;
    const char* end = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(plan, "end_behavior"));
    if (!end)
        return false;
    if (strcmp(end, "hold_target") == 0)
        result.end = WaliActionPlan::End::Hold;
    else if (strcmp(end, "return_preset") == 0)
        result.end = WaliActionPlan::End::Preset;
    else if (strcmp(end, "return_commanded") == 0)
        result.end = WaliActionPlan::End::Commanded;
    else
        return false;
    result.count = count;
    result.duration_ms = duration;
    for (int i = 0; i < count; ++i) {
        auto& step = result.steps[i];
        step.targets.fill(-1);
        auto* source = cJSON_GetArrayItem(steps, i);
        auto* targets = cJSON_GetObjectItemCaseSensitive(source, "targets");
        int hold, target_count = cJSON_GetArraySize(targets);
        if (!WaliInteger(source, "hold_ms", 0, 10000, hold) || !cJSON_IsArray(targets) ||
            target_count < 1 || target_count > 9)
            return false;
        step.hold_ms = hold;
        for (int j = 0; j < target_count; ++j) {
            auto* target = cJSON_GetArrayItem(targets, j);
            int ch, angle, speed;
            if (!WaliInteger(target, "channel", 0, 8, ch) || step.targets[ch] != -1 ||
                !WaliInteger(target, "angle", 0, 180, angle) ||
                !WaliInteger(target, "ms_per_degree", 1, 1000, speed))
                return false;
            step.targets[ch] = angle;
            step.intervals[ch] = speed;
        }
    }
    return WaliValidatePlan(result, channels);
}
