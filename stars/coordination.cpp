#include <QRegularExpression>
#include <algorithm>
#include <cmath>

#include "net/archive.h"
#include "stars.h"

namespace stars {
// Replay uses receipt order. In particular, an eventual OFF report or a
// future radar association must never select which runway entry to display.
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
    for (auto& c : coordination_) c.entries.clear();
    updateListRows();
  }
}

bool STARSPane::updateCoordination(const net::TaisCache& cache) {
  if (!inferDepartures_ || coordination_.isEmpty() || !cache.configured())
    return false;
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
      for (auto e : std::as_const(surface->departures)) {
        if (e.triggerNs > trafficMs_ * 1000000LL) break;
        // Bound the lifetime even if a radar association never arrives.
        if (trafficMs_ - e.triggerNs / 1000000 >= 90000) continue;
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
    changed |= next.size() != c.entries.size();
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
