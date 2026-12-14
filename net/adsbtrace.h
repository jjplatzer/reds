#pragma once
#include <QPointF>
#include <array>

#include "adsbindex.h"

namespace stars::net::adsb {
enum class Source : quint8 { Unknown, Adsb, Adsr, Tisb, Mlat, Other };
struct Kinematics {
  // Tenths of knots and degrees. Negative values denote absent slots.
  qint16 speed = -1, track = -1;
  qint8 nacP = -1, nacV = -1;
};
struct Observation {
  qint64 timeMs;
  QPointF position;
  quint32 flags;
  Source source;
  bool breakBefore;
  bool hasPosition;  // False for a retained discontinuity with invalid
                     // coordinates.
  bool ambiguous{};  // Also survives trimming duplicates at either slice
                     // boundary.
  std::optional<int> barometricFeet{};
  std::array<char, 9> identity{};  // Eight LDB cells and a terminator.
  Kinematics motion{};
};
struct Slice {
  QString key;
  QDate date;
  qint64 beginMs, endMs;
  std::vector<Observation>
      points;  // Includes the nearest bracket on either side.
  QString aircraftType;
};
Slice decodeTrace(const QByteArray& gzip, const QString& icao, QDate date,
                  const QString& key, qint64 beginMs, qint64 endMs);
}  // namespace stars::net::adsb
