#include "weather.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest>

#include "../../stars/itws.h"
#include "itws.h"
#include "metar.h"
#include "net/tests/window.h"

using namespace stars::ui;

class WeatherTest : public QObject {
  Q_OBJECT
 private slots:
  void rotatedItwsGrid() {
    // Rotation is clockwise about the TRP, including the lower-left offset.
    stars::ItwsGrid grid;
    grid.latitude = 40.;
    grid.longitude = -74.;
    grid.rotation = 90.;
    grid.x = 1000.;
    grid.y = -1000.;
    grid.dx = grid.dy = 1000.;
    grid.rows = grid.columns = 1;
    grid.width = 2;
    grid.cells = QByteArray::fromHex("060f");
    auto frame = grid.render();
    const auto& level = frame->levels[5];
    QVERIFY(level.fill && level.stipple && level.faaStipple);
    const auto vertices = level.fill->points();
    QCOMPARE(vertices.size(), 4u);
    // NW corner is exactly 1 km south; SW corner is also 1 km west.
    QVERIFY(std::abs(vertices[0].x + 74.) < 1e-5);
    QVERIFY(std::abs(vertices[0].y - 39.991007) < 1e-5);
    QVERIFY(vertices[3].x < vertices[0].x);
    QVERIFY(vertices[1].y < vertices[0].y);
  }

