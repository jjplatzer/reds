#include <QRegularExpression>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>

#include "net/archive.h"
#include "stars.h"

namespace stars {
namespace {
// Playback estimate only. TAIS ptdTime on a departure is its planned
// departure time, not the time the tower sent a coordination message.
constexpr int kCoordinationLeadSeconds = 60;
static_assert(kCoordinationLeadSeconds < net::TaisCache::lookaheadSeconds);
constexpr qint64 kLeadNs = kCoordinationLeadSeconds * 1000000000LL;
// A ground identification may precede the coordination message by minutes.
constexpr int kPlanLeadSeconds = 600;
constexpr qint64 kPlanLeadNs = kPlanLeadSeconds * 1000000000LL;
}  // namespace

int STARSPane::departureLookaheadSeconds() const {
  if (inferDepartures_ && !tcp_.isEmpty()) return kPlanLeadSeconds + 1;
  return net::TaisCache::lookaheadSeconds;
}

// Keep the lookahead private to the lists. Index each immutable TAIS part
// off the UI thread, without advancing Traffic or creating future tracks.
struct STARSPane::DepartureTimeline {
  struct Association {
    QString airport, owner, proposedTime;
    CoordinationEntry entry;
  };
  struct Window {
    std::shared_ptr<const net::TaisWindow> source;
    QFuture<QList<Association>> work;
  };
  QMap<qint64, Window> windows;
  QList<Association> upcoming;

  static QList<Association> index(
      const std::shared_ptr<const net::TaisWindow>& source) {
    QList<Association> result;
    QSet<QString> seen;
    for (const auto& d : source->events) {
      if (!d.root.isEmpty() && d.root != "TATrackAndFlightPlan") continue;
      for (const auto& r : net::parseTrackReports(d.body, d.facility)) {
        if (!r.plan || r.number.isEmpty() || !r.location || r.pseudo ||
            r.frozen || r.status != "active")
          continue;
        const auto& f = *r.plan;
        if (f.deleted || f.suspended || f.gufi.isEmpty() ||
            seen.contains(f.gufi) ||
            (f.type != "P" && f.type != "D" && !f.type.startsWith("DEP")))
          continue;
        seen.insert(f.gufi);
        const auto origin = f.origin.isEmpty() ? f.airport.toUpper() : f.origin;
        if (origin.isEmpty()) continue;
        const auto beacon =
            f.assignedBeacon.isEmpty() || f.assignedBeacon == "0000"
                ? r.beacon
                : f.assignedBeacon;
        result.append({origin,
                       f.cps,
                       f.ptdTime,
                       {f.gufi,
                        f.acid,
                        beacon,
                        f.exitFix,
                        {},
                        "COORD/" + f.gufi,
                        d.receivedNs - kLeadNs}});
      }
    }
    return result;
  }

  void sample(const net::TaisCache& cache, qint64 now) {
    const auto snapshots = cache.snapshots();
    windows.removeIf(
        [&](auto it) { return snapshots.value(it.key()) != it->source; });
    for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it) {
      if (!it.value() || windows.contains(it.key())) continue;
      windows.insert(
          it.key(), {it.value(),
                     QtConcurrent::run(&DepartureTimeline::index, it.value())});
    }
    upcoming.clear();
    // An update across a bucket boundary must not reintroduce a flight.
    // Wait for earlier windows before accepting a later first sighting.
    QSet<QString> seen;
    for (auto it = snapshots.cbegin(); it != snapshots.cend(); ++it) {
      if (it.key() * 1000000000LL > now + kPlanLeadNs) break;
      const auto window = windows.constFind(it.key());
      if (window == windows.cend() || !window->work.isFinished()) break;
      const auto entries = window->work.result();
      for (const auto& a : entries) {
        if (a.entry.triggerNs + kLeadNs > now + kPlanLeadNs) break;
        if (seen.contains(a.entry.gufi)) continue;
        seen.insert(a.entry.gufi);
        if (now < a.entry.triggerNs + kLeadNs) upcoming.append(a);
      }
    }
  }
};

