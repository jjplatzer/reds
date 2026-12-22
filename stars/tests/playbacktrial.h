#pragma once
#include <QTemporaryDir>
#include <QtTest>
#include <deque>

#include "net/tests/adsbfixture.h"
#include "stars.h"

namespace stars {
struct PlaybackTrial {
  static void recordedControl(Fusion& f) { f.receiptOnly_ = true; }
  static bool settled(const Fusion& f) {
    return std::ranges::none_of(f.interests_, [](const auto& interest) {
      return interest.trace == Surveillance::Trace::Pending;
    });
  }
  // Offline only. Keep the receipt-built runs, barriers and recovery endpoints
  // intact. Only interior observations can become available earlier.
  struct Motion {
    QMap<qint64, qint64> availability;
    std::deque<Fusion::Measurement> points;
    int advances = 0;

    void prepare(const Fusion& control, Fusion& trial) {
      trial.requested_ = control.requested_;
      trial.index_ = control.index_;
      for (auto& runs : trial.index_.runs) {
        for (auto& run : runs) {
          auto prior = run.points.first()->receiptNs;
          for (qsizetype i = 1; i < run.points.size(); ++i) {
            auto& m = run.points[i];
            prior =
                std::max(prior, availability.value(m->receiptNs, m->receiptNs));
            if (prior < m->receiptNs) {
              auto& earlier = points.emplace_back(*m);
              earlier.receiptNs = prior;
              m = &earlier;
            }
          }
        }
      }
    }

    // Project only motion fields on a disposable copy. The recorded report
    // must bind unambiguously to the same run as the proposed anchor.
    static bool advance(net::RadarTrack& track, const QList<Fusion::Run>& runs,
                        qint64 epoch) {
      auto& r = track.report;
      if (!r.location || r.frozen || r.pseudo || r.status.startsWith("coast") ||
          r.status == "drop" || r.mrtMs < track.firstMrtMs)
        return false;
      const Fusion::Measurement* next = nullptr;
      for (const auto& run : runs) {
        const auto& p = run.points;
        if (p.first()->anchor.timeMs > r.mrtMs) break;
        if (p.last()->anchor.timeMs < r.mrtMs) continue;
        auto it = std::ranges::lower_bound(
            p, r.mrtMs, {}, [](auto m) { return m->anchor.timeMs; });
        if ((*it)->anchor.timeMs != r.mrtMs || (*it)->address != r.address ||
            (*it)->anchor.position != *r.location)
          continue;
        if (next) return false;
        next = *it;
        for (++it; it != p.end(); ++it) {
          if ((*it)->address != r.address ||
              (*it)->receiptNs > epoch * 1000000 ||
              (*it)->anchor.timeMs > epoch)
            break;
          next = *it;
        }
      }
      if (!next || next->anchor.timeMs <= r.mrtMs) return false;
      r.mrtMs = next->anchor.timeMs;
      r.location = next->anchor.position;
      r.velocity = next->anchor.velocity;
      return true;
    }

    void sample(Fusion& trial, QMap<QString, net::RadarTrack> tracks,
                qint64 epoch) {
      advances = 0;
      for (auto& track : tracks) {
        auto runs = trial.index_.runs.constFind(track.report.number);
        if (runs != trial.index_.runs.cend() && advance(track, *runs, epoch))
          ++advances;
      }
      trial.update(trial.requested_, tracks, epoch, 5, true);
    }
  };
  static Scheduling& configure(Fusion& f, int capacity, QString mode,
                               int lead) {
    f.trial_ = std::make_unique<Scheduling>();
    auto& s = *f.trial_;
    s.limit = capacity;
    s.policy = mode == "stable"  ? Scheduling::Stable
               : mode == "gap"   ? Scheduling::Gap
               : mode == "cache" ? Scheduling::Cache
                                 : Scheduling::Order;
    s.lead = std::clamp(lead, 0, 60) * 1000;
    return s;
  }
  static int reason(const Fusion& f, const QString& address) {
    auto key = net::adsb::normalizeIcao(address);
    if (!key) return 1;
    auto it = f.trial_->state.constFind(*key);
    if (it == f.trial_->state.cend()) return 2;
    return it->allocated ? 4 : 3;
  }
  static void enableReuse(Fusion& f) { f.reusePending_ = true; }
  static void attach(STARSPane& pane, net::adsb::Service& service,
                     QObject* owner) {
    auto& f = pane.fusion_;
    f.setAssistance(true, &service, owner);
    if (qEnvironmentVariable("STARS_POLICY") == "reuse") enableReuse(f);
    if (qEnvironmentVariableIsSet("STARS_RANK"))
      configure(f, 256, qEnvironmentVariable("STARS_RANK"), 10);
  }
  static void populate(net::adsb::Options& opts, const QTemporaryDir& tmp,
                       QDate day) {
    using namespace net::adsb;
    using namespace net::adsb::test;
    opts.offline = true;
    opts.disk.root = tmp.path();
    opts.disk.days = 100000;
    if (qEnvironmentVariableIsSet("STARS_LOCAL_LOCK"))
      opts.disk.local = std::make_shared<QMutex>();
    QDir traces(qEnvironmentVariable("STARS_CONTINUITY_TRACES"));
    QJsonArray rows;
    qint64 size = 0;
    for (const auto& file : traces.entryList({"*.json.gz"}, QDir::Files)) {
      auto n = QFileInfo(traces.filePath(file)).size();
      rows.append(entry(file.left(6), size, n));
      size += n;
    }
    QVERIFY(size);
    auto packed = encoded(indexObject({size}, rows, day));
    auto index = decodeIndex(packed, day);
    QVERIFY(opts.disk.store(indexKey(day), day, packed));
    for (auto& e : index.entries) {
      QFile f(
          traces.filePath(QString("%1.json.gz").arg(e.icao, 6, 16, QChar(48))));
      // Populate an isolated read-only fixture before starting the service.
      const auto target = tmp.filePath(index.traceKey(e));
      QVERIFY(QDir().mkpath(QFileInfo(target).absolutePath()));
      QVERIFY(f.copy(target));
    }
  }
};
}  // namespace stars
