#include "app/ClipExport.h"
#include "media/MediaProbe.h"
#include "media/OnlineIndexBuilder.h"
#include "online/GrowingSource.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdio>

using lapian::app::ClipExport;
using lapian::app::ClipSelection;
using lapian::app::SelectClip;
using lapian::media::FrameIndex;

namespace {
bool Write(const ClipSelection& clip, const QString& path, bool cancel = false) {
  ClipExport exportJob;
  QEventLoop wait;
  bool done = false;
  bool saved = false;
  QObject::connect(&exportJob, &ClipExport::finished, &wait, [&](bool ok, const QString& detail) {
    if (!detail.isEmpty()) std::fprintf(stderr, "%s\n", qPrintable(detail));
    saved = ok;
    done = true;
    wait.quit();
  });
  exportJob.Start(clip, path);
  if (cancel) exportJob.Cancel();
  if (!done) wait.exec();
  return saved;
}

QByteArray Read(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return file.readAll();
}

// A 120-packet MP4 with an edit list: the first keyframe is decoded only
// as a reference. Both indexing paths must number the 119 visible frames alike.
bool TestPreroll(const QString& source, const QString& output) {
  const auto path = source.toStdString();
  const auto probe = lapian::media::ProbeMedia(path);
  FrameIndex index;
  std::string error;
  if (!probe.ok || !index.BuildFromFile(path, 0, &error) ||
      index.size() != 119 || index.PtsOfFrame(0) != 0) return false;

  auto bytes = std::make_shared<lapian::online::GrowingSource>(QFileInfo(source).size());
  bytes->Publish(bytes->Size());
  const auto online = lapian::media::BuildOnlineIndex(bytes, path, 0, 0, nullptr);
  if (!online.ok || !online.complete || online.index.size() != index.size()) return false;
  for (qint64 i = 0; i < 119; ++i) {
    if (online.index.PtsOfFrame(i) != index.PtsOfFrame(i)) return false;
  }
  const auto clip = SelectClip(source, {}, probe.info, index, 0, 107);
  FrameIndex encoded;
  if (!clip || !Write(*clip, output) || !encoded.BuildFromFile(output.toStdString(), 0, &error) ||
      encoded.size() != 108) return false;
  for (qint64 i = 0; i < 108; ++i) {
    if (encoded.PtsOfFrame(i) != index.PtsOfFrame(i)) return false;
  }
  return true;
}
}

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  QTemporaryDir temp;
  if (argc == 2) return TestPreroll(app.arguments().at(1), temp.filePath("clip.mp4")) ? 0 : 1;
  const QString source = temp.filePath("source.mp4");
  if (!QFile::copy(QStringLiteral(CLIP_FIXTURE), source)) return 1;
  const auto probe = lapian::media::ProbeMedia(source.toStdString());
  std::string error;
  FrameIndex index;
  if (!probe.ok || !index.BuildFromFile(source.toStdString(), probe.info.video.stream_index, &error)) return 2;
  const auto end = static_cast<qint64>(index.size()) - 1;
  const auto selected = SelectClip(source, {}, probe.info, index, 1, 5);
  const auto last = SelectClip(source, {}, probe.info, index, end, end);
  if (!selected || !last || selected->frames != 5 || selected->endUs != index.PtsOfFrame(6) ||
      last->frames != 1 || last->endUs <= last->beginUs ||
      SelectClip(source, {}, probe.info, index, 3, 2) ||
      SelectClip(source, {}, probe.info, index, 0, end + 1)) return 3;

  const QString output = temp.filePath("output.mp4");
  if (!Write(*selected, output)) return 4;
  FrameIndex result;
  if (!result.BuildFromFile(output.toStdString(), 0, &error) || result.size() != 5) return 5;
  if (!Write(*last, output) || !result.BuildFromFile(output.toStdString(), 0, &error) ||
      result.size() != 1) return 6;
  const auto previous = Read(output);
  if (previous.isEmpty() || Write(*selected, output, true) || Read(output) != previous) return 7;
  auto wrongCount = *selected;
  ++wrongCount.frames;
  if (Write(wrongCount, output) || Read(output) != previous) return 8;
  const auto original = Read(source);
  if (Write(*selected, source) || Read(source) != original) return 9;
  return 0;
}