  void itwsPlayback() {
    QCOMPARE(itwsSite("N90"), "N90");
    QCOMPARE(itwsSite("A80"), "ATL");
    QVERIFY(itwsSite("A11").isEmpty());
    QFile fixture(QFINDTESTDATA("reference/sdf-9850.xml.gz"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto compressed = fixture.readAll();
    auto grid = stars::decodeItws(compressed);
    QVERIFY(grid);
    QCOMPARE(grid->columns, 223);
    QCOMPARE(grid->rows, 223);
    QCOMPARE(grid->rotation, -3.);
    QCOMPARE(grid->x, -110206.);
    QCOMPARE(grid->source, "SDF");
    QTemporaryDir dir;
    const auto previous = qgetenv("STARS_ITWS_DIR");
    auto restore = qScopeGuard([&] {
      if (previous.isNull())
        qunsetenv("STARS_ITWS_DIR");
      else
        qputenv("STARS_ITWS_DIR", previous);
    });
    qputenv("STARS_ITWS_DIR", dir.path().toUtf8());
    const auto received = grid->generated + 250;
    const auto stamp = QDateTime::fromMSecsSinceEpoch(received, QTimeZone::UTC);
    const QJsonObject record{
        {"version", 1},
        {"sequence", 1},
        {"writer", "test"},
        {"queue", "sample"},
        {"sites", QJsonArray{"SDF"}},
        {"receivedAt", stamp.toString(Qt::ISODateWithMs)},
        {"encoding", "base64"},
        {"body", QString::fromLatin1(compressed.toBase64())}};
    const auto second = received / 1000;
    const auto next = received + 10000;
    auto replacement = record;
    replacement["sequence"] = 2;
    replacement["receivedAt"] = stamp.addSecs(10).toString(Qt::ISODateWithMs);
    auto updated = stars::inflateWeatherGzip(compressed);
    updated.replace(QByteArray::number(grid->generated / 1000),
                    QByteArray::number(grid->generated / 1000 + 10));
    replacement["body"] = QString::fromLatin1(updated.toBase64());
    stars::net::test::part(
        dir, second - second % 300, 1,
        QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n' +
            QJsonDocument(replacement).toJson(QJsonDocument::Compact) + '\n',
        false, "itws/v1/SDF");
    ItwsArchive archive("SDF");
    Weather::Sample sample;
    QTRY_VERIFY((sample = archive.sample(received - 1)).ready);
    QVERIFY(!sample.pictures[0]);
    QTRY_VERIFY((sample = archive.sample(received)).pictures[0]);
    auto frame = sample.pictures[0];
    QVERIFY(frame->levels[0].fill && frame->levels[1].fill &&
            frame->levels[1].faaStipple &&
            frame->levels[1].experimentalStipple);
    QVERIFY(!frame->levels[2].fill);
    const auto point = frame->levels[0].fill->points().front();
    QVERIFY(point.x > -88 && point.x < -84 && point.y > 36 && point.y < 40);
    Weather::Display display;
    QVERIFY(display.shouldReplace(sample, received, {}));
    QCOMPARE(sample.expiresMs, grid->expires);
    // The first poll at the receipt boundary only launches the worker.
    sample = archive.sample(next);
    QVERIFY(!sample.ready && !sample.pictures[0]);
    QVERIFY(!display.shouldReplace(sample, next, {}));
    QTRY_VERIFY((sample = archive.sample(next)).ready);
    QVERIFY(display.shouldReplace(sample, next, {}));
    QVERIFY(sample.pictures[0]);
    QCOMPARE(sample.pictures[0]->observed, frame->observed + 10);
    QCOMPARE(sample.pictures[1], frame);
    QVERIFY(
        !display.shouldReplace(archive.sample(next + 60000), next + 60000, {}));
    QVERIFY(display.shouldReplace(archive.sample(grid->expires), grid->expires,
                                  {}));
    QTRY_VERIFY((sample = archive.sample(grid->expires)).ready);
    QVERIFY(!sample.pictures[0]);
    QTRY_VERIFY((sample = archive.sample(received)).pictures[0]);
  }

  void altimeterArchive() {
    QTemporaryDir dir;
    QFile source(dir.filePath("metars.csv"));
    QVERIFY(source.open(QIODevice::WriteOnly));
    source.write(
        "station,valid,alti\n"
        "JFK,2025-07-15 00:11,29.91\n"
        "JFK,2025-07-14 23:51,30.04\n"
        "JFK,2025-07-15 00:02,M\n"
        "TJSJ,2025-07-14 23:56,30.06\n");
    source.close();
    const qint64 at = QDateTime::fromString("2025-07-15T00:05:00Z", Qt::ISODate)
                          .toSecsSinceEpoch();
    MetarArchive archive({"KJFK", "TJSJ", "KLGA"},
                         QUrl::fromLocalFile(source.fileName()));
    QVERIFY(archive.sample(at).isEmpty());
    QTRY_COMPARE(archive.sample(at).size(), 3);
    const auto readings = archive.sample(at);
    QCOMPARE(readings.value("KJFK").hundredths, 3004);
    QCOMPARE(readings.value("KJFK").observed, at - 14 * 60);
    QCOMPARE(readings.value("TJSJ").hundredths, 3006);
    QCOMPARE(readings.value("KLGA").hundredths, 0);
    QCOMPARE(archive.sample(at + 6 * 60).value("KJFK").hundredths, 2991);
    QCOMPARE(archive.sample(at + 6 * 60 - 1).value("KJFK").hundredths, 3004);
    QVERIFY(archive.sample(at - 24 * 3600).isEmpty());
    QTRY_COMPARE(archive.sample(at - 24 * 3600).size(), 3);
    QCOMPARE(archive.sample(at - 24 * 3600).value("KJFK").hundredths, 0);
  }

  void iemPlayback() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_IEM"))
      QSKIP("Requires IEM archive access");
    MetarArchive archive({"KJFK", "PANC", "TJSJ"});
    const auto at = QDateTime::fromString("2025-07-14T22:56:00Z", Qt::ISODate)
                        .toSecsSinceEpoch();
    QTRY_COMPARE_WITH_TIMEOUT(archive.sample(at).size(), 3, 30000);
    const auto readings = archive.sample(at);
    QCOMPARE(readings.value("KJFK").hundredths, 3004);
    QCOMPARE(readings.value("KJFK").observed, at - 5 * 60);
    QCOMPARE(readings.value("PANC").hundredths, 3037);
    QCOMPARE(readings.value("TJSJ").hundredths, 3006);
  }

  void archiveSelection() {
    QTemporaryDir dir;
    QString listing;
    for (const QString stamp :
         {"20250714-235751", "20250714-235951", "20250715-000151"}) {
      const auto folder =
          "HAWAII/MergedReflectivityQCComposite_00.50/" + stamp.left(8) + "/";
      const auto key = folder + "MRMS_MergedReflectivityQCComposite_00.50_" +
                       stamp + ".grib2.gz";
      QVERIFY(QDir(dir.path()).mkpath(folder));
      const auto fixture = stamp.endsWith("235951")
                               ? QString("weather")
                               : "weather-" + stamp.right(6);
      const auto path = "../../stars/tests/reference/" + fixture + ".grib2.gz";
      QVERIFY(QFile::copy(QFINDTESTDATA(qPrintable(path)), dir.filePath(key)));
      listing += "<Contents><Key>" + key + "</Key></Contents>";
    }
    QFile index(dir.filePath("index.xml"));
    QVERIFY(index.open(QIODevice::WriteOnly));
    index.write(
        ("<ListBucketResult>" + listing + "</ListBucketResult>").toUtf8());
    index.close();
    const qint64 stamp =
        QDateTime::fromString("2025-07-14T23:59:51Z", Qt::ISODate)
            .toSecsSinceEpoch();
    Weather archive("ZHN", QUrl::fromLocalFile(index.fileName()));
    const QRectF view(-1, -1, 2, 2);
    std::shared_ptr<const stars::NexradFrame> frame;
    // A paused selection just after midnight must find the previous day's scan.
    QVERIFY(!archive.sample(stamp + 12, view, false).ready);
    QTRY_VERIFY((frame = archive.sample(stamp + 12, view, false).pictures[0]));
    QCOMPARE(frame->observed, stamp);
    QVERIFY(frame->levels.back().fill);
    QTRY_VERIFY(archive.sample(stamp, view, false).ready);
    const auto cached = archive.sample(stamp, view, false);
    QVERIFY(cached.ready);
    QCOMPARE(cached.pictures[0], frame);
    QCOMPARE(cached.pictures[1]->observed, stamp - 120);
    QVERIFY(!cached.pictures[2]);
    Weather::Display display;
    QVERIFY(display.shouldReplace(cached, stamp * 1000, view));
    const auto pending = archive.sample(stamp + 120, view, false);
    QVERIFY(!pending.ready && !pending.pictures[0]);
    QVERIFY(!display.shouldReplace(pending, (stamp + 120) * 1000, view));
    auto moved = display;
    QVERIFY(moved.shouldReplace(pending, (stamp + 120) * 1000, {20, 20, 1, 1}));
    auto rewind = display;
    QVERIFY(rewind.shouldReplace(pending, stamp * 1000 - 1, view));
    auto empty = display;
    QVERIFY(empty.shouldReplace({{}, true}, stamp * 1000, view));
    QVERIFY(display.shouldReplace(pending, (stamp + 601) * 1000, view));
    Weather::Sample history;
    QTRY_VERIFY((history = archive.sample(stamp + 132, view, false)).ready);
    for (int i = 0; i < 3; ++i) {
      QVERIFY(history.pictures[i]);
      QCOMPARE(history.pictures[i]->observed, stamp + 120 - 120 * i);
    }
    for (auto second : {stamp - 121, stamp + 721}) {
      const auto missing = archive.sample(second, view, false);
      QVERIFY(missing.ready);
      QVERIFY(!missing.pictures[0]);
    }
    QCOMPARE(archive.sample(stamp + 15, view, true).pictures[0], frame);
    const QRectF distant(20, 20, 1, 1);
    QVERIFY(!archive.sample(stamp, distant, false).ready);
    QTRY_VERIFY((frame = archive.sample(stamp, distant, false).pictures[0]) &&
                frame->coverage.contains(distant));
    for (const auto& level : frame->levels) QVERIFY(!level.fill);
  }

  void noaaPlayback() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_NOAA"))
      QSKIP("Requires NOAA archive access");
    Weather archive("ZNY");
    const auto first =
        QDateTime::fromString("2025-07-14T22:00:41Z", Qt::ISODate)
            .toSecsSinceEpoch();
    const auto second =
        QDateTime::fromString("2025-07-14T22:02:40Z", Qt::ISODate)
            .toSecsSinceEpoch();
    const QRectF view(-75, 39.5, 3, 2);
    std::shared_ptr<const stars::NexradFrame> frame;
    QElapsedTimer elapsed;
    elapsed.start();
    Weather::Sample history;
    QTRY_VERIFY_WITH_TIMEOUT(
        (history = archive.sample(first + 65, view, false)).ready, 90000);
    for (const auto& picture : history.pictures) QVERIFY(picture);
    QVERIFY(history.pictures[2]->observed < history.pictures[1]->observed);
    QVERIFY(history.pictures[1]->observed < first);
    frame = history.pictures[0];
    QCOMPARE(frame->observed, first);
    for (int i = 0; i < 5; ++i) QVERIFY(frame->levels[i].fill);
    qInfo() << "NOAA N90 initial playback load (ms)" << elapsed.elapsed();
    const auto initial = frame;
    QTRY_VERIFY_WITH_TIMEOUT(
        (frame = archive.sample(second, view, true).pictures[0]) &&
            frame->observed == second,
        90000);
    elapsed.restart();
    QCOMPARE(archive.sample(second - 1, view, false).pictures[0], initial);
    qInfo() << "Cached rewind (microseconds)" << elapsed.nsecsElapsed() / 1000;
  }
};
QTEST_GUILESS_MAIN(WeatherTest)
#include "weather.moc"
