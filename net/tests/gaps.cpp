#include <QFile>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <iostream>
#include <numbers>
#include <stdexcept>

#include "calibration.h"
#include "smoothing.h"
using namespace stars::net;
using namespace stars::net::experiment;
namespace {
double length(QPointF p) { return std::hypot(p.x(), p.y()); }
TrajectoryAnchor read() {
  qint64 t;
  double x, y, vx, vy;
  bool valid;
  if (!(std::cin >> t >> x >> y >> valid >> vx >> vy))
    throw std::runtime_error("invalid anchor");
  TrajectoryAnchor a{t, {x, y}, {}};
  if (valid) a.velocity = QPointF(vx, vy);
  return a;
}
std::array<double, 8> cpu{};
int acceptedBlocks = 0;
void score(const std::string& id, int band,
           const std::vector<TrajectoryAnchor>& block, qint64 receipt,
           const adsb::Slice& slice, const adsb::Slice& shifted, double q) {
  const auto& a = block.front();
  const auto& b = block.back();
  Frame frame(a.position, b.position);
  auto end = frame.local(b.position);
  auto duration = b.timeMs - a.timeMs;
  if (frame.east <= 1 || length(end) < 1 ||
      length(end) > 800 * knot * duration / 1000.)
    return;
  const auto base = TrajectorySegment::between(a, b);
  const auto assisted = AssistedSegment::between(a, b, slice);
  const bool recover = !base || receipt - a.timeMs > 30000;
  const auto recovery = recover && receipt >= b.timeMs
                            ? RecoveryExperiment::check(a, b, receipt, slice)
                            : std::nullopt;
  bool accepted = recover ? bool(recovery) : bool(assisted);
  if (block.size() == 2) {
    std::cerr << "observed " << duration << " " << accepted << " "
              << (receipt - a.timeMs) << "\n";
    return;
  }
  if (!accepted)
    std::cerr << "reject " << band << " "
              << (slice.points.empty() ? "missing"
                  : recover            ? "recovery"
                                       : "assist")
              << "\n";
  bool production =
      accepted && receipt - a.timeMs <= 60000 && duration <= 60000;
  auto baseline = [&](qint64 t) {
    return base ? frame.local(*base->at(t))
                : end * (double(t - a.timeMs) / duration);
  };
  auto current = [&](qint64 t) {
    return production
               ? frame.local(recover ? recovery->at(t) : *assisted->at(t))
               : baseline(t);
  };
  const auto shiftedPath =
      accepted && recover ? RecoveryExperiment::check(a, b, receipt, shifted)
                          : std::nullopt;
  const auto shiftedAssist = accepted && !recover
                                 ? AssistedSegment::between(a, b, shifted)
                                 : std::nullopt;
  const bool shiftedOK = shiftedPath || shiftedAssist;
  std::array<std::optional<Curve>, 8> paths;
  bool common = accepted;
  if (accepted) {
    ++acceptedBlocks;
    for (int i = 0; i < 8; i++) {
      auto model = i < 2             ? Model::CV
                   : i < 4 || i == 7 ? Model::CA
                   : i == 4          ? Model::Residual
                                     : Model::Cubic;
      auto start = std::clock();
      if (i < 6 || shiftedOK)
        paths[i] =
            smooth(a, b, i >= 6 ? shifted : slice, model, i % 2 || i == 4,
                   q > 0 ? q : (model == Model::CA ? 1. : 10.));
      cpu[i] += double(std::clock() - start) / CLOCKS_PER_SEC;
      if (i == 5 && paths[i] && a.velocity && b.velocity) {
        auto& k = paths[i]->knots;
        std::cerr << "boundary " << band << " "
                  << length(k.front().v - *a.velocity * knot) << " "
                  << length(k.back().v - *b.velocity * knot) << "\n";
      }
      common &= bool(paths[i]);
    }
  }
  // Truth only enters scoring and stratification, never filter construction.
  std::string motion = "straight";
  if (a.velocity && b.velocity) {
    auto v = *a.velocity, w = *b.velocity;
    double angle = std::abs(
        std::atan2(v.x() * w.y() - v.y() * w.x(), QPointF::dotProduct(v, w)));
    if (angle >= 10 * std::numbers::pi / 180)
      motion = "turn";
    else if (std::abs(length(v) - length(w)) >= 8)
      motion = "speed";
  } else
    motion = "unknown";
  bool first = true;
  for (size_t j = 1; j + 1 < block.size(); j++) {
    const auto& truth = block[j];
    auto t = truth.timeMs;
    if (t - a.timeMs < 1000 || b.timeMs - t < 1000) continue;
    QPointF axis = truth.velocity.value_or(end);
    if (length(axis) < 1) axis = end;
    axis /= length(axis);
    std::cout << id << " " << band << " " << motion << " " << common << " "
              << first;
    for (int i = -3; i <= 8; i++) {
      bool used = i == 8    ? shiftedOK
                  : i == -3 ? bool(base)
                  : i == -2 ? production
                  : i == -1 ? accepted
                            : bool(paths[i]);
      auto at = [&](qint64 when) {
        if (i == -3) return baseline(when);
        if (i == 8 && shiftedOK)
          return frame.local(recover ? shiftedPath->at(when)
                                     : *shiftedAssist->at(when));
        if ((i == -1 || (i == 8 || (i >= 0 && !paths[i]))) && accepted &&
            recover)
          return frame.local(recovery->at(when));
        if (i >= 0 && i < 8 && paths[i]) return paths[i]->at(when);
        return current(when);
      };
      auto p = at(t), error = p - frame.local(truth.position);
      auto velocity = (at(t + 100) - at(t - 100)) * 5;
      std::cout << " " << used << " " << length(error) << " "
                << std::abs(QPointF::dotProduct(error, axis)) << " "
                << std::abs(error.x() * axis.y() - error.y() * axis.x()) << " "
                << (truth.velocity ? length(velocity - *truth.velocity * knot)
                                   : -1.)
                << " " << length(at(t + 1000) - p * 2 + at(t - 1000));
    }
    std::cout << "\n";
    first = false;
  }
}
}  // namespace
int main(int argc, char** argv) {
  if (argc < 3 || argc > 6 || (argc == 6 && std::string(argv[5]) != "accept"))
    return 2;
  qint64 start = argc >= 4 ? std::stoll(argv[3]) : 1795449600000;
  std::ios::sync_with_stdio(false);
  std::cin.tie(nullptr);
  std::string id, last;
  int band, count;
  qint64 receipt;
  adsb::Slice slice, shifted;
  Calibration cal;
  Extras extras;
  if (argc >= 5) cal.load(argv[4]);
  while (std::cin >> id) {
    if (argc >= 5 && id == "metadata") {
      int n;
      if (!(std::cin >> n) || n < 0 || n > 50000) return 2;
      extras.clear();
      while (n--) {
        qint64 t;
        Supplement m;
        if (!(std::cin >> t >> m.rate >> m.bank >> m.tas >> m.heading >>
              m.windSpeed >> m.windFrom >> m.phase >> m.category))
          return 2;
        extras[t] = m;
      }
      continue;
    }
    if (!(std::cin >> band >> receipt >> count)) return 2;
    if (count < 2 || count > 128) return 2;
    if (id != last) {
      last = id;
      slice = {};
      QFile f(QString::fromLocal8Bit(argv[1]) + "/" +
              QString::fromStdString(id) + ".json.gz");
      if (f.open(QIODevice::ReadOnly) && f.size() <= adsb::kCompressedLimit)
        slice = adsb::decodeTrace(f.readAll(), QString::fromStdString(id),
                                  QDate(1970, 1, 1).addDays(start / 86400000),
                                  {}, start - 100000, start + 700000);
      if (argc < 5) {
        shifted = slice;
        for (auto& point : shifted.points) point.timeMs -= 156;
      }
    }
    std::vector<TrajectoryAnchor> block;
    for (int i = 0; i < count; i++) block.push_back(read());
    if (argc >= 5) {
      evaluate(cal, extras, id, band, block, receipt, slice, argc == 6);
      continue;
    }
    score(id, band, block, receipt, slice, shifted, std::stod(argv[2]));
  }
  if (argc >= 5) return std::cin.eof() ? 0 : 1;
  std::cerr << "accepted blocks " << acceptedBlocks
            << " CPU seconds (CV CVv CA CAv residual cubic shifted shiftedCAv)";
  for (auto value : cpu) std::cerr << " " << value;
  std::cerr << "\n";
  return std::cin.eof() ? 0 : 1;
}
