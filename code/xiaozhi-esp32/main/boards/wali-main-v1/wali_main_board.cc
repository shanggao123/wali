#include "wifi_board.h"

#include "application.h"
#include "config.h"
#if WALI_ENABLE_BENCH_DIAGNOSTICS
#include "assets/lang_config.h"
#endif
#include "button.h"
#include "display/lcd_display.h"
#include "mcp_server.h"
#include "settings.h"
#include "wali_idle_backlight.h"
#include "wali_speaker_codec.h"
#include "wali_status_display.h"
#include "wali_subboard_link.h"
#if WALI_ENABLE_SERVO_WEB
#include "wali_servo_web.h"
#endif
#if !WALI_ENABLE_MOTOR_BENCH_TEST
#include "wali_lan_ota.h"
#endif
#if WALI_ENABLE_MOTOR_BENCH_TEST
#include "wali_motor_bench.h"
#endif
#if WALI_ENABLE_SERVO_BENCH_TEST
#include "wali_servo_bench.h"
#endif
#if WALI_ENABLE_SERVO_WEB && WALI_ENABLE_MOTOR_WEB
#include "wali_cloud_control.h"
#endif

#include <driver/gpio.h>
#include <driver/spi_common.h>
#include <esp_app_desc.h>
#include <esp_check.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <cJSON.h>
#include <wifi_manager.h>
#include <cstdint>
#include <utility>

namespace {

constexpr char kTag[] = "WaliMainV1";

class WaliMainBoard : public WifiBoard {
public:
    WaliMainBoard() : boot_button_(WALI_BOOT_BUTTON, false, 2000, 500) {
        HoldMotorInputsLow();
        RestoreDisplayBrightness();
        InitializeDisplay();
#if !WALI_ENABLE_MOTOR_BENCH_TEST
        lan_ota_.AttachDisplay(display_);
        lan_ota_.SetRobotStatusProvider([this]() { return RobotStatusJson(); });
#endif
#if WALI_ENABLE_MOTOR_WEB
        motor_web_.Initialize();
        lan_ota_.AttachMotorWeb(&motor_web_);
        motor_web_.SetActivityCallback([this]() {
            Application::GetInstance().Schedule([this]() { ApplyMotorNetworkPolicy(); });
        });
#endif
#if WALI_ENABLE_SERVO_WEB
        servo_web_.Initialize();
        lan_ota_.AttachServoWeb(&servo_web_);
#endif
#if WALI_ENABLE_MOTOR_BENCH_TEST
        InitializeMotorBench();
#endif
#if WALI_ENABLE_SERVO_BENCH_TEST
        InitializeServoBench();
#endif
        InitializeButton();
        InitializeSubboardLink();
        display_->SetStatusProvider([this]() { return ReadRobotStatus(); });
        display_->SetIdleDimCallback([](bool dimmed) { MainBacklight().SetIdleDimmed(dimmed); });
        InitializeTools();
#if !WALI_ENABLE_MOTOR_BENCH_TEST
        lan_ota_.StartCloud();
#if WALI_ENABLE_SERVO_WEB && WALI_ENABLE_MOTOR_WEB
        cloud_control_.Start(GetNetwork(), &servo_web_, &motor_web_, &SubboardLink(),
                             [this]() { return lan_ota_.IsUpgrading(); });
#endif
#endif
#if WALI_ENABLE_MOTOR_BENCH_TEST
        ESP_LOGW(kTag, "MOTOR BENCH firmware: continuous PWM after boot; STBY tied to 5V");
#elif WALI_ENABLE_SERVO_BENCH_TEST
        ESP_LOGW(kTag, "SERVO BENCH firmware: hold BOOT to test one LU9685 channel");
#else
        ESP_LOGI(kTag, "Board ready; motor PWM zero, awaiting web values");
#endif
#if WALI_ENABLE_BENCH_DIAGNOSTICS
        ESP_LOGI(kTag, "Bench controls ready: BOOT double/triple/long press");
#endif
    }

    AudioCodec* GetAudioCodec() override {
        static WaliSpeakerCodec audio_codec;
        return &audio_codec;
    }

