#include "storage/resource_store.h"
#include <algorithm>
#include <cstring>
#include "esp_log.h"

namespace storage {
static const char* TAG = "WaliResources";

uint32_t Crc32Update(uint32_t crc, const uint8_t* bytes, size_t size) {
  for (size_t i = 0; i < size; ++i) {
    crc ^= bytes[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
  }
  return crc;
}

bool ResourceStore::Validate(const esp_partition_t* partition,
                             EyePackHeader* header) {
  if (partition == nullptr ||
      esp_partition_read(partition, 0, header, sizeof(*header)) != ESP_OK)
    return false;
  if (header->magic != kEyePackMagic || header->format != kEyePackFormat ||
      header->pair_count == 0 || header->pair_count > kEyePackMaxPairs ||
      header->width != kEyePackWidth || header->height != kEyePackHeight ||
      header->bytes_per_eye != kBytesPerEye ||
      header->payload_bytes != header->pair_count * kEyePackRecordBytes ||
      sizeof(*header) + header->payload_bytes > partition->size)
    return false;
  bool seen[256]{};
  for (unsigned i = 0; i < header->pair_count; ++i) {
    uint8_t id = 0;
    if (esp_partition_read(partition,
            sizeof(*header) + i * kEyePackRecordBytes, &id, 1) != ESP_OK ||
        id == 0 || seen[id])
      return false;
    seen[id] = true;
  }
  uint8_t chunk[1024];
  uint32_t crc = 0xffffffffu;
  for (size_t offset = 0; offset < header->payload_bytes; offset += sizeof(chunk)) {
    const size_t count = std::min<size_t>(sizeof(chunk), header->payload_bytes - offset);
    if (esp_partition_read(partition, sizeof(*header) + offset, chunk, count) != ESP_OK)
      return false;
    crc = Crc32Update(crc, chunk, count);
  }
  return (~crc) == header->crc32;
}

bool ResourceStore::Init() {
  slots_[0] = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
      static_cast<esp_partition_subtype_t>(0x40), "eyes_0");
  slots_[1] = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
      static_cast<esp_partition_subtype_t>(0x40), "eyes_1");
  if (!slots_[0] || !slots_[1]) {
    ESP_LOGE(TAG, "Eye partitions missing");
    return false;
  }
  EyePackHeader headers[2]{};
  const bool valid[2] = {Validate(slots_[0], &headers[0]),
                         Validate(slots_[1], &headers[1])};
  const int selected = valid[0] && (!valid[1] || headers[0].generation >= headers[1].generation)
                           ? 0 : valid[1] ? 1 : -1;
  if (selected < 0) {
    ESP_LOGI(TAG, "No valid resource bank; using embedded eyes");
    return true;
  }
  active_ = slots_[selected];
  generation_ = headers[selected].generation;
  pair_count_ = headers[selected].pair_count;
  const void* ptr = nullptr;
  const esp_err_t err = esp_partition_mmap(slots_[selected], 0,
      sizeof(EyePackHeader) + headers[selected].payload_bytes, ESP_PARTITION_MMAP_DATA,
      &ptr, &mapping_handle_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Resource mmap failed: %s; using embedded eyes",
             esp_err_to_name(err));
    return true;
  }
  mapped_ = static_cast<const uint8_t*>(ptr);
  ESP_LOGI(TAG, "Using %s generation=%lu", active_->label,
           static_cast<unsigned long>(generation_));
  return true;
}

bool ResourceStore::LoadPair(unsigned image_id, EyePair* pair) {
  if (mapped_ == nullptr || pair == nullptr || image_id == 0 || image_id > 255)
    return false;
  for (unsigned i = 0; i < pair_count_; ++i) {
    const size_t offset = sizeof(EyePackHeader) + i * kEyePackRecordBytes;
    if (mapped_[offset] == image_id) {
      *pair = {mapped_ + offset + 1, mapped_ + offset + 1 + kBytesPerEye,
               kBytesPerEye, generation_};
      return true;
    }
  }
  return false;
}

void ResourceStore::ReleasePair(const EyePair&) {}

size_t ResourceStore::ListIds(uint8_t* out, size_t capacity) const {
  if (mapped_ == nullptr || out == nullptr) return 0;
  const size_t count = std::min<size_t>(pair_count_, capacity);
  for (size_t i = 0; i < count; ++i)
    out[i] = mapped_[sizeof(EyePackHeader) + i * kEyePackRecordBytes];
  return count;
}

const esp_partition_t* ResourceStore::InactivePartition() const {
  if (active_ == slots_[0]) return slots_[1];
  return slots_[0];
}

bool ResourceStore::CommitUpload(const esp_partition_t* target,
                                 const EyePackHeader& header) {
  if (target == nullptr || target != InactivePartition() ||
      header.magic != kEyePackMagic || header.format != kEyePackFormat ||
      header.pair_count == 0 || header.pair_count > kEyePackMaxPairs ||
      header.payload_bytes != header.pair_count * kEyePackRecordBytes ||
      sizeof(header) + header.payload_bytes > target->size)
    return false;
  EyePackHeader committed = header;
  committed.generation = generation_ + 1;
  if (committed.generation == 0) return false;
  if (esp_partition_write(target, 0, &committed, sizeof(committed)) != ESP_OK)
    return false;
  EyePackHeader checked{};
  return Validate(target, &checked);
}
}  // namespace storage
