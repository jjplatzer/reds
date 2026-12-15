#pragma once
#include <QMap>

#include "adsbtrace.h"
#include "trajectory.h"
namespace stars::net {
class RecoveryPath {
 public:
  static std::optional<RecoveryPath> between(const TrajectoryAnchor& first,
                                             const TrajectoryAnchor& next,
                                             qint64 receipt,
                                             const adsb::Slice& slice);
  // Valid from the first measurement through the successor's receipt.
  QPointF at(qint64 when) const;

 private:
  friend struct RecoveryExperiment;
  friend struct ContinuityExperiment;
  static std::optional<RecoveryPath> checked(const TrajectoryAnchor& first,
                                             const TrajectoryAnchor& next,
                                             qint64 receipt,
                                             const adsb::Slice& slice,
                                             qint64 limit, int capacity = 128);
  QMap<qint64, QPointF> points_;
};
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
