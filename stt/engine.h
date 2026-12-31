#pragma once
#include <QList>
#include <QString>
#include <atomic>
#include <memory>

#include "interpretation.h"

namespace stars::stt {
struct Segment {
  qint64 begin, end;
  QString text;
  QString raw;
  float no_speech{};
  QList<Token> tokens;
  Interpretation interpretation;
  QString approachAlternative;
  QStringList radioAlternatives;
  int pathCount{}, selectedRank{};
  QString voted;
  int speedPasses{};
};
struct Result {
  QList<Segment> segments;
  QString error;
};

QByteArray stretchSpeech(const QByteArray& pcm, int rate, double speed);

// One worker owns the decoder and reuses its buffers across independent
// windows.
class Engine {
 public:
  Engine();
  ~Engine();
  Result decode(const QString& model, const QByteArray& pcm, int rate,
                std::atomic_bool& stop, const Context& context = {});

 private:
  Result decodeOnce(const QString& model, const QByteArray& pcm, int rate,
                    std::atomic_bool& stop, const Context& context);
  struct Decoder;
  std::unique_ptr<Decoder> decoder_;
  QString path_;
};
}  // namespace stars::stt
