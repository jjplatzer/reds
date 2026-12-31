#include "interpretation.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QTemporaryFile>
#include <cmath>
#include <cstring>
#include <numbers>
#include <stdexcept>

#include "reranker.h"

namespace {
using namespace stars::stt;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}
void testSpeedVotes() {
  require(voteNumbers("Roger", {}) == "Roger", "No numeric retries");
  require(!voteNumbers("heading 030", {"030", "30"}),
          "Split needs fourth pass");
  require(voteNumbers("heading 030", {"030", "30", "30"}) ==
              "heading [unintelligible]",
          "Preserve leading zeroes");
  require(voteNumbers("250, 250, 2000", {"250, 2000", "250, 2000"}) ==
              "[unintelligible], 250, 2000",
          "One vote per occurrence");
  require(voteNumbers("runway 22L contact 132.4",
                      {"contact 132.4", "contact 132.4"}) ==
              "runway [unintelligible] contact 132.4",
          "Mask runway suffix");
  require(voteNumbers("one five thousand", {"15000", "15,000"}) ==
              "one five thousand",
          "Number normalization");
  Context context;
  auto segment = rerank(
      {{"Heading 250", {{1, "Heading 250", .9f, 0, 0, 0}}, 0}}, context, 500);
  segment.voted = "Heading [unintelligible]";
  remember(context, segment, 100);
  require(context.previousFields.isEmpty(),
          "Disputed digits cannot seed memory");
  for (int rate : {8000, 16000}) {
    QList<qint16> samples;
    for (int i = 0; i < rate; ++i)
      samples.append(
          qint16(15000 * std::sin(2 * std::numbers::pi * 220 * i / rate)));
    const QByteArray pcm(reinterpret_cast<const char*>(samples.constData()),
                         rate * 2);
    for (double speed : {.85, .9, .95}) {
      const auto slowed = stretchSpeech(pcm, rate, speed);
      require(slowed.size() == 2 * qRound(rate / speed), "Stretched duration");
      int crossings = 0;
      qint16 last = 0;
      for (int i = 0; i < slowed.size(); i += 2) {
        qint16 sample;
        std::memcpy(&sample, slowed.constData() + i, 2);
        if (sample > 0 && last <= 0) ++crossings;
        last = sample;
      }
      require(std::abs(crossings * speed - 220) < 2, "Pitch preserved");
    }
  }
}

void testPositionContext() {
  Context ctx;
  ctx.selectedTcp = "2A";
  Aircraft delta{"DAL2340", "DAL2340", {}}, american{"AAL2340", "AAL2340", {}};
  delta.owner = "2A";
  american.owner = "3B";
  ctx.aircraft = {delta, american};
  auto show = [&](const QString& text, const QString& voted) {
    return verifiedCaption(text, interpret(text, ctx), voted, ctx);
  };
  require(show("2340", "2340") == "Delta 2340", "Different position");
  require(show("Delta 2340", "[unintelligible] 2340") == "Delta 2340",
          "Masked operator");
  require(
      show("heading 2340", "[unintelligible] 2340") == "[unintelligible] 2340",
      "Masked cue");
  require(
      show("Delta 2340", "Delta [unintelligible]") == "Delta [unintelligible]",
      "No number restoration");
  ctx.feedTcps = {"4C"};
  require(show("2340", "2340") == "[unintelligible] 2340", "Off channel");
  ctx.feedTcps.clear();
  ctx.aircraft[1].owner.clear();
  require(show("2340", "2340") == "Delta 2340", "Unknown competitor");
  ctx.aircraft[1].owner = "3B";
  ctx.feedTcps = {"2A", "3B"};
  require(show("2340", "2340") == "[unintelligible] 2340", "Combined feed");
  require(show("Q2340", "Q2340") == "[unintelligible] 2340",
          "Ambiguous clipped operator");
  require(show("American 2340", "American 2340") == "American 2340",
          "Explicit operator");
  ctx.feedTcps = {"2A"};
  ctx.aircraft[1].handoffPeer = "2A";
  require(show("2340", "2340") == "[unintelligible] 2340", "Handoff ambiguity");
  ctx.aircraft = {delta};
  ctx.channelsKhz["3B"] = {132400};
  ctx.aircraft[0].handoffPeer = "3B";
  ctx.aircraft[0].pending = true;
  const auto path = [](QByteArray text, double score) {
    return Hypothesis{text, {{1, text, .95f, -.1f, -1, -1}}, score};
  };
  const auto wrong = path("Delta 2340 contact approach 132.5", -.1);
  const auto right = path("Delta 2340 contact approach 132.4", -.2);
  require(rerank({wrong, right}, ctx, 500).selectedRank == 2,
          "Outbound handoff frequency");
  ctx.aircraft[0].pending = false;
  require(rerank({wrong, right}, ctx, 500).selectedRank == 1,
          "Inbound cannot bias outbound frequency");
  ctx.positionNames["2A"] = {"NEW YORK APPROACH"};
  const auto a = path("Delta 2340 Boston Approach", -.1);
  const auto b = path("Delta 2340 New York Approach", -.2);
  require(rerank({a, b}, ctx, 500).selectedRank == 2, "Inbound check-in");
  QTemporaryFile feeds;
  require(feeds.open(), "Feed fixture");
  feeds.write(
      R"({"icao":"KJFK","mount_id":"final","frequencies":[{"frequency":"132.400"}]})");
  feeds.close();
  ctx.selectedTcp = "3B";
  ctx.mount = "final";
  ctx.airport = "KJFK";
  ctx.facility = "N90";
  loadLocalData(ctx, feeds.fileName());
  require(ctx.onChannel("2A") && !ctx.onChannel("3B"),
          "Recorded channel overrides scope");
}

