#pragma once

#include <QImage>
#include <QVector>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

#include "media/FrameIndex.h"
#include "media/MediaInfo.h"

namespace lapian::app {

enum class SceneSensitivity {
  Low = 0,     // 仅强硬切（更少误报）
  Medium = 1,  // 默认平衡（接近 PR / 达芬奇默认）
  High = 2,    // 灵敏（捕获更多快速切镜与构图突变）
};

struct SceneCut {
  std::int64_t frame = 0;   // 切镜后新镜头的第一帧（0 基）
  std::int64_t pts_us = 0;  // 对应媒体 PTS（微秒）
  double score = 0.0;       // 综合突变分数 [0, 1+]
};

struct SceneShot {
  int index = 0;            // 1 基镜头序号
  std::int64_t start = 0;   // 起始帧（含）
  std::int64_t end = 0;     // 结束帧（含）
  std::int64_t start_pts_us = 0;
  std::int64_t end_pts_us = 0;
  double cut_score = 0.0;   // 切入该镜头的突变分数（首镜头为 0）
  std::int64_t frame_count() const { return end >= start ? (end - start + 1) : 0; }
};

struct SceneFrameMetric {
  std::int64_t frame = 0;
  std::int64_t pts_us = 0;
  double rgb_diff = 0.0;      // 像素平均绝对差 [0, 1]
  double hist_diff = 0.0;     // 48-bin RGB 直方图 L1 距离 [0, 1]
  double return_diff = 0.0;   // 与前两帧的像素差（用于抑制闪白/闪黑）
  std::array<float, 48> block_rgb{};   // 4x4 空间色彩分布（保留构图）
  std::array<float, 48> rgb_hist{};    // 全局 RGB 颜色分布
  std::array<float, 16> edge_dist{};   // 4x4 归一化边缘结构（暗场也有效）
};

struct SceneDetectOptions {
  SceneSensitivity sensitivity = SceneSensitivity::Medium;
  int min_shot_frames = 4;  // 相邻切点最小帧间距，避免闪烁连切
};

struct SceneDetectResult {
  bool ok = false;
  bool cancelled = false;
  std::int64_t total_frames = 0;
  std::int64_t scanned_frames = 0;
  int suppressed_flashes = 0;
  QVector<SceneFrameMetric> metrics;
  QVector<SceneCut> cuts;
  QVector<SceneShot> shots;
  QString error;
};

using SceneProgressFn = std::function<void(std::int64_t done, std::int64_t total)>;

// 纯函数：对已采样的逐帧特征按灵敏度重新切分。硬切与 MG 渐变/快速转场共用
// 空间色彩、边缘结构和多时间尺度特征，拖动灵敏度时无需重扫视频。
QVector<SceneCut> ExtractSceneCuts(const QVector<SceneFrameMetric>& metrics,
                                   const SceneDetectOptions& options,
                                   int* suppressed_flashes = nullptr);

// 纯函数：由切点列表与总帧数构造完整连续的镜头列表 [start, end]（首镜头从 0 开始，末镜头到 total_frames-1）。
QVector<SceneShot> BuildSceneShots(const QVector<SceneCut>& cuts,
                                   std::int64_t total_frames,
                                   const std::function<std::int64_t(std::int64_t)>& pts_of_frame = {});

// 顺序解码全片一次，采样 64x36 缩略图计算逐帧特征，再按 options 提取场景切点与镜头。
SceneDetectResult DetectScenesFromVideo(const QString& video_path,
                                        const media::MediaInfo& info,
                                        const media::FrameIndex& index,
                                        const SceneDetectOptions& options,
                                        const std::atomic<bool>& cancelled,
                                        const SceneProgressFn& progress = {});

}  // namespace lapian::app
