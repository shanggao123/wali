#ifndef WALI_MAIN_V1_SPEAKER_CODEC_H_
#define WALI_MAIN_V1_SPEAKER_CODEC_H_

#include "audio_codec.h"
#include "config.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

#include <driver/i2s_std.h>
#include <esp_check.h>
#include <esp_log.h>

// Independent I2S channels for PCM5102 playback and INMP441 capture.
class WaliSpeakerCodec : public AudioCodec {
public:
    WaliSpeakerCodec() {
        duplex_ = false;
        input_sample_rate_ = 16000;
        output_sample_rate_ = 48000;

        i2s_chan_config_t channel_config = I2S_CHANNEL_DEFAULT_CONFIG(0, I2S_ROLE_MASTER);
        ESP_ERROR_CHECK(i2s_new_channel(&channel_config, &tx_handle_, nullptr));

        i2s_std_config_t config = {};
        config.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000U);
        config.slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
        config.gpio_cfg.mclk = I2S_GPIO_UNUSED;
        config.gpio_cfg.bclk = WALI_SPEAKER_BCLK;
        config.gpio_cfg.ws = WALI_SPEAKER_LRCK;
        config.gpio_cfg.dout = WALI_SPEAKER_DIN;
        config.gpio_cfg.din = I2S_GPIO_UNUSED;
        ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx_handle_, &config));

        i2s_chan_config_t mic_channel_config = I2S_CHANNEL_DEFAULT_CONFIG(1, I2S_ROLE_MASTER);
        ESP_ERROR_CHECK(i2s_new_channel(&mic_channel_config, nullptr, &rx_handle_));
        i2s_std_config_t mic_config = {};
        mic_config.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(16000U);
        mic_config.slot_cfg =
            I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO);
        mic_config.slot_cfg.slot_mask = I2S_STD_SLOT_RIGHT;
        mic_config.gpio_cfg.mclk = I2S_GPIO_UNUSED;
        mic_config.gpio_cfg.bclk = WALI_MIC_SCK;
        mic_config.gpio_cfg.ws = WALI_MIC_WS;
        mic_config.gpio_cfg.dout = I2S_GPIO_UNUSED;
        mic_config.gpio_cfg.din = WALI_MIC_SD;
        ESP_ERROR_CHECK(i2s_channel_init_std_mode(rx_handle_, &mic_config));
        ESP_LOGI("WaliSpeakerCodec",
                 "PCM5102 48 kHz output; INMP441 16 kHz right-slot input ready");
    }

    ~WaliSpeakerCodec() override {
        if (input_enabled_) {
            i2s_channel_disable(rx_handle_);
        }
        i2s_del_channel(rx_handle_);
        if (output_enabled_) {
            i2s_channel_disable(tx_handle_);
        }
        i2s_del_channel(tx_handle_);
    }

    void EnableOutput(bool enable) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (enable == output_enabled_) {
            return;
        }
        ESP_ERROR_CHECK(enable ? i2s_channel_enable(tx_handle_) : i2s_channel_disable(tx_handle_));
        AudioCodec::EnableOutput(enable);
    }

    void EnableInput(bool enable) override {
        std::lock_guard<std::mutex> lock(input_mutex_);
        if (enable == input_enabled_) {
            return;
        }
        ESP_ERROR_CHECK(enable ? i2s_channel_enable(rx_handle_) : i2s_channel_disable(rx_handle_));
        AudioCodec::EnableInput(enable);
    }

#if WALI_ENABLE_BENCH_DIAGNOSTICS
    void StartMicDiagnostic() {
        if (diagnostic_running_.exchange(true)) {
            ESP_LOGW("WaliSpeakerCodec", "Microphone diagnostic already running");
            return;
        }
        if (xTaskCreate(MicDiagnosticTask, "wali_mic_test", 4096, this, 5, nullptr) != pdPASS) {
            diagnostic_running_ = false;
            ESP_LOGE("WaliSpeakerCodec", "Failed to start microphone diagnostic task");
        }
    }
#endif

