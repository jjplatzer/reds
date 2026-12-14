#include "net/adsbfusion.h"

#include <QtTest>

#include "calibration.h"
#include "smoothing.h"
using namespace stars::net;
namespace {
constexpr double scale = 60. * 1852;
TrajectoryAnchor a{1000, {179.999, 0}, {}}, b{11000, {-179.996, 0}, {}};
adsb::Slice slice() {
  adsb::Slice s{"test", QDate(1970, 1, 1), 0, 20000, {}};
  for (int i = 0; i <= 4; ++i)
    s.points.push_back({1000 + 2500 * i,
                        {std::remainder(179.999 + .00125 * i, 360.),
                         (5 + (i == 2 ? 25 : 0)) / scale},
                        0,
                        i % 2 ? adsb::Source::Adsr : adsb::Source::Adsb,
                        i == 0,
                        true});
  return s;
}
}  // namespace
class AssistedTest : public QObject {
  Q_OBJECT
 private slots:
  void alignedProduction() {
    auto s = slice();
    auto tail = s.points.back();
    tail.timeMs += 1700;
    tail.position.rx() += .00085;
    s.points.push_back(tail);
    s.points[1].timeMs += 137;
    for (auto& o : s.points) o.motion = {1080, 900, 9, 2};
    auto path = Reconstruction::between(a, b, b.timeMs, s);
    QVERIFY(path && path->smoothed());
    QCOMPARE(path->at(a.timeMs), a.position);
    QCOMPARE(path->at(b.timeMs), b.position);
    auto shifted = s;
    for (auto& o : shifted.points) o.timeMs -= 156;
    auto expected =
        experiment::smooth(a, b, shifted, experiment::Model::CA, true, 1.);
    QVERIFY(expected);
    experiment::Frame frame(a.position, b.position);
    for (int t : {10001, 3501, 6000, 3501})
      QVERIFY(QLineF(frame.local(path->at(t)), expected->at(t)).length() <
              1e-6);
    auto prior = AssistedSegment::between(a, b, s);
    QVERIFY(prior);
    // The final sample is only needed by the shifted bracket.
    for (auto source : {adsb::Source::Mlat, adsb::Source::Tisb}) {
      s.points.back().source = source;
      auto fallback = Reconstruction::between(a, b, b.timeMs, s);
      QVERIFY(fallback && !fallback->smoothed());
      QCOMPARE(fallback->at(6000), *prior->at(6000));
    }
    s.points.back() = tail;
    for (auto& o : s.points) o.motion = {};
    auto missing = Reconstruction::between(a, b, b.timeMs, s);
    QVERIFY(missing && !missing->smoothed());
    s.points[2].timeMs = s.points[1].timeMs;
    QVERIFY(!Reconstruction::between(a, b, b.timeMs, s));
  }
  void productionRecovery() {
    auto data = slice();
    data.points.clear();
    for (int i = 0; i < 33; i++) {
      adsb::Observation o{1000 + i * 2000,
                          {200. * i / scale, 0},
                          0,
                          adsb::Source::Adsb,
                          false,
                          true};
      o.motion = {1944, 900, 9, 2};
      data.points.push_back(o);
    }
    TrajectoryAnchor first{1000, {}, {}};
    for (int dt : {4000, 5000, 9999, 10000, 19999, 20000, 25000, 29999, 30000,
                   45000, 60000}) {
      TrajectoryAnchor last{1000 + dt, {dt * .1 / scale, 0}, {}};
      const auto received = std::min<qint64>(61000, last.timeMs + 30000);
      auto p = Reconstruction::between(first, last, received, data);
      QVERIFY(p);
      QCOMPARE(p->smoothed(), (dt >= 5000 && dt < 20000) || dt >= 30000);
      auto raw = RecoveryPath::between(first, last, received, data);
      QVERIFY(raw);
      QCOMPARE(p->at(received), raw->at(received));
      QVERIFY(!Reconstruction::between(first, last, 61001, data));
    }
    auto stationary = data;
    for (auto& o : stationary.points) o.position = {};
    auto slow =
        Reconstruction::between(first, {31000, {}, {}}, 41000, stationary);
    QVERIFY(slow && !slow->smoothed());
    data.points[5].position.ry() = 1;
    QVERIFY(!Reconstruction::between(first, {31000, {3000 / scale, 0}, {}},
                                     41000, data));
  }
  void calibrationInputs() {
    using namespace experiment;
    auto data = slice();
    auto x = features(a, b, data, {});
    QCOMPARE(x[6], 1.);
    QCOMPARE(x[11], 0.);
    Extras extra{{6000, {0, 0, 0, 0, 0, 0, -1, 3}}};
    x = features(a, b, data, extra);
    QCOMPARE(x[11], -1.);
    QCOMPARE(x[10], 3. / 7);
    QVERIFY(sizeof(Supplement) == 32);
  }
  void normalAcceleration() {
    using namespace experiment;
    const QPointF north(0, 100);
    Supplement m{1, 15, 200, 0, static_cast<float>(200 - 100 / knot), 0, 0, 0};
    auto a = acceleration(m, north, 1);
    QVERIFY(a);
    QVERIFY(std::abs(a->x() - 1.745329) < 1e-5);
    QCOMPARE(a->y(), 0.);
    auto bank = acceleration(m, north, 2);
    QVERIFY(bank && bank->x() > 2.6 && bank->x() < 2.7);
    m.windSpeed = -999;
    QVERIFY(!acceleration(m, north, 2));
    m.windSpeed = 90;
    QVERIFY(!acceleration(m, north, 2));
    m.rate = -1;
    QVERIFY(acceleration(m, north, 1)->x() < 0);
    m.rate = -999;
    QVERIFY(!acceleration(m, north, 1));
  }
  void covarianceGuards() {
    using namespace experiment;
    auto data = slice();
    QVERIFY(!smooth(a, b, data, Model::CA, true, 1, {0}));
    QVERIFY(!smooth(a, b, data, Model::CA, true, 1, {144, 9, 225, 1.1}));
    auto fixed = smooth(a, b, data, Model::CA, true, 1);
    Extras extra;
    auto missing = smooth(a, b, data, Model::CA, true, 1,
                          {144, 9, 225, .5, &extra, 1, -156});
    QVERIFY(fixed && missing);
    QCOMPARE(fixed->at(5701), missing->at(5701));
  }
  void derivativeCorrection() {
    using namespace experiment;
    auto data = slice();
    data.points[2].motion = {1080, 900, -1, 2};
    auto finish = b;
    finish.position.rx() += 10 / scale;
    auto path = smooth(a, finish, data, Model::Cubic, true, 1);
    QVERIFY(path);
    QVERIFY(std::abs(path->knots[2].v.x() - (108 * knot + 1)) < .001);
    auto l = (path->at(6000) - path->at(5999)) * 1000;
    auto r = (path->at(6001) - path->at(6000)) * 1000;
    QVERIFY(std::abs(l.y() - r.y()) < .05);
    data.points[2].motion.speed = 7999;
    auto fallback = smooth(a, finish, data, Model::Cubic, true, 1);
    QVERIFY(fallback);
    QVERIFY(fallback->knots[2].v.x() < 60);
    data.points[1].timeMs = 1001;
    QVERIFY(!smooth(a, finish, data, Model::Cubic, true, 1));
  }
  void smoother() {
    using namespace experiment;
    auto data = slice();
    data.points[1].timeMs += 137;
    for (auto model : {Model::CV, Model::CA, Model::Residual, Model::Cubic}) {
      for (bool velocity : {false, true}) {
        auto path = smooth(a, b, data, model, velocity, 1);
        QVERIFY(path);
        QCOMPARE(path->at(a.timeMs), QPointF());
        QCOMPARE(path->at(b.timeMs),
                 Frame(a.position, b.position).local(b.position));
        if (model == Model::Cubic) {
          QVERIFY(std::abs(path->at(6000).y() - 25) < 1e-6);
          QVERIFY(std::abs(path->at(3637).y()) < 1e-6);
        } else
          QVERIFY(path->at(3500).y() > 0);
        QVERIFY(std::isfinite(path->at(6011).x()));
      }
    }
    data.points[2].breakBefore = true;
    QVERIFY(!smooth(a, b, data, Model::CA, true, 1));
  }
  void extendedRecovery() {
    using namespace experiment;
    adsb::Slice data{"test", QDate(1970, 1, 1), 0, 130000, {}};
    for (int i = 0; i <= 12; ++i) {
      adsb::Observation obs{1000 + 10000 * i,
                            {1000. * i / scale, 0},
                            0,
                            adsb::Source::Adsb,
                            i == 0,
                            true};
      obs.motion.speed = 1944;
      obs.motion.track = 900;
      data.points.push_back(obs);
    }
    TrajectoryAnchor start{1000, {}, {}},
        finish{121000, data.points.back().position, {}};
    QVERIFY(!RecoveryPath::between(start, finish, 121000, data));
    QVERIFY(RecoveryExperiment::check(start, finish, 121000, data));
    QVERIFY(!RecoveryExperiment::check(start, finish, 121001, data));
    for (auto model : {Model::CV, Model::CA, Model::Residual, Model::Cubic}) {
      auto curve = smooth(start, finish, data, model, true, 1);
      QVERIFY(curve);
      QVERIFY(std::abs(curve->at(51000).x() - 5000) < .01);
    }
    data.points[4].ambiguous = true;
    QVERIFY(!RecoveryExperiment::check(start, finish, 121000, data));
  }
  void precision() {
    for (bool hermite : {false, true}) {
      auto first = a, last = b;
      if (hermite) {
        first.velocity = QPointF(108, 10);
        last.velocity = QPointF(108, -10);
      }
      auto segment = AssistedSegment::between(first, last, slice());
      QVERIFY(segment);
      auto base = TrajectorySegment::between(first, last);
      for (double w : {0., .25, .5, 1.}) {
        QCOMPARE(segment->at(1000, w).value(), first.position);
        QCOMPARE(segment->at(11000, w).value(), last.position);
        auto mid = segment->at(6000, w).value();
        QVERIFY(std::abs(mid.y() * scale -
                         (25 * w + base->at(6000)->y() * scale * (1 - w))) <
                1e-6);
        QCOMPARE(segment->at(3210, 0), base->at(3210));
      }
      QVERIFY(!segment->at(999));
      QVERIFY(!segment->at(11001));
    }
  }
  void temporalBoundaries() {
    auto chain = slice();
    chain.points.front().ambiguous = true;
    QVERIFY(!AssistedSegment::between(a, b, chain));
    chain = slice();
    auto left = a, right = b;
    for (auto& p : chain.points) p.timeMs += 40000;
    left.timeMs += 40000;
    right.timeMs += 40000;
    chain.points.front().timeMs -= 20000;
    QVERIFY(!AssistedSegment::between(left, right, chain));
    chain = slice();
    for (auto& p : chain.points) p.timeMs += 86400000 - 5000;
    left.timeMs = a.timeMs + 86400000 - 5000;
    right.timeMs = b.timeMs + 86400000 - 5000;
    QVERIFY(!AssistedSegment::between(left, right, chain));
    chain = slice();
    chain.date = chain.date.addDays(1);
    QVERIFY(!AssistedSegment::between(a, b, chain));
    right = b;
    right.timeMs = a.timeMs + 20001;
    QVERIFY(!AssistedSegment::between(a, right, slice()));
  }
  void recoveryBoundaries() {
    auto chain = slice();
    const auto mid = TrajectoryAnchor{6000, chain.points[2].position, {}};
    QVERIFY(RecoveryPath::between(a, mid, 11000, chain));
    QVERIFY(!RecoveryPath::between(a, mid, 11001, chain));
    auto mismatch = mid;
    mismatch.position.ry() += .002;
    QVERIFY(!RecoveryPath::between(a, mismatch, 11000, chain));
    chain.points[3].source = adsb::Source::Mlat;
    QVERIFY(!RecoveryPath::between(a, mid, 11000, chain));
    chain.points[3].source = adsb::Source::Adsb;
    chain.points[3].breakBefore = true;
    QVERIFY(!RecoveryPath::between(a, mid, 11000, chain));
  }
  void reject() {
    auto check = [](auto mutate) {
      auto s = slice();
      mutate(s.points);
      QVERIFY(!AssistedSegment::between(a, b, s));
    };
    check([](auto& p) { p.erase(p.begin()); });
    check([](auto& p) { p.pop_back(); });
    check([](auto& p) { p.erase(p.begin() + 1, p.end() - 1); });
    check([](auto& p) { p[1].breakBefore = true; });
    check([](auto& p) { p[2].timeMs = p[1].timeMs; });
    check([](auto& p) { p[3].source = adsb::Source::Mlat; });
    check([](auto& p) { p[1].flags = 1; });
    check([](auto& p) { p[1].flags = 2; });
    check([](auto& p) { p[1].hasPosition = false; });
    check([](auto& p) { p[2].position.setY(.001); });
    check([](auto& p) { p[0].position.setY(.002); });
    check([](auto& p) { p[4].position.setY(.002); });
    check([](auto& p) { p[1].position.setX(179.9989); });
    check([](auto& p) { p[1].position.setY(NAN); });
    auto stationary = b;
    stationary.position = a.position;
    QVERIFY(!AssistedSegment::between(a, stationary, slice()));
  }
};
QTEST_APPLESS_MAIN(AssistedTest)
#include "adsbfusion.moc"
