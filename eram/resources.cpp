#include "../util/resources.h"

#include <stdexcept>

#include "font.h"

namespace stars::eram {
namespace {
QString filename(Face face) {
  switch (face) {
    case Face::Text:
      return QStringLiteral("EramText.bin");
    case Face::Geomap:
      return QStringLiteral("EramGeomapSymbols.bin");
    case Face::Position:
      return QStringLiteral("EramPositionSymbols.bin");
    case Face::Target:
      return QStringLiteral("EramTargetSymbols.bin");
  }
  throw std::invalid_argument("Unknown ERAM face");
}
}  // namespace

BitmapFont loadFont(renderer::Gpu& gpu, Face face) {
  const auto data = util::readResource(QStringLiteral(":/resources/bmp/eram/") +
                                       filename(face));
  return BitmapFont(gpu, face,
                    {reinterpret_cast<const std::uint8_t*>(data.constData()),
                     static_cast<std::size_t>(data.size())});
}
}  // namespace stars::eram
