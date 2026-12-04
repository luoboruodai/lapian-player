#include "app/report/ReportRhythm.h"
#include "app/report/FilmAnalysis.h"

#include <QFont>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace lapian::report {
namespace {
double Difference(const QImage &a, const QImage &b) {
  if (a.size() != b.size() || a.isNull()) return 0;
  double sum = 0;
  for (int y = 0; y < a.height(); ++y) {
    const auto *first = reinterpret_cast<const QRgb *>(a.constScanLine(y));
    const auto *second = reinterpret_cast<const QRgb *>(b.constScanLine(y));
    for (int x = 0; x < a.width(); ++x)
      sum += std::abs(qRed(first[x]) - qRed(second[x])) +
             std::abs(qGreen(first[x]) - qGreen(second[x])) +
             std::abs(qBlue(first[x]) - qBlue(second[x]));
  }
  return sum / (765. * a.width() * a.height());
}

std::array<double, 48> Histogram(const QImage &image) {
  std::array<double, 48> histogram{};
  for (int y = 0; y < image.height(); ++y) {
    const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
    for (int x = 0; x < image.width(); ++x) {
      ++histogram[qRed(row[x]) / 16];
      ++histogram[16 + qGreen(row[x]) / 16];
      ++histogram[32 + qBlue(row[x]) / 16];
    }
  }
  const double pixels = image.width() * image.height();
  for (auto &value : histogram) value /= pixels;
  return histogram;
}

double Score(const RhythmFrame &frame) {
  return .65 * frame.change + .35 * frame.histogramChange;
}

// A centered triangular kernel with area correction at the two film edges.
// Keep kernel vertices as well as evenly spaced samples, so isolated events in
// a long film never vanish between plotting samples.
void BuildDensity(RhythmAnalysis &r) {
  const double duration = r.DurationSeconds();
  r.densityWindowSeconds = std::min(2., duration);
  const double half = r.densityWindowSeconds / 2.;
  if (half <= 0) return;
  QVector<double> cuts, prefix{0.}, knots{0., duration};
  for (const auto &cut : r.candidates) {
    const double time = (cut.ptsUs - r.originPtsUs) / 1.e6;
    cuts.append(time);
    prefix.append(prefix.last() + time);
    for (double offset : {-half, 0., half})
      knots.append(qBound(0., time + offset, duration));
  }
  for (int i = 1; i < 600; ++i) knots.append(duration * i / 600.);
  std::sort(knots.begin(), knots.end());
  knots.erase(std::unique(knots.begin(), knots.end()), knots.end());
  auto index = [&](double value) {
    return int(std::lower_bound(cuts.begin(), cuts.end(), value) - cuts.begin());
  };
  for (double time : knots) {
    const int first = index(time - half), middle = index(time),
              last = index(time + half);
    const double weighted = (middle - first) * (1. - time / half) +
        (prefix[middle] - prefix[first]) / half +
        (last - middle) * (1. + time / half) -
        (prefix[last] - prefix[middle]) / half;
    const double left = std::min(time, half), right = std::min(duration - time, half);
    const double area = left - left * left / (2 * half) +
                        right - right * right / (2 * half);
    r.density.append({time, std::max(0., weighted) / area});
  }
}

QFont ChartFont(int size, bool bold = false) {
  QFont font;
  font.setFamilies({"PingFang SC", "Noto Sans CJK SC", "Microsoft YaHei", "sans-serif"});
  font.setPixelSize(size);
  font.setBold(bold);
  return font;
}
} // namespace

double RhythmAnalysis::DurationSeconds() const {
  return std::max<qint64>(0, endPtsUs - originPtsUs) / 1.e6;
}

RhythmCollector::RhythmCollector(RhythmAnalysis &result) : result_(result) {
  result_ = {};
}

