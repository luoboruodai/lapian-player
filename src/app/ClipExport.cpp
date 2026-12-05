#include "app/ClipExport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <filesystem>

extern "C" {
#include <libavutil/mathematics.h>
}

namespace lapian::app {
namespace {
QString Seconds(qint64 us) { return QString::number(us / 1e6, 'f', 6); }

QStringList Input(const QString& file, qint64 seekUs) {
  QStringList args;
  if (seekUs > 0)
    args << "-seek_timestamp" << "1" << "-ss" << Seconds(seekUs) << "-noaccurate_seek";
  return args << "-i" << file;
}
}  // namespace

std::optional<ClipSelection> SelectClip(const QString& video, const QString& separateAudio,
    const media::MediaInfo& info, const media::FrameIndex& index, qint64 in, qint64 out) {
  if (!index.IsReliable() || in < 0 || out < in || out >= static_cast<qint64>(index.size()) ||
      !QFileInfo(video).isFile() || (!separateAudio.isEmpty() && !QFileInfo(separateAudio).isFile()))
    return std::nullopt;

  ClipSelection clip;
  clip.videoPath = video;
  clip.separateAudioPath = separateAudio;
  clip.videoStream = info.video.stream_index;
  clip.audioStream = separateAudio.isEmpty() ? info.audio.stream_index : 0;
  clip.frames = out - in + 1;
  clip.beginUs = index.PtsOfFrame(in);
  const auto lastUs = index.PtsOfFrame(out);
  if (out + 1 < static_cast<qint64>(index.size())) {
    clip.endUs = index.PtsOfFrame(out + 1);
  } else {
    clip.endUs = lastUs;
    const auto& v = info.video;
    if (v.duration > 0 && v.time_base.valid()) {
      const AVRational tb{v.time_base.num, v.time_base.den};
      const auto start = v.start_time == media::kNoTimestamp ? index.PtsOfFrame(0)
          : av_rescale_q(v.start_time, tb, {1, 1000000});
      clip.endUs = start + av_rescale_q(v.duration, tb, {1, 1000000});
    }
    if (clip.endUs <= lastUs) {
      qint64 interval = out > 0 ? lastUs - index.PtsOfFrame(out - 1) : 0;
      if (interval <= 0 && v.frame_rate.valid())
        interval = av_rescale(v.frame_rate.den, 1000000, v.frame_rate.num);
      if (interval <= 0) return std::nullopt;
      clip.endUs = lastUs + interval;
    }
  }
  clip.lastDurationUs = clip.endUs - lastUs;
  // Seek just before the preceding keyframe. The filters make the exact cut on decoded PTS.
  const auto key = index.KeyframeAtOrBeforeFrame(in);
  if (key > 0) clip.seekUs = index.PtsOfFrame(key) - 100000;
  return clip;
}

ClipExport::ClipExport(QObject* parent) : QObject(parent) {
  connect(&process_, &QProcess::readyReadStandardOutput, this, &ClipExport::ReadProgress);
  connect(&process_, &QProcess::readyReadStandardError, this, [this] {
    diagnostic_ = (diagnostic_ + process_.readAllStandardError()).right(1600);
  });
  connect(&process_, &QProcess::finished, this, &ClipExport::Complete);
  connect(&process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
    if (e == QProcess::FailedToStart)
      emit finished(false, tr("无法启动片段编码器。请检查播放器安装。"));
  });
}

ClipExport::~ClipExport() {
  process_.disconnect(this);
  if (process_.state() != QProcess::NotRunning) {
    process_.kill();
    process_.waitForFinished();
  }
}

