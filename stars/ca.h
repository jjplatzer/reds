#pragma once

#include <QVector>

#include "net/track.h"

namespace stars {
// Evaluate one candidate pair. Facility zones, pair identity, ATPA exclusions
// and beacon suppression belong to the caller's alert event processing.
enum class Conflict { None, CA, MCI };
inline constexpr int defaultAlertDurationSeconds = 10;
inline constexpr int defaultCaLookaheadSeconds = 15;
struct ConflictDetector {
  int lookaheadSeconds = defaultCaLookaheadSeconds;
  Conflict trackConflict(const net::TrackReport& a, const net::TrackReport& b,
                         qint64 playbackMs, bool continuing = false,
                         double caRadiusNm = 1.) const;
};
// Internal wildcard for a track inhibit covering all beacon codes.
inline const QString allConflictCodes = QStringLiteral("*");
struct ConflictIdentity {
  qint64 generation;
  QString address, plan, acid;
  bool operator==(const ConflictIdentity&) const = default;
};
struct ConflictEvent {
  Conflict kind;
  ConflictIdentity first, second;
  qint64 sinceMs;
  QString intruderCode;
  bool operator==(const ConflictEvent&) const = default;
};
class ConflictPlayback {
 public:
  using Pair = QPair<QString, QString>;
  void configure(const QString& facility,
                 const QMap<QString, QPointF>& airports);
  void clear() { events_.clear(); }
  bool available() const { return available_; }
  const auto& events() const { return events_; }
  void update(const ConflictDetector& detector,
              const QMap<QString, net::RadarTrack>& tracks,
              const QMap<QString, int>& volumes, qint64 now, bool ca, bool mci,
              const QMap<QString, QString>& suppressed = {});

 private:
  struct Zone {
    int floor, ceiling;
    QVector<QPointF> polygon;
    QPointF center;
    double radius{};
  };
  bool available_{};
  QList<Zone> zones_;
  QMap<Pair, ConflictEvent> events_;
};
}  // namespace stars
