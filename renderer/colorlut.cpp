#include "colorlut.h"

#include <lcms2.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace stars::renderer {
namespace {
template <auto Release, typename Handle>
auto own(Handle handle) {
  if (!handle)
    throw std::runtime_error(
        "LittleCMS could not create color transform resource");
  auto release = [](Handle value) { Release(value); };
  return std::unique_ptr<std::remove_pointer_t<Handle>, decltype(release)>(
      handle, release);
}
auto profile(cmsContext ctx, ProfileBytes bytes) {
  if (bytes.size() > maxProfileBytes)
    throw std::runtime_error("ICC profile exceeds 16 MiB");
  if (!bytes.empty()) {
    if (bytes.size() < 128) throw std::runtime_error("Truncated ICC header");
    const auto length = (uint32_t(bytes[0]) << 24) |
                        (uint32_t(bytes[1]) << 16) | (uint32_t(bytes[2]) << 8) |
                        bytes[3];
    if (length < 128 || length > bytes.size())
      throw std::runtime_error("Invalid ICC profile length");
    if (bytes[8] != 2 && bytes[8] != 4)
      throw std::runtime_error("Expected ICC v2 or v4");
  }
  auto result = own<cmsCloseProfile>(
      bytes.empty()
          ? cmsCreate_sRGBProfileTHR(ctx)
          : cmsOpenProfileFromMemTHR(
                ctx, bytes.data(), static_cast<cmsUInt32Number>(bytes.size())));
  if (cmsGetColorSpace(result.get()) != cmsSigRgbData ||
      cmsGetDeviceClass(result.get()) != cmsSigDisplayClass)
    throw std::runtime_error("Expected an RGB display ICC profile");
  return result;
}
}  // namespace

std::string displayProfileName(ProfileBytes bytes, ProfileUse use) {
  auto p = profile(nullptr, bytes);
  // RGB/display headers alone do not guarantee usable colorant/TRC or LUT tags.
  auto xyz = own<cmsCloseProfile>(cmsCreateXYZProfile());
  const bool source = use == ProfileUse::Reference;
  auto probe = own<cmsDeleteTransform>(cmsCreateTransform(
      source ? p.get() : xyz.get(), source ? TYPE_RGB_FLT : TYPE_XYZ_FLT,
      source ? xyz.get() : p.get(), source ? TYPE_XYZ_FLT : TYPE_RGB_FLT,
      INTENT_RELATIVE_COLORIMETRIC, cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE));
  char text[512]{};
  cmsGetProfileInfoASCII(p.get(), cmsInfoDescription, "en", "US", text,
                         sizeof(text));
  text[sizeof(text) - 1] = 0;
  return *text ? text : "Unnamed RGB display";
}