// Surface motion supplies optional supporting fields. A crossing or an
// unassociated surface target cannot create a coordination message.
struct STARSPane::AirportSurface {
  net::TaisCache positions, movements;
  net::TaisCache::Snapshots at, se;

  QList<CoordinationEntry> departures;
  QMap<QString, QList<net::SurfaceEvent>> ground;
  std::optional<qint64> identified(const CoordinationEntry& entry,
                                   qint64 now) const {
    const auto it = ground.constFind(entry.gufi);
    if (it == ground.cend()) return {};
    for (const auto& report : *it) {
      if (report.ns > now) break;
      if (now - report.ns <= 300000000000LL && report.acid == entry.acid &&
          (entry.beacon.isEmpty() || report.beacon == entry.beacon))
        return report.ns;
    }
    return {};
  }
  AirportSurface(const QString& airport, const net::ArchiveSource& source)
      : positions(airport, {source.directory, source.bucket, false, "AT"}),
        movements(airport, {source.directory, source.bucket, false, "SE"}) {}

  bool sample(qint64 ms, const QString& airport,
              const QMap<QString, QList<double>>& headings) {
    positions.prepare(ms / 1000, 300);
    if (!headings.isEmpty()) movements.prepare(ms / 1000, 300);
    auto a = positions.snapshots(), s = movements.snapshots();
    // Build the timeline only when a five-minute snapshot changes. The
    // display below gates each inferred message by its exact receipt time.
    if (a == at && s == se) return false;
    at = std::move(a);
    se = std::move(s);
    departures.clear();
    ground.clear();

    QList<const net::SurfaceEvent*> events;
    for (const auto* snapshots : {&at, &se}) {
      for (auto it = snapshots->cbegin(); it != snapshots->cend(); ++it) {
        if (!it.value()) continue;
        for (const auto& e : it.value()->surface) events.append(&e);
      }
    }
    std::stable_sort(events.begin(), events.end(),
                     [](auto x, auto y) { return x->ns < y->ns; });
    QMap<QString, const net::SurfaceEvent*> ids, entries;
    QSet<QString> triggered;
    for (const auto* e : std::as_const(events)) {
      if (e->event == "runwayin") {
        entries[e->stid] = e;
        continue;
      }
      if (e->event == "runwayout") {
        const auto* entry = entries.value(e->stid);
        if (entry && entry->gufi == e->gufi && entry->runway == e->runway)
          entries.remove(e->stid);
        continue;
      }
      if (e->onGround && !e->acid.isEmpty()) ground[e->gufi].append(*e);
      if (!e->acid.isEmpty()) ids[e->stid] = e;
      if (e->heading < 0) continue;
      const auto* entry = entries.value(e->stid);
      const auto* id = ids.value(e->stid);
      if (!entry || !id || e->ns - entry->ns > 300000000000LL ||
          e->ns - id->ns > 300000000000LL || id->gufi != entry->gufi ||
          triggered.contains(id->gufi) ||
          (!e->gufi.isEmpty() && e->gufi != id->gufi) ||
          (!entry->acid.isEmpty() && entry->acid != id->acid) ||
          (!entry->beacon.isEmpty() && entry->beacon != id->beacon))
        continue;
      const auto axes = headings.value(airport + "/" + entry->runway);
      if (std::none_of(axes.begin(), axes.end(), [&](double axis) {
            return std::abs(std::remainder(e->heading - axis, 360.)) <= 12;
          }))
        continue;
      triggered.insert(id->gufi);
      departures.append({id->gufi, id->acid, id->beacon, id->fix, id->wake,
                         "SMES/" + id->gufi, e->ns});
    }
    return true;
  }
};

QJsonObject STARSPane::coordinationDefaults() const {
  QJsonObject channels;
  for (auto it = coordination_.cbegin(); it != coordination_.cend(); ++it)
    if (!it->sender)
      channels[it.key()] = QJsonObject{{"title", it->title},
                                       {"autoAcknowledge", it->defaultAuto}};
  return channels;
}

