#pragma once

#include <cstddef>
#include <cstdint>

namespace storage {
// Resource updates can implement this without changing the LCD driver.
// Data remains valid until ReleasePair is called.
struct EyePair {
  const uint8_t* left_rgb565;
  const uint8_t* right_rgb565;
  size_t bytes_per_eye;
  uint32_t version;
};

class EyeAssetStore {
 public:
  virtual ~EyeAssetStore() = default;
  virtual bool LoadPair(unsigned image_id, EyePair* pair) = 0;
  virtual void ReleasePair(const EyePair& pair) = 0;
  virtual size_t ListIds(uint8_t* out, size_t capacity) const = 0;
};
}  // namespace storage
