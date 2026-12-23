#include "fusion.h"
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

#include <QDateTime>
#include <QLineF>
#include <QTemporaryDir>
#include <QtTest>
#include <numbers>

#include "net/archive.h"
#include "net/tests/adsbfixture.h"
#include "net/tests/window.h"
#include "playbackclock.h"
#include "playbacktrial.h"
using namespace stars;
namespace {
constexpr qint64 base = 1800000000000;
QPointF point(int second) { return {-74. + second * .001, 40.}; }
net::Delivery measured(int second, int delay = 8, QString flags = {},
                       QString address = "000000", QString number = "7") {
  const auto stamp =
      QDateTime::fromMSecsSinceEpoch(base + second * 1000, Qt::UTC)
          .toString(Qt::ISODateWithMs);
  net::Delivery d;
  d.receivedNs = (base + (second + delay) * 1000) * 1000000;
  d.facility = "N90";
  d.body =
      QString(
          "<TATrackAndFlightPlan><src>N90</src><record><track><trackNum>%1</"
          "trackNum><acAddress>%2</acAddress><mrtTime>%3</mrtTime><lat>40</"
          "lat><lon>%4</lon>%5</track></record></TATrackAndFlightPlan>")
          .arg(number, address, stamp,
               QString::number(point(second).x(), 'f', 6), flags)
          .toUtf8();
  return d;
}
net::TaisCache::Snapshots window(QList<net::Delivery> rows) {
  auto data = std::make_shared<net::TaisWindow>();
  data->events = std::move(rows);
  data->parts.insert("synthetic");
  return {{base / 1000, data}};
}
net::RadarTrack track(int second = 0, QString number = "7") {
  net::RadarTrack t;
  t.report = net::parseTrackReports(
                 measured(second, 8, {}, "000000", number).body, "N90")
                 .first();
  t.firstMrtMs = base;
  return t;
}
}  // namespace
class FusionTest : public QObject {
  Q_OBJECT
 private slots:
  void transientReturns() {
    auto report = [](int second, QString status) {
      auto d = measured(
          second, 1,
          "<status>" + status +
              "</status><adsb>0</adsb><reportedAltitude>0</reportedAltitude>" +
              (second == 0 ? "<new>1</new>" : ""));
      d.body.replace(QByteArray::number(point(second).x(), 'f', 6),
                     "-74.000000");
      return d;
    };
    const auto first = report(0, "active");
    const auto coast = report(6, "coasting");
    const auto drop = report(15, "drop");
    auto t = track();
    t.report = net::parseTrackReports(first.body, "N90").first();
    const auto now = base + 2000;
    auto check = [&](QList<net::Delivery> rows, bool expected, int offset = 0) {
      Fusion f;
      f.setMode(ReconstructionMode::Hz1);
      // A separate track signals asynchronous index publication even when
      // the candidate is rejected.
      auto snapshots = window({measured(0, 0, {}, "000000", "8"),
                               measured(6, 0, {}, "000000", "8"), first});
      if (offset) {
        snapshots[base / 1000 + offset] = window(rows).first();
      } else {
        auto data = std::make_shared<net::TaisWindow>(*snapshots.first());
        data->events.append(rows);
        snapshots.first() = data;
      }
      auto tick = [&] {
        f.update(snapshots, {{"8", track(0, "8")}}, now, 0, true);
        return f.display("8") != nullptr;
      };
      QTRY_VERIFY(tick());
      QCOMPARE(f.transient(t, now), expected);
      if (!expected) return;
      QVERIFY(!f.transient(t, base));
      QVERIFY(!f.transient(t, base + 16000));
      auto other = t;
      other.firstMrtMs++;
      QVERIFY(!f.transient(other, now));
      other = t;
      other.report.plan.emplace();
      QVERIFY(!f.transient(other, now));
      snapshots.first().reset();
      tick();
      QVERIFY(!f.transient(t, now));
      f.setMode(ReconstructionMode::Original);
      QVERIFY(!f.transient(t, now));
    };
    check({coast, drop}, true);
    check(
        {measured(1, 1, "<status>active</status>", "abc123", "9"), coast, drop},
        false);
    check(
        {measured(3, 1, "<status>active</status>", "abc123", "9"), coast, drop},
        true);
    check({coast, drop}, true, 300);
    check({coast, drop}, false, 600);
    auto unreadable = coast;
    unreadable.root = "TATrackAndFlightPlan";
    unreadable.body = "<broken";
    check({unreadable, coast, drop}, false);
    check({coast}, false);
    check({drop}, false);
    check({report(3, "active"), coast, drop}, false);
    check({coast, report(31, "drop")}, false);
    check({coast, report(4, "drop")}, false);
    for (const auto& field : {"<reportedBeaconCode>1200</reportedBeaconCode>",
                              "<reportedBeaconCode>7700</reportedBeaconCode>",
                              "<frozen>1</frozen>", "<new>1</new>"}) {
      auto changed = coast;
      changed.body.replace("</track>", QByteArray(field) + "</track>");
      check({changed, drop}, false);
    }
    auto changed = coast;
    changed.body.replace("</track>",
                         "</track><flightPlan><acid>TEST</acid></flightPlan>");
    check({changed, drop}, false);
    for (auto [from, to] : {std::pair{"<adsb>0", "<adsb>1"},
                            {"<reportedAltitude>0", "<reportedAltitude>100"},
                            {"<acAddress>000000", "<acAddress>abc123"},
                            {"<lat>40", "<lat>41"}}) {
      changed = coast;
      changed.body.replace(from, to);
      check({changed, drop}, false);
    }
  }

