#include "finals.h"

#include <QHash>
#include <QList>
#include <QMap>
#include <algorithm>
#include <cmath>
#include <numbers>

#include "../util/resources.h"

namespace stars::aviation {
namespace {
constexpr double pi = std::numbers::pi;
struct Fix {
  QPointF point;
  double along{};
  std::optional<int> minimum, maximum, reference;
};
struct Leg {
  QPointF origin, direction;
  double cosine{}, length{}, radius{}, startAngle{}, sweep{};
  bool clockwise{};
  QPointF project(QPointF point) const {
    const auto delta = (point - origin) * 60;
    return {delta.x() * cosine, delta.y()};
  }
};
struct Final {
  QString id, runway;
  QList<Fix> fixes;
  QList<Leg> legs;
};

double angle(double from, double to, bool clockwise) {
  return std::fmod((clockwise ? from - to : to - from) + 2 * pi, 2 * pi);
}
double norm(QPointF p) { return std::hypot(p.x(), p.y()); }
double bearing(QPointF p) { return std::atan2(p.y(), p.x()); }
int feet(QByteArray field) {
  field = field.trimmed();
  if (field.isEmpty()) return 0;
  bool flightLevel = field.startsWith("FL"), valid;
  int value = (flightLevel ? field.mid(2) : field).toInt(&valid);
  return valid && value >= 0 ? value * (flightLevel ? 100 : 1) : -1;
}
bool constraints(Fix& fix, const QByteArray& row) {
  const int first = feet(row.mid(84, 5)), second = feet(row.mid(89, 5));
  if (!first && !second) return true;
  if (first <= 0 || second < 0) return false;
  const char descriptor = row[82];
  switch (descriptor) {
    case ' ':
    case 'G':
    case 'I':
    case 'X':
      fix.minimum = fix.maximum = first;
      break;
    case '+':
    case 'H':
    case 'J':
    case 'V':
      fix.minimum = first;
      break;
    case '-':
      fix.maximum = first;
      break;
    case 'B':
      if (second <= 0 || second > first) return false;
      fix.minimum = second;
      fix.maximum = first;
      break;
    default:
      return false;
  }
  fix.reference = fix.minimum ? fix.minimum : fix.maximum;
  if (QByteArray("GHIJVX").contains(descriptor) && second > 0)
    fix.reference = second;
  return true;
}

std::optional<Leg> makeLeg(QPointF from, QPointF to, const QByteArray& row,
                           const QHash<QByteArray, QPointF>& points) {
  Leg leg;
  if (row.mid(47, 2) == "RF") {
    const auto center = points.constFind(row.mid(106, 5).trimmed());
    if (center == points.cend() || (row[43] != 'L' && row[43] != 'R'))
      return {};
    leg.origin = *center;
    leg.clockwise = row[43] == 'R';
    leg.cosine = std::cos(center->y() * pi / 180);
    leg.radius = row.mid(56, 6).toInt() / 1000.;
    if (leg.radius < .1 || leg.radius > 100 || std::abs(leg.cosine) < .01)
      return {};
    const auto start = leg.project(from), end = leg.project(to);
    if (std::abs(norm(start) - leg.radius) > .10 ||
        std::abs(norm(end) - leg.radius) > .10)
      return {};
    leg.startAngle = bearing(start);
    leg.sweep = angle(leg.startAngle, bearing(end), leg.clockwise);
    if (leg.sweep <= .01 || leg.sweep > pi) return {};
    leg.length = leg.radius * leg.sweep;
  } else {
    if (row.mid(47, 2) != "TF" && row.mid(47, 2) != "CF") return {};
    leg.origin = from;
    leg.cosine = std::cos((from.y() + to.y()) * pi / 360);
    const auto vector = leg.project(to);
    leg.length = norm(vector);
    if (leg.length < .05) return {};
    leg.direction = vector / leg.length;
  }
  return leg;
}

struct AirportRecords {
  QHash<QByteArray, QPointF> points;
  QHash<QByteArray, int> elevations;
  QMap<QByteArray, QList<QByteArray>> routes;
};

std::optional<Final> decode(const AirportRecords& airport, const QByteArray& id,
                            const QList<QByteArray>& rows) {
  Final result;
  result.id = QString::fromLatin1(id);
  for (const auto& row : rows) {
    const bool first = result.fixes.isEmpty();
    if (first && (row[42] != 'F' || feet(row.mid(84, 5)) <= 0)) continue;
    const auto name = row.mid(29, 5).trimmed();
    const auto coordinate = airport.points.constFind(name);
    if (coordinate == airport.points.cend()) return {};
    Fix fix;
    fix.point = *coordinate;
    if (!constraints(fix, row)) return {};
    if (first)
      fix.reference = feet(row.mid(84, 5));
    else {
      auto leg =
          makeLeg(result.fixes.last().point, fix.point, row, airport.points);
      if (!leg) return {};
      fix.along = result.fixes.last().along + leg->length;
      result.legs.append(*leg);
    }
    if (name.startsWith("RW")) {
      if (first || !airport.elevations.contains(name)) return {};
      fix.reference = airport.elevations[name];
      if (*result.fixes.first().reference <= *fix.reference + 200 ||
          fix.along < .5)
        return {};
      result.runway = QString::fromLatin1(name.mid(2));
      result.fixes.append(fix);
      return result;
    }
    result.fixes.append(fix);
  }
  return {};
}

std::optional<double> coordinate(QByteArrayView field, int digits) {
  const bool latitude = digits == 2;
  if (!(latitude ? field[0] == 'N' || field[0] == 'S'
                 : field[0] == 'W' || field[0] == 'E'))
    return {};
  bool ok;
  field.sliced(1).toLongLong(&ok);
  if (!ok) return {};
  double v = field.sliced(1, digits).toInt() +
             field.sliced(1 + digits, 2).toInt() / 60. +
             field.last(4).toInt() / 360000.;
  return field[0] == 'W' || field[0] == 'S' ? -v : v;
}

QHash<QString, QList<Final>> loadFinals() {
  QHash<QByteArray, AirportRecords> records;
  const auto bytes =
      util::readCompressedResource(":/resources/cfp/cifp.zst", 256 << 20);
  QByteArrayView file(bytes);
  while (!file.isEmpty()) {
    const auto newline = file.indexOf('\n');
    const auto row = file.first(newline < 0 ? file.size() : newline);
    file = file.sliced(newline < 0 ? file.size() : newline + 1);
    if (row.size() < 132 || row[0] != 'S' || row[4] != 'P' || row[5] != ' ')
      continue;
    const auto site = row.sliced(6, 4).trimmed().toByteArray();
    if (row[12] == 'F') {
      if ((row[38] == '0' || row[38] == '1') &&
          row.sliced(20, 5).trimmed().isEmpty())
        records[site].routes[row.sliced(13, 6).trimmed().toByteArray()].append(
            row.toByteArray());
      continue;
    }
    if ((row[12] != 'C' && row[12] != 'G') ||
        (row[21] != '0' && row[21] != '1'))
      continue;
    const auto lat = coordinate(row.sliced(32, 9), 2),
               lon = coordinate(row.sliced(41, 10), 3);
    if (!lat || !lon) continue;
    const auto name = row.sliced(13, 5).trimmed().toByteArray();
    records[site].points.insert(name, {*lon, *lat});
    if (row[12] == 'G') {
      bool ok;
      const int elevation = row.sliced(66, 5).toInt(&ok);
      if (ok) records[site].elevations.insert(name, elevation);
    }
  }
  QHash<QString, QList<Final>> finals;
  for (auto site = records.cbegin(); site != records.cend(); ++site) {
    auto& list = finals[QString::fromLatin1(site.key())];
    for (auto route = site->routes.cbegin(); route != site->routes.cend();
         ++route)
      if (auto parsed = decode(*site, route.key(), *route))
        list.append(std::move(*parsed));
    std::stable_sort(
        list.begin(), list.end(),
        [](const Final& a, const Final& b) { return a.runway < b.runway; });
  }
  return finals;
}

bool altitudeMatches(const Final& route, double along, int altitude) {
  auto left = &route.fixes.first(), right = &route.fixes.last();
  for (const auto& fix : route.fixes) {
    if (fix.minimum && along <= fix.along + .12 &&
        altitude < *fix.minimum - 100)
      return false;
    if (fix.maximum && along >= fix.along - .12 &&
        altitude > *fix.maximum + 100)
      return false;
    if (!fix.reference) continue;
    if (fix.along <= along)
      left = &fix;
    else if (fix.along < right->along)
      right = &fix;
  }
  if (right->along - left->along < 1e-6) return false;
  const auto height =
      std::lerp(double(*left->reference), double(*right->reference),
                (along - left->along) / (right->along - left->along));
  return altitude >= height - 250 && altitude <= height + 900;
}

std::optional<FinalSample> project(const Final& route, QPointF position) {
  std::optional<FinalSample> best;
  double before = 0;
  for (const auto& leg : route.legs) {
    const auto offset = leg.project(position);
    double along, cross;
    QPointF tangent = leg.direction;
    const double start = before;
    before += leg.length;
    if (leg.radius > 0) {
      const double heading = bearing(offset);
      const double progress = angle(leg.startAngle, heading, leg.clockwise);
      if (progress > leg.sweep + .01) continue;
      along = std::min(progress, leg.sweep) * leg.radius;
      cross = std::abs(norm(offset) - leg.radius);
      tangent = QPointF(-std::sin(heading), std::cos(heading)) *
                (leg.clockwise ? -1. : 1.);
    } else {
      along = QPointF::dotProduct(offset, tangent);
      if (along < -.02 * leg.length || along > 1.02 * leg.length) continue;
      along = std::clamp(along, 0., leg.length);
      cross = norm(offset - along * tangent);
    }
    if (cross <= .35 && (!best || cross < best->cross))
      best = FinalSample{route.id, start + along, cross, tangent};
  }
  return best;
}
}  // namespace

std::optional<FinalSample> matchFinal(const QString& airport,
                                      const QString& runway, QPointF position,
                                      int altitude, const QString& procedure) {
  static const auto finals = loadFinals();
  const auto site = finals.constFind(airport);
  if (site == finals.cend()) return {};
  std::optional<FinalSample> best;
  for (const auto& route : *site) {
    if ((!runway.isEmpty() && route.runway != runway) ||
        (!procedure.isEmpty() && route.id != procedure))
      continue;
    auto sample = project(route, position);
    if (sample && (!best || sample->cross < best->cross) &&
        altitudeMatches(route, sample->along, altitude))
      best = sample;
  }
  return best;
}
}  // namespace stars::aviation
