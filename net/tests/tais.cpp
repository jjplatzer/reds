#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include "net/archive.h"
#include "net/track.h"
#include "window.h"

using stars::net::test::part;

using namespace stars::net;
namespace {
const auto midnight = QDateTime::fromString("2026-11-21T00:00:00Z", Qt::ISODate)
                          .toSecsSinceEpoch();
constexpr qint64 billion = 1000000000;
QByteArray row(QString stamp, int sequence, QString writer = "a",
               bool binary = false) {
  return QJsonDocument(
             QJsonObject{{"version", 1},
                         {"facility", "N90"},
                         {"receivedAt", stamp},
                         {"sequence", sequence},
                         {"writer", writer},
                         {"queue", "Q"},
                         {"root", "Track"},
                         {"messageId", "ID:test"},
                         {"redelivered", sequence == 2},
                         {"jmsTimestamp", 1700000123456LL},
                         {"encoding", binary ? "base64" : "text"},
                         {"body", binary ? "AP8K" : "<Track>\n</Track>"}})
             .toJson(QJsonDocument::Compact) +
         '\n';
}

}  // namespace
class TaisTest : public QObject {
  Q_OBJECT
 private slots:
  void recordTiming() {
    const auto reports = parseTrackReports(R"(
      <TATrackAndFlightPlan><src>N90</src>
        <record><recSeqNum>65535</recSeqNum><recSrc>A</recSrc>
          <recType>210</recType><recSTARSSrcID>0</recSTARSSrcID>
          <recSTARSTimestamp>11099610</recSTARSTimestamp>
          <recSTARSTimeSync>true</recSTARSTimeSync>
          <recSAFAReceiptTime>2026-12-16T03:04:59.623Z</recSAFAReceiptTime>
          <recSAFATimeSync>1</recSAFATimeSync>
          <track><trackNum>7</trackNum><mrtTime>2026-12-16T03:04:58.971Z</mrtTime></track>
        </record>
        <record><recSeqNum>0</recSeqNum><recSrc>B</recSrc><recType>200</recType>
          <recSTARSTimestamp>0</recSTARSTimestamp>
          <recSTARSTimeSync>0</recSTARSTimeSync><recSAFATimeSync>unknown</recSAFATimeSync>
          <flightPlan><sfpn>8</sfpn></flightPlan>
        </record>
        <record><track><trackNum>9</trackNum></track></record>
        <record><recSeqNum>bad</recSeqNum><recSTARSTimestamp>86400000</recSTARSTimestamp>
          <recSAFATimeSync>false</recSAFATimeSync><recSTARSTimeSync>bad</recSTARSTimeSync>
          <track><trackNum>10</trackNum></track>
        </record>
      </TATrackAndFlightPlan>)",
                                           "N90");
    QCOMPARE(reports.size(), 4);
    const auto& first = reports[0];
    QCOMPARE(first.timing.sequence, std::optional<int>(65535));
    QCOMPARE(first.timing.starsSourceId, "0");
    QCOMPARE(first.timing.source, "A");
    QCOMPARE(first.timing.recordType, 210);
    QCOMPARE(first.timing.starsTimeOfDay, std::optional<int>(11099610));
    QCOMPARE(first.sourceMs - first.mrtMs, 652);
    QCOMPARE(first.safaDelayMs(StarsTimeUnit::Milliseconds),
             std::optional<int>(13));
    QVERIFY(!first.safaDelayMs(StarsTimeUnit::Hundredths));
    const auto& next = reports[1].timing;
    QCOMPARE(next.sequence, std::optional<int>(0));
    QCOMPARE(next.source, "B");
    QCOMPARE(next.recordType, 200);
    QVERIFY(next.starsSourceId.isEmpty());
    QCOMPARE(next.starsTimeOfDay, std::optional<int>(0));
    QCOMPARE(next.starsSync, ClockSync::Unsynchronized);
    QCOMPARE(next.safaSync, ClockSync::Unknown);
    const auto& missing = reports[2].timing;
    QVERIFY(!missing.sequence && !missing.starsTimeOfDay);
    QCOMPARE(missing.safaSync, ClockSync::Missing);
    QCOMPARE(missing.starsSync, ClockSync::Missing);
    const auto& invalid = reports[3].timing;
    QVERIFY(!invalid.sequence && !invalid.starsTimeOfDay);
    QCOMPARE(invalid.safaSync, ClockSync::Unsynchronized);
    QCOMPARE(invalid.starsSync, ClockSync::Unknown);
  }

  void clockRollover() {
    TrackReport report;
    report.timing.starsSync = report.timing.safaSync = ClockSync::Synchronized;
    report.timing.starsTimeOfDay = 8639999;
    QVERIFY(!report.safaDelayMs(StarsTimeUnit::Hundredths));
    report.sourceMs = midnight * 1000 + 15;
    QCOMPARE(report.safaDelayMs(StarsTimeUnit::Hundredths),
             std::optional<int>(25));
    report.timing.starsTimeOfDay = 86399990;
    QCOMPARE(report.safaDelayMs(StarsTimeUnit::Milliseconds),
             std::optional<int>(25));
    report.sourceMs = midnight * 1000 - 5;
    report.timing.starsTimeOfDay = 0;
    QCOMPARE(report.safaDelayMs(StarsTimeUnit::Milliseconds),
             std::optional<int>(-5));
    report.timing.safaSync = ClockSync::Unknown;
    QVERIFY(!report.safaDelayMs(StarsTimeUnit::Milliseconds));
    report.timing.safaSync = ClockSync::Synchronized;
    report.timing.starsSync = ClockSync::Unsynchronized;
    QVERIFY(!report.safaDelayMs(StarsTimeUnit::Milliseconds));
  }

  void flightPlanIdentifiersAndTimes() {
    const auto decode = [](QString id, QString time) {
      const auto body =
          QStringLiteral(
              "<TATrackAndFlightPlan><src>N90</src><record><flightPlan>"
              "<ECID>%1</ECID><ptdTime>%2</ptdTime>"
              "</flightPlan></record></TATrackAndFlightPlan>")
              .arg(id, time);
      return *parseTrackReports(body.toUtf8(), "N90").first().plan;
    };
    QCOMPARE(decode("00P", "0000").ecid, "00P");
    QCOMPARE(decode("004", "0000").ptdTime, "0000");
    QCOMPARE(decode("FFF", "2359").ptdTime, "2359");
    QCOMPARE(decode("1AB", "2400").ecid, "1AB");
    for (const auto& id : QStringList{"FFF", "XYZ", "12", "1-2", "1234", ""})
      QVERIFY(decode(id, "1234").ecid.isEmpty());
    for (const auto& time :
         QStringList{"", "930", "2400", "1260", "10:00", "12AB"})
      QVERIFY(decode("123", time).ptdTime.isEmpty());
  }

  void flightRules() {
    const auto decode = [](QString rule, QString raw) {
      const auto body =
          QString(
              "<TATrackAndFlightPlan><src>N90</src><record><flightPlan>"
              "<flightRules>%1</flightRules><rawFlightRules>%2</rawFlightRules>"
              "</flightPlan></record></TATrackAndFlightPlan>")
              .arg(rule, raw);
      return *parseTrackReports(body.toUtf8(), "N90").first().plan;
    };
    for (const auto& rule : QStringList{"P", "VFR_ON_TOP", "VFR-on-top"}) {
      const auto plan = decode(rule, "");
      QVERIFY(plan.ifr && !plan.vfr);
      QCOMPARE(plan.flightRules, "VFR ON TOP");
      QCOMPARE(plan.rules, "P");
    }
    const auto enroute = decode("E", "E");
    QVERIFY(enroute.ifr && !enroute.vfr);
    QCOMPARE(enroute.rules, "E");
    QCOMPARE(decode("E", "").rules, "E");
    const auto adapted = decode("IFR", "C");
    QVERIFY(adapted.ifr && !adapted.vfr);
    QCOMPARE(adapted.rules, "C");
    QCOMPARE(decode("IFR", " ").rules, " ");
    const auto visual = decode("V", "V");
    QVERIFY(visual.vfr && !visual.ifr);
    QVERIFY(decode("", "P").ifr);
  }

  void pseudoFlag() {
    const auto reports = parseTrackReports(
        "<TATrackAndFlightPlan><src>N90</src>"
        "<record><track><trackNum>0</trackNum><pseudo>0</pseudo></track></"
        "record>"
        "<record><track><trackNum>7</trackNum><pseudo>1</pseudo></track>"
        "<flightPlan><sfpn>8</sfpn></flightPlan></record>"
        "</TATrackAndFlightPlan>",
        "N90");
    QCOMPARE(reports.size(), 2);
    QCOMPARE(reports[0].number, "0");
    QVERIFY(!reports[0].pseudo);
    QVERIFY(reports[1].pseudo && reports[1].number.isEmpty());
    QCOMPARE(reports[1].plan->sfpn, "8");
  }

  void itwsArchive() {
    QTemporaryDir dir;
    QFile file(QFINDTESTDATA("../../server/itws/testdata/product.jsonl"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto line = file.readAll();
    const auto start =
        QDateTime::fromString("2026-11-26T16:10:00Z", Qt::ISODate)
            .toSecsSinceEpoch();
    const std::atomic_bool cancelled{false};
    for (const QString& site : {QStringLiteral("SDF"), QStringLiteral("N90")}) {
      part(dir, start, 1, line, false, "itws/v1/" + site);
      const auto window =
          loadWindow({dir.path(), {}, true}, site, start, {}, cancelled);
      QCOMPARE(window->events.size(), 1);
      const auto& event = window->events.front();
      QCOMPARE(event.facility, site);
      QCOMPARE(event.sequence, 1);
      QCOMPARE(event.receivedNs, (start + 299) * billion);
      QCOMPARE(
          event.body,
          QJsonDocument::fromJson(line).object()["body"].toString().toUtf8());
    }
  }

  void independentPlans() {
    const auto stamp = [](int seconds) {
      return QDateTime::fromSecsSinceEpoch(midnight + seconds, QTimeZone::utc())
          .toString("yyyy-MM-ddTHH:mm:ss'Z'");
    };
    QByteArray records;
    const auto packet = [&](int receipt, int source, QString acid,
                            QString track, QString flags = {},
                            QString enhanced = {}) {
      const auto plan = QString(
                            "<flightPlan><sfpn>50</sfpn><acid>%1</"
                            "acid><cps>2A</cps>%2</flightPlan>")
                            .arg(acid, flags);
      const auto radar =
          track.isEmpty()
              ? QString{}
              : QString(
                    "<track><trackNum>%1</trackNum><lat>40</lat><lon>-74</lon>"
                    "<status>active</status><mrtTime>%2</mrtTime></track>")
                    .arg(track, stamp(receipt));
      const auto body =
          "<TATrackAndFlightPlan><src>N90</src><record><recSAFAReceiptTime>" +
          stamp(source) + "</recSAFAReceiptTime><recSeqNum>" +
          QString::number(100 + receipt) + "</recSeqNum>" + plan + radar +
          enhanced + "</record></TATrackAndFlightPlan>";
      records += QJsonDocument(QJsonObject{{"facility", "N90"},
                                           {"version", 1},
                                           {"writer", "test"},
                                           {"sequence", receipt},
                                           {"receivedAt", stamp(receipt)},
                                           {"queue", "N90"},
                                           {"root", "TATrackAndFlightPlan"},
                                           {"encoding", "text"},
                                           {"body", body}})
                     .toJson(QJsonDocument::Compact) +
                 '\n';
    };
    packet(0, 0, "FIRST", {});
    packet(2, 2, "FIRST", "1");
    packet(3, 3, "SECOND", "2");  // The same SFPN acquires a different track.
    packet(4, 2, "LATE", {}, "<delete>true</delete>");
    packet(5, 5, "SECOND", {}, "<delete>true</delete>");
    packet(6, 4, "LATE",
           {});  // A late receipt cannot resurrect a deleted plan.
    packet(7, 7, "REUSED", {}, "<suspended>true</suspended>");
    const QString extra =
        "<enhancedData s='%1'><departureAirport>KJFK</departureAirport>"
        "<destinationAirport>KMIA</destinationAirport><sfdpsGufi>flight</"
        "sfdpsGufi>"
        "</enhancedData>";
    packet(8, 8, "REUSED", "0", {}, extra.arg("false"));
    packet(9, 9, "REUSED", {}, "<airport>MIA</airport>", extra.arg("true"));
    packet(10, 10, "REUSED", {}, {}, extra.arg("0"));
    packet(11, 11, "REUSED", {}, {}, extra.arg("1"));
    packet(12, 12, "REUSED", {}, {},
           "<enhancedData><eramGufi>other</eramGufi></enhancedData>");
    packet(13, 13, "REUSED", {});
    QTemporaryDir dir;
    part(dir, midnight, 1, records);
    TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(midnight, Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    Traffic scope;
    auto advance = [&](int offset) {
      auto ms = (midnight + offset) * 1000;
      // advance reports true for a completed I/O batch, including stale-plan
      // deliveries.
      bool complete = false;
      QTRY_VERIFY((complete = complete || scope.advance(cache, ms)));
    };
    advance(0);
    QCOMPARE(scope.flightPlans().size(), 1);
    QVERIFY(scope.flightPlans().first().pending);
    advance(2);
    QCOMPARE(scope.flightPlans().first().track, "1");
    QVERIFY(!scope.flightPlans().first().pending);
    advance(3);
    QVERIFY(!scope.tracks()["1"].report.plan);
    QCOMPARE(scope.tracks()["2"].report.plan->acid, "SECOND");
    advance(4);
    QCOMPARE(scope.tracks()["2"].report.plan->acid, "SECOND");
    QCOMPARE(scope.flightPlans().first().timing.sequence,
             std::optional<int>(103));
    advance(5);
    QVERIFY(scope.flightPlans().isEmpty());
    QVERIFY(!scope.tracks()["2"].report.plan);
    advance(6);
    QVERIFY(scope.flightPlans().isEmpty());
    advance(7);
    QCOMPARE(scope.flightPlans().first().plan.acid, "REUSED");
    QVERIFY(scope.flightPlans().first().plan.suspended);
    QCOMPARE(scope.flightPlans().first().firstSeen, (midnight + 7) * 1000);
    advance(8);
    QCOMPARE(scope.flightPlans().first().track, "0");
    QCOMPARE(scope.tracks()["0"].report.plan->origin, "KJFK");
    QCOMPARE(scope.tracks()["0"].report.plan->destination, "KMIA");
    advance(9);
    // A plan-only update has its own sequence. It must not retime the radar
    // hit.
    QCOMPARE(scope.flightPlans().first().timing.sequence,
             std::optional<int>(109));
    QCOMPARE(scope.tracks()["0"].report.timing.sequence,
             std::optional<int>(108));
    const auto cleared = scope.tracks()["0"].report.plan;
    QVERIFY(cleared && cleared->origin.isEmpty() &&
            cleared->destination.isEmpty() && cleared->gufi.isEmpty());
    QCOMPARE(cleared->airport, "MIA");
    advance(10);
    QCOMPARE(scope.flightPlans().first().plan.gufi, "flight");
    advance(11);
    QVERIFY(scope.flightPlans().first().plan.gufi.isEmpty());
    advance(12);
    QCOMPARE(scope.flightPlans().first().plan.gufi, "other");
    advance(13);
    QVERIFY(scope.flightPlans().first().plan.gufi.isEmpty());
  }

  void trackPlayback() {
    const auto packet = [](int sec, int mrt, QString lon, QString status,
                           bool plan) {
      const auto stamp = [](qint64 offset) {
        return QDateTime::fromSecsSinceEpoch(midnight + offset,
                                             QTimeZone::utc())
            .toString("yyyy-MM-ddTHH:mm:ssZ");
      };
      auto xml =
          QString(
              "<TATrackAndFlightPlan xmlns='urn:test'><src>N90</src><record>"
              "<track><trackNum>42</trackNum><mrtTime>%1</mrtTime><lon>%2</"
              "lon><lat>40</lat>"
              "<vx>120</vx><vy>160</vy><status>%3</status></track>%4</record></"
              "TATrackAndFlightPlan>")
              .arg(stamp(mrt), lon, status,
                   plan
                       ? "<flightPlan><sfpn>17</sfpn><cps>2A</cps></flightPlan>"
                       : "");
      auto envelope =
          QJsonDocument::fromJson(row(stamp(sec), sec + 10)).object();
      envelope["root"] = "TATrackAndFlightPlan";
      envelope["body"] = xml;
      return QJsonDocument(envelope).toJson(QJsonDocument::Compact) + '\n';
    };
    QTemporaryDir dir;
    part(dir, midnight - 300, 1, packet(-3, -4, "-74", "active", true));
    part(dir, midnight, 1,
         packet(1, 1, "-73.9", "active", true) +
             packet(2, -3, "-74", "drop", false) +
             packet(3, 1, "-73.9", "active", true) +
             packet(6, 6, "-73.8", "active", false) +
             packet(8, 8, "-73.8", "drop", false));
    TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(midnight, Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    QVERIFY(cache.availableAt(midnight));
    QVERIFY(!cache.availableAt(midnight + 600));
    Traffic scope;
    const auto tick = [&](int sec) {
      return scope.advance(cache, (midnight + sec) * 1000);
    };
    QTRY_VERIFY((tick(0), scope.initialized()));
    QCOMPARE(scope.tracks().size(), 1);
    QCOMPARE(scope.tracks()["42"].report.speed, 200.);
    QCOMPARE(scope.tracks()["42"].owner, "2A");
    QVERIFY(scope.tracks()["42"].history.isEmpty());
    QTRY_VERIFY(
        (tick(3), scope.tracks()["42"].report.location == QPointF(-73.9, 40)));
    QCOMPARE(scope.tracks()["42"].history.size(), 1);
    QTRY_VERIFY((tick(6), !scope.tracks()["42"].report.plan));
    QCOMPARE(scope.tracks()["42"].history.size(), 2);
    QTRY_VERIFY((tick(8), scope.tracks().isEmpty()));
    QVERIFY(scope.receiving((midnight + 8) * 1000));
    tick(38);
    QVERIFY(!scope.receiving((midnight + 38) * 1000));
    QTRY_VERIFY((tick(1), scope.tracks().size() == 1));
    QVERIFY(scope.receiving((midnight + 1) * 1000));
    QVERIFY(!scope.receiving(midnight * 1000));
    QCOMPARE(scope.tracks()["42"].report.location, QPointF(-73.9, 40));
    QVERIFY(scope.tracks()["42"].history.isEmpty());
  }

  void playback() {
    QTemporaryDir dir;
    auto t = "2026-11-21T00:00:00.000000123Z";
    part(dir, midnight - 300, 1, row("2026-11-20T23:59:59.999999999Z", 7));
    part(dir, midnight, 1, row(t, 2) + row("2026-11-21T00:03:00Z", 4));
    part(dir, midnight, 2, row(t, 1, "b") + row(t, 1, "a", true));
    TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(midnight - 60);
    QVERIFY(!cache.ready());
    QTRY_VERIFY(cache.ready());  // Both windows resolved, even without another
                                 // prepare().
    auto result =
        cache.between(midnight * billion - 1, midnight * billion + 124);
    QVERIFY(result);
    QCOMPARE(result->size(), 4);
    QCOMPARE(result->at(0).receivedNs, midnight * billion - 1);
    QCOMPARE(result->at(1).sequence, 1);
    QCOMPARE(result->at(1).body, QByteArray::fromHex("00ff0a"));
    QCOMPARE(result->at(2).body, "<Track>\n</Track>");
    QVERIFY(result->at(2).redelivered);
    QCOMPARE(result->at(2).jmsTimestamp, 1700000123456LL);
    QCOMPARE(result->at(3).writer, "b");
    auto before = cache.between(midnight * billion, midnight * billion + 123);
    QVERIFY(before && before->isEmpty());
    // Crossing into a new window replenishes the three-minute lookahead.
    cache.prepare(midnight + 121);
    QTRY_VERIFY(cache.ready());
    QVERIFY(!cache.between((midnight - 1) * billion, midnight * billion));
    auto empty =
        cache.between((midnight + 300) * billion, (midnight + 301) * billion);
    QVERIFY(empty && empty->isEmpty());
    cache.prepare(midnight - 60);
    QTRY_VERIFY(cache.ready());
    QVERIFY(cache.between(midnight * billion - 1, midnight * billion));
  }
  void staleAndInvalid() {
    QTemporaryDir dir;
    part(dir, midnight, 1, row("2026-11-21T00:02:00Z", 1));
    part(dir, midnight, 2, row("2026-11-21T00:02:01Z", 2), true);
    TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(midnight);
    cache.prepare(midnight + 3600);
    QTRY_VERIFY(cache.ready());
    QVERIFY(cache.error().isEmpty());
    QVERIFY(!cache.between(midnight * billion, (midnight + 1) * billion));
    cache.prepare(midnight);
    QTRY_VERIFY(!cache.error().isEmpty());
    QVERIFY(!cache.ready());
    QVERIFY(!cache.between(midnight * billion, (midnight + 300) * billion));
    part(dir, midnight, 2, row("2026-11-21T00:02:01Z", 2));
    QTRY_VERIFY_WITH_TIMEOUT((cache.prepare(midnight), cache.ready()), 8000);
    QVERIFY(cache.error().isEmpty());
  }
  void streamingBody() {
    QTemporaryDir dir;
    QByteArray body(300000, 'x');
    auto line = row("2026-11-21T00:02:00.999999888Z", 1);
    line.replace("<Track>", body);
    part(dir, midnight, 1, line + row("2026-11-21T00:02:01Z", 2));
    std::atomic_bool cancelled = false;
    const auto loaded =
        loadWindow({dir.path(), {}}, "N90", midnight, {}, cancelled);
    QCOMPARE(loaded->events.size(), 2);
    QCOMPARE(loaded->events[0].receivedNs,
             (midnight + 120) * billion + 999999888);
    QCOMPARE(loaded->events[0].body, body + "\n</Track>");
  }
  void latePart() {
    QTemporaryDir dir;
    std::atomic_bool cancelled = false;
    ArchiveSource source{dir.path(), {}};
    auto empty = loadWindow(source, "N90", midnight, {}, cancelled);
    QVERIFY(empty->events.isEmpty());
    part(dir, midnight, 1, row("2026-11-21T00:03:00Z", 1));
    auto first = loadWindow(source, "N90", midnight, empty, cancelled);
    part(dir, midnight, 2, row("2026-11-21T00:01:00Z", 2));
    auto both = loadWindow(source, "N90", midnight, first, cancelled);
    QCOMPARE(both->events.size(), 2);
    QCOMPARE(both->events[0].sequence, 2);
    QCOMPARE(first->events.size(), 1);
    QCOMPARE(loadWindow(source, "N90", midnight, both, cancelled), both);
  }
};
QTEST_GUILESS_MAIN(TaisTest)
#include "tais.moc"
