#include <QtTest>

#include "restrictions.h"

using namespace stars;
namespace {
constexpr qint64 start = 1704067200000;
QByteArray sample() {
  return QJsonDocument::fromJson(R"({
  "stale": false,
  "parts": [
    [
      "active",
      "inactive",
      "unknown"
    ]
  ],
  "snapshot": {
    "version": 1,
    "lastSuccess": "2024-01-01T00:00:00Z",
    "featureCount": 1,
    "pollSeconds": 300,
    "geojson": {
      "type": "FeatureCollection",
      "features": [
        {
          "properties": {
            "NOTAM_KEY": "4/1234-1-FDC-F",
            "ARTCC": "ZMA",
            "TFR_CATEGORY": "SPACE OPERATIONS",
            "TFR_CITY_CODE": "MIA",
            "TFR_PART_SCHEDULES": [
              {
                "known": true,
                "intervals": [
                  {
                    "start": "2024-01-01T00:00:00Z",
                    "end": "2024-01-01T00:00:05Z"
                  }
                ]
              },
              {
                "known": true,
                "intervals": [
                  {
                    "start": "2024-01-01T00:00:05Z",
                    "end": "2024-01-01T00:01:00Z"
                  }
                ]
              },
              {
                "known": false
              }
            ]
          },
          "geometry": {
            "type": "MultiPolygon",
            "coordinates": [
              [
                [
                  [
                    179,
                    0
                  ],
                  [
                    -179,
                    0
                  ],
                  [
                    -179,
                    2
                  ],
                  [
                    179,
                    2
                  ],
                  [
                    179,
                    0
                  ]
                ],
                [
                  [
                    179.2,
                    0.2
                  ],
                  [
                    179.5,
                    0.2
                  ],
                  [
                    179.5,
                    0.5
                  ],
                  [
                    179.2,
                    0.2
                  ]
                ]
              ],
              [
                [
                  [
                    0,
                    0
                  ],
                  [
                    1,
                    0
                  ],
                  [
                    0,
                    1
                  ],
                  [
                    0,
                    0
                  ]
                ]
              ],
              [
                [
                  [
                    2,
                    2
                  ],
                  [
                    3,
                    2
                  ],
                  [
                    2,
                    3
                  ],
                  [
                    2,
                    2
                  ]
                ]
              ]
            ]
          }
        }
      ]
    }
  }
})")
      .toJson(QJsonDocument::Compact);
}
}  // namespace
class TfrTests : public QObject {
  Q_OBJECT
 private slots:
  void playbackUrl() {
    const auto ms = QDateTime::fromString("2026-12-12T15:18:00Z", Qt::ISODate)
                        .toMSecsSinceEpoch();
    QCOMPARE(tfrPlaybackUrl(ms).toEncoded(),
             QByteArray("https://reds-stdds-live.jjplatzer.com/tfr/v1/"
                        "playback?at=2026-12-12T15:18:00Z"));
    QCOMPARE(tfrPlaybackUrl(ms + 17).query(), "at=2026-12-12T15:18:00.017Z");
  }
  void asynchronousSeek() {
    QPromise<TfrResult> old, current;
    old.start();
    current.start();
    int requests = 0;
    auto request = [&](qint64 ms) {
      ++requests;
      return ms == start ? old.future() : current.future();
    };
    TfrPlayback view;
    view.update(start, request);
    view.seek();
    view.update(start + 1000, request);
    old.addResult(decodeTfr(sample(), 200, start));
    old.finish();
    view.update(start + 1000, request);
    QVERIFY(view.areas().empty());
    current.addResult(decodeTfr(sample(), 200, start + 1000));
    current.finish();
    view.update(start + 1000, request);
    QVERIFY(!view.areas().empty());
    auto first = view.areas().value(101).polygons.first();
    view.update(start + 1000, request);
    QCOMPARE(requests, 2);
    view.update(start + 10000, request);
    QVERIFY(first != view.areas().value(101).polygons.first());
    QCOMPARE(requests, 2);
    view.update(start, request);
    QVERIFY(view.areas().empty());
    QCOMPARE(requests, 3);
  }
  void altitudeLabels() {
    auto data = sample();
    data.replace(
        R"("lastSuccess":"2024-01-01T00:00:00Z")",
        R"("lastSuccess":"2023-12-31T23:59:59Z","details":{"4/1234":{"areas":[
    {"altitudes":{"lower":"0","lowerUnit":"FT","lowerReference":"HEI","upper":"15000","upperUnit":"FT"},
     "schedule":{"known":true,"intervals":[{"start":"2024-01-01T00:00:00Z","end":"2024-01-01T00:00:02Z"}]}},
    {"altitudes":{"lower":"2000","lowerUnit":"FT","lowerReference":"ALT","upper":"180","upperUnit":"FL"},
     "schedule":{"known":true,"intervals":[{"start":"2024-01-01T00:00:02Z","end":"2024-01-01T00:00:05Z"}]}}
    ]}})");
    data.replace(R"("TFR_PART_SCHEDULES":[{)",
                 R"("TFR_PART_SCHEDULES":[{"areaIndices":[0,1],)");
    TfrPlayback playback;
    playback.apply(decodeTfr(data, 200, start), start);
    QCOMPARE(playback.areas().value(101).text.value(1), "4/1234 SFC TO 150");
    playback.update(start + 2000);
    QCOMPARE(playback.areas().value(101).text.value(1), "4/1234 020 TO 180");
    playback.update(start + 5000);
    QCOMPARE(playback.areas().value(101).text.value(1), "4/1234");
  }
  void temporal() {
    auto first = decodeTfr(sample(), 200, start);
    QCOMPARE(first.status, TfrResult::Ready);
    auto later = decodeTfr(
        sample().replace("\"active\",\"inactive\"", "\"inactive\",\"active\""),
        200, start + 5000);
    QCOMPARE(later.snapshot, first.snapshot);
    auto& parts = first.snapshot->notices.cbegin()->polygons;
    QCOMPARE(parts[2].state(start), TfrState::Unknown);
    QCOMPARE(parts[0].outline->points().size(), 7u);
    QCOMPARE(parts[0].fill->indices().size(), 21u);
    TfrPlayback playback;
    playback.apply(first, start);
    QCOMPARE(playback.areas().size(), 1);
    auto area = playback.areas().value(101);
    QCOMPARE(area.text.join(" "), "SPACE OPS MIA 4/1234");
    QCOMPARE(area.polygons.size(), 1);
    QCOMPARE(area.polygons.first(), &parts[0]);
    QVERIFY(std::abs(area.label.x()) > 179);
    playback.evaluate(start + 5000);
    QCOMPARE(playback.areas().value(101).polygons.first(), &parts[1]);
    playback.evaluate(start + 60000);
    QVERIFY(playback.areas().empty());
    playback.evaluate(start + 4999);
    QCOMPARE(playback.areas().value(101).polygons.first(), &parts[0]);
    playback.seek();
    QVERIFY(playback.areas().empty());
    playback.apply(first, start - 1);
    QVERIFY(playback.areas().empty());
  }
  void coverage() {
    auto empty = decodeTfr(
        R"({"stale":false,"parts":[],"snapshot":{"version":1,"lastSuccess":"2024-01-01T00:00:00.000000001Z","featureCount":0,"pollSeconds":300,"geojson":{"type":"FeatureCollection","features":[]}}})",
        200, start + 1);
    QCOMPARE(empty.status, TfrResult::Ready);
    QVERIFY(empty.snapshot->notices.empty());
    QCOMPARE(empty.snapshot->observed, start + 1);

    QCOMPARE(decodeTfr({}, 404, start).status, TfrResult::Missing);
    QCOMPARE(decodeTfr({}, 503, start).status, TfrResult::Failed);
    QCOMPARE(decodeTfr(sample(), 200, start - 1).status, TfrResult::Failed);
    QCOMPARE(decodeTfr(sample(), 200, start + 900001).status, TfrResult::Stale);
    QCOMPARE(decodeTfr(sample().replace("\"stale\":false", "\"stale\":true"),
                       200, start)
                 .status,
             TfrResult::Stale);
    QCOMPARE(
        decodeTfr(sample().replace("\"unknown\"", "\"invalid\""), 200, start)
            .status,
        TfrResult::Failed);
  }
  void visibility() {
    auto first = decodeTfr(sample(), 200, start);
    Restrictions left, right;
    left.tfr.apply(first, start);
    right.tfr.apply(first, start);
    Preferences a, b;
    bool complete = false;
    QVERIFY(left.enter("101", {}, a, complete).isEmpty());
    QVERIFY(complete);
    auto serial = left.tfr.areas().value(101).serial;
    QVERIFY(!a.restrictionDisplay.value(serial).hidden);
    QVERIFY(!b.restrictionDisplay.contains(serial));
    QCOMPARE(left.enter("101DEL", {}, a, complete), "ILL GEO ID");
    auto next = std::make_shared<TfrSnapshot>(*first.snapshot);
    auto notice = next->notices.cbegin().value();
    next->notices.insert("1/0001", notice);
    left.tfr.apply({TfrResult::Ready, next}, start);
    QCOMPARE(left.tfr.areas().value(101).serial, serial);
    auto replacement = std::make_shared<TfrSnapshot>(*next);
    replacement->notices.remove("4/1234-1-FDC-F");
    replacement->notices.insert("5/1111", notice);
    left.tfr.apply({TfrResult::Ready, replacement}, start);
    QCOMPARE(left.tfr.areas().value(102).serial, "TFR/1/0001");
    QCOMPARE(left.tfr.areas().value(101).serial, "TFR/5/1111");
    QVERIFY(!a.restrictionDisplay.contains(left.tfr.areas().value(101).serial));
    QCOMPARE(right.tfr.areas().value(101).serial, serial);
  }
};
QTEST_GUILESS_MAIN(TfrTests)
#include "tfr.moc"
