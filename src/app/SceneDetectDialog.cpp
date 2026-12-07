#include "app/SceneDetectDialog.h"

#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>
#include <climits>

#include "app/ui/Theme.h"
#include "app/ui/Tokens.h"
#include "media/SnapshotNaming.h"

namespace lapian::app {
namespace {

constexpr int kShotIndexRole = Qt::UserRole + 1;

QPushButton* MakeActionButton(const QString& text, const char* name, QWidget* parent) {
  auto* btn = new QPushButton(text, parent);
  btn->setObjectName(QString::fromLatin1(name));
  btn->setAutoDefault(false);
  btn->setCursor(Qt::PointingHandCursor);
  btn->setFont(lapian::ui::UiFont(12.0));
  return btn;
}

}  // namespace

SceneDetectDialog::SceneDetectDialog(SceneDetectInput input,
                                     SceneDialogCallbacks callbacks,
                                     QWidget* parent)
    : QDialog(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
      input_(std::move(input)),
      callbacks_(std::move(callbacks)) {
  setObjectName(QStringLiteral("sceneDetectDialog"));
  setWindowTitle(QStringLiteral("自动场景分割"));
  setWindowModality(Qt::NonModal);
  setMinimumSize(520, 420);
  resize(620, 520);
  setFont(lapian::ui::UiFont(12.0));
  BuildUi();
  UpdateControls();
  StartScan();
}

SceneDetectDialog::~SceneDetectDialog() { StopWorker(true); }

void SceneDetectDialog::closeEvent(QCloseEvent* event) {
  if (scanning()) StopWorker(true);
  QDialog::closeEvent(event);
}

void SceneDetectDialog::ResetInput(SceneDetectInput input) {
  StopWorker(true);
  input_ = std::move(input);
  has_metrics_ = false;
  scanned_frames_ = 0;
  suppressed_flashes_ = 0;
  metrics_.clear();
  cuts_.clear();
  shots_.clear();
  if (shot_list_) shot_list_->clear();
  if (callbacks_.preview_cuts) callbacks_.preview_cuts({});
  UpdateControls();
  StartScan();
}

void SceneDetectDialog::SetSensitivityForTest(SceneSensitivity s) {
  if (!sensitivity_combo_) return;
  const int idx = sensitivity_combo_->findData(static_cast<int>(s));
  if (idx >= 0) sensitivity_combo_->setCurrentIndex(idx);
}

void SceneDetectDialog::BuildUi() {
  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(16, 14, 16, 14);
  root->setSpacing(10);

  auto* header = new QHBoxLayout();
  header->setSpacing(8);
  auto* title = new QLabel(QStringLiteral("场景编辑检测"), this);
  title->setFont(lapian::ui::UiFont(14.0, QFont::DemiBold));
  header->addWidget(title);

  header->addStretch(1);

  auto* sens_label = new QLabel(QStringLiteral("灵敏度"), this);
  header->addWidget(sens_label);

  sensitivity_combo_ = new QComboBox(this);
  sensitivity_combo_->setObjectName(QStringLiteral("sceneSensitivityCombo"));
  sensitivity_combo_->addItem(QStringLiteral("低（减少转场误报）"),
                              static_cast<int>(SceneSensitivity::Low));
  sensitivity_combo_->addItem(QStringLiteral("中（硬切 + MG 转场）"),
                              static_cast<int>(SceneSensitivity::Medium));
  sensitivity_combo_->addItem(QStringLiteral("高（捕捉更多 MG 转场）"),
                              static_cast<int>(SceneSensitivity::High));
  sensitivity_combo_->setCurrentIndex(1);
  sensitivity_combo_->setMinimumWidth(148);
  header->addWidget(sensitivity_combo_);

  rescan_button_ = MakeActionButton(QStringLiteral("重新检测"), "sceneRescanButton", this);
  header->addWidget(rescan_button_);
  root->addLayout(header);

  summary_label_ = new QLabel(QStringLiteral("准备扫描视频…"), this);
  summary_label_->setObjectName(QStringLiteral("sceneSummaryLabel"));
  summary_label_->setWordWrap(true);
  summary_label_->setMinimumHeight(summary_label_->fontMetrics().height() + 4);
  root->addWidget(summary_label_);

  progress_bar_ = new QProgressBar(this);
  progress_bar_->setObjectName(QStringLiteral("sceneProgressBar"));
  progress_bar_->setRange(0, 100);
  progress_bar_->setValue(0);
  progress_bar_->setTextVisible(false);
  progress_bar_->setFixedHeight(4);
  progress_bar_->setProperty("idle", true);
  root->addWidget(progress_bar_);

  shot_list_ = new QTreeWidget(this);
  shot_list_->setObjectName(QStringLiteral("sceneShotList"));
  shot_list_->setRootIsDecorated(false);
  shot_list_->setAlternatingRowColors(true);
  shot_list_->setUniformRowHeights(true);
  shot_list_->setSelectionMode(QAbstractItemView::SingleSelection);
  shot_list_->setSelectionBehavior(QAbstractItemView::SelectRows);
  shot_list_->setColumnCount(5);
  shot_list_->setHeaderLabels({QStringLiteral("镜头"),
                               QStringLiteral("入点"),
                               QStringLiteral("出点"),
                               QStringLiteral("帧数 / 时长"),
                               QStringLiteral("切变强度")});
  shot_list_->header()->setStretchLastSection(true);
  shot_list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  shot_list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  shot_list_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  shot_list_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  shot_list_->setFont(lapian::ui::MonoFont(11.5));
  root->addWidget(shot_list_, 1);

  auto* opts_row = new QHBoxLayout();
  opts_row->setSpacing(8);
  timeline_preview_check_ = new QCheckBox(QStringLiteral("在时间轴上标出切点"), this);
  timeline_preview_check_->setObjectName(QStringLiteral("sceneTimelinePreviewCheck"));
  timeline_preview_check_->setChecked(true);
  opts_row->addWidget(timeline_preview_check_);
  opts_row->addStretch(1);
  root->addLayout(opts_row);

  auto* footer = new QHBoxLayout();
  footer->setSpacing(8);
  set_ab_button_ = MakeActionButton(QStringLiteral("设为 A/B 工作区"), "sceneSetAbButton", this);
  export_shot_button_ = MakeActionButton(QStringLiteral("导出当前镜头…"), "sceneExportShotButton", this);
  cancel_scan_button_ = MakeActionButton(QStringLiteral("取消扫描"), "sceneCancelScanButton", this);
  apply_marks_button_ = MakeActionButton(QStringLiteral("全部添加为标记"), "sceneApplyMarksButton", this);
  close_button_ = MakeActionButton(QStringLiteral("关闭"), "sceneCloseButton", this);

  footer->addWidget(set_ab_button_);
  footer->addWidget(export_shot_button_);
  footer->addStretch(1);
  footer->addWidget(cancel_scan_button_);
  footer->addWidget(apply_marks_button_);
  footer->addWidget(close_button_);
  root->addLayout(footer);

  connect(sensitivity_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
    if (has_metrics_) RecomputeFromMetrics();
  });
  connect(rescan_button_, &QPushButton::clicked, this, [this]() { StartScan(); });
  connect(cancel_scan_button_, &QPushButton::clicked, this, [this]() {
    if (cancel_flag_) cancel_flag_->store(true, std::memory_order_relaxed);
    summary_label_->setText(QStringLiteral("正在取消扫描…"));
  });
  connect(timeline_preview_check_, &QCheckBox::toggled, this, [this](bool on) {
    if (!callbacks_.preview_cuts) return;
    if (!on) {
      callbacks_.preview_cuts({});
      return;
    }
    std::vector<std::int64_t> frames;
    frames.reserve(static_cast<std::size_t>(cuts_.size()));
    for (const auto& c : cuts_) frames.push_back(c.frame);
    callbacks_.preview_cuts(frames);
  });
  connect(shot_list_, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
            UpdateControls();
            if (!current || !callbacks_.jump_to_frame) return;
            const int idx = current->data(0, kShotIndexRole).toInt();
            if (idx >= 0 && idx < shots_.size()) {
              callbacks_.jump_to_frame(shots_[idx].start);
            }
          });
  connect(shot_list_, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem* item, int) {
            if (!item || !callbacks_.set_work_range) return;
            const int idx = item->data(0, kShotIndexRole).toInt();
            if (idx >= 0 && idx < shots_.size()) {
              callbacks_.set_work_range(shots_[idx].start, shots_[idx].end);
            }
          });
  connect(set_ab_button_, &QPushButton::clicked, this, [this]() {
    if (const SceneShot* shot = SelectedShot(); shot && callbacks_.set_work_range) {
      callbacks_.set_work_range(shot->start, shot->end);
    }
  });
  connect(export_shot_button_, &QPushButton::clicked, this, [this]() {
    if (const SceneShot* shot = SelectedShot(); shot && callbacks_.export_shot) {
      callbacks_.export_shot(shot->start, shot->end);
    }
  });
  connect(apply_marks_button_, &QPushButton::clicked, this, [this]() {
    if (!callbacks_.apply_marks || cuts_.isEmpty()) return;
    const int added = callbacks_.apply_marks(cuts_, true);
    summary_label_->setText(
        QStringLiteral("已写入 %1 个切点标记（共 %2 个镜头，原手动标记已保留）")
            .arg(added)
            .arg(shots_.size()));
  });
  connect(close_button_, &QPushButton::clicked, this, &QDialog::close);
}

