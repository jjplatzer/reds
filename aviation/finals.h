#pragma once
#include <QPointF>
#include <QString>
#include <optional>

namespace stars::aviation {
struct FinalSample {
  QString procedure;
  double along, cross;
  QPointF tangent;
};
std::optional<FinalSample> matchFinal(const QString& airport,
                                      const QString& runway, QPointF position,
                                      int altitude,
                                      const QString& procedure = {});
}  // namespace stars::aviation
