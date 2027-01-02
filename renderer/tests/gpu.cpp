#include "gpu.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <lcms2.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

#include "../../eram/font.h"
#include "../../stars/colors.h"
#include "builders.h"
#include "cursor.h"
#include "font.h"
#include "tess.h"
#include "window.h"

using namespace stars::renderer;
void require(bool ok, const char* operation) {
  if (!ok)
    throw std::runtime_error(std::string(operation) + ": " + SDL_GetError());
}
struct Target {
  SDL_GPUDevice* device;
  SDL_GPUTextureFormat format;
  SDL_GPUTexture* texture{};
  SDL_GPUTransferBuffer* transfer{};
  explicit Target(SDL_GPUDevice* d,
                  SDL_GPUTextureFormat f = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)
      : device(d), format(f) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = 64;
    info.height = 64;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    texture = SDL_CreateGPUTexture(device, &info);
    require(texture, "create target");
    SDL_GPUTransferBufferCreateInfo buffer{};
    buffer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    buffer.size = 64 * 64 * 4;
    transfer = SDL_CreateGPUTransferBuffer(device, &buffer);
    if (!transfer) {
      SDL_ReleaseGPUTexture(device, texture);
      require(false, "create readback");
    }
  }
  ~Target() {
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    SDL_ReleaseGPUTexture(device, texture);
  }
  std::array<std::uint8_t, 64 * 64 * 4> draw(Gpu& gpu, const auto& cb,
                                             bool managed = false,
                                             PointVertex scale = {1, 1}) {
    auto* command = SDL_AcquireGPUCommandBuffer(device);
    require(command, "acquire commands");
    try {
      auto frame = gpu.prepare(cb, 64, 64);
      if (managed)
        gpu.encodeColor(command, texture, 64, 64, frame, scale);
      else
        gpu.encode(command, texture, format, 64, 64, frame);
    } catch (...) {
      SDL_CancelGPUCommandBuffer(command);
      throw;
    }
    auto* copy = SDL_BeginGPUCopyPass(command);
    require(copy, "begin readback");
    SDL_GPUTextureRegion source{};
    source.texture = texture;
    source.w = 64;
    source.h = 64;
    source.d = 1;
    SDL_GPUTextureTransferInfo destination{};
    destination.transfer_buffer = transfer;
    destination.pixels_per_row = 64;
    destination.rows_per_layer = 64;
    SDL_DownloadFromGPUTexture(copy, &source, &destination);
    SDL_EndGPUCopyPass(copy);
    auto* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    require(fence, "submit commands");
    bool waited = SDL_WaitForGPUFences(device, true, &fence, 1);
    SDL_ReleaseGPUFence(device, fence);
    require(waited, "wait for render");
    auto* data = static_cast<const std::uint8_t*>(
        SDL_MapGPUTransferBuffer(device, transfer, false));
    require(data, "map readback");
    std::array<std::uint8_t, 64 * 64 * 4> result;
    std::copy_n(data, result.size(), result.begin());
    SDL_UnmapGPUTransferBuffer(device, transfer);
    return result;
  }
};
void pixel(const auto& image, int x, int y, std::array<int, 4> expected,
           int tolerance = 0) {
  for (int c = 0; c < 4; ++c)
    if (std::abs(int(image[(y * 64 + x) * 4 + c]) - expected[c]) > tolerance)
      throw std::runtime_error("pixel mismatch at " + std::to_string(x) + "," +
                               std::to_string(y) + " channel " +
                               std::to_string(c) + ": " +
                               std::to_string(image[(y * 64 + x) * 4 + c]) +
                               " expected " + std::to_string(expected[c]));
}
void quad(CmdBuffer& cb, float x0, float y0, float x1, float y1,
          DrawMode mode = DrawMode::Solid) {
  TrianglesBuilder b;
  b.addQuad({x0, y0}, {x1, y0}, {x1, y1}, {x0, y1});
  b.generateCommands(cb, mode);
}
void colorAccuracy(Gpu& gpu, Target& target, bool fitted,
                   bool constrained = false) {
  constexpr int count = 64 * 64;
  std::vector<RGB> samples;
  for (const auto& palette :
       {stars::colors::tcw, stars::colors::tdw, stars::colors::dod}) {
    // All members, including nested array elements, are RGB triples.
    auto entries =
        std::bit_cast<std::array<RGB, sizeof(palette) / sizeof(RGB)>>(palette);
    for (auto color : entries)
      for (int brightness : {0, 5, 20, 50, 100})
        samples.push_back(stars::colors::brightness(color, brightness));
  }
  for (int b = 0; b < 16; ++b)
    for (int g = 0; g < 16; ++g)
      for (int r = 0; r < 16; ++r)
        samples.push_back(rgb8(r * 17, g * 17, b * 17));
  std::ifstream in(std::filesystem::path(STARS_RESOURCES) /
                       (constrained ? "profiles/barco471constrained.icc"
                        : fitted    ? "profiles/barco471fitted.icc"
                                    : "profiles/barco471.icc"),
                   std::ios::binary);
  std::vector<uint8_t> profile{std::istreambuf_iterator<char>(in), {}};
  require(!profile.empty(), "load reference");
  const float black = fitted ? 1.f / 550 : 0.f;
  gpu.setColorLut(makeColorLut(profile, {}, true, black, fitted),
                  target.format);
  double sum = 0, worst = 0, darkSum = 0, darkWorst = 0, maxDelta = 0;
  size_t darkCount = 0;
  auto srgb = cmsCreate_sRGBProfile();
  auto lab = cmsCreateLab4Profile(nullptr);
  auto toLab = cmsCreateTransform(srgb, TYPE_RGB_FLT, lab, TYPE_Lab_DBL,
                                  INTENT_RELATIVE_COLORIMETRIC, 0);
  require(toLab, "create Lab reference");
  for (size_t offset = 0; offset < samples.size(); offset += count) {
    std::vector<uint8_t> raw(count * 4, 255);
    auto n = std::min<size_t>(count, samples.size() - offset);
    std::vector<RGB> direct(n);
    for (size_t i = 0; i < n; ++i) {
      auto c = samples[i + offset];
      int k = 0;
      for (float v : {c.r, c.g, c.b}) raw[4 * i + k++] = std::lround(255 * v);
      direct[i] = rgb8(raw[4 * i], raw[4 * i + 1], raw[4 * i + 2]);
    }
    transformColors(profile, {}, true, direct, black);
    auto texture = gpu.texture(64, 64, target.format, raw);
    CmdBuffer cb;
    cb.clearRGB({});
    cb.loadProjectionMatrix(screenOrtho(64, 64));
    cb.setRGB({1, 1, 1});
    TexturedTrianglesBuilder quad;
    quad.addQuad({0, 0}, {0, 0}, {64, 0}, {1, 0}, {64, 64}, {1, 1}, {0, 64},
                 {0, 1});
    quad.generateCommands(cb, texture);
    auto actual = target.draw(gpu, cb, true);
    gpu.remove(texture);
    for (size_t i = 0; i < n; ++i) {
      auto expected = direct[i];
      auto measured = rgb8(actual[i * 4], actual[i * 4 + 1], actual[i * 4 + 2]);
      cmsCIELab a{}, b{};
      cmsDoTransform(toLab, &expected, &a, 1);
      cmsDoTransform(toLab, &measured, &b, 1);
      maxDelta = std::max(maxDelta, cmsCIE2000DeltaE(&a, &b, 1, 1, 1));
      bool dark = std::max({raw[4 * i], raw[4 * i + 1], raw[4 * i + 2]}) <= 64;
      for (auto err : {expected.r - measured.r, expected.g - measured.g,
                       expected.b - measured.b}) {
        double e = 255. * std::abs(err);
        sum += e;
        worst = std::max(worst, e);
        if (dark) {
          ++darkCount;
          darkSum += e;
          darkWorst = std::max(darkWorst, e);
        }
      }
    }
  }
  cmsDeleteTransform(toLab);
  cmsCloseProfile(srgb);
  cmsCloseProfile(lab);
  std::cout << "Color samples " << samples.size() << ", 8-bit channel mean/max "
            << sum / (3 * samples.size()) << "/" << worst << ", dark mean/max "
            << darkSum / darkCount << "/" << darkWorst << ", peak CIEDE2000 "
            << maxDelta << "\n";
  require(worst <= 2 && maxDelta <= 1.5, "Barco LUT accuracy");
  gpu.clearColorLut();
}
void colorCost(SDL_GPUDevice* device, Gpu& gpu) {
  constexpr int size = 2048;
  SDL_GPUTextureCreateInfo desc{};
  desc.type = SDL_GPU_TEXTURETYPE_2D;
  desc.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  desc.width = desc.height = size;
  desc.layer_count_or_depth = desc.num_levels = 1;
  desc.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  auto* dst = SDL_CreateGPUTexture(device, &desc);
  require(dst, "benchmark target");
  CmdBuffer cb;
  cb.clearRGB({0, .15f, .25f});
  cb.loadProjectionMatrix(screenOrtho(size, size));
  cb.setRGB({1, 1, 1});
  quad(cb, 100, 100, 800, 400);
  auto frame = gpu.prepare(cb, size, size);
  auto batch = [&](bool enabled, int frames) {
    auto start = SDL_GetTicksNS();
    for (int i = 0; i < frames; ++i) {
      auto* cmds = SDL_AcquireGPUCommandBuffer(device);
      require(cmds, "benchmark commands");
      if (enabled)
        gpu.encodeColor(cmds, dst, size, size, frame);
      else
        gpu.encode(cmds, dst, desc.format, size, size, frame);
      require(SDL_SubmitGPUCommandBuffer(cmds), "benchmark submit");
    }
    require(SDL_WaitForGPUIdle(device), "benchmark wait");
    return double(SDL_GetTicksNS() - start) / 1e6 / frames;
  };
  auto lut = makeColorLut({}, {}, true);
  gpu.setColorLut(lut, desc.format);
  batch(false, 5);
  batch(true, 5);
  std::array<double, 5> raw{}, managed{};
  for (int i = 0; i < 5; ++i) {
    raw[i] = batch(false, 25);
    managed[i] = batch(true, 25);
  }
  std::ranges::sort(raw);
  std::ranges::sort(managed);
  std::cout << "2048-square offscreen ms/frame, median of 5 batches: raw "
            << raw[2] << ", managed " << managed[2] << "\n";
  gpu.clearColorLut();
  SDL_ReleaseGPUTexture(device, dst);
}
void testEram(Gpu& gpu, Target& target) {
  using stars::eram::Face;
  struct Sample {
    Face face;
    const char* file;
    unsigned first, last;
  };
  for (const auto& sample :
       {Sample{Face::Text, "EramText.bin", 0, 8},
        Sample{Face::Geomap, "EramGeomapSymbols.bin", 1, 4},
        Sample{Face::Target, "EramTargetSymbols.bin", 1, 1},
        Sample{Face::Position, "EramPositionSymbols.bin", 1, 1}}) {
#ifdef ERAM_EMBEDDED_FONTS
    auto font = stars::eram::loadFont(gpu, sample.face);
#else
    std::ifstream input(
        std::filesystem::path(STARS_RESOURCES) / "bmp/eram" / sample.file,
        std::ios::binary);
    std::vector<std::uint8_t> data(std::istreambuf_iterator<char>(input), {});
    stars::eram::BitmapFont font(gpu, sample.face, data);
#endif
    for (unsigned id = sample.first; id <= sample.last; ++id) {
      const auto& f = font.size(id);
      // Exercise every control-code symbol and each text atlas.
      unsigned count = sample.face == Face::Text ? 1 : f.glyphCount;
      for (unsigned code = 0; code < count; ++code) {
        CmdBuffer cb;
        cb.clearRGB({0, 0, 0});
        cb.loadProjectionMatrix(screenOrtho(64, 64));
        TextStyle green{{0, 1, 0, 1}};
        if (sample.face == Face::Text)
          font.drawText(cb, id, "42", {3, 5}, green);
        else
          font.drawSymbol(cb, id, code, {3, 5}, green);
        auto image = target.draw(gpu, cb);
        std::array<std::uint8_t, 4096> expected{};
        unsigned pen = 3;
        const auto mask = [&](unsigned c) {
          const auto& g = f.glyphs.at(c);
          for (unsigned y = 0; y < g.height; ++y)
            for (unsigned x = 0; x < g.width; ++x)
              expected.at((y + 5) * 64 + pen + x) =
                  f.pixels.at(y * f.atlasWidth + g.x + x);
          pen += g.advance;
        };
        if (sample.face == Face::Text) {
          mask('4');
          mask('2');
        } else
          mask(code);
        for (int y = 0; y < 64; ++y)
          for (int x = 0; x < 64; ++x)
            pixel(image, x, y, {0, expected[y * 64 + x], 0, 255});
      }
    }
  }
  std::cout << "ERAM text and symbols verified across 15 atlases\n";
}
void test(SDL_GPUDevice* device) {
  Gpu gpu(device);
  Target target(device);
  colorAccuracy(gpu, target, false);
  colorAccuracy(gpu, target, true);
  colorAccuracy(gpu, target, true, true);
  for (float a : {.005f, .04f, .5f}) {
    auto linear = makeColorLut({}, {}, false, 0, false, a);
    // An over-range red primary must still contribute to its neighbors.
    for (auto& texel : linear.texels) texel.r *= 2;
    gpu.setColorLut(linear, target.format);
    CmdBuffer impulse;
    impulse.clearRGB({0, 0, 0});
    impulse.loadProjectionMatrix(screenOrtho(64, 64));
    impulse.setRGB({1, .5f, 0});
    quad(impulse, 32, 32, 33, 33);
    for (float scale : {1.f, 1.5f, 2.f}) {
      auto image = target.draw(gpu, impulse, true, {scale, scale});
      for (int y = -3; y <= 3; ++y)
        for (int x = -3; x <= 3; ++x) {
          auto k = [&](int d) {
            if (d == 0) return 1 - 2 * a;
            return a * std::max(0.f, 1.f - std::abs(std::abs(d) - scale));
          };
          const float w = k(x) * k(y);
          auto encode = [](double v) {
            return int(std::round(
                255 * (v <= .0031308 ? 12.92 * v
                                     : 1.055 * std::pow(v, 1 / 2.4) - .055)));
          };
          pixel(image, 32 + x, 32 + y,
                {encode(std::min(1.f, 2 * w)), encode(.21586 * w), 0, 255}, 1);
        }
    }
  }
  gpu.clearColorLut();
  colorCost(device, gpu);
  CmdBuffer cb;
  cb.clear({1, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  cb.setRGB({0, 1, 0});
  quad(cb, 0, 0, 32, 32);
  cb.viewport({32, 0, 32, 32});
  cb.loadProjectionMatrix(screenOrtho(32, 32));
  cb.setRGB({1, 1, 0});
  quad(cb, 0, 0, 32, 32);
  cb.scissor({8, 8, 8, 8});
  cb.clear({0, 0, 1, 1});
  auto image = target.draw(gpu, cb);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      std::array<int, 4> expected{255, 0, 0, 255};
      if (x < 32 && y < 32) expected = {0, 255, 0, 255};
      if (x >= 32 && y >= 32) expected = {255, 255, 0, 255};
      if (x >= 8 && x < 16 && y >= 48 && y < 56) expected = {0, 0, 255, 255};
      pixel(image, x, y, expected);
    }
  // A deliberate RGB channel rotation detects a flipped screen, swizzled
  // volume axes, and a missing postprocess even on an sRGB display.
  auto lut = makeColorLut({}, {}, true);
  for (auto& c : lut.texels) c = {c.b, c.r, c.g, 1};
  gpu.setColorLut(lut, target.format);
  auto corrected = target.draw(gpu, cb, true);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      auto i = (y * 64 + x) * 4;
      pixel(corrected, x, y,
            {image[i + 2], image[i], image[i + 1], image[i + 3]}, 1);
    }
  gpu.clearColorLut();
  require(image == target.draw(gpu, cb), "disable color correction");
  // The production readback returns OpenGL-style bottom-up rows. A cropped,
  // unaligned-width rectangle also checks transfer row padding and origin.
  auto bottomUp = gpu.read(target.texture, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                           64, 64, {5, 4, 37, 51});
  for (int y = 0; y < 51; ++y)
    for (int x = 0; x < 37; ++x)
      for (int c = 0; c < 4; ++c)
        require(bottomUp[(y * 37 + x) * 4 + c] ==
                    image[((63 - 4 - y) * 64 + 5 + x) * 4 + c],
                "readback crop/orientation");
  const std::uint8_t rgba[] = {255, 0, 0,   255, 0,   255, 0,   255,
                               0,   0, 255, 255, 255, 255, 255, 255};
  auto texture = gpu.texture(2, 2, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, rgba);
  cb.reset();
  cb.clear({0, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  cb.setRGB({1, 1, 1});
  TexturedTrianglesBuilder tb;
  tb.addQuad({0, 0}, {0, 0}, {64, 0}, {1, 0}, {64, 64}, {1, 1}, {0, 64},
             {0, 1});
  tb.generateCommands(cb, texture);
  image = target.draw(gpu, cb);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      const int i = ((y >= 32) * 2 + (x >= 32)) * 4;
      pixel(image, x, y, {rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]});
    }
  const std::uint8_t replacement[] = {0, 255, 255, 255};
  gpu.update(texture, 1, 1, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, replacement);
  image =
      target.draw(gpu, cb);  // Recorded commands still reference the same ID.
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) pixel(image, x, y, {0, 255, 255, 255});
  gpu.remove(texture);
  const std::uint8_t mask[] = {0, 128, 255};
  texture = gpu.texture(3, 1, SDL_GPU_TEXTUREFORMAT_R8_UNORM, mask);
  cb.reset();
  cb.clear({0, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  const RGBA fg{1, 1, 1, 1}, bg{0, 0, 0, 0};
  const FontVertex fv[] = {{0, 0, 0, 0, fg, bg},
                           {60, 0, 1, 0, fg, bg},
                           {60, 64, 1, 1, fg, bg},
                           {0, 64, 0, 1, fg, bg}};
  const std::uint32_t indices[] = {0, 1, 2, 0, 2, 3};
  cb.drawFontTriangles(texture, fv, indices);
  image = target.draw(gpu, cb);
  // REDS' font shader squares coverage for alpha, then SRC_ALPHA blends.
  pixel(image, 10, 32, {0, 0, 0, 255});
  pixel(image, 30, 32, {32, 32, 32, 207}, 1);
  pixel(image, 50, 32, {255, 255, 255, 255});
  gpu.remove(texture);
  cb.reset();
  cb.clear({0, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  cb.setRGB({1, 0, 1});
  cb.lineWidth(4);
  LinesBuilder lines;
  lines.addLine({8, 32}, {56, 32});
  lines.generateCommands(cb);
  image = target.draw(gpu, cb);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x)
      pixel(image, x, y,
            x >= 8 && x < 56 && y >= 30 && y < 34
                ? std::array<int, 4>{255, 0, 255, 255}
                : std::array<int, 4>{0, 0, 0, 255});
  // JFK map 204 exposed periodic double pixels inside a single solid line.
  // Count coverage across the stroke, away from endpoint ownership rules.
  for (bool steep : {false, true})
    for (int direction : {-1, 1})
      for (int width : {1, 2}) {
        PointVertex a{5.25f, 8.75f}, b{58.25f, 49.25f};
        if (direction < 0) std::swap(a.y, b.y);
        if (steep) {
          std::swap(a.x, a.y);
          std::swap(b.x, b.y);
        }
        cb.reset();
        cb.clearRGB({0, 0, 0});
        cb.loadProjectionMatrix(screenOrtho(64, 64));
        cb.setRGB({1, 1, 1});
        cb.lineWidth(width);
        LinesBuilder diagonal;
        diagonal.addLine(a, b);
        diagonal.generateCommands(cb);
        image = target.draw(gpu, cb);
        for (int major = 7; major < 57; ++major) {
          int covered = 0;
          for (int minor = 0; minor < 64; ++minor) {
            const int x = steep ? minor : major, y = steep ? major : minor;
            covered += image[(y * 64 + x) * 4] != 0;
          }
          require(covered == width,
                  "wrong diagonal coverage in major-axis slice");
        }
      }
  // Blending uses source alpha for both color and alpha, matching glBlendFunc.
  cb.reset();
  cb.clear({0, 0, 1, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  cb.setRGBA({1, 0, 0, 0.5});
  quad(cb, 0, 0, 64, 64);
  image = target.draw(gpu, cb);
  pixel(image, 32, 32, {128, 0, 128, 191}, 1);
  // FNV-1a reference images from REDS' five 32x32 masks, tiled at the
  // OpenGL bottom-left origin. This checks every output pixel and bit order.
  constexpr std::uint64_t hashes[] = {
      0xba3a4c19f7b4c8a5ULL, 0xae02411eb15eeaa5ULL, 0x9d572f420f58d525ULL,
      0x44d7592e1bd7e325ULL, 0x38d496fadc715b25ULL};
  for (unsigned mode = 1; mode <= 5; ++mode) {
    cb.reset();
    cb.clear({0, 0, 0, 1});
    cb.loadProjectionMatrix(screenOrtho(64, 64));
    cb.setRGB({1, 1, 1});
    quad(cb, 0, 0, 64, 64, static_cast<DrawMode>(mode));
    image = target.draw(gpu, cb);
    std::uint64_t hash = 14695981039346656037ULL;
    for (auto byte : image) hash = (hash ^ byte) * 1099511628211ULL;
    if (hash != hashes[mode - 1])
      throw std::runtime_error("STARS stipple mask mismatch: " +
                               std::to_string(mode));
  }
  testEram(gpu, target);
  // Draw every exported font size through its actual packed atlas. Compare
  // screen pixels with the resource mask to catch UV/padding/offset mistakes.
  const std::filesystem::path resources = STARS_RESOURCES;
  for (auto name : {"a", "b", "oa", "ob"}) {
    auto font = Font::load(resources / "bmp" / "stars" /
                           (std::string(name) + ".bin.zst"));
    for (auto& f : font.sizes) {
      auto atlas = gpu.texture(f.atlasWidth, f.atlasHeight,
                               SDL_GPU_TEXTUREFORMAT_R8_UNORM, f.pixels);
      cb.reset();
      cb.clear({0, 0, 0, 1});
      cb.loadProjectionMatrix(screenOrtho(64, 64));
      TextBuilder text;
      text.addText(f, "A.", {10, 10});
      text.generateCommands(cb, atlas);
      image = target.draw(gpu, cb);
      std::array<std::uint8_t, 64 * 64> expected{};
      int pen = 10;
      for (auto code : {'A', '.'}) {
        auto g = f.glyph(code);
        for (unsigned y = 0; y < g->height; ++y)
          for (unsigned x = 0; x < g->width; ++x) {
            int sx = pen + g->offsetX + int(x), sy = 10 + g->offsetY + int(y);
            if (sx >= 0 && sx < 64 && sy >= 0 && sy < 64)
              expected[sy * 64 + sx] |=
                  f.pixels[(g->y + y) * f.atlasWidth + g->x + x];
          }
        pen += g->advance;
      }
      for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
          auto a = expected[y * 64 + x];
          pixel(image, x, y, {a, a, a, 255});
        }
      gpu.remove(atlas);
    }
  }
  for (auto name : {"dcb", "keyboard"}) {
    auto cursors =
        Cursors::load(resources / "cur" / (std::string(name) + ".bin.zst"));
    for (auto& c : cursors.sizes) {
      auto atlas = gpu.texture(c.width, c.height,
                               SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, c.pixels);
      cb.reset();
      cb.clear({1, 0, 1, 1});
      cb.loadProjectionMatrix(screenOrtho(64, 64));
      c.draw(cb, atlas, {32, 32});
      image = target.draw(gpu, cb);
      for (unsigned y = 0; y < c.height; ++y)
        for (unsigned x = 0; x < c.width; ++x) {
          const auto i = (y * c.width + x) * 4;
          auto expected = std::array<int, 4>{255, 0, 255, 255};
          if (c.pixels[i + 3])
            expected = {c.pixels[i], c.pixels[i + 1], c.pixels[i + 2],
                        c.pixels[i + 3]};
          pixel(image, 32 - int(c.hotspotX) + int(x),
                32 - int(c.hotspotY) + int(y), expected);
        }
      gpu.remove(atlas);
    }
  }
  cb.reset();
  cb.clear({0, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  cb.setRGB({0, 1, 0});
  const std::vector<std::vector<PointVertex>> rings = {
      {{4, 4}, {60, 4}, {60, 60}, {4, 60}},
      {{20, 20}, {44, 20}, {44, 44}, {20, 44}}};
  tessellate(rings).generateCommands(cb);
  image = target.draw(gpu, cb);
  for (int y = 0; y < 64; ++y)
    for (int x = 0; x < 64; ++x) {
      bool filled = x >= 4 && x < 60 && y >= 4 && y < 60 &&
                    !(x >= 20 && x < 44 && y >= 20 && y < 44);
      pixel(image, x, y,
            filled ? std::array<int, 4>{0, 255, 0, 255}
                   : std::array<int, 4>{0, 0, 0, 255});
    }
  {
    Target bgra(device, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM);
    cb.reset();
    cb.clear({1, 0.5f, 0, 1});
    cb.scissor({0, 0, 64, 32});
    cb.clear({0, 0, 1, 1});
    bgra.draw(gpu, cb);
    auto read = gpu.read(bgra.texture, bgra.format, 64, 64, {0, 0, 64, 64});
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x)
        pixel(read, x, y,
              y < 32 ? std::array<int, 4>{0, 0, 255, 255}
                     : std::array<int, 4>{255, 128, 0, 255},
              1);
    bool rejected = false;
    try {
      gpu.read(bgra.texture, bgra.format, 64, 64, {63, 0, 2, 1});
    } catch (const std::invalid_argument&) {
      rejected = true;
    }
    require(rejected, "out-of-bounds readback rejection");
  }
  cb.reset();
  cb.clear({0, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  ColoredTrianglesBuilder colors;
  colors.addTriangle({0, 0}, {1, 0, 0}, {64, 0}, {0, 1, 0}, {0, 64}, {0, 0, 1});
  colors.generateCommands(cb);
  image = target.draw(gpu, cb);
  for (int y = 0; y < 30; ++y)
    for (int x = 0; x < 30; ++x) {
      float red = 1 - float(x + y + 1) / 64, green = (x + 0.5f) / 64,
            blue = (y + 0.5f) / 64;
      pixel(image, x, y,
            {int(std::lround(red * 255)), int(std::lround(green * 255)),
             int(std::lround(blue * 255)), 255},
            1);
    }
  cb.reset();
  cb.clear({0, 0, 0, 1});
  cb.loadProjectionMatrix(screenOrtho(64, 64));
  cb.lineWidth(4);
  ColoredLinesBuilder coloredLine;
  coloredLine.addLine({8, 32}, {1, 0, 0}, {56, 32}, {0, 0, 1});
  coloredLine.generateCommands(cb);
  image = target.draw(gpu, cb);
  for (int x = 8; x < 56; ++x) {
    float t = (x + 0.5f - 8) / 48;
    pixel(image, x, 32,
          {int(std::lround((1 - t) * 255)), 0, int(std::lround(t * 255)), 255},
          1);
  }
  ZCmdBuffer layers;
  layers.at(-2).clear({0, 0, 1, 1});
  layers.at(-2).loadProjectionMatrix(screenOrtho(64, 64));
  auto child = std::make_shared<CmdBuffer>();
  child->disableBlend();
  child->scissor({0, 0, 64, 32});
  child->setRGBA({1, 0, 0, 0.5f});
  quad(*child, 0, 0, 64, 64);
  layers.at(0).call(child);
  auto& top = layers.at(1);
  top.setRGBA({0, 1, 0, 0.25f});
  quad(top, 16, 16, 48, 48);
  image = target.draw(gpu, layers);
  pixel(image, 1, 1, {0, 0, 255, 255});
  pixel(image, 1, 63, {255, 0, 0, 128}, 1);
  pixel(image, 32, 40, {0, 255, 0, 64}, 1);
  // Black outline behind the foreground uses each atlas' independent offsets.
  for (auto name : {"a", "b"}) {
    auto foreground = Font::load(resources / "bmp" / "stars" /
                                 (std::string(name) + ".bin.zst"));
    auto outline = Font::load(resources / "bmp" / "stars" /
                              (std::string("o") + name + ".bin.zst"));
    for (unsigned size = 0; size < 6; ++size) {
      auto& fg = foreground.sizes[size];
      auto& bg = outline.sizes[size];
      auto ft = gpu.texture(fg.atlasWidth, fg.atlasHeight,
                            SDL_GPU_TEXTUREFORMAT_R8_UNORM, fg.pixels);
      auto bt = gpu.texture(bg.atlasWidth, bg.atlasHeight,
                            SDL_GPU_TEXTUREFORMAT_R8_UNORM, bg.pixels);
      cb.reset();
      cb.clear(rgba8(64, 64, 64, 255));
      cb.loadProjectionMatrix(screenOrtho(64, 64));
      TextBuilder text;
      text.addText(bg, "A", {20, 20}, {{0, 0, 0, 1}, {}});
      text.generateCommands(cb, bt);
      text.reset();
      text.addText(fg, "A", {20, 20});
      text.generateCommands(cb, ft);
      image = target.draw(gpu, cb);
      auto coverage = [](const FontSize& f, int x, int y) {
        auto g = f.glyph('A');
        x -= 20 + g->offsetX;
        y -= 20 + g->offsetY;
        return x >= 0 && y >= 0 && unsigned(x) < g->width &&
               unsigned(y) < g->height &&
               f.pixels[(g->y + y) * f.atlasWidth + g->x + x] != 0;
      };
      for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
          int value = coverage(fg, x, y) ? 255 : coverage(bg, x, y) ? 0 : 64;
          pixel(image, x, y, {value, value, value, 255});
        }
      gpu.remove(ft);
      gpu.remove(bt);
    }
  }
  std::cout << "SDL GPU " << SDL_GetGPUDeviceDriver(device)
            << ": replay, viewport, scissor, RGBA texture, R8 font, wide "
               "lines, blending and all five STARS stipple masks, 24 font "
               "atlases, 6 cursors, cropped readback, polygon holes, colored "
               "interpolation, nested state and text outlines verified\n";
}
void presentation(SDL_GPUDevice* device) {
  auto* window =
      SDL_CreateWindow("STARS Renderer Test", 320, 240,
                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
  require(window, "create presentation window");
  try {
    Window output(device, window);
    for (int i = 0; i < 3; ++i) {
      if (i == 1) {
        require(SDL_SetWindowSize(window, 400, 300), "resize window");
        require(SDL_SyncWindow(window), "sync resize");
      }
      SDL_PumpEvents();
      auto size = output.pixels();
      require(size.x > 0 && size.y > 0, "framebuffer dimensions");
      CmdBuffer cb;
      cb.clear({0, 0, 0, 1});
      cb.loadProjectionMatrix(screenOrtho(size.x, size.y));
      cb.setRGB({0, 1, 0});
      quad(cb, 10, 10, size.x - 10, size.y - 10);
      require(output.draw(cb), "present window");
      require(output.stats().buffers == 1 && output.stats().triangles == 2 &&
                  output.stats().gpuDrawCalls == 2,
              "window frame statistics");
    }
    CmdBuffer radar, chrome;
    radar.clearRGB({1, .25f, .5f});
    auto lut = makeColorLut({}, {}, true);
    for (int i = 0; i < 4; ++i) {
      output.setColorLut(lut);
      require(SDL_SetWindowSize(window, 350 + i * 10, 240 + i * 10),
              "resize managed window");
      require(SDL_SyncWindow(window), "sync managed resize");
      require(SDL_WaitForGPUIdle(device), "idle before resize presentation");
      require(output.tryDraw(radar, chrome), "present managed window");
      output.gpu().clearColorLut();
    }
    output.setColorLut(lut);
    require(SDL_MinimizeWindow(window), "minimize managed window");
    SDL_SyncWindow(window);
    output.tryDraw(radar, chrome);
    require(SDL_RestoreWindow(window), "restore managed window");
    SDL_SyncWindow(window);
    output.gpu().clearColorLut();
    CmdBuffer rapid;
    rapid.clearRGB({0, 0, 0});
    output.useTimerPacing();
    int skipped = 0;
    const auto start = SDL_GetTicksNS();
    for (int i = 0; i < 256; ++i) {
      if (!output.tryDraw(rapid)) {
        ++skipped;
        require(output.stats().buffers == 0, "skipped frame retains no work");
      }
    }
    std::cout << "Timer-paced presentation: " << skipped
              << " of 256 frames skipped in "
              << double(SDL_GetTicksNS() - start) / 1e6 << " ms\n";
    require(output.draw(rapid), "present after cancelling busy frames");
    require(SDL_WaitForGPUIdle(device), "wait for presentation");
  } catch (...) {
    SDL_DestroyWindow(window);
    throw;
  }
  SDL_DestroyWindow(window);
  std::cout << "SDL window presentation and resize verified\n";
}
int main() {
  SDL_GPUDevice* device = nullptr;
  int result = 0;
  try {
    require(SDL_Init(SDL_INIT_VIDEO), "SDL_Init");
    if (SDL_GetHint(SDL_HINT_VULKAN_LIBRARY))
      require(SDL_Vulkan_LoadLibrary(nullptr), "load Vulkan test library");
    device = SDL_CreateGPUDevice(Gpu::shaderFormats, true, nullptr);
    require(device, "SDL_CreateGPUDevice");
    test(device);
    presentation(device);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    result = 1;
  }
  if (device) SDL_DestroyGPUDevice(device);
  if (SDL_GetHint(SDL_HINT_VULKAN_LIBRARY)) SDL_Vulkan_UnloadLibrary();
  SDL_Quit();
  return result;
}
