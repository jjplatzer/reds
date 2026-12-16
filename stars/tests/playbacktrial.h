#pragma once
#include <QTemporaryDir>
#include <QtTest>

#include "net/tests/adsbfixture.h"
#include "stars.h"

namespace stars {
struct PlaybackTrial {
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
