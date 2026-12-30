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
}  // namespace

// Keep the lookahead private to this list. Index each immutable TAIS part
// off the UI thread, without advancing Traffic or creating future tracks.
struct STARSPane::DepartureTimeline {
  struct Association {
    QString airport;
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
      if (it.key() * 1000000000LL > now + kLeadNs) break;
      const auto window = windows.constFind(it.key());
      if (window == windows.cend() || !window->work.isFinished()) break;
      const auto entries = window->work.result();
      for (const auto& a : entries) {
        if (a.entry.triggerNs > now) break;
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
  AirportSurface(const QString& airport, const net::ArchiveSource& source)
      : positions(airport, {source.directory, source.bucket, false, "AT"}),
        movements(airport, {source.directory, source.bucket, false, "SE"}) {}

  bool sample(qint64 ms, const QString& airport,
              const QMap<QString, QList<double>>& headings) {
    positions.prepare(ms / 1000, 300);
    movements.prepare(ms / 1000, 300);
    auto a = positions.snapshots(), s = movements.snapshots();
    // Build the timeline only when a five-minute snapshot changes. The
    // display below gates each inferred message by its exact receipt time.
    if (a == at && s == se) return false;
    at = std::move(a);
    se = std::move(s);
    departures.clear();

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
    surfaces_.clear();
    departureTimeline_.reset();
    for (auto& c : coordination_) c.entries.clear();
    updateListRows();
  }
}

bool STARSPane::updateCoordination(const net::TaisCache& cache) {
  if (!inferDepartures_ || coordination_.isEmpty() || !cache.configured())
    return false;
  if (!departureTimeline_)
    departureTimeline_ = std::make_shared<DepartureTimeline>();
  departureTimeline_->sample(cache, trafficMs_ * 1000000LL);
  bool changed = false;
  QSet<QString> sampled;
  for (auto& c : coordination_) {
    auto& surface = surfaces_[c.airport];
    if (!surface)
      surface = std::make_shared<AirportSurface>(c.airport, cache.source());
    if (!sampled.contains(c.airport)) {
      changed |= surface->sample(trafficMs_, c.airport, runwayHeadings_);
      sampled.insert(c.airport);
    }
    QList<CoordinationEntry> next;
    if (archiveAvailable_)
      for (const auto& association :
           std::as_const(departureTimeline_->upcoming)) {
        if (association.airport != c.airport &&
            !(c.airport.startsWith('K') &&
              c.airport.mid(1) == association.airport))
          continue;
        auto e = association.entry;
        for (const auto& roll : std::as_const(surface->departures)) {
          if (roll.gufi != e.gufi || roll.triggerNs > e.triggerNs + kLeadNs)
            continue;
          if (e.acid.isEmpty()) e.acid = roll.acid;
          if (e.beacon.isEmpty()) e.beacon = roll.beacon;
          if (e.fix.isEmpty()) e.fix = roll.fix;
          e.wake = roll.wake;
          break;
        }
        if (e.acid.isEmpty()) continue;
        bool acquired = false;
        const auto& plans = traffic_.flightPlans();
        for (auto it = plans.cbegin(); it != plans.cend(); ++it) {
          if (it->plan.gufi != e.gufi) continue;
          if (!it->pending || !it->track.isEmpty() || it->plan.deleted)
            acquired = true;
          e.identity = it.key() + '@' + QString::number(it->firstSeen);
        }
        if (acquired) continue;
        e.acknowledged = c.automatic;
        for (const auto& previous : std::as_const(c.entries))
          if (previous.gufi == e.gufi) e.acknowledged = previous.acknowledged;
        next.append(e);
      }
    changed |= next.size() != c.entries.size() ||
               !std::equal(next.cbegin(), next.cend(), c.entries.cbegin(),
                           [](const auto& a, const auto& b) {
                             return a.identity == b.identity;
                           });
    c.entries = std::move(next);
  }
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
