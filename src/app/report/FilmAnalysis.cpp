#include "app/report/FilmAnalysis.h"
#include "app/SnapshotImage.h"
#include "app/report/FilmText.h"
#include "app/report/ReportFrames.h"
#include "audio/AudioDecoder.h"
#include "media/SnapshotNaming.h"
#include "media/VideoDecoder.h"
#include <QMap>
#include <QRegularExpression>
#include <algorithm>
#include <array>
#include <cmath>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace lapian::report {
namespace {
struct ColorBin {
  qint64 n = 0, r = 0, g = 0, b = 0;
  QColor mean() const {
    return n ? QColor(int(r / n), int(g / n), int(b / n)) : QColor(Qt::gray);
  }
};
using Histogram = std::array<ColorBin, 16>;
struct Accumulator {
  FilmInterval time;
  Histogram colors{};
  int frames = 0;
};

class FrameReader {
public:
  ~FrameReader() { sws_freeContext(context_); }
  QImage Read(const AVFrame *raw) {
    if (!raw || raw->width <= 0 || raw->height <= 0)
      return {};
    QSize size(raw->width, raw->height);
    if (std::max(size.width(), size.height()) > 1280)
      size.scale(1280, 1280, Qt::KeepAspectRatio);
    QImage img(size, QImage::Format_RGB32);
    if (img.isNull())
      return {};
    context_ = sws_getCachedContext(context_, raw->width, raw->height,
                                    AVPixelFormat(raw->format), size.width(),
                                    size.height(), AV_PIX_FMT_BGRA, SWS_AREA,
                                    nullptr, nullptr, nullptr);
    if (!context_)
      return {};
    int matrix = SWS_CS_DEFAULT;
    switch (raw->colorspace) {
    case AVCOL_SPC_BT709:
      matrix = SWS_CS_ITU709;
      break;
    case AVCOL_SPC_FCC:
      matrix = SWS_CS_FCC;
      break;
    case AVCOL_SPC_SMPTE240M:
      matrix = SWS_CS_SMPTE240M;
      break;
    case AVCOL_SPC_BT2020_CL:
    case AVCOL_SPC_BT2020_NCL:
      matrix = SWS_CS_BT2020;
      break;
    default:
      break;
    }
    const int *c = sws_getCoefficients(matrix);
    sws_setColorspaceDetails(context_, c, raw->color_range == AVCOL_RANGE_JPEG,
                             c, 1, 0, 65536, 65536);
    uint8_t *pixels[4] = {img.bits()};
    int stride[4] = {int(img.bytesPerLine())};
    if (sws_scale(context_, raw->data, raw->linesize, 0, raw->height, pixels,
                  stride) != img.height())
      return {};
    return img;
  }

private:
  SwsContext *context_ = nullptr;
};

void Measure(const QImage &small, const QImage &previous, qint64 frame,
             Accumulator &a, FilmAnalysis &film) {
  double light = 0, sat = 0, delta = 0;
  for (int y = 0; y < small.height(); ++y) {
    auto row = reinterpret_cast<const QRgb *>(small.constScanLine(y));
    auto old = previous.size() == small.size()
                   ? reinterpret_cast<const QRgb *>(previous.constScanLine(y))
                   : nullptr;
    for (int x = 0; x < small.width(); ++x) {
      const int r = qRed(row[x]), g = qGreen(row[x]), b = qBlue(row[x]);
      const int hi = std::max({r, g, b}), lo = std::min({r, g, b});
      const double s = hi ? double(hi - lo) / hi : 0;
      const double l = (.2126 * r + .7152 * g + .0722 * b) / 255.;
      light += l;
      sat += s;
      // Four value bands for near neutrals and twelve hue sectors for chromatic
      // pixels.
      const int bin = (s < .14 || hi < 28)
                          ? std::min(3, int(l * 4))
                          : 4 + (QColor(r, g, b).hsvHue() + 15) % 360 / 30;
      auto &v = a.colors[bin];
      ++v.n;
      v.r += r;
      v.g += g;
      v.b += b;
      if (old)
        delta += std::abs(r - qRed(old[x])) + std::abs(g - qGreen(old[x])) +
                 std::abs(b - qBlue(old[x]));
    }
  }
  const double pixels = small.width() * small.height();
  if (!a.frames) {
    a.time.first = frame;
    a.time.peakFrame = frame;
  }
  a.time.last = frame;
  a.time.luma += light / pixels;
  a.time.saturation += sat / pixels;
  const double change = delta / (765. * pixels);
  if (!previous.isNull()) {
    if (change < .005) ++film.quietPairs;
    if (change >= .20) ++film.jumpPairs;
  }
  a.time.change += change;
  if (change > a.time.peak) {
    a.time.peak = change;
    a.time.peakFrame = frame;
  }
  ++a.frames;
}

const QRegularExpression specimen(
    QStringLiteral(
        R"(\b(?:sans|serif|mono|grotesk|grotesque|typeface)\b|无衬线|衬线体|等宽体)"),
    QRegularExpression::CaseInsensitiveOption);

void ReadSmallLabels(const QImage &image, QVector<TextLine> &lines) {
  const auto fullPage = lines;
  for (const auto &row : fullPage) {
    if (row.box.height() < .035 || !specimen.match(row.text).hasMatch())
      continue;
    const int left = std::max(0, int((row.box.left() - .012) * image.width()));
    const int top = std::max(
        0, int((row.box.bottom() - row.box.height() * .34) * image.height()));
    QRect crop(left, top, int(image.width() * .52),
               std::max(15, int(std::min(.12, row.box.height() * 1.25) *
                                image.height())));
    crop = crop.intersected(image.rect());
    if (crop.isEmpty())
      continue;
    auto label = image.copy(crop);
    int low = 255, high = 0;
    for (int y = 0; y < label.height(); ++y) {
      auto pixels = reinterpret_cast<QRgb *>(label.scanLine(y));
      for (int x = 0; x < label.width(); ++x) {
        const int value =
            std::max({qRed(pixels[x]), qBlue(pixels[x]), qGreen(pixels[x])});
        low = std::min(low, value);
        high = std::max(high, value);
        pixels[x] = qRgb(value, value, value);
      }
    }
    if (high - low < 12)
      continue;
    const bool invert =
        qRed(label.pixel(label.width() - 1, label.height() - 1)) <
        (low + high) / 2;
    for (int y = 0; y < label.height(); ++y) {
      auto pixels = reinterpret_cast<QRgb *>(label.scanLine(y));
      for (int x = 0; x < label.width(); ++x) {
        int v = (qRed(pixels[x]) - low) * 255 / (high - low);
        if (invert)
          v = 255 - v;
        pixels[x] = qRgb(v, v, v);
      }
    }
    QVector<TextLine> labels;
    if (!ReadFilmText(
            label.scaledToHeight(label.height() * 3, Qt::SmoothTransformation),
            &labels))
      continue;
    for (auto &l : labels) {
      const auto b = l.box;
      l.box = QRectF((crop.x() + b.x() * crop.width()) / image.width(),
                     (crop.y() + b.y() * crop.height()) / image.height(),
                     b.width() * crop.width() / image.width(),
                     b.height() * crop.height() / image.height());
      lines.append(l);
    }
  }
}

void MergeReadings(QVector<FontSighting> &fonts, int nearbyFrames) {
  // During a reveal or fade, OCR can return several spellings for the same
  // caption. Prefer the stable reading in that shot, keeping genuinely
  // different labels from other specimen pages.
  const auto readings = fonts;
  fonts.erase(
      std::remove_if(
          fonts.begin(), fonts.end(),
          [&](const FontSighting &reading) {
            if (reading.example == QStringLiteral("字重样张")) return reading.observations < 3;
            for (const auto &other : readings) {
              if (other.example.compare(reading.example, Qt::CaseInsensitive) !=
                      0 ||
                  std::abs(other.frame - reading.frame) > nearbyFrames ||
                  other.observations <= reading.observations)
                continue;
              if (other.family.contains(reading.family, Qt::CaseInsensitive) ||
                  (other.observations >= 3 &&
                   other.observations >= 2 * reading.observations))
                return true;
            }
            return false;
          }),
      fonts.end());
}

void ReadNames(const QVector<TextLine> &lines, qint64 frame,
               QVector<FontSighting> &fonts) {
  static const QRegularExpression label(
      QStringLiteral(
          R"((?:^|\b)(?:font family|typeface|font|字体名称|字体|字體)\s*[:：=]\s*(.{2,45})$)"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression name(
      QStringLiteral(R"(^[\p{L}][\p{L}\p{N} .'-]{1,43}$)"));
  auto add = [&](QString family, const QString &example) {
    family = family.simplified();
    if (family.isEmpty() || !family.back().isLetterOrNumber() ||
        !name.match(family).hasMatch() || family.count(' ') > 5)
      return;
    for (auto &f : fonts)
      if (f.family.compare(family, Qt::CaseInsensitive) == 0) {
        ++f.observations;
        return;
      }
    fonts.append({family, example, frame, 1});
  };
  // A type-specimen board often aligns a family name below a stack of weights.
  // Require multiple weights and a larger, aligned label in the same local column.
  for (const auto& bold : lines) {
    if (bold.text.trimmed().compare("Bold", Qt::CaseInsensitive) != 0) continue;
    int weights = 0;
    const TextLine* family = nullptr;
    for (const auto& line : lines) {
      if (std::abs(line.box.left() - bold.box.left()) > std::min(.018, bold.box.height())) continue;
      const auto word = line.text.trimmed().toLower();
      const double gap = line.box.top() - bold.box.bottom();
      if (gap < 0 && gap > -8 * bold.box.height() &&
          (word == "regular" || word == "light" || word == "medium")) ++weights;
      if (gap >= 0 && gap < 7 * bold.box.height() && line.box.height() > bold.box.height() * 1.45 &&
          line.box.left() > .003 && line.box.right() < .997 && name.match(line.text.trimmed()).hasMatch() &&
          (!family || line.box.top() < family->box.top())) family = &line;
    }
    if (weights >= 2 && family) add(family->text, QStringLiteral("字重样张"));
  }
  for (const auto &line : lines) {
    auto m = label.match(line.text);
    if (m.hasMatch()) {
      add(m.captured(1), line.text);
      continue;
    }
    if (!specimen.match(line.text).hasMatch())
      continue;
    const TextLine *caption = nullptr;
    for (const auto &other : lines) {
      const double gap = other.box.top() - line.box.bottom();
      if (gap < -std::min(.05, line.box.height() * .32) ||
          gap > std::min(.055, line.box.height() * .9) ||
          std::abs(other.box.left() - line.box.left()) > .035 ||
          other.box.height() >= line.box.height() * .69 ||
          !name.match(other.text.trimmed()).hasMatch())
        continue;
      if (!caption || other.box.top() < caption->box.top())
        caption = &other;
    }
    if (caption)
      add(caption->text, line.text);
  }
}

QString Encoding(const AVFrame *raw) {
  auto s = [](const char *value) {
    return value ? QString::fromLatin1(value) : QStringLiteral("未知");
  };
  return QStringLiteral("%1   色域 %2   传递函数 %3   矩阵 %4   范围 %5")
      .arg(s(av_get_pix_fmt_name(AVPixelFormat(raw->format))),
           s(av_color_primaries_name(raw->color_primaries)),
           s(av_color_transfer_name(raw->color_trc)),
           s(av_color_space_name(raw->colorspace)),
           s(av_color_range_name(raw->color_range)));
}

void AnalyzeSound(const ReportSource &source, FilmAnalysis &film,
                  const std::atomic<bool> &cancel) {
  if (!source.info.has_audio || film.intervals.isEmpty())
    return;
  audio::AudioDecoder audio;
  std::string error;
  constexpr int rate = 16000;
  if (!audio.Open(source.path.toStdString(), source.info.audio.stream_index,
                  {rate, 1}, &error))
    return;
  QVector<double> energy(film.intervals.size(), 0.);
  QVector<qint64> counts(film.intervals.size(), 0);
  QVector<double> starts;
  const auto origin = source.index.PtsOfFrame(0);
  for (const auto &b : film.intervals)
    starts.append((source.index.PtsOfFrame(b.first) - origin) / 1.e6);
  const double videoStart = origin / 1.e6;
  int bin = 0;
  audio::AudioChunk chunk;
  while (!cancel.load()) {
    const auto result = audio.DecodeChunk(2048, &chunk, &error);
    if (result == audio::AudioDecodeResult::kEnd)
      break;
    if (result != audio::AudioDecodeResult::kFrame)
      return;
    for (size_t i = 0; i < chunk.frames; ++i) {
      const double t = chunk.pts_seconds - videoStart + double(i) / rate;
      if (t < 0)
        continue;
      while (bin + 1 < starts.size() && t >= starts[bin + 1])
        ++bin;
      if (bin == starts.size() - 1 &&
          t > (source.index.PtsOfFrame(film.intervals.last().last) - origin) /
                      1.e6 +
                  (film.fpsNum ? double(film.fpsDen) / film.fpsNum : 0.))
        break;
      const double sample = chunk.samples[i];
      energy[bin] += sample * sample;
      ++counts[bin];
    }
  }
  for (int i = 0; i < counts.size(); ++i)
    if (counts[i])
      film.intervals[i].sound = std::sqrt(energy[i] / counts[i]);
}
} // namespace

std::shared_ptr<FilmAnalysis> AnalyzeFilm(const ReportSource &source,
                                          const std::atomic<bool> &cancelled,
                                          const ScanProgress &progress) {
  auto film = std::make_shared<FilmAnalysis>();
  const auto fps = source.info.video.frame_rate;
  film->fpsNum = fps.num;
  film->fpsDen = fps.den;
  film->expected = source.index.size();
  if (!source.complete || !film->expected) {
    film->status = QStringLiteral("素材尚未取得完整帧索引");
    return film;
  }
  media::VideoDecoder decoder;
  std::string error;
  if (!decoder.Open(source.path.toStdString(), source.info.video.stream_index,
                    false, &error)) {
    film->status = QStringLiteral("无法打开视频进行逐帧分析");
    return film;
  }
  constexpr int maxBins = 96;
  const auto window =
      std::max<qint64>(1, (film->expected + maxBins - 1) / maxBins);
  FrameReader reader;
  RhythmCollector rhythm(film->rhythm);
  qint64 rhythmEndPtsUs = 0;
  QImage prevSmall, prevText;
  QVector<TextLine> lines;
  QVector<Accumulator> bins;
  media::DecodedFrameInfo decoded;
  bool textOK = false;
  while (!cancelled.load() && decoder.DecodeNextFrame(&decoded, &error)) {
    const qint64 frame = film->decoded++;
    if (frame == 0)
      film->encoding = Encoding(decoded.av_frame);
    auto image = reader.Read(decoded.av_frame);
    if (image.isNull()) {
      film->status = QStringLiteral("帧转换中断");
      break;
    }
    const QImage oriented = snapshot::RotateSnapshotImage(image, source.info.rotation.counterclockwise_degrees);
    film->scopes.Add(oriented, decoded.av_frame->color_primaries, decoded.av_frame->color_trc);
    if (frame == film->expected / 2) {
      film->scopes.witness = oriented.scaled(oriented.size().boundedTo({960, 960}), Qt::KeepAspectRatio, Qt::SmoothTransformation);
      film->scopes.witnessFrame = frame;
    }
    const QImage small =
        image.scaled(96, 54, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const qint64 first = frame - frame % window;
    const qint64 last = std::min(first + window - 1, film->expected - 1);
    if (frame == first + (last - first) / 2)
      film->colorCandidates.append({frame, {}, ReadLook(small), {}});
    rhythm.AddFrame(small, frame, decoded.pts_us);
    const auto &rhythmFrames = film->rhythm.frames;
    const qint64 lastSpacing = rhythmFrames.size() > 1 ?
        decoded.pts_us - rhythmFrames[rhythmFrames.size() - 2].ptsUs :
        (fps.num > 0 ? qRound64(1.e6 * fps.den / fps.num) : 1);
    const qint64 frameDuration = decoded.duration_us > 0 ? decoded.duration_us :
        std::max<qint64>(1, lastSpacing);
    rhythmEndPtsUs = decoded.pts_us + frameDuration;
    if (frame % window == 0)
      bins.append(Accumulator{});
    auto &bin = bins.last();
    Measure(small, prevSmall, frame, bin, *film);
    prevSmall = small;
    ++film->measured;
    if (image != prevText) {
      lines.clear();
      textOK = ReadFilmText(oriented, &lines);
      if (textOK) {
        ReadSmallLabels(oriented, lines);
        ReadNames(lines, frame, film->fonts);
      }
      prevText = std::move(image);
    }
    if (textOK) {
      ++film->ocrFrames;
      QStringList words;
      for (const auto &l : lines)
        words.append(l.text.simplified());
      const auto sample = words.join(QStringLiteral(" / ")).left(220);
      if (sample.size() > bin.time.words.size())
        bin.time.words = sample;
    }
    if (progress && (frame % 12 == 0 || film->decoded == film->expected))
      progress(film->decoded, film->expected);
  }
  film->complete =
      !cancelled && film->expected == film->measured && error == "到达文件末尾";
  rhythm.Finish(rhythmEndPtsUs);
  if (!film->complete && film->status.isEmpty())
    film->status = cancelled ? QStringLiteral("已取消")
                             : QStringLiteral("解码结果与完整帧索引不符");
  MergeReadings(film->fonts, std::max(1, qRound(fps.ToDouble() * 1.5)));
  Histogram total{};
  for (auto &bin : bins) {
    bin.time.luma /= bin.frames;
    bin.time.saturation /= bin.frames;
    bin.time.change /= bin.frames;
    auto largest = std::max_element(bin.colors.begin(), bin.colors.end(),
                                    [](auto &a, auto &b) { return a.n < b.n; });
    bin.time.color = largest->mean();
    film->intervals.append(bin.time);
    for (size_t j = 0; j < total.size(); ++j) {
      total[j].n += bin.colors[j].n;
      total[j].r += bin.colors[j].r;
      total[j].g += bin.colors[j].g;
      total[j].b += bin.colors[j].b;
    }
  }
  qint64 pixels = 0;
  for (const auto &c : total)
    pixels += c.n;
  std::sort(total.begin(), total.end(),
            [](auto &a, auto &b) { return a.n > b.n; });
  for (const auto &c : total)
    if (c.n)
      film->palette.append({c.mean(), double(c.n) / pixels});
  if (!cancelled && film->complete)
    AnalyzeSound(source, *film, cancelled);
  return film;
}

QString FilmAnalysis::Timecode(qint64 frame) const {
  return snapshot::FormatSnapshotTimecode(frame, fpsNum, fpsDen)
      .replace('-', ':');
}

QString FilmAnalysis::ModelNotes() const {
  QStringList out;
  out << QStringLiteral("FFmpeg 顺序解码 %1 帧，测量 %2 帧，索引 %3 帧。%4。%5")
             .arg(decoded)
             .arg(measured)
             .arg(expected)
             .arg(complete ? QStringLiteral("全片覆盖") : status, encoding);
  if (scopes.pixels) {
    out << QStringLiteral("逐帧取样示波器累计 %1 个像素。解码 RGB 经 Rec.709 投影，Y′ 码值 0–255 的 P10 / P50 / P90 为 %2 / %3 / %4。")
        .arg(scopes.pixels).arg(scopes.Percentile(0,10)).arg(scopes.Percentile(0,50)).arg(scopes.Percentile(0,90));
    out << QStringLiteral("全片 RGB 中位码值分别为 %1 / %2 / %3，CbCr 半径 0.03 内的像素占 %4%。")
        .arg(scopes.Percentile(1,50)).arg(scopes.Percentile(2,50)).arg(scopes.Percentile(3,50))
        .arg(100.*scopes.neutral/scopes.pixels,0,'f',1);
    if (!rhythm.density.isEmpty()) {
      const auto peak = std::max_element(rhythm.density.cbegin(), rhythm.density.cend(),
                                         [](auto a, auto b){ return a.y() < b.y(); });
      out << QStringLiteral("基于逐帧 PTS 的剪辑节奏曲线：%1 个候选边界，%2 秒三角窗；密度峰 %3 个候选／秒，位于 %4。密度与镜头内运动、叙事高潮分别解释。")
          .arg(rhythm.candidates.size()).arg(rhythm.densityWindowSeconds,0,'f',2)
          .arg(peak->y(),0,'f',2).arg(RhythmTimecode(qRound64(peak->x()*1.e6)));
    }
    if (measured > 1)
      out << QStringLiteral("%1 个相邻帧对中，%2 对 RGB 平均绝对差小于 0.5%，%3 对达到 20%。数值描述画面变化，不代表镜头总数。")
          .arg(measured - 1).arg(quietPairs).arg(jumpPairs);
  }
  QStringList inks;
  for (const auto &c : palette.mid(0, 8))
    inks << QStringLiteral("%1 %2%")
                .arg(c.color.name())
                .arg(100 * c.share, 0, 'f', 1);
  out << QStringLiteral("色相与中性色分组的代表色及像素占比：") +
             inks.join(", ");
  out << QStringLiteral("全片时间表，Y′为编码亮度，S为饱和度，Δ为相邻帧 RGB 平均变化，均为百分比。"
                        "峰值时间是回看位置，硬切、闪白和持续运动都可能引起峰值。");
  const int step = std::max(1, int((intervals.size() + 23) / 24));
  for (int start = 0; start < intervals.size(); start += step) {
    const int end = std::min(start + step, int(intervals.size()));
    const FilmInterval* peak = &intervals[start];
    double light = 0, saturation = 0, change = 0, energy = 0;
    qint64 count = 0, audioCount = 0;
    QStringList words;
    for (int j = start; j < end; ++j) {
      const auto& b = intervals[j];
      const qint64 n = b.last - b.first + 1;
      light += b.luma * n;
      saturation += b.saturation * n;
      change += b.change * n;
      count += n;
      if (b.sound >= 0) {
        energy += b.sound * b.sound * n;
        audioCount += n;
      }
      if (b.peak > peak->peak) peak = &b;
      const auto excerpt = b.words.simplified().left(68);
      if (!excerpt.isEmpty() && !words.contains(excerpt)) words.append(excerpt);
    }
    if (count <= 0) continue;
    QString line = QStringLiteral("%1 至 %2  Y′%3 S%4 Δ%5；段内变化峰 %6（%7%）")
        .arg(Timecode(intervals[start].first), Timecode(intervals[end-1].last))
        .arg(qRound(100 * light / count)).arg(qRound(100 * saturation / count))
        .arg(100 * change / count, 0, 'f', 1).arg(Timecode(peak->peakFrame)).arg(qRound(100 * peak->peak));
    if (audioCount) line += QStringLiteral("，RMS %1 dBFS").arg(10 * std::log10(std::max(1e-10, energy / audioCount)), 0, 'f', 1);
    if (!words.isEmpty()) line += QStringLiteral("，OCR «%1»").arg(words.join(" | ").left(135));
    out << line;
  }
  for (const auto &f : fonts)
    out << QStringLiteral("字体标注候选 %1，画面文字 %2，%3")
               .arg(f.family, f.example, Timecode(f.frame));
  return out.join('\n');
}
} // namespace lapian::report
