#include "datablock.h"

#include <cmath>

#include "aviation/terrain.h"
#include "fusion.h"

namespace stars {
// TI 6191.409 Table 2-12, in priority order. OLD is steady and masks
// the lower priority indicators, including for implied acknowledgement.
QString blinkingIndicator(net::Indicators indicators) {
  using net::Indicator;
  if (indicators.testFlag(Indicator::Old)) return {};
  if (indicators.testFlag(Indicator::CX)) return QStringLiteral("CX");
  if (indicators.testFlag(Indicator::FP)) return QStringLiteral("FP");
  if (indicators.testFlag(Indicator::IF)) return QStringLiteral("IF");
  if (indicators.testFlag(Indicator::DM)) return QStringLiteral("DM");
  return {};
}

QString specialCondition(const QString& beacon) {
  static const QMap<QString, QString> codes{{"7400", "LL"},
                                            {"7500", "HJ"},
                                            {"7600", "RF"},
                                            {"7700", "EM"},
                                            {"7777", "MI"}};
  return codes.value(beacon);
}
bool beaconMismatch(const net::TrackReport& report) {
  const auto valid = [](const QString& code) {
    return code.size() == 4 && code != "0000" && Preferences::validBeacon(code);
  };
  const auto& plan = report.plan;
  return plan && !plan->deleted && !plan->suspended && !report.pseudo &&
         valid(report.beacon) && valid(plan->assignedBeacon) &&
         report.beacon != plan->assignedBeacon &&
         specialCondition(report.beacon).isEmpty();
}

namespace {
QString scratchpadGlyphs(QString text) {
  // The STARS bitmap font stores the triangle at 0x80.
  for (auto& ch : text) {
    if (ch == u'Δ' || ch == u'∆' || ch == u'△') ch = QChar(0x80);
  }
  return text;
}

// TAIS does not identify primary-only plots explicitly. Treat a zero as a
// placeholder only over positive terrain, at the reported radar position.
bool primaryOnly(const net::TrackReport& r) {
  if (r.status == "drop" || !anonymousReturn(r)) return false;
  const auto elevation = aviation::Terrain::installed().lookup(*r.location);
  return elevation && elevation->mean > 0;
}

QString digits(int n, int width) {
  return QString::number(n).rightJustified(width, '0');
}
}  // namespace
QString symbolTCP(const QString& s) {
  if (s.isEmpty() || s == "UNKNOWN" || s == "UNASSIGNED" ||
      s == "UNAVAILABLE" || s == "NONE" || s == "PENDING")
    return {};
  return s.back().isLetterOrNumber() ? s.right(1) : QString{};
}
Datablock datablock(const net::RadarTrack& t, const QString& tcp,
                    const QSet<QString>& localTCPs, const Preferences& prefs,
                    const colors::Palette& palette, bool vfrSymbol,
                    bool beaconReadout, bool requestedAltitude, qint64 ms,
                    AtpaDisplay atpa, SlewDisplay slew,
                    bool hideAssignedAltitudes,
                    const QStringList& subsetSymbols) {
  const auto& r = t.report;
  const auto& p = r.plan;
  const bool owned = p && !tcp.isEmpty() && t.owner == tcp;
  const bool pending = p && p->ocr == "PENDING";
  const bool inbound = pending && !tcp.isEmpty() && p->cps == tcp;
  const bool accepted = p && !tcp.isEmpty() && t.formerOwner == tcp;
  const bool attention = owned || inbound || accepted;
  const auto spc = specialCondition(r.beacon);
  const bool quick = p && !attention &&
                     (slew.quickLook || prefs.quickLook.contains(t.owner) ||
                      prefs.quickLook.contains("ALL"));
  const bool plus =
      quick && prefs.quickLook.value(t.owner, prefs.quickLook.value("ALL"));
  const bool full =
      p && (attention || quick || slew.conflict || slew.mciSuppressed ||
            !spc.isEmpty() || beaconReadout);
  const auto& br = prefs.brightness;
  const bool dim =
      (inbound || (accepted && ms < t.acceptedMs + 5000)) && ms / 500 % 2 == 0;
  const int level = slew.highlighted ? br.fullDatablocks
                    : slew.dwelled   ? 100
                                     : (attention ? br.fullDatablocks
                                        : full    ? br.otherTracks
                                                  : br.limitedDatablocks) /
                                           (dim ? 2 : 1);
  const auto color =
      (attention || plus) ? palette.OwnedDatablock : palette.UnownedDatablock;
  Datablock d;
  d.full = full;
  const int reported =
      p ? int(leaderDirections.indexOf(p->direction.trimmed().toUpper())) : -1;
  d.direction = owned ? prefs.leaderDirection : 0;
  if (reported >= 0 && (!owned || slew.taisLeaderDirection))
    d.direction = reported;
  if (p && slew.direction) d.direction = *slew.direction;
  d.color = colors::brightness(
      slew.highlighted ? palette.SelectedDatablock : color, level);
  const auto owner = t.owner.isEmpty() && p ? p->cps : t.owner;
  d.symbol = symbolTCP(owner);
  if (!d.symbol.isEmpty() && subsetSymbols.contains(owner))
    d.symbol = owner.right(2);
  if (d.symbol.isEmpty()) {
    const bool selected = r.beacon.size() == 4 &&
                          (prefs.selectedBeacons.contains(r.beacon) ||
                           prefs.selectedBeacons.contains(r.beacon.left(2)));
    if (selected && !slew.adaptedBeaconSymbol.isEmpty())
      d.symbol = slew.adaptedBeaconSymbol;
    else if (vfrSymbol && r.beacon == "1200")
      d.symbol = "V";
    else if (selected)
      d.symbol = QChar(129);
    else
      d.symbol = "*";
  }
  const int symbolLevel = slew.highlighted ? br.positions
                          : attention && !slew.dwelled
                              ? br.positions / (dim ? 2 : 1)
                              : level;
  d.symbolColor =
      colors::brightness(slew.highlighted      ? palette.SelectedDatablock
                         : (attention || plus) ? palette.PositionSymbolOwned
                                               : palette.UnownedDatablock,
                         symbolLevel);
  d.showSymbol = symbolLevel > 0;
  d.leaderColor = d.color;
  d.showLeader = level > 0;
  const auto& limits =
      p ? prefs.associatedAltitude : prefs.unassociatedAltitude;
  // A primary-only LDB has no numeric Mode C to altitude-filter (Fig. 2-23).
  const bool radarOnly = primaryOnly(r);
  d.visible = (!p || !p->suspended || beaconReadout) &&
              (full || slew.conflict || beaconReadout || slew.temporaryBeacon ||
               !spc.isEmpty() || radarOnly || !r.altitude ||
               (*r.altitude >= limits[0] && *r.altitude <= limits[1]));
  if (!d.visible || !level) return d;

  using net::Indicator;
  const auto indicators = p ? p->indicators : net::Indicators{};
  const auto altitude =
      r.frozen                                           ? QString("ZZ")
      : (t.specialCoast || r.status.startsWith("coast")) ? QString("CST")
      : indicators.testFlag(Indicator::Ambiguous)        ? QString("AMB")
      : indicators.testFlag(Indicator::NotAcquired)      ? QString("NAT")
      : radarOnly                                        ? QString("RDR")
      : !r.altitude                                      ? QString("   ")
      : *r.altitude < 0
          ? "N" + digits(int(std::round(-double(*r.altitude) / 100)), 2)
          : digits(int(std::round(*r.altitude / 100.)), 3);
  const auto speed = digits(int(std::round(r.speed / 10)), 2);
  const auto phaseMs = ms % 6000;
  const int phase = phaseMs < 2000 || (phaseMs >= 3000 && phaseMs < 5000) ? 1
                    : phaseMs < 3000                                      ? 2
                                                                          : 3;
  if (!spc.isEmpty() && (slew.acknowledged || ms / 500 % 2 != 0)) {
    d.alertRow = p ? 1 : 0;
    d.alertColor = colors::brightness(
        spc == "MI" ? palette.CautionDatablock : palette.AlertDatablock, level);
    d.rows[d.alertRow] = spc;
  }
  if (slew.lowAltitude || slew.conflict) {
    const int row = p ? 1 : 0;
    if (!spc.isEmpty()) {
      d.alertSuffix = "/" + d.rows[row].leftJustified(spc.size());
      d.alertSuffixColor = colors::brightness(
          spc == "MI" ? palette.CautionDatablock : palette.AlertDatablock,
          level);
    }
    const bool flash = ms / 500 % 2 != 0;
    QString alerts;
    if (slew.lowAltitude)
      alerts = (slew.lowAltitudeAcknowledged || flash) ? "LA" : "  ";
    if (slew.conflict) {
      if (!alerts.isEmpty()) alerts += "/";
      alerts += (slew.conflictAcknowledged || flash) ? "CA" : "  ";
    }
    d.rows[row] = alerts;
    d.alertRow = row;
    d.alertColor = colors::brightness(palette.AlertDatablock, level);
  }
  if (!p) {
    if (beaconReadout || slew.temporaryBeacon ||
        slew.beacon.value_or(prefs.ldbBeaconCodes) || slew.conflict ||
        !spc.isEmpty())
      d.rows[1] = r.beacon;
    // TI 6191.409 Fig. 6-9 adds speed only for the five-second slew readout.
    d.rows[2] = altitude;
    if (slew.temporaryBeacon) d.rows[2] += " " + speed;
    if (beaconReadout || slew.temporaryBeacon) d.rows[3] = slew.readoutIdentity;
    return d;
  }
  QString primary = p->primary;
  if (primary.isEmpty() &&
      (p->type == "P" || p->type == "D" || p->type.startsWith("DEP")) &&
      p->exitFix != "UNASSIGNED")
    primary = p->exitFix.section('.', 0, 0).left(3);
  if (slew.adsIndicators && t.adsbSupported == false)
    d.adsMark =
        t.adsbLossMs ? Datablock::AdsMark::Hollow : Datablock::AdsMark::Filled;
  QString left = altitude;
  if (phase != 1 && !primary.isEmpty()) left = scratchpadGlyphs(primary);
  const bool lossNotice = d.adsMark == Datablock::AdsMark::Hollow &&
                          ms >= t.adsbLossMs && ms - t.adsbLossMs < 10000;
  if (lossNotice) left = "ADB";
  if (!full) {
    d.rows[2] =
        left.leftJustified(3, ' ', true) + " " +
        (indicators.testFlag(Indicator::Old) ? QStringLiteral("OLD") : speed);
    return d;
  }
  d.rows[2] = beaconReadout && !r.beacon.isEmpty() ? r.beacon
              : !p->acid.isEmpty()                 ? p->acid
              : !p->assignedBeacon.isEmpty()       ? p->assignedBeacon
                                                   : r.beacon;
  if (!beaconReadout && !p->acid.isEmpty() &&
      (slew.msawInhibit || (!p->ifr && (p->vfr || r.beacon == "1200"))))
    d.rows[2] += "*";
  if (slew.mciSuppressed) {
    if (d.rows[2].endsWith('*'))
      d.rows[2].back() = '+';
    else
      d.rows[2] += QChar(0x80);
  }
  QString handoff =
      indicators.testFlag(Indicator::AutoHandoffDisabled) ? "A" : " ";
  if (pending && localTCPs.contains(t.owner) && localTCPs.contains(p->cps) &&
      t.owner != p->cps)
    handoff = p->cps.right(1);
  if (accepted && ms < t.acceptedMs + 5000 && localTCPs.contains(t.owner))
    handoff = t.owner.right(1);
  if ((phase == 3 || (phase == 2 && primary.isEmpty())) &&
      (!p->secondary.isEmpty() || slew.inferredSecondaryTriangle)) {
    left = p->secondary.isEmpty() ? QString(QChar(0x80))
                                  : scratchpadGlyphs(p->secondary);
    handoff = "+";
  }
  QString right;
  if (phase == 1) {
    // TI 6191.409 Table 2-12. Replace only the speed slot during its
    // timeshare, leaving the flight rule and category steady.
    if (indicators.testFlag(Indicator::Old)) {
      right = "OLD";
    } else {
      right = speed;
      if (!slew.indicatorsAcknowledged) {
        const auto code = blinkingIndicator(indicators);
        if (!code.isEmpty()) right = ms / 500 % 2 ? code : QStringLiteral("  ");
      }
      right += p->rules.leftJustified(1) + p->category.left(1).leftJustified(1);
    }
  } else {
    right =
        p->aircraftType.isEmpty() ? slew.traceAircraftType : p->aircraftType;
    if (p->rnav && !right.isEmpty()) right += "^";
  }
  const int feet = slew.requestedAltitude.value_or(p->requestedAltitude);
  if (phase == 3 && requestedAltitude && feet > 0)
    right = "R" + digits(feet / 100, 3);
  if (lossNotice) left = "ADB";
  d.rows[3] =
      left.leftJustified(3, ' ', true) + handoff + right.leftJustified(5);
  // TI 6191.409 Fig. 2-20. Fields 6 and 7 timeshare independently.
  const bool mismatch = beaconMismatch(r);
  const bool showReported = mismatch && (atpa.field.isEmpty() || phase != 1);
  if (!showReported) d.rows[4] = atpa.field.left(5);
  d.fieldLength = d.rows[4].size();
  d.fieldColor = atpa.fieldStatus == AtpaStatus::Warning
                     ? colors::brightness(palette.ATPAWarning, level)
                 : atpa.fieldStatus == AtpaStatus::Alert
                     ? colors::brightness(palette.ATPAAlert, level)
                     : d.color;
  if (showReported) d.rows[4] = r.beacon;
  const bool showAltitude = p->assignedAltitude && !hideAssignedAltitudes;
  const int column = d.direction >= 4 ? 5 : 6;
  if (mismatch && (!showAltitude || phase != 1)) {
    // Reserve the width during the dark half so west leaders stay aligned.
    d.rows[4] = d.rows[4].leftJustified(column) +
                (ms / 500 % 2 ? p->assignedBeacon : QString(4, ' '));
  } else if (showAltitude) {
    d.rows[4] = d.rows[4].leftJustified(column) + "A" +
                digits(p->assignedAltitude / 100, 3);
  }
  return d;
}
}  // namespace stars
