#include "atcaudio.h"

#ifdef __APPLE__
#include <AudioToolbox/AudioToolbox.h>
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTimeZone>
#include <QUrl>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <algorithm>
#include <array>
#include <utility>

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
  // Bound memory to 32 minutes including the archive overlap.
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
  constexpr int limit = 1920 * rate;
  QByteArray pcm;
  pcm.reserve(2 * limit);
  QList<WaveLevel> levels;
  levels.reserve(192000);
  WaveLevel block;
  quint64 squares = 0;
  std::array<qint16, 4096> samples;
  while (pcm.size() < 2 * limit) {
    UInt32 count = std::min<int>(samples.size(), limit - pcm.size() / 2);
    AudioBufferList buffers{1, {{1, UInt32(sizeof(samples)), samples.data()}}};
    if (ExtAudioFileRead(file, &count, &buffers)) return result;
    if (!count) break;
    const auto offset = pcm.size() / 2;
    pcm.append(reinterpret_cast<const char*>(samples.data()), count * 2);
    for (UInt32 i = 0; i < count; ++i) {
      block.low = std::min(block.low, samples[i]);
      block.high = std::max(block.high, samples[i]);
      squares += int(samples[i]) * samples[i];
      if ((offset + i + 1) % (rate / 100) == 0) {
        block.power = quint32(squares / (rate / 100));
        levels.push_back(block);
        block = {};
        squares = 0;
      }
    }
  }
  if (levels.empty()) return result;
  result = {*startMs, std::move(pcm), std::move(levels), {}};
#else
  Q_UNUSED(path);
  result.error = QObject::tr("MP3 decoding requires macOS.");
#endif
  return result;
}

// Some consecutive files contain the very same MP3 frames. Only trust two
// distinct, unique, non-quiet PCM matches separated by at least one second.
// Never infer a clock adjustment from file duration or a run of silence.
std::optional<int> AtcClip::alignment(const QByteArray& first,
                                      const QByteArray& second) {
  constexpr int window = 200 * bytesPerMs;
  std::optional<int> offset;
  int previous = -1;
  for (int i = 1000 * bytesPerMs;
       i + window <= second.size() && i < 110000 * bytesPerMs;
       i += 1000 * bytesPerMs) {
    const auto* samples =
        reinterpret_cast<const qint16*>(second.constData() + i);
    if (std::none_of(samples, samples + window / 2,
                     [](int v) { return std::abs(v) > 256; }))
      continue;
    const auto low = (slot - 10000) * bytesPerMs + i;
    if (low + window > first.size()) break;
    const auto area = QByteArrayView(first).sliced(
        low,
        std::min<qsizetype>(first.size() - low, 20000 * bytesPerMs + window));
    const auto pattern = QByteArrayView(second).sliced(i, window);
    const auto found = area.indexOf(pattern);
    if (found < 0 || found % bytesPerMs ||
        area.indexOf(pattern, found + 1) >= 0)
      continue;
    const int delta = int(found / bytesPerMs) - 10000;
    if (offset && *offset != delta) return std::nullopt;
    if (offset && pattern != QByteArrayView(second).sliced(previous, window))
      return delta;
    previous = i;
    offset = delta;
  }
  return std::nullopt;
}

namespace {
QString key(QStringView mount, const QString& field) {
  return "liveatc/" + QString::fromLatin1(mount.toString().toUtf8().toHex()) +
         "/" + field;
}
QString stamp(qint64 slot) {
  return QLocale::c().toString(
             QDateTime::fromMSecsSinceEpoch(slot, QTimeZone::utc()),
             "MMM-dd-yyyy-hhmm") +
         "Z";
}
QString fingerprint(const QFileInfo& f) {
  return f.filePath() + "|" + QString::number(f.size()) + "|" +
         QString::number(f.lastModified().toMSecsSinceEpoch());
}
}  // namespace

