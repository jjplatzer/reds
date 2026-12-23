#pragma once

#include <SDL3/SDL.h>

#include <QFutureWatcher>
#include <QObject>
#include <optional>

namespace stars::ui {
class Playback;

struct AtcClip {
  static constexpr int rate = 8000;
  qint64 startMs{};
  QByteArray pcm;
  QByteArray peaks;  // One unsigned peak per 10 ms.
  QString error;
  bool covers(qint64 ms) const;
  static std::optional<qint64> start(const QString& path);
  static AtcClip decode(const QString& path);
};

// Each radar pane owns its audio even while the search dialog is closed.
class AtcAudio : public QObject {
  Q_OBJECT
 public:
  AtcAudio();
  ~AtcAudio() override;
  void pause(Playback& playback);
  void select(Playback& playback, const QString& id, const QString& label);
  void clear();
  void load(const QString& path, Playback& playback);
  void sync(qint64 ms, bool playing);
  void toggleMute();
  bool muted() const { return muted_; }
  bool preparing() const { return preparing_; }
  const QString& mount() const { return mount_; }
  const QString& title() const { return title_; }
  const QString& message() const { return message_; }
  const AtcClip& clip() const { return clip_; }
  qint64 position() const { return position_; }
 signals:
  void changed();
  void moved();
  void playRequested();

 private:
  void stop();
  QString mount_, title_, message_;
  AtcClip clip_;
  QFutureWatcher<AtcClip> decoder_;
  SDL_AudioStream* stream_{};
  bool muted_{}, preparing_{}, initialized_{};
  qint64 position_{};
  int queuedEnd_{};
};
}  // namespace stars::ui
