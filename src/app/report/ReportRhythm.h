#pragma once

#include <QImage>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <array>

class QPainter;

namespace lapian::report {
struct FilmAnalysis;

// One observation per decoded display frame. PTS is in microseconds, never
// reconstructed from average fps (the same representation supports VFR).
struct RhythmFrame {
  qint64 frame = 0, ptsUs = 0;
  double change = 0, histogramChange = 0, returnChange = 0;
};
struct RhythmCandidate {
  qint64 frame = 0, ptsUs = 0; // Address of the first frame after the boundary.
  double score = 0;
};
struct RhythmAnalysis {
  QVector<RhythmFrame> frames;
  QVector<RhythmCandidate> candidates;
  QVector<QPointF> density; // relative seconds, candidates / second
  QVector<QPointF> motion;  // relative seconds, time-weighted RGB delta / frame
  qint64 originPtsUs = 0, endPtsUs = 0;
  double densityWindowSeconds = 0;
  int suppressedFlashPairs = 0;
  bool timestampsValid = true;
  double DurationSeconds() const;
};

// The collector only retains two small images, alongside numeric observations.
// It is independent of the color measurements and does not perform OCR.
class RhythmCollector {
public:
  explicit RhythmCollector(RhythmAnalysis &result);
  void AddFrame(const QImage &image, qint64 frame, qint64 ptsUs);
  // endPtsUs is the exclusive presentation end of the final decoded frame.
  void Finish(qint64 endPtsUs);

private:
  RhythmAnalysis &result_;
  QImage previous_, beforePrevious_;
  std::array<double, 48> previousHistogram_{};
};

QString RhythmTimecode(qint64 relativeUs); // HH:MM:SS.mmm, presentation time
// All paths, rules and type are vector QPainter operations; no chart bitmap.
// A 520 x 360 point rectangle is recommended. Respects painter state and clip.
void DrawRhythm(QPainter &painter, const QRectF &rect,
                const FilmAnalysis &film, bool showMotion = true);
} // namespace lapian::report
