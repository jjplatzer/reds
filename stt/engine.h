#pragma once
#include <QList>
#include <QString>
#include <atomic>
#include <memory>

struct whisper_context;
namespace stars::stt {
struct Segment {
  qint64 begin, end;
  QString text;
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
                std::atomic_bool& stop);

 private:
  std::unique_ptr<whisper_context, void (*)(whisper_context*)> context_;
  QString path_;
};
}  // namespace stars::stt