protected:
    int Read(int16_t* dest, int samples) override {
        std::lock_guard<std::mutex> lock(input_mutex_);
        if (!input_enabled_ || samples <= 0) {
            return 0;
        }
        mic_buffer_.resize(samples);
        size_t bytes_read = 0;
        const esp_err_t read_error = i2s_channel_read(
            rx_handle_, mic_buffer_.data(), mic_buffer_.size() * sizeof(int32_t), &bytes_read, 200);
        if (read_error != ESP_OK) {
#if WALI_ENABLE_BENCH_DIAGNOSTICS
            const uint32_t now = esp_log_timestamp();
            if (now - last_mic_log_ms_ >= 2000) {
                ESP_LOGW("WaliSpeakerCodec", "INMP441 read error: %s, bytes=%u",
                         esp_err_to_name(read_error), unsigned(bytes_read));
                last_mic_log_ms_ = now;
            }
#endif
            return 0;
        }
        const int count = bytes_read / sizeof(int32_t);
#if WALI_ENABLE_BENCH_DIAGNOSTICS
        int peak = 0;
#endif
        for (int i = 0; i < count; ++i) {
            // INMP441's signed 24-bit sample is left-aligned in the 32-bit I2S slot.
            dest[i] = static_cast<int16_t>(mic_buffer_[i] >> 16);
#if WALI_ENABLE_BENCH_DIAGNOSTICS
            peak = std::max(peak, std::abs(static_cast<int>(dest[i])));
#endif
        }
#if WALI_ENABLE_BENCH_DIAGNOSTICS
        mic_peak_max_ = std::max(mic_peak_max_, peak);
        const uint32_t now = esp_log_timestamp();
        if (now - last_mic_log_ms_ >= 2000) {
            ESP_LOGI("WaliSpeakerCodec", "INMP441 right-slot peak=%d (0..32768)", mic_peak_max_);
            last_mic_log_ms_ = now;
            mic_peak_max_ = 0;
        }
#endif
        return count;
    }

    int Write(const int16_t* data, int samples) override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!output_enabled_ || samples <= 0) {
            return 0;
        }

        stereo_buffer_.resize(samples * 2);
        // Keep the verified 30% cap until the amplifier gain is calibrated.
        const int volume = std::clamp(output_volume_, 0, 30);
        for (int i = 0; i < samples; ++i) {
            const int32_t value =
                static_cast<int32_t>(static_cast<int64_t>(data[i]) * volume * 65536 / 100);
            stereo_buffer_[i * 2] = value;
            stereo_buffer_[i * 2 + 1] = value;
        }
        size_t bytes_written = 0;
        ESP_ERROR_CHECK(i2s_channel_write(tx_handle_, stereo_buffer_.data(),
                                          stereo_buffer_.size() * sizeof(int32_t), &bytes_written,
                                          portMAX_DELAY));
#if WALI_ENABLE_BENCH_DIAGNOSTICS
        const uint32_t now = esp_log_timestamp();
        if (now - last_output_log_ms_ >= 2000) {
            int peak = 0;
            for (int i = 0; i < samples; ++i)
                peak = std::max(peak, std::abs(int(data[i])));
            ESP_LOGI("WaliSpeakerCodec", "PCM5102 output: frames=%u peak=%d volume=%d",
                     unsigned(bytes_written / 8), peak, volume);
            last_output_log_ms_ = now;
        }
#endif
        return bytes_written / (sizeof(int32_t) * 2);
    }

private:
#if WALI_ENABLE_BENCH_DIAGNOSTICS
    static void MicDiagnosticTask(void* arg) {
        auto* codec = static_cast<WaliSpeakerCodec*>(arg);
        codec->RunMicDiagnostic();
        codec->diagnostic_running_ = false;
        vTaskDelete(nullptr);
    }

    void RunMicDiagnostic() {
        std::lock_guard<std::mutex> lock(input_mutex_);
        if (input_enabled_) {
            ESP_LOGW("WaliSpeakerCodec", "Microphone is in use; diagnostic skipped");
            return;
        }
        esp_err_t err = i2s_channel_enable(rx_handle_);
        if (err != ESP_OK) {
            ESP_LOGE("WaliSpeakerCodec", "Cannot enable microphone diagnostic: %s",
                     esp_err_to_name(err));
            return;
        }

        ESP_LOGI("WaliSpeakerCodec", "Microphone diagnostic started (right slot, 6 s)");
        const uint32_t start = esp_log_timestamp();
        uint32_t next_log = start + 1000;
        int peak = 0;
        int frames = 0;
        int64_t absolute_sum = 0;
        int32_t buffer[320];
        while (esp_log_timestamp() - start < 6000) {
            size_t bytes_read = 0;
            err = i2s_channel_read(rx_handle_, buffer, sizeof(buffer), &bytes_read, 200);
            if (err == ESP_OK) {
                const int count = bytes_read / sizeof(int32_t);
                frames += count;
                for (int i = 0; i < count; ++i) {
                    const int sample = static_cast<int16_t>(buffer[i] >> 16);
                    const int magnitude = std::abs(sample);
                    peak = std::max(peak, magnitude);
                    absolute_sum += magnitude;
                }
            }
            const uint32_t now = esp_log_timestamp();
            if (now >= next_log) {
                const int mean_abs = frames > 0 ? absolute_sum / frames : 0;
                ESP_LOGI("WaliSpeakerCodec",
                         "Microphone test: frames=%d peak=%d mean_abs=%d (16-bit)", frames, peak,
                         mean_abs);
                frames = 0;
                peak = 0;
                absolute_sum = 0;
                next_log = now + 1000;
            }
        }
        ESP_ERROR_CHECK(i2s_channel_disable(rx_handle_));
        ESP_LOGI("WaliSpeakerCodec", "Microphone diagnostic finished");
    }
#endif

    std::mutex mutex_;
    std::mutex input_mutex_;
#if WALI_ENABLE_BENCH_DIAGNOSTICS
    std::atomic<bool> diagnostic_running_{false};
#endif
    std::vector<int32_t> stereo_buffer_;
    std::vector<int32_t> mic_buffer_;
#if WALI_ENABLE_BENCH_DIAGNOSTICS
    uint32_t last_mic_log_ms_ = 0;
    uint32_t last_output_log_ms_ = 0;
    int mic_peak_max_ = 0;
#endif
};

#endif  // WALI_MAIN_V1_SPEAKER_CODEC_H_
