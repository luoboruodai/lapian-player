#include "app/report/ReportFrames.h"
#include "app/report/ReportFrameBatches.h"
#include "app/report/ReportReferences.h"

#include "app/SnapshotImage.h"
#include "media/SeekEngine.h"
#include "media/SnapshotNaming.h"

#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QMap>
#include <QSet>
#include <algorithm>
#include <cmath>
namespace lapian::report {
namespace {

QString Timecode(qint64 frame, const media::Rational& fps) {
  if (!fps.valid()) return {};
  auto tc = snapshot::FormatSnapshotTimecode(frame, fps.num, fps.den);
  return tc.replace('-', ':');
}

QString SaveFrame(const AVFrame* raw, int rotation, const QString& path) {
  return ReportFrameImage(raw, rotation, {1280,1280}).save(path, "JPEG", 89) ? path : QString{};
}

}  // namespace

ReportData CollectFrames(ReportSource input, const QString& tempDir,
                         const std::atomic<bool>& cancelled, std::shared_ptr<const FilmAnalysis> cached,
                         const ScanProgress& progress) {
  ReportData data;
  auto frozen = std::make_shared<ReportSource>(std::move(input));
  auto& source = *frozen;
  data.source = frozen;
  data.title = source.title;
  const auto& video = source.info.video;
  const auto fps = video.frame_rate;
  const QSize size = snapshot::SnapshotDisplaySize(QSize(video.width, video.height),
                                                   source.info.rotation.counterclockwise_degrees);
  QStringList specs;
  if (size.isValid()) specs << QStringLiteral("%1 × %2").arg(size.width()).arg(size.height());
  if (fps.valid()) specs << QStringLiteral("%1 fps").arg(fps.ToDouble(), 0, 'g', 6);
  if (source.info.duration_us > 0) {
    const qint64 sec = std::llround(source.info.duration_us / 1000000.);
    specs << QStringLiteral("%1:%2").arg(sec / 60).arg(sec % 60, 2, 10, QChar('0'));
  }
  data.format = specs.join(QStringLiteral("   /   "));

  QMap<qint64, QStringList> photos;
  for (const auto& path : source.screenshots) {
    const auto frame = snapshot::ParseSnapshotFrameFromName(QFileInfo(path).fileName());
    if (frame >= 0) photos[frame].append(path);
  }
  QSet<qint64> marked;
  for (const auto& mark : source.marks) {
    data.frames.append({mark.frame, Timecode(mark.frame, fps), QString::fromStdString(mark.label),
                        QString::fromStdString(mark.note), photos.value(mark.frame), true});
    marked.insert(mark.frame);
  }
  for (auto it = photos.cbegin(); it != photos.cend(); ++it) {
    if (!marked.contains(it.key())) {
      data.frames.append({it.key(), Timecode(it.key(), fps), {}, {}, it.value(), false});
    }
  }
  std::stable_sort(data.frames.begin(), data.frames.end(),
                   [](const auto& a, const auto& b){ return a.frame < b.frame; });
  if (cancelled.load() || source.path.isEmpty()) return data;

  auto& index = source.index;
  std::string error;
  if (!index.IsReady() && source.complete &&
      !index.BuildFromFile(source.path.toStdString(), video.stream_index, &error, &cancelled)) {
    auto film = std::make_shared<FilmAnalysis>();
    film->status = QStringLiteral("逐帧分析未完成：无法取得影片帧索引");
    data.film = std::move(film);
    return data;
  }
  if (cancelled.load()) return data;
  data.film = cached && cached->complete && cached->expected == qint64(index.size())
      ? cached : AnalyzeFilm(source, cancelled, progress);
  if (cancelled.load() || index.empty()) return data;
  media::SeekEngine decoder;
  if (!decoder.Open(source.path.toStdString(), video.stream_index, nullptr, false, &error)) return data;
  const qint64 last = static_cast<qint64>(index.size()) - 1;
  auto imageFor = [&](qint64 n) -> QString {
    if (n < 0 || n > last || cancelled.load()) return {};
    for (const QString& path : photos.value(n)) {
      if (QImageReader(path).canRead()) return path;
    }
    media::DecodedFrameInfo decoded;
    if (!decoder.SeekToFrame(n, index, &decoded, &error)) return {};
    QString path = SaveFrame(decoded.av_frame, source.info.rotation.counterclockwise_degrees,
                             QDir(tempDir).filePath(QStringLiteral("f%1.jpg").arg(n)));
    if (!path.isEmpty()) photos[n].append(path);
    return path;
  };
  for (auto& frame : data.frames) {
    if (cancelled.load()) return data;
    if (frame.marked && frame.images.isEmpty()) {
      const auto path = imageFor(frame.frame);
      if (!path.isEmpty()) frame.images.append(path);
    }
  }
  QMap<qint64, QString> samples;
  const int count = std::clamp(static_cast<int>(std::ceil(source.info.duration_us / 6000000.0)), 5, 16);
  for (int i = 0; i < count; ++i) {
    // Midpoints cover the film without spending samples on head/tail slates.
    samples[last * (2 * i + 1) / (2 * count)] = source.complete ? QStringLiteral("全片取样") : QStringLiteral("已缓存片段取样");
  }
  // The same labelled group gives the model ordered observations around a cut.
  qint64 anchor = last / 2;
  if (!marked.isEmpty()) {
    auto sorted = marked.values(); std::sort(sorted.begin(), sorted.end());
    anchor = sorted[sorted.size() / 2];
  }
  const qint64 step = fps.valid() ? qMax<qint64>(1, qRound64(fps.ToDouble()/10.)) : 1;
  for (int i=-2; i<=2; ++i) samples[std::clamp<qint64>(anchor + i*step, 0, last)] = QStringLiteral("动作连续取样");
  if (data.film && data.film->complete) {
    samples[0] = QStringLiteral("开场");
    samples[last] = QStringLiteral("片尾");
    // Three ordered views of a measured change in each quarter, including onset and aftermath.
    const auto& regions = data.film->intervals;
    for (int group = 0; group < 4; ++group) {
      const auto first = regions.cbegin() + regions.size() * group / 4;
      const auto end = regions.cbegin() + regions.size() * (group + 1) / 4;
      if (first == end) continue;
      const auto peak = std::max_element(first, end, [](const auto& a, const auto& b){ return a.peak < b.peak; });
      if (peak->peak < .015) continue;
      for (int offset : {-1, 0, 1}) {
        const auto n = std::clamp<qint64>(peak->peakFrame + offset * step, 0, last);
        samples[n] = QStringLiteral("动作分镜 %1").arg(group + 1);
      }
    }
    for (const auto& font : data.film->fonts) samples[font.frame] = QStringLiteral("字体样张");
  }
  for (auto it = samples.cbegin(); it != samples.cend() && !cancelled.load(); ++it) {
    const auto path = imageFor(it.key());
    if (!path.isEmpty()) data.samples.append({it.key(), Timecode(it.key(), fps), it.value(), {}, {path}, false});
  }
  if (data.film && data.film->complete && !cancelled.load()) {
    // Use the midpoint of each measured interval. Rank real pictures, then decode the
    // selected frames at higher resolution for the still and its matching scopes.
    QVector<ShotLook> candidates = data.film->colorCandidates;
    QSet<qint64> frames;
    if (candidates.isEmpty())
      for (const auto &bin : data.film->intervals)
        frames.insert(bin.first + (bin.last - bin.first) / 2);
    const int step = std::max(1, int((data.frames.size() + 15) / 16));
    for (int i = 0; i < data.frames.size(); i += step) frames.insert(data.frames[i].frame);
    for (const auto &candidate : candidates) frames.remove(candidate.frame);
    auto indices = frames.values();
    std::sort(indices.begin(), indices.end());
    auto decode = [&](qint64 indexNumber, QSize size) -> QImage {
      media::DecodedFrameInfo raw;
      if (indexNumber < 0 || indexNumber > last ||
          !decoder.SeekToFrame(indexNumber, index, &raw, &error)) return {};
      return ReportFrameImage(raw.av_frame, source.info.rotation.counterclockwise_degrees, size);
    };
    for (qint64 n : indices) {
      if (cancelled.load()) return data;
      const auto thumbnail = decode(n, {128, 128});
      if (!thumbnail.isNull()) candidates.append({n, {}, ReadLook(thumbnail), {}});
    }
    for (const int i : SelectLooks(candidates)) {
      if (cancelled.load()) return data;
      const qint64 n = candidates[i].frame;
      const auto picture = decode(n, {960, 960}).convertToFormat(QImage::Format_RGB32);
      if (picture.isNull()) continue;
      const auto stats = ReadLook(picture);
      const QString label = stats.high >= .55 ? QStringLiteral("亮部主导") :
                            stats.low >= .55 ? QStringLiteral("暗部主导") :
                            stats.saturation >= .48 ? QStringLiteral("高饱和色面") : QStringLiteral("中间调对照");
      data.looks.append({n, picture, stats, label});
      const auto path = QDir(tempDir).filePath(QStringLiteral("look-%1.png").arg(n));
      if (picture.save(path)) {
        auto found = std::find_if(data.samples.begin(), data.samples.end(),
                                 [n](const auto &sample) { return sample.frame == n; });
        if (found == data.samples.end()) data.samples.append({n, Timecode(n, fps), label, {}, {path}, false});
        else found->images = {path};
      }
    }
    std::stable_sort(data.samples.begin(), data.samples.end(),
                     [](const auto &a, const auto &b) { return a.frame < b.frame; });
  }
  return data;
}

QVector<ReportFrame> CollectReferencedFrames(const ReportData& data, const QString& tempDir) {
  const auto* source = data.source.get();
  const auto fps = source ? source->info.video.frame_rate : media::Rational{};
  const auto refs = ReportReferences(data.analysis, fps.num, fps.den);
  QVector<ReportFrame> result;
  media::SeekEngine decoder;
  bool opened = false, attempted = false;
  std::string error;
  for (const auto& ref : refs) {
    ReportFrame frame;
    frame.frame = ref.frame;
    frame.timecode = ref.timecode;
    frame.label = ref.token;
    auto reuse = [&](const auto& group, bool firstOnly) {
      for (const auto& candidate : group) {
        if (ref.frame >= 0 ? candidate.frame == ref.frame
                          : (!ref.timecode.isEmpty() && candidate.timecode == ref.timecode)) {
          frame.frame = candidate.frame;
          if (frame.timecode.isEmpty()) frame.timecode = candidate.timecode;
          for (const auto& path : candidate.images) {
            if (!frame.images.contains(path) && QImageReader(path).canRead()) {
              frame.images.append(path);
              if (firstOnly) return;
            }
          }
        }
      }
    };
    // User screenshots take precedence; a second automatic image of the same
    // frame is not an additional editorial observation.
    reuse(data.frames, false);
    if (frame.images.isEmpty()) reuse(data.samples, true);
    // The frozen index is already prepared by CollectFrames. Do not scan/decode a
    // whole film here, and do not start a network fetch for an incomplete source.
    if (frame.images.isEmpty() && frame.frame >= 0 && source && source->complete &&
        source->index.IsReady() && static_cast<quint64>(frame.frame) < source->index.size()) {
      if (!attempted) {
        attempted = true;
        opened = decoder.Open(source->path.toStdString(), source->info.video.stream_index,
                              nullptr, false, &error);
      }
      media::DecodedFrameInfo decoded;
      if (opened && decoder.SeekToFrame(frame.frame, source->index, &decoded, &error)) {
        const auto path = SaveFrame(decoded.av_frame, source->info.rotation.counterclockwise_degrees,
                                   QDir(tempDir).filePath(QStringLiteral("ref%1.jpg").arg(frame.frame)));
        if (!path.isEmpty()) frame.images = {path};
      }
    }
    result.append(std::move(frame));
  }
  return result;
}

}  // namespace lapian::report
