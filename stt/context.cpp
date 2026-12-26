#include "context.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

#include "aviation/callsigns.h"
#include "aviation/procedures.h"

namespace stars::stt {
namespace {
QString normalized(QString text) {
  static const QRegularExpression join(
      "(?<=\\d)-(?=\\d)|(?<=\\d),(?=\\d{3}\\b)");
  static const QRegularExpression split(R"([^A-Z0-9.]+|\.(?!\d))");
  static const QStringList digits =
      QString("ZERO ONE TWO THREE FOUR FIVE SIX SEVEN EIGHT NINE").split(' ');
  const auto tokens =
      text.toUpper().remove(join).split(split, Qt::SkipEmptyParts);
  QStringList parts;
  QString number;
  for (const auto& token : tokens) {
    auto d = token == "NINER" ? 9 : digits.indexOf(token);
    if (d >= 0) {
      number += QString::number(d);
      continue;
    }
    if (!number.isEmpty()) {
      parts.append(number);
      number.clear();
    }
    parts.append(token);
  }
  if (!number.isEmpty()) parts.append(number);
  return parts.join(' ');
}

struct Match {
  QString flight;
  const Aircraft* plane{};
  bool inferred{};
};
Match identify(const QString& text, const QList<Aircraft>& aircraft) {
  static const QRegularExpression call(
      R"(^(?:THE )?((?:[A-Z]+ ){0,5})(\d{1,4})\b(?!\.\d))");
  const auto m = call.match(text);
  if (!m.hasMatch()) return {};
  const auto spoken = m.captured(1).trimmed(), number = m.captured(2);
  const auto codes = aviation::airlineDesignators(spoken);
  const bool inferred = codes.isEmpty();
  static const QRegularExpression command(
      R"(\b(TURN|HEADING|MAINTAIN|DESCEND|CLIMB|SPEED|REDUCE|SQUAWK|CONTACT|RUNWAY|FLIGHT|LEVEL|KNOTS|FEET|MILES|THOUSAND|POINT)\b)");
  static const QRegularExpression units(
      R"(^ *(KNOTS|FEET|MILES|THOUSAND|POINT|HUNDRED)\b)");
  if (inferred && (number.size() < 3 || aviation::knownTelephony(spoken) ||
                   command.match(spoken).hasMatch() ||
                   units.match(text.mid(m.capturedEnd())).hasMatch()))
    return {};
  QStringList candidates;
  for (const auto& code : codes) candidates.append(code + number);
  Match result;
  const auto suffix = [&](const QString& id) {
    if (!id.endsWith(number)) return false;
    const auto prefix = id.left(id.size() - number.size());
    return (prefix.size() == 3 || prefix.size() == 4) &&
           std::ranges::all_of(prefix, [](QChar c) { return c.isLetter(); });
  };
  for (const auto& plane : aircraft) {
    for (const auto& id : {plane.plan, plane.broadcast}) {
      if (inferred ? !suffix(id) : !candidates.contains(id)) continue;
      if (result.plane && (result.plane != &plane || result.flight != id))
        return {};
      result = {id, &plane, inferred};
    }
  }
  if (inferred &&
      (!result.plane || result.plane->broadcast != result.flight ||
       (!result.plane->plan.isEmpty() && result.plane->plan != result.flight)))
    return {};
  if (!result.plane && candidates.size() == 1)
    result.flight = candidates.first();
  return result;
}

QString sound(QString word) {
  static const QRegularExpression soft("G(?=[EI])"), doubleLetter(R"((.)\1+)");
  return word.replace('Y', 'I').replace("PH", "F").replace(soft, "J").replace(
      doubleLetter, "\\1");
}

QString fixHint(const QString& text, const Context& context,
                const Aircraft* plane) {
  static const QRegularExpression cue(
      R"(\b(?:DIRECT|CROSS|MILES FROM|KNOTS TO|AFTER) ([A-Z]{3,12})\b)");
  const auto spoken = cue.match(text).captured(1);
  if (spoken.isEmpty() || context.routes.isEmpty()) return {};
  static const QRegularExpression runway(
      R"(\bRUNWAY (\d{1,2}) ?(LEFT|RIGHT|CENTER|[LCR])?\b)");
  const auto m = runway.match(text);
  const auto rw = m.captured(1).rightJustified(2, '0') + m.captured(2).left(1);
  const auto key = sound(spoken);
  static const QRegularExpression vowels("[AEIOU]");
  const auto consonants = QString(key).remove(vowels);
  QMap<QString, double> scores;
  for (const auto& path : context.routes) {
    if (m.hasMatch() &&
        (path.kind == aviation::ProcedureBranch::Kind::Arrival ||
         !path.procedure.mid(1).startsWith(rw)))
      continue;
    for (const auto& leg : path.legs) {
      if (leg.missed) break;
      if (!leg.point || leg.fix.size() != 5 || scores.contains(leg.fix))
        continue;
      if (leg.fix == spoken) return {};
      const auto candidate = sound(leg.fix);
      double score = 1.;
      if (candidate != key) {
        if (consonants.size() < 3 ||
            QString(candidate).remove(vowels) != consonants)
          continue;
        score = .9;
      }
      if (plane) {
        auto offset = leg.offset(plane->position, std::max(0., plane->track));
        if (!offset) continue;
        score -=
            std::min(.25, std::hypot(offset->alongNm, offset->rightNm) / 200);
        if (plane->track >= 0 && offset->alongNm < -2) score -= .14;
      }
      scores.insert(leg.fix, score);
    }
  }
  if (scores.isEmpty()) return {};
  auto best = std::max_element(scores.cbegin(), scores.cend());
  if (best.value() < .65) return {};
  for (auto it = scores.cbegin(); it != scores.cend(); ++it)
    if (it != best && best.value() - it.value() <= .06) return {};
  return best.key();
}
}  // namespace

QString hint(QString text, const QString& airport,
             const QList<Aircraft>& aircraft) {
  Context context;
  context.airport = airport;
  context.aircraft = aircraft;
  loadLocalData(context, {});
  return hint(std::move(text), context);
}

QString hint(QString text, const Context& context) {
  const auto phrase = normalized(std::move(text));
  const auto match = identify(phrase, context.aircraft);
  QStringList hints;
  if (!match.flight.isEmpty()) hints.append(match.flight);
  const auto fix =
      fixHint(phrase, context, match.inferred ? nullptr : match.plane);
  if (!fix.isEmpty()) hints.append(fix);
  return hints.join(" · ");
}

void loadLocalData(Context& context, const QString& catalogue) {
  if (context.airport.isEmpty()) return;
  try {
    context.routes = aviation::procedures().at(context.airport);
  } catch (const std::exception& e) {
    qWarning() << "No transcription procedures:" << e.what();
  }
  QFile file(catalogue);
  if (catalogue.isEmpty() || !file.open(QIODevice::ReadOnly)) return;
  static const QRegularExpression channel(
      R"(^(?:11[89]|12[0-9]|13[0-6])\.\d{1,3}$)");
  while (!file.atEnd()) {
    const auto row = QJsonDocument::fromJson(file.readLine()).object();
    if (row["icao"].toString().toUpper() != context.airport) continue;
    for (const auto& item : row["frequencies"].toArray()) {
      auto value = item.toObject()["frequency"].toString().trimmed();
      if (!channel.match(value).hasMatch()) continue;
      while (value.endsWith('0') && value.size() > 5) value.chop(1);
      if (!context.frequencies.contains(value))
        context.frequencies.append(value);
    }
  }
}

QList<Phrase> phrases(const Context& context) {
  QList<Phrase> result;
  QSet<QString> seen;
  const auto add = [&](const QString& cue, const QString& value,
                       bool airline = false) {
    const auto key = cue + " " + value;
    if (!cue.isEmpty() && !seen.contains(key)) {
      seen.insert(key);
      result.append({cue, value, airline});
    }
  };
  static const QRegularExpression airline(R"(^([A-Z]{3,4})(\d{1,4})$)");
  for (const auto& plane : context.aircraft) {
    if (!plane.plan.isEmpty() && !plane.broadcast.isEmpty() &&
        plane.plan != plane.broadcast)
      continue;
    const auto m =
        airline.match(plane.plan.isEmpty() ? plane.broadcast : plane.plan);
    if (!m.hasMatch()) continue;
    auto name = aviation::airlineTelephony(m.captured(1)).toLower();
    if (name.isEmpty()) continue;
    name[0] = name[0].toUpper();
    add(name, m.captured(2), true);
  }
  static const QRegularExpression runway(
      R"(^[A-Z](0?[1-9]|[12]\d|3[0-6])([LCR]?)(?:-|$))");
  for (const auto& route : context.routes) {
    if (route.kind == aviation::ProcedureBranch::Kind::Approach) {
      const auto m = runway.match(route.procedure);
      if (m.hasMatch()) {
        const auto number = QString::number(m.captured(1).toInt());
        const auto side = m.captured(2);
        add("runway", number + side);
        if (!side.isEmpty())
          add("runway", number + (side == "L"   ? " left"
                                  : side == "R" ? " right"
                                                : " center"));
      }
    }
    for (const auto& leg : route.legs) {
      if (leg.missed) break;
      if (!leg.point || leg.fix.size() != 5) continue;
      for (const auto& cue : {"direct", "via", "cross"}) add(cue, leg.fix);
    }
  }
  for (const auto& freq : context.frequencies) {
    for (const auto& cue :
         {"tower", "approach", "departure", "contact", "monitor"})
      add(cue, freq);
  }
  return result;
}
}  // namespace stars::stt
