#pragma once
#include <QList>
#include <QPointF>
#include <QStringList>

#include "aviation/procedures.h"

namespace stars::stt {
struct Aircraft {
  QString plan, broadcast;
  QPointF position;
  double track = -1;
  QString assignedRunway;
  QStringList leaderRunways;
};

// One audio window. Times are UTC milliseconds, independent of decode latency.
struct Context {
  QString airport, facility;
  qint64 start_ms{}, end_ms{};
  QList<Aircraft> aircraft;
  QList<aviation::ProcedureBranch> routes;
  QStringList frequencies;
  QStringList coordinationFixes;
  QStringList radioNames;
  QStringList previousFields;
  double memoryWeight{};
  bool allowDisplayCorrections = true;
  bool usAirspace() const {
    // REDS facility identifiers refer to domestic STARS adaptations.
    return airport.isEmpty()
               ? !facility.isEmpty()
               : airport.startsWith('K') || airport.startsWith("PA") ||
                     airport.startsWith("PH");
  }
};

// Call on the worker before decoding. Missing optional data leaves audio
// usable.
void loadLocalData(Context& context, const QString& catalogue);

struct Phrase {
  QString cue, value;
  bool airline = false;
  bool operator==(const Phrase&) const = default;
};
QList<Phrase> phrases(const Context& context);

// Temporary match. The plane pointer borrows storage from the supplied context.
struct Match {
  QString flight;
  const Aircraft* plane{};
  bool inferred{};
  QString issue, replacement;
  QStringList alternatives;
  qsizetype begin{}, end{};
};
Match identify(const QString& normalized, const Context& context);
struct FixMatch {
  QString name;
  bool uniqueSpelling{};
};
FixMatch fixHint(const QString& spoken, const QString& normalized,
                 const Context& context, const Aircraft* plane);

// A hint never edits speech or executes commands.
QString hint(QString text, const Context& context);
QString hint(QString text, const QString& airport,
             const QList<Aircraft>& aircraft);
}  // namespace stars::stt
