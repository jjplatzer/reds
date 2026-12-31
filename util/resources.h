#pragma once

#include <QByteArray>
#include <QString>

namespace stars::util {

// An explicit local catalogue replaces the bundled snapshot.
QString feedCataloguePath(QString directory = {});

QByteArray readCompressedResource(const QString& path,
                                  qsizetype maximumSize = 8 * 1024 * 1024);

}  // namespace stars::util
