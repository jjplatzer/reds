#pragma once
#include <QPointF>
#include <QSizeF>
#include <QVector>

#include "../math/proj.h"

namespace stars::radar {

bool ringContains(const QVector<QPointF>& ring, QPointF point);
double distanceNM(QPointF a, QPointF b);
double longitudeScaleFactorForLat(double latitude);

// Geographic points are (longitude, latitude) in degrees. Pixel coordinates
// start at the top left of the pane. Range is in nautical miles.
struct LatLonTransformations {
  QSizeF size;
  QPointF center;
  double range;
  double longitudeScale;
  double rotationRadians;

  QPointF delta(QPointF pixels) const;
  QPointF geographic(QPointF pixel) const;
  QPointF screen(QPointF lonLat) const;
  math::Mat4 projection() const;
};
}  // namespace stars::radar
