#pragma once

#include <SDL3/SDL.h>

#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <memory>
#include <optional>

namespace stars::ui {
class Playback;
struct CaptionCache;

struct WaveLevel {
  qint16 low{}, high{};
  quint32 power{};  // Mean square of the signed PCM samples.
};

struct AtcClip {
  static constexpr int rate = 8000, bytesPerMs = rate * 2 / 1000;
  static constexpr qint64 slot = 1800000;
  qint64 startMs{};
  QByteArray pcm;
  QList<WaveLevel> levels;  // One block per 10 ms.
  QString error;
  int correction{};
  bool aligned{};
  // UI-thread cache follows this recording across dialog reopenings.
  mutable std::shared_ptr<CaptionCache> captions{};
  bool covers(qint64 ms) const;
  static std::optional<qint64> start(const QString& path);
  static AtcClip decode(const QString& path);
  static std::optional<int> alignment(const QByteArray& first,
                                      const QByteArray& second);
};

// Each radar pane owns its audio even while the search dialog is closed.
class AtcAudio : public QObject {
  Q_OBJECT
 public:
  explicit AtcAudio(QString directory = {});
  ~AtcAudio() override;
  void pause(Playback& playback);
  void select(Playback& playback, const QString& id, const QString& label,
              const QString& airport = {});
  void clear();
  void load(const QString& path, Playback& playback);
  void sync(qint64 ms, bool playing);
  void toggleMute();
  bool muted() const { return muted_; }
  bool decoding() const { return pending_ != 0; }
  bool preparing() const { return pending_ && pending_ == slot_; }
  const QString& mount() const { return mount_; }
  const QString& airport() const { return airport_; }
  const QString& title() const { return title_; }
  const QString& message() const { return message_; }
  const AtcClip& clip() const { return clip_; }
  const AtcClip& next() const { return next_; }
  qint64 position() const { return position_; }
  int offset() const { return offset_; }
  void setOffset(int ms);
  qint64 requestedSlot() const;
  QUrl archiveUrl() const;
  bool covered() const;
  WaveLevel level(qint64 from, qint64 to) const;
 signals:
  void changed();
  void moved();
  void playRequested();
  void archiveRequested();

 private:
  void stop();
  void scan();
  bool matchesRecording(const QString& fileName, qint64 target) const;
  void prepare(const QString& path, qint64 slot);
  qint64 handoff() const;
  QString airport_, mount_, title_, message_, downloads_, directory_, prefix_,
      manual_, failed_;
  AtcClip clip_, next_;
  QFutureWatcher<AtcClip> decoder_;
  QFileSystemWatcher watcher_;
  QTimer debounce_;
  SDL_AudioStream* stream_{};
  bool muted_{}, initialized_{};
  qint64 position_{}, slot_{}, pending_{}, queuedEnd_{};
  int offset_{};
};
}  // namespace stars::ui
