#pragma once

#include <cstddef>
#include <cstdint>
#include "storage/eye_asset_store.h"

namespace eye {
void InitPlayer();
// Set before InitPlayer; nullptr restores embedded IMAGE_07..10 assets.
void SetAssetStore(storage::EyeAssetStore* store);
bool ShowPair(unsigned image_id);
bool ShowRotatedPair(unsigned image_id, unsigned degrees);
bool ShowSharinganMorph(unsigned stage, unsigned next, unsigned progress,
                       unsigned degrees);
bool IsAvailable(unsigned image_id);
size_t ListAvailable(uint8_t* out, size_t capacity);
const char* Name(unsigned image_id);
constexpr size_t kMaxAvailableImages = 24;
constexpr unsigned kFirstImage = 7;
constexpr unsigned kLastImage = 10;
constexpr unsigned kDefaultDurationMs = 1800;
}  // namespace eye
