#include "atcaudio.h"

#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#endif

#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTimeZone>
#include <QtConcurrentRun>
#include <algorithm>
#include <array>

#include "playback.h"

namespace stars::ui {
std::optional<qint64> AtcClip::start(const QString& path) {
  static const QRegularExpression suffix(
      R"(-([A-Za-z]{3}-\d{2}-\d{4}-\d{4})Z(?: \(\d+\))?\.mp3$)",
      QRegularExpression::CaseInsensitiveOption);
  const auto stamp = suffix.match(QFileInfo(path).fileName()).captured(1);
  const auto date = QLocale::c().toDate(stamp.left(11), "MMM-dd-yyyy");
  const auto time = QTime::fromString(stamp.right(4), "hhmm");
  if (!date.isValid() || !time.isValid() || time.minute() % 30 != 0)
    return std::nullopt;
  return QDateTime(date, time, QTimeZone::utc()).toMSecsSinceEpoch();
}

bool AtcClip::covers(qint64 ms) const {
  return ms >= startMs && ms - startMs < pcm.size() / (2 * rate / 1000);
}

AtcClip AtcClip::decode(const QString& path) {
  AtcClip result;
  result.error = QObject::tr("Could not decode this LiveATC MP3.");
#ifdef __APPLE__
  const auto startMs = start(path);
  if (!startMs) return result;
  const auto bytes = QFile::encodeName(path);
  const auto url = CFURLCreateFromFileSystemRepresentation(
      nullptr, reinterpret_cast<const UInt8*>(bytes.constData()), bytes.size(),
      false);
  if (!url) return result;
  const auto release = qScopeGuard([&] { CFRelease(url); });
  ExtAudioFileRef file{};
  if (ExtAudioFileOpenURL(url, &file)) return result;
  const auto close = qScopeGuard([&] { ExtAudioFileDispose(file); });
  // Bound memory to one 30-minute UTC slot of mono voice audio (28.8 MB).
  const AudioStreamBasicDescription format{rate,
                                           kAudioFormatLinearPCM,
                                           kLinearPCMFormatFlagIsSignedInteger |
                                               kLinearPCMFormatFlagIsPacked |
                                               kAudioFormatFlagsNativeEndian,
                                           2,
                                           1,
                                           2,
                                           1,
                                           16,
                                           0};
  if (ExtAudioFileSetProperty(file, kExtAudioFileProperty_ClientDataFormat,
                              sizeof(format), &format))
    return result;
  constexpr int limit = 1800 * rate;
  QByteArray pcm;
  pcm.reserve(2 * limit);
  QByteArray peaks;
  peaks.reserve(180000);
  int peak = 0;
  std::array<qint16, 4096> samples;
  while (pcm.size() < 2 * limit) {
    UInt32 count = std::min<int>(samples.size(), limit - pcm.size() / 2);
    AudioBufferList buffers{1, {{1, UInt32(sizeof(samples)), samples.data()}}};
    if (ExtAudioFileRead(file, &count, &buffers)) return result;
    if (!count) break;
    const auto offset = pcm.size() / 2;
    pcm.append(reinterpret_cast<const char*>(samples.data()), count * 2);
    for (UInt32 i = 0; i < count; ++i) {
      peak = std::max(peak, std::abs(int(samples[i])));
      if ((offset + i + 1) % (rate / 100) == 0) {
        peaks.append(char(std::min(255, peak / 128)));
        peak = 0;
      }
    }
  }
  if (peaks.isEmpty()) return result;
  result = {*startMs, std::move(pcm), std::move(peaks), {}};
#else
  Q_UNUSED(path);
  result.error = QObject::tr("MP3 decoding requires macOS.");
#endif
  return result;
}

AtcAudio::AtcAudio() {
  connect(&decoder_, &QFutureWatcher<AtcClip>::finished, this, [this] {
    auto decoded = decoder_.future().takeResult();
    if (!preparing_) return;
    preparing_ = false;
    message_ = decoded.error;
    if (message_.isEmpty() && !decoded.covers(position_))
      message_ = tr("The recording ends before this playback position.");
    if (message_.isEmpty()) clip_ = std::move(decoded);
    emit changed();
  });
}

AtcAudio::~AtcAudio() {
  if (stream_) SDL_DestroyAudioStream(stream_);
  if (initialized_) SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void AtcAudio::stop() {
  if (queuedEnd_) SDL_ClearAudioStream(stream_);
  queuedEnd_ = 0;
}

void AtcAudio::clear() {
  stop();
  preparing_ = false;
  clip_ = {};
  title_.clear();
  mount_.clear();
  message_.clear();
  emit changed();
}

void AtcAudio::select(Playback& playback, const QString& id,
                      const QString& label) {
  clear();
  pause(playback);
  title_ = label;
  if (playback.selected())
    mount_ = id;
  else
    message_ = tr("Load radar playback first, then select a feed.");
  emit changed();
}

void AtcAudio::pause(Playback& playback) {
  const auto now = QDateTime::currentSecsSinceEpoch();
  if (playback.playing()) playback.toggle(now);
  position_ = playback.currentMs(now);
  stop();
  emit changed();
}

void AtcAudio::load(const QString& path, Playback& playback) {
  if (mount_.isEmpty() || preparing_) return;
  pause(playback);
  const auto start = AtcClip::start(path);
  if (!start || position_ < *start || position_ - *start >= 1800000) {
    message_ =
        tr("Choose the matching UTC half-hour with its original LiveATC "
           "filename.");
  } else if (decoder_.isRunning()) {
    message_ = tr("Previous recording still closing. Please retry.");
  } else {
    clip_ = {};
    preparing_ = true;
    message_ = tr("Preparing recording…");
    decoder_.setFuture(QtConcurrent::run(&AtcClip::decode, path));
  }
  emit changed();
}

void AtcAudio::toggleMute() {
  muted_ = !muted_;
  if (muted_) stop();
  emit changed();
}

void AtcAudio::sync(qint64 ms, bool playing) {
  const bool repaint = position_ / 33 != ms / 33;
  const bool newSlot = position_ / 1800000 != ms / 1800000;
  position_ = ms;
  if (newSlot && !mount_.isEmpty()) emit changed();
  if (clip_.pcm.isEmpty()) return;
  if (repaint) emit moved();
  if (!playing || muted_ || !clip_.covers(ms)) {
    stop();
    return;
  }
  if (!stream_) {
    const SDL_AudioSpec format{SDL_AUDIO_S16, 1, AtcClip::rate};
    if (!initialized_) initialized_ = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (initialized_)
      stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,
                                          &format, nullptr, nullptr);
    if (!stream_ || !SDL_ResumeAudioStreamDevice(stream_)) {
      if (stream_) SDL_DestroyAudioStream(stream_);
      stream_ = nullptr;
      message_ = tr("ATC audio unavailable.");
      clip_ = {};
      emit changed();
      return;
    }
  }
  // Estimate the stream head from unconsumed source bytes. Drop stale audio
  // on seeks or stalls instead of letting the audio clock drive playback.
  constexpr int bytesPerMs = AtcClip::rate * 2 / 1000;
  const int offset = int(ms - clip_.startMs) * bytesPerMs;
  const int queued = SDL_GetAudioStreamQueued(stream_);
  if (!queued || std::abs(queuedEnd_ - queued - offset) > 60 * bytesPerMs) {
    stop();
    queuedEnd_ = offset;
  }
  const int end = std::min<int>(clip_.pcm.size(), offset + 150 * bytesPerMs);
  if (end > queuedEnd_) {
    if (SDL_PutAudioStreamData(stream_, clip_.pcm.constData() + queuedEnd_,
                               end - queuedEnd_))
      queuedEnd_ = end;
    else {
      stop();
      clip_ = {};
      message_ = tr("ATC audio output failed.");
      emit changed();
    }
  }
}
}  // namespace stars::ui