    Display* GetDisplay() override { return display_; }

    Backlight* GetBacklight() override { return &MainBacklight(); }

    void SetPowerSaveLevel(PowerSaveLevel level) override {
#if WALI_ENABLE_MOTOR_WEB
        requested_power_level_.store(level);
        const auto effective = motor_web_.LowLatencyActive() ? PowerSaveLevel::PERFORMANCE : level;
        effective_power_level_.store(effective);
        WifiBoard::SetPowerSaveLevel(effective);
#else
        WifiBoard::SetPowerSaveLevel(level);
#endif
    }

    void SetNetworkEventCallback(NetworkEventCallback callback) override {
        WifiBoard::SetNetworkEventCallback([this, callback = std::move(callback)](
                                               NetworkEvent event, const std::string& data) {
#if WALI_ENABLE_SERVO_WEB && WALI_ENABLE_MOTOR_WEB
            if (event == NetworkEvent::Disconnected || event == NetworkEvent::WifiConfigModeEnter)
                cloud_control_.Disconnect();
#endif
#if WALI_ENABLE_MOTOR_WEB
            if (event == NetworkEvent::Connected)
                motor_web_.SetConnected(true);
            if (event == NetworkEvent::Disconnected || event == NetworkEvent::WifiConfigModeEnter)
                motor_web_.SetConnected(false);
#endif
            if (callback) {
                callback(event, data);
            }
#if WALI_ENABLE_SERVO_WEB && WALI_SERVO_HOLD_TIMEOUT_MS > 0
            if (event == NetworkEvent::Disconnected || event == NetworkEvent::WifiConfigModeEnter) {
                servo_web_.Stop();
            }
#endif
#if !WALI_ENABLE_MOTOR_BENCH_TEST
            if (event == NetworkEvent::Connected) {
                lan_ota_.Start();
            }
#endif
        });
    }

private:
    static WaliIdleBacklight& MainBacklight() {
        static WaliIdleBacklight backlight(WALI_DISPLAY_BLK, WALI_DISPLAY_BLK_INVERT,
                                           WALI_DISPLAY_IDLE_BRIGHTNESS);
        return backlight;
    }
    Button boot_button_;
    WaliStatusDisplay* display_ = nullptr;
#if WALI_ENABLE_MOTOR_WEB
    WaliMotorWeb motor_web_;
    std::atomic<PowerSaveLevel> requested_power_level_{PowerSaveLevel::LOW_POWER};
    std::atomic<PowerSaveLevel> effective_power_level_{PowerSaveLevel::LOW_POWER};
    void ApplyMotorNetworkPolicy() {
        const auto desired = motor_web_.LowLatencyActive() ? PowerSaveLevel::PERFORMANCE
                                                           : requested_power_level_.load();
        if (effective_power_level_.exchange(desired) != desired)
            WifiBoard::SetPowerSaveLevel(desired);
    }
#endif
#if WALI_ENABLE_SERVO_WEB
    WaliServoWeb servo_web_;
#endif
#if !WALI_ENABLE_MOTOR_BENCH_TEST
    WaliLanOta lan_ota_;
#endif
#if WALI_ENABLE_SERVO_WEB && WALI_ENABLE_MOTOR_WEB
    WaliCloudControl cloud_control_;
#endif

    WaliSubboardLink& SubboardLink() {
        static WaliSubboardLink link;
        return link;
    }

    void InitializeSubboardLink() { (void)SubboardLink(); }

