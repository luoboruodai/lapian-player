#include "app/report/ReportVideo.h"
#include "app/report/ReportFrames.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QCoreApplication>

namespace lapian::report {

VideoInput ReportVideoInput(const QUrl& endpoint, const QString& model) {
  if (endpoint.scheme() != "https" || (endpoint.port(443) != 443)) return VideoInput::None;
  const auto host = endpoint.host();
  if (host == "generativelanguage.googleapis.com" && model.startsWith("gemini-") &&
      !model.contains("image") && !model.contains("audio"))
    return VideoInput::GeminiVideo;
  if (host == "api.moonshot.cn" &&
      (model == "kimi-k2.5" || model == "kimi-k2.6" || model.startsWith("kimi-k2.7-code")))
    return VideoInput::ChatVideo;
  static const QRegularExpression qwen(QStringLiteral("^qwen(2\\.5-vl|3-vl|3\\.[5678]($|-)|4-max|-vl-(plus|max))"));
  if (host == "dashscope.aliyuncs.com" && qwen.match(model).hasMatch()) return VideoInput::ChatVideo;
  return VideoInput::None;
}

qint64 ProxyByteLimit(const QUrl& endpoint) {
  // DashScope accepts less than 10 MB after base64. Keep inline requests bounded elsewhere, too.
  return endpoint.host() == "dashscope.aliyuncs.com" ? 7'400'000 : 24'000'000;
}

bool PrepareProxyCommand(const ReportSource& source, const QUrl& endpoint, const QString& output,
                         QProcess* process, QString* error) {
  if (!source.complete || !QFileInfo(source.path).isFile() || source.info.duration_us <= 0) {
    *error = QStringLiteral("完整影片尚不可用。可取消勾选小样，用已取得的画面起草。");
    return false;
  }
  QString ffmpeg = QCoreApplication::applicationDirPath() + "/lapian-clip-ffmpeg";
#ifdef Q_OS_WIN
  ffmpeg += ".exe";
#endif
  if (!QFileInfo(ffmpeg).isExecutable()) {
    *error = QStringLiteral("找不到随播放器安装的视频编码器。请重新安装，或使用分镜起草。");
    return false;
  }
  const auto& info = source.info;
  const double seconds = info.duration_us / 1e6;
  const int audioKbps = info.has_audio ? 64 : 0;
  const int rate = int(std::min(3500., ProxyByteLimit(endpoint) * .82 * 8 / (1000 * seconds))) - audioKbps;
  if (rate < 160) {
    *error = QStringLiteral("片长超出此接口的小样容量。取消勾选小样可用全片测量和分镜起草。");
    return false;
  }
  // Preserve portrait orientation, display aspect and source cadence. Do not copy attachments or metadata.
  const QString scale = QStringLiteral("scale=w='min(iw,if(gte(dar,1),1920,1080))':"
      "h='min(ih,if(gte(dar,1),1080,1920))':force_original_aspect_ratio=decrease:"
      "force_divisible_by=2");
  QStringList args{"-hide_banner","-nostdin","-v","error","-xerror","-i",source.path,
                   "-map",QStringLiteral("0:%1").arg(info.video.stream_index)};
  if (info.has_audio) args << "-map" << QStringLiteral("0:%1").arg(info.audio.stream_index)
                           << "-c:a" << "aac" << "-b:a" << "64k" << "-ac" << "2";
  args << "-sn" << "-dn" << "-map_metadata" << "-1" << "-map_chapters" << "-1"
       << "-vf" << scale;
#ifdef Q_OS_MACOS
  args << "-c:v" << "h264_videotoolbox" << "-allow_sw" << "1";
#else
  args << "-c:v" << "h264_mf";
#endif
  args << "-pix_fmt" << "yuv420p"
       << "-b:v" << QString::number(rate) + "k" << "-maxrate" << QString::number(rate) + "k"
       << "-bufsize" << QString::number(rate * 2) + "k" << "-movflags" << "+faststart" << output;
  process->setProgram(ffmpeg);
  process->setArguments(args);
  return true;
}
} // namespace lapian::report
