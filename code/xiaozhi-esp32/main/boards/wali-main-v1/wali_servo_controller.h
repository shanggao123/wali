#ifndef WALI_MAIN_V1_SERVO_CONTROLLER_H_
#define WALI_MAIN_V1_SERVO_CONTROLLER_H_

#include "config.h"
#include "wali_cloud_action.h"
#include "wali_servo_config.h"

#include <driver/i2c_master.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <nvs.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

class WaliServoController {
public:
    enum class CloudState : uint8_t { None, Queued, Running, Completed, Cancelled, Failed };
    struct ChannelState {
        WaliServoChannelConfig config;
        bool referenced;
        bool active;
        uint8_t commanded_angle;
    };
    struct Snapshot {
        std::array<ChannelState, 9> channels;
        bool ready;
        bool busy;
        bool fault;
        bool inhibited;
        bool startup;
        int self_test_channel;
        CloudState cloud_state;
        uint32_t completed;
        char result[96];
    };

    explicit WaliServoController(const std::array<WaliServoChannelConfig, 9>& channels,
                                 bool load_saved = true)
        : channels_(channels), load_saved_(load_saved) {}

    bool Initialize() {
        if (ready_.load()) {
            return true;
        }
        if (load_saved_) {
            Load();
        }
        i2c_master_bus_config_t bus_config = {};
        bus_config.i2c_port = I2C_NUM_0;
        bus_config.sda_io_num = WALI_SERVO_SDA;
        bus_config.scl_io_num = WALI_SERVO_SCL;
        bus_config.clk_source = I2C_CLK_SRC_DEFAULT;
        bus_config.glitch_ignore_cnt = 7;
        bus_config.flags.enable_internal_pullup = true;
        esp_err_t err = i2c_new_master_bus(&bus_config, &bus_);
        if (err == ESP_OK) {
            for (unsigned attempt = 0; attempt < 5; ++attempt) {
                err = i2c_master_probe(bus_, WALI_SERVO_I2C_ADDRESS, 100);
                if (err == ESP_OK || (err != ESP_ERR_NOT_FOUND && err != ESP_ERR_TIMEOUT)) {
                    break;
                }
                if (attempt < 4) {
                    vTaskDelay(pdMS_TO_TICKS(200));
                }
            }
        }
        if (err == ESP_OK) {
            i2c_device_config_t device_config = {};
            device_config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
            device_config.device_address = WALI_SERVO_I2C_ADDRESS;
            device_config.scl_speed_hz = 100000;
            err = i2c_master_bus_add_device(bus_, &device_config, &device_);
        }
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "LU9685 init at 0x%02x failed: %s", WALI_SERVO_I2C_ADDRESS,
                     esp_err_to_name(err));
            Cleanup();
            Finish("连接未完成，请检查供电后重新连接");
            return false;
        }
        queue_ = xQueueCreate(1, sizeof(Command));
        if (!queue_ || xTaskCreate(TaskEntry, "wali_servo", 8192, this, 4, nullptr) != pdPASS) {
            Cleanup();
            Finish("控制任务创建失败，请重启主板");
            return false;
        }
        ready_.store(true);
        Finish("舵机板已连接，未发送任何角度指令");
        ESP_LOGI(kTag, "9-channel controller ready at 0x%02x; outputs untouched",
                 WALI_SERVO_I2C_ADDRESS);
        return true;
    }

    bool RequestReference(uint8_t index, uint8_t angle) {
        Command command{};
        command.kind = Kind::Reference;
        command.index = index;
        command.angle = angle;
        return Submit(command);
    }

    bool RequestMove(uint8_t index, uint8_t angle, uint16_t step_ms, bool return_to_start = false) {
        Command command{};
        command.kind = Kind::Move;
        command.index = index;
        command.angle = angle;
        command.step_ms = step_ms;
        command.return_to_start = return_to_start;
        return Submit(command);
    }

    bool RequestConfigure(uint8_t index, const WaliServoChannelConfig& config) {
        if (index >= channels_.size() || !Valid(config, index)) {
            return false;
        }
        Command command{};
        command.kind = Kind::Configure;
        command.index = index;
        command.config = config;
        command.config.calibrated = true;
        return Submit(command);
    }

    void RequestStop() {
        if (ready_.load()) {
            stop_requested_.store(true);
        }
    }
    bool RequestCloudPlan(const WaliActionPlan& plan) {
        Command command{};
        command.kind = Kind::CloudPlan;
        command.plan = plan;
        return Submit(command);
    }
    void CloudHeartbeat() { cloud_heartbeat_.store(esp_timer_get_time()); }
    bool CloudActive() const { return cloud_active_.load(); }
    void CancelCloud() {
        if (cloud_active_.load())
            RequestStop();
    }
    bool RequestGroup(const std::array<int, 9>& targets, bool reference) {
        Command command{};
        command.kind = reference ? Kind::GroupReference : Kind::GroupMove;
        command.targets = targets;
        return Submit(command);
    }
    bool RequestStartupPosition() {
        Command command{};
        command.kind = Kind::GroupReference;
        command.startup = true;
        command.targets.fill(-1);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (size_t i = 0; i < channels_.size(); ++i) {
                if (channels_[i].calibrated)
                    command.targets[i] = channels_[i].neutral;
            }
        }
        return Submit(command);
    }
    void SetInhibited(bool value) {
        inhibited_.store(value);
        if (value) {
            RequestStop();
        }
    }
    bool Busy() const { return busy_.load() || stop_requested_.load(); }
    bool Faulted() const { return faulted_.load(); }
    bool Referenced(uint8_t index) const {
        std::lock_guard<std::mutex> lock(mutex_);
        return index < channels_.size() && known_[index];
    }
    Snapshot GetSnapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot result{};
        for (size_t i = 0; i < channels_.size(); ++i) {
            result.channels[i] = {channels_[i], known_[i], active_[i], angles_[i]};
        }
        result.ready = ready_.load();
        result.busy = Busy();
        result.fault = Faulted();
        result.inhibited = inhibited_.load();
        result.startup = startup_.load();
        result.self_test_channel = self_test_channel_.load();
        result.cloud_state = cloud_state_.load();
        result.completed = completed_;
        memcpy(result.result, result_, sizeof(result.result));
        return result;
    }

