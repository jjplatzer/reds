#include "cifp.h"

#include <QtEndian>
#include <algorithm>
#include <stdexcept>

#include "../util/resources.h"
#include "navigation.h"

namespace stars::aviation {
namespace {
constexpr qsizetype header = 16, entry = 9, coordinate = 8;
}  // namespace

// Preserve the original order of operations for ARINC DDDMMSSss.
double arincDegrees(qint32 encoded) {
  const auto n = std::abs(qint64(encoded));
  const auto whole = n / 1000000;
  const double value = whole + (n / 10000 % 100) / 60. + (n % 10000) / 360000.;
  return encoded < 0 ? -value : value;
}

Navigation::Navigation(QByteArray bytes) : data_(std::move(bytes)) {
  const auto* p = data_.constData();
  if (data_.size() < header + 4 || !data_.startsWith("RNAV") ||
      qFromBigEndian<quint32>(p + 4) != 1)
    throw std::runtime_error("Unsupported navigation database");
  names_ = qFromBigEndian<quint32>(p + 8);
  routes_ = qFromBigEndian<quint32>(p + 12);
  points_ = qFromBigEndian<quint32>(p + data_.size() - 4);
  routesOffset_ = header + entry * names_;
  pointsOffset_ = data_.size() - 4 - coordinate * points_;
  if (pointsOffset_ < routesOffset_ || !names_ || !points_ || !routes_)
    throw std::runtime_error("Invalid navigation table sizes");
}

QPointF Navigation::point(quint32 index) const {
  if (index >= points_) throw std::runtime_error("Invalid navigation point");
  const auto* p = data_.constData() + pointsOffset_ + index * coordinate;
  return {arincDegrees(qFromBigEndian<qint32>(p)),
          arincDegrees(qFromBigEndian<qint32>(p + 4))};
}

std::optional<QPointF> Navigation::lookup(QByteArrayView key) const {
  if (key.size() > 5 || key.contains('\0')) return {};
  char name[5]{};
  std::copy(key.begin(), key.end(), name);
  qsizetype first = 0, last = names_;
  while (first < last) {
    const auto mid = first + (last - first) / 2;
    const auto* p = data_.constData() + header + mid * entry;
    const int order = QByteArrayView(p, 5).compare(QByteArrayView(name, 5));
    if (!order) return point(qFromBigEndian<quint32>(p + 5));
    if (order < 0)
      first = mid + 1;
    else
      last = mid;
  }
  return {};
}

const Navigation& navigation() {
  static const Navigation db(
      util::readCompressedResource(":/resources/cfp/navigation.zst", 32 << 20));
  return db;
}

std::optional<QPointF> lookupWaypoint(const QString& id) {
  return navigation().lookup(id.trimmed().toUpper().toUtf8());
}
}  // namespace stars::aviation
