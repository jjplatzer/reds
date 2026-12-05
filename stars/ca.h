#pragma once

#include "net/track.h"

namespace stars {
// Evaluate one candidate pair. Facility zones, pair identity, ATPA exclusions
// and beacon suppression belong to the caller's alert event processing.
enum class Conflict { None, CA, MCI };
inline constexpr int defaultCaLookaheadSeconds = 15;
struct ConflictDetector {
  int lookaheadSeconds = defaultCaLookaheadSeconds;
  Conflict trackConflict(const net::TrackReport& a, const net::TrackReport& b,
                         qint64 playbackMs, bool continuing = false,
                         double caRadiusNm = 1.) const;
};
}  // namespace stars
