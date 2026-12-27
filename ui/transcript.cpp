#include "transcript.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QLabel>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>
#include <numbers>

#include "atcaudio.h"
#include "stars/stars.h"
#include "stt/context.h"

namespace stars::ui {
namespace {
constexpr qint64 stride = 24000;
constexpr qint64 margin = 3000;
constexpr qint64 modelBytes = 1624555275;
QString defaultModel() {
  return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
         "/stt/ggml-large-v3-turbo.bin";
}

// Serialize across panes. The worker's thread-local decoder expires when idle.
QThreadPool* pool() {
  // QApplication must join the worker and release its decoder before ggml's
  // process-wide Metal device is destroyed at exit.
  static auto* threads = [] {
    auto* worker = new QThreadPool(QCoreApplication::instance());
    worker->setMaxThreadCount(1);
    worker->setExpiryTimeout(60000);
    return worker;
  }();
  return threads;
}

class Download final : public QObject {
 public:
  explicit Download(QObject* parent) : QObject(parent), file(defaultModel()) {}
  QNetworkAccessManager network;
  QSaveFile file;
  QCryptographicHash hash{QCryptographicHash::Sha256};
};
}  // namespace

Transcript::Transcript(AtcAudio& audio, QVBoxLayout* box, QPushButton* button,
                       const STARSPane* scope)
    : QObject(button),
      scope_(scope),
      audio_(audio),
      label_(new QLabel),
      button_(button) {
  label_->setObjectName("atcTranscript");
  label_->setTextFormat(Qt::PlainText);
  label_->setWordWrap(true);
  label_->setMinimumHeight(2 * label_->fontMetrics().height() + 4);
  label_->hide();
  box->addWidget(label_);
  button_->setObjectName("atcTranscribe");
  button_->setCheckable(true);
  if (auto* dialog = qobject_cast<QDialog*>(box->parentWidget()->window()))
    connect(dialog, &QDialog::finished, this,
            [this] { button_->setChecked(false); });
  model_ = qEnvironmentVariable("REDS_WHISPER_MODEL", defaultModel());
  connect(button_, &QPushButton::toggled, this, [this](bool on) {
    if (on)
      start();
    else {
      reset();
      label_->hide();
    }
  });
  connect(&audio_, &AtcAudio::changed, this, [this] {
    button_->setVisible(!audio_.clip().pcm.isEmpty());
    if (audio_.mount().isEmpty()) button_->setChecked(false);
    update();
  });
  button_->setVisible(!audio_.clip().pcm.isEmpty());
  connect(&audio_, &AtcAudio::moved, this, &Transcript::update);
  connect(&job_, &QFutureWatcher<stt::Result>::finished, this, [this] {
    auto result = job_.future().takeResult();
    const bool stale = cancel_->load();
    cancel_.reset();
    if (!stale) {
      if (!result.error.isEmpty()) {
        button_->setChecked(false);
        show(result.error);
        return;
      }
      windows_.insert(pending_, result.segments);
    }
    update();
  });
}

Transcript::~Transcript() { reset(); }
void Transcript::reset() {
  offset_ = audio_.offset();
  if (cancel_) *cancel_ = true;
  windows_.clear();
  pcm_.clear();
}
void Transcript::show(const QString& text, const QString& detail) {
  if (label_->toolTip() != detail) label_->setToolTip(detail);
  if (label_->text() != text) label_->setText(text);
  if (label_->isHidden()) label_->show();
}

void Transcript::start() {
  if (QFileInfo::exists(model_)) {
    update();
    return;
  }
  if (model_ != defaultModel()) {
    button_->setChecked(false);
    show(tr("Whisper model not found."));
    return;
  }
  auto* menu = new QMenu(button_);
  menu->setAttribute(Qt::WA_DeleteOnClose);
  auto* download = menu->addAction(tr("Download Whisper Turbo (1.62 GB)"));
  auto* local = menu->addAction(tr("Open local model…"));
  button_->setChecked(false);
  connect(local, &QAction::triggered, this, [this] {
    auto* picker =
        new QFileDialog(button_, tr("Select a trusted whisper.cpp model"), {},
                        tr("GGML model (*.bin)"));
    picker->setAttribute(Qt::WA_DeleteOnClose);
    picker->setFileMode(QFileDialog::ExistingFile);
    connect(picker, &QFileDialog::fileSelected, this,
            [this](const QString& path) {
              model_ = path;
              button_->setChecked(true);
            });
    picker->open();
  });
  connect(download, &QAction::triggered, this, [this] {
    auto* d = new Download(this);
    if (!QDir().mkpath(QFileInfo(defaultModel()).absolutePath()) ||
        !d->file.open(QIODevice::WriteOnly)) {
      show(tr("Cannot create the model file."));
      d->deleteLater();
      return;
    }
    button_->setEnabled(false);
    show(tr("Downloading Whisper Turbo…"));
    QNetworkRequest request(QUrl(
        "https://huggingface.co/ggerganov/whisper.cpp/resolve/"
        "5359861c739e955e79d9a303bcbc70fb988958b1/ggml-large-v3-turbo.bin"));
    request.setTransferTimeout(60000);
    auto* reply = d->network.get(request);
    reply->setReadBufferSize(1 << 20);
    connect(reply, &QNetworkReply::readyRead, d, [d, reply] {
      const auto bytes = reply->readAll();
      if (d->file.pos() + bytes.size() > modelBytes ||
          d->file.write(bytes) != bytes.size()) {
        reply->abort();
        return;
      }
      d->hash.addData(bytes);
    });
    connect(reply, &QNetworkReply::downloadProgress, d,
            [this](qint64 received, qint64) {
              show(tr("Downloading Whisper Turbo… %1%")
                       .arg(received * 100 / modelBytes));
            });
    connect(reply, &QNetworkReply::finished, d, [this, d, reply] {
      button_->setEnabled(true);
      const bool ok = reply->error() == QNetworkReply::NoError &&
                      d->file.pos() == modelBytes &&
                      d->hash.result().toHex() ==
                          "1fc70f774d38eb169993ac391eea357ef47c88757ef72ee59438"
                          "79b7e8e2bc69" &&
                      d->file.commit();
      d->deleteLater();
      if (!ok)
        show(tr("Whisper download or verification failed."));
      else if (button_->window()->isVisible() && !audio_.clip().pcm.isEmpty())
        button_->setChecked(true);
      else
        label_->hide();
    });
  });
  menu->popup(button_->mapToGlobal(button_->rect().bottomLeft()));
}

stt::Context Transcript::capture(qint64 start, qint64 end) const {
  stt::Context context;
  context.airport = audio_.airport();
  context.start_ms = start;
  context.end_ms = end;
  if (scope_) context.facility = scope_->positionFacility();
  if (scope_ && scope_->trafficCurrent()) {
    for (const auto& track : scope_->radarTracks()) {
      const auto& r = track.report;
      if (!r.location || r.pseudo || r.frozen || r.status.startsWith("coast") ||
          r.status == "drop" ||
          std::abs(start + (end - start) / 2 - r.mrtMs) > 30000)
        continue;
      stt::Aircraft plane;
      if (r.plan && !r.plan->deleted && !r.plan->suspended &&
          !r.plan->indicators.testFlag(net::Indicator::Ambiguous))
        plane.plan = r.plan->acid;
      plane.broadcast = scope_->broadcastIdentity(track);
      if (plane.plan.isEmpty() && plane.broadcast.isEmpty()) continue;
      plane.position = *r.location;
      if (r.velocity && !r.velocity->isNull())
        plane.track =
            std::fmod(360 + std::atan2(r.velocity->x(), r.velocity->y()) * 180 /
                                std::numbers::pi,
                      360.);
      context.aircraft.append(plane);
    }
  }
  return context;
}

void Transcript::update() {
  if (!button_->isChecked()) return;
  const auto& clip = audio_.clip();
  if (pcm_.constData() != clip.pcm.constData() ||
      (scope_ && offset_ != audio_.offset())) {
    reset();
    pcm_ = clip.pcm;
  }
  const auto time =
      audio_.position() + audio_.offset() - clip.startMs - clip.correction;
  if (!audio_.covered()) {
    show({});
    return;
  }
  const qint64 current = time / stride * stride;
  const qint64 duration = pcm_.size() / AtcClip::bytesPerMs;
  windows_.removeIf([current](auto it) {
    return it.key() < current - stride || it.key() > current + stride;
  });
  auto it = windows_.constFind(current);
  if (it == windows_.cend())
    show(tr("Transcribing…"));
  else {
    QString text;
    QStringList details;
    for (const auto& segment : it.value()) {
      if (segment.begin <= time && time < segment.end) {
        text = segment.text;
        // Hints and tooltips may otherwise reveal a withheld guess.
        if (text.contains("[unintelligible]")) break;
        const auto suggestion = segment.interpretation.summary();
        details = segment.interpretation.flags;
        for (const auto& field : segment.interpretation.fields) {
          auto notes = field.evidence + field.flags;
          if (field.superseded) notes.prepend(tr("superseded"));
          if (!notes.isEmpty())
            details.append(stt::kindName(field.kind) + " " + field.value +
                           " — " + notes.join(", "));
        }
        if (!suggestion.isEmpty()) text += tr("\nPossible %1").arg(suggestion);
        if (!segment.interpretation.flags.isEmpty())
          text +=
              suggestion.isEmpty() ? tr("\nCheck audio") : tr(" · check audio");
        break;
      }
    }
    show(text, details.join('\n').replace('_', ' '));
  }
  // Only queue the next window after the playhead window is ready.
  const auto wanted = it == windows_.cend() ? current : current + stride;
  if (cancel_) {
    if (pending_ != wanted && pending_ != current) *cancel_ = true;
    return;
  }
  if (wanted >= duration || windows_.contains(wanted)) return;
  pending_ = wanted;
  const auto begin = std::max<qint64>(0, wanted - margin);
  const auto end = std::min(duration, wanted + stride + margin);
  const auto data = pcm_.mid(begin * AtcClip::bytesPerMs,
                             (end - begin) * AtcClip::bytesPerMs);
  cancel_ = std::make_shared<std::atomic_bool>(false);
  const auto origin = clip.startMs + clip.correction - audio_.offset();
  auto context = capture(origin + begin, origin + end);
  const auto catalogue =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
      "/feeds.jsonl";
  const float strength = qEnvironmentVariable("REDS_WHISPER_BOOST").toFloat();
  const float opener = qEnvironmentVariable("REDS_WHISPER_OPENER").toFloat();
  job_.setFuture(QtConcurrent::run(
      pool(),
      [data, begin, path = model_, stop = cancel_, context = std::move(context),
       catalogue, strength, opener]() mutable {
        thread_local stt::Engine engine;
        stt::loadLocalData(context, catalogue);
        auto r = engine.decode(path, data, AtcClip::rate, *stop, context,
                               strength, opener);
        for (auto& segment : r.segments) {
          const auto gated =
              stt::caption(segment.raw, segment.interpretation, segment.tokens);
          segment.text = segment.interpretation.displayText(segment.raw, gated);
          if (segment.text != gated && gated.contains("[unintelligible]"))
            segment.text += tr(" · radar correction");
          for (auto& token : segment.tokens) {
            if (token.begin >= 0) token.begin += begin;
            if (token.end >= 0) token.end += begin;
          }
          segment.begin += begin;
          segment.end += begin;
        }
        return r;
      }));
}
}  // namespace stars::ui
