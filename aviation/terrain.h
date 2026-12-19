#pragma once

#include <QByteArray>
#include <QCache>
#include <QPointF>
#include <QString>
#include <optional>

namespace stars::aviation {

// Orthometric terrain in feet, never an obstacle clearance or MSAW altitude.
struct Elevation {
  int mean, minimum, maximum;
  // Within the decoded tile, zero-based from its northwest corner.
  int row, column, index;
};

// One instance per worker. Cold lookups perform local file I/O. Recreate
// after changing the installed tileset to invalidate cached misses too.
class Terrain {
 public:
  static Terrain& installed();
  explicit Terrain(QString directory, int arcSeconds = 3,
                   int cacheBytes = 8 * 1024 * 1024);
  std::optional<Elevation> lookup(QPointF lonLat);

 private:
  QByteArray load(int south, int west) const;
  QString directory_;
  int step_, side_;
  QCache<int, QByteArray> cache_;
};
}  // namespace stars::aviation
