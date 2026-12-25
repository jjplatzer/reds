#pragma once

#include <QByteArray>
#include <QPointF>
#include <QString>
#include <optional>

namespace stars::aviation {
double arincDegrees(qint32 encoded);

// Immutable views into one decompressed database, shared by both lazy readers.
class Navigation {
 public:
  explicit Navigation(QByteArray bytes);
  std::optional<QPointF> lookup(QByteArrayView key) const;
  QPointF point(quint32 index) const;
  QByteArrayView routes() const {
    return QByteArrayView(data_).sliced(routesOffset_,
                                        pointsOffset_ - routesOffset_);
  }
  quint32 routeCount() const { return routes_; }

 private:
  QByteArray data_;
  qsizetype routesOffset_, pointsOffset_;
  quint32 names_, routes_, points_;
};

const Navigation& navigation();
}  // namespace stars::aviation
