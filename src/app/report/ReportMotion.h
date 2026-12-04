#pragma once

#include <QImage>
#include <QVector>

namespace lapian::report {
struct ReportSource;
struct EdgePoint {
  qint64 frame = 0;
  qint64 ptsUs = 0;
  double across = 0;  // Fraction of the displayed picture width, measured from the left.
};
struct EdgeMotion {
  QVector<EdgePoint> points;
  QVector<QImage> plates;
};
// Optional evidence for a short cited interval with a single moving vertical
// colour boundary. Photos, cuts or untrackable edges produce no diagram.
EdgeMotion MeasureCitedEdge(const ReportSource &source, qint64 first, qint64 last);
}