void SceneDetectDialog::StartScan() {
  StopWorker(true);
  has_metrics_ = false;
  metrics_.clear();
  cuts_.clear();
  shots_.clear();
  shot_list_->clear();

  SceneDetectOptions opts;
  opts.sensitivity = static_cast<SceneSensitivity>(sensitivity_combo_->currentData().toInt());

  const std::int64_t total = static_cast<std::int64_t>(input_.index.size());
  progress_bar_->setRange(0, total > 0 ? static_cast<int>(std::min<std::int64_t>(total, INT_MAX)) : 0);
  progress_bar_->setValue(0);
  progress_bar_->setProperty("idle", false);
  progress_bar_->style()->unpolish(progress_bar_);
  progress_bar_->style()->polish(progress_bar_);
  summary_label_->setText(
      QStringLiteral("正在扫描《%1》全片镜头切点（共 %2 帧）…")
          .arg(input_.title)
          .arg(static_cast<qlonglong>(total)));

  auto cancel = std::make_shared<std::atomic<bool>>(false);
  cancel_flag_ = cancel;
  const quint64 token = ++scan_token_;
  const SceneDetectInput input_copy = input_;

  auto* worker = QThread::create([this, input_copy, opts, cancel, token]() {
    const SceneDetectResult res = DetectScenesFromVideo(
        input_copy.video_path, input_copy.info, input_copy.index, opts, *cancel,
        [this, token](std::int64_t done, std::int64_t total_frames) {
          QMetaObject::invokeMethod(
              this,
              [this, token, done, total_frames]() {
                if (token != scan_token_ || !scanning()) return;
                if (total_frames > 0) {
                  progress_bar_->setRange(
                      0, static_cast<int>(std::min<std::int64_t>(total_frames, INT_MAX)));
                  progress_bar_->setValue(
                      static_cast<int>(std::min<std::int64_t>(done, total_frames)));
                  const int pct = static_cast<int>(done * 100 / total_frames);
                  summary_label_->setText(
                      QStringLiteral("正在分析画面切点与 MG 转场：%1 / %2 帧（%3%）")
                          .arg(static_cast<qlonglong>(done))
                          .arg(static_cast<qlonglong>(total_frames))
                          .arg(pct));
                }
              },
              Qt::QueuedConnection);
        });
    QMetaObject::invokeMethod(
        this,
        [this, token, res]() {
          if (token != scan_token_) return;
          StopWorker(false);
          progress_bar_->setRange(0, 100);
          progress_bar_->setValue(0);
          progress_bar_->setProperty("idle", true);
          progress_bar_->style()->unpolish(progress_bar_);
          progress_bar_->style()->polish(progress_bar_);
          if (res.ok) {
            has_metrics_ = true;
            scanned_frames_ = res.scanned_frames;
            metrics_ = res.metrics;
            RecomputeFromMetrics();
          } else {
            summary_label_->setText(res.error.isEmpty() ? QStringLiteral("场景分割失败。")
                                                        : res.error);
          }
          UpdateControls();
        },
        Qt::QueuedConnection);
  });
  worker_ = worker;
  connect(worker, &QThread::finished, worker, &QObject::deleteLater);
  UpdateControls();
  worker->start();
}