    WaliStatusDisplay::Status ReadRobotStatus() {
#if !WALI_ENABLE_MOTOR_BENCH_TEST
        lan_ota_.PollBootResult();
#endif
        WaliStatusDisplay::Status status;
        status.device_state = Application::GetInstance().GetDeviceState();
#if WALI_ENABLE_MOTOR_WEB
        const auto motor = motor_web_.GetSnapshot();
        ApplyMotorNetworkPolicy();
        status.motor_busy = motor.busy;
        status.motor_fault = motor.fault || !motor.ready;
#endif
        auto& wifi = WifiManager::GetInstance();
        if (wifi.IsConnected())
            status.ip = wifi.GetIpAddress();
        const auto* app = esp_app_get_description();
        char identity[80];
        snprintf(identity, sizeof(identity), "v%s  %02x%02x%02x%02x", app->version,
                 app->app_elf_sha256[0], app->app_elf_sha256[1], app->app_elf_sha256[2],
                 app->app_elf_sha256[3]);
        status.firmware = identity;
        const bool online = SubboardLink().IsOnline();
        status.subboard_online = online;
        const auto network = SubboardLink().GetNetworkInfo();
        if (!online)
            status.subboard_ip = "副板离线";
        else if (!network.reported)
            status.subboard_ip = "等待上报";
        else if (network.mode == WALI_NET_OFFLINE)
            status.subboard_ip = "WiFi未连接";
        else
            status.subboard_ip = network.ip + (network.mode == WALI_NET_AP ? " (AP)" : "");
        status.subboard_fault = !online && esp_timer_get_time() > 10000000;
        status.subboard =
            online ? "副板在线" : (status.subboard_fault ? "副板离线：检查连接" : "副板连接中");
        status.subboard_brief = online ? "在线" : (status.subboard_fault ? "离线" : "连接中");
#if WALI_ENABLE_SERVO_WEB
        const auto servo = servo_web_.GetSnapshot();
        status.servo_fault = servo.fault || !servo.ready;
        status.servo_busy = servo.busy;
        if (!servo.ready) {
            status.servo = "舵机板未连接：检查供电";
            status.servo_brief = "未连接";
        } else if (servo.fault) {
            status.servo = "舵机通信故障：请检查";
            status.servo_brief = "故障";
        } else if (servo.inhibited) {
            status.servo = "舵机停用：固件升级中";
            status.servo_brief = "停用";
        } else if (servo.startup) {
            status.servo = servo.self_test_channel < 0
                               ? "舵机开机定位中"
                               : "舵机自检中 CH" + std::to_string(servo.self_test_channel);
            status.servo_brief = servo.self_test_channel < 0
                                     ? "定位中"
                                     : "自检" + std::to_string(servo.self_test_channel);
        } else if (servo.busy) {
            status.servo = "舵机指令执行中";
            status.servo_brief = "动作中";
        } else {
            unsigned active = 0;
            bool preset = true;
            for (const auto& channel : servo.channels) {
                if (channel.active) {
                    ++active;
                    preset &=
                        channel.referenced && channel.commanded_angle == channel.config.neutral;
                }
            }
            status.servo =
                active == 0 ? "舵机已停止" : (preset ? "舵机保持预设位置" : "舵机保持当前位置");
            status.servo_brief = active == 0 ? "停止" : (preset ? "就位" : "保持");
        }
#else
        status.servo = "舵机控制未启用";
        status.servo_brief = "未启用";
#endif
        return status;
    }

#if WALI_ENABLE_MOTOR_BENCH_TEST
    WaliMotorBench& MotorBench() {
        static WaliMotorBench bench;
        return bench;
    }

    void InitializeMotorBench() { (void)MotorBench(); }
#endif

#if WALI_ENABLE_SERVO_BENCH_TEST
    WaliServoBench& ServoBench() {
        static WaliServoBench bench;
        return bench;
    }

    void InitializeServoBench() { (void)ServoBench().Initialize(); }
#endif

