// Offline scoring adapter for the November 23 experiment. Input triples are
// grouped by address so at most one validated trace slice is resident.
#include <QFile>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <set>

#include "net/adsbfusion.h"
using namespace stars::net;
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::string address, last, turn;
  qint64 t0, t, t1;
  double x0, y0, x, y, x1, y1, vx, vy, wx, wy;
  bool v0, v1;
  adsb::Slice slice;
  std::set<std::pair<std::string, qint64>> contributing;
  std::vector<qint64> ages, brackets;
  int withInterior = 0, valid = 0;
  while (std::cin >> address >> turn >> t0 >> x0 >> y0 >> v0 >> vx >> vy >> t >>
         x >> y >> t1 >> x1 >> y1 >> v1 >> wx >> wy) {
    if (address != last) {
      last = address;
      slice = {};
      const auto key = adsb::normalizeIcao(QString::fromStdString(address));
      if (key) {
        QFile file(QString::fromLocal8Bit(argv[1]) + "/" + *key + ".json.gz");
        if (file.open(QIODevice::ReadOnly) &&
            file.size() <= adsb::kCompressedLimit)
          slice = adsb::decodeTrace(file.read(adsb::kCompressedLimit), *key,
                                    QDate(2026, 11, 23), {}, 1795449500000,
                                    1795450300000);
      }
    }
    TrajectoryAnchor a{t0, {x0, y0}, {}}, b{t1, {x1, y1}, {}};
    if (v0) a.velocity = QPointF(vx, vy);
    if (v1) b.velocity = QPointF(wx, wy);
    auto base = TrajectorySegment::between(a, b);
    if (!base) continue;
    auto assisted = AssistedSegment::between(a, b, slice);
    a.velocity.reset();
    b.velocity.reset();
    auto linear = TrajectorySegment::between(a, b);
    auto error = [&](QPointF p) {
      return std::hypot(std::remainder(p.x() - x, 360.) *
                            std::cos(y * std::numbers::pi / 180),
                        p.y() - y) *
             60 * 1852;
    };
    auto first = std::ranges::upper_bound(slice.points, t0, {},
                                          &adsb::Observation::timeMs);
    auto end = std::ranges::lower_bound(slice.points, t1, {},
                                        &adsb::Observation::timeMs);
    ++valid;
    withInterior += first != end;
    if (assisted) {
      auto lo = std::ranges::upper_bound(slice.points, t0, {},
                                         &adsb::Observation::timeMs) -
                1;
      auto hi = std::ranges::lower_bound(slice.points, t1, {},
                                         &adsb::Observation::timeMs);
      for (auto i = lo; i <= hi; ++i) contributing.emplace(address, i->timeMs);
      auto next = std::ranges::lower_bound(slice.points, t, {},
                                           &adsb::Observation::timeMs);
      auto prev = next->timeMs == t ? next : next - 1;
      ages.push_back(t - prev->timeMs);
      brackets.push_back(next->timeMs - prev->timeMs);
    }
    bool direct = false, relay = false;
    for (auto i = first; i < end; ++i) {
      direct |= i->source == adsb::Source::Adsb;
      relay |= i->source == adsb::Source::Adsr;
    }
    std::cout << address << " " << turn << " " << t1 - t0 << " " << end - first
              << " "
              << (direct && relay ? "mixed"
                  : relay         ? "adsr"
                  : direct        ? "adsb"
                                  : "other")
              << " "
              << (base->method() == TrajectoryMethod::Hermite ? "hermite"
                                                              : "linear")
              << " " << bool(assisted) << " " << error(*linear->at(t)) << " "
              << error(*base->at(t));
    for (double w : {.25, .5, .75, 1.})
      std::cout << " " << error(assisted ? *assisted->at(t, w) : *base->at(t));
    std::cout << "\n";
  }
  if (!ages.empty()) {
    std::ranges::sort(ages);
    std::ranges::sort(brackets);
    std::cerr << "valid TAIS segments / with interior observations / distinct "
                 "accepted chain observations / median left observation age ms "
                 "/ median bracket duration ms: "
              << valid << " " << withInterior << " " << contributing.size()
              << " " << ages[ages.size() / 2] << " "
              << brackets[brackets.size() / 2] << "\n";
  }
  return std::cin.eof() ? 0 : 1;
}
