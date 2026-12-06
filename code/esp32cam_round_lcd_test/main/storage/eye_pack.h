#pragma once

#include <cstddef>
#include <cstdint>

namespace storage {
constexpr uint32_t kEyePackMagic = 0x45594557;  // "WEYE" on little-endian flash
constexpr uint16_t kEyePackFormat = 2;
constexpr unsigned kEyePackMaxPairs = 20;
constexpr unsigned kEyePackWidth = 240;
constexpr unsigned kEyePackHeight = 240;
constexpr size_t kBytesPerEye = kEyePackWidth * kEyePackHeight * 2;
constexpr size_t kEyePackRecordBytes = 1 + 2 * kBytesPerEye;

struct EyePackHeader {
  uint32_t magic;
  uint16_t format;
  uint8_t pair_count;
  uint8_t reserved0;
  uint16_t width;
  uint16_t height;
  uint32_t bytes_per_eye;
  uint32_t payload_bytes;
  uint32_t generation;
  uint32_t crc32;
  uint32_t reserved;
};
static_assert(sizeof(EyePackHeader) == 32);
}  // namespace storage