void SceneDetectDialog::StopWorker(bool wait_for_finish) {
  if (cancel_flag_) cancel_flag_->store(true, std::memory_order_relaxed);
  if (worker_) {
    QThread* w = worker_;
    worker_ = nullptr;
    if (wait_for_finish) {
      ++scan_token_;
      w->wait();
    }
  }
  cancel_flag_.reset();
}

void SceneDetectDialog::RecomputeFromMetrics() {
  SceneDetectOptions opts;
  opts.sensitivity = static_cast<SceneSensitivity>(sensitivity_combo_->currentData().toInt());
  cuts_ = ExtractSceneCuts(metrics_, opts, &suppressed_flashes_);
  shots_ = BuildSceneShots(cuts_, scanned_frames_, [this](std::int64_t f) {
    return (f >= 0 && f < static_cast<std::int64_t>(input_.index.size()))
               ? input_.index.PtsOfFrame(f)
               : 0;
  });
  PopulateShots();
  if (callbacks_.preview_cuts && timeline_preview_check_->isChecked()) {
    std::vector<std::int64_t> frames;
    frames.reserve(static_cast<std::size_t>(cuts_.size()));
    for (const auto& c : cuts_) frames.push_back(c.frame);
    callbacks_.preview_cuts(frames);
  }
  if (cuts_.isEmpty()) {
    summary_label_->setText(
        QStringLiteral("扫描完成（%1 帧）：未检出明显硬切，共 1 个连续镜头；可调高灵敏度重试。")
            .arg(static_cast<qlonglong>(scanned_frames_)));
  } else {
    QString msg = QStringLiteral("检测完成：共 %1 个切点，拆分为 %2 个镜头（已扫描 %3 帧")
                      .arg(cuts_.size())
                      .arg(shots_.size())
                      .arg(static_cast<qlonglong>(scanned_frames_));
    if (suppressed_flashes_ > 0) {
      msg += QStringLiteral("，已过滤 %1 处短闪").arg(suppressed_flashes_);
    }
    msg += QStringLiteral("）");
    summary_label_->setText(msg);
  }
  UpdateControls();
}

