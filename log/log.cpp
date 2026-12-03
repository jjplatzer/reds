#include "log.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QMutex>
#include <QStandardPaths>
#include <QSysInfo>
#include <cstdio>

namespace stars::log {
namespace {
QString path;
QMutex mutex;
int threshold;
constexpr qint64 limit = 32 * 1024 * 1024;
void write(QtMsgType type, const QMessageLogContext& context,
           const QString& message) {
  const int level = type == QtDebugMsg      ? 0
                    : type == QtInfoMsg     ? 1
                    : type == QtWarningMsg  ? 2
                    : type == QtCriticalMsg ? 3
                                            : 4;
  if (level >= 2)
    fprintf(stderr, "%s\n",
            qPrintable(qFormatLogMessage(type, context, message)));
  if (level < threshold) return;
  constexpr const char* names[]{"debug", "info", "warn", "error", "fatal"};
  QJsonObject entry{
      {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
      {"level", names[level]},
      {"component", context.category},
      {"pid", QCoreApplication::applicationPid()},
      {"message", message}};
  auto line = QJsonDocument(entry).toJson(QJsonDocument::Compact) + '\n';
  QMutexLocker guard(&mutex);
  QLockFile lock(path + ".lock");
  if (!lock.tryLock(100)) return;
  QFile file(path);
  if (file.size() + line.size() > limit && file.exists()) {
    QString backup = path + ".1";
    if (QFile::exists(backup) && !QFile::remove(backup)) return;
    if (!file.rename(backup)) return;
    file.setFileName(path);
  }
  if (file.open(QIODevice::WriteOnly | QIODevice::Append)) file.write(line);
}
}  // namespace
void install() {
  QString dir = qEnvironmentVariable("STARS_LOG_DIR");
  if (dir.isEmpty())
    dir =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) +
        "/logs";
  path = QDir(dir).filePath("stars.slog");
  QFile probe(path);
  if (!QDir().mkpath(dir) ||
      !probe.open(QIODevice::WriteOnly | QIODevice::Append)) {
    qWarning() << "Cannot open STARS log" << path;
    return;
  }
  probe.close();
  const auto level = qEnvironmentVariable("STARS_LOG_LEVEL").toLower();
  threshold = level == "debug"                        ? 0
              : level == "warn" || level == "warning" ? 2
              : level == "error"                      ? 3
                                                      : 1;
  qInstallMessageHandler(write);
  qInfo() << "STARS started" << QSysInfo::prettyProductName()
          << QSysInfo::currentCpuArchitecture() << "Qt" << qVersion();
}
}  // namespace stars::log
