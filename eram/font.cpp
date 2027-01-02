#include "font.h"

#include <stdexcept>

namespace stars::eram {
Sizes parseFont(Face face, std::span<const std::uint8_t> bytes) {
  using renderer::detail::valid;
  renderer::detail::Reader reader(bytes);
  const unsigned first = face == Face::Text ? 0 : 1;
  const unsigned count = face == Face::Text ? 9 : face == Face::Geomap ? 4 : 1;
  Sizes result;
  for (unsigned i = 0; i < count; ++i) {
    const auto id = reader.u32();
    valid(id >= first && id < first + count && !result.contains(id));
    auto& font = result[id];
    font.lineHeight = reader.u32();
    font.atlasWidth = reader.u32();
    font.atlasHeight = reader.u32();
    valid(font.lineHeight > 0 && font.lineHeight <= 4096 &&
          font.atlasWidth > 0 && font.atlasWidth <= 4096 &&
          font.atlasHeight > 0 && font.atlasHeight <= 4096);
    font.height = font.lineHeight;
    const auto pixels = reader.bytes(font.atlasWidth * font.atlasHeight);
    font.pixels.assign(pixels.begin(), pixels.end());
    font.firstGlyph = face == Face::Text ? 32 : 0;
    font.glyphCount = reader.u32();
    valid(font.glyphCount > 0 &&
          font.glyphCount <= font.glyphs.size() - font.firstGlyph);
    std::array<bool, 256> seen{};
    for (unsigned j = 0; j < font.glyphCount; ++j) {
      const auto code = reader.u32();
      valid(font.glyph(code) && !seen[code]);
      seen[code] = true;
      auto& g = font.glyphs[code];
      g.width = reader.u32();
      g.height = reader.u32();
      g.x = reader.u32();
      g.offsetX = reader.i32();
      const auto bearingY = reader.i32();
      g.advance = reader.i32();
      valid(g.x <= font.atlasWidth && g.width <= font.atlasWidth - g.x &&
            g.height <= font.atlasHeight && g.offsetX >= -4096 &&
            g.offsetX <= 4096 && bearingY >= -4096 && bearingY <= 4096 &&
            g.advance >= 0 && g.advance <= 4096);
      // The source bearing is measured upward from the baseline.
      g.offsetY = static_cast<int>(font.lineHeight) - bearingY;
    }
    font.width = font.glyphs[font.firstGlyph].advance;
  }
  reader.end();
  return result;
}

BitmapFont::BitmapFont(renderer::Gpu& gpu, Face face,
                       std::span<const std::uint8_t> bytes)
    : gpu_(gpu), face_(face), sizes_(parseFont(face, bytes)) {}

BitmapFont::~BitmapFont() {
  for (auto texture : textures_) gpu_.remove(texture);
}

void BitmapFont::drawText(renderer::CmdBuffer& cb, unsigned id,
                          std::string_view text, renderer::PointVertex origin,
                          renderer::TextStyle style) {
  if (face_ != Face::Text) throw std::logic_error("Expected ERAM text face");
  builder_.reset();
  builder_.addText(size(id), text, origin, style);
  draw(cb, id);
}

void BitmapFont::drawSymbol(renderer::CmdBuffer& cb, unsigned id, unsigned code,
                            renderer::PointVertex origin,
                            renderer::TextStyle style) {
  if (face_ == Face::Text) throw std::logic_error("Expected ERAM symbol face");
  builder_.reset();
  builder_.addGlyph(size(id), code, origin, style);
  draw(cb, id);
}

void BitmapFont::draw(renderer::CmdBuffer& cb, unsigned id) {
  if (builder_.vertices.empty()) return;
  auto& texture = textures_.at(id);
  if (!texture) {
    const auto& f = size(id);
    texture = gpu_.texture(f.atlasWidth, f.atlasHeight,
                           SDL_GPU_TEXTUREFORMAT_R8_UNORM, f.pixels);
  }
  builder_.generateCommands(cb, texture);
}
}  // namespace stars::eram
