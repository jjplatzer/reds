// Offline comparison of direct LCMS and the sampled half-float GPU LUT.

#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>

#include "../../renderer/colorlut.h"

using namespace stars::renderer;
int main(int argc, char** argv) {
  if (argc != 3 && argc != 4) return 1;
  std::ifstream input(argv[1], std::ios::binary);
  if (!input) return 1;
  std::vector<uint8_t> profile{std::istreambuf_iterator<char>(input), {}};
  const float black = std::stof(argv[2]);
  auto lut = makeColorLut(profile, {}, true, black, argc == 4);
  std::vector<RGB> signals;
  RGB c;
  while (std::cin >> c.r >> c.g >> c.b) signals.push_back(c);
  transformColors(profile, {}, true, signals, black);
  std::cout << std::setprecision(9);
  for (const auto& d : signals)
    std::cout << d.r << ' ' << d.g << ' ' << d.b << '\n';
  for (const auto& t : lut.texels)
    std::cout << t.r << ' ' << t.g << ' ' << t.b << '\n';
}
