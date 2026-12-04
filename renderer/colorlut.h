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
enum class ProfileUse { Reference, Monitor };
std::string displayProfileName(ProfileBytes profile,
                               ProfileUse use = ProfileUse::Monitor);

struct ColorLut {
  static constexpr int side = 33;
  // Red varies fastest, then green, then blue. RGB is encoded for presentation.
  std::vector<RGBA> texels;
};
// Direct colorimetric reference for offline conversion and LUT verification.
void transformColors(ProfileBytes source, ProfileBytes destination,
                     bool preserveWhite, std::span<RGB> values);
ColorLut makeColorLut(ProfileBytes source, ProfileBytes destination,
                      bool preserveWhite);
}  // namespace stars::renderer
