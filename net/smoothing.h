#pragma once
#include <functional>
#include <vector>

#include "adsbtrace.h"
#include "trajectory.h"
namespace stars::net::smoothing {
constexpr double degree = 60 * 1852., knot = 1852. / 3600;
struct Frame {
  QPointF origin;
  double east;
  Frame(QPointF a, QPointF b);
  QPointF local(QPointF p) const;
};
enum class Model { CV, CA, Residual, Cubic };
struct Noise {
  double position = 144, velocity = 9, bias = 225, correlation = .5;
  std::function<std::optional<QPointF>(qint64, QPointF)> acceleration;
};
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
std::optional<Curve> fit(TrajectoryAnchor a, TrajectoryAnchor b,
                         const adsb::Slice& slice, Model model, bool velocity,
                         double noise, Noise tuning = {});
}  // namespace stars::net::smoothing
