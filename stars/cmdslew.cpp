#include "stars.h"

namespace stars {
namespace {
QString beaconCode(const QString& raw) {
  const auto code = raw.trimmed();
  return code.size() == 4 && Preferences::validBeacon(code) ? code : QString{};
}

QString beaconReadout(const net::RadarTrack& track) {
  const auto& plan = *track.report.plan;
  const auto acid = plan.acid.trimmed().toUpper();
  if (acid.isEmpty()) return {};
  const auto received = beaconCode(track.report.beacon);
  const auto assigned = beaconCode(plan.assignedBeacon);
  QString result =
      acid + ' ' + (received.isEmpty() ? QString(5, ' ') : received);
  if (!assigned.isEmpty()) result += ' ' + assigned;
  return result;
}
}  // namespace

bool STARSPane::spcAcknowledged(const net::RadarTrack& track) const {
  const auto& key = track.report.number;
  const auto shared = alertSite_->acknowledged.constFind(key);
  if (shared != alertSite_->acknowledged.cend() &&
      shared->applies(track, trafficMs_))
    return true;
  const auto local = selections_.constFind(key);
  return local != selections_.cend() && local->firstMrt == track.firstMrtMs &&
         local->acknowledged && local->acknowledged->applies(track, trafficMs_);
}

Datablock STARSPane::trackDatablock(const net::RadarTrack& track) const {
  const auto& report = track.report;
  SlewDisplay display;
  if (report.plan && report.plan->pairedScratchpadRunwayReplacement &&
      report.plan->type == "A" && !report.plan->airport.isEmpty()) {
    display.inferredSecondaryTriangle =
        secondaryTriangleAllAirports_ ||
        secondaryTriangleAirports_.contains(report.plan->airport);
  }
  if (const auto ack = alertSite_->indicatorAcks.constFind(report.number);
      ack != alertSite_->indicatorAcks.cend())
    display.indicatorsAcknowledged = ack->applies(track, trafficMs_);
  if (!report.plan && !beaconSymbols_.isEmpty() && report.beacon.size() == 4) {
    display.adaptedBeaconSymbol =
        beaconSymbols_.value(report.beacon).toString();
    if (display.adaptedBeaconSymbol.isEmpty())
      display.adaptedBeaconSymbol =
          beaconSymbols_.value(report.beacon.left(2) + "**").toString();
  }
  display.mciSuppressed = !suppressedCode(track).isEmpty();
  const auto& conflicts = conflictPlayback_.events();
  for (auto it = conflicts.begin(); it != conflicts.end(); ++it) {
    if ((it.key().first == report.number || it.key().second == report.number) &&
        localConflict(it.key())) {
      display.conflict = true;
      display.conflictAcknowledged &=
          alertSite_->conflictAck.value(it.key()) == *it;
    }
  }
  const auto event = alertSite_->lowAltitude.constFind(report.number);
  if (event != alertSite_->lowAltitude.cend() && event->matches(track)) {
    display.msawInhibit = event->disabled || event->suppressed;
    display.lowAltitude = msawAlert(track) != nullptr;
    display.lowAltitudeAcknowledged = event->acknowledged;
  }
  display.adsIndicators = adsIndicators_;
  display.taisLeaderDirection = taisLeaderDirection_;
  display.dwelled = dwellTrack_ == report.number && !report.number.isEmpty();
  bool showAltitude = prefs_.suspendedAltitude;
  display.requestedAltitude = requestedAltitudeEdit(track);
  bool requested = prefs_.requestedAltitude;
  const auto selection = selections_.constFind(report.number);
  display.acknowledged = spcAcknowledged(track);
  if (selection != selections_.cend() &&
      selection->firstMrt == track.firstMrtMs) {
    showAltitude |= selection->suspendedAltitude;
    display.beacon = selection->beacon;
    display.temporaryBeacon = !report.plan && !selection->readout.hasExpired();
    display.direction = selection->direction;
    display.highlighted = selection->highlighted;
    display.quickLook = selection->quickLook;
    requested = selection->requestedAltitude.value_or(requested);
  }
  if (!report.plan && (beaconReadout_ || display.temporaryBeacon))
    display.readoutIdentity = fusion_.readoutIdentity(track, trafficMs_);
  if (report.plan && report.plan->aircraftType.isEmpty())
    display.traceAircraftType = fusion_.aircraftType(track, trafficMs_);
  auto block =
      datablock(track, tcp_, localTCPs_, prefs_, palette_,
                vfrSymbolOverride_.value_or(vfrSymbol_), beaconReadout_,
                requested, trafficMs_, atpa_.display(track, prefs_), display,
                hideAssignedAltitudes_, subsetSymbols_);
  if (report.plan && report.plan->suspended && !block.visible) {
    // A concurrent owner may have removed a frozen track locally and
    // consumed a tab number. Use its actual list for the same radar report.
    auto label = suspendedLabels_->value(report.number);
    if (!track.owner.isEmpty() && track.owner != tcp_) {
      if (auto owner = alertSite_->ownerLabels.value(track.owner).lock()) {
        const auto line = owner->constFind(report.number);
        if (line != owner->cend() && line->mrt == report.mrtMs) label = *line;
      }
    }
    block.suspendedLabel =
        label.text.isEmpty() ? QStringLiteral("#") : label.text;
    if (showAltitude) {
      const auto value =
          suspendedAltitudeText(*report.plan, report.altitude, report.beacon);
      if (!value.isEmpty()) block.suspendedLabel += ' ' + value;
    }
  }
  return block;
}

void STARSPane::toggleHighlight(QPointF mouse, QSizeF size) {
  if (mouse.y() < dcbHeight()) return;
  const auto key = closestTrack(mouse, size);
  const auto t = traffic_.tracks().constFind(key);
  if (t == traffic_.tracks().cend()) return;
  const auto& plan = t->report.plan;
  if (plan && plan->suspended) {
    response_ = "ILL TRK";
    return;
  }
  if (plan && t->pending && !tcp_.isEmpty() && plan->cps == tcp_) {
    response_ = "ILL FNCT";
    return;
  }
  const auto d = trackDatablock(*t);
  const auto existing = selections_.constFind(key);
  if (!d.visible || (!d.showLeader && (existing == selections_.cend() ||
                                       !existing->highlighted))) {
    response_ = "ILL TRK";
    return;
  }
  auto& state = selections_[key];
  state.firstMrt = t->firstMrtMs;
  state.address = t->report.address;
  state.associationSince = t->associationSinceMs;
  state.highlighted = !state.highlighted;
  response_.clear();
}

void STARSPane::clearBeaconOverrides() {
  for (auto& selection : selections_) selection.beacon.reset();
}

void STARSPane::pruneSelections() {
  const auto& tracks = traffic_.tracks();
  for (int i = 0; i < 2 && !minPair_[0].isEmpty(); ++i) {
    const auto t = tracks.constFind(minPair_[i]);
    if (t == tracks.cend() || t->firstMrtMs != minGeneration_[i]) minPair_ = {};
  }
  for (auto it = selections_.begin(); it != selections_.end();) {
    const auto t = tracks.constFind(it.key());
    if (t == tracks.cend() || t->firstMrtMs != it->firstMrt ||
        t->report.address != it->address) {
      it = selections_.erase(it);
      continue;
    }
    if (it->associationSince != t->associationSinceMs) {
      it->requestedAltitude.reset();
      it->direction.reset();
      it->singlePtl = false;
      it->suspendedAltitude = false;
      it->beacon.reset();
      it->readout = QDeadlineTimer(0);
      it->highlighted = false;
      it->quickLook = false;
      it->associationSince = t->associationSinceMs;
    }
    if (!t->report.plan || t->report.plan->sfpn != it->planId ||
        t->report.plan->acid != it->acid)
      it->requestedAltitude.reset();
    if (!t->report.plan || !t->report.plan->suspended ||
        t->report.plan->sfpn != it->planId || t->report.plan->acid != it->acid)
      it->suspendedAltitude = false;
    if (t->report.status != "active") it->singlePtl = false;
    if (it->acknowledged && (it->acknowledged->code != t->report.beacon ||
                             t->beaconSinceMs > it->acknowledged->at))
      it->acknowledged.reset();
    if (t->report.plan && (t->report.plan->suspended ||
                           (t->pending && t->report.plan->cps == tcp_)))
      it->highlighted = false;
    if (!it->highlighted && !it->direction && !it->requestedAltitude &&
        !it->suspendedAltitude && !it->singlePtl && !it->beacon &&
        !it->quickLook && !it->acknowledged && it->readout.hasExpired())
      it = selections_.erase(it);
    else
      ++it;
  }
  if (archiveAvailable_) {
    alertSite_->requestedAltitudes.removeIf([&](auto it) {
      if (trafficMs_ < it->at) return false;
      const auto track = tracks.constFind(it.key());
      return track == tracks.cend() || !it->applies(*track, trafficMs_);
    });
    alertSite_->indicatorAcks.removeIf([&](auto it) {
      if (trafficMs_ < it->at) return false;
      const auto track = tracks.constFind(it.key());
      return track == tracks.cend() || !it->applies(*track, trafficMs_);
    });
    alertSite_->acknowledged.removeIf([&](auto it) {
      if (trafficMs_ < it->at) return false;
      const auto track = tracks.constFind(it.key());
      return track == tracks.cend() || !it->applies(*track, trafficMs_);
    });
  }
}

void STARSPane::caTrackCommand(const QString& key) {
  if (!alertEnabled("CA")) {
    response_ = "ILL FNCT - CA OFF";
    return;
  }
  const auto t = traffic_.tracks().constFind(key);
  if (t == traffic_.tracks().end() || !t->report.plan || tcp_.isEmpty() ||
      t->owner != tcp_ || t->pending || t->report.frozen ||
      t->report.status.startsWith("coast") ||
      t->report.plan->ocr == "PENDING" || t->report.plan->suspended ||
      t->report.plan->deleted) {
    response_ = "ILL TRK";
    return;
  }
  if (suppressedCode(*t) == allConflictCodes)
    alertSite_->mci.remove(key);
  else
    alertSite_->mci[key] = {tcp_,
                            t->report.plan->acid,
                            t->report.plan->sfpn,
                            allConflictCodes,
                            t->report.address,
                            trafficMs_,
                            t->firstMrtMs};
  updateConflicts();
  response_.clear();
}
void STARSPane::mciCommand(QString key, QString code) {
  auto t = traffic_.tracks().constFind(key);
  if (t == traffic_.tracks().end()) {
    response_ = "NO TRK";
    return;
  }
  if (!t->report.plan || t->pending || t->report.plan->deleted ||
      t->report.plan->suspended || tcp_.isEmpty() || t->owner != tcp_) {
    response_ = "ILL TRK";
    return;
  }
  if (!code.isEmpty() && beaconCode(code).isEmpty()) {
    response_ = "FORMAT";
    return;
  }
  const auto old = suppressedCode(*t);
  if (old != allConflictCodes && !old.isEmpty() &&
      (code.isEmpty() || old == code))
    alertSite_->mci.remove(key);
  else
    alertSite_->mci[key] = {tcp_,
                            t->report.plan->acid,
                            t->report.plan->sfpn,
                            code.isEmpty() ? mciDefaultCode_ : code,
                            t->report.address,
                            trafficMs_,
                            t->firstMrtMs};
  updateConflicts();
  response_.clear();
}
void STARSPane::selectTrack(const QString& key) {
  const auto track = traffic_.tracks().constFind(key);
  // TI 6191.409 §7.16. Only an unassociated, flashing SPC can be
  // acknowledged site-wide with MULTI FUNC G.
  if (mode_ == Mode::Multi && input_ == "G") {
    if (track == traffic_.tracks().cend()) {
      response_ = "NO TRK";
    } else if (track->report.plan ||
               specialCondition(track->report.beacon).isEmpty() ||
               spcAcknowledged(*track)) {
      response_ = "ILL TRK";
    } else {
      alertSite_->acknowledged.insert(
          key, Acknowledgement{track->report.beacon, track->report.address,
                               track->firstMrtMs, trafficMs_});
      response_.clear();
      input_.clear();
      mode_ = Mode::None;
    }
    return;
  }
  const bool explicitBeacon = mode_ == Mode::Multi;
  if (explicitBeacon && input_ != "B") {
    response_ = "FORMAT";
    return;
  }
  if (track == traffic_.tracks().cend()) {
    if (explicitBeacon) response_ = "NO TRK";
    return;
  }
  const auto& r = track->report;
  const auto& plan = r.plan;
  response_.clear();
  // The explicit command is repetitive and ignores ownership. A bare slew
  // first releases an accepted outbound handoff, then acknowledges alerts.
  if (explicitBeacon && plan) {
    response_ = beaconReadout(*track);
    if (response_.isEmpty()) response_ = "ILL TRK";
    return;
  }
  if (!explicitBeacon && traffic_.acknowledgeHandoff(key, tcp_)) return;
  bool acknowledgedLA = false;
  auto event = alertSite_->lowAltitude.find(key);
  if (!explicitBeacon && !track->pending && msawAlert(*track) &&
      !event->acknowledged) {
    event->acknowledged = true;
    acknowledgedLA = true;
  }
  auto& selection = selections_[key];
  selection.firstMrt = track->firstMrtMs;
  selection.address = r.address;
  selection.associationSince = track->associationSinceMs;
  if (explicitBeacon) {
    selection.beacon = !selection.beacon.value_or(prefs_.ldbBeaconCodes);
    return;
  }
  const bool owned = plan && !tcp_.isEmpty() && track->owner == tcp_;
  bool acknowledgedSPC = false;
  if (!track->pending && !specialCondition(r.beacon).isEmpty()) {
    // An already steady SPC leaves the click available for the implied readout.
    const auto shared = alertSite_->acknowledged.constFind(key);
    const bool sharedActive = shared != alertSite_->acknowledged.cend() &&
                              shared->applies(*track, trafficMs_);
    if (!selection.acknowledged && !sharedActive) {
      selection.acknowledged =
          Acknowledgement{r.beacon, r.address, track->firstMrtMs, trafficMs_};
      if (owned) alertSite_->acknowledged.insert(key, *selection.acknowledged);
      acknowledgedSPC = true;
    }
  }
  bool acknowledgedConflict = false;
  if (!track->pending) {
    const auto& events = conflictPlayback_.events();
    for (auto it = events.begin(); it != events.end(); ++it)
      if ((it.key().first == key || it.key().second == key) &&
          localConflict(it.key()) &&
          alertSite_->conflictAck.value(it.key()) != *it) {
        alertSite_->conflictAck.insert(it.key(), *it);
        acknowledgedConflict = true;
      }
  }
  if (acknowledgedLA || acknowledgedConflict || acknowledgedSPC) return;
  // TI 6191.409 §5.7.2. Any position may read a suspended plan. This
  // implied command takes precedence over single-track Quick Look.
  if (plan && plan->suspended) {
    if (!prefs_.suspendedAltitude) {
      selection.planId = plan->sfpn;
      selection.acid = plan->acid;
      selection.suspendedAltitude = !selection.suspendedAltitude;
      if (!selection.suspendedAltitude) return;
    }
    selectReadout({}, key);
    return;
  }
  // TI 6191.409 §5.6.1. Change ABC to RBC before acknowledging DM.
  if (owned && !track->pending && !r.frozen && beaconMismatch(r)) {
    const auto code = r.beacon;
    if (traffic_.assignReportedBeacon(key, alertSite_->beaconAssignments,
                                      trafficMs_)) {
      tracks_[key].assignedBeacon = code;
      updateListRows();
      if (!readoutTrack_.isEmpty()) updateTrackReadout();
    }
    return;
  }
  // Implied remove blinking indicators (TI 6191.409 p. 5-150).
  if (owned && !track->pending &&
      !blinkingIndicator(plan->indicators).isEmpty()) {
    const auto assigned = beaconCode(plan->assignedBeacon);
    const bool mismatch = !assigned.isEmpty() && assigned != "0000" &&
                          !r.beacon.isEmpty() && assigned != r.beacon;
    const bool duplicate =
        !assigned.isEmpty() && !assigned.endsWith("00") &&
        std::any_of(traffic_.tracks().cbegin(), traffic_.tracks().cend(),
                    [&](const auto& other) {
                      return other.report.number != key &&
                             other.report.beacon == assigned;
                    });
    const auto ack = alertSite_->indicatorAcks.constFind(key);
    if (!duplicate && !mismatch &&
        (ack == alertSite_->indicatorAcks.cend() ||
         !ack->applies(*track, trafficMs_))) {
      alertSite_->indicatorAcks.insert(key,
                                       {plan->sfpn, r.address, trafficMs_});
      return;
    }
  }
  if (owned && r.frozen && !track->pending) {
    const auto& conflicts = conflictPlayback_.events();
    const bool conflict = std::any_of(
        conflicts.keyBegin(), conflicts.keyEnd(), [&](const auto& pair) {
          return (pair.first == key || pair.second == key) &&
                 localConflict(pair);
        });
    if (conflict || msawAlert(*track) || !specialCondition(r.beacon).isEmpty())
      response_ = beaconReadout(*track);
    else if (traffic_.removeFrozen(key, trafficMs_)) {
      tracks_.remove(key);
      updateListRows();
    }
    return;
  }
  if (!plan) {
    selection.readout.setRemainingTime(5000);
  } else if (owned && !plan->deleted && !r.frozen && !track->pending) {
    const auto received = beaconCode(r.beacon),
               assigned = beaconCode(plan->assignedBeacon);
    if (received.isEmpty() || assigned.isEmpty() || received == assigned)
      response_ = beaconReadout(*track);
  } else if (!owned &&
             (!symbolTCP(track->owner).isEmpty() ||
              (track->pending && !symbolTCP(plan->cps).isEmpty())) &&
             !(track->pending && plan->cps == tcp_)) {
    selection.quickLook = !selection.quickLook;
  }
}
}  // namespace stars
