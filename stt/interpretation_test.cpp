#include "interpretation.h"

#include <QCoreApplication>
#include <QDebug>
#include <stdexcept>

namespace {
using namespace stars::stt;

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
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
    testCaptions();
    testInstructions();
    testEdits();
    testBoundaryCases();
    testContext();
  } catch (const std::exception& e) {
    qCritical() << e.what();
    return 1;
  }
}
