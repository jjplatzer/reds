#include "ca.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "radar/latlon.h"
#include "util/resources.h"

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
void ConflictPlayback::configure(const QString& facility,
                                 const QMap<QString, QPointF>& airports) {
  clear();
  available_ = false;
  zones_.clear();
  static const auto sites =
      QJsonDocument::fromJson(
          util::readCompressedResource(":/resources/geo/ca.json.zst"))
          .object();
  if (!sites.value(facility).isArray()) return;
  auto point = [](QJsonValue v) {
    auto a = v.toArray();
    return QPointF(a.at(0).toDouble(), a.at(1).toDouble());
  };
  for (auto value : sites.value(facility).toArray()) {
    auto z = value.toObject();
    Zone zone{};
    zone.floor = z["floor"].toInt();
    zone.ceiling = z["ceiling"].toInt();
    if (z.contains("radius")) {
      zone.radius = z["radius"].toDouble();
      auto c = z["center"];
      if (c.isString()) {
        auto airport = airports.constFind(c.toString());
        if (airport == airports.cend()) return;
        zone.center = *airport;
      } else
        zone.center = point(c);
    } else
      for (auto vertex : z["vertices"].toArray())
        zone.polygon.append(point(vertex));
    zones_.append(zone);
  }
  available_ = true;
}
void ConflictPlayback::update(const ConflictDetector& detector,
                              const QMap<QString, net::RadarTrack>& tracks,
                              const QMap<QString, int>& volumes, qint64 now,
                              bool ca, bool mci,
                              const QMap<QString, QString>& suppressed) {
  QMap<Pair, ConflictEvent> next;
  QList<const net::RadarTrack*> candidates;
  double maxNorth = 0;
  if (available_ && (ca || mci))
    for (const auto& track : tracks) {
      const auto& r = track.report;
      if (suppressed.value(r.number) == allConflictCodes || !eligible(r, now))
        continue;
      const bool suppressed =
          std::ranges::any_of(zones_, [&](const Zone& zone) {
            if (*r.altitude < zone.floor || *r.altitude > zone.ceiling)
              return false;
            return zone.radius > 0
                       ? radar::distanceNM(zone.center, *r.location) <
                             zone.radius
                       : radar::ringContains(zone.polygon, *r.location);
          });
      if (!suppressed) {
        candidates.append(&track);
        if (r.velocity)
          maxNorth = std::max(maxNorth, std::abs(r.velocity->y()));
      }
    }
  std::ranges::sort(candidates, {}, [](const net::RadarTrack* t) {
    return t->report.location->y();
  });
  // Include travel from MRT to playback time and through the prediction window.
  const double latitudeBound =
      (1.5 + 2 * maxNorth * (30. + detector.lookaheadSeconds) / 3600.) / 59.9;
  for (int i = 0; i < candidates.size(); ++i)
    for (int j = i + 1; j < candidates.size(); ++j) {
      auto* first = candidates[i];
      auto* second = candidates[j];
      if (second->report.location->y() - first->report.location->y() >
          latitudeBound)
        break;
      if (first->report.number > second->report.number)
        std::swap(first, second);
      const auto& a = *first;
      const auto& b = *second;
      const auto& x = a.report;
      const auto& y = b.report;
      if (!x.plan && !y.plan) continue;
      const bool associated = x.plan && y.plan;
      if (associated &&
          (!ca || (volumes.contains(x.number) &&
                   volumes.value(x.number) == volumes.value(y.number, -1))))
        continue;
      if (!associated && !mci) continue;
      const QString code = associated ? QString{} : (x.plan ? y : x).beacon;
      if (!associated && !code.isEmpty() &&
          suppressed.value((x.plan ? x : y).number) == code)
        continue;
      Pair key{x.number, y.number};
      auto old = events_.constFind(key);
      const auto identity = [](const net::RadarTrack& t) {
        const auto& r = t.report;
        return ConflictIdentity{t.firstMrtMs, r.address,
                                r.plan ? r.plan->sfpn : QString{},
                                r.plan ? r.plan->acid : QString{}};
      };
      auto firstId = identity(a), secondId = identity(b);
      bool same = old != events_.cend() && old->first == firstId &&
                  old->second == secondId &&
                  old->kind == (associated ? Conflict::CA : Conflict::MCI) &&
                  old->intruderCode == code && old->sinceMs <= now;
      auto kind = detector.trackConflict(x, y, now, same);
      if (kind != Conflict::None)
        next.insert(key,
                    {kind, firstId, secondId, same ? old->sinceMs : now, code});
    }
  events_ = std::move(next);
}
}  // namespace stars
