#ifdef __APPLE__
#include <mach/mach.h>
#include <malloc/malloc.h>
#endif
#include <zlib.h>
#include <zstd.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QTemporaryDir>
#include <QTimer>
#include <QtConcurrentRun>
#include <QtTest>
#include <ctime>
#include <numeric>

#include "adsbfixture.h"
#include "net/adsb.h"
#include "net/reconstruction.h"
using namespace stars::net::adsb;
namespace {
using namespace stars::net::adsb::test;
QJsonObject trace(QString icao = "abc001") {
  return {{"icao", icao},
          {"timestamp", midnight() / 1000. + .125},
          {"trace",
           QJsonArray{QJsonArray{0, 0, 0},
                      QJsonArray{.375, 40, -73, 0, 0, 0, 2, 0, 0, "adsr_icao"},
                      QJsonArray{1, 40, -73, 0, 0, 0, 1, 0, 0, "mlat"},
                      QJsonArray{2, 40, -73}}}};
}
struct Answer {
  int status = 200;
  QByteArray bytes;
  QMap<QByteArray, QByteArray> headers;
  QUrl redirect;
  int delay{};
  bool hang = false;
};
// Implements metadata delivery and streaming through QNetworkReply's actual
// signal interface. Tests count how many bytes the client consumes before
// abort.
class MockReply final : public QNetworkReply {
 public:
  MockReply(QNetworkRequest req, Answer answer, QObject* parent,
            qint64& readCount, int& aborted)
      : QNetworkReply(parent),
        answer_(std::move(answer)),
        read_(readCount),
        aborted_(aborted) {
    setRequest(req);
    setUrl(req.url());
    open(QIODevice::ReadOnly | QIODevice::Unbuffered);
    QTimer::singleShot(answer_.delay, this, [this] {
      if (isFinished()) return;
      setAttribute(QNetworkRequest::HttpStatusCodeAttribute, answer_.status);
      if (!answer_.redirect.isEmpty())
        setAttribute(QNetworkRequest::RedirectionTargetAttribute,
                     answer_.redirect);
      for (auto i = answer_.headers.cbegin(); i != answer_.headers.cend(); ++i)
        setRawHeader(i.key(), i.value());
      emit metaDataChanged();
      if (isFinished() || answer_.hang) return;
      emit readyRead();
      if (!isFinished()) {
        setFinished(true);
        emit finished();
      }
    });
  }
  void abort() override {
    if (!isFinished()) {
      ++aborted_;
      setFinished(true);
      emit finished();
    }
  }
  qint64 bytesAvailable() const override { return answer_.bytes.size() - pos_; }

 protected:
  qint64 readData(char* out, qint64 max) override {
    auto n = std::min(max, bytesAvailable());
    if (n == 0) return -1;
    memcpy(out, answer_.bytes.constData() + pos_, n);
    pos_ += n;
    read_ += n;
    return n;
  }

 private:
  Answer answer_;
  qint64 pos_{}, &read_;
  int& aborted_;
};
class Transport final : public QNetworkAccessManager {
 public:
  std::function<Answer(QNetworkRequest)> serve;
  QList<QNetworkRequest> calls;
  qint64 read{};
  int aborted{};

