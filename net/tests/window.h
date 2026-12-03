#pragma once
#include <zstd.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

namespace stars::net::test {
inline void part(const QTemporaryDir& dir, qint64 start, int id,
                 const QByteArray& lines, bool corrupt = false,
                 QString partition = "tais/v1/N90") {
  const auto date = QDateTime::fromSecsSinceEpoch(start, Qt::UTC);
  const auto base =
      dir.filePath(partition + "/" + date.toString("yyyy/MM/dd/HH"));
  QVERIFY(QDir().mkpath(base));
  QFile file(base + "/" + date.toString("HHmm") +
             QString("-00000000-0000-0000-0000-%1.jsonl.zst")
                 .arg(id, 12, 10, QChar('0')));
  QVERIFY(file.open(QIODevice::WriteOnly));
  QByteArray encoded(ZSTD_compressBound(lines.size()), Qt::Uninitialized);
  auto ctx = ZSTD_createCCtx();
  QVERIFY(ctx);
  ZSTD_CCtx_setParameter(ctx, ZSTD_c_contentSizeFlag,
                         0);  // Java ZstdOutputStream has no advertised size.
  const auto n = ZSTD_compress2(ctx, encoded.data(), encoded.size(),
                                lines.constData(), lines.size());
  ZSTD_freeCCtx(ctx);
  QVERIFY(!ZSTD_isError(n));
  encoded.resize(n - (corrupt ? 1 : 0));
  QCOMPARE(file.write(encoded), encoded.size());
}
}  // namespace stars::net::test
