#include "track.h"

#include <QHash>
#include <QXmlStreamReader>
#include <QtConcurrentRun>
#include <algorithm>
#include <cmath>

#include "tais.h"

namespace stars::net {
namespace {
using Fields = QHash<QString, QString>;
Fields fields(QXmlStreamReader& xml) {
  Fields result;
  while (xml.readNextStartElement()) {
    const auto key = xml.name().toString();
    result.insert(
        key,
        xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed());
  }
  return result;
}
bool flag(const QString& s) {
  return s == "1" || s.compare("true", Qt::CaseInsensitive) == 0;
}
ClockSync clockSync(const QString& value) {
  if (flag(value)) return ClockSync::Synchronized;
  if (value == "0" || value.compare("false", Qt::CaseInsensitive) == 0)
    return ClockSync::Unsynchronized;
  return ClockSync::Unknown;
}
constexpr int dayMs = 86400000;
std::optional<int> nonnegative(const QString& text) {
  bool ok = false;
  const int value = text.toInt(&ok);
  if (!ok || value < 0) return {};
  return value;
}
QString planKey(const std::optional<FlightPlan>& plan) {
  if (!plan) return {};
  if (!plan->sfpn.isEmpty()) return "F" + plan->sfpn;
  return plan->gufi.isEmpty() ? QString{} : "G" + plan->gufi;
}
FlightPlan flightPlan(const Fields& f) {
  FlightPlan p;
  p.sfpn = f.value("sfpn");
  p.acid = f.value("acid").toUpper();
  const auto ecid = f.value("ECID").toUpper();
  const auto digit = [](QChar c) { return c >= '0' && c <= '9'; };
  const auto alnum = [&](QChar c) {
    return digit(c) || (c >= 'A' && c <= 'Z');
  };
  // The JMSDD sentinel FFF also fails the required leading digit.
  if (ecid.size() == 3 && digit(ecid[0]) && alnum(ecid[1]) && alnum(ecid[2]))
    p.ecid = ecid;
  const auto time = f.value("ptdTime");
  if (time.size() == 4 && std::all_of(time.cbegin(), time.cend(), digit) &&
      time.first(2).toInt() < 24 && time[2] < '6')
    p.ptdTime = time;
  p.cps = f.value("cps").toUpper();
  p.ocr = f.value("ocr").toUpper().replace('_', ' ');
  p.direction = f.value("lld").toUpper();
  p.assignedBeacon = f.value("assignedBeaconCode");
  // A90 reports can contain a lone replacement character for a missing
  // scratchpad or runway. A nonempty secondary would suppress altitude and
  // display the second-scratchpad indicator even though no glyph is visible.
  const auto optionalField = [&f](const QString& name) {
    const auto value = f.value(name);
    return value == QChar::ReplacementCharacter ? QString{} : value.toUpper();
  };
  p.primary = optionalField("scratchPad1");
  p.secondary = optionalField("scratchPad2");
  p.aircraftType = f.value("acType").toUpper();
  p.category = f.value("category").toUpper();
  const auto dbi = f.value("dbi");
  if (!dbi.isEmpty()) {
    static const QHash<QString, Indicator> indicators{
        {"OLD", Indicator::Old},
        {"CX", Indicator::CX},
        {"FP", Indicator::FP},
        {"IF", Indicator::IF},
        {"DM", Indicator::DM},
        {"AMB", Indicator::Ambiguous},
        {"NAT", Indicator::NotAcquired},
        {"AUTO-HANDOFF DISABLE", Indicator::AutoHandoffDisabled}};
    for (const auto& token : dbi.split(','))
      p.indicators |= indicators.value(token.trimmed().toUpper());
  }
  p.rules = f.value("rawFlightRules").toUpper();
  p.runway = optionalField("runway");
  p.flightRules =
      f.value("flightRules").toUpper().replace('_', ' ').replace('-', ' ');
  // The normalized rule controls eligibility. Preserve the adapted raw
  // letter for display. VFR on top is IFR but excluded from ATPA.
  if (p.flightRules.isEmpty()) p.flightRules = p.rules;
  if (p.flightRules == "P") p.flightRules = "VFR ON TOP";
  const auto& rules = p.flightRules;
  p.ifr =
      rules == "I" || rules == "IFR" || rules == "E" || rules == "VFR ON TOP";
  p.vfr = rules == "V" || rules == "VFR";
  if (p.rules.size() != 1) {
    p.rules = " ";
    if (p.vfr) p.rules = "V";
    if (rules == "VFR ON TOP") p.rules = "P";
    if (rules == "E") p.rules = "E";
  }
  p.equipmentSuffix = f.value("eqptSuffix").toUpper();
  p.entryFix = f.value("entryFix").toUpper();
  p.airport = f.value("airport");
  p.exitFix = f.value("exitFix").toUpper();
  p.type = f.value("type").toUpper();
  // Preserve the paired decoding failure separately from the usable
  // values. Only the display knows the site's scratchpad adaptation.
  p.pairedScratchpadRunwayReplacement =
      f.value("scratchPad2") == QChar::ReplacementCharacter &&
      f.value("runway") == QChar::ReplacementCharacter;
  // Optional replay extension in feet. JMSDD Rev E only specifies Mode C.
  bool hasPilotAltitude = false;
  const int pilot = f.value("pilotReportedAltitude").toInt(&hasPilotAltitude);
  if (hasPilotAltitude && pilot > 0 && pilot <= 99900)
    p.pilotReportedAltitude = pilot;
  p.assignedAltitude = f.value("assignedAltitude").toInt();
  p.requestedAltitude = f.value("requestedAltitude").toInt();
  p.rnav = f.value("rnav").toInt() != 0;
  p.suspended = flag(f.value("suspended"));
  p.deleted = flag(f.value("delete")) ||
              f.value("status").compare("terminated", Qt::CaseInsensitive) == 0;
  return p;
}
}  // namespace
std::optional<int> TrackReport::safaDelayMs(StarsTimeUnit unit) const {
  if (!sourceMs || !timing.starsTimeOfDay ||
      timing.starsSync != ClockSync::Synchronized ||
      timing.safaSync != ClockSync::Synchronized)
    return {};
  // Rev E says hundredths, but archived AIG210 records also use milliseconds.
  // The field has no date. Compare the nearest UTC day across midnight.
  const int scale = unit == StarsTimeUnit::Milliseconds ? 1 : 10;
  const int raw = *timing.starsTimeOfDay;
  if (raw < 0 || raw >= dayMs / scale) return {};
  int delta = int(sourceMs % dayMs) - raw * scale;
  if (delta > dayMs / 2) delta -= dayMs;
  if (delta < -dayMs / 2) delta += dayMs;
  return delta;
}

QList<TrackReport> parseTrackReports(const QByteArray& body,
                                     const QString& facility) {
  QXmlStreamReader xml(body);
  QList<TrackReport> reports;
  if (!xml.readNextStartElement() || xml.name() != u"TATrackAndFlightPlan")
    return {};
  QString source;
  while (xml.readNextStartElement()) {
    if (xml.name() == u"src" || xml.name() == u"srcTracon" ||
        xml.name() == u"tracon") {
      auto id = xml.readElementText().trimmed();
      if (source.isEmpty() || xml.name() == u"src") source = id;
    } else if (xml.name() == u"record") {
      TrackReport r;
      Fields enhanced;
      while (xml.readNextStartElement()) {
        if (xml.name() == u"recSeqNum") {
          r.timing.sequence = nonnegative(xml.readElementText());
        } else if (xml.name() == u"recSrc") {
          r.timing.source = xml.readElementText().trimmed();
        } else if (xml.name() == u"recType") {
          const auto type = xml.readElementText().toUShort();
          if (type == 200 || type == 210) r.timing.recordType = type;
        } else if (xml.name() == u"recSTARSSrcID") {
          r.timing.starsSourceId = xml.readElementText().trimmed();
        } else if (xml.name() == u"recSTARSTimestamp") {
          const auto raw = nonnegative(xml.readElementText());
          if (raw && *raw < dayMs) r.timing.starsTimeOfDay = raw;
        } else if (xml.name() == u"recSTARSTimeSync") {
          r.timing.starsSync = clockSync(xml.readElementText().trimmed());
        } else if (xml.name() == u"recSAFATimeSync") {
          r.timing.safaSync = clockSync(xml.readElementText().trimmed());
        } else if (xml.name() == u"recSAFAReceiptTime") {
          const auto stamp =
              QDateTime::fromString(xml.readElementText(), Qt::ISODateWithMs);
          if (stamp.isValid()) r.sourceMs = stamp.toMSecsSinceEpoch();
        } else if (xml.name() == u"flightPlan")
          r.plan = flightPlan(fields(xml));
        else if (xml.name() == u"enhancedData") {
          if (flag(xml.attributes().value("s").toString().trimmed()))
            xml.skipCurrentElement();
          else
            enhanced = fields(xml);
        } else if (xml.name() == u"track") {
          const auto t = fields(xml);
          r.number = t.value("trackNum");
          r.pseudo = flag(t.value("pseudo"));
          if (r.pseudo) r.number.clear();
          const auto adsb = t.value("adsb").toLower();
          if (adsb == "1" || adsb == "true") r.adsb = true;
          if (adsb == "0" || adsb == "false") r.adsb = false;
          r.address = t.value("acAddress");
          r.status = t.value("status").toLower();
          r.beacon = t.value("reportedBeaconCode");
          r.newTrack = flag(t.value("new"));
          bool vxOk = false, vyOk = false;
          const double vx = t.value("vx").toDouble(&vxOk),
                       vy = t.value("vy").toDouble(&vyOk);
          r.speed = std::hypot(vx, vy);
          if (vxOk && vyOk && std::isfinite(vx) && std::isfinite(vy))
            r.velocity = QPointF(vx, vy);
          r.frozen = flag(t.value("frozen"));
          bool ok = false, lonOk = false;
          const auto rate = t.value("vVert").toDouble(&ok);
          if (ok && std::isfinite(rate)) r.verticalRate = rate;
          const auto alt = t.value("reportedAltitude").toInt(&ok);
          if (ok) r.altitude = alt;
          const auto lat = t.value("lat").toDouble(&ok),
                     lon = t.value("lon").toDouble(&lonOk);
          if (ok && lonOk && std::abs(lon) <= 180 && std::abs(lat) <= 90 &&
              (lat != 0 || lon != 0))
            r.location = QPointF(lon, lat);
          const auto mrt =
              QDateTime::fromString(t.value("mrtTime"), Qt::ISODateWithMs);
          if (mrt.isValid()) r.mrtMs = mrt.toMSecsSinceEpoch();
        } else
          xml.skipCurrentElement();
      }
      if (r.plan) {
        r.plan->origin = enhanced.value("departureAirport").toUpper();
        r.plan->destination = enhanced.value("destinationAirport").toUpper();
        r.plan->gufi = enhanced.value("sfdpsGufi");
        if (r.plan->gufi.isEmpty()) r.plan->gufi = enhanced.value("eramGufi");
      }
      if (!r.number.isEmpty() || r.plan) reports.append(std::move(r));
    } else
      xml.skipCurrentElement();
  }
  while (!xml.atEnd()) xml.readNext();
  if (xml.hasError() || source.compare(facility, Qt::CaseInsensitive) != 0)
    return {};
  return reports;
}

Traffic::~Traffic() {
  if (pending_) pending_->work.cancel();
}
void Traffic::reset() {
  if (pending_) pending_->work.cancel();
  pending_.reset();
  tracks_.clear();
  visible_.clear();
  hidden_.clear();
  dropped_.clear();
  plans_.clear();
  deletedPlans_.clear();
  trackPlans_.clear();
  cursor_.reset();
  lastReceipt_.reset();
}
bool Traffic::assignReportedBeacon(const QString& number,
                                   QMap<QString, BeaconAssignment>& edits,
                                   qint64 ms) {
  const auto id = trackPlans_.value(number);
  const auto track = tracks_.constFind(number);
  if (id.isEmpty() || track == tracks_.cend() || !track->report.plan)
    return false;
  edits.insert(id, {track->report.plan->acid, track->report.beacon, ms});
  return syncBeaconAssignments(edits, ms);
}

// Keep the replay edit separate from TAIS. Repeated reports of the original
// assignment do not undo a click, but a new assignment supersedes it.
bool Traffic::syncBeaconAssignments(QMap<QString, BeaconAssignment>& edits,
                                    qint64 ms) {
  bool changed = false;
  edits.removeIf([&](auto it) {
    const auto& edit = it.value();
    if (ms < edit.at) return false;
    auto listed = plans_.find(it.key());
    if (listed == plans_.end()) return deletedPlans_.value(it.key()) >= edit.at;
    if (listed->firstSeen > edit.at || listed->assignmentSinceMs > edit.at ||
        listed->plan.acid != edit.acid)
      return true;
    if (listed->plan.assignedBeacon == edit.code) return false;
    listed->plan.assignedBeacon = edit.code;
    auto track = tracks_.find(listed->track);
    if (track != tracks_.end() && track->report.plan &&
        trackPlans_.value(listed->track) == it.key()) {
      track->report.plan->assignedBeacon = edit.code;
      if (visible_.contains(listed->track)) visible_[listed->track] = *track;
    }
    changed = true;
    return false;
  });
  return changed;
}

bool Traffic::removeFrozen(const QString& number, qint64 ms) {
  auto plan = plans_.find(trackPlans_.value(number));
  if (plan == plans_.end() || !plan->frozen || !tracks_.contains(number))
    return false;
  plan->removedFrozenMs = ms;
  if (hidden_.isEmpty()) visible_ = tracks_;
  hidden_.insert(number);
  visible_.remove(number);
  return true;
}

bool Traffic::acknowledgeHandoff(const QString& number, const QString& tcp) {
  auto it = tracks_.find(number);
  if (hidden_.contains(number) || tcp.isEmpty() || it == tracks_.end() ||
      it->formerOwner != tcp)
    return false;
  it->formerOwner.clear();
  if (!hidden_.isEmpty()) visible_[number] = *it;
  if (auto plan = plans_.find(trackPlans_.value(number)); plan != plans_.end())
    plan->formerOwner.clear();
  return true;
}

void Traffic::updatePlan(const TrackReport& r, qint64 receipt) {
  const auto& fp = r.plan;
  const auto key = planKey(fp);
  const auto source = r.sourceMs ? r.sourceMs : receipt;
  auto current = plans_.find(key);
  const auto detachRadar = [&](const QString& number) {
    trackPlans_.remove(number);
    if (auto old = tracks_.find(number); old != tracks_.end()) {
      old->report.plan.reset();
      old->owner.clear();
      old->formerOwner.clear();
      old->pending = false;
      old->associationSinceMs = receipt;
    }
  };
  if (!key.isEmpty() &&
      ((current != plans_.end() && current->sourceMs > source) ||
       deletedPlans_.value(key) >= source))
    return;
  if (!r.number.isEmpty()) {
    const auto previous = trackPlans_.value(r.number);
    if (!previous.isEmpty() &&
        (previous != key || r.status == "drop" || (fp && fp->deleted))) {
      if (auto old = plans_.find(previous); old != plans_.end()) {
        old->track.clear();
        old->removedFrozenMs = 0;
        old->pending = false;
        old->lastMrt = 0;
        old->altitude.reset();
      }
      trackPlans_.remove(r.number);
    }
  }
  if (key.isEmpty()) return;
  if (fp->deleted) {
    deletedPlans_[key] = source;
    if (current != plans_.end()) {
      detachRadar(current->track);
      plans_.erase(current);
    }
    return;
  }
  deletedPlans_.remove(key);
  if (current != plans_.end() && fp->acid != current->plan.acid &&
      !fp->gufi.isEmpty() && !current->plan.gufi.isEmpty() &&
      fp->gufi != current->plan.gufi) {
    detachRadar(current->track);
    plans_.erase(current);
  }
  auto& p = plans_[key];
  p.timing = r.timing;
  p.sourceMs = source;
  if (!p.firstSeen) p.firstSeen = receipt;
  if (fp->vfr && !p.plan.vfr) p.vfrSince = receipt;
  if (fp->suspended && !p.plan.suspended) p.suspendSince = receipt;
  const bool wasSuspended = p.plan.suspended;
  // Enrichment belongs to this revision. A stale or absent block cannot
  // establish that an earlier GUFI or airport still applies to this SFPN.
  if (p.recordedAssignment != fp->assignedBeacon) {
    p.recordedAssignment = fp->assignedBeacon;
    p.assignmentSinceMs = receipt;
  }
  p.plan = *fp;
  if (r.number.isEmpty()) {
    if (r.pseudo && p.track.isEmpty()) {
      p.pending = true;
      p.pendingAddress = r.address;
      p.pendingLocation = r.location;
      p.pendingObservationMs = r.mrtMs ? r.mrtMs : source;
      p.altitude = r.altitude;
    }
    if (wasSuspended && !fp->suspended && p.track.isEmpty()) p.pending = false;
  } else {
    p.pending = false;
    if (r.status == "drop") return;
    if (!p.track.isEmpty() && p.track != r.number) detachRadar(p.track);
    if (!r.frozen || r.newTrack || r.number != p.track) p.removedFrozenMs = 0;
    p.track = r.number;
    trackPlans_[r.number] = key;
    p.altitude = r.altitude;
    p.beacon = r.beacon;
    p.lastMrt = r.mrtMs;
    p.frozen = r.frozen;
    p.coasting = r.status.startsWith("coast");
  }
}
bool startsGeneration(qint64 previousMrt, const QString& previousAddress,
                      qint64 receiptMs, qint64 mrtMs, const QString& address,
                      bool acquisition) {
  return mrtMs > previousMrt &&
         (acquisition ||
          receiptMs - previousMrt > Traffic::coastSeconds * 1000 ||
          (!address.isEmpty() && !previousAddress.isEmpty() &&
           address != previousAddress));
}

void Traffic::apply(const TrackReport& r, qint64 receipt, bool history,
                    const TrackRecoveries& recoveries) {
  QString key = r.number;
  if (key.isEmpty()) {
    updatePlan(r, receipt);
    const auto listed = plans_.constFind(planKey(r.plan));
    if (listed == plans_.cend() || !tracks_.contains(listed->track)) return;
    key = listed->track;
  }
  auto it = tracks_.find(key);
  const bool wasAssociated = it != tracks_.end() && it->report.plan.has_value();
  const auto priorIndicators =
      wasAssociated ? it->report.plan->indicators : Indicators{};
  if (!r.number.isEmpty()) {
    if (r.mrtMs <= 0 || r.mrtMs <= dropped_.value(key) ||
        (it != tracks_.end() && r.mrtMs < it->report.mrtMs))
      return;
    if (r.status == "drop") {
      updatePlan(r, receipt);
      dropped_[key] = r.mrtMs;
      tracks_.remove(key);
      return;
    }
    if (!r.location || r.mrtMs + coastSeconds * 1000 < receipt) return;
    updatePlan(r, receipt);
    auto& t = tracks_[key];
    const auto proof = recoveries.constFind(key);
    const bool recovered =
        proof != recoveries.cend() && proof->matches(t.report) &&
        proof->nextMrt == r.mrtMs && proof->receipt == receipt &&
        proof->address == r.address && !r.newTrack;
    if (!recovered && startsGeneration(t.report.mrtMs, t.report.address,
                                       receipt, r.mrtMs, r.address, r.newTrack))
      t = {};
    if (history && t.report.location && r.mrtMs > t.report.mrtMs) {
      t.history.append({t.report.mrtMs, *t.report.location, t.report.altitude});
      while (!t.history.isEmpty() && (t.history.size() > 64 ||
                                      t.history.first().time < r.mrtMs - 60000))
        t.history.removeFirst();
    }
    if (!t.firstMrtMs) t.firstMrtMs = r.mrtMs;
    if (t.report.beacon != r.beacon) t.beaconSinceMs = receipt;
    if (r.adsb) {
      if (*r.adsb)
        t.adsbLossMs = 0;
      else if (t.adsbSupported.value_or(false))
        t.adsbLossMs = receipt;
      t.adsbSupported = r.adsb;
    }
    t.specialCoast = false;
    t.report = r;
    it = tracks_.find(key);
  }
  auto& target = *it;
  // Independent plan updates and the radar block must use the same revision.
  // The TAIS source timestamp can lag a newer plan delivered earlier.
  const auto linked = plans_.constFind(trackPlans_.value(key));
  if (linked != plans_.cend())
    target.report.plan = linked->plan;
  else if (planKey(r.plan).isEmpty() && r.plan && !r.plan->deleted)
    target.report.plan = r.plan;
  else
    target.report.plan.reset();
  const auto& plan = target.report.plan;
  // Detect even a brief clear/reappearance between two rendered frames.
  constexpr auto removable =
      Indicator::CX | Indicator::FP | Indicator::IF | Indicator::DM;
  if (plan && (plan->indicators & ~priorIndicators & removable))
    target.indicatorSinceMs = receipt;
  if (wasAssociated != plan.has_value()) target.associationSinceMs = receipt;
  if (!plan) {
    target.owner.clear();
    target.formerOwner.clear();
  } else if (plan->ocr != "PENDING") {
    if (target.pending && !target.owner.isEmpty() &&
        target.owner != plan->cps) {
      target.formerOwner = target.owner;
      target.acceptedMs = receipt;
    }
    if (!target.pending && target.owner != plan->cps)
      target.formerOwner.clear();
    target.owner = plan->cps;
  }
  target.pending = target.report.plan && target.report.plan->ocr == "PENDING";
  if (auto plan = plans_.find(trackPlans_.value(key)); plan != plans_.end()) {
    plan->owner = target.owner;
    plan->formerOwner = target.formerOwner;
  }
}

bool Traffic::advance(
    const TaisCache& cache, qint64 ms, const TrackRecoveries* recovery,
    const std::function<bool(const RadarTrack&)>& retainSpecial) {
  static const TrackRecoveries empty;
  const auto& recoveries = recovery ? *recovery : empty;
  const qint64 through = ms * 1000000 + 1;
  bool changed = false;
  const auto latest = pending_ ? std::optional(pending_->through) : cursor_;
  if ((latest && (through < *latest ||
                  through - *latest > coastSeconds * 1000000000LL)) ||
      revision_ != cache.revision()) {
    reset();
    changed = true;
  }
  revision_ = cache.revision();
  if (pending_) {
    if (!pending_->work.isFinished()) return changed;
    for (const auto& batch : pending_->work.takeResult()) {
      for (const auto& report : batch.reports) {
        if (!report.number.isEmpty()) lastReceipt_ = batch.receivedMs;
        apply(report, batch.receivedMs, !pending_->seed, recoveries);
      }
    }
    cursor_ = pending_->through;
    pending_.reset();
    changed = true;
  }
  QSet<QString> hidden;
  const auto expired = tracks_.removeIf([&](auto it) {
    const auto& r = it.value().report;
    if (r.frozen && r.plan && !r.plan->suspended) {
      const auto plan = plans_.constFind(trackPlans_.value(it.key()));
      if (plan != plans_.cend() && plan->removedFrozenMs)
        hidden.insert(it.key());
      return false;
    }
    if (r.mrtMs + coastSeconds * 1000 > ms) return false;
    if (retainSpecial && retainSpecial(it.value()) &&
        (!recovery || !recoveries.contains(it.key()) ||
         !recoveries.value(it.key()).matches(r))) {
      changed |= !it.value().specialCoast;
      it.value().specialCoast = true;
      return false;
    }
    if (!recovery || r.address.isEmpty() || r.frozen || r.pseudo ||
        r.status.startsWith("coast") ||
        ms - r.mrtMs > TrackRecovery::maxDurationMs)
      return true;
    const auto proof = recoveries.constFind(it.key());
    // Retain a confirmed track while its successor is queued for decoding.
    if (proof == recoveries.cend() || !proof->matches(r) ||
        (ms > proof->receipt && cursor_ && *cursor_ / 1000000 > proof->receipt))
      hidden.insert(it.key());
    return false;
  });
  changed |= hidden != hidden_;
  hidden_ = std::move(hidden);
  if (changed || expired) {
    visible_.clear();
    if (!hidden_.isEmpty()) {
      visible_ = tracks_;
      for (const auto& number : hidden_) visible_.remove(number);
    }
  }
  dropped_.removeIf(
      [ms](auto it) { return it.value() + coastSeconds * 1000 <= ms; });
  changed = changed || expired;
  if (cursor_ && through == *cursor_) return changed;
  const auto from = cursor_.value_or(std::max<qint64>(
      0, through - 1 - ownershipLookbehindSeconds * 1000000000LL));
  auto deliveries = cache.between(from, through);
  if (!deliveries) return changed;
  if (deliveries->isEmpty()) {
    cursor_ = through;
    return changed;
  }
  // A cold start also replays earlier ownership changes. Pending reports name
  // the receiver, while the last accepted report identifies the current owner.
  pending_.emplace(Pending{
      through, !cursor_,
      QtConcurrent::run(
          [rows = std::move(*deliveries)](QPromise<QList<Batch>>& promise) {
            QList<Batch> batches;
            for (const auto& d : rows) {
              if (promise.isCanceled()) return;
              if (!d.root.isEmpty() && d.root != "TATrackAndFlightPlan")
                continue;
              auto reports = parseTrackReports(d.body, d.facility);
              if (!reports.isEmpty())
                batches.append({d.receivedNs / 1000000, std::move(reports)});
            }
            promise.addResult(std::move(batches));
          })});
  return changed;
}
}  // namespace stars::net
