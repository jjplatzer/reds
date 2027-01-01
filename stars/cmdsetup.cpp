#include <QDateTime>
#include <QRegularExpression>
#include <QTimeZone>
#include <cmath>
#include <numbers>
#include <tuple>

#include "radar/magnetic.h"
#include "stars.h"

namespace stars {
bool STARSPane::setupList(std::optional<QPointF> position) {
  if ((position && input_ == "S") || input_ == "TX" || input_ == "TM" ||
      input_ == "TO" || input_ == "TQ") {
    const bool valid =
        position ? input_ != "TO" : input_ == "TO" || input_ == "TX";
    if (!valid) {
      response_ = "FORMAT";
      return true;
    }
    auto& list = prefs_.lists[input_ == "TO" ? QStringLiteral("TQ") : input_];
    if (position) {
      list.position = *position;
      list.visible = true;
    } else
      list.visible = !list.visible;
    input_.clear();
    response_.clear();
    mode_ = Mode::None;
    return true;
  }
  const auto id = input_.section(' ', 0, 0);
  if (id == "S")
    return false;  // Preserve the S-prefixed general information commands.
  if (!prefs_.lists.contains(id) && !id.startsWith('P')) return false;
  static const QRegularExpression syntax(
      "^(T|TV|TC|TL|TRA|TN|P[A-Z0-9]{1,3})(?: ([0-9]+))?$");
  const auto match = syntax.match(input_);
  if (!match.hasMatch() ||
      (match.hasCaptured(2) &&
       (position || id == "TL" || id == "TRA" || id == "TN"))) {
    response_ = "FORMAT";
    return true;
  }
  int lines = 0;
  if (match.hasCaptured(2)) {
    lines = match.captured(2).toInt();
    if (lines < 1 || lines > 100) {
      response_ = "ILL PARAM";
      return true;
    }
  }
  if ((id == "TN" && crda_.pairs.isEmpty()) ||
      (id == "TL" && facilityStations_.isEmpty()) ||
      (id.startsWith('P') && !coordination_.contains(id) &&
       (!prefs_.lists.contains(id) ||
        id.mid(1).toInt() > towerLists_.size()))) {
    response_ = "ILL FNCT";
    return true;
  }
  if (coordination_.contains(id) && !position && !lines) {
    response_ = "FORMAT";
    return true;
  }
  auto& list = prefs_.lists[id];
  if (position) list.position = *position;
  if (lines) list.lines = lines;
  list.visible = position || lines || !list.visible;
  input_.clear();
  response_.clear();
  mode_ = Mode::None;
  return true;
}

namespace {
QString usable(QString text) {
  static const QSet<QString> missing{"UNASSIGNED", "UNKNOWN", "UNAVAILABLE",
                                     "UNDEFINED",  "NONE",    "PENDING"};
  return missing.contains(text) ? QString{} : text;
}
bool departure(const QString& type) {
  return type == "P" || type == "D" || type.startsWith("DEP");
}
bool arrival(const QString& type) {
  return type == "A" || type.startsWith("ARR");
}
QString altitude(std::optional<int> feet) {
  if (!feet) return "OR ";
  int hundreds = qRound(*feet / 100.);
  return hundreds < 0 ? "N" + QString::number(-hundreds).rightJustified(2, '0')
                      : QString::number(hundreds).rightJustified(3, '0');
}
}  // namespace

void STARSPane::selectReadout(const QString& identifier, const QString& track) {
  const bool info = input_.startsWith('Z');
  static const QRegularExpression syntax("^[A-Z0-9]{1,8}$");
  if (!identifier.isEmpty() && !syntax.match(identifier).hasMatch()) {
    response_ = "FORMAT";
    return;
  }
  readoutPlans_.clear();
  auto plans = traffic_.flightPlans();
  if (!info && !pendingDepartures_.isEmpty()) plans.insert(pendingDepartures_);
  bool numeric = false;
  const int number = identifier.toInt(&numeric);
  QString selected = track;
  for (auto it = plans.cbegin();
       it != plans.cend() && !(info && identifier.isEmpty()); ++it) {
    const auto& p = *it;
    const QString identity = it.key() + '@' + QString::number(p.firstSeen);
    if (identifier.isEmpty()
            ? !track.isEmpty() && p.track == track
            : p.plan.acid == identifier ||
                  p.plan.assignedBeacon == identifier ||
                  (numeric && identifier.size() <= 2 &&
                   tabNumbers_[tcp_].assigned.value(identity, -1) == number)) {
      if (!info) {
        readoutPlans_.append({it.key(), p.firstSeen});
      } else if (traffic_.tracks().contains(p.track)) {
        if (!selected.isEmpty()) {
          response_ = "ILL TRK";
          return;
        }
        selected = p.track;
      }
    }
  }
  if (info) {
    const auto target = traffic_.tracks().constFind(selected);
    if (target == traffic_.tracks().cend()) {
      response_ = "ILL TRK";
      return;
    }
    readoutTrack_ = selected;
    readoutFirstMrt_ = target->firstMrtMs;
    updateTrackReadout();
  } else if (readoutPlans_.isEmpty()) {
    response_ = "NO FLIGHT";
    return;
  }
  readoutIdentifier_ = readoutPlans_.size() > 1 ? identifier : QString{};
  input_.clear();
  response_.clear();
  mode_ = Mode::None;
}

// TI 6191.409 Table 6-1. Retain the last readout on freeze or drop,
// never following a recycled track number into a new generation.
void STARSPane::updateTrackReadout() {
  const auto& tracks = traffic_.tracks();
  const auto it = tracks.constFind(readoutTrack_);
  if (it == tracks.cend() || it->firstMrtMs != readoutFirstMrt_ ||
      (it->report.frozen && !trackText_.isEmpty())) {
    readoutTrack_.clear();
    return;
  }
  const auto& r = it->report;
  QString text = "TK:" + r.number;
  if (r.location && r.velocity && !r.velocity->isNull()) {
    const auto heading =
        std::atan2(r.velocity->x(), r.velocity->y()) * 180 / std::numbers::pi +
        radar::magneticVariationAt(*r.location);
    text += QStringLiteral(" HD:%1").arg((qRound(heading) + 360) % 360, 3, 10,
                                         QLatin1Char('0'));
  }
  if (r.verticalRate)
    text += " AR:" + QString::number(qRound(*r.verticalRate / 60));
  if (r.location) {
    const auto dms = [](double value, int width) {
      const int seconds = qRound(std::abs(value) * 3600);
      return QString::number(seconds / 3600 * 10000 + seconds / 60 % 60 * 100 +
                             seconds % 60)
          .rightJustified(width, '0');
    };
    text += '\n' + dms(r.location->y(), 6) +
            (r.location->y() < 0 ? "S/" : "N/") + dms(r.location->x(), 7) +
            (r.location->x() < 0 ? "W" : "E");
  }
  // TAIS does not identify the originating center or supply a TCID.
  if (r.plan)
    text +=
        "\nSF/E/T/A:" + r.plan->sfpn + '/' + r.plan->ecid + "//" + r.plan->acid;
  else if (!r.beacon.isEmpty())
    text += '\n' + r.beacon;
  trackText_ = std::move(text);
  if (r.frozen) readoutTrack_.clear();
}

QString STARSPane::suspendedAltitudeText(const net::FlightPlan& plan,
                                         std::optional<int> modeC,
                                         const QString& beacon) {
  if (modeC) return altitude(modeC);
  if (plan.pilotReportedAltitude)
    return altitude(plan.pilotReportedAltitude) + '*';
  // A beacon return without Mode C is not a primary-only return.
  return beacon.isEmpty() ? QStringLiteral("RDR") : QString{};
}

QString STARSPane::flightPlanReadout() const {
  const auto& [key, generation] = readoutPlans_.front();
  const auto& plans =
      key.startsWith("DEP/") ? pendingDepartures_ : traffic_.flightPlans();
  const auto it = plans.constFind(key);
  if (it == plans.cend() || it->firstSeen != generation) return "NO FLIGHT";
  const auto& f = it->plan;
  const auto mark = [&](QString field) {
    return !field.isEmpty() && field == readoutIdentifier_ ? '[' + field + ']'
                                                           : field;
  };
  const auto line = [](QStringList fields) {
    fields.removeAll(QString{});
    return fields.join(' ');
  };
  QString aircraft = usable(f.aircraftType);
  if (!aircraft.isEmpty()) {
    QString category = usable(f.category);
    if (f.rnav) category += '^';
    const QString suffix = usable(f.equipmentSuffix);
    if (!category.isEmpty() || !suffix.isEmpty()) aircraft += '/' + category;
    if (!suffix.isEmpty()) aircraft += '/' + suffix;
  }
  int feet = f.requestedAltitude;
  const auto& tracks = traffic_.tracks();
  const auto track = tracks.constFind(it->track);
  if (track != tracks.cend() && track->report.plan &&
      track->report.plan->sfpn == f.sfpn && track->report.plan->acid == f.acid)
    feet = requestedAltitudeEdit(*track).value_or(feet);
  const QString requested = feet > 0 ? "R" + altitude(feet) : QString{};
  const QString suspended =
      f.suspended && !it->track.isEmpty()
          ? suspendedAltitudeText(f, it->altitude, it->beacon)
          : QString{};
  const QString entry = usable(f.entryFix), exit = usable(f.exitFix);
  const QString acid = mark(f.acid), code = mark(usable(f.assignedBeacon));
  QStringList rows;
  if (departure(f.type) && !it->pending) {
    rows << line({acid, code, entry, "D", suspended})
         << line({exit, requested,
                  usable(f.equipmentSuffix).isEmpty() ? QString{} : aircraft});
  } else {
    rows << line({acid, aircraft, code, it->owner.isEmpty() ? f.cps : it->owner,
                  suspended});
    if (departure(f.type))
      rows << line({entry, exit, "P" + f.ptdTime, requested});
    else if (arrival(f.type)) {
      const QString destination = usable(f.destination);
      rows << line({entry, "A" + f.ptdTime,
                    destination.isEmpty() ? usable(f.airport) : destination});
    } else
      rows << line(
          {entry, usable(f.type).left(1), exit, f.vfr ? "VFR" : requested});
  }
  const auto address = net::adsb::normalizeIcao(
      track == tracks.cend() ? it->pendingAddress : track->report.address);
  if (address) rows << address->toUpper();
  if (readoutPlans_.size() > 1) rows << "MORE";
  rows.removeAll(QString{});
  return rows.join('\n');
}

QPointF STARSPane::vfrListPosition() const {
  return {vfrList_.value("x").toInt(5) / 100.,
          vfrList_.value("y").toInt(80) / 100.};
}
void STARSPane::setVfrList(QJsonObject settings) {
  const bool atDefault = prefs_.lists["TV"].position == vfrListPosition();
  vfrList_ = std::move(settings);
  if (atDefault) prefs_.lists["TV"].position = vfrListPosition();
  updateListRows();
}

void STARSPane::TabNumbers::update(const QStringList& ordered,
                                   const QSet<QString>& retained) {
  const QSet<QString> eligible(ordered.cbegin(), ordered.cend());
  assigned.removeIf([&](auto it) {
    return !eligible.contains(it.key()) && !retained.contains(it.key());
  });
  std::array<bool, 100> used{};
  for (int number : assigned) used[number] = true;
  for (const auto& identity : ordered) {
    if (!assigned.contains(identity)) {
      for (int i = 0; i < 100; ++i) {
        const int n = (next + i) % 100;
        if (used[n]) continue;
        assigned[identity] = n;
        used[n] = true;
        next = (n + 1) % 100;
        break;
      }
    }
  }
}

void STARSPane::updateListRows() {
  listRows_.clear();
  const auto& plans = traffic_.flightPlans();
  struct Candidate {
    QString identity;
    const net::ListedPlan* p;
    bool coast, suspend, coastedOut;
    qint64 entered;
  };
  // Reconstruct each owner's tab numbers even when its list is hidden.
  // Pending and VFR plans share the same 100 slots with coast/suspend.
  suspendedLabels_->clear();
  if (!tcp_.isEmpty()) alertSite_->ownerLabels[tcp_] = suspendedLabels_;
  QMap<QString, int> acids, codes;
  QList<Candidate> common;
  QMap<QString, QList<Candidate>> coastLists;
  for (auto it = plans.cbegin(); it != plans.cend(); ++it) {
    const auto& p = *it;
    const auto& f = p.plan;
    if (p.pending || !p.track.isEmpty() || f.suspended) {
      if (!f.acid.isEmpty()) ++acids[f.acid];
      if (!f.assignedBeacon.isEmpty() && f.assignedBeacon != "0000")
        ++codes[f.assignedBeacon];
    }
    const auto visible = traffic_.tracks().constFind(p.track);
    const bool coastedOut =
        p.lastMrt &&
        trafficMs_ >= p.lastMrt + net::Traffic::coastSeconds * 1000 &&
        (visible == traffic_.tracks().cend() || visible->specialCoast);
    const bool coast = !f.suspended && (p.removedFrozenMs || coastedOut);
    if (!p.pending && !f.vfr && !coast && !f.suspended) continue;
    const auto identity = it.key() + '@' + QString::number(p.firstSeen);
    if (!f.suspended && (p.pending || f.vfr))
      common.append({identity, &p, false, false, coastedOut, p.firstSeen});
    if (!coast && !f.suspended) continue;
    QSet<QString> owners{p.owner};
    if (p.track.isEmpty()) owners.insert(f.cps);
    if (coast && !localTCPs_.contains(p.owner)) {
      owners.insert(p.formerOwner);
      if (f.ocr == "PENDING") owners.insert(f.cps);
    }
    for (const auto& owner : owners) {
      if (owner.isEmpty()) continue;
      coastLists[owner].append(
          {identity, &p, coast, f.suspended, coastedOut,
           f.suspended ? p.suspendSince
           : p.removedFrozenMs
               ? p.removedFrozenMs
               : p.lastMrt + net::Traffic::coastSeconds * 1000});
    }
  }
  for (auto it = pendingDepartures_.cbegin(); it != pendingDepartures_.cend();
       ++it) {
    const auto& f = it->plan;
    ++acids[f.acid];
    if (!f.assignedBeacon.isEmpty()) ++codes[f.assignedBeacon];
    common.append({it.key() + '@' + QString::number(it->firstSeen), &*it, false,
                   false, false, it->firstSeen});
  }
  QSet<QString> retained;
  const bool hadSnapshot = vfrListInitialized_;
  vfrListInitialized_ = traffic_.initialized();
  auto previousVfr = std::move(vfrRows_);
  vfrRows_.clear();
  if (!vfrList_.value("removeTerminated").toBool(true)) {
    for (auto it = previousVfr.cbegin(); it != previousVfr.cend(); ++it)
      if (traffic_.planTerminated(it->planKey)) {
        vfrRows_.insert(it.key(), *it);
        retained.insert(it.key());
      }
  }

  const auto earlier = [](const Candidate& a, const Candidate& b) {
    return std::tie(a.entered, a.identity) < std::tie(b.entered, b.identity);
  };
  std::sort(common.begin(), common.end(), earlier);
  // Positions share a numbering history until their first coast/suspend.
  // Keep the common history under the empty position for new owners.
  const auto previous = tabNumbers_[QString{}];
  if (!tabNumbers_.contains(tcp_)) tabNumbers_.insert(tcp_, previous);
  for (auto it = coastLists.begin(); it != coastLists.end(); ++it) {
    std::sort(it->begin(), it->end(), earlier);
    if (!tabNumbers_.contains(it.key())) tabNumbers_.insert(it.key(), previous);
  }

  QList<Candidate> local;
  for (auto it = tabNumbers_.begin(); it != tabNumbers_.end(); ++it) {
    const auto coast = coastLists.value(it.key());
    const bool here = it.key() == tcp_;
    QSet<QString> priority;
    QStringList ordered;
    for (const auto& c : coast) {
      priority.insert(c.identity);
      ordered.append(c.identity);
      if (here) local.append(c);
    }
    for (const auto& c : common) {
      if (priority.contains(c.identity)) continue;
      ordered.append(c.identity);
      if (here) local.append(c);
    }
    if (here)
      for (const auto& channel : std::as_const(coordination_))
        if (!channel.sender)
          for (const auto& entry : channel.entries)
            ordered.append(entry.identity);
    it->update(ordered, retained);
    for (const auto& c : coast) {
      if (!c.suspend || c.p->track.isEmpty()) continue;
      const auto n = it->assigned.value(c.identity, -1);
      suspendedLabels_->insert(
          c.p->track,
          {n < 0 ? QStringLiteral("#") : QString::number(n), c.p->lastMrt});
    }
  }
  const auto& listNumbers = tabNumbers_[tcp_].assigned;
  struct Row {
    qint64 time;
    QString acid, key, text;
  };
  QMap<QString, QList<Row>> entries;
  QMap<QString, int> pendingAddresses;
  for (const auto& c : local)
    if (c.p->pending)
      if (auto key = net::adsb::normalizeIcao(c.p->pendingAddress))
        ++pendingAddresses[*key];
  QSet<QString> wanted;
  for (const auto& c : local) {
    const auto& p = *c.p;
    const auto& f = p.plan;
    const auto number =
        listNumbers.contains(c.identity)
            ? QString::number(listNumbers.value(c.identity)).rightJustified(2)
            : QString("  ");
    const auto acid = f.acid.left(7).leftJustified(7);
    if (c.coast || c.suspend) {
      QString beacon = c.coast ? p.beacon : f.assignedBeacon;
      if (beacon.isEmpty()) beacon = c.coast ? f.assignedBeacon : p.beacon;
      const QString detail =
          c.suspend && (p.coasting || c.coastedOut) ? "CST"
          : p.track.isEmpty()                       ? "NT"
          : p.frozen                                ? "ZZ"
          : c.suspend  ? suspendedAltitudeText(f, p.altitude, p.beacon)
          : p.altitude ? altitude(p.altitude)
                       : QString{};
      const auto text = number + ' ' + acid + (c.coast ? " C " : " S ") +
                        beacon.rightJustified(4);
      entries["TC"].append({c.entered, f.acid, c.identity,
                            detail.isEmpty() ? text : text + ' ' + detail});
    }
    if (f.suspended) continue;
    if (!tcp_.isEmpty() && (localTCPs_.contains(f.cps) || f.cps == tcp_)) {
      const auto owner =
          p.pending && departure(f.type) ? departureOwner(f.cps) : f.cps;
      if (owner != tcp_) continue;
    } else if (!areaAirports_.isEmpty()) {
      const QString local = airportKey(usable(f.airport));
      const auto src = airportKey(usable(f.origin)),
                 dst = airportKey(usable(f.destination));
      if (f.vfr) {
        if (!(src.isEmpty() && dst.isEmpty() && local.isEmpty()) &&
            !areaAirports_.contains(local) && !areaAirports_.contains(src) &&
            !areaAirports_.contains(dst))
          continue;
      } else if (!(f.type.startsWith('O') || f.type.startsWith('E'))) {
        const auto endpoint = arrival(f.type) && !dst.isEmpty()     ? dst
                              : departure(f.type) && !src.isEmpty() ? src
                                                                    : local;
        if (!endpoint.isEmpty() && !areaAirports_.contains(endpoint)) continue;
      }
    }
    const auto code = f.assignedBeacon == "0000" ? QString{} : f.assignedBeacon;
    const bool vfrInhibit = !f.ifr && (f.vfr || p.beacon == "1200");
    QString text = number + (acids.value(f.acid) > 1 ? "/" : " ") +
                   (vfrInhibit ? "*" : " ") + acid + ' ' +
                   (!code.isEmpty() && codes.value(code) > 1 ? "/" : " ") +
                   code.rightJustified(4);
    const auto include = vfrList_.value("include").toString();
    if (f.vfr && (include.isEmpty() || include == "All VFR" ||
                  (include == "Arrivals" && arrival(f.type)) ||
                  (include == "Departures" && departure(f.type)) ||
                  (include == "Pending" && p.pending) ||
                  (include == "Tracked" && !p.track.isEmpty()))) {
      const auto prior = previousVfr.constFind(c.identity);
      const auto entered = prior == previousVfr.cend()
                               ? (hadSnapshot ? trafficMs_ : p.vfrSince)
                               : prior->time;
      vfrRows_.insert(c.identity,
                      {entered, f.acid, code, usable(f.destination), number,
                       c.identity.section('@', 0, -2), acids.value(f.acid) > 1,
                       !code.isEmpty() && codes.value(code) > 1, vfrInhibit});
    }
    if (p.pending) {
      QString fixes;
      if (f.vfr && !usable(f.gufi).isEmpty())
        fixes = "VFR";
      else {
        const auto entry =
            departure(f.type) ? QString{} : usable(f.entryFix).left(1);
        const auto exit =
            arrival(f.type) ? QString{} : usable(f.exitFix).left(1);
        fixes = entry.leftJustified(1) + exit.leftJustified(1) + ' ';
      }
      const auto fresh = [&](qint64 time) {
        return time > 0 && time <= trafficMs_ &&
               trafficMs_ - time <= net::Traffic::coastSeconds * 1000;
      };
      auto feet = fresh(p.pendingObservationMs) ? p.altitude : std::nullopt;
      auto location =
          fresh(p.pendingObservationMs) ? p.pendingLocation : std::nullopt;
      auto key = net::adsb::normalizeIcao(p.pendingAddress);
      if (key && pendingAddresses.value(*key) == 1 && (!feet || !location)) {
        wanted.insert(*key);
        auto& service = net::adsb::Service::shared();
        auto id = planTraces_.value(*key);
        if (!id && (id = service.subscribe(&planTraceOwner_)))
          planTraces_[*key] = id;
        const auto minute = trafficMs_ - trafficMs_ % 60000;
        if (id && service.request(id, *key, minute - 30000, minute + 60000)) {
          const auto day =
              QDateTime::fromMSecsSinceEpoch(trafficMs_, QTimeZone::utc())
                  .date();
          if (auto slice = service.available(id, day)) {
            auto end = std::ranges::upper_bound(
                slice->points, trafficMs_, {}, &net::adsb::Observation::timeMs);
            if (end != slice->points.begin()) {
              const auto& obs = *std::prev(end);
              using net::adsb::Source;
              if (fresh(obs.timeMs) && obs.hasPosition && !obs.ambiguous &&
                  !(obs.flags & 1) &&
                  (obs.source == Source::Adsb || obs.source == Source::Adsr)) {
                if (!location) location = obs.position;
                if (!feet) feet = obs.barometricFeet;
              }
            }
          }
        }
      }
      QString field = feet ? altitude(feet) : QStringLiteral("   ");
      if (location && !defaultCenter_.isNull()) {
        if (radar::distanceNM(defaultCenter_, *location) > 300)
          field = "OR ";
        else if (!feet)
          field = "XXX";
      }
      entries["T"].append(
          {0, f.acid, c.identity, text + ' ' + field + ' ' + fixes});
    }
  }
  auto vfr = vfrRows_.values();
  const auto sort = vfrList_.value("sort").toString();
  std::stable_sort(vfr.begin(), vfr.end(),
                   [&](const VfrRow& a, const VfrRow& b) {
                     if (sort == "Entry Time" && a.time != b.time)
                       return a.time < b.time;
                     if (sort == "Beacon Code" && a.code != b.code)
                       return a.code < b.code;
                     return a.acid < b.acid;
                   });
  const bool marks = vfrList_.value("marks").toBool(true);
  for (const auto& row : vfr) {
    QString text;
    if (vfrList_.value("numbers").toBool(true)) text += row.number;
    if (vfrList_.value("acid").toBool(true)) {
      if (marks) {
        text += row.duplicateAcid ? '/' : ' ';
        text += row.inhibited ? '*' : ' ';
      } else if (!text.isEmpty()) {
        text += ' ';
      }
      text += row.acid.left(7).leftJustified(7);
    }
    if (vfrList_.value("beacon").toBool(true)) {
      text += ' ';
      text += marks && row.duplicateCode ? '/' : ' ';
      text += row.code.rightJustified(4);
    }
    if (vfrList_.value("destination").toBool()) text += ' ' + row.destination;
    listRows_["TV"].append(text);
  }
  for (auto it = planTraces_.begin(); it != planTraces_.end();) {
    if (wanted.contains(it.key())) {
      ++it;
      continue;
    }
    net::adsb::Service::shared().release(it.value());
    it = planTraces_.erase(it);
  }
  for (auto it = entries.begin(); it != entries.end(); ++it) {
    std::sort(it->begin(), it->end(), [](const Row& a, const Row& b) {
      return std::tie(a.time, a.acid, a.key) < std::tie(b.time, b.acid, b.key);
    });
    for (const auto& row : *it) listRows_[it.key()].append(row.text);
  }
  for (int index = 0; index < towerLists_.size(); ++index) {
    const auto& tower = towerLists_[index];
    if (tower.location.isNull()) continue;
    QList<std::pair<double, QString>> rows;
    for (const auto& t : traffic_.tracks()) {
      const auto& f = t.report.plan;
      if (!f || f->acid.isEmpty() || departure(f->type) || f->suspended)
        continue;
      const auto dest = usable(f->destination);
      if (airportKey(dest.isEmpty() ? f->airport : dest) !=
          airportKey(tower.airport))
        continue;
      const auto nm = radar::distanceNM(tower.location, *t.report.location);
      if (nm <= tower.range)
        rows.append({nm, f->acid.leftJustified(7) + ' ' +
                             f->aircraftType.rightJustified(4)});
    }
    std::sort(rows.begin(), rows.end());
    for (const auto& row : rows)
      listRows_["P" + QString::number(index + 1)].append(row.second);
  }
}
QStringList STARSPane::systemListText(const QString& id) const {
  if (coordination_.contains(id)) return coordinationText(id);
  const auto pref = prefs_.lists.constFind(id);
  if (pref == prefs_.lists.cend() || !pref->visible) return {};
  QStringList result;
  if (id == "S" || id == "TX")
    return {};  // Drawn with their own symbol and map formatting.
  if (id == "TQ") {
    if (!trafficInitialized()) return {};
    for (const auto& t : traffic_.tracks()) {
      auto code = suppressedCode(t);
      if (t.owner == tcp_ && !code.isEmpty() && code != allConflictCodes)
        result.append(QString("%1 %2 %3")
                          .arg(t.report.plan->acid, -7)
                          .arg(t.report.beacon.isEmpty()
                                   ? t.report.plan->assignedBeacon
                                   : t.report.beacon,
                               4)
                          .arg(code, 4));
    }
    result.sort();
    result.prepend("MCI SUPPRESSION");
    return result;
  }
  if (id == "TM") {
    if (facility_.isEmpty()) return {};
    QStringList enabled;
    if (alertEnabled("MSAW")) enabled.append("LA");
    if (alertEnabled("CA")) enabled.append("CA");
    if (alertEnabled("MCI")) enabled.append("MCI");
    if (enabled.isEmpty()) return {};
    result.append(enabled.join('/'));
    QList<std::pair<qint64, QString>> entries;
    for (const auto& track : traffic_.tracks()) {
      const auto* event = msawAlert(track);
      if (!event || !track.report.plan || !track.report.altitude) continue;
      const auto acid = track.report.plan->acid.trimmed().toUpper();
      if (acid.isEmpty()) continue;
      entries.append(
          {-*event->since, QString("%1%2 LA").arg(acid, -13).arg(
                               (*track.report.altitude + 50) / 100, 4)});
    }
    const auto& conflicts = conflictPlayback_.events();
    for (auto it = conflicts.begin(); it != conflicts.end(); ++it) {
      if (!localConflict(it.key())) continue;
      auto a = traffic_.tracks().constFind(it.key().first),
           b = traffic_.tracks().constFind(it.key().second);
      if (!a->report.plan) std::swap(a, b);
      const auto full = [this](const auto& t) {
        auto db = trackDatablock(t);
        return db.full && db.visible;
      };
      if (!full(*a) && !full(*b)) continue;
      auto left = a->report.plan->acid;
      auto right = b->report.plan ? b->report.plan->acid : b->report.beacon;
      if (left.isEmpty() || right.isEmpty()) continue;
      entries.append(
          {-it->sinceMs,
           left + '*' + right + (it->kind == Conflict::CA ? " CA" : " MCI")});
    }
    std::sort(entries.begin(), entries.end());
    constexpr int capacity = 50;
    if (entries.size() > capacity)
      result.append(QString("MORE: %1/%2").arg(capacity).arg(entries.size()));
    for (int i = 0; i < entries.size() && i < capacity; ++i)
      result.append(entries[i].second);
    return result;
  }
  if (id == "TN") {
    for (const auto& pair : crda_.pairs) {
      if (std::none_of(
              ssaAirports_.begin(), ssaAirports_.end(),
              [&](const auto& a) { return a.id == airportKey(pair.airport); }))
        continue;
      result.append(QString("%1%2 %3 %4 %5")
                        .arg(pair.mode == 'D' ? QChar(' ') : pair.mode)
                        .arg(result.size() + 1)
                        .arg(pair.airport,
                             (pair.runway[0].id + '/' + pair.runway[1].id)
                                 .leftJustified(7),
                             pair.mode == 'D' ? QString{} : tcp_));
    }
    if (!result.isEmpty()) result.prepend("CRDA STATUS");
    return result;
  }
  if (id == "TRA") {
    result.append("GEO RESTRICTIONS");
    const auto& areas = restrictions_.areas();
    for (auto it = areas.cbegin(); it != areas.cend(); ++it) {
      const auto setting = prefs_.restrictionDisplay.value(it->serial);
      result.append(QString("%1%2 %3")
                        .arg(setting.hidden ? ' ' : '>')
                        .arg(it.key(), -3)
                        .arg(it->text.value(0)));
    }
    const auto& system = restrictions_.tfr.areas();
    for (auto it = system.cbegin(); it != system.cend(); ++it) {
      if (it->artcc.compare(artcc_, Qt::CaseInsensitive) != 0) continue;
      auto setting = prefs_.restrictionDisplay.value(it->serial, {true, true});
      const auto& detail = it->text[1];
      auto descriptor =
          it->text[0].left(31 - detail.size()).trimmed() + " " + detail;
      result.append(QString("%1%2 %3")
                        .arg(setting.hidden ? ' ' : '>')
                        .arg(it.key(), -3)
                        .arg(descriptor));
    }
    return result;
  }
  if (id == "TL") {
    if (facilityStations_.isEmpty()) return {};
    result.append("ALTIMETER");
    for (const auto& airport : facilityStations_) {
      const auto station = stationSetting(airport.id);
      QString setting;
      if (station && station->hundredths)
        setting = QString::number(station->hundredths / 100., 'f', 2) +
                  station->status;
      result.append(QString("%1 %2 %3")
                        .arg(result.size() - 1, -2)
                        .arg(airport.label, -3)
                        .arg(setting));
    }
    return result;
  }
  if (id.startsWith('P')) {
    int index = id.mid(1).toInt() - 1;
    if (index < 0 || index >= towerLists_.size()) return {};
    result.append(towerLists_[index].airport + " TOWER");
  } else if (id == "TV") {
    if (vfrList_.value("showTitle").toBool(true))
      result.append(vfrList_.value("title").toString("VFR LIST"));
  } else
    result.append(id == "TC"  ? "COAST/SUSPEND"
                  : id == "T" ? "FLIGHT PLAN"
                              : "VFR LIST");
  const auto& rows = listRows_.value(id);
  if (rows.size() > pref->lines)
    result.append(QString("MORE: %1/%2").arg(pref->lines).arg(rows.size()));
  auto displayed = rows.mid(0, pref->lines);
  if (id == "TV" && vfrList_.value("order").toString() == "Bottom-Up")
    std::reverse(displayed.begin(), displayed.end());
  result.append(displayed);
  return result;
}
void STARSPane::drawSystemLists(renderer::CmdBuffer& cb, const Fonts& fonts,
                                QSizeF size) const {
  using namespace renderer;
  const int index = prefs_.charSize.lists;
  const auto& font = fonts.sizes[index];
  const auto color = colors::brightness(palette_.List, prefs_.brightness.lists);
  TextBuilder text;
  const bool blink = (QDateTime::currentMSecsSinceEpoch() / 500) % 2;
  cb.loadProjectionMatrix(screenOrtho(size.width(), size.height()));
  for (auto it = prefs_.lists.cbegin(); it != prefs_.lists.cend(); ++it) {
    const auto rows = systemListText(it.key());
    const auto channel = coordination_.constFind(it.key());
    const int header =
        channel == coordination_.cend()
            ? 0
            : rows.size() -
                  std::min<qsizetype>(it->lines, channel->entries.size());
    const float x = size.width() * it->position.x();
    float y = size.height() * it->position.y();
    for (int i = 0; i < rows.size(); ++i, y += font.lineHeight) {
      bool missing = false;
      if (it.key() == "TL" && i > 0) {
        const auto setting = stationSetting(facilityStations_[i - 1].id);
        missing = setting && setting->missing;
      }
      if (channel != coordination_.cend() && i >= header) {
        const auto& entry = channel->entries[i - header];
        if (blink || entry.acknowledged)
          text.addText(font, rows[i].toStdString(), {x, y},
                       {colors::brightness(palette_.CoordMessage,
                                           prefs_.brightness.lists)
                            .rgba()});
        continue;
      }
      if (!missing || blink)
        text.addText(font, rows[i].toStdString(), {x, y},
                     {(missing ? colors::brightness(palette_.TextWarning,
                                                    prefs_.brightness.lists)
                               : color)
                          .rgba()});
    }
  }
  text.generateCommands(cb, fonts.textures[index]);
}
}  // namespace stars
