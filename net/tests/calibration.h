#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iostream>
#include <numbers>
#include <numeric>
#include <stdexcept>

#include "acceptance.h"
#include "smoothing.h"

namespace stars::net::experiment {
// Coefficient order and output protocol are shared with holdout/fit.go.
using Features = std::array<double, 13>;
struct Calibration {
  std::array<double, 10> lag{};
  std::array<Features, 28> weights{};
  int split = 1;
  double threshold = .3;
  std::array<int, 2> leaf{};
  void load(const char* file) {
    std::ifstream in(file);
    for (auto& x : lag) in >> x;
    for (auto& w : weights)
      for (auto& x : w) in >> x;
    if (!(in >> split >> threshold >> leaf[0] >> leaf[1]) || split < 0 ||
        split >= 13)
      throw std::runtime_error("invalid calibration");
    for (auto i : leaf)
      if (i < 0 || i > 4) throw std::runtime_error("invalid leaf");
  }
};
inline double magnitude(QPointF p) { return std::hypot(p.x(), p.y()); }
// Use only observed anchors and the auxiliary trace, including for phase.
inline Features features(const TrajectoryAnchor& a, const TrajectoryAnchor& b,
                         const adsb::Slice& s, const Extras& extras) {
  Frame f(a.position, b.position);
  double dt = (b.timeMs - a.timeMs) * .001;
  Features x{1, dt / 120};
  x[4] = magnitude(f.local(b.position)) / dt / 200;
  if (a.velocity && b.velocity)
    x[5] = std::min(2., magnitude(*a.velocity - *b.velocity) / 100);
  qint64 last = a.timeMs;
  int n = 0;
  for (auto it = std::ranges::lower_bound(s.points, a.timeMs, {},
                                          &adsb::Observation::timeMs);
       it != s.points.end() && it->timeMs <= b.timeMs; ++it) {
    auto& p = *it;
    ++n;
    x[3] = std::max(x[3], (p.timeMs - last) / 20000.);
    last = p.timeMs;
    if (p.source == adsb::Source::Adsr) x[6] = 1;
    x[7] = std::max(x[7], p.motion.nacP >= 0 ? (11 - p.motion.nacP) / 11. : 0.);
    x[8] = std::max(x[8], p.motion.nacV >= 0 ? (5 - p.motion.nacV) / 5. : 0.);
    if (p.barometricFeet) x[9] = std::clamp(*p.barometricFeet / 30000., 0., 2.);
    if (auto j = extras.find(p.timeMs); j != extras.end()) {
      if (j->second.category) x[10] = j->second.category / 7.;
      if (j->second.phase) x[11] = j->second.phase;
    }
  }
  x[2] = std::min(2., n / dt);
  x[3] = std::min(2., std::max(x[3], (b.timeMs - last) / 20000.));
  for (auto& anchor : {a, b}) {
    auto hi = std::ranges::lower_bound(s.points, anchor.timeMs, {},
                                       &adsb::Observation::timeMs);
    if (hi == s.points.begin() || hi == s.points.end()) continue;
    auto lo = hi - 1;
    if (hi->timeMs <= lo->timeMs) continue;
    double u = double(anchor.timeMs - lo->timeMs) / (hi->timeMs - lo->timeMs);
    x[12] =
        std::max(x[12], std::min(2., magnitude(f.local(lo->position) * (1 - u) +
                                               f.local(hi->position) * u -
                                               f.local(anchor.position)) /
                                         100));
  }
  return x;
}

inline void evaluate(const Calibration& cal, const Extras& extra,
                     const std::string& id, int band,
                     const std::vector<TrajectoryAnchor>& block, qint64 receipt,
                     const adsb::Slice& raw, bool acceptance = false) {
  auto& a = block.front();
  auto& b = block.back();
  Frame frame(a.position, b.position);
  auto end = frame.local(b.position);
  double dt = (b.timeMs - a.timeMs) / 1000.;
  if (!(dt > 0 && frame.east > 1 && magnitude(end) >= 1 &&
        magnitude(end) <= 800 * knot * dt))
    return;
  auto base = TrajectorySegment::between(a, b);
  bool recover = !base || receipt - a.timeMs > 30000;
  auto chain = [&](const adsb::Slice& s) {
    return receipt >= b.timeMs ? RecoveryExperiment::check(a, b, receipt, s)
                               : std::nullopt;
  };
  auto poly = recover ? chain(raw) : std::nullopt;
  auto assist = !recover ? AssistedSegment::between(a, b, raw) : std::nullopt;
  bool accepted = poly || assist;
  if (block.size() == 2) {
    std::cerr << "observed " << dt << " " << accepted << "\n";
    return;
  }
  auto x = features(a, b, raw, extra);
  auto& l = cal.lag;
  double source = l[x[6] > 0 ? 2 : 1];
  double pooled = (source + l[3] +
                   l[x[11] > 0   ? 4
                     : x[11] < 0 ? 5
                                 : 6] +
                   l[x[4] > .6 ? 7 : 8] + l[0] + l[9] * (x[7] + x[8])) /
                  5;
  std::array<std::optional<Curve>, 22> p;
  bool rate = false, bank = false;
  if (accepted) {
    adsb::Slice s;
    auto lo = std::ranges::lower_bound(raw.points, a.timeMs - 22000, {},
                                       &adsb::Observation::timeMs);
    auto hi = std::ranges::upper_bound(raw.points,
                                       std::max(b.timeMs, receipt) + 22000, {},
                                       &adsb::Observation::timeMs);
    s.date = raw.date;
    s.points.assign(lo, hi);
    for (int j : {1, 2, 3, 0}) {
      int shift = j == 0 ? -156
                         : std::clamp(int(std::round(j == 1   ? l[0]
                                                     : j == 2 ? source
                                                              : pooled)),
                                      -500, 100);
      for (size_t k = 0; k < s.points.size(); k++)
        s.points[k].timeMs = lo[k].timeMs + shift;
      if (recover ? !chain(s) : !AssistedSegment::between(a, b, s)) continue;
      p[j] = smooth(a, b, s, Model::CA, true, 1);
      if (j) continue;
      p[4] = smooth(a, b, s, Model::CV, true, 10);
      double q = (x[5] > .2 ? 3. : .25) *
                 (1 + .5 * std::abs(x[11]) + .3 * x[10] + .5 * x[3]);
      Tuning adaptive{144 * (1 + x[6] + x[7] + x[4] * x[4]),
                      9 * (1 + x[8] + x[6])};
      p[5] = smooth(a, b, s, Model::CA, true, q, adaptive);
      p[6] = smooth(a, b, s, Model::CA, true, 4);
      p[7] = smooth(a, b, s, Model::CA, true, .125);
      p[8] = smooth(a, b, s, Model::CA, true, 1, {144, 9, 625, .8});
      p[9] = smooth(a, b, s, Model::CA, false, 1);
      for (auto& o : s.points) {
        if (o.timeMs <= a.timeMs || o.timeMs >= b.timeMs) continue;
        auto it = extra.find(o.timeMs - shift);
        auto m = o.motion;
        if (it == extra.end() || m.speed < 0 || m.track < 0 || m.nacV == 0)
          continue;
        double theta = m.track * std::numbers::pi / 1800;
        auto v =
            QPointF(std::sin(theta), std::cos(theta)) * (m.speed * knot / 10);
        rate |= bool(acceleration(it->second, v, 1));
        bank |= bool(acceleration(it->second, v, 2));
      }
      for (int k : {1, 2})
        if (k == 1 ? rate : bank)
          p[9 + k] = smooth(a, b, s, Model::CA, true, 1,
                            {144, 9, 225, .5, &extra, k, shift});
      p[12] = smooth(a, b, s, Model::Cubic, true, 1);
      p[21] = smooth(a, b, s, Model::CV, true, 10 * q, adaptive);
    }
  }
  // Only selection and confidence inference are timed here. Curves are cached.
  auto before = std::clock();
  auto predict = [&](int i) {
    return std::inner_product(x.begin(), x.end(), cal.weights[i].begin(), 0.);
  };
  int chosen = 0;
  double best = 0;
  for (int k = 0; k < 4; k++)
    if (p[5 + k] && predict(k) > best) {
      chosen = 5 + k;
      best = predict(k);
    }
  std::array<int, 5> candidates{0, 12, 13, 14, 5};
  std::array<std::array<double, 5>, 6> blend{};
  for (int j : {0, 1, 5}) {
    double total = 0;
    for (int k = 0; k < 5; k++)
      total += blend[j][k] = std::exp(
          std::clamp(predict(j == 5 ? 23 + k : 4 + j * 5 + k), -10., 10.));
    for (auto& w : blend[j]) w /= total;
  }
  blend[2][cal.leaf[x[cal.split] > cal.threshold]] = 1;
  blend[3][x[3] > .5 ? 0 : 2] = 1;
  blend[4] = {.5, 0, .5, 0, 0};
  std::array<double, 10> confidence{};
  for (int i = 0; i < 8; i++)
    confidence[i] = 1 / (1 + std::exp(-predict(14 + i)));
  confidence[8] = std::exp(std::clamp(predict(22), -2., 10.));
  confidence[9] = double(std::clock() - before) / CLOCKS_PER_SEC;
  auto fallback = [&](qint64 t) {
    if (poly) return frame.local(poly->at(t));
    if (assist) return frame.local(*assist->at(t));
    if (base) return frame.local(*base->at(t));
    return end * ((t - a.timeMs) * .001 / dt);
  };
  auto component = [&](int i, qint64 t) {
    if (i == 13 && assist) return frame.local(*assist->at(t, 1));
    if (i == 13) return fallback(t);
    if (i == 14 && base) return frame.local(*base->at(t));
    if (p[i]) return p[i]->at(t);
    return p[0] ? p[0]->at(t) : fallback(t);
  };
  // These segment-constant simplex weights preserve the convex speed,
  // progress and residual bounds proved separately for each component.
  auto at = [&](int i, qint64 t) {
    if (i == 15) return component(chosen, t);
    if (i == 23) return fallback(t);
    if (i < 16 || i == 21) return component(i, t);
    QPointF out;
    for (int k = 0; k < 5; k++)
      out += blend[i == 22 ? 5 : i - 16][k] * component(candidates[k], t);
    return out;
  };
  if (acceptance) {
    Acceptance::report(id, band, block, receipt, raw,
                       [&](qint64 t) { return at(15, t); });
    return;
  }
  std::cout << "B " << id << " " << band << " " << accepted << " " << bool(p[0])
            << " " << bool(p[12]) << " " << rate << " " << bank;
  for (auto v : x) std::cout << " " << v;
  for (auto v : confidence) std::cout << " " << v;
  int mask = 0;
  for (int k : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 21})
    if (p[k]) mask |= 1 << k;
  std::cout << " " << mask;
  std::cout << "\n";
  for (size_t j = 1; j + 1 < block.size(); j++) {
    auto& h = block[j];
    auto t = h.timeMs;
    if (t - a.timeMs < 1000 || b.timeMs - t < 1000) continue;
    auto axis = h.velocity.value_or(end);
    if (magnitude(axis) < 1) axis = end;
    axis /= magnitude(axis);
    std::cout << "P";
    for (int i = 0; i < 24; i++) {
      auto pos = at(i, t), e = pos - frame.local(h.position),
           v = (at(i, t + 100) - at(i, t - 100)) * 5;
      double jump =
          a.velocity && b.velocity
              ? (magnitude((at(i, a.timeMs + 10) - at(i, a.timeMs)) * 100 -
                           *a.velocity * knot) +
                 magnitude((at(i, b.timeMs) - at(i, b.timeMs - 10)) * 100 -
                           *b.velocity * knot)) *
                    .5
              : -1;
      std::cout << " " << QPointF::dotProduct(e, axis) << " "
                << e.x() * axis.y() - e.y() * axis.x() << " "
                << (h.velocity ? magnitude(v - *h.velocity * knot) : -1) << " "
                << magnitude(at(i, t + 1000) - pos * 2 + at(i, t - 1000)) << " "
                << jump;
    }
    std::cout << "\n";
  }
}
}  // namespace stars::net::experiment
