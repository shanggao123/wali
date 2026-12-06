#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace eye {
// Only the motif distance fields rotate. Background iris pixels never move.
inline void RenderSharinganMorph(uint8_t *target, const uint8_t *background,
                                 const int8_t *first, const int8_t *second,
                                 int width, int height, unsigned progress,
                                 unsigned angle) {
  const double radians = (angle % 360) * 3.14159265358979323846 / 180.0;
  const int c = std::lround(std::cos(radians) * 65536);
  const int s = std::lround(std::sin(radians) * 65536);
  progress = std::min(progress, 255u);
  for (int y = 0; y < height; ++y) {
    int64_t sx = int64_t(-(width - 1)) * c + int64_t(2 * y - height + 1) * s +
                 int64_t(width - 1) * 65536;
    int64_t sy = int64_t(width - 1) * s + int64_t(2 * y - height + 1) * c +
                 int64_t(height - 1) * 65536;
    for (int x = 0; x < width; ++x, sx += 2 * c, sy -= 2 * s) {
      const int ix = (sx + 65536) >> 17, iy = (sy + 65536) >> 17;
      int shade = 255;
      if (ix >= 0 && ix < width && iy >= 0 && iy < height) {
        const int i = iy * width + ix;
        const int distance_sum = int(first[i]) * (255 - int(progress)) +
                                 int(second[i]) * int(progress);
        shade = std::clamp(128 + distance_sum * 64 / 255, 0, 255);
      }
      const int dest = 2 * (y * width + x);
      const unsigned color =
          (unsigned(background[dest]) << 8) | background[dest + 1];
      const unsigned value = ((((color >> 11) & 31) * shade / 255) << 11) |
                             ((((color >> 5) & 63) * shade / 255) << 5) |
                             ((color & 31) * shade / 255);
      target[dest] = value >> 8;
      target[dest + 1] = value;
    }
  }
}
} // namespace eye
