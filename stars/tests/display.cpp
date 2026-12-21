#include <SDL3/SDL.h>

#include <QDir>
#include <QImage>
#include <QJsonDocument>
#include <QtTest>

#include "../renderer/frame.h"
#include "aviation/cifp.h"
#include "net/tests/window.h"
#include "radar/latlon.h"
#include "stars.h"

using namespace stars;
using namespace stars::renderer;
namespace {
bool click(Dcb& dcb, const QString& label) {
  auto buttons = dcb.layout(1600);
  for (auto b = buttons.rbegin(); b != buttons.rend(); ++b)
    if (b->text == label && !b->disabled) {
      dcb.motion(b->rect.center());
      dcb.press(1600);
      dcb.release();
      return true;
    }
  return false;
}
void type(STARSPane& pane, const QString& text) {
  for (auto c : text) pane.key(QString(c));
  pane.key("Enter");
}
void click(STARSPane& pane, float x, float y) {
  pane.press({x, y}, {1600, 1000});
  pane.release({x, y});
}
QJsonObject config() {
  return QJsonDocument::fromJson(
             R"({"version":1,"facility":"TEST","starsConfiguration":{},"videoMaps":[
       {"id":"a","starsId":1,"shortName":"MAP A","name":"GROUP A"},
       {"id":"b","starsId":2,"shortName":"MAP B","name":"GROUP B","starsBrightnessCategory":"B"}]})")
      .object();
}
struct Native {
  SDL_GPUDevice* device{};
  std::unique_ptr<Gpu> gpu;
  Fonts fonts;
  explicit Native(bool setB = true) : fonts(setB) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
      throw std::runtime_error(SDL_GetError());
    device = SDL_CreateGPUDevice(Gpu::shaderFormats, false, nullptr);
    if (!device) {
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
      throw std::runtime_error(SDL_GetError());
    }
    gpu = std::make_unique<Gpu>(device);
    fonts.upload(*gpu);
  }
  ~Native() {
    gpu.reset();
    SDL_DestroyGPUDevice(device);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
  QImage render(STARSPane& pane, int scale) {
    const int width = 1600 * scale, height = 1000 * scale;
    CmdBuffer cb;
    cb.clearRGB({0, 0, 0});
    pane.draw(cb, fonts, 1600, 1000, width, height, 0);
    return render(cb, width, height);
  }
  QImage render(const CmdBuffer& cb, int width, int height) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = width;
    info.height = height;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    auto* target = SDL_CreateGPUTexture(device, &info);
    if (!target) throw std::runtime_error(SDL_GetError());
    auto* command = SDL_AcquireGPUCommandBuffer(device);
    if (!command) throw std::runtime_error(SDL_GetError());
    gpu->encode(command, target, info.format, width, height,
                gpu->prepare(cb, width, height));
    if (!SDL_SubmitGPUCommandBuffer(command))
      throw std::runtime_error(SDL_GetError());
    auto pixels =
        gpu->read(target, info.format, width, height, {0, 0, width, height});
    SDL_ReleaseGPUTexture(device, target);
    return QImage(pixels.data(), width, height, QImage::Format_RGBA8888)
        .mirrored(false, true)
        .copy();
  }
};
}  // namespace
class DisplayTest : public QObject {
  Q_OBJECT
 private slots:
  void trackMaskPixels() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    Native native;
    constexpr int width = 32, height = 16;
    constexpr std::array primaryRows{0,  6,  8,  10, 12, 14, 14, 14,
                                     14, 14, 14, 12, 10, 8,  6,  0};
    constexpr std::array historyRows{4, 6, 8, 8, 8, 8, 6, 4};
    for (int scale : {1, 2}) {
      CmdBuffer cb;
      cb.clearRGB(rgb8(3, 5, 7));
      cb.viewport({0, 0, width * scale, height * scale});
      cb.loadProjectionMatrix(screenOrtho(width, height));
      TextBuilder stamps;
      const auto& masks = Fonts::trackMasks();
      stamps.addText(masks, "P", {8, 8}, {rgb8(11, 33, 99).rgba()});
      stamps.addText(masks, "H", {24, 8}, {rgb8(8, 16, 32).rgba()});
      stamps.generateCommands(cb, native.fonts.trackTexture);
      const auto image = native.render(cb, width * scale, height * scale);
      for (int y = 0; y < image.height(); ++y) {
        const int row = y / scale;
        const int p = primaryRows[row] / 2;
        const int h = row >= 4 && row < 12 ? historyRows[row - 4] / 2 : 0;
        for (int x = 0; x < image.width(); ++x) {
          const int col = x / scale;
          QRgb expected = qRgb(3, 5, 7);
          if (col >= 8 - p && col < 8 + p) expected = qRgb(11, 33, 99);
          if (col >= 24 - h && col < 24 + h) expected = qRgb(8, 16, 32);
          QCOMPARE(image.pixel(x, y), expected);
        }
      }
    }
  }

  void positionSymbolPixels_data() {
    QTest::addColumn<bool>("setB");
    QTest::addColumn<int>("size");
    QTest::addColumn<QString>("symbol");
    QTest::addColumn<QPoint>("pen");
    // Pen relative to the primary bitmap center, measured from the shipped
    // regular and outline atlases. Includes bearings and transparent padding.
    QTest::newRow("B1 K") << true << 1 << QString("K") << QPoint(-5, -6);
    QTest::newRow("A2 K") << false << 2 << QString("K") << QPoint(-5, -8);
    QTest::newRow("A0 K") << false << 0 << QString("K") << QPoint(-3, -5);
    QTest::newRow("A1 K") << false << 1 << QString("K") << QPoint(-4, -6);
    QTest::newRow("B2 K") << true << 2 << QString("K") << QPoint(-5, -7);
    QTest::newRow("B1 2K") << true << 1 << QString("2K") << QPoint(-10, -6);
    QTest::newRow("A2 2K") << false << 2 << QString("2K") << QPoint(-10, -8);
  }
  void positionSymbolPixels() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    QFETCH(bool, setB);
    QFETCH(int, size);
    QFETCH(QString, symbol);
    QFETCH(QPoint, pen);
    Native native(setB);
    STARSPane pane(config(), "", "2K");
    if (symbol.size() == 2) pane.setSubsetSymbols({"2K"});
    auto& prefs = pane.preferences();
    prefs.charSize.positionSymbols = size;
    prefs.brightness.primarySymbols = prefs.brightness.positions = 100;
    prefs.brightness.fullDatablocks = prefs.brightness.rangeRings = 0;
    prefs.brightness.backgroundContrast = 0;
    auto palette = pane.palette();
    palette.Background = rgb8(12, 24, 36);
    pane.setPalette(palette);
    const QSize viewport(1600, 1000);
    const QPointF location = pane.geographic({840.25, 530.75}, viewport);
    const QString stamp = "2027-01-15T08:00:00Z";
    const QString body =
        QString(
            "<TATrackAndFlightPlan><src>N90</src><record>"
            "<track><trackNum>7</trackNum><mrtTime>%1</mrtTime><lon>%2</"
            "lon><lat>%3</lat>"
            "</track><flightPlan><sfpn>7</sfpn><acid>TEST</acid><cps>2K</cps>"
            "</flightPlan></record></TATrackAndFlightPlan>")
            .arg(stamp, QString::number(location.x(), 'g', 16),
                 QString::number(location.y(), 'g', 16));
    const auto second =
        QDateTime::fromString(stamp, Qt::ISODate).toSecsSinceEpoch();
    QTemporaryDir dir;
    net::test::part(dir, second, 1,
                    QJsonDocument(QJsonObject{{"version", 1},
                                              {"facility", "N90"},
                                              {"writer", "test"},
                                              {"queue", "N90"},
                                              {"sequence", 1},
                                              {"receivedAt", stamp},
                                              {"encoding", "text"},
                                              {"body", body}})
                            .toJson(QJsonDocument::Compact) +
                        '\n');
    net::TaisCache cache("N90", {dir.path(), {}});
    cache.prepare(second, net::Traffic::ownershipLookbehindSeconds);
    QTRY_VERIFY(cache.ready());
    QTRY_VERIFY(
        (pane.updateTraffic(cache, second * 1000), pane.trafficInitialized()));

    QImage expected(32, 32, QImage::Format_RGB32);
    expected.fill(qRgb(12, 24, 36));
    constexpr std::array rows{0,  6,  8,  10, 12, 14, 14, 14,
                              14, 14, 14, 12, 10, 8,  6,  0};
    for (int y = 0; y < 16; ++y)
      for (int x = 16 - rows[y] / 2; x < 16 + rows[y] / 2; ++x)
        expected.setPixel(x, 8 + y, qRgb(30, 120, 255));
    const auto paint = [&](const FontSize& f, QRgb color) {
      auto origin = QPoint(16, 16) + pen;
      for (QChar c : symbol) {
        const auto& g = *f.glyph(c.unicode());
        for (unsigned y = 0; y < g.height; ++y)
          for (unsigned x = 0; x < g.width; ++x)
            if (f.pixels[(g.y + y) * f.atlasWidth + g.x + x])
              expected.setPixel(
                  origin + QPoint(g.offsetX + int(x), g.offsetY + int(y)),
                  color);
        origin.rx() += g.advance;
      }
    };
    paint(native.fonts.outlines[size], qRgb(0, 0, 0));
    paint(native.fonts.sizes[size], qRgb(255, 255, 255));
    for (QPointF sample : {QPointF(840.49, 530.51), QPointF(840.51, 530.49),
                           QPointF(844.75, 533.25)}) {
      pane.zoom(1, false, QPointF(800, 500), viewport);
      pane.pan(sample - pane.screen(location, viewport), viewport);
      const auto center = pane.screen(location, viewport).toPoint();
      for (int scale : {1, 2}) {
        const auto actual =
            native.render(pane, scale)
                .copy((center.x() - 16) * scale, (center.y() - 16) * scale,
                      32 * scale, 32 * scale);
        for (int y = 0; y < actual.height(); ++y)
          for (int x = 0; x < actual.width(); ++x)
            QCOMPARE(actual.pixel(x, y), expected.pixel(x / scale, y / scale));
      }
    }
  }
  void nexradLevels() {
    QFile source(QFINDTESTDATA("reference/weather.grib2.gz"));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const auto data = source.readAll();
    // Two identical rows. The first two cells are missing/below threshold.
    // The next twelve pair a half-dBZ value and the top of each REDS band.
    auto frame = decodeNexrad(data, {-1, -1, 2, 2});
    QVERIFY_THROWS_EXCEPTION(std::runtime_error,
                             decodeNexrad(data.chopped(8), frame->coverage));
    for (int i = 0; i < 6; ++i) {
      const auto& level = frame->levels[i];
      QVERIFY(level.fill);
      const auto points = level.fill->points();
      QCOMPARE(points.size(), 4u);
      QVERIFY(std::abs(points[0].x - (-.25 + .1 * i)) < 1e-5);
      QVERIFY(std::abs(points[0].y - .05) < 1e-5);
      QVERIFY(std::abs(points[2].x - (-.15 + .1 * i)) < 1e-5);
      QVERIFY(std::abs(points[2].y + .05) < 1e-5);
      QCOMPARE(bool(level.stipple), i % 3 != 0);
      QCOMPARE(bool(level.experimentalStipple), i % 2 == 1);
      if (level.experimentalStipple)
        QCOMPARE(level.experimentalStipple->commands().front().mode,
                 DrawMode::StippleFAAHFSTD010A);
      QCOMPARE(bool(level.faaStipple), i % 2 == 1);
      if (level.faaStipple)
        QCOMPARE(level.faaStipple->commands().front().mode,
                 DrawMode::StippleLight);
      if (level.stipple)
        QCOMPARE(level.stipple->commands().front().mode,
                 i % 3 == 1 ? DrawMode::StippleLight : DrawMode::StippleDense);
    }
    const auto empty = decodeNexrad(data, {10, 10, 1, 1});
    for (auto& level : empty->levels) QVERIFY(!level.fill);
    STARSPane pane;
    pane.setWeather({frame});
    Dcb dcb;
    dcb.radar(&pane);
    for (const auto& button : dcb.layout(1600))
      if (button.weatherLevel) {
        QVERIFY(button.text.endsWith("\nAVL"));
        QVERIFY(click(dcb, button.text));
        QVERIFY(
            !pane.preferences().displayWeatherLevel[button.weatherLevel - 1]);
        QVERIFY(pane.weatherAvailable(button.weatherLevel));
      }
    pane.setWeather({});
    for (const auto& button : dcb.layout(1600))
      if (button.weatherLevel) QVERIFY(!button.text.endsWith("AVL"));
  }

  void weatherPixels() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    QFile source(QFINDTESTDATA("reference/weather.grib2.gz"));
    QVERIFY(source.open(QIODevice::ReadOnly));
    Native native;
    STARSPane pane;
    pane.setWeather({decodeNexrad(source.readAll(), {-1, -1, 2, 2})});
    auto& prefs = pane.preferences();
    prefs.brightness.rangeRings = 0;
    prefs.brightness.weather = 100;
    prefs.brightness.wxContrast = 80;
    for (auto mode : {WxStipple::Standard, WxStipple::Faa,
                      WxStipple::Experimental, WxStipple::Standard}) {
      pane.setStipple(mode);
      const auto picture = native.render(pane, 1);
      for (int i = 0; i < 6; ++i) {
        const auto center =
            pane.screen({-.20 + .10 * i, 0}, {1600, 1000}).toPoint();
        const auto fill = i < 3 ? qRgb(38, 77, 77) : qRgb(100, 100, 51);
        int base = 0, pattern = 0;
        for (int x = -14; x < 14; ++x)
          for (int y = -14; y < 14; ++y) {
            const auto pixel = picture.pixel(center + QPoint(x, y));
            base += pixel == fill;
            pattern += pixel == (mode == WxStipple::Experimental
                                     ? qRgb(0, 0, 0)
                                     : qRgb(204, 204, 204));
          }
        QCOMPARE(base + pattern, 28 * 28);
        QVERIFY(base > 0);
        QCOMPARE(pattern > 0,
                 mode != WxStipple::Standard ? i % 2 == 1 : i % 3 != 0);
      }
    }
    CustomStipple custom;
    custom.levels = {1, 0, 2, 1, 2, 0};
    custom.colors[0] = 0xff0000;
    custom.colors[1] = 0x00ff00;
    for (int y = 0; y < 32; ++y) {
      custom.masks[0][y] = 1u << y;
      custom.masks[1][y] = 0x55555555;
    }
    pane.setCustomStipple(custom);
    pane.setStipple(WxStipple::Custom);
    for (int scale : {1, 2}) {
      const auto image = native.render(pane, scale);
      for (int i = 0; i < 6; ++i) {
        const auto center =
            pane.screen({-.20 + .10 * i, 0}, {1600, 1000}).toPoint() * scale;
        const auto fill = i < 3 ? qRgb(38, 77, 77) : qRgb(100, 100, 51);
        for (int dx = -14; dx < 14; ++dx)
          for (int dy = -14; dy < 14; ++dy) {
            const auto pt = center + QPoint(dx, dy);
            const auto row = (image.height() - 1 - pt.y()) % 32;
            const auto bit = 31 - pt.x() % 32;
            const auto slot = custom.levels[i];
            const auto expected = slot == 1 && bit == row     ? qRgb(204, 0, 0)
                                  : slot == 2 && bit % 2 == 0 ? qRgb(0, 204, 0)
                                                              : fill;
            QCOMPARE(image.pixel(pt), expected);
          }
      }
    }
    prefs.displayWeatherLevel.fill(false);
    const auto hidden = native.render(pane, 1);
    for (int i = 0; i < 6; ++i)
      QCOMPARE(hidden.pixel(
                   pane.screen({-.20 + .10 * i, 0}, {1600, 1000}).toPoint()),
               qRgb(0, 0, 0));
  }
  void ssaRedCheck() {
    STARSPane pane;
    auto& prefs = pane.preferences();
    prefs.brightness.rangeRings = prefs.brightness.compass = 0;
    prefs.ssaFields = {"TIME"};
    pane.setRecordingTime("1234/56");
    for (bool setB : {false, true}) {
      Fonts fonts(setB);
      std::unique_ptr<Native> native;
      if (qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
        native = std::make_unique<Native>(setB);
      for (int size = 0; size < 6; ++size) {
        prefs.charSize.lists = size;
        const auto& font = fonts.sizes[size];
        const int w = font.width, h = font.lineHeight;
        const int top = 100 - h / 2;
        const int dx = (w - 7) / 2, dy = (h - 7) / 2;
        CmdBuffer cb;
        pane.draw(cb, fonts, 1600, 1000, 1600, 1000, 0);
        const auto* one = font.glyph('1');
        QVERIFY(one);
        QVERIFY(std::ranges::any_of(cb.fontPoints(), [&](const auto& v) {
          return v.x == 80 + one->offsetX && v.y == 100 + h + one->offsetY;
        }));
        const auto points = cb.coloredPoints();
        QVERIFY(std::ranges::any_of(cb.commands(), [&](const auto& cmd) {
          if (cmd.op != Op::ColoredTriangles || cmd.vertexCount != 32)
            return false;
          auto p = points.subspan(cmd.vertexOffset, 32);
          return p[0].x == 80 && p[0].y == top && p[6].x == 80 + w &&
                 p[6].y == top + h && p[16].x == 80 + dx && p[16].y == top + dy;
        }));
        if (!native) continue;
        for (int scale : {1, 2}) {
          auto image = native->render(pane, scale);
          for (int y = -scale; y < (h + 1) * scale; ++y)
            for (int x = -scale; x < (w + 1) * scale; ++x) {
              const int col = (x + scale) / scale - 1,
                        row = (y + scale) / scale - 1;
              const int tx = col - dx, ty = row - dy;
              const bool red =
                  ty >= 0 && ty < 7 && std::abs(tx - 3) <= 3 - ty / 2;
              const bool green =
                  col >= 0 && col < w && row >= 0 && row < h &&
                  (col == 0 || col == w - 1 || row == 0 || row == h - 1);
              QCOMPARE(image.pixel(80 * scale + x, top * scale + y),
                       red     ? qRgb(204, 0, 0)
                       : green ? qRgb(0, 204, 0)
                               : qRgb(0, 0, 0));
            }
        }
      }
    }
  }
  void ssaAirportRows() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    Native native;
    const auto config =
        QJsonDocument::fromJson(R"({"version":1,"starsConfiguration":{"areas":[
            {"id":"a","ssaAirports":["JFK","LGA","EWR","TEB"]}]},
            "positions":[{"position":{"id":"p","starsConfiguration":{"areaId":"a"}}}]})")
            .object();
    STARSPane pane(config, "p");
    auto& prefs = pane.preferences();
    prefs.brightness.rangeRings = 0;
    prefs.brightness.compass = 0;
    prefs.ssaFields = {"TIME"};
    const int line = native.fonts.sizes[prefs.charSize.lists].lineHeight;
    const QRect region(80, 100 + line, 400, 3 * line);
    pane.setRecordingTime(
        "2256/00 30.04\nJFK 30.04A LGA 29.90A EWR 30.09A\nTEB 29.99A");
    const auto expected = native.render(pane, 1).copy(region);
    pane.setRecordingTime(
        "2256/00 29.92\nJFK 29.92  LGA 30.01E EWR 30.09A\nTEB 29.99A");
    const auto manual = native.render(pane, 1).copy(region);
    pane.setRecordingTime("2256/00");
    prefs.ssaFields = {"TIME", "ALTSTG", "AIRPORT"};
    pane.setAltimeters({{"KJFK", {3004, 10000}},
                        {"KLGA", {2990, 10000}},
                        {"KEWR", {3009, 10000}},
                        {"KTEB", {2999, 10000}}},
                       10000);
    QCOMPARE(native.render(pane, 1).copy(region), expected);
    pane.key("F7");
    type(pane, "AJFK 2992");
    pane.key("F7");
    type(pane, "ALGA 3001E");
    QCOMPARE(native.render(pane, 1).copy(region), manual);
  }
  void ssaWeatherRow() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    Native native;
    STARSPane pane;
    auto& prefs = pane.preferences();
    prefs.brightness.rangeRings = 0;
    prefs.brightness.compass = 0;
    prefs.ssaFields.insert("RANGE");
    const int height = native.fonts.sizes[1].lineHeight;
    const QRect wx(80, 100 + height, 200, height),
        time = wx.translated(0, height), range = time.translated(0, height);
    // Use the same bitmap font to get the exact expected glyph mask for the six
    // slots.
    pane.setRecordingTime("    2    (4)   (6)");
    const auto expected = native.render(pane, 1).copy(time);
    pane.setRecordingTime("1759/01");
    const auto empty = native.render(pane, 1);
    auto frame = std::make_shared<NexradFrame>();
    for (int level : {2, 4, 6})
      frame->levels[level - 1].fill = std::make_shared<CmdBuffer>();
    pane.setWeather({frame});
    prefs.displayWeatherLevel[1] = false;
    const auto received = native.render(pane, 1);
    int ink = 0;
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < wx.width(); ++x) {
        const int coverage = qGreen(expected.pixel(x, y));
        if (coverage) ++ink;
        QCOMPARE(received.pixel(wx.topLeft() + QPoint(x, y)),
                 qRgb(0, coverage, coverage));
        QCOMPARE(empty.pixel(wx.topLeft() + QPoint(x, y)), qRgb(0, 0, 0));
      }
    QVERIFY(ink > 0);
    QCOMPARE(empty.copy(time), received.copy(time));
    QCOMPARE(empty.copy(range), received.copy(range));
    QVERIFY(empty.copy(range) != empty.copy(wx));
    prefs.ssaFields.remove("WX");
    const auto withoutWx = native.render(pane, 1);
    QCOMPARE(withoutWx.copy(wx), empty.copy(time));
    QCOMPARE(withoutWx.copy(time), empty.copy(range));
  }
  void weatherHistory() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    QFile source(QFINDTESTDATA("reference/weather.grib2.gz"));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const auto scan = decodeNexrad(source.readAll(), {-1, -1, 2, 2});
    Native native;
    STARSPane pane;
    WeatherPictures pictures;
    for (int i = 0; i < 3; ++i) {
      auto frame = std::make_shared<NexradFrame>();
      frame->levels[i] = scan->levels[i];
      pictures[i] = frame;
    }
    pane.setWeather(pictures);
    const int lineHeight = native.fonts.sizes[1].lineHeight;
    const QRect echoes(450, 370, 700, 260),
        status(80, 100 + 3 * lineHeight, 110, lineHeight);
    Dcb filters;
    filters.radar(&pane);
    QVERIFY(click(filters, "SSA\nFILTER"));
    QVERIFY(click(filters, "WX HIST"));
    const auto current = native.render(pane, 1);
    pane.key("F7");
    type(pane, "WA");
    QVERIFY(pane.preview().startsWith("FORMAT"));
    pane.key("F7");
    pane.key("W");
    pane.key("`");
    QCOMPARE(pane.preview(), QString("\nFW\n") + QChar(0x80));
    pane.key("Enter");
    QVERIFY(pane.preview().startsWith("IN PROGRESS"));
    const auto oldest = native.render(pane, 1);
    QVERIFY(oldest.copy(status) != current.copy(status));
    const auto sample = [&](const QImage& image, int level) {
      return image.pixel(
          pane.screen({-.20 + .10 * level, 0}, {1600, 1000}).toPoint());
    };
    QVERIFY(sample(oldest, 2) != qRgb(0, 0, 0));
    QCOMPARE(sample(oldest, 0), qRgb(0, 0, 0));
    pane.preferences().displayWeatherLevel[2] = false;
    QCOMPARE(sample(native.render(pane, 1), 2), qRgb(0, 0, 0));
    pane.preferences().displayWeatherLevel[2] = true;
    QVERIFY(click(filters, "WX HIST"));
    QCOMPARE(native.render(pane, 1).copy(status), current.copy(status));
    QVERIFY(click(filters, "WX HIST"));
    QCOMPARE(native.render(pane, 1).copy(status), oldest.copy(status));
    // A new live frame and a repeated command must leave the frozen sequence
    // intact.
    pane.setWeather({pictures[2]});
    QTest::qWait(1600);
    pane.key("F7");
    type(pane, "WΔ");
    QImage previous;
    QTRY_VERIFY_WITH_TIMEOUT(((previous = native.render(pane, 1)),
                              sample(previous, 1) != qRgb(0, 0, 0)),
                             4200);
    QVERIFY(previous.copy(status) != oldest.copy(status));
    pane.key("F7");
    type(pane, "WΔX");
    QTRY_COMPARE_WITH_TIMEOUT(native.render(pane, 1).copy(status),
                              current.copy(status), 5600);
    QCOMPARE(native.render(pane, 1).copy(echoes), oldest.copy(echoes));
    QVERIFY(pane.preview().startsWith("FORMAT"));
  }
  void compassGeometry() {
    STARSPane pane;
    Fonts fonts;
    CmdBuffer cb;
    pane.draw(cb, fonts, 1600, 1024, 3200, 2048, 24);
    const auto commands = cb.commands();
    auto ticks =
        std::find_if(commands.begin(), commands.end(), [](const Command& cmd) {
          return cmd.op == Op::Lines && cmd.vertexCount == 2 * 72;
        });
    QVERIFY(ticks != commands.end());
    auto points = cb.points().subspan(ticks->vertexOffset, ticks->vertexCount);
    const auto edge = [&](int heading) {
      auto vertex = points[2 * (heading / 5 - 1)];
      return QPointF(vertex.x, vertex.y);
    };
    QCOMPARE(edge(90), QPointF(1600, 500));
    QCOMPARE(edge(180), QPointF(800, 1000));
    QCOMPARE(edge(270), QPointF(0, 500));
    QCOMPARE(edge(360), QPointF(800, 72));
    QVERIFY(++ticks != commands.end());
    QCOMPARE(ticks->op, Op::FontTriangles);
    QCOMPARE(ticks->vertexCount, 36u * 3 * 4);
    const auto labels =
        cb.fontPoints().subspan(ticks->vertexOffset, ticks->vertexCount);
    const auto& font = fonts.sizes[pane.preferences().charSize.tools];
    for (int heading = 5; heading <= 360; heading += 5) {
      const auto outer = edge(heading);
      const auto inner = points[2 * (heading / 5 - 1) + 1];
      const bool side = outer.x() < .001 || outer.x() > 1599.999;
      const double depth = side ? outer.x() - inner.x : outer.y() - inner.y;
      QVERIFY(std::abs(std::abs(depth) - 18) < .001);
      if (heading % 10) continue;
      const auto text = QByteArray::number(heading).rightJustified(3, '0');
      const auto& first = labels[(heading / 10 - 1) * 12];
      const auto* glyph = font.glyph(text[0]);
      double anchor =
          side ? first.x - glyph->offsetX : first.y - glyph->offsetY;
      if (side && outer.x() > 800)
        for (char digit : text) anchor += font.glyph(digit)->advance;
      if (!side && outer.y() > 500) anchor += font.lineHeight;
      const double inset = (side ? outer.x() : outer.y()) - anchor;
      QVERIFY(std::abs(std::abs(inset) - 28) < .001);
    }
  }
  void rblCommands() {
    STARSPane pane;
    auto command = [&](QString text) {
      type(pane, text);
      return pane.preview();
    };
    QCOMPARE(command("*Tjfk"), "\n*T");
    QCOMPARE(command("CAMRN"), "");
    QCOMPARE(command("*T2"), "RBL ID\n*T2");
    pane.key("Backspace");
    QCOMPARE(command("1"), "");
    QCOMPARE(command("*TZZZZZZZZ"), "NO FLIGHT\n*TZZZZZZZZ");
    pane.key("Escape");
    pane.setTracks({{"first", {{-74, 40}, "JET1", "1234", 300, true}}});
    QCOMPARE(command("*T JET1"), "\n*T");
    QCOMPARE(command("1234"), "");
    pane.setTracks({});
    QCOMPARE(command("*T1"), "RBL ID\n*T1");
    pane.key("Escape");
    for (int i = 0; i < 9; i++) {
      QCOMPARE(command("*TJFK"), "\n*T");
      QCOMPARE(command("LGA"), "");
    }
    QCOMPARE(command("*TJFK"), "CAPACITY\n*TJFK");
    pane.key("Ctrl+F9");
    QCOMPARE(pane.dcbHeight(), 0);
    QCOMPARE(pane.preview(), "");
    QCOMPARE(command("*T"), "");
    QCOMPARE(command("*TJFK"), "\n*T");
    pane.key("Ctrl+F9");
    QCOMPARE(pane.preview(), "");
    QCOMPARE(pane.dcbHeight(), 72);
  }
  void rblLabel() {
    STARSPane pane;
    Fonts fonts;
    pane.preferences().brightness.compass = 0;
    for (auto& list : pane.preferences().lists) list.visible = false;
    pane.key("Ctrl+F9");
    pane.setTracks({{"track", {{0, 0}, "TEST1", "1234", 120, true}}});
    type(pane, "*T TEST1");
    // At 50 NM range on a 1000-unit pane, 100 units east = 10 projection NM.
    pane.press({900, 500}, {1600, 1000});
    pane.release({900, 500}, {1600, 1000});
    QVERIFY(pane.preview().isEmpty());
    CmdBuffer cb;
    pane.draw(cb, fonts, 1600, 1000, 1600, 1000, 0);
    const auto commands = cb.commands();
    auto label = std::find_if(
        commands.begin(), commands.end(),
        [](const Command& cmd) { return cmd.op == Op::FontTriangles; });
    QVERIFY(label != commands.end());
    TextBuilder expected;
    expected.addText(fonts.sizes[1], " 090/10.01/5-1", {900, 500},
                     {{.4f, .4f, .4f, 1}, {}});
    QCOMPARE(label->vertexCount, expected.vertices.size());
    for (size_t i = 0; i < expected.vertices.size(); ++i) {
      const auto& v = cb.fontPoints()[label->vertexOffset + i];
      QCOMPARE(v.x, expected.vertices[i].x);
      QCOMPARE(v.y, expected.vertices[i].y);
      QCOMPARE(v.u, expected.vertices[i].u);
      QCOMPARE(v.color.r, .4f);
    }
  }
  void rblLongRange() {
    STARSPane pane("MIA/01GFENJ4X8TZ7YFMZ6JP59Z010");
    Fonts fonts;
    pane.preferences().brightness.compass = 0;
    for (auto& list : pane.preferences().lists) list.visible = false;
    pane.key("Ctrl+F9");
    auto check = [&](const QString& fix, bool overflow) {
      const auto point = aviation::lookupWaypoint(fix);
      QVERIFY(point);
      const double nm = radar::distanceNM(*point, pane.center());
      QCOMPARE(nm > 999.99, overflow);
      type(pane, "*T" + fix);
      QCOMPARE(pane.preview(), "\n*T");
      pane.hover({800, 500});
      CmdBuffer cb;
      pane.draw(cb, fonts, 1600, 1000, 1600, 1000, 0);
      const auto commands = cb.commands();
      auto label = std::find_if(
          commands.begin(), commands.end(),
          [](const Command& cmd) { return cmd.op == Op::FontTriangles; });
      QVERIFY(label != commands.end());
      // Skip the leading space and three digits of the magnetic bearing.
      const auto range =
          overflow ? QString("***.**") : QString::number(nm, 'f', 2);
      TextBuilder expected;
      expected.addText(fonts.sizes[pane.preferences().charSize.tools],
                       ("/" + range + "-1").toStdString(), {}, {});
      QCOMPARE(label->vertexCount, 4 * 4 + expected.vertices.size());
      for (size_t i = 0; i < expected.vertices.size(); ++i) {
        const auto& v = cb.fontPoints()[label->vertexOffset + 4 * 4 + i];
        QCOMPARE(v.u, expected.vertices[i].u);
        QCOMPARE(v.v, expected.vertices[i].v);
      }
      pane.key("Escape");
    };
    check("CAMRN", false);
    check("SEA", true);
  }
  void rangeRings() {
    STARSPane pane(config(), {});
    const QSizeF size(1600, 1000);
    Fonts fonts;
    auto circles = [&] {
      CmdBuffer cb;
      pane.draw(cb, fonts, 1600, 1024, 3200, 2048, 24);
      return cb;
    };
    auto checkGeometry = [&](QPointF center, double interval, double level) {
      const auto cb = circles();
      float lineWidth = 0, brightness = 0;
      for (const auto& cmd : cb.commands()) {
        if (cmd.op == Op::Color) brightness = cmd.color.r;
        if (cmd.op == Op::LineWidth) lineWidth = cmd.width;
        if (cmd.op != Op::Lines || cmd.vertexCount != 39 * 360) continue;
        QVERIFY(level > 0);
        QCOMPARE(cmd.indexCount, 39u * 720);
        QCOMPARE(lineWidth, 2.f);
        QVERIFY(std::abs(brightness - level / 100 * 140 / 255) < 1e-6);
        for (int i = 0; i < 39; ++i) {
          const auto& east = cb.points()[cmd.vertexOffset + i * 360];
          QVERIFY(std::abs(east.x - center.x() - (i + 1) * interval) < .002);
          QVERIFY(std::abs(east.y - center.y()) < .002);
        }
        return;
      }
      QCOMPARE(level, 0.);
    };
    const auto origin = pane.center();
    checkGeometry({800, 500}, 50, 20);
    click(pane, 180, 36);
    QCOMPARE(pane.preview(), "\nRR\n");
    pane.wheel({500, 500}, 1, false, size);
    QCOMPARE(pane.preferences().ringSpacing, 2);
    pane.motion({500, 500}, {0, 10}, size, true, true);
    QCOMPARE(pane.preferences().ringSpacing, 2);
    pane.motion({500, 501}, {0, 1}, size, true, true);
    QCOMPARE(pane.preferences().ringSpacing, 5);
    QCOMPARE(pane.range(), 50.);
    QCOMPARE(pane.center(), origin);
    type(pane, "3");
    QCOMPARE(pane.preview(), "ILL VALUE\nRR\n3");
    type(pane, "10");
    checkGeometry({800, 500}, 100, 20);
    click(pane, 252, 18);
    QVERIFY(pane.adjusting());
    QCOMPARE(pane.preview(), "");
    pane.key("Escape");
    QVERIFY(!pane.adjusting());
    click(pane, 252, 18);
    click(pane, 500, 300);
    QVERIFY(!pane.adjusting());
    QVERIFY(pane.preferences().useUserRingCenter);
    checkGeometry({500, 300}, 100, 20);
    const auto placed = pane.preferences().userRingCenter.value();
    pane.pan({20, 10}, size);
    pane.zoom(-2, false, {400, 400}, size);
    const auto interval = 5000 / pane.range();
    checkGeometry(pane.screen(placed, size), interval, 20);
    click(pane, 252, 54);
    checkGeometry(pane.screen(origin, size), interval, 20);
    click(pane, 252, 54);
    checkGeometry(pane.screen(placed, size), interval, 20);
    click(pane, 11 * 72 + 36, 36);
    click(pane, 15 * 72 + 36, 18);
    type(pane, "0");
    checkGeometry({}, 0, 0);
    click(pane, 15 * 72 + 36, 18);
    type(pane, "100");
    checkGeometry(pane.screen(placed, size), interval, 100);
  }
  void commandPreview() {
    Dcb dcb;
    QVERIFY(click(dcb, "BRITE"));
    QVERIFY(click(dcb, "BKC OFF"));
    QCOMPARE(dcb.preview(), "\nBRT\n");
    dcb.key("X");
    dcb.key("Enter");
    QCOMPARE(dcb.preview(), "FORMAT\nBRT\nX");
    dcb.key("5");
    QCOMPARE(dcb.preview(), "\nBRT\n5");
    dcb.key("Enter");
    QVERIFY(dcb.preview().isEmpty());
    QVERIFY(click(dcb, "BKC 5"));
    QVERIFY(click(dcb, "DONE"));
    QVERIFY(click(dcb, "CHAR\nSIZE"));
    QVERIFY(click(dcb, "DCB\n1"));
    dcb.key("3");
    dcb.key("Enter");
    QCOMPARE(dcb.preview(), "ILL VALUE\nCHAR\n3");
    dcb.key("Backspace");
    dcb.key("2");
    dcb.key("Enter");
    QVERIFY(dcb.preview().isEmpty());
    QVERIFY(click(dcb, "DCB\n2"));
  }
  void brightnessLimits() {
    STARSPane pane;
    Dcb dcb;
    dcb.radar(&pane);
    QVERIFY(click(dcb, "BRITE"));
    const QStringList labels = {
        "DCB 60", "BKC OFF", "MPA 50", "MPB 40", "FDB 80", "LST 80",
        "POS 80", "LDB 80",  "OTH 80", "TLS 40", "RR 20",  "CMP 40",
        "BCN 55", "PRI 80",  "HST 60", "WX 30",  "WXC 30"};
    const QStringList minimum = {"25",  "OFF", "5",   "5",   "OFF", "25",
                                 "OFF", "OFF", "OFF", "OFF", "OFF", "OFF",
                                 "OFF", "OFF", "OFF", "5",   "5"};
    for (int i = 0; i < labels.size(); ++i) {
      QVERIFY(click(dcb, labels[i]));
      QVERIFY(dcb.adjusting());
      // Active controls capture the wheel even outside the DCB.
      dcb.motion({800, 500});
      for (int j = 0; j < 30; ++j) dcb.wheel(-1, 1600);
      const auto label = labels[i].section(' ', 0, 0);
      QVERIFY(click(dcb, label + " " + minimum[i]));
      QVERIFY(!dcb.adjusting());
      QVERIFY(click(dcb, label + " " + minimum[i]));
      for (int j = 0; j < 30; ++j) dcb.wheel(1, 1600);
      QVERIFY(click(dcb, label + " 100"));
    }
    QCOMPARE(pane.preferences().brightness.dcb, 100);
    QVERIFY(click(dcb, "DONE"));
    QCOMPARE(dcb.page(), Dcb::Page::Main);
  }
  void captureAndKeyboard() {
    STARSPane pane(config(), {});
    STARSPane other;
    const QSizeF size(1600, 1000);
    const auto center = pane.center();
    const auto range = pane.range();
    click(pane, 11 * 72 + 36, 36);  // BRITE.
    click(pane, 11 * 72 + 36, 18);  // MPA.
    QVERIFY(pane.adjusting());
    pane.motion({800, 500}, {30, -4}, size, true, true);
    QCOMPARE(pane.preferences().brightness.videoGroupA, 50);
    pane.motion({800, 500}, {30, -1}, size, true, true);
    QCOMPARE(pane.preferences().brightness.videoGroupA, 50);
    pane.wheel({800, 500}, -3, false,
               size);  // One step per wheel event, as in REDS.
    QCOMPARE(pane.preferences().brightness.videoGroupA, 45);
    QCOMPARE(pane.range(), range);
    QCOMPARE(pane.center(), center);
    QCOMPARE(other.preferences().brightness.videoGroupA, 50);
    type(pane, "11");
    QCOMPARE(pane.preferences().brightness.videoGroupA, 11);
    QVERIFY(!pane.adjusting());
    click(pane, 11 * 72 + 36, 18);
    type(pane, "4");
    QCOMPARE(pane.preferences().brightness.videoGroupA, 11);
    QVERIFY(pane.adjusting());
    type(pane, "1000");
    QCOMPARE(pane.preferences().brightness.videoGroupA, 11);
    QVERIFY(pane.adjusting());
    type(pane, "25");
    QCOMPARE(pane.preferences().brightness.videoGroupA, 25);
    QVERIFY(!pane.adjusting());
    QCOMPARE(pane.mapColor(1).r, (140.f / 255) * .25f);
    QCOMPARE(pane.mapColor(2).r, (140.f / 255) * .4f);
    click(pane, 11 * 72 + 36, 54);
    type(pane, "85");
    QCOMPARE(pane.mapColor(2).r, (140.f / 255) * .85f);
    click(pane, 10 * 72 + 36, 54);
    type(pane, "0");
    QCOMPARE(pane.preferences().brightness.backgroundContrast, 0);
    click(pane, 10 * 72 + 36, 18);
    pane.key("9");
    pane.key("Backspace");
    type(pane, "65");
    QCOMPARE(pane.preferences().brightness.dcb, 65);
    click(pane, 10 * 72 + 36, 18);
    pane.key("9");
    pane.key("Escape");
    QCOMPARE(pane.preferences().brightness.dcb, 65);
    QVERIFY(!pane.adjusting());
    click(pane, 11 * 72 + 36, 36);  // Reopen BRITE after Escape.
    click(pane, 10 * 72 + 36, 18);
    click(pane, 800, 500);
    QVERIFY(!pane.adjusting());
    click(pane, 18 * 72 + 36, 54);  // DONE.
    click(pane, 13 * 72 + 36, 36);  // CHAR SIZE.
    click(pane, 15 * 72 + 36, 36);  // LISTS.
    pane.motion({800, 500}, {0, -9}, size, false, true);
    QCOMPARE(pane.preferences().charSize.lists, 1);
    pane.motion({800, 500}, {0, -1}, size, false, true);
    QCOMPARE(pane.preferences().charSize.lists, 1);
    pane.wheel({800, 500}, 1, false, size);
    QCOMPARE(pane.preferences().charSize.lists, 2);
    type(pane, "5");
    QCOMPARE(pane.preferences().charSize.lists, 5);
    click(pane, 15 * 72 + 36, 36);
    for (int i = 0; i < 10; ++i) pane.wheel({800, 500}, 1, false, size);
    QCOMPARE(pane.preferences().charSize.lists, 5);
    for (int i = 0; i < 10; ++i) pane.wheel({800, 500}, -1, false, size);
    QCOMPARE(pane.preferences().charSize.lists, 0);
    click(pane, 16 * 72 + 36, 36);
    type(pane, "3");
    QCOMPARE(pane.preferences().charSize.dcb, 1);
    QVERIFY(pane.adjusting());
    type(pane, "2");
    QCOMPARE(pane.preferences().charSize.dcb, 2);
    click(pane, 16 * 72 + 36, 36);
    for (int i = 0; i < 10; ++i) pane.wheel({800, 500}, -1, false, size);
    QCOMPARE(pane.preferences().charSize.dcb, 0);
    click(pane, 800, 500);
    QVERIFY(!pane.adjusting());
    QCOMPARE(pane.center(), center);
    QCOMPARE(pane.range(), range);
  }
  void nativePixels() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DISPLAY"))
      QSKIP("Requires native SDL GPU access");
    Native native;
    STARSPane pane(config(), {});
    // Isolate the SSA and range-ring pixels measured below.
    for (auto& list : pane.preferences().lists) list.visible = false;
    for (int scale : {1, 2}) {
      // First ring crosses (850,500) at the default 5 NM spacing.
      const QRect rim(847 * scale, 497 * scale, 6 * scale, 6 * scale);
      for (int value : {20, 100, 0}) {
        pane.preferences().brightness.rangeRings = value;
        const auto pixels = native.render(pane, scale).copy(rim);
        int peak = 0;
        for (int y = 0; y < pixels.height(); ++y)
          for (int x = 0; x < pixels.width(); ++x)
            peak = std::max(peak, pixels.pixelColor(x, y).red());
        QCOMPARE(peak, 140 * value / 100);
      }
      pane.preferences().brightness.compass = 40;
      auto compass = native.render(pane, scale);
      const QRect north(775 * scale, 84 * scale, 50 * scale, 35 * scale);
      auto brightest = [](const QImage& img) {
        int peak = 0;
        for (int y = 0; y < img.height(); ++y)
          for (int x = 0; x < img.width(); ++x)
            peak = std::max(peak, img.pixelColor(x, y).red());
        return peak;
      };
      QCOMPARE(brightest(compass.copy(north)), 56);
      pane.preferences().charSize.tools = 5;
      QVERIFY(native.render(pane, scale).copy(north) != compass.copy(north));
      pane.preferences().charSize.tools = 1;
      pane.preferences().brightness.compass = 100;
      QCOMPARE(brightest(native.render(pane, scale).copy(north)), 140);
      pane.preferences().brightness.compass = 0;
      auto initial = native.render(pane, scale);
      QCOMPARE(brightest(initial.copy(north)), 0);
      // Default SSA is centered at (85,100); it is the only scope content.
      int red = 0, green = 0;
      for (int y = 72 * scale; y < initial.height(); ++y)
        for (int x = 0; x < initial.width(); ++x) {
          const auto color = initial.pixelColor(x, y);
          if (color.red()) {
            ++red;
            QCOMPARE(color, QColor(204, 0, 0));
          }
          if (color.green()) {
            ++green;
            QCOMPARE(color, QColor(0, 204, 0));
          }
          if (color != QColor(0, 0, 0))
            QVERIFY(QRect(80 * scale, 94 * scale, 10 * scale, 12 * scale)
                        .contains(x, y));
        }
      QCOMPARE(red, 31 * scale * scale);
      QVERIFY(green > 0);
      for (int value : {25, 100}) {
        pane.preferences().brightness.lists = value;
        auto dim = native.render(pane, scale);
        QCOMPARE(dim.pixelColor(85 * scale, 98 * scale),
                 QColor(qRound(255 * value / 100.), 0, 0));
        QCOMPARE(dim.copy(0, 0, 1600 * scale, 72 * scale),
                 initial.copy(0, 0, 1600 * scale, 72 * scale));
      }
      pane.preferences().brightness.lists = 80;
      pane.preferences().brightness.backgroundContrast = 100;
      auto background = native.render(pane, scale);
      QCOMPARE(background.pixelColor(800 * scale, 400 * scale),
               QColor(50, 50, 50));
      QCOMPARE(background.copy(0, 0, 1600 * scale, 72 * scale),
               initial.copy(0, 0, 1600 * scale, 72 * scale));
      pane.preferences().brightness.backgroundContrast = 0;
      pane.preferences().brightness.dcb = 100;
      auto bright = native.render(pane, scale);
      QCOMPARE(bright.pixelColor(10 * scale, 10 * scale), QColor(0, 44, 0));
      QCOMPARE(initial.pixelColor(10 * scale, 10 * scale), QColor(0, 26, 0));
      QCOMPARE(bright.copy(0, 72 * scale, 1600 * scale, 928 * scale),
               initial.copy(0, 72 * scale, 1600 * scale, 928 * scale));
      pane.preferences().brightness.dcb = 60;
      pane.toggleList(STARSPane::List::Geographic);
      QImage previous;
      for (int size = 0; size < 6; ++size) {
        pane.preferences().charSize.lists = size;
        auto image = native.render(pane, scale);
        QCOMPARE(image.copy(0, 0, 1600 * scale, 72 * scale),
                 initial.copy(0, 0, 1600 * scale, 72 * scale));
        auto list =
            image.copy(1360 * scale, 500 * scale, 240 * scale, 200 * scale);
        QVERIFY(list != previous);
        previous = list;
        if (size == 5 &&
            qEnvironmentVariableIsSet("STARS_DISPLAY_SCREENSHOTS")) {
          QDir().mkpath(qEnvironmentVariable("STARS_DISPLAY_SCREENSHOTS"));
          QVERIFY(image.save(qEnvironmentVariable("STARS_DISPLAY_SCREENSHOTS") +
                             QString("/lists-%1.png").arg(scale)));
        }
      }
      pane.toggleList(STARSPane::List::Geographic);
      pane.preferences().charSize.lists = 1;
      previous = {};
      for (int size = 0; size < 3; ++size) {
        pane.preferences().charSize.dcb = size;
        auto image = native.render(pane, scale);
        QCOMPARE(image.copy(0, 72 * scale, 1600 * scale, 928 * scale),
                 initial.copy(0, 72 * scale, 1600 * scale, 928 * scale));
        auto dcb = image.copy(0, 0, 1600 * scale, 72 * scale);
        QVERIFY(dcb != previous);
        previous = dcb;
      }
      pane.preferences().charSize.dcb = 1;
    }
    pane.loadBundle(
        QJsonDocument::fromJson(R"({"version":1,"tracon":"TEST","videoMaps":[
          {"id":"a","starsId":1,"geojson":{"type":"FeatureCollection","features":[
            {"geometry":{"type":"LineString","coordinates":[[-0.5,0.1],[0.5,0.1]]}}]}},
          {"id":"b","starsId":2,"geojson":{"type":"FeatureCollection","features":[
            {"geometry":{"type":"LineString","coordinates":[[-0.5,-0.1],[0.5,-0.1]]}}]}}
        ]})")
            .object());
    pane.toggleMap(1);
    pane.toggleMap(2);
    const auto colors = [](const QImage& image, QRect area) {
      QSet<QRgb> result;
      for (int y = area.top(); y <= area.bottom(); ++y)
        for (int x = area.left(); x <= area.right(); ++x)
          if (image.pixelColor(x, y) != QColor(0, 0, 0))
            result.insert(image.pixel(x, y));
      return result;
    };
    auto maps = native.render(pane, 1);
    QCOMPARE(colors(maps, {700, 400, 200, 80}), QSet<QRgb>{qRgb(70, 70, 70)});
    QCOMPARE(colors(maps, {700, 520, 200, 80}), QSet<QRgb>{qRgb(56, 56, 56)});
    pane.preferences().brightness.videoGroupA = 25;
    pane.preferences().brightness.videoGroupB = 85;
    maps = native.render(pane, 1);
    QCOMPARE(colors(maps, {700, 400, 200, 80}), QSet<QRgb>{qRgb(35, 35, 35)});
    QCOMPARE(colors(maps, {700, 520, 200, 80}),
             QSet<QRgb>{qRgb(119, 119, 119)});
    pane.preferences().brightness.fullDatablocks = 0;
    pane.preferences().brightness.positions = 0;
    pane.preferences().brightness.limitedDatablocks = 0;
    pane.preferences().brightness.otherTracks = 0;
    pane.preferences().brightness.lines = 0;
    pane.preferences().brightness.rangeRings = 0;
    pane.preferences().brightness.compass = 0;
    pane.preferences().brightness.beaconSymbols = 0;
    pane.preferences().brightness.primarySymbols = 0;
    pane.preferences().brightness.history = 0;
    pane.preferences().brightness.weather = 100;
    pane.preferences().brightness.wxContrast = 100;
    pane.preferences().charSize.datablocks = 5;
    pane.preferences().charSize.tools = 5;
    pane.preferences().charSize.positionSymbols = 5;
    QCOMPARE(native.render(pane, 1),
             maps);  // Unimplemented categories have no rendering effects.
    pane.toggleList(STARSPane::List::Geographic);
    pane.preferences().brightness.lists = 25;
    auto lists = native.render(pane, 1);
    QCOMPARE(colors(lists, {1360, 500, 240, 200}), QSet<QRgb>{qRgb(0, 64, 0)});
    QCOMPARE(colors(lists, {700, 400, 200, 80}), QSet<QRgb>{qRgb(35, 35, 35)});
    QCOMPARE(colors(lists, {700, 520, 200, 80}),
             QSet<QRgb>{qRgb(119, 119, 119)});
  }
};
QTEST_GUILESS_MAIN(DisplayTest)
#include "display.moc"
