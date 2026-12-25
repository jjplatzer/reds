// Offline bridge to the same validated resources and decoders as playback.
// Receives times and operator phrases only. Never opens the review labels.
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>

#include "aviation/callsigns.h"
#include "aviation/procedures.h"
#include "net/adsbcache.h"
#include "net/adsbtrace.h"
#include "net/archive.h"
#include "net/track.h"
#include "util/resources.h"

namespace {
using namespace stars;
namespace adsb = net::adsb;
constexpr qint64 pad = 30000;

QPointF airport(const QString& site) {
  const auto data =
      util::readCompressedResource(":/resources/geo/apt.json.zst", 64 << 20);
  const auto list =
      QJsonDocument::fromJson(data).object()["airports"].toArray();
  for (const auto& item : list) {
    const auto a = item.toObject();
    if (a["icao_id"].toString() == site)
      return {a["longitude_deg"].toDouble(), a["latitude_deg"].toDouble()};
  }
  throw std::runtime_error("Unknown airport");
}

QJsonArray routes(const QString& site) {
  QJsonArray paths;
  for (const auto& branch : aviation::procedures().at(site)) {
    QJsonArray fixes;
    for (const auto& leg : branch.legs) {
      if (leg.missed) break;
      if (!leg.point || leg.fix.isEmpty()) continue;
      fixes.append(QJsonArray{leg.fix, leg.point->x(), leg.point->y()});
    }
    paths.append(QJsonObject{
        {"arrival", branch.kind == aviation::ProcedureBranch::Kind::Arrival},
        {"name", branch.procedure},
        {"transition", branch.transition},
        {"fixes", fixes}});
  }
  return paths;
}

struct Frame {
  qint64 ms;
  QMap<QString, QJsonObject> evidence;
};

struct Session {
  aviation::ProcedureLeg center;
  std::vector<Frame> frames;
  qint64 begin, end;
  void add(qint64 ms, const QString& flight, const QString& address,
           QPointF position, double track, const QString& source) {
    if (flight.isEmpty() || ms < begin || ms > end) return;
    const auto d = center.offset(position, 0);
    if (!d || std::hypot(d->alongNm, d->rightNm) > 80) return;
    // Keep distinct airframes even if they transmit the same identifier.
    const auto key = source + "/" + address + "/" + flight;
    auto it = std::ranges::lower_bound(frames, ms - pad, {}, &Frame::ms);
    for (; it != frames.end() && it->ms <= ms + pad; ++it) {
      const auto delta = ms - it->ms;
      auto& obj = it->evidence[key];
      if (!obj.isEmpty() &&
          std::abs(obj["delta"].toInteger()) <= std::abs(delta))
        continue;
      obj = {{"flight", flight}, {"address", address},  {"source", source},
             {"delta", delta},   {"lon", position.x()}, {"lat", position.y()},
             {"track", track}};
    }
  }

  void traces(const QDir& root) {
    const auto date = [](qint64 ms) {
      return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::utc()).date();
    };
    for (auto day = date(begin); day <= date(end); day = day.addDays(1)) {
      QFile index(root.filePath(adsb::indexKey(day)));
      if (!index.open(QIODevice::ReadOnly)) continue;
      const auto idx =
          adsb::decodeIndex(index.read(adsb::kCompressedLimit + 1), day);
      const QDir cached(root.filePath("traces/" + day.toString(Qt::ISODate) +
                                      "/" + idx.fingerprint));
      for (const auto& name :
           cached.entryList({"*.json.gz"}, QDir::Files | QDir::NoSymLinks)) {
        const auto hex = name.left(6);
        const auto* entry = idx.find(hex);
        if (!entry) continue;
        const auto key = idx.traceKey(*entry);
        if (key.section('/', -1) != name) continue;
        QFile file(root.filePath(key));
        if (!file.open(QIODevice::ReadOnly) || file.size() != entry->size)
          continue;
        try {
          const auto slice =
              adsb::decodeTrace(file.read(adsb::kCompressedLimit + 1), hex, day,
                                key, begin, end + 1);
          for (const auto& p : slice.points) {
            if (!p.hasPosition || p.ambiguous || (p.flags & 1) ||
                !p.identity[0] ||
                (p.source != adsb::Source::Adsb &&
                 p.source != adsb::Source::Adsr))
              continue;
            const auto track = p.motion.speed >= 300 && p.motion.track >= 0
                                   ? p.motion.track / 10.
                                   : -1.;
            add(p.timeMs, QString::fromLatin1(p.identity.data()), hex,
                p.position, track,
                p.source == adsb::Source::Adsb ? "ADS-B" : "ADS-R");
          }
        } catch (const std::runtime_error& e) {
          qWarning() << "Skipping cached trace" << hex << e.what();
        }
      }
    }
  }

