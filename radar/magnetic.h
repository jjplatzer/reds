#pragma once
#include <QPointF>

namespace stars::radar {
// Signed degrees west at (longitude, latitude), or zero outside the tile set.
double magneticVariationAt(QPointF lonLat);
}  // namespace stars::radar
