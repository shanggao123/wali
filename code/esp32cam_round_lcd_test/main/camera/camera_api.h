#pragma once

#include <cstddef>
#include <cstdint>

namespace camera {
struct JpegFrame {
  const uint8_t* data;
  size_t size;
  uint32_t timestamp_ms;
};

class Capture {
 public:
  virtual ~Capture() = default;
  virtual bool Start() = 0;
  virtual bool TakePhoto(JpegFrame* frame) = 0;
  virtual void Release(const JpegFrame& frame) = 0;
};
}  // namespace camera
