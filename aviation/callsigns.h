#pragma once

#include <QStringList>
#include <QStringView>

namespace stars::aviation {

// Match a complete spoken operator name, without the flight number.
// Spacing can be ambiguous, so prefer the exact spelling and keep alternatives.
QStringList airlineDesignators(QStringView spoken);
QString airlineTelephony(QStringView designator);
// Includes FAA telephony-only assignments that have no identifier.
bool knownTelephony(QStringView spoken);

}  // namespace stars::aviation
