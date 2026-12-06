#pragma once
#include <cstddef>

namespace platform {
struct NetworkStatus {
  bool configured = false;
  bool connected = false;
  bool recovery_ap = false;
  char ssid[33]{};
  char ip[16]{};
  char hostname[32]{};
};
bool StartNetwork(const char *ap_name, const char *ap_password);
NetworkStatus GetNetworkStatus();
// Saves one atomic NVS blob. New credentials take effect on reboot.
bool SaveNetwork(const char *ssid, const char *password);
} // namespace platform
