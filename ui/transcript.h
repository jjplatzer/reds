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

// Owned by the recording panel. Playback is independent of model availability.
class Transcript final : public QObject {
 public:
  Transcript(AtcAudio& audio, QVBoxLayout* box, QPushButton* button,
             const STARSPane* scope);
  ~Transcript() override;

 private:
  QString caption(const stt::Segment& segment);
  const STARSPane* scope_;
  qint64 captionStart_ = -1;
  QString caption_, raw_;
  void update();
  void reset();
  void show(const QString& text);
  void start();
  AtcAudio& audio_;
  QLabel* label_;
  QPushButton* button_;
  QString model_;
  QByteArray pcm_;
  QFutureWatcher<stt::Result> job_;
  std::shared_ptr<std::atomic_bool> cancel_;
  qint64 pending_{};
  QMap<qint64, QList<stt::Segment>> windows_;
};
}  // namespace stars::ui
