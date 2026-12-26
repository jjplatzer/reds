#pragma once
#include <QList>
#include <QString>
#include <atomic>
#include <memory>

#include "interpretation.h"
struct whisper_context;
namespace stars::stt {
struct Segment {
  qint64 begin, end;
  QString text;
  QString raw;
  float no_speech{};
  QList<Token> tokens;
  Interpretation interpretation;
};
struct Result {
  QList<Segment> segments;
  QString error;
};

// One worker owns the decoder and reuses its buffers across independent
// windows.
class Engine {
 public:
  Engine();
  ~Engine();
  Result decode(const QString& model, const QByteArray& pcm, int rate,
                std::atomic_bool& stop, const Context& context = {},
                float strength = 0, float opener = 0);

 private:
  std::unique_ptr<whisper_context, void (*)(whisper_context*)> context_;
  QString path_;
};
}  // namespace stars::stt
