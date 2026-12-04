#pragma once

#include "core/FrameMath.h"
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QVector>

namespace lapian::report {
struct ReportReference {
  qint64 frame = -1;
  QString timecode;
  QString token;
};

// Providers put frame addresses after the paragraph so the published copy
// can carry its evidence in the figure captions. Older plain prose stays literal.
struct ReportPassage {
  QString prose;
  QString suffix;
  QString stills;
  QString motion;
};

inline ReportPassage ParseReportPassage(const QString &line) {
  static const QRegularExpression tag(QStringLiteral(
      R"(\s*〔(画面|位移)\s*[：:]\s*([^〔〕\r\n]+)〕\s*$)"));
  static const QString address = QStringLiteral(
      R"((?:帧(?:号)?\s*\d{1,18}|\d{2,4}:\d{2}:\d{2}:\d{2,3}))");
  static const QString range = QStringLiteral("%1(?:\\s*(?:至|到|[-–—~～])\\s*(?:%1|\\d{1,18}))?").arg(address);
  static const QRegularExpression list(QStringLiteral("^%1(?:\\s*[、，,]\\s*%1)*$").arg(range));
  ReportPassage part{line,{},{},{}};
  while (true) {
    const auto match = tag.match(part.prose);
    if (!match.hasMatch() || !list.match(match.captured(2).trimmed()).hasMatch()) break;
    auto &targets = match.captured(1) == QStringLiteral("位移") ? part.motion : part.stills;
    targets.prepend(match.captured(2) + ' ');
    part.suffix.prepend(part.prose.mid(match.capturedStart()));
    part.prose.truncate(match.capturedStart());
  }
  return part;
}

// The application's timecodes are NDF frame addresses, including 23.976/29.97.
// A frame range denotes its two endpoints, not every intervening frame.
inline QVector<ReportReference> ReportReferences(const QString &text,
                                                 int num = 0, int den = 1) {
  static const QRegularExpression pattern(QStringLiteral(
      R"((?<![\d:])(\d{2,4}:\d{2}:\d{2}:\d{2,3})(?![\d:])|(?:(?<![每逐等])帧(?:号)?\s*|\b[Ff]rame\s*#?\s*)(\d{1,18})(?![\dA-Za-z]|\s*[×x]\s*\d)(?:\s*(?:至|到|[-–—~～])\s*(?:帧\s*)?(\d{1,18})(?![\dA-Za-z]))?)"));
  const core::TimecodeFormatter formatter(core::FrameRate(num, den));
  QVector<ReportReference> refs;
  QSet<QString> seen;
  auto add = [&](ReportReference ref) {
    const QString key =
        ref.frame >= 0 ? QString::number(ref.frame) : ref.timecode;
    if (!seen.contains(key)) {
      seen.insert(key);
      refs.append(std::move(ref));
    }
  };
  auto matches = pattern.globalMatch(text);
  while (matches.hasNext()) {
    const auto match = matches.next();
    if (!match.captured(1).isEmpty()) {
      std::int64_t frame = -1;
      formatter.Parse(match.captured(1).toStdString(), &frame);
      add({frame, match.captured(1), match.captured(1)});
    } else {
      for (int group : {2, 3}) {
        if (match.captured(group).isEmpty())
          continue;
        const auto frame = match.captured(group).toLongLong();
        add({frame,
             formatter.valid()
                 ? QString::fromStdString(formatter.FromFrame(frame).ToString())
                 : QString(),
             QStringLiteral("帧 %1").arg(frame)});
      }
    }
  }
  return refs;
}
} // namespace lapian::report
