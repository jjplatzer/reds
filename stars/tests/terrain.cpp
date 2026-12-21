#include "aviation/terrain.h"

#include <zstd.h>

#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <limits>

#include "aviation/packages.h"
#include "stars.h"

using stars::aviation::Terrain;
namespace {
constexpr int size = 16 + 6 * 120 * 120;
QByteArray tile(int south, int west) {
  QByteArray raw(size, 0);
  raw.replace(0, 4, "RDEM");
  qToLittleEndian<quint16>(1, raw.data() + 4);
  qToLittleEndian<quint16>(3, raw.data() + 6);
  qToLittleEndian<qint32>(south, raw.data() + 8);
  qToLittleEndian<qint32>(west, raw.data() + 12);
  for (int i = 0; i < 120 * 120; ++i) {
    for (int k = 0; k < 3; ++k)
      qToLittleEndian<qint16>(i - 100, raw.data() + 16 + i * 6 + k * 2);
  }
  return raw;
}
void install(const QString& path, const QByteArray& data) {
  QVERIFY(QDir().mkpath(QFileInfo(path).path()));
  QFile f(path);
  QVERIFY(f.open(QIODevice::WriteOnly));
  QByteArray bytes(ZSTD_compressBound(data.size()), Qt::Uninitialized);
  const auto n = ZSTD_compress(bytes.data(), bytes.size(), data.constData(),
                               data.size(), 1);
  QVERIFY(!ZSTD_isError(n));
  QCOMPARE(f.write(bytes.constData(), n), qint64(n));
}
}  // namespace
class TerrainTest : public QObject {
  Q_OBJECT
  QTemporaryDir resources_;
  QByteArray oldRoot_;