  void tais(const QString& root, const QString& facility) {
    if (root.isEmpty()) return;
    const std::atomic_bool cancelled{false};
    for (qint64 t = begin / 300000 * 300; t <= end / 1000 + net::windowSeconds;
         t += net::windowSeconds) {
      const auto window =
          net::loadWindow({root, {}}, facility, t, {}, cancelled);
      if (!window) continue;
      for (const auto& delivery : window->events) {
        for (const auto& r : net::parseTrackReports(delivery.body, facility)) {
          if (!r.location || !r.plan || r.plan->deleted || r.plan->suspended ||
              r.pseudo || r.frozen || r.status == "drop" ||
              r.status.startsWith("coast") ||
              r.plan->indicators.testFlag(net::Indicator::Ambiguous))
            continue;
          double track = -1;
          if (r.velocity && r.speed >= 30)
            track =
                std::fmod(360 + std::atan2(r.velocity->x(), r.velocity->y()) *
                                    180 / std::numbers::pi,
                          360.);
          add(r.mrtMs, r.plan->acid,
              adsb::normalizeIcao(r.address).value_or("track-" + r.number),
              *r.location, track, "TAIS");
        }
      }
    }
  }
};

QJsonObject context(const QJsonObject& input) {
  const auto site = input["icao"].toString();
  if (site.size() != 4) throw std::runtime_error("Expected airport ICAO");
  Session s{};
  s.center.point = airport(site);
  for (const auto& time : input["times"].toArray()) {
    const auto ms = time.toInteger();
    if (ms < 1 || (!s.frames.empty() && ms < s.frames.back().ms) ||
        ms > 253402300000000LL)
      throw std::runtime_error("Invalid clip times");
    s.frames.push_back({ms, {}});
  }
  if (s.frames.empty() || s.frames.size() > 3000 ||
      s.frames.back().ms - s.frames.front().ms > 1800000)
    throw std::runtime_error("Expected one recording");
  s.begin = s.frames.front().ms - pad;
  s.end = s.frames.back().ms + pad;
  const auto root = input["adsb"].toString();
  if (!root.isEmpty()) s.traces(QDir(root));
  s.tais(input["tais"].toString(), input["facility"].toString());
  QJsonArray traffic;
  QJsonObject telephony;
  for (const auto& frame : s.frames) {
    QJsonArray observations;
    for (const auto& obj : frame.evidence) {
      observations.append(obj);
      const auto flight = obj["flight"].toString();
      qsizetype letters = 0;
      while (letters < flight.size() && flight[letters].isLetter()) ++letters;
      if (letters < 3 || letters == flight.size()) continue;
      const auto prefix = flight.left(letters);
      if (!telephony.contains(prefix))
        telephony[prefix] = aviation::airlineTelephony(prefix);
    }
    traffic.append(observations);
  }
  QJsonObject names;
  for (const auto& value : input["phrases"].toArray()) {
    const auto name = value.toString();
    if (aviation::knownTelephony(name))
      names[name] =
          QJsonArray::fromStringList(aviation::airlineDesignators(name));
  }
  return {{"traffic", traffic},
          {"operators", names},
          {"telephony", telephony},
          {"routes", routes(site)}};
}
}  // namespace

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  try {
    QFile file;
    if (!file.open(stdin, QIODevice::ReadOnly)) return 1;
    const auto request = QJsonDocument::fromJson(file.read(1 << 20)).object();
    const auto output =
        QJsonDocument(context(request)).toJson(QJsonDocument::Compact);
    return std::fwrite(output.constData(), 1, output.size(), stdout) ==
                   size_t(output.size())
               ? 0
               : 1;
  } catch (const std::exception& e) {
    qCritical() << e.what();
    return 1;
  }
}
