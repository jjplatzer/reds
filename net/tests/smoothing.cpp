#include "smoothing.h"

#include <cmath>
#include <numbers>
namespace stars::net::experiment {
// True headings and wind-from directions are clockwise from north. Require
// simultaneous wind and TAS closure before assuming locally steady wind.
std::optional<QPointF> acceleration(const Supplement& m, QPointF ground,
                                    int sensor) {
  auto length = [](QPointF p) { return std::hypot(p.x(), p.y()); };
  constexpr double rad = std::numbers::pi / 180;
  double speed = std::hypot(ground.x(), ground.y());
  if (!(speed >= 30 && speed < 350)) return {};
  if (sensor == 1 && std::abs(m.rate) <= 6) {
    auto a = QPointF(ground.y(), -ground.x()) * (m.rate * rad);
    if (std::hypot(a.x(), a.y()) <= 7) return a;
  }
  if (sensor == 2 && std::abs(m.bank) <= 35 && m.tas >= 60 && m.tas <= 700 &&
      m.windSpeed >= 0 && m.windSpeed <= 200 && m.heading >= 0 &&
      m.heading <= 360 && m.windFrom >= 0 && m.windFrom <= 360) {
    auto unit = [&](double d) {
      return QPointF(std::sin(d * rad), std::cos(d * rad));
    };
    auto air = unit(m.heading);
    if (length((air * m.tas - unit(m.windFrom) * m.windSpeed) * knot - ground) <
        10)
      return QPointF(air.y(), -air.x()) * (9.80665 * std::tan(m.bank * rad));
  }
  return {};
}
std::optional<Curve> smooth(TrajectoryAnchor a, TrajectoryAnchor b,
                            const adsb::Slice& slice, Model model,
                            bool velocity, double noise, Tuning tuning) {
  smoothing::Noise parameters{
      tuning.position, tuning.velocity, tuning.bias, tuning.correlation, {}};
  if (tuning.extras)
    parameters.acceleration = [&](qint64 t,
                                  QPointF v) -> std::optional<QPointF> {
      auto it = tuning.extras->find(t - tuning.shift);
      return it == tuning.extras->end()
                 ? std::nullopt
                 : acceleration(it->second, v, tuning.sensor);
    };
  return smoothing::fit(a, b, slice, model, velocity, noise, parameters);
}
}  // namespace stars::net::experiment