void STARSPane::setCoordinationSettings(const QJsonObject& settings) {
  const auto overrides = settings["autoAcknowledge"].toObject();
  for (auto it = coordination_.begin(); it != coordination_.end(); ++it)
    if (!it->sender)
      it->automatic = overrides[it.key()].toBool(it->defaultAuto);
  titleSeconds_ = std::clamp(settings["titleSeconds"].toInt(30), 1, 600);
  inferDepartures_ = settings["inferDepartures"].toBool(true);
  if (!inferDepartures_) {
    pendingDepartures_.clear();
    surfaces_.clear();
    departureTimeline_.reset();
    for (auto& c : coordination_) c.entries.clear();
    updateListRows();
  }
}

bool STARSPane::updateCoordination(const net::TaisCache& cache) {
  if (!inferDepartures_ || tcp_.isEmpty() || !cache.configured()) return false;
  if (!departureTimeline_)
    departureTimeline_ = std::make_shared<DepartureTimeline>();
  const qint64 now = trafficMs_ * 1000000LL;
  departureTimeline_->sample(cache, now);
  bool changed = false;
  QMap<QString, net::ListedPlan> pending;
  QMap<QString, QList<CoordinationEntry>> messages;
  QSet<QString> sampled;
  const auto surfaceFor = [&](const QString& airport) -> const AirportSurface& {
    auto& surface = surfaces_[airport];
    if (!surface)
      surface = std::make_shared<AirportSurface>(airport, cache.source());
    if (!sampled.contains(airport)) {
      changed |= surface->sample(trafficMs_, airport, runwayHeadings_);
      sampled.insert(airport);
    }
    return *surface;
  };
  if (archiveAvailable_) {
    const auto& plans = traffic_.flightPlans();
    for (const auto& association :
         std::as_const(departureTimeline_->upcoming)) {
      auto e = association.entry;
      QString owner = association.owner;
      bool recorded = false, acquired = false;
      for (auto it = plans.cbegin(); it != plans.cend(); ++it) {
        if (it->plan.gufi != e.gufi) continue;
        recorded = true;
        if (!it->pending || !it->track.isEmpty() || it->plan.deleted ||
            it->plan.suspended)
          acquired = true;
        if (!it->plan.cps.isEmpty()) owner = it->plan.cps;
        e.identity = it.key() + '@' + QString::number(it->firstSeen);
      }
      if (acquired) continue;
      const auto airport = airportKey(association.airport);
      owner = departureOwner(owner);
      // A pending plan can exist without a tower coordination channel.
      // Require a matching ground identity already received by playback.
      if (owner == tcp_ && !recorded && !e.acid.isEmpty()) {
        const auto identified = surfaceFor(airport).identified(e, now);
        if (identified) {
          const auto key = "DEP/" + e.gufi;
          auto& plan = pending[key];
          plan.firstSeen =
              std::max(*identified, e.triggerNs + kLeadNs - kPlanLeadNs) /
              1000000;
          if (const auto old = pendingDepartures_.constFind(key);
              old != pendingDepartures_.cend() && old->firstSeen <= trafficMs_)
            plan.firstSeen = old->firstSeen;
          plan.plan.gufi = e.gufi;
          plan.plan.acid = e.acid;
          plan.plan.assignedBeacon = e.beacon;
          plan.plan.type = "P";
          plan.plan.origin = airport;
          plan.plan.exitFix = e.fix;
          plan.plan.ptdTime = association.proposedTime;
          plan.plan.cps = owner;
          e.identity = key + '@' + QString::number(plan.firstSeen);
        }
      }
      if (now < e.triggerNs) continue;
      // TI 6191.409 §5.2.3: send to the pending owner, not every receiver.
      for (auto it = coordination_.cbegin(); it != coordination_.cend(); ++it) {
        if (airport != it->airport) continue;
        const auto receiver = owner.isEmpty() && it->receivers.size() == 1
                                  ? *it->receivers.cbegin()
                                  : owner;
        if (!it->sender && receiver != tcp_) continue;
        if (it->sender && !it->receivers.isEmpty() &&
            !it->receivers.contains(receiver))
          continue;
        auto message = e;
        for (const auto& roll : surfaceFor(airport).departures) {
          if (roll.gufi != e.gufi || roll.triggerNs > e.triggerNs + kLeadNs)
            continue;
          if (message.acid.isEmpty()) message.acid = roll.acid;
          if (message.beacon.isEmpty()) message.beacon = roll.beacon;
          if (message.fix.isEmpty()) message.fix = roll.fix;
          message.wake = roll.wake;
          break;
        }
        if (message.acid.isEmpty()) continue;
        message.acknowledged = it->automatic;
        for (const auto& previous : it->entries)
          if (previous.gufi == e.gufi)
            message.acknowledged = previous.acknowledged;
        messages[it.key()].append(message);
      }
    }
  }
  for (auto it = coordination_.begin(); it != coordination_.end(); ++it) {
    auto next = messages.take(it.key());
    changed |= next.size() != it->entries.size() ||
               !std::equal(next.cbegin(), next.cend(), it->entries.cbegin(),
                           [](const auto& a, const auto& b) {
                             return a.identity == b.identity;
                           });
    it->entries = std::move(next);
  }
  surfaces_.removeIf([&](auto it) { return !sampled.contains(it.key()); });
  changed |= pending.keys() != pendingDepartures_.keys();
  pendingDepartures_ = std::move(pending);
  return changed;
}

