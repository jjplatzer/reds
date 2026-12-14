#include "smoothing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace stars::net::experiment {
Frame::Frame(QPointF a, QPointF b)
    : origin(a),
      east(degree * std::cos((a.y() + b.y()) * std::numbers::pi / 360)) {}
QPointF Frame::local(QPointF p) const {
  return {std::remainder(p.x() - origin.x(), 360.) * east,
          (p.y() - origin.y()) * degree};
}
QPointF Curve::at(qint64 time) const {
  auto r = std::ranges::lower_bound(knots, time, {}, &Knot::time);
  if (r == knots.end()) return knots.back().p;
  if (r == knots.begin() || r->time == time) return r->p;
  const auto& l = *std::prev(r);
  double dt = (r->time - l.time) / 1000., u = (time - l.time) / (dt * 1000),
         v = 1 - u;
  return l.p + (r->p - l.p) * (u * u * (3 - 2 * u)) +
         (l.v * v - r->v * u) * (dt * u * v);
}
namespace {
// Independent horizontal axes share one covariance. Last two states model
// correlated position offsets at the two ends of the surveillance interval.
constexpr int n = 5;
using Row = std::array<double, n>;
using Matrix = std::array<Row, n>;
using State = std::array<QPointF, n>;
struct Estimate {
  State x{};
  Matrix p{};
};
Matrix identity() {
  Matrix a{};
  for (int i = 0; i < n; ++i) a[i][i] = 1;
  return a;
}
State applyMatrix(const Matrix& a, const State& x) {
  State y{};
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) y[i] += x[j] * a[i][j];
  return y;
}
Matrix sandwich(const Matrix& f, const Matrix& p) {
  Matrix t{}, out{};
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++)
      for (int k = 0; k < n; k++) t[i][j] += f[i][k] * p[k][j];
  for (int i = 0; i < n; i++)
    for (int j = 0; j <= i; j++) {
      for (int k = 0; k < n; k++) out[i][j] += t[i][k] * f[j][k];
      out[j][i] = out[i][j];
    }
  return out;
}
void observe(Estimate& s, Row h, QPointF z, double variance) {
  const double measurement = variance;
  Row k{};
  for (int i = 0; i < n; i++) {
    z -= s.x[i] * h[i];
    for (int j = 0; j < n; j++) k[i] += s.p[i][j] * h[j];
    variance += h[i] * k[i];
  }
  Matrix f = identity();
  for (int i = 0; i < n; i++) {
    k[i] /= variance;
    s.x[i] += z * k[i];
    for (int j = 0; j < n; j++) f[i][j] -= k[i] * h[j];
  }
  // Joseph form also supports the zero-noise endpoint constraint.
  s.p = sandwich(f, s.p);
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) s.p[i][j] += measurement * k[i] * k[j];
}
Matrix transition(double t, bool ca) {
  auto f = identity();
  f[0][1] = t;
  if (ca) {
    f[0][2] = t * t / 2;
    f[1][2] = t;
  }
  return f;
}
Estimate predict(const Estimate& s, double t, bool ca, double q) {
  auto f = transition(t, ca);
  Estimate next{applyMatrix(f, s.x), sandwich(f, s.p)};
  // Integrated white acceleration (CV) or jerk (CA).
  int order = ca ? 2 : 1;
  constexpr double factorial[] = {1, 1, 2};
  for (int i = 0; i <= order; i++)
    for (int j = 0; j <= order; j++) {
      int power = 2 * order - i - j + 1;
      next.p[i][j] += q * std::pow(t, power) /
                      (power * factorial[order - i] * factorial[order - j]);
    }
  return next;
}
// Solve P_pred y = smoothed - predicted by Cholesky. Only posterior
// means are needed, so no inverse or backward covariance is formed.
bool backward(Estimate& s, const Estimate& pred, const State& next,
              const Matrix& f) {
  Matrix l{};
  State y{};
  for (int i = 0; i < n; i++) {
    y[i] = next[i] - pred.x[i];
    for (int j = 0; j <= i; j++) {
      double v = pred.p[i][j];
      for (int k = 0; k < j; k++) v -= l[i][k] * l[j][k];
      if (i == j) {
        if (!(v > 0)) return false;
        l[i][i] = std::sqrt(v);
      } else {
        l[i][j] = v / l[j][j];
        y[i] -= y[j] * l[i][j];
      }
    }
    y[i] /= l[i][i];
  }
  State tmp{};
  for (int i = n - 1; i >= 0; i--) {
    for (int j = i + 1; j < n; j++) y[i] -= y[j] * l[j][i];
    y[i] /= l[i][i];
    for (int j = 0; j < n; j++) tmp[j] += y[i] * f[i][j];
  }
  auto correction = applyMatrix(s.p, tmp);
  for (int i = 0; i < n; i++) s.x[i] += correction[i];
  return true;
}
double norm(QPointF p) { return std::hypot(p.x(), p.y()); }
// The chain has passed the same bracket and quality checks as the polyline.
std::optional<Curve> cubic(const adsb::Slice& slice, Frame frame, qint64 begin,
                           qint64 end, QPointF finish) {
  const auto& points = slice.points;
  auto left =
      std::ranges::upper_bound(points, begin, {}, &adsb::Observation::timeMs);
  auto right =
      std::ranges::lower_bound(points, end, {}, &adsb::Observation::timeMs);
  if (left == points.begin() || right == points.end() || right - left > 127)
    return {};
  auto position = [&](auto it, qint64 t) {
    auto a = frame.local((it - 1)->position);
    return a +
           (frame.local(it->position) - a) *
               (double(t - (it - 1)->timeMs) / (it->timeMs - (it - 1)->timeMs));
  };
  auto shift = -position(left, begin);
  auto drift =
      (finish - position(right, end) - shift) * (1000. / (end - begin));
  Curve c;
  auto& k = c.knots;
  k.push_back({begin, {}, {}});
  for (auto it = left; it != right; ++it) {
    if (it->timeMs <= k.back().time || it->breakBefore || it->ambiguous ||
        !it->hasPosition)
      return {};
    k.push_back({it->timeMs,
                 frame.local(it->position) + shift +
                     drift * ((it->timeMs - begin) / 1000.),
                 {}});
  }
  k.push_back({end, finish, {}});
  if (k.size() < 3) return {};
  auto slope = [](const Knot& a, const Knot& b) {
    return (b.p - a.p) * (1000. / (b.time - a.time));
  };
  k.front().v = slope(k[0], k[1]);
  k.back().v = slope(k[k.size() - 2], k.back());
  for (size_t i = 1; i + 1 < k.size(); i++) {
    auto& p = k[i];
    auto v = slope(k[i - 1], k[i + 1]);
    auto m = (left + (i - 1))->motion;
    if (m.speed >= 0 && m.speed <= 8000 && m.track >= 0 && m.nacV != 0) {
      double theta = m.track * std::numbers::pi / 1800;
      auto measured =
          QPointF(std::sin(theta), std::cos(theta)) * (m.speed * knot / 10) +
          drift;
      if (norm(measured - v) < 30) v = measured;
    }
    p.v = v;
  }
  return c;
}
}  // namespace
// True headings and wind-from directions are clockwise from north. Require
// simultaneous wind and TAS closure before assuming locally steady wind.
std::optional<QPointF> acceleration(const Supplement& m, QPointF ground,
                                    int sensor) {
  constexpr double rad = std::numbers::pi / 180;
  double speed = norm(ground);
  if (!(speed >= 30 && speed < 350)) return {};
  if (sensor == 1 && std::abs(m.rate) <= 6) {
    auto a = QPointF(ground.y(), -ground.x()) * (m.rate * rad);
    if (norm(a) <= 7) return a;
  }
  if (sensor == 2 && std::abs(m.bank) <= 35 && m.tas >= 60 && m.tas <= 700 &&
      m.windSpeed >= 0 && m.windSpeed <= 200 && m.heading >= 0 &&
      m.heading <= 360 && m.windFrom >= 0 && m.windFrom <= 360) {
    auto unit = [&](double d) {
      return QPointF(std::sin(d * rad), std::cos(d * rad));
    };
    auto air = unit(m.heading);
    if (norm((air * m.tas - unit(m.windFrom) * m.windSpeed) * knot - ground) <
        10)
      return QPointF(air.y(), -air.x()) * (9.80665 * std::tan(m.bank * rad));
  }
  return {};
}

