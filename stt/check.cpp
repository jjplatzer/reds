#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <cstdio>

#include "reranker.h"

namespace {
using namespace stars::stt;

bool readContext(const QFileInfo& clip, Context& context) {
  QFile file(clip.path() + "/" + clip.completeBaseName() + ".json");
  if (!file.open(QIODevice::ReadOnly)) return false;
  const auto data = QJsonDocument::fromJson(file.readAll()).object();
  const auto start =
      QDateTime::fromString(data["start"].toString(), Qt::ISODateWithMs);
  if (!start.isValid() || !data["traffic"].isArray()) return false;
  context.start_ms = start.toMSecsSinceEpoch();
  context.end_ms = context.start_ms + clip.size() / 32;
  context.airport = data["airport"].toString();
  context.facility = data["facility"].toString();
  context.selectedTcp = data["tcp"].toString();
  context.mount = data["mount_id"].toString();
  QMap<QString, Aircraft> tracks;
  for (const auto& item : data["traffic"].toArray()) {
    const auto row = item.toObject();
    auto& plane = tracks[row["address"].toString()];
    auto& id = row["source"] == "TAIS" ? plane.plan : plane.broadcast;
    if (row["source"] == "TAIS") {
      plane.owner = row["owner"].toString();
      plane.handoffPeer = row["handoffPeer"].toString();
      plane.pending = row["pending"].toBool();
    }
    const auto flight = row["flight"].toString();
    if (!id.isEmpty() && id != flight)
      id = "?";
    else
      id = flight;
    plane.position = {row["lon"].toDouble(), row["lat"].toDouble()};
    plane.track = row["track"].toDouble(-1);
  }
  context.aircraft = tracks.values();
  loadLocalData(context, QStandardPaths::writableLocation(
                             QStandardPaths::AppDataLocation) +
                             "/feeds.jsonl");
  return true;
}

QJsonObject describe(const Interpretation& parsed) {
  QJsonArray fields, words;
  for (const auto& w : parsed.words)
    words.append(QJsonArray{w.text, w.begin, w.end});
  for (const auto& f : parsed.fields)
    fields.append(
        QJsonObject{{"kind", kindName(f.kind)},
                    {"value", f.value},
                    {"unit", f.unit},
                    {"action", f.action},
                    {"begin", f.begin},
                    {"end", f.end},
                    {"superseded", f.superseded},
                    {"evidence", QJsonArray::fromStringList(f.evidence)},
                    {"flags", QJsonArray::fromStringList(f.flags)}});
  return {{"words", words},
          {"fields", fields},
          {"flags", QJsonArray::fromStringList(parsed.flags)},
          {"replacementCallsign", parsed.replacementCallsign},
          {"summary", parsed.summary()}};
}

// Reuse the decoder's original text and acoustic evidence, without model
// loading. Keep the saved hint alongside the new interpretation for comparison.
int replay(const QString& path) {
  QFile input(path);
  if (!input.open(QIODevice::ReadOnly)) return 1;
  while (!input.atEnd()) {
    auto row = QJsonDocument::fromJson(input.readLine()).object();
    const QFileInfo clip(row["path"].toString());
    Context context;
    if (!clip.isFile() || !readContext(clip, context) ||
        context.start_ms != row["startMs"].toInteger() ||
        !row["diagnostics"].isArray() ||
        row["diagnostics"].toArray().size() !=
            row["segments"].toArray().size()) {
      qCritical() << "Missing or mismatched context or diagnostics for"
                  << clip.fileName();
      return 1;
    }
    QJsonArray updated;
    for (const auto& v : row["diagnostics"].toArray()) {
      auto entry = v.toObject();
      if (!entry["raw"].isString() || !entry["tokens"].isArray()) return 1;
      QList<Token> tokens;
      for (const auto& item : entry["tokens"].toArray()) {
        const auto t = item.toObject();
        tokens.append({t["id"].toInt(), t["text"].toString().toUtf8(),
                       float(t["p"].toDouble()), float(t["plog"].toDouble()),
                       t["beginMs"].toInteger(), t["endMs"].toInteger()});
      }
      const auto raw = entry["raw"].toString();
      const auto silence = float(entry["noSpeech"].toDouble());
      context.allowDisplayCorrections =
          entry["allowCallsignCorrection"].toBool(true);
      const auto parsed = interpret(raw, context, tokens, silence);
      entry["interpretation"] = describe(parsed);
      const auto alternative = entry.value("approachAlternative").toString();
      const auto approach =
          approachCaption(parsed.displayText(raw, raw), context, alternative);
      entry["display"] = approach.text;
      const auto gated = entry["voted"].toString(
          tokens.isEmpty() ? raw : caption(raw, parsed, tokens));
      const auto shown = approachCaption(
          verifiedCaption(raw, parsed, gated, context), context, alternative);
      entry["captionDisplay"] = shown.text;
      entry["finalFix"] = shown.finalFix;
      if (context.usAirspace()) {
        entry["headingCheck"] = headingCheck(raw, false);
        entry["explicitHeading"] = headingCheck(raw, true);
      }
      if (!tokens.isEmpty()) {
        QJsonObject captions;
        for (const float threshold :
             {0.05f, 0.1f, kCaptionThreshold, 0.3f, 0.4f})
          captions[QString::number(threshold)] =
              caption(raw, parsed, tokens, threshold);
        entry["captions"] = captions;
      }
      entry["literal"] = describe(interpret(raw, {}, tokens, silence));
      updated.append(entry);
    }
    row["diagnostics"] = updated;
    std::puts(QJsonDocument(row).toJson(QJsonDocument::Compact).constData());
  }
  return 0;
}

QJsonArray diagnostics(const Result& result, const Context& context) {
  QJsonArray rows;
  for (const auto& segment : result.segments) {
    QJsonArray tokens;
    for (const auto& t : segment.tokens) {
      tokens.append(QJsonObject{{"id", t.id},
                                {"text", QString::fromUtf8(t.bytes)},
                                {"p", t.probability},
                                {"plog", t.log_probability},
                                {"beginMs", t.begin},
                                {"endMs", t.end}});
    }
    const auto approach = approachCaption(
        segment.interpretation.displayText(segment.raw, segment.raw), context,
        segment.approachAlternative);
    const auto& gated = segment.voted;
    const auto shown = approachCaption(
        verifiedCaption(segment.raw, segment.interpretation, gated, context),
        context, segment.approachAlternative);
    rows.append(
        QJsonObject{{"raw", segment.raw},
                    {"display", approach.text},
                    {"approachAlternative", segment.approachAlternative},
                    {"pathCount", segment.pathCount},
                    {"selectedRank", segment.selectedRank},
                    {"voted", gated},
                    {"speedPasses", segment.speedPasses},
                    {"captionDisplay", shown.text},
                    {"finalFix", shown.finalFix},
                    {"noSpeech", segment.no_speech},
                    {"tokens", tokens},
                    {"hint", segment.interpretation.summary()},
                    {"interpretation", describe(segment.interpretation)}});
  }
  return rows;
}
}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  app.setApplicationName("STARS");
  if (argc < 3) return 1;
  if (argc == 3 && app.arguments()[1] == "--replay")
    return replay(app.arguments()[2]);
  stars::stt::Engine engine;
  std::atomic_bool stop{false};
  const bool contextual = qEnvironmentVariableIsSet("REDS_STT_CONTEXT");
  for (int i = 2; i < argc; ++i) {
    QFile f(app.arguments()[i]);
    if (!f.open(QIODevice::ReadOnly)) return 1;
    const auto pcm = f.read(960001);
    stars::stt::Context context;
    if (contextual && !readContext(QFileInfo(f), context)) {
      qCritical() << "Missing or invalid context for" << f.fileName();
      return 1;
    }
    QElapsedTimer timer;
    timer.start();
    auto result = engine.decode(app.arguments()[1], pcm, 16000, stop, context);
    if (!result.error.isEmpty()) {
      qCritical() << result.error;
      return 1;
    }
    const auto elapsed = timer.elapsed();
    QJsonArray rows;
    for (const auto& segment : result.segments)
      rows.append(QJsonArray{segment.begin, segment.end, segment.text});
    QJsonArray candidates;
    for (const auto& p : phrases(context))
      candidates.append(p.cue + " " + p.value);
    const auto json =
        QJsonDocument(QJsonObject{{"path", f.fileName()},
                                  {"elapsedMs", elapsed},
                                  {"segments", rows},
                                  {"diagnostics", diagnostics(result, context)},
                                  {"startMs", context.start_ms},
                                  {"candidates", candidates}})
            .toJson(QJsonDocument::Compact);
    std::puts(json.constData());
    std::fflush(stdout);
  }
}
