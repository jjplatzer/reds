#pragma once
#include <QByteArray>
#include <QJsonObject>

namespace stars {
QString airportNameAndCity(const QString& code);
QJsonObject parseJson(const QByteArray& bytes);
}  // namespace stars