 private slots:
  void initTestCase() {
    install(resources_.filePath("terrain/v1/3/380/-780.zst"), tile(380, -780));
    oldRoot_ = qgetenv("STARS_RESOURCES");
    qputenv("STARS_RESOURCES", resources_.path().toUtf8());
  }
  void cleanupTestCase() {
    if (oldRoot_.isNull())
      qunsetenv("STARS_RESOURCES");
    else
      qputenv("STARS_RESOURCES", oldRoot_);
  }
  void packages() {
    QTemporaryDir d;
    const auto frame = d.filePath("frame");
    install(frame, tile(399, -761));
    QFile input(frame);
    QVERIFY(input.open(QIODevice::ReadOnly));
    QByteArray data(401 * 4, 0);
    for (int i = 0; i < 400; ++i)
      qToLittleEndian<quint32>(401 * 4, data.data() + i * 4);
    data += input.readAll();
    qToLittleEndian<quint32>(data.size(), data.data() + 400 * 4);
    const auto digest =
        QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex();
    const auto path = d.filePath("terrain-v1/38_-78.rdem");
    const auto bad = d.filePath("terrain-v1/38_-80.rdem");
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    int calls = 0;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
      auto* socket = server.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
        if (!socket->canReadLine()) return;
        const auto request = socket->readAll();
        ++calls;
        const auto body =
            request.contains("38_-78.rdem") ? data : QByteArray("damaged");
        socket->write(
            "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
            QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
      });
    });
    QString ready;
    stars::aviation::TerrainPackages downloads(
        nullptr, QUrl(QString("http://127.0.0.1:%1/").arg(server.serverPort())),
        digest + "  38_-78.rdem\n" + digest + "  38_-80.rdem\n",
        [&](const QString& file) { ready = file; });
    downloads.request(d.filePath("outside.rdem"));
    downloads.request(bad);
    downloads.request(path);
    downloads.request(path);
    QTRY_COMPARE(ready, path);
    QCOMPARE(calls, 2);
    QVERIFY(!QFile::exists(bad));
    Terrain dem(d.path());
    const auto elevation = dem.lookup({-76.09999, 39.99999});
    QVERIFY(elevation);
    QCOMPARE(elevation->mean, -100);
    QVERIFY(!dem.lookup({-78, 38}));
    QVERIFY(!dem.lookup({-76, 40}));
    QFile damaged(path);
    QVERIFY(damaged.open(QIODevice::WriteOnly));
    damaged.write(data.left(data.size() - 1));
    damaged.close();
    QVERIFY(!Terrain(d.path()).lookup({-76.09999, 39.99999}));
  }
  void terrainReadout() {
    const auto config =
        QJsonDocument::fromJson(R"({"version":1,"facility":"TEST",
      "starsConfiguration":{"areas":[{"id":"a","visibilityCenter":{"lon":-77.95,"lat":38.05}}]},
      "positions":[{"position":{"id":"pos","starsConfiguration":{"areaId":"a"}}}]})")
            .object();
    stars::STARSPane pane(config, "pos", "2A");
    const QSizeF size(1600, 1000);
    auto query = [&](QPointF location) {
      const auto cursor = pane.screen(location, size);
      pane.press(cursor, size);
      pane.release(cursor, size);
      return pane.preview().trimmed();
    };
    auto enter = [&] {
      pane.key("F7");
      pane.key("Z");
      pane.key("T");
    };
    enter();
    QCOMPARE(
        query({-77.9996, 38.0996}),
        "TERRAIN TILE INFORMATION:\nROW 1 COL 1 INDEX 0000000\nALTITUDE -100");
    enter();
    QCOMPARE(query({-77.89, 38.05}), "ILL RANGE");
    pane.key("M");
    enter();
    QCOMPARE(query({-77.9996, 38.0996}),
             "TERRAIN TILE INFORMATION:\nROW 1 COL 1 INDEX 0000000\nALTITUDE "
             "-100\nMFZ\nT");
    QCOMPARE(query({-77.89, 38.05}), "ILL RANGE\nMFZ\nT");
    QCOMPARE(query({-77.9004, 38.0004}),
             "TERRAIN TILE INFORMATION:\nROW 120 COL 120 INDEX "
             "0014399\nALTITUDE 14299\nMFZ\nT");
    pane.key("Escape");
    QVERIFY(pane.preview().isEmpty());
  }
  void primaryOnlyLabel() {
    using namespace stars;
    net::RadarTrack track;
    auto& r = track.report;
    r.status = "active";
    r.address = "000000";
    r.altitude = 0;
    r.adsb = false;
    r.speed = 94;
    r.location = QPointF(-77.91, 38.09999);
    Preferences prefs;
    auto block = [&] {
      return datablock(track, {}, {}, prefs, colors::tcw, false, false, false,
                       0);
    };
    QVERIFY(block().visible);
    QCOMPARE(block().rows[2], "RDR");
    r.status = "coasting";
    QCOMPARE(block().rows[2], "CST");
    r.status = "active";
    r.location = QPointF(-78, 38.09999);
    QVERIFY(!block().visible);
    prefs.unassociatedAltitude[0] = 0;
    for (double lon : {-78., -77.9165, -77.8}) {
      r.location = QPointF(lon, 38.09999);
      QCOMPARE(block().rows[2], "000");
    }
    r.location = QPointF(-77.91, 38.09999);
    const auto original = r;
    auto reject = [&](auto change) {
      r = original;
      change(r);
      QVERIFY(!block().rows[2].startsWith("RDR"));
    };
    reject([](auto& p) { p.address = "abc123"; });
    reject([](auto& p) { p.address.clear(); });
    reject([](auto& p) { p.beacon = "1200"; });
    reject([](auto& p) { p.adsb = true; });
    reject([](auto& p) { p.adsb.reset(); });
    reject([](auto& p) { p.plan.emplace(); });
    reject([](auto& p) { p.altitude = 1; });
    reject([](auto& p) { p.altitude.reset(); });
    reject([](auto& p) { p.pseudo = true; });
    reject([](auto& p) { p.frozen = true; });
    QCOMPARE(block().rows[2], "ZZ");
  }
  void edges() {
    QTemporaryDir d;
    const auto path = d.filePath("v1/3/380/-780.zst");
    install(path, tile(380, -780));
    Terrain dem(d.path(), 3, size);
    auto value = [&](QPointF p) {
      auto e = dem.lookup(p);
      return e ? e->mean : -99999;
    };
    QCOMPARE(value({-78, 38.09999}), -100);
    QCOMPARE(value({-77.999, 38.09999}), -99);
    QCOMPARE(value({-77.90001, 38}), 14299);
    QVERIFY(QFile::remove(path));
    QCOMPARE(value({-78, 38.09999}), -100);
    QVERIFY(!dem.lookup({-77.9, 38}));
    QVERIFY(!dem.lookup({-78, 38.09999}));  // One tile budget, now evicted.
    QVERIFY(!dem.lookup({-78, 38.1}));
    QVERIFY(!dem.lookup({-78.00001, 38}));
    QVERIFY(!dem.lookup({std::numeric_limits<double>::quiet_NaN(), 38}));
    QVERIFY(!dem.lookup({0, -1}));
    QVERIFY(!dem.lookup({180, 38}));
  }
  void rejectsInvalidData() {
    QTemporaryDir d;
    const auto path = d.filePath("v1/3/380/-780.zst");
    auto unavailable = [&] {
      return !Terrain(d.path()).lookup({-78, 38.09999});
    };
    QVERIFY(unavailable());
    install(path, tile(380, -781));
    QVERIFY(unavailable());
    auto raw = tile(380, -780);
    install(path, raw.left(30));
    QVERIFY(unavailable());
    raw[4] = 2;
    install(path, raw);
    QVERIFY(unavailable());
    raw[4] = 1;
    qToLittleEndian<qint16>(-32768, raw.data() + 18);
    install(path, raw);
    QVERIFY(unavailable());
    qToLittleEndian<qint16>(20, raw.data() + 18);
    install(path, raw);
    QVERIFY(unavailable());
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("invalid");
    file.close();
    QVERIFY(unavailable());
  }
};
QTEST_GUILESS_MAIN(TerrainTest)
#include "terrain.moc"
