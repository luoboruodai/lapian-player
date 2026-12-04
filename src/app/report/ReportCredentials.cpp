#include "app/report/ReportCredentials.h"
#include "app/report/ReportAi.h"

#include <QHash>
#include <string>

#ifdef Q_OS_MACOS
#include <Security/Security.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#include <wincred.h>
#endif

namespace lapian::report {
namespace {

constexpr auto kService = "org.happinessjo.lapian-player.report.provider";

QString CanonicalAccount(const QString& input) {
  const bool custom = input.startsWith(QStringLiteral("custom:"));
  return ProviderCredentialAccount(custom ? input.mid(7) : input, custom);
}

#ifdef LAPIAN_REPORT_CREDENTIALS_TEST_BACKEND
QHash<QString, QByteArray>& TestKeys() {
  static QHash<QString, QByteArray> keys;
  return keys;
}
#elif defined(Q_OS_MACOS)
CFMutableDictionaryRef KeyQuery(const QString& account) {
  auto q = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
  CFDictionarySetValue(q, kSecAttrService, CFSTR("org.happinessjo.lapian-player.report.provider"));
  const auto name = account.toCFString();
  CFDictionarySetValue(q, kSecAttrAccount, name);
  CFRelease(name);
  return q;
}
#elif defined(Q_OS_WIN)
std::wstring CredentialTarget(const QString& account) {
  return QString::fromLatin1(kService).append(QLatin1Char(':')).append(account).toStdWString();
}
#endif

bool KeyExists(const QString& account) {
#ifdef LAPIAN_REPORT_CREDENTIALS_TEST_BACKEND
  return TestKeys().contains(account);
#elif defined(Q_OS_MACOS)
  auto q = KeyQuery(account);
  const bool found = SecItemCopyMatching(q, nullptr) == errSecSuccess;
  CFRelease(q);
  return found;
#elif defined(Q_OS_WIN)
  PCREDENTIALW credential = nullptr;
  const auto target = CredentialTarget(account);
  const bool found = CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential);
  if (credential) CredFree(credential);
  return found;
#else
  Q_UNUSED(account);
  return false;
#endif
}

QByteArray ReadKey(const QString& account) {
#ifdef LAPIAN_REPORT_CREDENTIALS_TEST_BACKEND
  return TestKeys().value(account);
#elif defined(Q_OS_MACOS)
  auto q = KeyQuery(account);
  CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
  CFTypeRef value = nullptr;
  const auto status = SecItemCopyMatching(q, &value);
  CFRelease(q);
  QByteArray bytes;
  if (status == errSecSuccess && value && CFGetTypeID(value) == CFDataGetTypeID()) {
    const auto data = static_cast<CFDataRef>(value);
    bytes = QByteArray(reinterpret_cast<const char*>(CFDataGetBytePtr(data)), CFDataGetLength(data));
  }
  if (value) CFRelease(value);
  return bytes;
#elif defined(Q_OS_WIN)
  PCREDENTIALW credential = nullptr;
  const auto target = CredentialTarget(account);
  if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential)) return {};
  QByteArray bytes(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
  CredFree(credential);
  return bytes;
#else
  Q_UNUSED(account);
  return {};
#endif
}

bool WriteKey(const QString& account, const QByteArray& key) {
#ifdef LAPIAN_REPORT_CREDENTIALS_TEST_BACKEND
  TestKeys().insert(account, key);
  return true;
#elif defined(Q_OS_MACOS)
  auto q = KeyQuery(account);
  auto values = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  auto data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(key.constData()), key.size());
  CFDictionarySetValue(values, kSecValueData, data);
  CFDictionarySetValue(values, kSecAttrLabel, CFSTR("Lapian · Report API Key"));
  auto status = SecItemUpdate(q, values);
  if (status == errSecItemNotFound) {
    CFDictionarySetValue(q, kSecValueData, data);
    CFDictionarySetValue(q, kSecAttrLabel, CFSTR("Lapian · Report API Key"));
    status = SecItemAdd(q, nullptr);
  }
  CFRelease(data);
  CFRelease(values);
  CFRelease(q);
  return status == errSecSuccess;
#elif defined(Q_OS_WIN)
  const auto target = CredentialTarget(account);
  CREDENTIALW credential{};
  credential.Type = CRED_TYPE_GENERIC;
  credential.TargetName = const_cast<LPWSTR>(target.c_str());
  credential.CredentialBlobSize = static_cast<DWORD>(key.size());
  credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(key.constData()));
  credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
  return CredWriteW(&credential, 0);
#else
  Q_UNUSED(account);
  Q_UNUSED(key);
  return false;
#endif
}

bool DeleteKey(const QString& account) {
#ifdef LAPIAN_REPORT_CREDENTIALS_TEST_BACKEND
  TestKeys().remove(account);
  return true;
#elif defined(Q_OS_MACOS)
  auto q = KeyQuery(account);
  const auto status = SecItemDelete(q);
  CFRelease(q);
  return status == errSecSuccess || status == errSecItemNotFound;
#elif defined(Q_OS_WIN)
  const auto target = CredentialTarget(account);
  return CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND;
#else
  Q_UNUSED(account);
  return false;
#endif
}
}  // namespace

QString OfficialReportEndpoint() { return QStringLiteral("https://api.openai.com/v1"); }
QString DefaultReportModel() { return QStringLiteral("gpt-4.1-mini"); }

bool IsOfficialReportEndpoint(const QUrl& url) {
  return url.isValid() && url.scheme() == QStringLiteral("https") &&
         url.host() == QStringLiteral("api.openai.com") && url.port(443) == 443 &&
         url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment() &&
         url.path(QUrl::FullyEncoded) == QStringLiteral("/v1/chat/completions");
}

QString ProviderCredentialAccount(const QString& base, bool custom) {
  QUrl url;
  if (custom) {
    if (!ResolveReportAiEndpoint(base, &url, nullptr)) return {};
  } else {
    url = QUrl(base.trimmed(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme() != QStringLiteral("https") || url.host().isEmpty() ||
        !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) return {};
    url = url.adjusted(QUrl::StripTrailingSlash);
  }
  if (url.scheme() == QStringLiteral("https") && url.port() == 443) url.setPort(-1);
  if (url.scheme() == QStringLiteral("http") && url.port() == 80) url.setPort(-1);
  return (custom ? QStringLiteral("custom:") : QString()) + url.toString(QUrl::FullyEncoded);
}

bool HasSavedProviderKey(const QString& account) {
  const auto canonical = CanonicalAccount(account);
  return !canonical.isEmpty() && KeyExists(canonical);
}

QByteArray SavedProviderKey(const QString& account) {
  const auto canonical = CanonicalAccount(account);
  return canonical.isEmpty() ? QByteArray{} : ReadKey(canonical);
}

bool StoreProviderKey(const QString& account, const QByteArray& value) {
  const auto canonical = CanonicalAccount(account);
  return !canonical.isEmpty() && !value.isEmpty() && WriteKey(canonical, value);
}

bool ClearProviderKey(const QString& account) {
  const auto canonical = CanonicalAccount(account);
  return !canonical.isEmpty() && DeleteKey(canonical);
}

}  // namespace lapian::report
