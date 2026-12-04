#pragma once

#include <QHash>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QSet>

namespace lapian::report {

enum class ImageSupport { Supported, Unreported, Unsupported };
enum class ModelService { OpenAI, Gemini, Bailian, Kimi, Custom, DeepSeek };
struct ServicePreset { ModelService service; QString label; QString base; };
const QList<ServicePreset>& ReportServices();
QString ModelServiceHttpError(int status, const QByteArray& body, const QByteArray& retryAfter);

// Credentials are bound to the validated endpoint. Discovery sends no report data.
class ReportModels final : public QObject {
  Q_OBJECT
 public:
  explicit ReportModels(QObject* parent = nullptr);
  ~ReportModels() override { Cancel(); }
  void Fetch(ModelService service, const QUrl& chat, const QByteArray& key);
  void Cancel();
  QString DisplayName(const QString& id) const { return display_names_.value(id, id); }
  ImageSupport Images(const QString& id) const { return images_.value(id, ImageSupport::Unreported); }
 signals:
  void loaded(const QStringList& models);
  void failed(const QString& error, int status = 0);
 private:
  void FetchPage();
  void FinishPage(QNetworkReply* reply);
  QNetworkAccessManager network_;
  QPointer<QNetworkReply> reply_;
  ModelService service_ = ModelService::Custom;
  QUrl url_;
  QByteArray key_;
  QStringList models_;
  QHash<QString, QString> display_names_;
  QHash<QString, ImageSupport> images_;
  QSet<QString> page_tokens_;
  int page_ = 1;
};

}  // namespace lapian::report
