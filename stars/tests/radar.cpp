#include <ctime>
#include <numeric>
#ifdef __APPLE__
#include <mach/mach.h>
#include <malloc/malloc.h>
#endif
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtEndian>
#include <QtTest>
#include <bit>
#include <cmath>
#include <numbers>

#include "../aviation/cifp.h"
#include "../aviation/finals.h"
#include "../aviation/navigation.h"
#include "../aviation/procedures.h"
#include "../radar/magnetic.h"
#include "../util/resources.h"
#include "config.h"
#include "datablock.h"
#include "dcb.h"
#include "font.h"
#include "msaw.h"
#include "net/tais.h"
#include "net/tests/window.h"
#include "playbacktrial.h"
#include "stars.h"

using namespace stars;
using stars::util::readCompressedResource;
namespace {
QJsonObject document(const char* text) {
  return QJsonDocument::fromJson(text).object();
}
QJsonObject configuration() {
  return document(R"({"version":1,"facility":"TEST","starsConfiguration":{
      "areas":[{"id":"area","visibilityCenter":{"lon":-74,"lat":40},"surveillanceRange":50}],
      "mapGroups":[{"tcps":["2A"],"mapIds":[1,2,null,null,null,null,2]}]},
      "positions":[{"position":{"id":"position","starsConfiguration":{"areaId":"area","colorSet":"Tcw"}}}],
      "videoMaps":[{"id":"one","starsId":1,"name":"First map","shortName":"FIRST"},
                   {"id":"two","starsId":2,"name":"Second map","shortName":"SECOND","starsBrightnessCategory":"B"}]})");
}
QJsonObject bundle() {
  return document(R"({"version":1,"tracon":"TEST","videoMaps":[
      {"id":"one","starsId":1,"geojson":{"type":"FeatureCollection","features":[
       {"geometry":{"type":"LineString","coordinates":[[-74,40],[-73.9,40.1]]}}]}},
      {"id":"two","starsId":2,"geojson":{"type":"FeatureCollection","features":[
       {"geometry":{"type":"MultiLineString","coordinates":[[[-74,40],[-74.1,40.2]],[[-74,40],[-73.8,40.3]]]}}]}}
    ]})");
}
bool click(Dcb& dcb, const QString& label) {
  auto buttons = dcb.layout(1600);
  for (auto it = buttons.rbegin(); it != buttons.rend(); ++it)
    if (it->text == label && !it->disabled) {
      dcb.motion(it->rect.center());
      dcb.press(1600);
      dcb.release();
      return true;
    }
  return false;
}
bool selected(Dcb& dcb, const QString& label) {
  auto buttons = dcb.layout(1600);
  for (auto it = buttons.rbegin(); it != buttons.rend(); ++it)
    if (it->text == label && !it->disabled) return it->selected;
  return false;
}
void close(QPointF a, QPointF b, double epsilon = 1e-8) {
  QVERIFY2(QLineF(a, b).length() < epsilon,
           qPrintable(QString("%1,%2 != %3,%4")
                          .arg(a.x(), 0, 'g', 15)
                          .arg(a.y(), 0, 'g', 15)
                          .arg(b.x(), 0, 'g', 15)
                          .arg(b.y(), 0, 'g', 15)));
}
}  // namespace
class RadarTest : public QObject {
  Q_OBJECT
 private slots:
  void terminalProcedures() {
    using aviation::ProcedureBranch;
    const auto& db = aviation::procedures();
    QVERIFY(db.at(u"????").isEmpty());
    const auto iah = db.at(u" kiah ");
    const auto find = [&](QStringView procedure,
                          QStringView transition) -> const ProcedureBranch& {
      for (const auto& branch : iah)
        if (branch.procedure == procedure && branch.transition == transition)
          return branch;
      throw std::runtime_error("Missing KIAH procedure");
    };
    const auto& south = find(u"I08R", u"WDLNS");
    const auto& west = find(u"I08R", u"LASSY");
    const auto& common = find(u"I08R", u"");
    QVERIFY(south.connectsTo(common));
    QVERIFY(west.connectsTo(common));
    QVERIFY(!south.connectsTo(west));
    QStringList names;
    for (const auto& leg : south.legs) names.append(leg.fix);
    QCOMPARE(names, (QStringList{"WDLNS", "POLLN", "DPLOY", "JELLI", "REIGN",
                                 "EELPO"}));
    QCOMPARE(south.legs.first().role(), aviation::ProcedureLeg::Role::Initial);
    QCOMPARE(south.legs.at(3).altitudeCode, '+');
    QCOMPARE(south.legs.at(3).altitudeFeet.value(), 5000);
    QCOMPARE(common.legs.first().role(),
             aviation::ProcedureLeg::Role::Intermediate);
    QCOMPARE(common.legs.at(1).fix, QString("MATON"));
    QCOMPARE(common.legs.at(1).role(), aviation::ProcedureLeg::Role::Final);
    QCOMPARE(common.legs.at(2).fix, QString("RW08R"));
    QVERIFY(common.legs.at(2).point);
    QVERIFY(!common.legs.at(2).missed);
    QVERIFY(common.legs.at(3).missed);
    QVERIFY(!common.legs.at(3).point);
    QVERIFY(common.legs.last().missed);
    // Eastbound between the two entries, WDLNS lies right and LASSY left.
    const QPointF position{-96.1, 29.94};
    QVERIFY(south.legs.first().offset(position, 90).value().rightNm > 0);
    QVERIFY(west.legs.first().offset(position, 90).value().rightNm < 0);
    QVERIFY(south.legs.first().offset(position, 270).value().alongNm < 0);
    const auto& star = find(u"HTOWN3", u"ALL");
    QVERIFY(find(u"HTOWN3", u"CRP").connectsTo(star));
    QCOMPARE(star.legs.first().altitudeCode, 'B');
    QCOMPARE(star.legs.first().secondAltitudeFeet.value(), 13000);
    QCOMPARE(star.legs.at(1).fix, QString("HTOWN"));
    QCOMPARE(star.legs.at(1).speedKnots.value(), 240);
    QVERIFY(star.connectsTo(south));
    QVERIFY(!star.connectsTo(west));
    QCOMPARE(star.legs.last().point.value(), south.legs.first().point.value());
  }

  void procedureResource() {
    const auto data =
        readCompressedResource(":/resources/cfp/procedures.zst", 16 << 20);
    using aviation::ProcedureDatabase;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             ProcedureDatabase{data.first(15)});
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             ProcedureDatabase{data.chopped(1)});
    auto bad = data;
    qToBigEndian(quint32(1), bad.data() + 20);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, ProcedureDatabase{bad});
    const auto count = qFromBigEndian<quint32>(data.constData() + 8);
    bool arc = false, shortName = false;
    for (quint32 i = 0; i < count; ++i) {
      const auto site = QString::fromLatin1(data.constData() + 16 + i * 8, 4)
                            .section(QChar::Null, 0, 0);
      const auto branches = aviation::procedures().at(site);
      QVERIFY(!branches.isEmpty());
      shortName |= site.size() < 4;
      for (const auto& branch : branches)
        for (const auto& leg : branch.legs)
          if (leg.path == "RF" && leg.arcCenter && leg.radiusNm > 0) arc = true;
    }
    QVERIFY(arc && shortName);
  }

  void physicalKeyboard() {
    STARSPane a(configuration(), "position", "2A"),
        b(configuration(), "position", "2A");
    const auto type = [&](QString sequence) {
      for (const auto& id : sequence.split(' '))
        QVERIFY2(a.keyboardKey(id), qPrintable(id));
    };
    type("ASTERISK T A NUM_1 DOT SPACE B BACK_SPACE DELTA");
    QVERIFY(a.preview().contains("*TA1.\n" + QString(QChar(0x80))));
    QVERIFY(!a.keyboardKey("BLANK_1_3"));
    QVERIFY(!a.keyboardKey("Ctrl+F9"));
    type("CLEAR MULTI_FUNC L");
    QVERIFY(a.preview().contains("FL"));
    type("CLEAR RANGE NUM_6 NUM_5 ENTER");
    QCOMPARE(a.range(), 65.);
    type("RANGE NUM_5 ENTER");
    QCOMPARE(a.range(), 65.);
    QCOMPARE(a.preview().trimmed(), "FORMAT");
    type("WX NUM_2 I ENTER");
    QVERIFY(!a.preferences().displayWeatherLevel[1]);
    type("WX A ENTER");
    QVERIFY(a.preferences().displayWeatherLevel[1]);
    type("WX A ENTER");
    QVERIFY(!a.preferences().displayWeatherLevel[1]);
    type("LDR SPACE ENTER NUM_4 ENTER");
    QCOMPARE(a.preferences().leaderLength, 4);
    for (int i = 0; i < 8; ++i) {
      type(QString("LDR NUM_%1 ENTER").arg(QStringLiteral("23698741")[i]));
      QCOMPARE(a.preferences().leaderDirection, i);
    }
    type("RNG_RING NUM_1 NUM_0 ENTER");
    QCOMPARE(a.preferences().ringSpacing, 10);
    type("LDR");
    auto direction = a.preferences().leaderDirection;
    a.wheel({800, 500}, 1, false, {1600, 1000});
    QVERIFY(direction != a.preferences().leaderDirection);
    type("CLEAR CA");
    QCOMPARE(a.preview().trimmed(), "CA");
    QVERIFY(b.preview().isEmpty());
    QCOMPARE(b.preferences().leaderLength, 1);
    QVERIFY(b.preferences().displayWeatherLevel[1]);
  }
  void playbackFrames() {
    auto root = qEnvironmentVariable("STARS_CONTINUITY_DIR");
    if (root.isEmpty()) QSKIP("Optional offline N90 frame benchmark");
    auto start = QDateTime::fromString(
                     qEnvironmentVariable("STARS_FUSION_TEST_AT"), Qt::ISODate)
                     .toSecsSinceEpoch();
    QVERIFY(start > 0);
    net::TaisCache cache("N90", {root, {}});
    auto config = configuration();
    config["facility"] = "N90";
    QTemporaryDir tmp;
    net::adsb::Options opts;
    bool assisted = qEnvironmentVariableIsSet("STARS_CONTINUITY_TRACES");
    if (assisted)
      PlaybackTrial::populate(
          opts, tmp, QDateTime::fromSecsSinceEpoch(start, Qt::UTC).date());
    net::adsb::Service service(opts);
    STARSPane pane(config, "position", "2A");
    pane.setReconstructionMode(ReconstructionMode::Hz2);
    if (assisted) PlaybackTrial::attach(pane, service, this);
    Fonts fonts;
    fonts.trackTexture = 42;
    QList<qint64> times;
    auto begin = std::clock();
    for (int k = 0; k < 600; ++k) {
      auto ms = 1000 * start + k * 500;
      cache.prepare(ms / 1000, 300);
      QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
      QElapsedTimer timer;
      timer.start();
      pane.updateTraffic(cache, ms);
      QThreadPool::globalInstance()->waitForDone();
      if (assisted) QCoreApplication::processEvents();
      pane.updateTraffic(cache, ms);
      renderer::CmdBuffer frame;
      pane.draw(frame, fonts, 1440, 1000, 1440, 1000, 0);
      times.append(timer.nsecsElapsed());
    }
    QVERIFY(pane.trafficInitialized());
    std::ranges::sort(times);
    qInfo() << "CPU seconds, frame mean/p95/p99 ns"
            << double(std::clock() - begin) / CLOCKS_PER_SEC
            << std::accumulate(times.begin(), times.end(), qint64{}) / 600
            << times[569] << times[593];
#ifdef __APPLE__
    malloc_statistics_t stats{};
    malloc_zone_statistics(nullptr, &stats);
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    QCOMPARE(task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                       reinterpret_cast<task_info_t>(&info), &count),
             KERN_SUCCESS);
    qInfo() << "live heap/allocated heap/RSS/peak RSS" << stats.size_in_use
            << stats.size_allocated << info.resident_size
            << info.resident_size_max;
