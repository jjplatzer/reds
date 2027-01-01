#include <QXmlStreamReader>

#include "archive.h"

namespace stars::net {
namespace {
// Partial AT reports omit unchanged fields. Never carry speed or heading
// forward to manufacture a takeoff roll.
void fields(QXmlStreamReader& xml, SurfaceEvent& e, QString& origin,
            double& speed) {
  while (xml.readNextStartElement()) {
    const auto tag = xml.name();
    if (tag == u"flightId" || tag == u"flightInfo" || tag == u"movement" ||
        tag == u"enhancedData" || tag == u"status") {
      fields(xml, e, origin, speed);
    } else if (tag == u"gbs")
      e.onGround = xml.readElementText() == "1";
    else if (tag == u"stid")
      e.stid = xml.readElementText();
    else if (tag == u"sfdpsGufi")
      e.gufi = xml.readElementText();
    else if (tag == u"departureAirport")
      origin = xml.readElementText();
    else if (tag == u"aircraftId" || tag == u"callsign")
      e.acid = xml.readElementText().trimmed();
    else if (tag == u"mode3ACode")
      e.beacon = xml.readElementText();
    else if (tag == u"fix")
      e.fix = xml.readElementText();
    else if (tag == u"wake")
      e.wake = xml.readElementText();
    else if (tag == u"event")
      e.event = xml.readElementText();
    else if (tag == u"runway")
      e.runway = xml.readElementText();
    else if (tag == u"speed")
      speed = xml.readElementText().toDouble();
    else if (tag == u"heading") {
      bool ok = false;
      e.heading = xml.readElementText().toDouble(&ok);
      if (!ok || e.heading > 360) e.heading = -1;
    } else
      xml.skipCurrentElement();
  }
}
}  // namespace
void parseSurface(const Delivery& d, QList<SurfaceEvent>& events) {
  QXmlStreamReader xml(d.body);
  if (!xml.readNextStartElement()) return;
  const bool at = d.queue == "AT";
  if (xml.name() != (at ? u"asdexMsg" : u"SurfaceMovementEventMessage")) return;
  const auto start = events.size();
  do {
    if (at && !xml.readNextStartElement()) break;
    if (at && xml.name() != u"positionReport") {
      xml.skipCurrentElement();
      continue;
    }
    SurfaceEvent e;
    e.ns = d.receivedNs;
    QString origin;
    double speed = 0;
    fields(xml, e, origin, speed);
    if (e.stid.isEmpty()) continue;
    if (at) {
      if (speed < 30) e.heading = -1;
      if (origin != d.facility || e.gufi.isEmpty() || e.acid.isEmpty() ||
          e.acid == "UNKN") {
        if (e.heading < 0) continue;
        e.acid.clear();
      }
    } else if (origin != d.facility || e.gufi.isEmpty() ||
               (e.event != "runwayin" && e.event != "runwayout"))
      continue;
    events.append(std::move(e));
  } while (at);
  if (xml.hasError()) events.resize(start);
}
}  // namespace stars::net
