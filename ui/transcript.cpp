#include "transcript.h"

#include <QCoreApplication>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QPushButton>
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
#include "stt/reranker.h"

namespace stars::ui {
namespace {
QString defaultModel() {
  return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
         "/stt/qwen3-asr-radio-stage2-Q8_0.gguf";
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

}  // namespace

QList<Transmission> transmissions(const AtcClip& clip) {
  // Join short pauses within a transmission. Split continuous carriers to
  // bound decoder latency and clip padding at adjacent speech boundaries.
  QList<Transmission> ranges;
  const qint64 duration = clip.pcm.size() / AtcClip::bytesPerMs;
  qint64 start = -1, end = 0;
  auto finish = [&] {
    if (start >= 0 && end - start >= 180)
      ranges.append({start, end, std::max<qint64>(0, start - 250),
                     std::min(duration, end + 250)});
    start = -1;
  };
  qint64 ms = 0;
  for (const auto& level : clip.levels) {
    if (start >= 0 && (ms - end >= 500 || ms - start >= 15000)) finish();
    if (level.power >= 180 * 180) {
      if (start < 0) start = ms;
      end = ms + 10;
    }
    ms += 10;
  }
  finish();
  for (qsizetype i = 1; i < ranges.size(); ++i) {
    auto& previous = ranges[i - 1];
    auto& next = ranges[i];
    previous.inputEnd = std::min(previous.inputEnd, next.begin);
    next.inputBegin = std::max(next.inputBegin, previous.end);
  }
  return ranges;
}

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
  model_ = qEnvironmentVariable("REDS_QWEN_MODEL", defaultModel());
  connect(button_, &QPushButton::toggled, this, [this](bool on) {
    button_->setText(on ? tr("Stop captions") : tr("Transcribe"));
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
        model_.clear();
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
  ranges_.clear();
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
  button_->setChecked(false);
  auto* dialog = new QFileDialog(
      button_, tr("Select a trusted Qwen3-ASR model (not mmproj)"), {},
      tr("GGUF model (*.gguf)"));
  dialog->setFileMode(QFileDialog::ExistingFile);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  connect(dialog, &QFileDialog::fileSelected, this,
          [this](const QString& path) {
            model_ = path;
            button_->setChecked(true);
          });
  dialog->open();
}

stt::Context Transcript::capture(qint64 start, qint64 end) const {
  stt::Context context;
  context.airport = audio_.airport();
  context.start_ms = start;
  context.end_ms = end;
  context.mount = audio_.mount();
  if (scope_) {
    context.facility = scope_->positionFacility();
    context.selectedTcp = scope_->positionTcp();
  }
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
      if (!plane.plan.isEmpty()) {
        const auto& plan = *r.plan;
        plane.owner = track.owner;
        plane.pending = track.pending;
        if (track.pending)
          plane.handoffPeer = plan.cps;
        else if (start >= track.acceptedMs && start - track.acceptedMs < 20000)
          plane.handoffPeer = track.formerOwner;
        auto airport = context.airport;
        if (airport.size() == 4 && airport.startsWith('K'))
          airport.remove(0, 1);
        if (!airport.isEmpty() &&
            (plan.airport == airport || plan.airport == context.airport) &&
            !plan.vfr &&
            (plan.type == "A" || plan.type == "ARR" ||
             plan.type == "ARRIVAL")) {
          plane.assignedRunway = normalizedRunway(plan.runway);
          if (plane.assignedRunway.isEmpty())
            plane.leaderRunways =
                scope_->selectedRunways(airport, plan.direction);
        }
      }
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
    ranges_ = transmissions(clip);
  }
  const auto time =
      audio_.position() + audio_.offset() - clip.startMs - clip.correction;
  if (!audio_.covered()) {
    show(tr("Waiting for audio at this playback time…"));
    return;
  }
  auto range = std::upper_bound(
      ranges_.cbegin(), ranges_.cend(), time,
      [](qint64 t, const Transmission& r) { return t < r.end; });
  if (range == ranges_.cend()) {
    if (cancel_) *cancel_ = true;
    show(tr("No more transmissions detected in this recording."));
    return;
  }
  const auto current = range->begin;
  windows_.removeIf(
      [current](auto it) { return std::abs(it.key() - current) > 30000; });
  auto it = windows_.constFind(current);
  if (time < current) {
    const auto waitMs = current - time;
    const bool prefetch = waitMs <= 10000;
    auto status = prefetch ? tr("Transcribing…") : tr("Captions on");
    if (it != windows_.cend()) status = tr("Caption ready");
    show(tr("%1 · Next transmission in %2 s\nTap Shift to play or pause.")
             .arg(status)
             .arg((waitMs + 999) / 1000));
    if (!prefetch) {
      if (cancel_) *cancel_ = true;
      return;
    }
  } else if (it == windows_.cend()) {
    show(tr("Transcribing…"));
  } else {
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
    if (text.trimmed().isEmpty())
      show(tr("[unintelligible]"));
    else
      show(text, details.join('\n').replace('_', ' '));
  }
  // Spend spare playback time on consecutive upcoming transmissions.
  while (range != ranges_.cend() && windows_.contains(range->begin)) ++range;
  if (range == ranges_.cend() || range->begin > time + 20000) {
    if (cancel_) *cancel_ = true;
    return;
  }
  if (cancel_) {
    if (pending_ != range->begin) *cancel_ = true;
    return;
  }

  pending_ = range->begin;
  const auto begin = range->inputBegin;
  const auto end = range->inputEnd;
  // Keep the extra audio local to this transmission, even on a busy channel.
  const auto left = range == ranges_.cbegin() ? 0 : (range - 1)->end;
  const auto right = range + 1 == ranges_.cend()
                         ? pcm_.size() / AtcClip::bytesPerMs
                         : (range + 1)->begin;
  const auto window = [pcm = pcm_, left, right,
                       speech = *range](qint64 padding) {
    const auto start = std::max(left, speech.begin - padding);
    const auto finish = std::min<qint64>(right, speech.end + padding);
    return pcm.mid(start * AtcClip::bytesPerMs,
                   (finish - start) * AtcClip::bytesPerMs);
  };
  cancel_ = std::make_shared<std::atomic_bool>(false);
  const auto origin = clip.startMs + clip.correction - audio_.offset();
  auto context = capture(origin + begin, origin + end);
  // Only the immediately preceding completed transmission on this recording
  // can supply readback evidence. Cache resets clear it on clip/offset changes.
  std::optional<stt::Segment> previous;
  qint64 gapMs = 0;
  if (range != ranges_.cbegin()) {
    const auto& prior = *(range - 1);
    const auto cached = windows_.constFind(prior.begin);
    if (cached != windows_.cend() && cached.value().size() == 1) {
      previous = cached.value().front();
      gapMs = range->begin - prior.end;
    }
  }
  const auto catalogue =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
      "/feeds.jsonl";
  job_.setFuture(QtConcurrent::run(
      pool(),
      [window, begin, previous = std::move(previous), gapMs, path = model_,
       stop = cancel_, context = std::move(context), catalogue]() mutable {
        thread_local stt::Engine engine;
        stt::loadLocalData(context, catalogue);
        if (previous) stt::remember(context, *previous, gapMs);
        const auto data = window(250);
        auto r = engine.decode(path, data, AtcClip::rate, *stop, context);
        for (auto& segment : r.segments) {
          const auto& gated = segment.voted;
          segment.text = stt::verifiedCaption(
              segment.raw, segment.interpretation, gated, context);
          const bool inferred =
              segment.text != gated &&
              (gated.startsWith("[unintelligible]") ||
               !segment.interpretation.replacementCallsign.isEmpty());
          const auto approach = stt::approachCaption(
              segment.text, context, segment.approachAlternative);
          segment.text = approach.text;
          if (inferred)
            segment.text += tr(" · inferred operator");
          else if (segment.text != gated && gated.contains("[unintelligible]"))
            segment.text += tr(" · context correction");
          if (!approach.finalFix.isEmpty())
            segment.text += tr(" · chart FAF %1").arg(approach.finalFix);
          const auto disputed = stt::headingCheck(gated, false);
          if (context.usAirspace() && !disputed.isEmpty() && !*stop) {
            const auto wider = window(750);
            if (wider.size() > data.size()) {
              const auto retry =
                  engine.decode(path, wider, AtcClip::rate, *stop, context);
              if (retry.segments.size() == 1) {
                const auto& candidate = retry.segments.first();
                const auto& caption = candidate.voted;
                if (stt::headingCheck(caption, true) == disputed)
                  segment.text +=
                      tr("\nCheck audio · wider window suggests heading %1")
                          .arg(disputed.left(3));
              }
            }
          }
          // Never substitute a disputed clearance. Two distinct wider
          // windows must agree before showing an alternative.
          const auto suspect =
              stt::altitudeReading(segment.interpretation, true);
          if (!suspect.isEmpty() &&
              stt::altitudeReading(stt::interpret(gated, context), true) ==
                  suspect) {
            auto previous = data.size();
            QString first;
            for (const auto padding : {500, 750}) {
              if (*stop) break;
              const auto audio = window(padding);
              if (audio.size() <= previous) break;
              previous = audio.size();
              const auto retry =
                  engine.decode(path, audio, AtcClip::rate, *stop, context);
              if (retry.segments.size() != 1) break;
              const auto& candidate = retry.segments.first();
              const auto& caption = candidate.voted;
              const auto reading =
                  stt::altitudeReading(stt::interpret(caption, context), false);
              if (reading.isEmpty() ||
                  reading.section(' ', 0, 0) != suspect.section(' ', 0, 0))
                break;
              if (first == reading)
                segment.text +=
                    tr("\nCheck audio · wider windows suggest %1").arg(reading);
              first = reading;
            }
          }
          // Never expose a masked number through the summary or tooltip.
          if (gated != segment.raw || inferred)
            segment.interpretation = stt::interpret(gated, context);
          segment.begin += begin;
          segment.end += begin;
        }
        return r;
      }));
}
}  // namespace stars::ui
