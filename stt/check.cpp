#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

#include "engine.h"

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  if (argc < 3) return 1;
  stars::stt::Engine engine;
  std::atomic_bool stop{false};
  for (int i = 2; i < argc; ++i) {
    QFile f(app.arguments()[i]);
    if (!f.open(QIODevice::ReadOnly)) return 1;
    const auto pcm = f.read(960001);
    QElapsedTimer timer;
    timer.start();
    auto result = engine.decode(app.arguments()[1], pcm, 16000, stop);
    if (!result.error.isEmpty()) {
      qCritical() << result.error;
      return 1;
    }
    QJsonArray rows;
    for (const auto& segment : result.segments)
      rows.append(QJsonArray{segment.begin, segment.end, segment.text});
    const auto json = QJsonDocument(QJsonObject{{"path", f.fileName()},
                                                {"elapsedMs", timer.elapsed()},
                                                {"segments", rows}})
                          .toJson(QJsonDocument::Compact);
    std::puts(json.constData());
  }
}
