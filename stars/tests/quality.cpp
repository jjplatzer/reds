// Local, receipt-ordered audit. Keep aircraft identifiers out of the output.
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPromise>
#include <QTextStream>

#include "aviation/terrain.h"
#include "fusion.h"
#include "net/archive.h"
#include "radar/latlon.h"

namespace stars {
struct QualityAudit {
  static void run(const QStringList& args) {
    const auto date = QDateTime::fromString(args[3], Qt::ISODate);
    const auto start = date.toSecsSinceEpoch();
    if (!date.isValid() || start % net::windowSeconds)
      throw std::runtime_error("expected aligned start");
    net::TaisCache::Snapshots windows;
    for (int i = 0; i < 2; ++i) {
      auto t = start + i * net::windowSeconds;
      windows[t] = net::loadWindow({args[1], {}}, args[2], t, {}, false);
      if (!windows[t] || windows[t]->parts.isEmpty())
        throw std::runtime_error("missing window");
    }
    // Private offline input. Never publish track identifiers or raw positions.
    if (args.size() == 5) {
      QTextStream out(stdout);
      for (const auto& w : std::as_const(windows)) {
        for (const auto& d : w->events) {
          if (!d.root.isEmpty() && d.root != "TATrackAndFlightPlan") continue;
          for (const auto& r : net::parseTrackReports(d.body, d.facility)) {
            if (r.number.isEmpty()) continue;
            QJsonObject row{{"site", args[2]},
                            {"start", start},
                            {"number", r.number},
                            {"new", r.newTrack},
                            {"status", r.status},
                            {"time", r.mrtMs},
                            {"receipt", d.receivedNs / 1000000},
                            {"address", r.address},
                            {"beacon", r.beacon},
                            {"plan", r.plan.has_value()},
                            {"blocked", r.frozen || r.pseudo}};
            if (r.plan) row["acid"] = r.plan->acid;
            if (r.adsb) row["adsb"] = *r.adsb;
            if (r.altitude) row["alt"] = *r.altitude;
            if (r.location) {
              row["lon"] = r.location->x();
              row["lat"] = r.location->y();
            }
            if (r.velocity) {
              row["east"] = r.velocity->x();
              row["north"] = r.velocity->y();
            }
            out << QJsonDocument(row).toJson(QJsonDocument::Compact) << "\n";
          }
        }
      }
      return;
    }
    QPromise<Fusion::Index> work;
    auto result = work.future();
    work.start();
    Fusion::index(work, windows, {});
    work.finish();
    const auto index = result.takeResult();

    struct Generation {
      qint64 first{}, receipt{};
      bool associated{}, coast{}, identified{};
      int active{};
      // Only count zero-altitude speeds followed by an explicit coast.
      std::optional<double> slowest, beforeCoast;
      bool nonzero{}, incomplete{};
      double peak{}, observedPeak{};
      std::optional<QPointF> previous;
      qint64 previousMs{};
      void observe(const net::TrackReport& r) {
        nonzero |= r.altitude && *r.altitude != 0;
        incomplete |=
            !r.altitude || !r.location || !r.adsb || r.address.isEmpty();
        if (r.status == "coasting") beforeCoast = slowest;
        if (r.status != "active") return;
        incomplete |= !r.velocity || r.mrtMs <= previousMs;
        if (r.velocity) {
          peak = std::max(peak, r.speed);
          if (r.altitude == 0 && (!slowest || r.speed < *slowest))
            slowest = r.speed;
        }
        // Coasting positions are predictions. Only compare actual detections.
        if (previous && r.location && r.mrtMs > previousMs)
          observedPeak = std::max(observedPeak,
                                  radar::distanceNM(*previous, *r.location) *
                                      3600000.0 / double(r.mrtMs - previousMs));
        previous = r.location;
        previousMs = r.mrtMs;
      }
    };
    struct LastDrop {
      QString number;
      bool arrival{};
      qint64 receipt{};
    };
    QMap<QString, Generation> open;
    QMap<QString, LastDrop> dropped;
    QMap<QString, QString> arrivalAddress;
    QTextStream out(stdout);
    const auto prefix = args[2] + " " + args[3] + " ";
    int arrivals = 0;
    int acquired = 0, closed = 0, single = 0, changed = 0, candidates = 0;
    for (const auto& w : windows) {
      for (const auto& d : w->events) {
        if (!d.root.isEmpty() && d.root != "TATrackAndFlightPlan") continue;
        const auto ms = d.receivedNs / 1000000;
        for (const auto& r : net::parseTrackReports(d.body, d.facility)) {
          if (r.number.isEmpty()) continue;
          const bool address = !r.address.isEmpty() && r.address != "000000";
          if (r.newTrack) arrivalAddress.remove(r.number);
          if (r.plan && address && r.plan->type == "A")
            arrivalAddress[r.number] = r.address;
          if (r.newTrack) {
            open.remove(r.number);
            if (r.status == "active" && !r.plan) {
              ++acquired;
              open.insert(r.number, {r.mrtMs, ms});
              const auto prior = dropped.constFind(r.address);
              if (address && prior != dropped.cend() &&
                  prior->number != r.number && ms >= prior->receipt &&
                  ms - prior->receipt <= 30000) {
                ++changed;
                arrivals += prior->arrival;
              }
            }
          }
          if (r.status == "drop") {
            const bool arrival = arrivalAddress.take(r.number) == r.address;
            if (address) dropped[r.address] = {r.number, arrival, ms};
          }
          auto g = open.find(r.number);
          if (g == open.end()) continue;
          g->observe(r);
          g->active += r.status == "active";
          g->coast |= r.status == "coasting";
          g->identified |= address || !r.beacon.isEmpty() ||
                           r.adsb.value_or(false) || r.frozen;
          if (r.plan && !g->associated) {
            g->associated = true;
            out << prefix << "plan " << r.plan->type << " " << ms - g->receipt
                << "\n";
          }
          if (r.status != "drop") continue;
          ++closed;
          if (g->beforeCoast)
            out << prefix << "surface " << *g->beforeCoast << " " << g->active
                << " " << g->associated << " " << g->identified << " "
                << g->nonzero << " " << g->incomplete << " " << g->peak << " "
                << g->observedPeak << " " << ms - g->receipt << "\n";
          if (g->active == 1 && g->coast && !g->associated) ++single;
          if (index.transients.contains({r.number, g->first})) {
            if (g->associated || g->identified || g->active != 1 || !g->coast)
              throw std::runtime_error("protected return");
            ++candidates;
            out << prefix << "candidate " << ms - g->receipt << "\n";
          }
          open.erase(g);
        }
      }
    }
    if (candidates != index.transients.size())
      throw std::runtime_error("unmatched transient");
    out << prefix << "summary " << acquired << " " << closed << " " << single
        << " " << candidates << " " << changed << " " << arrivals << " "
        << index.nearbyReturns << "\n";
  }
};
}  // namespace stars

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  if (argc == 3 && app.arguments()[1] == "--terrain") {
    stars::aviation::Terrain terrain(app.arguments()[2]);
    QTextStream in(stdin), out(stdout);
    while (!in.atEnd()) {
      const auto fields = in.readLine().simplified().split(' ');
      if (fields.size() != 2) return 2;
      bool x = false, y = false;
      const QPointF point(fields[0].toDouble(&x), fields[1].toDouble(&y));
      if (!x || !y) return 2;
      if (auto h = terrain.lookup(point))
        out << h->mean << " " << h->minimum << " " << h->maximum << "\n";
      else
        out << "unknown\n";
    }
    return 0;
  }
  if (argc != 4 && !(argc == 5 && app.arguments()[4] == "--reports")) return 2;
  try {
    stars::QualityAudit::run(app.arguments());
  } catch (const std::exception& e) {
    qWarning() << e.what();
    return 1;
  }
}
