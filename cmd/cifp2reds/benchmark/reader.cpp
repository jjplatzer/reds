// Compile each reader in isolation to inspect its internal route model without
// exposing parser or benchmark hooks in the desktop application.
#include <sys/resource.h>

#include "cifp.cpp"
#include "finals.cpp"
#ifdef __APPLE__
#include <mach/mach.h>
#else
#include <unistd.h>

#include <fstream>
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <stdexcept>

namespace {
using namespace stars::aviation;
constexpr double mib = 1024 * 1024;

double resident() {
#ifdef __APPLE__
  mach_task_basic_info_data_t info{};
  mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
  if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO,
                reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
    throw std::runtime_error("task_info failed");
  return info.resident_size / mib;
#else
  long total, pages;
  if (!(std::ifstream("/proc/self/statm") >> total >> pages))
    throw std::runtime_error("Cannot read /proc/self/statm");
  return pages * sysconf(_SC_PAGESIZE) / mib;
#endif
}

double peak() {
  rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage))
    throw std::runtime_error("getrusage failed");
#ifdef __APPLE__
  return usage.ru_maxrss / mib;
#else
  return usage.ru_maxrss / 1024.;
#endif
}

#ifndef LEGACY
// Enumerate RNAV v1 independently. Probing only the legacy keys misses extras.
QList<QString> names() {
  const auto data = stars::util::readCompressedResource(
      ":/resources/cfp/navigation.zst", 32 << 20);
  QList<QString> keys;
  const auto count = qFromBigEndian<quint32>(data.constData() + 8);
  for (quint32 i = 0; i < count; ++i) {
    const auto* name = data.constData() + 16 + 9 * i;
    keys.append(
        QString::fromLatin1(name, std::find(name, name + 5, '\0') - name));
  }
  return keys;
}
#endif

void dump(const QHash<QString, QList<Final>>& finals) {
  auto sites = finals.keys();
  std::sort(sites.begin(), sites.end());
  for (const auto& site : sites) {
    // Preserve the reader's own tie order within an airport.
    for (const auto& route : finals.value(site)) {
      std::printf("R %s\t%s\t%s\n", qPrintable(site), qPrintable(route.id),
                  qPrintable(route.runway));
      for (const auto& f : route.fixes)
        std::printf("F %a %a %a %d %d %d\n", f.point.x(), f.point.y(), f.along,
                    f.minimum.value_or(-99999), f.maximum.value_or(-99999),
                    f.reference.value_or(-99999));
      for (const auto& l : route.legs)
        std::printf("L %a %a %a %a %a %a %a %a %a %d\n", l.origin.x(),
                    l.origin.y(), l.direction.x(), l.direction.y(), l.cosine,
                    l.length, l.radius, l.startAngle, l.sweep, l.clockwise);
    }
  }
}
}  // namespace

int main(int argc, char**) try {
  using Clock = std::chrono::steady_clock;
  const double initial = resident();
  const auto start = Clock::now();
#ifdef LEGACY
  const auto points = load();
#else
  const auto& points = navigation();
#endif
  const auto finals = loadFinals();
  const auto elapsed =
      std::chrono::duration<double, std::milli>(Clock::now() - start);
  const double after = resident();
  if (argc == 1) {
    std::printf("%f %f %f %f\n", elapsed.count(), peak(), after,
                after - initial);
    return finals.isEmpty();
  }
#ifdef LEGACY
  auto keys = points.keys();
  std::sort(keys.begin(), keys.end());
#else
  const auto keys = names();
#endif
  for (const auto& id : keys) {
#ifdef LEGACY
    const auto p = points.value(id);
#else
    const auto p = points.lookup(id.toLatin1()).value();
#endif
    std::printf("P %s %a %a\n", qPrintable(id), p.x(), p.y());
  }
  dump(finals);
  return std::fflush(stdout) != 0 || std::ferror(stdout);
} catch (const std::exception& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