void ClipExport::Start(const ClipSelection& clip, const QString& destination) {
  const QFileInfo target(destination);
  if (target == QFileInfo(clip.videoPath) ||
      (!clip.separateAudioPath.isEmpty() && target == QFileInfo(clip.separateAudioPath))) {
    emit finished(false, tr("请选择另一个文件名，原片正在使用。"));
    return;
  }
  stage_ = std::make_unique<QTemporaryDir>(target.absoluteDir().filePath(".lapian-clip-XXXXXX"));
  if (!stage_->isValid()) {
    emit finished(false, tr("无法写入所选目录。"));
    return;
  }
  destination_ = target.absoluteFilePath();
  expected_ = clip.frames;
  QStringList args{"-hide_banner", "-nostdin", "-v", "error", "-xerror", "-copyts",
                   "-progress", "pipe:1", "-nostats"};
  args += Input(clip.videoPath, clip.seekUs);
  if (!clip.separateAudioPath.isEmpty()) args += Input(clip.separateAudioPath, clip.seekUs);
  args << "-map" << QStringLiteral("0:%1").arg(clip.videoStream);
  const QString vfilter = QStringLiteral(
      "settb=AVTB,trim=start_pts=%1:end_pts=%2,pad=ceil(iw/2)*2:ceil(ih/2)*2")
      .arg(clip.beginUs).arg(clip.endUs);
  args << "-vf" << vfilter << "-fps_mode" << "passthrough" << "-enc_time_base:v" << "1:1000000";
#ifdef Q_OS_MACOS
  args << "-c:v" << "h264_videotoolbox" << "-allow_sw" << "1" << "-q:v" << "70";
#else
  args << "-c:v" << "h264_mf" << "-rate_control" << "quality" << "-quality" << "85";
#endif
  // Shift PTS/DTS to start at 0 in the bitstream filter rather than vf_setpts, because
  // FFmpeg 7.1's setpts clears the filter-link frame rate to 1/0, causing h264_mf to
  // fall back to 1/enc_time_base = 1,000,000 fps and reject SetOutputType(E_FAIL).
  // MP4 normally infers the last sample duration from the nominal rate. With VFR the
  // out frame can hold until a much later next PTS. Use the measured hold for that packet.
  args << "-pix_fmt" << "yuv420p" << "-bf" << "0" << "-bsf:v"
       << QStringLiteral("setts=pts=PTS-%1:dts=DTS-%1:duration='if(eq(N,%2),%3,DURATION)'")
          .arg(clip.beginUs).arg(clip.frames - 1).arg(clip.lastDurationUs);
  if (clip.audioStream >= 0) {
    const QString afilter = QStringLiteral("atrim=start=%1:end=%2,asetpts=PTS-(%1)/TB")
        .arg(Seconds(clip.beginUs), Seconds(clip.endUs));
    args << "-map" << QStringLiteral("%1:%2").arg(clip.separateAudioPath.isEmpty() ? 0 : 1)
                            .arg(clip.audioStream)
         << "-af" << afilter << "-c:a" << "aac" << "-b:a" << "192k";
  }
  args << "-map_chapters" << "-1" << "-map_metadata" << "-1" << "-movflags" << "+faststart"
       << "-f" << "mp4" << stage_->filePath("clip.mp4");
  QString executable = QCoreApplication::applicationDirPath() + "/lapian-clip-ffmpeg";
#ifdef Q_OS_WIN
  executable += ".exe";
#endif
  process_.start(executable, args, QIODevice::ReadOnly);
}

void ClipExport::Cancel() {
  cancelled_ = true;
  if (process_.state() != QProcess::NotRunning) process_.kill();
}

void ClipExport::ReadProgress() {
  while (process_.canReadLine()) {
    const auto line = process_.readLine().trimmed();
    if (line.startsWith("frame=")) {
      written_ = line.mid(6).trimmed().toLongLong();
      if (expected_ > 0) emit progress(static_cast<int>(std::min<qint64>(99, written_ * 100 / expected_)));
    }
  }
}

void ClipExport::Complete(int code, QProcess::ExitStatus status) {
  ReadProgress();
  if (cancelled_) { emit finished(false, {}); return; }
  if (code || status != QProcess::NormalExit) {
    const auto detail = QString::fromUtf8(diagnostic_ + process_.readAllStandardError()).trimmed();
    emit finished(false, tr("片段编码失败。%1").arg(detail));
    return;
  }
  if (written_ != expected_) {
    emit finished(false, tr("所选范围为 %1 帧，实际编码 %2 帧。请检查片源或索引。").arg(expected_).arg(written_));
    return;
  }
  std::error_code error;
  std::filesystem::rename(QFileInfo(stage_->filePath("clip.mp4")).filesystemAbsoluteFilePath(),
                          QFileInfo(destination_).filesystemAbsoluteFilePath(), error);
  if (error) { emit finished(false, tr("无法保存片段。请检查目标文件是否正被使用。")); return; }
  emit finished(true, {});
}
}  // namespace lapian::app
