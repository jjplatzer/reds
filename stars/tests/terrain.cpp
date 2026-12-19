#include "aviation/terrain.h"

#include <zstd.h>

#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>
#include <limits>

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
 private slots:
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
