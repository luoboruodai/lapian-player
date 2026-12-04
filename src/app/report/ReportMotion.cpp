#include "app/report/ReportMotion.h"
#include "app/report/ReportFrames.h"
#include "app/report/ReportFrameBatches.h"
#include "media/VideoDecoder.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <optional>

namespace lapian::report {
namespace {
struct Inks { QColor left, right; };

int Distance(QRgb a, const QColor &b) {
  return std::abs(qRed(a)-b.red()) + std::abs(qGreen(a)-b.green()) + std::abs(qBlue(a)-b.blue());
}

// Learn the adjacent colour plateaus at the sharpest edge in the first
// scanline. The picture margins can contain a prior gradient or a later wipe.
Inks EdgeInks(const QRgb *row, int width) {
  int strongest=0, found=width/2;
  for (int x=6; x+6<width; ++x) {
    const int step=Distance(row[x-2], QColor(row[x+2]));
    if (step>strongest) { strongest=step; found=x; }
  }
  return {QColor(row[found-5]), QColor(row[found+5])};
}

std::optional<double> Crossing(const QRgb *row, int width, const Inks &inks) {
  const int contrast = Distance(inks.left.rgb(), inks.right);
  if (contrast < 48) return {};
  const int tolerance = std::clamp(contrast / 3, 12, 45);
  std::optional<double> crossing;
  for (int x=5; x+5<width; ++x) {
    if (Distance(row[x-4],inks.left)>tolerance || Distance(row[x+4],inks.right)>tolerance)
      continue;
    const int before=Distance(row[x-1],inks.left)-Distance(row[x-1],inks.right);
    const int after=Distance(row[x],inks.left)-Distance(row[x],inks.right);
    if (before<0 && after>=0) {
      if (crossing) return {};
      crossing=(x-1+double(-before)/(after-before))/width;
    }
  }
  return crossing;
}
}

EdgeMotion MeasureCitedEdge(const ReportSource &source, qint64 first, qint64 last) {
  if (!source.index.IsReliable() || first < 0 || first >= last ||
      last >= qint64(source.index.size()) || last-first < 4 || last-first > 120) return {};
  media::VideoDecoder decoder;
  std::string error;
  if (!decoder.Open(source.path.toStdString(),source.info.video.stream_index,false,&error) ||
      !decoder.SeekToPts(source.index.PtsOfFrame(first), &error)) return {};

  EdgeMotion result;
  std::array<Inks,3> inks;
  media::DecodedFrameInfo decoded;
  const qint64 startPts = source.index.PtsOfFrame(first);
  qint64 expected = first;
  while (expected <= last && decoder.DecodeNextFrame(&decoded, &error)) {
    if (decoded.pts_us < startPts) continue;
    if (decoded.pts_us != source.index.PtsOfFrame(expected)) return {};
    if (!result.points.isEmpty() && decoded.pts_us <= result.points.last().ptsUs) return {};
    const QImage image = ReportFrameImage(decoded.av_frame, source.info.rotation.counterclockwise_degrees,
                                          {1280,1280}).convertToFormat(QImage::Format_RGB32);
    if (image.width() < 32 || image.height() < 12) return {};
    std::array<double,3> positions{};
    for (int band = 0; band < 3; ++band) {
      const int y = image.height() * (10 + 8 * band) / 100;
      const auto *row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
      if (expected == first) inks[band] = EdgeInks(row,image.width());
      const auto pos = Crossing(row,image.width(),inks[band]);
      if (!pos) return {};
      positions[band] = *pos;
    }
    std::sort(positions.begin(),positions.end());
    if (positions.back()-positions.front() > .012) return {};
    result.points.append({expected, decoded.pts_us, positions[1]});
    if (expected == first || expected == first+(last-first)/2 || expected == last)
      result.plates.append(image.scaled(420,260,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    ++expected;
  }
  if (expected <= last) return {};
  const double displacement = std::abs(result.points.last().across - result.points.first().across);
  double travel = 0;
  int movingSteps = 0;
  for (int i = 1; i < result.points.size(); ++i) {
    const double step = std::abs(result.points[i].across - result.points[i-1].across);
    travel += step;
    if (step > .002) ++movingSteps;
  }
  if (displacement < .12 || travel > displacement + .04 || movingSteps < 3) return {};
  return result;
}
} // namespace lapian::report
