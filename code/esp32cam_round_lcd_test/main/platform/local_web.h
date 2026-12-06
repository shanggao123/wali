#pragma once

#include "storage/resource_store.h"

namespace platform {
// Connects to the saved router Wi-Fi; an AP is used for first setup or recovery.
// LAN HTTP login uses username wali and the persisted hotspot password.
bool StartLocalWeb(storage::ResourceStore* resources);
}  // namespace platform
