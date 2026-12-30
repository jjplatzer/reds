#include "procedures.h"

#include <QtEndian>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

#include "../util/resources.h"
#include "navigation.h"

namespace stars::aviation {
namespace {
constexpr qsizetype header = 16, entry = 8;
void require(bool ok) {
  if (!ok) throw std::runtime_error("Invalid procedure resource");
}

struct Reader {
  QByteArrayView data;
  QByteArrayView take(qsizetype width) {
    require(width <= data.size());
    const auto bytes = data.first(width);
    data = data.sliced(width);
    return bytes;
  }
  char byte() { return take(1)[0]; }
  int number() { return qFromBigEndian<quint16>(take(2).data()); }
  qint32 word() { return qFromBigEndian<qint32>(take(4).data()); }
  std::optional<int> altitude() {
    const auto value = word();
    if (value == std::numeric_limits<qint32>::min()) return {};
    return value;
  }
  QString text(int width) {
    const auto value = take(width);
    return QString::fromLatin1(
        value.first(value.indexOf('\0') < 0 ? width : value.indexOf('\0')));
  }
};
}  // namespace

ProcedureDatabase::ProcedureDatabase(QByteArray bytes)
    : data_(std::move(bytes)) {
  Reader r{data_};
  require(r.take(4) == "PROC" && r.word() == 1);
  count_ = r.word();
  const auto size = r.word();
  paths_ = header + entry * count_;
  pool_ = paths_ + size;
  require(count_ > 0 && size > 0 && pool_ < data_.size() &&
          (data_.size() - pool_) % 8 == 0);
  QByteArrayView previous;
  qsizetype last = -1;
  for (qsizetype i = 0; i < count_; ++i) {
    const auto site = r.take(4);
    const auto offset = r.word();
    require(site > previous && offset > last && offset < size &&
            (i || offset == 0));
    previous = site;
    last = offset;
  }
}

QList<ProcedureBranch> ProcedureDatabase::at(QStringView airport) const {
  const auto site = airport.trimmed().toString().toUpper();
  if (site.isEmpty() || site.size() > 4 || site.contains(QChar::Null))
    return {};
  const auto key = site.toLatin1().leftJustified(4, char(0));
  const auto bytes = QByteArrayView(data_);
  qsizetype lo = 0, hi = count_;
  while (lo < hi) {
    const auto mid = lo + (hi - lo) / 2;
    if (bytes.sliced(header + entry * mid, 4) < key)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo == count_) return {};
  Reader dir{bytes.sliced(header + lo * entry)};
  if (dir.take(4) != key) return {};
  const auto start = paths_ + dir.word();
  const auto end = lo + 1 == count_
                       ? pool_
                       : paths_ + qFromBigEndian<quint32>(dir.data.data() + 4);
  Reader r{bytes.sliced(start, end - start)};
  const auto point = [&]() -> std::optional<QPointF> {
    const auto index = r.word();
    if (index == -1) return {};
    require(index >= 0 && index < (bytes.size() - pool_) / 8);
    Reader coord{bytes.sliced(pool_ + 8 * qsizetype(index), 8)};
    return QPointF{arincDegrees(coord.word()), arincDegrees(coord.word())};
  };
  QList<ProcedureBranch> result;
  while (!r.data.empty()) {
    ProcedureBranch branch;
    branch.airport = site;
    const auto kind = r.byte();
    require(kind == 'E' || kind == 'F');
    branch.kind = kind == 'E' ? ProcedureBranch::Kind::Arrival
                              : ProcedureBranch::Kind::Approach;
    branch.procedure = r.text(6);
    branch.routeType = r.byte();
    branch.transition = r.text(5);
    const int count = r.number();
    require(count > 0 && count <= 999 && !branch.procedure.isEmpty());
    branch.legs.reserve(count);
    bool missed = false;
    for (int i = 0; i < count; ++i) {
      ProcedureLeg leg;
      leg.sequence = r.number();
      require(!i || branch.legs.constLast().sequence < leg.sequence);
      leg.fix = r.text(5);
      leg.point = point();
      leg.path = r.text(2);
      for (auto& code : leg.description) code = r.byte();
      missed = missed || leg.description[2] == 'M';
      leg.missed = missed;
      leg.altitudeCode = r.byte();
      leg.altitudeFeet = r.altitude();
      leg.secondAltitudeFeet = r.altitude();
      if (const int speed = r.number()) leg.speedKnots = speed;
      leg.speedCode = r.byte();
      leg.turn = r.byte();
      if (leg.path == "RF") {
        leg.radiusNm = r.word() / 1000.;
        leg.arcCenter = point();
      }
      branch.legs.append(std::move(leg));
    }
    result.append(std::move(branch));
  }
  return result;
}

ProcedureLeg::Role ProcedureLeg::role() const {
  switch (description[3]) {
    case 'A':
      return Role::Initial;
    case 'I':
      return Role::Intermediate;
    case 'F':
      return Role::Final;
    case 'M':
      return Role::MissedPoint;
    default:
      return Role::Other;
  }
}

bool ProcedureBranch::connectsTo(const ProcedureBranch& next) const {
  if (airport != next.airport || legs.isEmpty() || next.legs.isEmpty())
    return false;
  const auto& from = legs.last();
  const auto& to = next.legs.first();
  if (from.missed || to.missed || !from.point || from.point != to.point ||
      from.fix != to.fix)
    return false;
  if (kind == Kind::Arrival && next.kind == Kind::Approach)
    return next.routeType == 'A' && to.role() == ProcedureLeg::Role::Initial;
  if (kind != next.kind || procedure != next.procedure) return false;
  if (kind == Kind::Approach) return routeType == 'A' && next.routeType != 'A';
  // Enroute -> common -> runway, within one STAR family.
  return (routeType == '1' || routeType == '2' || routeType == '4' ||
          routeType == '5') &&
         next.routeType == routeType + 1;
}

std::optional<FixOffset> ProcedureLeg::offset(QPointF aircraft,
                                              double trueTrack) const {
  if (!point || !std::isfinite(trueTrack) ||
      !(std::abs(aircraft.y()) <= 90 && std::abs(aircraft.x()) <= 180))
    return {};
  constexpr double rad = std::numbers::pi / 180.;
  const double east = 60 * std::remainder(point->x() - aircraft.x(), 360.) *
                      std::cos((point->y() + aircraft.y()) * .5 * rad);
  const double north = 60 * (point->y() - aircraft.y());
  const double s = std::sin(trueTrack * rad), c = std::cos(trueTrack * rad);
  return FixOffset{east * s + north * c, east * c - north * s};
}

const ProcedureDatabase& procedures() {
  static const ProcedureDatabase db(
      util::readCompressedResource(":/resources/cfp/procedures.zst", 16 << 20));
  return db;
}
}  // namespace stars::aviation
