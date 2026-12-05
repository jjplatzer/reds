// Generates the bundled experimental reference. Usage: barco output.icc
#include <lcms2.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
  const bool fitted = argc == 3 && std::string_view(argv[2]) == "--fitted";
  if (argc != 2 && !fitted) return 1;
  constexpr cmsCIExyY white{0.29902, 0.31485, 1};
  constexpr cmsCIExyYTRIPLE primaries{
      {0.640, 0.330, 1}, {0.300, 0.600, 1}, {0.150, 0.060, 1}};
  // cmd/barco/fit.py, fixed shared gamma model.
  constexpr cmsCIExyYTRIPLE fittedPrimaries{{0.556985564, 0.386105680, 1},
                                            {0.320272530, 0.550783890, 1},
                                            {0.165570135, 0.146571297, 1}};
  auto* curve = cmsBuildGamma(nullptr, 2.2);
  if (!curve) return 1;
  cmsToneCurve* curves[]{curve, curve, curve};
  auto profile = cmsCreateRGBProfile(
      &white, fitted ? &fittedPrimaries : &primaries, curves);
  cmsFreeToneCurve(curve);
  if (!profile) return 1;
  auto* name = cmsMLUalloc(nullptr, 1);
  const cmsCIEXYZ luminance{0, 150, 0};
  cmsUInt32Number size = 0;
  bool ok = name &&
            cmsMLUsetASCII(name, "en", "US",
                           fitted ? "Barco ISIS MDP-471 (FAA 2008 Fitted)"
                                  : "Barco ISIS MDP-471 (Experimental)") &&
            cmsWriteTag(profile, cmsSigProfileDescriptionTag, name) &&
            cmsWriteTag(profile, cmsSigLuminanceTag, &luminance) &&
            cmsSaveProfileToMem(profile, nullptr, &size);
  cmsMLUfree(name);
  std::vector<std::uint8_t> bytes(size);
  ok = ok && cmsSaveProfileToMem(profile, bytes.data(), &size);
  cmsCloseProfile(profile);
  if (!ok || size < 128) return 1;
  // ICC dateTimeNumber (UTC). LittleCMS otherwise embeds the build time.
  constexpr std::array<std::uint8_t, 12> date{7, 208, 0, 1, 0, 1,
                                              0, 0,   0, 0, 0, 0};
  std::copy(date.begin(), date.end(), bytes.begin() + 24);
  std::ofstream output(argv[1], std::ios::binary);
  output.write(reinterpret_cast<const char*>(bytes.data()), size);
  output.close();
  return output.fail();
}
