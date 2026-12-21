#pragma once

#include <QCryptographicHash>
#include <QHash>
#include <QNetworkAccessManager>
#include <QQueue>
#include <QSaveFile>
#include <QSet>
#include <functional>

namespace stars::aviation {

// One serialized transfer queue shared by the GUI panes. Only entries in
// the bundled manifest can enter the queue, at most once per package.
class TerrainPackages : public QObject {
 public:
  TerrainPackages(QObject* parent, QUrl base, const QByteArray& manifest,
                  std::function<void(QString)> invalidate);
  void request(const QString& path);

 private:
  void next();
  QUrl base_;
  QHash<QString, QByteArray> hashes_;
  std::function<void(QString)> invalidate_;
  QNetworkAccessManager network_;
  QQueue<QString> queue_;
  QSet<QString> pending_;
  QSaveFile output_;
  QCryptographicHash hash_{QCryptographicHash::Sha256};
};
}  // namespace stars::aviation
