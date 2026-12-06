#include "eye/eye_manager.h"
#include "esp_log.h"
#include "eye/eye_player.h"
#include "eye/sharingan_catalog.h"
#include "freertos/task.h"
#include "mainboard/mainboard_comm.h"
#include <mutex>

namespace eye {
namespace {
std::mutex sequence_mutex;
SequenceState requested_sequence;
} // namespace

bool StartSequence(const uint8_t *ids, size_t count, unsigned interval_ms,
                   bool loop, unsigned rotation_dps, bool morph) {
  if (!ids || count == 0 || count > kMaxSequenceImages || interval_ms < 100 ||
      interval_ms > 5000 || rotation_dps > 720)
    return false;
  for (size_t i = 0; i < count; ++i)
    if (ids[i] < kFirstSharingan || ids[i] > kLastSharingan)
      return false;
  std::lock_guard<std::mutex> lock(sequence_mutex);
  requested_sequence.active = true;
  requested_sequence.loop = loop;
  requested_sequence.count = count;
  requested_sequence.index = 0;
  requested_sequence.interval_ms = interval_ms;
  requested_sequence.rotation_dps = rotation_dps;
  (void)morph;
  requested_sequence.morph = true;
  requested_sequence.morph_progress = 0;
  requested_sequence.angle = 0;
  requested_sequence.rendered_frames = 0;
  for (size_t i = 0; i < count; ++i)
    requested_sequence.ids[i] = ids[i];
  ++requested_sequence.revision;
  ESP_LOGI("WaliEyeManager", "Sequence queued: count=%u interval=%u loop=%u",
           unsigned(count), interval_ms, loop);
  return true;
}

void StopSequence() {
  std::lock_guard<std::mutex> lock(sequence_mutex);
  requested_sequence.active = false;
  ++requested_sequence.revision;
}

SequenceState GetSequenceState() {
  std::lock_guard<std::mutex> lock(sequence_mutex);
  return requested_sequence;
}

void RunManager(QueueHandle_t commands) {
  uint32_t sequence_started = 0;
  uint32_t next_render = 0;
  uint32_t revision = 0;
  bool has_frame = false;
  SequenceState sequence;
  while (true) {
    // Keep UART responsive, but do not display mainboard expressions in this
    // mode.
    mainboard::EyeCommand ignored{};
    xQueueReceive(commands, &ignored, pdMS_TO_TICKS(20));
    const uint32_t now = esp_log_timestamp();
    const auto requested = GetSequenceState();
    if (requested.revision != revision) {
      sequence = requested;
      revision = requested.revision;
      sequence_started = now;
      next_render = now;
    }
    if (!sequence.active) {
      if (!has_frame)
        has_frame = ShowSharinganMorph(11, 11, 0, 0);
      continue; // Paused and finished playback retain the last Sharingan frame.
    }
    const uint32_t elapsed = now - sequence_started;
    const uint32_t cycle_ms = uint32_t(sequence.interval_ms) * sequence.count;
    if (!sequence.loop && elapsed >= cycle_ms) {
      std::lock_guard<std::mutex> lock(sequence_mutex);
      if (requested_sequence.revision == revision) {
        requested_sequence.active = false;
        ++requested_sequence.revision;
      }
      continue;
    }
    if (static_cast<int32_t>(now - next_render) < 0)
      continue;
    const uint32_t phase = elapsed % cycle_ms;
    const unsigned index = phase / sequence.interval_ms;
    const unsigned next =
        index + 1 < sequence.count ? index + 1 : (sequence.loop ? 0 : index);
    const unsigned linear =
        (phase % sequence.interval_ms) * 255 / sequence.interval_ms;
    const unsigned progress = linear * linear * (765 - 2 * linear) / 65025;
    const unsigned angle =
        (uint64_t(elapsed) * sequence.rotation_dps / 1000) % 360;
    if (!ShowSharinganMorph(sequence.ids[index], sequence.ids[next], progress,
                            angle)) {
      ESP_LOGE("WaliEyeManager", "Sharingan render failed");
      StopSequence();
      continue;
    }
    has_frame = true;
    {
      std::lock_guard<std::mutex> lock(sequence_mutex);
      if (requested_sequence.revision == revision) {
        requested_sequence.index = index;
        requested_sequence.morph_progress = progress;
        requested_sequence.angle = angle;
        ++requested_sequence.rendered_frames;
      }
    }
    next_render = now + 60;
  }
}
} // namespace eye
