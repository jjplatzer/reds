#pragma once
#include <QFutureWatcher>
#include <QMap>
#include <QObject>
#include <memory>

#include "stt/engine.h"

class QPushButton;
class QLabel;
class QVBoxLayout;

namespace stars {
class STARSPane;
}
namespace stars::ui {
class AtcAudio;
struct AtcClip;
struct Transmission {
  qint64 begin, end;
  qint64 inputBegin, inputEnd;
};
QList<Transmission> transmissions(const AtcClip& clip);

// Owned by the recording panel. Playback is independent of model availability.
class Transcript final : public QObject {
 public:
  Transcript(AtcAudio& audio, QVBoxLayout* box, QPushButton* button,
             const STARSPane* scope);
  ~Transcript() override;

 private:
  stt::Context capture(qint64 start, qint64 end) const;
  const STARSPane* scope_;
  int offset_{};
  void update();
  void reset();
  void show(const QString& text, const QString& detail = {});
  void start();
  AtcAudio& audio_;
  QLabel* label_;
  QPushButton* button_;
  QString model_;
  QByteArray pcm_;
  QList<Transmission> ranges_;
  QFutureWatcher<stt::Result> job_;
  std::shared_ptr<std::atomic_bool> cancel_;
  qint64 pending_{};
  QMap<qint64, QList<stt::Segment>> windows_;
};
}  // namespace stars::ui
