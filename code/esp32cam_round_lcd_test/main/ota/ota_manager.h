#pragma once

#include <cstddef>
#include <cstdint>
#include "esp_ota_ops.h"

namespace ota {
// The HTTP page currently supplies bytes; a future HTTPS client can reuse
// this class without changing image validation or boot selection.
class FirmwareUpdate {
 public:
  bool Begin(size_t image_size);
  bool Write(const uint8_t* bytes, size_t size);
  bool Finish();
  void Abort();

 private:
  esp_ota_handle_t handle_{};
  const esp_partition_t* target_{};
  bool open_{};
};

// Called after display and web services start successfully.
bool ValidateRunningApplication();
}  // namespace ota