namespace {
void transform(ProfileBytes source, ProfileBytes destination,
               bool preserveWhite, std::span<RGB> values, float blackFraction,
               bool bounded, bool linearOutput = false) {
  if (!(blackFraction >= 0 && blackFraction < 1))
    throw std::invalid_argument("Invalid reference black fraction");
  if (values.size() > UINT32_MAX)
    throw std::length_error("Color batch too large");
  auto ctx = own<cmsDeleteContext>(cmsCreateContext(nullptr, nullptr));
  cmsSetAdaptationStateTHR(ctx.get(), preserveWhite ? 0.0 : 1.0);
  auto src = profile(ctx.get(), source);
  auto dst = profile(ctx.get(), destination);
  if (linearOutput) {
    auto linear = own<cmsFreeToneCurve>(cmsBuildGamma(ctx.get(), 1.0));
    for (auto tag : {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag})
      if (!cmsWriteTag(dst.get(), tag, linear.get()))
        throw std::runtime_error("Cannot create linear presentation profile");
  }
  auto xyz = own<cmsCloseProfile>(cmsCreateXYZProfileTHR(ctx.get()));
  auto intent = preserveWhite ? INTENT_ABSOLUTE_COLORIMETRIC
                              : INTENT_RELATIVE_COLORIMETRIC;
  constexpr auto flags = cmsFLAGS_NOOPTIMIZE | cmsFLAGS_NOCACHE;
  auto toXyz = own<cmsDeleteTransform>(
      cmsCreateTransformTHR(ctx.get(), src.get(), TYPE_RGB_FLT, xyz.get(),
                            TYPE_XYZ_FLT, intent, flags));
  auto fromXyz = own<cmsDeleteTransform>(
      cmsCreateTransformTHR(ctx.get(), xyz.get(), TYPE_XYZ_FLT, dst.get(),
                            TYPE_RGB_FLT, intent, flags));
  RGB white{1, 1, 1}, pcs{};
  static_assert(sizeof(RGB) == 3 * sizeof(float));
  cmsDoTransform(toXyz.get(), &white, &pcs, 1);
  // Preserve hue at reference white by fitting its luminance to the
  // presentation gamut. For bounded LUT profiles LCMS may already clip.
  auto fits = [&](float scale) {
    RGB scaled{pcs.r * scale, pcs.g * scale, pcs.b * scale}, rgb{};
    cmsDoTransform(fromXyz.get(), &scaled, &rgb, 1);
    return std::max({rgb.r, rgb.g, rgb.b}) <= 1.00001f;
  };
  float scale = 1;
  if (preserveWhite && !fits(scale)) {
    float lo = 0, hi = 1;
    for (int i = 0; i < 24; ++i) {
      float mid = (lo + hi) * .5f;
      if (fits(mid))
        lo = mid;
      else
        hi = mid;
    }
    scale = lo;
  }
  cmsDoTransform(toXyz.get(), values.data(), values.data(),
                 static_cast<cmsUInt32Number>(values.size()));
  for (auto& c : values) {
    c.r = scale * std::lerp(c.r, pcs.r, blackFraction);
    c.g = scale * std::lerp(c.g, pcs.g, blackFraction);
    c.b = scale * std::lerp(c.b, pcs.b, blackFraction);
  }
  cmsDoTransform(fromXyz.get(), values.data(), values.data(),
                 static_cast<cmsUInt32Number>(values.size()));
  for (auto& c : values) {
    if (!(std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b)))
      throw std::runtime_error("Non-finite ICC transform");
    if (bounded)
      c = {std::clamp(c.r, 0.f, 1.f), std::clamp(c.g, 0.f, 1.f),
           std::clamp(c.b, 0.f, 1.f)};
  }
}
}  // namespace
void transformColors(ProfileBytes source, ProfileBytes destination,
                     bool preserveWhite, std::span<RGB> values,
                     float blackFraction) {
  transform(source, destination, preserveWhite, values, blackFraction, true);
}
ColorLut makeColorLut(ProfileBytes source, ProfileBytes destination,
                      bool preserveWhite, float blackFraction, bool fitted,
                      float opticalSpread) {
  if (!(opticalSpread >= 0 && opticalSpread <= maxOpticalSpread) ||
      (opticalSpread > 0 && !destination.empty()))
    throw std::invalid_argument("Invalid optical spread for sRGB presentation");
  const int n = fitted ? ColorLut::fittedSide : ColorLut::side;
  std::vector<RGB> values;
  values.reserve(n * n * n);
  for (int b = 0; b < n; ++b)
    for (int g = 0; g < n; ++g)
      for (int r = 0; r < n; ++r)
        values.push_back(
            {float(r) / (n - 1), float(g) / (n - 1), float(b) / (n - 1)});
  // Interpolate across sRGB gamut boundaries before the UNORM presentation
  // clamp.
  transform(source, destination, preserveWhite, values, blackFraction,
            opticalSpread == 0 && (!fitted || !destination.empty()),
            opticalSpread > 0);
  ColorLut lut;
  lut.dimension = n;
  lut.opticalSpread = opticalSpread;
  lut.texels.reserve(values.size());
  for (auto c : values) lut.texels.push_back(c.rgba());
  return lut;
}
}  // namespace stars::renderer
