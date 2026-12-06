#pragma once

#include "storage/eye_asset_store.h"
#include "storage/eye_pack.h"
#include "esp_partition.h"

namespace storage {
// Selects the newest valid resource bank. Incomplete uploads cannot replace
// the active bank because the 32-byte header is committed last.
class ResourceStore final : public EyeAssetStore {
 public:
  bool Init();
  bool LoadPair(unsigned image_id, EyePair* pair) override;
  void ReleasePair(const EyePair& pair) override;
  size_t ListIds(uint8_t* out, size_t capacity) const override;
  uint32_t Generation() const { return generation_; }
  const esp_partition_t* InactivePartition() const;
  bool CommitUpload(const esp_partition_t* target, const EyePackHeader& header);

 private:
  bool Validate(const esp_partition_t* partition, EyePackHeader* header);
  const esp_partition_t* slots_[2]{};
  const esp_partition_t* active_{};
  esp_partition_mmap_handle_t mapping_handle_{};
  const uint8_t* mapped_{};
  uint8_t pair_count_{};
  uint32_t generation_{};
};

uint32_t Crc32Update(uint32_t crc, const uint8_t* bytes, size_t size);
}  // namespace storage
