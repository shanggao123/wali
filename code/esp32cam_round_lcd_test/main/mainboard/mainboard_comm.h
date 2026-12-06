#pragma once

#include <cstdint>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

namespace mainboard {
struct EyeCommand {
  unsigned image_id;
  uint16_t ttl_ms;
};
// Queue length must be one: latest expression wins, matching protocol v1 ACK semantics.
void Start(QueueHandle_t eye_commands, bool (*eye_available)(unsigned));
}  // namespace mainboard
