#include <lcms2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

#include "colorlut.h"

using namespace stars::renderer;
namespace {
void near(double actual, double expected, double tolerance) {
  if (!(std::abs(actual - expected) <= tolerance))
    throw std::runtime_error("color value outside tolerance");
}
double linear(double v) {
  return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}
void white(RGBA c, double x, double y) {
  double r = linear(c.r), g = linear(c.g), b = linear(c.b);
  double X = .4124564 * r + .3575761 * g + .1804375 * b;
  double Y = .2126729 * r + .7151522 * g + .072175 * b;
  double Z = .0193339 * r + .119192 * g + .9503041 * b;
  near(X / (X + Y + Z), x, .0001);
  near(Y / (X + Y + Z), y, .0001);
}
std::vector<uint8_t> serialize(cmsHPROFILE p) {
  cmsUInt32Number n{};
  if (!cmsSaveProfileToMem(p, nullptr, &n))
    throw std::runtime_error("ICC sizing failed");
  std::vector<uint8_t> data(n);
  if (!cmsSaveProfileToMem(p, data.data(), &n))
    throw std::runtime_error("ICC serialization failed");
  cmsCloseProfile(p);
  return data;
}
void rejects(const std::vector<uint8_t>& data) {
  try {
    makeColorLut(data, {}, true);
  } catch (const std::runtime_error&) {
    return;
  }
  throw std::runtime_error("Accepted invalid RGB profile");
}
void profileTypes() {
  for (double version : {2.1, 4.3}) {
    auto p = cmsCreate_sRGBProfile();
    if (version < 4) {
      std::array<cmsUInt16Number, 256> entries{};
      for (size_t i = 0; i < entries.size(); ++i)
        entries[i] = std::lround(65535 * std::pow(i / 255., 2.2));
      auto* curve =
          cmsBuildTabulatedToneCurve16(nullptr, entries.size(), entries.data());
      for (auto tag : {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag})
        if (!cmsWriteTag(p, tag, curve))
          throw std::runtime_error("ICC fixture curve");
      cmsFreeToneCurve(curve);
    }
    cmsSetProfileVersion(p, version);
    auto data = serialize(p);
    auto lut = makeColorLut(data, data, false);
    near(lut.texels[lut.texels.size() / 2].r, .5, .001);
  }
  rejects(serialize(cmsCreateLab4Profile(nullptr)));
  rejects(std::vector<uint8_t>(maxProfileBytes + 1));
}
}  // namespace
int main() {
  std::ifstream input(BARCO_PROFILE, std::ios::binary);
  std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(input), {}};
  if (displayProfileName(bytes) != "Barco ISIS MDP-471 (Experimental)")
    return 1;
  for (bool preserve : {true, false}) {
    auto lut = makeColorLut(bytes, {}, preserve);
    constexpr int n = ColorLut::side;
    if (lut.texels.size() != n * n * n) return 1;
    auto w = lut.texels.back();
    white(w, preserve ? .29902 : .3127, preserve ? .31485 : .3290);
    for (int i = 0; i < n; ++i) {
      auto c = lut.texels[i * (n * n + n + 1)];
      double factor = std::pow(double(i) / (n - 1), 2.2);
      near(linear(c.r), linear(w.r) * factor, .0002);
      near(linear(c.g), linear(w.g) * factor, .0002);
      near(linear(c.b), linear(w.b) * factor, .0002);
    }
  }
  std::ifstream fittedFile(FITTED_PROFILE, std::ios::binary);
  std::vector<uint8_t> fitted{std::istreambuf_iterator<char>(fittedFile), {}};
  for (bool preserve : {true, false}) {
    const auto old = makeColorLut(bytes, {}, preserve).texels.back();
    const auto ideal = makeColorLut(fitted, {}, preserve);
    const auto lcd = makeColorLut(fitted, {}, preserve, 1.f / 550, true);
    double previous = -1;
    for (int i = 0; i < lcd.dimension; i++) {
      auto index = i * (1 + lcd.dimension + lcd.dimension * lcd.dimension);
      auto c = lcd.texels[index];
      white(c, preserve ? .29902 : .3127, preserve ? .31485 : .3290);
      const auto fraction =
          1. / 550 +
          (1 - 1. / 550) * std::pow(double(i) / (lcd.dimension - 1), 2.2);
      near(linear(c.g) / linear(old.g), fraction, .0002);
      if (linear(c.g) <= previous) return 1;
      previous = linear(c.g);
    }
    const auto end = lcd.texels.back();
    near(end.r, old.r, .0001);
    near(end.g, old.g, .0001);
    near(end.b, old.b, .0001);
    near(end.g, ideal.texels.back().g, 1e-6);
    near(ideal.texels.front().g, 0, 1e-6);
  }
  try {
    makeColorLut(fitted, {}, true, 1.f);
    return 1;
  } catch (const std::invalid_argument&) {
  }
  auto identity = makeColorLut({}, {}, true);
  constexpr int n = ColorLut::side;
  for (int b = 0; b < n; ++b)
    for (int g = 0; g < n; ++g)
      for (int r = 0; r < n; ++r) {
        auto c = identity.texels[(b * n + g) * n + r];
        near(c.r, double(r) / (n - 1), .0001);
        near(c.g, double(g) / (n - 1), .0001);
        near(c.b, double(b) / (n - 1), .0001);
      }
  profileTypes();
  bytes.resize(31);
  try {
    makeColorLut(bytes, {}, true);
  } catch (const std::runtime_error&) {
    return 0;
  }
  return 1;
}