void testFacilityReply() {
  QTemporaryFile feeds;
  require(feeds.open(), "CAMRN fixture");
  feeds.write(
      R"({"icao":"KJFK","mount_id":"camrn","frequencies":[{"frequency":"128.125"}]})");
  feeds.close();
  Context ctx;
  ctx.facility = "N90";
  ctx.airport = "KJFK";
  ctx.mount = "camrn";
  ctx.selectedTcp = "3B";
  loadLocalData(ctx, feeds.fileName());
  require(ctx.feedTcps.contains("2G") &&
              ctx.positionNames.value("2G").contains("NEW YORK APPROACH"),
          "CAMRN radio name");
  const auto path = [](QByteArray text, double score) {
    return Hypothesis{text, {{1, text, .95f, -.1f, -1, -1}}, score};
  };
  Segment check{};
  check.voted =
      "New York, American 9817, heavy, out of 4000, descending 3000, heading "
      "240.";
  const auto base =
      path("American 9817, heavy, need to descend and maintain 2000.", 0);
  const auto other =
      path("American 9817 Heavy, New York Approach, descend and maintain 2000.",
           -1.2);
  auto reply = rerank({base, other}, ctx, 6000);
  reply.voted = QString::fromUtf8(base.text);
  const auto unchanged = [&] {
    return facilityReply(reply, ctx) == reply.voted;
  };
  require(unchanged(), "No preceding check-in");
  remember(ctx, check, 540);
  require(facilityReply(reply, ctx) ==
              "American 9817 Heavy, New York, descend and maintain 2000.",
          "Short station greeting");
  remember(ctx, check, 11000);
  require(unchanged(), "Stale check-in");
  check.voted = "New York, American 981.";
  remember(ctx, check, 300);
  require(unchanged(), "Different aircraft");
  check.voted = "New York, American 9817 Heavy.";
  remember(ctx, check, 300);
  auto different = other;
  different.text.replace("2000", "3000");
  different.tokens[0].bytes = different.text;
  reply.radioAlternatives =
      rerank({base, different}, ctx, 6000).radioAlternatives;
  require(unchanged(), "Do not borrow a different altitude");
  auto distant = other;
  distant.score = -3.;
  reply.radioAlternatives =
      rerank({base, distant}, ctx, 6000).radioAlternatives;
  require(unchanged(), "No distant path");
  reply.radioAlternatives = rerank({base, other}, ctx, 6000).radioAlternatives;
  ctx.feedTcps = {"unrelated"};
  require(unchanged(), "Off frequency");
  ctx.feedTcps = {"2G"};
  reply.voted.replace("need to", "[unintelligible]");
  require(unchanged(), "Never replace an abstention");
}
void testRadioCoverage() {
  const auto check = [](const Context& ctx, const QString& pilot,
                        const QString& controller, const QString& expected) {
    auto context = ctx;
    Segment prior{};
    prior.voted = pilot + ", Delta 1234, with you.";
    remember(context, prior, 750);
    const auto alternative =
        ("Delta 1234, " + controller + ", descend and maintain 3000.").toUtf8();
    auto reply =
        rerank({{alternative, {{1, alternative, .95f, -.1f, -1, -1}}, 0}},
               context, 4000);
    reply.voted = "Delta 1234, need to descend and maintain 3000.";
    const auto want =
        "Delta 1234, " + expected + ", descend and maintain 3000.";
    const auto got = facilityReply(reply, context);
    if (got != want)
      qCritical() << context.facility << context.selectedTcp << want << got;
    require(got == want, "Facility greeting");
  };

  // Exercise each eligible radio name in every embedded configuration.
  const auto files =
      QDir(":/resources/config").entryList({"*.json.zst"}, QDir::Files);
  require(!files.isEmpty(), "Missing facility configurations");
  for (const auto& file : files) {
    Context ctx;
    ctx.facility = file.section('.', 0, 0);
    loadLocalData(ctx, {});
    for (const auto& name : ctx.radioNames) {
      if (!QStringList{"Approach", "Departure", "Tower", "Radar", "Center",
                       "Control"}
               .contains(name.section(' ', -1), Qt::CaseInsensitive))
        continue;
      for (auto it = ctx.positionNames.cbegin(); it != ctx.positionNames.cend();
           ++it) {
        if (!it.value().contains(name.toUpper())) continue;
        ctx.selectedTcp = it.key();
        const auto shortName = name.section(' ', 0, -2);
        check(ctx, name, name, name);
        check(ctx, shortName, name, shortName);
        check(ctx, name, shortName, shortName);
        break;
      }
    }
    if (ctx.selectedTcp.isEmpty()) qCritical() << ctx.facility;
    require(!ctx.selectedTcp.isEmpty(), "No usable CRC radio position");
  }
  for (const auto& example :
       {QStringList{"SCT", "1M", "So Cal", "SoCal Approach", "SoCal"},
        QStringList{"NCT", "1M", "NorCal Approach", "Nor Cal", "NorCal"},
        QStringList{"T75", "1J", "Saint Louis", "St Louis Approach",
                    "St. Louis"},
        QStringList{"D21", "1E", "Detroit Departure", "Detroit Departure",
                    "Detroit Departure"},
        QStringList{"A90", "1N", "Boston Approach", "Boston", "Boston"}}) {
    Context ctx;
    ctx.facility = example[0];
    ctx.selectedTcp = example[1];
    loadLocalData(ctx, {});
    check(ctx, example[2], example[3], example[4]);
  }
}
void testBeamRanking() {
  const auto path = [](QByteArray text, double score) {
    return Hypothesis{text, {{1, text, .9f, -.1f, -1, -1}}, score};
  };
  Context ctx;
  const auto left = path("Delta 245, cleared ILS 22L", -.2);
  const auto right = path("Delta 245, cleared ILS 22R", -.1);
  Aircraft aircraft{"DAL245", "DAL245", {}};
  aircraft.leaderRunways = {"22L", "4R"};
  ctx.aircraft = {aircraft};
  const auto selected = rerank({right, left}, ctx, 500);
  require(selected.selectedRank == 2 && selected.pathCount == 2 &&
              selected.raw.endsWith("22L") && selected.end == 500,
          "Assigned direction can favor a supported runway");
  ctx.aircraft[0].assignedRunway = "22R";
  require(rerank({right, left}, ctx, 500).raw.endsWith("22R"),
          "TAIS wins over leader");
  ctx.aircraft[0].assignedRunway = "22L";
  auto distant = left;
  distant.score = -3;
  require(rerank({right, distant}, ctx, 500).selectedRank == 1,
          "Acoustic guard");
  require(rerank({right}, ctx, 500).raw.endsWith("22R"),
          "No runway fabrication");
  auto weak = left;
  weak.tokens[0].probability = .01f;
  require(rerank({right, weak}, ctx, 500).selectedRank == 1,
          "No masked runway bonus");
  ctx.aircraft.append(aircraft);
  require(rerank({right, left}, ctx, 500).selectedRank == 1, "Ambiguous track");
  ctx = {};
  auto a = path("Heading 250", -.2);
  auto b = path("Heading 260", -.1);
  auto previous = rerank({a}, ctx, 600);
  require(rerank({b, a}, ctx, 500).selectedRank == 1, "Unbiased first caption");
  remember(ctx, previous, 500);
  require(rerank({b, a}, ctx, 500).selectedRank == 2, "Recent readback");
  remember(ctx, previous, 20000);
  require(ctx.previousFields.isEmpty() &&
              rerank({b, a}, ctx, 500).selectedRank == 1,
          "Expired memory");
  remember(ctx, previous, -1);
  require(ctx.previousFields.isEmpty(), "No overlapping or future memory");
  previous.tokens[0].probability = .01f;
  remember(ctx, previous, 10);
  require(ctx.previousFields.isEmpty(),
          "Withheld instructions cannot seed memory");
  require(rerank({}, ctx, 500).raw == "[unintelligible]", "No completed paths");
}

