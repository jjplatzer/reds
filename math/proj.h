#pragma once

#include <array>
#include <cmath>
#include <numbers>

namespace stars::math {

constexpr double toRadians(double degrees) {
  return degrees * (std::numbers::pi / 180);
}

// Wrap longitude to (-180, 180].
inline double normalizeLongitude(double degrees) {
  return degrees - 360 * std::ceil((degrees - 180) / 360);
}

// Retain REDS' column-major projection contract. Backend clip-space conversion
// belongs in backend replay, not in STARS' logical coordinate calculations.
using Mat4 = std::array<float, 16>;
constexpr Mat4 identity() {
  return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}
constexpr Mat4 ortho(float left, float right, float bottom, float top,
                     float near, float far) {
  return {2 / (right - left),
          0,
          0,
          0,
          0,
          2 / (top - bottom),
          0,
          0,
          0,
          0,
          -2 / (far - near),
          0,
          -(right + left) / (right - left),
          -(top + bottom) / (top - bottom),
          -(far + near) / (far - near),
          1};
}
constexpr Mat4 screenOrtho(float width, float height) {
  return width <= 0 || height <= 0 ? identity()
                                   : ortho(0, width, height, 0, -1, 1);
}

}  // namespace stars::math