 protected:
  QNetworkReply* createRequest(Operation, const QNetworkRequest& req,
                               QIODevice*) override {
    calls.append(req);
    return new MockReply(req, serve(req), this, read, aborted);
  }
};
struct Archive {
  QByteArray tar, compressed;
  QJsonArray entries;
  Index idx;
  Archive(int count = 1, bool split = false) {
    for (int i = 1; i <= count; ++i) {
      auto icao = QString("abc%1").arg(i, 3, 16, QChar('0'));
      auto gz = encoded(trace(icao), true);
      entries.append(entry(icao, tar.size(), gz.size()));
      tar += gz;
    }
    auto sizes =
        split ? QList<qint64>{13, tar.size() - 13} : QList<qint64>{tar.size()};
    compressed = encoded(indexObject(sizes, entries));
    idx = decodeIndex(compressed, today());
  }
  Answer serve(const QNetworkRequest& req, int delay = 0) const {
    if (req.url() == indexUrl(today())) return {200, compressed};
    for (const auto& p : idx.parts)
      if (p.url == req.url()) {
        const auto fields = req.rawHeader("Range").mid(6).split('-');
        Span s{p, fields.at(0).toLongLong(), fields.at(1).toLongLong()};
        return {206,
                tar.mid(p.start + s.first, s.last - s.first + 1),
                {{"Content-Range", s.contentRange()}},
                {},
                delay};
      }
    return {404};
  }
};
}  // namespace
class AdsbTest : public QObject {
  Q_OBJECT
 private slots:
  void boundaries() {
    auto doc = trace();
    doc["t"] = "B738";
    QJsonArray rows;
    for (int second : {0, 2, 2, 3, 5, 7, 7, 8, 11, 15}) {
      QJsonArray row{second,
                     40,
                     -73,
                     5000,
                     180,
                     120,
                     second == 8 ? 2 : 0,
                     0,
                     second == 0 ? QJsonValue(QJsonObject{{"flight", "TEST"}})
                                 : QJsonValue(),
                     second == 11 ? "mlat" : "adsb_icao"};
      if (second == 5) row[1] = QJsonValue();
      rows.append(row);
    }
    doc["trace"] = rows;
    auto bytes = encoded(doc, true);
    auto t = midnight() + 125;
    auto owner = std::make_shared<Slice>(
        decodeTrace(bytes, "abc001", today(), "k", t - 125, t + 20000));
    for (auto begin : {0, 1, 2000, 2001, 3000, 5001, 7000, 7001, 16000}) {
      for (auto end : {2000, 3000, 5000, 7000, 7001, 15000, 17000}) {
        if (end <= begin) continue;
        auto expected =
            decodeTrace(bytes, "abc001", today(), "k", t + begin, t + end);
        Window view(owner, t + begin, t + end);
        QCOMPARE(view.aircraftType, expected.aircraftType);
        QVERIFY(std::ranges::equal(view.points, expected.points));
      }
    }
  }
  void overlapping() {
    QTemporaryDir tmp;
    Archive archive;
    Transport transport;
    transport.serve = [&](auto req) { return archive.serve(req, 20); };
    Options opts;
    opts.disk.root = tmp.path();
    Service s(opts, &transport);
    auto left = s.subscribe(), right = s.subscribe(), cancel = s.subscribe();
    auto t = midnight();
    QVERIFY(s.request(left, u"abc001", t, t + 120000));
    QVERIFY(s.request(right, u"abc001", t + 60000, t + 180000));
    QVERIFY(s.request(cancel, u"abc001", t, t + 240000));
    s.release(cancel);
    QTRY_VERIFY(s.available(left, today()) && s.available(right, today()));
    auto a = s.available(left, today()), b = s.available(right, today());
    QCOMPARE(a->endMs, t + 120000);
    QCOMPARE(b->beginMs, t + 60000);
    QCOMPARE(&a->points.back(), &b->points.front());
    QCOMPARE(s.statistics().diskHits, 0);
    QCOMPARE(s.statistics().traceBytes, archive.tar.size());
    const auto cost = s.statistics().retainedBytes;
    s.release(left);
    QVERIFY(s.request(right, u"abc001", t, t + 180000));
    QVERIFY(s.available(right, today()));
    QCOMPARE(s.statistics().retainedBytes, cost);
    QCOMPARE(s.status(cancel, today()), Availability::Cancelled);
    QVERIFY(!a->points.empty());
  }
  void cachePressure() {
    const auto day = today();
    const auto t = midnight(day);
    auto doc = trace();
    doc["timestamp"] = t / 1000.;
    QJsonArray rows;
    for (int i = 0; i < 1600; ++i)
      rows.append(QJsonArray{i, 40., -73. + i * .001, 5000, 166, 90, 0, 0, 0,
                             "adsb_icao"});
    doc["trace"] = rows;
    const auto gz = encoded(doc, true);
    auto raw =
        encoded(indexObject({gz.size()}, {entry("abc001", 0, gz.size())}, day));
    auto idx = decodeIndex(raw, day);
    auto key = idx.traceKey(idx.entries.front());
    QTemporaryDir tmp;
    Options opts;
    opts.offline = true;
    opts.disk.root = tmp.path();
    QVERIFY(opts.disk.store(indexKey(day), day, raw));
    QVERIFY(opts.disk.store(key, day, gz));

    // One shared three-minute buffer plus exactly two compact four-minute
    // windows including predecessor and successor. No speculative slack.
    auto charge = [&](qint64 count) {
      return qint64(sizeof(Slice)) + key.size() * 2 + 128 +
             count * qint64(sizeof(Observation));
    };
    const auto shared =
        charge(decodeTrace(gz, "abc001", day, key, t + 60000, t + 240000)
                   .points.capacity());
    const auto compact = charge(242);
    opts.memoryBytes = shared + 2 * compact;
    Service s(opts);
    auto a = s.subscribe(), b = s.subscribe();
    auto request = [&](Consumer id, int minute, int length = 4) {
      return s.request(id, u"abc001", t + minute * 60000,
                       t + (minute + length) * 60000);
    };
    auto check = [&](const Window& w) {
      QVERIFY(s.statistics().retainedBytes <= opts.memoryBytes);
      auto ref = decodeTrace(gz, "abc001", day, key, w.beginMs, w.endMs);
      QVERIFY(std::ranges::equal(w.points, ref.points));
      const auto& p = ref.points[5];
      const auto& q = ref.points[35];
      stars::net::TrajectoryAnchor first{p.timeMs, p.position, {}},
          last{q.timeMs, q.position, {}};
      auto expected =
          stars::net::Reconstruction::between(first, last, q.timeMs, ref);
      auto actual =
          stars::net::Reconstruction::between(first, last, q.timeMs, w);
      QVERIFY(expected && actual);
      QCOMPARE(actual->smoothed(), expected->smoothed());
      for (auto ms = p.timeMs; ms <= q.timeMs; ms += 500) {
        auto x = actual->at(ms), y = expected->at(ms);
        QVERIFY(x.x() == y.x() && x.y() == y.y());
      }
    };
    QVERIFY(request(a, 1, 2));
    QVERIFY(request(b, 2, 2));
    QTRY_VERIFY(s.available(a, day) && s.available(b, day));
    auto pin = s.available(a, day);
    QCOMPARE(pin->points.data() + 60, s.available(b, day)->points.data());
    QCOMPARE(s.statistics().retainedBytes, shared);
    s.release(b);
    for (int minute : {10, 11}) {
      QVERIFY(request(a, minute));
      QTRY_VERIFY(s.available(a, day));
      check(*s.available(a, day));
      QCOMPARE(s.statistics().retainedBytes, shared + (minute - 9) * compact);
      QCOMPARE(s.statistics().evictions, 0);
    }
    // Reverse seek hits the previous minute even after compact admission.
    QVERIFY(request(a, 10));
    auto ten = s.available(a, day);
    QVERIFY(ten);
    QCOMPARE(s.statistics().diskHits, 4);  // index plus three owners
    QVERIFY(request(a, 12));
    QTRY_VERIFY(s.available(a, day));
    auto twelve = s.available(a, day);
    check(*twelve);
    check(*pin);
    QCOMPARE(s.statistics().evictions, 1);
    QCOMPARE(s.statistics().retainedBytes, opts.memoryBytes);

    // The three-minute decode has the same capacity as the original shared
    // owner. Evicting minute 12 alone cannot pay for it. Preserve that hit
    // until the oldest pin drops and the pending seek retries automatically.
    twelve.reset();
    QVERIFY(request(a, 20, 3));
    QTRY_COMPARE(s.status(a, day), Availability::TemporaryFailure);
    QCOMPARE(s.statistics().retainedBytes, opts.memoryBytes);
    QCOMPARE(s.statistics().evictions, 1);
    check(*pin);
    pin.reset();
    QTRY_VERIFY_WITH_TIMEOUT(s.available(a, day), 8000);
    check(*s.available(a, day));
    QCOMPARE(s.statistics().retainedBytes, opts.memoryBytes);
    QCOMPARE(s.statistics().evictions, 2);
    QCOMPARE(s.statistics().failures, 1);
    QCOMPARE(s.statistics().diskHits, 7);
    for (int minute : {12, 10, 12, 20}) {
      QVERIFY(request(a, minute, minute == 20 ? 3 : 4));
      auto hit = s.available(a, day);
      QVERIFY(hit);
      check(*hit);
    }
    QCOMPARE(s.statistics().diskHits, 7);
  }
  void compactFallback() {
    auto doc = trace();
    QJsonArray rows;
    for (int i = 0; i < 320; ++i) rows.append(QJsonArray{i, 40, -73});
    doc["trace"] = rows;
    const auto gz = encoded(doc, true);
    const auto day = today();
    const auto t = midnight(day);
    auto raw =
        encoded(indexObject({gz.size()}, {entry("abc001", 0, gz.size())}, day));
    auto idx = decodeIndex(raw, day);
    auto key = idx.traceKey(idx.entries.front());
    QTemporaryDir tmp;
    Options opts;
    opts.offline = true;
    opts.disk.root = tmp.path();
    QVERIFY(opts.disk.store(indexKey(day), day, raw));
    QVERIFY(opts.disk.store(key, day, gz));
    const auto direct = decodeTrace(gz, "abc001", day, key, t, t + 240000);
    // Enough for the requested interval, too small for the extra minute.
    opts.memoryBytes = sizeof(Slice) + key.size() * 2 + 192 +
                       sizeof(Observation) * direct.points.capacity();
    Service service(opts);
    auto id = service.subscribe();
    QVERIFY(service.request(id, u"abc001", t, t + 240000));
    QTRY_VERIFY(service.available(id, day));
    auto held = service.available(id, day);
    QVERIFY(std::ranges::equal(held->points, direct.points));
    QVERIFY(service.statistics().retainedBytes <= opts.memoryBytes);
    service.release(id);
    QCOMPARE(held->points.size(), direct.points.size());
  }
  void decodeReplay() {
    auto root = qEnvironmentVariable("STARS_LOAD_TRACES");
    if (root.isEmpty()) QSKIP("Optional offline December 13 N90 replay");
    QDir dir(root);
    const QDate day(2026, 12, 13);
    const auto start = midnight(day) + (20 * 60 + 9) * 60000;
    auto files =
        dir.entryList({"*.json.gz"}, QDir::Files, QDir::Name).mid(0, 75);
    QCOMPARE(files.size(), 75);
    QJsonArray rows;
    qint64 size = 0;
    for (const auto& file : files) {
      auto n = QFileInfo(dir.filePath(file)).size();
      rows.append(entry(file.left(6), size, n));
      size += n;
    }
    auto packed = encoded(indexObject({size}, rows, day));
    auto idx = decodeIndex(packed, day);
    QTemporaryDir tmp;
    Options opts;
    opts.offline = true;
    opts.coalesce = !qEnvironmentVariableIsSet("STARS_SINGLE_DECODE");
    opts.disk.root = tmp.path();
    opts.disk.days = 100000;
    opts.disk.local = std::make_shared<QMutex>();
    QVERIFY(opts.disk.store(indexKey(day), day, packed));
    for (int i = 0; i < 75; ++i) {
      auto path = tmp.filePath(idx.traceKey(idx.entries[i]));
      QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
      QVERIFY(QFile::copy(dir.filePath(files[i]), path));
    }
    Service service(opts);
    QObject panes[2];
    QList<Consumer> ids;
    for (int i = 0; i < 125; ++i) ids.append(service.subscribe(&panes[i / 75]));
    // First 50 aircraft have simultaneous offset requests. The last 25
    // enter the same overlap only on the next minute tick.
    int accepted = 0, compared = 0;
    std::array<std::shared_ptr<const Window>, 125> displayed;
    for (int step : {0, 1, 2, -1, 0}) {
      displayed.fill(nullptr);
      QElapsedTimer timer;
      timer.start();
      const auto cpu = std::clock();
      QList<int> pending;
      QList<qint64> waits;
      for (int i = 0; i < 125; ++i) {
        auto t = start + (step + int(i >= 75)) * 60000;
        QVERIFY(service.request(ids[i], files[i % 75].left(6), t, t + 240000));
        pending.append(i);
      }
      while (!pending.empty() && timer.elapsed() < 30000) {
        QCoreApplication::processEvents();
        pending.removeIf([&](int i) {
          displayed[i] = service.available(ids[i], day);
          if (!displayed[i]) return false;
          waits.append(timer.elapsed());
          return true;
        });
        if (!pending.empty()) QThread::msleep(1);
      }
      QVERIFY(pending.empty());
      auto stats = service.statistics();
      qInfo() << "step cpu-ms mean/p95/p99-ms decodes parse-ms charged bytes "
                 "point-capacity-bytes"
              << step << 1000. * (std::clock() - cpu) / CLOCKS_PER_SEC
              << std::accumulate(waits.begin(), waits.end(), 0.) / 125
              << waits[118] << waits[123] << stats.diskHits - 1
              << stats.parseNs / 1000000 << stats.retainedBytes
              << stats.pointBytes;
      if (qEnvironmentVariableIsSet("STARS_COMPARE_ROWS")) {
        for (int i = 0; i < 125; ++i) {
          auto w = displayed[i];
          QVERIFY(w);
          QFile file(dir.filePath(files[i % 75]));
          QVERIFY(file.open(QIODevice::ReadOnly));
          auto t = start + (step + int(i >= 75)) * 60000;
          auto direct = decodeTrace(file.readAll(), files[i % 75].left(6), day,
                                    w->key, t, t + 240000);
          QCOMPARE(w->beginMs, t);
          QCOMPARE(w->endMs, t + 240000);
          QCOMPARE(w->aircraftType, direct.aircraftType);
          QVERIFY(std::ranges::equal(w->points, direct.points));
          for (size_t n = 0; n < w->points.size(); ++n) {
            QVERIFY(w->points[n].position.x() == direct.points[n].position.x());
            QVERIFY(w->points[n].position.y() == direct.points[n].position.y());
          }
          for (size_t p = 0; p < direct.points.size(); ++p) {
            auto& first = direct.points[p];
            for (auto gap : {10000, 30000}) {
              auto last = std::ranges::lower_bound(
                  direct.points, first.timeMs + gap, {}, &Observation::timeMs);
              if (last == direct.points.end()) continue;
              stars::net::TrajectoryAnchor a{first.timeMs, first.position, {}},
                  b{last->timeMs, last->position, {}};
              auto expected =
                  stars::net::Reconstruction::between(a, b, b.timeMs, direct);
              auto actual =
                  stars::net::Reconstruction::between(a, b, b.timeMs, *w);
              ++compared;
              QCOMPARE(bool(actual), bool(expected));
              if (!actual) continue;
              ++accepted;
              QCOMPARE(actual->smoothed(), expected->smoothed());
              for (auto ms = a.timeMs; ms <= b.timeMs; ms += 500) {
                auto x = actual->at(ms), y = expected->at(ms);
                QVERIFY(x.x() == y.x() && x.y() == y.y());
              }
            }
          }
        }
      }
    }
    if (qEnvironmentVariableIsSet("STARS_COMPARE_ROWS")) {
      qInfo() << "matched paths / trials" << accepted << compared;
      QVERIFY(accepted > 0);
    }
    QCOMPARE(service.statistics().requests, 0);
#ifdef __APPLE__
    malloc_statistics_t heap{};
    malloc_zone_statistics(nullptr, &heap);
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    QCOMPARE(task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                       reinterpret_cast<task_info_t>(&info), &count),
             KERN_SUCCESS);
    qInfo() << "live heap allocated heap rss peak" << heap.size_in_use
            << heap.size_allocated << info.resident_size
            << info.resident_size_max << "live blocks" << heap.blocks_in_use;
#endif
  }
  void paneLoad() {
    // Serve real compressed traces over the mock transport. A second pane
    // shares half its demand. No request can leave the test process.
    auto root = qEnvironmentVariable("STARS_LOAD_TRACES");
    if (root.isEmpty()) QSKIP("Optional paired pane load");
    auto at = QDateTime::fromString(
        qEnvironmentVariable("STARS_FUSION_TEST_AT"), Qt::ISODate);
    QVERIFY(at.isValid());
    QDir dir(root);
    QStringList ids;
    QJsonArray rows;
    QMap<qint64, QByteArray> data;
    qint64 size = 0;
    for (const auto& file :
         dir.entryList({"*.json.gz"}, QDir::Files, QDir::Name)) {
      QFile f(dir.filePath(file));
      QVERIFY(f.open(QIODevice::ReadOnly));
      ids.append(file.left(6));
      rows.append(entry(ids.last(), size, f.size()));
      data[size] = f.readAll();
      size += f.size();
      if (ids.size() == 75) break;
    }
    QCOMPARE(ids.size(), 75);
    const auto day = at.date();
    auto packed = encoded(indexObject({size}, rows, day));
    auto idx = decodeIndex(packed, day);
    // Cost of consecutive windows versus processing their union once.
    // The compressed member has no random-access checkpoint.
    const auto t = at.toMSecsSinceEpoch();
    for (bool combined : {false, true}) {
      qint64 capacity = 0, rowsKept = 0;
      QElapsedTimer timer;
      timer.start();
      for (int i = 0; i < ids.size(); ++i) {
        const auto& e = idx.entries.at(i);
        const auto bytes = data.value(e.offset);
        for (int minute = 0; minute < (combined ? 1 : 2); ++minute) {
          const auto start = t + 60000 * minute;
          const auto slice =
              decodeTrace(bytes, ids[i], day, idx.traceKey(e), start - 60000,
                          start + (combined ? 240000 : 180000));
          capacity += slice.points.capacity() * sizeof(Observation);
          rowsKept += slice.points.size();
        }
      }
      qInfo() << "union, elapsed ms, aggregate rows and allocated point bytes"
              << combined << timer.elapsed() << rowsKept << capacity;
    }
    QTemporaryDir tmp;
    Options opts;
    opts.disk.root = tmp.path();
    opts.disk.days = 100000;
    if (qEnvironmentVariableIsSet("STARS_LOCAL_LOCK"))
      opts.disk.local = std::make_shared<QMutex>();
    Transport transport;
    bool fail = qEnvironmentVariableIsSet("STARS_LOAD_FAILURE");
    transport.serve = [&](const QNetworkRequest& req) -> Answer {
      if (req.url() == indexUrl(day)) return {200, packed};
      if (std::exchange(fail, false)) return {503};
      const auto fields = req.rawHeader("Range").mid(6).split('-');
      Span s{idx.parts.front(), fields.at(0).toLongLong(),
             fields.at(1).toLongLong()};
      auto bytes = data.value(s.first);
      return {206,
              bytes,
              {{"Content-Range", s.contentRange()}},
              {},
              int(60 + bytes.size() / 500)};
    };
    for (int warm = 0; warm < 2; ++warm) {
      Service service(opts, &transport);
      QObject panes[2];
      QList<Consumer> waiting;
      auto start = at.toMSecsSinceEpoch();
      QElapsedTimer clock;
      clock.start();
      for (int p = 0; p < 2; ++p)
        for (int i = 0; i < 50; ++i) {
          auto id = service.subscribe(&panes[p]);
          QVERIFY(service.request(id, ids[25 * p + i], start - 60000,
                                  start + 180000));
          waiting.append(id);
        }
      QList<qint64> times;
      while (!waiting.empty() && clock.elapsed() < 45000) {
        QTest::qWait(5);
        waiting.removeIf([&](auto id) {
          if (!service.available(id, day)) return false;
          times.append(clock.elapsed());
          return true;
        });
      }
      QCOMPARE(times.size(), 100);
      auto stats = service.statistics();
      QVERIFY(stats.peakJobs <= 4);
      QVERIFY(stats.peakDecodes <= 2);
      if (warm && opts.disk.local) QCOMPARE(stats.requests, 0);
      qInfo() << "writes failed, disk hits, trace parse ms"
              << stats.writeFailures << stats.diskHits
              << stats.parseNs / 1000000;
      qInfo() << "warm, mean/p95/p99 ms, requests, bytes, decode ms, retained, "
                 "failures"
              << warm << std::accumulate(times.begin(), times.end(), 0.) / 100
              << times[94] << times[98] << stats.requests << stats.downloadBytes
              << stats.decodeMs << stats.retainedBytes << stats.failures;
    }
  }
  void kinematics() {
    auto doc = trace();
    doc["trace"] = QJsonArray{
        QJsonArray{0, 40, -73, 500, 123.4, 359.9, 0, 0,
                   QJsonObject{{"nac_p", 9}, {"nac_v", 2}}, "adsb_icao"},
        QJsonArray{1, 40, -73, 500, 0, QJsonValue(), 0, 0, QJsonValue(),
                   "adsr_icao"},
        QJsonArray{2, 40, -73, 500, 120, 40, 1, 0, QJsonValue(), "adsb_icao"},
        QJsonArray{3, 40, -73, 500, 801, -5, 0, 0,
                   QJsonObject{{"nac_p", 12}, {"nac_v", 5}}, "adsb_icao"},
        QJsonArray{4, 40, -73, 500, 100, 10, 0, 0, QJsonValue(), "mlat"},
        QJsonArray{5, 40, -73, 500, 100, 10, 0, 0, QJsonValue(), "adsb_icao"},
        QJsonArray{5, 40, -73, 500, 101, 12, 0, 0, QJsonValue(), "adsb_icao"}};
    const auto s =
        decodeTrace(pack(QJsonDocument(doc).toJson(), true), "abc001", today(),
                    {}, midnight(), midnight() + 6000);
    QCOMPARE(s.points.size(), 7u);
    QCOMPARE(s.points[0].motion.speed, 1234);
    QCOMPARE(s.points[0].motion.track, 3599);
    QCOMPARE(s.points[0].motion.nacP, 9);
    QCOMPARE(s.points[0].motion.nacV, 2);
    QCOMPARE(s.points[1].motion.speed, 0);
    for (size_t i = 1; i < s.points.size(); ++i) {
      auto m = s.points[i].motion;
      QCOMPARE(m.track, -1);
      QCOMPARE(m.nacP, -1);
      QCOMPARE(m.nacV, -1);
      if (i > 1) QCOMPARE(m.speed, -1);
    }
  }
  void identifiers() {
    QCOMPARE(normalizeIcao(u" 00Af09 ").value(), "00af09");
    for (auto s : {"000000", "ffffff", "fffffg", "~ab1234", "", "01234",
                   "0123456", "１２３４５６"})
      QVERIFY(!normalizeIcao(QString::fromUtf8(s)));
  }
  void indexAndSpans() {
    const auto obj = indexObject(
        {2000000000, 1568197120},
        {entry("000000", 0, 1), entry("001abc", 1999990000, 25000)});
    auto idx = decodeIndex(encoded(obj), today());
    QVERIFY(!idx.find(u"000000"));
    QVERIFY(idx.find(u" 001ABC "));
    QVERIFY(!idx.find(u"001abd"));
    auto s = spans(idx, 1999990000, 25000);
    QCOMPARE(s.size(), 2u);
    QCOMPARE(s[0].range(), "bytes=1999990000-1999999999");
    QCOMPARE(s[1].range(), "bytes=0-14999");
    QCOMPARE(spans(idx, 1999999999, 1).size(), 1u);
    QCOMPARE(spans(idx, 2000000000, 1)[0].first, 0);
    QCOMPARE(spans(idx, idx.bytes - 1, 1)[0].last, 1568197119);
    for (auto pair : {std::pair<qint64, qint64>{-1, 1},
                      {0, 0},
                      {idx.bytes, 1},
                      {INT64_MAX, 2}})
      QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                               spans(idx, pair.first, pair.second));
    auto three = decodeIndex(encoded(indexObject({8, 10, 2}, {})), today());
    QCOMPARE(spans(three, 5, 15).size(), 3u);
    auto one = decodeIndex(encoded(indexObject({8}, {entry("001123", 0, 1)})),
                           today());
    QCOMPARE(one.parts.size(), 1u);
    auto reject = [&](QJsonObject o) {
      QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                               decodeIndex(encoded(o), today()));
    };
    for (auto key : {"version", "trace_encoding", "attribution", "entries",
                     "source", "license"}) {
      auto bad = obj;
      bad.remove(key);
      reject(bad);
    }
    for (auto key : {"repository", "tag", "date", "release_id", "parts"}) {
      auto bad = obj, src = bad["source"].toObject();
      src[key] = "bad";
      bad["source"] = src;
      reject(bad);
    }
    for (auto key : {"size", "start", "id", "name", "browser_download_url",
                     "digest", "state"}) {
      auto bad = obj, src = bad["source"].toObject();
      auto parts = src["parts"].toArray();
      auto p = parts[1].toObject();
      p[key] = QString(key) == "size" ? QJsonValue(-1) : QJsonValue(1);
      parts[1] = p;
      src["parts"] = parts;
      bad["source"] = src;
      reject(bad);
    }
    for (const auto& badEntries :
         {QJsonArray{entry("001abc", -1, 1)},
          QJsonArray{entry("001abc", 1, INT64_MAX)},
          QJsonArray{entry("001abc", idx.bytes, 1)},
          QJsonArray{entry("002222", 0, 1), entry("001111", 1, 1)},
          QJsonArray{entry("001111", 0, 1), entry("001111", 1, 1)}}) {
      auto bad = obj;
      bad["entries"] = badEntries;
      reject(bad);
    }
    auto compressed = encoded(obj);
    compressed.chop(2);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             decodeIndex(compressed, today()));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             decodeIndex(pack("[]"), today()));
  }
  void observations() {
    auto obj = trace();
    auto rows = obj["trace"].toArray();
    rows.append(QJsonArray{3, QJsonValue::Null, 0});
    rows.append(QJsonArray{4, 40, -73, 0, 0, 0, 8, 0, 0, "other_source"});
    rows.append(QJsonArray{4, 41, -74, 0, 0, 0, 4, 0, 0, "adsb_icao"});
    rows.append(QJsonArray{5, 42, -74, 0, 0, 0, 0, 0, 0, "tisb_icao"});
    obj["trace"] = rows;
    auto decode = [&](QByteArray gz, qint64 begin, qint64 end) {
      return decodeTrace(gz, "abc001", today(), "test", midnight() + begin,
                         midnight() + end);
    };
    auto gz = encoded(obj, true);
    auto view = decode(gz, 300, 4500);
    QCOMPARE(view.points.size(), 8u);
    QCOMPARE(view.points[0].timeMs, midnight() + 125);
    QCOMPARE(view.points[1].timeMs, midnight() + 500);
    QCOMPARE(view.points[1].position, QPointF(-73, 40));
    QCOMPARE(view.points[1].source, Source::Adsr);
    QCOMPARE(view.points[2].flags, 1u);
    QCOMPARE(view.points[2].source, Source::Mlat);
    QVERIFY(view.points[3].breakBefore && view.points[4].breakBefore &&
            view.points[5].breakBefore && view.points[6].breakBefore);
    QVERIFY(!view.points[4].hasPosition);
    QVERIFY(view.points[0].hasPosition);
    QCOMPARE(view.points[5].source, Source::Other);
    QCOMPARE(view.points[6].flags, 4u);
    QCOMPARE(view.points[7].source, Source::Tisb);
    QCOMPARE(decode(gz, 300, 600).points.size(), 3u);
    for (const auto& bad : {gz.chopped(1), gz + gz, gz + "tail",
                            pack("bad", true), encoded(trace("abc002"), true)})
      QVERIFY_THROWS_EXCEPTION(std::runtime_error, decode(bad, 0, 10));
    gz[gz.size() - 6] ^= 4;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, decode(gz, 0, 10));
    rows.append(QJsonArray{3, 40, 0});
    obj["trace"] = rows;
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             decode(encoded(obj, true), 0, 6000));
  }
  void httpResponses() {
    Transport network;
    Span span{{QUrl("https://github.com/test"), 0, 100}, 10, 13};
    auto get = [&](Answer answer, bool success) {
      network.serve = [=](auto) { return answer; };
      std::optional<Response> result;
      new Transfer(network, span.part.url, span,
                   [&](Response r) { result = std::move(r); }, {1000, 200});
      QTRY_VERIFY(result.has_value());
      QCOMPARE(result->error.isEmpty(), success);
      if (success) QCOMPARE(result->body, "abcd");
    };
    Answer good{206, "abcd", {{"Content-Range", "bytes 10-13/100"}}};
    get(good, true);
    for (auto h : {"bytes 9-13/100", "bytes 10-14/100", "bytes 10-13/99", ""}) {
      auto bad = good;
      bad.headers["Content-Range"] = h;
      get(bad, false);
    }
    for (int code : {404, 416, 429, 500}) {
      auto bad = good;
      bad.status = code;
      get(bad, false);
    }
    for (auto body : {"abc", "abcde"}) {
      auto bad = good;
      bad.bytes = body;
      get(bad, false);
    }
    for (auto header : {"Content-Encoding", "Content-Length", "Content-Type"}) {
      auto bad = good;
      bad.headers[header] = QByteArray(header) == "Content-Type"
                                ? "multipart/byteranges"
                                : "gzip";
      get(bad, false);
    }
    auto count = network.read;
    get({200, QByteArray(2000000, 'x')}, false);
    QCOMPARE(network.read, count);
    for (auto url :
         {"http://github.com/path", "https://github.com.example.org/x",
          "https://user@github.com/x", "https://github.com:444/x",
          "https://github.com/loop"})
      get({302, {}, {}, QUrl(url)}, false);
    network.serve = [&](auto req) {
      return req.url() == span.part.url
                 ? Answer{302,
                          {},
                          {},
                          QUrl("https://release-assets.githubusercontent.com/"
                               "signed")}
                 : good;
    };
    std::optional<Response> result;
    new Transfer(network, span.part.url, span, [&](Response r) { result = r; });
    QTRY_VERIFY(result);
    QVERIFY(result->error.isEmpty());
    for (const auto& req : network.calls) {
      QCOMPARE(req.rawHeader("Range"), "bytes=10-13");
      QCOMPARE(req.rawHeader("Accept-Encoding"), "identity");
      QVERIFY(!req.hasRawHeader("Authorization"));
    }
    good.hang = true;
    get(good, false);
  }
  void persistentAndShared() {
    QTemporaryDir dir;
    Archive a(2, true);
    Transport t;
    t.serve = [&](auto req) { return a.serve(req, 25); };
    Options opts;
    opts.disk.root = dir.path();
    auto start = midnight();
    {
      Service service(opts, &t);
      auto c = service.subscribe(), peer = service.subscribe();
      QVERIFY(service.request(c, u"abc001", start, start + 1000));
      auto rev = service.revision();
      QVERIFY(service.request(c, u"abc001", start, start + 1000));
      QCOMPARE(service.revision(), rev);
      QVERIFY(service.request(c, u"abc001", start + 16, start + 1016));
      QCOMPARE(service.revision(), rev);
      service.request(peer, u"ABC001", start + 500, start + 1234);
      QTRY_VERIFY(service.available(c, today()));
      QCOMPARE(service.available(c, today()), service.available(peer, today()));
      QCOMPARE(t.calls.size(), 3);
      auto old = service.available(c, today());
      service.release(c);
      QCOMPARE(service.status(c, today()), Availability::Cancelled);
      service.request(peer, u"000001", start, start + 1000);
      QCOMPARE(service.status(peer, today()), Availability::Absent);
      QCOMPARE(t.calls.size(), 3);
      service.request(peer, u"abc001", start + 55000, start + 70000);
      QTRY_VERIFY(service.available(peer, today()));
      QCOMPARE(t.calls.size(), 3);
      QVERIFY(!old->points.empty());
    }
    opts.offline = true;
    {
      Service offline(opts, &t);
      auto c = offline.subscribe();
      offline.request(c, u"abc001", start, start + 1000);
      QTRY_VERIFY(offline.available(c, today()));
      QCOMPARE(offline.statistics().diskHits, 2);
      offline.request(c, u"abc002", start, start + 1000);
      QTRY_COMPARE(offline.status(c, today()), Availability::TraceUnavailable);
    }
    QFile bad(dir.filePath(a.idx.traceKey(a.idx.entries.front())));
    QVERIFY(bad.open(QIODevice::WriteOnly));
    bad.write("bad");
    bad.close();
    Service offline(opts, &t);
    auto c = offline.subscribe();
    offline.request(c, u"abc001", start, start + 1000);
    QTRY_COMPARE(offline.status(c, today()), Availability::TraceUnavailable);
    QVERIFY(!QFile::exists(bad.fileName()));
    QCOMPARE(t.calls.size(), 3);
  }
  void scheduling() {
    QTemporaryDir dir;
    Archive a(9);
    Transport t;
    t.serve = [&](auto req) { return a.serve(req, 120); };
    Options opts;
    opts.disk.root = dir.path();
    opts.maxConsumers = 10;
    Service service(opts, &t);
    QList<Consumer> ids;
    for (int i = 1; i <= 9; ++i) {
      auto c = service.subscribe();
      ids.append(c);
      service.request(c, QString("abc%1").arg(i, 3, 16, QChar('0')), midnight(),
                      midnight() + 1000,
                      i == 1 ? Priority::Prefetch : Priority::Current);
    }
    auto peer = service.subscribe();
    service.request(peer, u"abc002", midnight(), midnight() + 1000);
    QCOMPARE(service.subscribe(), 0u);
    QTRY_VERIFY(t.calls.size() >= 5);
    service.release(ids[1]);
    QTRY_VERIFY(service.available(peer, today()));
    QTRY_VERIFY(service.available(ids[0], today()));
    QCOMPARE(t.calls.size(), 10);
    QCOMPARE(service.statistics().peakJobs, 4);
    QVERIFY(service.statistics().peakDecodes <= 2);
    QCOMPARE(t.calls.last().rawHeader("Range"),
             spans(a.idx, 0, a.idx.entries.front().size)[0].range());
  }
  void cacheMaintenance() {
    QTemporaryDir dir;
    Disk disk{dir.path(), 12};
    auto key = [&](int day) { return indexKey(today().addDays(day)); };
    auto put = [&](int d, const QByteArray& bytes) {
      return disk.store(key(d), today().addDays(d), bytes);
    };
    QVERIFY(put(0, "aaaa"));
    QVERIFY(put(-1, "bbbb"));
    QVERIFY(put(-2, "cccc"));
    QFile cold(dir.filePath(key(-1)));
    QVERIFY(cold.open(QIODevice::ReadOnly));
    QVERIFY(cold.setFileTime(QDateTime::currentDateTimeUtc().addDays(-2),
                             QFileDevice::FileModificationTime));
    cold.close();
    QVERIFY(put(-3, "dddd"));
    QVERIFY(!cold.exists());
    QCOMPARE(disk.read(key(0), 4), "aaaa");
    QVERIFY(!put(-8, "expired"));
    const auto old = dir.filePath(key(-8));
    QDir().mkpath(QFileInfo(old).absolutePath());
    QFile expired(old);
    QVERIFY(expired.open(QIODevice::WriteOnly));
    expired.write("old");
    expired.close();
    QFile abandoned(dir.filePath(key(0)) + ".tmp");
    QVERIFY(abandoned.open(QIODevice::WriteOnly));
    abandoned.close();
    QVERIFY(put(0, "123"));
    QVERIFY(!expired.exists());
    QVERIFY(!abandoned.exists());
    QVERIFY(!put(0, QByteArray(13, 'x')));
    QCOMPARE(disk.read(key(0), 12), "123");
    disk.discard(key(0), "older");
    QCOMPARE(disk.read(key(0), 12), "123");
    Disk broken{dir.filePath(key(0))};
    QVERIFY(!broken.store(key(0), today(), "test"));
    auto writer = QtConcurrent::run([&] { return put(0, "1111"); });
    QVERIFY(put(0, "2222"));
    QVERIFY(writer.result());
    auto bytes = disk.read(key(0), 4);
    QVERIFY(bytes == "1111" || bytes == "2222");
  }
  void limitsAndMetadata() {
    auto obj = indexObject({8}, {entry("000001", 1, 1)});
    auto src = obj["source"].toObject();
    auto parts = src["parts"].toArray();
    auto p = parts[0].toObject();
    p["digest"] = "sha256:" + QString(64, 'a');
    p["state"] = "uploaded";
    parts[0] = p;
    src["parts"] = parts;
    obj["source"] = src;
    auto idx = decodeIndex(encoded(obj), today());
    const auto key = idx.traceKey(idx.entries.front());
    src["release_id"] = 11;
    obj["source"] = src;
    auto changed = decodeIndex(encoded(obj), today());
    QVERIFY(changed.traceKey(changed.entries.front()) != key);
    QVERIFY(idx.traceKey({1, 2, 1}) != key);
    QVERIFY(idx.traceKey({1, 1, 2}) != key);
    obj["attribution"] = QString(4097, 'a');
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             decodeIndex(encoded(obj), today()));
    QByteArray huge = pack(QByteArray(128 * kMiB + 1, ' '));
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, decodeIndex(huge, today()));
    huge = pack(QByteArray(64 * kMiB + 1, ' '), true);
    QVERIFY_THROWS_EXCEPTION(
        std::runtime_error, decodeTrace(huge, "abc001", today(), "x", 0, 1000));
    huge = QByteArray(kCompressedLimit + 1, 'x');
    QVERIFY_THROWS_EXCEPTION(std::runtime_error, decodeIndex(huge, today()));
    QVERIFY_THROWS_EXCEPTION(
        std::runtime_error, decodeTrace(huge, "abc001", today(), "x", 0, 1000));
  }
  void cooldownAndCancellation() {
    Archive a(3);
    QTemporaryDir dir;
    Options opts;
    opts.disk.root = dir.path();
    Transport t;
    t.serve = [&](auto req) {
      if (req.hasRawHeader("Range")) return Answer{200, QByteArray(1000, 'x')};
      return a.serve(req);
    };
    Service s(opts, &t);
    auto c = s.subscribe();
    s.request(c, u"abc001", midnight(), midnight() + 500);
    QTRY_COMPARE(s.status(c, today()), Availability::Rejected);
    auto peer = s.subscribe();
    s.request(peer, u"abc002", midnight(), midnight() + 500);
    QTRY_COMPARE(s.status(peer, today()), Availability::TemporaryFailure);
    QCOMPARE(t.calls.size(), 2);
    QTemporaryDir other;
    opts.disk.root = other.path();
    t.serve = [&](auto req) { return a.serve(req, 200); };
    {
      Service pending(opts, &t);
      auto p = pending.subscribe();
      auto shared = pending.subscribe();
      pending.request(p, u"abc001", midnight(), midnight() + 500);
      pending.request(shared, u"abc001", midnight(), midnight() + 500);
      QTRY_COMPARE(t.calls.size(), 4);
      pending.release(p);
      pending.request(shared, u"abc002", midnight(), midnight() + 500);
      QTRY_VERIFY(pending.available(shared, today()));
      QVERIFY(pending.available(shared, today())->key.contains("abc002"));
      pending.request(shared, u"abc003", midnight(), midnight() + 500);
      QTRY_COMPARE(t.calls.size(), 6);
    }
    QVERIFY(t.aborted >= 2);
    QTemporaryDir third;
    opts.disk.root = third.path();
    t.serve = [](auto) { return Answer{429, {}, {{"Retry-After", "1"}}}; };
    Service retry(opts, &t);
    auto id = retry.subscribe();
    retry.requestIndex(id, today());
    QTRY_COMPARE(retry.status(id, today()), Availability::TemporaryFailure);
    int calls = t.calls.size();
    QTest::qWait(100);
    QCOMPARE(t.calls.size(), calls);
    QTRY_COMPARE_WITH_TIMEOUT(t.calls.size(), calls + 1, 3000);
  }
  void paneTurns() {
    Archive a(8);
    QTemporaryDir dir;
    Options opts;
    opts.disk.root = dir.path();
    Transport t;
    t.serve = [&](auto req) { return a.serve(req, 200); };
    Service service(opts, &t);
    QObject busy;
    for (int i = 1; i < 8; ++i)
      service.request(service.subscribe(&busy), QString("abc00%1").arg(i),
                      midnight(), midnight() + 500);
    Consumer id;
    {
      QObject other;
      id = service.subscribe(&other);
      service.request(id, u"abc008", midnight(), midnight() + 500);
      QTRY_COMPARE(t.calls.size(), 5);
      const auto range = spans(a.idx, a.idx.entries.back().offset,
                               a.idx.entries.back().size)[0]
                             .range();
      QVERIFY(std::ranges::any_of(t.calls, [&](const auto& req) {
        return req.rawHeader("Range") == range;
      }));
    }
    QCOMPARE(service.status(id, today()), Availability::Cancelled);
  }
  void pinnedMemory() {
    Archive a(2);
    QTemporaryDir dir;
    Transport t;
    t.serve = [&](auto req) { return a.serve(req); };
    Options opts;
    opts.disk.root = dir.path();
    auto slice = decodeTrace(a.tar.left(a.idx.entries.front().size), "abc001",
                             today(), a.idx.traceKey(a.idx.entries.front()),
                             midnight(), midnight() + 60000);
    opts.memoryBytes = sizeof(Slice) + slice.key.size() * 2 +
                       slice.points.capacity() * sizeof(Observation) + 192;
    Service s(opts, &t);
    auto id = s.subscribe();
    s.request(id, u"abc001", midnight(), midnight() + 1000);
    QTRY_VERIFY(s.available(id, today()));
    auto held = s.available(id, today());
    s.request(id, u"abc002", midnight(), midnight() + 1000);
    QTRY_COMPARE(s.status(id, today()), Availability::TemporaryFailure);
    QVERIFY(held->points.front().hasPosition);
    held.reset();
    QTRY_VERIFY_WITH_TIMEOUT(s.available(id, today()), 8000);
    QCOMPARE(s.statistics().evictions, 1);
    QCOMPARE(t.calls.size(), 3);
  }
  void revisedIndex() {
    Archive a;
    Transport t;
    QTemporaryDir dir;
    Options opts;
    opts.disk.root = dir.path();
    t.serve = [&](auto req) { return a.serve(req); };
    Service s(opts, &t);
    auto id = s.subscribe();
    s.request(id, u"abc001", midnight(), midnight() + 1);
    QTRY_VERIFY(s.available(id, today()));
    auto old = s.available(id, today());
    auto first = t.calls.size();
    auto next = indexObject({a.tar.size()}, a.entries);
    auto src = next["source"].toObject();
    src["release_id"] = 1000;
    next["source"] = src;
    a.compressed = encoded(next);
    s.refreshIndex(today());
    QVERIFY(!s.available(id, today()));
    QTRY_VERIFY(s.available(id, today()));
    QVERIFY(old->key != s.available(id, today())->key);
    QCOMPARE(t.calls.size(), first + 2);
    auto stable = s.revision();
    s.refreshIndex(today().addDays(-1));
    QCOMPARE(s.revision(), stable);
  }
  void dateSlicesAndOffline() {
    const auto left = today().addDays(-1), right = today();
    const auto boundary = midnight();
    QTemporaryDir dir;
    Options opts;
    opts.disk.root = dir.path();
    opts.offline = true;
    Transport t;
    t.serve = [](auto) { return Answer{500}; };
    for (auto day : {left, right}) {
      auto obj = trace();
      obj["timestamp"] = boundary / 1000. - 1;
      obj["trace"] = QJsonArray{QJsonArray{0, 0, 0}, QJsonArray{1, 40, 0},
                                QJsonArray{2, 41, 0}};
      auto gz = encoded(obj, true);
      auto raw = encoded(
          indexObject({gz.size()}, {entry("abc001", 0, gz.size())}, day));
      auto idx = decodeIndex(raw, day);
      QVERIFY(opts.disk.store(indexKey(day), day, raw));
      QVERIFY(opts.disk.store(idx.traceKey(idx.entries.front()), day, gz));
    }
    opts.coalesce = !qEnvironmentVariableIsSet("STARS_SINGLE_DECODE");
    Service s(opts, &t);
    auto c = s.subscribe();
    s.request(c, u"abc001", boundary - 500, boundary + 500);
    auto peer = s.subscribe();
    QVERIFY(s.request(peer, u"abc001", boundary - 90000, boundary + 90000));
    QTRY_VERIFY(s.available(c, left) && s.available(c, right));
    auto a = s.available(c, left), b = s.available(c, right);
    QVERIFY(a->key != b->key);
    QCOMPARE(a->date, left);
    QCOMPARE(b->date, right);
    QCOMPARE(a->endMs, boundary);
    QCOMPARE(b->beginMs, boundary);
    QTRY_VERIFY(s.available(peer, left) && s.available(peer, right));
    const auto reads = s.statistics().diskHits - 2;
    qInfo() << "midnight trace reads" << reads;
    if (opts.coalesce) {
      QCOMPARE(reads, 2);
      QCOMPARE(s.available(peer, left)->points.data(), a->points.data());
      QCOMPARE(s.available(peer, right)->points.data(), b->points.data());
    }
    s.release(peer);
    QCOMPARE(t.calls.size(), 0);
    QVERIFY(!s.request(c, u"000000", boundary, boundary + 1));
    QCOMPARE(s.status(c, right), Availability::Cancelled);
  }
  void schemaRejections() {
    auto obj = indexObject({10, 10}, {entry("abc001", 0, 1)});
    auto reject = [&](QJsonObject value) {
      QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                               decodeIndex(encoded(value), today()));
    };
    auto version = obj;
    version["version"] = 2;
    reject(version);
    auto encoding = obj;
    encoding["trace_encoding"] = "zstd";
    reject(encoding);
    auto testPart = [&](QString key, QJsonValue value) {
      auto copy = obj, src = copy["source"].toObject();
      auto parts = src["parts"].toArray();
      auto part = parts[1].toObject();
      part[key] = value;
      parts[1] = part;
      src["parts"] = parts;
      copy["source"] = src;
      reject(copy);
    };
    testPart("start", 11);
    testPart("start", 9);
    testPart("size", INT64_MAX);
    testPart("id", 1);
    auto src = obj["source"].toObject();
    src["parts"] = QJsonArray{};
    obj["source"] = src;
    reject(obj);
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             decodeIndex(pack("{"), today()));
    auto raw = encoded(indexObject({kCompressedLimit + 1},
                                   {entry("abc001", 0, kCompressedLimit + 1)}));
    QTemporaryDir dir;
    Options opts;
    opts.disk.root = dir.path();
    opts.offline = true;
    QVERIFY(opts.disk.store(indexKey(today()), today(), raw));
    Service service(opts);
    auto consumer = service.subscribe();
    service.request(consumer, u"abc001", midnight(), midnight() + 1);
    QTRY_COMPARE(service.status(consumer, today()), Availability::Rejected);
    QCOMPARE(service.statistics().ranges, 0);
  }
  void transportTimeouts() {
    Transport t;
    t.serve = [](auto) {
      Answer a;
      a.hang = true;
      return a;
    };
    for (auto opts : {HttpOptions{10, 500}, HttpOptions{500, 10}}) {
      std::optional<Response> result;
      new Transfer(
          t, indexUrl(today()), {},
          [&](Response response) { result = response; }, opts);
      QTRY_VERIFY(result.has_value());
      QCOMPARE(result->error, opts.inactivityMs < opts.deadlineMs
                                  ? "transfer stalled"
                                  : "request deadline exceeded");
    }
    QCOMPARE(t.aborted, 2);
  }
  void midnightAndFailures() {
    QTemporaryDir dir;
    Transport t;
    t.serve = [](auto) { return Answer{404}; };
    Options opts;
    opts.disk.root = dir.path();
    Service s(opts, &t);
    auto c = s.subscribe();
    QVERIFY(s.request(c, u"abc001", midnight() - 500, midnight() + 500));
    QTRY_COMPARE(s.status(c, today()), Availability::IndexUnavailable);
    QCOMPARE(s.status(c, today().addDays(-1)), Availability::IndexUnavailable);
    for (int i = 0; i < 10; ++i)
      s.request(c, u"abc001", midnight() - 500, midnight() + 500);
    QCOMPARE(t.calls.size(), 2);
    for (const auto& request : t.calls)
      QVERIFY(request.url().path().startsWith(
          "/jjplatzer/reds/releases/download/"));
  }
};
QTEST_GUILESS_MAIN(AdsbTest)
#include "adsb.moc"
