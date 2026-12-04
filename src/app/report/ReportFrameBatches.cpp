#include "app/report/ReportFrameBatches.h"
#include "app/SnapshotImage.h"
#include "media/SnapshotNaming.h"
#include <QBuffer>
#include <QImageReader>
#include <QJsonObject>
#include <QPainter>
extern "C" {
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace lapian::report {
QImage ReportFrameImage(const AVFrame* raw, int rotation, QSize bounds) {
  if (!raw || raw->width <= 0 || raw->height <= 0) return {};
  QSize size(raw->width, raw->height);
  if (size.width() > bounds.width() || size.height() > bounds.height()) size.scale(bounds, Qt::KeepAspectRatio);
  QImage image(size, QImage::Format_RGB888);
  if (image.isNull()) return {};
  auto* scaler = sws_getContext(raw->width, raw->height, static_cast<AVPixelFormat>(raw->format),
                                size.width(), size.height(), AV_PIX_FMT_RGB24, SWS_BICUBIC,
                                nullptr, nullptr, nullptr);
  if (!scaler) return {};
  int matrix = SWS_CS_DEFAULT;
  switch (raw->colorspace) {
    case AVCOL_SPC_BT709: matrix = SWS_CS_ITU709; break;
    case AVCOL_SPC_FCC: matrix = SWS_CS_FCC; break;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: matrix = SWS_CS_ITU601; break;
    case AVCOL_SPC_SMPTE240M: matrix = SWS_CS_SMPTE240M; break;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: matrix = SWS_CS_BT2020; break;
    default: break;
  }
  const int* coefficients = sws_getCoefficients(matrix);
  sws_setColorspaceDetails(scaler, coefficients, raw->color_range == AVCOL_RANGE_JPEG,
                          coefficients, 1, 0, 1 << 16, 1 << 16);
  uint8_t* dest[4] = {image.bits()};
  int strides[4] = {static_cast<int>(image.bytesPerLine())};
  const int rows = sws_scale(scaler, raw->data, raw->linesize, 0, raw->height, dest, strides);
  sws_freeContext(scaler);
  if (rows != size.height()) return {};
  return snapshot::RotateSnapshotImage(image, rotation);
}

namespace {
constexpr int kColumns = 4, kRows = 4, kCells = kColumns * kRows;
constexpr int kImagesPerBatch = 8;

void AddText(QJsonArray& parts, const QString& text) {
  parts.append(QJsonObject{{"type","text"},{"text",text}});
}

bool AddPicture(FrameBatch& batch, const QImage& image, const QString& caption) {
  QByteArray jpeg;
  QBuffer buffer(&jpeg);
  if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "JPEG", 87)) {
    batch.error = QStringLiteral("画面编码失败。");
    return false;
  }
  AddText(batch.parts, caption);
  batch.parts.append(QJsonObject{{"type","image_url"},{"image_url",QJsonObject{
      {"url","data:image/jpeg;base64," + QString::fromLatin1(jpeg.toBase64())}}}});
  return true;
}
}  // namespace

FrameBatch ReportFrameBatches::Next(const std::atomic<bool>& cancelled) {
  FrameBatch batch;
  const auto& src = *data_.source;
  const qint64 total = static_cast<qint64>(src.index.size());
  const auto fps = src.info.video.frame_rate;
  const auto time = [&](qint64 n) { return snapshot::FormatSnapshotTimecode(n, fps.num, fps.den).replace('-', ':'); };
  std::string why;
  if (!eof_) {
    if (!decoder_.IsOpen() && !decoder_.Open(src.path.toStdString(), src.info.video.stream_index, false, &why)) {
      batch.error = QStringLiteral("无法读取影片：") + QString::fromStdString(why);
      return batch;
    }
    const qint64 begin = frame_;
    for (int sheet = 0; sheet < kImagesPerBatch && frame_ < total; ++sheet) {
      const auto first = frame_;
      const int count = static_cast<int>(std::min<qint64>(kCells, total - frame_));
      QImage plate;
      QPainter painter;
      QSize cell;
      for (int slot = 0; slot < count; ++slot) {
        if (cancelled) return {};
        media::DecodedFrameInfo decoded;
        if (!decoder_.DecodeNextFrame(&decoded, &why)) {
          batch.error = QStringLiteral("影片在帧 %1 读取失败：%2").arg(frame_).arg(QString::fromStdString(why));
          return batch;
        }
        const auto img = ReportFrameImage(decoded.av_frame, src.info.rotation.counterclockwise_degrees, {320,320});
        if (img.isNull()) { batch.error = QStringLiteral("无法转换帧 %1。").arg(frame_); return batch; }
        if (slot == 0) {
          cell = img.size();
          plate = QImage(cell.width()*std::min(count,kColumns), cell.height()*((count+kColumns-1)/kColumns), QImage::Format_RGB32);
          plate.fill(Qt::black);
          painter.begin(&plate);
        }
        const QSize fit = img.size().scaled(cell,Qt::KeepAspectRatio);
        const QPoint pos(slot % kColumns * cell.width() + (cell.width()-fit.width())/2,
                         slot / kColumns * cell.height() + (cell.height()-fit.height())/2);
        painter.drawImage(QRect(pos, fit), img);
        ++frame_;
      }
      painter.end();
      const QString caption = QStringLiteral("连续帧 %1 至 %2，%3 至 %4。共 %5 格，每行四格，从左到右、从上到下。")
                                  .arg(first).arg(frame_-1).arg(time(first),time(frame_-1)).arg(count);
      if (!AddPicture(batch, plate, caption)) return batch;
    }
    if (frame_ == total) {
      media::DecodedFrameInfo extra;
      if (decoder_.DecodeNextFrame(&extra, &why) || why != "到达文件末尾") {
        batch.error = QStringLiteral("影片结尾与索引不一致，请刷新影片资料。");
        return batch;
      }
      decoder_.Close();
      eof_ = true;
    }
    batch.frames = frame_ - begin;
    batch.range = QStringLiteral("帧 %1 至 %2（%3 至 %4）").arg(begin).arg(frame_-1).arg(time(begin),time(frame_-1));
    return batch;
  }
  while (record_ < data_.frames.size() && batch.images < kImagesPerBatch) {
    if (cancelled) return {};
    const auto& rec = data_.frames[record_];
    const auto caption = QStringLiteral("帧 %1  %2  %3\n%4").arg(rec.frame).arg(rec.timecode, rec.label, rec.note);
    if (rec.images.isEmpty()) AddText(batch.parts, caption);
    while (image_ < rec.images.size() && batch.images < kImagesPerBatch) {
      QImageReader reader(rec.images[image_]);
      reader.setAutoTransform(true);
      if (reader.size().width() > 1280 || reader.size().height() > 1280)
        reader.setScaledSize(reader.size().scaled(1280,1280,Qt::KeepAspectRatio));
      const QImage img = reader.read();
      if (img.isNull()) { batch.error = QStringLiteral("无法读取帧 %1 的第 %2 张参考图。").arg(rec.frame).arg(image_+1); return batch; }
      if (!AddPicture(batch, img, caption)) return batch;
      ++image_;
      ++batch.images;
    }
    if (image_ == rec.images.size()) { ++record_; image_ = 0; }
    if (batch.parts.size() >= 32) break;
  }
  batch.range = QStringLiteral("标记与截图");
  return batch;
}

}  // namespace lapian::report
