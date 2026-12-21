#include <QCoreApplication>
#include <QDebug>
#include <QTimer>
#include <algorithm>
#include <stdexcept>

#include "tais.h"
#include "track.h"

namespace {
void timingSummary(const QList<stars::net::Delivery>& deliveries) {
  using namespace stars::net;
  int records = 0, sequences = 0, synchronized = 0;
  QList<int> milliseconds, hundredths;
  for (const auto& delivery : deliveries) {
    for (const auto& report :
         parseTrackReports(delivery.body, delivery.facility)) {
      ++records;
      if (report.timing.sequence) ++sequences;
      if (report.timing.starsSync == ClockSync::Synchronized &&
          report.timing.safaSync == ClockSync::Synchronized)
        ++synchronized;
      if (auto delta = report.safaDelayMs(StarsTimeUnit::Milliseconds))
        milliseconds.append(*delta);
      if (auto delta = report.safaDelayMs(StarsTimeUnit::Hundredths))
        hundredths.append(*delta);
    }
  }
  qInfo() << records << "records," << sequences << "with recSeqNum,"
          << synchronized << "with both clocks synchronized";
  const auto summarize = [](const char* unit, QList<int>& samples) {
    qInfo() << unit << "interpretation:" << samples.size() << "usable records";
    if (samples.isEmpty()) return;
    std::ranges::sort(samples);
    const auto n = samples.size();
    qInfo() << "SAFA minus STARS (ms) min/P50/P95/max" << samples.first()
            << samples[(n - 1) / 2] << samples[(95 * n - 1) / 100]
            << samples.last();
  };
  summarize("Milliseconds", milliseconds);
  summarize("Hundredths", hundredths);
}
}  // namespace

// Inspect a playback interval without launching the radar or printing JMS
// bodies.
int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  auto args = app.arguments();
  const bool timing = args.value(1) == "--timing";
  if (timing) args.removeAt(1);
  const auto start = QDateTime::fromString(args.value(2), Qt::ISODate);
  if (args.size() != 3 || !start.isValid() || !args[2].endsWith('Z')) {
    qCritical() << "Usage: taischeck [--timing] FACILITY YYYY-MM-DDTHH:MM:SSZ";
    return 2;
  }
  stars::net::TaisCache cache(args[1]);
  if (!cache.configured()) {
    qCritical() << "Set STARS_TAIS_DIR or TAIS_BUCKET";
    return 2;
  }
  const auto second = start.toSecsSinceEpoch();
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, &app, [&] {
    try {
      cache.prepare(second);
    } catch (const std::out_of_range& error) {
      qCritical() << error.what();
      app.exit(2);
      return;
    }
    if (!cache.error().isEmpty()) {
      app.exit(1);
      return;
    }
    if (!cache.ready()) return;
    const auto rows = cache.between(
        second * 1000000000, (second + cache.lookaheadSeconds) * 1000000000);
    if (!rows) {
      app.exit(1);
      return;
    }
    qInfo() << rows->size() << "deliveries in" << cache.lookaheadSeconds
            << "seconds";
    if (timing) timingSummary(*rows);
    app.quit();
  });
  poll.start(50);
  QTimer::singleShot(60000, &app, [&] {
    qCritical() << "Archive load timed out";
    app.exit(1);
  });
  return app.exec();
}
