#include "magnetic.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <stdexcept>
#include <vector>

#include "../util/resources.h"

namespace stars::radar {
namespace {
struct Tile {
  double south, north, west, east, variation;
};
struct Magnetics {
  std::vector<Tile> tiles;
  double north = 0, east = 0;
  Magnetics() {
    const auto bytes = util::readCompressedResource(
        ":/resources/geo/tiles.json.zst", 64 * 1024 * 1024);
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject())
      throw std::runtime_error("Invalid radar resource JSON");
    const auto doc = document.object();
    if (doc["version"].toInt() != 1)
      throw std::runtime_error("Unsupported magnetic tile version");
    auto bounds = doc["bounds"].toObject();
    north = bounds["north"].toDouble();
    east = bounds["east"].toDouble();
    for (auto value : doc["tiles"].toArray()) {
      auto t = value.toObject();
      tiles.push_back({t["south"].toDouble(), t["north"].toDouble(),
                       t["west"].toDouble(), t["east"].toDouble(),
                       t["variation"].toDouble()});
    }
  }
  double at(QPointF p) const {
    for (const auto& t : tiles)
      if (p.y() >= t.south &&
          (p.y() < t.north || (t.north == north && p.y() == north)) &&
          p.x() >= t.west &&
          (p.x() < t.east || (t.east == east && p.x() == east)))
        return t.variation;
    return 0;  // REDS also uses true north outside its magnetic tile domain.
  }
};
}  // namespace
double magneticVariationAt(QPointF lonLat) {
  static const Magnetics magnetic;
  return magnetic.at(lonLat);
}
}  // namespace stars::radar
