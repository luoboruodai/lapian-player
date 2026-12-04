#include "media/SnapshotCollection.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>

#include "media/SnapshotNaming.h"

namespace lapian::snapshot {
namespace {

const QString kOwnerFile = QStringLiteral(".lapian-snapshot-directory");
const QByteArray kOwnerTag("lapian:snapshot-directory:1\n");

QString IndexPath(const QDir& dir) {
  return dir.filePath(QStringLiteral("index.jsonl"));
}

// Never follow a path from an index. Match it against a direct child on disk.
QString IndexedPath(const QJsonObject& row, const QDir& dir) {
  const QString path = row.value(QStringLiteral("path")).toString();
  if (path.isEmpty()) return {};
  const QFileInfo info(QDir::cleanPath(dir.absoluteFilePath(QDir::fromNativeSeparators(path))));
  return info.absolutePath() == dir.absolutePath() ? info.absoluteFilePath() : QString();
}

struct ShotIndex {
  QList<QByteArray> lines;
  QSet<QString> otherParts;

  bool Read(const QDir& dir, const SnapshotCollection& collection, QString* error) {
    const QFileInfo info(IndexPath(dir));
    if (!info.exists() && !info.isSymLink()) return true;
    QFile file(info.absoluteFilePath());
    if (info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly)) {
      *error = QStringLiteral("无法读取截图清单：%1").arg(info.filePath());
      return false;
    }
    while (!file.atEnd()) {
      const QByteArray line = file.readLine();
      if (line.isEmpty()) break;
      lines.append(line);
      const auto row = QJsonDocument::fromJson(line).object();
      const auto cid = row.value(QStringLiteral("cid")).toInteger();
      if ((!row.isEmpty() && row.value(QStringLiteral("bvid")).toString() != collection.bvid) ||
          (cid > 0 && collection.cid > 0 && cid != collection.cid)) {
        otherParts.insert(IndexedPath(row, dir));
      }
    }
    if (file.error() == QFileDevice::NoError) return true;
    *error = file.errorString();
    return false;
  }

  bool Forget(const QDir& dir, const QSet<QString>& paths, QString* error) const {
    QByteArray kept;
    bool changed = false;
    for (const auto& line : lines) {
      const auto row = QJsonDocument::fromJson(line).object();
      if (paths.contains(IndexedPath(row, dir))) {
        changed = true;
      } else {
        kept.append(line);
      }
    }
    if (!changed) return true;
    if (kept.trimmed().isEmpty()) {
      if (QFile::remove(IndexPath(dir))) return true;
    } else {
      QSaveFile output(IndexPath(dir));
      if (output.open(QIODevice::WriteOnly) && output.write(kept) == kept.size() &&
          output.commit()) return true;
    }
    *error = QStringLiteral("未能更新截图清单：%1").arg(IndexPath(dir));
    return false;
  }
};

bool IsShot(const QFileInfo& info, const QString& base) {
  QString stem;
  return !info.isSymLink() && info.isFile() &&
         ParseSnapshotFrameFromName(info.fileName(), &stem) >= 0 && stem == base;
}

void RemoveEmptyFolder(const QDir& dir, bool allowUnmarked, QStringList* errors) {
  if (QFileInfo(dir.absolutePath()).isSymLink()) return;
  const bool owned = IsCreatedSnapshotDirectory(dir.absolutePath());
  if (!owned && !allowUnmarked) return;

  QStringList entries = dir.entryList(QDir::AllEntries | QDir::System | QDir::Hidden |
                                      QDir::NoDotAndDotDot);
  if (owned) entries.removeAll(kOwnerFile);
#ifdef Q_OS_MACOS
  // Finder can create this when the user opens the folder from the context menu.
  const QString finderName = QStringLiteral(".DS_Store");
  const QFileInfo finderInfo(dir.filePath(finderName));
  const bool finderMetadata = !finderInfo.isSymLink() && finderInfo.isFile();
  if (finderMetadata) entries.removeAll(finderName);
#endif
  if (!entries.isEmpty()) return;

#ifdef Q_OS_MACOS
  if (finderMetadata && !QFile::remove(finderInfo.absoluteFilePath())) {
    errors->append(QStringLiteral("未能清理空文件夹：%1").arg(dir.absolutePath()));
    return;
  }
#endif
  if (owned && !QFile::remove(dir.filePath(kOwnerFile))) {
    errors->append(QStringLiteral("未能清理空文件夹：%1").arg(dir.absolutePath()));
    return;
  }
  if (!QDir().rmdir(dir.absolutePath()) && dir.exists()) {
    if (owned) RecordCreatedSnapshotDirectory(dir.absolutePath());
    errors->append(QStringLiteral("未能移除截图文件夹：%1").arg(dir.absolutePath()));
  }
}

}  // namespace

