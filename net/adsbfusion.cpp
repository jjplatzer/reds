#include "adsbfusion.h"

#include <QTimeZone>
#include <algorithm>
#include <cmath>
#include <numbers>

#include "track.h"
namespace stars::net {
namespace {
constexpr double degree = 1852. * 60, maxSpeed = 800. * 1852 / 3600;
double norm(QPointF p) { return std::hypot(p.x(), p.y()); }
QPointF metres(QPointF from, QPointF to, double east) {
  return {std::remainder(to.x() - from.x(), 360.) * east,
          (to.y() - from.y()) * degree};
}
using Iterator = std::vector<adsb::Observation>::const_iterator;
std::optional<std::pair<Iterator, Iterator>> bracket(const adsb::Slice& slice,
                                                     qint64 begin, qint64 end,
                                                     double east,
                                                     const char*& reason,
                                                     int capacity = 128) {
  auto reject = [&](const char* why) {
    reason = why;
    return std::nullopt;
  };
  const auto& pts = slice.points;
  auto left =
      std::ranges::upper_bound(pts, begin, {}, &adsb::Observation::timeMs);
  auto right =
      std::ranges::lower_bound(pts, end, {}, &adsb::Observation::timeMs);
  if (left == pts.begin() || right == pts.end())
    return reject("missing bracket");
  --left;
  if (right - left > capacity || left->timeMs / 86400000 != begin / 86400000 ||
      right->timeMs / 86400000 != end / 86400000)
    return reject("chain extent");
  if ((left != pts.begin() && (left - 1)->timeMs == left->timeMs) ||
      (right + 1 != pts.end() && (right + 1)->timeMs == right->timeMs))
    return reject("duplicate timestamp");
  for (auto i = left; i <= right; ++i) {
    if (i->ambiguous || !i->hasPosition || (i->flags & 1) ||
        !(std::abs(i->position.x()) <= 180 &&
          std::abs(i->position.y()) <= 90) ||
        (i->source != adsb::Source::Adsb && i->source != adsb::Source::Adsr))
      return reject("observation quality or source");
    if (i == left) continue;
    const auto dt = i->timeMs - (i - 1)->timeMs;
    if (i->breakBefore || (i->flags & 2) || dt <= 0 || dt > 20000 ||
        norm(metres((i - 1)->position, i->position, east)) >
            maxSpeed * dt / 1000.)
      return reject("edge discontinuity, gap or speed");
  }
  return std::pair{left, right};
}
QPointF blend(QPointF a, QPointF b, double u) {
  return {std::remainder(a.x() + std::remainder(b.x() - a.x(), 360.) * u, 360.),
          a.y() + (b.y() - a.y()) * u};
}
}  // namespace
std::optional<RecoveryPath> RecoveryPath::between(const TrajectoryAnchor& a,
                                                  const TrajectoryAnchor& b,
                                                  qint64 receipt,
                                                  const adsb::Slice& slice) {
  return checked(a, b, receipt, slice, TrackRecovery::maxDurationMs);
}
std::optional<RecoveryPath> RecoveryPath::checked(const TrajectoryAnchor& a,
                                                  const TrajectoryAnchor& b,
                                                  qint64 receipt,
                                                  const adsb::Slice& slice,
                                                  qint64 limit, int capacity) {
  const auto end = std::max(b.timeMs, receipt);
  if (b.timeMs <= a.timeMs || end - a.timeMs > limit ||
      a.timeMs / 86400000 != end / 86400000 ||
      slice.date !=
          QDateTime::fromMSecsSinceEpoch(a.timeMs, QTimeZone::utc()).date())
    return {};
  const double east = degree * std::cos((a.position.y() + b.position.y()) *
                                        std::numbers::pi / 360);
  const char* reason = nullptr;
  auto chain = bracket(slice, a.timeMs, end, east, reason, capacity);
  if (!chain) return {};
  RecoveryPath result;
  auto [left, right] = *chain;
  for (auto it = left; it <= right; ++it)
    result.points_.insert(it->timeMs, it->position);
  // Real turns can depart considerably from a straight TAIS chord. Confirm
  // identity spatially at both MRTs, then follow the measured ADS-B turn.
  const auto firstOffset = metres(result.at(a.timeMs), a.position, east);
  const auto lastOffset = metres(result.at(b.timeMs), b.position, east);
  if (!(norm(firstOffset) <= 100 && norm(lastOffset) <= 100 && east > 1))
    return {};
  result.points_.insert(a.timeMs, result.at(a.timeMs));
  result.points_.insert(b.timeMs, result.at(b.timeMs));
  for (auto it = result.points_.begin(); it != result.points_.end(); ++it) {
    double u =
        std::clamp(double(it.key() - a.timeMs) / (b.timeMs - a.timeMs), 0., 1.);
    auto offset = firstOffset * (1 - u) + lastOffset * u;
    it.value() += QPointF(offset.x() / east, offset.y() / degree);
    it->setX(std::remainder(it->x(), 360.));
    if (std::abs(it->y()) > 90) return {};
    if (it != result.points_.begin()) {
      auto previous = std::prev(it);
      if (norm(metres(previous.value(), it.value(), east)) >
          maxSpeed * (it.key() - previous.key()) / 1000.)
        return {};
    }
  }
  return result;
}
QPointF RecoveryPath::at(qint64 when) const {
  auto hi = points_.lowerBound(when);
  if (hi.key() == when) return hi.value();
  auto lo = std::prev(hi);
  return blend(lo.value(), hi.value(),
               double(when - lo.key()) / (hi.key() - lo.key()));
}
QPointF AssistedSegment::metric(QPointF p) const {
  return {std::remainder(p.x() - origin_.x(), 360.) * east_,
          (p.y() - origin_.y()) * degree};
}
std::optional<AssistedSegment> AssistedSegment::between(
    const TrajectoryAnchor& a, const TrajectoryAnchor& b,
    const adsb::Slice& slice, const char** rejection) {
  if (rejection) *rejection = nullptr;
  auto reject = [&](const char* reason) -> std::optional<AssistedSegment> {
    if (rejection) *rejection = reason;
    return std::nullopt;
  };
  auto base = TrajectorySegment::between(a, b);
  if (!base) return reject("invalid TAIS segment");
  if (a.timeMs / 86400000 != b.timeMs / 86400000 ||
      slice.date !=
          QDateTime::fromMSecsSinceEpoch(a.timeMs, QTimeZone::utc()).date())
    return reject("UTC day");
  AssistedSegment segment{*base, a.position,
                          degree * std::cos((a.position.y() + b.position.y()) *
                                            std::numbers::pi / 360)};
  auto chord = segment.metric(b.position);
  if (norm(chord) < 1) return reject("stationary chord");
  const char* reason = nullptr;
  auto chain = bracket(slice, a.timeMs, b.timeMs, segment.east_, reason);
  if (!chain) return reject(reason);
  auto [left, right] = *chain;
  auto interpolate = [&](auto lo, auto hi, qint64 t) {
    auto p = segment.metric(lo->position);
    return p + (segment.metric(hi->position) - p) *
                   (double(t - lo->timeMs) / (hi->timeMs - lo->timeMs));
  };
  auto start = interpolate(left, left + 1, a.timeMs),
       finish = interpolate(right - 1, right, b.timeMs);
  if (norm(start) > 100 || norm(chord - finish) > 100)
    return reject("endpoint mismatch");
  auto& path = segment.path_;
  path.push_back({a.timeMs, {}});
  for (auto i = left + 1; i < right; ++i) {
    if (i->timeMs <= a.timeMs || i->timeMs >= b.timeMs) continue;
    double u = double(i->timeMs - a.timeMs) / (b.timeMs - a.timeMs);
    path.push_back({i->timeMs, segment.metric(i->position) - start * (1 - u) +
                                   (chord - finish) * u});
  }
  // The anchored polyline is linear between knots. Checking its latitude at
  // each knot bounds the whole corrected path, including near the poles.
  for (const auto& knot : path)
    if (std::abs(a.position.y() + knot.metres.y() / degree) > 90)
      return reject("invalid corrected latitude");
  if (path.size() == 1) return reject("no interior observation");
  path.push_back({b.timeMs, chord});
  for (size_t i = 1; i < path.size(); ++i) {
    auto lo = path[i - 1], hi = path[i];
    double dt = (hi.time - lo.time) / 1000.;
    auto v = (hi.metres - lo.metres) / dt;
    auto v0 = base->velocityAt(lo.time), v1 = base->velocityAt(hi.time);
    auto b0 = segment.metric(*base->at(lo.time)),
         b1 = segment.metric(*base->at(hi.time));
    auto d0 = lo.metres - b0, d1 = hi.metres - b1;
    // Cubic residual and quadratic velocity stay inside their Bezier control
    // hulls.
    for (auto d : {d0, d0 + (v - v0) * (dt / 3), d1 - (v - v1) * (dt / 3), d1})
      if (norm(d) > 50) return reject("residual envelope");
    for (auto speed : {v, v0, v1, (b1 - b0) * (3 / dt) - v0 - v1})
      if (norm(speed) > maxSpeed || QPointF::dotProduct(speed, chord) < -1e-6)
        return reject("speed or backtracking");
  }
  return segment;
}
std::optional<QPointF> AssistedSegment::at(qint64 time, double weight) const {
  auto baseline = baseline_.at(time);
  if (!baseline || !(weight >= 0 && weight <= 1)) return {};
  if (!weight || time == path_.front().time || time == path_.back().time)
    return baseline;
  auto hi = std::ranges::lower_bound(path_, time, {}, &Knot::time);
  auto lo = hi - 1;
  auto p = lo->metres + (hi->metres - lo->metres) *
                            (double(time - lo->time) / (hi->time - lo->time));
  p = p * weight + metric(*baseline) * (1 - weight);
  return QPointF(std::remainder(origin_.x() + p.x() / east_, 360.),
                 origin_.y() + p.y() / degree);
}
}  // namespace stars::net
