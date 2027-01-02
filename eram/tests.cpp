#include <fstream>
#include <iostream>
#include <stdexcept>

#include "font.h"

namespace {
using stars::eram::Face;
using stars::eram::parseFont;

void check(bool ok) {
  if (!ok) throw std::runtime_error("ERAM font check failed");
}
std::vector<std::uint8_t> read(const char* name) {
  std::ifstream input(
      std::filesystem::path(STARS_RESOURCES) / "bmp/eram" / name,
      std::ios::binary);
  check(input.good());
  return {std::istreambuf_iterator<char>(input), {}};
}
void rejects(std::span<const std::uint8_t> data) {
  try {
    parseFont(Face::Position, data);
  } catch (const std::runtime_error&) {
    return;
  }
  throw std::runtime_error("Malformed ERAM font accepted");
}
void test() {
  const auto text = parseFont(Face::Text, read("EramText.bin"));
  constexpr unsigned heights[] = {8, 9, 11, 13, 15, 17, 22, 26, 33};
  unsigned glyphs = 0;
  for (unsigned i = 0; i < 9; ++i) {
    const auto& f = text.at(i);
    check(f.lineHeight == heights[i] && f.glyph('0') && !f.glyph(31));
    glyphs += f.glyphCount;
  }
  check(glyphs == 713 && !text.at(8).glyph('A'));
  const auto& f = text.at(1);
  check(f.measure("ZLA\n24").x == 28 && f.measure("ZLA\n24").y == 18);
  stars::renderer::TextBuilder builder;
  builder.addText(f, "A\n1\xc2\x89", {2, 3});
  check(builder.vertices.size() == 12 && builder.vertices[4].y == 12 &&
        builder.vertices[8].x == 12);
  const auto maps = parseFont(Face::Geomap, read("EramGeomapSymbols.bin"));
  check(maps.at(4).glyphCount == 18 && maps.at(1).glyphCount == 16);
  check(
      parseFont(Face::Target, read("EramTargetSymbols.bin")).at(1).glyphCount ==
      9);
  auto bytes = read("EramPositionSymbols.bin");
  check(parseFont(Face::Position, bytes).at(1).glyphCount == 4);
  for (unsigned cut : {0, 15, 16, 735, 851})
    rejects(std::span(bytes).first(cut));
  // Size ID, atlas dimensions, count, duplicate code and out-of-bounds offset.
  for (unsigned offset : {0, 8, 12, 736, 740, 752}) {
    auto bad = bytes;
    bad.at(offset) = offset == 740 ? 1 : 255;
    rejects(bad);
  }
  bytes.push_back(0);
  rejects(bytes);
}
}  // namespace
int main() {
  try {
    test();
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
