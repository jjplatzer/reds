#include "cifp.h"

#include <QHash>

#include "../util/resources.h"

namespace stars::aviation {
namespace {
double degrees(QByteArrayView field, int digits) {
  const double value = field.sliced(1, digits).toInt() +
                       field.sliced(1 + digits, 2).toInt() / 60. +
                       field.last(4).toInt() / 360000.;
  return field[0] == 'S' || field[0] == 'W' ? -value : value;
}
QHash<QString, QPointF> load() {
  const auto bytes =
      util::readCompressedResource(":/resources/cfp/cifp.zst", 256 << 20);
  QHash<QString, QPointF> fixes, navaids;
  QByteArrayView file(bytes);
  while (!file.empty()) {
    const auto newline = file.indexOf('\n');
    const auto row = file.first(newline < 0 ? file.size() : newline);
    file = file.sliced(newline < 0 ? file.size() : newline + 1);
    if (row.size() < 132 || row[0] != 'S') continue;
    const auto id = [&](int offset, int length) {
      return QString::fromLatin1(row.sliced(offset, length).trimmed());
    };
    const auto point = [&](int offset) {
      return QPointF(degrees(row.sliced(offset + 9, 10), 3),
                     degrees(row.sliced(offset, 9), 2));
    };
    if ((row[4] == 'E' && row[5] == 'A') ||
        ((row[4] == 'H' || row[4] == 'P') && row[12] == 'C')) {
      if (row[32] == 'N' || row[32] == 'S') fixes.insert(id(13, 5), point(32));
      continue;
    }
    if (row[21] != '0' && row[21] != '1') continue;
    const auto name = id(13, 4);
    if (row[4] == 'D' && (row[5] == ' ' || row[5] == 'B') && name.size() >= 3) {
      const bool dme = row[55] == 'N' || row[55] == 'S';
      if (row[32] != ' ')
        navaids.insert(name, point(32));
      else if (dme)
        navaids.insert(name, point(55));
      const auto alias = id(51, 4);
      if (dme && !alias.isEmpty() && alias != name)
        navaids.insert(alias, point(55));
    } else if (row[4] == 'P' && row[12] == 'I' && row[32] != ' ' &&
               !name.isEmpty() && !navaids.contains(name))
      navaids.insert(name, point(32));
  }
  fixes.insert(navaids);
  return fixes;
}
}  // namespace
std::optional<QPointF> lookupWaypoint(const QString& id) {
  static const auto points = load();
  const auto it = points.constFind(id.trimmed().toUpper());
  return it == points.cend() ? std::nullopt : std::optional(*it);
}
}  // namespace stars::aviation