void testApproachCaption() {
  Context context;
  context.airport = "KJFK";
  loadLocalData(context, {});
  const QByteArray first = "Until established cleared Alice 22L.";
  const QByteArray second = "Until established, cleared ILS";
  const Hypothesis seed{first, {{0, first, .9f, 0, -1, -1}}, -.1};
  Hypothesis alternate{
      second + " 22L.",
      {{0, second, .95f, 0, -1, -1}, {1, " 22L.", .1f, 0, -1, -1}},
      -2};
  require(rerank({seed, alternate}, context, 1000).approachAlternative == "ILS",
          "A supported approach can use the selected path's runway");
  alternate.text = second + " 22R.";
  alternate.tokens.last().bytes = " 22R.";
  require(
      rerank({seed, alternate}, context, 1000).approachAlternative.isEmpty(),
      "Cannot borrow a clearance for the other runway");
  const QString prefix =
      "Right turn [unintelligible] 230, Delta 183 heavy. "
      "Delta 245 heavy, [unintelligible] inbound, left heading "
      "250, 2000 until established, cleared ";
  const auto corrected =
      approachCaption(prefix + "Dallas 22L.", context, "ILS");
  require(
      corrected.text == prefix + "ILS 22L." && corrected.finalFix == "ZALPO",
      "Use the published JFK ILS final fix without expanding masks");
  require(approachCaption(prefix + "ILS runway 22 left", context).finalFix ==
              "ZALPO",
          "Spoken runway side");
  const auto desktop = approachCaption(
      "[unintelligible] outbound, left heading 250, 2000s until established, "
      "cleared Dallas, 22 left.",
      context, "ILS");
  require(desktop.text.endsWith("cleared ILS, 22 left.") &&
              desktop.finalFix == "ZALPO",
          "Punctuated clearance");
  for (const QString text :
       {"Dallas approach", "Contact Dallas 22L", "Not cleared Dallas 22L",
        "Cleared Dallas 22", "Cleared Dallas 22L, cleared ILS 22R",
        "Cleared Dallas [unintelligible]", "Cleared Dallas 22.5",
        "Cleared Dallas 25R"}) {
    const auto unchanged = approachCaption(text, context, "ILS");
    require(unchanged.text == text && unchanged.finalFix.isEmpty(),
            "No correction outside a single matching clearance");
  }
  require(approachCaption("Cleared Dallas 22L", context).finalFix.isEmpty(),
          "No inferred fix without vector cues");
  require(approachCaption(prefix + "Dallas 22L", context).text ==
              prefix + "Dallas 22L",
          "No acoustic alternative");
  require(approachCaption(prefix + "Alice 22L", context, "ILS").text ==
              prefix + "ILS 22L",
          "Unknown word with acoustic support");
  require(approachCaption(prefix + "Alice 22L", context, "LOC").text ==
              prefix + "LOC 22L",
          "Alternative determines approach type");
  require(approachCaption(prefix + "Alice 22L", context, "VOR").text ==
              prefix + "Alice 22L",
          "Unpublished approach");
  require(approachCaption(prefix + "visual 22L", context, "ILS").text ==
              prefix + "visual 22L",
          "Preserve explicit approach type");
  require(
      approachCaption(prefix + "[unintelligible] 22L", context, "ILS").text ==
          prefix + "[unintelligible] 22L",
      "Respect confidence masking");
  require(approachCaption(prefix + "Alice 22", context, "ILS").text ==
              prefix + "Alice 22",
          "Do not infer a missing runway side");
  require(approachCaption("Cleared Alice 22L", context, "ILS").text ==
              "Cleared Alice 22L",
          "Require final approach phraseology");
  Context dfw;
  dfw.airport = "KDFW";
  dfw.facility = "D10";
  loadLocalData(dfw, {});
  require(approachCaption(prefix + "Dallas 17C", dfw, "ILS").text ==
              prefix + "Dallas 17C",
          "Protect local airport and city names");
  require(approachCaption(prefix + "Alice 17C", dfw, "ILS").text ==
              prefix + "ILS 17C",
          "DFW still accepts supported ILS alternatives");
  stars::aviation::ProcedureBranch branch;
  branch.kind = stars::aviation::ProcedureBranch::Kind::Approach;
  branch.airport = context.airport;
  branch.procedure = "I22L";
  stars::aviation::ProcedureLeg leg;
  leg.description[3] = 'F';
  leg.fix = "OTHER";
  leg.missed = true;
  branch.legs.append(leg);
  context.routes.append(branch);
  require(approachCaption(prefix + "ILS 22L", context).finalFix == "ZALPO",
          "Ignore missed approach legs");
  context.routes.last().legs.last().missed = false;
  require(approachCaption(prefix + "ILS 22L", context).finalFix.isEmpty(),
          "Conflicting final fixes");
  context.airport = "KLAX";
  require(approachCaption(prefix + "Dallas 22L", context).text ==
              prefix + "Dallas 22L",
          "Wrong airport");
}

