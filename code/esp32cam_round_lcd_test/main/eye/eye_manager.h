#pragma once

#include <cstddef>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace eye {
constexpr size_t kMaxSequenceImages = 20;
struct SequenceState {
  bool active = false;
  bool loop = true;
  uint8_t ids[kMaxSequenceImages]{};
  uint8_t count = 0;
  uint8_t index = 0;
  uint16_t interval_ms = 2400;
  uint16_t rotation_dps = 0;
  bool morph = false;
  uint8_t morph_progress = 0;
  uint16_t angle = 0;
  uint32_t rendered_frames = 0;
  uint32_t revision = 0;
};
bool StartSequence(const uint8_t *ids, size_t count, unsigned interval_ms,
                   bool loop, unsigned rotation_dps = 0, bool morph = false);
void StopSequence();
SequenceState GetSequenceState();
// Sharingan-only playback. UART commands are drained without changing the eyes.
void RunManager(QueueHandle_t commands);
} // namespace eye
