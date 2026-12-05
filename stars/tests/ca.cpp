#include "ca.h"

#include <QtTest>
using namespace stars;
class ConflictTest : public QObject {
  Q_OBJECT
 private slots:
  void reportedVerticalRate() {
    const auto reports = net::parseTrackReports(
        "<TATrackAndFlightPlan><src>I90</src>"
        "<record><track><trackNum>1</trackNum><vVert>0</vVert></track></record>"
        "<record><track><trackNum>2</trackNum></track></record>"
        "<record><track><trackNum>3</trackNum><vVert>-600</vVert></track></"
        "record>"
        "</TATrackAndFlightPlan>",
        "I90");
    QCOMPARE(reports.size(), 3);
    QCOMPARE(reports[0].verticalRate, std::optional<double>{0});
    QVERIFY(!reports[1].verticalRate);
    QCOMPARE(reports[2].verticalRate, std::optional<double>{-600});
  }
  void encounters() {
    net::TrackReport a, b;
    a.number = "1";
    b.number = "2";
    a.mrtMs = b.mrtMs = 100000;
    a.plan.emplace();
    b.plan.emplace();
    a.location = QPointF(0, 0);
    b.location = QPointF(2. / 60, 0);
    a.velocity = QPointF(360, 0);
    b.velocity = QPointF(0, 0);
    a.altitude = b.altitude = 5000;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::CA);
    QCOMPARE(ConflictDetector{5}.trackConflict(a, b, 100000), Conflict::None);
    b.altitude = 5500;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::None);
    a.verticalRate = 1200;
    b.verticalRate = 0;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::CA);
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 131000), Conflict::None);
    b.plan.reset();
    b.beacon = "1200";
    b.location = QPointF(.9 / 60, 0);
    b.altitude = 5495;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::MCI);
    b.beacon = "9280";
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::None);
  }
  void resolvingAndContinuing() {
    net::TrackReport a, b;
    a.number = "1";
    b.number = "2";
    a.mrtMs = b.mrtMs = 100000;
    a.plan.emplace();
    b.plan.emplace();
    a.location = QPointF(0, 30);
    b.location = QPointF(0, 30 + .9 / 60);
    a.velocity = QPointF(0, 0);
    b.velocity = QPointF(0, 120);
    a.altitude = b.altitude = 5000;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::None);
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000, true),
             Conflict::CA);
    b.velocity.reset();
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::CA);
    b.altitude = 5400;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::None);
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000, true),
             Conflict::CA);
    b.altitude = 5401;
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000, true),
             Conflict::None);
  }
  void disjointIntervals() {
    net::TrackReport a, b;
    a.number = "1";
    b.number = "2";
    a.mrtMs = b.mrtMs = 100000;
    a.plan.emplace();
    b.plan.emplace();
    a.location = QPointF(0, 30);
    b.location = QPointF(0, 30 + 2. / 60);
    a.velocity = QPointF(0, 360);
    b.velocity = QPointF();
    a.altitude = b.altitude = 5000;
    a.verticalRate = 0;
    b.verticalRate = 2400;
    // Vertical separation exceeds 300 ft before lateral entry at 10 s.
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::None);
    b.verticalRate.reset();
    QCOMPARE(ConflictDetector{}.trackConflict(a, b, 100000), Conflict::CA);
  }
};
QTEST_APPLESS_MAIN(ConflictTest)
#include "ca.moc"
