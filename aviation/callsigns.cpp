#include "callsigns.h"

#include <QHash>
#include <stdexcept>

#include "../util/resources.h"

namespace stars::aviation {
namespace {
QString key(QString name) {
  return name.remove(' ').remove('-').remove('.').remove('\'');
}

struct Dictionary {
  QHash<QString, QString> names;
  QHash<QString, QStringList> codes;

  Dictionary() {
    // The generator limits names to plain ASCII without CSV delimiters.
    auto rows = util::readCompressedResource(
                    ":/resources/meta/callsigns.csv.zst", 256 * 1024)
                    .split('\n');
    if (rows.takeFirst() != "icao,telephony")
      throw std::runtime_error("Invalid callsign header");
    for (const auto& row : rows) {
      if (row.isEmpty()) continue;
      if (row.size() < 5 || row.indexOf(',') != 3)
        throw std::runtime_error("Invalid callsign row");
      const auto code = QString::fromLatin1(row.constData(), 3);
      const auto name =
          QString::fromLatin1(row.constData() + 4, row.size() - 4);
      names.insert(code, name);
      codes[key(name)].append(code);
    }
  }
};

const Dictionary& dictionary() {
  static const Dictionary data;
  return data;
}
}  // namespace

QStringList airlineDesignators(QStringView spoken) {
  const auto name = spoken.toString().simplified().toUpper();
  const auto& data = dictionary();
  auto matches = data.codes.value(key(name));
  for (qsizetype i = 1; i < matches.size(); ++i) {
    if (data.names.value(matches.at(i)) == name) {
      matches.move(i, 0);
      break;
    }
  }
  return matches;
}

QString airlineTelephony(QStringView designator) {
  return dictionary().names.value(designator.trimmed().toString().toUpper());
}
}  // namespace stars::aviation
