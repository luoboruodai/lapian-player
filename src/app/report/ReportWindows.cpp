#include "app/report/ReportWindows.h"
#include "app/report/ReportDialog.h"
#include "app/SnapshotService.h"
#include <QDialog>
#include <QFileInfo>
#include <QDateTime>
#include <QMessageBox>
#include <QPointer>
#include <QProgressDialog>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

namespace lapian::report {
namespace {
void Present(QWidget* window) {
  if (window->isMinimized()) window->showNormal();
  else window->show();
  window->raise();
  window->activateWindow();
}
}  // namespace

class ReportWindows::Session final : public QObject {
 public:
  Session(ReportWindows& owner, QString key, std::function<void()> refresh)
      : QObject(&owner), owner_(owner), key_(std::move(key)), refresh_(std::move(refresh)) {}
  ~Session() override {
    cancelled_.store(true);
    if (worker_) worker_->wait();
    if (window_) {
      disconnect(window_, nullptr, this, nullptr);
      delete window_.data();
    }
    delete progress_.data();
  }

  void Activate() {
    if (window_) Present(window_);
    else if (progress_) Present(progress_);
  }
  bool Close() {
    if (window_) {
      if (window_->close()) return true;
      // A dirty report asks asynchronously. Continue the pending player close
      // only when that question actually closes the report.
      auto* prompt = window_->findChild<QMessageBox*>();
      if (prompt && !prompt->property("playerClosing").toBool()) {
        prompt->setProperty("playerClosing", true);
        QPointer<QDialog> report = window_;
        auto* player = owner_.player_;
        connect(prompt, &QDialog::finished, player, [player, report] {
          QTimer::singleShot(0, player, [player, report] {
            if (!report || !report->isVisible()) player->close();
          });
        });
      }
      return false;
    }
    Retire();
    return true;
  }

  void Prepare(ReportSource source, snapshot::SnapshotCollection shots, SnapshotService* writer) {
    if (worker_) { Activate(); return; }
    auto images = std::make_shared<QTemporaryDir>();
    if (!images->isValid()) {
      auto* message = new QMessageBox(QMessageBox::Warning, QStringLiteral("拉片报告"),
           QStringLiteral("无法创建取帧所需的临时目录。"), QMessageBox::Ok, window_ ? window_.data() : owner_.player_);
      message->setAttribute(Qt::WA_DeleteOnClose);
      message->setWindowModality(Qt::NonModal);
      message->show();
      if (!window_) Retire();
      return;
    }
    cancelled_.store(false);
    auto* progress = new QProgressDialog(QStringLiteral("正在分析《%1》的画面…").arg(source.title),
                                        QStringLiteral("取消"), 0, 0, owner_.player_);
    progress_ = progress;
    progress->setWindowTitle(QStringLiteral("报告素材"));
    progress->setWindowModality(Qt::NonModal);
    progress->setMinimumDuration(450);
    connect(progress, &QProgressDialog::canceled, this, [this] { cancelled_.store(true); });
    QTimer::singleShot(450, progress, [this,progress] {
      if (worker_ && !retired_ && !cancelled_.load()) progress->show();
    });
    auto result = std::make_shared<ReportData>();
    const QFileInfo file(source.path);
    const auto stamp = file.lastModified().toMSecsSinceEpoch();
    const auto length = file.size();
    const auto cached = source.path == scannedPath_ && stamp == scannedStamp_ && length == scannedLength_
        ? film_ : nullptr;
    scannedPath_ = source.path;
    scannedStamp_ = stamp;
    scannedLength_ = length;
    if (!cached) film_.reset();
    auto count = std::make_shared<std::atomic<qint64>>(0);
    auto total = std::make_shared<std::atomic<qint64>>(0);
    auto* timer = new QTimer(progress);
    connect(timer, &QTimer::timeout, progress, [progress, count, total] {
      if (!total->load()) return;
      progress->setRange(0, 1000);
      progress->setAutoClose(false);
      progress->setAutoReset(false);
      progress->setValue(int(999. * count->load() / total->load()));
      progress->setLabelText(QStringLiteral("逐帧分析　%1 / %2 帧").arg(count->load()).arg(total->load()));
    });
    timer->start(350);
    worker_.reset(QThread::create([this, source = std::move(source), shots = std::move(shots),
                                    writer, images, result, cached, count, total]() mutable {
      if (writer) writer->Drain();
      if (cancelled_.load()) return;
      source.screenshots = shots.Files();
      *result = CollectFrames(std::move(source), images->path(), cancelled_, cached,
          [count, total](qint64 n, qint64 max){ count->store(n); total->store(max); });
    }));
    connect(worker_.get(), &QThread::finished, this, [this, images, result] {
      worker_->wait();
      worker_.reset();
      if (progress_) {
        progress_->hide();
        progress_->deleteLater();
        progress_.clear();
      }
      if (retired_) { deleteLater(); return; }
      if (cancelled_.load()) { if (!window_) Retire(); return; }
      film_ = result->film;
      result->imageDirectory = images;
      if (window_) {
        UpdateReportMaterials(window_, std::move(*result));
      } else {
        window_ = CreateReportWindow(std::move(*result), refresh_);
        connect(window_, &QObject::destroyed, this, [this] { window_.clear(); Retire(); });
        Present(window_);
      }
    });
    worker_->start();
  }

 private:
  void Retire() {
    if (retired_) return;
    retired_ = true;
    cancelled_.store(true);
    owner_.sessions_.remove(key_);
    if (progress_) progress_->hide();
    if (!worker_) deleteLater();
  }

  ReportWindows& owner_;
  QString key_;
  std::function<void()> refresh_;
  QPointer<QDialog> window_;
  QPointer<QProgressDialog> progress_;
  std::unique_ptr<QThread> worker_;
  std::shared_ptr<const FilmAnalysis> film_;
  QString scannedPath_;
  qint64 scannedStamp_ = 0, scannedLength_ = -1;
  std::atomic<bool> cancelled_{false};
  bool retired_ = false;
};

ReportWindows::ReportWindows(QWidget* player) : QObject(player), player_(player) {}
ReportWindows::~ReportWindows() {
  // Join collectors while the player's snapshot writer is still alive.
  while (!children().isEmpty()) delete children().last();
}
bool ReportWindows::Activate(const QString& key) {
  if (auto* doc = sessions_.value(key)) { doc->Activate(); return true; }
  return false;
}
void ReportWindows::Prepare(const QString& key, ReportSource source, snapshot::SnapshotCollection shots,
                            SnapshotService* writer, std::function<void()> refresh) {
  auto*& doc = sessions_[key];
  if (!doc) doc = new Session(*this, key, std::move(refresh));
  doc->Prepare(std::move(source), std::move(shots), writer);
}
bool ReportWindows::CloseAll() {
  const auto docs = sessions_.values();
  for (auto* doc : docs) if (!doc->Close()) return false;
  return true;
}
}  // namespace lapian::report
