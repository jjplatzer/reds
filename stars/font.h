#pragma once
#include <QRect>
#include <QStringView>

#include "../renderer/font.h"
#include "../renderer/gpu.h"

namespace stars {
// STARS font selection and REDS-compatible atlas layout. Set B is the default.
renderer::FontSize loadFont(bool setB = true, unsigned size = 1);
struct Fonts {
  std::array<renderer::FontSize, 6> sizes;
  std::array<renderer::TextureID, 6> textures{};
  std::array<renderer::FontSize, 6> outlines;
  std::array<renderer::TextureID, 6> outlineTextures{};
  const std::string_view hollowAdsGlyph;
  explicit Fonts(bool setB = true);
  static const renderer::FontSize& trackMasks();
  renderer::TextureID trackTexture{};
  void upload(renderer::Gpu& gpu);
  QPoint positionSymbolOffset(unsigned size, QStringView symbol) const;

 private:
  std::array<std::array<QRect, 256>, 6> inkBounds_;
};
}  // namespace stars
