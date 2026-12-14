#include "finals.h"

#include <QHash>
#include <QList>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>

#include "navigation.h"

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
// The compiler resolves and validates each leg. Derive projection coefficients
// locally so libm rounding stays native and the database is platform
// independent.
Leg makeLeg(QPointF from, QPointF to, int radius, QPointF center) {
  Leg leg;
  if (radius) {
    leg.origin = center;
    leg.clockwise = radius > 0;
    leg.cosine = std::cos(center.y() * pi / 180);
    leg.radius = std::abs(double(radius)) / 1000.;
    leg.startAngle = bearing(leg.project(from));
    leg.sweep = angle(leg.startAngle, bearing(leg.project(to)), leg.clockwise);
    leg.length = leg.radius * leg.sweep;
  } else {
    leg.origin = from;
    leg.cosine = std::cos((from.y() + to.y()) * pi / 360);
    const auto vector = leg.project(to);
    leg.length = norm(vector);
    if (leg.length < .05) throw std::runtime_error("Invalid final segment");
    leg.direction = vector / leg.length;
  }
  return leg;
}

QHash<QString, QList<Final>> loadFinals() {
  const auto& db = navigation();
  auto bytes = db.routes();
  const auto take = [&](qsizetype n) {
    if (bytes.size() < n)
      throw std::runtime_error("Truncated navigation route");
    const auto field = bytes.first(n);
    bytes = bytes.sliced(n);
    return field;
  };
  const auto word = [&] { return qFromBigEndian<qint32>(take(4).data()); };
  const auto text = [&](int width) {
    const auto field = take(width);
    const auto end = field.indexOf('\0');
    return QString::fromLatin1(end < 0 ? field : field.first(end));
  };
  QHash<QString, QList<Final>> finals;
  for (quint32 i = 0; i < db.routeCount(); ++i) {
    auto& list = finals[text(4)];
    Final route;
    route.id = text(6);
    route.runway = text(3);
    const int count = word();
    if (count < 2 || count > bytes.size() / 20)
      throw std::runtime_error("Invalid final size");
    route.fixes.reserve(count);
    route.legs.reserve(count - 1);
    for (int j = 0; j < count; ++j) {
      Fix fix;
      fix.point = db.point(word());
      if (const int low = word()) fix.minimum = low;
      if (const int high = word()) fix.maximum = high;
      if (const int ref = word(); ref != std::numeric_limits<qint32>::min())
        fix.reference = ref;
      const int radius = word();
      if ((!j || j == count - 1) && !fix.reference)
        throw std::runtime_error("Missing final altitude");
      if (j) {
        const auto& previous = route.fixes.last();
        auto leg = makeLeg(previous.point, fix.point, radius,
                           radius ? db.point(word()) : QPointF());
        fix.along = previous.along + leg.length;
        route.legs.append(leg);
      }
      route.fixes.append(fix);
    }
    list.append(std::move(route));
  }
  if (!bytes.empty()) throw std::runtime_error("Trailing navigation data");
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
