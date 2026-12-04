#pragma once

#include <QProcess>
#include <QUrl>

namespace lapian::report {
struct ReportSource;
enum class VideoInput { None, ChatVideo, GeminiVideo };

VideoInput ReportVideoInput(const QUrl& endpoint, const QString& model);
qint64 ProxyByteLimit(const QUrl& endpoint);
bool PrepareProxyCommand(const ReportSource& source, const QUrl& endpoint, const QString& output,
                         QProcess* process, QString* error);
} // namespace lapian::report
