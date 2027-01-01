#include "stars.h"

namespace stars {
void STARSPane::configureAlertSite() {
  // All pane input and drawing run on the UI thread. Supervisor switches
  // survive switching profiles within the same facility, as in REDS.
  static QMap<QString, std::shared_ptr<AlertSite>> sites;
  if (facility_.isEmpty()) return;
  auto& site = sites[artcc_ + '/' + facility_];
  if (!site) site = std::make_shared<AlertSite>();
  // A facility's first open pane starts a fresh traffic session.
  if (site.use_count() == 1) {
    site->mci.clear();
    site->conflictAck.clear();
    site->acknowledged.clear();
    site->indicatorAcks.clear();
    site->beaconAssignments.clear();
    site->requestedAltitudes.clear();
    site->lowAltitude.clear();
  }
  alertSite_ = site;
}

bool STARSPane::alertEnabled(const QString& function) const {
  const auto& off = alertSite_->inhibited;
  if (function == "MCI") return !off.contains("CA") && !off.contains("MCI");
  if (function == "APP") return !off.contains("MSAW") && !off.contains("APP");
  return (function == "CA" || function == "MSAW") && !off.contains(function);
}

bool STARSPane::supervisorCommand() {
  QString function;
  if (mode_ == Mode::CA) {
    const bool trackInhibit = input_.startsWith("K ");
    if (trackInhibit || input_.startsWith("M ")) {
      auto fields = input_.simplified().split(' ');
      if (fields.size() < 2 || fields.size() > (trackInhibit ? 2 : 3)) {
        response_ = "FORMAT";
        return true;
      }
      QString key;
      for (const auto& t : traffic_.tracks())
        if (t.report.plan &&
            (t.report.plan->acid == fields[1] || t.report.beacon == fields[1] ||
             t.report.plan->assignedBeacon == fields[1])) {
          if (!key.isEmpty()) {
            response_ = trackInhibit ? (!(fields[1].size() == 4 &&
                                          Preferences::validBeacon(fields[1]))
                                            ? "DUP ID " + fields[1]
                                            : QString("DUP BCN"))
                                     : QString("AMB TRK");
            return true;
          }
          key = t.report.number;
        }
      if (trackInhibit)
        caTrackCommand(key);
      else
        mciCommand(key, fields.value(2));
      if (response_.isEmpty()) {
        mode_ = Mode::None;
        input_.clear();
      }
      return true;
    }
    if (input_ == "AE" || input_ == "AI")
      function = "CA";
    else if (input_ == "ME" || input_ == "MI")
      function = "MCI";
    else {
      response_ = "FORMAT";
      return true;
    }
  } else if (mode_ == Mode::Multi) {
    if (input_ == "VME" || input_ == "VMI")
      function = "MSAW";
    else if (input_ == "VGE" || input_ == "VGI")
      function = "APP";
    else if (input_.startsWith("2ATPA") || input_.startsWith("2.5")) {
      response_ = atpa_.supervisor(input_);
      if (!response_.isEmpty() && response_ != "NO CHANGE") return true;
      atpa_.update(traffic_.tracks(), false);
      updateConflicts();
    } else
      return false;
  } else
    return false;

  if (!function.isEmpty()) {
    if (function == "APP" && !alertEnabled("MSAW")) {
      response_ = "ILL FNCT - MSAW OFF";
      return true;
    }
    auto& off = alertSite_->inhibited;
    const bool inhibit = input_.endsWith('I');
    response_.clear();
    if (off.contains(function) == inhibit)
      response_ = "NO CHANGE";
    else if (inhibit)
      off.insert(function);
    else
      off.remove(function);
  }
  if (function == "CA" || function == "MCI") updateConflicts();
  mode_ = Mode::None;
  input_.clear();
  return true;
}
}  // namespace stars
