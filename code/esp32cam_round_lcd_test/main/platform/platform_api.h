#pragma once

#include <cstdint>

namespace platform {
// Configuration is supplied by a future provisioning module, never compiled
// into the firmware. Empty fields mean the service remains disabled.
struct Settings {
  const char* broker_uri;
  const char* device_id;
  const char* username;
  const char* password;
  const char* upload_url;
};

struct Status {
  bool mainboard_online;
  bool wifi_online;
  bool broker_online;
  unsigned current_eye;
  uint32_t uptime_ms;
};

using ExpressionHandler = bool (*)(unsigned image_id, uint16_t ttl_ms);

class Service {
 public:
  virtual ~Service() = default;
  virtual bool Start(const Settings& settings, ExpressionHandler on_expression) = 0;
  virtual void PublishStatus(const Status& status) = 0;
  virtual void Stop() = 0;
};
}  // namespace platform
