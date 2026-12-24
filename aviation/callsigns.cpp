#include "callsigns.h"

#include <QHash>
#include <algorithm>
#include <stdexcept>

#include "../util/resources.h"

namespace stars::aviation {
namespace {
QString key(QString name) {
  if (name.count(' ') == 2) {
    auto words = name.split(' ');
    for (auto& word : words) {
      if (word == "ALFA") word = "ALPHA";
      if (word == "WHISKEY") word = "WHISKY";
      if (word == "JULIET") word = "JULIETT";
    }
    name = words.join(' ');
  }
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
    if (rows.takeFirst() != "identifier,telephony")
      throw std::runtime_error("Invalid callsign header");
    for (const auto& row : rows) {
      if (row.isEmpty()) continue;
      const auto length = row.indexOf(',');
      if ((length != 0 && (length < 3 || length > 5)) ||
          length + 1 == row.size())
        throw std::runtime_error("Invalid callsign row");
      const auto name = QString::fromLatin1(row.sliced(length + 1));
      auto& candidates = codes[key(name)];
      if (!length) continue;  // A known phrase with no assigned identifier.
      const auto code = QString::fromLatin1(row.constData(), length);
      names.insert(code, name);
      // Prefer longer identifiers for identical phrases, before folding
      // spacing. Keep every reverse mapping for recorded flight IDs.
      candidates.removeIf([&](const QString& other) {
        return names.value(other) == name && other.size() < code.size();
      });
      if (std::any_of(candidates.cbegin(), candidates.cend(),
                      [&](const QString& other) {
                        return names.value(other) == name &&
                               other.size() > code.size();
                      }))
        continue;
      candidates.append(code);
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
  for (qsizetype i = 0; matches.size() > 1 && i < matches.size(); ++i) {
    if (data.names.value(matches.at(i)) == name) {
      matches.move(i, 0);
      break;
    }
  }
  return matches;
}

bool knownTelephony(QStringView spoken) {
  return dictionary().codes.contains(
      key(spoken.toString().simplified().toUpper()));
}

QString airlineTelephony(QStringView designator) {
  return dictionary().names.value(designator.trimmed().toString().toUpper());
}
}  // namespace stars::aviation