std::optional<Curve> smooth(TrajectoryAnchor a, TrajectoryAnchor b,
                            const adsb::Slice& slice, Model model,
                            bool velocity, double noise, Tuning tuning) {
  if (!(tuning.position > 0 && tuning.velocity > 0 && tuning.bias > 0 &&
        std::abs(tuning.correlation) < 1 &&
        std::isfinite(tuning.position + tuning.velocity + tuning.bias + noise)))
    return {};
  Frame frame(a.position, b.position);
  auto end = frame.local(b.position);
  double duration = (b.timeMs - a.timeMs) / 1000.;
  if (!(duration > 0 && duration <= 120 && frame.east > 1 &&
        norm(end) <= 800 * knot * duration && noise > 0))
    return {};
  bool ca = model == Model::CA, residual = model == Model::Residual;
  auto base = TrajectorySegment::between(a, b);
  // Longer gaps have no production Hermite segment. Use the same endpoint
  // derivatives only as an experimental prior, with a chord fallback.
  auto tangent = [&](TrajectoryAnchor anchor) {
    if (base) return base->velocityAt(anchor.timeMs);
    if (anchor.velocity && norm(*anchor.velocity) <= 800 &&
        QPointF::dotProduct(*anchor.velocity, end) > 0)
      return *anchor.velocity * knot;
    return end / duration;
  };
  Curve result;
  if (model == Model::Cubic) {
    auto path = cubic(slice, frame, a.timeMs, b.timeMs, end);
    if (!path) return {};
    result = std::move(*path);
  } else {
    Curve prior{{{a.timeMs, {}, tangent(a)}, {b.timeMs, end, tangent(b)}}};
    auto offset = [&](qint64 t) { return residual ? prior.at(t) : QPointF{}; };
    struct Step {
      qint64 time;
      Estimate filtered;
    };
    std::vector<Step> steps;
    steps.reserve(132);
    Estimate s;
    s.x[1] = residual ? QPointF{} : end / duration;
    s.p[1][1] = residual ? 25 : 40000;
    s.p[2][2] = 16;
    s.p[3][3] = s.p[4][4] = tuning.bias;
    s.p[3][4] = s.p[4][3] = tuning.bias * tuning.correlation;
    auto anchorVelocity = [&](TrajectoryAnchor anchor) {
      if (velocity && !residual && anchor.velocity &&
          norm(*anchor.velocity) <= 800)
        observe(s, {0, 1}, *anchor.velocity * knot, 16);
    };
    anchorVelocity(a);
    steps.push_back({a.timeMs, s});
    auto first = std::ranges::upper_bound(slice.points, a.timeMs, {},
                                          &adsb::Observation::timeMs);
    for (auto i = first; i != slice.points.end() && i->timeMs < b.timeMs; ++i) {
      if (steps.size() > 129 || i->ambiguous || !i->hasPosition ||
          i->breakBefore || i->timeMs <= steps.back().time)
        return {};
      double dt = (i->timeMs - steps.back().time) / 1000.;
      s = predict(s, dt, ca, noise);
      double u = (i->timeMs - a.timeMs) / (duration * 1000);
      // Dense samples may reuse receiver state. Reduce their information rate.
      double inflation = std::max(1., 3 / dt);
      observe(s, {1, 0, 0, 1 - u, u},
              frame.local(i->position) - offset(i->timeMs),
              tuning.position * inflation);
      auto m = i->motion;
      if (velocity && m.speed >= 0 && m.track >= 0 && m.nacV != 0) {
        double theta = m.track * std::numbers::pi / 1800;
        auto v =
            QPointF(std::sin(theta), std::cos(theta)) * (m.speed * knot / 10);
        if (residual)
          v -= (offset(i->timeMs + 1) - offset(i->timeMs - 1)) * 500;
        std::optional<QPointF> acc;
        if (ca && tuning.extras) {
          auto it = tuning.extras->find(i->timeMs - tuning.shift);
          if (it != tuning.extras->end())
            acc = acceleration(it->second, v, tuning.sensor);
        }  // Split the row information budget when sharing a velocity vector.
        observe(s, {0, 1}, v, tuning.velocity * inflation * (acc ? 1.25 : 1));
        if (acc) observe(s, {0, 0, 1}, *acc, 20 * inflation);
      }
      steps.push_back({i->timeMs, s});
    }
    if (steps.size() == 1) return {};
    s = predict(s, (b.timeMs - steps.back().time) / 1000., ca, noise);
    anchorVelocity(b);
    observe(s, {1}, end - offset(b.timeMs), 0);
    steps.push_back({b.timeMs, s});
    for (size_t i = steps.size() - 1; i > 0; --i) {
      auto& prev = steps[i - 1];
      double t = (steps[i].time - prev.time) / 1000.;
      if (!backward(prev.filtered, predict(prev.filtered, t, ca, noise),
                    steps[i].filtered.x, transition(t, ca)))
        return {};
    }
    result.knots.reserve(steps.size());
    for (auto& step : steps) {
      auto t = step.time;
      auto v = step.filtered.x[1];
      if (residual)
        v += t == a.timeMs   ? tangent(a)
             : t == b.timeMs ? tangent(b)
                             : (offset(t + 1) - offset(t - 1)) * 500;
      result.knots.push_back({t, step.filtered.x[0] + offset(t), v});
    }
    result.knots.front().p = {};
    result.knots.back().p = end;
  }
  for (size_t i = 1; i < result.knots.size(); i++) {
    const auto& l = result.knots[i - 1];
    const auto& r = result.knots[i];
    double dt = (r.time - l.time) / 1000.;
    for (auto v : {l.v, r.v, (r.p - l.p) * (3 / dt) - l.v - r.v})
      if ((model == Model::Cubic && QPointF::dotProduct(v, r.p - l.p) <= 0) ||
          !(norm(v) <= 800 * knot) || (base && QPointF::dotProduct(v, end) < 0))
        return {};
    if (base) {
      auto x = frame.local(*base->at(l.time)),
           y = frame.local(*base->at(r.time));
      auto first = l.p - x, last = r.p - y;
      for (auto d : {first, first + (l.v - base->velocityAt(l.time)) * (dt / 3),
                     last - (r.v - base->velocityAt(r.time)) * (dt / 3), last})
        if (!(norm(d) <= 50)) return {};
    }
    for (auto p : {l.p, l.p + l.v * (dt / 3), r.p - r.v * (dt / 3), r.p})
      if (!(std::abs(a.position.y() + p.y() / degree) <= 90)) return {};
  }
  return result;
}
}  // namespace stars::net::experiment