QStringList STARSPane::coordinationText(const QString& id) const {
  const auto& c = *coordination_.constFind(id);
  if (c.entries.isEmpty() && !c.alwaysTitle && coordinationTitles_.hasExpired())
    return {};
  QStringList rows{c.title + (c.automatic ? "    AUTO" : "")};
  const int lines = prefs_.lists.value(id).lines;
  if (c.more && c.entries.size() > lines)
    rows.append(QString("MORE: %1/%2").arg(lines).arg(c.entries.size()));
  for (int i = 0; i < lines && i < c.entries.size(); ++i) {
    const auto& e = c.entries[i];
    const int n = c.sender
                      ? i + 1
                      : tabNumbers_.value(tcp_).assigned.value(e.identity, -1);
    const auto line = c.numbers && n >= 0 ? QString::number(n) : QString{};
    const auto heavy = e.wake == "H" || e.wake == "J" ? e.wake : QString{};
    rows.append(QString("     %1%2 %3 %4 %5 %6")
                    .arg(line, 2)
                    .arg(e.acknowledged ? '+' : ' ')
                    .arg(e.acid, -8)
                    .arg(e.beacon, 4)
                    .arg(heavy, 1)
                    .arg(e.fix));
  }
  return rows;
}

void STARSPane::coordinationCommand() {
  const auto run = [&]() -> QString {
    if (input_ == "T" || input_ == "TE" || input_ == "TI") {
      const bool show =
          input_ == "TE" || (input_ == "T" && coordinationTitles_.hasExpired());
      coordinationTitles_.setRemainingTime(show ? titleSeconds_ * 1000 : 0);
      return {};
    }
    static const QRegularExpression automatic("^(P[A-Z0-9]{1,3}) ([AM])\\*$");
    const auto match = automatic.match(input_);
    if (match.hasMatch()) {
      auto it = coordination_.find(match.captured(1));
      if (it == coordination_.end() || it->sender) return "ILL FNCT";
      it->automatic = match.captured(2) == "A";
      return {};
    }
    bool receiver = false, numeric = false;
    const auto number = input_.toInt(&numeric);
    const bool line = numeric && input_.size() <= 2;
    CoordinationEntry* selected = nullptr;
    for (auto& c : coordination_) {
      if (c.sender) continue;
      receiver = true;
      for (auto& e : c.entries) {
        if (input_.isEmpty() ? e.acknowledged
                             : (input_ != e.acid && input_ != e.beacon &&
                                !(line && tabNumbers_[tcp_].assigned.value(
                                              e.identity, -1) == number)))
          continue;
        if (selected) return "MULTIPLE FLIGHT";
        selected = &e;
      }
    }
    if (!receiver) return "ILL FNCT";
    if (!selected) return line ? "ILL LINE" : "NO FLIGHT";
    if (selected->acknowledged) return "DUP CMD";
    selected->acknowledged = true;
    return {};
  };
  response_ = run();
  if (response_.isEmpty()) {
    input_.clear();
    mode_ = Mode::None;
  }
}
}  // namespace stars