#endif
  }
  void conflictPresentation() {
    const qint64 start = 1800000000;
    const auto stamp = QDateTime::fromSecsSinceEpoch(start, QTimeZone::utc())
                           .toString("yyyy-MM-ddTHH:mm:ss'Z'");
    auto rec = [&](QString num, QString lon, QString plan, QString squawk) {
      return QString(
                 "<record><track><trackNum>%1</trackNum><lat>40</lat><lon>%2</"
                 "lon><mrtTime>%3</mrtTime><reportedAltitude>12000</"
                 "reportedAltitude><reportedBeaconCode>%4</"
                 "reportedBeaconCode></track>%5</record>")
          .arg(num, lon, stamp, squawk, plan);
    };
    QString owned =
        "<flightPlan><sfpn>1</sfpn><acid>TEST01</acid><cps>2A</cps></"
        "flightPlan>";
    QString second =
        "<flightPlan><sfpn>2</sfpn><acid>TEST02</acid><cps>2B</cps></"
        "flightPlan>";
    QString body = "<TATrackAndFlightPlan><src>N90</src>" +
                   rec("1", "-74", owned, "1234") +
                   rec("2", "-73.99", second, "2345") +
                   rec("3", "-74.01", {}, "0477") + "</TATrackAndFlightPlan>";
    auto lines = QJsonDocument(QJsonObject{{"facility", "N90"},
                                           {"version", 1},
                                           {"writer", "test"},
                                           {"sequence", 1},
                                           {"receivedAt", stamp},
                                           {"queue", "N90"},
                                           {"root", "TATrackAndFlightPlan"},
                                           {"encoding", "text"},
                                           {"body", body}})
                     .toJson(QJsonDocument::Compact) +
                 '\n';
    QTemporaryDir directory;
    net::test::part(directory, start, 1, lines);
    net::TaisCache cache("N90", {directory.path(), {}});
    cache.prepare(start, 300);
    QTRY_VERIFY(cache.ready());
    auto config = configuration();
    config["facility"] = "N90";
    STARSPane pane(config, "position", "2A");
    pane.preferences().lists["TQ"].visible = true;
    qint64 now = start * 1000 + 500;
    QTRY_VERIFY((pane.updateTraffic(cache, now), pane.trafficCurrent()));
    QVERIFY(pane.systemListText("TM").contains("TEST01*TEST02 CA"));
    QVERIFY(pane.systemListText("TM").contains("TEST01*0477 MCI"));
    net::Traffic raw;
    QTRY_VERIFY((raw.advance(cache, now), raw.processedThrough(now)));
    const auto intruder = raw.tracks().value("3");
    QCOMPARE(pane.trackDatablock(intruder).rows[0], "CA");
    QCOMPARE(pane.trackDatablock(intruder).rows[1], "0477");
    QVERIFY(pane.conflictAudioWanted(Conflict::MCI));
    pane.setAlertDuration(0);
    QVERIFY(!pane.conflictAudioWanted(Conflict::CA));
    pane.setAlertDuration(10);
    QVERIFY(pane.conflictAudioWanted(Conflict::CA));
    auto command = [&](QString input) {
      pane.key("F11");
      for (QChar c : input) pane.key(QString(c));
      pane.key("Enter");
    };
    command("M TEST01");
    QVERIFY(!pane.systemListText("TM").contains("TEST01*0477 MCI"));
    QVERIFY(!pane.conflictAudioWanted(Conflict::MCI));
    QCOMPARE(pane.systemListText("TQ").last(), "TEST01  1234 0477");
    QVERIFY(pane.trackDatablock(raw.tracks().value("1"))
                .rows[2]
                .endsWith(QChar(0x80)));
    command("K TEST01");
    QVERIFY(!pane.conflictAudioWanted(Conflict::CA));
    QVERIFY(!pane.conflictAudioWanted(Conflict::MCI));
    QVERIFY(!pane.systemListText("TM").contains("TEST01*TEST02 CA"));
    QCOMPARE(pane.systemListText("TQ"), QStringList{"MCI SUPPRESSION"});
    QVERIFY(pane.trackDatablock(raw.tracks().value("1"))
                .rows[2]
                .endsWith(QChar(0x80)));
    command("K 1234");
    QVERIFY(pane.conflictAudioWanted(Conflict::MCI));
    now += 500;
    pane.updateTraffic(cache, now);
    QCOMPARE(pane.trackDatablock(intruder).rows[0], "  ");
    QSizeF size(2400, 1600);
    auto pixel = pane.screen({-74, 40}, size);
    pane.press(pixel, size);
    pane.release(pixel, size);
    QCOMPARE(pane.trackDatablock(intruder).rows[0], "CA");
    QVERIFY(!pane.conflictAudioWanted(Conflict::CA));
    QVERIFY(!pane.conflictAudioWanted(Conflict::MCI));
    QVERIFY(pane.systemListText("TM").contains("TEST01*TEST02 CA"));
  }
  void recordedConflictSeek() {
    const auto root = qEnvironmentVariable("STARS_TEST_I90_DEC04_ARCHIVE");
    if (root.isEmpty()) QSKIP("Requires the December 4 I90 recorder window");
    net::TaisCache cache("I90", {root, {}});
    const auto start =
        QDateTime::fromString("2026-12-04T21:46:00Z", Qt::ISODate)
            .toMSecsSinceEpoch();
    cache.prepare(start / 1000, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    STARSPane pane("I90/", "4Q");
    QVERIFY(pane.playbackConflicts().available());
    auto tick = [&](qint64 ms) {
      pane.updateTraffic(cache, ms);
      QTRY_VERIFY((pane.updateTraffic(cache, ms), pane.trafficCurrent()));
    };
    QSet<QPair<QString, QString>> observed;
    qint64 sample = 0;
    QList<ConflictPlayback::Pair> samplePairs;
    for (int second = 0; second < 230; second += 2) {
      auto now = start + second * 1000;
      tick(now);
      for (const auto& key : pane.playbackConflicts().events().keys()) {
        observed.insert(key);
        if (!sample) {
          sample = now;
          samplePairs = pane.playbackConflicts().events().keys();
        }
      }
    }
    QVERIFY(!observed.isEmpty());
    tick(sample);
    QCOMPARE(pane.playbackConflicts().events().keys(), samplePairs);
    for (const auto& event : pane.playbackConflicts().events())
      QCOMPARE(event.sinceMs, sample);
    qInfo() << "I90 unique conflict pairs" << observed.size() << "seek UTC"
            << QDateTime::fromMSecsSinceEpoch(sample, QTimeZone::utc());
  }
  void leaderDatablockGeometry() {
    constexpr qint64 start = 1800000000;
    constexpr auto time = start * 1000 + 750;  // SPC flash on.
    QTemporaryDir dir;
    net::test::part(
        dir, start, 1,
        "{\"facility\":\"N90\",\"version\":1,\"writer\":\"test\",\"sequence\":"
        "1,"
        "\"receivedAt\":\"2027-01-15T08:00:00Z\",\"queue\":\"N90\","
        "\"root\":\"TATrackAndFlightPlan\",\"encoding\":\"text\",\"body\":\""
        "<TATrackAndFlightPlan><src>N90</src><record><track>"
        "<trackNum>42</trackNum><mrtTime>2027-01-15T08:00:00Z</mrtTime>"
        "<lat>40</lat><lon>-74</lon><reportedAltitude>5000</reportedAltitude>"
        "<reportedBeaconCode>7700</reportedBeaconCode></track>"
        "<flightPlan><sfpn>42</sfpn><acid>TEST42</acid><cps>2A</cps>"
        "<assignedBeaconCode>7700</assignedBeaconCode>"
        "<assignedAltitude>10000</assignedAltitude></flightPlan>"
        "</record></TATrackAndFlightPlan>\"}"
        "\n");
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(start, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    STARSPane pane(configuration(), "position", "2A");
    net::Traffic reference;
    QTRY_VERIFY(
        (reference.advance(cache, time), pane.updateTraffic(cache, time),
         reference.tracks().contains("42") && pane.trafficInitialized()));
    const auto track = reference.tracks().value("42");
    QVERIFY(track.report.location);
    const auto center = pane.screen(*track.report.location, {1600, 1000});
    auto& prefs = pane.preferences();
    prefs.leaderLength = 1;
    for (bool setB : {false, true}) {
      Fonts fonts(setB);
      for (int size = 0; size < 6; ++size) {
        prefs.charSize.datablocks = size;
        const auto& font = fonts.sizes[size];
        for (int direction = 0; direction < 8; ++direction) {
          prefs.leaderDirection = direction;
          renderer::CmdBuffer frame;
          pane.draw(frame, fonts, 1600, 1000, 1600, 1000, 0);
          const auto block = pane.trackDatablock(track);
          QCOMPARE(block.direction, direction);
          QCOMPARE(block.alertRow, 1);
          QCOMPARE(block.rows[2], "TEST42");
          QVERIFY(block.rows[4].endsWith("A100"));
          const auto angle = direction * std::numbers::pi / 4;
          const auto end =
              center + 17 * QPointF(std::sin(angle), -std::cos(angle));
          // Check the leading visible glyph in every row, including the
          // padded assigned altitude. Undo glyph bearings and row spacing.
          for (int i = 1; i <= 4; ++i) {
            const auto& row = block.rows[i];
            const auto visible = row.trimmed();
            QVERIFY(!visible.isEmpty());
            const auto* glyph = font.glyph(visible.front().unicode());
            QVERIFY(glyph);
            const auto x =
                end.x() +
                (direction < 4 ? 3 : -3 - row.size() * font.charSize().x);
            const auto y = end.y() - 1.5 + (i - 2.5) * font.lineHeight;
            const auto left =
                x + row.indexOf(visible) * font.charSize().x + glyph->offsetX;
            QVERIFY(std::ranges::any_of(frame.fontPoints(), [&](const auto& v) {
              return std::abs(v.x - left) < .001 &&
                     std::abs(v.y - y - glyph->offsetY) < .001 &&
                     std::abs(v.u * font.atlasWidth - glyph->x) < .001 &&
                     std::abs(v.v * font.atlasHeight - glyph->y) < .001;
            }));
          }
        }
      }
    }
  }
  void singleReturnDisplay() {
    constexpr qint64 start = 1800000000;
    const auto stamp = [](int offset) {
      return QDateTime::fromSecsSinceEpoch(start + offset, QTimeZone::utc())
          .toString("yyyy-MM-ddTHH:mm:ss'Z'");
    };
    QByteArray rows;
    for (int offset : {0, 6, 15}) {
      const auto body =
          QString(
              "<TATrackAndFlightPlan><src>N90</src><record><track>"
              "<trackNum>7</trackNum><mrtTime>%1</mrtTime><new>%2</new>"
              "<lat>40</lat><lon>-74</lon><status>%3</status>"
              "<acAddress>000000</acAddress><reportedAltitude>0</"
              "reportedAltitude>"
              "<adsb>0</adsb></track></record></TATrackAndFlightPlan>")
              .arg(stamp(offset))
              .arg(int(offset == 0))
              .arg(offset == 0   ? "active"
                   : offset == 6 ? "coasting"
                                 : "drop");
      rows += QJsonDocument(QJsonObject{{"facility", "N90"},
                                        {"version", 1},
                                        {"writer", "test"},
                                        {"sequence", offset},
                                        {"receivedAt", stamp(offset + 1)},
                                        {"queue", "N90"},
                                        {"root", "TATrackAndFlightPlan"},
                                        {"encoding", "text"},
                                        {"body", body}})
                  .toJson(QJsonDocument::Compact) +
              '\n';
    }
    QTemporaryDir dir;
    net::test::part(dir, start, 1, rows);
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(start + 3, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    STARSPane pane(configuration(), "position", "2A");
    pane.setReconstructionMode(ReconstructionMode::Hz2);
    Fonts fonts;
    fonts.trackTexture = 42;
    auto painted = [&] {
      pane.updateTraffic(cache, (start + 3) * 1000);
      renderer::CmdBuffer frame;
      pane.draw(frame, fonts, 1600, 1000, 1600, 1000, 0);
      return std::ranges::any_of(frame.commands(), [](const auto& cmd) {
        return cmd.op == renderer::Op::FontTriangles && cmd.texture == 42;
      });
    };
    QVERIFY(pane.trackQuality());
    QTRY_VERIFY(!painted() && pane.trafficCurrent());
    pane.setReconstructionMode(ReconstructionMode::Hz1);
    QTRY_VERIFY(!painted() && pane.trafficCurrent());
    pane.setTrackQuality(false);
    QVERIFY(painted());
    pane.setTrackQuality(true);
    pane.setReconstructionMode(ReconstructionMode::Original);
    QVERIFY(painted());
  }

  void primaryOnlyRecording() {
    const auto root = qEnvironmentVariable("STARS_TEST_RDR");
    if (root.isEmpty())
      QSKIP("Requires the N90 December 17 recording and terrain");
    const auto ms = QDateTime::fromString("2026-12-17T15:02:56Z", Qt::ISODate)
                        .toMSecsSinceEpoch();
    net::TaisCache cache("N90", {root, {}});
    cache.prepare(ms / 1000, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
    auto config = configuration();
    auto stars = config["starsConfiguration"].toObject();
    auto area = stars["areas"].toArray().first().toObject();
    area["visibilityCenter"] =
        QJsonObject{{"lon", -73.54339}, {"lat", 42.83764}};
    stars["areas"] = QJsonArray{area};
    config["starsConfiguration"] = stars;
    STARSPane pane(config, "position", "2A");
    pane.setReconstructionMode(ReconstructionMode::Hz2);
    QVERIFY(pane.trackQuality());
    pane.preferences().leaderLength = 1;
    net::Traffic reference;
    QTRY_VERIFY((reference.advance(cache, ms), pane.updateTraffic(cache, ms),
                 reference.tracks().contains("56") && pane.trafficCurrent()));
    const auto track = reference.tracks().value("56");
    const auto block = pane.trackDatablock(track);
    QVERIFY(block.visible);
    QCOMPARE(block.rows[2], "RDR");
    QCOMPARE(block.direction, 0);
    const Fonts fonts;
    const auto& font = fonts.sizes[pane.preferences().charSize.datablocks];
    renderer::CmdBuffer frame;
    pane.draw(frame, fonts, 1600, 1000, 1600, 1000, 0);
    const auto center = pane.screen(pane.displayPosition(track), {1600, 1000});
    QVERIFY(QRectF(0, 0, 1600, 1000).contains(center));
    for (int i = 0; i < 3; ++i) {
      const auto* glyph = font.glyph(block.rows[2][i].unicode());
      const auto x = center.x() + 3 + i * font.charSize().x + glyph->offsetX;
      const auto y =
          center.y() - 17 - 1.5 - .5 * font.lineHeight + glyph->offsetY;
      QVERIFY(std::ranges::any_of(frame.fontPoints(), [&](const auto& v) {
        return std::abs(v.x - x) < .001 && std::abs(v.y - y) < .001 &&
               std::abs(v.u * font.atlasWidth - glyph->x) < .001 &&
               std::abs(v.v * font.atlasHeight - glyph->y) < .001;
      }));
    }
    pane.press(center, {1600, 1000});
    pane.release(center, {1600, 1000});
    const auto selected = pane.trackDatablock(track);
    QVERIFY(selected.rows[1].isEmpty());
    QCOMPARE(selected.rows[2], "RDR 04");
    QTRY_COMPARE_WITH_TIMEOUT(pane.trackDatablock(track).rows[2], "RDR", 6000);
    pane.key("F7");
    pane.key("Z");
    pane.key("T");
    const auto location = pane.screen(*track.report.location, {1600, 1000});
    pane.press(location, {1600, 1000});
    pane.release(location, {1600, 1000});
    QCOMPARE(
        pane.preview().trimmed(),
        "TERRAIN TILE INFORMATION:\nROW 75 COL 68 INDEX 0008947\nALTITUDE 388");
  }

  void fusionPlaybackSlew() {
    const qint64 start = 1800000000;
    const auto stamp = [&](int delta) {
      return QDateTime::fromSecsSinceEpoch(start + delta, QTimeZone::utc())
          .toString("yyyy-MM-ddTHH:mm:ss'Z'");
    };
    QByteArray rows;
    for (int offset : {0, 5, 10, 15, 20}) {
      const bool future = offset > 5;
      const auto payload =
          QString(
              "<TATrackAndFlightPlan><src>N90</"
              "src><record><track><trackNum>42</trackNum>"
              "<mrtTime>%1</mrtTime><lat>40</lat><lon>%2</"
              "lon><reportedAltitude>%3</reportedAltitude>"
              "<reportedBeaconCode>1234</reportedBeaconCode>%6</track>"
              "<flightPlan><sfpn>42</sfpn><acid>%4</acid><cps>%5</"
              "cps><assignedBeaconCode>1234</assignedBeaconCode>"
              "</flightPlan></record></TATrackAndFlightPlan>")
              .arg(stamp(offset), QString::number(-74. + .003 * offset, 'f', 3))
              .arg(future ? 9000 : 5000)
              .arg(future ? "FUTURE" : "CURRENT", future ? "2B" : "2A")
              .arg(offset == 5 ? "<vx>0</vx><vy>420</vy>" : "");
      rows += QJsonDocument(QJsonObject{{"facility", "N90"},
                                        {"version", 1},
                                        {"writer", "test"},
                                        {"sequence", offset},
                                        {"receivedAt", stamp(offset + 10)},
                                        {"queue", "N90"},
                                        {"root", "TATrackAndFlightPlan"},
                                        {"encoding", "text"},
                                        {"body", payload}})
                  .toJson(QJsonDocument::Compact) +
              '\n';
    }
    QTemporaryDir dir;
    net::test::part(dir, start, 1, rows);
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(start + 15, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    auto cfg = configuration();
    STARSPane pane(cfg, "position", "2A"), original(cfg, "position", "2A");
    net::Traffic authority;
    qint64 clock = (start + 15) * 1000 + 750;
    const auto update = [&] {
      authority.advance(cache, clock);
      pane.updateTraffic(cache, clock);
      original.updateTraffic(cache, clock);
    };
    QTRY_VERIFY((update(), authority.tracks().contains("42") &&
                               pane.trafficInitialized() &&
                               original.trafficInitialized()));
    const auto raw = authority.tracks().value("42");
    const auto position = [&](double second) {
      return QPointF(-74. + .003 * second, 40);
    };
    QCOMPARE(raw.report.altitude, std::optional<int>(5000));
    QCOMPARE(raw.owner, "2A");
    QVERIFY(raw.history.empty());
    pane.setReconstructionMode(ReconstructionMode::Hz2);
    QTRY_VERIFY(
        (update(),
         QLineF(pane.displayPosition(raw), position(15.5)).length() < 1e-9));
    QCOMPARE(original.displayPosition(raw), *raw.report.location);
    const QSizeF size(9000, 5000);
    const auto pixel = pane.screen(position(15.5), size);
    QVERIFY(QLineF(pixel, pane.screen(*raw.report.location, size)).length() >
            20);
    pane.preferences().ptlOwn = true;
    pane.preferences().ptlHalfMinutes = 2;
    pane.preferences().leaderDirection = 2;
    pane.preferences().leaderLength = 1;
    pane.preferences().brightness.lines = 100;
    pane.hover(pixel);
    renderer::CmdBuffer geometry;
    Fonts fonts;
    fonts.trackTexture = 42;
    pane.draw(geometry, fonts, size.width(), size.height(), size.width(),
              size.height(), 0);
    const auto hasVertex = [&](QPointF expected) {
      return std::ranges::any_of(geometry.coloredPoints(), [&](const auto& v) {
        return std::hypot(v.x - expected.x(), v.y - expected.y()) < .005;
      });
    };
    QVERIFY(hasVertex(pixel));  // PTL origin.
    QVERIFY(hasVertex(pixel +
                      QPointF(17, 0)));  // Leader endpoint for east, length 1.
    const double lonScale = radar::longitudeScaleFactorForLat(40);
    QVERIFY(hasVertex(pane.screen(
        position(15.5) + QPointF(420. / 3600 / lonScale, 0), size)));
    const auto hasStamp = [&](QPointF center, int half) {
      const auto x = std::round(center.x()), y = std::round(center.y());
      for (const auto& cmd : geometry.commands()) {
        if (cmd.op != renderer::Op::FontTriangles ||
            cmd.texture != fonts.trackTexture)
          continue;
        for (unsigned i = 0; i + 3 < cmd.vertexCount; i += 4) {
          const auto& a = geometry.fontPoints()[cmd.vertexOffset + i];
          const auto& b = geometry.fontPoints()[cmd.vertexOffset + i + 2];
          if (a.x == x - half && a.y == y - half && b.x == x + half &&
              b.y == y + half)
            return true;
        }
      }
      return false;
    };
    QVERIFY(hasStamp(pixel, 8));
    QVERIFY(hasStamp(pane.screen(position(9), size), 4));  // First history dot.
    const QPointF anchor(std::round(pixel.x()), std::round(pixel.y()));
    constexpr QPointF offsets[] = {{0, -8}, {8, -8}, {8, 0},  {8, 8},
                                   {0, 8},  {-8, 8}, {-8, 0}, {-8, -8}};
    for (int direction = 0; direction < 8; ++direction) {
      pane.preferences().leaderDirection = direction;
      geometry.reset();
      pane.draw(geometry, fonts, size.width(), size.height(), size.width(),
                size.height(), 0);
      const auto offset = offsets[direction];
      QVERIFY(hasVertex(anchor + offset));
      QVERIFY(hasVertex(pixel +
                        offset * (17. / std::hypot(offset.x(), offset.y()))));
    }
    pane.preferences().leaderDirection = 2;
    QCOMPARE(pane.trackDatablock(raw).symbolColor.r,
             pane.palette().PositionSymbolOwned.r);
    pane.press(pixel, size);
    pane.release(pixel, size);
    QCOMPARE(pane.preview().trimmed(), "CURRENT 1234 1234");
    pane.setReconstructionMode(ReconstructionMode::Hz1);
    update();
    close(pane.displayPosition(raw), position(15));
    pane.setReconstructionMode(ReconstructionMode::Original);
    update();
    QCOMPARE(pane.displayPosition(raw), *raw.report.location);
    clock += 5000;
    QTRY_VERIFY((update(), authority.tracks().value("42").owner == "2B"));
    clock -= 5000;
    pane.resetTraffic();
    pane.setReconstructionMode(ReconstructionMode::Hz2);
    QTRY_VERIFY((
        update(),
        authority.tracks().value("42").owner == "2A" &&
            QLineF(pane.displayPosition(raw), position(15.5)).length() < 1e-9));
  }
  void msawPlayback() {
    const auto start =
        QDateTime::fromString("2026-11-21T16:41:00Z", Qt::ISODate)
            .toSecsSinceEpoch();
    const QPointF location{-73.45556, 40.40028};
    QByteArray records;
    for (int offset = 0; offset <= 75; offset += 5) {
      const auto stamp =
          QDateTime::fromSecsSinceEpoch(start + offset, QTimeZone::utc())
              .toString("yyyy-MM-ddTHH:mm:ss'Z'");
      const auto altitude = (offset == 45 || offset == 65) ? 2500 : 1000;
      const auto body =
          QString(
              "<TATrackAndFlightPlan><src>N90</"
              "src><record><track><trackNum>42</trackNum>"
              "<mrtTime>%1</mrtTime><lon>-73.45556</lon><lat>40.40028</"
              "lat><reportedAltitude>%2</reportedAltitude>"
              "</track><flightPlan><sfpn>42</sfpn><acid>TEST42</acid><cps>2A</"
              "cps><flightRules>IFR</flightRules>"
              "</flightPlan></record></TATrackAndFlightPlan>")
              .arg(stamp)
              .arg(altitude);
      records += QJsonDocument(QJsonObject{{"facility", "N90"},
                                           {"version", 1},
                                           {"writer", "test"},
                                           {"sequence", offset},
                                           {"receivedAt", stamp},
                                           {"queue", "N90"},
                                           {"root", "TATrackAndFlightPlan"},
                                           {"encoding", "text"},
                                           {"body", body}})
                     .toJson(QJsonDocument::Compact) +
                 '\n';
    }
    QTemporaryDir dir;
    net::test::part(dir, start - 60, 1, records);
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(start, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    auto cfg = configuration();
    cfg["facility"] = "N90";
    STARSPane pane(cfg, "position", "2A");
    const auto tick = [&](int seconds) {
      const auto ms = (start + seconds) * 1000;
      pane.updateTraffic(cache, ms);
      // Publish this receipt batch before advancing the simulated alert clock.
      QThreadPool::globalInstance()->waitForDone();
      pane.updateTraffic(cache, ms);
    };
    QTRY_VERIFY((tick(0), pane.trafficInitialized()));
    tick(25);
    QVERIFY(!pane.msawAudioWanted());
    QTRY_VERIFY((tick(30), pane.msawAudioWanted()));
    QVERIFY(pane.systemListText("TM").join(' ').contains("TEST42"));
    const QSizeF size(1600, 900);
    const auto point = pane.screen(location, size);
    const auto slew = [&] {
      pane.press(point, size);
      pane.release(point, size);
    };
    slew();
    QVERIFY(!pane.msawAudioWanted());
    QVERIFY(pane.systemListText("TM").join(' ').contains("TEST42"));
    pane.key("F7");
    pane.key("Q");
    slew();
    QVERIFY(!pane.systemListText("TM").join(' ').contains("TEST42"));
    tick(45);
    QTRY_VERIFY((tick(50), pane.msawAudioWanted()));
    QTRY_VERIFY((tick(60), !pane.msawAudioWanted()));
    QVERIFY(pane.systemListText("TM").join(' ').contains("TEST42"));
    pane.key("Escape");
    pane.key("F7");
    pane.key("V");
    slew();
    QVERIFY(!pane.systemListText("TM").join(' ').contains("TEST42"));
    QVERIFY(!pane.msawAudioWanted());
  }

  void compiledNavigation() {
    const auto jfk = aviation::lookupWaypoint("  jFk ");
    QVERIFY(jfk);
    QVERIFY(std::abs(jfk->x() + 73.77) < .02);
    QVERIFY(std::abs(jfk->y() - 40.63) < .02);
    QVERIFY(!aviation::lookupWaypoint("JFK000"));
    QVERIFY(!aviation::lookupWaypoint("?????"));
  }

  void malformedNavigation() {
    const auto bytes =
        readCompressedResource(":/resources/cfp/navigation.zst", 32 << 20);
    const auto corrupt = [&](qsizetype offset, quint32 value) {
      auto copy = bytes;
      qToBigEndian(value, copy.data() + offset);
      return copy;
    };
    const auto rejects = [](const QByteArray& data) {
      QVERIFY_THROWS_EXCEPTION(std::runtime_error, aviation::Navigation{data});
    };
    rejects({});
    rejects(bytes.first(19));         // Incomplete header and point count.
    rejects(corrupt(0, 0));           // Magic.
    rejects(corrupt(4, 2));           // Unsupported version.
    rejects(corrupt(8, 0));           // Empty index.
    rejects(corrupt(8, 0xffffffff));  // Index overlaps coordinate pool.
    rejects(corrupt(12, 0));          // Empty final table.
    rejects(corrupt(bytes.size() - 4, 0));
    rejects(corrupt(bytes.size() - 4, 0xffffffff));

    // Point references are checked lazily. Corrupt the first index entry.
    const auto count =
        qFromBigEndian<quint32>(bytes.constData() + bytes.size() - 4);
    const auto key = bytes.mid(16, 5).split('\0').first();
    QVERIFY(aviation::Navigation(bytes).lookup(key));
    const aviation::Navigation bad(corrupt(16 + 5, count));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, bad.lookup(key));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, bad.point(0xffffffff));
  }

  void msawFinalApproach() {
    // The 2611 KJFK I04L runs from KRSTL to the 04L threshold.
    const QPointF faf{-(73 + 50 / 60. + 5.90 / 3600),
                      40 + 33 / 60. + 31.40 / 3600};
    const QPointF threshold{-(73 + 47 / 60. + 5.05 / 3600),
                            40 + 37 / 60. + 23.18 / 3600};
    const QPointF midpoint = (faf + threshold) / 2;
    const auto sample =
        aviation::matchFinal("KJFK", "04L", midpoint, 800, "I04L");
    QVERIFY(sample);
    QVERIFY(sample->along > 2 && sample->cross < .01);
    QVERIFY(!aviation::matchFinal("KJFK", "04L", midpoint, 100, "I04L"));
    QVERIFY(!aviation::matchFinal("KJFK", "04L", midpoint + QPointF(.02, 0),
                                  800, "I04L"));
    QVERIFY(!aviation::matchFinal("KJFK", "04R", midpoint, 800, "I04L"));

    // The KABQ H21-Y final turns clockwise about CFDXG from KAGNE to TEENR.
    const QPointF center{-(106 + 36 / 60. + 16.87 / 3600),
                         35 + 5 / 60. + 18.57 / 3600};
    const double cosine = std::cos(center.y() * std::numbers::pi / 180);
    const auto onCircle = [&](double angle) {
      return center + QPointF(1.89 * std::cos(angle) / (60 * cosine),
                              1.89 * std::sin(angle) / 60);
    };
    const auto arc =
        aviation::matchFinal("KABQ", "21", onCircle(-.3), 6350, "H21-Y");
    QVERIFY(arc);
    QVERIFY(arc->cross < .01 && arc->tangent.y() < -.9);
    QVERIFY(!aviation::matchFinal("KABQ", "21", onCircle(2.7), 6350, "H21-Y"));
  }

  void msawVolumePreference() {
    STARSPane pane(configuration(), "position", "2A");
    Dcb dcb(configuration(), "position", "2A");
    dcb.radar(&pane);
    QVERIFY(click(dcb, "SHIFT"));
    QVERIFY(click(dcb, "VOL\n10"));
    dcb.key("4");
    dcb.key("Enter");
    QCOMPARE(pane.preferences().audioVolume, 4);
    QVERIFY(pane.previewingVolume());
    const auto snapshot = pane.preferenceSnapshot();
    STARSPane restored(configuration(), "position", "2A");
    restored.applyPreferenceSnapshot(snapshot);
    QCOMPARE(restored.preferences().audioVolume, 4);
  }

  void msawGeography() {
    const auto n90 = MsawAirspace::load("N90");
    QCOMPARE(n90.minimumAt({-73.45556, 40.40028}), std::optional<int>{1500});
    QVERIFY(!n90.minimumAt({0, 0}));
    const QPointF jfk{-73.778, 40.64};
    QVERIFY(withinMsawAirportVolume(jfk, 1000));
    QVERIFY(!withinMsawAirportVolume(jfk, 10000));
    net::RadarTrack target;
    target.report.plan.emplace().origin = "KJFK";
    target.report.location = jfk;
    target.report.mrtMs = 20000;
    target.report.altitude = 800;
    target.history = {{10000, jfk - QPointF(.005, 0), 500},
                      {15000, jfk - QPointF(.002, 0), 700}};
    QVERIFY(msawInitialClimb(target));
    target.report.plan->origin = "KBOS";
    QVERIFY(!msawInitialClimb(target));
    target.report.plan->origin = "KJFK";
    target.history.last().altitude = 1000;
    QVERIFY(!msawInitialClimb(target));
  }

  void leaderRunwaySelection() {
    Atpa atpa;
    atpa.configure(document(R"({"atpaVolumes":[
      {"volumeId":"JK3","name":"ATPA JFK22L","airportId":"JFK","runwayThreshold":{"lat":40,"lon":-73}},
      {"volumeId":"JK4","name":"ATPA JFK22R","airportId":"JFK","runwayThreshold":{"lat":40,"lon":-73}},
      {"volumeId":"JFK04R","airportId":"JFK","runwayThreshold":{"lat":40,"lon":-73}}]})"),
                   "LL/TEST", "ZZ");
    QVERIFY(atpa.selectedRunways("JFK", "SE").isEmpty());
    atpa.setDirections({{"JK3", "E,SE"}, {"JK4", "NW"}, {"JFK04R", "SE"}});
    QCOMPARE(atpa.selectedRunways("JFK", "SE").size(), 2);
    QVERIFY(atpa.selectedRunways("JFK", "SE").contains("22L"));
    QCOMPARE(atpa.selectedRunways("JFK", "NW"), QStringList{"22R"});
    QVERIFY(atpa.selectedRunways("LGA", "SE").isEmpty());
    atpa.setDirections({{"JK3", "SE"}, {"JK4", "SE"}});
    QVERIFY(atpa.selectedRunways("JFK", "SE").isEmpty());
  }

  void atpaPairs() {
    const auto adaptation = document(R"({
            "tcps":[{"id":"a","subset":2,"sectorId":"A"},{"id":"x","subset":1,"sectorId":"X"}],
            "atpaVolumes":[{"volumeId":"AAA36","airportId":"AAA","runwayThreshold":{"lat":1,"lon":10},
              "magneticHeading":0,"maximumHeadingDeviation":15,"length":20,"floor":500,"ceiling":6000,
              "widthLeft":6076,"widthRight":12152,"twoPointFiveApproachEnabled":true,"twoPointFiveApproachDistance":10,
              "tcps":[{"tcpId":"a","coneType":"AlertAndMonitor"}],"excludedTcpIds":["x"],
              "scratchpads":[{"entry":"ILS","type":"Ineligible"},{"entry":"VAP","scratchPadNumber":1,"type":0}]}]})");
    Atpa atpa, observer;
    atpa.configure(adaptation, "PAIR/TEST", "2A");
    observer.configure(adaptation, "PAIR/TEST", "ZZ");
    Preferences prefs;
    QMap<QString, net::RadarTrack> tracks;
    const auto place = [&](QString id, double nm,
                           double speed) -> net::RadarTrack& {
      auto& t = tracks[id];
      auto& r = t.report;
      r.location = QPointF(10, 1 - nm / 60);
      r.number = id;
      r.velocity = QPointF(0, speed);
      r.altitude = 2000;
      r.mrtMs = 100000;
      t.firstMrtMs = 100000;
      t.owner = "2B";
      r.plan.emplace();
      r.plan->category = "F";
      r.plan->runway = "RWY 36";
      r.plan->type = "A";
      return t;
    };
    auto& lead = place("1", 8, 120);
    auto& trail = place("2", 12, 240);
    const auto pair = [&] {
      atpa.update(tracks, true);
      return atpa.pairs().value("2");
    };
    QCOMPARE(pair().lead, "1");
    atpa.setDirections({{"AAA36", "N,NE,E"}});
    QVERIFY(pair().lead.isEmpty());
    lead.report.plan->direction = "NE";
    trail.report.plan->direction = "SW";
    QVERIFY(pair().lead.isEmpty());
    trail.report.plan->direction = "E";
    QCOMPARE(pair().lead, "1");
    atpa.setDirections({});
    QVERIFY(std::abs(pair().distance - 4) < .01);
    QCOMPARE(pair().minimum, 3.);
    QCOMPARE(pair().status, AtpaStatus::Warning);
    prefs.atpaDistance = false;
    auto display = atpa.display(trail, prefs);
    QCOMPARE(display.cone, AtpaStatus::Warning);
    QCOMPARE(display.field, "4.00");
    observer.update(tracks, true);
    QVERIFY(observer.display(trail, prefs).field.isEmpty());
    auto block = datablock(trail, "2B", {}, prefs, colors::tcw, false, false,
                           false, 0, display);
    QCOMPARE(block.rows[4], "4.00");
    QCOMPARE(block.fieldColor.g,
             colors::brightness(colors::tcw.ATPAWarning, 80).g);
    place("2", 11.5, 240);
    QCOMPARE(pair().status, AtpaStatus::Alert);
    place("2", 13, 240);
    QCOMPARE(pair().status, AtpaStatus::Monitor);
    QCOMPARE(atpa.display(trail, prefs).cone, AtpaStatus::None);
    atpa.setDisplay('B', true, prefs);
    QCOMPARE(atpa.display(trail, prefs).cone, AtpaStatus::Monitor);
    place("1", 5, 120);
    place("2", 8, 120);
    QCOMPARE(pair().minimum, 2.5);
    lead.report.plan->category = "B";
    trail.report.plan->category = "I";
    QCOMPARE(pair().minimum, 6.);
    QCOMPARE(pair().status, AtpaStatus::Alert);
    lead.report.plan->category.clear();
    prefs.atpaDistance = true;
    QCOMPARE(pair().minimum, 0.);
    QCOMPARE(atpa.display(trail, prefs).field, "NOWGT");
    QCOMPARE(atpa.display(trail, prefs).cone, AtpaStatus::None);
    lead.report.plan->category = "F";
    trail.report.plan->category = "F";
    lead.report.mrtMs -=
        10000;  // Only the older report is advanced to the newer MRT.
    QVERIFY(std::abs(pair().distance - (3. + 120. / 360)) < .01);
    lead.report.frozen = true;
    QVERIFY(pair().lead.isEmpty());
    lead.report.frozen = false;
    lead.report.mrtMs = 60000;
    QVERIFY(pair().lead.isEmpty());
    lead.report.mrtMs = 100000;
    auto& middle = place("3", 6, 120);
    middle.report.plan->primary = "ILS";
    QCOMPARE(pair().lead, "3");
    QVERIFY(atpa.pairs()["3"].ineligible);
    middle.report.plan->secondary = "VAP";
    QCOMPARE(pair().lead, "1");
    QVERIFY(!atpa.pairs().contains("3"));
    middle.report.plan->primary.clear();
    middle.report.plan->secondary.clear();
    middle.owner = "1X";
    QCOMPARE(pair().lead, "1");
    middle.owner = "2B";
    middle.report.plan->type = "P";
    QCOMPARE(pair().lead, "1");
    middle.report.plan->type = "A";
    middle.report.plan->vfr = true;
    QCOMPARE(pair().lead, "1");
    middle.report.plan->vfr = false;
    middle.report.plan->flightRules = "VFR ON TOP";
    QCOMPARE(pair().lead, "1");
    middle.report.plan->flightRules.clear();
    middle.report.altitude = 6500;
    QCOMPARE(pair().lead, "1");
    middle.report.altitude = 2000;
    middle.report.velocity = QPointF(120, 0);
    QCOMPARE(pair().lead, "1");
    middle.report.velocity = QPointF(0, 120);
    middle.report.plan->runway = "09";
    QCOMPARE(pair().lead, "1");
    middle.report.plan->runway = "NNNN";
    QCOMPARE(pair().lead, "3");
    QCOMPARE(atpa.setTrackDisplay("*AI", trail, true, prefs), "");
    QCOMPARE(atpa.display(trail, prefs).field, "*TPA");
    atpa.setDisplay('A', true, prefs);
    QVERIFY(atpa.display(trail, prefs).field != "*TPA");
    QCOMPARE(atpa.statusLine(false), "INTRAIL ON");
    QCOMPARE(atpa.statusLine(true), "INTRAIL 2.5 ON: AAA36");
    QCOMPARE(observer.supervisor("2.5AAA36I"), "");
    atpa.update(tracks, false);
    QCOMPARE(atpa.pairs()["2"].minimum, 3.);
    QVERIFY(atpa.statusLine(true).isEmpty());
    QCOMPARE(observer.supervisor("2ATPAAAA36I"), "");
    atpa.update(tracks, false);
    QCOMPARE(atpa.statusLine(false), "INTRAIL OFF: AAA36");
    QVERIFY(atpa.pairs().isEmpty());
    QCOMPARE(atpa.supervisor("2.5AAA36E"), "ILL VOL");
    QCOMPARE(atpa.disabledVolumes(), "AAA36");
    QCOMPARE(atpa.supervisor("2ATPAI"), "");
    QCOMPARE(atpa.supervisor("2ATPAI"), "NO CHANGE");
    QVERIFY(!observer.enabled());
    QVERIFY(atpa.statusLine(false).isEmpty());
    QCOMPARE(atpa.supervisor("2ATPAE"), "");
    QCOMPARE(pair().minimum, 2.5);
    QCOMPARE(atpa.setTrackDisplay("*J3.5", trail, true, prefs), "");
    QCOMPARE(atpa.display(trail, prefs).ring, 3.5);
    QCOMPARE(atpa.setTrackDisplay("*P2", trail, true, prefs), "");
    QCOMPARE(atpa.display(trail, prefs).ring, 0.);
    // When an active ATPA alert is drawn it supersedes the manual cone.
    QCOMPARE(atpa.display(trail, prefs).cone, AtpaStatus::Alert);
    QCOMPARE(atpa.display(trail, prefs).manualCone, 0.);
    QCOMPARE(atpa.setTrackDisplay("*P30.5", trail, true, prefs), "FORMAT");
    atpa.clearManual('P');
    QCOMPARE(atpa.setTrackDisplay("*P", trail, true, prefs), "ILL FNCT");
    QCOMPARE(atpa.setTrackDisplay("*AI", trail, true, prefs), "");
    ++trail.firstMrtMs;
    atpa.update(
        tracks,
        true);  // A recycled TAIS track number starts with clean overrides.
    QVERIFY(atpa.display(trail, prefs).field != "*TPA");
  }
  void profilePalette() {
    auto config = configuration();
    auto position =
        config["positions"].toArray().first().toObject()["position"].toObject();
    const auto defaults = [&](QString callsign, QString facility) {
      position["callsign"] = callsign;
      config["positions"] = QJsonArray{
          QJsonObject{{"facility", facility}, {"position", position}}};
      STARSPane pane(config, "position", "2A");
      return &pane.defaultPalette();
    };
    QCOMPARE(defaults("TEST_APP", "TEST"), &colors::tcw);
    QCOMPARE(defaults("TEST_TWR", "TEST"), &colors::tdw);
    config["type"] = "AtctRapcon";
    QCOMPARE(defaults("TEST_APP", "TEST"), &colors::dod);
    QCOMPARE(defaults("OTHER_TWR", "OTHER"), &colors::tdw);
    config["dodOnly"] = true;
    QCOMPARE(defaults("TEST_TWR", "TEST"), &colors::dod);
  }
  void movePreview() {
    STARSPane pane(configuration(), "position");
    const QSizeF size(1000, 800);
    auto place = [&](QPointF pixel) {
      pane.key("F7");
      pane.key("P");
      pane.press(pixel, size);
      pane.release(pixel, size);
      QVERIFY(pane.preview().isEmpty());
    };
    place({700, 480});
    QCOMPARE(pane.preferences().previewPosition, QPointF(.7, .6));
    const auto saved = pane.preferenceSnapshot();
    pane.applyPreferenceSnapshot({});
    QCOMPARE(pane.preferences().previewPosition, QPointF(.05, .25));
    pane.applyPreferenceSnapshot(saved);
    QCOMPARE(pane.preferences().previewPosition, QPointF(.7, .6));
    if (pane.dcbHeight()) pane.key("Ctrl+F9");
    Fonts fonts;
    const auto rendered = [&]() {
      pane.key("F7");
      renderer::CmdBuffer frame;
      pane.draw(frame, fonts, 1000, 800, 1000, 800, 0);
      const auto vertices = frame.fontPoints();
      if (vertices.size() < 4) return QPointF(-1, -1);
      const auto& first = vertices[vertices.size() - 4];
      return QPointF(first.x, first.y);
    };
    place({700, 480});
    const auto offset = rendered() - QPointF(700, 480);
    QVERIFY(std::abs(offset.x()) < 20 && std::abs(offset.y()) < 50);
    const auto ssa = pane.preferences().lists["S"].position;
    QPointF symbol(ssa.x() * 1000, ssa.y() * 800);
    place(symbol);
    QVERIFY(rendered() - offset != symbol);
  }

  void coordinationList() {
    auto config = configuration();
    auto stars = config["starsConfiguration"].toObject();
    const auto adaptation = document(R"({
      "tcps":[{"id":"east","subset":1,"sectorId":"E"},
              {"id":"west","subset":1,"sectorId":"W"}],
      "lists":[{"id":"P1D","title":"DTW DEP","numberOfEntries":7,
        "showTitle":"DisplayIfEntries","coordinationChannel":{"airportId":"DTW",
        "receivers":[{"receivingTcpId":"east","autoAcknowledge":true},
                     {"receivingTcpId":"west","autoAcknowledge":true}]}}]})");
    stars["tcps"] = adaptation["tcps"];
    stars["lists"] = adaptation["lists"];
    config["starsConfiguration"] = stars;
    STARSPane pane(config, "position", "1E"), other(config, "position", "1W");
    QVERIFY(other.preferences().lists.contains("P1D"));
    const auto command = [&](QString key, QString text) {
      pane.key(key);
      for (auto ch : text) pane.key(QString(ch));
      pane.key("Enter");
      return pane.preview();
    };
    QVERIFY(pane.systemListText("P1D").isEmpty());
    QVERIFY(command("F13", "TE").isEmpty());
    QCOMPARE(pane.systemListText("P1D"), QStringList{"DTW DEP    AUTO"});
    pane.setCoordinationSettings(
        {{"autoAcknowledge", QJsonObject{{"P1D", false}}}});
    pane.applyPreferenceSnapshot({});
    QCOMPARE(pane.systemListText("P1D"), QStringList{"DTW DEP"});
    pane.setCoordinationSettings({});
    QCOMPARE(pane.systemListText("P1D"), QStringList{"DTW DEP    AUTO"});
    QVERIFY(command("F13", "P1D M*").isEmpty());
    QCOMPARE(pane.systemListText("P1D"), QStringList{"DTW DEP"});
    QVERIFY(command("F13", "TI").isEmpty());
    QVERIFY(pane.systemListText("P1D").isEmpty());
    QVERIFY(command("F7", "P1D 101").startsWith("ILL PARAM"));
    QVERIFY(command("F7", "P1D 3").isEmpty());
    pane.preferences().lists["P1D"].position = {.2, .3};
    auto pref = pane.preferenceSnapshot();
    pane.applyPreferenceSnapshot({});
    QCOMPARE(pane.preferences().lists["P1D"].lines, 7);
    pane.applyPreferenceSnapshot(pref);
    QCOMPARE(pane.preferences().lists["P1D"].lines, 3);
    QCOMPARE(pane.preferences().lists["P1D"].position, QPointF(.2, .3));

    const qint64 start = 1800000000;
    QTemporaryDir dir;
    auto delivery = [&](QString queue, int offset, QString body) {
      const auto stamp =
          QDateTime::fromSecsSinceEpoch(start + offset, QTimeZone::utc())
              .toString("yyyy-MM-ddTHH:mm:ss'Z'");
      return QJsonDocument(
                 QJsonObject{{"facility", queue == "N90" ? "N90" : "KDTW"},
                             {"version", 1},
                             {"writer", "test"},
                             {"sequence", offset},
                             {"receivedAt", stamp},
                             {"queue", queue},
                             {"encoding", "text"},
                             {"body", body}})
                 .toJson(QJsonDocument::Compact) +
             '\n';
    };
    auto indexed = [&](QString stream, const QByteArray& data) {
      const auto base = "smes/v1/" + stream;
      net::test::part(dir, start, 1, data, false, base);
      QDirIterator files(dir.filePath(base), {"*.zst"}, QDir::Files,
                         QDirIterator::Subdirectories);
      QFile file(files.next());
      QVERIFY(file.open(QIODevice::ReadWrite));
      const auto frame = file.readAll();
      QByteArray index(4096, ' ');
      qToLittleEndian<quint32>(0x184D2A50, index.data());
      qToLittleEndian<quint32>(4088, index.data() + 4);
      const auto json = QByteArray("{\"KDTW\":[4100,") +
                        QByteArray::number(frame.size()) + "]}";
      index.replace(8, json.size(), json);
      QVERIFY(file.seek(0));
      file.write(index + "skip" + frame);
    };
    const QString id =
        "<stid>87</stid><enhancedData><sfdpsGufi>flight</"
        "sfdpsGufi><departureAirport>KDTW</departureAirport></enhancedData>";
    indexed("SE", delivery("SE", 1,
                           "<SurfaceMovementEventMessage>" + id +
                               "<event>runwayin</event><runway>03L/21R</"
                               "runway></SurfaceMovementEventMessage>"));
    const auto report = [&](int seconds, int heading, int speed) {
      return delivery(
          "AT", seconds,
          QString("<asdexMsg><positionReport>%1<status><gbs>1</gbs></"
                  "status><flightId><aircraftId>TEST1</"
                  "aircraftId><mode3ACode>4321</mode3ACode></"
                  "flightId><flightInfo><fix>ABC</fix><wake>H</wake></"
                  "flightInfo><movement><heading>%2</heading><speed>%3</"
                  "speed></movement></positionReport></asdexMsg>")
              .arg(id)
              .arg(heading)
              .arg(speed));
    };
    indexed("AT", report(2, 90, 35) + report(3, 29, 25) + report(5, 29, 31));
    net::test::part(
        dir, start, 1,
        delivery(
            "N90", 0,
            "<TATrackAndFlightPlan><src>N90</src></TATrackAndFlightPlan>") +
            delivery(
                "N90", 70,
                QString(
                    "<TATrackAndFlightPlan><src>N90</src><record>"
                    "<track><trackNum>123</trackNum><mrtTime>%1</"
                    "mrtTime><status>active</status>"
                    "<lat>42.2</lat><lon>-83.3</lon><reportedBeaconCode>4321</"
                    "reportedBeaconCode></track>"
                    "<flightPlan><sfpn>21</sfpn><cps>1E</cps><acid>TEST1</"
                    "acid><type>P</"
                    "type><status>active</status></flightPlan>"
                    "<enhancedData><departureAirport>KDTW</"
                    "departureAirport><sfdpsGufi>flight</sfdpsGufi></"
                    "enhancedData></record></TATrackAndFlightPlan>")
                    .arg(QDateTime::fromSecsSinceEpoch(start + 70,
                                                       QTimeZone::utc())
                             .toString("yyyy-MM-ddTHH:mm:ss'Z'"))));
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(start, 300);
    QTRY_VERIFY(cache.ready());
    auto rows = [&](int second) {
      pane.updateTraffic(cache, (start + second) * 1000);
      return pane.systemListText("P1D").join(' ');
    };
    const auto flightList = [&] { return pane.systemListText("T").join(' '); };
    QTRY_VERIFY((rows(6), flightList().contains("TEST1")));
    rows(1);
    QVERIFY(!flightList().contains("TEST1"));
    QTRY_VERIFY((rows(6), flightList().contains("TEST1")));
    QVERIFY(rows(6).isEmpty());
    QVERIFY(!pane.radarTracks().contains("123"));
    const auto tab = pane.systemListText("T").last().left(2).trimmed();
    QVERIFY(!tab.isEmpty());
    QVERIFY(command("F7", "D" + tab).contains("TEST1"));
    pane.key("Escape");
    QTRY_VERIFY(rows(10).contains("TEST1"));
    QTRY_VERIFY(rows(10).contains("4321 H ABC"));
    QVERIFY(rows(10).contains(tab + "  TEST1"));
    QTRY_VERIFY((other.updateTraffic(cache, (start + 10) * 1000),
                 other.trafficCurrent()));
    QVERIFY(other.systemListText("P1D").isEmpty());
    QVERIFY(!other.systemListText("T").join(' ').contains("TEST1"));
    QVERIFY(rows(9).isEmpty());
    QTRY_VERIFY(rows(10).contains("TEST1"));
    QVERIFY(!rows(10).contains('+'));
    pane.setCoordinationSettings({});
    QVERIFY(!rows(10).contains('+'));
    QVERIFY(command("F13", "P1D A*").isEmpty());
    QVERIFY(!rows(10).contains('+'));
    QVERIFY(command("F13", "4321").isEmpty());
    QVERIFY(rows(10).contains('+'));
    QVERIFY(command("F13", "TEST1").startsWith("DUP CMD"));
    QTRY_VERIFY(rows(69).contains("TEST1"));
    QTRY_VERIFY((rows(70), pane.trafficCurrent()));
    QVERIFY(rows(70).isEmpty());
    QVERIFY(!flightList().contains("TEST1"));
    QVERIFY(rows(9).isEmpty());
    QTRY_VERIFY(rows(10).contains('+'));
    pane.setCoordinationSettings({{"inferDepartures", false}});
    pane.applyPreferenceSnapshot(pref);
    QVERIFY(rows(10).isEmpty());
    QVERIFY(!flightList().contains("TEST1"));

    // A facility can have a departure sector without a coordination channel.
    auto withoutChannel = config;
    auto noLists = stars;
    noLists.remove("lists");
    withoutChannel["starsConfiguration"] = noLists;
    STARSPane standalone(withoutChannel, "position", "1E");
    QVERIFY(standalone.departureLookaheadSeconds() >
            net::TaisCache::lookaheadSeconds);
    QTRY_VERIFY((standalone.updateTraffic(cache, (start + 8) * 1000),
                 standalone.systemListText("T").join(' ').contains("TEST1")));
    QVERIFY(standalone.systemListText("P1D").isEmpty());
    QCOMPARE(pane.departureLookaheadSeconds(),
             net::TaisCache::lookaheadSeconds);

    // TAIS-only lookahead across a five-minute boundary. A repeated report
    // of an already acquired flight must not create another list entry.
    QTemporaryDir radarOnly;
    const auto association = [&](int seconds, QString acid, QString type) {
      const auto stamp =
          QDateTime::fromSecsSinceEpoch(start + seconds, QTimeZone::utc())
              .toString("yyyy-MM-ddTHH:mm:ss'Z'");
      return delivery(
          "N90", seconds,
          QString(
              "<TATrackAndFlightPlan><src>N90</src><record>"
              "<track><trackNum>%1</trackNum><mrtTime>%2</"
              "mrtTime><status>active</status>"
              "<lat>42.2</lat><lon>-83.3</lon><reportedBeaconCode>4212</"
              "reportedBeaconCode></track>"
              "<flightPlan><sfpn>%1</sfpn><cps>1E</cps><acid>TEST%1</"
              "acid><type>%3</"
              "type><status>active</status>"
              "<exitFix>HHO</exitFix><ptdTime>0010</ptdTime></flightPlan>"
              "<enhancedData><departureAirport>KDTW</"
              "departureAirport><sfdpsGufi>flight%1</sfdpsGufi></enhancedData>"
              "</record></TATrackAndFlightPlan>")
              .arg(acid, stamp, type));
    };
    net::test::part(radarOnly, start, 1, association(245, "2", "P"));
    net::test::part(
        radarOnly, start + 300, 1,
        association(302, "2", "P") + association(305, "3", "A") +
            association(310, "4", "P") +
            association(311, "5", "P").replace("<cps>1E", "<cps>1W") +
            association(312, "6", "P").replace("<cps>1E</cps>", ""));
    net::TaisCache radarCache("N90", {radarOnly.path(), {}});
    radarCache.prepare(start + 250, 300);
    QTRY_VERIFY(radarCache.ready());
    STARSPane radarPane(config, "position", "1E");
    const auto upcoming = [&](int seconds) {
      radarPane.updateTraffic(radarCache, (start + seconds) * 1000);
      return radarPane.systemListText("P1D").join(' ');
    };
    QTRY_VERIFY(upcoming(250).contains("TEST4"));
    QVERIFY(upcoming(250).contains("HHO"));
    QVERIFY(!upcoming(250).contains("TEST2"));
    QVERIFY(!upcoming(250).contains("TEST3"));
    QVERIFY(!radarPane.radarTracks().contains("4"));
    QVERIFY(upcoming(249).isEmpty());
    QTRY_VERIFY(upcoming(309).contains("TEST4"));
    QVERIFY(upcoming(310).isEmpty());
    QVERIFY(!radarPane.systemListText("T").join(' ').contains("TEST4"));
    STARSPane west(config, "position", "1W");
    QTRY_VERIFY((west.updateTraffic(radarCache, (start + 305) * 1000),
                 west.systemListText("P1D").join(' ').contains("TEST5")));
    QVERIFY(!west.systemListText("P1D").join(' ').contains("TEST4"));
    QVERIFY(!west.systemListText("P1D").join(' ').contains("TEST6"));

    // An observed 1E can receive an idle 1W assignment through its CRC link.
    auto tcps = stars["tcps"].toArray();
    auto child = tcps[1].toObject();
    child["parentTcpId"] = "east";
    tcps[1] = child;
    stars["tcps"] = tcps;
    stars["automaticConsolidation"] = true;
    config["starsConfiguration"] = stars;
    STARSPane combined(config, "position", "1E");
    QTRY_VERIFY((combined.updateTraffic(radarCache, (start + 305) * 1000),
                 combined.systemListText("P1D").join(' ').contains("TEST5")));
    QVERIFY(!combined.systemListText("P1D").join(' ').contains("TEST6"));
  }
  void setupAndTools() {
    auto config = configuration();
    config["facility"] = "SETUP";
    auto adaptation = config["starsConfiguration"].toObject(),
         area = adaptation["areas"].toArray()[0].toObject();
    area["ssaAirports"] = QJsonArray{"JFK"};
    area["underlyingAirports"] = QJsonArray{"JFK"};
    area["towerListConfigurations"] =
        QJsonArray{QJsonObject{{"airportId", "JFK"}, {"range", 100}}};
    adaptation["areas"] = QJsonArray{
        area, QJsonObject{{"id", "other"}, {"ssaAirports", QJsonArray{"EWR"}}}};
    config["starsConfiguration"] = adaptation;
    STARSPane pane(config, "position", "2A");
    const auto command = [&](QString text) {
      pane.key("F7");
      for (auto ch : text) pane.key(QString(ch));
      pane.key("Enter");
      return pane.preview();
    };
    QCOMPARE(command("P2"), "ILL FNCT\nFP\n2");
    QVERIFY(command("TC 0").startsWith("ILL PARAM"));
    QVERIFY(command("TC1").startsWith("FORMAT"));
    QVERIFY(command("P1 101").startsWith("ILL PARAM"));
    QVERIFY(command("TL 2").startsWith("FORMAT"));
    QVERIFY(command("P1 1").isEmpty());
    QVERIFY(command("TC").isEmpty());
    QVERIFY(command("TL").isEmpty());
    pane.setAltimeters({{"KEWR", {2991, 10000}}, {"KJFK", {2998, 10000}}},
                       10000);
    QCOMPARE(pane.systemListText("TL"),
             QStringList({"ALTIMETER", "0  EWR 29.91A", "1  JFK 29.98A"}));
    QCOMPARE(pane.altimeterStations(), QStringList{"KJFK"});
    const QSizeF size(1400, 900);
    const auto click = [&](QPointF pos) {
      pane.press(pos, size);
      pane.release(pos, size);
    };
    const QPointF location(350, 450);
    const auto move = [&](QString id) {
      pane.key("F7");
      for (auto ch : id) pane.key(QString(ch));
      pane.press(location, size);
      pane.release(id == "TQ" ? location : QPointF(450, 550), size);
      QVERIFY(pane.preview().isEmpty());
      QCOMPARE(pane.preferences().lists[id].position, QPointF(.25, .5));
    };
    move("S");
    move("TM");
    QVERIFY(command("TX").isEmpty());
    QCOMPARE(pane.list(), STARSPane::List::Geographic);
    pane.toggleList(STARSPane::List::Current);
    QVERIFY(command("TX").isEmpty());
    QCOMPARE(pane.list(), STARSPane::List::None);
    move("TX");
    QCOMPARE(pane.list(), STARSPane::List::Current);
    QVERIFY(command("TO").isEmpty());
    QVERIFY(pane.preferences().lists["TQ"].visible);
    QVERIFY(command("TO").isEmpty());
    QVERIFY(!pane.preferences().lists["TQ"].visible);
    move("TQ");
    QVERIFY(pane.preferences().lists["TQ"].visible);
    QVERIFY(command("TM").startsWith("FORMAT"));
    QVERIFY(command("TQ").startsWith("FORMAT"));
    pane.key("F7");
    pane.key("T");
    click({350, 450});
    QCOMPARE(pane.preferences().lists["T"].position, QPointF(.25, .5));
    const auto saved = pane.preferenceSnapshot();
    command("K");
    QCOMPARE(pane.preferences().lists["T"].position, QPointF(.05, .35));
    pane.applyPreferenceSnapshot(saved);
    QCOMPARE(pane.preferences().lists["T"].position, QPointF(.25, .5));
    for (const QString id : {"S", "TM", "TX", "TQ"})
      QCOMPARE(pane.preferences().lists[id].position, QPointF(.25, .5));
    QCOMPARE(pane.list(), STARSPane::List::Current);
    QCOMPARE(command("DL"), "\nFD\n");
    QCOMPARE(pane.preferences().dwell, 2);
    pane.key("I");
    pane.key("Enter");
    QCOMPARE(pane.preferences().dwell, 0);
    pane.key("E");
    pane.key("Enter");
    QCOMPARE(pane.preferences().dwell, 1);
    pane.key("F7");
    pane.key("D");
    pane.key("*");
    click(pane.screen({-74, 40}, size));
    QCOMPARE(pane.preview().trimmed(), "40 00 00/74 00 00");
    pane.key("Escape");
    QVERIFY(pane.preview().isEmpty());
    pane.key("F7");
    pane.key("D");
    pane.key("*");
    pane.key("X");
    click(pane.screen({-74, 40}, size));
    QVERIFY(pane.preview().startsWith("FORMAT"));
    pane.key("Escape");

    const QString iso = "2026-11-21T16:44:00Z";
    const auto sec = QDateTime::fromString(iso, Qt::ISODate).toSecsSinceEpoch();
    const auto record = [&](QString key, QString acid, QString lon, QString vx,
                            QString extra) {
      const auto track =
          lon.isEmpty()
              ? QString{}
              : QString(
                    "<track><trackNum>%1</trackNum><status>active</"
                    "status><mrtTime>%2</mrtTime>"
                    "<lat>40</lat><lon>%3</lon><vx>%4</vx><vy>0</"
                    "vy><reportedAltitude>2200</reportedAltitude></track>")
                    .arg(key, iso, lon, vx);
      return "<record>" + track + "<flightPlan><sfpn>" + key + "</sfpn><acid>" +
             acid +
             "</acid><airport>KJFK</airport>"
             "<type>A</type><acType>B738</acType><cps>2A</"
             "cps><assignedBeaconCode>1234</assignedBeaconCode>"
             "<requestedAltitude>17000</requestedAltitude>" +
             extra + "</flightPlan></record>";
    };
    const auto rows =
        record("1", "EAST", "-74.1", "150",
               "<lld>W</lld><category>F</category><ECID>00P</"
               "ECID><ptdTime>0012</ptdTime>") +
        record("2", "WEST", "-73.9", "-150", "") +
        record("3", "SUSP", "", "",
               "<suspended>true</suspended><ptdTime>2359</ptdTime>")
            .replace("<type>A", "<type>P") +
        record("4", "PENDING", "", "", "<flightRules>VFR</flightRules>")
            .replace("<record>",
                     "<record><track><pseudo>true</pseudo><lat>40</"
                     "lat><lon>-74</lon></track>") +
        record("6", "OUTSIDE", "", "", "")
            .replace("<record>",
                     "<record><track><pseudo>true</pseudo><lat>40</"
                     "lat><lon>-90</lon></track>") +
        record("5", "FAR", "-80", "0", "");
    const auto envelope =
        QJsonDocument(
            QJsonObject{{"facility", "N90"},
                        {"version", 1},
                        {"writer", "test"},
                        {"sequence", 1},
                        {"receivedAt", iso},
                        {"queue", "N90"},
                        {"root", "TATrackAndFlightPlan"},
                        {"encoding", "text"},
                        {"body", "<TATrackAndFlightPlan><src>N90</src>" + rows +
                                     "</TATrackAndFlightPlan>"}})
            .toJson(QJsonDocument::Compact) +
        '\n';
    auto later = QJsonDocument::fromJson(envelope).object();
    later["sequence"] = 2;
    later["receivedAt"] = "2026-11-21T16:44:10Z";
    later["body"] =
        "<TATrackAndFlightPlan><src>N90</src>" +
        record("7", "ALPHA", "", "", "<flightRules>VFR</flightRules>") +
        record("1", "EAST", "", "", "<ECID>123</ECID>") +
        "</TATrackAndFlightPlan>";
    QTemporaryDir dir;
    net::test::part(
        dir, sec - 240, 1,
        envelope + QJsonDocument(later).toJson(QJsonDocument::Compact) + '\n');
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(sec, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    net::Traffic reference;
    const auto tick = [&](qint64 ms) {
      pane.updateTraffic(cache, ms);
      reference.advance(cache, ms);
    };
    QTRY_VERIFY((tick(sec * 1000),
                 pane.trafficInitialized() && reference.initialized()));
    QCOMPARE(pane.systemListText("TQ"), QStringList{"MCI SUPPRESSION"});
    QCOMPARE(pane.systemListText("TM"), QStringList{"LA/CA/MCI"});
    QVERIFY(pane.systemListText("TC").join(' ').contains("SUSP    S 1234 NT"));
    QVERIFY(pane.systemListText("T").join(' ').contains("PENDING"));
    QVERIFY(pane.systemListText("TV").join(' ').contains("PENDING"));
    QVERIFY(
        pane.systemListText("T").filter("PENDING").value(0).contains("XXX"));
    QVERIFY(
        pane.systemListText("T").filter("OUTSIDE").value(0).contains("OR "));
    QCOMPARE(pane.systemListText("T").filter("PENDING").value(0).left(2),
             pane.systemListText("TV").last().left(2));
    pane.setVfrList(
        {{"title", "VFR ARRIVALS"}, {"include", "Departures"}, {"x", 25}});
    QCOMPARE(pane.systemListText("TV"), QStringList{"VFR ARRIVALS"});
    QCOMPARE(pane.preferences().lists["TV"].position.x(), .25);
    pane.setVfrList({{"showTitle", false},
                     {"numbers", false},
                     {"marks", false},
                     {"beacon", false}});
    QCOMPARE(pane.systemListText("TV"), QStringList{"PENDING"});
    pane.setVfrList({});
    QCOMPARE(pane.systemListText("P1"),
             QStringList({"JFK TOWER", "MORE: 1/2", "WEST    B738"}));
    auto point = [&](QString id) {
      return pane.screen(*reference.tracks()[id].report.location, size);
    };
    const auto draw = [&] {
      Fonts fonts;
      renderer::CmdBuffer buffer;
      pane.draw(buffer, fonts, 1400, 900, 1400, 900, 0);
      return buffer;
    };
    const auto f7click = [&](QString cmd, QPointF pos) {
      pane.key("F7");
      for (auto c : cmd) pane.key(QString(c));
      click(pos);
    };
    const auto target = point("1");
    f7click("Z", target);
    const auto info = pane.preview();
    QVERIFY2(info.startsWith("TK:1 HD:"), qPrintable(info));
    QVERIFY(info.endsWith("SF/E/T/A:1/00P//EAST"));
    QCOMPARE(command("ZEAST"), info);
    QVERIFY(command("ZWEST").endsWith("SF/E/T/A:2///WEST"));
    QVERIFY(command("ZPENDING").startsWith("ILL TRK"));
    QVERIFY(command("Z1234").startsWith("ILL TRK"));
    QVERIFY(command("DSUSP").contains("P2359 R170"));
    f7click("D", target);
    QVERIFY(pane.preview().startsWith("EAST B738/F 1234 2A"));
    QVERIFY(pane.preview().contains("A0012 KJFK"));
    QVERIFY(!pane.preview().contains("00P"));
    pane.key("Enter");
    QVERIFY(pane.preview().isEmpty());
    QVERIFY(command("DPENDING").startsWith("PENDING B738"));
    const auto number =
        pane.systemListText("T").filter("PENDING").first().left(2).trimmed();
    QVERIFY(command("D" + number).startsWith("PENDING B738"));
    const auto duplicate = command("D1234");
    QVERIFY(duplicate.contains("[1234]"));
    QVERIFY(duplicate.endsWith("MORE"));
    pane.key("Enter");
    QVERIFY(pane.preview() != duplicate);
    QVERIFY(command("DUNKNOWN").startsWith("NO FLIGHT"));
    pane.key("Escape");
    const auto direction = [&](QString id) {
      return pane.trackDatablock(reference.tracks()[id]).direction;
    };
    pane.preferences().leaderDirection = 2;
    QCOMPARE(direction("1"), 2);
    pane.toggleTaisLeaderDirection();
    QCOMPARE(direction("1"), 6);
    QCOMPARE(direction("2"), 2);
    pane.key("1");
    click(target);
    QCOMPARE(direction("1"), 5);
    QVERIFY(pane.preview().isEmpty());
    f7click("L9", target);
    click(point("2"));
    QCOMPARE(direction("1"), 1);
    QCOMPARE(direction("2"), 1);
    f7click("L5", target);
    QCOMPARE(direction("1"), 6);
    QCOMPARE(direction("2"), 1);
    pane.key("Escape");
    pane.toggleTaisLeaderDirection();
    QCOMPARE(direction("1"), 2);
    pane.hover(target);
    draw();
    QCOMPARE(pane.trackDatablock(reference.tracks()["1"]).symbolColor.r,
             pane.palette().PositionSymbolOwned.r);
    pane.key("End");
    click(target);
    click(target);
    QVERIFY(pane.preview().startsWith("DUP TRK"));
    click(point("2"));
    QVERIFY(pane.preview().isEmpty());
    const auto withMin = draw();
    pane.key("End");
    pane.key("Enter");
    const auto withoutMin = draw();
    QVERIFY(withMin.commands().size() > withoutMin.commands().size());
    f7click("R", target);
    QVERIFY(pane.preview().startsWith("\nFR"));
    pane.preferences().ptlAll = true;
    click(target);
    QVERIFY(pane.preview().startsWith("ILL TRK"));
    f7click("RAE", target);
    QVERIFY(pane.preview().isEmpty());
    const auto phase = sec * 1000 + (5500 - sec * 1000 % 6000 + 6000) % 6000;
    tick(phase);
    QVERIFY(
        pane.trackDatablock(reference.tracks()["1"]).rows[3].contains("R170"));
    f7click("RAI", target);
    QVERIFY(
        !pane.trackDatablock(reference.tracks()["1"]).rows[3].contains("R170"));

    const auto altitudeRow = [&] {
      return pane.trackDatablock(reference.tracks()["1"]).rows[3];
    };
    const auto editAltitude = [&](QString entry) {
      pane.key("Escape");
      for (auto ch : entry) pane.key(QString(ch));
      click(target);
      return pane.preview();
    };
    QVERIFY(command("RAE").isEmpty());
    QVERIFY(altitudeRow().contains("R170"));
    STARSPane peer(config, "position", "2B");
    QTRY_VERIFY(
        (peer.updateTraffic(cache, phase), peer.radarTracks().contains("1")));
    peer.preferences().quickLook.insert("ALL", true);
    peer.preferences().requestedAltitude = true;
    const auto peerRow = [&] {
      return peer.trackDatablock(reference.tracks()["1"]).rows[3];
    };
    QVERIFY(peerRow().contains("R170"));
    for (auto ch : QStringLiteral("++000")) peer.key(QString(ch));
    const auto peerTarget =
        peer.screen(*peer.radarTracks()["1"].report.location, size);
    peer.press(peerTarget, size);
    peer.release(peerTarget, size);
    QVERIFY2(peer.preview().startsWith("ILL TRK"), qPrintable(peer.preview()));
    QVERIFY(editAltitude("++00").startsWith("FORMAT"));
    QVERIFY(altitudeRow().contains("R170"));
    QVERIFY(editAltitude("++000").isEmpty());
    QVERIFY(!altitudeRow().contains("R170"));
    QVERIFY(!peerRow().contains("R170"));
    QVERIFY(command("RAE").isEmpty());
    QVERIFY(!altitudeRow().contains("R170"));
    f7click("RAE", target);
    QVERIFY(pane.preview().startsWith("ILL FNCT"));
    QVERIFY(command("RAI").isEmpty());
    QVERIFY(editAltitude("++220").isEmpty());
    QVERIFY(altitudeRow().contains("R220"));
    QVERIFY(peerRow().contains("R220"));
    f7click("RAI", target);
    QVERIFY(!altitudeRow().contains("R220"));
    QVERIFY(peerRow().contains("R220"));
    f7click("RA", target);
    QVERIFY(altitudeRow().contains("R220"));
    auto other = reference.tracks()["1"];
    other.report.plan->requestedAltitude = 19000;
    QVERIFY(peer.trackDatablock(other).rows[3].contains("R190"));
    other.report.plan->requestedAltitude = 17000;
    other.report.plan->sfpn = "42";
    QVERIFY(!pane.trackDatablock(other).rows[3].contains("R220"));

    QCOMPARE(command("ZEAST"), info);
    QTRY_VERIFY((tick((sec + 11) * 1000),
                 pane.systemListText("TV").join(' ').contains("ALPHA")));
    QVERIFY(pane.preview().endsWith("SF/E/T/A:1/123//EAST"));
    pane.preferences().lists["TV"].lines = 10;
    QJsonObject list{{"showTitle", false},
                     {"numbers", false},
                     {"marks", false},
                     {"beacon", false}};
    pane.setVfrList(list);
    const auto displayedAcids = [&] {
      QStringList acids;
      for (const auto& line : pane.systemListText("TV"))
        acids.append(line.trimmed());
      return acids;
    };
    QCOMPARE(displayedAcids(), QStringList({"ALPHA", "PENDING"}));
    list["sort"] = "Entry Time";
    pane.setVfrList(list);
    QCOMPARE(displayedAcids(), QStringList({"PENDING", "ALPHA"}));
    list["order"] = "Bottom-Up";
    pane.setVfrList(list);
    QCOMPARE(displayedAcids(), QStringList({"ALPHA", "PENDING"}));
    pane.preferences().lists["TV"].position = {.4, .6};
    pane.setVfrList({{"x", 20}});
    QCOMPARE(pane.preferences().lists["TV"].position, QPointF(.4, .6));
    const auto last = pane.preview();
    tick((sec + 35) * 1000);
    QCOMPARE(pane.preview(), last);
    tick(sec * 1000);
    QVERIFY(pane.preview().isEmpty());
  }

  void restrictionCommands() {
    auto cfg = configuration();
    cfg["facility"] = "RESTR";
    cfg["dodOnly"] = true;
    STARSPane pane(cfg, "position"), other(cfg, "position");
    const auto entry = [&](STARSPane& p, const QString& text,
                           bool function = true) {
      if (function) p.key("F12");
      for (auto c : text) p.key(QString(c));
      p.key("Enter");
      return p.preview();
    };
    const auto click = [&](QPointF xy) {
      pane.press(xy, {1000, 900});
      pane.release(xy, {1000, 900});
    };
    for (auto p : {&pane, &other}) {
      p->key("F7");
      for (auto c : QString("TRA")) p->key(QString(c));
      p->key("Enter");
    }
    QVERIFY(entry(pane, "C3.5 TEST.AREA +*2 400000N/0740000W").isEmpty());
    QCOMPARE(other.systemListText("TRA")[1], ">1   TEST AREA");
    QVERIFY(entry(pane, "1I").isEmpty());
    QVERIFY(pane.systemListText("TRA")[1].startsWith(' '));
    QVERIFY(other.systemListText("TRA")[1].startsWith('>'));
    QVERIFY(entry(pane, "1E").isEmpty());
    QVERIFY(entry(pane, "1T").isEmpty());
    QVERIFY(entry(pane, "1T `").isEmpty());
    QVERIFY(entry(pane, "1").isEmpty());
    QVERIFY(entry(pane, "1TA.NEW.NAME").isEmpty());
    QCOMPARE(other.systemListText("TRA")[1], ">1   A NEW NAME");
    QVERIFY(entry(pane, "1* JFK").isEmpty());
    QVERIFY(entry(pane, "1T*").contains("RESTR AREA"));
    pane.key("+");
    pane.key("Enter");
    QVERIFY(pane.preview().isEmpty());
    pane.key("F12");
    pane.key("P");
    click({490, 440});
    click({550, 440});
    QVERIFY(entry(pane, ". +", false).startsWith("ILL FNCT - MIN 3 VERTICES"));
    pane.key("Escape");
    pane.key("F12");
    pane.key("P");
    click({490, 440});
    click({550, 440});
    click({500, 510});
    entry(pane, "POLYGON +*3", false);
    click({505, 470});
    QCOMPARE(other.systemListText("TRA")[2], ">2   POLYGON");
    renderer::CmdBuffer cb;
    Fonts fonts;
    pane.draw(cb, fonts, 1000, 900, 2000, 1800, 0);
    QVERIFY(std::any_of(
        cb.commands().begin(), cb.commands().end(), [](const auto& c) {
          return c.mode == renderer::DrawMode::StippleRestrictionAreaHighDPI;
        }));
    QVERIFY(entry(other, "2DEL").isEmpty());
    QCOMPARE(pane.systemListText("TRA").size(), 2);
    QVERIFY(entry(pane, "1DEL").isEmpty());
    QVERIFY(entry(other, "1").startsWith("ILL GEO ID"));
    QVERIFY(entry(pane, "C126 .").startsWith("ILL RANGE"));
    QVERIFY(entry(pane, "GNOTICE 400000N/0740000W").isEmpty());
    QCOMPARE(other.systemListText("TRA")[1], ">1   NOTICE");
    entry(pane, "A JFK");
    entry(pane, "CAMRN", false);
    entry(pane, "OPEN.LINE", false);
    click({450, 450});
    QCOMPARE(other.systemListText("TRA")[2], ">2   OPEN LINE");
    QVERIFY(entry(pane, "2* 400001N/0740000W").isEmpty());
    QVERIFY(entry(pane, "2T").isEmpty());
    const auto local = pane.preferenceSnapshot();
    QVERIFY(entry(pane, "2I").isEmpty());
    pane.applyPreferenceSnapshot(local);
    QVERIFY(pane.systemListText("TRA")[2].startsWith('>'));
    QVERIFY(entry(pane, "2T `").isEmpty());
    QVERIFY(entry(pane, "2T `").startsWith("FORMAT"));
    QVERIFY(entry(pane, "2DEL").isEmpty());
    QVERIFY(entry(pane, "1DEL").isEmpty());
    auto civilConfig = cfg;
    civilConfig["dodOnly"] = false;
    STARSPane civil(civilConfig, "position");
    QVERIFY(entry(pane, "GTEST JFK").isEmpty());
    QVERIFY(entry(civil, "1T*").startsWith("ILL FNCT"));
    QVERIFY(entry(pane, "1DEL").isEmpty());
  }

  void replayConsolidation() {
    const auto config =
        parseJson(readCompressedResource(":/resources/config/N90.json.zst"));
    STARSPane parent(config, "", "2K"), child(config, "", "2A");
    parent.preferences().ssaFields =
        child.preferences().ssaFields = {"CON/CPL"};
    const auto line = [](const STARSPane& pane) {
      for (const auto& row : pane.ssaRows())
        for (const auto& field : row)
          if (field.text.contains(" CON: ")) return field.text;
      return QString{};
    };
    QVERIFY(line(parent).isEmpty());
    const auto start =
        QDateTime::fromString("2026-11-21T16:40:00Z", Qt::ISODate);
    const auto sec = start.toSecsSinceEpoch();
    const auto report = [&](int offset, QString tcp, bool pending) {
      const auto stamp = start.addSecs(offset).toString(Qt::ISODate);
      const auto body =
          QString(
              "<TATrackAndFlightPlan><src>N90</src><record>"
              "<track><trackNum>1</trackNum><status>active</"
              "status><mrtTime>%1</mrtTime>"
              "<lat>39</lat><lon>-79</lon></track><flightPlan><sfpn>1</sfpn>"
              "<acid>TEST1</acid><cps>%2</cps>%3</flightPlan></record></"
              "TATrackAndFlightPlan>")
              .arg(stamp, tcp, pending ? "<ocr>PENDING</ocr>" : "");
      return QJsonDocument(QJsonObject{{"version", 1},
                                       {"facility", "N90"},
                                       {"writer", "test"},
                                       {"sequence", offset},
                                       {"receivedAt", stamp},
                                       {"queue", "N90"},
                                       {"root", "TATrackAndFlightPlan"},
                                       {"encoding", "text"},
                                       {"body", body}})
                 .toJson(QJsonDocument::Compact) +
             '\n';
    };
    QTemporaryDir dir;
    net::test::part(dir, sec, 1,
                    report(0, "2K", false) + report(2, "2A", true) +
                        report(4, "2A", false));
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(sec, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    const auto tick = [&](int offset) {
      parent.updateTraffic(cache, (sec + offset) * 1000);
      child.updateTraffic(cache, (sec + offset) * 1000);
    };
    const QString combined = "2K CON: 2K 2A 2E 2G 2J 2M 3B 3H 3I +";
    QTRY_COMPARE((tick(0), line(parent)), combined);
    QVERIFY(line(child).isEmpty());
    QTRY_VERIFY((tick(2), child.trafficInitialized()));
    QCOMPARE(line(parent), combined);
    QVERIFY(line(child).isEmpty());
    QTRY_COMPARE((tick(4), line(child)), "2A CON: 2A");
    QTRY_VERIFY((tick(4), !line(parent).contains(" 2A")));
    QTRY_COMPARE((tick(2), line(parent)), combined);
    QTRY_VERIFY((tick(2), child.trafficInitialized() && line(child).isEmpty()));
    parent.preferences().ssaFields.clear();
    QVERIFY(line(parent).isEmpty());
    parent.preferences().ssaFields = {"CON/CPL"};
    tick(300);
    QVERIFY(line(parent).isEmpty());
  }

  void crdaControls() {
    const auto config =
        parseJson(readCompressedResource(":/resources/config/N90.json.zst"));
    auto adaptation = config["starsConfiguration"].toObject();
    Crda engine;
    engine.configure(adaptation["rpcs"].toArray());
    QVERIFY(!engine.pairs.isEmpty());
    const auto& pair = engine.pairs[0];
    const auto& r = pair.runway[0];
    QString output;
    QVERIFY(engine.command("NEWR1T", output).isEmpty());
    QCOMPARE(output, "EWR 22L/11 ENABLED");
    QCOMPARE(engine.command("NEWR 22L B", output, 50), "CAPACITY-MAX MAPS");
    QVERIFY(engine.command("NEWR22L B", output).isEmpty());
    QCOMPARE(engine.boundaryCount(), 1);
    QVERIFY(engine.command("N22L B", output, 50).isEmpty());
    auto ambiguous = engine;
    auto second = pair;
    second.airport = "JFK";
    ambiguous.pairs.append(second);
    QCOMPARE(ambiguous.command("N22L B", output), "FORMAT");
    QVERIFY(ambiguous.command("NJFK 22L B", output).isEmpty());
    QCOMPARE(ambiguous.boundaryCount(), 1);
    QVERIFY(engine.command("NEWR 22L B", output).isEmpty());
    QVERIFY(engine.command("NLEWR22L8", output).isEmpty());
    QCOMPARE(pair.control[0].direction, 0);
    QVERIFY(pair.control[0].boundary);
    const auto pos = Crda::offset(r.target, 10, r.heading + 180,
                                  Crda::scaleAt(r.target.y()), 0);
    net::RadarTrack t;
    t.report.plan.emplace();
    t.report.location = pos;
    t.report.altitude = 2000;
    const auto heading = math::toRadians(r.heading);
    t.report.velocity = QPointF(std::sin(heading), std::cos(heading)) * 150;
    t.report.speed = 150;
    auto ghost = engine.ghost(t, 0, {});
    QVERIFY(ghost);
    QCOMPARE(ghost->symbol, pair.tie);
    QVERIFY(std::abs(radar::distanceNM(r.image, ghost->position) - 10.5) < .05);
    t.report.altitude = 40000;
    QVERIFY(!engine.ghost(t, 0, {}));
    engine.command("N*ALL", output);
    QVERIFY(engine.ghost(t, 0, {}));
    engine.command("N", output);
    QVERIFY(!engine.ghost(t, 0, {}));
    QCOMPARE(engine.command("NEWR1S", output), "ILL FNCT - CRDA OFF");
    engine.command("N", output);
    QVERIFY(!engine.enabled());
    QCOMPARE(engine.command("NLZZZ22L8", output), "FORMAT");
    QCOMPARE(engine.command("NEWR1S", output), QString{});
    QVERIFY(engine.command("NEWR22LI", output).isEmpty());
    QCOMPARE(output, "EWR 22L GHOSTING DISABLED");
    QVERIFY(!engine.enabled());
    QVERIFY(!engine.ghost(t, 0, {}));
    QVERIFY(engine.command("NEWR22L", output).isEmpty());
    QCOMPARE(output, "EWR 22L GHOSTING ENABLED");
    QCOMPARE(pair.mode, QChar('S'));
    QVERIFY(engine.ghost(t, 0, {}));
    QVERIFY(engine.command("NEWR22L L", output).isEmpty());
    QVERIFY(pair.control[0].lines);
    QCOMPARE(engine.command("NLEWR22L5", output), "FORMAT");
    QVERIFY(engine.command("NEWR1D", output).isEmpty());
    QVERIFY(!engine.enabled());
    QVERIFY(!pair.control[0].lines);
    STARSPane pane(config, "01GAPSKE7VB3ZEB57HJRA0VH8D", "2A");
    pane.key("F7");
    for (auto c : QString("NEWR1T")) pane.key(QString(c));
    pane.key("Enter");
    QCOMPARE(pane.preview().trimmed(), "EWR 22L/11 ENABLED");
    QVERIFY(pane.preferences().lists["TN"].visible);

    const auto vertices = [&] {
      renderer::CmdBuffer frame;
      pane.draw(frame, Fonts{}, 1400, 900, 1400, 900, 0);
      return frame.points().size();
    };
    const auto toggle = [&](QString text) {
      pane.key("F7");
      for (auto ch : text) pane.key(QString(ch));
      pane.key("Enter");
    };
    const auto before = vertices();
    toggle("NEWR 22L B");
    QVERIFY(vertices() > before);
    toggle("N22L B");
    QCOMPARE(vertices(), before);

    // Exercise the radar hit test at the displayed image, using the same real
    // RPC with a single qualifying recorded target ten miles from the EWR
    // threshold.
    const auto mag = radar::magneticVariationAt(pane.center());
    const auto parent = Crda::offset(r.target, 10, r.heading + 180,
                                     Crda::scaleAt(r.target.y()), mag);
    const auto trueHeading = math::toRadians(r.heading - mag);
    const QString stamp = "2026-11-21T16:44:00Z";
    const auto sec =
        QDateTime::fromString(stamp, Qt::ISODate).toSecsSinceEpoch();
    const auto body =
        QString(
            "<TATrackAndFlightPlan><src>N90</src><record><track><trackNum>4</"
            "trackNum>"
            "<mrtTime>%1</mrtTime><status>active</status><lat>%2</lat><lon>%3</"
            "lon><vx>%4</vx><vy>%5</vy>"
            "<reportedAltitude>2000</"
            "reportedAltitude><reportedBeaconCode>1234</reportedBeaconCode></"
            "track>"
            "<flightPlan><sfpn>40</sfpn><acid>TEST42</acid><acType>B738</"
            "acType><eqptSuffix>L</eqptSuffix>"
            "<cps>2A</cps></flightPlan></record></TATrackAndFlightPlan>")
            .arg(stamp)
            .arg(parent.y(), 0, 'f', 7)
            .arg(parent.x(), 0, 'f', 7)
            .arg(std::sin(trueHeading) * 150)
            .arg(std::cos(trueHeading) * 150);
    const auto delivery =
        QJsonDocument(QJsonObject{{"facility", "N90"},
                                  {"version", 1},
                                  {"writer", "test"},
                                  {"sequence", 1},
                                  {"receivedAt", stamp},
                                  {"queue", "N90"},
                                  {"root", "TATrackAndFlightPlan"},
                                  {"encoding", "text"},
                                  {"body", body}})
            .toJson(QJsonDocument::Compact) +
        '\n';
    QTemporaryDir dir;
    net::test::part(dir, sec - 240, 1, delivery);
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(sec, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    QTRY_VERIFY(
        (pane.updateTraffic(cache, sec * 1000), pane.trafficInitialized()));
    const QSizeF size(1400, 900);
    Fonts fonts;
    const auto draw = [&] {
      renderer::CmdBuffer cb;
      pane.draw(cb, fonts, 1400, 900, 1400, 900, 0);
    };
    const auto designate = [&](QString cmd, QPointF xy) {
      pane.key("F7");
      for (auto c : cmd) pane.key(QString(c));
      pane.press(xy, size);
      pane.release(xy, size);
      return pane.preview().section('\n', 0, 0);
    };
    const auto image =
        Crda::offset(r.image, 10 + r.tieOffset, r.imageHeading + 180,
                     Crda::scaleAt(r.target.y()), mag);
    const auto ghostPixel = pane.screen(image, size),
               parentPixel = pane.screen(parent, size);
    draw();
    QCOMPARE(designate("N*", ghostPixel), "TEST42 B738/L 1234 2A");
    QVERIFY(designate("N", ghostPixel).isEmpty());
    draw();
    QCOMPARE(designate("N*", ghostPixel), "NO TRK");
    QVERIFY(designate("N", parentPixel).isEmpty());
    draw();
    QCOMPARE(designate("N*", ghostPixel), "TEST42 B738/L 1234 2A");
  }

  void jfkDepartureQuickLook() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_ANA159"))
      QSKIP("Requires November 22 N90 recording");
    const auto ms = QDateTime::fromString("2026-11-22T06:50:00Z", Qt::ISODate)
                        .toMSecsSinceEpoch();
    net::TaisCache cache("N90");
    cache.prepare(ms / 1000, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
    net::Traffic traffic;
    QTRY_VERIFY((traffic.advance(cache, ms), traffic.initialized()));
    const auto track = traffic.tracks().value("1867");
    QVERIFY(track.report.location && track.report.plan);
    QCOMPARE(track.report.plan->acid, "ANA159");
    QCOMPARE(track.owner, "5H");
    QVERIFY(track.pending);
    QCOMPARE(track.report.plan->cps, "C");
    STARSPane pane("N90/01GAPSKE7VB3ZEB57HJRA0VH8D", "2A");
    QTRY_VERIFY((pane.updateTraffic(cache, ms), pane.trafficInitialized()));
    const QSizeF size(1200, 900);
    const auto pos = pane.screen(*track.report.location, size);
    QVERIFY(!pane.trackDatablock(track).full);
    pane.press(pos, size);
    pane.release(pos, size);
    QVERIFY(pane.trackDatablock(track).full);
    QCOMPARE(pane.trackDatablock(track).rows[2], "ANA159");
    pane.press(pos, size);
    pane.release(pos, size);
    QVERIFY(!pane.trackDatablock(track).full);
  }
  void atpaRecording() {
    // Opt-in playback integration. Supply an N90 instant whose 30-second seed
    // contains an approach pair.
    const auto time = QDateTime::fromString(
        qEnvironmentVariable("STARS_TEST_N90_ATPA"), Qt::ISODate);
    if (!time.isValid()) QSKIP("Requires an N90 approach recording");
    const auto ms = time.toMSecsSinceEpoch();
    net::TaisCache cache("N90");
    cache.prepare(ms / 1000, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY_WITH_TIMEOUT(cache.ready(), 60000);
    net::Traffic traffic;
    QTRY_VERIFY((traffic.advance(cache, ms), traffic.initialized()));
    const auto cfg =
        parseJson(readCompressedResource(":/resources/config/N90.json.zst"));
    Atpa atpa;
    atpa.configure(cfg["starsConfiguration"].toObject(), "TEST/RECORDING", {});
    atpa.update(traffic.tracks(), true);
    int paired = 0, weighted = 0;
    QString owner;
    for (auto it = atpa.pairs().cbegin(); it != atpa.pairs().cend(); ++it) {
      if (!it->lead.isEmpty()) ++paired;
      if (it->minimum > 0) {
        ++weighted;
        if (owner.isEmpty()) owner = traffic.tracks()[it.key()].owner;
      }
    }
    qInfo() << "N90 tracks, volume members, trailing tracks, weighted pairs:"
            << traffic.tracks().size() << atpa.pairs().size() << paired
            << weighted << "test TCP" << owner;
    QVERIFY(weighted > 0);
    QVERIFY(!owner.isEmpty());
    STARSPane pane(cfg, {}, owner);
    auto palette = pane.palette();
    const renderer::RGB custom{.123f, .357f, .789f};
    palette.TerminalProximityAlert = palette.ATPAWarning = palette.ATPAAlert =
        custom;
    pane.setPalette(palette);
    pane.preferences().brightness.lines = 100;
    pane.preferences().brightness.fullDatablocks = 100;
    pane.preferences().atpaMonitorCones = true;
    QTRY_VERIFY((pane.updateTraffic(cache, ms), pane.trafficInitialized()));
    pane.preferences().ssaFields = {"STATUS"};
    QCOMPARE(pane.ssaRows().front().front().text, "OK/OK/NA");
    const QSizeF size(1280, 800);
    int readouts = 0;
    pane.key("F7");
    pane.key("B");
    for (const auto& t : traffic.tracks()) {
      if (!t.report.plan || t.report.plan->acid.isEmpty() ||
          t.report.beacon.size() != 4 ||
          t.report.plan->assignedBeacon.size() != 4)
        continue;
      const auto pos = pane.screen(*t.report.location, size);
      if (!QRectF(0, pane.dcbHeight(), 1280, 800 - pane.dcbHeight())
               .contains(pos))
        continue;
      pane.press(pos, size);
      pane.release(pos, size);
      const QString expected = t.report.plan->acid + ' ' + t.report.beacon +
                               ' ' + t.report.plan->assignedBeacon;
      QCOMPARE(pane.preview().section('\n', 0, 0), expected);
      if (++readouts == 3) break;
    }
    QCOMPARE(readouts, 3);
    pane.key("Escape");
    const Fonts fonts;
    const auto coloredLines = [&] {
      renderer::CmdBuffer buffer;
      pane.draw(buffer, fonts, 1280, 800, 1280, 800, 24);
      return std::count_if(buffer.coloredPoints().begin(),
                           buffer.coloredPoints().end(), [&](const auto& v) {
                             return v.color.r == custom.r &&
                                    v.color.g == custom.g &&
                                    v.color.b == custom.b;
                           });
    };
    QVERIFY(coloredLines() > 0);
    pane.preferences().atpaMonitorCones = false;
    pane.preferences().atpaAlertCones = false;
    QCOMPARE(coloredLines(), 0);
  }
  void disabledVolumePages() {
    QJsonArray volumes;
    QStringList ids;
    for (int i = 0; i < 21; ++i) {
      ids.append(QString("VOL%1").arg(i, 2, 10, QChar('0')));
      volumes.append(QJsonObject{
          {"volumeId", ids.last()},
          {"runwayThreshold", QJsonObject{{"lat", 10}, {"lon", 10}}}});
    }
    STARSPane pane(QJsonObject{{"version", 1},
                               {"facility", "PAGES"},
                               {"starsConfiguration",
                                QJsonObject{{"atpaVolumes", volumes}}}},
                   {});
    const auto multi = [&](QString command) {
      pane.key("F7");
      for (auto ch : command) pane.key(QString(ch));
      pane.key("Enter");
    };
    for (const auto& id : ids) multi("2ATPA" + id + "I");
    multi("+");
    const auto first = pane.preview().simplified();
    QVERIFY(first.endsWith("[MORE]"));
    pane.key("Enter");
    QCOMPARE(first.section(" [MORE]", 0, 0) + ' ' + pane.preview().simplified(),
             ids.join(' '));
    multi("2ATPAI");
    multi("+");
    QVERIFY(pane.preview().startsWith("ILL FNCT"));
  }
  void atpaControls() {
    const auto cfg = document(
        R"({"version":1,"facility":"TPA","starsConfiguration":{"atpaVolumes":[
            {"volumeId":"09","runwayThreshold":{"lat":10,"lon":10}}]}})");
    STARSPane pane(cfg, {});
    Dcb dcb(cfg, {}, {});
    dcb.radar(&pane);
    QVERIFY(click(dcb, "SHIFT"));
    QVERIFY(click(dcb, "TPA/\nATPA"));
    QVERIFY(click(dcb, "INTRAIL\nDIST\nENABLED"));
    QVERIFY(click(dcb, "ALERT\nCONES\nENABLED"));
    QVERIFY(click(dcb, "MONITOR\nCONES\nINHIBTD"));
    QVERIFY(click(dcb, "A/TPA\nMILEAGE\nENABLED"));
    const auto saved = pane.preferenceSnapshot();
    pane.applyPreferenceSnapshot({});  // A legacy PREF has no ATPA keys.
    QVERIFY(pane.preferences().atpaDistance);
    QVERIFY(pane.preferences().atpaAlertCones);
    QVERIFY(!pane.preferences().atpaMonitorCones);
    QVERIFY(pane.preferences().tpaMileage);
    pane.applyPreferenceSnapshot(saved);
    QVERIFY(!pane.preferences().atpaDistance);
    QVERIFY(!pane.preferences().atpaAlertCones);
    QVERIFY(pane.preferences().atpaMonitorCones);
    QVERIFY(!pane.preferences().tpaMileage);
    const auto enter = [&](QString text, bool multi = false) {
      pane.key("Escape");
      if (multi) pane.key("F7");
      for (auto ch : text) pane.key(QString(ch));
      pane.key("Enter");
    };
    enter("*DE");
    QVERIFY(pane.preferences().atpaDistance);
    enter("2ATPA09I", true);
    enter("+", true);
    QVERIFY(pane.preview().contains("09"));
    enter("2ATPA09E", true);
    enter("+", true);
    QVERIFY(pane.preview().isEmpty());
    enter("2ATPAI", true);
    QVERIFY(!pane.atpaEnabled());
    enter("*AE");
    QVERIFY(pane.preview().contains("ILL FNCT"));
    pane.applyPreferenceSnapshot(saved);
    QVERIFY(!pane.atpaEnabled());
    enter("2ATPAE", true);
    QVERIFY(pane.atpaEnabled());
  }
  void positionBrightness() {
    net::RadarTrack track;
    track.report.plan.emplace();
    track.owner = "2B";
    Preferences prefs;
    prefs.brightness.limitedDatablocks = 25;
    prefs.brightness.otherTracks = 55;
    prefs.brightness.positions = 75;
    SlewDisplay slew;
    const auto block = [&] {
      return datablock(track, "2A", {}, prefs, colors::tcw, true, false, false,
                       0, {}, slew);
    };
    QCOMPARE(block().symbolColor.g, .25f);
    QCOMPARE(block().color.g, .25f);
    track.report.beacon = "7700";
    QCOMPARE(block().leaderColor.g, .55f);
    slew.quickLook = true;
    QCOMPARE(block().leaderColor.g, .55f);
    slew.quickLook = false;
    track.report.beacon.clear();
    QCOMPARE(block().leaderColor.g, .25f);
    slew.dwelled = true;
    QCOMPARE(block().symbolColor.g, 1.f);
    QCOMPARE(block().color.g, 1.f);
    slew.dwelled = false;
    slew.quickLook = true;
    QCOMPARE(block().symbolColor.g, .55f);
    prefs.quickLook.insert("2B", true);
    QCOMPARE(block().symbolColor.r, .55f);
    track.owner = "2A";
    QCOMPARE(block().symbolColor.r, .75f);
    slew.dwelled = true;
    QCOMPARE(block().symbolColor.r, 1.f);
  }
  void requestedAltitudeDefaults() {
    auto config = configuration();
    auto adaptation = config["starsConfiguration"].toObject();
    auto area = adaptation["areas"].toArray().first().toObject();
    area["displayRequestedAltInFdb"] = true;
    adaptation["areas"] = QJsonArray{area};
    config["starsConfiguration"] = adaptation;
    STARSPane pane(config, "position");
    QVERIFY(pane.preferences().requestedAltitude);
    pane.key("F7");
    pane.key("R");
    pane.key("A");
    pane.key("Enter");
    QVERIFY(!pane.preferences().requestedAltitude);
    const auto inhibited = pane.preferenceSnapshot();
    pane.applyPreferenceSnapshot({});
    QVERIFY(pane.preferences().requestedAltitude);
    pane.applyPreferenceSnapshot(inhibited);
    QVERIFY(!pane.preferences().requestedAltitude);
    auto legacy = inhibited;
    legacy.remove("requestedAltitude");
    pane.applyPreferenceSnapshot(legacy);
    QVERIFY(pane.preferences().requestedAltitude);
  }
  void vfrPositionSymbol() {
    auto config = configuration();
    auto adaptation = config["starsConfiguration"].toObject();
    auto area = adaptation["areas"].toArray().first().toObject();
    area["useVfrPositionSymbol"] = false;
    adaptation["areas"] = QJsonArray{area};
    config["starsConfiguration"] = adaptation;
    STARSPane pane(config, "position");
    net::RadarTrack track;
    track.report.beacon = "1200";
    QCOMPARE(pane.trackDatablock(track).symbol, "*");
    pane.preferences().selectedBeacons = {"12"};
    QCOMPARE(pane.trackDatablock(track).symbol, QString(QChar(129)));
    const auto pref = pane.preferenceSnapshot();
    pane.setVfrSymbol(true);
    pane.applyPreferenceSnapshot(pref);
    QCOMPARE(pane.trackDatablock(track).symbol, "V");
    pane.setVfrSymbol(std::nullopt);
    QCOMPARE(pane.trackDatablock(track).symbol, QString(QChar(129)));
    pane.setVfrSymbol(true);
    pane.setBeaconSymbols({{"1200", "#"}, {"1201", "?"}});
    QCOMPARE(pane.trackDatablock(track).symbol, "#");
    track.report.beacon = "1201";
    QCOMPARE(pane.trackDatablock(track).symbol, "?");
    track.report.beacon = "1202";
    QCOMPARE(pane.trackDatablock(track).symbol, QString(QChar(129)));
    track.report.beacon = "1201";
    track.report.plan.emplace();
    track.owner = "2A";
    QCOMPARE(pane.trackDatablock(track).symbol, "A");
  }

  void selectedAdaptedBeaconCodes() {
    STARSPane pane(configuration(), "position");
    pane.setBeaconSymbols({{"43**", "#"}, {"4321", "X"}});
    net::RadarTrack track;
    const auto symbol = [&](QString code) {
      track.report.beacon = code;
      return pane.trackDatablock(track).symbol;
    };
    const auto select = [&](QString code) {
      pane.key("F7");
      pane.key("B");
      for (const auto digit : code) pane.key(QString(digit));
      pane.key("Enter");
    };
    QCOMPARE(symbol("4301"), "*");
    QCOMPARE(symbol("4321"), "*");
    select("43");
    QCOMPARE(symbol("4301"), "#");
    QCOMPARE(symbol("4321"), "X");
    QCOMPARE(symbol("4401"), "*");
    select("43");
    QCOMPARE(symbol("4301"), "*");
    select("4321");
    QCOMPARE(symbol("4321"), "X");
    QCOMPARE(symbol("4301"), "*");
    select("*");
    QCOMPARE(symbol("4321"), "*");
  }

  void scratchpadTriangle() {
    // A90, RPA5633, 2026-12-25 20:10:23Z.
    const auto parse = [](QString site, QString airport, QString type,
                          QString secondary, QString runway) {
      const auto xml =
          QStringLiteral(
              "<TATrackAndFlightPlan><src>%1</src><record>"
              "<track><trackNum>2658</trackNum><pseudo>0</pseudo>"
              "<reportedAltitude>7800</reportedAltitude></track>"
              "<flightPlan><sfpn>1404</sfpn><cps>1M</cps><acid>RPA5633</acid>"
              "<airport>%2</airport><type>%3</type>"
              "<scratchPad2>%4</scratchPad2><runway>%5</runway>"
              "<acType>E75S</acType><flightRules>IFR</flightRules>"
              "</flightPlan></record></TATrackAndFlightPlan>")
              .arg(site, airport, type, secondary, runway);
      net::RadarTrack track;
      track.report = net::parseTrackReports(xml.toUtf8(), site).value(0);
      track.owner = "1M";
      return track;
    };
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto line = [&](const QString& site, const net::RadarTrack& track,
                          int ms = 5500) {
      const auto config = parseJson(
          readCompressedResource(":/resources/config/" + site + ".json.zst"));
      STARSPane pane(config, "", "1M");
      net::TaisCache cache(site, {directory.path(), {}});
      pane.updateTraffic(cache, 72000000 + ms);
      return pane.trackDatablock(track).rows[3];
    };
    const QString missing = "&#xFFFD;";
    const auto arrival = parse("A90", "BOS", "A", missing, missing);
    QVERIFY(arrival.report.plan);
    QVERIFY(arrival.report.plan->secondary.isEmpty());
    QVERIFY(arrival.report.plan->runway.isEmpty());
    const auto triangle = QString(QChar(0x80)) + "  +E75S ";
    QCOMPARE(line("A90", arrival, 2500), triangle);
    QCOMPARE(line("A90", arrival), triangle);
    QCOMPARE(line("A90", parse("A90", "BOS", "A", missing, "")), "078 E75S ");
    QCOMPARE(line("A90", parse("A90", "BOS", "D", missing, missing)),
             "078 E75S ");
    QCOMPARE(line("A90", parse("A90", "MHT", "A", missing, missing)),
             "078 E75S ");
    QCOMPARE(line("N90", parse("N90", "BOS", "A", missing, missing)),
             "078 E75S ");
    QCOMPARE(line("N90", parse("N90", "JFK", "A", "Δ", "")), triangle);
    QCOMPARE(line("CVG", parse("CVG", "CVG", "A", missing, missing)), triangle);
    QCOMPARE(line("CVG", parse("CVG", "CVG", "A", "ILS", "R27")), "ILS+E75S ");
    QCOMPARE(line("CVG", parse("CVG", "CVG", "A", "", "18L")), "078 E75S ");
  }

  void recordedIndicators() {
    const auto block = [](QString dbi, int ms = 500, bool full = true) {
      const auto xml =
          QString(
              "<TATrackAndFlightPlan><src>N90</src><record>"
              "<track><trackNum>5</trackNum><pseudo>0</pseudo><vx>170</"
              "vx><vy>0</vy>"
              "<reportedAltitude>5900</reportedAltitude></track>"
              "<flightPlan><sfpn>8</sfpn><flightRules>E</"
              "flightRules><category>C</category>"
              "<acType>A320</acType><scratchPad2>DEF</scratchPad2><dbi>%1</dbi>"
              "</flightPlan></record></TATrackAndFlightPlan>")
              .arg(dbi);
      net::RadarTrack track;
      track.report = net::parseTrackReports(xml.toUtf8(), "N90").first();
      track.owner = full ? "2A" : "2B";
      return datablock(track, "2A", {"2A", "2B"}, {}, colors::tcw, false, false,
                       false, ms);
    };
    QCOMPARE(block("DM,Auto-handoff disable").rows[3], "059ADMEC ");
    QCOMPARE(block("DM,Auto-handoff disable", 0).rows[3], "059A  EC ");
    QCOMPARE(block("DM, IF").rows[3], "059 IFEC ");
    QCOMPARE(block("IF,FP,DM").rows[3], "059 FPEC ");
    QCOMPARE(block("fp, cx, IF").rows[3], "059 CXEC ");
    QCOMPARE(block("FP,OLD", 0).rows[3], "059 OLD  ");
    QCOMPARE(block("FP,OLD", 500, false).rows[2], "059 OLD");
    QCOMPARE(block("AMB,FP").rows[3], "AMB FPEC ");
    QCOMPARE(block("NAT,Auto-handoff disable").rows[3], "NATA17EC ");
    QCOMPARE(block("AMB,DM", 500, false).rows[2], "AMB 17");
    QCOMPARE(block("NAT", 500, false).rows[2], "NAT 17");
    QCOMPARE(block("DM,Auto-handoff disable", 2500).rows[3], "DEF+A320 ");
    QCOMPARE(block("DMX,UNKNOWN").rows[3], "059 17EC ");
  }

  void beaconMismatchDisplay() {
    net::RadarTrack t;
    t.owner = "2A";
    auto& r = t.report;
    r.beacon = "1200";
    auto& plan = r.plan.emplace();
    plan.assignedBeacon = "4263";
    Preferences prefs;
    prefs.leaderDirection = 0;
    AtpaDisplay atpa;
    const auto block = [&](int ms, bool hide = false) {
      return datablock(t, "2A", {"2A", "2B"}, prefs, colors::tcw, false, false,
                       false, ms, atpa, {}, hide);
    };
    QCOMPARE(block(0).rows[4], "1200      ");
    QCOMPARE(block(500).rows[4], "1200  4263");
    t.owner = "2B";
    QVERIFY(block(500).rows[4].isEmpty());
    t.owner = "2A";
    prefs.leaderDirection = 6;
    plan.assignedAltitude = 5000;
    QCOMPARE(block(500).rows[4], "1200 A050");
    QCOMPARE(block(500, true).rows[4], "1200 4263");
    atpa.field = "3.25";
    atpa.fieldStatus = AtpaStatus::Warning;
    QCOMPARE(block(500).rows[4], "3.25 A050");
    QCOMPARE(block(500).fieldLength, 4);
    QCOMPARE(block(2500).rows[4], "1200 4263");
    QCOMPARE(block(2500).fieldLength, 0);
    plan.assignedAltitude = 0;
    QCOMPARE(block(500).rows[4], "3.25 4263");
    atpa = {};
    for (const auto* code : {"", "0000", "1268", "4263", "7700"}) {
      r.beacon = code;
      QVERIFY(block(500).rows[4].isEmpty());
    }
    r.beacon = "1200";
    plan.assignedBeacon = "0000";
    QVERIFY(block(500).rows[4].isEmpty());
  }

  void datablockLayout() {
    net::RadarTrack t;
    auto& r = t.report;
    r.beacon = "1200";
    r.altitude = 2849;
    r.speed = 173;
    Preferences prefs;
    const QSet<QString> locals{"2A", "2B"};
    auto block = [&](int ms, bool held = false) {
      return datablock(t, "2A", locals, prefs, colors::tcw, true, held, true,
                       ms);
    };
    auto d = block(500);
    QCOMPARE(d.rows[1], "1200");
    QCOMPARE(d.rows[2], "028");
    QCOMPARE(d.symbol, "V");
    prefs.selectedBeacons = {"43"};
    r.beacon = "4321";
    QCOMPARE(block(500).symbol, QString(QChar(129)));
    prefs.ldbBeaconCodes = false;
    QVERIFY(block(500).rows[1].isEmpty());
    r.altitude = 60000;
    prefs.unassociatedAltitude = {0, 20000};
    QVERIFY(!block(500).visible);
    QVERIFY(block(500, true).visible);
    QCOMPARE(block(500, true).rows[1], "4321");
    QCOMPARE(block(500, true).rows[2], "600");
    SlewDisplay designation;
    designation.temporaryBeacon = true;
    designation.readoutIdentity = "N123AB";
    auto temporary = datablock(t, "2A", locals, prefs, colors::tcw, true, false,
                               true, 500, {}, designation);
    QVERIFY(temporary.visible);
    QCOMPARE(temporary.rows[1], "4321");
    QCOMPARE(temporary.rows[2], "600 17");
    QCOMPARE(temporary.rows[3], "N123AB");
    designation.temporaryBeacon = false;
    QCOMPARE(datablock(t, "2A", locals, prefs, colors::tcw, true, true, true,
                       500, {}, designation)
                 .rows[3],
             "N123AB");
    QVERIFY(!block(500).visible);
    r.beacon = "7777";
    r.altitude = -150;
    d = block(500);
    QCOMPARE(d.rows[0], "MI");
    QCOMPARE(d.rows[1], "7777");
    QCOMPARE(d.rows[2], "N02");
    QCOMPARE(d.alertColor.g, .8f);
    QVERIFY(block(1000).rows[0].isEmpty());
    r.beacon = "4321";
    r.altitude = 5949;
    auto& f = r.plan.emplace();
    f.acid = "TEST01";
    f.primary = "ABC";
    f.secondary = "DEF";
    f.aircraftType = "A320";
    f.rnav = true;
    f.rules = " ";
    f.category = "C";
    f.assignedAltitude = 10000;
    f.requestedAltitude = 12000;
    f.direction = "W";
    f.cps = "2B";
    t.owner = "2B";
    d = block(2000);
    QCOMPARE(d.symbol, "B");
    QCOMPARE(d.direction, 6);
    QCOMPARE(d.rows[2], "ABC 17");
    QVERIFY(d.rows[3].isEmpty());
    f.suspended = true;
    QVERIFY(!block(500).visible);
    QVERIFY(block(500, true).visible);
    QVERIFY(block(500, true).full);
    QCOMPARE(block(500, true).rows[2], "4321");
    QVERIFY(!block(500).visible);
    f.suspended = false;
    t.owner = "2A";
    prefs.leaderDirection = 5;
    d = block(500);
    QCOMPARE(d.direction, 5);
    QCOMPARE(d.color.r, .8f);
    SlewDisplay enriched;
    enriched.traceAircraftType = "C172";
    auto typePhase = [&] {
      return datablock(t, "2A", locals, prefs, colors::tcw, true, false, false,
                       2000, {}, enriched)
          .rows[3];
    };
    QVERIFY(typePhase().endsWith("A320^"));
    f.aircraftType.clear();
    QVERIFY(typePhase().endsWith("C172^"));
    f.aircraftType = "A320";
    QCOMPARE(d.rows[2], "TEST01");
    QCOMPARE(d.rows[3], "059 17 C ");
    QCOMPARE(d.rows[4], "     A100");
    STARSPane pane(configuration(), "position", "2A");
    QVERIFY(pane.trackDatablock(t).rows[4].endsWith("A100"));
    pane.setSubsetSymbols({"2B"});
    QCOMPARE(pane.trackDatablock(t).symbol, "A");
    t.owner = "2B";
    QCOMPARE(pane.trackDatablock(t).symbol, "2B");
    pane.applyPreferenceSnapshot({});
    QCOMPARE(pane.trackDatablock(t).symbol, "2B");
    t.owner = "2A";
    pane.toggleAssignedAltitudes();
    QVERIFY(pane.trackDatablock(t).rows[4].isEmpty());
    QCOMPARE(f.assignedAltitude, 10000);
    pane.toggleAssignedAltitudes();
    QVERIFY(pane.trackDatablock(t).rows[4].endsWith("A100"));
    QCOMPARE(block(2000).rows[3], "ABC A320^");
    QCOMPARE(block(5500).rows[3], "DEF+R120 ");
    prefs.leaderDirection = 0;
    QCOMPARE(block(0).rows[4], "      A100");
    f.ocr = "PENDING";
    QCOMPARE(block(0).rows[3], "059B17 C ");
    t.owner = "2B";
    f.suspended = true;
    QVERIFY(!block(0).visible);
    QVERIFY(block(0, true).visible);
  }
  void trafficPreferences() {
    STARSPane pane;
    auto& prefs = pane.preferences();
    prefs.leaderDirection = 6;
    prefs.leaderLength = 4;
    prefs.historyCount = 7;
    pane.key("F7");
    pane.key("B");
    pane.key("I");
    pane.key("Enter");
    pane.key("F7");
    for (auto c : QString("FC200010")) pane.key(QString(c));
    pane.key("Enter");
    const auto snapshot = pane.preferenceSnapshot();
    pane.applyPreferenceSnapshot({});
    QCOMPARE(prefs.historyCount, 5);
    QCOMPARE(prefs.leaderLength, 1);
    QVERIFY(prefs.ldbBeaconCodes);
    pane.applyPreferenceSnapshot(snapshot);
    QCOMPARE(prefs.historyCount, 7);
    QCOMPARE(prefs.leaderLength, 4);
    QCOMPARE(prefs.leaderDirection, 6);
    QCOMPARE(prefs.associatedAltitude[0], 1000);
    QCOMPARE(prefs.associatedAltitude[1], 20000);
    QVERIFY(!prefs.ldbBeaconCodes);
  }

  void preferenceSets() {
    STARSPane pane(configuration(), "position");
    pane.loadBundle(bundle());
    QJsonObject stored;
    bool fail = false;
    pane.configurePrefSets({}, [&](const auto& previous, const auto& updated) {
      if (fail) throw std::runtime_error("SAVE ERROR");
      QCOMPARE(previous, stored);
      stored = updated;
    });
    const QSizeF size(1600, 1000);
    auto button = [&](int column, int y) {
      QPointF p(column * 72 + 36, y);
      pane.press(p, size);
      pane.release(p, size);
    };
    auto type = [&](QString name) {
      for (auto ch : name) pane.key(QString(ch));
      pane.key("Enter");
    };
    const auto defaults = pane.preferenceSnapshot();
    pane.zoom(3, false, {800, 500}, size);
    pane.toggleMap(1);
    pane.toggleList(STARSPane::List::Current);
    auto& p = pane.preferences();
    p.requestedAltitude = !p.requestedAltitude;
    p.userRingCenter = QPointF(-73, 41);
    p.useUserRingCenter = true;
    p.ringSpacing = 10;
    p.ssaFields = {"AIRPORT"};
    p.displayWeatherLevel[1] = false;
    p.charSize.lists = 3;
    p.brightness.compass = 75;
    p.atpaDistance = false;
    p.atpaMonitorCones = true;
    p.atpaAlertCones = false;
    p.tpaMileage = false;
    const auto first = pane.preferenceSnapshot();
    auto palette = pane.palette();
    palette.Background = colors::orange;
    pane.setPalette(palette);
    pane.key("Ctrl+F12");
    button(18, 54);
    type("APP");
    QCOMPARE(stored.size(), 1);
    button(16, 18);
    QCOMPARE(pane.preferenceSnapshot(), defaults);
    QCOMPARE(pane.palette().Background.r, colors::orange.r);
    button(17, 18);
    QCOMPARE(pane.preferenceSnapshot(), first);
    button(18, 54);
    type("APP");
    QVERIFY(pane.preview().contains("ILL PREFSET"));
    type("SECOND");
    QCOMPARE(stored.size(), 2);
    button(0, 18);  // Recall slot 1.
    pane.preferences().charSize.tools = 4;
    const auto modified = pane.preferenceSnapshot();
    button(17, 54);  // SAVE
    button(16, 18);
    type("APP");
    QCOMPARE(pane.preferenceSnapshot(), modified);
    pane.beginPlayback(1000);
    QCOMPARE(pane.preferenceSnapshot(), modified);
    fail = true;
    button(19, 18);
    QCOMPARE(stored.size(), 2);
    QVERIFY(pane.preview().contains("SAVE ERROR"));
    fail = false;
    button(19, 18);
    QCOMPARE(stored.size(), 1);
    button(18, 54);
    type("1");
    QVERIFY(pane.preview().contains("ILL PREFSET"));
    type("THIRD");
    QCOMPARE(stored.value("1").toObject().value("name").toString(), "THIRD");
    button(19, 54);
    pane.key("F7");
    type("K");
    QCOMPARE(pane.preferenceSnapshot(), defaults);
    STARSPane reopened(configuration(), "position");
    reopened.loadBundle(bundle());
    reopened.configurePrefSets(stored, {});
    reopened.key("Ctrl+F12");
    reopened.key("2");
    reopened.key("Enter");
    QCOMPARE(reopened.preferenceSnapshot(), first);
  }
  void adsIndicators() {
    STARSPane pane(configuration(), "position", "2A");
    pane.preferences().ssaFields = {"TW OFF"};
    auto command = [&](QString text) {
      pane.key("F7");
      for (auto ch : text) pane.key(QString(ch));
      pane.key("Enter");
    };
    net::RadarTrack track;
    track.report.plan.emplace().acid = "TEST";
    track.owner = "2A";
    using Mark = Datablock::AdsMark;
    QCOMPARE(pane.trackDatablock(track).adsMark, Mark::None);
    track.adsbSupported = true;
    QCOMPARE(pane.trackDatablock(track).adsMark, Mark::None);
    track.adsbSupported = false;
    QCOMPARE(pane.trackDatablock(track).adsMark, Mark::Filled);
    command("ADS*I");
    QCOMPARE(pane.ssaRows().front().front().text, "TW OFF: ADS");
    QCOMPARE(pane.trackDatablock(track).adsMark, Mark::None);
    command("ADS*E");
    QVERIFY(pane.ssaRows().isEmpty());
    track.adsbLossMs = 5000;
    Preferences prefs;
    auto block = [&](qint64 ms) {
      return datablock(track, "2A", {}, prefs, colors::tcw, false, false, false,
                       ms);
    };
    QCOMPARE(block(6000).adsMark, Mark::Hollow);
    QVERIFY(block(6000).rows[3].startsWith("ADB"));
    QVERIFY(!block(15000).rows[3].startsWith("ADB"));
    track.owner = "2B";
    QVERIFY(block(6000).rows[2].startsWith("ADB"));
    command("ADS*");
    QCOMPARE(pane.trackDatablock(track).adsMark, Mark::None);
    command("ADS*X");
    QVERIFY(pane.preview().startsWith("FORMAT"));
  }
  void supervisorCommands() {
    const auto cfg = document(
        R"({"version":1,"facility":"SUP","starsConfiguration":{"atpaVolumes":[
            {"volumeId":"09","runwayThreshold":{"lat":10,"lon":10},"twoPointFiveApproachEnabled":true,"twoPointFiveApproachDistance":8},
            {"volumeId":"27","runwayThreshold":{"lat":10,"lon":10}}]}})");
    STARSPane pane(cfg, {}), peer(cfg, {}), elsewhere(configuration(), {});
    const auto run = [&](QString mode, QString command) {
      pane.key(mode);
      for (auto ch : command) pane.key(QString(ch));
      pane.key("Enter");
      return pane.preview().section('\n', 0, 0);
    };
    const auto off = [&] {
      peer.preferences().ssaFields = {"SYS OFF"};
      const auto rows = peer.ssaRows();
      return rows.isEmpty() ? QString{} : rows.first().first().text;
    };
    const auto saved = pane.preferenceSnapshot();
    QCOMPARE(run("F11", "AE"), "NO CHANGE");
    QCOMPARE(run("Ctrl+F8", "AI"), "");
    QCOMPARE(off(), "CA");
    QVERIFY(!peer.alertEnabled("MCI"));
    QVERIFY(elsewhere.alertEnabled("CA"));
    QCOMPARE(run("F11", "MI"), "");
    QCOMPARE(off(), "CA MCI");
    QCOMPARE(run("F11", "AE"), "");
    QVERIFY(!peer.alertEnabled("MCI"));
    QCOMPARE(run("F11", "ME"), "");
    QVERIFY(peer.alertEnabled("MCI"));
    QCOMPARE(run("F7", "VGI"), "");
    QCOMPARE(off(), "APP");
    QCOMPARE(run("F7", "VMI"), "");
    QCOMPARE(off(), "APP MSAW");
    QCOMPARE(run("F7", "VGE"), "ILL FNCT - MSAW OFF");
    QCOMPARE(run("F7", "VMI"), "NO CHANGE");
    QVERIFY(!peer.alertEnabled("APP"));
    pane.applyPreferenceSnapshot(saved);
    QCOMPARE(off(), "APP MSAW");
    QCOMPARE(run("F7", "VME"), "");
    QVERIFY(!peer.alertEnabled("APP"));
    QCOMPARE(run("F7", "VGE"), "");
    QVERIFY(peer.alertEnabled("APP"));
    QCOMPARE(run("F11", "BAD"), "FORMAT");
    QCOMPARE(run("F7", "2.509I"), "");
    peer.preferences().ssaFields = {"2.5"};
    QVERIFY(peer.ssaRows().isEmpty() ||
            !peer.ssaRows().front().front().text.contains("09"));
    QCOMPARE(run("F7", "2ATPA09I"), "");
    QCOMPARE(run("F7", "2.509E"), "ILL VOL");
    QCOMPARE(run("F7", "2ATPA09E"), "");
    QCOMPARE(run("F7", "2.509I"), "");
    QCOMPARE(run("F7", "2.509E"), "");
    QCOMPARE(run("F7", "2.527I"), "ILL FNCT");
    QCOMPARE(run("F7", "2ATPAXI"), "ILL VOL");
    QCOMPARE(run("F7", "2ATPAI"), "");
    QCOMPARE(off(), "INTRAIL");
    QCOMPARE(run("F7", "2ATPA09E"), "ILL FNCT");
    QCOMPARE(run("F7", "2.5E"), "FORMAT");
    QCOMPARE(run("F7", "2.5TOOLONGI"), "FORMAT");
    QCOMPARE(run("F7", "2ATPAI"), "NO CHANGE");
    QCOMPARE(run("F7", "2ATPAE"), "");
    QCOMPARE(off(), "");
    QCOMPARE(pane.preferenceSnapshot(), saved);
    STARSPane unadapted(configuration(), "position");
    for (const QString command : {"2ATPAE", "2ATPA09I", "2.509E"}) {
      unadapted.key("F7");
      for (auto ch : command) unadapted.key(QString(ch));
      unadapted.key("Enter");
      QVERIFY(unadapted.preview().startsWith("ILL FNCT"));
    }
  }

  void slewCommands() {
    const auto stamp = QStringLiteral("2026-11-21T16:44:00Z");
    const auto sec =
        QDateTime::fromString(stamp, Qt::ISODate).toSecsSinceEpoch();
    const auto report = [&](int track, QString beacon, QString acid,
                            QString owner, QString assigned, int offset = 0) {
      const auto at =
          QDateTime::fromSecsSinceEpoch(sec + offset, QTimeZone::utc())
              .toString("yyyy-MM-ddTHH:mm:ss'Z'");
      QString plan;
      if (!owner.isEmpty())
        plan = QString(
                   "<flightPlan><sfpn>%1</sfpn><acid>%2</acid><cps>%3</cps>"
                   "<assignedBeaconCode>%4</assignedBeaconCode></flightPlan>")
                   .arg(track)
                   .arg(acid, owner, assigned);
      return QString(
                 "<record><track><trackNum>%1</trackNum><mrtTime>%2</"
                 "mrtTime><lon>%3</lon>"
                 "<lat>40</lat><reportedBeaconCode>%4</reportedBeaconCode></"
                 "track>%5</record>")
          .arg(track)
          .arg(at)
          .arg(-74 + track * .14)
          .arg(beacon, plan);
    };
    const auto envelope = [&](int offset, QString records) {
      const auto at =
          QDateTime::fromSecsSinceEpoch(sec + offset, QTimeZone::utc())
              .toString("yyyy-MM-ddTHH:mm:ss'Z'");
      return QJsonDocument(
                 QJsonObject{{"facility", "N90"},
                             {"version", 1},
                             {"writer", "test"},
                             {"sequence", offset},
                             {"receivedAt", at},
                             {"queue", "N90"},
                             {"root", "TATrackAndFlightPlan"},
                             {"encoding", "text"},
                             {"body", "<TATrackAndFlightPlan><src>N90</src>" +
                                          records + "</TATrackAndFlightPlan>"}})
                 .toJson(QJsonDocument::Compact) +
             '\n';
    };
    QTemporaryDir dir;
    const auto rows =
        report(1, "7777", "OWN", "2A", "7777") + report(2, "7500", "", "", "") +
        report(3, "1234", "", "", "") + report(4, "", "OTHER", "2B", "2345") +
        report(5, "1200", "MISMATCH", "2A", "1234")
            .replace("</flightPlan>", "<dbi>DM</dbi></flightPlan>") +
        report(6, "4567", "", "2B", "") +
        report(7, "2345", "NOABC", "2A", "")
            .replace("</flightPlan>", "<dbi>FP</dbi></flightPlan>") +
        report(8, "1234", "TRANSFER", "2B", "1234")
            .replace("</flightPlan>", "<ocr>PENDING</ocr></flightPlan>");
    const auto frozen =
        report(7, "2345", "FROZEN", "2A", "", 6)
            .replace("</track>", "<frozen>true</frozen></track>");
    const auto suspended =
        report(7, "2345", "SUSP", "2A", "2345", 8)
            .replace("</track>",
                     "<reportedAltitude>600</reportedAltitude></track>")
            .replace(
                "</flightPlan>",
                "<type>A</type><airport>JFK</airport><ptdTime>1230</ptdTime>"
                "<suspended>true</suspended></flightPlan>");
    // A third position has no open pane and runs out of tab numbers.
    QString overflow;
    for (int id = 20; id <= 120; ++id) {
      overflow +=
          report(id, "4321", "TEST" + QString::number(id), "2C", "4321", 8)
              .replace("</flightPlan>",
                       "<suspended>true</suspended></flightPlan>");
    }
    const auto pending =
        report(7, "7700", "PENDING", "2B", "7700", 10)
            .replace("</flightPlan>", "<ocr>PENDING</ocr></flightPlan>");
    net::test::part(
        dir, sec - 240, 1,
        envelope(0, rows) +
            envelope(2, report(1, "7700", "OWN", "2A", "7777", 2) +
                            report(2, "7600", "", "", "", 2) +
                            report(3, "1234", "NEW", "2B", "1234", 2) +
                            report(5, "1200", "MISMATCH", "2A", "1234", 2)) +
            envelope(3, report(7, "2345", "NOABC", "2A", "", 3) +
                            report(5, "1200", "MISMATCH", "2B", "4360", 3)
                                .replace("</flightPlan>",
                                         "<ocr>PENDING</ocr></flightPlan>")) +
            envelope(4, report(3, "1234", "", "", "", 4) +
                            report(7, "2345", "NOABC", "2A", "", 4)
                                .replace("</flightPlan>",
                                         "<dbi>FP</dbi></flightPlan>")) +
            envelope(6, frozen) +
            envelope(
                8,
                overflow + suspended +
                    report(9, "", "PRIMARY", "2A", "2346", 8)
                        .replace("</flightPlan>",
                                 "<suspended>true</suspended></flightPlan>") +
                    report(10, "2347", "PILOT", "2A", "2347", 8)
                        .replace("</flightPlan>",
                                 "<suspended>true</"
                                 "suspended><pilotReportedAltitude>3200</"
                                 "pilotReportedAltitude></flightPlan>") +
                    report(11, "2340", "BEACON", "2A", "2340", 8)
                        .replace("</flightPlan>",
                                 "<suspended>true</"
                                 "suspended><assignedAltitude>5000</"
                                 "assignedAltitude></flightPlan>")) +
            envelope(10, pending) +
            envelope(12, report(7, "7700", "ACCEPTED", "2B", "7700", 12)));
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(sec, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    auto cfg = configuration();
    cfg["facility"] = "SLEW";
    STARSPane owner(cfg, "position", "2A"), other(cfg, "position", "2B");
    net::Traffic reference;
    const auto tick = [&](int offset) {
      const auto ms = (sec + offset) * 1000;
      QTRY_VERIFY((reference.advance(cache, ms), owner.updateTraffic(cache, ms),
                   other.updateTraffic(cache, ms),
                   reference.processedThrough(ms) && owner.trafficCurrent() &&
                       other.trafficCurrent()));
    };
    QTRY_VERIFY((tick(0), reference.initialized() &&
                              owner.trafficInitialized() &&
                              other.trafficInitialized()));
    const QSizeF size(1600, 900);
    const auto clickTrack = [&](STARSPane& pane, int track) {
      const auto pos = pane.screen(QPointF(-74 + track * .14, 40), size);
      pane.press(pos, size);
      pane.release(pos, size);
    };
    const auto db = [&](STARSPane& pane, int id) {
      return pane.trackDatablock(reference.tracks()[QString::number(id)]);
    };
    QVERIFY(db(owner, 1)
                .rows[1]
                .isEmpty());  // Start in the dark half of the blink.
    const auto pixel = owner.screen(QPointF(-74 + 3 * .14, 40), size);
    const auto savedBrightness = owner.preferences().brightness;
    owner.preferences().brightness.fullDatablocks = 35;
    owner.preferences().brightness.limitedDatablocks = 80;
    const auto original = db(owner, 3);
    owner.toggleHighlight(pixel, size);
    const auto highlighted = db(owner, 3);
    const auto cyan =
        colors::brightness(owner.palette().SelectedDatablock,
                           owner.preferences().brightness.fullDatablocks);
    QCOMPARE(highlighted.color.b, cyan.b);
    QCOMPARE(highlighted.leaderColor.g, cyan.g);
    QCOMPARE(highlighted.full, original.full);
    QCOMPARE(db(other, 3).color.b, original.color.b);
    owner.toggleHighlight(pixel, size);
    QCOMPARE(db(owner, 3).color.b, original.color.b);
    owner.preferences().brightness = savedBrightness;
    other.toggleHighlight(other.screen(QPointF(-74 + 8 * .14, 40), size), size);
    QVERIFY(other.preview().startsWith("ILL FNCT"));
    QVERIFY(owner.spcAudioWanted(size));
    owner.key("F7");
    owner.key("G");
    clickTrack(owner, 10);
    QVERIFY(owner.preview().startsWith("NO TRK\nFG"));
    clickTrack(owner, 3);
    QVERIFY(owner.preview().startsWith("ILL TRK\nFG"));
    clickTrack(owner, 1);
    QVERIFY(owner.preview().startsWith("ILL TRK\nFG"));
    QVERIFY(db(owner, 1).rows[1].isEmpty());
    owner.key("Escape");
    clickTrack(owner, 1);
    // The owned MI is acknowledged; the unassociated HJ is still sounding.
    QVERIFY(owner.spcAudioWanted(size));
    QCOMPARE(db(other, 1).rows[1], "MI");
    QVERIFY(owner.preview().isEmpty());
    clickTrack(owner, 1);
    QCOMPARE(owner.preview().trimmed(), "OWN 7777 7777");
    clickTrack(owner, 2);
    QCOMPARE(db(owner, 2).rows[0], "HJ");
    QVERIFY(!owner.spcAudioWanted(size));
    QVERIFY(db(other, 2).rows[0].isEmpty());
    owner.key("F7");
    owner.key("G");
    clickTrack(owner, 2);
    QVERIFY(owner.preview().startsWith("ILL TRK\nFG"));
    owner.key("Escape");
    QVERIFY(other.spcAudioWanted(size));
    other.key("F7");
    other.key("G");
    clickTrack(other, 2);
    QVERIFY(other.preview().isEmpty());
    QCOMPARE(db(other, 2).rows[0], "HJ");
    QVERIFY(!other.spcAudioWanted(size));
    other.key("F7");
    other.key("G");
    clickTrack(other, 2);
    QVERIFY(other.preview().startsWith("ILL TRK\nFG"));
    other.key("Escape");
    QVERIFY(!db(owner, 8).full);
    clickTrack(owner, 8);
    QVERIFY(db(owner, 8).full);
    clickTrack(owner, 8);
    QVERIFY(!db(owner, 8).full);
    const auto mismatchRow = [&](STARSPane& pane) {
      return pane.trackDatablock(pane.radarTracks()["5"]).rows[4].trimmed();
    };
    QCOMPARE(mismatchRow(owner), "1200");
    clickTrack(other, 5);
    QCOMPARE(mismatchRow(other), "1200");
    clickTrack(owner, 5);
    QVERIFY(mismatchRow(owner).isEmpty());
    tick(0);
    QVERIFY(mismatchRow(other).isEmpty());
    QCOMPARE(owner.radarTracks()["5"].report.plan->assignedBeacon, "1200");
    QCOMPARE(reference.tracks()["5"].report.plan->assignedBeacon, "1234");
    QVERIFY(owner.preview().isEmpty());
    QVERIFY(db(owner, 5).rows[3].trimmed().isEmpty());
    // Both positions see the dark blink phase. Only the owner can
    // acknowledge the transfer failure, and the next slew reads the beacon.
    other.preferences().quickLook.insert("2A", false);
    QVERIFY(db(owner, 7).rows[3].trimmed().isEmpty());
    QVERIFY(db(other, 7).full);
    QVERIFY(db(other, 7).rows[3].trimmed().isEmpty());
    clickTrack(owner, 7);
    QVERIFY(owner.preview().isEmpty());
    QCOMPARE(db(owner, 7).rows[3].trimmed(), "00");
    QCOMPARE(db(other, 7).rows[3].trimmed(), "00");
    other.preferences().quickLook.remove("2A");
    clickTrack(owner, 7);
    QCOMPARE(owner.preview().trimmed(), "NOABC 2345");
    owner.key("F7");
    owner.key("B");
    clickTrack(owner, 4);
    QCOMPARE(owner.preview().section('\n', 0, 0), "OTHER       2345");
    clickTrack(owner, 6);
    QVERIFY(owner.preview().startsWith("ILL TRK\nFB"));
    clickTrack(owner, 5);
    QVERIFY(owner.preview().startsWith("MISMATCH 1200 1200\nFB"));
    clickTrack(owner, 10);
    QVERIFY(owner.preview().startsWith("NO TRK\nFB"));
    clickTrack(owner, 3);
    QVERIFY(db(owner, 3).rows[1].isEmpty());
    QCOMPARE(db(other, 3).rows[1], "1234");
    owner.key("E");
    clickTrack(owner, 3);
    QVERIFY(owner.preview().startsWith("FORMAT\nFB"));
    owner.key("Enter");
    QCOMPARE(db(owner, 3).rows[1],
             "1234");  // Global BE clears explicit overrides.
    owner.key("F7");
    owner.key("B");
    clickTrack(owner, 3);
    owner.key("Escape");
    clickTrack(owner, 4);
    QVERIFY(db(owner, 4).full);
    clickTrack(owner, 4);
    QVERIFY(!db(owner, 4).full);
    QTRY_VERIFY((tick(2), reference.tracks()["1"].report.beacon == "7700" &&
                              db(owner, 1).rows[1].isEmpty()));
    QCOMPARE(owner.radarTracks()["5"].report.plan->assignedBeacon, "1200");
    // A code change re-arms both panes. One explicit acknowledgement
    // steadies the new alert at both positions.
    QVERIFY(db(owner, 2).rows[0].isEmpty());
    QVERIFY(db(other, 2).rows[0].isEmpty());
    owner.key("F7");
    owner.key("G");
    clickTrack(owner, 2);
    QCOMPARE(db(owner, 2).rows[0], "RF");
    QCOMPARE(db(other, 2).rows[0], "RF");
    QTRY_VERIFY((tick(4), !reference.tracks()["3"].report.plan &&
                              db(owner, 3).rows[1] == "1234"));
    QCOMPARE(owner.radarTracks()["5"].report.plan->assignedBeacon, "4360");
    QCOMPARE(mismatchRow(owner), "1200");
    QVERIFY(owner.radarTracks()["5"].pending);
    clickTrack(owner, 5);
    QCOMPARE(owner.radarTracks()["5"].report.plan->assignedBeacon, "4360");
    // FP cleared and recurred between playback ticks, so it blinks again.
    QVERIFY(db(owner, 7).rows[3].trimmed().isEmpty());
    clickTrack(owner, 7);
    QCOMPARE(db(owner, 7).rows[3].trimmed(), "00");
    owner.key("F7");
    owner.key("B");
    owner.key("I");
    owner.key("Enter");
    QVERIFY(db(owner, 3).rows[1].isEmpty());
    clickTrack(owner, 3);
    QCOMPARE(db(owner, 3).rows[1], "1234");
    QTRY_VERIFY_WITH_TIMEOUT(db(owner, 3).rows[1].isEmpty(), 6000);

    const auto load = [&](int offset, QString acid) {
      owner.key("F7");
      owner.key("B");
      QTRY_VERIFY((tick(offset), clickTrack(owner, 7),
                   owner.preview().startsWith(acid + ' ')));
      owner.key("Escape");
    };
    owner.key("F7");
    owner.key("T");
    owner.key("C");
    owner.key("Enter");
    load(6, "FROZEN");
    QVERIFY(db(owner, 7).rows[3].contains("ZZ"));
    clickTrack(owner, 7);
    QVERIFY(owner.preview().isEmpty());
    QVERIFY(owner.systemListText("TC").join(' ').contains("C 2345 ZZ"));
    load(8, "SUSP");
    other.key("F7");
    other.key("T");
    other.key("C");
    other.key("Enter");
    QVERIFY(
        owner.systemListText("TC").join(' ').contains("SUSP    S 2345 006"));
    QCOMPARE(other.systemListText("TC"), QStringList{"COAST/SUSPEND"});
    QSet<QString> numbers;
    for (int id = 20; id <= 120; ++id) {
      const auto label = db(other, id).suspendedLabel;
      QCOMPARE(db(owner, id).suspendedLabel, label);
      numbers.insert(label);
    }
    QCOMPARE(numbers.size(), 101);
    QVERIFY(numbers.contains("#"));
    QVERIFY(numbers.contains("99"));
    const auto list = owner.systemListText("TC");
    QVERIFY(list.join(' ').contains("PILOT   S 2347 032*"));
    QVERIFY(list.join(' ').contains("PRIMARY S 2346 RDR"));
    const auto number = list.filter("SUSP    S").value(0).left(2).trimmed();
    QVERIFY(!number.isEmpty());
    for (auto* pane : {&owner, &other}) {
      QCOMPARE(db(*pane, 7).suspendedLabel, number);
      clickTrack(*pane, 7);
      QCOMPARE(pane->preview(), "SUSP 2345 2A 006\nA1230 JFK");
      QVERIFY(!db(*pane, 7).visible);
      QCOMPARE(db(*pane, 7).suspendedLabel, number + " 006");
      pane->key("Enter");
      QVERIFY(pane->preview().isEmpty());
      QCOMPARE(db(*pane, 7).suspendedLabel, number + " 006");
      clickTrack(*pane, 7);
      QVERIFY(pane->preview().isEmpty());
      QCOMPARE(db(*pane, 7).suspendedLabel, number);
    }
    owner.key("F3");
    owner.key("X");
    owner.key("Enter");
    QVERIFY(owner.preview().contains("FORMAT"));
    owner.key("Escape");
    QVERIFY(owner.keyboardKey("TRK_SUSP"));
    owner.key("E");
    owner.key("Enter");
    const auto enabled = owner.preferenceSnapshot();
    QCOMPARE(db(owner, 7).suspendedLabel, number + " 006");
    QCOMPARE(db(other, 7).suspendedLabel, number);
    for (int i = 0; i < 2; ++i) {
      clickTrack(owner, 7);
      QVERIFY(owner.preview().startsWith("SUSP 2345 2A 006"));
    }
    clickTrack(owner, 9);
    QVERIFY(owner.preview().startsWith("PRIMARY 2346 2A RDR"));
    QVERIFY(db(owner, 9).suspendedLabel.endsWith(" RDR"));
    clickTrack(owner, 10);
    QVERIFY(owner.preview().startsWith("PILOT 2347 2A 032*"));
    QVERIFY(db(owner, 10).suspendedLabel.endsWith(" 032*"));
    clickTrack(owner, 11);
    QCOMPARE(owner.preview().section('\n', 0, 0), "BEACON 2340 2A");
    owner.key("F3");
    owner.key("I");
    owner.key("Enter");
    QCOMPARE(db(owner, 7).suspendedLabel, number);
    QCOMPARE(owner.systemListText("TC"), list);
    owner.applyPreferenceSnapshot(enabled);
    QCOMPARE(db(owner, 7).suspendedLabel, number + " 006");
    load(10, "PENDING");
    clickTrack(owner, 7);
    QVERIFY(owner.preview().isEmpty());
    QVERIFY(db(owner, 7)
                .rows[1]
                .isEmpty());  // A pending handoff prevents SPC acknowledgement.
    load(12, "ACCEPTED");
    clickTrack(owner, 7);
    QVERIFY(db(owner, 7)
                .rows[1]
                .isEmpty());  // First release acknowledges the handoff.
    clickTrack(owner, 7);
    QCOMPARE(db(owner, 7).rows[1], "EM");
    QVERIFY(db(other, 7).rows[1].isEmpty());
    owner.key("F7");
    owner.key("B");
    clickTrack(owner, 3);
    QCOMPARE(db(owner, 3).rows[1], "1234");
    owner.resetTraffic();
    QTRY_VERIFY((tick(0), owner.trafficInitialized() &&
                              reference.tracks()["1"].report.beacon == "7777"));
    QCOMPARE(owner.radarTracks()["5"].report.plan->assignedBeacon, "1234");
    QVERIFY(db(owner, 3).rows[1].isEmpty());  // The last LDB override was
                                              // specific to the old playback.
  }
  void ssaPlayback() {
    const auto stamp = QStringLiteral("2026-11-21T16:44:00Z");
    const auto second =
        QDateTime::fromString(stamp, Qt::ISODate).toSecsSinceEpoch();
    QString xml = "<TATrackAndFlightPlan><src>N90</src>";
    int id = 0;
    for (const auto beacon :
         {"7777", "7500", "7600", "7700", "7400", "7500", "1200"}) {
      xml += QString(
                 "<record><track><trackNum>%1</trackNum><mrtTime>%2</mrtTime>"
                 "<lat>40</lat><lon>-74</lon><reportedBeaconCode>%3</"
                 "reportedBeaconCode>"
                 "</track></record>")
                 .arg(++id)
                 .arg(stamp, beacon);
    }
    xml += "</TATrackAndFlightPlan>";
    const auto entry =
        QJsonDocument(QJsonObject{{"version", 1},
                                  {"facility", "N90"},
                                  {"receivedAt", stamp},
                                  {"sequence", 1},
                                  {"writer", "a"},
                                  {"queue", "Q"},
                                  {"encoding", "text"},
                                  {"root", "TATrackAndFlightPlan"},
                                  {"body", xml}})
            .toJson(QJsonDocument::Compact) +
        '\n';
    QTemporaryDir dir;
    net::test::part(dir, second - 240, 1, entry);
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(second, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    STARSPane pane;
    pane.preferences().ssaFields = {"STATUS", "SPC"};
    const auto status = [&](qint64 offset) {
      pane.updateTraffic(cache, (second + offset) * 1000);
      return pane.ssaRows().front().front().text;
    };
    QTRY_COMPARE(status(-1), "NR/NR/NA");
    QCOMPARE(pane.ssaRows().size(), 1);
    QTRY_COMPARE(status(0), "OK/OK/NA");
    QCOMPARE(pane.ssaRows().size(), 2);
    const auto codes = pane.ssaRows()[1];
    QString all;
    for (const auto& field : codes) all += field.text;
    QCOMPARE(all, "HJ RF EM LL MI");
    const auto scaled = [&](renderer::RGB color) {
      return colors::brightness(color, pane.preferences().brightness.lists);
    };
    QCOMPARE(codes.front().color.g, scaled(pane.palette().TextAlert).g);
    QCOMPARE(codes.back().color.g, scaled(pane.palette().TextWarning).g);
    QTRY_COMPARE(status(30), "NR/NR/NA");
    QCOMPARE(pane.ssaRows().size(), 1);
    QTRY_COMPARE(status(60),
                 "NA/NA/NA");  // Next window has no recorded object.
    QTRY_COMPARE(status(0), "OK/OK/NA");
    QCOMPARE(pane.ssaRows().size(), 2);
    pane.resetTraffic();
    QCOMPARE(pane.ssaRows().size(), 1);
  }
  void ssaControls() {
    const auto cfg = document(R"({"version":1,"starsConfiguration":{"tcps":[
            {"subset":2,"sectorId":"A"},{"subset":2,"sectorId":"B"},{"subset":2,"sectorId":"C"}],
            "areas":[{"id":"area","ssaAirports":["JFK","LGA"]}]},
            "positions":[{"facility":"JFK","position":{"id":"test","starsConfiguration":{"areaId":"area"}}}]})");
    STARSPane pane(cfg, "test", "2A");
    Dcb dcb(cfg, "test", "2A");
    dcb.radar(&pane);
    auto& prefs = pane.preferences();
    const auto lines = [&] {
      QStringList result;
      for (const auto& row : pane.ssaRows()) {
        QString joined;
        for (const auto& field : row) joined += field.text;
        result.append(joined);
      }
      return result;
    };
    const auto enter = [&](QString command, bool multi = true) {
      pane.key("Escape");
      if (multi) pane.key("F7");
      for (auto ch : command) pane.key(QString(ch));
      pane.key("Enter");
    };
    pane.setRecordingTime("1644/02");
    QCOMPARE(lines(), (QStringList{"", "1644/02"}));  // WX owns its empty row.
    prefs.ssaFields = {"STATUS", "RADAR",   "PTL",  "RANGE",
                       "QL",     "CON/CPL", "PLAN", "SPC"};
    QCOMPARE(lines(),
             (QStringList{"NA/NA/NA FUSED", "50NM PTL: 1.0", "2A CON: 2A"}));
    prefs.ssaFields.remove("STATUS");
    prefs.ssaFields.remove("RANGE");
    QCOMPARE(lines().mid(0, 2), (QStringList{"FUSED", "PTL: 1.0"}));
    enter("SHRWY 09 CLSD");
    enter("S.LGA D AIRSHOW");
    QCOMPARE(lines().front(), "H RWY 09 CLSD");
    QVERIFY(click(dcb, "GI TEXT\nFILTER"));
    QVERIFY(click(dcb, "GI 1\nLGA"));
    QCOMPARE(lines()[1], "LGA:D AIRSHOW");
    enter("S1 Z");
    QCOMPARE(lines()[1], "LGA:Z AIRSHOW");
    enter("S1 *");
    QCOMPARE(lines()[1], "LGA:AIRSHOW");
    enter("S1 Z*");
    QCOMPARE(lines()[1], "LGA:Z");
    enter("S1");
    QVERIFY(!lines().contains("LGA:Z"));
    enter("S*");
    QCOMPARE(lines().front(), "RWY 09 CLSD");
    enter("S.BOGUS X");
    QVERIFY(pane.preview().contains("ILL LINE"));
    enter("S");
    QCOMPARE(lines().front(), "FUSED");
    QVERIFY(click(dcb, "DONE"));
    QVERIFY(click(dcb, "SHIFT"));
    QVERIFY(click(dcb, "PTL ALL"));
    QVERIFY(prefs.ptlAll);
    QVERIFY(click(dcb, "PTL OWN"));
    QVERIFY(!prefs.ptlAll && prefs.ptlOwn);
    QVERIFY(click(dcb, "PTL\nLNTH\n1.0"));
    dcb.key("0");
    dcb.key("Enter");
    QVERIFY(!click(dcb, "PTL OWN"));
    QCOMPARE(prefs.ptlHalfMinutes, 0);
    QVERIFY(!lines().join(' ').contains("PTL:"));
    QVERIFY(click(dcb, "PTL\nLNTH\n0.0"));
    dcb.wheel(1, 1600);
    QCOMPARE(prefs.ptlHalfMinutes, 1);
    QVERIFY(lines().contains("PTL: 0.5"));
    enter("Q2B2C+");
    QVERIFY(lines().contains("QL: 2B+ 2C+"));
    enter("Q2B 9Q");
    QVERIFY(pane.preview().contains("ILL POS"));
    enter("B", false);
    enter("QALL");
    QVERIFY(lines().contains("QL: ALL 2C+ 2B"));
    enter("Q2A");
    QVERIFY(pane.preview().contains("ALL 2C+ 2B"));
    const auto saved = pane.preferenceSnapshot();
    prefs.ssaFields.remove("QL");
    QVERIFY(!lines().join(' ').contains("QL:"));
    net::RadarTrack t;
    t.report.plan.emplace();
    t.owner = "2C";
    prefs.brightness.otherTracks = 65;
    auto d = datablock(t, "2A", {}, prefs, colors::tcw, true, false, false, 0);
    QVERIFY(d.full);
    QCOMPARE(d.color.r, colors::brightness(colors::tcw.OwnedDatablock, 65).r);
    enter("Q+");
    enter("Q");
    QVERIFY(prefs.quickLook.isEmpty());
    pane.applyPreferenceSnapshot(saved);
    QVERIFY(prefs.giFilter[1] && prefs.ptlOwn);
    QVERIFY(lines().contains("QL: ALL 2C+ 2B"));
    enter("SH");
    pane.beginPlayback(1000);
    QVERIFY(!lines().contains("H"));
  }
  void profileAltimeters() {
    const auto config = document(R"({"version":1,"starsConfiguration":{"areas":[
            {"id":"combined","ssaAirports":["EWR","KEWR","JFK","LGA","TEB","CDW","MMU","HPN"]},
            {"id":"cab","ssaAirports":["LGA"]}]},
            "positions":[{"facility":"N90","position":{"id":"app","callsign":"JFK_APP","starsConfiguration":{"areaId":"combined"}}},
                         {"facility":"LGA","position":{"id":"tower","starsConfiguration":{"areaId":"cab"}}}]})");
    STARSPane app(config, "app"), tower(config, "tower");
    QCOMPARE(tower.altimeterStations(), QStringList{"KLGA"});
    const QStringList stations{"KEWR", "KJFK", "KLGA", "KTEB",
                               "KCDW", "KMMU", "KHPN"};
    QCOMPARE(app.altimeterStations(), stations);
    aviation::Altimeters observations;
    constexpr qint64 at = 100000;
    for (const auto& id : stations) observations[id] = {2992, at};
    observations["KJFK"] = {3001, at};
    app.setAltimeters(observations, at);
    QVERIFY(app.airportSettings().isEmpty());
    QCOMPARE(app.systemSetting(), "30.01");
    app.preferences().ssaFields.insert("AIRPORT");
    auto entries = app.airportSettings();
    QCOMPARE(entries.size(), 7);
    QCOMPARE(entries.first().text, "EWR 29.92A");
    QCOMPARE(entries.last().text, "HPN 29.92A");
    observations["KCDW"].observed -= 75 * 60;
    observations["KHPN"] = {};
    app.setAltimeters(observations, at);
    entries = app.airportSettings();
    QCOMPARE(entries.at(4).text, "CDW 29.92M");
    QVERIFY(!entries.at(4).missing);
    QVERIFY(!entries.last().missing);
    QCOMPARE(entries.last().text.trimmed(), "HPN");
    app.preferences().ssaFields.remove("AIRPORT");
    app.setAltimeters(observations, at + 10 * 60);
    entries = app.airportSettings();
    QCOMPARE(entries.size(), 1);
    QVERIFY(entries.first().missing);
    QCOMPARE(entries.first().text, "CDW 29.92M");
    app.setAltimeters({}, at);
    QVERIFY(app.airportSettings().isEmpty());
    QVERIFY(app.systemSetting().isEmpty());
  }
  void altimeterCommands() {
    const auto config = document(
        R"({"version":1,"starsConfiguration":{"areas":[{"id":"cab","ssaAirports":["JFK","LGA"]}]},
            "positions":[{"facility":"JFK","position":{"id":"tower","starsConfiguration":{"areaId":"cab"}}}]})");
    STARSPane pane(config, "tower");
    const auto command = [&](const QString& text) {
      pane.key("F7");
      for (auto character : text) pane.key(QString(character));
      pane.key("Enter");
      return pane.preview().section('\n', 0, 0);
    };
    constexpr qint64 start = 100000;
    pane.beginPlayback(start);
    pane.preferences().ssaFields.insert("AIRPORT");
    QCOMPARE(command("AJFK 2992"), "");
    QCOMPARE(pane.systemSetting(), "29.92");
    QCOMPARE(pane.airportSettings().value(0).text, "JFK 29.92 ");
    QCOMPARE(command("AKLGA 2980E"), "");
    aviation::Altimeters reports{{"KJFK", {3012, start}},
                                 {"KLGA", {3001, start}}};
    pane.setAltimeters(reports, start + 90 * 60);
    QCOMPARE(pane.airportSettings().value(1).text, "LGA 29.80E");
    pane.preferences().ssaFields.remove("AIRPORT");
    QVERIFY(pane.airportSettings().isEmpty());
    pane.preferences().ssaFields.insert("AIRPORT");

    QCOMPARE(command("AJFK 2699"), "ILL VALUE");
    QCOMPARE(command("AJFK 3201E"), "ILL VALUE");
    for (auto invalid :
         {"AORD 3000", "AJFK E", "AJFK 2992X", "AJFK 29.92", "AJFK2992"}) {
      QCOMPARE(command(invalid), "FORMAT");
      QCOMPARE(pane.systemSetting(), "29.92");
    }
    QCOMPARE(command("AJFK 2700"), "");
    QCOMPARE(command("AJFK 3200E"), "");
    QCOMPARE(pane.systemSetting(), "32.00");
    QCOMPARE(command("ALGA A"), "");
    QVERIFY(pane.airportSettings().value(1).missing);
    QCOMPARE(command("AJFK 2999A"), "");
    const auto enteredAt = start + 90 * 60;
    reports["KJFK"] = {2993, enteredAt};
    pane.setAltimeters(reports, enteredAt);
    QCOMPARE(pane.airportSettings().value(0).text, "JFK 29.99A");
    reports["KJFK"] = {3002, enteredAt + 60};
    pane.setAltimeters(reports, enteredAt + 60);
    QCOMPARE(pane.airportSettings().value(0).text, "JFK 30.02A");
    QCOMPARE(command("AJFK 3005E"), "");
    pane.beginPlayback(start);
    pane.setAltimeters({{"KJFK", {3012, start}}}, start);
    QCOMPARE(pane.systemSetting(), "30.12");
  }
  void redsReference() {
    QFile file(QString::fromUtf8(STARS_MAP_REFERENCE));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto reference = QJsonDocument::fromJson(file.readAll()).object();
    auto maps = reference["maps"].toObject();
    for (auto facility = maps.begin(); facility != maps.end(); ++facility) {
      const auto root = qEnvironmentVariable("STARS_RESOURCES");
      auto bundle = QJsonDocument::fromJson(
                        readCompressedResource(
                            root + "/videomaps/" + facility.key() + ".json.zst",
                            512 * 1024 * 1024))
                        .object();
      QMap<QString, QJsonObject> geometries;
      for (auto value : bundle["videoMaps"].toArray()) {
        auto m = value.toObject();
        geometries[m["id"].toString()] = m["geojson"].toObject();
      }
      for (auto value : facility.value().toArray()) {
        const auto expected = value.toObject();
        const auto id = expected["id"].toString();
        QVERIFY(geometries.contains(id));
        auto actual = STARSPane::geometry(geometries[id]);
        QCOMPARE(actual->points().size(),
                 std::size_t(expected["points"].toInt()));
        QCOMPARE(actual->indices().size(),
                 std::size_t(expected["indices"].toInt()));
        QCryptographicHash hash(QCryptographicHash::Sha256);
        auto append = [&](quint32 v) {
          auto little = qToLittleEndian(v);
          hash.addData(
              QByteArrayView(reinterpret_cast<const char*>(&little), 4));
        };
        // Match the reference's signed-zero canonicalization.
        for (const auto& p : actual->points()) {
          append(std::bit_cast<quint32>(p.x == 0 ? 0.f : p.x));
          append(std::bit_cast<quint32>(p.y == 0 ? 0.f : p.y));
        }
        for (auto index : actual->indices()) append(index);
        QVERIFY2(QString::fromLatin1(hash.result().toHex()) ==
                     expected["sha256"].toString(),
                 qPrintable(facility.key() + "/" + id +
                            ": geometry differs from REDS"));
      }
    }
    for (auto value : reference["transforms"].toArray()) {
      auto t = value.toObject();
      auto center = t["center"].toArray(), size = t["size"].toArray();
      auto config = configuration();
      auto stars = config["starsConfiguration"].toObject();
      auto areas = stars["areas"].toArray();
      auto area = areas[0].toObject();
      area["visibilityCenter"] =
          QJsonObject{{"lon", center[0]}, {"lat", center[1]}};
      areas[0] = area;
      stars["areas"] = areas;
      config["starsConfiguration"] = stars;
      STARSPane radar(config, "position");
      const QSizeF extent(size[0].toDouble(), size[1].toDouble());
      auto geo = t["geographic"].toArray(), pixel = t["pixel"].toArray();
      close(radar.geographic({300, 200}, extent),
            {geo[0].toDouble(), geo[1].toDouble()});
      close(radar.screen({center[0].toDouble() + .1, center[1].toDouble() + .1},
                         extent),
            {pixel[0].toDouble(), pixel[1].toDouble()}, .0001);
    }
  }
  void geometryStyles() {
    auto geometry =
        STARSPane::geometry(document(R"({"type":"FeatureCollection","features":[
          {"properties":{"isLineDefaults":true,"style":"Dashed"}},
          {"geometry":{"type":"LineString","coordinates":[[1,2],[3,4]]}},
          {"properties":{"style":"SOLID"},"geometry":{"type":"LineString","coordinates":[[5,6],[7,8],[9,10]]}},
          {"properties":{"isLineDefaults":true,"style":"Solid"}},
          {"geometry":{"type":"MultiLineString","coordinates":[[[11,12],[13,14]],[[15,16],[17,18]]]}},
          {"geometry":{"type":"Point","coordinates":[19,20]}},
          {"geometry":{"type":"Polygon","coordinates":[[[1,1],[2,2],[1,1]]]}}
        ]})"));
    QCOMPARE(geometry->points().size(), 7u);
    QCOMPARE(geometry->indices().size(), 8u);
    QCOMPARE(geometry->points().front().x, 5.f);
    QCOMPARE(geometry->points().back().y, 18.f);
    QVERIFY_THROWS_EXCEPTION(
        std::runtime_error, STARSPane::geometry(document(R"({"type":"bad"})")));
  }
  void missingMapCoordinate() {
    auto geometry =
        STARSPane::geometry(document(R"({"type":"FeatureCollection","features":[
          {"geometry":{"type":"LineString","coordinates":[[1,2],[3,4],[5,null],[7,8],[9,10]]}}
        ]})"));
    QCOMPARE(geometry->points().size(), 4u);
    QCOMPARE(geometry->indices().size(), 4u);
    auto radar = STARSPane::load("NCT/");
    radar.toggleMap(580);
    QVERIFY(radar.visible(580));
  }
  void coordinates() {
    STARSPane radar(configuration(), "position");
    QCOMPARE(radar.center(), QPointF(-74, 40));
    QCOMPARE(radar.range(), 50.);
    for (QSizeF size : {QSizeF(1280, 776), QSizeF(700, 1100)}) {
      close(radar.screen(radar.center(), size),
            {size.width() / 2, size.height() / 2});
      for (QPointF p : {QPointF(0, 0), QPointF(300, 200),
                        QPointF(size.width(), size.height())})
        close(radar.screen(radar.geographic(p, size), size), p);
      auto projection = radar.projection(size);
      auto geo = radar.geographic({300, 200}, size);
      const double x =
          projection[0] * geo.x() + projection[4] * geo.y() + projection[12];
      const double y =
          projection[1] * geo.x() + projection[5] * geo.y() + projection[13];
      QVERIFY(std::abs((x + 1) * size.width() / 2 - 300) < .02);
      QVERIFY(std::abs((1 - y) * size.height() / 2 - 200) < .02);
    }
    // Range is center-to-nearest-edge, measured in local nautical miles.
    const auto east =
        radar.geographic({1028, 388}, {1280, 776}) - radar.center();
    const double scale =
        (59.998660261511354 / 60) * std::cos(40 * std::numbers::pi / 180);
    QVERIFY(std::abs(std::hypot(east.x() * 60 * scale, east.y() * 60) - 50) <
            1e-8);
  }
  void panZoom() {
    STARSPane radar(configuration(), "position");
    const QSizeF size(1280, 776);
    const QPointF cursor(730, 420);
    auto anchor = radar.geographic(cursor, size);
    radar.zoom(1, false, cursor, size);
    QCOMPARE(radar.range(), 51.);
    close(radar.geographic(cursor, size), anchor);
    radar.zoom(-1, true, cursor, size);
    QCOMPARE(radar.range(), 48.);
    close(radar.geographic(cursor, size), anchor);
    auto fixed = radar.center();
    auto before = radar.screen(fixed, size);
    radar.pan({12, -8}, size);
    close(radar.screen(fixed, size), before + QPointF(12, -8), .1);
    QVERIFY(radar.offCenter());
    auto user = radar.center();
    QVERIFY(radar.key("Ctrl+F2"));
    QCOMPARE(radar.center(), QPointF(-74, 40));
    QVERIFY(radar.key("Ctrl+F2"));
    close(radar.center(), user);
    radar.zoom(-1000, false, {640, 388}, size);
    QCOMPARE(radar.range(), 6.);
    radar.zoom(1000, false, {640, 388}, size);
    QCOMPARE(radar.range(), 512.);
    radar.placeCenter();
    QVERIFY(radar.placingCenter());
    radar.finishCenter();
    QVERIFY(!radar.placingCenter());
  }
  void menu() {
    STARSPane radar(configuration(), "position");
    radar.loadBundle(bundle());
    Dcb dcb(configuration(), "position", "2A");
    dcb.radar(&radar);
    QVERIFY(!radar.visible(1));
    QVERIFY(click(dcb, "1\nFIRST"));
    QVERIFY(radar.visible(1));
    QVERIFY(selected(dcb, "1\nFIRST"));
    QVERIFY(click(dcb, "MAPS"));
    QVERIFY(click(dcb, "2\nSECOND"));
    QVERIFY(radar.visible(2));
    QVERIFY(click(dcb, "GEO\nMAPS"));
    QCOMPARE(radar.listText(), QString("GEOGRAPHIC MAPS\n>  1 FIRST    FIRST "
                                       "MAP\n>  2 SECOND   SECOND MAP"));
    QVERIFY(click(dcb, "CURRENT"));
    QCOMPARE(radar.list(), STARSPane::List::Current);
    QVERIFY(click(dcb, "2\nSECOND"));
    QVERIFY(!radar.visible(2));
    QVERIFY(!radar.listText().contains("SECOND"));
    QVERIFY(click(dcb, "CLR ALL"));
    QVERIFY(!radar.visible(1));
    QCOMPARE(radar.listText(), QString("MAPS"));
    QVERIFY(click(dcb, "CURRENT"));
    QVERIFY(radar.listText().isEmpty());
    QVERIFY(click(dcb, "AIRPORT"));
    QVERIFY(click(dcb, "SYS\nPROC"));
    QVERIFY(radar.listText().isEmpty());
    QVERIFY(click(dcb, "DONE"));
    QVERIFY(click(dcb, "PLACE\nCNTR"));
    QVERIFY(radar.placingCenter());
    QVERIFY(selected(dcb, "OFF\nCNTR"));
    radar.finishCenter();
    QVERIFY(click(dcb, "OFF\nCNTR"));
    QVERIFY(!radar.offCenter());
    radar.zoom(1, false, {640, 388}, {1280, 776});
    QCOMPARE(dcb.layout(1600).front().text, QString("RANGE\n51"));
    QCOMPARE(radar.mapColor(1).r, 140.f / 255 * .5f);
    QCOMPARE(radar.mapColor(2).r, 140.f / 255 * .4f);
  }
  void actualBundle() {
    auto radar = STARSPane::load("N90/01GAPSKE7VB3ZEB57HJRA0VH8D");
    QCOMPARE(radar.range(), 50.);
    close(radar.center(), {-73.76633, 40.6395});
    radar.toggleMap(221);
    QVERIFY(radar.visible(221));
    radar.toggleMap(200);
    QVERIFY(radar.visible(200));
    radar.toggleList(STARSPane::List::Current);
    QVERIFY(radar.listText().contains(">221"));
    QVERIFY(radar.listText().contains(">200"));
    stars::renderer::CmdBuffer cb;
    radar.draw(cb, Fonts{}, 1280, 800, 2560, 1600, 24);
    std::size_t vertices = 0;
    for (const auto& command : cb.commands())
      if (command.called) vertices += command.called->points().size();
    QVERIFY(vertices > 1000);
    radar.clearMaps();
    QVERIFY(!radar.visible(200));
  }
  void fontB() {
    for (bool setB : {false, true})
      for (unsigned size = 0; size < 6; ++size) {
        auto bytes =
            readCompressedResource(setB ? ":/resources/bmp/stars/b.bin.zst"
                                        : ":/resources/bmp/stars/a.bin.zst");
        auto expected =
            stars::renderer::Font::parse(
                {reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                 std::size_t(bytes.size())})
                .sizes[size];
        auto actual = loadFont(setB, size);
        QCOMPARE(actual.height, expected.height);
        QCOMPARE(actual.lineHeight, expected.lineHeight);
        for (unsigned i = 0; i < 256; ++i) {
          const auto& a = actual.glyphs[i];
          const auto& e = expected.glyphs[i];
          QCOMPARE(a.width, e.width);
          QCOMPARE(a.height, e.height);
          QCOMPARE(a.advance, e.advance);
          for (unsigned y = 0; y < a.height; ++y)
            for (unsigned x = 0; x < a.width; ++x)
              QCOMPARE(
                  actual.pixels[(a.y + y) * actual.atlasWidth + a.x + x],
                  expected.pixels[(e.y + y) * expected.atlasWidth + e.x + x]);
        }
      }
  }
};
QTEST_GUILESS_MAIN(RadarTest)
#include "radar.moc"
