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
#include "aviation/navigation.h"
#include "aviation/procedures.h"
#include "interpretation.h"
#include "util/resources.h"

namespace stars::stt {
namespace {
QString spokenFlight(const QString& id) {
  static const QRegularExpression airline(R"(^([A-Z]{3,4})([0-9]{1,4})$)");
  const auto match = airline.match(id);
  if (!match.hasMatch()) return {};
  const auto code = match.captured(1);
  auto name = aviation::airlineTelephony(code);
  if (name.isEmpty() || !aviation::airlineDesignators(name).contains(code))
    return {};
  // FAA telephony is uppercase. Preserve familiar mixed-case spellings.
  if (name == "BIGSTRIPE")
    name = "BigStripe";
  else if (name == "JETBLUE")
    name = "JetBlue";
  else {
    name = name.toLower();
    for (qsizetype i = 0; i < name.size(); ++i)
      if (i == 0 || !name[i - 1].isLetter()) name[i] = name[i].toUpper();
  }

  return name + " " + match.captured(2);
}

bool consistent(const Aircraft& plane) {
  return plane.plan.isEmpty() || plane.broadcast.isEmpty() ||
         plane.plan == plane.broadcast;
}

// A four-digit readout can include a spurious interior digit. Require the
// remaining digits in order and a shared spoken operator fragment. Do not
// resolve a tie or override a complete flight number on another track.
Match insertedDigit(const Context& context, const QString& spoken,
                    const QString& number, qsizetype end) {
  Match result;
  if (number.size() != 4 || spoken.size() < 3 || spoken.contains(' '))
    return {};
  const auto first = number.left(1) + number.right(2);
  const auto second = number.left(2) + number.right(1);
  for (const auto& plane : context.aircraft) {
    for (const auto& id : {plane.broadcast, plane.plan}) {
      if (id.endsWith(number)) return {};
      if (!id.endsWith(first) && !id.endsWith(second)) continue;
      const auto name = spokenFlight(id);
      if (name.isEmpty() || name.section(' ', -1).size() != 3) continue;
      const auto operatorName = name.section(' ', 0, -2).toUpper();
      bool related = false;
      for (qsizetype i = 0; i + 3 <= spoken.size(); ++i)
        if (operatorName.contains(spoken.mid(i, 3))) related = true;
      if (!related) continue;
      if (!consistent(plane) || plane.broadcast.isEmpty() ||
          (result.plane && result.plane != &plane))
        return {};
      result.flight = id;
      result.plane = &plane;
      result.inferred = true;
      result.replacement = name;
      result.end = end;
    }
  }
  return result;
}
}  // namespace

Match identify(const QString& text, const Context& context) {
  const auto& aircraft = context.aircraft;
  static const QRegularExpression call(
      R"(^(?:THE )?((?:[A-Z]+ ){0,5})(\d{1,4})\b(?!\.\d))");
  auto m = call.match(text);
  // Check suffixes from longest to shortest. An unqualified number at
  // the end of a readback is never evidence of a flight identity.
  if (!m.hasMatch() || !aviation::knownTelephony(m.captured(1).trimmed())) {
    static const QRegularExpression tail(
        R"(\b((?:[A-Z]+ ){1,5})(\d{1,4})(?: HEAVY| SUPER)?$)");
    auto candidate = tail.match(text);
    while (candidate.hasMatch()) {
      // REACH is also military telephony. Preserve standalone REACH calls.
      const bool altitude =
          candidate.captured(1) == "REACH " &&
          text.left(candidate.capturedStart()).endsWith("TO ");
      if (!altitude &&
          aviation::knownTelephony(candidate.captured(1).trimmed())) {
        m = candidate;
        break;
      }
      candidate = tail.match(text, candidate.capturedStart() + 1);
    }
  }
  if (!m.hasMatch()) return {};
  const auto spoken = m.captured(1).trimmed(), number = m.captured(2);
  auto codes = aviation::airlineDesignators(spoken);
  const bool designator =
      spoken.size() == 3 && !aviation::airlineTelephony(spoken).isEmpty() &&
      std::ranges::any_of(aircraft, [&](const Aircraft& plane) {
        return plane.broadcast == spoken + number ||
               plane.plan == spoken + number;
      });
  if (designator) codes = {spoken};
  const bool inferred = codes.isEmpty();
  static const QRegularExpression command(
      R"(\b(UNINTELLIGIBLE|CRUISE|CROSS|EXCEED|TURN|HEADING|MAINTAIN|DESCEND|CLIMB|SPEED|REDUCE|SQUAWK|CONTACT|RUNWAY|FLIGHT|LEVEL|KNOTS|FEET|MILES|THOUSAND|POINT|ALTIMETER|FREQUENCY|MONITOR|CORRECTION|CENTER|TOWER)\b)");
  static const QRegularExpression units(
      R"(^ *(KNOTS|FEET|MILES|THOUSAND|POINT|HUNDRED)\b)");
  // A single letter may be a clipped operator. Show matching tracks
  // separately, including flights with a missing leading digit.
  if (!context.hasPosition() && spoken.size() == 1 && spoken != "N" &&
      number.size() == 3 && m.capturedStart(1) == 0 &&
      context.allowDisplayCorrections &&
      !units.match(text.mid(m.capturedEnd())).hasMatch()) {
    Match partial;
    for (const auto& plane : aircraft) {
      if (!consistent(plane)) continue;
      const auto id = plane.broadcast.isEmpty() ? plane.plan : plane.broadcast;
      if (!id.endsWith(number)) continue;
      const auto name = spokenFlight(id);
      if (!name.isEmpty()) partial.alternatives.append(name + " (" + id + ")");
    }
    partial.alternatives.removeDuplicates();
    partial.alternatives.sort();
    if (partial.alternatives.size() > 3) return {};
    return partial;
  }
  if (inferred &&
      ((spoken.size() == 1 && (!context.hasPosition() || spoken == "N")) ||
       number.size() < 3 || aviation::knownTelephony(spoken) ||
       command.match(spoken).hasMatch() ||
       units.match(text.mid(m.capturedEnd())).hasMatch()))
    return {};
  QStringList candidates;
  for (const auto& code : codes) candidates.append(code + number);
  Match result;
  result.begin = m.capturedStart(1);
  result.end = m.capturedEnd(2);
  const auto suffix = [&](const QString& id) {
    if (!id.endsWith(number)) return false;
    const auto prefix = id.left(id.size() - number.size());
    return (prefix.size() == 3 || prefix.size() == 4) &&
           std::ranges::all_of(prefix, [](QChar c) { return c.isLetter(); });
  };
  // Only infer a missing operator from an exact flight number. A decoded
  // operator that actually matches a track remains independent evidence.
  if (context.allowDisplayCorrections && context.hasPosition() &&
      result.begin == 0 && number.size() >= 3 &&
      !units.match(text.mid(result.end)).hasMatch()) {
    const Aircraft* local = nullptr;
    bool ambiguous = false, explicitMatch = false;
    for (const auto& plane : aircraft) {
      if (!suffix(plane.plan) && !suffix(plane.broadcast)) continue;
      if (candidates.contains(plane.plan) ||
          candidates.contains(plane.broadcast))
        explicitMatch = true;
      if (!context.onChannel(plane.owner) &&
          !context.onChannel(plane.handoffPeer))
        continue;
      if (local || !consistent(plane)) ambiguous = true;
      local = &plane;
    }
    if (!explicitMatch) {
      if (ambiguous || !local || !context.onChannel(local->owner)) {
        if (ambiguous)
          result.issue = "ambiguous_callsign";
        else if (std::ranges::any_of(aircraft, [&](const Aircraft& plane) {
                   return suffix(plane.plan) || suffix(plane.broadcast);
                 }))
          result.issue = "unconfirmed_position";
        return result;
      }
      const auto id = local->plan.isEmpty() ? local->broadcast : local->plan;
      const auto name = spokenFlight(id);
      if (name.isEmpty()) return {};
      result.flight = id;
      result.plane = local;
      result.replacement = name;
      result.inferred = true;
      return result;
    }
  }
  for (const auto& plane : aircraft) {
    for (const auto& id : {plane.plan, plane.broadcast}) {
      if (inferred ? !suffix(id) : !candidates.contains(id)) continue;
      if (result.plane && (result.plane != &plane || result.flight != id)) {
        result.flight.clear();
        result.plane = nullptr;
        result.issue = "ambiguous_callsign";
        return result;
      }
      result.flight = id;
      result.plane = &plane;
      result.inferred = inferred;
    }
  }
  if (result.plane && !result.plane->plan.isEmpty() &&
      !result.plane->broadcast.isEmpty() &&
      result.plane->plan != result.plane->broadcast) {
    result.issue = "identity_conflict";
    result.flight.clear();
    result.plane = nullptr;
    return result;
  }
  if (context.allowDisplayCorrections && result.begin == 0 &&
      !text.contains("UNINTELLIGIBLE")) {
    if (!result.plane) {
      const auto alternative =
          insertedDigit(context, spoken, number, result.end);
      if (alternative.plane) return alternative;
    } else if (designator) {
      result.replacement = spokenFlight(result.flight);
    } else if (inferred && spoken.isEmpty() &&
               result.plane->broadcast == result.flight) {
      // Only expand a bare number before a facility greeting.
      static const QRegularExpression greeting(
          R"(^(?: [A-Z]+){1,3} (?:APPROACH|DEPARTURE|TOWER|CENTER)\b)");
      if (greeting.match(text.mid(result.end)).hasMatch())
        result.replacement = spokenFlight(result.flight);
    }
  }
  if (inferred &&
      (!result.plane || result.plane->broadcast != result.flight ||
       (!result.plane->plan.isEmpty() && result.plane->plan != result.flight)))
    return {};
  if (!result.plane && candidates.size() == 1) {
    result.flight = candidates.first();
    // Only correct a leading operator when the decoded identity is absent.
    // Count competing suffixes even if their plan and broadcast disagree.
    if (context.allowDisplayCorrections && result.begin == 0 &&
        number.size() >= 2 && !text.contains("UNINTELLIGIBLE")) {
      const Aircraft* match = nullptr;
      for (const auto& plane : aircraft) {
        if (!plane.broadcast.endsWith(number) && !plane.plan.endsWith(number))
          continue;
        if (match || (!plane.plan.isEmpty() && plane.plan != plane.broadcast))
          return result;
        match = &plane;
      }
      if (!match) return result;
      // Require a complete flight number or one collapsed leading repeat.
      const auto expanded = number.left(1) + number;
      const auto digits =
          suffix(match->broadcast) && number.size() >= 3 ? number : expanded;
      if (digits.size() <= 4 && match->broadcast.endsWith(digits)) {
        result.replacement = spokenFlight(match->broadcast);
        if (result.replacement.isEmpty()) return result;
        result.flight = match->broadcast;
        result.plane = match;
        result.inferred = true;
      }
    }
  }
  return result;
}

namespace {
QString sound(QString word) {
  static const QRegularExpression soft("G(?=[EI])"), doubleLetter(R"((.)\1+)");
  return word.replace('Y', 'I').replace("PH", "F").replace(soft, "J").replace(
      doubleLetter, "\\1");
}

}  // namespace
FixMatch fixHint(const QString& spoken, const QString& text,
                 const Context& context, const Aircraft* plane) {
  if (spoken.isEmpty()) return {};
  static const QRegularExpression runway(
      R"(\bRUNWAY (\d{1,2}) ?(LEFT|RIGHT|CENTER|[LCR])?\b)");
  const auto m = runway.match(text);
  const auto rw = m.captured(1).rightJustified(2, '0') + m.captured(2).left(1);
  auto alias = [](QString name) {
    if (name.startsWith("GUE")) name.replace(0, 3, "GWE");
    if (name.endsWith("IE")) name.chop(1);
    return sound(name);
  };
  const auto spokenKey = alias(spoken);
  const auto key = sound(spoken);
  static const QRegularExpression vowels("[AEIOU]");
  const auto consonants = QString(key).remove(vowels);
  // Some five-letter identifiers omit interior vowels from a longer
  // spoken name. Require four consonants and preserve every remaining
  // letter in order, including the written vowel (Cameron -> CAMRN).
  const auto contracted = [&](const QString& fix) {
    if (fix.size() != 5 || spoken.size() <= 5 || spoken.size() > 8 ||
        consonants.size() < 4 || fix.front() != spoken.front() ||
        fix.back() != spoken.back())
      return false;
    qsizetype i = 0;
    for (const auto letter : spoken) {
      if (i < fix.size() && letter == fix[i])
        ++i;
      else if (!QStringLiteral("AEIOU").contains(letter))
        return false;
    }
    return i == fix.size();
  };
  QMap<QString, double> scores;
  // A receiver can cover arrivals for several airports. Only allow close
  // spellings of coordination fixes published for this facility.
  if (!m.hasMatch()) {
    for (const auto& fix : context.coordinationFixes) {
      if (fix == spoken) return {};
      if (alias(fix) == spokenKey || contracted(fix)) scores.insert(fix, 1.);
    }
  }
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
      if (alias(leg.fix) != spokenKey) {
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
  // Geometry may rank hints, but cannot resolve a spelling ambiguity.
  return {best.key(), scores.size() == 1 && (alias(best.key()) == spokenKey ||
                                             contracted(best.key()))};
}

QString hint(QString text, const QString& airport,
             const QList<Aircraft>& aircraft) {
  Context context;
  context.airport = airport;
  context.aircraft = aircraft;
  loadLocalData(context, {});
  return hint(std::move(text), context);
}

QString hint(QString text, const Context& context) {
  QStringList hints;
  const auto parsed = interpret(text, context);
  for (const auto& field : parsed.fields) {
    if (field.superseded) continue;
    if (field.flags.contains("no_radar_match")) continue;
    if (field.kind == Kind::Callsign || field.flags.contains("inferred_fix"))
      hints.append(field.value);
  }
  return hints.join(" · ");
}

void loadLocalData(Context& context, const QString& catalogue) {
  context.coordinationFixes.clear();
  context.radioNames.clear();
  context.channelsKhz.clear();
  context.positionNames.clear();
  context.feedTcps.clear();
  const auto path = ":/resources/config/" + context.facility + ".json.zst";
  if (QFile::exists(path)) {
    try {
      const auto data =
          QJsonDocument::fromJson(util::readCompressedResource(path));
      QMap<QString, QString> codes;
      for (const auto& entry :
           data["starsConfiguration"].toObject()["tcps"].toArray()) {
        const auto tcp = entry.toObject();
        codes.insert(tcp["id"].toString(),
                     QString::number(tcp["subset"].toInt()) +
                         tcp["sectorId"].toString());
      }
      for (const auto& entry : data["positions"].toArray()) {
        const auto row = entry.toObject();
        const auto position = row["position"].toObject();
        const auto name = position["radioName"].toString().simplified();
        const auto tcp = codes.value(
            position["starsConfiguration"].toObject()["tcpId"].toString());
        const int khz = position["frequency"].toInt() / 1000;
        if (!tcp.isEmpty() && khz >= 118000 && khz <= 136975) {
          if (!context.channelsKhz[tcp].contains(khz))
            context.channelsKhz[tcp].append(khz);
          if (!name.isEmpty())
            context.positionNames[tcp].append(name.toUpper());
        }
        if (row["facility"].toString() != context.facility) continue;
        if (!name.isEmpty() &&
            !context.radioNames.contains(name, Qt::CaseInsensitive))
          context.radioNames.append(name);
      }
      const auto routes = data["starsConfiguration"]
                              .toObject()["routeBasedCoordinations"]
                              .toArray();
      for (const auto& route : routes) {
        for (const auto& entry :
             route.toObject()["coordinationFixes"].toArray()) {
          const auto fix = entry.toObject()["coordinationFixRef"].toString();
          if (fix.size() == 5 &&
              aviation::navigation().lookup(fix.toLatin1()) &&
              !context.coordinationFixes.contains(fix))
            context.coordinationFixes.append(fix);
        }
      }
    } catch (const std::exception& e) {
      qWarning() << "No transcription coordination fixes:" << e.what();
    }
  }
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
      if (!context.mount.isEmpty() &&
          row["mount_id"].toString() == context.mount) {
        const int khz = qRound(value.toDouble() * 1000);
        for (auto it = context.channelsKhz.cbegin();
             it != context.channelsKhz.cend(); ++it)
          if (it.value().contains(khz) && !context.feedTcps.contains(it.key()))
            context.feedTcps.append(it.key());
      }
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
