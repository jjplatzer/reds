#include "packages.h"

#include <QDir>
#include <QNetworkReply>
#include <QTimer>
#include <utility>

namespace stars::aviation {
TerrainPackages::TerrainPackages(QObject* parent, QUrl base,
                                 const QByteArray& manifest,
                                 std::function<void(QString)> invalidate)
    : QObject(parent),
      base_(std::move(base)),
      invalidate_(std::move(invalidate)) {
  for (const auto& line : manifest.split('\n')) {
    auto digest = QByteArray::fromHex(line.left(64));
    if (digest.size() == 32 && line.mid(64, 2) == "  ")
      hashes_.insert(QString::fromLatin1(line.mid(66)), digest);
  }
}

void TerrainPackages::request(const QString& path) {
  if (pending_.contains(path) ||
      !hashes_.contains(QFileInfo(path).fileName()) || QFile::exists(path))
    return;
  pending_.insert(path);
  queue_.enqueue(path);
  if (queue_.size() == 1) next();
}

void TerrainPackages::next() {
  if (queue_.isEmpty()) return;
  const auto path = queue_.head();
  const QFileInfo info(path);
  const auto name = info.fileName();
  auto finish = [this, path](bool success) {
    queue_.dequeue();
    auto release = [this, path] {
      pending_.remove(path);
      invalidate_(path);
    };
    if (success)
      release();
    else {
      qWarning() << "Terrain package unavailable:" << path;
      QTimer::singleShot(60000, this, release);
    }
    next();
  };
  output_.setFileName(path);
  if (!info.dir().mkpath(".") || !output_.open(QIODevice::WriteOnly)) {
    finish(false);
    return;
  }
  hash_.reset();
  QNetworkRequest request(base_.resolved(QUrl(name)));
  request.setTransferTimeout(30000);
  auto* reply = network_.get(request);
  reply->setReadBufferSize(256 * 1024);
  connect(reply, &QIODevice::readyRead, this, [this, reply] {
    const auto bytes = reply->readAll();
    // 400 frames of at most 90,000 bytes plus the offset table.
    if (output_.pos() + bytes.size() > 36001604 ||
        output_.write(bytes) != bytes.size()) {
      reply->abort();
      return;
    }
    hash_.addData(bytes);
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply, name, finish] {
    reply->deleteLater();
    const bool valid =
        reply->error() == QNetworkReply::NoError &&
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() ==
            200 &&
        hash_.result() == hashes_.value(name);
    if (!valid) output_.cancelWriting();
    finish(output_.commit() && valid);
  });
}
}  // namespace stars::aviation
