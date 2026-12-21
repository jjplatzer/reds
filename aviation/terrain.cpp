#include "terrain.h"

#include <zstd.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QtEndian>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

#include "packages.h"

namespace stars::aviation {
namespace {
constexpr int header = 16, record = 6;

QByteArray readPackage(const QString& directory, int south, int west,
                       qint64 bound, TerrainPackages* downloads) {
  // Shift longitude before dividing so western longitudes round down.
  const int x = (west + 1800) % 20, y = south % 20;
  const auto path =
      QDir(directory).filePath(QStringLiteral("terrain-v1/%1_%2.rdem")
                                   .arg((south - y) / 10)
                                   .arg((west - x) / 10));
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (downloads) downloads->request(path);
    return {};
  }
  if (!file.seek((20 * y + x) * 4)) return {};
  const auto offsets = file.read(8);
  if (offsets.size() != 8) return {};
  const auto begin = qFromLittleEndian<quint32>(offsets.constData());
  const auto end = qFromLittleEndian<quint32>(offsets.constData() + 4);
  if (begin < 401 * 4 || end <= begin || end - begin > bound ||
      end > file.size() || !file.seek(begin))
    return {};
  return file.read(end - begin);
}
}  // namespace

void Terrain::prefetch(QPointF center) {
  if (!qEnvironmentVariableIsEmpty("STARS_RESOURCES")) return;
  auto& dem = installed();
  if (!dem.packages_) {
    QFile sums(":/resources/geo/terrain-v1.sha256");
    if (!sums.open(QIODevice::ReadOnly)) return;
    dem.packages_ = new TerrainPackages(
        qApp,
        QUrl("https://github.com/jjplatzer/reds/releases/download/terrain-v1/"),
        sums.readAll(), [](const QString& path) {
          // Only expire misses in the newly available (or retryable) square.
          const auto name = QFileInfo(path).baseName();
          const int y = name.section('_', 0, 0).toInt() * 10;
          const int x = name.section('_', 1, 1).toInt() * 10 + 1800;
          auto& cache = installed().cache_;
          for (int row = y; row < y + 20; ++row) {
            for (int col = x; col < x + 20; ++col) {
              const int key = row * 3600 + col;
              if (auto* entry = cache.object(key); entry && entry->isEmpty())
                cache.remove(key);
            }
          }
        });
    dem.cache_.clear();
  }
  dem.lookup(center);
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
  const auto size = header + record * side_ * side_;
  const auto bound = static_cast<qint64>(ZSTD_compressBound(size));
  QByteArray frame;
  if (file.open(QIODevice::ReadOnly))
    frame = file.read(bound + 1);
  else if (step_ == 3)
    frame = readPackage(directory_, south, west, bound, packages_);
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
