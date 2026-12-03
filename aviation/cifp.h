#pragma once
#include <QPointF>
#include <QString>
#include <optional>

namespace stars::aviation {
std::optional<QPointF> lookupWaypoint(const QString& id);
}
