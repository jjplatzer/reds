#include "dcb.h"

#include <SDL3/SDL.h>

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

#include "../renderer/gpu.h"
#include "../util/resources.h"
#include "font.h"

using namespace stars;
using stars::util::readCompressedResource;
namespace {
constexpr int width = 1600;
bool click(Dcb& dcb, const QString& text) {
  auto buttons = dcb.layout(width);
  for (auto i = buttons.rbegin(); i != buttons.rend(); ++i)
    if (i->text == text && !i->disabled) {
      dcb.motion(i->rect.center());
      dcb.press(width);
      dcb.release();
      return true;
    }
  return false;
}
QJsonObject config(const QString& id) {
  return QJsonDocument::fromJson(
             readCompressedResource(":/resources/config/" + id + ".json.zst"))
      .object();
}
}  // namespace
class DcbTest : public QObject {
  Q_OBJECT
 private slots:
  void leaderScrollInput() {
    Dcb dcb;
    const auto selected = [&]() -> QString {
      for (const auto& button : dcb.layout(width))
        if (button.selected && button.control.startsWith("LDR "))
          return button.text;
      return {};
    };
    for (const QString& initial :
         {QString("LDR LEN\n1"), QString("LDR DIR\nN")}) {
      QVERIFY(click(dcb, initial));
      QCOMPARE(selected(), initial);
      dcb.adjustMotion(-24);
      QCOMPARE(selected(), initial);
      dcb.wheel(1, width);
      QVERIFY(selected() != initial);
      dcb.wheel(-1, width);
      QCOMPARE(selected(), initial);
      QVERIFY(click(dcb, initial));
      QVERIFY(!dcb.adjusting());
    }
  }
  void prefDoneOnRelease() {
    Dcb dcb;
    dcb.openPref();
    for (const auto& button : dcb.layout(width)) {
      if (button.text != "DONE") continue;
      dcb.motion(button.rect.center());
      dcb.press(width);
      QCOMPARE(dcb.page(), Dcb::Page::Pref);
      dcb.motion({-1, -1});
      dcb.release();
      QCOMPARE(dcb.page(), Dcb::Page::Pref);
      QVERIFY(click(dcb, "DONE"));
      QCOMPARE(dcb.page(), Dcb::Page::Main);
      return;
    }
    QFAIL("Missing PREF DONE button");
  }
  void referenceLayouts() {
    const QMap<QString, QString> menus = {
        {"main", ""},           {"aux", "SHIFT"},
        {"maps", "MAPS"},       {"brite", "BRITE"},
        {"char", "CHAR\nSIZE"}, {"pref", "PREF"},
        {"ssa", "SSA\nFILTER"}, {"gi", "GI TEXT\nFILTER"},
        {"tpa", "TPA/\nATPA"}};
    for (auto it = menus.begin(); it != menus.end(); ++it) {
      Dcb dcb(config("N90"), {}, "2A");
      if (it.key() == "tpa") QVERIFY(click(dcb, "SHIFT"));
      if (!it.value().isEmpty()) QVERIFY(click(dcb, it.value()));
      if (it.key() == "ssa")
        QVERIFY(click(dcb, "ALL"));  // REDS reference was captured with ALL on.
      QFile file(QString::fromUtf8(STARS_DCB_REFERENCE) + "/" + it.key() +
                 "-1.json");
      QVERIFY(file.open(QIODevice::ReadOnly));
      const auto reference = QJsonDocument::fromJson(file.readAll()).array();
      const auto actual = dcb.layout(width);
      QCOMPARE(actual.size(), std::size_t(reference.size()));
      for (int i = 0; i < reference.size(); ++i) {
        const auto r = reference[i].toObject();
        const auto& a = actual[i];
        const int flags = r["flags"].toInt();
        QCOMPARE(a.text, r["text"].toString());
        QCOMPARE(a.selected, r["selected"].toBool());
        QCOMPARE(a.rect.x(), r["x"].toDouble());
        QCOMPARE(a.rect.y(), r["y"].toDouble());
        QCOMPARE(a.disabled, bool(flags & 32));
        QCOMPARE(a.unsupported, bool(flags & 64));
        QCOMPARE(a.rect.width(), flags & 4 ? 36. : 72.);
        QCOMPARE(a.rect.height(), flags & 2 ? 36. : 72.);
      }
    }
  }
  void renderPages_data() {
    QTest::addColumn<bool>("setB");
    QTest::newRow("A") << false;
    QTest::newRow("B") << true;
  }
  void renderPages() {
    if (!qEnvironmentVariableIsSet("STARS_TEST_DCB"))
      QSKIP("Requires native SDL GPU access");
    QFETCH(bool, setB);
    QVERIFY(SDL_InitSubSystem(SDL_INIT_VIDEO));
    auto* device = SDL_CreateGPUDevice(stars::renderer::Gpu::shaderFormats,
                                       false, nullptr);
    QVERIFY2(device, SDL_GetError());
    {
      using namespace stars::renderer;
      Gpu gpu(device);
      const auto font = loadFont(
          setB);  // Original references use A; B has separate captures.
      const auto atlas =
          gpu.texture(font.atlasWidth, font.atlasHeight,
                      SDL_GPU_TEXTUREFORMAT_R8_UNORM, font.pixels);
      for (int scale : {1, 2})
        for (const auto* page :
             {"main", "aux", "maps", "brite", "char", "pref", "ssa", "gi",
              "tpa", "hover", "pressed", "selected", "narrow"}) {
          Dcb dcb(config("N90"), {}, "2A");
          const QMap<QString, QString> menu = {
              {"aux", "SHIFT"},         {"maps", "MAPS"},
              {"brite", "BRITE"},       {"char", "CHAR\nSIZE"},
              {"pref", "PREF"},         {"ssa", "SSA\nFILTER"},
              {"gi", "GI TEXT\nFILTER"}};
          if (QString(page) == "tpa") {
            QVERIFY(click(dcb, "SHIFT"));
            QVERIFY(click(dcb, "TPA/\nATPA"));
          } else if (menu.contains(page))
            QVERIFY(click(dcb, menu[page]));
          if (QString(page) == "ssa") QVERIFY(click(dcb, "ALL"));
          dcb.motion({-1, -1});
          int renderWidth = width;
          const QString scenario(page);
          if (scenario == "hover" || scenario == "pressed" ||
              scenario == "selected") {
            dcb.motion(scenario == "selected" ? QPointF(252, 54)
                                              : QPointF(36, 36));
            if (scenario != "hover") dcb.press(width);
          }
          if (scenario == "narrow") {
            QVERIFY(click(dcb, "MAPS"));
            renderWidth = 700;
            dcb.motion({20, 20});
            for (int i = 0; i < 50; ++i) dcb.wheel(1, renderWidth);
            dcb.motion({-1, -1});
          }
          CmdBuffer cb;
          cb.clearRGB({0, 0, 0});
          dcb.draw(cb, font, atlas, renderWidth, 100, renderWidth * scale,
                   100 * scale, 0);
          SDL_GPUTextureCreateInfo info{};
          info.type = SDL_GPU_TEXTURETYPE_2D;
          info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
          info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
          info.width = renderWidth * scale;
          info.height = 100 * scale;
          info.layer_count_or_depth = 1;
          info.num_levels = 1;
          auto* texture = SDL_CreateGPUTexture(device, &info);
          QVERIFY2(texture, SDL_GetError());
          auto* command = SDL_AcquireGPUCommandBuffer(device);
          QVERIFY2(command, SDL_GetError());
          gpu.encode(command, texture, info.format, info.width, info.height,
                     gpu.prepare(cb, info.width, info.height));
          QVERIFY(SDL_SubmitGPUCommandBuffer(command));
          auto pixels = gpu.read(texture, info.format, info.width, info.height,
                                 {0, 0, int(info.width), int(info.height)});
          auto image = QImage(pixels.data(), info.width, info.height,
                              QImage::Format_RGBA8888)
                           .mirrored(false, true)
                           .copy(0, 0, renderWidth * scale, 72 * scale);
          SDL_ReleaseGPUTexture(device, texture);
          const auto name = QString("%1-%2.png").arg(page).arg(scale);
          const auto capture = qEnvironmentVariable("STARS_DCB_CAPTURE");
          if (!capture.isEmpty()) {
            QDir().mkpath(capture);
            QVERIFY(image.save(capture + "/" + name));
          }
        // Bundled pixel references come from macOS OpenGL. Other
        // platforms can supply references from their own REDS backend.
#ifdef __APPLE__
          const auto reference = qEnvironmentVariable(
              "STARS_DCB_REFERENCE",
              QString::fromUtf8(STARS_DCB_REFERENCE) + (setB ? "/b" : ""));
#else
          const auto reference = qEnvironmentVariable("STARS_DCB_REFERENCE");
#endif
          if (!reference.isEmpty()) {
            QImage expected(reference + "/" + name);
            QVERIFY(!expected.isNull());
            QCOMPARE(image.size(), expected.size());
            int differences = 0;
            for (int y = 0; y < image.height(); ++y)
              for (int x = 0; x < image.width(); ++x)
                if (image.pixelColor(x, y) != expected.pixelColor(x, y))
                  ++differences;
            QVERIFY2(differences == 0,
                     qPrintable(name + ": " + QString::number(differences) +
                                " different pixels"));
          }
        }
    }
    SDL_DestroyGPUDevice(device);
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
  }
  void navigation() {
    for (const auto& pair : std::vector<std::pair<QString, Dcb::Page>>{
             {"MAPS", Dcb::Page::Maps},
             {"BRITE", Dcb::Page::Brite},
             {"CHAR\nSIZE", Dcb::Page::CharSize},
             {"PREF", Dcb::Page::Pref},
             {"SSA\nFILTER", Dcb::Page::SSA},
             {"GI TEXT\nFILTER", Dcb::Page::GI}}) {
      Dcb dcb;
      QVERIFY(click(dcb, pair.first));
      QCOMPARE(dcb.page(), pair.second);
      // Clicking the disabled main bar cannot dismiss a submenu.
      dcb.motion({36, 36});
      dcb.press(width);
      dcb.release();
      QCOMPARE(dcb.page(), pair.second);
      QVERIFY(click(dcb, "DONE"));
      QCOMPARE(dcb.page(), Dcb::Page::Main);
      QVERIFY(click(dcb, pair.first));
      QVERIFY(dcb.key("Escape"));
      QCOMPARE(dcb.page(), Dcb::Page::Main);
    }
    Dcb dcb;
    QVERIFY(click(dcb, "SHIFT"));
    QCOMPARE(dcb.page(), Dcb::Page::Aux);
    QVERIFY(click(dcb, "TPA/\nATPA"));
    QCOMPARE(dcb.page(), Dcb::Page::TPA);
    QVERIFY(click(dcb, "DONE"));
    QCOMPARE(dcb.page(), Dcb::Page::Aux);
    QVERIFY(click(dcb, "TPA/\nATPA"));
    QVERIFY(dcb.key("Escape"));
    QCOMPARE(dcb.page(), Dcb::Page::Aux);
    QVERIFY(click(dcb, "SHIFT"));
    QCOMPARE(dcb.page(), Dcb::Page::Main);
    QVERIFY(click(dcb, "CHAR\nSIZE"));
    QVERIFY(click(dcb, "DCB\n1"));
    dcb.key("2");
    QVERIFY(dcb.key("Escape"));
    QCOMPARE(dcb.page(), Dcb::Page::CharSize);
    QVERIFY(dcb.preview().isEmpty());
    QVERIFY(click(dcb, "DCB\n1"));
    dcb.key("Escape");
    dcb.key("Escape");
    QCOMPARE(dcb.page(), Dcb::Page::Main);
  }
  void ssaFilters() {
    Dcb dcb;
    QVERIFY(click(dcb, "SSA\nFILTER"));
    const auto selected = [&] {
      QSet<QString> fields;
      for (const auto& b : dcb.layout(width))
        if (b.control == "SSA field" && b.selected) fields.insert(b.text);
      return fields;
    };
    const QSet<QString> defaults{"TIME", "WX", "ALTSTG"};
    QCOMPARE(selected(), defaults);
    for (const auto& b : dcb.layout(width))
      if (b.control == "SSA field" && b.text != "ALL") {
        QVERIFY(click(dcb, b.text));
        QCOMPARE(selected().contains(b.text), !defaults.contains(b.text));
        QVERIFY(click(dcb, b.text));
      }
    QVERIFY(click(dcb, "RANGE"));
    QVERIFY(click(dcb, "ALL"));
    QCOMPARE(selected().size(), 28);
    QVERIFY(click(dcb, "ALL"));
    QCOMPARE(selected(), (QSet<QString>{"TIME", "WX", "ALTSTG", "RANGE"}));
    QVERIFY(click(dcb, "ALL"));
    QVERIFY(click(dcb, "WX"));
    QVERIFY(click(dcb, "DONE"));
    QVERIFY(click(dcb, "SSA\nFILTER"));
    QCOMPARE(selected(), (QSet<QString>{"TIME", "ALTSTG", "RANGE"}));
  }
  void weatherLevels() {
    Dcb dcb;
    for (int level = 1; level <= 6; ++level) {
      const auto label = "WX" + QString::number(level);
      QVERIFY(click(dcb, label));
      for (const auto& button : dcb.layout(width))
        if (button.weatherLevel)
          QCOMPARE(button.selected, button.weatherLevel != level);
      QVERIFY(click(dcb, "BRITE"));
      QVERIFY(click(dcb, "DONE"));
      for (const auto& button : dcb.layout(width))
        if (button.weatherLevel == level) QVERIFY(!button.selected);
      QVERIFY(click(dcb, label));
      for (const auto& button : dcb.layout(width))
        if (button.weatherLevel) QVERIFY(button.selected);
    }
  }
  void unimplementedOperationsAreInert() {
    Dcb dcb(config("N90"), {}, "2A");
    for (const auto* menu :
         {"", "MAPS", "BRITE", "CHAR\nSIZE", "PREF", "SSA\nFILTER",
          "GI TEXT\nFILTER", "SHIFT", "TPA/\nATPA"}) {
      if (QString(menu) == "TPA/\nATPA") QVERIFY(click(dcb, "SHIFT"));
      if (*menu) QVERIFY(click(dcb, menu));
      auto before = dcb.layout(width);
      for (const auto& button : before)
        if (!button.navigates && !button.disabled && button.control.isEmpty() &&
            !button.weatherLevel) {
          dcb.motion(button.rect.center());
          dcb.press(width);
          dcb.release();
          auto after = dcb.layout(width);
          QCOMPARE(after.size(), before.size());
          for (std::size_t i = 0; i < after.size(); ++i) {
            QCOMPARE(after[i].text, before[i].text);
            QCOMPARE(after[i].selected, before[i].selected);
          }
        }
      if (dcb.page() == Dcb::Page::Aux)
        QVERIFY(click(dcb, "SHIFT"));
      else if (dcb.page() != Dcb::Page::Main) {
        QVERIFY(click(dcb, "DONE"));
        if (dcb.page() == Dcb::Page::Aux) QVERIFY(click(dcb, "SHIFT"));
      }
    }
  }
  void positionMaps() {
    // N90/2A, as in CRC and the REDS map-group export. Preserve gaps.
    Dcb dcb(config("N90"), {}, "2A");
    auto main = dcb.layout(width);
    auto map = [&](const auto& buttons, int x, int y) {
      for (auto i = buttons.rbegin(); i != buttons.rend(); ++i)
        if (i->rect.topLeft() == QPointF(x, y)) return i->text;
      return QString("missing");
    };
    QCOMPARE(map(main, 5 * 72, 0).section('\n', 0, 0), "221");
    QCOMPARE(map(main, 5 * 72, 36).section('\n', 0, 0), "220");
    QCOMPARE(map(main, 6 * 72, 36), "");
    QVERIFY(click(dcb, "MAPS"));
    auto maps = dcb.layout(width);
    QCOMPARE(map(maps, 6 * 72, 0), "200\nJFK");
    QCOMPARE(map(maps, 6 * 72, 36), "204\n31L_R");
    QCOMPARE(map(maps, 7 * 72, 36), "202\n13L_R");
    QCOMPARE(map(maps, 20 * 72, 0), "GEO\nMAPS");
    QCOMPARE(map(maps, 21 * 72, 36), "CURRENT");
  }
  void giAirports() {
    auto dcb = Dcb::load("N90/01GAPSKE7VB3ZEB57HJRA0VH8D", "2A");
    QCOMPARE(dcb.layout(width).front().text, "RANGE\n50");
    QVERIFY(click(dcb, "GI TEXT\nFILTER"));
    const auto buttons = dcb.layout(width);
    const auto start = buttons.size() - 11;
    QCOMPARE(buttons[start].text, "MAIN");
    QVERIFY(buttons[start].selected);
    QCOMPARE(buttons[start + 1].text, "GI 1\nFRG");
    QVERIFY(!buttons[start + 1].selected);
    QCOMPARE(buttons[start + 2].text, "GI 2\nISP");
  }
  void allAdaptedMapSlots() {
    const QDir directory(":/resources/config");
    for (const auto& file : directory.entryList({"*.json.zst"}, QDir::Files)) {
      auto data = config(file.section('.', 0, 0));
      QMap<int, QString> names;
      for (const auto& value : data["videoMaps"].toArray()) {
        auto m = value.toObject();
        auto name = m["shortName"].toString().trimmed();
        if (name.isEmpty()) name = m["name"].toString().trimmed();
        if (int id = m["starsId"].toInt())
          names[id] = QString::number(id) + "\n" + name;
      }
      for (const auto& value :
           data["starsConfiguration"].toObject()["mapGroups"].toArray()) {
        auto group = value.toObject();
        auto tcps = group["tcps"].toArray();
        if (tcps.isEmpty()) continue;
        Dcb dcb(data, {}, tcps.first().toString());
        auto ids = group["mapIds"].toArray();
        auto main = dcb.layout(width);
        for (int i = 0; i < 6; ++i)
          QCOMPARE(main.at(7 + i).text, names.value(ids.at(i).toInt()));
        QVERIFY(click(dcb, "MAPS"));
        auto maps = dcb.layout(width);
        // Drawn after the main bar and DONE/CLR ALL. Last four slots are
        // categories.
        const auto first = maps.size() - 32;
        for (int i = 0; i < 28; ++i)
          QCOMPARE(maps.at(first + i).text, names.value(ids.at(6 + i).toInt()));
      }
    }
  }
  void scrolling() {
    Dcb dcb;
    dcb.motion({20, 20});
    for (int i = 0; i < 50; ++i) dcb.wheel(1, 350);
    QCOMPARE(dcb.scroll(), float(19 * 72 - 350));
    auto layout = dcb.layout(350);
    QCOMPARE(layout.back().text, "SHIFT");
    QCOMPARE(layout.back().rect.right(), 350.);
    dcb.motion(layout.back().rect.center());
    dcb.press(350);
    dcb.release();
    QCOMPARE(dcb.page(), Dcb::Page::Aux);
    dcb.layout(width);
    QCOMPARE(dcb.scroll(), 0.f);
    dcb.motion({20, 100});
    dcb.wheel(1, 350);
    QCOMPARE(dcb.scroll(), 0.f);
  }
};
QTEST_GUILESS_MAIN(DcbTest)
#include "dcb.moc"
