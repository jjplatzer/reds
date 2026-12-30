#include "store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <stdexcept>

namespace stars::ui {
namespace {
QJsonValue saveMasks(const CustomStipple& custom) {
  if (custom == CustomStipple{}) return QJsonValue::Undefined;
  QJsonArray rows;
  for (size_t i = 0; i < custom.masks.size(); ++i) {
    QString bits;
    for (auto row : custom.masks[i])
      bits += QStringLiteral("%1").arg(row, 8, 16, QLatin1Char('0'));
    rows.append(QJsonObject{{"bits", bits},
                            {"rgb", int(custom.colors[i])},
                            {"slot", int(custom.levels[i])}});
  }
  return rows;
}

CustomStipple loadMasks(const QJsonArray& rows) {
  CustomStipple result;
  if (rows.size() != 6) return {};
  for (int i = 0; i < 6; ++i) {
    const auto item = rows[i].toObject();
    const auto bits = item.value("bits").toString();
    const auto color = item.value("rgb").toInt(-1);
    const auto slot = item.value("slot").toInt(-1);
    if (bits.size() != 256 || color < 0 || color > 0xffffff || slot < 0 ||
        slot > 6)
      return {};
    result.colors[i] = color;
    result.levels[i] = slot;
    for (int y = 0; y < 32; ++y) {
      bool ok;
      result.masks[i][y] = QStringView(bits).mid(y * 8, 8).toUInt(&ok, 16);
      if (!ok) return {};
    }
  }
  return result;
}

void validate(const Profile& profile) {
  if (profile.id.isEmpty() || profile.name.trimmed().isEmpty() ||
      (profile.system != "TCW" && profile.system != "TDW") ||
      profile.artcc.isEmpty() || profile.facility.isEmpty() ||
      profile.position.section('/', 0, 0).isEmpty() ||
      profile.position.section('/', 1, 1).isEmpty()) {
    throw std::runtime_error("Invalid or incomplete profile");
  }
}
}  // namespace

ProfileStore::ProfileStore(const QString& path)
    : path_(path.isEmpty() ? QStandardPaths::writableLocation(
                                 QStandardPaths::AppDataLocation) +
                                 "/profiles.json"
                           : path) {}

QList<Profile> ProfileStore::load() const {
  QFile file(path_);
  if (!file.exists()) return {};
  if (!file.open(QIODevice::ReadOnly))
    throw std::runtime_error("Cannot read saved profiles");
  const auto document = QJsonDocument::fromJson(file.readAll());
  const auto root = document.object();
  if (root.value("version").toInt() != 1 || !root.value("profiles").isArray()) {
    throw std::runtime_error("Invalid or unsupported profiles file");
  }
  QList<Profile> profiles;
  for (const auto& value : root.value("profiles").toArray()) {
    const auto object = value.toObject();
    Profile profile{
        object.value("id").toString(),
        object.value("name").toString(),
        object.value("system").toString(),
        object.value("artcc").toString(),
        object.value("facility").toString(),
        object.value("position").toString(),
        QDate::fromString(object.value("created_date").toString(), Qt::ISODate),
        object.value("tcp").toString()};
    const auto stored = object.value("colors");
    if (!stored.isUndefined() && !stored.isObject())
      throw std::runtime_error("Invalid profile palette");
    auto colors = stored.toObject();
    if (object.contains("bkc_ceiling") && !colors.contains("BackgroundCeiling"))
      colors.insert("BackgroundCeiling", object.value("bkc_ceiling"));
    for (auto it = colors.begin(); it != colors.end(); ++it) {
      QColor color(it.value().toString());
      if (!color.isValid()) throw std::runtime_error("Invalid profile color");
      profile.colors.insert(it.key(), color);
    }
    const auto font = object.value("font_set").toString("B");
    if (font != "A" && font != "B")
      throw std::runtime_error("Invalid profile font set");
    profile.fontSetB = font == "B";
    const auto prefSets = object.value("pref_sets");
    if (!prefSets.isUndefined() && !prefSets.isObject())
      throw std::runtime_error("Invalid profile preference sets");
    profile.prefSets = prefSets.toObject();
    profile.menuSettings = object.value("menu_settings").toObject();
    profile.atpaDirections = object.value("atpa_directions").toObject();
    profile.mciDefaultCode = object.value("mci_default_code").toString("0477");
    profile.alertDuration = object.value("alert_duration_seconds")
                                .toInt(defaultAlertDurationSeconds);
    if (profile.alertDuration < 0)
      profile.alertDuration = defaultAlertDurationSeconds;
    profile.caLookahead =
        object.value("ca_lookahead_seconds").toInt(defaultCaLookaheadSeconds);
    if (profile.caLookahead < 0)
      profile.caLookahead = defaultCaLookaheadSeconds;
    profile.coordinationSettings = object.value("coordination_list").toObject();
    profile.vfrList = object.value("vfr_list").toObject();
    profile.beaconSymbols = object.value("beacon_symbols").toObject();
    if (object.value("vfr_symbol").isBool())
      profile.vfrSymbol = object.value("vfr_symbol").toBool();
    const auto stipple = object.value("wx_stipple");
    profile.customStipple = loadMasks(object.value("wx_masks").toArray());
    const int textColor = object.value("wx_text_rgb").toInt(0xffffff);
    if (textColor >= 0 && textColor <= 0xffffff)
      profile.customStipple.textColor = textColor;
    if (stipple == "custom")
      profile.stipple = WxStipple::Custom;
    else if (stipple == "experimental")
      profile.stipple = WxStipple::Experimental;
    else if (stipple == "faa" ||
             (stipple.isUndefined() && object.value("faa_wx_stipple").toBool()))
      profile.stipple = WxStipple::Faa;
    for (const auto& code : object.value("subset_symbols").toArray())
      if (code.isString()) profile.subsetSymbols.append(code.toString());
    validate(profile);
    profiles.append(profile);
  }
  return profiles;
}

QList<Profile> ProfileStore::create(Profile profile) const {
  profile.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  profile.name = profile.name.trimmed();
  profile.createdDate = QDate::currentDate();
  validate(profile);
  return update([&](QList<Profile>& profiles) { profiles.append(profile); });
}

QList<Profile> ProfileStore::edit(const QString& id, const QString& name,
                                  const QString& position,
                                  const QString& tcp) const {
  if (name.trimmed().isEmpty() || name.trimmed().size() > 120)
    throw std::runtime_error(
        "Enter a profile name between 1 and 120 characters");
  return update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.name = name.trimmed();
        profile.position = position;
        profile.tcp = tcp;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setPrefSets(const QString& id, const QJsonObject& previous,
                               const QJsonObject& updated) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        if (profile.prefSets != previous)
          throw std::runtime_error("PREF SETS CHANGED - REOPEN PROFILE");
        profile.prefSets = updated;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setMenuSetting(const QString& id, const QString& key,
                                  const QJsonValue& value) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.menuSettings.insert(key, value);
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}
void ProfileStore::setAtpaDirections(const QString& id,
                                     const QJsonObject& rules) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.atpaDirections = rules;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}
