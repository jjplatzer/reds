#include "tfr.h"

#include <QCache>
#include <QDateTime>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSet>
#include <QThreadPool>
#include <QTimeZone>
#include <QTimer>
#include <QtConcurrentRun>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "../math/proj.h"
#include "../renderer/tess.h"

namespace stars {
QUrl tfrPlaybackUrl(qint64 ms) {
  // A literal '+' in a numeric UTC offset becomes a space in the query.
  const auto utc = QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::utc());
  const auto at = utc.toString(ms % 1000 ? "yyyy-MM-dd'T'HH:mm:ss.zzz'Z'"
                                         : "yyyy-MM-dd'T'HH:mm:ss'Z'");
  return QUrl("https://reds-stdds-live.jjplatzer.com/tfr/v1/playback?at=" + at);
}

namespace {
// Construct before the request pool so workers stop before cache teardown.
QMutex snapshotMutex;
QCache<QString, std::shared_ptr<const TfrSnapshot>> cache(4);
qint64 timestamp(const QJsonValue& value) {
  auto text = value.toString();
  int dot = text.indexOf('.');
  auto date = QDateTime::fromString(
      dot >= 0 && text.size() > dot + 5 ? text.left(dot + 4) + "Z" : text,
      Qt::ISODateWithMs);
  if (!date.isValid() || !text.endsWith('Z'))
    throw std::invalid_argument("invalid UTC timestamp");
  // Round sub-millisecond FAA boundaries up to the first eligible simulation
  // tick.

  return date.toMSecsSinceEpoch() +
         (dot >= 0 && text.size() > dot + 5 &&
          text.mid(dot + 4, text.size() - dot - 5).toInt() != 0);
}
QString title(const QJsonObject& p) {
  auto category = p["TFR_CATEGORY"].toString().simplified().toUpper();
  if (category == "AIR SHOWS/SPORTS") category = "AIRSHOW";
  if (category == "SPACE OPERATIONS") category = "SPACE OPS";
  if (category == "UAS PUBLIC GATHERING") category = "UAS";
  if (category.isEmpty()) category = "TFR";
  for (auto key : {"TFR_CITY_CODE", "TFR_CITY", "TFR_STATE"}) {
    auto location = p[key].toString().simplified().toUpper();
    if (!location.isEmpty()) return (category + " " + location).left(32);
  }
  return category.left(32);
}
QString limit(const QJsonObject& limits, const QString& side) {
  bool ok = false;
  int value = limits[side].toString().toInt(&ok);
  auto unit = limits[side + "Unit"].toString();
  if (!ok || value < 0) return {};
  if (unit == "FT") {
    if (side == "lower" && value == 0 && limits["lowerReference"] == "HEI")
      return "SFC";
    if (value % 100) return QString::number(value) + "FT";
    value /= 100;
  } else if (unit != "FL")
    return {};
  return QString::number(value).rightJustified(3, '0');
}
QString altitudeRange(const QJsonObject& limits) {
  auto lower = limit(limits, "lower"), upper = limit(limits, "upper");
  if (lower.isEmpty() || upper.isEmpty() || upper == "000") return {};
  return lower + " TO " + upper;
}
void readSchedule(const QJsonObject& schedule, TfrSchedule& part) {
  part.known = schedule["known"].toBool();
  part.indefinite = schedule["indefinite"].toBool();
  for (auto item : schedule["intervals"].toArray()) {
    auto interval = item.toObject();
    auto start = timestamp(interval["start"]), end = timestamp(interval["end"]);
    if (start >= end) throw std::invalid_argument("invalid TFR interval");
    part.intervals.append({start, end});
  }
}
TfrPolygon polygon(const QJsonArray& coordinates, const QJsonObject& schedule,
                   const QJsonArray& areas) {
  using namespace renderer;
  TfrPolygon part;
  readSchedule(schedule, part);
  // Several FAA areas can share a footprint but have different hours and
  // ceilings.
  for (auto index : schedule["areaIndices"].toArray()) {
    auto area = areas.at(index.toInt(-1)).toObject();
    TfrBand band;
    readSchedule(area["schedule"].toObject(), band);
    band.text = altitudeRange(area["altitudes"].toObject());
    part.bands.append(band);
  }
  LinesBuilder lines;
  std::vector<std::vector<PointVertex>> rings;
  for (auto value : coordinates) {
    auto ring = value.toArray();
    if (ring.size() < 4 || ring.first() != ring.last())
      throw std::invalid_argument("invalid TFR ring");
    auto& points = rings.emplace_back();
    for (int i = 0; i < ring.size() - 1; ++i) {
      auto pair = ring[i].toArray();
      if (pair.size() != 2 || !pair[0].isDouble() || !pair[1].isDouble())
        throw std::invalid_argument("invalid TFR position");
      QPointF p(pair[0].toDouble(), pair[1].toDouble());
      if (std::abs(p.x()) > 180 || std::abs(p.y()) > 90)
        throw std::invalid_argument("invalid TFR coordinates");
      if (rings.size() == 1) {
        if (i == 0) part.origin = p;
        part.latitude += p.y();
        part.sine += std::sin(math::toRadians(p.x()));
        part.cosine += std::cos(math::toRadians(p.x()));
        ++part.count;
      }
      // Local offsets keep small polygons precise and unwrap antimeridian
      // holes.
      points.push_back(
          {float(math::normalizeLongitude(p.x() - part.origin.x())),
           float(p.y() - part.origin.y())});
    }
    lines.addLineLoop(points);
  }
  if (rings.empty()) throw std::invalid_argument("empty TFR polygon");
  auto outline = std::make_shared<CmdBuffer>();
  lines.generateCommands(*outline);
  outline->cacheStaticLines();
  part.outline = outline;
  auto triangles = tessellate(rings);
  auto fill = [&](DrawMode mode) {
    auto buffer = std::make_shared<CmdBuffer>();
    triangles.generateCommands(*buffer, mode);
    return buffer;
  };
  part.fill = fill(DrawMode::StippleRestrictionArea);
  part.highFill = fill(DrawMode::StippleRestrictionAreaHighDPI);
  return part;
}
TfrResult fetch(qint64 ms) {
  QNetworkAccessManager network;
  QNetworkRequest request(tfrPlaybackUrl(ms));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::ManualRedirectPolicy);
  auto* reply = network.get(request);
  QEventLoop loop;
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  QObject::connect(reply, &QNetworkReply::readyRead, reply, [reply] {
    if (reply->bytesAvailable() > 64 * 1024 * 1024) reply->abort();
  });
  QTimer::singleShot(30000, reply, &QNetworkReply::abort);
  if (!reply->isFinished()) loop.exec();
  int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (code == 404) return decodeTfr({}, code, ms);
  if (reply->error() != QNetworkReply::NoError) return {};
  return decodeTfr(reply->readAll(), code, ms);
}
// Accessed only from the pane thread. One worker respects the server's
// single-reader limit. Dropping a pane's future detaches it from old seeks.
QFuture<TfrResult> requestAt(qint64 ms) {
  static QThreadPool pool;
  static QMap<qint64, QFuture<TfrResult>> requests;
  if (auto existing = requests.constFind(ms); existing != requests.cend()) {
    if (!existing->isFinished() ||
        existing->result().status != TfrResult::Failed)
      return *existing;
    requests.remove(ms);
  }
  // Never evict an in-flight job. Rapid seeks cannot grow the worker queue.
  if (requests.size() >= 6) {
    auto done =
        std::find_if(requests.begin(), requests.end(),
                     [](const auto& future) { return future.isFinished(); });
    if (done == requests.end())
      return QtFuture::makeReadyValueFuture(TfrResult{});
    requests.erase(done);
  }
  pool.setMaxThreadCount(1);
  auto future = QtConcurrent::run(&pool, fetch, ms);
  requests.insert(ms, future);
  return future;
}
}  // namespace
TfrState TfrSchedule::state(qint64 ms) const {
  if (indefinite) return TfrState::Active;
  for (const auto& [start, end] : intervals)
    if (start <= ms && ms < end) return TfrState::Active;
  return known ? TfrState::Inactive : TfrState::Unknown;
}
TfrResult decodeTfr(const QByteArray& data, int status, qint64 requested) {
  if (status == 404) return {TfrResult::Missing, {}};
  if (status != 200) return {};
  try {
    auto root = QJsonDocument::fromJson(data).object();
    auto s = root["snapshot"].toObject();
    auto geo = s["geojson"].toObject();
    auto features = geo["features"].toArray(), states = root["parts"].toArray();
    if (s["version"].toInt() != 1 || !root["stale"].isBool() ||
        geo["type"] != "FeatureCollection" || !geo["features"].isArray() ||
        !root["parts"].isArray() || features.size() != states.size() ||
        features.size() != s["featureCount"].toInt(-1))
      return {};
    auto observed = timestamp(s["lastSuccess"]);
    auto lifetime = 3000LL * s["pollSeconds"].toInt();
    if (observed > requested || lifetime <= 0) return {};
    if (root["stale"].toBool() || requested - observed > lifetime)
      return {TfrResult::Stale, {}};
    // Full nanosecond observation identity. The envelope's parts change at
    // each request, while the compiled polygon buffers belong to the snapshot.
    QMutexLocker lock(&snapshotMutex);
    auto key = s["lastSuccess"].toString();
    auto cached = cache.object(key);
    auto snapshot = std::make_shared<TfrSnapshot>();
    snapshot->observed = observed;
    snapshot->lifetime = lifetime;
    QMap<QString, int> offsets;
    bool unknown = false;
    for (int i = 0; i < features.size(); ++i) {
      auto feature = features[i].toObject();
      auto p = feature["properties"].toObject(),
           g = feature["geometry"].toObject();
      auto id = p["NOTAM_KEY"].toString();
      auto parts = states[i].toArray(),
           schedules = p["TFR_PART_SCHEDULES"].toArray();
      auto groups = g["coordinates"].toArray();
      if (g["type"] == "Polygon")
        groups = QJsonArray{groups};
      else if (g["type"] != "MultiPolygon")
        return {};
      if (id.isEmpty() || groups.empty() || groups.size() != parts.size() ||
          groups.size() != schedules.size())
        return {};
      auto& notice = snapshot->notices[id];
      notice.title = title(p);
      notice.artcc = p["ARTCC"].toString();
      auto areas = s["details"]
                       .toObject()
                       .value(id.section('-', 0, 0))
                       .toObject()
                       .value("areas")
                       .toArray();
      for (int j = 0; j < groups.size(); ++j) {
        if (!cached)
          notice.polygons.append(
              polygon(groups[j].toArray(), schedules[j].toObject(), areas));
        const auto& notices = cached ? (*cached)->notices : snapshot->notices;
        auto it = notices.constFind(id);
        int index = offsets[id]++;
        if (it == notices.cend() || index >= it->polygons.size()) return {};
        auto state = it->polygons[index].state(requested);
        if (parts[j] == "unknown")
          unknown = true;
        else if (parts[j] != "active" && parts[j] != "inactive")
          return {};
        if (parts[j] != (state == TfrState::Active     ? "active"
                         : state == TfrState::Inactive ? "inactive"
                                                       : "unknown"))
          return {};
      }
    }
    if (unknown && !cached)
      qWarning() << "TFR observation contains unknown polygon schedules" << key;
    if (cached) return {TfrResult::Ready, *cached};
    cache.insert(key, new std::shared_ptr<const TfrSnapshot>(snapshot));
    return {TfrResult::Ready, snapshot};
  } catch (const std::exception&) {
    return {};
  }
}
void TfrPlayback::seek() {
  pending_ = {};
  areas_.clear();
  snapshot_.reset();
  last_ = -1;
  nextFetch_ = 0;
  retry_ = QDeadlineTimer(0);
}
void TfrPlayback::update(qint64 ms) {
  static const Request request = requestAt;
  update(ms, request);
}
void TfrPlayback::update(qint64 ms, const Request& request) {
  if (ms < last_) seek();
  last_ = ms;
  if (pending_ && pending_->isFinished()) {
    auto result = pending_->result();
    pending_ = {};
    if (result.status == TfrResult::Failed) {
      retry_ = QDeadlineTimer(10000);
      nextFetch_ = ms;
      qWarning() << "TFR archive request failed";
    } else
      apply(result, ms);
  }
  if (!pending_ && ms >= nextFetch_ && retry_.hasExpired())
    pending_ = request(ms);
  if (snapshot_ && ms >= nextChange_) evaluate(ms);
}
void TfrPlayback::apply(TfrResult result, qint64 ms) {
  if (result.snapshot && result.snapshot == snapshot_) {
    nextFetch_ = ms + 30000;
    evaluate(ms);
    return;
  }
  snapshot_ = result.snapshot;
  areas_.clear();
  nextFetch_ = ms + 30000;
  if (!snapshot_) {
    qWarning() << "TFR archive"
               << (result.status == TfrResult::Missing ? "missing coverage"
                                                       : "stale snapshot");
    return;
  }
  // Recheck at the expected next collection, then poll for delayed uploads.
  auto expected = snapshot_->observed + snapshot_->lifetime / 3;
  if (expected > ms) nextFetch_ = expected;
  // Reserve slots for future polygons too. Visibility is keyed by the full
  // NOTAM identity, never by the recyclable system number.
  ids_.removeIf(
      [&](auto it) { return !snapshot_->notices.contains(it.key()); });
  QSet<int> used(ids_.cbegin(), ids_.cend());
  for (auto it = snapshot_->notices.cbegin(); it != snapshot_->notices.cend();
       ++it) {
    if (ids_.contains(it.key())) continue;
    int id = 101;
    while (used.contains(id)) ++id;
    if (id > 200) break;
    ids_.insert(it.key(), id);
    used.insert(id);
  }
  evaluate(ms);
}
void TfrPlayback::evaluate(qint64 ms) {
  areas_.clear();
  if (!snapshot_ || ms < snapshot_->observed ||
      ms - snapshot_->observed > snapshot_->lifetime) {
    snapshot_.reset();
    nextFetch_ = ms;
    return;
  }
  nextChange_ = snapshot_->observed + snapshot_->lifetime + 1;
  for (auto it = ids_.cbegin(); it != ids_.cend(); ++it) {
    const auto& notice = snapshot_->notices.constFind(it.key()).value();
    TfrArea area;
    double lat = 0, sine = 0, cosine = 0;
    int count = 0;
    std::optional<QString> range;
    bool consistent = true;
    auto trackBoundary = [&](const TfrSchedule& schedule) {
      for (const auto& [start, end] : schedule.intervals) {
        if (start > ms) nextChange_ = std::min(nextChange_, start);
        if (end > ms) nextChange_ = std::min(nextChange_, end);
      }
    };
    for (const auto& part : notice.polygons) {
      trackBoundary(part);
      if (part.state(ms) != TfrState::Active) continue;
      bool matched = false;
      for (const auto& band : part.bands) {
        trackBoundary(band);
        if (band.state(ms) != TfrState::Active) continue;
        matched = true;
        if (!range) range = band.text;
        if (*range != band.text) consistent = false;
      }
      if (!matched) consistent = false;
      area.polygons.append(&part);
      lat += part.latitude;
      sine += part.sine;
      cosine += part.cosine;
      count += part.count;
    }
    if (!count) continue;
    area.serial = "TFR/" + it.key();
    area.artcc = notice.artcc;
    area.text = {notice.title, it.key().section('-', 0, 0)};
    if (consistent && range && !range->isEmpty()) area.text[1] += " " + *range;
    area.label = {std::atan2(sine, cosine) * 180 / std::numbers::pi,
                  lat / count};
    areas_.insert(it.value(), area);
  }
}
}  // namespace stars
