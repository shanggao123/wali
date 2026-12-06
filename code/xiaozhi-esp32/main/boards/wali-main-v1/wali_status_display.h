#ifndef WALI_MAIN_V1_STATUS_DISPLAY_H_
#define WALI_MAIN_V1_STATUS_DISPLAY_H_

#include <esp_app_desc.h>
#include <functional>
#include <string>
#include <utility>
#include "config.h"
#include "device_state.h"
#include "display/lcd_display.h"
#include "wali_idle_backlight.h"
#include "wali_status_font.h"

// Local presentation: chat and notifications keep their original labels.
class WaliStatusDisplay : public SpiLcdDisplay {
public:
    struct Status {
        std::string servo, subboard, servo_brief, subboard_brief, ip, subboard_ip, firmware;
        DeviceState device_state = kDeviceStateStarting;
        bool servo_fault = false, subboard_fault = false;
        bool servo_busy = false, subboard_online = false;
        bool motor_busy = false, motor_fault = false;
    };
    using SpiLcdDisplay::SpiLcdDisplay;
    void SetStatusProvider(std::function<Status()> provider) { provider_ = std::move(provider); }
    void SetIdleDimCallback(std::function<void(bool)> callback) {
        idle_dim_callback_ = std::move(callback);
    }

    void SetupUI() override {
        SpiLcdDisplay::SetupUI();
        DisplayLockGuard lock(this);
        if (!lock || servo_card_ || !status_bar_)
            return;
        auto* screen = lv_obj_get_parent(status_bar_);
        servo_card_ = Card(screen, 12, 36, 104, 24, 12);
        subboard_card_ = Card(screen, 124, 36, 104, 24, 12);
        servo_dot_ = Card(servo_card_, 8, 9, 6, 6, 3);
        subboard_dot_ = Card(subboard_card_, 8, 9, 6, 6, 3);
        servo_label_ = Label(servo_card_, "舵机 连接中", 20, 3, 80, &kWaliStatusFont);
        subboard_label_ = Label(subboard_card_, "副板 连接中", 20, 3, 80, &kWaliStatusFont);
        if (emoji_box_)
            lv_obj_align(emoji_box_, LV_ALIGN_CENTER, 0, 8);
        home_hint_ = Label(screen, "长按 BOOT 查看信息", 12, 181, 216, &kWaliStatusFont);
        lv_obj_set_style_text_align(home_hint_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_flag(home_hint_, LV_OBJ_FLAG_HIDDEN);
        fault_card_ = Card(screen, 12, 173, 216, 26, 8);
        fault_label_ = Label(fault_card_, "", 8, 4, 200, &kWaliStatusFont);
        lv_label_set_long_mode(fault_label_, LV_LABEL_LONG_SCROLL_CIRCULAR);
        lv_obj_add_flag(fault_card_, LV_OBJ_FLAG_HIDDEN);
        info_page_ = Card(screen, 0, 32, 240, 208, 0);
        info_title_ = Label(info_page_, "设备信息", 14, 7, 120, &kWaliStatusFont);
        info_brand_ = Label(info_page_, "WALI / MAIN", 143, 7, 86, &font_noto_sans_basic_14_1);
        const char* headings[] = {"主板IP", "副板IP", "网页", "版本"};
        for (int i = 0; i < 4; ++i) {
            info_cards_[i] = Card(info_page_, 12, 30 + 38 * i, 216, 34, 9);
            info_headings_[i] = Label(info_cards_[i], headings[i], 10, 8, 58, &kWaliStatusFont);
            info_values_[i] = Label(info_cards_[i], "--", 70, 8, 136, &kWaliStatusFont);
            lv_label_set_long_mode(info_values_[i], LV_LABEL_LONG_SCROLL_CIRCULAR);
        }
        info_hint_ = Label(info_page_, "长按返回 / 20秒自动返回", 12, 183, 216, &kWaliStatusFont);
        lv_obj_set_style_text_align(info_hint_, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_add_flag(info_page_, LV_OBJ_FLAG_HIDDEN);
        upgrade_page_ = Card(screen, 0, 32, 240, 208, 0);
        upgrade_card_ = Card(upgrade_page_, 12, 12, 216, 177, 14);
        upgrade_title_ = Label(upgrade_card_, "固件升级", 16, 14, 184, &kWaliStatusFont);
        upgrade_percent_ = Label(upgrade_card_, "0%", 16, 43, 184, &font_noto_sans_basic_16_4);
        upgrade_bar_ = lv_bar_create(upgrade_card_);
        lv_obj_set_pos(upgrade_bar_, 16, 78);
        lv_obj_set_size(upgrade_bar_, 184, 8);
        lv_bar_set_range(upgrade_bar_, 0, 100);
        upgrade_detail_ = Label(upgrade_card_, "", 16, 101, 184, &kWaliStatusFont);
        lv_label_set_long_mode(upgrade_detail_, LV_LABEL_LONG_WRAP);
        upgrade_hint_ = Label(upgrade_card_, "保持供电", 16, 147, 184, &kWaliStatusFont);
        lv_obj_add_flag(upgrade_page_, LV_OBJ_FLAG_HIDDEN);
        ApplyPalette();
        RefreshPill(servo_card_, servo_dot_, servo_label_, "舵机 连接中", 1);
        RefreshPill(subboard_card_, subboard_dot_, subboard_label_, "副板 连接中", 1);
    }

    void ToggleInfoPage() {
        WakeDisplay();
        if (!provider_ || !IsSetupUICalled())
            return;
        const auto status = provider_();
        DisplayLockGuard lock(this);
        if (!lock || !info_page_)
            return;
        if (upgrade_visible_) {
            if (!upgrade_busy_)
                HideUpgrade();
            return;
        }
        if (info_visible_)
            HideInfo();
        else if (status.device_state == kDeviceStateIdle &&
                 lv_obj_has_flag(notification_label_, LV_OBJ_FLAG_HIDDEN)) {
            RefreshInfo(status);
            info_visible_ = true;
            info_deadline_us_ = esp_timer_get_time() + 20000000;
            lv_obj_remove_flag(info_page_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    void CloseInfoPage() {
        DisplayLockGuard lock(this);
        if (lock) {
            WakeDisplayLocked();
            HideInfo();
        }
    }
    void ShowUpgrade(const std::string& phase, int percent, const std::string& reason) {
        DisplayLockGuard lock(this);
        if (!lock || !upgrade_page_)
            return;
        WakeDisplayLocked();
        HideInfo();
        upgrade_busy_ = phase != "failed" && phase != "success";
        upgrade_visible_ = true;
        upgrade_deadline_us_ = esp_timer_get_time() + 15000000;
        std::string title = "固件升级", detail = "正在下载并写入", hint = "保持供电，请勿断电";
        if (phase == "validating")
            detail = "正在校验固件";
        else if (phase == "rebooting")
            detail = "校验完成，正在重启";
        else if (phase == "boot_check")
            detail = "正在确认新固件启动";
        else if (phase == "success") {
            title = "升级成功";
            const auto* app = esp_app_get_description();
            char version[64];
            snprintf(version, sizeof(version), "v%s\n%02x%02x%02x%02x", app->version,
                     app->app_elf_sha256[0], app->app_elf_sha256[1], app->app_elf_sha256[2],
                     app->app_elf_sha256[3]);
            detail = version;
            hint = "15秒后自动返回";
        } else if (phase == "failed") {
            title = "升级失败";
            detail = reason == "http_connect"       ? "连接固件服务器失败"
                     : reason == "http_status"      ? "服务器响应异常"
                     : reason == "interrupted"      ? "传输中断，请重新升级"
                     : reason == "memory"           ? "内存不足"
                     : reason == "image_size"       ? "固件大小不符合要求"
                     : reason == "wrong_board"      ? "固件与主板不匹配"
                     : reason == "image_validation" ? "固件校验失败"
                     : reason == "rollback"         ? "新固件未通过启动验证"
                     : reason == "boot_select"      ? "无法设置启动固件"
                                                    : "固件写入失败";
            hint = "保留原固件，可重新升级";
        }
        SetText(upgrade_title_, title);
        SetText(upgrade_percent_, phase == "failed" ? "!" : std::to_string(percent) + "%");
        SetText(upgrade_detail_, detail);
        SetText(upgrade_hint_, hint);
        lv_bar_set_value(upgrade_bar_, percent, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(
            upgrade_bar_, lv_color_hex(phase == "failed" ? 0xc74b45 : 0x228b70), LV_PART_INDICATOR);
        lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(upgrade_page_, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(upgrade_page_);
    }
    void DismissUpgradeResult() {
        DisplayLockGuard lock(this);
        if (lock && !upgrade_busy_)
            HideUpgrade();
    }
    using SpiLcdDisplay::ShowNotification;
    void ShowNotification(const char* text, int duration_ms = 3000) override {
        CloseInfoPage();
        SpiLcdDisplay::ShowNotification(text, duration_ms);
    }
    void SetChatMessage(const char* role, const char* content) override {
        if (content && *content)
            CloseInfoPage();
        SpiLcdDisplay::SetChatMessage(role, content);
    }
    void SetTheme(Theme* theme) override {
        SpiLcdDisplay::SetTheme(theme);
        DisplayLockGuard lock(this);
        if (lock && servo_card_)
            ApplyPalette();
        if (lock)
            WakeDisplayLocked();
    }
    void UpdateStatusBar(bool update_all = false) override {
        SpiLcdDisplay::UpdateStatusBar(update_all);
        if (!provider_ || !IsSetupUICalled())
            return;
        const auto status = provider_();
        DisplayLockGuard lock(this);
        if (!lock || !servo_card_)
            return;
        if (upgrade_visible_ && !upgrade_busy_ && esp_timer_get_time() >= upgrade_deadline_us_)
            HideUpgrade();
        RefreshPill(servo_card_, servo_dot_, servo_label_, "舵机 " + status.servo_brief,
                    status.servo_fault ? 2 : (status.servo_busy ? 1 : 0));
        RefreshPill(subboard_card_, subboard_dot_, subboard_label_, "副板 " + status.subboard_brief,
                    status.subboard_fault ? 2 : (status.subboard_online ? 0 : 1));
        std::string fault;
        if (status.servo_fault)
            fault = status.servo;
        if (status.subboard_fault)
            fault += (fault.empty() ? "" : " / ") + status.subboard;
        if (status.motor_fault)
            fault += (fault.empty() ? "" : " / ") + std::string("电机控制故障");
        SetText(fault_label_, fault);
        if (fault.empty())
            lv_obj_add_flag(fault_card_, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_remove_flag(fault_card_, LV_OBJ_FLAG_HIDDEN);
        const bool show_hint =
            status.device_state == kDeviceStateIdle && fault.empty() && bottom_bar_ &&
            (status.motor_busy || lv_obj_has_flag(bottom_bar_, LV_OBJ_FLAG_HIDDEN));
        SetText(home_hint_, status.motor_busy ? "电机输出中" : "长按 BOOT 查看信息");
        if (show_hint)
            lv_obj_remove_flag(home_hint_, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(home_hint_, LV_OBJ_FLAG_HIDDEN);
        if (info_visible_) {
            if (status.device_state != kDeviceStateIdle ||
                esp_timer_get_time() >= info_deadline_us_)
                HideInfo();
            else
                RefreshInfo(status);
        }
        const bool idle_allowed = status.device_state == kDeviceStateIdle && !status.servo_busy &&
                                  !status.motor_busy && !status.motor_fault &&
                                  !status.servo_fault && !status.subboard_fault && !info_visible_ &&
                                  !upgrade_visible_ &&
                                  lv_obj_has_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);
        if (idle_dim_callback_)
            idle_dim_callback_(idle_timer_.ShouldDim(esp_timer_get_time(), idle_allowed));
    }

private:
    std::function<void(bool)> idle_dim_callback_;
    WaliScreenIdleTimer idle_timer_{uint64_t{WALI_DISPLAY_IDLE_TIMEOUT_MS} * 1000};
    void WakeDisplayLocked() {
        idle_timer_.Touch(esp_timer_get_time());
        if (idle_dim_callback_)
            idle_dim_callback_(false);
    }
    void WakeDisplay() {
        DisplayLockGuard lock(this);
        if (lock)
            WakeDisplayLocked();
    }
    std::function<Status()> provider_;
    lv_obj_t *servo_card_ = nullptr, *subboard_card_ = nullptr;
    lv_obj_t *servo_dot_ = nullptr, *subboard_dot_ = nullptr;
    lv_obj_t *servo_label_ = nullptr, *subboard_label_ = nullptr;
    lv_obj_t *fault_card_ = nullptr, *fault_label_ = nullptr;
    lv_obj_t* home_hint_ = nullptr;
    lv_obj_t *info_page_ = nullptr, *info_title_ = nullptr, *info_brand_ = nullptr,
             *info_hint_ = nullptr;
    lv_obj_t* info_cards_[4]{};
    lv_obj_t* info_headings_[4]{};
    lv_obj_t* info_values_[4]{};
    bool info_visible_ = false, dark_ = false;
    int64_t info_deadline_us_ = 0;
    lv_obj_t *upgrade_page_ = nullptr, *upgrade_card_ = nullptr, *upgrade_title_ = nullptr,
             *upgrade_percent_ = nullptr, *upgrade_bar_ = nullptr, *upgrade_detail_ = nullptr,
             *upgrade_hint_ = nullptr;
    bool upgrade_visible_ = false, upgrade_busy_ = false;
    int64_t upgrade_deadline_us_ = 0;

    static lv_obj_t* Card(lv_obj_t* parent, int x, int y, int w, int h, int radius) {
        auto* card = lv_obj_create(parent);
        lv_obj_set_pos(card, x, y);
        lv_obj_set_size(card, w, h);
        lv_obj_set_style_border_width(card, 0, 0);
        lv_obj_set_style_radius(card, radius, 0);
        lv_obj_set_style_pad_all(card, 0, 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);
        return card;
    }
    static lv_obj_t* Label(lv_obj_t* parent, const char* text, int x, int y, int width,
                           const lv_font_t* font) {
        auto* label = lv_label_create(parent);
        lv_obj_set_pos(label, x, y);
        lv_obj_set_width(label, width);
        lv_obj_set_style_text_font(label, font, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
        lv_label_set_text(label, text);
        return label;
    }
    static void SetText(lv_obj_t* label, const std::string& text) {
        if (text != lv_label_get_text(label))
            lv_label_set_text(label, text.c_str());
    }
    void RefreshPill(lv_obj_t* card, lv_obj_t* dot, lv_obj_t* label, const std::string& text,
                     int tone) {
        SetText(label, text);
        const uint32_t accent = tone == 2 ? 0xc74b45 : (tone == 1 ? 0xb97b20 : 0x228b70);
        const uint32_t bg =
            tone == 2 ? (dark_ ? 0x39242a : 0xffede9) : (dark_ ? 0x202c34 : 0xeef3f5);
        lv_obj_set_style_bg_color(card, lv_color_hex(bg), 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(accent), 0);
        lv_obj_set_style_text_color(label, lv_color_hex(dark_ ? 0xe8eff2 : 0x33434b), 0);
    }
    void ApplyPalette() {
        dark_ = current_theme_ && current_theme_->name() == "dark";
        const auto bg = lv_color_hex(dark_ ? 0x121b24 : 0xf4f7f8);
        const auto card = lv_color_hex(dark_ ? 0x202c38 : 0xffffff);
        const auto text = lv_color_hex(dark_ ? 0xe8eff2 : 0x263841);
        const auto muted = lv_color_hex(dark_ ? 0x94a7b6 : 0x647983);
        lv_obj_set_style_bg_color(info_page_, bg, 0);
        lv_obj_set_style_text_color(info_title_, text, 0);
        for (int i = 0; i < 4; ++i) {
            lv_obj_set_style_bg_color(info_cards_[i], card, 0);
            lv_obj_set_style_text_color(info_headings_[i], muted, 0);
            lv_obj_set_style_text_color(info_values_[i], text, 0);
        }
        lv_obj_set_style_text_color(info_brand_, muted, 0);
        lv_obj_set_style_text_color(info_hint_, muted, 0);
        lv_obj_set_style_text_color(home_hint_, muted, 0);
        lv_obj_set_style_bg_color(upgrade_page_, bg, 0);
        lv_obj_set_style_bg_color(upgrade_card_, card, 0);
        lv_obj_set_style_text_color(upgrade_title_, text, 0);
        lv_obj_set_style_text_color(upgrade_percent_, text, 0);
        lv_obj_set_style_text_color(upgrade_detail_, text, 0);
        lv_obj_set_style_text_color(upgrade_hint_, muted, 0);
        lv_obj_set_style_bg_color(fault_card_, lv_color_hex(dark_ ? 0x39242a : 0xffede9), 0);
        lv_obj_set_style_text_color(fault_label_, lv_color_hex(dark_ ? 0xffaaa0 : 0xad3934), 0);
    }
    void RefreshInfo(const Status& status) {
        SetText(info_values_[0], status.ip.empty() ? "--" : status.ip);
        SetText(info_values_[1], status.subboard_ip);
        SetText(info_values_[2], status.ip.empty() ? "--" : status.ip + ":8080");
        SetText(info_values_[3], status.firmware);
    }
    void HideInfo() {
        if (info_page_)
            lv_obj_add_flag(info_page_, LV_OBJ_FLAG_HIDDEN);
        info_visible_ = false;
    }
    void HideUpgrade() {
        if (upgrade_page_)
            lv_obj_add_flag(upgrade_page_, LV_OBJ_FLAG_HIDDEN);
        upgrade_visible_ = false;
    }
};
#endif  // WALI_MAIN_V1_STATUS_DISPLAY_H_
