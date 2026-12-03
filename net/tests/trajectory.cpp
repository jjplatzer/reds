#include "net/trajectory.h"

#include <QtTest>
#include <limits>

using namespace stars::net;
class TrajectoryTest : public QObject {
  Q_OBJECT
 private slots:
  void interpolation() {
    TrajectoryAnchor a{1000, {179.999, 0}, QPointF(72, 36)};
    TrajectoryAnchor b{11000, {-179.99766666666667, 0}, QPointF(72, -36)};
    auto curve = TrajectorySegment::between(a, b);
    QVERIFY(curve);
    QCOMPARE(curve->method(), TrajectoryMethod::Hermite);
    QCOMPARE(*curve->at(1000), a.position);
    QCOMPARE(*curve->at(11000), b.position);
    QVERIFY(!curve->at(999) && !curve->at(11001));
    auto midpoint = *curve->at(6000);
    QVERIFY(std::abs(midpoint.x() + 179.99933333333333) < 1e-10);
    QVERIFY(std::abs(midpoint.y() * 60 * 1852 - 46.3) < 1e-8);
  }
  void measuredMotion() {
    constexpr double metresPerDegree = 60 * 1852;
    constexpr double knotsPerMetrePerSecond = 3600. / 1852;
    TrajectoryAnchor a{0, {0, 0}, QPointF(0, 0)};
    TrajectoryAnchor b{10000,
                       {500 / metresPerDegree, 0},
                       QPointF(100 * knotsPerMetrePerSecond, 0)};
    auto accelerated = TrajectorySegment::between(a, b);
    QVERIFY(accelerated);
    QVERIFY(std::abs(accelerated->at(5000)->x() * metresPerDegree - 125) <
            1e-9);
    a.velocity = b.velocity = QPointF(50 * knotsPerMetrePerSecond, 0);
    auto uniform = TrajectorySegment::between(a, b);
    QVERIFY(uniform);
    for (int t = 0; t <= 10000; t += 500)
      QVERIFY(std::abs(uniform->at(t)->x() * metresPerDegree - .05 * t) < 1e-9);
  }
  void guards() {
    TrajectoryAnchor a{1000, {0, 0}, {}}, b{2000, {.0001, 0}, {}};
    auto method = [&] {
      return TrajectorySegment::between(a, b).value().method();
    };
    QCOMPARE(method(), TrajectoryMethod::Linear);
    a.velocity = QPointF(99, 600);
    b.velocity = QPointF(99, -600);
    QCOMPARE(method(), TrajectoryMethod::Linear);
    b.velocity = QPointF(900, 0);
    QCOMPARE(method(), TrajectoryMethod::Linear);
    b.velocity = QPointF(std::numeric_limits<double>::quiet_NaN(), 0);
    QCOMPARE(method(), TrajectoryMethod::Linear);
    b.position = a.position;
    a.velocity = QPointF(5, 0);
    b.velocity = QPointF(-5, 0);
    QCOMPARE(*TrajectorySegment::between(a, b)->at(1500), a.position);
    QCOMPARE(method(), TrajectoryMethod::Linear);
    b.position = {1, 0};
    QVERIFY(!TrajectorySegment::between(a, b));
    b.position = a.position;
    b.timeMs = 21001;
    QVERIFY(!TrajectorySegment::between(a, b));
    b.timeMs = a.timeMs;
    QVERIFY(!TrajectorySegment::between(a, b));
    b.timeMs = 2000;
    b.position.setY(std::numeric_limits<double>::infinity());
    QVERIFY(!TrajectorySegment::between(a, b));
  }
};
QTEST_APPLESS_MAIN(TrajectoryTest)
#include "trajectory.moc"
