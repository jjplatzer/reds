#pragma once

#include <QByteArray>
#include <QRectF>
#include <array>

#include "../renderer/builders.h"

namespace stars {
enum class WxStipple { Standard, Faa, Experimental, Custom };

struct CustomStipple {
  std::array<renderer::StippleMask, 6> masks{
      renderer::lightMask, renderer::denseMask, renderer::squareMask};
  std::array<std::uint32_t, 6> colors{0xffffff, 0xffffff, 0xffffff,
                                      0xffffff, 0xffffff, 0xffffff};
  std::uint32_t textColor = 0xffffff;  // Preview level numbers only.
  // Zero is solid. Slots A through F are numbered 1 through 6.
  std::array<unsigned, 6> levels{0, 1, 2, 0, 1, 2};
  bool operator==(const CustomStipple&) const = default;
};

// Immutable per-observation geometry in (longitude, latitude) degrees.
struct NexradFrame {
  struct Level {
    std::shared_ptr<const renderer::CmdBuffer> fill, stipple, faaStipple,
        experimentalStipple;
  };
  std::array<Level, 6> levels;
  qint64 observed{};
  QRectF coverage;
};

QByteArray inflateWeatherGzip(const QByteArray& gzip);
void buildWeatherLevels(
    NexradFrame& frame,
    const std::array<renderer::TrianglesBuilder, 6>& meshes);
std::shared_ptr<const NexradFrame> decodeNexrad(const QByteArray& gzip,
                                                QRectF coverage);
// Index zero is the current observation, followed by its two predecessors.
using WeatherPictures = std::array<std::shared_ptr<const NexradFrame>, 3>;
}  // namespace stars
