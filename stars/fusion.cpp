#include "fusion.h"

#include <QLoggingCategory>
#include <QTimeZone>
#include <QtConcurrentRun>
#include <algorithm>

#include "net/archive.h"
#include "radar/latlon.h"

namespace {
Q_LOGGING_CATEGORY(fusionLog, "stars.fusion")

// Keep a delivery atomic. The observed millisecond clock must agree with
// synchronized SAFA time. Rev E also permits an ambiguous reading near
// midnight, where we conservatively wait for recorder receipt.
qint64 motionTime(const QList<stars::net::TrackReport>& reports,
                  qint64 receiptMs) {
  using stars::net::StarsTimeUnit;
  qint64 latest = 0;
  for (const auto& r : reports) {
    const auto delay = r.safaDelayMs(StarsTimeUnit::Milliseconds);
    if (!delay || std::abs(*delay) > 1000) return receiptMs;
    if (auto other = r.safaDelayMs(StarsTimeUnit::Hundredths);
        other && *other != *delay && std::abs(*other) <= 1000)
      return receiptMs;
    const auto source = r.sourceMs - *delay;
    if (source > receiptMs ||
        receiptMs - source > stars::net::Traffic::coastSeconds * 1000)
      return receiptMs;
    latest = std::max({latest, source, r.mrtMs});
  }
  return latest && latest <= receiptMs ? latest : receiptMs;
}
}  // namespace
namespace stars {
void Fusion::clearInterests() {
  if (trial_) trial_->state.clear();
  if (service_)
    for (const auto& interest : interests_) service_->release(interest.id);
  interests_.clear();
  recoveries_.clear();
  counts_ = {};
  retry_ = QDeadlineTimer(QDeadlineTimer::Forever);
}
void Fusion::setAssistance(bool enabled, net::adsb::Service* service,
                           QObject* owner) {
  clearInterests();
  service_ = service;
  owner_ = owner;
  if (assisted_ != enabled) qCInfo(fusionLog) << "ADS-B assistance" << enabled;
  for (auto& trail : trails_) trail.recoveredMs = 0;
  assisted_ = enabled;
  dirty_ = true;
}
void Fusion::reconcile(const QMap<QString, net::RadarTrack>& tracks,
                       qint64 epoch, int historyCount) {
  QMap<QString, int> addresses;
  for (const auto& t : tracks) {
    if (auto key = net::adsb::normalizeIcao(t.report.address))
      ++addresses[*key];
  }
  QSet<QString> wanted;
  if (trial_) trial_->begin(epoch);
  for (const auto& t : tracks) {
    auto key = net::adsb::normalizeIcao(t.report.address);
    if (key && addresses.value(*key) == 1 && t.report.location &&
        !t.report.frozen && !t.report.status.startsWith("coast") &&
        !t.report.pseudo) {
      if (trial_)
        trial_->offer(*key, t.report.number, t.firstMrtMs,
                      context(t.report.number));
      else if (wanted.size() < 256)
        wanted.insert(*key);
    }
  }
  if (trial_) trial_->select(wanted);
  for (auto i = interests_.begin(); i != interests_.end();) {
    if (wanted.contains(i.key())) {
      ++i;
      continue;
    }
    service_->release(i->id);
    i = interests_.erase(i);
    dirty_ = true;
  }
  // Request minute-aligned windows to avoid changing a subscription per frame.
  const auto minute = epoch - epoch % 60000;
  const bool retry = retry_.hasExpired();
  if (retry) retry_ = QDeadlineTimer(QDeadlineTimer::Forever);
  for (const auto& key : addresses.keys()) {
    if (!wanted.contains(key)) continue;
    if (interests_.contains(key) && !interests_[key].id && !retry) continue;
    auto& interest = interests_[key];

    if (!interest.id) interest.id = service_->subscribe(owner_);
    const auto historyMs =
        std::max<qint64>(60000, historyCount * 4500LL + 20000);
    const auto begin = std::max<qint64>(0, minute - historyMs),
               end = minute + 180000;
    const bool ranked = trial_ && trial_->policy != Scheduling::Order;
    const auto priority = ranked && !trial_->state[key].urgent
                              ? net::adsb::Priority::History
                              : net::adsb::Priority::Current;
    const bool windowChanged =
        interest.minute != minute || historyCount != historyCount_;
    if (!interest.id ||
        ((windowChanged || ranked) &&
         !service_->request(interest.id, key, begin, end, priority))) {
      if (interest.id) service_->release(interest.id);
      if (!interest.slices.isEmpty()) {
        dirty_ = true;
      }
      interest = {};
      if (retry_.isForever()) retry_ = QDeadlineTimer(5000);
      continue;
    }
    interest.minute = minute;
    QMap<QDate, std::shared_ptr<const net::adsb::Window>> slices;
    for (auto t : {begin, end - 1}) {
      auto day = QDateTime::fromMSecsSinceEpoch(t, QTimeZone::utc()).date();
      if (auto slice = service_->available(interest.id, day))
        slices[day] = slice;
    }
    const auto currentDay = QDate(1970, 1, 1).addDays(epoch / 86400000);
    using Trace = Surveillance::Trace;
    using State = net::adsb::Availability;
    auto trace = Trace::Invalid;
    if (!slices.contains(currentDay)) {
      switch (service_->status(interest.id, currentDay)) {
        case State::Pending:
          trace = Trace::Pending;
          break;
        case State::Absent:
          trace = Trace::Absent;
          break;
        case State::Rejected:
          break;
        default:
          trace = Trace::Unavailable;
      }
    }
    // A replacement may be pending solely because the new request
    // extends beyond the previous minute. Never pin an obsolete identity,
    // a different UTC day, or a slice too short for the receipt gate.
    if (reusePending_ && trace == Trace::Pending) {
      auto previous = interest.slices.value(currentDay);
      if (previous && previous->beginMs <= begin &&
          previous->endMs >= epoch + net::TrackRecovery::maxDurationMs) {
        if (auto index = service_->index(currentDay)) {
          auto entry = index->find(key);
          if (entry && index->traceKey(*entry) == previous->key)
            slices.insert(currentDay, previous);
        }
      }
    }
    dirty_ |= trace != interest.trace;
    interest.trace = trace;
    if (slices != interest.slices) {
      interest.slices = std::move(slices);
      interest.invalidate();
      dirty_ = true;
    }
  }
  counts_.subscriptions = std::ranges::count_if(
      interests_, [](const Interest& i) { return i.id != 0; });
  revision_ = service_->revision();
}
Fusion::~Fusion() {
  clearInterests();
  if (working_) pending_.cancel();
}
void Fusion::reset() {
  clearInterests();
  if (working_) pending_.cancel();
  ++generation_;
  requested_.clear();
  index_ = {};
  trails_.clear();
  displayed_.clear();
  dirty_ = true;
  epoch_ = -1;
}
void Fusion::setMode(ReconstructionMode mode) {
  if (mode_ == mode) return;
  if (mode == ReconstructionMode::Original) reset();
  mode_ = mode;
  qCInfo(fusionLog) << "Reconstruction mode"
                    << (mode == ReconstructionMode::Original ? "original"
                        : mode == ReconstructionMode::Hz1    ? "1 Hz"
                                                             : "2 Hz");
  dirty_ = true;
}
std::shared_ptr<const net::adsb::Window> Fusion::metadataSlice(
    const net::RadarTrack& track, qint64 timeMs) const {
  auto key = net::adsb::normalizeIcao(track.report.address);
  if (!assisted_ || !key || mode_ == ReconstructionMode::Original) return {};
  const auto interest = interests_.constFind(*key);
  if (interest == interests_.cend()) return {};
  auto day = QDateTime::fromMSecsSinceEpoch(timeMs, QTimeZone::utc()).date();
  auto slice = interest->slices.value(day);
  if (!slice || timeMs < slice->beginMs || timeMs >= slice->endMs) return {};
  return slice;
}
QString Fusion::aircraftType(const net::RadarTrack& track,
                             qint64 timeMs) const {
  auto slice = metadataSlice(track, timeMs);
  return slice ? slice->aircraftType : QString{};
}
QString Fusion::readoutIdentity(const net::RadarTrack& track,
                                qint64 timeMs) const {
  auto slice = metadataSlice(track, timeMs);
  if (!slice) return {};
  const auto end = std::ranges::upper_bound(slice->points, timeMs, {},
                                            &net::adsb::Observation::timeMs);
  if (end == slice->points.begin()) return {};
  const auto& obs = *std::prev(end);
  if (obs.ambiguous || timeMs - obs.timeMs > net::Traffic::coastSeconds * 1000)
    return {};
  return QString::fromLatin1(obs.identity.data());
}

QList<QPointF> Fusion::history(const QString& number) const {
  QList<QPointF> result;
  const auto it = trails_.constFind(number);
  if (it != trails_.cend()) {
    result = it->dots.values();
    std::ranges::reverse(result);
  }
  return result;
}
const FusionTrack* Fusion::display(const QString& number) const {
  const auto it = displayed_.constFind(number);
  return it == displayed_.cend() ? nullptr : &it.value();
}

const Surveillance* Fusion::context(const QString& number) const {
  auto it = trails_.constFind(number);
  return it == trails_.cend() ? nullptr : &it->context;
}

// Only explicit primary-like reports qualify. Zero altitude alone is ambiguous.
bool anonymousReturn(const net::TrackReport& r) {
  return r.location && r.address == "000000" && r.beacon.isEmpty() &&
         r.adsb == false && r.altitude == 0 && !r.plan && !r.frozen &&
         !r.pseudo &&
         (r.status == "active" || r.status == "coasting" || r.status == "drop");
}

bool Fusion::transient(const net::RadarTrack& track, qint64 ms) const {
  if (mode_ == ReconstructionMode::Original || track.specialCoast ||
      !anonymousReturn(track.report))
    return false;
  const auto it =
      index_.transients.constFind({track.report.number, track.firstMrtMs});
  return it != index_.transients.cend() && it->start <= ms && ms < it->end;
}

void Fusion::index(QPromise<Index>& work,
                   const net::TaisCache::Snapshots& snapshots,
                   QMap<qint64, Parsed> previous) {
  constexpr qint64 lifetimeMs = net::Traffic::coastSeconds * 1000;
  Index result;
  struct State {
    qint64 lastMrt{}, dropped{};
    QString address;
    bool continuous = false, mayDrop = false;
    const Measurement* candidate{};
    const Measurement* coast{};
  };
  QMap<QString, State> states;
  constexpr qint64 toleranceMs = 2000;
  QMultiHash<qint64, const Measurement*> candidates;
  qint64 priorWindowMs = 0;
  for (auto window = snapshots.cbegin(); window != snapshots.cend(); ++window) {
    if (work.isCanceled()) return;
    if (window != snapshots.cbegin() &&
        window.key() - std::prev(window).key() != net::windowSeconds)
      for (auto& state : states) state.candidate = nullptr;
    if (!window.value() || window.value()->parts.isEmpty()) {
      // Retain the observation-time watermark so a late duplicate on the other
      // side of an archive gap cannot be mistaken for a newer generation.
      for (auto& state : states) {
        state.continuous = state.mayDrop = false;
        state.candidate = nullptr;
      }
      continue;
    }
    auto parsed = previous.value(window.key());
    if (parsed.source != window.value()) {
      auto rows = std::make_shared<Measurements>();
      qint64 watermark = 0;
      for (const auto& d : window.value()->events) {
        if (work.isCanceled()) return;
        const auto receipt = (d.receivedNs + 999999) / 1000000;
        if (!d.root.isEmpty() && d.root != "TATrackAndFlightPlan") {
          watermark = std::max(watermark, receipt);
          continue;
        }
        const auto reports = net::parseTrackReports(d.body, d.facility);
        watermark = std::max(watermark, motionTime(reports, receipt));
        // An unreadable track delivery can conceal a second detection.
        // Preserve the gap in the cached rows without adding a radar point.
        if (reports.isEmpty() && d.root == "TATrackAndFlightPlan")
          rows->append(Measurement{});
        for (const auto& r : reports) {
          if (r.number.isEmpty()) continue;
          rows->append({r.number,
                        r.address,
                        {r.mrtMs, r.location.value_or(QPointF{}), r.velocity},
                        d.receivedNs,
                        r.location && !r.pseudo && !r.frozen &&
                            !r.status.startsWith("coast"),
                        r.status == "drop",
                        r.newTrack,
                        r.status.startsWith("coast"),
                        r.frozen,
                        anonymousReturn(r),
                        quint16(std::max<qint64>(0, receipt - watermark))});
        }
      }
      parsed = {window.value(), rows, watermark};
    }
    result.windows.insert(window.key(), parsed);
    for (const auto& m : *parsed.measurements) {
      if (work.isCanceled()) return;
      if (m.number.isEmpty()) {
        for (auto& pending : states) pending.candidate = nullptr;
        continue;
      }
      auto& state = states[m.number];
      const auto time = m.anchor.timeMs, receipt = m.receiptNs / 1000000;
      // Classify before interpolation deduplication. Even a repeated active
      // report or a plan-only revision invalidates the one-return hypothesis.
      if (m.acquisition) {
        state.candidate =
            m.anonymous && m.usable && !m.drop &&
                    time > std::max(state.dropped, state.lastMrt) &&
                    receipt >= time && receipt - time <= lifetimeMs
                ? &m
                : nullptr;
        state.coast = nullptr;
      } else if (const auto* first = state.candidate) {
        const auto* prior = state.coast ? state.coast : first;
        const auto start = first->receiptNs / 1000000;
        if (!m.anonymous || !(m.coast || m.drop) ||
            m.anchor.position != first->anchor.position ||
            time < prior->anchor.timeMs || m.receiptNs < prior->receiptNs ||
            receipt < time || receipt - time > lifetimeMs ||
            time - first->anchor.timeMs > lifetimeMs ||
            receipt - start > lifetimeMs) {
          state.candidate = nullptr;
        } else if (m.coast) {
          state.coast = &m;
        } else if (state.coast && time > first->anchor.timeMs &&
                   receipt > start) {
          candidates.insert(first->anchor.timeMs / toleranceMs, first);
          result.transients.insert({m.number, first->anchor.timeMs},
                                   {start, receipt});
        }
      }
      if (time <= 0) {
        state.mayDrop = false;
        state.continuous = false;
        continue;
      }
      if (time <= state.dropped || time < state.lastMrt) continue;
      auto endRun = [&] {
        if (state.continuous) {
          auto& run = result.runs[m.number].last();
          run.discontinuity = time;
          run.barrier = &m;
        }
        state.continuous = false;
      };
      if (m.drop) {
        // Coast/freeze ends interpolation, but a later drop may still
        // close the same identity. Never cross a missing window or reuse.
        if (state.mayDrop &&
            (m.address.isEmpty() || state.address == m.address))
          result.runs[m.number].last().drop = &m;
        // Traffic removes the target on receipt. Until then the completed run
        // supplies its last measured position, even after the drop's MRT.
        state = {};
        state.dropped = time;
        continue;
      }
      if (m.acquisition ||
          (!m.address.isEmpty() && m.address != state.address) ||
          (!m.usable && !m.coast && !m.frozen))
        state.mayDrop = false;
      if (!m.usable || receipt - time > net::Traffic::coastSeconds * 1000) {
        endRun();
        continue;
      }
      auto& runs = result.runs[m.number];
      if (state.continuous && time == state.lastMrt && !m.acquisition) {
        // Plan-only changes can redeliver an unchanged radar observation.
        // Keep its earliest receipt so the bracket is usable throughout.
        const auto* prior = runs.last().points.last();
        if (prior->address == m.address &&
            prior->anchor.position == m.anchor.position &&
            prior->anchor.velocity == m.anchor.velocity)
          continue;
      }
      bool join = state.continuous && time > state.lastMrt &&
                  !net::startsGeneration(state.lastMrt, state.address, receipt,
                                         time, m.address, m.acquisition);
      if (join)
        join = net::TrajectorySegment::between(
                   runs.last().points.last()->anchor, m.anchor)
                   .has_value();
      if (!join) {
        if (state.continuous && !m.acquisition && !m.address.isEmpty() &&
            state.address == m.address && time > state.lastMrt &&
            (time - state.lastMrt > net::TrajectorySegment::maxGapMs ||
             receipt - state.lastMrt > net::Traffic::coastSeconds * 1000) &&
            receipt >= time) {
          runs.last().interruption = &m;
          // Keep the candidate for diagnostics. Admission is still capped
          // below.
        }
        endRun();
        runs.append(Run{});
      }
      // Reapply the preceding window's ordering constraint even when these
      // rows came from the parse cache. Never advance an acquisition or
      // look through an intervening change of address.
      auto& run = runs.last();
      const auto delivered = (m.receiptNs + 999999) / 1000000;
      run.motionReadyMs = join && state.address == m.address
                              ? std::max({run.motionReadyMs, priorWindowMs,
                                          delivered - m.leadMs})
                              : delivered;
      run.points.append(&m);
      state.lastMrt = time;
      state.address = m.address;
      state.continuous = state.mayDrop = true;
    }
    priorWindowMs = std::max(priorWindowMs, parsed.watermarkMs);
  }
  // Veto ambiguous returns across track numbers. Index only the rare
  // candidates by time bucket. Never link tracks or transfer ownership.
  if (!candidates.empty()) {
    for (const auto& w : std::as_const(result.windows)) {
      for (const auto& m : *w.measurements) {
        if (work.isCanceled()) return;
        if (!m.usable || m.drop || m.address.isEmpty() || m.address == "000000")
          continue;
        const auto bucket = m.anchor.timeMs / toleranceMs;
        for (auto b = bucket - 1; b <= bucket + 1; ++b) {
          auto it = candidates.constFind(b);
          for (; it != candidates.cend() && it.key() == b; ++it) {
            const auto& a = (*it)->anchor;
            if (std::abs(a.timeMs - m.anchor.timeMs) <= toleranceMs &&
                radar::distanceNM(a.position, m.anchor.position) <= .25 &&
                result.transients.remove({(*it)->number, a.timeMs}))
              ++result.nearbyReturns;
          }
        }
      }
    }
  }
  work.addResult(std::move(result));
}

bool Fusion::update(const net::TaisCache::Snapshots& snapshots,
                    const QMap<QString, net::RadarTrack>& tracks,
                    qint64 playbackMs, int historyCount, bool trafficChanged) {
  if (working_ && pending_.isFinished()) {
    working_ = false;
    if (!pending_.isCanceled() && generation_ == jobGeneration_ &&
        snapshots == requested_) {
      for (auto& interest : interests_) interest.invalidate();
      // Retire predictive hints when replacing the published measurement runs.
      if (trial_ && !index_.windows.empty()) trial_->state.clear();
      index_ = pending_.takeResult();
      dirty_ = true;
    } else {
      requested_.clear();
    }
    pending_ = {};
  }
  if (mode_ == ReconstructionMode::Original) {
    const bool refresh = dirty_;
    dirty_ = false;
    return refresh;
  }
  if (snapshots != requested_ || snapshots.isEmpty()) {
    // Keep sampling the published index while its replacement builds. Adding
    // a lookahead window or evicting an old predecessor is routine playback.
    // A withdrawn window inside the retained span is a real surveillance gap.
    bool overlap = false, gap = false;
    for (auto it = index_.windows.cbegin(); it != index_.windows.cend(); ++it) {
      const auto source = snapshots.value(it.key());
      // A replacement may contain an intervening association.
      if (source != it->source) index_.transients.clear();
      if (source && !source->parts.isEmpty())
        overlap = true;
      else if (!snapshots.isEmpty() && it.key() >= snapshots.firstKey() &&
               it.key() <= snapshots.lastKey())
        gap = true;
    }
    if ((!overlap || gap) && !index_.runs.isEmpty()) {
      index_.runs.clear();
      if (trial_) trial_->state.clear();
      dirty_ = true;
    }
    if (!working_ && snapshots != requested_) {
      requested_ = snapshots;
      jobGeneration_ = generation_;
      pending_ = QtConcurrent::run(&Fusion::index, snapshots, index_.windows);
      working_ = true;
    }
  }
  const int interval = mode_ == ReconstructionMode::Hz1 ? 1000 : 500;
  const auto epoch = playbackMs - playbackMs % interval;
  if (assisted_ && (!service_ || !owner_) && !interests_.isEmpty()) {
    clearInterests();
    dirty_ = true;
  }
  if (assisted_ && service_ && owner_ &&
      (trafficChanged || dirty_ || revision_ != service_->revision() ||
       retry_.hasExpired() || historyCount != historyCount_ ||
       epoch / 60000 != epoch_ / 60000 || epoch_ < 0))
    reconcile(tracks, epoch, historyCount);
  if (!trafficChanged && !dirty_ && epoch == epoch_ &&
      historyCount == historyCount_)
    return false;
  dirty_ = false;
  if (epoch < epoch_) trails_.clear();
  trails_.removeIf([&](auto it) {
    auto track = tracks.constFind(it.key());
    return track == tracks.cend() || track->firstMrtMs != it->generation ||
           track->report.address != it->address;
  });
  for (auto& trail : trails_)
    while (trail.dots.size() > historyCount)
      trail.dots.erase(trail.dots.begin());
  epoch_ = epoch;
  historyCount_ = historyCount;
  displayed_.clear();
  recoveries_.clear();
  counts_.current = counts_.history = 0;
  // Only consecutive published windows with parts establish coverage.
  auto startWindow = epoch / (1000 * net::windowSeconds) * net::windowSeconds;
  auto horizon = startWindow;
  for (auto it = index_.windows.constFind(startWindow);
       it != index_.windows.cend() && it.key() == horizon; ++it)
    horizon += net::windowSeconds;
  auto day = QDate(1970, 1, 1).addDays(epoch / 86400000);
  for (const auto& track : tracks) {
    const auto& r = track.report;
    auto& trail = trails_[r.number];
    auto& context = trail.context;
    using End = Surveillance::End;
    using Method = Surveillance::Method;
    using Reject = Surveillance::Reject;
    using Barrier = Surveillance::Barrier;
    context = {};
    context.horizon = horizon > startWindow ? horizon * 1000 : 0;
    context.method = Method::Raw;
    context.end = working_ ? End::Loading : End::Missing;
    context.rejection = Reject::NotIndexed;
    trail.generation = track.firstMrtMs;
    if (assisted_ && service_) {
      context.trace = Surveillance::Trace::Unrequested;
      if (trail.address != r.address || trail.key.isNull())
        trail.key =
            net::adsb::normalizeIcao(r.address).value_or(QStringLiteral(""));
      if (trial_) {
        auto it = trial_->state.find(trail.key);
        if (it != trial_->state.end()) it->onset = 0;
      }
      auto interest = interests_.constFind(trail.key);
      if (interest != interests_.cend()) {
        using Trace = Surveillance::Trace;
        context.trace = interest->trace;
        if (auto slice = interest->slices.value(day);
            slice && slice->beginMs <= epoch && epoch < slice->endMs) {
          const auto& pts = slice->points;
          auto i = trail.trace.after(pts, epoch,
                                     [](const auto& o) { return o.timeMs; });
          // Do not skip bad rows to manufacture a bracket across a barrier.
          auto time = [](const auto& o) -> qint64 {
            using net::adsb::Source;
            return o.hasPosition && !o.ambiguous && !(o.flags & 1) &&
                           (o.source == Source::Adsb ||
                            o.source == Source::Adsr)
                       ? o.timeMs
                       : 0;
          };
          if (i) context.before = time(pts[i - 1]);
          if (i < qsizetype(pts.size())) context.after = time(pts[i]);
          if (context.before && context.after) context.trace = Trace::Available;
        }
      }
    }

    trail.address = r.address;
    bool stopped = r.frozen || r.status.startsWith("coast");
    if (stopped) {
      context.barrier = r.frozen ? Barrier::Freeze : Barrier::Coast;
      context.barrierTime = r.mrtMs;
      context.rejection = Reject::Barrier;
    } else if (r.location && r.mrtMs <= epoch)
      context.previous = r.mrtMs;
    if (!r.location) continue;
    auto runs = index_.runs.constFind(r.number);
    if (runs == index_.runs.cend()) continue;
    if (stopped) {
      auto it = std::ranges::upper_bound(
          *runs, r.mrtMs, {},
          [](const Run& run) { return run.points.first()->anchor.timeMs; });
      if (it != runs->begin()) {
        const auto& run = *std::prev(it);
        auto last = run.points.last();
        if (last->address == r.address &&
            last->anchor.timeMs >= track.firstMrtMs && run.barrier &&
            (run.barrier->coast || run.barrier->frozen)) {
          context.previous = last->anchor.timeMs;
          context.barrierTime = run.barrier->anchor.timeMs;
          context.barrierReceipt = run.barrier->receiptNs / 1000000;
          context.end = End::Discontinuity;
          if (run.drop) {
            context.drop = run.drop->anchor.timeMs;
            context.dropReceipt = run.drop->receiptNs / 1000000;
          }
        }
      }
      continue;
    }
    // Bind the display segment to the exact observation already delivered to
    // Traffic. A future reuse of this number cannot select a newer run.
    const Run* match = nullptr;
    // Run end times are nondecreasing in accepted receipt order. At equal
    // timestamps more than one run may qualify; reject ambiguous matches.
    auto candidate = std::ranges::lower_bound(
        *runs, r.mrtMs, {},
        [](const Run& run) { return run.points.last()->anchor.timeMs; });
    for (; candidate != runs->end() &&
           candidate->points.first()->anchor.timeMs <= r.mrtMs;
         ++candidate) {
      const Run& run = *candidate;
      const auto& points = run.points;
      const auto it = std::ranges::lower_bound(
          points, r.mrtMs, {},
          [](const Measurement* m) { return m->anchor.timeMs; });
      if ((*it)->anchor.timeMs != r.mrtMs ||
          (*it)->anchor.position != *r.location ||
          (*it)->address != r.address ||
          (*it)->receiptNs > playbackMs * 1000000 ||
          (*it)->anchor.timeMs < track.firstMrtMs)
        continue;
      if (match) {
        match = nullptr;
        break;
      }
      match = &run;
    }
    if (!match) {
      context.rejection = Reject::Identity;
      continue;
    }
    if (auto m = match->barrier; m && !match->interruption) {
      context.barrierTime = m->anchor.timeMs;
      context.barrierReceipt = m->receiptNs / 1000000;
      context.barrier = m->acquisition            ? Barrier::Acquisition
                        : m->address != r.address ? Barrier::Identity
                        : m->coast                ? Barrier::Coast
                        : m->frozen               ? Barrier::Freeze
                                                  : Barrier::Invalid;
    }
    const auto* last = match->points.last();
    const auto* next = match->interruption;
    if (trial_) {
      auto it = trial_->state.find(trail.key);
      if (it != trial_->state.end() && it->number == r.number) {
        it->onset = next ? last->anchor.timeMs : 0;
        it->receipt = next ? next->receiptNs / 1000000 : 0;
      }
    }
    if (next && next->receiptNs / 1000000 - last->anchor.timeMs >
                    net::TrackRecovery::maxDurationMs)
      next = nullptr;
    const net::Reconstruction* recovery = nullptr;
    const bool delivered = last->anchor.timeMs == r.mrtMs;
    const bool early = !receiptOnly_ && last->address == r.address &&
                       match->motionReadyMs <= epoch &&
                       last->receiptNs > playbackMs * 1000000;
    if (assisted_ && next && (delivered || early)) {
      auto key = net::adsb::normalizeIcao(r.address);
      auto interest = key ? interests_.find(*key) : interests_.end();
      if (interest != interests_.end()) {
        auto day = QDateTime::fromMSecsSinceEpoch(last->anchor.timeMs,
                                                  QTimeZone::utc())
                       .date();
        if (auto slice = interest->slices.value(day)) {
          const auto receipt = next->receiptNs / 1000000;
          if (interest->recoveryStart != last) {
            interest->recoveryStart = last;
            interest->recovery = net::Reconstruction::between(
                last->anchor, next->anchor, receipt, *slice);
          }
          if (interest->recovery) recovery = &*interest->recovery;
          // An early path can move the symbol, never extend the lifetime.
          if (recovery && delivered)
            recoveries_.insert(
                r.number, {r.address, r.mrtMs, next->anchor.timeMs, receipt});
        }
      }
    }

    const auto& sequence = match->points;
    auto cursor = trail.radar.after(sequence, epoch,
                                    [](auto m) { return m->anchor.timeMs; });
    if (cursor) context.previous = sequence[cursor - 1]->anchor.timeMs;
    auto successor =
        cursor < sequence.size() ? sequence[cursor] : match->interruption;
    if (match->drop) {
      context.drop = match->drop->anchor.timeMs;
      context.dropReceipt = match->drop->receiptNs / 1000000;
    }
    if (successor) {
      context.next = successor->anchor.timeMs;
      context.receipt = successor->receiptNs / 1000000;
      context.end = End::Successor;
    } else if (context.drop)
      context.end = End::Drop;
    else if (match->discontinuity)
      context.end = End::Discontinuity;
    else if (working_)
      context.end = End::Loading;
    else if (context.horizon && !snapshots.isEmpty() &&
             horizon > snapshots.lastKey())
      context.end = End::Horizon;

    if (!recovery && match->discontinuity && epoch >= *match->discontinuity) {
      context.rejection = next                  ? Reject::Validation
                          : match->interruption ? Reject::Duration
                                                : Reject::Barrier;
      continue;
    }
    context.method = Method::Clamp;
    context.rejection = Reject::None;
    if (recovery)
      context.method = recovery->smoothed() && epoch <= next->anchor.timeMs
                           ? Method::Smoothed
                           : Method::Recovery;
    else if (epoch <= last->anchor.timeMs)
      context.method = Method::Hermite;
    else if (!successor)
      context.rejection = Reject::NoSuccessor;
    else if (!next)
      context.rejection = Reject::Duration;
    else
      context.rejection = context.trace == Surveillance::Trace::Available
                              ? Reject::Validation
                              : Reject::NoTrace;
    const auto sample = [&](qint64 when,
                            bool countSample = true) -> std::optional<QPointF> {
      const auto& points = match->points;
      if (recovery && when >= last->anchor.timeMs &&
          when <= next->receiptNs / 1000000)
        return recovery->at(when);
      if (when < track.firstMrtMs || when > points.last()->anchor.timeMs)
        return {};
      const auto hi = when == epoch
                          ? points.begin() + cursor -
                                (cursor && context.previous == when ? 1 : 0)
                          : std::ranges::lower_bound(points, when, {},
                                                     [](const Measurement* m) {
                                                       return m->anchor.timeMs;
                                                     });
      if ((*hi)->anchor.timeMs == when) return (*hi)->anchor.position;
      if (hi == points.begin()) return {};
      auto lo = *std::prev(hi);
      if (assisted_ && lo->address == (*hi)->address) {
        auto key = net::adsb::normalizeIcao(lo->address);
        auto interest = key && key == net::adsb::normalizeIcao(r.address)
                            ? interests_.find(*key)
                            : interests_.end();
        if (interest != interests_.end()) {
          auto day =
              QDateTime::fromMSecsSinceEpoch(when, QTimeZone::utc()).date();
          if (auto slice = interest->slices.value(day)) {
            auto& segments = interest->segments;
            auto descriptor = segments.find(lo);
            if (descriptor == segments.end()) {
              if (segments.size() >= 32) segments.clear();
              const char* reason = nullptr;
              descriptor = segments.insert(
                  lo, net::Reconstruction::between(lo->anchor, (*hi)->anchor,
                                                   (*hi)->receiptNs / 1000000,
                                                   *slice, &reason));
              if (*descriptor)
                ++counts_.accepted;
              else {
                ++counts_.rejected;
                ++counts_.rejectedByReason[QString::fromLatin1(reason)];
              }
            }
            if (when == epoch && !*descriptor)
              context.rejection = Reject::Validation;
            if (*descriptor) {
              if (when == epoch)
                ++counts_.current;
              else if (countSample)
                ++counts_.history;
              if (when == epoch)
                context.method = (*descriptor)->smoothed() ? Method::Smoothed
                                                           : Method::Assisted;
              return (*descriptor)->at(when);
            }
          }
        }
      }
      return net::TrajectorySegment::between(lo->anchor, (*hi)->anchor)
          ->at(when);
    };
    // Past the run endpoint, the latest received TAIS report can still be
    // older than the position already reconstructed from the archive.
    const auto displayTime = std::min(
        epoch, recovery ? next->receiptNs / 1000000 : last->anchor.timeMs);
    const auto current = sample(displayTime);
    FusionTrack display{current.value_or(*r.location), {}, {}};
    // Sample within this track generation, on the same path as the symbol.
    constexpr qint64 tangentIntervalMs = 500;
    if (current && displayTime == epoch) {
      if (auto prior = sample(epoch - tangentIntervalMs, false)) {
        const double east =
            math::normalizeLongitude(current->x() - prior->x()) *
            radar::longitudeScaleFactorForLat(current->y());
        const QPointF degrees(east, current->y() - prior->y());
        if (!degrees.isNull())
          display.velocity = degrees * (60. * 3600000 / tangentIntervalMs);
      }
    }
    constexpr qint64 historyInterval = 4500;
    const auto historyEpoch =
        epoch - (epoch - track.firstMrtMs) % historyInterval;

    if (recovery) {
      trail.recoveredMs = displayTime;
      trail.recoveredPosition = display.position;
    } else if (assisted_ && trail.recoveredMs > displayTime &&
               epoch >= trail.recoveredMs) {
      // The next report has arrived, but a later bracket might still be
      // loading. Keep the position already shown through receipt latency.
      context.method = Method::Held;
      display.position = trail.recoveredPosition;
      display.velocity.reset();
    }

    for (int i = 1; i <= historyCount; ++i) {
      const auto stamp = historyEpoch - i * historyInterval;
      if (trail.dots.contains(stamp)) continue;
      if (auto dot = sample(stamp)) trail.dots.insert(stamp, *dot);
    }
    while (trail.dots.size() > historyCount)
      trail.dots.erase(trail.dots.begin());
    display.history = history(r.number);
    displayed_.insert(r.number, display);
  }
  if (assisted_ && epoch % 10000 == 0 &&
      qEnvironmentVariableIsSet("STARS_FUSION_STATS"))
    qCInfo(fusionLog)
        << "Fusion subscriptions/current/history/segment accepts/rejects"
        << counts_.subscriptions << counts_.current << counts_.history
        << counts_.accepted << counts_.rejected << counts_.rejectedByReason;
  return true;
}
}  // namespace stars
