#include "reranker.h"

#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

#include "phrase_model.h"
#include "stars/atpa.h"

namespace stars::stt {
double Hypothesis::rank() const {
  return score / std::pow(5. + tokens.size(), .65);
}

namespace {
QString key(const Field& f) { return kindName(f.kind) + " " + f.value; }

struct Reading {
  QStringList numbers, instructions, calls, words;
  void add(const Interpretation& parsed) {
    for (const auto& w : parsed.words) {
      words.append(w.text);
      if (std::ranges::any_of(w.text, [](QChar c) { return c.isDigit(); }))
        numbers.append(w.text);
    }
    for (const auto& f : parsed.fields) {
      if (f.superseded) continue;
      if (f.kind == Kind::Callsign)
        calls.append(f.value);
      else if (f.kind == Kind::Turn || f.kind == Kind::Heading ||
               f.kind == Kind::SpeedChange)
        instructions.append(f.action + " " + f.value);
      else if (f.kind != Kind::Approach && f.kind != Kind::Fix)
        instructions.append(key(f));
    }
  }
};

struct Candidate {
  Segment segment;
  Reading raw, shown;
  QString gated;
  double mass{}, gap{};
};

int dissent(const QStringList& values, QStringList other) {
  int count = 0;
  for (const auto& v : values)
    if (!other.removeOne(v)) ++count;
  return count;
}

// An isolated flight number is useful only at the edge of a readback.
// Never use a parsed instruction as a flight number.
QString edgeFlight(const Interpretation& parsed, const Context& context) {
  static const QRegularExpression flight(R"(^[A-Z]{3}(\d{3,4})$)");
  QSet<QString> matches;
  const auto& words = parsed.words;
  for (qsizetype i = 0; i < words.size(); ++i) {
    const auto& w = words[i];
    if ((i > 2 && i + 1 != words.size()) || !w.text.front().isDigit()) continue;
    if (std::ranges::any_of(parsed.fields, [&](const Field& f) {
          return f.kind != Kind::Callsign && f.begin <= w.begin &&
                 w.end <= f.end;
        }))
      continue;
    static const QSet<QString> cues{"HEADING",  "FLIGHT", "LEVEL",  "SPEED",
                                    "CONTACT",  "TOWER",  "SQUAWK", "ALTIMETER",
                                    "MAINTAIN", "RUNWAY", "TO",     "AT"};
    static const QSet<QString> units{"KNOTS", "FEET", "DEGREES", "THOUSAND"};
    if ((i && cues.contains(words[i - 1].text)) ||
        (i >= 2 && cues.contains(words[i - 2].text)) ||
        (i + 1 < words.size() && units.contains(words[i + 1].text)))
      continue;
    for (const auto& plane : context.aircraft)
      for (const auto& id : {plane.plan, plane.broadcast})
        if (flight.match(id).captured(1) == w.text) matches.insert(id);
  }
  return matches.size() == 1 ? *matches.begin() : QString{};
}

const Aircraft* arrival(const Interpretation& seed, const Context& context) {
  QSet<QString> flights;
  for (const auto& f : seed.fields)
    if (f.kind == Kind::Callsign && !f.superseded) flights.insert(f.value);
  if (flights.isEmpty()) flights.insert(edgeFlight(seed, context));
  if (flights.size() != 1 || flights.contains("")) return nullptr;
  const Aircraft* match = nullptr;
  for (const auto& plane : context.aircraft) {
    if (!flights.contains(plane.plan) && !flights.contains(plane.broadcast))
      continue;
    if (match || (!plane.broadcast.isEmpty() && !plane.plan.isEmpty() &&
                  plane.broadcast != plane.plan))
      return nullptr;
    match = &plane;
  }
  return match;
}

double runwaySupport(const QString& text, const Aircraft* plane) {
  if (!plane) return 0;
  static const QRegularExpression cue(
      R"(\b(?:RUNWAY|ILS|VISUAL|RNAV|LOC|LOCALIZER|INTERCEPT) (?:APPROACH )?(?:RUNWAY )?(\d{1,2})(?: ?(LEFT|RIGHT|CENTER|[LRC]))?\b(?!\.\d))",
      QRegularExpression::CaseInsensitiveOption);
  auto hits = cue.globalMatch(text);
  if (!hits.hasNext()) return 0;
  const auto hit = hits.next();
  if (hits.hasNext()) return 0;
  const auto runway =
      normalizedRunway(hit.captured(1) + hit.captured(2).left(1));
  if (runway.isEmpty()) return 0;
  if (!plane->assignedRunway.isEmpty())
    return runway == plane->assignedRunway ? 1.2 : 0;
  return plane->leaderRunways.contains(runway) ? .6 : 0;
}

double phraseScore(const QStringList& words) {
  const auto& model = phraseModel();
  static const QSet<QString> terms = []() {
    QSet<QString> vocabulary;
    const auto& table = phraseModel();
    for (auto it = table.begin(); it != table.end(); ++it) {
      for (const auto& term : it.key().split(' ')) vocabulary.insert(term);
      for (const auto& term : it.value().keys()) vocabulary.insert(term);
    }
    return vocabulary;
  }();
  double value = 0;
  QStringList history;
  for (const auto& word : words) {
    auto token = word.toLower();
    if (token.front().isDigit())
      token = "#";
    else if (!terms.contains(token))
      token = "_";
    if ((token == "#" || token == "_") && !history.isEmpty() &&
        history.last() == token)
      continue;
    for (qsizetype i = 0; i < history.size(); ++i) {
      const auto it = model.constFind(history.mid(i).join(' '));
      if (it == model.end()) continue;
      value += it.value().value(token);
      break;
    }
    history.append(token);
    if (history.size() > 3) history.removeFirst();
  }
  return .32 * std::min(2., value);
}

// Treat ownership changes as soft evidence only for an audible, unique
// flight. Never inject a frequency or a greeting into the decoder.
double handoffSupport(const Candidate& c, const Context& context) {
  if (!context.hasPosition() || c.shown.calls.size() != 1 ||
      c.gated.contains("[unintelligible]"))
    return 0;
  const auto& id = c.shown.calls.first();
  const Aircraft* target = nullptr;
  for (const auto& plane : context.aircraft) {
    if (plane.plan != id && plane.broadcast != id) continue;
    if (target || (!plane.plan.isEmpty() && !plane.broadcast.isEmpty() &&
                   plane.plan != plane.broadcast))
      return 0;
    target = &plane;
  }
  if (!target || target->handoffPeer.isEmpty() || target->owner.isEmpty())
    return 0;
  const auto& from = target->pending ? target->owner : target->handoffPeer;
  const auto& to = target->pending ? target->handoffPeer : target->owner;
  if (from == to) return 0;
  if (context.onChannel(from)) {
    const auto channels = context.channelsKhz.value(to);
    for (const auto& f : c.segment.interpretation.fields)
      if (f.kind == Kind::Frequency && !f.superseded && f.flags.isEmpty() &&
          (f.action == "CONTACT" || f.action == "MONITOR") &&
          channels.contains(qRound(f.value.toDouble() * 1000)))
        return .65;
  }
  if (!target->pending && context.onChannel(to)) {
    const auto text = c.shown.words.join(' ');
    static const QRegularExpression greeting(
        R"(\b(GOOD (MORNING|AFTERNOON|EVENING)|HELLO|WITH YOU)\b)");
    if (greeting.match(text).hasMatch()) return .25;
    for (const auto& name : context.positionNames.value(to))
      if (text.contains(name)) return .25;
  }
  return 0;
}

// Pairwise linear model fitted on 7,042 comparisons across nine recordings.
// Scores are relative within a window. No future trajectory is required.
double score(const Candidate& c, const QList<Candidate>& paths,
             const Context& context, const Aircraft* plane) {
  double total = 0, agree = 0, numeric = 0, typed = 0;
  for (const auto& other : paths) {
    total += other.mass;
    if (c.raw.numbers == other.raw.numbers) agree += other.mass;
    numeric += other.mass * dissent(c.raw.numbers, other.raw.numbers);
    typed += other.mass * dissent(c.raw.instructions, other.raw.instructions);
  }
  const auto& parsed = c.segment.interpretation;
  double result =
      -.471418 * c.gap +
      (.284286 * agree - .269511 * numeric - .157161 * typed) / total;
  result -= .116782 * c.raw.words.size() / 5.;
  result += .203441 * std::ranges::count_if(
                          c.segment.tokens,
                          [](const Token& t) { return t.probability < .25; });
  result -= .155788 * c.gated.count("[unintelligible]");
  result += .627163 * c.shown.instructions.size() +
            .114075 * c.shown.calls.size() - .095723 * c.shown.numbers.size();
  if (!edgeFlight(parsed, context).isEmpty()) result += .340027;
  const auto text = c.segment.raw.toLower();
  if (text.contains("radio communication") ||
      text.contains("air traffic control radio") ||
      text.contains("in english") || text.contains("thank you for watching"))
    result -= .028106;
  result -= .122006 *
            (c.raw.words.size() -
             QSet<QString>(c.raw.words.begin(), c.raw.words.end()).size()) /
            3.;
  if (parsed.flags.contains("facility_mismatch")) result -= 1.1;
  if (parsed.flags.contains("unparsed_instruction")) result -= .248405;
  if (parsed.flags.contains("unresolved_fix")) result -= .19998;
  for (const auto& f : parsed.fields) {
    if (f.superseded) continue;
    if (f.kind == Kind::Heading)
      result += f.value.toInt() % 5 ? .02988 : -.02988;
    if (f.kind == Kind::Altitude)
      result += f.value.toInt() % 100 ? .079492 : -.079492;
    if (f.kind == Kind::Speed)
      result += f.value.toInt() % 5 ? -.094357 : .094357;
    if (f.flags.contains("check_value") ||
        f.flags.contains("low_us_flight_level"))
      result -= 1.60139;
    else if (f.kind != Kind::Callsign && f.kind != Kind::Fix &&
             f.kind != Kind::Approach && f.kind != Kind::Frequency &&
             f.kind != Kind::Runway)
      result += .175697;
    if (f.kind == Kind::Callsign) {
      if (f.evidence.contains("broadcast") ||
          f.evidence.contains("flight_plan"))
        result += 1.053833 * (f.flags.contains("radar_correction")    ? .15
                              : f.flags.contains("inferred_operator") ? .45
                                                                      : 1.65);
      else if (f.flags.contains("no_radar_match"))
        result -= .579608;
    }
    if (f.evidence.contains("CIFP"))
      result += .828254;
    else if (f.evidence.contains("CIFP phonetic"))
      result += .341046;
    if (f.evidence.contains("catalogue")) result += 1.063286;
    if (f.flags.isEmpty() && context.previousFields.contains(key(f)))
      result += 1.00484 * context.memoryWeight *
                (f.kind == Kind::Callsign ? .75 : .28);
  }
  result += handoffSupport(c, context);
  result += .890515 * phraseScore(c.raw.words);
  if (plane && !c.raw.calls.isEmpty() && !c.raw.calls.contains(plane->plan) &&
      !c.raw.calls.contains(plane->broadcast))
    return result;
  return result + runwaySupport(c.gated, plane);
}
}  // namespace

namespace {
QList<Word> numericWords(const QString& text) {
  QList<Word> result;
  for (const auto& word : normalize(text))
    if (std::ranges::any_of(word.text, [](QChar c) { return c.isDigit(); }))
      result.append(word);
  return result;
}

// Anchor on the longest common contiguous run (earliest on ties), then
// match both flanks independently. A repetition gets only one vote per
// occurrence, and an omitted number doesn't shift every following slot.
void alignNumbers(const QList<Word>& base, const QList<Word>& other, int first,
                  int end, int left, int right, QList<int>& votes) {
  int a = 0, b = 0, length = 0;
  for (int i = first; i < end; ++i) {
    for (int j = left; j < right; ++j) {
      int n = 0;
      while (i + n < end && j + n < right &&
             base[i + n].text == other[j + n].text)
        ++n;
      if (n > length) {
        a = i;
        b = j;
        length = n;
      }
    }
  }
  if (!length) return;
  for (int i = a; i < a + length; ++i) ++votes[i];
  alignNumbers(base, other, first, a, left, b, votes);
  alignNumbers(base, other, a + length, end, b + length, right, votes);
}
}  // namespace

std::optional<QString> voteNumbers(const QString& base,
                                   const QStringList& slower) {
  const auto numbers = numericWords(base);
  QList<int> votes(numbers.size(), 1);
  for (const auto& pass : slower) {
    const auto other = numericWords(pass);
    alignNumbers(numbers, other, 0, int(numbers.size()), 0, int(other.size()),
                 votes);
  }
  QString result = base;
  for (auto i = numbers.size(); i-- > 0;) {
    if (votes[i] >= 3) continue;
    if (votes[i] + 3 - slower.size() >= 3) return std::nullopt;
    const auto& word = numbers[i];
    auto end = word.end;
    if (end < base.size() &&
        QStringLiteral("LRC").contains(base[end].toUpper()) &&
        (end + 1 == base.size() || !base[end + 1].isLetter()))
      ++end;
    result.replace(word.begin, end - word.begin, "[unintelligible]");
  }
  return result;
}

namespace {
// Use only audible telephony and digits. A radar-supplied operator must
// never turn two adjacent transmissions into a presumed readback.
QString discretionFlight(const QString& text, bool instruction) {
  QStringList words;
  for (const auto& word : normalize(text)) words.append(word.text);
  const auto normalized = words.join(' ');
  static const QRegularExpression blocked(
      R"(\b(?:UNINTELLIGIBLE|NOT (?:AT )?SPEED|NEGATIVE|DISREGARD|CORRECTION)\b)");
  if (blocked.match(normalized).hasMatch()) return {};
  const auto call = identify(normalized, {});
  if (call.flight.isEmpty() || call.inferred) return {};
  if (instruction) {
    if (call.begin != 0) return {};
  } else if (call.begin == 0 || !QStringList{"", " HEAVY", " SUPER"}.contains(
                                    normalized.mid(call.end))) {
    return {};
  }
  return call.flight;
}

const QRegularExpression& discretionPhrase() {
  static const QRegularExpression phrase(
      R"(\b(speed)\s+(?:(?:is|at)\s+)?(your|our)\s+(discretion)\b)",
      QRegularExpression::CaseInsensitiveOption);
  return phrase;
}

QString discretionInstruction(const QString& text) {
  auto matches = discretionPhrase().globalMatch(text);
  if (!matches.hasNext()) return {};
  const auto m = matches.next();
  static const QRegularExpression end(R"(^[.,!\s]*$)");
  if (matches.hasNext() ||
      m.captured(2).compare("your", Qt::CaseInsensitive) != 0 ||
      !end.match(text.mid(m.capturedEnd())).hasMatch())
    return {};
  return discretionFlight(text, true);
}

QString discretionCaption(QString text, const QString& voted,
                          const Context& context, bool* inferred) {
  if (!context.allowDisplayCorrections) return text;
  auto matches = discretionPhrase().globalMatch(text);
  QList<QRegularExpressionMatch> phrases;
  while (matches.hasNext()) phrases.append(matches.next());
  if (phrases.isEmpty() || phrases.size() > 2) return text;
  const auto last = voted.lastIndexOf(discretionPhrase());
  if (last < 0) return text;
  const auto before = voted.left(last).trimmed();
  QString flight;
  if (phrases.size() == 2 && before.endsWith('.'))
    flight = discretionInstruction(before);
  const auto reply = discretionFlight(voted.mid(last), false);
  const bool readback =
      !reply.isEmpty() &&
      (reply == flight ||
       (before.isEmpty() &&
        context.previousFields.contains("speed discretion " + reply)));
  for (auto it = phrases.crbegin(); it != phrases.crend(); ++it) {
    auto owner = it->captured(2);
    if (readback && it == phrases.crbegin() &&
        owner.compare("your", Qt::CaseInsensitive) == 0) {
      owner = "our";
      if (inferred) *inferred = true;
    }
    text.replace(it->capturedEnd(1), it->capturedStart(3) - it->capturedEnd(1),
                 " at " + owner + " ");
  }
  return text;
}
}  // namespace

QString verifiedCaption(const QString& raw, const Interpretation& parsed,
                        const QString& voted, const Context& context,
                        bool* inferredReadback) {
  if (inferredReadback) *inferredReadback = false;
  // Radar may supply an operator, never a different set of voted digits.
  auto edits = parsed;
  if (!edits.replacementCallsign.isEmpty()) {
    for (const auto& field : parsed.fields) {
      if (field.kind != Kind::Callsign) continue;
      const auto original =
          numericWords(raw.mid(field.begin, field.end - field.begin));
      const auto replacement = numericWords(edits.replacementCallsign);
      if (original.size() != 1 || replacement.size() != 1 ||
          original.first().text != replacement.first().text)
        edits.replacementCallsign.clear();
    }
  }
  auto text = edits.displayText(raw, voted);
  // Determine speaker roles before any radar-based callsign edit.
  if (voted.contains("discretion", Qt::CaseInsensitive))
    text = discretionCaption(text, voted, context, inferredReadback);
  if (!context.hasPosition() || !context.allowDisplayCorrections) return text;
  const auto words = normalize(text);
  if (words.isEmpty()) return text;
  const bool masked = text.startsWith("[unintelligible] ");
  // If radar cannot disambiguate a garbled leading operator, keep just
  // its confirmed number. An explicitly matched operator has no such flag.
  if (!masked && (parsed.flags.contains("ambiguous_callsign") ||
                  parsed.flags.contains("unconfirmed_position"))) {
    if (identify(parsed.normalized(), context).begin != 0) return text;
    for (const auto& word : words) {
      if (word.text == "UNINTELLIGIBLE") return text;
      if (word.text.front().isDigit()) {
        if (word.begin > 0) return "[unintelligible] " + text.mid(word.begin);
        break;
      }
    }
  }
  const int index = masked ? 1 : 0;
  if (words.size() <= index) return text;
  const auto& number = words[index];
  static const QRegularExpression digits(R"(^\d{3,4}$)");
  if (!digits.match(number.text).hasMatch()) return text;
  // A masked command (e.g. "heading") must not turn its argument into a
  // flight number. Require the original span to be a callsign or ambiguous.
  if (masked) {
    const auto original = numericWords(raw);
    if (original.isEmpty() || original.first().text != number.text) return text;
  }
  if (masked && !parsed.flags.contains("ambiguous_callsign") &&
      !std::ranges::any_of(parsed.fields, [](const Field& f) {
        return f.kind == Kind::Callsign && f.begin == 0;
      }))
    return text;
  QStringList parts;
  for (auto i = index; i < words.size(); ++i) parts.append(words[i].text);
  const auto match = identify(parts.join(' '), context);
  if (!match.replacement.isEmpty() && match.inferred && match.begin == 0)
    return match.replacement + text.mid(number.end);
  if (!masked && (match.issue == "ambiguous_callsign" ||
                  match.issue == "unconfirmed_position"))
    return "[unintelligible] " + text;
  return text;
}

namespace {
QString normalizedSpeech(const QString& text) {
  QStringList words;
  for (const auto& word : normalize(text)) words.append(word.text);
  return words.join(' ');
}

// Compare spoken variants only inside the station slot. In particular,
// never expand ST or FT in a callsign, fix or clearance.
QStringList stationForms(const QString& name) {
  const auto station = normalizedSpeech(name);
  QStringList forms{station};
  if (station.startsWith("ST ")) forms.append("SAINT " + station.mid(3));
  if (station.startsWith("FORT ")) forms.append("FT " + station.mid(5));
  if (station == "SOCAL" || station == "NORCAL")
    forms.append(station.left(station.size() - 3) + " CAL");
  return forms;
}

// Use only the radio names of the recorded positions, falling back to
// the selected TCP when the receiver has no frequency mapping.
QStringList channelNames(const Context& context) {
  QStringList names;
  static const QRegularExpression role(
      R"( (?:Approach|Departure|Center|Tower|Radar|Control)$)",
      QRegularExpression::CaseInsensitiveOption);
  for (const auto& name : context.radioNames) {
    const auto suffix = role.match(name);
    if (!suffix.hasMatch()) continue;
    for (auto it = context.positionNames.cbegin();
         it != context.positionNames.cend(); ++it) {
      if (context.onChannel(it.key()) && it.value().contains(name.toUpper())) {
        names.append(name);
        break;
      }
    }
  }
  return names;
}
}  // namespace

QString facilityReply(const Segment& segment, const Context& context) {
  const auto& text = segment.voted;
  if (!context.allowDisplayCorrections || context.checkIn.isEmpty() ||
      segment.radioAlternatives.isEmpty() || text.contains("[unintelligible]"))
    return text;

  // Replace only a disputed phrase between the spoken callsign and a
  // command. Do not insert a missing greeting or change the clearance.
  static const QRegularExpression cue(
      R"(^(.*?\d{1,4})(?:,? (Heavy|Super))?,? need to (?=(?:descend|climb|turn|maintain|fly|reduce|increase)\b))",
      QRegularExpression::CaseInsensitiveOption);
  const auto m = cue.match(text);
  if (!m.hasMatch()) return text;
  const auto flight = normalizedSpeech(m.captured(1));
  const auto call = identify(flight, {});
  if (call.flight.isEmpty() || call.inferred || call.begin != 0 ||
      call.end != flight.size())
    return text;
  const auto wake = m.captured(2).toUpper();
  const auto prefix = flight + (wake.isEmpty() ? " " : " " + wake + " ");
  const auto command = text.mid(m.capturedEnd());
  const auto normalized = normalizedSpeech(command);
  QSet<QString> supported;
  for (const auto& full : channelNames(context)) {
    const auto shortName = full.section(' ', 0, -2);
    const auto role = " " + full.section(' ', -1).toUpper();
    const auto forms = stationForms(shortName);
    bool checkedFull = false, checkedShort = false;
    bool heardFull = false, heardShort = false;
    for (const auto& station : forms) {
      const auto checked = [&](const QString& name) {
        const auto check = name + " " + flight;
        return context.checkIn == check ||
               context.checkIn.startsWith(check + " ");
      };
      const auto heard = [&](const QString& name) {
        return segment.radioAlternatives.contains(prefix + name + " " +
                                                  normalized);
      };
      checkedFull |= checked(station + role);
      checkedShort |= checked(station);
      heardFull |= heard(station + role);
      heardShort |= heard(station);
    }
    // Use the short form if either side omitted the position type.
    if (checkedFull && heardFull)
      supported.insert(full);
    else if ((checkedFull || checkedShort) && (heardFull || heardShort))
      supported.insert(shortName);
  }
  if (supported.size() != 1) return text;
  auto address = m.captured(1);
  if (!wake.isEmpty()) address += wake == "HEAVY" ? " Heavy" : " Super";
  return address + ", " + *supported.cbegin() + ", " + command;
}

void remember(Context& context, const Segment& previous, qint64 gapMs) {
  context.previousFields.clear();
  context.checkIn.clear();
  context.memoryWeight = 0;
  if (gapMs < 0 || gapMs >= 20000) return;
  const auto gated =
      previous.voted.isNull()
          ? caption(previous.raw, previous.interpretation, previous.tokens)
          : previous.voted;
  if (gapMs <= 10000 && !gated.contains("[unintelligible]"))
    context.checkIn = normalizedSpeech(gated);
  const auto instruction = discretionInstruction(gated);
  if (!instruction.isEmpty())
    context.previousFields.append("speed discretion " + instruction);
  for (const auto& part : gated.split("[unintelligible]")) {
    const auto parsed = interpret(part, context);
    for (const auto& f : parsed.fields) {
      if (f.superseded || !f.flags.isEmpty()) continue;
      if ((f.kind == Kind::Callsign && f.evidence.contains("broadcast")) ||
          (f.kind == Kind::Frequency && f.evidence.contains("catalogue")) ||
          f.kind == Kind::Heading || f.kind == Kind::Altitude ||
          f.kind == Kind::Speed || f.kind == Kind::Runway)
        context.previousFields.append(key(f));
    }
  }
  context.memoryWeight = std::exp(-gapMs / 10000.);
}

Segment rerank(QList<Hypothesis> paths, const Context& context,
               qint64 duration) {
  if (paths.isEmpty()) {
    Segment blank{};
    blank.end = duration;
    blank.text = blank.raw = "[unintelligible]";
    return blank;
  }
  std::stable_sort(
      paths.begin(), paths.end(),
      [](const auto& a, const auto& b) { return a.rank() > b.rank(); });
  const double scale = std::pow(5. + paths.front().tokens.size(), .65);
  QList<Candidate> candidates;
  for (const auto& path : paths) {
    Candidate c;
    c.gap = (paths.front().rank() - path.rank()) * scale;
    c.mass = std::exp(path.score - paths.front().score);
    auto& s = c.segment;
    s.begin = 0;
    s.end = duration;
    s.raw = QString::fromUtf8(path.text);
    s.text = s.raw.simplified();
    s.tokens = path.tokens;
    s.interpretation = interpret(s.raw, context, s.tokens);
    s.pathCount = int(paths.size());
    s.selectedRank = int(candidates.size() + 1);
    c.raw.add(s.interpretation);
    c.gated = caption(s.raw, s.interpretation, s.tokens);
    for (const auto& part : c.gated.split("[unintelligible]"))
      if (!part.isEmpty()) c.shown.add(interpret(part, context));
    candidates.append(std::move(c));
  }
  const auto* plane =
      arrival(candidates.front().segment.interpretation, context);
  int best = 0;
  double highest = score(candidates.front(), candidates, context, plane);
  for (int i = 1; i < candidates.size() && candidates[i].gap <= 2.5; ++i) {
    if (candidates[i].shown.words.isEmpty()) continue;
    double value = score(candidates[i], candidates, context, plane);
    if (value > highest) {
      highest = value;
      best = i;
    }
  }
  auto result = candidates[best].segment;
  // Retain only near, unmasked radio-name paths for the display pass.
  // The check-in may still be queued when decoding starts mid-recording.
  for (const auto& name : channelNames(context)) {
    const auto forms = stationForms(name.section(' ', 0, -2));
    for (const auto& candidate : candidates) {
      if (candidate.gap > 2.5) break;
      if (candidate.gated.contains("[unintelligible]")) continue;
      const auto speech = candidate.shown.words.join(' ');
      if (std::ranges::any_of(forms,
                              [&](const QString& station) {
                                return speech.contains(" " + station + " ");
                              }) &&
          !result.radioAlternatives.contains(speech))
        result.radioAlternatives.append(speech);
    }
  }
  // Compare the clearance itself. Earlier words and punctuation can vary
  // across paths, but a different runway cannot support this approach.
  static const QRegularExpression cue(
      R"(\bestablished[, ]+cleared ([A-Za-z]+),? (?:approach )?(?:runway )?(\d{1,2})(?: ?(left|right|center|[LRC]))?\b(?!\.\d))",
      QRegularExpression::CaseInsensitiveOption);
  const auto runway = [](const QRegularExpressionMatch& m) {
    return normalizedRunway(m.captured(2) + m.captured(3).left(1));
  };
  const auto selected = cue.match(candidates[best].gated);
  if (selected.hasMatch()) {
    QSet<QString> alternatives;
    for (const auto& c : candidates) {
      if (c.gap > 2.5) break;
      // Require the approach word to survive gating. Only the selected
      // path supplies runway digits, even when the other path masked them.
      const auto other = cue.match(c.segment.raw);
      if (!other.hasMatch() || runway(other) != runway(selected)) continue;
      const auto type = other.captured(1).toUpper();
      if (!c.gated.contains("cleared " + type, Qt::CaseInsensitive)) continue;
      if (approachCaption(candidates[best].gated, context, type).text !=
          candidates[best].gated)
        alternatives.insert(type);
    }
    if (alternatives.size() == 1)
      result.approachAlternative = *alternatives.begin();
  }
  return result;
}
}  // namespace stars::stt