    std::string RobotStatusJson() {
        cJSON* root = cJSON_CreateObject();
        if (!root)
            return {};
        cJSON* firmware = cJSON_AddObjectToObject(root, "firmware");
        cJSON* wifi_json = cJSON_AddObjectToObject(root, "wifi");
        cJSON* subboard = cJSON_AddObjectToObject(root, "subboard");
        cJSON* servo_json = cJSON_AddObjectToObject(root, "servo");
        cJSON* motor = cJSON_AddObjectToObject(root, "motor");
        cJSON* power = cJSON_AddObjectToObject(root, "power");
        if (!firmware || !wifi_json || !subboard || !servo_json || !motor || !power) {
            cJSON_Delete(root);
            return {};
        }
        cJSON_AddStringToObject(root, "board", "wali-main-v1");
        cJSON_AddNumberToObject(root, "uptime_s", esp_timer_get_time() / 1000000);
        cJSON_AddStringToObject(
            root, "assistant_state",
            DeviceStateMachine::GetStateName(Application::GetInstance().GetDeviceState()));
        const auto* app = esp_app_get_description();
        const auto* partition = esp_ota_get_running_partition();
        char sha[17]{};
        for (size_t i = 0; i < 8; ++i)
            snprintf(sha + i * 2, sizeof(sha) - i * 2, "%02x", app->app_elf_sha256[i]);
        cJSON_AddStringToObject(firmware, "version", app->version);
        cJSON_AddStringToObject(firmware, "sha", sha);
        cJSON_AddStringToObject(firmware, "partition", partition ? partition->label : "unknown");
        auto& wifi = WifiManager::GetInstance();
        const bool connected = wifi.IsConnected();
        cJSON_AddBoolToObject(wifi_json, "connected", connected);
        cJSON_AddStringToObject(wifi_json, "ip", connected ? wifi.GetIpAddress().c_str() : "");
        const bool online = SubboardLink().IsOnline();
        const auto network = SubboardLink().GetNetworkInfo();
        const bool reported = online && network.reported;
        const bool has_ip = reported && network.mode != WALI_NET_OFFLINE;
        cJSON_AddBoolToObject(subboard, "uart_online", online);
        cJSON_AddBoolToObject(subboard, "network_reported", reported);
        cJSON_AddStringToObject(subboard, "network_mode",
                                !reported                      ? "unknown"
                                : network.mode == WALI_NET_STA ? "sta"
                                : network.mode == WALI_NET_AP  ? "ap"
                                                               : "offline");
        cJSON_AddStringToObject(subboard, "ip", has_ip ? network.ip.c_str() : "");
        cJSON_AddBoolToObject(subboard, "display_feedback_available", false);
        cJSON_AddBoolToObject(servo_json, "enabled", WALI_ENABLE_SERVO_WEB);
        cJSON_AddBoolToObject(servo_json, "position_feedback_available", false);
#if WALI_ENABLE_SERVO_WEB
        const auto servo = servo_web_.GetSnapshot();
        cJSON_AddBoolToObject(servo_json, "ready", servo.ready);
        cJSON_AddBoolToObject(servo_json, "busy", servo.busy);
        cJSON_AddBoolToObject(servo_json, "fault", servo.fault);
        cJSON_AddBoolToObject(servo_json, "inhibited", servo.inhibited);
        cJSON_AddBoolToObject(servo_json, "startup", servo.startup);
        cJSON_AddNumberToObject(servo_json, "self_test_channel", servo.self_test_channel);
        unsigned active = 0, calibrated = 0;
        bool preset = true;
        for (const auto& channel : servo.channels) {
            calibrated += channel.config.calibrated;
            if (channel.active) {
                ++active;
                preset &= channel.referenced && channel.commanded_angle == channel.config.neutral;
            }
        }
        cJSON_AddNumberToObject(servo_json, "active_channels", active);
        cJSON_AddNumberToObject(servo_json, "calibrated_channels", calibrated);
        cJSON_AddStringToObject(servo_json, "commanded_pose",
                                servo.busy    ? "moving"
                                : active == 0 ? "stopped"
                                : preset      ? "preset"
                                              : "custom");
#endif
#if WALI_ENABLE_MOTOR_WEB
        const auto motor_state = motor_web_.GetSnapshot();
        cJSON_AddStringToObject(motor, "control_mode", "web_pwm");
        cJSON_AddBoolToObject(motor, "ready", motor_state.ready);
        cJSON_AddBoolToObject(motor, "busy", motor_state.busy);
        cJSON_AddBoolToObject(motor, "fault", motor_state.fault);
        cJSON_AddBoolToObject(motor, "inhibited", motor_state.inhibited);
        cJSON_AddNumberToObject(motor, "a", motor_state.a);
        cJSON_AddNumberToObject(motor, "b", motor_state.b);
        cJSON_AddNumberToObject(motor, "target_a", motor_state.target_a);
        cJSON_AddNumberToObject(motor, "target_b", motor_state.target_b);
#else
        cJSON_AddStringToObject(motor, "control_mode",
                                WALI_ENABLE_MOTOR_BENCH_TEST ? "bench_pwm" : "disabled");
#endif
        cJSON_AddBoolToObject(motor, "motion_feedback_available", false);
        cJSON_AddBoolToObject(power, "measurement_available", false);
#if WALI_ENABLE_SERVO_WEB && WALI_ENABLE_MOTOR_WEB
        cloud_control_.AddStatus(root);
#endif
        char* encoded = cJSON_PrintUnformatted(root);
        std::string result = encoded ? encoded : "";
        cJSON_free(encoded);
        cJSON_Delete(root);
        return result;
    }

