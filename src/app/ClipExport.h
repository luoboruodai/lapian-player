#pragma once

#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <memory>
#include <optional>

#include "media/FrameIndex.h"
#include "media/MediaInfo.h"

namespace lapian::app {

struct ClipSelection {
  QString videoPath;
  QString separateAudioPath;
  int videoStream = 0;
  int audioStream = -1;
  qint64 beginUs = 0;
  qint64 endUs = 0;  // First timestamp outside the inclusive A/B selection.
  qint64 lastDurationUs = 0;
  qint64 frames = 0;
  qint64 seekUs = 0;
};

std::optional<ClipSelection> SelectClip(const QString& video, const QString& separateAudio,
    const media::MediaInfo& info, const media::FrameIndex& index, qint64 in, qint64 out);

class ClipExport final : public QObject {
  Q_OBJECT
 public:
  explicit ClipExport(QObject* parent = nullptr);
  ~ClipExport() override;
  void Start(const ClipSelection& clip, const QString& destination);
  void Cancel();

 signals:
  void progress(int percent);
  // Empty error and saved=false means the user cancelled.
  void finished(bool saved, const QString& error);

 private:
  void ReadProgress();
  void Complete(int code, QProcess::ExitStatus status);

  std::unique_ptr<QTemporaryDir> stage_;
  QProcess process_;
  QString destination_;
  QByteArray diagnostic_;
  qint64 expected_ = 0;
  qint64 written_ = 0;
  bool cancelled_ = false;
};
}  // namespace lapian::app
