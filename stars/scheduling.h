#pragma once
#include <QHash>
#include <QSet>
#include <algorithm>
#include <vector>

#include "surveillance.h"

namespace stars {
// One instance per experimental pane. Only rank already eligible addresses.
// Hints never authorize a reconstruction or extend a track lifetime.
struct Scheduling {
  enum Policy { Order, Gap, Cache, Stable };
  int limit = 256;
  Policy policy = Order;
  int lead = 0;
  struct State {
    QString number;
    qint64 seen{}, generation{}, since{}, onset{}, receipt{};
    bool allocated{}, urgent{};
  };
  struct Bid {
    QString key;
    int score;
  };
  QHash<QString, State> state;
  std::vector<Bid> bids;
  qint64 last = -1, pass = 0;
  int peak{}, changes{};
  void begin(qint64 epoch) {
    if (epoch < last || epoch - last > 5000) state.clear();
    last = epoch;
    ++pass;
    bids.clear();
  }
  void offer(const QString& key, const QString& number, qint64 generation,
             const Surveillance* context) {
    auto& s = state[key];
    if (s.number != number || s.generation != generation) {
      s = {number, pass, generation, last};
      context = nullptr;
    }
    s.seen = pass;
    int score = 0;
    s.urgent = false;
    if (policy != Order && context) {
      const auto& c = *context;
      // Approximate remaining useful milliseconds. Earlier hints are
      // discounted. A validated bracket makes retaining the slot cheaper.
      s.urgent = s.onset && s.onset <= last + lead && s.receipt > last &&
                 s.receipt <= c.horizon && s.receipt - s.onset <= 60000 &&
                 (!c.barrierTime || c.barrierTime > s.onset);
      if (s.urgent)
        score =
            20000 + int(s.receipt - std::max(last, s.onset)) /
                        (1 + int(std::max<qint64>(0, s.onset - last) / 5000));
      else if (c.previous && c.next > last && c.receipt <= c.horizon &&
               c.receipt - c.previous <= 60000 && !c.barrierTime)
        score = int(std::clamp<qint64>(c.next - c.previous, 0, 15000));
      if (policy >= Cache && c.before && c.after && score) score += score / 4;
      if (policy == Stable && s.allocated && last - s.since < 15000)
        score += 250000;
      if (s.allocated)
        score += last - s.since < 5000 ? 5000 : 1000;
      else
        score += int(std::min<qint64>(last - s.since, 90000));
    }
    bids.push_back({key, score});
  }
  void select(QSet<QString>& wanted) {
    state.removeIf([this](auto it) { return it.value().seen != pass; });
    peak = std::max(peak, int(bids.size()));
    const auto n = std::clamp(limit, 0, int(bids.size()));
    if (policy != Order && n < int(bids.size()))
      std::nth_element(bids.begin(), bids.begin() + n, bids.end(),
                       [](const Bid& a, const Bid& b) {
                         return a.score != b.score ? a.score > b.score
                                                   : a.key < b.key;
                       });
    for (int i = 0; i < n; ++i) wanted.insert(bids[i].key);
    for (const auto& b : bids) {
      auto& s = state[b.key];
      const bool next = wanted.contains(b.key);
      if (next != s.allocated) {
        ++changes;
        s.since = last;
        s.allocated = next;
      }
    }
  }
};
}  // namespace stars
