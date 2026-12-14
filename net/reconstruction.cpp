#include "reconstruction.h"

#include <algorithm>
#include <cmath>

#include "track.h"
namespace stars::net {
std::optional<Reconstruction> Reconstruction::original(
    const TrajectoryAnchor& a, const TrajectoryAnchor& b, qint64 receipt,
    const adsb::Slice& slice, const char** reason) {
  if (receipt - b.timeMs > Traffic::coastSeconds * 1000) return {};
  if (b.timeMs - a.timeMs > TrajectorySegment::maxGapMs ||
      receipt - a.timeMs > Traffic::coastSeconds * 1000) {
    if (receipt >= b.timeMs) {
      if (auto p = RecoveryPath::between(a, b, receipt, slice))
        return Reconstruction(std::move(*p));
    }
    return {};
  }
  if (auto p = AssistedSegment::between(a, b, slice, reason))
    return Reconstruction(std::move(*p));
  return {};
}

bool Reconstruction::fit(const TrajectoryAnchor& a, const TrajectoryAnchor& b,
                         qint64 receipt, const adsb::Slice& slice) {
  using adsb::Observation;
  constexpr qint64 correction = 156;
  const auto until =
      std::holds_alternative<RecoveryPath>(original_) ? receipt : b.timeMs;
  if (receipt < b.timeMs || until - a.timeMs > TrackRecovery::maxDurationMs)
    return false;
  smoothing::Frame frame(a.position, b.position);
  auto end = frame.local(b.position);
  if (std::hypot(end.x(), end.y()) < 1) return false;
  // Copy the shifted bracket and one neighbour each side for duplicate
  // detection. Never copy the whole daily trace or mutate a shared slice.
  auto lo = std::ranges::upper_bound(slice.points, a.timeMs + correction, {},
                                     &Observation::timeMs);
  auto hi = std::ranges::lower_bound(slice.points, until + correction, {},
                                     &Observation::timeMs);
  if (lo == slice.points.begin() || hi == slice.points.end() || hi - lo > 127)
    return false;
  --lo;
  if (lo != slice.points.begin()) --lo;
  ++hi;
  if (hi != slice.points.end()) ++hi;
  adsb::Slice shifted;
  shifted.date = slice.date;
  shifted.points.assign(lo, hi);
  bool hasVelocity = false;
  for (auto& o : shifted.points) {
    o.timeMs -= correction;
    if (o.timeMs > a.timeMs && o.timeMs < b.timeMs && o.motion.speed >= 0 &&
        o.motion.track >= 0 && o.motion.nacV != 0)
      hasVelocity = true;
  }
  if (!hasVelocity || !original(a, b, receipt, shifted, nullptr)) return false;
  auto path = smoothing::fit(a, b, shifted, smoothing::Model::CA, true, 1.);
  if (!path) return false;
  origin_ = a.position;
  finish_ = b.position;
  east_ = frame.east;
  curve_ = std::move(*path);
  return true;
}
std::optional<Reconstruction> Reconstruction::between(const TrajectoryAnchor& a,
                                                      const TrajectoryAnchor& b,
                                                      qint64 receipt,
                                                      const adsb::Slice& slice,
                                                      const char** reason) {
  auto result = original(a, b, receipt, slice, reason);
  const auto dt = b.timeMs - a.timeMs;
  // The 20–30 s band failed the predeclared RMSE guard.
  if (result && ((dt >= 5000 && dt < 20000) || dt >= 30000))
    result->fit(a, b, receipt, slice);
  return result;
}
QPointF Reconstruction::originalAt(qint64 when) const {
  if (auto* path = std::get_if<RecoveryPath>(&original_)) return path->at(when);
  return *std::get<AssistedSegment>(original_).at(when);
}
QPointF Reconstruction::at(qint64 when) const {
  if (curve_.knots.empty() || when > curve_.knots.back().time)
    return originalAt(when);
  if (when == curve_.knots.front().time) return origin_;
  if (when == curve_.knots.back().time) return finish_;
  auto p = curve_.at(when);
  return {std::remainder(origin_.x() + p.x() / east_, 360.),
          origin_.y() + p.y() / smoothing::degree};
}
}  // namespace stars::net
