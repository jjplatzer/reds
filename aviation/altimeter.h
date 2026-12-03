#pragma once
#include <QMap>
#include <QString>

namespace stars::aviation {
// An absent station key means its archive request has not succeeded. A zero
// pressure means the archive contained no usable reading in the lookback.
struct Altimeter {
  int hundredths{};
  qint64 observed{};
};
using Altimeters = QMap<QString, Altimeter>;
}  // namespace stars::aviation
