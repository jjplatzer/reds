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
// No result while another slower pass could change the decision.
std::optional<QString> voteNumbers(const QString& base,
                                   const QStringList& slower);
QString verifiedCaption(const QString& raw, const Interpretation& parsed,
                        const QString& voted, const Context& context,
                        bool* inferredReadback = nullptr);
// A display-only edit supported by a check-in and an audible alternative.
QString facilityReply(const Segment& segment, const Context& context);
void remember(Context& context, const Segment& previous, qint64 gapMs);
}  // namespace stars::stt