void RhythmCollector::AddFrame(const QImage &image, qint64 frame, qint64 ptsUs) {
  if (image.isNull()) return;
  const QImage small = image.scaled(96, 54, Qt::IgnoreAspectRatio,
      Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
  if (result_.frames.isEmpty()) result_.originPtsUs = ptsUs;
  else if (ptsUs <= result_.frames.last().ptsUs) result_.timestampsValid = false;
  const auto histogram = Histogram(small);
  RhythmFrame sample{frame, ptsUs};
  if (!previous_.isNull()) {
    sample.change = Difference(small, previous_);
    for (int i = 0; i < 48; ++i)
      sample.histogramChange += std::abs(histogram[i] - previousHistogram_[i]) / 6.;
    if (!beforePrevious_.isNull())
      sample.returnChange = Difference(small, beforePrevious_);
  }
  result_.frames.append(sample);
  beforePrevious_ = previous_;
  previous_ = small;
  previousHistogram_ = histogram;
}

void RhythmCollector::Finish(qint64 endPtsUs) {
  auto &r = result_;
  r.candidates.clear();
  r.density.clear();
  r.motion.clear();
  r.suppressedFlashPairs = 0;
  r.endPtsUs = endPtsUs;
  if (r.frames.isEmpty() || !r.timestampsValid ||
      endPtsUs <= r.frames.last().ptsUs) return;
  QVector<bool> flash(r.frames.size(), false), boundary(r.frames.size(), false);
  for (int i = 2; i < r.frames.size(); ++i) {
    const auto &a = r.frames[i - 1], &b = r.frames[i];
    // A -> B -> A with B displayed for at most 250 ms: a flash or brief insert, not two
    // asserted edits. A sustained A -> B is retained as a review candidate.
    if (a.change >= .12 && b.change >= .12 &&
        b.returnChange < std::min(.075, .35 * std::min(a.change, b.change)) &&
        b.ptsUs - a.ptsUs <= 250000) {
      flash[i - 1] = flash[i] = true;
    }
  }
  int first = 1, last = 1;
  for (int i = 1; i + 1 < r.frames.size(); ++i) {
    if (flash[i]) { ++r.suppressedFlashPairs; continue; }
    const auto &f = r.frames[i];
    const double score = Score(f);
    if (score < .18 || f.change < .12) continue;
    // An abrupt change must settle on both sides. Consecutive comparable
    // changes are a transition/motion run, not a series of inferred edits.
    const double neighborChange = std::max(r.frames[i - 1].change,
                                           r.frames[i + 1].change);
    if (f.change < 1.8 * neighborChange + .025) continue;
    while (first < i && r.frames[first].ptsUs < f.ptsUs - 400000) ++first;
    last = std::max(last, i + 1);
    while (last < r.frames.size() && r.frames[last].ptsUs <= f.ptsUs + 400000) ++last;
    QVector<double> nearby;
    for (int j = first; j < last; ++j)
      if (j != i && !flash[j]) nearby.append(Score(r.frames[j]));
    double baseline = 0;
    if (!nearby.isEmpty()) {
      auto mid = nearby.begin() + nearby.size() / 2;
      std::nth_element(nearby.begin(), mid, nearby.end());
      baseline = *mid;
    }
    // Require an isolated jump above ongoing motion/fades, not just a large
    // RGB delta. These empirical thresholds describe candidates, not truth.
    if (score < baseline * 2.5 + .055) continue;
    boundary[i] = true;
    r.candidates.append({f.frame, f.ptsUs, score});
  }
  // Count the final flash boundary too; it is never a cut without a following
  // frame for persistence checking.
  if (r.frames.size() > 1 && flash.last()) ++r.suppressedFlashPairs;
  BuildDensity(r);
  const int count = std::min(600, std::max(1, int(r.frames.size()) - 1));
  QVector<double> sums(count, 0.), weights(count, 0.);
  const double duration = r.DurationSeconds();
  for (int i = 1; i < r.frames.size(); ++i) {
    if (boundary[i] || flash[i]) continue;
    const double start = (r.frames[i - 1].ptsUs - r.originPtsUs) / 1.e6;
    const double end = (r.frames[i].ptsUs - r.originPtsUs) / 1.e6;
    const int lo = qBound(0, int(start / duration * count), count - 1);
    const int hi = qBound(0, int(end / duration * count), count - 1);
    for (int bin = lo; bin <= hi; ++bin) {
      const double weight = std::max(0., std::min(end, duration * (bin + 1) / count) -
                                          std::max(start, duration * bin / count));
      sums[bin] += r.frames[i].change * weight;
      weights[bin] += weight;
    }
  }
  for (int i = 0; i < count; ++i)
    r.motion.append({duration * (i + .5) / count,
                     weights[i] ? sums[i] / weights[i] : 0.});
}

QString RhythmTimecode(qint64 relativeUs) {
  const qint64 ms = std::max<qint64>(0, qRound64(relativeUs / 1000.));
  return QStringLiteral("%1:%2:%3.%4")
      .arg(ms / 3600000, 2, 10, QChar('0'))
      .arg(ms / 60000 % 60, 2, 10, QChar('0'))
      .arg(ms / 1000 % 60, 2, 10, QChar('0'))
      .arg(ms % 1000, 3, 10, QChar('0'));
}

void DrawRhythm(QPainter &p, const QRectF &rect, const FilmAnalysis &film, bool showMotion) {
  if (rect.isEmpty()) return;
  p.save();
  p.setClipRect(rect, Qt::IntersectClip);
  p.translate(rect.topLeft());
  p.scale(rect.width() / 520., rect.height() / 360.);
  p.setRenderHint(QPainter::Antialiasing);
  const auto &r = film.rhythm;
  const QColor ink("#191b1b"), muted("#515753"), rule("#d3d7d1"), blue("#2452ba"), ochre("#996523");
  auto text = [&](QRectF box, const QString &value, QColor color = QColor("#515753"),
                  int size = 10, int align = Qt::AlignLeft) {
    p.setPen(color); p.setFont(ChartFont(size));
    p.drawText(box, align | Qt::AlignVCenter, value);
  };
  text({0, 0, 520, 24}, QStringLiteral("全片剪辑节奏 / 候选密度"), ink, 14);
  if (r.frames.isEmpty() || !r.timestampsValid || r.density.isEmpty()) {
    text({0, 38, 520, 65}, r.timestampsValid ? QStringLiteral("未取得可绘制的逐帧节奏数据。")
        : QStringLiteral("时间戳未保持递增，未用平均帧率伪造时间轴。"), muted, 12);
    p.restore(); return;
  }
  const double duration = r.DurationSeconds();
  text({0, 27, 520, 21}, QStringLiteral("%1 个场变候选 · %2 帧 · %3 秒%4")
      .arg(r.candidates.size()).arg(r.frames.size()).arg(duration, 0, 'f', 3)
      .arg(film.complete ? QString() : QStringLiteral(" · 已扫描部分")), muted, 11);
  const QRectF graph(49, 70, 456, 119);
  auto x = [&](double seconds) { return graph.left() + seconds / duration * graph.width(); };
  double maximum = .5;
  for (const auto &point : r.density) maximum = std::max(maximum, point.y());
  const double top = std::ceil(maximum * 2.) / 2.;
  text({0, 49, 300, 18}, QStringLiteral("局部密度（候选 / 秒）"), blue);
  text({260, 49, 245, 18}, QStringLiteral("三角窗 %1 s，片首尾修正").arg(r.densityWindowSeconds, 0, 'f', 2), muted, 10, Qt::AlignRight);
  for (int i = 0; i <= 4; ++i) {
    const double y = graph.bottom() - graph.height() * i / 4.;
    p.setPen(QPen(rule, .6)); p.drawLine(QPointF(graph.left(), y), QPointF(graph.right(), y));
    text({0, y - 8, 41, 16}, QString::number(top * i / 4., 'f', 2), muted, 10, Qt::AlignRight);
  }
  QPainterPath curve;
  for (const auto &point : r.density) {
    const QPointF at(x(point.x()), graph.bottom() - graph.height() * point.y() / top);
    if (curve.elementCount() == 0) curve.moveTo(at); else curve.lineTo(at);
  }
  auto area = curve;
  area.lineTo(graph.bottomRight()); area.lineTo(graph.bottomLeft()); area.closeSubpath();
  p.fillPath(area, QColor(36, 82, 186, 23));
  p.setPen(QPen(blue, 1.25)); p.drawPath(curve);
  if (r.candidates.isEmpty())
    text({60, 100, 435, 45}, QStringLiteral("未检出符合阈值的场变候选，密度为 0。"), ink, 12, Qt::AlignCenter);
  text({0, 199, 505, 19}, QStringLiteral("候选切点轨 · 每条竖线为一处待回看边界"), blue);
  p.setPen(QPen(rule, .6)); p.drawLine(QPointF(graph.left(), 230), QPointF(graph.right(), 230));
  p.setPen(QPen(blue, .9));
  for (const auto &cut : r.candidates) {
    const double at = x((cut.ptsUs - r.originPtsUs) / 1.e6);
    p.drawLine(QPointF(at, 219), QPointF(at, 233));
  }
  if (showMotion) {
    text({0, 238, 505, 18}, QStringLiteral("其余帧间变化　ΔRGB / 帧（%）　剔除候选切点与短闪帧对"), ochre);
    double peak = .01;
    for (const auto &point : r.motion) peak = std::max(peak, point.y());
    text({0, 258, 42, 19}, QString::number(100 * peak, 'f', 1), ochre, 10, Qt::AlignRight);
    text({0, 280, 42, 15}, QStringLiteral("0"), muted, 10, Qt::AlignRight);
    QPainterPath motion;
    for (const auto &point : r.motion) {
      const QPointF at(x(point.x()), 291 - 31 * point.y() / peak);
      if (motion.elementCount() == 0) motion.moveTo(at); else motion.lineTo(at);
    }
    p.setPen(QPen(ochre, .9)); p.drawPath(motion);
    p.setPen(QPen(rule, .6)); p.drawLine(QPointF(graph.left(), 291), QPointF(graph.right(), 291));
  }
  for (int i = 0; i <= 4; ++i) {
    const double seconds = duration * i / 4., at = x(seconds);
    p.setPen(QPen(rule, .6)); p.drawLine(QPointF(at, graph.top()), QPointF(at, 296));
    const double labelX = i == 0 ? at : i == 4 ? at - 84 : at - 42;
    text({labelX, 297, 84, 19}, RhythmTimecode(qRound64(seconds * 1.e6)), muted, 9,
         i == 0 ? Qt::AlignLeft : i == 4 ? Qt::AlignRight : Qt::AlignCenter);
  }
  text({0, 318, 520, 18}, QStringLiteral("横轴：相对首帧 PTS 的实际时码 HH:MM:SS.mmm（支持 VFR）"), muted, 10);
  text({0, 338, 520, 18}, QStringLiteral("候选切点需回看确认。持续运动和转场也会造成帧间变化。已剔除 %1 对短闪。").arg(r.suppressedFlashPairs), muted, 10);
  p.restore();
}
} // namespace lapian::report
