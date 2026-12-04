#pragma once

#include "app/report/Report.h"
#include "app/report/FilmAnalysis.h"
#include "core/MarkStore.h"
#include "media/FrameIndex.h"
#include "media/MediaInfo.h"
#include <atomic>

namespace lapian::report {

// All inputs are a frozen copy of the video being reviewed.
struct ReportSource {
  QString title;
  QString path;
  media::MediaInfo info;
  media::FrameIndex index;
  std::vector<core::Mark> marks;
  QStringList screenshots;
  bool complete = true;
};

ReportData CollectFrames(ReportSource source, const QString& tempDir,
                         const std::atomic<bool>& cancelled, std::shared_ptr<const FilmAnalysis> cached = {},
                         const ScanProgress& progress = {});

// Resolve only explicitly cited frames, never a nearby sample. Images live in tempDir.
QVector<ReportFrame> CollectReferencedFrames(const ReportData& data, const QString& tempDir);

}  // namespace lapian::report
