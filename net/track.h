#pragma once
#include <QFuture>
#include <QList>
#include <QMap>
#include <QPointF>
#include <QSet>
#include <QString>
#include <functional>
#include <optional>

namespace stars::net {
enum class Indicator : quint16 {
  Old = 1,
  CX = 2,
  FP = 4,
  IF = 8,
  DM = 16,
  Ambiguous = 32,
  NotAcquired = 64,
  AutoHandoffDisabled = 128
};
Q_DECLARE_FLAGS(Indicators, Indicator)
Q_DECLARE_OPERATORS_FOR_FLAGS(Indicators)

struct FlightPlan {
  QString sfpn, acid, assignedBeacon, cps, ocr, direction, primary, secondary;
  QString runway, flightRules;
  QString aircraftType, rules, category, airport, exitFix, type;
  QString entryFix, origin, destination, gufi, equipmentSuffix;
  QString ecid, ptdTime;  // UTC HHMM, coordination time for arrivals.
  int assignedAltitude{}, requestedAltitude{};
  std::optional<int> pilotReportedAltitude;
  bool rnav{}, suspended{}, deleted{}, ifr{}, vfr{};
  bool pairedScratchpadRunwayReplacement{};
  Indicators indicators;
};
enum class ClockSync : quint8 {
  Missing,
  Unknown,
  Unsynchronized,
  Synchronized
};
enum class StarsTimeUnit { Milliseconds, Hundredths };

// JMSDD Rev E Table 10. These are per-record values, independent of the
// delivery's recorder sequence and JMS timestamp.
struct RecordTiming {
  QString source, starsSourceId;
  std::optional<int> sequence, starsTimeOfDay;
  quint16 recordType{};  // AIG 200/210, zero when unavailable.
  ClockSync starsSync = ClockSync::Missing, safaSync = ClockSync::Missing;
};
struct TrackReport {
  QString number, address, status, beacon;
  qint64 mrtMs{}, sourceMs{};  // MRT measurement and SAFA receipt (UTC).
  std::optional<QPointF> location;
  std::optional<int> altitude;
  double speed{};
  std::optional<bool> adsb;
  bool newTrack{}, frozen{}, pseudo{};
  std::optional<QPointF> velocity;  // east/north knots
  std::optional<FlightPlan> plan;
  std::optional<double> verticalRate;  // Reported feet per minute.
  RecordTiming timing;
  // Signed SAFA receipt minus STARS creation for synchronized records.
  std::optional<int> safaDelayMs(StarsTimeUnit unit) const;
};
QList<TrackReport> parseTrackReports(const QByteArray& body,
                                     const QString& facility);
// Called only after stale observations and drops have been rejected.
bool startsGeneration(qint64 previousMrt, const QString& previousAddress,
                      qint64 receiptMs, qint64 mrtMs, const QString& address,
                      bool acquisition);
struct PastPosition {
  qint64 time;
  QPointF point;
  std::optional<int> altitude{};
};
struct RadarTrack {
  TrackReport report;
  QList<PastPosition> history;
  QString owner, formerOwner;
  qint64 acceptedMs{}, firstMrtMs{}, beaconSinceMs{}, associationSinceMs{};
  std::optional<bool> adsbSupported;
  qint64 adsbLossMs{};
  bool pending{}, specialCoast{};
  qint64 indicatorSinceMs{};
};
// A flight plan can be received before acquisition and outlive the radar
// return.
struct ListedPlan {
  FlightPlan plan;
  RecordTiming timing;
  QString track, owner, formerOwner, beacon;
  QString pendingAddress;
  std::optional<QPointF> pendingLocation;
  qint64 pendingObservationMs{};
  bool pending = true, frozen = false, coasting = false;
  std::optional<int> altitude;
  qint64 removedFrozenMs{};
  qint64 firstSeen{}, vfrSince{}, suspendSince{}, lastMrt{}, sourceMs{};
  qint64 assignmentSinceMs{};
  QString recordedAssignment;
};

struct BeaconAssignment {
  QString acid, code;
  qint64 at{};
};
struct Delivery;
class TaisCache;
// A trace validated against two consecutive archived TAIS observations.
struct TrackRecovery {
  static constexpr qint64 maxDurationMs = 60000;
  QString address;
  qint64 firstMrt{}, nextMrt{}, receipt{};
  bool matches(const TrackReport& report) const {
    return firstMrt == report.mrtMs && address == report.address;
  }
};
using TrackRecoveries = QMap<QString, TrackRecovery>;
class Traffic {
 public:
  ~Traffic();
  void reset();
  bool assignReportedBeacon(const QString& number,
                            QMap<QString, BeaconAssignment>& edits, qint64 ms);
  bool syncBeaconAssignments(QMap<QString, BeaconAssignment>& edits, qint64 ms);
  bool removeFrozen(const QString& number, qint64 ms);
  bool acknowledgeHandoff(const QString& number, const QString& tcp);
  bool advance(
      const TaisCache& cache, qint64 ms,
      const TrackRecoveries* recoveries = nullptr,
      const std::function<bool(const RadarTrack&)>& retainSpecial = {});
  bool receiving(qint64 ms) const {
    return lastReceipt_ && *lastReceipt_ <= ms &&
           ms - *lastReceipt_ < coastSeconds * 1000;
  }
  bool planTerminated(const QString& key) const {
    return deletedPlans_.contains(key);
  }
  bool processedThrough(qint64 ms) const {
    return cursor_ && *cursor_ / 1000000 >= ms;
  }
  bool initialized() const { return cursor_.has_value(); }
  const QMap<QString, RadarTrack>& tracks() const {
    return hidden_.isEmpty() ? tracks_ : visible_;
  }
  const QMap<QString, RadarTrack>& fusionCandidates() const { return tracks_; }
  const QMap<QString, ListedPlan>& flightPlans() const { return plans_; }
  static constexpr int coastSeconds = 30;
  static constexpr int ownershipLookbehindSeconds = 300;

 private:
  void apply(const TrackReport& report, qint64 receiptMs, bool history,
             const TrackRecoveries& recoveries);
  void updatePlan(const TrackReport& report, qint64 receiptMs);
  QMap<QString, ListedPlan> plans_;
  QMap<QString, qint64> deletedPlans_;
  QMap<QString, QString> trackPlans_;
  QMap<QString, RadarTrack> tracks_, visible_;
  QSet<QString> hidden_;
  QMap<QString, qint64> dropped_;
  std::optional<qint64> cursor_, lastReceipt_;
  quint64 revision_{};
  struct Batch {
    qint64 receivedMs;
    QList<TrackReport> reports;
  };
  struct Pending {
    qint64 through;
    bool seed;
    QFuture<QList<Batch>> work;
  };
  std::optional<Pending> pending_;
};
}  // namespace stars::net
