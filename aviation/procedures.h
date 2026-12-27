#pragma once

#include <QByteArray>
#include <QList>
#include <QPointF>
#include <QString>
#include <array>
#include <optional>

namespace stars::aviation {

// Relative to the aircraft's true ground track. Positive cross-track is right.
struct FixOffset {
  double alongNm, rightNm;
};

struct ProcedureLeg {
  int sequence{};
  QString fix, path;
  std::optional<QPointF> point;
  std::array<char, 4> description{};
  enum class Role : char {
    Initial = 'A',
    Intermediate = 'I',
    Final = 'F',
    MissedPoint = 'M',
    Other = ' '
  };
  Role role() const;
  bool missed{};
  // Preserve the descriptor: the second altitude can represent glidepath
  // information rather than a second crossing restriction.
  char altitudeCode{}, speedCode{}, turn{};
  std::optional<int> altitudeFeet, secondAltitudeFeet, speedKnots;
  std::optional<QPointF> arcCenter;
  double radiusNm{};
  std::optional<FixOffset> offset(QPointF aircraft, double trueTrack) const;
};

struct ProcedureBranch {
  enum class Kind { Arrival, Approach };
  Kind kind{};
  QString airport, procedure, transition;
  char routeType{};
  QList<ProcedureLeg> legs;
  // A published shared endpoint, never evidence of a clearance.
  bool connectsTo(const ProcedureBranch& next) const;
};

class ProcedureDatabase {
 public:
  explicit ProcedureDatabase(QByteArray bytes);
  QList<ProcedureBranch> at(QStringView airport) const;

 private:
  QByteArray data_;
  qsizetype count_{}, paths_{}, pool_{};
};

const ProcedureDatabase& procedures();
}  // namespace stars::aviation
