#pragma once
#include <map>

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
// Experimental sparse metadata stays outside the production trace cache.
struct Supplement {
  float rate, bank, tas, heading, windSpeed, windFrom;
  int phase, category;
};
using Extras = std::map<qint64, Supplement>;
struct Tuning {
  double position = 144, velocity = 9, bias = 225, correlation = .5;
  const Extras* extras = nullptr;
  int sensor = 0, shift = 0;
};
std::optional<QPointF> acceleration(const Supplement& m, QPointF ground,
                                    int sensor);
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
                            bool velocity, double noise, Tuning tuning = {});
}  // namespace experiment
}  // namespace stars::net
