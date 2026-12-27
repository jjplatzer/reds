#pragma once

#include <QByteArray>
#include <QStringList>

#include "context.h"

namespace stars::stt {
struct Token {
  int id;
  QByteArray bytes;
  float probability, log_probability;
  qint64 begin, end;
};

// Half-open UTF-16 offsets into the original segment, before normalization.
struct Word {
  QString text;
  qsizetype begin, end;
};
enum class Kind {
  Callsign,
  Heading,
  Turn,
  Altitude,
  Level,
  Speed,
  SpeedChange,
  Frequency,
  Runway,
  Approach,
  Fix,
  Squawk,
  Altimeter
};
struct Field {
  Kind kind;
  QString action, value, unit;
  qsizetype begin, end;
  bool superseded = false;
  QStringList evidence, flags;
};
struct Interpretation {
  QList<Word> words;
  QList<Field> fields;
  QStringList flags;
  QString facilityNotice;
  QString replacementCallsign;
  QStringList callsignAlternatives;
  // Only replace an intact leading callsign after confidence masking.
  QString displayText(const QString& raw, const QString& gated) const;
  QString normalized() const;
  QString summary() const;
};

// Display only. Keep the original text and evidence for scoring and review.
inline constexpr float kCaptionThreshold = 0.2f;
QString caption(const QString& raw, const Interpretation& parsed,
                const QList<Token>& tokens,
                float threshold = kCaptionThreshold);

// Return a single climb or descent value for an acoustic cross-check.
QString altitudeReading(const Interpretation& parsed, bool flagged);
QString kindName(Kind kind);
QList<Word> normalize(const QString& raw);
Interpretation interpret(const QString& raw, const Context& context,
                         const QList<Token>& tokens = {}, float no_speech = 0);
}  // namespace stars::stt