void RecordCreatedSnapshotDirectory(const QString& path) {
  QFile marker(QDir(path).filePath(kOwnerFile));
  if (marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) marker.write(kOwnerTag);
}

bool IsCreatedSnapshotDirectory(const QString& path) {
  QFile marker(QDir(path).filePath(kOwnerFile));
  const QFileInfo info(marker);
  return info.isFile() && !info.isSymLink() && info.size() == kOwnerTag.size() &&
         marker.open(QIODevice::ReadOnly) && marker.readAll() == kOwnerTag;
}

QStringList SnapshotCollection::Files() const {
  QStringList result;
  for (const QString& path : directories) {
    const QDir dir(path);
    if (!dir.exists()) continue;
    ShotIndex index;
    QString error;
    if (!bvid.isEmpty() && !index.Read(dir, *this, &error)) continue;
    for (const QFileInfo& file : dir.entryInfoList(QDir::Files | QDir::NoSymLinks)) {
      if (IsShot(file, base) && !index.otherParts.contains(file.absoluteFilePath())) {
        result.append(file.absoluteFilePath());
      }
    }
  }
  result.removeDuplicates();
  return result;
}

SnapshotCollection::Cleanup SnapshotCollection::Remove(
    const QStringList& selected, bool removeUnmarkedFolders) const {
  Cleanup result;
  QSet<QString> pending;
  for (const QString& path : selected) pending.insert(QDir::fromNativeSeparators(path));
  for (const auto& path : directories) {
    const QDir dir(path);
    if (!dir.exists() || QFileInfo(path).isSymLink()) continue;
    QStringList names;
    for (const auto& item : pending) {
      const QFileInfo info(item);
      if (info.absolutePath() == dir.absolutePath() && IsShot(info, base)) names.append(item);
    }
    if (names.isEmpty()) continue;

    ShotIndex index;
    QString error;
    QLockFile lock(IndexPath(dir) + QStringLiteral(".lock"));
    if (!bvid.isEmpty()) {
      if (!lock.tryLock(0)) {
        result.errors.append(QStringLiteral("截图清单正忙或不可写：%1").arg(path));
        continue;
      }
      if (!index.Read(dir, *this, &error)) {
        result.errors.append(error);
        continue;
      }
    }
    QSet<QString> removed;
    for (const auto& item : names) {
      if (index.otherParts.contains(item)) continue;
      QFile file(item);
      if (file.remove()) {
        pending.remove(item);
        removed.insert(item);
        result.removed.append(item);
      } else {
        result.errors.append(QStringLiteral("%1：%2").arg(item, file.errorString()));
        pending.remove(item);
      }
    }
    if (!bvid.isEmpty()) {
      if (!index.Forget(dir, removed, &error)) result.errors.append(error);
      lock.unlock();
    }
    if (!removed.isEmpty()) RemoveEmptyFolder(dir, removeUnmarkedFolders, &result.errors);
  }
  if (!pending.isEmpty()) {
    result.errors.append(QStringLiteral("%1 张截图已移动或无法在当前视频下清理。").arg(pending.size()));
  }
  return result;
}

}  // namespace lapian::snapshot
