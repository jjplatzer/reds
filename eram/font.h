#pragma once

#include <map>

#include "../renderer/font.h"
#include "../renderer/gpu.h"

namespace stars::eram {
enum class Face { Text, Geomap, Position, Target };
using Sizes = std::map<unsigned, renderer::FontSize>;

// CRC uses zero-based text sizes but one-based symbol sizes.
Sizes parseFont(Face face, std::span<const std::uint8_t> bytes);

// One face per GPU. Keep it alive until its commands have been submitted.
// Text and symbol locations are the top left of the line, in screen pixels.
class BitmapFont {
 public:
  BitmapFont(renderer::Gpu& gpu, Face face,
             std::span<const std::uint8_t> bytes);
  ~BitmapFont();
  BitmapFont(const BitmapFont&) = delete;
  BitmapFont& operator=(const BitmapFont&) = delete;

  const renderer::FontSize& size(unsigned id) const { return sizes_.at(id); }
  void drawText(renderer::CmdBuffer& cb, unsigned id, std::string_view text,
                renderer::PointVertex origin, renderer::TextStyle style = {});
  void drawSymbol(renderer::CmdBuffer& cb, unsigned id, unsigned code,
                  renderer::PointVertex origin, renderer::TextStyle style = {});

 private:
  void draw(renderer::CmdBuffer& cb, unsigned id);
  renderer::Gpu& gpu_;
  Face face_;
  Sizes sizes_;
  std::array<renderer::TextureID, 9> textures_{};
  renderer::TextBuilder builder_;
};

// Load a face from the desktop application's embedded resources.
BitmapFont loadFont(renderer::Gpu& gpu, Face face);
}  // namespace stars::eram
