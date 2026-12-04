#pragma once

#include <QSet>
#include <QStringList>

namespace lapian::snapshot {

// Reads and deletes only PNGs in the two screenshot locations for this video.
struct SnapshotCollection {
  QString base;
  QStringList directories;
  QString bvid;
  qint64 cid = 0;

  QStringList Files() const;

  struct Cleanup {
    QStringList removed;
    QStringList errors;
  };
  Cleanup Remove(const QStringList& selected, bool removeUnmarkedFolders) const;
};

QStringList LocalSnapshotDirectories(const QString& video, const QString& pictures);
QStringList OnlineSnapshotDirectories(const QString& bvid, const QString& pictures,
                                      const QString& onlineRoot);
bool IsCreatedSnapshotDirectory(const QString& path);
void RecordCreatedSnapshotDirectory(const QString& path);

}  // namespace lapian::snapshot
