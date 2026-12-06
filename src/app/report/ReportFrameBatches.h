#pragma once

#include "app/report/ReportFrames.h"
#include "media/VideoDecoder.h"
#include <QImage>
#include <QJsonArray>

namespace lapian::report {

QImage ReportFrameImage(const AVFrame* raw, int rotation, QSize bounds);

enum class FrameBatchDensity {
  Standard,  // 4x4 grid, 320px cells, 8 sheets/batch (128 frames/batch)
  Compact,   // 6x6 grid, 200px cells, 8 sheets/batch (288 frames/batch), tighter JPEG
};

struct FrameBatch {
  QJsonArray parts;
  QString range;
  QString error;
  qint64 frames = 0;
  int images = 0;
};

// One reader on one worker thread, holding at most one outgoing batch.
class ReportFrameBatches {
 public:
  explicit ReportFrameBatches(ReportData data, FrameBatchDensity density = FrameBatchDensity::Standard)
      : data_(std::move(data)), density_(density) {}
  FrameBatch Next(const std::atomic<bool>& cancelled);
 private:
  ReportData data_;
  FrameBatchDensity density_ = FrameBatchDensity::Standard;
  media::VideoDecoder decoder_;
  qint64 frame_ = 0;
  bool eof_ = false;
  qsizetype record_ = 0;
  qsizetype image_ = 0;
};

}  // namespace lapian::report
