#include "interpretation.h"

#include <QMap>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

#include "stars/config.h"

namespace stars::stt {
namespace {
// Check only a facility identifying itself in a greeting. A transfer can
// legitimately mention a controller outside the receiving facility.
QString greetingNotice(const QString& text, const Context& context) {
  if (context.radioNames.isEmpty()) return {};
  static const QRegularExpression greeting(
      R"(^(?:(?:[A-Z]+ ){0,4}\d{1,5} ?[A-Z]{0,2} )?((?:[A-Z]+ ){1,3}(APPROACH|DEPARTURE)) GOOD (?:MORNING|AFTERNOON|EVENING)\b)");
  const auto match = greeting.match(text);
  if (!match.hasMatch()) return {};
  static const QRegularExpression other(
      R"(\b(?:CONTACT|MONITOR|SWITCH|TRY|VISUAL|ILS|RNAV|CLEARED|FOR|UNINTELLIGIBLE)\b)");
  if (other.match(match.captured()).hasMatch()) return {};
  QStringList names;
  for (const auto& name : context.radioNames) {
    if (!name.endsWith(" " + match.captured(2), Qt::CaseInsensitive)) continue;
    if (name.compare(match.captured(1), Qt::CaseInsensitive) == 0) return {};
    names.append(name);
  }
  if (names.isEmpty()) return {};
  return "check facility · " + context.facility + " uses " + names.join(" / ");
}

QString numberPart(const QString& word) {
  static const QStringList names =
      QString(
          "ZERO ONE TWO THREE FOUR FIVE SIX SEVEN EIGHT NINE TEN ELEVEN TWELVE "
          "THIRTEEN FOURTEEN FIFTEEN SIXTEEN SEVENTEEN EIGHTEEN NINETEEN")
          .split(' ');
  static const QStringList tens =
      QString("TWENTY THIRTY FORTY FIFTY SIXTY SEVENTY EIGHTY NINETY")
          .split(' ');
  const auto i = names.indexOf(word);
  if (i >= 0) return QString::number(i);
  const auto j = tens.indexOf(word);
  if (j >= 0) return QString::number((j + 2) * 10);
  if (word == "NINER") return "9";
  if (word == "TREE") return "3";
  if (word == "FIFE") return "5";
  return {};
}

bool sameType(Kind a, Kind b) {
  return a == b || ((a == Kind::Level || a == Kind::Altitude) &&
                    (b == Kind::Level || b == Kind::Altitude));
}

void validate(Field& field, const Context& context) {
  const auto& value = field.value;
  const int n = value.toInt();
  bool plausible = true;
  switch (field.kind) {
    case Kind::Turn:
      plausible = n > 0 && n <= 360;
      break;
    case Kind::SpeedChange:
      plausible = n > 0 && n <= 350;
      break;
    case Kind::Heading:
      plausible = value.size() == 3 && n >= 1 && n <= 360;
      break;
    case Kind::Speed:
      plausible = n >= 110 && n <= 350;
      break;
    case Kind::Altitude:
      plausible = n > 0 && n < 18000;
      break;
    case Kind::Level:
      plausible = n >= 180 && n <= 600;
      break;
    case Kind::Squawk:
      plausible =
          value.size() == 4 && !value.contains('8') && !value.contains('9');
      break;
    case Kind::Altimeter:
      plausible = value.toDouble() >= 28 && value.toDouble() <= 31;
      break;
    case Kind::Frequency: {
      // Only expand a shortened channel if the local catalogue contains
      // exactly one matching 25 kHz channel. Never round a different reading.
      if (value.size() == 6 && (value.endsWith('2') || value.endsWith('7')) &&
          context.frequencies.contains(value + "5") &&
          !context.frequencies.contains(value)) {
        field.value += "5";
        field.flags.append("expanded_channel");
      }
      const int khz = qRound(value.toDouble() * 1000);
      plausible = khz >= 118000 && khz <= 136975 && khz % 25 == 0;
      if (std::ranges::any_of(context.frequencies, [&](const QString& channel) {
            return qRound(channel.toDouble() * 1000) == khz;
          }))
        field.evidence.append("catalogue");
      break;
    }
    case Kind::Runway: {
      const int runway = value.left(2).toInt();
      plausible = runway >= 1 && runway <= 36;
      if (std::ranges::any_of(context.routes, [&](const auto& route) {
            return route.kind == aviation::ProcedureBranch::Kind::Approach &&
                   route.procedure.mid(1).startsWith(value);
          }))
        field.evidence.append("CIFP");
      break;
    }
    default:
      break;
  }
  if (!plausible) field.flags.append("check_value");
}
}  // namespace

QList<Word> normalize(const QString& raw) {
  static const QRegularExpression token(
      R"(\d{1,2},\d{3}\b|\d+(?:\.\d+)?|[A-Za-z]+)");
  QList<Word> words;
  auto it = token.globalMatch(raw);
  while (it.hasNext()) {
    const auto m = it.next();
    words.append({m.captured().toUpper().remove(','), m.capturedStart(),
                  m.capturedEnd()});
  }
  QList<Word> out;
  const auto at = [&](qsizetype i) {
    return i < words.size() ? words[i].text : QString{};
  };
  for (qsizetype i = 0; i < words.size();) {
    Word w = words[i++];
    const auto next = [&]() { w.end = words[i++].end; };
    if (w.text == "ALTIMETER" && at(i) == "S" && words[i].begin == w.end + 1 &&
        raw[w.end] == '\'')
      next();
    // Closed PCG spellings only. Retain the full original UTF-16 span.
    const auto triple = w.text + at(i) + at(i + 1);
    if (w.text.size() == 1 && at(i).size() == 1 && at(i + 1).size() == 1 &&
        (triple == "ILS" || triple == "VOR" || triple == "GPS" ||
         triple == "DME" || triple == "LDA" || triple == "LOC")) {
      w.text = triple;
      next();
      next();
    } else if ((w.text == "R" && at(i) == "NAV") ||
               (w.text == "AREA" && at(i) == "NAVIGATION")) {
      w.text = "RNAV";
      next();
    } else if (w.text == "INSTRUMENT" && at(i) == "LANDING" &&
               at(i + 1) == "SYSTEM") {
      w.text = "ILS";
      next();
      next();
    } else if (w.text == "GLIDE" && at(i) == "SLOPE") {
      w.text = "GLIDESLOPE";
      next();
    } else if (w.text == "LOCALIZER" &&
               (at(i) == "APPROACH" || at(i) == "RUNWAY")) {
      w.text = "LOC";
    }
    const auto previous = out.isEmpty() ? QString{} : out.last().text;
    const bool numericCue = previous == "HEADING" || previous == "RUNWAY" ||
                            previous == "SQUAWK" || previous == "LEVEL" ||
                            previous == "ALTIMETER";
    if (numericCue && w.text == "TO" && !numberPart(at(i)).isEmpty())
      w.text = "TWO";
    if (numericCue && w.text == "FOR" && !numberPart(at(i)).isEmpty())
      w.text = "FOUR";
    if (!numberPart(w.text).isEmpty()) {
      // A comma can separate an aircraft number from a following readback.
      auto adjacent = [&]() {
        return i < words.size() &&
               !raw.mid(w.end, words[i].begin - w.end).contains(',');
      };
      auto chunk = [&](const QString& name) {
        auto part = numberPart(name);
        if (part.size() == 2 && part.endsWith('0') && part != "10" &&
            adjacent() && numberPart(at(i)).size() == 1) {
          part[1] = numberPart(at(i)).front();
          next();
        }
        return part;
      };
      w.text = chunk(w.text);
      while (adjacent() && !numberPart(at(i)).isEmpty()) {
        const auto name = at(i);
        next();
        w.text += chunk(name);
      }
    }
    if (w.text.front().isDigit()) {
      while (!at(i).isEmpty() && at(i).front().isDigit() &&
             words[i].begin == w.end + 1 && raw[w.end] == '-') {
        w.text += at(i);
        next();
      }
      if (previous == "ALTIMETER" && w.text.size() == 1 &&
          (at(i) == "TRIPLE" || at(i) == "TRIPPLE") &&
          numberPart(at(i + 1)).size() == 1) {
        w.text += numberPart(at(i + 1)).repeated(3);
        next();
        next();
      }
      if (w.text.size() <= 2 && at(i) == "THOUSAND") {
        int feet = w.text.toInt() * 1000;
        next();
        const auto hundreds = numberPart(at(i));
        if (hundreds.size() == 1 && at(i + 1) == "HUNDRED") {
          feet += hundreds.toInt() * 100;
          next();
          next();
        }
        w.text = QString::number(feet);
      } else if (w.text.size() <= 2 && at(i) == "HUNDRED") {
        w.text += "00";
        next();
      }
      if ((at(i) == "POINT" || at(i) == "DECIMAL") && !w.text.contains('.')) {
        QString fraction;
        auto j = i + 1;
        while (!numberPart(at(j)).isEmpty()) fraction += numberPart(at(j++));
        if (fraction.isEmpty() && !at(j).isEmpty() && at(j).front().isDigit())
          fraction = at(j++);
        if (!fraction.isEmpty()) {
          w.text += "." + fraction;
          while (i < j) next();
        }
      }
    }
    // Only fold phonetic letters inside an explicit US registration.
    if ((w.text == "N" || w.text == "NOVEMBER") && !at(i).isEmpty() &&
        (at(i).front().isDigit() || !numberPart(at(i)).isEmpty())) {
      static const QStringList alphabet =
          QString(
              "ALPHA BRAVO CHARLIE DELTA ECHO FOXTROT GOLF HOTEL INDIA JULIETT "
              "KILO LIMA MIKE NOVEMBER OSCAR PAPA QUEBEC ROMEO SIERRA TANGO "
              "UNIFORM VICTOR WHISKEY XRAY YANKEE ZULU")
              .split(' ');
      auto j = i;
      QString tail;
      if (at(j).front().isDigit())
        tail = at(j++);
      else
        while (numberPart(at(j)).size() == 1) tail += numberPart(at(j++));
      for (int k = 0; k < 2; ++k) {
        auto letter = at(j);
        if (letter == "ALFA") letter = "ALPHA";
        if (letter == "JULIET") letter = "JULIETT";
        if (alphabet.contains(letter))
          tail += letter.front();
        else if (k == 0 && !letter.isEmpty() && letter.size() <= 2 &&
                 letter.front().isLetter() &&
                 words[j].begin == words[j - 1].end)
          tail += letter;
        else
          break;
        ++j;
      }
      static const QRegularExpression registration(
          R"(^[1-9]\d{0,4}[A-HJ-NP-Z]{0,2}$)");
      if (tail.size() <= 5 && registration.match(tail).hasMatch()) {
        w.text = "N" + tail;
        while (i < j) next();
      }
    }
    out.append(w);
  }
  // Keep the original offsets for confidence masking and display. Only
  // normalize a command followed by an altitude, never a noun like
  // "rate of descent" or a standalone "descend to".
  static const QRegularExpression boundary(R"([,.;])");
  for (qsizetype i = 0; i + 3 < out.size(); ++i) {
    auto& verb = out[i];
    auto& link = out[i + 1];
    if ((verb.text != "DESCENT" && verb.text != "DESCEND") ||
        (link.text != "TO" && link.text != "AND") ||
        out[i + 2].text != "MAINTAIN")
      continue;
    const auto& target = out[i + 3].text;
    if (!target.front().isDigit() && target != "FL" && target != "FLIGHT")
      continue;
    if (i > 0) {
      const auto& prior = out[i - 1];
      if (!prior.text.back().isDigit() && prior.text != "HEAVY" &&
          prior.text != "AND" && prior.text != "NOW" &&
          !boundary.match(raw.mid(prior.end, verb.begin - prior.end))
               .hasMatch())
        continue;
    }
    verb.text = "DESCEND";
    link.text = "AND";
  }
  return out;
}

QString caption(const QString& raw, const Interpretation& parsed,
                const QList<Token>& tokens, std::optional<float> threshold) {
  const QString marker = "[unintelligible]";
  if (parsed.words.isEmpty() || parsed.flags.contains("possible_silence"))
    return marker;

  // Byte offsets survive UTF-8 token splits. Do not mask an arbitrary
  // substring if the decoder's token stream doesn't reconstruct the text.
  QByteArray bytes;
  for (const auto& token : tokens) bytes += token.bytes;
  if (tokens.isEmpty() || bytes != raw.toUtf8()) return marker;

  QString result;
  qsizetype cursor = 0;
  bool masked = false;
  for (qsizetype i = 0; i < parsed.words.size();) {
    auto word = parsed.words[i++];
    // Keep contractions, runway suffixes and split decimal groups intact.
    while (i < parsed.words.size()) {
      const auto& next = parsed.words[i];
      const auto gap = raw.mid(word.end, next.begin - word.end);
      if (!gap.isEmpty() && gap != "'" && gap != "-" &&
          !(gap == "." && word.text.back().isDigit() &&
            next.text.front().isDigit()))
        break;
      word.text += next.text;
      word.end = next.end;
      ++i;
    }
    // Preserve a whole spoken number or frequency as one unit.
    const bool value =
        std::ranges::any_of(word.text, [](QChar c) { return c.isDigit(); }) ||
        std::ranges::any_of(parsed.fields, [&](const Field& field) {
          return (field.kind == Kind::Callsign || field.kind == Kind::Fix ||
                  field.kind == Kind::Runway) &&
                 field.begin <= word.begin && word.end <= field.end;
        });
    const auto first = raw.left(word.begin).toUtf8().size();
    const auto end = raw.left(word.end).toUtf8().size();
    // The ranker was fitted with separate confidence gates by field.
    // Explicit thresholds retain the uniform diagnostic sweep.
    float minimum = value ? .5f : .15f;
    if (threshold) {
      minimum = value ? std::min(1.0f, *threshold * 2) : *threshold;
    } else if (value) {
      for (const auto& f : parsed.fields) {
        if (f.begin > word.begin || f.end < word.end) continue;
        if (f.kind == Kind::Callsign || f.kind == Kind::Fix ||
            f.kind == Kind::Runway)
          minimum = .4f;
        if (f.kind == Kind::Frequency || f.kind == Kind::Squawk) minimum = .6f;
      }
    }
    qsizetype offset = 0;
    bool weak = false;
    for (const auto& token : tokens) {
      const auto begin = offset;
      offset += token.bytes.size();
      if (begin >= end) break;
      if (offset > first && !(token.probability >= minimum)) {
        weak = true;
        break;
      }
    }
    if (!weak || !masked) {
      result += raw.mid(cursor, word.begin - cursor);
      result += weak ? marker : raw.mid(word.begin, word.end - word.begin);
    }
    cursor = word.end;
    masked = weak;
  }
  result += raw.mid(cursor);
  return result.simplified();
}

QString Interpretation::normalized() const {
  QStringList parts;
  for (const auto& word : words) parts.append(word.text);
  return parts.join(' ');
}

QString kindName(Kind kind) {
  switch (kind) {
    case Kind::Callsign:
      return "callsign";
    case Kind::Turn:
      return "turn";
    case Kind::SpeedChange:
      return "speed_change";
    case Kind::Heading:
      return "heading";
    case Kind::Altitude:
      return "altitude";
    case Kind::Level:
      return "level";
    case Kind::Speed:
      return "speed";
    case Kind::Frequency:
      return "frequency";
    case Kind::Runway:
      return "runway";
    case Kind::Approach:
      return "approach";
    case Kind::Fix:
      return "fix";
    case Kind::Squawk:
      return "squawk";
    case Kind::Altimeter:
      return "altimeter";
  }
  return {};
}

QString Interpretation::displayText(const QString& raw,
                                    const QString& gated) const {
  QString display = gated;
  // Apply edits backwards so earlier offsets stay valid. A mask before the
  // span makes its position uncertain, so leave that part alone.
  for (auto it = fields.crbegin(); it != fields.crend(); ++it) {
    if (it->superseded || it->flags.contains("weak_audio")) continue;
    if ((it->kind == Kind::Altitude || it->kind == Kind::Level) &&
        it->action == "DESCEND AND MAINTAIN" &&
        it->evidence.contains("normalized phrase")) {
      const auto prefix = raw.left(it->end).simplified();
      if (gated != raw && !gated.startsWith(prefix)) continue;
      const auto start =
          gated == raw
              ? it->begin
              : prefix.size() -
                    raw.mid(it->begin, it->end - it->begin).simplified().size();
      static const QRegularExpression cue(
          R"(descen[dt]\s+(?:to|and)\s+maintain\b)",
          QRegularExpression::CaseInsensitiveOption);
      const auto match =
          cue.match(display, start, QRegularExpression::NormalMatch,
                    QRegularExpression::AnchorAtOffsetMatchOption);
      if (match.hasMatch()) {
        auto phrase = QStringLiteral("descend and maintain");
        if (display[start].isUpper()) phrase[0] = 'D';
        display.replace(start, match.capturedLength(), phrase);
      }
    }
    const bool call =
        it->kind == Kind::Callsign && !replacementCallsign.isEmpty();
    if (!call && it->fixBegin < 0) continue;
    auto first = call ? it->begin : it->fixBegin;
    auto end = call ? it->end : it->fixEnd;
    if (gated != raw) {
      const auto prefix = raw.left(end).simplified();
      if (!gated.startsWith(prefix)) continue;
      const auto length = raw.mid(first, end - first).simplified().size();
      end = prefix.size();
      first = end - length;
    }
    display.replace(first, end - first, call ? replacementCallsign : it->value);
  }
  return display;
}

ApproachCaption approachCaption(const QString& text, const Context& context,
                                const QString& alternative) {
  ApproachCaption result{text, {}};
  if (!context.allowDisplayCorrections || context.airport.isEmpty() ||
      context.routes.isEmpty())
    return result;

  static const QRegularExpression clearance(
      R"(\bcleared (?:for )?(?:the )?([A-Za-z]+),? (?:approach )?(?:runway )?(0?[1-9]|[12]\d|3[0-6])(?: ?(left|right|center|[LRC]))?\b(?!\.\d))",
      QRegularExpression::CaseInsensitiveOption);
  auto matches = clearance.globalMatch(text);
  if (!matches.hasNext()) return result;
  const auto match = matches.next();
  if (matches.hasNext()) return result;
  const auto before = text.left(match.capturedStart()).toUpper();
  if (before.endsWith("NOT ") || before.endsWith("NEVER ")) return result;
  const auto heard = match.captured(1).toUpper();
  static const QMap<QString, QString> codes{
      {"ILS", "I"}, {"RNAV", "R"}, {"LOC", "L"}, {"LOCALIZER", "L"},
      {"VOR", "V"}, {"GPS", "G"},  {"LDA", "X"}, {"VISUAL", ""}};
  const bool disputed = !codes.contains(heard);
  const auto code = codes.value(disputed ? alternative : heard);
  if (code.isEmpty()) return result;
  if (disputed) {
    // Only reconsider the same bare clearance cue the decoder branched at.
    static const QRegularExpression established(R"(\bESTABLISHED[, ]+$)");
    if (match.capturedStart(1) - match.capturedStart() !=
            QStringLiteral("cleared ").size() ||
        !established.match(before).hasMatch() ||
        text.count("cleared", Qt::CaseInsensitive) != 1)
      return result;
    static const QRegularExpression separator("[^A-Z]+");
    if (airportNameAndCity(context.airport)
            .toUpper()
            .split(separator)
            .contains(heard))
      return result;
    for (const auto& name : context.radioNames)
      if (name.toUpper().split(separator).contains(heard)) return result;
  }
  const auto procedure = code + match.captured(2).rightJustified(2, '0') +
                         match.captured(3).left(1).toUpper();
  bool published = false;
  QStringList fixes;
  for (const auto& route : context.routes) {
    if (route.kind != aviation::ProcedureBranch::Kind::Approach ||
        route.airport != context.airport || route.procedure != procedure)
      continue;
    published = true;
    for (const auto& leg : route.legs)
      if (!leg.missed && leg.role() == aviation::ProcedureLeg::Role::Final &&
          !leg.fix.isEmpty() && !fixes.contains(leg.fix))
        fixes.append(leg.fix);
  }
  if (!published) return result;
  if (disputed)
    result.text.replace(match.capturedStart(1), match.capturedLength(1),
                        alternative);

  // A vector to final often includes distance from the FAF. A chart
  // identifies the fix, but cannot establish what the controller said.
  static const QRegularExpression vector(
      R"((?:\b\d{1,2}|\[UNINTELLIGIBLE\]) (?:MILES? )?(?:INBOUND|OUTBOUND|FROM (?:\[UNINTELLIGIBLE\]|[A-Z]+))[, ]+[^.!?]{0,40}\bHEADING \d{1,3}\b[^.!?]{0,50}\bESTABLISHED[, ]+$)");
  if (fixes.size() == 1 && vector.match(before).hasMatch())
    result.finalFix = fixes.front();
  return result;
}

QString headingCheck(const QString& caption, bool explicitHeading) {
  // A decimal-shaped misrecognition is never a heading by itself. Require
  // a separate pass with an explicit heading and the same altitude.
  static const QRegularExpression suspect(
      R"(\b(?:(?:FLIGHT LEVEL|FL)(?: IS)? |IS (?=0\.))(\d\.?\d{2}) MAINTAIN (\d{4,5})\b)");
  static const QRegularExpression heading(
      R"(\bHEADING (?:IS )?(\d{3}) MAINTAIN (\d{4,5})\b)");
  QStringList words;
  for (const auto& word : normalize(caption)) words.append(word.text);
  const auto match =
      (explicitHeading ? heading : suspect).match(words.join(' '));
  if (!match.hasMatch()) return {};
  auto digits = match.captured(1).remove('.');
  if (digits.toInt() < 1 || digits.toInt() >= 180 ||
      match.captured(2).toInt() < 1 || match.captured(2).toInt() >= 18000)
    return {};
  return digits + " " + match.captured(2);
}

QString altitudeReading(const Interpretation& parsed, bool flagged) {
  QString reading;
  for (const auto& field : parsed.fields) {
    if (field.kind == Kind::Level) return {};
    if (field.kind != Kind::Altitude) continue;
    const auto direction = field.action.section(' ', 0, 0);
    if (!reading.isEmpty() || field.superseded ||
        (direction != "DESCEND" && direction != "CLIMB") ||
        field.flags.contains("check_value") != flagged)
      return {};
    reading = direction.toLower() + " " + field.value + " ft";
  }
  return reading;
}

QString Interpretation::summary() const {
  QStringList parts;
  if (!facilityNotice.isEmpty()) parts.append(facilityNotice);
  if (!callsignAlternatives.isEmpty())
    parts.append("radar candidates: " + callsignAlternatives.join(" / ") +
                 " ?");
  for (const auto& f : fields) {
    if (f.superseded) continue;
    if (f.flags.contains("no_radar_match")) continue;
    if (f.flags.contains("low_us_flight_level")) {
      parts.append("check audio (flight level below FL180)");
      continue;
    }
    auto part = f.value;
    if (f.kind == Kind::Callsign && !replacementCallsign.isEmpty())
      part.prepend("radar ");
    if (f.kind == Kind::Level)
      part.prepend("FL");
    else if (f.kind != Kind::Callsign && f.kind != Kind::Approach)
      part.prepend(
          (f.action.isEmpty() ? kindName(f.kind) : f.action.toLower()) + " ");
    if (!f.unit.isEmpty()) part += " " + f.unit;
    if (!f.flags.isEmpty()) part += " ?";
    parts.append(part);
  }

  return parts.join(" · ");
}

Interpretation interpret(const QString& raw, const Context& context,
                         const QList<Token>& tokens, float no_speech) {
  Interpretation result;
  result.words = normalize(raw);
  const auto text = result.normalized();
  if (text.isEmpty()) result.flags.append("no_words");
  result.facilityNotice = greetingNotice(text, context);
  if (!result.facilityNotice.isEmpty())
    result.flags.append("facility_mismatch");
  // Silence and token log probability are review cues, not correctness scores.
  if (no_speech > 0.6f) result.flags.append("possible_silence");
  QList<qsizetype> starts;
  qsizetype pos = 0;
  for (const auto& word : result.words) {
    starts.append(pos);
    pos += word.text.size() + 1;
  }
  const auto add = [&](Kind kind, QString action, QString value, QString unit,
                       qsizetype start, qsizetype end) -> Field& {
    const auto first =
        std::lower_bound(starts.begin(), starts.end(), start) - starts.begin();
    const auto last = std::lower_bound(starts.begin(), starts.end(), end) -
                      starts.begin() - 1;
    Field field{kind,
                action,
                value,
                unit,
                result.words[first].begin,
                result.words[last].end,
                false,
                {},
                {}};
    validate(field, context);
    result.fields.append(field);
    return result.fields.last();
  };
  auto call = identify(text, context);
  result.replacementCallsign = call.replacement;
  result.callsignAlternatives = call.alternatives;
  static const QRegularExpression registration(
      R"(^(N[1-9]\d{0,4}[A-Z]{0,2})\b|\b(N[1-9]\d{0,4}[A-Z]{0,2})$)");
  const auto tail = registration.match(text);
  if (tail.hasMatch() && call.flight.isEmpty() && call.issue.isEmpty()) {
    call.flight = tail.captured();
    call.begin = tail.capturedStart();
    call.end = tail.capturedEnd();
    for (const auto& plane : context.aircraft) {
      if (plane.plan != call.flight && plane.broadcast != call.flight) continue;
      if (call.plane || (!plane.plan.isEmpty() && !plane.broadcast.isEmpty() &&
                         plane.plan != plane.broadcast)) {
        call.issue = "identity_conflict";
        call.plane = nullptr;
        break;
      }
      call.plane = &plane;
    }
  }
  if (!call.issue.isEmpty()) result.flags.append(call.issue);
  if (!call.flight.isEmpty()) {
    auto& field =
        add(Kind::Callsign, {}, call.flight, {}, call.begin, call.end);
    if (tail.hasMatch() && call.flight == tail.captured())
      field.evidence.append("registration");
    else if (!call.replacement.isEmpty()) {
      field.flags.append("radar_correction");
      field.evidence.append("decoded " +
                            raw.mid(field.begin, field.end - field.begin));
    } else if (!call.inferred)
      field.evidence.append("telephony");
    else
      field.flags.append("inferred_operator");
    if (!call.plane && !context.aircraft.isEmpty() &&
        field.evidence.contains("telephony"))
      field.flags.append("no_radar_match");
    if (call.plane) {
      if (call.plane->broadcast == call.flight)
        field.evidence.append("broadcast");
      if (call.plane->plan == call.flight) field.evidence.append("flight_plan");
    }
  }

  // FAA JO 7110.65CC §§ 2-1-17, 4-5-7, 4-8-1, 5-2-1, 5-3-3,
  // 5-6-2 and 5-7-2. Match changes before absolute assignments.
  static const QRegularExpression pattern(
      R"(\b(?:)"
      R"((?<edit>CORRECTION|MAKE THAT|DISREGARD|AMEND)|)"
      R"(TURN (?<degrees>\d{1,3}) DEGREES (?<direction>LEFT|RIGHT)|)"
      R"((?<turn>(?:TURN )?(?:LEFT|RIGHT)(?: TO)? )?(?:FLY )?HEADING (?:IS )?(?<heading>\d{1,3})(?!\.)|)"
      R"((?:RUNWAY|INTERCEPT(?= \d{1,2}(?: LEFT| RIGHT| CENTER| [LCR])? LOCALIZER\b)) (?<runway>\d{1,2})(?: ?(?<side>LEFT|RIGHT|CENTER|L|R|C))?|)"
      R"((?<clear>(?<!NOT )CLEARED (?:FOR )?(?:THE )?)?(?<approach>ILS|RNAV|VISUAL|VOR|LOC|GPS|LDA)(?: GPS| DME)?(?: [XYZ])?(?= (?:APPROACH|RUNWAY)\b)|)"
      R"((?<fixcue>(?:OVER|PASSING)(?! (?:HEADING|MAINTAIN|DESCEND|CLIMB|CONTACT|SQUAWK|SPEED|RUNWAY|ALTIMETER|FLIGHT|DIRECT)\b)|(?:AND|AT)(?= [A-Z]{3,12}(?: UH+| I M| AT)? MAINTAIN(?:ING)?(?: THE)? \d)|DIRECT|VIA|CROSS(?: AT)?|MILES FROM|AFTER PASSING|AFTER|KNOTS TO|DEPART(?= [A-Z]{3,12} HEADING)) (?!RUNWAY\b|SID\b|STAR\b)(?<fix>(?:(?:(?<=CROSS )|(?<=CROSS AT ))[A-Z]{3,12} (?!VOR\b|MAINTAIN\b|HEADING\b|SQUAWK\b|RUNWAY\b|SPEED\b|ALTIMETER\b)[A-Z]{3,12}(?= AT\b| \d{4,5}\b)|[A-Z]{3,12}))(?: VOR(?= AT))?|)"
      R"((?<radio>CHANGE TO MY FREQUENCY|DEPARTURE FREQUENCY|CONTACT|MONITOR) (?:(?!UNINTELLIGIBLE\b|HEADING\b|MAINTAIN\b|SQUAWK\b)[A-Z]+ ){0,4}(?<frequency>\d{3,4}\.\d{1,3})|)"
      R"(SQUAWK (?:CODE )?(?<squawk>\d{4})(?!\.)(?<ident> AND IDENT)?|ALTIMETER (?<altimeter>\d{4}|\d{2}\.\d{2})|)"
      R"((?<instruction>(?:DESCEND|CLIMB) (?:AND MAINTAIN|MAINTAINING|MAINTAIN|TO REACH|TO LEAVE|TO)|MAINTAIN|CRUISE|AT OR ABOVE|AT OR BELOW|(?<crossing>AT))(?= (?:\d|FL))|)"
      R"((?:FLIGHT LEVEL |FL )(?:IS )?(?<level>\d{2,3})(?!\.)|)"
      R"((?<adjust>REDUCE|INCREASE) SPEED (?:BY )?(?<delta>\d{1,3}) KNOTS|)"
      R"((?<speedcue>REDUCE SPEED TO|INCREASE SPEED TO|DO NOT EXCEED(?= \d{2,3} KNOTS)|SPEED(?: TO)?) (?<speed>\d{2,3})(?!\.)|)"
      R"((?<knots>\d{2,3}) (?:KNOTS(?<bound> OR GREATER| OR LESS)?|ON THE SPEED)|)"
      R"((?<number>\d+(?:\.\d+)?))\b)");
  auto matches = pattern.globalMatch(text);
  bool correcting = false;
  QString instruction;
  qsizetype instruction_start = 0, expected = -1, crossing_at = -1;
  while (matches.hasNext()) {
    const auto m = matches.next();
    const auto start = m.capturedStart();
    if (start != expected) {
      if (correcting) result.flags.append("unfinished_correction");
      instruction.clear();
      correcting = false;
    }
    expected = m.capturedEnd() + 1;
    if (m.hasCaptured("edit")) {
      correcting = true;
      instruction.clear();
      if (m.captured("edit") == "DISREGARD" &&
          (m.capturedEnd() == text.size() || text.mid(expected) == "THAT")) {
        if (!result.fields.isEmpty() &&
            result.fields.last().kind != Kind::Callsign)
          result.fields.last().superseded = true;
        result.flags.append("disregard");
        correcting = false;
      }
      continue;
    }
    if (m.hasCaptured("instruction")) {
      if (m.hasCaptured("crossing") && start != crossing_at) {
        instruction.clear();
        correcting = false;
        continue;
      }
      instruction = m.captured("instruction");
      instruction_start = start;
      continue;
    }
    Kind kind;
    QString action, value, unit;
    QString evidence;
    bool spellFix = false;
    if (m.hasCaptured("degrees")) {
      kind = Kind::Turn;
      action = "turn " + m.captured("direction").toLower();
      value = m.captured("degrees");
      unit = "deg";
    } else if (m.hasCaptured("heading")) {
      kind = Kind::Heading;
      action = m.captured("turn").contains("LEFT")    ? "left heading"
               : m.captured("turn").contains("RIGHT") ? "right heading"
                                                      : "heading";
      value = m.captured("heading");
    } else if (m.hasCaptured("runway")) {
      kind = Kind::Runway;
      value = m.captured("runway").rightJustified(2, '0') +
              m.captured("side").left(1);
    } else if (m.hasCaptured("approach")) {
      kind = Kind::Approach;
      value = m.captured("approach");
      if (m.hasCaptured("clear")) action = "cleared";
    } else if (m.hasCaptured("fix")) {
      kind = Kind::Fix;
      value = m.captured("fix");
      action = m.captured("fixcue");
      if (value == "THE" || value == "AND" || value == "YOU" ||
          value == "FOR" || value == "THEN" || value == "YOUR") {
        result.flags.append("unresolved_fix");
        correcting = false;
        continue;
      }
      if (action.startsWith("CROSS")) crossing_at = expected;
      const auto candidate =
          fixHint(value, text, context, call.inferred ? nullptr : call.plane);
      if (!candidate.name.isEmpty()) {
        spellFix = candidate.uniqueSpelling;
        value = candidate.name;
        evidence = "CIFP phonetic";
      } else if (context.coordinationFixes.contains(value) ||
                 std::ranges::any_of(context.routes, [&](const auto& route) {
                   return std::ranges::any_of(route.legs, [&](const auto& leg) {
                     return !leg.missed && leg.fix == value;
                   });
                 })) {
        evidence = "CIFP";
        spellFix = true;
      } else if (action == "AND" || action == "AT" || action == "OVER" ||
                 action == "PASSING") {
        // These weak cues alone do not establish that a word is a fix.
        continue;
      }
    } else if (m.hasCaptured("frequency")) {
      kind = Kind::Frequency;
      action = m.captured("radio");
      value = m.captured("frequency");
      unit = "MHz";
    } else if (m.hasCaptured("squawk")) {
      kind = Kind::Squawk;
      value = m.captured("squawk");
      if (m.hasCaptured("ident")) evidence = "ident requested";
    } else if (m.hasCaptured("altimeter")) {
      kind = Kind::Altimeter;
      value = m.captured("altimeter");
      if (!value.contains('.')) value.insert(2, '.');
      unit = "inHg";
    } else if (m.hasCaptured("level")) {
      kind = Kind::Level;
      value = m.captured("level");
      action = instruction;
    } else if (m.hasCaptured("delta")) {
      kind = Kind::SpeedChange;
      value = m.captured("delta");
      action = m.captured("adjust").toLower() + " speed by";
      unit = "kt";
    } else if (m.hasCaptured("speed") || m.hasCaptured("knots")) {
      kind = Kind::Speed;
      action = m.captured("speedcue").toLower();
      if (m.hasCaptured("bound"))
        action = m.captured("bound") == " OR GREATER" ? "minimum speed"
                                                      : "maximum speed";
      value =
          m.hasCaptured("knots") ? m.captured("knots") : m.captured("speed");
      unit = "kt";
    } else {
      value = m.captured("number");
      if (value.contains('.') && value.toDouble() >= 118 &&
          value.toDouble() < 137 && start == 0) {
        kind = Kind::Frequency;
        unit = "MHz";
      } else if (!instruction.isEmpty() &&
                 (value.size() >= 4 ||
                  (value.size() == 3 &&
                   text.mid(expected).startsWith("FEET"))) &&
                 !value.contains('.')) {
        kind = Kind::Altitude;
        action = instruction;
        unit = "ft";
      } else if (correcting && instruction.isEmpty() &&
                 !result.fields.isEmpty() && !result.fields.last().superseded &&
                 result.fields.last().kind != Kind::Callsign &&
                 result.fields.last().kind != Kind::Approach &&
                 result.fields.last().kind != Kind::Fix) {
        const auto& prior = result.fields.last();
        kind = prior.kind;
        action = prior.action;
        unit = prior.unit;
        if ((kind == Kind::Heading && value.size() != 3) ||
            (kind == Kind::Altitude && value.size() < 4) ||
            (kind == Kind::Runway && value.size() > 2) ||
            (kind == Kind::Frequency && !value.contains('.'))) {
          result.flags.append("ambiguous_number");
          correcting = false;
          continue;
        }
        if (kind == Kind::Runway) value = value.rightJustified(2, '0');
        if (kind == Kind::Altimeter && value.size() == 4 &&
            !value.contains('.'))
          value.insert(2, '.');
      } else {
        if (!instruction.isEmpty() || correcting)
          result.flags.append("ambiguous_number");
        instruction.clear();
        correcting = false;
        continue;
      }
    }
    if (correcting) {
      for (auto it = result.fields.rbegin(); it != result.fields.rend(); ++it) {
        if (!it->superseded && sameType(kind, it->kind)) {
          it->superseded = true;
          break;
        }
      }
      correcting = false;
    }
    auto& field =
        add(kind, action, value, unit,
            instruction.isEmpty() ? start : instruction_start, m.capturedEnd());
    if (kind == Kind::Level && value.toInt() < 180 && context.usAirspace())
      field.flags.append("low_us_flight_level");
    if (context.allowDisplayCorrections && action == "DESCEND AND MAINTAIN" &&
        !raw.mid(field.begin, field.end - field.begin)
             .startsWith("descend and maintain", Qt::CaseInsensitive))
      field.evidence.append("normalized phrase");
    if (spellFix && context.allowDisplayCorrections) {
      const auto index = std::lower_bound(starts.begin(), starts.end(),
                                          m.capturedStart("fix")) -
                         starts.begin();
      field.fixBegin = result.words[index].begin;
      field.fixEnd = result.words[index].end;
    }
    if (!evidence.isEmpty()) field.evidence.append(evidence);
    if (kind == Kind::Fix && evidence.isEmpty())
      field.flags.append("unverified_fix");
    if (evidence == "CIFP phonetic") field.flags.append("inferred_fix");
    instruction.clear();
  }
  if (correcting) result.flags.append("unfinished_correction");
  // Keep failed recognition visible for review without inventing a value.
  static const QRegularExpression cue(
      R"(\b(?:HEADING|MAINTAIN|SQUAWK|CONTACT|RUNWAY|SPEED(?! (?:(?:IS|AT) )?(?:OUR|YOUR) DISCRETION\b)|ALTIMETER|DIRECT|MONITOR|FLIGHT LEVEL)\b)");
  auto cues = cue.globalMatch(text);
  while (cues.hasNext()) {
    const auto offset = cues.next().capturedStart();
    const auto index =
        std::lower_bound(starts.begin(), starts.end(), offset) - starts.begin();
    if (index >= result.words.size()) continue;
    const auto source = result.words[index].begin;
    if (std::ranges::none_of(result.fields, [&](const Field& f) {
          return f.begin <= source && source < f.end;
        })) {
      result.flags.append("unparsed_instruction");
      break;
    }
  }
  // An airport can have many approaches. A type alone doesn't identify
  // a procedure, so require a matching runway in the same segment.
  for (auto& field : result.fields) {
    if (field.kind != Kind::Approach || field.superseded) continue;
    const auto runway = std::ranges::find_if(result.fields, [](const auto& f) {
      return f.kind == Kind::Runway && !f.superseded;
    });
    if (runway == result.fields.end()) continue;
    const QString code = field.value == "ILS"    ? "I"
                         : field.value == "RNAV" ? "R"
                         : field.value == "VOR"  ? "V"
                         : field.value == "LOC"  ? "L"
                         : field.value == "GPS"  ? "G"
                                                 : "";
    if (!code.isEmpty() &&
        std::ranges::any_of(context.routes, [&](const auto& route) {
          return route.kind == aviation::ProcedureBranch::Kind::Approach &&
                 route.procedure.startsWith(code + runway->value);
        }))
      field.evidence.append("CIFP");
  }
  std::stable_sort(
      result.fields.begin(), result.fields.end(),
      [](const Field& a, const Field& b) { return a.begin < b.begin; });

  // Decoder token boundaries can split UTF-8. Compare byte spans only when
  // the complete token stream reconstructs the original segment.
  QByteArray bytes;
  for (const auto& t : tokens) bytes += t.bytes;
  if (!tokens.isEmpty() && bytes != raw.toUtf8()) {
    result.flags.append("unaligned_tokens");
  } else if (!tokens.isEmpty()) {
    for (auto& field : result.fields) {
      const auto first = raw.left(field.begin).toUtf8().size();
      const auto end = raw.left(field.end).toUtf8().size();
      qsizetype offset = 0;
      for (const auto& token : tokens) {
        const auto begin = offset;
        offset += token.bytes.size();
        if (offset > first && begin < end && token.log_probability < -2.0f) {
          field.flags.append("weak_audio");
          break;
        }
      }
    }
  }
  return result;
}
}  // namespace stars::stt
