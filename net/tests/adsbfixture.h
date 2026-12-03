#pragma once
#include <zlib.h>
#include <zstd.h>

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
namespace stars::net::adsb::test {
inline QDate today() { return QDateTime::currentDateTimeUtc().date(); }
inline qint64 midnight(QDate d = today()) {
  return d.startOfDay(QTimeZone::utc()).toMSecsSinceEpoch();
}
inline QByteArray pack(QByteArray bytes, bool gz = false) {
  QByteArray out(ZSTD_compressBound(bytes.size()) + 64, Qt::Uninitialized);
  if (!gz) {
    out.resize(ZSTD_compress(out.data(), out.size(), bytes.constData(),
                             bytes.size(), 1));
    return out;
  }
  z_stream z{};
  deflateInit2(&z, 1, Z_DEFLATED, 31, 8, Z_DEFAULT_STRATEGY);
  z.next_in = reinterpret_cast<Bytef*>(bytes.data());
  z.avail_in = bytes.size();
  z.next_out = reinterpret_cast<Bytef*>(out.data());
  z.avail_out = out.size();
  if (deflate(&z, Z_FINISH) != Z_STREAM_END) qFatal("fixture gzip");
  out.resize(z.total_out);
  deflateEnd(&z);
  return out;
}
inline QJsonObject indexObject(QList<qint64> sizes, QJsonArray entries,
                               QDate day = today()) {
  QString repo = "adsblol/globe_history_" + QString::number(day.year()),
          tag = day.toString("'v'yyyy.MM.dd'-planes-readsb-prod-1'");
  QJsonArray parts;
  qint64 start = 0;
  for (int i = 0; i < sizes.size(); ++i) {
    QString name = tag + ".tar";
    if (sizes.size() > 1) name += QString(".a") + QChar('a' + i);
    parts.append(QJsonObject{{"id", i + 1},
                             {"name", name},
                             {"size", sizes[i]},
                             {"start", start},
                             {"browser_download_url",
                              "https://github.com/" + repo +
                                  "/releases/download/" + tag + "/" + name}});
    start += sizes[i];
  }
  return {{"version", 1},
          {"trace_encoding", "gzip"},
          {"attribution", "ADSB.lol"},
          {"license", "ODbL"},
          {"entries", entries},
          {"source", QJsonObject{{"date", day.toString(Qt::ISODate)},
                                 {"repository", repo},
                                 {"tag", tag},
                                 {"release_id", 10},
                                 {"parts", parts}}}};
}
inline QJsonObject entry(QString icao, qint64 offset, qint64 size) {
  return {{"icao", icao}, {"offset", offset}, {"size", size}};
}
inline QByteArray encoded(QJsonObject obj, bool gzip = false) {
  return pack(QJsonDocument(obj).toJson(QJsonDocument::Compact), gzip);
}
}  // namespace stars::net::adsb::test
