#include "app/report/ReportModels.h"
#include "app/report/ReportCredentials.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QUrlQuery>

namespace lapian::report {
const QList<ServicePreset>& ReportServices() {
  static const QList<ServicePreset> presets{
    {ModelService::OpenAI, QStringLiteral("OpenAI"), OfficialReportEndpoint()},
    {ModelService::DeepSeek, QStringLiteral("DeepSeek"), QStringLiteral("https://api.deepseek.com")},
    {ModelService::Bailian, QStringLiteral("阿里云百炼"), QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1")},
    {ModelService::Kimi, QStringLiteral("Kimi"), QStringLiteral("https://api.moonshot.cn/v1")},
    {ModelService::Gemini, QStringLiteral("Google Gemini"), QStringLiteral("https://generativelanguage.googleapis.com/v1beta/openai")},
    {ModelService::Custom, QStringLiteral("自定义兼容接口"), {}}
  };
  return presets;
}

QString ModelServiceHttpError(int status, const QByteArray& body, const QByteArray& retryAfter) {
  const auto object = QJsonDocument::fromJson(body).object();
  const auto error = object.value("error").toObject();
  const auto reason = (error.value("code").toString() + " " + error.value("type").toString() +
                       " " + object.value("code").toString()).toLower();
  if (status == 429 || status == 402) {
    if (status == 402 || reason.contains("insufficient_quota") || reason.contains("exceeded_current_quota_error") || reason.contains("billing") ||
        reason.contains("insufficient_balance") || reason.contains("balance_not_enough")) {
      return QStringLiteral("此账户的 API 额度不足。请检查服务商的余额或项目预算（HTTP %1）。").arg(status);
    }
    bool ok = false;
    const int seconds = retryAfter.toInt(&ok);
    if (ok && seconds > 0)
      return QStringLiteral("服务触发限流，%1 秒后可重试（HTTP 429）。").arg(seconds);
    if (reason.contains("rate") || reason.contains("throttl") || reason.contains("slow_down"))
      return QStringLiteral("请求或用量触发了服务商的速率限制，请稍后重试（HTTP 429）。");
    return QStringLiteral("服务商暂时拒绝请求（HTTP 429）。请查看账户额度与当前速率限制。");
  }
  if (status == 401) return QStringLiteral("密钥验证失败，请检查服务商与 API Key（HTTP 401）。");
  if (status == 403) return QStringLiteral("此密钥没有该接口的权限，请检查项目或服务地区（HTTP 403）。");
  if (status >= 300 && status < 400) return QStringLiteral("接口要求跳转，请填写最终服务地址。");
  if (status == 400 || status == 404 || status == 422)
    return QStringLiteral("请检查接口、模型权限及图像输入支持（HTTP %1）。").arg(status);
  return status > 0 ? QStringLiteral("服务暂不可用（HTTP %1），请稍后重试。").arg(status)
                    : QStringLiteral("无法连接服务，请检查网络、地址和证书。");
}

namespace {
ImageSupport ImageCapability(ModelService service, const QString& id, const QJsonObject& item) {
  const auto arch = item.value("architecture").toObject();
  const auto inputs = item.value("input_modalities").isArray() ? item.value("input_modalities") : arch.value("input_modalities");
  const auto outputs = item.value("output_modalities").isArray() ? item.value("output_modalities") : arch.value("output_modalities");
  if (outputs.isArray() && !outputs.toArray().contains("text")) return ImageSupport::Unsupported;
  if (inputs.isArray()) return inputs.toArray().contains("image") ? ImageSupport::Supported : ImageSupport::Unsupported;
  if (item.value("supports_image_in").isBool())
    return item.value("supports_image_in").toBool() ? ImageSupport::Supported : ImageSupport::Unsupported;
  if (service == ModelService::Bailian && item.value("capabilities").isArray())
    return item.value("capabilities").toArray().contains("VU") ? ImageSupport::Supported : ImageSupport::Unsupported;
  if (service == ModelService::Gemini && item.value("supportedGenerationMethods").isArray() &&
      !item.value("supportedGenerationMethods").toArray().contains("generateContent")) return ImageSupport::Unsupported;
  static const QRegularExpression separateTask(QStringLiteral("embedding|transcribe|realtime|tts|image-gen|native-audio"));
  if (separateTask.match(id.toLower()).hasMatch()) return ImageSupport::Unsupported;
  return ImageSupport::Unreported;
}
}  // namespace

ReportModels::ReportModels(QObject* parent) : QObject(parent) {}

void ReportModels::Cancel() {
  if (reply_) {
    auto* reply = reply_.data();
    reply_.clear();
    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
  }
  key_.clear();
}

void ReportModels::Fetch(ModelService service, const QUrl& chat, const QByteArray& key) {
  Cancel();
  if (key.isEmpty() && IsOfficialReportEndpoint(chat)) {
    emit failed(QStringLiteral("请填写 OpenAI API Key。"));
    return;
  }
  service_ = service;
  key_ = key;
  models_.clear();
  display_names_.clear();
  images_.clear();
  page_tokens_.clear();
  page_ = 1;
  url_ = chat;
  // Use the same origin as the validated chat endpoint for every page.
  if (service == ModelService::Gemini) {
    url_.setPath(QStringLiteral("/v1beta/models"));
    url_.setQuery(QStringLiteral("pageSize=100"));
  } else if (service == ModelService::Bailian) {
    url_.setPath(QStringLiteral("/api/v1/models"));
    url_.setQuery(QStringLiteral("page_no=1&page_size=50"));
  } else {
    QString path = chat.path();
    path.chop(QStringLiteral("/chat/completions").size());
    url_.setPath(path + QStringLiteral("/models"));
  }
  FetchPage();
}

void ReportModels::FetchPage() {
  QNetworkRequest request(url_);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
  request.setRawHeader("Accept", "application/json");
  if (!key_.isEmpty()) {
    if (service_ == ModelService::Gemini) request.setRawHeader("x-goog-api-key", key_);
    else request.setRawHeader("Authorization", "Bearer " + key_);
  }
  request.setTransferTimeout(20000);
  auto* reply = network_.get(request);
  reply_ = reply;
  constexpr qint64 max_bytes = 4 * 1024 * 1024;
  reply->setReadBufferSize(max_bytes + 1);
  connect(reply, &QIODevice::readyRead, this, [reply] {
    if (reply->bytesAvailable() > max_bytes) reply->abort();
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply] { FinishPage(reply); });
}

void ReportModels::FinishPage(QNetworkReply* reply) {
  reply_.clear();
  reply->deleteLater();
  const auto bytes = reply->isOpen() ? reply->readAll() : QByteArray{};
  const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  if (status != 200 || reply->error() != QNetworkReply::NoError) {
    key_.clear();
    emit failed(reply->error() == QNetworkReply::TimeoutError ? QStringLiteral("连接超时，请重试。") :
                ModelServiceHttpError(status == 200 ? 0 : status, bytes, reply->rawHeader("Retry-After")), status);
    return;
  }
  const auto root = QJsonDocument::fromJson(bytes).object();
  const auto output = root.value("output").toObject();
  const QJsonValue items = service_ == ModelService::Bailian ? output.value("models") :
                           service_ == ModelService::Gemini ? root.value("models") : root.value("data");
  if (!items.isArray()) {
    key_.clear();
    emit failed(QStringLiteral("接口没有返回模型清单，请确认服务地址支持模型查询。"));
    return;
  }
  for (const auto& value : items.toArray()) {
    const auto item = value.toObject();
    QString id = item.value("id").toString().trimmed();
    if (service_ == ModelService::Bailian) id = item.value("model").toString();
    if (service_ == ModelService::Gemini) id = item.value("name").toString().section('/', -1);
    id = id.trimmed();
    if (id.isEmpty()) continue;
    images_.insert(id, ImageCapability(service_, id, item));
    models_.append(id);
    QString label = item.value("displayName").toString().simplified();
    if (label.isEmpty() && (service_ == ModelService::Custom || service_ == ModelService::DeepSeek))
      label = item.value("name").toString().simplified();
    if (!label.isEmpty()) display_names_.insert(id, label);
  }
  QUrlQuery query(url_);
  const QString next = root.value("nextPageToken").toString();
  if (service_ == ModelService::Gemini && !next.isEmpty() && !page_tokens_.contains(next)) {
    page_tokens_.insert(next);
    query.removeAllQueryItems("pageToken");
    query.addQueryItem("pageToken", next);
  } else if (service_ == ModelService::Bailian && !items.toArray().isEmpty() &&
             page_ * output.value("page_size").toInt(50) < output.value("total").toInt()) {
    query.removeAllQueryItems("page_no");
    query.addQueryItem("page_no", QString::number(++page_));
  } else if (root.value("has_more").toBool()) {
    const QString cursor = root.value("last_id").toString((items.toArray().isEmpty() ? QString{} : items.toArray().last().toObject().value("id").toString()));
    if (cursor.isEmpty() || page_tokens_.contains(cursor)) {
      key_.clear();
      emit failed(QStringLiteral("模型目录分页中断，请刷新。"));
      return;
    }
    page_tokens_.insert(cursor);
    query.removeAllQueryItems("after");
    query.addQueryItem("after", cursor);
  } else {
    key_.clear();
    models_.removeDuplicates();
    models_.sort(Qt::CaseInsensitive);
    if (models_.isEmpty()) emit failed(QStringLiteral("服务已响应，清单中没有模型。"));
    else emit loaded(models_);
    return;
  }
  url_.setQuery(query);
  FetchPage();
}
}  // namespace lapian::report
