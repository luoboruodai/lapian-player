#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QProcess>
#include <QThread>
#include <QTemporaryDir>

#include "app/report/Report.h"
#include "app/report/ReportFrameBatches.h"

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace lapian::report {

QString ReportWritingInstructions();
// All transports share these editorial stages; only media serialization differs.
QString ReportObservationInstructions();
QString ReportCompactionInstructions();
enum class ReportEvidenceMode { SampledFrames, VideoProxy, FullFrameReview };
QString ReportEditorialContext(const ReportData& data, ReportEvidenceMode mode,
                               const QString& observations = {});

struct FrameReview;
struct ReportAiRequest {
  QByteArray body;
  int image_count = 0;
  int note_count = 0;
};

// The request contains encoded images and report text, never local image paths.
bool BuildReportAiRequest(const ReportData& data, const QString& model,
                          ReportAiRequest* request, QString* error, const QUrl& endpoint = {},
                          const QByteArray& proxy = {});
bool ResolveReportAiEndpoint(const QString& text, QUrl* endpoint, QString* error);

// RFC 1952 gzip encoder for HTTP request body compression (returns empty if compression would not save bytes).
QByteArray GzipCompressHttpBody(const QByteArray& raw);

class ReportAi : public QObject {
  Q_OBJECT

 public:
  explicit ReportAi(QObject* parent = nullptr);
  ~ReportAi() override;

  bool Start(const ReportData& data, const QString& endpoint, const QString& model,
             const QString& api_key, QString* error, bool sendVideo = false, bool allFrames = false,
             FrameBatchDensity density = FrameBatchDensity::Standard);
  void Cancel();
  QString completedCoverage() const { return coverage_; }
  bool busy() const { return review_ || encoder_ || !reply_.isNull(); }

 signals:
  void submitted();
  void progress(const QString& description);
  void completed(const QString& analysis);
  void failed(const QString& error);

 private:
  void Finish();
  void NextBatch();
  void EndReview(const QString& error);
  void Post(const QUrl& url, const QByteArray& key, const QByteArray& body, bool allowGzip = true);
  std::shared_ptr<FrameReview> review_;
  QThread workerThread_;
  QObject* worker_ = nullptr;
  bool Send(const ReportData& data, QUrl url, const QString& model, const QByteArray& key,
            const QByteArray& proxy, QString* error);
  QPointer<QProcess> encoder_;
  bool geminiVideo_ = false;

  QNetworkAccessManager* manager_ = nullptr;
  QPointer<QNetworkReply> reply_;
  QTimer* timeout_ = nullptr;
  QByteArray response_;
  QString failure_;
  QString coverage_;
  bool canceled_ = false;
  QUrl last_post_url_;
  QByteArray last_post_key_;
  QByteArray last_post_raw_;
  bool last_post_gzipped_ = false;
  QSet<QString> gzip_rejected_origins_;
};

}  // namespace lapian::report
