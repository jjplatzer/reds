#pragma once
#include "net/adsbfusion.h"

namespace stars::net {
// Only the offline target can request the longer validation horizon.
struct RecoveryExperiment {
  static auto check(const TrajectoryAnchor& a, const TrajectoryAnchor& b,
                    qint64 receipt, const adsb::Slice& slice) {
    return RecoveryPath::checked(a, b, receipt, slice, 120000);
  }
};
namespace experiment {
constexpr double degree = 60 * 1852., knot = 1852. / 3600;
struct Frame {
  QPointF origin;
  double east;
  Frame(QPointF a, QPointF b);
  QPointF local(QPointF p) const;
};
enum class Model { CV, CA, Residual, Cubic };
struct Knot {
  qint64 time;
  QPointF p, v;
};
struct Curve {
  std::vector<Knot> knots;
  QPointF at(qint64 time) const;
};
// Precondition: lifecycle, identity and the complete ADS-B chain passed
// validation.
std::optional<Curve> smooth(TrajectoryAnchor a, TrajectoryAnchor b,
                            const adsb::Slice& slice, Model model,
                            bool velocity, double noise);
}  // namespace experiment
}  // namespace stars::net
