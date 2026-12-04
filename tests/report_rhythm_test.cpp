#include "app/report/FilmAnalysis.h"
#include "media/MediaProbe.h"
#include "media/VideoDecoder.h"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPdfWriter>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
extern "C" {
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace {
using namespace lapian::report;
int failures = 0;
void Check(bool condition, const char *name) {
  std::printf("[%s] %s\n", condition ? "OK" : "FAIL", name);
  if (!condition) ++failures;
}
QImage Solid(QColor color) {
  QImage image(96, 54, QImage::Format_RGB32);
  image.fill(color); return image;
}
void FixtureChecks() {
  FilmAnalysis film;
  auto &r = film.rhythm;
  RhythmCollector scan(r);
  for (int i = 0; i < 100; ++i)
    scan.AddFrame(Solid(i < 25 ? Qt::black : i < 75 ? Qt::white : Qt::red),
                  i, 5000000 + i * 40000);
  scan.Finish(9000000);
  Check(r.frames.size() == 100 && r.candidates.size() == 2 &&
        r.candidates[0].frame == 25 && r.candidates[1].frame == 75,
        "CFR hard transitions retain exact first-frame addresses");
  Check(r.DurationSeconds() == 4 && r.density.first().x() == 0 &&
        r.density.last().x() == 4,
        "density spans the entire presentation timeline, including the final frame duration");
  double peak = 0;
  for (const auto &p : r.density) peak = std::max(peak, p.y());
  Check(std::abs(peak - 1) < 1e-8,
        "one isolated candidate produces a one-per-second peak with a two-second triangular window");
  Check(RhythmTimecode(r.candidates[0].ptsUs - r.originPtsUs) == "00:00:01.000" &&
        RhythmTimecode(3723456789) == "01:02:03.457",
        "PTS timecode uses elapsed milliseconds and carries correctly");

  RhythmAnalysis flash;
  RhythmCollector f(flash);
  for (int i = 0; i < 50; ++i) f.AddFrame(Solid(i == 20 ? Qt::white : Qt::black), i, i * 33367);
  f.Finish(50 * 33367);
  Check(flash.candidates.isEmpty() && flash.suppressedFlashPairs == 2,
        "a single-frame flash returning to the prior image is not counted as two cuts");

  RhythmAnalysis fade;
  RhythmCollector d(fade);
  for (int i = 0; i < 80; ++i) {
    const int gray = qBound(0, (i - 20) * 255 / 24, 255);
    d.AddFrame(Solid(QColor(gray, gray, gray)), i, i * 40000);
  }
  d.Finish(3200000);
  Check(fade.candidates.isEmpty(), "a gradual dissolve does not become a series of edit candidates");
  RhythmAnalysis quickFade;
  RhythmCollector q(quickFade);
  for (int i = 0; i < 80; ++i) {
    const int gray = qBound(0, (i - 20) * 255 / 4, 255);
    q.AddFrame(Solid(QColor(gray, gray, gray)), i, i * 40000);
  }
  q.Finish(3200000);
  Check(quickFade.candidates.isEmpty(), "a four-frame transition remains a transition rather than four cuts");

  RhythmAnalysis vfr;
  RhythmCollector v(vfr);
  qint64 pts = 700000;
  for (int i = 0; i < 50; ++i) {
    v.AddFrame(Solid(i < 20 ? Qt::blue : Qt::yellow), i, pts);
    pts += i % 2 ? 70000 : 30000;
  }
  v.Finish(pts);
  Check(vfr.candidates.size() == 1 && vfr.candidates[0].frame == 20 &&
        vfr.candidates[0].ptsUs == 1700000 && vfr.DurationSeconds() == 2.5 &&
        vfr.frames[1].ptsUs - vfr.frames[0].ptsUs == 30000 &&
        vfr.frames[2].ptsUs - vfr.frames[1].ptsUs == 70000,
        "VFR preserves actual presentation timestamps rather than multiplying frame number by average fps");

  RhythmAnalysis still;
  RhythmCollector s(still);
  for (int i = 0; i < 30; ++i) s.AddFrame(Solid(Qt::blue), i, i * 40000);
  s.Finish(1200000);
  bool allZero = !still.density.isEmpty();
  for (const auto &p : still.density) allZero &= p.y() == 0;
  Check(still.candidates.isEmpty() && allZero, "uncut footage has a real zero curve, without fabricated peaks");
  RhythmAnalysis invalid;
  RhythmCollector bad(invalid);
  bad.AddFrame(Solid(Qt::red), 0, 100);
  bad.AddFrame(Solid(Qt::blue), 1, 100);
  bad.Finish(200);
  Check(!invalid.timestampsValid && invalid.density.isEmpty(),
        "non-monotonic timestamps are reported without silently synthesizing a CFR axis");

  RhythmAnalysis longFilm;
  RhythmCollector longScan(longFilm);
  for (int i = 0; i < 100; ++i)
    longScan.AddFrame(Solid(i < 51 ? Qt::black : Qt::white), i, i * 40000);
  longScan.Finish(3600000000);
  bool retained = false;
  for (const auto &p : longFilm.density)
    retained |= std::abs(p.x() - 2.04) < 1e-8 && p.y() > .99;
  Check(retained, "an isolated cut between regular plotting samples retains its kernel vertex");
}

bool ScanVideo(const QString &path, FilmAnalysis &film) {
  using namespace lapian;
  auto probe = media::ProbeMedia(path.toStdString());
  media::VideoDecoder decoder;
  std::string error;
  if (!decoder.Open(path.toStdString(), probe.info.video.stream_index, false, &error)) return false;
  RhythmCollector scan(film.rhythm);
  media::DecodedFrameInfo frame;
  SwsContext *context = nullptr;
  qint64 count = 0, end = 0;
  while (decoder.DecodeNextFrame(&frame, &error)) {
    QImage image(96, 54, QImage::Format_RGB32);
    context = sws_getCachedContext(context, frame.width, frame.height,
      AVPixelFormat(frame.pixel_format), 96, 54, AV_PIX_FMT_BGRA, SWS_AREA,
      nullptr, nullptr, nullptr);
    if (!context) return false;
    uint8_t *pixels[4] = {image.bits()};
    int strides[4] = {int(image.bytesPerLine())};
    if (sws_scale(context, frame.av_frame->data, frame.av_frame->linesize, 0,
                  frame.height, pixels, strides) != 54) return false;
    scan.AddFrame(image, count++, frame.pts_us);
    const auto &frames = film.rhythm.frames;
    const qint64 spacing = frames.size() > 1 ? frame.pts_us - frames[frames.size() - 2].ptsUs : 1;
    end = frame.pts_us + (frame.duration_us > 0 ? frame.duration_us : spacing);
  }
  sws_freeContext(context);
  film.complete = error == "到达文件末尾";
  film.measured = film.decoded = count;
  scan.Finish(end);
  return film.complete;
}
void Render(const FilmAnalysis &film, const QString &base) {
  QImage image(1560, 1080, QImage::Format_RGB32);
  image.fill(QColor("#fffefa"));
  QPainter painter(&image);
  DrawRhythm(painter, image.rect(), film);
  painter.end();
  Check(image.save(base + ".png"), "rhythm preview renders");
  QPdfWriter pdf(base + ".pdf");
  pdf.setPageSize(QPageSize(QSizeF(560, 400), QPageSize::Point));
  pdf.setResolution(72);
  pdf.setPageMargins(QMarginsF(0, 0, 0, 0), QPageLayout::Point);
  QPainter vector(&pdf);
  DrawRhythm(vector, {20, 20, 520, 360}, film);
  vector.end();
}
} // namespace

int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  FixtureChecks();
  QTemporaryDir temporary;
  const QString directory = argc > 2 ? QString::fromUtf8(argv[2]) : temporary.path();
  QDir().mkpath(directory);
  FilmAnalysis clip;
  Check(ScanVideo(QStringLiteral(REPORT_TEST_CLIP), clip), "eight-frame fixture decodes without OCR");
  Check(clip.rhythm.frames.size() == 8 && clip.rhythm.candidates.isEmpty(),
        "decoded single-frame red insert between white and blue is not asserted as two confirmed edits");
  Render(clip, directory + "/rhythm-no-cuts");
  if (argc > 1) {
    FilmAnalysis real;
    Check(ScanVideo(QString::fromUtf8(argv[1]), real), "whole-film rhythm scan reaches decoder EOF without OCR");
    Check(!real.rhythm.frames.isEmpty() && real.rhythm.timestampsValid &&
          !real.rhythm.density.isEmpty(), "whole-film actual PTS supports a full-span density curve");
    std::printf("whole_film_frames=%lld duration=%.6f candidates=%lld flash_pairs=%d\n",
      static_cast<long long>(real.rhythm.frames.size()), real.rhythm.DurationSeconds(),
      static_cast<long long>(real.rhythm.candidates.size()), real.rhythm.suppressedFlashPairs);
    QFile csv(directory + "/rhythm-candidates.csv");
    if (csv.open(QIODevice::WriteOnly)) {
      csv.write("frame,pts_us,relative_time,score\n");
      for (const auto &cut : real.rhythm.candidates)
        csv.write(QStringLiteral("%1,%2,%3,%4\n").arg(cut.frame).arg(cut.ptsUs)
          .arg(RhythmTimecode(cut.ptsUs - real.rhythm.originPtsUs))
          .arg(cut.score, 0, 'f', 6).toUtf8());
    }
    Render(real, directory + "/rhythm-whole-film");
  }
  std::printf("failures=%d\n", failures);
  return failures ? 1 : 0;
}
