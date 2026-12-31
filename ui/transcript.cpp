#include "transcript.h"

#include <QCoreApplication>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QStandardPaths>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>

#include "atcaudio.h"
#include "playback.h"
#include "stars/stars.h"
#include "stt/context.h"
#include "stt/reranker.h"

namespace stars::ui {
struct CaptionCache {
  QString model, facility, tcp;
  int offset{};
  stt::Context local;
  QMap<qint64, qint64> changes;
  QMap<qint64, QList<stt::Segment>> windows;
};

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

namespace {
// Estimate pitch only in voiced 40 ms frames. Radio filtering can remove
// the fundamental, so look for periodicity in the waveform instead.
QList<int> voicePitches(QByteArrayView audio) {
  constexpr int frame = AtcClip::rate * 40 / 1000;
  QList<int> pitches;
  for (qsizetype pos = 0; pos + frame * 2 <= audio.size(); pos += frame / 2) {
    std::array<qint16, frame> samples;
    std::memcpy(samples.data(), audio.data() + pos, sizeof(samples));
    const auto mean =
        std::accumulate(samples.begin(), samples.end(), 0.) / frame;
    std::array<double, frame> centered;
    for (int i = 0; i < frame; ++i) centered[i] = samples[i] - mean;
    const auto correlation = [&](int lag) {
      return std::inner_product(centered.begin(), centered.end() - lag,
                                centered.begin() + lag, 0.);
    };
    const auto power = correlation(0);
    if (power < frame * 250. * 250.) continue;
    double best = power * .3;
    int period = 0;
    double left = correlation(23), peak = correlation(24);
    for (int lag = 25; lag <= 110; ++lag) {
      const auto right = correlation(lag);
      if (peak > left && peak >= right && peak > best) {
        best = peak;
        period = lag - 1;
      }
      left = peak;
      peak = right;
    }
    if (period) pitches.append(AtcClip::rate / period);
  }
  std::sort(pitches.begin(), pitches.end());
  return pitches;
}
}  // namespace

qint64 speakerChange(QByteArrayView pcm, const QString& caption) {
  // A single sentence boundary and matching spoken callsigns anchor the
  // exchange. Pitch supplies timing only, never a speaker identity.
  const auto split = caption.indexOf(". ");
  if (split < 0 || split != caption.lastIndexOf(". ") ||
      caption.contains("[unintelligible]"))
    return -1;
  const auto identify = [](const QString& text) {
    QStringList words;
    for (const auto& word : stt::normalize(text)) words.append(word.text);
    return stt::identify(words.join(' '), {});
  };
  const auto first = identify(caption.left(split));
  const auto second = identify(caption.mid(split + 2));
  if (first.flight.isEmpty() || first.flight != second.flight ||
      first.inferred || second.inferred || first.begin != 0 ||
      second.begin <= 0)
    return -1;
  constexpr int bytes = AtcClip::bytesPerMs;
  constexpr int block = 10 * bytes;
  qint64 quiet = 0, change = -1;
  for (qsizetype pos = 0; pos + block <= pcm.size(); pos += block) {
    std::array<qint16, block / 2> samples;
    std::memcpy(samples.data(), pcm.data() + pos, block);
    const auto power =
        std::inner_product(samples.begin(), samples.end(), samples.begin(), 0.);
    if (power < 180. * 180. * samples.size()) {
      quiet += block;
      continue;
    }
    const auto start = pos - quiet;
    quiet = 0;
    if (pos - start < 100 * bytes || start < 1000 * bytes ||
        pcm.size() - pos < 1000 * bytes)
      continue;
    const auto left = voicePitches(
        pcm.first(start).last(std::min<qsizetype>(start, 1500 * bytes)));
    const auto right = voicePitches(
        pcm.sliced(pos, std::min<qsizetype>(pcm.size() - pos, 1500 * bytes)));
    if (left.size() < 30 || right.size() < 30) continue;
    const auto separate = [](const auto& low, const auto& high) {
      return low[low.size() / 2] * 1.35 < high[high.size() / 2] &&
             low[low.size() * 3 / 4] < high[high.size() / 4];
    };
    if (!separate(left, right) && !separate(right, left)) continue;
    if (change >= 0) return -1;
    change = pos / bytes;
  }
  return change;
}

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

Transcript::Transcript(AtcAudio& audio, Playback& playback, QVBoxLayout* box,
                       QPushButton* button, const STARSPane* scope)
    : QObject(button),
      scope_(scope),
      playback_(playback),
      audio_(audio),
      progress_(new QLabel),
      label_(new QLabel),
      button_(button) {
  progress_->setObjectName("atcCaptionProgress");
  progress_->setWordWrap(true);
  progress_->hide();
  box->addWidget(progress_);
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
      progress_->hide();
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
  connect(&job_, &QFutureWatcher<Prepared>::finished, this, [this] {
    auto prepared = job_.future().takeResult();
    auto& result = prepared.result;
    const bool stale = cancel_->load();
    cancel_.reset();
    if (!stale) {
      if (!result.error.isEmpty()) {
        model_.clear();
        button_->setChecked(false);
        show(result.error);
        return;
      }
      if (prepared.change >= 0)
        cache_->changes.insert(pending_, prepared.change);
      cache_->local = std::move(prepared.local);
      cache_->windows.insert(pending_, result.segments);
      // The preceding check-in may finish last after wrapping the queue.
      if (cache_->windows.size() == ranges_.size()) displayed_ = -1;
    }
    update();
  });
}

Transcript::~Transcript() { reset(); }
void Transcript::reset() {
  if (cancel_) *cancel_ = true;
  displayed_ = -1;
  cache_.reset();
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
    if (playback_.playing()) audio_.pause(playback_);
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
  auto context = cache_->local;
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
  const auto time =
      audio_.position() + audio_.offset() - clip.startMs - clip.correction;
  if (clip.pcm.isEmpty()) {
    reset();
    progress_->hide();
    show(tr("Waiting for audio at this playback time…"));
    return;
  }
  const int offset = scope_ ? audio_.offset() : 0;
  if (!cache_ || pcm_.constData() != clip.pcm.constData() ||
      cache_->offset != offset) {
    reset();
    pcm_ = clip.pcm;
    ranges_ = transmissions(clip);
    const auto facility = scope_ ? scope_->positionFacility() : QString{};
    const auto tcp = scope_ ? scope_->positionTcp() : QString{};
    auto& saved = clip.captions;
    if (!saved || saved->model != model_ || saved->offset != offset ||
        saved->facility != facility || saved->tcp != tcp) {
      saved = std::make_shared<CaptionCache>();
      saved->model = model_;
      saved->offset = offset;
      saved->facility = facility;
      saved->tcp = tcp;
    }
    cache_ = saved;
    // Start near the playhead, then wrap once to prepare earlier speech too.
    next_ = std::upper_bound(
                ranges_.cbegin(), ranges_.cend(), time,
                [](qint64 t, const Transmission& r) { return t < r.end; }) -
            ranges_.cbegin();
  }
  const auto& windows = cache_->windows;
  const auto total = ranges_.size();
  progress_->setVisible(total > 0);
  if (!cancel_ && windows.size() < total) {
    while (true) {
      if (next_ == total) next_ = 0;
      const auto index = next_++;
      if (windows.contains(ranges_[index].begin)) continue;
      prepare(index);
      break;
    }
  }
  const auto status =
      windows.size() == total
          ? tr("Recording ready · Tap Shift to play or pause.")
          : tr("Preparing captions · %1 of %2 transmissions ready")
                .arg(windows.size())
                .arg(total);
  if (progress_->text() != status) progress_->setText(status);
  if (!audio_.covered()) {
    displayed_ = -1;
    show(tr("Waiting for audio at this playback time…"));
    return;
  }
  auto range = std::upper_bound(
      ranges_.cbegin(), ranges_.cend(), time,
      [](qint64 t, const Transmission& r) { return t < r.end; });
  if (range == ranges_.cend()) {
    displayed_ = -1;
    show(tr("No more transmissions detected in this recording."));
    return;
  }
  const auto current = range->begin;
  auto it = windows.constFind(current);
  if (time < current) {
    displayed_ = -1;
    show(tr("%1 · Next transmission in %2 s")
             .arg(it == windows.cend() ? tr("Caption pending")
                                       : tr("Caption ready"))
             .arg((current - time + 999) / 1000));
  } else if (it == windows.cend()) {
    displayed_ = -1;
    show(tr("Caption pending · Wait for the recording to be ready."));
  } else {
    // Resolve display corrections once with the radar snapshot at playback.
    // The paused scope cannot supply aircraft for the entire recording.
    const bool traffic = scope_ && scope_->trafficCurrent();
    const auto change = cache_->changes.value(current, -1);
    const bool reply = change >= 0 && time >= change;
    if (displayed_ == current && traffic == displayedTraffic_ &&
        displayedReply_ == reply)
      return;
    displayedReply_ = reply;
    displayed_ = current;
    displayedTraffic_ = traffic;
    const auto origin = clip.startMs + clip.correction - audio_.offset();
    auto context =
        capture(origin + range->inputBegin, origin + range->inputEnd);
    if (range != ranges_.cbegin()) {
      const auto& prior = *(range - 1);
      const auto cached = windows.constFind(prior.begin);
      if (cached != windows.cend() && cached.value().size() == 1)
        stt::remember(context, cached.value().first(), current - prior.end);
    }
    QString text;
    QStringList details;
    for (auto segment : it.value()) {
      if (segment.begin <= time && time < segment.end) {
        const auto notes = segment.text;
        segment.interpretation =
            stt::interpret(segment.raw, context, segment.tokens);
        const auto& gated = segment.voted;
        bool readback = false;
        segment.text = stt::verifiedCaption(segment.raw, segment.interpretation,
                                            gated, context, &readback);
        const auto facility = stt::facilityReply(segment, context);
        const bool inferredFacility =
            segment.text == gated && facility != gated;
        if (inferredFacility) segment.text = facility;
        const bool inferred =
            segment.text != gated &&
            (gated.startsWith("[unintelligible]") ||
             !segment.interpretation.replacementCallsign.isEmpty());
        const auto approach = stt::approachCaption(segment.text, context,
                                                   segment.approachAlternative);
        segment.text = approach.text;
        if (inferred)
          segment.text += tr(" · inferred operator");
        else if (segment.text != gated && gated.contains("[unintelligible]"))
          segment.text += tr(" · context correction");
        if (change >= 0 && notes.isEmpty() && approach.finalFix.isEmpty() &&
            !inferred) {
          // A recovered station can itself contain a period (St. Louis).
          const auto split = segment.text.lastIndexOf(". ");
          if (split >= 0 &&
              (inferredFacility || split == segment.text.indexOf(". "))) {
            text = reply ? segment.text.mid(split + 2)
                         : segment.text.left(split + 1);
            if (!reply && inferredFacility) text += tr(" · inferred facility");
            if (reply && readback) text += tr(" · inferred readback");
            break;
          }
        }
        if (inferredFacility) segment.text += tr(" · inferred facility");
        if (readback) segment.text += tr(" · inferred readback");
        if (!approach.finalFix.isEmpty())
          segment.text += tr(" · chart FAF %1").arg(approach.finalFix);
        // Never expose a masked number through the summary or tooltip.
        if (gated != segment.raw || inferred)
          segment.interpretation = stt::interpret(gated, context);
        text = segment.text + notes;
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
}

void Transcript::prepare(qsizetype index) {
  const auto range = ranges_.cbegin() + index;
  const auto& clip = audio_.clip();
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
    const auto cached = cache_->windows.constFind(prior.begin);
    if (cached != cache_->windows.cend() && cached.value().size() == 1) {
      previous = cached.value().front();
      gapMs = range->begin - prior.end;
    }
  }
  const auto catalogue =
      QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
      "/feeds.jsonl";
  const bool load = cache_->windows.isEmpty();
  job_.setFuture(QtConcurrent::run(
      pool(), [window, begin, load, previous = std::move(previous), gapMs,
               path = model_, stop = cancel_, context = std::move(context),
               catalogue]() mutable {
        thread_local stt::Engine engine;
        if (load) stt::loadLocalData(context, catalogue);
        auto local = context;
        local.aircraft.clear();
        if (previous) stt::remember(context, *previous, gapMs);
        auto data = window(250);
        // A clipped edge transmission may be shorter than the decoder minimum.
        const auto minimum = 250 * AtcClip::bytesPerMs;
        if (data.size() < minimum)
          data.append(QByteArray(minimum - data.size(), 0));
        auto r = engine.decode(path, data, AtcClip::rate, *stop, context);
        for (auto& segment : r.segments) {
          const auto& gated = segment.voted;
          // Keep the wider-window notes separate until playback.
          segment.text.clear();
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
          segment.begin += begin;
          segment.end += begin;
        }
        qint64 change = -1;
        if (r.segments.size() == 1) {
          change = speakerChange(data, r.segments.first().voted);
          if (change >= 0) change += begin;
        }
        return Prepared{std::move(r), std::move(local), change};
      }));
}
}  // namespace stars::ui
