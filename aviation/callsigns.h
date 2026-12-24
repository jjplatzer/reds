#pragma once

#include <QStringList>
#include <QStringView>

namespace stars::aviation {

// Match a complete spoken operator name, without the flight number.
// Spacing can be ambiguous, so prefer the exact spelling and keep alternatives.
QStringList airlineDesignators(QStringView spoken);
QString airlineTelephony(QStringView designator);

}  // namespace stars::aviation
