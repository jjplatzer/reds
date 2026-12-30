#pragma once

#include <QDate>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <functional>
#include <optional>

#include "../stars/ca.h"
#include "../stars/nexrad.h"
#include "palette.h"

namespace stars::ui {

struct Profile {
  QString id;
  QString name;
  QString system;
  QString artcc;
  QString facility;
  // CRC adaptation ID / position ID, as returned by ProfileCatalog.
  QString position;
  QDate createdDate;
  QString tcp;
  bool fontSetB = true;
  ColorOverrides colors;
  WxStipple stipple = WxStipple::Standard;
  CustomStipple customStipple;
  QJsonObject prefSets;
  QJsonObject atpaDirections;
  QJsonObject menuSettings;
  QStringList subsetSymbols;
  std::optional<bool> vfrSymbol;
  QJsonObject coordinationSettings;
  QJsonObject vfrList;
  QJsonObject beaconSymbols;
  QString mciDefaultCode = "0477";
  int alertDuration = defaultAlertDurationSeconds;
  int caLookahead = defaultCaLookaheadSeconds;
};

class ProfileStore {
 public:
  explicit ProfileStore(const QString& path = {});
  QList<Profile> load() const;
  QList<Profile> create(Profile profile) const;
  QList<Profile> edit(const QString& id, const QString& name,
                      const QString& position, const QString& tcp) const;
  void setPrefSets(const QString& id, const QJsonObject& previous,
                   const QJsonObject& updated) const;
  void setMenuSetting(const QString& id, const QString& key,
                      const QJsonValue& value) const;
  void setAtpaDirections(const QString& id, const QJsonObject& rules) const;
  void setAlertRules(const QString& id, int seconds, const QString& code) const;
  void setCaLookahead(const QString& id, int seconds) const;
  void setCoordinationSettings(const QString& id,
                               const QJsonObject& settings) const;
  void setVfrList(const QString& id, const QJsonObject& settings) const;
  void setBeaconSymbols(const QString& id, const QJsonObject& symbols) const;
  void setVfrSymbol(const QString& id, std::optional<bool> value) const;
  void setSubsetSymbols(const QString& id, const QStringList& codes) const;
  void setCustomStipple(const QString& id, const CustomStipple& custom) const;
  void setStipple(const QString& id, WxStipple mode) const;
  void setFontSetB(const QString& id, bool setB) const;
  void setColors(const QString& id, const ColorOverrides& changes) const;
  QList<Profile> remove(const QString& id) const;

 private:
  QList<Profile> update(
      const std::function<void(QList<Profile>&)>& mutate) const;
  QString path_;
};

}  // namespace stars::ui
