#pragma once

#include <QDialog>
#include <QVector>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include "app/SceneDetect.h"
#include "media/FrameIndex.h"
#include "media/MediaInfo.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QThread;
class QTreeWidget;
class QTreeWidgetItem;

namespace lapian::app {

struct SceneDetectInput {
  QString title;
  QString video_path;
  media::MediaInfo info;
  media::FrameIndex index;
};

struct SceneDialogCallbacks {
  // 跳转到切点/镜头起始帧
  std::function<void(std::int64_t frame)> jump_to_frame;
  // 将某镜头设为 A/B 工作区（并自动跳转至入点）
  std::function<void(std::int64_t in_frame, std::int64_t out_frame)> set_work_range;
  // 在时间轴上预览或清除场景切点（淡青色竖线）
  std::function<void(const std::vector<std::int64_t>& cut_frames)> preview_cuts;
  // 将当前切点批量写入标记（返回新写入的条数；跳过已有标记的帧）
  std::function<int(const QVector<SceneCut>& cuts, bool replace_existing_scene_marks)> apply_marks;
  // 触发导出当前已设为工作区的镜头片段
  std::function<void(std::int64_t in_frame, std::int64_t out_frame)> export_shot;
};

class SceneDetectDialog final : public QDialog {
  Q_OBJECT

 public:
  SceneDetectDialog(SceneDetectInput input, SceneDialogCallbacks callbacks,
                    QWidget* parent = nullptr);
  ~SceneDetectDialog() override;

  // 若已有扫描结果（同影片重开），不重复扫全片；换片时调用 ResetInput。
  void ResetInput(SceneDetectInput input);
  bool scanning() const { return worker_ != nullptr; }
  const QVector<SceneCut>& cuts() const { return cuts_; }
  const QVector<SceneShot>& shots() const { return shots_; }

  // 供自动化测试调用
  void StartScanForTest() { StartScan(); }
  void SetSensitivityForTest(SceneSensitivity s);

 protected:
  void closeEvent(QCloseEvent* event) override;

 private:
  void BuildUi();
  void StartScan();
  void StopWorker(bool wait_for_finish);
  void RecomputeFromMetrics();
  void PopulateShots();
  void UpdateControls();
  QString FormatTimecode(std::int64_t frame) const;
  QString FormatDuration(std::int64_t frame_count) const;
  const SceneShot* SelectedShot() const;

  SceneDetectInput input_;
  SceneDialogCallbacks callbacks_;

  QComboBox* sensitivity_combo_ = nullptr;
  QLabel* summary_label_ = nullptr;
  QProgressBar* progress_bar_ = nullptr;
  QTreeWidget* shot_list_ = nullptr;
  QCheckBox* timeline_preview_check_ = nullptr;
  QPushButton* rescan_button_ = nullptr;
  QPushButton* cancel_scan_button_ = nullptr;
  QPushButton* set_ab_button_ = nullptr;
  QPushButton* export_shot_button_ = nullptr;
  QPushButton* apply_marks_button_ = nullptr;
  QPushButton* close_button_ = nullptr;

  QThread* worker_ = nullptr;
  std::shared_ptr<std::atomic<bool>> cancel_flag_;
  quint64 scan_token_ = 0;

  bool has_metrics_ = false;
  std::int64_t scanned_frames_ = 0;
  int suppressed_flashes_ = 0;
  QVector<SceneFrameMetric> metrics_;
  QVector<SceneCut> cuts_;
  QVector<SceneShot> shots_;
};

}  // namespace lapian::app