void testCaptions() {
  const QString raw = " Contact tower one two four point five, good day.";
  QList<Token> tokens{{1, " Contact tower one two", 0.8f, 0, 0, 0},
                      {2, " four", 0.08f, 0, 0, 0},
                      {3, " point five, good day.", 0.8f, 0, 0, 0}};
  const auto parsed = interpret(raw, {}, tokens);
  require(caption(raw, parsed, tokens) ==
              "Contact tower [unintelligible], good day.",
          "Mask complete frequency");
  require(caption(raw, parsed, tokens, 0.02f) == raw.simplified(),
          "Threshold sweep");
  require(caption(raw, interpret(raw, {}, tokens, 0.95f), tokens) ==
              "[unintelligible]",
          "Silence");
  require(caption("I'm here", interpret("I'm here", {}),
                  {{1, "I", 0.01f, -4, 0, 0}, {2, "'m here", 0.9f, 0, 0, 0}}) ==
              "[unintelligible] here",
          "No dangling contraction");
  tokens.first().bytes = "unrelated";
  require(caption(raw, parsed, tokens) == "[unintelligible]", "Misalignment");
  require(caption("-", interpret("-", {}), {}) == "[unintelligible]",
          "No words");
}

void testInstructions() {
  const QString raw =
      "United four five one zero, turn left heading zero niner zero, descend "
      "and maintain five thousand five hundred, reduce speed to two one zero.";
  auto result = interpret(raw, {});
  require(result.fields.size() == 4,
          "Expected flight, heading, altitude, speed");
  const auto& fields = result.fields;
  require(fields[0].value == "UAL4510", "Spoken flight number");
  require(fields[1].value == "090" && fields[1].action == "left heading",
          "Heading");
  require(fields[2].value == "5500" && fields[2].unit == "ft", "Altitude");
  require(fields[3].value == "210" && fields[3].unit == "kt", "Speed");
  require(raw.mid(fields[2].begin, fields[2].end - fields[2].begin) ==
              "descend and maintain five thousand five hundred",
          "Source span");
  auto reply = interpret("Three thousand, United forty five ten", {});
  require(reply.fields.size() == 1 && reply.fields.first().value == "UAL4510",
          "Trailing callsign");
  auto other = interpret(
      "Squawk zero four two one, altimeter two niner niner two, climb and "
      "maintain flight level two three zero",
      {});
  require(other.fields.size() == 3 && other.fields[0].value == "0421" &&
              other.fields[1].value == "29.92" &&
              other.fields[2].value == "230",
          "Other slots");
}
void testPhraseology() {
  const auto vectors = interpret(
      "turn twenty degrees left then turn right fly heading zero eight zero",
      {});
  require(vectors.fields.size() == 2 && vectors.fields[0].kind == Kind::Turn &&
              vectors.fields[0].value == "20" &&
              vectors.fields[1].action == "right heading" &&
              vectors.fields[1].value == "080",
          "Relative turn and absolute heading");
  const auto speeds = interpret(
      "Reduce speed twenty knots then reduce speed to one eight zero, maintain "
      "one six zero knots or greater",
      {});
  require(speeds.fields.size() == 3 &&
              speeds.fields[0].kind == Kind::SpeedChange &&
              speeds.fields[0].value == "20" &&
              speeds.fields[1].kind == Kind::Speed &&
              speeds.fields[1].value == "180" &&
              speeds.fields[2].action == "minimum speed",
          "Relative, assigned and minimum speed");
  const QString raw =
      "Cross JELLI at five thousand, cleared for the localizer approach runway "
      "eight right";
  auto arrival = interpret(raw, {});
  require(arrival.fields.size() == 4 && arrival.fields[0].value == "JELLI" &&
              arrival.fields[1].kind == Kind::Altitude &&
              arrival.fields[1].value == "5000" &&
              arrival.fields[2].action == "cleared" &&
              arrival.fields[2].value == "LOC" &&
              arrival.fields[3].value == "08R",
          "Crossing altitude and localizer clearance");
  const auto& app = arrival.fields[2];
  require(
      raw.mid(app.begin, app.end - app.begin) == "cleared for the localizer",
      "Alias source span");
  const auto radio = interpret(
      "Change to my frequency one two three point four, squawk zero two one "
      "four and ident",
      {});
  require(radio.fields.size() == 2 && radio.fields[0].value == "123.4" &&
              radio.fields[1].value == "0214" &&
              radio.fields[1].evidence.contains("ident requested"),
          "Radio transfer and beacon");
  const auto crossing = interpret("cross Deer Park at one five thousand", {});
  require(crossing.fields.size() == 2 &&
              crossing.fields[0].value == "DEER PARK" &&
              crossing.fields[1].value == "15000",
          "Two-word crossing fix");
  const auto intercept = interpret("intercept 19 center localizer", {});
  require(intercept.fields.size() == 1 && intercept.fields[0].value == "19C" &&
              intercept.fields[0].kind == Kind::Runway,
          "Intercept is not a clearance");
  const auto reach = interpret("Reach 8000", {});
  require(reach.fields.size() == 1 && reach.fields[0].value == "RCH8000",
          "Military telephony");
  const auto departure = interpret(
      "Departure frequency 121.2 squawk code 2345 climb to reach 8000", {});
  require(departure.fields.size() == 3 &&
              departure.fields[2].action == "CLIMB TO REACH",
          "Departure and climb");
  require(interpret("At 1400 fly present heading", {}).fields.isEmpty(),
          "No altitude from time or heading without value");
  require(interpret("Contact [unintelligible] 120.5", {}).fields.isEmpty(),
          "Do not bridge masked radio cue");
  require(interpret("cross runway 16", {}).fields.first().kind == Kind::Runway,
          "Runway is not a fix");
  require(interpret("cleared R NAV G P S runway 18", {}).fields.first().value ==
              "RNAV",
          "RNAV GPS");
  require(interpret("I [unintelligible] S approach", {}).fields.isEmpty(),
          "No missing letters");
}
void testEdits() {
  auto parsed = interpret(
      "Maintain 4,000 heading 090 correction maintain 5000 make that 6000", {});
  require(parsed.fields.size() == 4 && parsed.fields[0].superseded &&
              !parsed.fields[1].superseded && parsed.fields[2].superseded &&
              !parsed.fields[3].superseded,
          "Same type correction");
  require(
      !parsed.summary().contains("5000") && parsed.summary().contains("6000"),
      "Active values");
  auto cancelled = interpret("Turn right heading 180 disregard", {});
  require(cancelled.fields.first().superseded, "Cancelled heading");
  require(interpret("maintain 250", {}).fields.isEmpty(),
          "Don't invent altitude");
}
void testBoundaryCases() {
  Context context;
  context.aircraft = {{"VXP373", "VXP373", {}}};
  require(interpret("L373, good night", context).fields.isEmpty(),
          "No single-letter operator guess");
  const auto tail =
      interpret("November one two three alpha bravo, squawk 1200", context);
  require(tail.fields.size() == 2 && tail.fields[0].value == "N123AB",
          "Full tail");
  const auto qnh = interpret("Altimeter's three triple zero", context);
  require(qnh.fields.size() == 1 && qnh.fields.first().value == "30.00",
          "Repeated digits");
  context.frequencies = {"124.875"};
  const auto freq = interpret("Contact tower 124.87", context);
  require(freq.fields.first().value == "124.875" &&
              freq.fields.first().flags.contains("expanded_channel"),
          "Local shortened channel");
  const auto bad = interpret("Contact tower 1190.3", context);
  require(bad.fields.first().flags.contains("check_value") &&
              bad.fields.first().value == "1190.3",
          "Preserve questionable digits");
  const auto levels = interpret(
      "Climb and maintain 15000 correction flight level 190", context);
  require(levels.fields.size() == 2 && levels.fields.first().superseded &&
              levels.fields.last().kind == Kind::Level,
          "Correct altitude to level");
  const auto speed = interpret(
      "two ten on the speed, make that one eight zero knots", context);
  require(speed.fields.size() == 2 && speed.fields.first().superseded &&
              speed.fields.last().value == "180",
          "Speed correction");
  const auto incomplete = interpret("heading 090 correction 2", context);
  require(incomplete.fields.size() == 1 &&
              !incomplete.fields.first().superseded &&
              incomplete.flags.contains("ambiguous_number"),
          "Incomplete correction");
  require(interpret("turn left heading", context)
              .flags.contains("unparsed_instruction"),
          "Missing value");
  const auto noFix = interpret("Descend via the", context);
  require(noFix.fields.isEmpty() && noFix.flags.contains("unresolved_fix"),
          "Partial route");
}
void testLocalEvidence() {
  Context context;
  context.facility = "N90";
  context.airport = "KBDR";
  context.aircraft = {{"", "JBU614", {}}};
  loadLocalData(context, {});
  const auto foreign = interpret(
      "36L South Florida Approach, good evening, the ICAO code is 300.",
      context);
  require(foreign.flags.contains("facility_mismatch") &&
              foreign.summary().contains("New York Approach") &&
              !foreign.summary().contains("300"),
          "Flag foreign greeting without guessing pressure");
  for (const auto& text : {"36HF New York Approach, good evening",
                           "JetBlue 614 Newark Approach good evening",
                           "Contact South Florida Approach, good evening",
                           "Cleared visual approach good evening"})
    require(interpret(text, context).facilityNotice.isEmpty(),
            "Local or transfer");
  const QString raw = "Boeing 614, you can approach, you up?";
  const auto wrong = interpret(raw, context);
  require(wrong.fields.size() == 1 && wrong.fields.first().value == "JBU614" &&
              wrong.fields.first().flags.contains("radar_correction") &&
              wrong.displayText(raw, raw) ==
                  "JetBlue 614, you can approach, you up?" &&
              interpret(raw, {}).fields.first().value == "BOE614",
          "Correct display while preserving literal telephony");
  require(!hint("Boeing 614", context).contains("BOE614"),
          "No dictionary-only radar hint");
  context.aircraft.first().plan = "UAL777";
  require(interpret(raw, context).displayText(raw, raw) == raw,
          "Conflicting plan");
  context.aircraft.first().plan.clear();
  context.aircraft.append({"", "AAL614", {}});
  require(interpret("Boeing 614", context).summary().isEmpty(),
          "Ambiguous number");
  context.aircraft.append({"", "BOE614", {}});
  require(interpret("Boeing 614", context).summary() == "BOE614",
          "Confirmed operator wins");
}
void testSnapshotCorrections() {
  Context context;
  context.aircraft = {{"", "MXY1411", {}},
                      {"", "DLH411", {}},
                      {"", "EJA312", {}},
                      {"", "JBU614", {}}};
  require(interpret("MXY1411, turn left", context).replacementCallsign ==
              "Moxy 1411",
          "Expand radar designator");
  const auto partial = interpret("Q411, turn left heading 300", context);
  require(partial.replacementCallsign.isEmpty() &&
              partial.summary().contains("Moxy 1411 (MXY1411)") &&
              partial.summary().contains("Lufthansa 411 (DLH411)") &&
              !partial.summary().contains("Q411"),
          "Partial operator is ambiguous");
  const QString raw = "Jetstar 3812, Newark Approach";
  for (const auto& text : {raw, QString("Jet 3812, Newark Approach")})
    require(interpret(text, context).displayText(text, text) ==
                "Execjet 312, Newark Approach",
            "Related operator and inserted digit");
  require(interpret("United 3812", context).replacementCallsign.isEmpty(),
          "Unrelated operator");
  const QString bare = "614, New York Approach, descend to 18,400";
  const auto parsed = interpret(bare, context);
  require(parsed.displayText(bare, bare) ==
                  "JetBlue 614, New York Approach, descend to 18,400" &&
              altitudeReading(parsed, true) == "descend 18400 ft",
          "Expand bare flight without altering altitude");
  require(altitudeReading(interpret("descend maintaining 4000", context),
                          false) == "descend 4000 ft" &&
              altitudeReading(
                  interpret("descend to 4000 climb to 6000", context), false)
                  .isEmpty(),
          "Single retry altitude");
  context.allowDisplayCorrections = false;
  require(interpret(raw, context).replacementCallsign.isEmpty(),
          "Literal review");
  context.allowDisplayCorrections = true;
  context.aircraft.append({"", "JBU382", {}});
  require(interpret(raw, context).replacementCallsign.isEmpty(),
          "Two matching operator fragments");
  context.aircraft.last().broadcast = "JST3812";
  require(interpret(raw, context).summary() == "JST3812",
          "Exact identity wins");
}
void testFlightLevelCheck() {
  Context context;
  context.airport = "KJFK";
  const QString raw = "Delta 1324, flight level is 040, maintain 5000.";
  const auto parsed = interpret(raw, context);
  require(parsed.summary().contains("below FL180") &&
              !parsed.summary().contains("FL040") &&
              parsed.summary().contains("5000") &&
              !parsed.summary().contains("heading"),
          "Reject low level without inventing heading");
  require(interpret("FL040", context).summary().contains("below FL180") &&
              interpret("flight level 180", context).summary() == "FL180",
          "Level threshold");
  context.airport = "EGLL";
  require(!interpret(raw, context).summary().contains("below FL180"),
          "US scope");
  const auto check = headingCheck(raw, false);
  require(
      check == "040 5000" &&
          headingCheck("flooding is 0.40, maintain 5000", false) == check &&
          headingCheck("heading is 040, maintain 5000", true) == check &&
          headingCheck("heading 040, maintain 6000", true) != check &&
          headingCheck("flight level is 040, maintain 5000", true).isEmpty() &&
          headingCheck("heading [unintelligible], maintain 5000", true)
              .isEmpty() &&
          headingCheck("FL240, maintain 5000", false).isEmpty(),
      "Require matching explicit heading and altitude");
}
void testDiscretion() {
  Context ctx;
  ctx.facility = "N90";
  ctx.airport = "KJFK";
  loadLocalData(ctx, {});
  const QString exchange =
      "JetBlue 1936, expect moderate turbulence over Cameron if you're not in "
      "it already, and speed is your discretion. Speed is your discretion, and "
      "copy that, JetBlue 1936.";
  bool inferred = false;
  auto show = [&](const QString& text) {
    return verifiedCaption(text, interpret(text, ctx), text, ctx, &inferred);
  };
  require(show(exchange) ==
                  "JetBlue 1936, expect moderate turbulence over CAMRN if "
                  "you're not in it already, and speed at your discretion. "
                  "Speed at our discretion, and copy that, JetBlue 1936." &&
              inferred,
          "JFK combined instruction and readback");
  require(show("Cameron, direct Cameron") == "Cameron, direct CAMRN",
          "Only the cued fix is eligible");
  require(show("passing Cameron") == "passing CAMRN", "Passing fix");
  require(show("over [unintelligible]") == "over [unintelligible]",
          "Withheld fix");
  require(show("over Comerun") == "over Comerun", "Ambiguous vowels");
  ctx.coordinationFixes.append("CMRON");
  require(show("over Cameron") == "over Cameron", "Competing spelling");
  ctx = {};
  require(show("over Cameron") == "over Cameron", "No local fix");
  require(show("Speed your discretion, JetBlue 1936.") ==
                  "Speed at your discretion, JetBlue 1936." &&
              !inferred,
          "No prior");
  const QString descent = "JetBlue 1936, descent to maintain 2000.";
  require(
      show(descent) == "JetBlue 1936, descend and maintain 2000." &&
          altitudeReading(interpret(descent, ctx), false) == "descend 2000 ft",
      "Normalize descent clearance");
  require(show("Descent to maintain four thousand.") ==
              "Descend and maintain four thousand.",
          "Spoken altitude");
  require(show("Descend to 4000") == "Descend to 4000" &&
              show("Rate of descent to maintain 2000") ==
                  "Rate of descent to maintain 2000" &&
              show("Descent to maintain [unintelligible]") ==
                  "Descent to maintain [unintelligible]",
          "Keep unrelated or masked descent wording");
  const QString hidden = "JetBlue 1936, descent to maintain [unintelligible].";
  require(
      verifiedCaption(descent, interpret(descent, ctx), hidden, ctx) == hidden,
      "No masked altitude restoration");
  Segment prior{};
  prior.voted = "JetBlue 1936, speed at your discretion.";
  remember(ctx, prior, 2000);
  require(show("Speed your discretion, JetBlue 1936.") ==
                  "Speed at our discretion, JetBlue 1936." &&
              inferred,
          "Matched readback");
  require(show("Speed your discretion, JetBlue 1937.") ==
                  "Speed at your discretion, JetBlue 1937." &&
              !inferred,
          "Other aircraft");
  require(show("Speed [unintelligible] discretion, JetBlue 1936.") ==
              "Speed [unintelligible] discretion, JetBlue 1936.",
          "Masked pronoun");
  remember(ctx, prior, 20000);
  require(show("Speed your discretion, JetBlue 1936.") ==
                  "Speed at your discretion, JetBlue 1936." &&
              !inferred,
          "Stale exchange");
}
void testCoordination() {
  Context context;
  context.facility = "N90";
  context.airport = "KBDR";
  context.aircraft = {{"", "JSX881", {}}};
  loadLocalData(context, {});
  require(context.coordinationFixes.contains("GWENY"), "N90 coordination fix");
  const QString raw =
      "United 81, cross Deer Park 15000 and Gwennie, maintain 11000";
  const auto parsed = interpret(raw, context);
  require(parsed.fields.size() == 4 && parsed.fields[0].value == "JSX881" &&
              parsed.fields[1].value == "DEER PARK" &&
              parsed.fields[2].value == "GWENY" &&
              parsed.fields[2].flags.contains("inferred_fix") &&
              parsed.fields[3].value == "11000" &&
              parsed.displayText(raw, raw) ==
                  "BigStripe 881, cross Deer Park 15000 and GWENY, maintain "
                  "11000",
          "Restore collapsed leading digit only in the display");
  const QString masked = "[unintelligible] 81, cross Deer Park";
  require(parsed.displayText(raw, masked) == masked, "Keep masked operator");
  require(parsed.displayText(raw, "United 81, [unintelligible]") ==
              "BigStripe 881, [unintelligible]",
          "Keep unrelated mask");
  const QString spaced = "  United   eighty one, hello";
  require(interpret(spaced, context)
                  .displayText(spaced, "United eighty one, hello") ==
              "BigStripe 881, hello",
          "Caption whitespace and spoken digits");
  require(interpret("eight eighty one, New York Approach", context)
              .summary()
              .contains("JSX881"),
          "Spoken group flight number");
  require(interpret("at Gwenny uh maintain 11000", context)
              .summary()
              .contains("GWENY"),
          "AT fix");
  require(interpret("and Gwennie, I'm maintaining 11000", context)
              .summary()
              .contains("GWENY"),
          "Maintaining at fix");
  require(interpret("and then maintain 11000", context).fields.size() == 1,
          "No filler fix");
  require(
      interpret("and [unintelligible] maintain 11000", context).fields.size() ==
          1,
      "Masked fix");
  require(interpret("United 82", context).replacementCallsign.isEmpty(),
          "Different digits");
  context.aircraft.append({"", "DAL481", {}});
  require(interpret("United 81", context).replacementCallsign.isEmpty(),
          "Ambiguous suffix");
  context.aircraft.last().broadcast = "UAL81";
  require(interpret("United 81", context).replacementCallsign.isEmpty(),
          "Exact radar match");
  const QString fix = "Gwennie, cross Gwennie at 11000.";
  require(interpret(fix, context).displayText(fix, fix) ==
              "Gwennie, cross GWENY at 11000.",
          "Only replace the fix span");
  const QString hidden = "Gwennie, cross [unintelligible] at 11000.";
  require(interpret(fix, context).displayText(fix, hidden) == hidden,
          "Keep withheld fix");
  require(interpret(fix, {}).displayText(fix, fix) == fix, "No local data");
  const QString runway = "Direct Gwennie runway 22";
  require(interpret(runway, context).displayText(runway, runway) == runway,
          "Runway blocks unrelated coordination fix");
  const QString unknown = "Gwennie, good evening.";
  require(interpret(unknown, context).displayText(unknown, unknown) == unknown,
          "No fix cue");
  context.coordinationFixes.append("GWENI");
  require(interpret(fix, context).displayText(fix, fix) == fix,
          "Ambiguous fix must stay literal");
  require(!interpret("and Gwennie maintain 11000", context)
               .summary()
               .contains("GWENY"),
          "Ambiguous coordination spelling");
}
void testContext() {
  Context context;
  context.aircraft = {{"UAL4510", "UAL4510", {}}};
  context.airport = "KIAH";
  context.frequencies = {"119.1"};
  loadLocalData(context, {});
  auto result = interpret(
      "4510 direct Jelly cleared I L S approach runway eight right contact "
      "tower one one niner point one",
      context);
  require(result.fields.size() == 5, "Call, fix, approach, runway, frequency");
  require(result.fields[0].flags.contains("inferred_operator"),
          "Inferred callsign");
  require(result.fields[1].value == "JELLI" &&
              result.fields[1].flags.contains("inferred_fix"),
          "Fix");
  require(result.fields[3].value == "08R" &&
              result.fields[3].evidence.contains("CIFP"),
          "Runway");
  require(result.fields[4].value == "119.1" &&
              result.fields[4].evidence.contains("catalogue"),
          "Frequency");
  context.aircraft.append({"DAL4510", "DAL4510", {}});
  require(interpret("4510", context).flags.contains("ambiguous_callsign"),
          "Conflicting flights");
  auto weak = interpret(
      "heading 400", context,
      {{1, "heading", 1, 0, 0, 100}, {2, " 400", 0.01f, -4, 100, 200}}, 0.9f);
  require(weak.flags.contains("possible_silence") &&
              weak.fields.first().flags.contains("weak_audio") &&
              weak.fields.first().flags.contains("check_value"),
          "Questionable value");
}
}  // namespace
int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  try {
    testSpeedVotes();
    testPositionContext();
    testFacilityReply();
    testRadioCoverage();
    testBeamRanking();
    testApproachCaption();
    testCaptions();
    testInstructions();
    testPhraseology();
    testEdits();
    testBoundaryCases();
    testLocalEvidence();
    testSnapshotCorrections();
    testFlightLevelCheck();
    testDiscretion();
    testCoordination();
    testContext();
  } catch (const std::exception& e) {
    qCritical() << e.what();
    return 1;
  }
}
