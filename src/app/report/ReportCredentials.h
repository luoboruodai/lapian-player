#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

namespace lapian::report {

QString OfficialReportEndpoint();
QString DefaultReportModel();
bool IsOfficialReportEndpoint(const QUrl& normalizedEndpoint);
// Presets use their normalized base URL; custom services use their complete
// normalized chat endpoint in a separate namespace.
QString ProviderCredentialAccount(const QString& base, bool custom = false);
bool HasSavedProviderKey(const QString& account);
QByteArray SavedProviderKey(const QString& account);
bool StoreProviderKey(const QString& account, const QByteArray& value);
bool ClearProviderKey(const QString& account);

}  // namespace lapian::report
