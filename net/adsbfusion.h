#pragma once
#include "adsbtrace.h"
#include "trajectory.h"
namespace stars::net {
class AssistedSegment {
 public:
  static std::optional<AssistedSegment> between(
      const TrajectoryAnchor& first, const TrajectoryAnchor& last,
      const adsb::Slice& slice, const char** rejection = nullptr);
  std::optional<QPointF> at(qint64 time, double weight = .5) const;

 private:
  struct Knot {
    qint64 time;
    QPointF metres;
  };
  AssistedSegment(TrajectorySegment b, QPointF origin, double east)
      : baseline_(b), origin_(origin), east_(east) {}
  TrajectorySegment baseline_;
  QPointF origin_;
  double east_;
  std::vector<Knot> path_;
  QPointF metric(QPointF p) const;
};
}  // namespace stars::net
