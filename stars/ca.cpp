#include "ca.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace stars {
namespace {
constexpr double rad = std::numbers::pi / 180;
bool eligible(const net::TrackReport& r, qint64 now) {
  return !r.number.isEmpty() && !r.pseudo && r.location && r.altitude &&
         r.mrtMs > 0 && now - r.mrtMs >= -2000 && now - r.mrtMs <= 30000 &&
         (!r.plan || (!r.plan->deleted && !r.plan->suspended));
}
double cross(QPointF a, QPointF b) { return a.x() * b.y() - a.y() * b.x(); }
bool diverging(QPointF r, QPointF a, QPointF b) {
  const auto speed = [](QPointF v) { return std::hypot(v.x(), v.y()); };
  const double det = cross(a, b);
  if (speed(a) < 1 || speed(b) < 1 ||
      std::abs(det) <= 1e-10 * speed(a) * speed(b))
    return false;
  const double angle = std::abs(std::atan2(det, QPointF::dotProduct(a, b)));
  return angle >= 15 * rad && !(cross(r, b) / det > 0 && cross(r, a) / det > 0);
}
// Both limits must be reached at the same instant in the adapted prediction
// window.
bool predicted(QPointF r, QPointF v, double height, double rate, double radius,
               bool continuing, int horizon) {
  const double distance = std::hypot(r.x(), r.y());
  if (continuing && distance <= radius + .1 && std::abs(height) <= 400)
    return true;
  double start = 0, end = horizon;
  if (rate == 0) {
    if (std::abs(height) > 300) return false;
  } else {
    double a = (-300 - height) / rate, b = (300 - height) / rate;
    start = std::max(start, std::min(a, b));
    end = std::min(end, std::max(a, b));
  }
  const double vv = QPointF::dotProduct(v, v), rv = QPointF::dotProduct(r, v);
  const double c = QPointF::dotProduct(r, r) - radius * radius;
  if (vv == 0) {
    if (c > 0) return false;
  } else {
    const double disc = std::fma(-vv, c, rv * rv);
    if (disc < -32 * std::numeric_limits<double>::epsilon() *
                   (rv * rv + std::abs(vv * c)))
      return false;
    const double q = -rv - std::copysign(std::sqrt(std::max(0., disc)), rv);
    const double a = q / vv, b = q == 0 ? 0 : c / q;
    start = std::max(start, std::min(a, b));
    end = std::min(end, std::max(a, b));
  }
  if (start > end) return false;
  if (continuing || distance > radius || std::abs(height) > 300 ||
      distance <= .001)
    return true;
  return rv <= distance * .1 / 3600 &&
         !(height * rate > 0 &&
           (end == 0 || std::abs(height) / 300 >= distance / radius));
}
}  // namespace
Conflict ConflictDetector::trackConflict(const net::TrackReport& a,
                                         const net::TrackReport& b, qint64 now,
                                         bool continuing, double radius) const {
  if (!eligible(a, now) || !eligible(b, now) || a.number == b.number ||
      (!a.plan && !b.plan))
    return Conflict::None;
  const double lon = std::remainder(b.location->x() - a.location->x(), 360.);
  const double lat = b.location->y() - a.location->y();
  const double ca = std::cos(a.location->y() * rad),
               cb = std::cos(b.location->y() * rad);
  QPointF r(lon * 30 * (ca + cb), lat * 60);
  double h = double(*b.altitude) - *a.altitude;
  if (!a.plan || !b.plan || !a.velocity || !b.velocity) {
    const double hav = std::pow(std::sin(lat * rad / 2), 2) +
                       ca * cb * std::pow(std::sin(lon * rad / 2), 2);
    const double nm =
        2 * 3440.065 * std::asin(std::sqrt(std::clamp(hav, 0., 1.)));
    if (a.plan && b.plan)
      return nm <= radius + (continuing ? .1 : 0) &&
                     std::abs(h) <= (continuing ? 400 : 300)
                 ? Conflict::CA
                 : Conflict::None;
    const auto code = (!a.plan ? a : b).beacon.trimmed();
    if (code.size() != 4 || !std::ranges::all_of(code, [](QChar c) {
          return c >= '0' && c <= '7';
        }))
      return Conflict::None;
    return nm <= 1.5 && std::abs(h) <= 495 &&
                   !(a.velocity && b.velocity &&
                     diverging(r, *a.velocity, *b.velocity))
               ? Conflict::MCI
               : Conflict::None;
  }
  const double ageA = (now - a.mrtMs) / 1000., ageB = (now - b.mrtMs) / 1000.;
  r += (*b.velocity * ageB - *a.velocity * ageA) / 3600.;
  double rate = 0;
  if (a.verticalRate && b.verticalRate) {
    h += (*b.verticalRate * ageB - *a.verticalRate * ageA) / 60;
    rate = (*b.verticalRate - *a.verticalRate) / 60;
  }
  return predicted(r, (*b.velocity - *a.velocity) / 3600., h, rate, radius,
                   continuing, lookaheadSeconds)
             ? Conflict::CA
             : Conflict::None;
}
}  // namespace stars
