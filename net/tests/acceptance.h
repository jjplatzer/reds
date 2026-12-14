#pragma once
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

#include "net/reconstruction.h"
#include "net/track.h"

namespace stars::net {
// Exercise the runtime path and its light-weight sampling separately from
// the offline challenger. No chord is emitted when recovery fails.
struct Acceptance {
  template <class Challenger>
  static void report(const std::string& id, int band,
                     const std::vector<TrajectoryAnchor>& block, qint64 receipt,
                     const adsb::Slice& raw, Challenger challenge) {
    if (!band) return;
    const auto& a = block.front();
    const auto& b = block.back();
    auto dt = b.timeMs - a.timeMs;
    if (dt > TrackRecovery::maxDurationMs) return;
    if (dt == TrackRecovery::maxDurationMs) band = 30;
    smoothing::Frame frame(a.position, b.position);
    auto base = TrajectorySegment::between(a, b);
    bool recovery = dt > TrajectorySegment::maxGapMs ||
                    receipt - a.timeMs > Traffic::coastSeconds * 1000;
    auto path = Reconstruction::original(a, b, receipt, raw, nullptr);
    auto start = std::chrono::steady_clock::now();
    bool used = path && path->fit(a, b, receipt, raw);
    auto elapsed = [&] {
      return std::chrono::duration<double, std::nano>(
                 std::chrono::steady_clock::now() - start)
          .count();
    };
    double fitTime = elapsed();
    auto selected = Reconstruction::between(a, b, receipt, raw);
    if (bool(selected) != bool(path))
      throw std::runtime_error("coverage regression");
    bool display = path || (!recovery && base);
    auto at = [&](int model, qint64 t) {
      if (!path) return frame.local(*base->at(t));
      if (model == 3) return frame.local(selected->at(t));
      if (model == 2 && used) return challenge(t);
      return frame.local(model ? path->at(t) : path->originalAt(t));
    };
    std::cout << "B " << id << " " << band << " " << display << " " << used
              << " " << fitTime << " "
              << (used ? path->curve_.knots.capacity() * sizeof(smoothing::Knot)
                       : 0);
    double sum = 0;
    for (int m : {0, 1}) {
      start = std::chrono::steady_clock::now();
      if (used)
        for (int n = 0; n < 128; n++) sum += at(m, a.timeMs + n * dt / 128).x();
      std::cout << " " << elapsed() / 128;
    }
    std::cout << " " << sum << "\n";
    if (!display) return;
    for (size_t j = 1; j + 1 < block.size(); ++j) {
      const auto& ref = block[j];
      auto t = ref.timeMs;
      if (t - a.timeMs < 1000 || b.timeMs - t < 1000) continue;
      auto axis = ref.velocity.value_or(frame.local(b.position));
      auto norm = [](QPointF p) { return std::hypot(p.x(), p.y()); };
      if (norm(axis) < 1) axis = frame.local(b.position);
      axis /= norm(axis);
      std::cout << "P";
      for (int i = 0; i < 4; i++) {
        auto p = at(i, t), e = p - frame.local(ref.position);
        auto v = (at(i, t + 100) - at(i, t - 100)) * 5;
        double jump =
            a.velocity && b.velocity
                ? (norm((at(i, a.timeMs + 10) - at(i, a.timeMs)) * 100 -
                        *a.velocity * smoothing::knot) +
                   norm((at(i, b.timeMs) - at(i, b.timeMs - 10)) * 100 -
                        *b.velocity * smoothing::knot)) *
                      .5
                : -1;
        std::cout << " " << norm(e) << " "
                  << std::abs(QPointF::dotProduct(e, axis)) << " "
                  << std::abs(e.x() * axis.y() - e.y() * axis.x()) << " "
                  << (ref.velocity ? norm(v - *ref.velocity * smoothing::knot)
                                   : -1)
                  << " " << norm(at(i, t + 1000) - p * 2 + at(i, t - 1000))
                  << " " << jump;
      }
      std::cout << "\n";
    }
  }
};
}  // namespace stars::net
