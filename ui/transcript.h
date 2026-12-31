#pragma once
#include <QFutureWatcher>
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
class Playback;
struct CaptionCache;
struct AtcClip;
struct Transmission {
  qint64 begin, end;
  qint64 inputBegin, inputEnd;
};
// Milliseconds relative to the 8 kHz mono input, or -1 if ambiguous.
qint64 speakerChange(QByteArrayView pcm, const QString& caption);
QList<Transmission> transmissions(const AtcClip& clip);

// Owned by the recording panel. Playback is independent of model availability.
class Transcript final : public QObject {
 public:
  Transcript(AtcAudio& audio, Playback& playback, QVBoxLayout* box,
             QPushButton* button, const STARSPane* scope);
  ~Transcript() override;

 private:
  stt::Context capture(qint64 start, qint64 end) const;
  const STARSPane* scope_;
  Playback& playback_;
  void update();
  void reset();
  void show(const QString& text, const QString& detail = {});
  void start();
  AtcAudio& audio_;
  QLabel* progress_;
  QLabel* label_;
  QPushButton* button_;
  QString model_;
  QByteArray pcm_;
  QList<Transmission> ranges_;
  struct Prepared {
    stt::Result result;
    stt::Context local;
    qint64 change;
  };
  QFutureWatcher<Prepared> job_;
  qint64 displayed_ = -1;
  bool displayedTraffic_ = false;
  bool displayedReply_ = false;
  std::shared_ptr<std::atomic_bool> cancel_;
  qint64 pending_{};
  std::shared_ptr<CaptionCache> cache_;
  qsizetype next_{};
  void prepare(qsizetype index);
};
}  // namespace stars::ui