    void InitializeTools() {
        auto& mcp = McpServer::GetInstance();
        mcp.AddTool("self.wali.get_status",
                    "查询瓦力整机当前状态、主副板 IP、固件版本、舵机连接/自检/忙碌/故障。"
                    "只读查询，不执行动作。舵机就绪和指令保持不代表机械位置或供电正常；"
                    "副板在线只代表 UART 心跳，不代表眼睛图片已显示。"
                    "未接入电量和电机反馈，不得推断电量或车轮实际运动。",
                    PropertyList(), [this](const PropertyList&) -> ToolResult {
                        auto json = RobotStatusJson();
                        if (json.empty())
                            return std::unexpected("状态查询内存不足，请稍后重试");
                        ESP_LOGI(kTag, "MCP get_status snapshot returned");
                        return ReturnValue{std::move(json)};
                    });
        mcp.AddTool("self.wali.set_expression",
                    "当用户明确要求切换瓦力双眼表情时调用。image_id 只能是 7、8、9、10；"
                    "这些编号没有预设情绪名称。表情保持 15 秒后恢复随对话状态自动切换。"
                    "返回已入队不代表副板已显示；可查询 self.wali.get_expression_status。",
                    PropertyList({Property("image_id", kPropertyTypeInteger, 7, 10)}),
                    [this](const PropertyList& properties) -> ToolResult {
                        const int image = properties["image_id"].value<int>();
                        if (!SubboardLink().RequestExpression(static_cast<uint8_t>(image))) {
                            return std::unexpected("副板离线，表情命令未入队");
                        }
                        ESP_LOGI(kTag, "MCP set_expression queued: IMAGE_%02d", image);
                        return ReturnValue{std::string("已入队 IMAGE_") + (image < 10 ? "0" : "") +
                                           std::to_string(image)};
                    });
        mcp.AddTool("self.wali.get_expression_status",
                    "查询瓦力副板是否在线，以及期望和已收到 ACK 的双眼图片编号。", PropertyList(),
                    [this](const PropertyList&) -> ReturnValue {
                        auto& link = SubboardLink();
                        auto image_name = [](uint8_t image) {
                            if (image == 0) {
                                return std::string("未知");
                            }
                            return std::string("IMAGE_") + (image < 10 ? "0" : "") +
                                   std::to_string(image);
                        };
                        return std::string(link.IsOnline() ? "副板在线" : "副板离线") +
                               "，期望=" + image_name(link.DesiredExpression()) +
                               "，ACK确认=" + image_name(link.ConfirmedExpression());
                    });
    }

    void RestoreDisplayBrightness() {
        Settings settings("display", false);
        int brightness = settings.GetInt("brightness", WALI_DISPLAY_DEFAULT_BRIGHTNESS);
        if (brightness < 1 || brightness > 100) {
            brightness = WALI_DISPLAY_DEFAULT_BRIGHTNESS;
        }
        GetBacklight()->SetBrightness(static_cast<uint8_t>(brightness));
    }

