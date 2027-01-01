#pragma once
#include <QSet>

#include "tais.h"

namespace stars::net {
inline constexpr qint64 windowSeconds = 300;
struct SurfaceEvent {
  qint64 ns{};
  QString stid, gufi, acid, beacon, fix, wake, runway, event;
  double heading = -1;
  bool onGround = false;
};
void parseSurface(const Delivery& delivery, QList<SurfaceEvent>& events);
struct TaisWindow {
  QList<SurfaceEvent> surface;
  QList<Delivery> events;
  QSet<QString> parts;
};
std::shared_ptr<const TaisWindow> loadWindow(
    const ArchiveSource& source, const QString& facility, qint64 start,
    std::shared_ptr<const TaisWindow> cached,
    const std::atomic_bool& cancelled);
}  // namespace stars::net
