#pragma once
#include <QDeadlineTimer>
#include <QFuture>
#include <QMap>
#include <QPointF>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

#include "../renderer/cmd.h"

namespace stars {
enum class TfrState { Active, Inactive, Unknown };
struct TfrSchedule {
  bool known{}, indefinite{};
  QList<std::pair<qint64, qint64>> intervals;
  TfrState state(qint64 ms) const;
};
struct TfrBand : TfrSchedule {
  QString text;
};
struct TfrPolygon : TfrSchedule {
  QList<TfrBand> bands;
  QPointF origin;
  double latitude{}, sine{}, cosine{};
  int count{};
  std::shared_ptr<const renderer::CmdBuffer> outline, fill, highFill;
};
struct TfrNotice {
  QString artcc, title;
  QList<TfrPolygon> polygons;
};
struct TfrSnapshot {
  qint64 observed{}, lifetime{};
  QMap<QString, TfrNotice> notices;
};
struct TfrResult {
  enum Status { Ready, Missing, Stale, Failed } status = Failed;
  std::shared_ptr<const TfrSnapshot> snapshot;
};
QUrl tfrPlaybackUrl(qint64 ms);
TfrResult decodeTfr(const QByteArray& data, int status, qint64 requested);
struct TfrArea {
  QString serial, artcc;
  QStringList text;
  QPointF label;
  QList<const TfrPolygon*> polygons;
};
class TfrPlayback {
 public:
  void seek();
  using Request = std::function<QFuture<TfrResult>(qint64)>;
  void update(qint64 ms, const Request& request);
  void update(qint64 ms);
  void apply(TfrResult result, qint64 ms);
  void evaluate(qint64 ms);
  const QMap<int, TfrArea>& areas() const { return areas_; }

 private:
  QMap<QString, int> ids_;
  QMap<int, TfrArea> areas_;
  std::shared_ptr<const TfrSnapshot> snapshot_;
  std::optional<QFuture<TfrResult>> pending_;
  qint64 last_ = -1, nextFetch_ = 0, nextChange_ = 0;
  QDeadlineTimer retry_{0};
};
}  // namespace stars