private:
    enum class Kind : uint8_t { Reference, Move, Configure, GroupReference, GroupMove, CloudPlan };
    struct Command {
        Kind kind;
        uint8_t index;
        uint8_t angle;
        uint16_t step_ms;
        bool return_to_start;
        WaliServoChannelConfig config;
        std::array<int, 9> targets;
        bool startup;
        WaliActionPlan plan;
        std::array<uint16_t, 9> intervals{};
    };
    struct SavedConfig {
        uint32_t version;
        std::array<WaliServoChannelConfig, 9> channels;
    };
    static constexpr const char* kTag = "WaliServoController";
    std::array<WaliServoChannelConfig, 9> channels_;
    const bool load_saved_;
    mutable std::mutex mutex_;
    std::array<bool, 9> known_{};
    std::array<uint8_t, 9> angles_{};
    std::array<bool, 9> active_{};
    uint32_t completed_ = 0;
    char result_[96] = "未启用，实际位置未知";
    std::atomic<bool> ready_{false};
    std::atomic<bool> busy_{false};
    std::atomic<bool> startup_{false};
    std::atomic<int> self_test_channel_{-1};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> faulted_{false};
    std::atomic<bool> inhibited_{false};
    std::atomic<bool> cloud_active_{false};
    std::atomic<CloudState> cloud_state_{CloudState::None};
    std::atomic<int64_t> cloud_heartbeat_{0};
    int64_t cloud_deadline_ = 0;  // Only read/written by the actuator task.
    QueueHandle_t queue_ = nullptr;
    i2c_master_bus_handle_t bus_ = nullptr;
    i2c_master_dev_handle_t device_ = nullptr;
    TickType_t hold_deadline_ = 0;

    static bool Valid(const WaliServoChannelConfig& c, size_t index) {
        return c.channel == kWaliServoChannels[index].channel && c.minimum <= c.neutral &&
               c.neutral <= c.maximum && c.maximum <= 180 && c.step_ms >= 100 &&
               c.step_ms <= 1000 && memchr(c.name, '\0', sizeof(c.name)) != nullptr;
    }

    void Load() {
        nvs_handle_t handle;
        if (nvs_open("wali_servo", NVS_READONLY, &handle) != ESP_OK) {
            return;
        }
        SavedConfig saved{};
        size_t size = sizeof(saved);
        const esp_err_t err = nvs_get_blob(handle, "config_v1", &saved, &size);
        nvs_close(handle);
        if (err != ESP_OK || size != sizeof(saved) || saved.version != 1) {
            return;
        }
        for (size_t i = 0; i < saved.channels.size(); ++i) {
            if (!Valid(saved.channels[i], i)) {
                return;
            }
        }
        std::lock_guard<std::mutex> lock(mutex_);
        channels_ = saved.channels;
    }

    bool Save(uint8_t index, const WaliServoChannelConfig& config) {
        SavedConfig saved{};
        saved.version = 1;
        bool outside;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            outside = active_[index] &&
                      (angles_[index] < config.minimum || angles_[index] > config.maximum);
            saved.channels = channels_;
        }
        if (outside) {
            Finish("保存被拒绝：当前指令角超出新范围");
            return false;
        }
        saved.channels[index] = config;
        nvs_handle_t handle;
        esp_err_t err = nvs_open("wali_servo", NVS_READWRITE, &handle);
        if (err == ESP_OK) {
            err = nvs_set_blob(handle, "config_v1", &saved, sizeof(saved));
            if (err == ESP_OK) {
                err = nvs_commit(handle);
            }
            nvs_close(handle);
        }
        if (err != ESP_OK) {
            Finish("保存失败，请检查主板存储状态");
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            channels_ = saved.channels;
        }
        Finish("配置已保存，没有发送角度指令");
        return true;
    }

    void Cleanup() {
        if (queue_) {
            vQueueDelete(queue_);
            queue_ = nullptr;
        }
        if (device_) {
            i2c_master_bus_rm_device(device_);
            device_ = nullptr;
        }
        if (bus_) {
            i2c_del_master_bus(bus_);
            bus_ = nullptr;
        }
    }

    bool Submit(const Command& command) {
        if (!ready_.load() || command.index >= channels_.size() || faulted_.load() ||
            inhibited_.load() || stop_requested_.load()) {
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (cloud_active_.load())
                return false;
            if (command.kind == Kind::CloudPlan) {
                if (!WaliValidatePlan(command.plan, channels_))
                    return false;
                for (unsigned step = 0; step < command.plan.count; ++step)
                    for (size_t ch = 0; ch < 9; ++ch)
                        if (command.plan.steps[step].targets[ch] >= 0 && !known_[ch])
                            return false;
            }
            const auto& c = channels_[command.index];
            const bool group =
                command.kind == Kind::GroupReference || command.kind == Kind::GroupMove;
            if (!group && command.kind != Kind::Configure && command.kind != Kind::CloudPlan &&
                (!c.calibrated || command.angle < c.minimum || command.angle > c.maximum)) {
                return false;
            }
            if (group) {
                bool any = false;
                for (size_t i = 0; i < channels_.size(); ++i) {
                    const int target = command.targets[i];
                    if (target == -1)
                        continue;
                    any = true;
                    const auto& config = channels_[i];
                    if (!config.calibrated || target < config.minimum || target > config.maximum ||
                        (command.kind == Kind::GroupMove &&
                         (!known_[i] ||
                          std::abs(target - int(angles_[i])) * config.step_ms > 10000))) {
                        return false;
                    }
                }
                if (!any)
                    return false;
            }
            if (command.kind == Kind::Move) {
                if (!known_[command.index] || command.step_ms < 100 || command.step_ms > 1000) {
                    return false;
                }
                const unsigned duration =
                    std::abs(int(command.angle) - int(angles_[command.index])) * command.step_ms *
                        (command.return_to_start ? 2 : 1) +
                    (command.return_to_start ? command.step_ms : 0);
                if (duration > 10000) {
                    return false;
                }
            }
            if (busy_.exchange(true))
                return false;
            if (command.kind == Kind::CloudPlan) {
                cloud_state_.store(CloudState::Queued);
                cloud_active_.store(true);
            }
        }
        if (xQueueSend(queue_, &command, 0) != pdTRUE) {
            if (command.kind == Kind::CloudPlan) {
                cloud_active_.store(false);
                cloud_state_.store(CloudState::Failed);
            }
            busy_.store(false);
            return false;
        }
        return true;
    }

    void Finish(const char* message) {
        std::lock_guard<std::mutex> lock(mutex_);
        snprintf(result_, sizeof(result_), "%s", message);
        ++completed_;
        ESP_LOGI(kTag, "%s", message);
    }

    bool Write(uint8_t index, uint8_t angle) {
        const uint8_t bytes[] = {kWaliServoChannels[index].channel, angle};
        const esp_err_t err = i2c_master_transmit(device_, bytes, sizeof(bytes), 30);
        if (err != ESP_OK) {
            faulted_.store(true);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                known_[index] = false;
            }
            ESP_LOGE(kTag, "CH%u angle %u failed: %s", bytes[0], angle, esp_err_to_name(err));
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active_[index] = angle != 200;
            known_[index] = angle != 200;
            if (angle != 200) {
                angles_[index] = angle;
                hold_deadline_ =
                    WALI_SERVO_HOLD_TIMEOUT_MS
                        ? xTaskGetTickCount() + pdMS_TO_TICKS(WALI_SERVO_HOLD_TIMEOUT_MS)
                        : 0;
            }
        }
        ESP_LOGI(kTag, "CH%u angle %u ACK", bytes[0], angle);
        return true;
    }

    bool WaitStep(uint16_t milliseconds) {
        const TickType_t end = xTaskGetTickCount() + pdMS_TO_TICKS(milliseconds);
        while (static_cast<int32_t>(end - xTaskGetTickCount()) > 0) {
            if (AbortMotion()) {
                return false;
            }
            const TickType_t remaining = end - xTaskGetTickCount();
            if (static_cast<int32_t>(remaining) <= 0)
                break;
            vTaskDelay(remaining < pdMS_TO_TICKS(20) ? remaining : pdMS_TO_TICKS(20));
        }
        return !AbortMotion();
    }

    bool AbortMotion() {
        if (cloud_active_.load() && (esp_timer_get_time() - cloud_heartbeat_.load() > 3000000 ||
                                     (cloud_deadline_ && esp_timer_get_time() >= cloud_deadline_)))
            stop_requested_.store(true);
        return stop_requested_.load() || inhibited_.load();
    }

    bool Ramp(uint8_t index, uint8_t target, uint16_t step_ms) {
        uint8_t angle;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            angle = angles_[index];
        }
        while (angle != target) {
            if (!WaitStep(step_ms)) {
                return false;
            }
            angle = static_cast<uint8_t>(int(angle) + (target > angle ? 1 : -1));
            if (!Write(index, angle)) {
                stop_requested_.store(true);
                return false;
            }
        }
        return true;
    }

    bool StartupSelfTest() {
        const auto state = GetSnapshot();
        ESP_LOGW(kTag,
                 "Startup self-test: calibrated CH0..CH8, full saved ranges, %u ms/degree; no "
                 "position feedback",
                 unsigned(WALI_SERVO_BOOT_SELF_TEST_STEP_MS));
        for (uint8_t i = 0; i < state.channels.size(); ++i) {
            const auto& channel = state.channels[i];
            if (!channel.config.calibrated || !channel.referenced)
                continue;
            if (stop_requested_.load() || inhibited_.load())
                return false;
            const auto& c = channel.config;
            self_test_channel_.store(c.channel);
            ESP_LOGI(kTag, "Self-test CH%u: %u -> %u -> %u -> %u", c.channel, c.neutral, c.minimum,
                     c.maximum, c.neutral);
            if (!Ramp(i, c.minimum, WALI_SERVO_BOOT_SELF_TEST_STEP_MS) ||
                !Ramp(i, c.maximum, WALI_SERVO_BOOT_SELF_TEST_STEP_MS) ||
                !Ramp(i, c.neutral, WALI_SERVO_BOOT_SELF_TEST_STEP_MS))
                return false;
            ESP_LOGI(
                kTag,
                "Self-test CH%u commands ACKed, returned to preset %u; observe physical motion",
                c.channel, c.neutral);
        }
        return !stop_requested_.load() && !inhibited_.load();
    }

    void StopOutputs() {
        if (cloud_active_.exchange(false))
            cloud_state_.store(faulted_.load() ? CloudState::Failed : CloudState::Cancelled);
        cloud_deadline_ = 0;
        for (uint8_t i = 0; i < channels_.size(); ++i) {
            bool active;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                active = active_[i];
            }
            if (active) {
                (void)Write(i, 200);
            }
            std::lock_guard<std::mutex> lock(mutex_);
            known_[i] = false;
        }
        hold_deadline_ = 0;
        xQueueReset(queue_);
        Finish(faulted_.load() ? "已尝试停止，但通信故障，请检查实物供电" : "已停止，PWM 已关闭");
        busy_.store(false);
        startup_.store(false);
        self_test_channel_.store(-1);
        stop_requested_.store(false);
    }

    bool ExecuteGroup(const Command& command) {
        std::array<int, 9> angles;
        std::array<uint16_t, 9> intervals;
        std::array<TickType_t, 9> due{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (size_t i = 0; i < channels_.size(); ++i) {
                angles[i] = angles_[i];
                intervals[i] = command.intervals[i] ? command.intervals[i] : channels_[i].step_ms;
                if (command.targets[i] >= 0 && command.kind == Kind::GroupMove && !known_[i])
                    return false;
            }
        }
        if (command.kind == Kind::GroupReference) {
            for (uint8_t i = 0; i < channels_.size(); ++i) {
                if (stop_requested_.load() || inhibited_.load())
                    return false;
                if (command.targets[i] < 0)
                    continue;
                // Track even a failed write so stop attempts to disable this output.
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    active_[i] = true;
                }
                if (!Write(i, command.targets[i])) {
                    stop_requested_.store(true);
                    return false;
                }
            }
            return true;
        }
        const TickType_t start = xTaskGetTickCount();
        for (size_t i = 0; i < due.size(); ++i)
            due[i] = start + pdMS_TO_TICKS(intervals[i]);
        for (;;) {
            if (AbortMotion())
                return false;
            bool pending = false;
            const TickType_t now = xTaskGetTickCount();
            for (uint8_t i = 0; i < channels_.size(); ++i) {
                const int target = command.targets[i];
                if (target < 0 || angles[i] == target)
                    continue;
                pending = true;
                if (static_cast<int32_t>(now - due[i]) < 0)
                    continue;
                if (AbortMotion())
                    return false;
                angles[i] += target > angles[i] ? 1 : -1;
                if (!Write(i, angles[i])) {
                    stop_requested_.store(true);
                    return false;
                }
                due[i] = xTaskGetTickCount() + pdMS_TO_TICKS(intervals[i]);
            }
            if (!pending)
                return true;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }

    bool ExecuteCloud(const WaliActionPlan& plan) {
        cloud_state_.store(CloudState::Running);
        cloud_deadline_ = esp_timer_get_time() + 30000000;
        const auto initial = GetSnapshot();
        std::array<bool, 9> used{};
        for (unsigned i = 0; i < plan.count; ++i) {
            Command step{};
            step.kind = Kind::GroupMove;
            for (size_t ch = 0; ch < 9; ++ch) {
                step.targets[ch] = plan.steps[i].targets[ch];
                step.intervals[ch] = plan.steps[i].intervals[ch];
                used[ch] = used[ch] || step.targets[ch] >= 0;
            }
            if (AbortMotion() || !ExecuteGroup(step) || !WaitStep(plan.steps[i].hold_ms))
                return false;
        }
        if (plan.end != WaliActionPlan::End::Hold) {
            Command restore{};
            restore.kind = Kind::GroupMove;
            restore.targets.fill(-1);
            for (size_t ch = 0; ch < 9; ++ch) {
                if (!used[ch])
                    continue;
                restore.targets[ch] = plan.end == WaliActionPlan::End::Preset
                                          ? initial.channels[ch].config.neutral
                                          : initial.channels[ch].commanded_angle;
            }
            if (!ExecuteGroup(restore))
                return false;
        }
        return !AbortMotion();
    }

    static void TaskEntry(void* arg) { static_cast<WaliServoController*>(arg)->Run(); }

    void Run() {
        for (;;) {
            if (hold_deadline_ && static_cast<int32_t>(xTaskGetTickCount() - hold_deadline_) >= 0) {
                stop_requested_.store(true);
            }
            if (stop_requested_.load()) {
                StopOutputs();
                continue;
            }
            Command command;
            if (xQueueReceive(queue_, &command, pdMS_TO_TICKS(20)) != pdTRUE) {
                continue;
            }
            if (stop_requested_.load() || inhibited_.load()) {
                StopOutputs();
                continue;
            }
            if (command.startup) {
                startup_.store(true);
                ESP_LOGW(
                    kTag,
                    "Startup positioning calibrated CH0..CH8 after 1 s; physical position unknown");
                if (!WaitStep(1000)) {
                    StopOutputs();
                    continue;
                }
            }
            if (command.kind == Kind::CloudPlan) {
                const bool ok = ExecuteCloud(command.plan);
                if (!ok) {
                    stop_requested_.store(true);
                    StopOutputs();
                } else {
                    cloud_deadline_ = 0;
                    cloud_state_.store(CloudState::Completed);
                    cloud_active_.store(false);
                    Finish("云端动作软件执行完成，请观察实物");
                }
            } else if (command.kind == Kind::GroupReference || command.kind == Kind::GroupMove) {
                bool ok = ExecuteGroup(command);
#if WALI_SERVO_BOOT_SELF_TEST
                if (ok && command.startup)
                    ok = StartupSelfTest();
#endif
                if (command.startup) {
                    startup_.store(false);
                    self_test_channel_.store(-1);
                    Finish(ok ? "开机定位/自检完成，已回预设角；请确认实物"
                              : "开机定位/自检已中断或通信失败");
                } else {
                    Finish(ok ? "多路指令已完成，请观察实物" : "多路指令已中断或通信失败");
                }
            } else if (command.kind == Kind::Configure) {
                (void)Save(command.index, command.config);
            } else if (command.kind == Kind::Reference) {
                ESP_LOGW(kTag, "Explicit reference CH%u to %u; physical position unknown",
                         kWaliServoChannels[command.index].channel, command.angle);
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    active_[command.index] = true;
                }
                const bool ok = Write(command.index, command.angle);
                if (!ok) {
                    stop_requested_.store(true);
                }
                Finish(ok ? "初始定位指令已应答，请确认实际位置" : "初始定位失败，请检查连接");
            } else {
                uint8_t start;
                bool known;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    start = angles_[command.index];
                    known = known_[command.index];
                }
                if (!known) {
                    Finish("缓动取消：位置未知，请重新初始定位");
                    busy_.store(false);
                    continue;
                }
                bool ok = Ramp(command.index, command.angle, command.step_ms);
                if (ok && command.return_to_start) {
                    ok = WaitStep(command.step_ms) && Ramp(command.index, start, command.step_ms);
                }
                Finish(ok ? "缓动已完成，请观察实物" : "缓动已中断或通信失败");
            }
            busy_.store(false);
        }
    }
};

#endif  // WALI_MAIN_V1_SERVO_CONTROLLER_H_
