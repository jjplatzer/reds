#pragma once
#include <QList>
#include <QPointF>
#include <QString>

namespace stars::stt {
struct Aircraft {
  QString plan, broadcast;
  QPointF position;
  double track = -1;
};
// A hint for a transcript. It never edits the speech or executes commands.
QString hint(QString text, const QString& airport,
             const QList<Aircraft>& aircraft);
}  // namespace stars::stt
