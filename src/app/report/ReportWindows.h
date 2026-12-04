#pragma once

#include "app/report/ReportFrames.h"
#include "media/SnapshotCollection.h"
#include <QHash>
#include <QObject>
#include <functional>

class QWidget;
class SnapshotService;

namespace lapian::report {

// A report remains associated with its source even when the player switches films.
class ReportWindows final : public QObject {
 public:
  explicit ReportWindows(QWidget* player);
  ~ReportWindows() override;
  bool Activate(const QString& key);
  void Prepare(const QString& key, ReportSource source, snapshot::SnapshotCollection screenshots,
               SnapshotService* writer, std::function<void()> refresh);
  bool CloseAll();

 private:
  class Session;
  QWidget* player_;
  QHash<QString, Session*> sessions_;
};
}  // namespace lapian::report
