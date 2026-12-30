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
  result += .890515 * phraseScore(c.raw.words);
  if (plane && !c.raw.calls.isEmpty() && !c.raw.calls.contains(plane->plan) &&
      !c.raw.calls.contains(plane->broadcast))
    return result;
  return result + runwaySupport(c.gated, plane);
}
}  // namespace

void remember(Context& context, const Segment& previous, qint64 gapMs) {
  context.previousFields.clear();
  context.memoryWeight = 0;
  if (gapMs < 0 || gapMs >= 20000) return;
  const auto gated =
      caption(previous.raw, previous.interpretation, previous.tokens);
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
