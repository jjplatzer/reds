#pragma once

#include <variant>

#include "adsbfusion.h"
#include "smoothing.h"

namespace stars::net {
// An immutable assisted segment. Its lifetime is that of its TAIS index and
// ADS-B slice. The original trace remains authoritative after the second MRT.
class Reconstruction {
 public:
  static std::optional<Reconstruction> between(const TrajectoryAnchor& a,
                                               const TrajectoryAnchor& b,
                                               qint64 receipt,
                                               const adsb::Slice& slice,
                                               const char** reason = nullptr);
  bool smoothed() const { return !curve_.knots.empty(); }
  // Sample only inside the validated interval (through receipt for recovery).
  QPointF at(qint64 when) const;

 private:
  friend struct Acceptance;
  using Original = std::variant<AssistedSegment, RecoveryPath>;
  explicit Reconstruction(Original original) : original_(std::move(original)) {}
  QPointF originalAt(qint64 when) const;
  static std::optional<Reconstruction> original(const TrajectoryAnchor& a,
                                                const TrajectoryAnchor& b,
                                                qint64 receipt,
                                                const adsb::Slice& slice,
                                                const char** reason);
  // Only called after original() validates the unmodified chain.
  bool fit(const TrajectoryAnchor& a, const TrajectoryAnchor& b, qint64 receipt,
           const adsb::Slice& slice);
  Original original_;
  smoothing::Curve curve_;
  QPointF origin_, finish_;
  double east_{};
};
}  // namespace stars::net
