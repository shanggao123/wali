#pragma once
#include <cmath>
#include <cstdint>

namespace eye {
// Inverse mapping around the pixel centre. RGB565 bytes stay in LCD wire order.
inline void RotateRgb565(const uint8_t *source, uint8_t *target, int width,
                         int height, unsigned degrees) {
  const double radians = (degrees % 360) * 3.14159265358979323846 / 180.0;
  const int c = std::lround(std::cos(radians) * 65536);
  const int s = std::lround(std::sin(radians) * 65536);
  for (int y = 0; y < height; ++y) {
    int64_t sx = int64_t(-(width - 1)) * c + int64_t(2 * y - height + 1) * s +
                 int64_t(width - 1) * 65536;
    int64_t sy = int64_t(width - 1) * s + int64_t(2 * y - height + 1) * c +
                 int64_t(height - 1) * 65536;
    for (int x = 0; x < width; ++x, sx += 2 * c, sy -= 2 * s) {
      const int ix = (sx + 65536) >> 17;
      const int iy = (sy + 65536) >> 17;
      const int dest = 2 * (y * width + x);
      if (ix >= 0 && ix < width && iy >= 0 && iy < height) {
        const int src = 2 * (iy * width + ix);
        target[dest] = source[src];
        target[dest + 1] = source[src + 1];
      } else {
        target[dest] = target[dest + 1] = 0;
      }
    }
  }
}
} // namespace eye
