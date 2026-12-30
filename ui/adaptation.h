#pragma once
#include <QJsonObject>
#include <functional>
#include <memory>

#include "../renderer/font.h"
#include "../stars/ca.h"
#include "../stars/nexrad.h"
#include "palette.h"

class QDialog;

namespace stars::ui {
class Adaptation {
 public:
  Adaptation();
  ~Adaptation();
  using SaveColors = std::function<void(const ColorOverrides& changes,
                                        const ColorOverrides& updated)>;
  void configure(QList<PaletteColor> defaults, ColorOverrides overrides,
                 SaveColors save);
  void configureAtpa(QStringList ids, QJsonObject rules,
                     std::function<void(const QJsonObject&)> save) {
    volumes_ = std::move(ids);
    directions_ = std::move(rules);
    saveDirections_ = std::move(save);
  }
  void configureAlertRules(int seconds, QString code,
                           std::function<void(int, const QString&)> save) {
    mciDefaultCode_ = code;
    alertDuration_ = seconds;
    saveAlertDuration_ = std::move(save);
  }
  void configureCaLookahead(int seconds, std::function<void(int)> save) {
    caLookahead_ = seconds;
    saveCaLookahead_ = std::move(save);
  }
  void configureCoordinationSettings(
      QJsonObject defaults, QJsonObject settings,
      std::function<void(const QJsonObject&)> save) {
    coordinationDefaults_ = std::move(defaults);
    coordinationSettings_ = std::move(settings);
    saveCoordinationSettings_ = std::move(save);
  }
  void configureVfrList(QJsonObject settings,
                        std::function<void(const QJsonObject&)> save) {
    vfrList_ = std::move(settings);
    saveVfrList_ = std::move(save);
  }
  void configureBeaconSymbols(QJsonObject symbols,
                              std::function<void(const QJsonObject&)> save) {
    beaconSymbols_ = std::move(symbols);
    saveBeaconSymbols_ = std::move(save);
  }
  void configureVfrSymbol(bool enabled, std::function<void(bool)> save) {
    vfrSymbol_ = enabled;
    saveVfrSymbol_ = std::move(save);
  }
  void configureSymbols(QStringList codes, QStringList selected,
                        std::function<void(const QStringList&)> save);
  void configureCustomStipple(const CustomStipple& custom,
                              std::function<void(const CustomStipple&)> save) {
    custom_ = custom;
    saveCustom_ = std::move(save);
  }
  void configureStipple(WxStipple mode, std::function<void(WxStipple)> change);
  void configureFont(bool setB, std::function<void(bool)> change);
  void setPreviewFont(const renderer::FontSize& font);
  void open();

 private:
  int alertDuration_ = defaultAlertDurationSeconds;
  QString mciDefaultCode_ = "0477";
  std::function<void(int, const QString&)> saveAlertDuration_;
  int caLookahead_ = defaultCaLookaheadSeconds;
  std::function<void(int)> saveCaLookahead_;
  QStringList volumes_;
  QJsonObject directions_;
  std::function<void(const QJsonObject&)> saveDirections_;
  QJsonObject coordinationDefaults_, coordinationSettings_;
  QJsonObject vfrList_;
  QJsonObject beaconSymbols_;
  std::function<void(const QJsonObject&)> saveCoordinationSettings_;
  std::function<void(const QJsonObject&)> saveVfrList_;
  std::function<void(const QJsonObject&)> saveBeaconSymbols_;
  bool vfrSymbol_ = true;
  std::function<void(bool)> saveVfrSymbol_;
  QStringList codes_, subsetSymbols_;
  std::function<void(const QStringList&)> saveSymbols_;
  const renderer::FontSize* previewFont_{};
  CustomStipple custom_;
  std::function<void(const CustomStipple&)> saveCustom_;
  WxStipple stipple_ = WxStipple::Standard;
  std::function<void(WxStipple)> changeStipple_;
  bool setB_ = true;
  std::function<void(bool)> changeFont_;
  QList<PaletteColor> defaults_;
  ColorOverrides overrides_;
  SaveColors save_;
  std::unique_ptr<QDialog> dialog_;
};
}  // namespace stars::ui
