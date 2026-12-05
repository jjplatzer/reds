#include "latlon.h"

#include <QRectF>
#include <algorithm>
#include <cmath>

namespace stars::radar {

bool ringContains(const QVector<QPointF>& ring, QPointF point) {
  if (ring.size() < 3) return false;
  bool inside = false;
  QPointF a = ring.last();
  for (QPointF b : ring) {
    const auto edge = b - a;
    const auto delta = point - a;
    const double cross = delta.x() * edge.y() - delta.y() * edge.x();
    if (std::abs(cross) < 1e-10 && QRectF(a, b)
                                       .normalized()
                                       .adjusted(-1e-10, -1e-10, 1e-10, 1e-10)
                                       .contains(point))
      return true;
    if ((a.y() > point.y()) != (b.y() > point.y()) &&
        point.x() < a.x() + edge.x() * delta.y() / edge.y())
      inside = !inside;
    a = b;
  }
  return inside;
}

double distanceNM(QPointF a, QPointF b) {
  const double hav = std::clamp(
      std::pow(std::sin(math::toRadians(b.y() - a.y()) / 2), 2) +
          std::cos(math::toRadians(a.y())) * std::cos(math::toRadians(b.y())) *
              std::pow(std::sin(math::toRadians(b.x() - a.x()) / 2), 2),
      0., 1.);
  return 2 * 6371000 * .000539957 *
         std::atan2(std::sqrt(hav), std::sqrt(1 - hav));
}

double longitudeScaleFactorForLat(double latitude) {
  const double scale =
      (59.998660261511354 / 60) * std::cos(math::toRadians(latitude));
  return std::max(.01, scale);
}

QPointF LatLonTransformations::delta(QPointF pixels) const {
  const double side = std::min(size.width(), size.height());
  if (side <= 0) return {};
  const double scale = 2 * range / side;
  const double c = std::cos(rotationRadians), s = std::sin(rotationRadians);
  const double east = pixels.x() * scale, north = -pixels.y() * scale;
  return {(c * east - s * north) / (60 * longitudeScale),
          (s * east + c * north) / 60};
}

QPointF LatLonTransformations::geographic(QPointF pixel) const {
  auto point =
      center + delta(pixel - QPointF(size.width() / 2, size.height() / 2));
  point.setX(math::normalizeLongitude(point.x()));
  return point;
}

QPointF LatLonTransformations::screen(QPointF point) const {
  const auto offset = point - center;
  const double c = std::cos(rotationRadians), s = std::sin(rotationRadians);
  const double east =
      math::normalizeLongitude(offset.x()) * 60 * longitudeScale;
  const double north = offset.y() * 60;
  const double scale = std::min(size.width(), size.height()) / (2 * range);
  return {size.width() / 2 + (c * east + s * north) * scale,
          size.height() / 2 - (-s * east + c * north) * scale};
}

math::Mat4 LatLonTransformations::projection() const {
  if (size.isEmpty()) return math::identity();
  const double side = std::min(size.width(), size.height());
  const double halfW = range * size.width() / side,
               halfH = range * size.height() / side;
  const double c = std::cos(rotationRadians), s = std::sin(rotationRadians);
  const double lx = c * 60 * longitudeScale / halfW,
               ly = -s * 60 * longitudeScale / halfH;
  const double ax = s * 60 / halfW, ay = c * 60 / halfH;
  return {float(lx),
          float(ly),
          0,
          0,
          float(ax),
          float(ay),
          0,
          0,
          0,
          0,
          -1,
          0,
          float(-lx * center.x() - ax * center.y()),
          float(-ly * center.x() - ay * center.y()),
          0,
          1};
}
}  // namespace stars::radar
