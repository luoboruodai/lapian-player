#pragma once

#include "app/report/ReportRhythm.h"
#include "app/report/ReportLook.h"

#include "app/report/FilmScopes.h"
#include <QColor>
#include <QRectF>
#include <QStringList>
#include <QVector>
#include <array>
#include <atomic>
#include <functional>
#include <memory>

namespace lapian::report {
struct ReportSource;
struct InkShare {
  QColor color;
  double share = 0;
};
struct FilmInterval {
  qint64 first = 0, last = 0, peakFrame = 0;
  double luma = 0, saturation = 0, change = 0, peak = 0, sound = -1;
  QColor color;
  QString words;
};
struct FontSighting {
  QString family, example;
  qint64 frame = 0;
  int observations = 0;
};
struct FilmAnalysis {
  qint64 decoded = 0, measured = 0, expected = 0, ocrFrames = 0;
  bool complete = false;
  QString status, encoding;
  FilmScopes scopes;
  qint64 quietPairs = 0, jumpPairs = 0;
  QVector<InkShare> palette;
  QVector<FilmInterval> intervals;
  QVector<ShotLook> colorCandidates;
  QVector<FontSighting> fonts;
  RhythmAnalysis rhythm;
  int fpsNum = 0, fpsDen = 0;
  QString Timecode(qint64 frame) const;
  QString ModelNotes() const;
};
using ScanProgress = std::function<void(qint64, qint64)>;
std::shared_ptr<FilmAnalysis> AnalyzeFilm(const ReportSource &source,
                                          const std::atomic<bool> &cancelled,
                                          const ScanProgress &progress = {});
} // namespace lapian::report
