#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "rgb.h"

namespace stars::renderer {
// Empty profile bytes select built-in sRGB. All transforms are local.
using ProfileBytes = std::span<const std::uint8_t>;
inline constexpr std::size_t maxProfileBytes = 16 * 1024 * 1024;
// Each axis uses [a, 1 - 2a, a]. Keep every weight nonnegative.
inline constexpr float maxOpticalSpread = .5f;
enum class ProfileUse { Reference, Monitor };
std::string displayProfileName(ProfileBytes profile,
                               ProfileUse use = ProfileUse::Monitor);

struct ColorLut {
  static constexpr int side = 33;
  static constexpr int fittedSide = 49;
  int dimension = side;
  float opticalSpread{};  // Positive coefficients use linear sRGB texels.
  // Red varies fastest, then green, then blue.
  std::vector<RGBA> texels;
};
// Direct colorimetric reference for offline conversion and LUT verification.
void transformColors(ProfileBytes source, ProfileBytes destination,
                     bool preserveWhite, std::span<RGB> values,
                     float blackFraction = 0);
ColorLut makeColorLut(ProfileBytes source, ProfileBytes destination,
                      bool preserveWhite, float blackFraction = 0,
                      bool fitted = false, float opticalSpread = 0);
}  // namespace stars::renderer
