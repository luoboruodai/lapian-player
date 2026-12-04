#pragma once

#include "app/report/ReportFrames.h"
#include "media/VideoDecoder.h"
#include <QImage>
#include <QJsonArray>

namespace lapian::report {

QImage ReportFrameImage(const AVFrame* raw, int rotation, QSize bounds);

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
  explicit ReportFrameBatches(ReportData data) : data_(std::move(data)) {}
  FrameBatch Next(const std::atomic<bool>& cancelled);
 private:
  ReportData data_;
  media::VideoDecoder decoder_;
  qint64 frame_ = 0;
  bool eof_ = false;
  qsizetype record_ = 0;
  qsizetype image_ = 0;
};

}  // namespace lapian::report