void ProfileStore::setAlertRules(const QString& id, int seconds,
                                 const QString& code) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.mciDefaultCode = code;
        profile.alertDuration = seconds;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}
void ProfileStore::setCaLookahead(const QString& id, int seconds) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.caLookahead = seconds;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setCoordinationSettings(const QString& id,
                                           const QJsonObject& settings) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.coordinationSettings = settings;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setVfrList(const QString& id,
                              const QJsonObject& settings) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.vfrList = settings;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setBeaconSymbols(const QString& id,
                                    const QJsonObject& symbols) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.beaconSymbols = symbols;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setVfrSymbol(const QString& id,
                                std::optional<bool> value) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.vfrSymbol = value;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setSubsetSymbols(const QString& id,
                                    const QStringList& codes) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.subsetSymbols = codes;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setCustomStipple(const QString& id,
                                    const CustomStipple& custom) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.customStipple = custom;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setStipple(const QString& id, WxStipple mode) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.stipple = mode;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setFontSetB(const QString& id, bool setB) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        profile.fontSetB = setB;
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

void ProfileStore::setColors(const QString& id,
                             const ColorOverrides& changes) const {
  update([&](QList<Profile>& profiles) {
    for (auto& profile : profiles)
      if (profile.id == id) {
        applyColorChanges(profile.colors, changes);
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

QList<Profile> ProfileStore::remove(const QString& id) const {
  return update([&](QList<Profile>& profiles) {
    for (qsizetype i = 0; i < profiles.size(); ++i)
      if (profiles[i].id == id) {
        profiles.removeAt(i);
        return;
      }
    throw std::runtime_error("Profile no longer exists");
  });
}

QList<Profile> ProfileStore::update(
    const std::function<void(QList<Profile>&)>& mutate) const {
  if (!QDir().mkpath(QFileInfo(path_).absolutePath()))
    throw std::runtime_error("Cannot create profile directory");
  QLockFile lock(path_ + ".lock");
  if (!lock.tryLock())
    throw std::runtime_error(
        "Profiles are being updated by another STARS window. Please try "
        "again.");
  // Reload under the lock so two application windows cannot overwrite each
  // other.
  auto profiles = load();
  mutate(profiles);
  QJsonArray array;
  for (const auto& entry : profiles) {
    QJsonObject colors;
    for (auto it = entry.colors.cbegin(); it != entry.colors.cend(); ++it)
      colors.insert(it.key(), it->name());
    array.append(QJsonObject{
        {"id", entry.id},
        {"name", entry.name},
        {"system", entry.system},
        {"artcc", entry.artcc},
        {"facility", entry.facility},
        {"position", entry.position},
        {"created_date",
         entry.createdDate.isValid()
             ? QJsonValue(entry.createdDate.toString(Qt::ISODate))
             : QJsonValue()},
        {"menu_settings", entry.menuSettings},
        {"atpa_directions", entry.atpaDirections},
        {"mci_default_code", entry.mciDefaultCode},
        {"alert_duration_seconds", entry.alertDuration},
        {"ca_lookahead_seconds", entry.caLookahead},
        {"coordination_list", entry.coordinationSettings},
        {"vfr_list", entry.vfrList},
        {"beacon_symbols", entry.beaconSymbols},
        {"vfr_symbol", entry.vfrSymbol ? QJsonValue(*entry.vfrSymbol)
                                       : QJsonValue(QJsonValue::Undefined)},
        {"subset_symbols", QJsonArray::fromStringList(entry.subsetSymbols)},
        {"tcp", entry.tcp},
        {"font_set", entry.fontSetB ? "B" : "A"},
        {"colors", colors},
        {"wx_masks", saveMasks(entry.customStipple)},
        {"wx_text_rgb", int(entry.customStipple.textColor)},
        {"wx_stipple", entry.stipple == WxStipple::Custom ? "custom"
                       : entry.stipple == WxStipple::Experimental
                           ? "experimental"
                       : entry.stipple == WxStipple::Faa ? "faa"
                                                         : "standard"},
        {"pref_sets", entry.prefSets}});
  }
  const auto data =
      QJsonDocument(QJsonObject{{"version", 1}, {"profiles", array}}).toJson();
  QSaveFile file(path_);
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() ||
      !file.commit()) {
    throw std::runtime_error("Cannot save profiles");
  }
  return profiles;
}

}  // namespace stars::ui
