#pragma once
#include <algorithm>
#include <iostream>

#include "net/archive.h"
#include "net/track.h"

namespace stars::net {
// A private timeline for tests. The archive and its deliveries are immutable.
// Move a batch only as early as its newest measurement. Preserve sequence
// across late and plan-only messages. No report can leapfrog an earlier event.
struct PlaybackClock {
  // Keep the delivery atomic. If any record lacks trustworthy timing, keep
  // the whole delivery at receipt. Never expose a measurement before MRT.
  static qint64 sourceTime(const QList<TrackReport>& reports, qint64 receiptNs,
                           bool stars) {
    qint64 latest = 0;
    for (const auto& r : reports) {
      if (!r.sourceMs || r.timing.safaSync != ClockSync::Synchronized)
        return receiptNs;
      qint64 time = r.sourceMs;
      if (stars) {
        const auto delay = r.safaDelayMs(StarsTimeUnit::Milliseconds);
        if (!delay || std::abs(*delay) > 1000) return receiptNs;
        time -= *delay;
      }
      if (time > receiptNs / 1000000 || receiptNs / 1000000 - time > 30000)
        return receiptNs;
      latest = std::max({latest, time, r.mrtMs});
    }
    return latest && latest <= receiptNs / 1000000 ? latest * 1000000
                                                   : receiptNs;
  }

  static void seed(TaisCache& cache, qint64 start, QString mode,
                   TaisCache* recorded = nullptr,
                   QMap<qint64, qint64>* availability = nullptr) {
    QMap<qint64, std::shared_ptr<TaisWindow>> windows;
    // Keep the first seed deliveries inside the available archive. Losing
    // one would change firstMrtMs for the lifetime of a long-lived track.
    qint64 prior = recorded ? (start - 300) * 1000000000LL : 0;
    struct Terminal {
      QString address, airport = "-", plan;
      qint64 active{}, coast{}, freeze{};
      bool arrival{};
    };
    QMap<QString, Terminal> tracks;
    QMap<QString, qint64> drops;
    for (auto second : {start - 300, start, start + 300}) {
      if (recorded && second > start) break;
      auto data = loadWindow(cache.source_, cache.facility_, second, {}, false);
      if (!data || data->parts.isEmpty())
        throw std::runtime_error("missing playback input");
      if (recorded) recorded->windows_[second].data = data;
      auto& window = windows[second];
      if (!window) window = std::make_shared<TaisWindow>();
      window->parts = data->parts;
      for (const auto& d : data->events) {
        auto receipt = d.receivedNs / 1000000;
        qint64 newest = 0;
        const auto reports = parseTrackReports(d.body, d.facility);
        const bool source = mode == "stars" || mode == "safa" || availability;
        const auto candidate =
            source ? sourceTime(reports, d.receivedNs, mode != "safa")
                   : d.receivedNs;
        const auto effective = std::max(prior, candidate);
        if (availability) {
          // Duplicate receipts cannot identify a unique source delivery.
          auto& stamp = (*availability)[d.receivedNs];
          stamp = stamp ? d.receivedNs : effective;
        }
        for (const auto& r : reports) {
          if (recorded && second == start && receipt < start * 1000 + 240000) {
            std::cout << "clock " << (d.receivedNs - effective) / 1000000 << " "
                      << (effective > candidate) << " " << (r.status == "drop")
                      << " " << (r.plan && r.plan->ocr == "PENDING") << " "
                      << (r.mrtMs ? effective / 1000000 - r.mrtMs : -1) << " "
                      << r.newTrack << "\n";
          }
          if (recorded) continue;
          if (r.plan && r.plan->deleted && drops.contains(r.plan->sfpn)) {
            std::cout << "deletion " << receipt - drops.take(r.plan->sfpn)
                      << "\n";
          }
          if (r.number.isEmpty() || r.mrtMs <= 0) continue;
          newest = std::max(newest, r.mrtMs);
          auto& s = tracks[r.number];
          if (r.newTrack || (!r.address.isEmpty() && s.address != r.address))
            s = {};
          if (!r.address.isEmpty()) s.address = r.address;
          if (r.status == "drop") {
            if (s.active && s.active <= r.mrtMs) {
              std::cout << "terminal " << s.airport.toStdString() << " "
                        << s.arrival << " " << s.active << " " << s.coast << " "
                        << s.freeze << " " << r.mrtMs << " " << receipt << "\n";
              if (!s.plan.isEmpty()) drops[s.plan] = receipt;
            }
            tracks.remove(r.number);
            continue;
          }
          if (r.plan && !r.plan->deleted) {
            s.plan = r.plan->sfpn;
            drops.remove(s.plan);
            s.arrival = r.plan->type.startsWith('A');
            s.airport = r.plan->airport.isEmpty() ? "-" : r.plan->airport;
          }
          if (r.mrtMs < s.active || receipt - r.mrtMs > 30000) continue;
          if (r.frozen) {
            if (!s.freeze) s.freeze = r.mrtMs;
          } else if (r.status.startsWith("coast")) {
            if (!s.coast) s.coast = r.mrtMs;
          } else if (r.location && !r.pseudo) {
            s.active = r.mrtMs;
            s.coast = s.freeze = 0;
          }
        }
        auto scheduled = candidate;
        if (mode == "mrt" || mode == "combined") {
          // Use the observed batch lag for plan-only messages via the preceding
          // watermark. Preserve stale and future batches at their actual
          // receipt.
          if (newest && receipt - newest <= 30000)
            scheduled = std::min(scheduled, newest * 1000000);
          else if (!newest && prior)
            scheduled = std::max(prior, scheduled - 10000000000LL);
        } else if (mode == "plus5")
          scheduled += 5000000000LL;
        else if (mode == "minus5")
          scheduled -= 5000000000LL;
        prior = std::max(prior, scheduled);
        auto key = prior / 300000000000LL * 300;
        auto& dest = windows[key];
        if (!dest) dest = std::make_shared<TaisWindow>();
        auto copy = d;
        copy.receivedNs = prior;
        dest->events.append(std::move(copy));
      }
    }
    for (auto it = windows.cbegin(); it != windows.cend(); ++it)
      if (!it.value()->parts.isEmpty())
        cache.windows_[it.key()].data = it.value();
  }
};
}  // namespace stars::net
