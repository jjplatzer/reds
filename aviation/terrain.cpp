#include "terrain.h"

#include <zstd.h>

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QtEndian>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace stars::aviation {
namespace {
constexpr int header = 16, record = 6;
}

Terrain& Terrain::installed() {
  static thread_local Terrain terrain([] {
    auto root = qEnvironmentVariable("STARS_RESOURCES");
    if (root.isEmpty())
      root = QStandardPaths::writableLocation(
          QStandardPaths::AppLocalDataLocation);
    return root + "/terrain";
  }());
  return terrain;
}

Terrain::Terrain(QString directory, int arcSeconds, int cacheBytes)
    : directory_(std::move(directory)), step_(arcSeconds), cache_(cacheBytes) {
  if (step_ != 1 && step_ != 3 && step_ != 6)
    throw std::invalid_argument("Unsupported terrain resolution");
  side_ = 360 / step_;
  if (directory_.isEmpty() || cacheBytes < header + record * side_ * side_)
    throw std::invalid_argument("Invalid terrain directory or cache budget");
}

QByteArray Terrain::load(int south, int west) const {
  QFile file(QDir(directory_)
                 .filePath(QStringLiteral("v1/%1/%2/%3.zst")
                               .arg(step_)
                               .arg(south)
                               .arg(west)));
  if (!file.open(QIODevice::ReadOnly)) return {};
  const auto size = header + record * side_ * side_;
  const auto bound = static_cast<qint64>(ZSTD_compressBound(size));
  const auto frame = file.read(bound + 1);
  if (frame.isEmpty() || frame.size() > bound ||
      ZSTD_getFrameContentSize(frame.constData(), frame.size()) !=
          static_cast<size_t>(size) ||
      ZSTD_findFrameCompressedSize(frame.constData(), frame.size()) !=
          static_cast<size_t>(frame.size()))
    return {};
  QByteArray bytes(size, Qt::Uninitialized);
  if (ZSTD_decompress(bytes.data(), size, frame.constData(), frame.size()) !=
      static_cast<size_t>(size))
    return {};
  const auto* p = bytes.constData();
  if (!bytes.startsWith("RDEM") || qFromLittleEndian<quint16>(p + 4) != 1 ||
      qFromLittleEndian<quint16>(p + 6) != step_ ||
      qFromLittleEndian<qint32>(p + 8) != south ||
      qFromLittleEndian<qint32>(p + 12) != west)
    return {};
  return bytes;
}

std::optional<Elevation> Terrain::lookup(QPointF lonLat) {
  const double lon = lonLat.x(), lat = lonLat.y();
  if (!(lon >= -180 && lon < 180 && lat >= 0 && lat < 90)) return {};
  // Use global integer cell indices so negative longitudes and exact
  // boundaries follow the same west/south inclusive convention.
  const int scale = 3600 / step_;
  const int x = static_cast<int>(std::floor(lon * scale)) + 180 * scale;
  const int y = static_cast<int>(std::floor(lat * scale));
  const int south = y / side_, west = x / side_ - 1800;
  const int key = south * 3600 + west + 1800;
  auto* bytes = cache_.object(key);
  if (!bytes) {
    bytes = new QByteArray(load(south, west));
    // Charge negative entries too, so queries outside coverage stay bounded.
    if (!cache_.insert(key, bytes, bytes->isEmpty() ? 1024 : bytes->size()))
      return {};
  }
  if (bytes->isEmpty()) return {};
  const int row = side_ - 1 - y % side_;
  const int column = x % side_;
  const int index = row * side_ + column;
  const auto* p = bytes->constData() + header + record * index;
  const Elevation e{qFromLittleEndian<qint16>(p),
                    qFromLittleEndian<qint16>(p + 2),
                    qFromLittleEndian<qint16>(p + 4),
                    row,
                    column,
                    index};
  if (e.minimum == std::numeric_limits<qint16>::min() || e.minimum > e.mean ||
      e.mean > e.maximum)
    return {};
  return e;
}
}  // namespace stars::aviation
