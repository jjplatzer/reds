#pragma once

#include <QPointer>

#include "net/adsb.h"
#include "net/reconstruction.h"
#include "net/tais.h"
#include "net/track.h"
#include "net/trajectory.h"
#include "scheduling.h"
#include "surveillance.h"

namespace stars {
enum class ReconstructionMode { Original, Hz1, Hz2 };

// Explicit TAIS evidence shared by the single-return filter and LDB.
bool anonymousReturn(const net::TrackReport& report);

struct FusionTrack {
  QPointF position;
  QList<QPointF> history;
  std::optional<QPointF>
      velocity;  // Local trajectory velocity in east/north knots.
};

// Owned by one pane. Workers capture immutable inputs, never this object.
class Fusion {
  friend struct ContinuityAudit;
  friend struct QualityAudit;
  friend struct PlaybackTrial;
  bool reusePending_{};  // Offline comparison only.
  bool receiptOnly_{};   // Pre-split control for offline replay.
  std::unique_ptr<Scheduling> trial_;

 public:
  ~Fusion();
  Fusion() = default;
  Fusion(const Fusion&) = delete;
  Fusion& operator=(const Fusion&) = delete;
  void setMode(ReconstructionMode mode);
  ReconstructionMode mode() const { return mode_; }
  void reset();
  bool transient(const net::RadarTrack& track, qint64 ms) const;
  bool assisted() const { return assisted_; }
  void setAssistance(bool enabled, net::adsb::Service* service, QObject* owner);
  struct Counts {
    QMap<QString, quint64> rejectedByReason;
    int subscriptions{}, accepted{}, rejected{}, current{}, history{};
  };
  const net::TrackRecoveries& recoveries() const { return recoveries_; }
  Counts counts() const { return counts_; }
  bool update(const net::TaisCache::Snapshots& snapshots,
              const QMap<QString, net::RadarTrack>& tracks, qint64 playbackMs,
              int historyCount, bool trafficChanged);
  QString aircraftType(const net::RadarTrack& track, qint64 timeMs) const;
  QString readoutIdentity(const net::RadarTrack& track, qint64 timeMs) const;
  QList<QPointF> history(const QString& number) const;
  const Surveillance* context(const QString& number) const;
  const FusionTrack* display(const QString& number) const;

 private:
  std::shared_ptr<const net::adsb::Window> metadataSlice(
      const net::RadarTrack& track, qint64 timeMs) const;
  struct Measurement {
    QString number, address;
    net::TrajectoryAnchor anchor;
    qint64 receiptNs;
    bool usable, drop, acquisition, coast, frozen, anonymous;
    quint16 leadMs{};  // Motion only, bounded by the 30 s freshness check.
  };
  using Measurements = QList<Measurement>;
  struct Parsed {
    std::shared_ptr<const net::TaisWindow> source;
    std::shared_ptr<const Measurements> measurements;
    qint64 watermarkMs{};
  };
  struct Run {
    const Measurement* barrier{};
    const Measurement* drop{};
    const Measurement* interruption{};
    // Pointers are stable for the lifetime of Index::windows. Keep each raw
    // observation once, even when the playback window moves.
    QList<const Measurement*> points;
    qint64 motionReadyMs{};
    // First epoch at which this run can no longer supply even a history trail.
    std::optional<qint64> discontinuity;
  };
  using Runs = QMap<QString, QList<Run>>;
  struct Index {
    QMap<qint64, Parsed> windows;
    Runs runs;
    struct Lifetime {
      qint64 start, end;
    };
    QHash<std::pair<QString, qint64>, Lifetime> transients;
    int nearbyReturns{};
  };
  static void index(QPromise<Index>& work,
                    const net::TaisCache::Snapshots& snapshots,
                    QMap<qint64, Parsed> previous);
  void clearInterests();
  void reconcile(const QMap<QString, net::RadarTrack>& tracks, qint64 epoch,
                 int historyCount);
  struct Interest {
    // Segment pointers belong to the currently published TAIS index. Either a
    // replacement index or a replacement immutable slice invalidates them.
    QMap<const Measurement*, std::optional<net::Reconstruction>> segments;
    // Keep recovery separate so history lookups cannot evict the active path.
    const Measurement* recoveryStart{};
    std::optional<net::Reconstruction> recovery;
    void invalidate() {
      segments.clear();
      recoveryStart = nullptr;
      recovery.reset();
    }
    net::adsb::Consumer id{};
    qint64 minute{-1};
    QMap<QDate, std::shared_ptr<const net::adsb::Window>> slices;
    Surveillance::Trace trace = Surveillance::Trace::Unrequested;
  };
  QPointer<net::adsb::Service> service_;
  QPointer<QObject> owner_;
  QMap<QString, Interest> interests_;

  QDeadlineTimer retry_{QDeadlineTimer::Forever};
  Counts counts_;
  net::TrackRecoveries recoveries_;
  quint64 revision_{};
  bool assisted_{};
  QFuture<Index> pending_;
  net::TaisCache::Snapshots requested_;
  Index index_;
  bool working_ = false, dirty_ = true;
  quint64 generation_ = 0, jobGeneration_ = 0;
  qint64 epoch_ = -1;
  int historyCount_ = -1;
  ReconstructionMode mode_ = ReconstructionMode::Original;
  struct Trail {
    Surveillance context;
    ObservationCursor radar, trace;
    QString key;
    qint64 generation{};
    QString address;
    QMap<qint64, QPointF> dots;
    qint64 recoveredMs{};
    QPointF recoveredPosition;
  };
  QMap<QString, Trail> trails_;
  QMap<QString, FusionTrack> displayed_;
};
}  // namespace stars