  void scheduling() {
    Scheduling s;
    s.limit = 1;
    s.lead = 10000;
    s.policy = Scheduling::Cache;
    Surveillance c;
    c.horizon = base + 180000;
    auto pick = [&](int seconds, int generation = 1) {
      s.begin(base + seconds * 1000);
      s.offer("b", "2", generation, &c);
      s.offer("a", "1", 1, &c);
      QSet<QString> selected;
      s.select(selected);
      return selected;
    };
    QVERIFY(pick(0).contains("a"));
    s.state["b"].onset = base + 14000;
    s.state["b"].receipt = base + 46000;
    QVERIFY(pick(3).contains("a"));
    c.barrierTime = base + 4000;
    QVERIFY(pick(4).contains("a"));
    c.barrierTime = 0;
    c.horizon = 0;
    pick(5);
    QVERIFY(!s.state["b"].urgent);
    c.horizon = base + 180000;
    QVERIFY(pick(6).contains("b"));
    QVERIFY(s.state["b"].urgent);
    pick(7, 2);
    QVERIFY(!s.state["b"].onset);
    QVERIFY(pick(2).contains("a"));
    s.begin(base + 2000);
    s.offer("b", "2", 1, &c);
    QSet<QString> selected;
    s.select(selected);
    QCOMPARE(s.state.size(), 1);
  }
  void schedulerLoads() {
    for (int count : {50, 100, 200, 256, 384, 512, 1024}) {
      Scheduling s;
      s.policy = Scheduling::Cache;
      Surveillance c;
      QList<QString> keys;
      for (int i = 0; i < count; ++i) keys.append(QString::number(i));
      QSet<QString> served;
#ifdef __APPLE__
      malloc_statistics_t baseline{};
      malloc_zone_statistics(nullptr, &baseline);
#endif
      QElapsedTimer timer;
      timer.start();
      for (int k = 0; k < 120; ++k) {
        s.begin(base + k * 500);
        for (const auto& key : keys) s.offer(key, key, 1, &c);
        QSet<QString> wanted;
        s.select(wanted);
        QCOMPARE(wanted.size(), std::min(count, 256));
        served.unite(wanted);
      }
      QCOMPARE(served.size(), count);
#ifdef __APPLE__
      malloc_statistics_t usage{};
      malloc_zone_statistics(nullptr, &usage);
      qInfo() << "heap delta including served set" << count
              << (qint64(usage.size_in_use) - qint64(baseline.size_in_use)) /
                     count;
#endif
      qInfo() << "selection ns per event" << count << timer.nsecsElapsed() / 120
              << sizeof(Scheduling::State) << sizeof(Scheduling::Bid);
    }
  }
  void surveillance() {
    ObservationCursor cursor;
    std::vector<int> times(1024);
    for (int i = 0; i < 1024; ++i) times[i] = i * 2;
    for (int t : {0, 1, 2, 2000, 1999, 0, 5000, -1}) {
      QCOMPARE(cursor.after(times, t, [](int x) { return x; }),
               std::ranges::upper_bound(times, t) - times.begin());
    }
    times.resize(1);
    QCOMPARE(cursor.after(times, 300, [](int x) { return x; }), 1);
    Fusion f;
    f.setMode(ReconstructionMode::Hz2);
    auto snapshots = window({measured(0, 0), measured(6, 2),
                             measured(12, 4, "<status>drop</status>")});
    auto tick = [&](int t, int measuredAt) {
      f.update(snapshots, {{"7", track(measuredAt)}}, base + t * 1000, 0, true);
    };
    QTRY_VERIFY((tick(2, 0), f.display("7")));
    auto c = *f.context("7");
    QCOMPARE(c.previous, base);
    QCOMPARE(c.next, base + 6000);
    QCOMPARE(c.receipt, base + 8000);
    QCOMPARE(c.drop, base + 12000);
    QCOMPARE(c.dropReceipt, base + 16000);
    QCOMPARE(c.horizon, base + 300000);
    tick(10, 6);
    QCOMPARE(f.context("7")->end, Surveillance::End::Drop);
    tick(1, 0);
    QCOMPARE(f.context("7")->next, base + 6000);
    snapshots = window({measured(0, 0), measured(80, 4, {}, "abc123")});
    QTRY_VERIFY((tick(2, 0), f.display("7") && f.context("7")->drop == 0));
    QCOMPARE(f.context("7")->end, Surveillance::End::Discontinuity);
    snapshots = window({measured(0, 0), measured(80, 4)});
    QTRY_VERIFY(
        (tick(2, 0), f.display("7") && f.context("7")->next == base + 80000));
    QCOMPARE(f.context("7")->rejection, Surveillance::Reject::Duration);
    QVERIFY(f.recoveries().isEmpty());
    snapshots = window({measured(0, 0)});
    snapshots.insert(base / 1000 + 300, nullptr);
    QTRY_VERIFY((tick(2, 0), f.display("7") && f.context("7")->end ==
                                                   Surveillance::End::Missing));
    QCOMPARE(f.context("7")->drop, 0);
    snapshots.remove(base / 1000 + 300);
    QTRY_VERIFY((tick(2, 0), f.display("7") && f.context("7")->end ==
                                                   Surveillance::End::Horizon));
    QCOMPARE(f.context("7")->drop, 0);
  }
  void rawLifecycle() {
    using S = Surveillance;
    for (bool freeze : {false, true}) {
      Fusion f;
      f.setMode(ReconstructionMode::Hz2);
      auto barrier =
          freeze ? "<frozen>true</frozen>" : "<status>coasting</status>";
      auto snapshots = window({measured(0, 0), measured(4, 6, barrier),
                               measured(12, 7, "<status>drop</status>")});
      auto target = track();
      auto tick = [&](int seconds) {
        f.update(snapshots, {{"7", target}}, base + seconds * 1000, 0, true);
        return f.context("7");
      };
      QTRY_VERIFY(tick(2) && f.context("7")->dropReceipt == base + 19000);
      QCOMPARE(tick(6)->method, S::Method::Raw);
      QVERIFY(!f.display("7"));
      QCOMPARE(tick(6)->barrierTime, base + 4000);
      target = track(4);
      target.report.frozen = freeze;
      if (!freeze) target.report.status = "coasting";
      auto c = tick(11);
      QCOMPARE(c->previous, base);
      QCOMPARE(c->barrier, freeze ? S::Barrier::Freeze : S::Barrier::Coast);
      QCOMPARE(c->drop, base + 12000);
      QCOMPARE(c->barrierReceipt, base + 10000);
      QVERIFY(!f.display("7"));
      // Reusing the same beacon address after a new acquisition is
      // insufficient evidence for attaching its later drop to this run.
      snapshots = window({measured(0, 0), measured(4, 6, barrier),
                          measured(11, 1, "<new>true</new>"),
                          measured(12, 7, "<status>drop</status>")});
      QTRY_COMPARE(tick(11)->drop, qint64{0});
      f.reset();
      QVERIFY(!f.context("7"));
    }
  }
  void segmentCache() {
    using namespace net::adsb;
    using namespace net::adsb::test;
    QTemporaryDir dir;
    Options options;
    options.disk.root = dir.path();
    options.disk.days = 100000;
    options.offline = true;
    const auto day =
        QDateTime::fromMSecsSinceEpoch(base, QTimeZone::utc()).date();
    QJsonArray rows;
    QList<net::Delivery> events;
    for (int i = 0; i <= 72; i++) {
      if (!i || i >= 5) events.append(measured(i, 0, {}, "abc123"));
      rows.append(QJsonArray{i, 40. + (i == 2 ? .0001 : 0), point(i).x(), 0,
                             165, 90, 0, 0, 0, "adsb_icao"});
      if (i >= 5)
        rows.append(QJsonArray{i + .5, 40., point(i).x() + .0005, 0, 165, 90, 0,
                               0, 0, "adsb_icao"});
    }
    auto gz = encoded(
        {{"timestamp", base / 1000}, {"icao", "abc123"}, {"trace", rows}},
        true);
    auto packed =
        encoded(indexObject({gz.size()}, {entry("abc123", 0, gz.size())}, day));
    auto index = decodeIndex(packed, day);
    QVERIFY(options.disk.store(indexKey(day), day, packed));
    QVERIFY(options.disk.store(index.traceKey(index.entries.front()), day, gz));
    Service service(options);
    QObject owner;
    Fusion f;
    f.setMode(ReconstructionMode::Hz2);
    f.setAssistance(true, &service, &owner);
    auto snapshots = window(events);
    auto tick = [&](int i) {
      auto target = track(i);
      target.report.address = "abc123";
      f.update(snapshots, {{"7", target}}, base + i * 1000 + 500, 0, true);
    };
    QTRY_VERIFY((tick(0), f.counts().accepted > 0 && f.display("7")));
    auto first = f.display("7")->position;
    QCOMPARE(f.context("7")->before, base);
    QCOMPARE(f.context("7")->after, base + 1000);
    auto count = f.counts().accepted;
    tick(0);
    QCOMPARE(f.counts().accepted, count);
    for (int i = 5; i < 40; i++) tick(i);
    auto filled = f.counts().accepted;
    QVERIFY(filled >= count + 32);
    tick(0);
    QVERIFY(f.counts().accepted > filled);
    QVERIFY(f.display("7"));
    QCOMPARE(f.display("7")->position, first);
    // The next minute requests more future data. The old slice still
    // covers the entire 60 s validation horizon during that read.
    PlaybackTrial::enableReuse(f);
    tick(61);
    QCOMPARE(f.context("7")->method, Surveillance::Method::Assisted);
    QCOMPARE(f.context("7")->before, base + 61500);
    tick(0);
    QCOMPARE(f.display("7")->position, first);
    QCOMPARE(service.statistics().requests, 0);
  }
  void assistance() {
    using namespace net::adsb;
    using namespace net::adsb::test;
    QTemporaryDir dir;
    Options options;
    options.disk.root = dir.path();
    options.disk.days = 100000;
    options.offline = true;
    const auto day =
        QDateTime::fromMSecsSinceEpoch(base, QTimeZone::utc()).date();
    QJsonArray rows;
    for (int s : {0, 5, 10, 15})
      rows.append(QJsonArray{s, 40. + (s == 10 ? .0002 : 0), point(s).x(), 0, 0,
                             0, 0, 0, 0, "adsb_icao"});
    auto identified = rows[1].toArray();
    identified[8] = QJsonObject{{"flight", " tst123  "}};
    rows[1] = identified;
    auto gz = encoded({{"timestamp", base / 1000},
                       {"icao", "abc123"},
                       {"r", "N123AB"},
                       {"t", "C172"},
                       {"trace", rows}},
                      true);
    auto compressed =
        encoded(indexObject({gz.size()}, {entry("abc123", 0, gz.size())}, day));
    auto index = decodeIndex(compressed, day);
    QVERIFY(options.disk.store(indexKey(day), day, compressed));
    QVERIFY(options.disk.store(index.traceKey(index.entries.front()), day, gz));
    Service service(options);
    QObject owner;
    Fusion fusion;
    auto windows =
        window({measured(0, 0, {}, "abc123"), measured(5, 1, {}, "abc123"),
                measured(15, 1, {}, "abc123")});
    auto target = track(5);
    target.report.address = "abc123";
    QMap<QString, net::RadarTrack> raw{{"7", target}};
    auto update = [&](bool changed = false) {
      fusion.update(windows, raw, base + 10000, 3, changed);
    };
    fusion.setAssistance(true, &service, &owner);
    update();
    QCOMPARE(service.statistics().jobs, 0);
    fusion.setMode(ReconstructionMode::Hz2);
    QTRY_VERIFY((update(), fusion.display("7") &&
                               fusion.display("7")->position.y() > 40.00009));
    QCOMPARE(fusion.counts().subscriptions, 1);
    QCOMPARE(fusion.aircraftType(target, base + 10000), "C172");
    QCOMPARE(fusion.readoutIdentity(target, base + 4999), "N123AB");
    QCOMPARE(fusion.readoutIdentity(target, base + 10000), "TST123");
    QVERIFY(fusion.readoutIdentity(target, base + 46000).isEmpty());
    QCOMPARE(fusion.display("7")->history.size(), 2);
    auto reads = service.statistics().diskHits;
    fusion.setMode(ReconstructionMode::Hz1);
    update();
    QCOMPARE(service.statistics().diskHits, reads);
    auto other = target;
    other.report.number = "8";
    raw["8"] = other;
    update(true);
    QCOMPARE(fusion.counts().subscriptions, 0);
    QVERIFY(fusion.aircraftType(target, base + 10000).isEmpty());
    QVERIFY(fusion.readoutIdentity(target, base + 10000).isEmpty());
    QCOMPARE(fusion.display("7")->position.y(), 40.);
    raw.remove("8");
    update(true);
    QTRY_VERIFY((update(), fusion.display("7")->position.y() > 40.00009));
    fusion.setAssistance(false, nullptr, nullptr);
    update();
    QCOMPARE(fusion.display("7")->position.y(), 40.);
    QCOMPARE(service.statistics().requests, 0);
    QCOMPARE(raw["7"].report.location, target.report.location);
  }
  void recoverDelayedTrack_data() {
    QTest::addColumn<bool>("seek");
    QTest::addColumn<bool>("synchronized");
    QTest::newRow("playing") << false << false;
    QTest::newRow("seek into gap") << true << false;
    QTest::newRow("early motion") << false << true;
    QTest::newRow("seek into early motion") << true << true;
  }
  void recoverDelayedTrack() {
    QFETCH(bool, seek);
    QFETCH(bool, synchronized);
    using namespace net::adsb;
    using namespace net::adsb::test;
    QTemporaryDir dir;
    Options options;
    options.disk.root = dir.path();
    options.disk.days = 100000;
    options.offline = true;
    const auto day =
        QDateTime::fromMSecsSinceEpoch(base, QTimeZone::utc()).date();
    QJsonArray rows;
    for (int s = 0; s <= 54; s += 3)
      rows.append(
          QJsonArray{s, 40., point(s).x(), 0, 0, 0, 0, 0, 0, "adsb_icao"});
    auto gz = encoded(
        {{"timestamp", base / 1000}, {"icao", "abc123"}, {"trace", rows}},
        true);
    auto packed =
        encoded(indexObject({gz.size()}, {entry("abc123", 0, gz.size())}, day));
    auto index = decodeIndex(packed, day);
    QVERIFY(options.disk.store(indexKey(day), day, packed));
    QVERIFY(options.disk.store(index.traceKey(index.entries.front()), day, gz));

    QByteArray records;
    for (auto d :
         {measured(6, 10, {}, "abc123"), measured(12, 10, {}, "abc123"),
          measured(34, 11, {}, "abc123"), measured(44, 10, {}, "abc123"),
          measured(50, 10, {}, "abc123")}) {
      auto time = QDateTime::fromMSecsSinceEpoch(d.receivedNs / 1000000,
                                                 QTimeZone::utc());
      if (d.receivedNs == (base + 22000) * 1000000) {
        auto source = time.addSecs(-3);
        d.body.replace(
            "<record>",
            QString("<record><recSTARSTimestamp>%1</recSTARSTimestamp>"
                    "<recSTARSTimeSync>%2</recSTARSTimeSync>"
                    "<recSAFAReceiptTime>%3</recSAFAReceiptTime>"
                    "<recSAFATimeSync>1</recSAFATimeSync>")
                .arg(source.time().msecsSinceStartOfDay())
                .arg(int(synchronized))
                .arg(source.addMSecs(25).toString(Qt::ISODateWithMs))
                .toUtf8());
      }
      records += QJsonDocument(
                     QJsonObject{{"version", 1},
                                 {"facility", "N90"},
                                 {"writer", "test"},
                                 {"sequence", time.toMSecsSinceEpoch()},
                                 {"receivedAt",
                                  time.toString("yyyy-MM-ddTHH:mm:ss.zzz'Z'")},
                                 {"encoding", "text"},
                                 {"queue", "N90"},
                                 {"root", "TATrackAndFlightPlan"},
                                 {"body", QString::fromUtf8(d.body)}})
                     .toJson(QJsonDocument::Compact) +
                 '\n';
    }
    net::test::part(dir, base / 1000, 1, records);
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(base / 1000 + 44, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    Service service(options);
    QObject owner;
    Fusion f;
    f.setMode(ReconstructionMode::Hz1);
    f.setAssistance(true, &service, &owner);
    net::Traffic t;
    auto tick = [&](int sec) {
      auto ms = base + sec * 1000;
      bool changed = t.advance(cache, ms, &f.recoveries());
      f.update(cache.snapshots(), t.fusionCandidates(), ms, 4, changed);
    };
    if (!seek || synchronized) {
      const auto first = seek ? 19 : 18;
      QTRY_VERIFY(
          (tick(first), f.display("7") && f.context("7")->trace ==
                                              Surveillance::Trace::Available));
      if (!seek) QCOMPARE(f.display("7")->position, point(12));
      tick(19);
      QVERIFY(f.display("7"));
      QVERIFY(QLineF(f.display("7")->position, point(synchronized ? 19 : 12))
                  .length() < 1e-8);
      QVERIFY(f.recoveries().isEmpty());
      QCOMPARE(t.tracks()["7"].report.mrtMs, base + 6000);
    }
    if (!seek) {
      QTRY_VERIFY((tick(25), f.recoveries().contains("7")));
      QVERIFY(t.tracks().contains("7"));
    }
    QTRY_VERIFY(
        (tick(44),
         t.tracks().contains("7") && f.display("7") &&
             QLineF(f.display("7")->position, point(44)).length() < 1e-8));
    QCOMPARE(t.tracks()["7"].report.mrtMs, base + 12000);
    QCOMPARE(t.tracks()["7"].firstMrtMs, base + 6000);
    QVERIFY(!f.history("7").isEmpty());
    auto dots = f.history("7");
    QTRY_VERIFY((tick(46), t.tracks().value("7").report.mrtMs == base + 34000));
    QCOMPARE(t.tracks()["7"].firstMrtMs, base + 6000);
    QVERIFY(f.history("7").contains(dots.front()));
  }
  void subscriptionLimits() {
    QTemporaryDir dir;
    net::adsb::Options options;
    options.offline = true;
    options.disk.root = dir.path();
    net::adsb::Service service(options);
    QObject owner;
    Fusion f;
    QMap<QString, net::RadarTrack> tracks;
    auto target = track();
    for (int i = 1; i <= 300; ++i) {
      target.report.address = QString("%1").arg(i, 6, 16, QChar('0'));
      target.report.number = QString::number(i);
      tracks[target.report.number] = target;
    }
    auto update = [&] { f.update({}, tracks, base, 2, true); };
    f.setMode(ReconstructionMode::Hz1);
    update();
    QCOMPARE(f.counts().subscriptions, 0);
    f.setAssistance(true, &service, &owner);
    update();
    QCOMPARE(f.counts().subscriptions, 256);
    auto& scheduler = PlaybackTrial::configure(f, 384, "cache", 10);
    update();
    QCOMPARE(f.counts().subscriptions, 300);
    tracks["1"].report.frozen = true;
    tracks["2"].report.status = "coast";
    tracks["3"].report.address = tracks["4"].report.address;
    update();
    QCOMPARE(f.counts().subscriptions, 296);
    QCOMPARE(scheduler.state.size(), 296);
    f.setMode(ReconstructionMode::Original);
    update();
    QCOMPARE(f.counts().subscriptions, 0);
    options.maxConsumers = 1;
    net::adsb::Service limited(options);
    auto held = limited.subscribe();
    f.setAssistance(true, &limited, &owner);
    f.setMode(ReconstructionMode::Hz2);
    update();
    QCOMPARE(f.counts().subscriptions, 0);
    limited.release(held);
    QTRY_VERIFY_WITH_TIMEOUT((update(), f.counts().subscriptions == 1), 8000);
    tracks.clear();
    update();
    QCOMPARE(f.counts().subscriptions, 0);
    QCOMPARE(limited.statistics().requests, 0);
  }
  void clockAndHistory() {
    auto snapshots = window(
        {measured(0), measured(4), measured(9), measured(13), measured(18)});
    const QMap<QString, net::RadarTrack> raw{{"7", track(4)}};
    Fusion fusion;
    auto sample = [&](int ms, bool changed = false) {
      return fusion.update(snapshots, raw, base + ms, 3, changed);
    };
    sample(12345, true);
    QVERIFY(!fusion.display("7"));
    fusion.setMode(ReconstructionMode::Hz2);
    QTRY_VERIFY((sample(12345), fusion.display("7")));
    const auto view = *fusion.display("7");
    QVERIFY(QLineF(view.position, point(12)).length() < 1e-10);
    QVERIFY(view.velocity);
    QVERIFY(std::abs(view.velocity->x() - 165.46) < .1);
    QCOMPARE(view.velocity->y(), 0.);
    QCOMPARE(view.history.size(), 2);
    QVERIFY(QLineF(view.history[0], (point(4) + point(5)) / 2).length() <
            1e-10);
    QVERIFY(QLineF(view.history[1], point(0)).length() < 1e-10);
    QVERIFY(!sample(12345));
    QVERIFY(!sample(12499));
    QVERIFY(sample(12500));
    QVERIFY(QLineF(fusion.display("7")->position, (point(12) + point(13)) / 2)
                .length() < 1e-10);
    QCOMPARE(fusion.display("7")->history, view.history);
    fusion.setMode(ReconstructionMode::Hz1);
    sample(12500);
    QCOMPARE(fusion.display("7")->position, view.position);
    sample(13000);
    QCOMPARE(fusion.display("7")->history, view.history);
    sample(14000);
    QCOMPARE(fusion.display("7")->history.size(), 3);
    QCOMPARE(fusion.display("7")->history[1], view.history[0]);
    fusion.setMode(ReconstructionMode::Original);
    sample(12500);
    QVERIFY(!fusion.display("7"));
    QCOMPARE(raw["7"].report.mrtMs, base + 4000);
    QVERIFY(raw["7"].history.isEmpty());
  }
  void delayedReceiptAtEndOfRun() {
    const auto snapshots =
        window({measured(0), measured(11, 10), measured(38, 10)});
    for (auto mode : {ReconstructionMode::Hz1, ReconstructionMode::Hz2}) {
      Fusion fusion;
      fusion.setMode(mode);
      QMap<QString, net::RadarTrack> raw{{"7", track(0)}};
      auto tick = [&](int ms) {
        fusion.update(snapshots, raw, base + ms, 5, true);
      };
      QTRY_VERIFY((tick(10000), fusion.display("7")));
      QCOMPARE(fusion.display("7")->position, point(10));
      tick(12000);
      QCOMPARE(fusion.display("7")->position, point(11));
      tick(20000);
      QCOMPARE(fusion.display("7")->position, point(11));
      QVERIFY(!fusion.history("7").contains(point(11)));
      raw["7"] = track(11);
      tick(21000);
      QCOMPARE(fusion.display("7")->position, point(11));
    }
  }
  void curvedHistory() {
    auto snapshots = window({measured(0, 0, "<vx>165</vx><vy>40</vy>"),
                             measured(15, 8, "<vx>165</vx><vy>-40</vy>")});
    const QMap<QString, net::RadarTrack> raw{{"7", track()}};
    Fusion fusion;
    fusion.setMode(ReconstructionMode::Hz2);
    QTRY_VERIFY((fusion.update(snapshots, raw, base + 14000, 4, false),
                 fusion.display("7")));
    auto expectedLatitude = [](double second) {
      const double u = second / 15.;
      return 40. + 40. * 15. * u * (1 - u) / (3600. * 60.);
    };
    const auto& view = *fusion.display("7");
    QCOMPARE(view.history.size(), 3);
    QVERIFY(std::abs(view.position.y() - expectedLatitude(14)) < 1e-10);
    for (int i = 0; i < view.history.size(); ++i)
      QVERIFY(std::abs(view.history[i].y() -
                       expectedLatitude(13.5 - 4.5 * (i + 1))) < 1e-10);
  }
  void delayedDropHoldsFinalPosition() {
    // MIA CSG2569, 2026-12-09. Times are milliseconds after 20:25 UTC.
    auto observation = [](int mrt, int receipt, double lon, double lat,
                          bool drop = false) {
      net::Delivery d;
      d.facility = "MIA";
      d.body =
          QString(
              "<TATrackAndFlightPlan><src>MIA</src><record><track>"
              "<trackNum>217</trackNum><acAddress>781ebc</acAddress>"
              "<mrtTime>%1</mrtTime><lon>%2</lon><lat>%3</lat>"
              "<status>%4</status></track></record></TATrackAndFlightPlan>")
              .arg(QDateTime::fromMSecsSinceEpoch(base + mrt, QTimeZone::utc())
                       .toString(Qt::ISODateWithMs),
                   QString::number(lon, 'f', 5), QString::number(lat, 'f', 5),
                   drop ? "drop" : "active")
              .toUtf8();
      d.receivedNs = (base + receipt) * 1000000;
      return d;
    };
    const auto first = observation(28235, 38765, -80.33675, 25.78522);
    const auto second = observation(41422, 52501, -80.32614, 25.78561);
    const auto third = observation(46228, 56600, -80.32225, 25.78581);
    const auto last = observation(47193, 58393, -80.32144, 25.78581);
    const auto drop = observation(49142, 60206, -80.31994, 25.78589, true);
    auto snapshots = window({first, second, third, last, drop});
    for (auto mode : {ReconstructionMode::Hz1, ReconstructionMode::Hz2}) {
      Fusion fusion;
      fusion.setMode(mode);
      QMap<QString, net::RadarTrack> raw;
      qsizetype next = 0;
      const auto& events = snapshots.first()->events;
      auto tick = [&](int ms) {
        while (next < events.size() &&
               events[next].receivedNs <= (base + ms) * 1000000) {
          const auto report =
              net::parseTrackReports(events[next++].body, "MIA").first();
          if (report.status == "drop") {
            raw.remove(report.number);
          } else {
            auto& target = raw[report.number];
            if (!target.firstMrtMs) target.firstMrtMs = report.mrtMs;
            target.report = report;
          }
        }
        fusion.update(snapshots, raw, base + ms, 5, true);
      };
      QTRY_VERIFY((tick(48000), fusion.display("217")));
      const QPointF endpoint(-80.32144, 25.78581);
      for (int ms = 48000; ms < 60206; ms += 500) {
        tick(ms);
        QVERIFY(fusion.display("217"));
        QCOMPARE(fusion.display("217")->position, endpoint);
      }
      tick(60206);
      QVERIFY(!fusion.display("217"));
    }
  }
  void discontinuities_data() {
    QTest::addColumn<QString>("flags");
    QTest::addColumn<QString>("address");
    QTest::newRow("new") << "<new>true</new>" << "000000";
    QTest::newRow("address") << "" << "123456";
    QTest::newRow("coast") << "<status>coast</status>" << "000000";
    QTest::newRow("frozen") << "<frozen>true</frozen>" << "000000";
  }
  void discontinuities() {
    QFETCH(QString, flags);
    QFETCH(QString, address);
    auto snapshots = window(
        {measured(0), measured(4), measured(9, 8, flags, address),
         measured(13, 8, {}, address), measured(14, 8, {}, "000000", "8")});
    auto witness = measured(0, 0, {}, "000000", "9");
    auto rows = snapshots.first()->events;
    rows.prepend(witness);
    snapshots = window(rows);
    const QMap<QString, net::RadarTrack> raw{{"7", track(4)},
                                             {"9", track(0, "9")}};
    Fusion fusion;
    fusion.setMode(ReconstructionMode::Hz2);
    QTRY_VERIFY((fusion.update(snapshots, raw, base + 12000, 5, false),
                 fusion.display("9")));
    QVERIFY(!fusion.display("7"));
    QVERIFY(!fusion.display("8"));
  }
  void archiveRefreshKeepsPositions() {
    for (auto mode : {ReconstructionMode::Hz1, ReconstructionMode::Hz2}) {
      auto snapshots = window({measured(0), measured(4), measured(15),
                               measured(0, 0, {}, "000000", "8"),
                               measured(15, 8, {}, "000000", "8")});
      const QMap<QString, net::RadarTrack> raw{{"7", track(4)},
                                               {"8", track(0, "8")}};
      Fusion fusion;
      fusion.setMode(mode);
      const auto tick = [&](int second) {
        fusion.update(snapshots, raw, base + second * 1000, 2, false);
      };
      QTRY_VERIFY((tick(12), fusion.display("7") && fusion.display("8")));
      snapshots.insert(base / 1000 + net::windowSeconds, nullptr);
      tick(13);  // The worker cannot publish until the next call.
      for (const auto& id : raw.keys()) {
        QVERIFY(fusion.display(id));
        QVERIFY(QLineF(fusion.display(id)->position, point(13)).length() <
                1e-9);
        QCOMPARE(fusion.display(id)->history.size(), 2);
      }
    }
  }
  void archiveBoundary() {
    auto left = window({measured(-10, 1), measured(-6, 1)});
    auto right = window({measured(2, 4), measured(7, 4)});
    const auto previous = base / 1000 - net::windowSeconds;
    auto snapshots = right;
    snapshots.insert(previous, left.first());
    auto target = track(-6);
    target.firstMrtMs = base - 10000;
    const QMap<QString, net::RadarTrack> raw{{"7", target}};
    Fusion f;
    f.setMode(ReconstructionMode::Hz2);
    const auto update = [&] {
      return f.update(snapshots, raw, base + 1000, 3, false);
    };
    QTRY_VERIFY((update(), f.display("7")));
    QVERIFY(QLineF(f.display("7")->position, point(1)).length() < 1e-9);
    QCOMPARE(f.display("7")->history.size(), 2);
    const auto trail = f.history("7");
    // The right snapshot is now unavailable. Nothing may bridge the hole.
    snapshots[base / 1000].reset();
    update();
    QVERIFY(!f.display("7"));
    QCOMPARE(f.history("7"), trail);
    QTRY_VERIFY((update(), f.display("7") && f.display("7")->position ==
                                                 *target.report.location));
    QCOMPARE(f.history("7"), trail);
    snapshots[base / 1000] = std::make_shared<const net::TaisWindow>();
    QTRY_VERIFY((update(), f.display("7")));
    QCOMPARE(f.display("7")->position, *target.report.location);
  }

  void orderingAndIdentity() {
    auto snapshots = window({measured(0), measured(4), measured(2, 12),
                             measured(15), measured(0, 0, {}, "000000", "8"),
                             measured(15, 8, {}, "000000", "8")});
    auto second = track(0, "8");
    const QMap<QString, net::RadarTrack> raw{{"7", track(4)}, {"8", second}};
    Fusion f;
    f.setMode(ReconstructionMode::Hz1);
    const auto update = [&] {
      return f.update(snapshots, raw, base + 14000, 2, false);
    };
    QTRY_VERIFY((update(), f.display("7") && f.display("8")));
    QVERIFY(QLineF(f.display("7")->position, point(14)).length() < 1e-9);
    auto repeat =
        window({measured(0), measured(4), measured(4, 9), measured(15)});
    QTRY_VERIFY(
        (f.update(repeat, raw, base + 14000, 2, false), !f.display("8")));
    QVERIFY(f.display("7"));
    QVERIFY(QLineF(f.display("7")->position, point(14)).length() < 1e-9);
    // Replace a same-MRT observation. Its ambiguous identity must fail closed.
    snapshots = window({measured(0), measured(4),
                        measured(4, 9, "<vx>60</vx><vy>0</vy>"), measured(15)});
    update();
    QTRY_VERIFY((update(), !f.display("8")));
    // Include a distinct track as a publication witness.
    auto d = measured(0, 0, {}, "000000", "8");
    snapshots = window({d, measured(0), measured(4),
                        measured(4, 9, "<vx>60</vx><vy>0</vy>"), measured(15)});
    QTRY_VERIFY((update(), f.display("8")));
    QVERIFY(!f.display("7"));
    snapshots = window(
        {d, measured(0), measured(4), measured(5, 31), measured(15, 22)});
    QTRY_VERIFY((update(), f.display("8")));
    QVERIFY(!f.display("7"));
  }

  void localRecording() {
    const auto directory = qEnvironmentVariable("STARS_FUSION_TEST_DIR");
    const auto at = QDateTime::fromString(
        qEnvironmentVariable("STARS_FUSION_TEST_AT"), Qt::ISODate);
    if (directory.isEmpty() || !at.isValid())
      QSKIP("Optional local N90 archive");
    const auto ms = at.toMSecsSinceEpoch();
    net::TaisCache cache("N90", {directory, {}});
    cache.prepare(ms / 1000, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
    net::Traffic traffic;
    QTRY_VERIFY_WITH_TIMEOUT(
        (traffic.advance(cache, ms), traffic.initialized()), 60000);
    QVERIFY(!traffic.tracks().isEmpty());
    Fusion fusion;
    fusion.setMode(ReconstructionMode::Hz2);
    const auto snapshots = cache.snapshots();
    auto moved = [&] {
      int n = 0;
      for (const auto& target : traffic.tracks()) {
        const auto* view = fusion.display(target.report.number);
        if (view && !view->history.isEmpty() &&
            view->position != *target.report.location)
          ++n;
      }
      return n;
    };
    QTRY_VERIFY_WITH_TIMEOUT(
        (fusion.update(snapshots, traffic.tracks(), ms, 5, false), moved() > 0),
        60000);
    const int reconstructed = moved();
    QElapsedTimer timer;
    timer.start();
    // Exercise the display sampler independently of network and frame output.
    for (int i = 0; i < 100; ++i)
      fusion.update(snapshots, traffic.tracks(), ms + (i % 2) * 500, 5, false);
    qInfo() << "Local N90 active tracks" << traffic.tracks().size()
            << "reconstructed with history" << reconstructed
            << "100 cached display epochs (ms)" << timer.elapsed();
    fusion.reset();
    QTRY_VERIFY_WITH_TIMEOUT(
        (fusion.update(snapshots, traffic.tracks(), ms, 5, false),
         moved() == reconstructed),
        60000);
    const int seconds =
        qEnvironmentVariableIntValue("STARS_FUSION_TEST_SECONDS");
    if (seconds <= 0) return;
    int activeEpochs = 0;
    for (qint64 elapsed = 0; elapsed < qint64(seconds) * 1000; elapsed += 500) {
      const auto epoch = ms + elapsed;
      cache.prepare(epoch / 1000, net::Traffic::ownershipLookbehindSeconds);
      QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
      bool changed = traffic.advance(cache, epoch);
      QThreadPool::globalInstance()->waitForDone();
      changed |= traffic.advance(cache, epoch);
      const auto windows = cache.snapshots();
      QVERIFY(windows.size() <= 4);
      fusion.update(windows, traffic.tracks(), epoch, 5, changed);
      QThreadPool::globalInstance()->waitForDone();
      fusion.update(windows, traffic.tracks(), epoch, 5, false);
      if (moved() > 0) ++activeEpochs;
    }
    qInfo() << activeEpochs << "epochs with reconstructed traffic out of"
            << seconds * 2;
    QVERIFY(activeEpochs > seconds);
  }
  void continuityLoads() {
    if (!qEnvironmentVariableIsSet("STARS_CONTINUITY_LOAD"))
      QSKIP("Optional synthetic fusion benchmark");
    for (int n : {50, 100, 200, 256, 512}) {
      Fusion f;
      f.setMode(ReconstructionMode::Hz2);
      QList<net::Delivery> events;
      QMap<QString, net::RadarTrack> tracks;
      for (int t = 0; t <= 60; t += 5)
        for (int j = 1; j <= n; ++j) {
          auto id = QString::number(j);
          events.append(measured(t, 0, {}, "000000", id));
          if (!t) tracks.insert(id, track(0, id));
        }
      auto snapshots = window(events);
      f.update(snapshots, tracks, base, 5, true);
      QThreadPool::globalInstance()->waitForDone();
      f.update(snapshots, tracks, base, 5, true);
      QVERIFY(f.display("1"));
      for (int step : {1, 8, 83, -1}) {
        QList<qint64> samples;
        for (int i = 1; i <= 240; ++i) {
          QElapsedTimer timer;
          timer.start();
          f.update(snapshots, tracks,
                   base + ((i * step % 120 + 120) % 120) * 500, 5, true);
          samples.append(timer.nsecsElapsed());
        }
        std::ranges::sort(samples);
        qInfo() << "load step median p95 p99 ns" << n << step << samples[120]
                << samples[227] << samples[237];
      }
    }
  }
  void splitClock() {
    auto test = [&](const net::Delivery& later, int expected) {
      Fusion control;
      control.setMode(ReconstructionMode::Hz2);
      auto input = window({measured(0, 0), later});
      QMap<QString, net::RadarTrack> tracks{{"7", track()}};
      auto ready = [&] {
        control.update(input, tracks, base + 5000, 5, true);
        return control.display("7") != nullptr;
      };
      QTRY_VERIFY(ready());
      PlaybackTrial::Motion motion;
      motion.availability[later.receivedNs] = (base + 7000) * 1000000;
      Fusion trial;
      trial.setMode(ReconstructionMode::Hz2);
      motion.prepare(control, trial);
      motion.sample(trial, tracks, base + 6999);
      QCOMPARE(motion.advances, 0);
      motion.sample(trial, tracks, base + 7000);
      QCOMPARE(motion.advances, expected);
      QCOMPARE(tracks.first().report.mrtMs, base);
      if (expected) {
        QVERIFY(trial.display("7"));
        QCOMPARE(trial.display("7")->position, point(6));
      }
    };
    test(measured(6, 10), 1);
    test(measured(6, 25),
         0);  // Receipt already broke the 30 s generation gate.
    test(measured(6, 10, {}, "abc123"), 0);
    test(measured(6, 10, "<new>1</new>"), 0);
    test(measured(6, 10, "<status>coasting</status>"), 0);
    test(measured(6, 10, "<status>drop</status>"), 0);
  }
  void sourceClock() {
    using net::PlaybackClock;
    constexpr qint64 base = 20000LL * 86400000;
    constexpr qint64 receipt = (base + 500) * 1000000;
    net::TrackReport a;
    a.timing.starsSync = a.timing.safaSync = net::ClockSync::Synchronized;
    a.sourceMs = base + 20;
    a.timing.starsTimeOfDay = 86400000 - 10;
    QCOMPARE(PlaybackClock::sourceTime({a}, receipt, true),
             (base - 10) * 1000000);
    QCOMPARE(PlaybackClock::sourceTime({a}, receipt, false),
             a.sourceMs * 1000000);
    auto b = a;
    b.mrtMs = base + 100;
    QCOMPARE(PlaybackClock::sourceTime({b, a}, receipt, true),
             b.mrtMs * 1000000);
    b.mrtMs = base + 501;
    QCOMPARE(PlaybackClock::sourceTime({a, b}, receipt, true), receipt);
    b = a;
    b.timing.starsTimeOfDay = 2000;
    QCOMPARE(PlaybackClock::sourceTime({a, b}, receipt, true), receipt);
    b = a;
    b.timing.starsSync = net::ClockSync::Missing;
    QCOMPARE(PlaybackClock::sourceTime({a, b}, receipt, true), receipt);
    b.timing.safaSync = net::ClockSync::Missing;
    QCOMPARE(PlaybackClock::sourceTime({a, b}, receipt, false), receipt);
    constexpr auto late = receipt + 30000000000LL;
    QCOMPARE(PlaybackClock::sourceTime({a}, late, true), late);
  }
  void continuityReplay() {
    using namespace net::adsb;
    using namespace net::adsb::test;
    auto directory = qEnvironmentVariable("STARS_CONTINUITY_DIR");
    if (directory.isEmpty()) QSKIP("Optional offline continuity study");
    const auto at = QDateTime::fromString(
        qEnvironmentVariable("STARS_FUSION_TEST_AT"), Qt::ISODate);
    QVERIFY(at.isValid());
    QTemporaryDir tmp;
    Options opts;
    opts.offline = true;
    int limit = qEnvironmentVariableIntValue("STARS_CAP");
    if (!limit) limit = 256;
    QVERIFY(limit > 0 && limit <= 1024);
    opts.maxConsumers = std::max(512, limit);
    const bool pair = qEnvironmentVariableIsSet("STARS_CLOCK_PAIR");
    const bool assisted =
        !pair || qEnvironmentVariableIsSet("STARS_CONTINUITY_TRACES");
    if (assisted) PlaybackTrial::populate(opts, tmp, at.date());
    Service service(opts);
    auto policy = qEnvironmentVariable("STARS_POLICY");
    bool preload =
        policy == "ready" || policy == "combined" || policy == "prepared";
    const auto site = qEnvironmentVariable("STARS_SITE", "N90");
    net::TaisCache cache(site, {directory, {}});
    net::TaisCache recorded(site, {directory, {}});
    net::Traffic reference;
    const bool split = pair && policy == "split";
    PlaybackTrial::Motion motion;
    Fusion control;
    control.setMode(ReconstructionMode::Hz2);
    PlaybackTrial::recordedControl(control);
    control.setAssistance(pair && assisted, &service, this);
    if (pair)
      QVERIFY(split || policy == "production" || policy == "recorded" ||
              policy == "stars" || policy == "safa");
    if (!policy.isEmpty())
      net::PlaybackClock::seed(cache, at.toSecsSinceEpoch(), policy,
                               pair ? &recorded : nullptr,
                               split ? &motion.availability : nullptr);
    net::Traffic traffic;
    Fusion fusion;
    fusion.setMode(ReconstructionMode::Hz2);
    if (pair && policy != "production") PlaybackTrial::recordedControl(fusion);
    fusion.setAssistance(assisted, &service, this);
    auto& scheduler = PlaybackTrial::configure(
        fusion, limit, qEnvironmentVariable("STARS_RANK"),
        qEnvironmentVariableIntValue("STARS_LEAD"));
    QHash<QString, qint64> waits;
    int peakPending = 0;
    int recovered = 0;
    if (policy == "reuse" || policy == "prepared")
      PlaybackTrial::enableReuse(fusion);
    struct Last {
      qint64 generation, epoch;
      QPointF p;
      int holds;
    };
    QMap<QString, Last> previous;
    int samples = 0, holds = 0, clamps = 0, missing = 0;
    QMap<int, int> reasons;
    QElapsedTimer timer;
    auto begin = std::clock();
    // Two adjacent windows leave 300 s of warm-up and 180 s of
    // lookahead plus the maximum 30 s source-clock advance.
    for (int k = 0; k < (pair ? 180 : 600); ++k) {
      auto t = at.toMSecsSinceEpoch() + 500 * k;
      timer.start();
      auto cpu = std::clock();
      if (policy.isEmpty())
        cache.prepare(t / 1000, net::Traffic::ownershipLookbehindSeconds);
      if (policy.isEmpty()) {
        QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
      }
      for (int pass = 0; pass < (preload ? 8 : 3); ++pass) {
        if (pair) {
          auto changed = reference.advance(recorded, t, &control.recoveries());
          if (split) traffic.advance(recorded, t, &control.recoveries());
          control.update(recorded.snapshots(), reference.fusionCandidates(), t,
                         5, changed);
        }
        if (!split) {
          auto changed = traffic.advance(cache, t, &fusion.recoveries());
          fusion.update(cache.snapshots(), traffic.fusionCandidates(), t, 5,
                        changed);
        }
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
      }
      if (pair) {
        if (split && !k) {
          motion.prepare(control, fusion);
          QVERIFY(!motion.points.empty());
        }
        auto settle = [&] {
          control.update(recorded.snapshots(), reference.fusionCandidates(), t,
                         5, true);
          if (split)
            motion.sample(fusion, traffic.fusionCandidates(), t);
          else
            fusion.update(cache.snapshots(), traffic.fusionCandidates(), t, 5,
                          true);
          return service.statistics().jobs == 0 &&
                 PlaybackTrial::settled(control) &&
                 PlaybackTrial::settled(fusion);
        };
        QTRY_VERIFY_WITH_TIMEOUT(settle(), 60000);
      }
      if (!policy.isEmpty()) {
        std::cout << "tick " << k << " " << timer.nsecsElapsed() << " "
                  << double(std::clock() - cpu) / CLOCKS_PER_SEC << " "
                  << traffic.tracks().size() << "\n";
        if (k < 60 || k >= 540) continue;
        if (pair) {
          QVERIFY(reference.processedThrough(t) && traffic.processedThrough(t));
          // Compare actual visible generations and handoff states, including
          // plan-only updates. Repeated PENDING records are not new handoffs.
          int shared = 0, pending = 0, owner = 0, moved = 0;
          for (const auto& a : reference.tracks()) {
            const auto b = traffic.tracks().constFind(a.report.number);
            if (b == traffic.tracks().cend() || a.firstMrtMs != b->firstMrtMs)
              continue;
            ++shared;
            pending += a.pending != b->pending;
            owner += a.owner != b->owner;
            auto before = control.display(a.report.number);
            auto after = fusion.display(a.report.number);
            moved += (before ? before->position : a.report.location) !=
                     (after ? after->position : b->report.location);
          }
          std::cout << "state " << shared << " "
                    << reference.tracks().size() - shared << " "
                    << traffic.tracks().size() - shared << " " << pending << " "
                    << owner << " " << motion.advances << " " << moved << "\n";
          if (split || policy == "production") {
            QCOMPARE(shared, reference.tracks().size());
            QCOMPARE(shared, traffic.tracks().size());
            QCOMPARE(pending + owner, 0);
          }
        }
        int pending = 0;
        waits.removeIf(
            [&](auto it) { return !scheduler.state.contains(it.key()); });
        for (const auto& b : scheduler.bids) {
          auto& s = scheduler.state[b.key];
          auto c = fusion.context(s.number);
          if (!c) continue;
          if (c->trace == Surveillance::Trace::Pending) {
            ++pending;
            if (!waits.contains(b.key)) waits.insert(b.key, t);
          } else if (waits.contains(b.key)) {
            auto from = waits.take(b.key);
            if (c->trace == Surveillance::Trace::Available)
              std::cout << "delay " << t - from << "\n";
          }
          if (s.onset >= t && s.onset < t + 500 && s.receipt - s.onset <= 60000)
            std::cout << "onset "
                      << (c->trace == Surveillance::Trace::Available) << "\n";
        }
        peakPending = std::max(peakPending, pending);
      }
      for (auto& target : traffic.tracks()) {
        auto& r = target.report;
        if (!policy.isEmpty() && r.location) {
          auto c = fusion.context(r.number);
          auto view = fusion.display(r.number);
          auto p = view ? view->position : *r.location;
          if (c)
            std::cout << "row " << k << " " << r.number.toStdString() << " "
                      << target.firstMrtMs << " "
                      << (r.address.isEmpty() ? "-" : r.address.toStdString())
                      << " " << qRound64(p.x() * 1e7) << " "
                      << qRound64(p.y() * 1e7) << " " << int(c->method) << " "
                      << int(c->rejection) << " " << int(c->trace) << " "
                      << int(c->barrier) << " " << r.mrtMs << " "
                      << (r.speed > 60 && !r.pseudo && !r.frozen &&
                          !r.status.startsWith("coast") && r.altitude &&
                          *r.altitude >= 1000)
                      << " " << c->dropReceipt << " " << c->next << " "
                      << (c->trace == Surveillance::Trace::Unrequested
                              ? PlaybackTrial::reason(fusion, r.address)
                              : 0)
                      << "\n";
        }
        if (!r.location || r.frozen || r.pseudo ||
            r.status.startsWith("coast") || r.speed <= 60 || !r.altitude ||
            *r.altitude < 1000)
          continue;
        ++samples;
        auto recovery = fusion.recoveries().constFind(r.number);
        if (recovery != fusion.recoveries().cend() && recovery->matches(r) &&
            t >= recovery->firstMrt && t < recovery->nextMrt)
          ++recovered;
        auto d = fusion.display(r.number);
        auto p = d ? d->position : *r.location;
        auto& old = previous[r.number];
        if (old.generation != target.firstMrtMs || old.epoch != t - 500)
          old.holds = 0;
        else if (p == old.p) {
          ++old.holds;
          ++holds;
          if (!d)
            ++missing;
          else if (fusion.context(r.number)->method ==
                   Surveillance::Method::Clamp) {
            ++clamps;
            ++reasons[int(fusion.context(r.number)->rejection)];
          }
        } else if (old.holds) {
          net::smoothing::Frame frame(old.p, p);
          qInfo() << "resume" << old.holds * 500
                  << QLineF({}, frame.local(p)).length();
          old.holds = 0;
        }
        old = {target.firstMrtMs, t, p, old.holds};
      }
    }
    qInfo() << "clamp reasons" << reasons;
    qInfo() << "CPU" << double(std::clock() - begin) / CLOCKS_PER_SEC;
    auto stats = service.statistics();
    std::cout << "audit " << scheduler.peak << " " << scheduler.changes << " "
              << peakPending << " " << stats.diskHits << " " << stats.evictions
              << " " << stats.retainedBytes << " " << stats.traceBytes << " "
              << stats.decodeMs << " " << stats.peakJobs << " "
              << stats.peakDecodes << " " << recovered * 0.5 << " "
              << stats.parseNs << "\n";
    qInfo() << "samples holds clamps raw hits misses indexBytes" << samples
            << holds << clamps << missing << stats.diskHits << stats.diskMisses
            << stats.indexBytes;
    QCOMPARE(stats.requests, 0);
    if (assisted) QVERIFY(fusion.counts().accepted > 0);
  }
  void localAssistance() {
    const auto directory = qEnvironmentVariable("STARS_FUSION_TEST_DIR"),
               disk = qEnvironmentVariable("STARS_FUSION_ADSB_CACHE");
    if (directory.isEmpty() || disk.isEmpty())
      QSKIP("Optional offline N90 recording and matched trace cache");
    const auto start =
        QDateTime::fromString(qEnvironmentVariable("STARS_FUSION_TEST_AT"),
                              Qt::ISODate)
            .toMSecsSinceEpoch();
    const auto seconds =
        qEnvironmentVariableIntValue("STARS_FUSION_TEST_SECONDS");
    QVERIFY(start > 0 && seconds > 0);
    net::adsb::Options opts;
    opts.offline = true;
    opts.disk.root = disk;
    net::adsb::Service service(opts);
    for (auto mode : {ReconstructionMode::Hz1, ReconstructionMode::Hz2}) {
      net::TaisCache cache("N90", {directory, {}});
      net::Traffic traffic;
      Fusion enhanced, baseline;
      enhanced.setAssistance(true, &service, this);
      enhanced.setMode(mode);
      baseline.setMode(mode);
      qint64 active = 0, eligible = 0, influenced = 0;
      struct Motion {
        qint64 generation, epoch;
        QPointF baseline, enhanced;
      };
      QMap<QString, Motion> previous;
      int sharedHolds = 0, enhancementHolds = 0, rawHolds = 0;
      std::vector<double> corrections;
      for (int elapsed = 0; elapsed < seconds * 1000;
           elapsed += mode == ReconstructionMode::Hz1 ? 1000 : 500) {
        auto epoch = start + elapsed;
        cache.prepare(epoch / 1000, net::Traffic::ownershipLookbehindSeconds);
        QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
        bool changed = traffic.advance(cache, epoch);
        QThreadPool::globalInstance()->waitForDone();
        changed |= traffic.advance(cache, epoch);
        auto windows = cache.snapshots();
        baseline.update(windows, traffic.tracks(), epoch, 5, changed);
        enhanced.update(windows, traffic.tracks(), epoch, 5, changed);
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        baseline.update(windows, traffic.tracks(), epoch, 5, false);
        enhanced.update(windows, traffic.tracks(), epoch, 5, false);
        active += traffic.tracks().size();
        eligible += enhanced.counts().current;
        for (const auto& target : traffic.tracks()) {
          auto a = baseline.display(target.report.number),
               b = enhanced.display(target.report.number);
          const auto& r = target.report;
          if (r.location && r.speed > 60 && !r.frozen &&
              !r.status.startsWith("coast")) {
            Motion now{target.firstMrtMs, epoch, a ? a->position : *r.location,
                       b ? b->position : *r.location};
            const auto last = previous.constFind(r.number);
            if (last != previous.cend() && last->generation == now.generation &&
                epoch - last->epoch ==
                    (mode == ReconstructionMode::Hz1 ? 1000 : 500) &&
                now.enhanced == last->enhanced) {
              if (now.baseline == last->baseline) {
                ++sharedHolds;
                if (now.baseline == *r.location) ++rawHolds;
              } else {
                ++enhancementHolds;
              }
            }
            previous.insert(r.number, now);
          }
          if (!a || !b) continue;
          auto d = b->position - a->position;
          double m = std::hypot(d.x() * std::cos(a->position.y() *
                                                 std::numbers::pi / 180),
                                d.y()) *
                     60 * 1852;
          if (m > .001) {
            ++influenced;
            corrections.push_back(m);
          }
        }
      }
      qInfo() << "mode/shared stationary steps/at raw report/enhancement-only "
                 "stationary steps"
              << int(mode) << sharedHolds << rawHolds << enhancementHolds;
      QVERIFY(influenced > 0);
      std::ranges::sort(corrections);
      qInfo() << "mode/active track epochs/assisted current samples/changed "
                 "over 1mm/median and p95 correction metres"
              << int(mode) << active << eligible << influenced
              << corrections[corrections.size() / 2]
              << corrections[corrections.size() * 95 / 100];
      QCOMPARE(service.statistics().requests, 0);
    }
  }
  void snapshotReplacementAndSeek() {
    auto original = window({measured(0), measured(4), measured(14)});
    auto revised =
        window({measured(0), measured(4), measured(14, 8, "<new>true</new>")});
    const QMap<QString, net::RadarTrack> raw{{"7", track(4)}};
    Fusion f;
    f.setMode(ReconstructionMode::Hz2);
    f.update(original, raw, base + 12000, 3, true);
    f.reset();
    QTRY_VERIFY(
        (f.update(revised, raw, base + 12000, 3, false), f.display("7")));
    QCOMPARE(f.display("7")->position, *raw["7"].report.location);
    QTRY_VERIFY(
        (f.update(original, raw, base + 12000, 3, false),
         f.display("7") &&
             QLineF(f.display("7")->position, point(12)).length() < 1e-10));
    f.update({}, {}, base + 10000000, 3, true);
    QVERIFY(!f.display("7"));
    f.reset();
    QTRY_VERIFY(
        (f.update(original, raw, base + 12000, 3, false), f.display("7")));
    QVERIFY(QLineF(f.display("7")->position, point(12)).length() < 1e-10);
    Fusion other;
    other.setMode(ReconstructionMode::Hz1);
    other.update(original, {}, base, 3, true);
    QVERIFY(!other.display("7"));  // Destruction is safe while indexing.
  }
};
QTEST_GUILESS_MAIN(FusionTest)
#include "fusion.moc"