void SceneDetectDialog::PopulateShots() {
  shot_list_->blockSignals(true);
  shot_list_->clear();
  for (int i = 0; i < shots_.size(); ++i) {
    const SceneShot& s = shots_[i];
    auto* item = new QTreeWidgetItem(shot_list_);
    item->setData(0, kShotIndexRole, i);
    item->setText(0, QStringLiteral("#%1").arg(s.index, 2, 10, QLatin1Char('0')));
    item->setText(1, QStringLiteral("%1  (%2)")
                         .arg(FormatTimecode(s.start))
                         .arg(static_cast<qlonglong>(s.start)));
    item->setText(2, QStringLiteral("%1  (%2)")
                         .arg(FormatTimecode(s.end))
                         .arg(static_cast<qlonglong>(s.end)));
    item->setText(3, QStringLiteral("%1 帧 · %2")
                         .arg(static_cast<qlonglong>(s.frame_count()))
                         .arg(FormatDuration(s.frame_count())));
    item->setText(4, i == 0 ? QStringLiteral("开场")
                            : QStringLiteral("%1%").arg(qRound(s.cut_score * 100.0)));
  }
  if (shot_list_->topLevelItemCount() > 0) {
    shot_list_->setCurrentItem(shot_list_->topLevelItem(0));
  }
  shot_list_->blockSignals(false);
}

void SceneDetectDialog::UpdateControls() {
  const bool busy = scanning();
  const bool has_shot = SelectedShot() != nullptr;
  sensitivity_combo_->setEnabled(!busy);
  rescan_button_->setEnabled(!busy);
  cancel_scan_button_->setEnabled(busy);
  set_ab_button_->setEnabled(!busy && has_shot);
  export_shot_button_->setEnabled(!busy && has_shot);
  apply_marks_button_->setEnabled(!busy && !cuts_.isEmpty());
  timeline_preview_check_->setEnabled(!busy);
}

QString SceneDetectDialog::FormatTimecode(std::int64_t frame) const {
  const auto& rate = input_.info.video.frame_rate;
  const int num = rate.num > 0 ? rate.num : 30;
  const int den = rate.den > 0 ? rate.den : 1;
  return snapshot::FormatSnapshotTimecode(frame, num, den).replace(QLatin1Char('-'),
                                                                   QLatin1Char(':'));
}

QString SceneDetectDialog::FormatDuration(std::int64_t frame_count) const {
  const auto& rate = input_.info.video.frame_rate;
  const double fps = (rate.num > 0 && rate.den > 0)
                         ? static_cast<double>(rate.num) / static_cast<double>(rate.den)
                         : 30.0;
  const double sec = static_cast<double>(frame_count) / fps;
  return QStringLiteral("%1s").arg(QString::number(sec, 'f', 2));
}

const SceneShot* SceneDetectDialog::SelectedShot() const {
  if (!shot_list_) return nullptr;
  QTreeWidgetItem* item = shot_list_->currentItem();
  if (!item) return nullptr;
  const int idx = item->data(0, kShotIndexRole).toInt();
  if (idx < 0 || idx >= shots_.size()) return nullptr;
  return &shots_[idx];
}

}  // namespace lapian::app