    void HoldMotorInputsLow() {
        constexpr gpio_num_t pins[] = {
            WALI_MOTOR_A_PWM, WALI_MOTOR_A_IN1, WALI_MOTOR_A_IN2,
            WALI_MOTOR_B_PWM, WALI_MOTOR_B_IN1, WALI_MOTOR_B_IN2,
        };
        uint64_t pin_mask = 0;
        for (auto pin : pins) {
            pin_mask |= 1ULL << pin;
            ESP_ERROR_CHECK(gpio_set_level(pin, 0));
        }
        gpio_config_t config = {};
        config.pin_bit_mask = pin_mask;
        config.mode = GPIO_MODE_OUTPUT;
        config.pull_up_en = GPIO_PULLUP_DISABLE;
        config.pull_down_en = GPIO_PULLDOWN_ENABLE;
        config.intr_type = GPIO_INTR_DISABLE;
        ESP_ERROR_CHECK(gpio_config(&config));
    }

    void InitializeButton() {
        boot_button_.OnClick([this]() {
            display_->CloseInfoPage();
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
            } else {
                app.ToggleChatState();
            }
        });
#if !WALI_ENABLE_BENCH_DIAGNOSTICS && !WALI_ENABLE_SERVO_BENCH_TEST && !WALI_ENABLE_MOTOR_BENCH_TEST
        boot_button_.OnLongPress([this]() {
            Application::GetInstance().Schedule([this]() { display_->ToggleInfoPage(); });
        });
#endif
#if WALI_ENABLE_BENCH_DIAGNOSTICS
        boot_button_.OnDoubleClick([this]() {
            ESP_LOGI(kTag, "BOOT double-click detected");
            auto& app = Application::GetInstance();
            app.Schedule([]() { Application::GetInstance().PlaySound(Lang::Sounds::OGG_POPUP); });
        });
        boot_button_.OnMultipleClick(
            [this]() {
                ESP_LOGI(kTag, "BOOT triple-click detected");
                static_cast<WaliSpeakerCodec*>(GetAudioCodec())->StartMicDiagnostic();
            },
            3);
        boot_button_.OnLongPress([this]() { SubboardLink().RequestNextExpression(); });
#endif
#if WALI_ENABLE_SERVO_BENCH_TEST
        boot_button_.OnDoubleClick([this]() { ServoBench().SelectNextChannel(); });
        boot_button_.OnMultipleClick([this]() { ServoBench().Stop(); }, 3);
        boot_button_.OnLongPress([this]() { ServoBench().StartSingleChannelTest(); });
#endif
    }

    void InitializeDisplay() {
        spi_bus_config_t bus = {};
        bus.mosi_io_num = WALI_DISPLAY_MOSI;
        bus.miso_io_num = GPIO_NUM_NC;
        bus.sclk_io_num = WALI_DISPLAY_CLK;
        bus.quadwp_io_num = GPIO_NUM_NC;
        bus.quadhd_io_num = GPIO_NUM_NC;
        bus.max_transfer_sz = WALI_DISPLAY_WIDTH * WALI_DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO));

        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = WALI_DISPLAY_CS;
        io_config.dc_gpio_num = WALI_DISPLAY_DC;
        io_config.spi_mode = WALI_DISPLAY_SPI_MODE;
        io_config.pclk_hz = WALI_DISPLAY_SPI_CLOCK_HZ;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;

        esp_lcd_panel_io_handle_t panel_io = nullptr;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = WALI_DISPLAY_RST;
        panel_config.rgb_ele_order = WALI_DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;

        esp_lcd_panel_handle_t panel = nullptr;
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
        ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, WALI_DISPLAY_INVERT_COLOR));
        ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(panel, WALI_DISPLAY_SWAP_XY));
        ESP_ERROR_CHECK(esp_lcd_panel_mirror(panel, WALI_DISPLAY_MIRROR_X, WALI_DISPLAY_MIRROR_Y));
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

        display_ = new WaliStatusDisplay(panel_io, panel, WALI_DISPLAY_WIDTH, WALI_DISPLAY_HEIGHT,
                                         WALI_DISPLAY_OFFSET_X, WALI_DISPLAY_OFFSET_Y,
                                         WALI_DISPLAY_MIRROR_X, WALI_DISPLAY_MIRROR_Y,
                                         WALI_DISPLAY_SWAP_XY);
    }
};

}  // namespace

DECLARE_BOARD(WaliMainBoard);
