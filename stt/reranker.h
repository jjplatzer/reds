#pragma once

#include "engine.h"

namespace stars::stt {
struct Hypothesis {
  QByteArray text;
  QList<Token> tokens;
  double score{};
  double rank() const;
};

// Completed paths only. No contextual bonuses enter the token probabilities.
Segment rerank(QList<Hypothesis> paths, const Context& context,
               qint64 duration);
void remember(Context& context, const Segment& previous, qint64 gapMs);
}  // namespace stars::stt
