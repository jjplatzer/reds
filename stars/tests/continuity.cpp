// Local archives only. Output is private research data, never a build asset.
#include <QCoreApplication>
#include <QFile>
#include <QLineF>
#include <QPromise>
#include <chrono>
#include <cmath>
#include <iostream>

#include "fusion.h"
#include "net/archive.h"

namespace stars::net {
struct ContinuityExperiment {
  static auto path(const TrajectoryAnchor& a, const TrajectoryAnchor& b,
                   qint64 receipt, const adsb::Slice& s, int cap) {
    return RecoveryPath::checked(a, b, receipt, s, 600000, cap);
  }
};
}  // namespace stars::net
namespace stars {
using Clock = std::chrono::steady_clock;
static double ns(Clock::time_point start) {
  return std::chrono::duration<double, std::nano>(Clock::now() - start).count();
}
struct ContinuityAudit {
  using Snapshots = net::TaisCache::Snapshots;
  static Fusion::Index build(const Snapshots& windows,
                             QMap<qint64, Fusion::Parsed> previous = {}) {
    QPromise<Fusion::Index> p;
    auto f = p.future();
    p.start();
    Fusion::index(p, windows, previous);
    p.finish();
    return f.takeResult();
  }
  static void cursors() {
    std::vector<qint64> times(2048);
    for (int i = 0; i < 2048; ++i) times[i] = 1000 * i;
    for (int n : {50, 100, 200, 256, 512}) {
      std::vector<ObservationCursor> cursors(n);
      for (int step : {1, 8, 1573, -1031}) {
        qint64 sum = 0;
        auto started = Clock::now();
        for (int tick = 0; tick < 2048; ++tick)
          for (int j = 0; j < n; ++j)
            sum += cursors[j].after(times, ((tick * step + j) & 2047) * 1000,
                                    [](qint64 t) { return t; });
        std::cout << "cursor " << n << " " << step << " "
                  << ns(started) / 2048 / n << " " << sum << "\n";
      }
    }
  }
  static void run(const QStringList& args) {
    auto date = QDateTime::fromString(args[3], Qt::ISODate);
    auto start = date.toSecsSinceEpoch();
    int count = args[4].toInt();
    if (!date.isValid() || start % 300 || count < 1 || count > 6)
      throw std::runtime_error("expected 1–6 aligned windows");
    Snapshots windows;
    auto init = Clock::now();
    for (int i = 0; i < count; i++) {
      auto t = start + 300 * i;
      windows[t] = net::loadWindow({args[1], {}}, args[2], t, {}, false);
      if (!windows[t] || windows[t]->parts.isEmpty())
        throw std::runtime_error("missing window");
    }
    auto io = ns(init);
    init = Clock::now();
    auto original = build(windows);
    auto indexTime = ns(init);
    qint64 rows = 0, repeat = 0, same = 0, late = 0, drops = 0, invalid = 0;
    QMap<QString, const Fusion::Measurement*> prior;
    QMap<QString, QSet<QString>> numbers, addresses;
    for (auto& w : std::as_const(original.windows)) {
      for (const auto& m : *w.measurements) {
        ++rows;
        drops += m.drop;
        invalid += !m.usable;
        late += m.receiptNs / 1000000 - m.anchor.timeMs > 30000;
        if (auto last = prior.value(m.number);
            last && m.usable && last->usable && last->address == m.address) {
          repeat += last->anchor.timeMs == m.anchor.timeMs;
          same += last->anchor.timeMs < m.anchor.timeMs &&
                  last->anchor.position == m.anchor.position;
        }
        prior[m.number] = &m;
        numbers[m.address.trimmed().toLower()].insert(m.number);
        addresses[m.number].insert(m.address);
      }
    }
    std::cout << "index " << count << " " << io << " " << indexTime << " "
              << rows << " " << rows * sizeof(Fusion::Measurement) << " "
              << repeat << " " << same << " " << late << " " << drops << " "
              << invalid << "\n";
    std::cout << "sizes " << sizeof(Surveillance) << " "
              << sizeof(Fusion::Trail) << " " << sizeof(FusionTrack) << " "
              << sizeof(Fusion::Run) << "\n";
    for (int mask : {0, 40, 65, 95, 140, 230, 460}) {
      if (mask && count < 4) break;
      // Suppress observations before constructing runs. Retain every barrier.
      auto parsed = original.windows;
      QMap<QString, QList<net::TrajectoryAnchor>> reference;
      if (mask)
        for (auto& w : parsed) {
          auto keep = std::make_shared<Fusion::Measurements>();
          for (auto& m : *w.measurements) {
            auto offset = m.anchor.timeMs - start * 1000;
            if (offset >= 0 && offset % 600000 >= 30000 &&
                offset % 600000 < 30000 + mask * 1000 && m.usable && !m.drop &&
                !m.acquisition &&
                m.receiptNs / 1000000 - m.anchor.timeMs <= 30000)
              reference[m.number].append(m.anchor);
            else
              keep->append(m);
          }
          w.measurements = keep;
        }
      auto index = mask ? build(windows, parsed) : original;
      for (const auto& runs : std::as_const(index.runs))
        for (auto& run : runs) {
          auto first = run.points.last();
          auto next = run.interruption;
          if (!next) continue;
          auto id = net::adsb::normalizeIcao(first->address);
          if (!id || numbers.value(*id).size() != 1 ||
              addresses.value(first->number).size() != 1)
            continue;
          auto a = first->anchor, b = next->anchor;
          auto receipt = next->receiptNs / 1000000;
          auto span = receipt - a.timeMs;
          if (span > 600000) continue;
          QFile file(args[5] + "/" + *id + ".json.gz");
          bool available = file.open(QIODevice::ReadOnly);
          if (mask) {
            if (!available) continue;
            const auto refs = reference.value(first->number);
            if (!std::ranges::any_of(refs, [&](auto& ref) {
                  return ref.timeMs > a.timeMs && ref.timeMs < b.timeMs;
                }))
              continue;
          }
          net::adsb::Slice slice{};
          if (available)
            slice = net::adsb::decodeTrace(file.readAll(), *id, date.date(), {},
                                           a.timeMs - 20000, receipt + 20000);
          auto begin = Clock::now();
          auto control = net::Reconstruction::between(a, b, receipt, slice);
          auto cold = ns(begin);
          auto normal =
              net::ContinuityExperiment::path(a, b, receipt, slice, 128);
          auto extended =
              net::ContinuityExperiment::path(a, b, receipt, slice, 1024);
          auto cost = ns(begin);
          if (control) {
            double sum = 0;
            auto timer = Clock::now();
            for (int i = 0; i < 128; ++i)
              sum += control->at(a.timeMs + i * span / 128).x();
            std::cout << "sample " << cold << " " << ns(timer) / 128 << " "
                      << sum << "\n";
          }
          if (span <= 60000 && bool(control) != bool(normal))
            throw std::runtime_error("control mismatch");
          auto at = [&](qint64 t) {
            return control ? control->at(t) : extended->at(t);
          };
          net::smoothing::Frame frame(a.position, b.position);
          auto length = [](QPointF v) { return std::hypot(v.x(), v.y()); };
          auto jump = length(frame.local(b.position));
          auto clamp = std::max<qint64>(
              0, std::min(receipt, a.timeMs + 30000) -
                     std::max(a.timeMs, first->receiptNs / 1000000));
          auto key = id->toStdString();
          std::cout << "gap " << mask << " " << key << " " << span << " "
                    << b.timeMs - a.timeMs << " " << available << " "
                    << bool(control) << " " << bool(normal) << " "
                    << bool(extended) << " " << clamp << " " << jump << " "
                    << cost << " " << slice.points.size() << "\n";
          if (!extended) continue;
          // Simulate requests issued when the left anchor first arrived.
          // TAIS loads whole archive windows. Only a visible successor can
          // justify decoding a longer portion of the cached daily trace.
          auto epoch = first->receiptNs / 1000000;
          for (int horizon : {180, 300, 600}) {
            auto archiveEnd = ((epoch / 1000 + horizon - 1) / 300 + 1) * 300000;
            bool known = receipt < archiveEnd;
            auto currentEnd = epoch - epoch % 60000 + 180000;
            bool extend = known && receipt >= currentEnd;
            auto extra =
                extend ? std::ranges::count_if(
                             slice.points,
                             [&](auto& o) { return o.timeMs >= currentEnd; })
                       : 0;
            std::cout << "look " << mask << " " << key << " " << horizon << " "
                      << known << " " << extend << " "
                      << extra * sizeof(net::adsb::Observation) << "\n";
          }
          auto pos = [&](qint64 t) { return frame.local(at(t)); };
          if (length(pos(a.timeMs)) > 1e-5 ||
              length(pos(b.timeMs) - frame.local(b.position)) > 1e-5)
            throw std::runtime_error("endpoint mismatch");
          for (auto& ref : reference.value(first->number)) {
            auto t = ref.timeMs;
            if (t < a.timeMs + 1000 || t > b.timeMs - 1000) continue;
            auto v = (pos(t + 100) - pos(t - 100)) * 5;
            auto error = length(pos(t) - frame.local(ref.position));
            auto rough = length(pos(t + 1000) + pos(t - 1000) - pos(t) * 2);
            auto dv = ref.velocity
                          ? length(v - *ref.velocity * net::smoothing::knot)
                          : -1;
            auto heading =
                ref.velocity && length(v) > 1 && length(*ref.velocity) > 1
                    ? std::abs(
                          std::remainder(QLineF({}, v).angle() -
                                             QLineF({}, *ref.velocity).angle(),
                                         360.))
                    : -1;
            std::cout << "point " << mask << " " << key << " " << span << " "
                      << error << " " << dv << " " << rough << " " << heading
                      << "\n";
          }
        }
    }
  }
};
}  // namespace stars
int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  if (argc == 1) {
    stars::ContinuityAudit::cursors();
    return 0;
  }
  if (argc != 6) return 2;
  stars::ContinuityAudit::run(app.arguments());
}
