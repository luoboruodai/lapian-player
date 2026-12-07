#include "app/SceneDetect.h"

#include "media/VideoDecoder.h"

#include <QFileInfo>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

extern "C" {
#include <libavutil/frame.h>
#include <libswscale/swscale.h>
}

namespace lapian::app {
namespace {

constexpr int kProbeWidth = 64;
constexpr int kProbeHeight = 36;
constexpr int kProbePixels = kProbeWidth * kProbeHeight;

struct SensitivityThresholds {
  double hard_diff = 0.17;
  double hard_persist = 0.14;
  double neighbor_mult = 1.35;
  double novelty_min = 0.155;
  double cross_min = 0.23;
  int min_gap = 8;
};

SensitivityThresholds ThresholdsFor(SceneSensitivity sensitivity) {
  switch (sensitivity) {
    case SceneSensitivity::Low:
      return {0.26, 0.20, 1.55, 0.24, 0.34, 10};
    case SceneSensitivity::High:
      return {0.11, 0.10, 1.20, 0.11, 0.17, 6};
    case SceneSensitivity::Medium:
    default:
      return {0.17, 0.14, 1.35, 0.155, 0.23, 8};
  }
}

double CombinedScore(const SceneFrameMetric& metric) {
  return 0.65 * metric.rgb_diff + 0.35 * metric.hist_diff;
}

double BufferRgbDiff(const std::vector<uint8_t>& a,
                     const std::vector<uint8_t>& b) {
  if (a.size() != b.size() || a.empty()) return 0.0;
  std::uint64_t sum = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const int d = static_cast<int>(a[i]) - static_cast<int>(b[i]);
    sum += static_cast<std::uint64_t>(d < 0 ? -d : d);
  }
  return static_cast<double>(sum) /
         (255.0 * static_cast<double>(a.size()));
}

void AddFeatures(SceneFrameMetric* target, const SceneFrameMetric& source,
                 float weight) {
  for (int i = 0; i < 48; ++i) {
    target->block_rgb[i] += source.block_rgb[i] * weight;
    target->rgb_hist[i] += source.rgb_hist[i] * weight;
  }
  for (int i = 0; i < 16; ++i) {
    target->edge_dist[i] += source.edge_dist[i] * weight;
  }
}

SceneFrameMetric MeanFeatures(const QVector<SceneFrameMetric>& metrics, int first,
                              int last) {
  SceneFrameMetric mean;
  if (last <= first) return mean;
  for (int i = first; i < last; ++i) AddFeatures(&mean, metrics[i], 1.0f);
  const float inv = 1.0f / static_cast<float>(last - first);
  for (float& value : mean.block_rgb) value *= inv;
  for (float& value : mean.rgb_hist) value *= inv;
  for (float& value : mean.edge_dist) value *= inv;
  return mean;
}

double FeatureDistance(const SceneFrameMetric& a, const SceneFrameMetric& b) {
  double rgb = 0.0;
  double hist = 0.0;
  double edge = 0.0;
  for (int i = 0; i < 48; ++i) {
    rgb += std::abs(a.block_rgb[i] - b.block_rgb[i]);
    hist += std::abs(a.rgb_hist[i] - b.rgb_hist[i]);
  }
  for (int i = 0; i < 16; ++i) {
    edge += std::abs(a.edge_dist[i] - b.edge_dist[i]);
  }
  return 0.45 * (rgb / 48.0) + 0.35 * (hist / 6.0) + 0.20 * (edge / 2.0);
}

bool HasStructureFeatures(const SceneFrameMetric& metric) {
  double total = 0.0;
  for (const float value : metric.block_rgb) total += std::abs(value);
  for (const float value : metric.rgb_hist) total += std::abs(value);
  for (const float value : metric.edge_dist) total += std::abs(value);
  return total > 1.0e-6;
}

double PersistenceScore(const QVector<SceneFrameMetric>& metrics, int frame) {
  const int first = std::max(0, frame - 3);
  const int last = std::min(static_cast<int>(metrics.size()), frame + 3);
  const SceneFrameMetric before = MeanFeatures(metrics, first, frame);
  const SceneFrameMetric after = MeanFeatures(metrics, frame, last);
  if (HasStructureFeatures(before) || HasStructureFeatures(after)) {
    return FeatureDistance(before, after);
  }
  return CombinedScore(metrics[frame]);
}

struct NoveltyScale {
  QVector<float> novelty;
  QVector<float> cross;
  QVector<float> within;
};

NoveltyScale ComputeNovelty(const QVector<SceneFrameMetric>& metrics, int radius) {
  const int count = metrics.size();
  NoveltyScale result{QVector<float>(count, 0.0f), QVector<float>(count, 0.0f),
                      QVector<float>(count, 0.0f)};
  for (int frame = 1; frame < count; ++frame) {
    const int first = std::max(0, frame - radius);
    const int last = std::min(count, frame + radius);
    if (frame - first < 2 || last - frame < 2) continue;
    const SceneFrameMetric before = MeanFeatures(metrics, first, frame);
    const SceneFrameMetric after = MeanFeatures(metrics, frame, last);
    const double cross = FeatureDistance(before, after);
    double before_spread = 0.0;
    double after_spread = 0.0;
    for (int i = first; i < frame; ++i) {
      before_spread += FeatureDistance(metrics[i], before);
    }
    for (int i = frame; i < last; ++i) {
      after_spread += FeatureDistance(metrics[i], after);
    }
    before_spread /= static_cast<double>(frame - first);
    after_spread /= static_cast<double>(last - frame);
    const double within = 0.5 * (before_spread + after_spread);
    result.cross[frame] = static_cast<float>(cross);
    result.within[frame] = static_cast<float>(within);
    result.novelty[frame] = static_cast<float>(std::max(0.0, cross - 1.15 * within));
  }
  return result;
}

void ExtractFeatures(const std::vector<uint8_t>& rgb, SceneFrameMetric* metric) {
  constexpr int kGridWidth = kProbeWidth / 4;
  constexpr int kGridHeight = kProbeHeight / 4;
  std::array<std::array<double, 3>, 16> block_rgb{};
  std::array<double, 16> block_edge{};
  std::vector<float> luma(kProbePixels, 0.0f);
  for (int y = 0; y < kProbeHeight; ++y) {
    const int block_y = y / kGridHeight;
    for (int x = 0; x < kProbeWidth; ++x) {
      const int pixel = y * kProbeWidth + x;
      const std::size_t offset = static_cast<std::size_t>(pixel) * 3;
      const int r = rgb[offset];
      const int g = rgb[offset + 1];
      const int b = rgb[offset + 2];
      metric->rgb_hist[r >> 4] += 1.0f;
      metric->rgb_hist[16 + (g >> 4)] += 1.0f;
      metric->rgb_hist[32 + (b >> 4)] += 1.0f;
      luma[pixel] = (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f;
      auto& block = block_rgb[block_y * 4 + x / kGridWidth];
      block[0] += r;
      block[1] += g;
      block[2] += b;
    }
  }
  double edge_sum = 0.0;
  for (int y = 1; y < kProbeHeight - 1; ++y) {
    for (int x = 1; x < kProbeWidth - 1; ++x) {
      const int pixel = y * kProbeWidth + x;
      const double edge =
          std::abs(luma[pixel + 1] - luma[pixel - 1]) +
          std::abs(luma[pixel + kProbeWidth] - luma[pixel - kProbeWidth]);
      edge_sum += edge;
      block_edge[(y / kGridHeight) * 4 + x / kGridWidth] += edge;
    }
  }
  const double inv_pixel = 1.0 / kProbePixels;
  for (float& value : metric->rgb_hist) value *= static_cast<float>(inv_pixel);
  const double inv_block = 1.0 / (kGridWidth * kGridHeight * 255.0);
  for (int i = 0; i < 16; ++i) {
    metric->block_rgb[i * 3] = static_cast<float>(block_rgb[i][0] * inv_block);
    metric->block_rgb[i * 3 + 1] = static_cast<float>(block_rgb[i][1] * inv_block);
    metric->block_rgb[i * 3 + 2] = static_cast<float>(block_rgb[i][2] * inv_block);
  }
  const double inv_edge = 1.0 / std::max(0.5, edge_sum);
  for (int i = 0; i < 16; ++i) {
    metric->edge_dist[i] = static_cast<float>(block_edge[i] * inv_edge);
  }
}

}  // namespace

QVector<SceneCut> ExtractSceneCuts(const QVector<SceneFrameMetric>& metrics,
                                   const SceneDetectOptions& options,
                                   int* suppressed_flashes) {
  if (suppressed_flashes) *suppressed_flashes = 0;
  QVector<SceneCut> cuts;
  const int count = metrics.size();
  if (count < 2) return cuts;
  const SensitivityThresholds thresholds = ThresholdsFor(options.sensitivity);
  const int min_gap = std::max(1, options.min_shot_frames > 0
                                       ? std::max(options.min_shot_frames,
                                                  thresholds.min_gap)
                                       : thresholds.min_gap);

  QVector<bool> flash(count, false);
  int flashes = 0;
  for (int i = 2; i < count; ++i) {
    const auto& a = metrics[i - 1];
    const auto& b = metrics[i];
    const std::int64_t elapsed = b.pts_us - a.pts_us;
    if (a.rgb_diff >= 0.12 && b.rgb_diff >= 0.12 &&
        b.return_diff < std::min(0.075, 0.35 * std::min(a.rgb_diff, b.rgb_diff)) &&
        elapsed >= 0 && elapsed <= 250000) {
      flash[i - 1] = true;
      flash[i] = true;
    }
  }

  const NoveltyScale short_scale = ComputeNovelty(metrics, 6);
  const NoveltyScale long_scale = ComputeNovelty(metrics, 12);

  struct Candidate {
    int frame = 0;
    double score = 0.0;
    bool hard = false;
  };
  QVector<Candidate> candidates;
  QVector<double> feature_diff(count, 0.0);
  for (int i = 1; i < count; ++i) {
    feature_diff[i] =
        HasStructureFeatures(metrics[i]) || HasStructureFeatures(metrics[i - 1])
            ? FeatureDistance(metrics[i], metrics[i - 1])
            : CombinedScore(metrics[i]);
  }

  for (int i = 1; i < count; ++i) {
    if (flash[i]) {
      ++flashes;
      continue;
    }
    const double diff = feature_diff[i];
    if (diff < thresholds.hard_diff) continue;
    const double previous = i > 1 ? feature_diff[i - 1] : 0.0;
    const double next = i + 1 < count ? feature_diff[i + 1] : 0.0;
    if (diff < std::max(previous, next) * thresholds.neighbor_mult) continue;
    const double persistence = PersistenceScore(metrics, i);
    if (persistence < thresholds.hard_persist) continue;
    if (short_scale.cross[i] > 0.0f &&
        short_scale.cross[i] < 1.15f * short_scale.within[i] && diff < 0.35) {
      continue;
    }
    candidates.append({i, std::max(diff, persistence), true});
  }

  for (int i = 4; i < count - 4; ++i) {
    if (flash[i]) continue;
    const float novelty = std::max(short_scale.novelty[i], long_scale.novelty[i]);
    const float cross = std::max(short_scale.cross[i], long_scale.cross[i]);
    if (novelty < thresholds.novelty_min || cross < thresholds.cross_min) continue;
    const int first = std::max(1, i - min_gap);
    const int last = std::min(count - 1, i + min_gap + 1);
    bool local_peak = true;
    for (int j = first; j < last; ++j) {
      const float other = std::max(short_scale.novelty[j], long_scale.novelty[j]);
      if (other > novelty) {
        local_peak = false;
        break;
      }
    }
    if (!local_peak) continue;
    int boundary = i;
    double best_diff = 0.0;
    for (int j = std::max(1, i - 4); j < std::min(count, i + 5); ++j) {
      if (!flash[j] && feature_diff[j] > best_diff) {
        best_diff = feature_diff[j];
        boundary = j;
      }
    }
    if (best_diff < 0.06) boundary = i;
    candidates.append({boundary, std::min(1.0, static_cast<double>(cross)), false});
  }

  std::sort(candidates.begin(), candidates.end(),
            [](const Candidate& a, const Candidate& b) { return a.frame < b.frame; });
  QVector<Candidate> merged;
  for (const Candidate& candidate : candidates) {
    if (!merged.isEmpty() && candidate.frame - merged.last().frame < min_gap) {
      Candidate& previous = merged.last();
      if ((candidate.hard && !previous.hard) ||
          (candidate.hard == previous.hard && candidate.score > previous.score)) {
        previous = candidate;
      }
      continue;
    }
    merged.append(candidate);
  }
  for (const Candidate& candidate : merged) {
    const auto& metric = metrics[candidate.frame];
    cuts.append({metric.frame, metric.pts_us, candidate.score});
  }
  if (suppressed_flashes) *suppressed_flashes = flashes;
  return cuts;
}

QVector<SceneShot> BuildSceneShots(const QVector<SceneCut>& cuts,
                                   std::int64_t total_frames,
                                   const std::function<std::int64_t(std::int64_t)>& pts_of_frame) {
  QVector<SceneShot> shots;
  if (total_frames <= 0) return shots;
  const auto pts_at = [&](std::int64_t frame) -> std::int64_t {
    return pts_of_frame ? pts_of_frame(frame) : 0;
  };

  QVector<SceneCut> valid;
  valid.reserve(cuts.size());
  for (const auto& cut : cuts) {
    if (cut.frame > 0 && cut.frame < total_frames) {
      if (valid.isEmpty() || cut.frame > valid.last().frame) valid.append(cut);
    }
  }

  std::int64_t start = 0;
  double start_score = 0.0;
  int index = 1;
  for (const auto& cut : valid) {
    const std::int64_t end = cut.frame - 1;
    if (end >= start) {
      shots.append({index++, start, end, pts_at(start), pts_at(end), start_score});
    }
    start = cut.frame;
    start_score = cut.score;
  }
  if (start < total_frames) {
    const std::int64_t end = total_frames - 1;
    shots.append({index++, start, end, pts_at(start), pts_at(end), start_score});
  }
  return shots;
}

SceneDetectResult DetectScenesFromVideo(const QString& video_path,
                                        const media::MediaInfo& info,
                                        const media::FrameIndex& index,
                                        const SceneDetectOptions& options,
                                        const std::atomic<bool>& cancelled,
                                        const SceneProgressFn& progress) {
  SceneDetectResult result;
  if (video_path.isEmpty() || !QFileInfo(video_path).isFile()) {
    result.error = QStringLiteral("视频文件不可读，无法执行场景分割。");
    return result;
  }
  if (!index.IsReady() || index.empty()) {
    result.error = QStringLiteral("帧索引尚未就绪，请稍候再试。");
    return result;
  }

  const std::int64_t total = static_cast<std::int64_t>(index.size());
  result.total_frames = total;
  result.metrics.reserve(static_cast<int>(std::min<std::int64_t>(total, 500000)));

  media::VideoDecoder decoder;
  std::string why;
  if (!decoder.Open(video_path.toStdString(), info.video.stream_index, false, &why)) {
    result.error = QStringLiteral("无法打开视频解码器：%1").arg(QString::fromStdString(why));
    return result;
  }

  SwsContext* sws = nullptr;
  std::vector<uint8_t> current_rgb(static_cast<std::size_t>(kProbePixels * 3));
  std::vector<uint8_t> prev_rgb;
  std::vector<uint8_t> prev2_rgb;

  const auto cleanup = [&]() {
    if (sws) {
      sws_freeContext(sws);
      sws = nullptr;
    }
    decoder.Close();
  };

  for (std::int64_t i = 0; i < total; ++i) {
    if (cancelled.load(std::memory_order_relaxed)) {
      cleanup();
      result.cancelled = true;
      result.error = QStringLiteral("已取消场景分割。");
      return result;
    }
    media::DecodedFrameInfo decoded;
    if (!decoder.DecodeNextFrame(&decoded, &why)) {
      if (why == "到达文件末尾" && i > 0) break;
      cleanup();
      result.error = QStringLiteral("解码第 %1 帧失败：%2").arg(i).arg(QString::fromStdString(why));
      return result;
    }
    const AVFrame* av = decoded.av_frame;
    if (!av || av->width <= 0 || av->height <= 0) continue;

    sws = sws_getCachedContext(sws, av->width, av->height,
                               static_cast<AVPixelFormat>(av->format), kProbeWidth,
                               kProbeHeight, AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr,
                               nullptr, nullptr);
    if (!sws) {
      cleanup();
      result.error = QStringLiteral("无法初始化缩放上下文。");
      return result;
    }
    uint8_t* dst[4] = {current_rgb.data(), nullptr, nullptr, nullptr};
    int dst_stride[4] = {kProbeWidth * 3, 0, 0, 0};
    sws_scale(sws, av->data, av->linesize, 0, av->height, dst, dst_stride);

    SceneFrameMetric metric;
    metric.frame = i;
    metric.pts_us = (i < static_cast<std::int64_t>(index.size()))
                        ? index.PtsOfFrame(i)
                        : decoded.pts_us;
    ExtractFeatures(current_rgb, &metric);
    if (!prev_rgb.empty()) {
      metric.rgb_diff = BufferRgbDiff(current_rgb, prev_rgb);
      double hist_diff = 0.0;
      for (int k = 0; k < 48; ++k) {
        hist_diff += std::abs(metric.rgb_hist[k] - result.metrics.back().rgb_hist[k]);
      }
      metric.hist_diff = hist_diff / 6.0;
      if (!prev2_rgb.empty()) metric.return_diff = BufferRgbDiff(current_rgb, prev2_rgb);
    }
    result.metrics.append(metric);
    prev2_rgb.swap(prev_rgb);
    prev_rgb = current_rgb;
    result.scanned_frames = i + 1;

    if (progress && (i == 0 || (i + 1) % 16 == 0 || i + 1 == total)) {
      progress(i + 1, total);
    }
  }
  cleanup();

  if (result.metrics.isEmpty()) {
    result.error = QStringLiteral("未能解码任何有效视频帧。");
    return result;
  }
  result.cuts = ExtractSceneCuts(result.metrics, options, &result.suppressed_flashes);
  result.shots = BuildSceneShots(result.cuts, result.scanned_frames,
                                 [&](std::int64_t frame) {
                                   return (frame >= 0 && frame < static_cast<std::int64_t>(index.size()))
                                              ? index.PtsOfFrame(frame)
                                              : 0;
                                 });
  result.ok = true;
  return result;
}

}  // namespace lapian::app