AtcAudio::AtcAudio(QString directory)
    : downloads_(directory.isEmpty() ? QStandardPaths::writableLocation(
                                           QStandardPaths::DownloadLocation)
                                     : directory) {
  debounce_.setSingleShot(true);
  debounce_.setInterval(750);
  connect(&watcher_, &QFileSystemWatcher::directoryChanged, this,
          [this] { debounce_.start(); });
  connect(&debounce_, &QTimer::timeout, this, &AtcAudio::scan);
  connect(&decoder_, &QFutureWatcher<AtcClip>::finished, this, [this] {
    auto decoded = decoder_.future().takeResult();
    const auto target = std::exchange(pending_, 0);
    if (target && (target == slot_ || target == slot_ + AtcClip::slot)) {
      if (!decoded.error.isEmpty()) {
        if (target == slot_) message_ = decoded.error;
      } else {
        if (!manual_.isEmpty()) {
          const QFileInfo f(manual_);
          directory_ = f.absolutePath();
          prefix_ = f.fileName().left(f.fileName().lastIndexOf(
              "-" + stamp(target), -1, Qt::CaseInsensitive));
          if (!watcher_.directories().contains(directory_))
            watcher_.addPath(directory_);
          if (!prefix_.isEmpty() && target == slot_)
            QSettings("REDS", "ATC Communications")
                .setValue(key(mount_, "prefix"), prefix_);
        }
        (target == slot_ ? clip_ : next_) = std::move(decoded);
        failed_.clear();
        message_.clear();
      }
    }
    manual_.clear();
    scan();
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
  debounce_.stop();
  if (!watcher_.directories().isEmpty())
    watcher_.removePaths(watcher_.directories());
  pending_ = 0;
  slot_ = 0;
  clip_ = {};
  next_ = {};
  failed_.clear();
  manual_.clear();
  title_.clear();
  airport_.clear();
  mount_.clear();
  message_.clear();
  emit changed();
}

void AtcAudio::select(Playback& playback, const QString& id,
                      const QString& label, const QString& airport) {
  clear();
  pause(playback);
  title_ = label;
  airport_ = airport;
  directory_ = downloads_;
  if (playback.selected()) {
    mount_ = id;
    offset_ = std::clamp(QSettings("REDS", "ATC Communications")
                             .value(key(id, "offset"))
                             .toInt(),
                         -60000, 60000);
    prefix_ = QSettings("REDS", "ATC Communications")
                  .value(key(id, "prefix"), QString(id).replace('_', '-'))
                  .toString();
    slot_ = (position_ + offset_) / AtcClip::slot * AtcClip::slot;
    scan();
  } else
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
  if (mount_.isEmpty() || preparing()) return;
  if (clip_.pcm.isEmpty()) pause(playback);
  const auto start = AtcClip::start(path);
  if (!clip_.pcm.isEmpty() &&
      !matchesRecording(QFileInfo(path).fileName(), requestedSlot())) {
    message_ = tr("Choose the next recording from the same receiver.");
    emit changed();
    return;
  }
  if (!start || *start != requestedSlot()) {
    message_ =
        tr("Choose the indicated UTC half-hour with its original LiveATC "
           "filename.");
  } else if (decoder_.isRunning() || pending_) {
    message_ = tr("Previous recording still closing. Please retry.");
  } else {
    manual_ = path;
    prepare(path, *start);
  }
  emit changed();
}

qint64 AtcAudio::requestedSlot() const {
  return clip_.pcm.isEmpty() ? slot_ : slot_ + AtcClip::slot;
}

QUrl AtcAudio::archiveUrl() const {
  QUrl url("https://www.liveatc.net/archive.php");
  QUrlQuery query;
  query.addQueryItem("m", mount_);
  url.setQuery(query);
  url.setFragment("reds=" + QDateTime::fromMSecsSinceEpoch(requestedSlot(),
                                                           QTimeZone::utc())
                                .toString("yyyyMMddhhmm"));
  return url;
}

bool AtcAudio::matchesRecording(const QString& name, qint64 target) const {
  // Chrome saves by mount because archive keys can differ from stream IDs.
  const auto suffix = "-" + stamp(target);
  return name.startsWith("REDS-" + mount_ + suffix, Qt::CaseInsensitive) ||
         name.startsWith(prefix_ + suffix, Qt::CaseInsensitive);
}

void AtcAudio::scan() {
  if (mount_.isEmpty() || pending_ || decoder_.isRunning() ||
      !next_.pcm.isEmpty() || directory_.isEmpty() || prefix_.isEmpty())
    return;
  const auto target = requestedSlot();
  if (!watcher_.directories().contains(directory_))
    watcher_.addPath(directory_);
  const auto suffix = stamp(target);
  const auto files =
      QDir(directory_)
          .entryInfoList({"*-" + suffix + "*.mp3"},
                         QDir::Files | QDir::NoSymLinks, QDir::Time);
  for (const auto& file : files) {
    if (!matchesRecording(file.fileName(), target) ||
        AtcClip::start(file.fileName()) != target || file.size() == 0)
      continue;
    if (fingerprint(file) != failed_) prepare(file.absoluteFilePath(), target);
    break;
  }
}

void AtcAudio::prepare(const QString& path, qint64 target) {
  pending_ = target;
  failed_ = fingerprint(QFileInfo(path));
  if (target == slot_) message_ = tr("Preparing recording…");
  const auto prior = clip_;
  decoder_.setFuture(QtConcurrent::run([path, prior] {
    auto clip = AtcClip::decode(path);
    if (!prior.pcm.isEmpty() && !clip.pcm.isEmpty()) {
      if (auto delta = AtcClip::alignment(prior.pcm, clip.pcm)) {
        const int adjust = prior.correction + *delta;
        if (std::abs(adjust) <= 60000) {
          clip.correction = adjust;
          clip.aligned = true;
        }
      }
    }
    return clip;
  }));
  emit changed();
}

void AtcAudio::toggleMute() {
  muted_ = !muted_;
  if (muted_) stop();
  emit changed();
}

void AtcAudio::setOffset(int ms) {
  if (mount_.isEmpty() || ms == offset_) return;
  offset_ = std::clamp(ms, -60000, 60000);
  QSettings("REDS", "ATC Communications")
      .setValue(key(mount_, "offset"), offset_);
  stop();
  sync(position_, false);
  emit changed();
}

// Splice after decoder priming, while both copies of the transmission
// are available. Without confirmed overlap use the nominal UTC boundary.
qint64 AtcAudio::handoff() const {
  const auto boundary = slot_ + AtcClip::slot;
  if (!next_.aligned) return boundary;
  const auto splice = boundary + std::max(0, next_.correction + 1000);
  return clip_.covers(splice - 1 - clip_.correction) &&
                 next_.covers(splice - next_.correction)
             ? splice
             : boundary;
}

bool AtcAudio::covered() const {
  return clip_.covers(position_ + offset_ - clip_.correction);
}

WaveLevel AtcAudio::level(qint64 from, qint64 to) const {
  WaveLevel result;
  quint64 sum = 0;
  int count = 0;
  const auto boundary = handoff();
  for (auto t = from + offset_; t < to + offset_;) {
    const auto& c = t < boundary ? clip_ : next_;
    const auto local = t - c.startMs - c.correction;
    if (local >= 0 && local / 10 < c.levels.size()) {
      const auto& block = c.levels[local / 10];
      result.low = std::min(result.low, block.low);
      result.high = std::max(result.high, block.high);
      sum += block.power;
      ++count;
    }
    t += 10;
  }
  if (count) result.power = quint32(sum / count);
  return result;
}

void AtcAudio::sync(qint64 ms, bool playing) {
  const bool repaint = position_ / 33 != ms / 33;
  position_ = ms;
  if (mount_.isEmpty()) return;
  const auto now = ms + offset_;
  if (now < slot_ || now >= handoff()) {
    const auto slot = now / AtcClip::slot * AtcClip::slot;
    if (slot == slot_ + AtcClip::slot && !next_.pcm.isEmpty()) {
      clip_ = std::move(next_);
    } else {
      stop();
      clip_ = {};
    }
    next_ = {};
    slot_ = slot;
    if (pending_ != slot_) pending_ = 0;
    message_.clear();
    scan();
    emit changed();
  }
  if (clip_.pcm.isEmpty()) return;
  if (repaint) emit moved();
  if (!playing || muted_ || !covered()) {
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
  // Absolute source byte positions keep one SDL queue across the seam.
  const auto offset = now * bytesPerMs;
  const int queued = SDL_GetAudioStreamQueued(stream_);
  if (!queued || std::abs(queuedEnd_ - queued - offset) > 60 * bytesPerMs) {
    stop();
    queuedEnd_ = offset;
  }
  const auto boundary = handoff() * bytesPerMs;
  const auto end = offset + 150 * bytesPerMs;
  while (queuedEnd_ < end) {
    const bool current = queuedEnd_ < boundary;
    const auto& c = current ? clip_ : next_;
    const auto local = queuedEnd_ - (c.startMs + c.correction) * bytesPerMs;
    if (local < 0 || local >= c.pcm.size()) break;
    const int count = int(std::min<qint64>(
        c.pcm.size() - local,
        (current ? std::min(end, boundary) : end) - queuedEnd_));
    if (!SDL_PutAudioStreamData(stream_, c.pcm.constData() + local, count)) {
      stop();
      clip_ = {};
      message_ = tr("ATC audio output failed.");
      emit changed();
      return;
    }
    queuedEnd_ += count;
  }
}
}  // namespace stars::ui
