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

#include "engine.h"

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
  QMap<QString, Aircraft> tracks;
  for (const auto& item : data["traffic"].toArray()) {
    const auto row = item.toObject();
    auto& plane = tracks[row["address"].toString()];
    auto& id = row["source"] == "TAIS" ? plane.plan : plane.broadcast;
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

QJsonArray diagnostics(const Result& result) {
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
    rows.append(QJsonObject{{"raw", segment.raw},
                            {"noSpeech", segment.no_speech},
                            {"tokens", tokens},
                            {"hint", segment.suggestion}});
  }
  return rows;
}
}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  app.setApplicationName("STARS");
  if (argc < 3) return 1;
  stars::stt::Engine engine;
  std::atomic_bool stop{false};
  const bool contextual = qEnvironmentVariableIsSet("REDS_WHISPER_BOOST") ||
                          qEnvironmentVariableIsSet("REDS_WHISPER_OPENER");
  bool ok = false;
  const auto strength =
      qEnvironmentVariable("REDS_WHISPER_BOOST", "0").toFloat(&ok);
  if (!ok) return 1;
  const auto opener =
      qEnvironmentVariable("REDS_WHISPER_OPENER", "0").toFloat(&ok);
  if (!ok) return 1;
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
    auto result = engine.decode(app.arguments()[1], pcm, 16000, stop, context,
                                strength, opener);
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
                                  {"diagnostics", diagnostics(result)},
                                  {"startMs", context.start_ms},
                                  {"strength", strength},
                                  {"opener", opener},
                                  {"candidates", candidates}})
            .toJson(QJsonDocument::Compact);
    std::puts(json.constData());
    std::fflush(stdout);
  }
}
