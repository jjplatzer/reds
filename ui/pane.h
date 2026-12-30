#pragma once
#include <QImage>
#include <QObject>
#include <functional>
#include <memory>

#include "../stars/nexrad.h"
#include "../stars/prefs.h"
#include "palette.h"

namespace stars::net {
class TaisCache;
}
namespace stars::ui {
// Qt owns the lifecycle; the radar window and presentation use SDL GPU.
class Pane final : public QObject {
  Q_OBJECT
 public:
  explicit Pane(const QString& title, QObject* parent = nullptr,
                const QString& position = {}, const QString& tcp = {},
                const QString& suffix = {});
  void setAdaptation(const ColorOverrides& overrides,
                     std::function<void(const ColorOverrides&)> save);
  void configurePrefSets(const QJsonObject& sets, SavePrefSets save);
  using SaveMenuSetting =
      std::function<void(const QString&, const QJsonValue&)>;
  void configureMenu(const QJsonObject& settings, SaveMenuSetting save);
  void configureAtpa(QJsonObject rules,
                     std::function<void(const QJsonObject&)> save);
  void configureAlertRules(int seconds, QString code,
                           std::function<void(int, const QString&)> save);
  void configureCaLookahead(int seconds, std::function<void(int)> save);
  void configureCoordinationSettings(
      QJsonObject settings, std::function<void(const QJsonObject&)> save);
  void configureVfrList(QJsonObject settings,
                        std::function<void(const QJsonObject&)> save);
  void configureBeaconSymbols(QJsonObject symbols,
                              std::function<void(const QJsonObject&)> save);
  void configureVfrSymbol(std::optional<bool> value,
                          std::function<void(std::optional<bool>)> save);
  void configureSymbols(QStringList selected,
                        std::function<void(const QStringList&)> save);
  void configureCustomStipple(const CustomStipple& custom,
                              std::function<void(const CustomStipple&)> save);
  void configureStipple(WxStipple mode, std::function<void(WxStipple)> save);
  void configureFont(bool setB, std::function<void(bool)> save);
  ~Pane() override;
  QString title() const;
  const net::TaisCache& traffic() const;
  void raise();
  QImage snapshot(bool simulated = false);
 signals:
  void switchProfileRequested();
  void playRequested();
  void seekRequested(int seconds);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
}  // namespace stars::ui
