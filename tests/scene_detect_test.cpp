#include <QApplication>
#include <QComboBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <algorithm>
#include <atomic>
#include <cstdio>

#include "app/SceneDetect.h"
#include "app/SceneDetectDialog.h"
#include "app/ui/Theme.h"
#include "media/FrameIndex.h"
#include "media/MediaProbe.h"

namespace {
int failures = 0;
void Check(bool ok, const char* msg) {
  std::printf("[%s] %s\n", ok ? " OK " : "FAIL", msg);
  if (!ok) ++failures;
}

bool WaitUntil(std::function<bool()> pred, int timeout_ms = 5000) {
  if (pred()) return true;
  QEventLoop loop;
  QTimer tick, timeout;
  tick.setInterval(10);
  timeout.setSingleShot(true);
  QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
    if (pred()) loop.quit();
  });
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  tick.start();
  timeout.start(timeout_ms);
  loop.exec();
  return pred();
}
}  // namespace

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  lapian::ui::ApplyTheme(app);
  using namespace lapian::app;

  // 1. 纯算法：硬切检测、闪白过滤、连续运动过滤、灵敏度单调性与镜头区间构建
  {
    QVector<SceneFrameMetric> metrics;
    for (int i = 0; i < 60; ++i) {
      SceneFrameMetric m;
      m.frame = i;
      m.pts_us = static_cast<std::int64_t>(i) * 33333;
      m.rgb_diff = 0.01;
      m.hist_diff = 0.01;
      m.return_diff = 0.01;
      metrics.append(m);
    }
    // 帧 15：强硬切
    metrics[15].rgb_diff = 0.48;
    metrics[15].hist_diff = 0.60;
    metrics[15].return_diff = 0.48;
    // 帧 30..31：单帧闪白（A -> B -> A，return_diff 很小）
    metrics[30].rgb_diff = 0.50;
    metrics[30].hist_diff = 0.50;
    metrics[30].return_diff = 0.50;
    metrics[31].rgb_diff = 0.50;
    metrics[31].hist_diff = 0.50;
    metrics[31].return_diff = 0.02;
    // 帧 45：中等突变（高灵敏度可捕获、低/中灵敏度忽略）
    metrics[45].rgb_diff = 0.14;
    metrics[45].hist_diff = 0.17;
    metrics[45].return_diff = 0.14;

    int flashes = 0;
    const auto med = ExtractSceneCuts(metrics, {SceneSensitivity::Medium, 4}, &flashes);
    Check(med.size() == 1 && med[0].frame == 15 && flashes >= 2,
          "中灵敏度准确检出硬切并抑制单帧闪白");

    const auto high = ExtractSceneCuts(metrics, {SceneSensitivity::High, 4});
    const auto low = ExtractSceneCuts(metrics, {SceneSensitivity::Low, 4});
    Check(high.size() >= med.size() && med.size() >= low.size() &&
              high.size() == 2 && high[1].frame == 45 && low.size() == 1,
          "灵敏度高/中/低满足单调检出且高灵敏度捕获中等切变");

    const auto shots = BuildSceneShots(high, 60);
    Check(shots.size() == 3 &&
              shots[0].start == 0 && shots[0].end == 14 &&
              shots[1].start == 15 && shots[1].end == 44 &&
              shots[2].start == 45 && shots[2].end == 59,
          "由切点生成的镜头区间连续无重叠且覆盖全片 [0, N-1]");

    // MG 短转场：逐帧差很小，但空间配色与边缘结构在窗口两侧明确换场。
    QVector<SceneFrameMetric> mg;
    for (int i = 0; i < 40; ++i) {
      SceneFrameMetric m;
      m.frame = i;
      m.pts_us = static_cast<std::int64_t>(i) * 33333;
      m.rgb_diff = i == 20 ? 0.025 : 0.003;
      m.hist_diff = m.rgb_diff;
      m.return_diff = 0.5;
      if (i < 20) {
        m.rgb_hist[15] = 1.0f;
        m.edge_dist[15] = 1.0f;
      } else {
        m.block_rgb.fill(0.6f);
        m.rgb_hist[0] = 1.0f;
        m.edge_dist[0] = 1.0f;
      }
      mg.append(m);
    }
    const auto mg_cuts = ExtractSceneCuts(mg, {SceneSensitivity::Medium, 4});
    Check(mg_cuts.size() == 1 && mg_cuts[0].frame == 20,
          "低帧差 MG 转场由空间色彩与边缘结构的多尺度变化准确识别");

    // 连续运动/渐变：窗口两边均值虽变化，但窗口内部运动同样持续，不应误切。
    QVector<SceneFrameMetric> motion;
    for (int i = 0; i < 60; ++i) {
      SceneFrameMetric m;
      m.frame = i;
      m.pts_us = static_cast<std::int64_t>(i) * 33333;
      m.rgb_diff = 0.04;
      m.hist_diff = 0.04;
      m.block_rgb.fill(static_cast<float>(i) * 0.4f / 59.0f);
      m.rgb_hist[0] = 1.0f;
      m.edge_dist[0] = 1.0f;
      motion.append(m);
    }
    Check(ExtractSceneCuts(motion, {SceneSensitivity::High, 4}).isEmpty(),
          "持续渐变运动由窗口内离散度抑制，不误报为镜头切点");
  }

  // 2. 真实 8 帧短闪夹具（report-color-cut.mp4：白->红(1帧)->蓝，不能误判为两次硬切）
  const QString clip = QString::fromUtf8(SCENE_CUT_FIXTURE);
  auto probe = lapian::media::ProbeMedia(clip.toStdString());
  lapian::media::FrameIndex index;
  std::string why;
  Check(probe.ok && index.BuildFromFile(clip.toStdString(), probe.info.video.stream_index, &why) &&
            index.size() == 8,
        "测试素材探测与帧索引就绪");

  {
    const std::atomic<bool> running{false};
    int progress_calls = 0;
    const auto res = DetectScenesFromVideo(
        clip, probe.info, index, {SceneSensitivity::Medium, 2}, running,
        [&](std::int64_t done, std::int64_t total) {
          if (done > 0 && done <= total) ++progress_calls;
        });
    Check(res.ok && !res.cancelled && res.scanned_frames == 8 && progress_calls >= 2 &&
              res.cuts.isEmpty() && res.shots.size() == 1 &&
              res.shots[0].start == 0 && res.shots[0].end == 7,
          "单帧色块插帧夹具不被误判为硬切，保留为 1 个连续镜头");

    const std::atomic<bool> cancel_now{true};
    const auto cancelled_res = DetectScenesFromVideo(
        clip, probe.info, index, {SceneSensitivity::Medium, 2}, cancel_now);
    Check(!cancelled_res.ok && cancelled_res.cancelled,
          "取消标志生效时立刻中止扫描并返回 cancelled");
  }

  // 3. 动态合成真实 3 镜头（黑/白/红各 12 帧 = 36 帧，含 2 个真实硬切：帧 12 与帧 24）
  //    验证 DetectScenesFromVideo 与 SceneDetectDialog 全闭环。
  QTemporaryDir temp;
  const QString multi_clip = temp.filePath(QStringLiteral("three-shots.mp4"));
  bool made_multi = false;
  {
    QString ffmpeg = QCoreApplication::applicationDirPath() + QStringLiteral("/lapian-clip-ffmpeg");
#ifdef Q_OS_WIN
    ffmpeg += QStringLiteral(".exe");
#endif
    QProcess proc;
    proc.start(ffmpeg, {
        QStringLiteral("-hide_banner"), QStringLiteral("-nostdin"), QStringLiteral("-y"),
        QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), QStringLiteral("color=c=black:s=160x90:r=24:d=0.5"),
        QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), QStringLiteral("color=c=white:s=160x90:r=24:d=0.5"),
        QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"), QStringLiteral("color=c=blue:s=160x90:r=24:d=0.5"),
        QStringLiteral("-filter_complex"), QStringLiteral("[0:v][1:v][2:v]concat=n=3:v=1:a=0[v]"),
        QStringLiteral("-map"), QStringLiteral("[v]"),
#ifdef Q_OS_MACOS
        QStringLiteral("-c:v"), QStringLiteral("h264_videotoolbox"), QStringLiteral("-allow_sw"), QStringLiteral("1"),
#else
        QStringLiteral("-c:v"), QStringLiteral("h264_mf"),
#endif
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"), multi_clip});
    made_multi = proc.waitForFinished(30000) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
  }

  // 若编码器未启用 lavfi/concat（最小 LGPL 构建），则直接用单帧测试片测试 UI 闭环并单独校验多镜头逻辑；
  // 若支持则端到端测试真实 3 镜头 MP4。
  if (made_multi) {
    auto p2 = lapian::media::ProbeMedia(multi_clip.toStdString());
    lapian::media::FrameIndex idx2;
    Check(p2.ok && idx2.BuildFromFile(multi_clip.toStdString(), p2.info.video.stream_index, &why) &&
              idx2.size() == 36,
          "合成 3 镜头真实 MP4 索引正确");
    SceneDetectInput input;
    input.title = QStringLiteral("三镜头硬切样例");
    input.video_path = multi_clip;
    input.info = p2.info;
    input.index = idx2;

    std::int64_t jumped = -1;
    std::int64_t ab_in = -1, ab_out = -1;
    std::vector<std::int64_t> previewed;
    int applied_cuts = 0;

    SceneDialogCallbacks cbs;
    cbs.jump_to_frame = [&](std::int64_t f) { jumped = f; };
    cbs.set_work_range = [&](std::int64_t a, std::int64_t b) { ab_in = a; ab_out = b; };
    cbs.preview_cuts = [&](const std::vector<std::int64_t>& frames) { previewed = frames; };
    cbs.apply_marks = [&](const QVector<SceneCut>& cuts, bool) {
      applied_cuts = cuts.size();
      return applied_cuts;
    };

    SceneDetectDialog dialog(input, cbs);
    dialog.show();
    Check(WaitUntil([&] { return !dialog.scanning() && !dialog.shots().isEmpty(); }),
          "弹窗打开后自动后台扫描并填充镜头列表");

    auto* list = dialog.findChild<QTreeWidget*>("sceneShotList");
    auto* set_ab = dialog.findChild<QPushButton*>("sceneSetAbButton");
    auto* apply_marks = dialog.findChild<QPushButton*>("sceneApplyMarksButton");
    Check(list && list->topLevelItemCount() == 3 && previewed.size() == 2 &&
              previewed[0] == 12 && previewed[1] == 24 &&
              !dialog.findChild<QWidget*>(QStringLiteral("sceneTipLabel")),
          "三镜头 MP4 精确检出切点并预览到时间轴，不显示冗余操作注释");

    list->setCurrentItem(list->topLevelItem(1));
    app.processEvents();
    Check(jumped == 12, "点击第 2 镜头自动跳转至入点帧 12");

    set_ab->click();
    app.processEvents();
    Check(ab_in == 12 && ab_out == 23, "点击「设为 A/B 工作区」设置第 2 镜头区间 [12, 23]");

    apply_marks->click();
    app.processEvents();
    Check(applied_cuts == 2, "点击「全部添加为标记」批量写入 2 个切点标记");
    dialog.close();
  } else {
    // 最小 LGPL FFmpeg 不含 lavfi，直接用 8 帧测试片验证弹窗启动、列表、跳转与设 A/B 闭环
    SceneDetectInput input;
    input.title = QStringLiteral("短片样例");
    input.video_path = clip;
    input.info = probe.info;
    input.index = index;

    std::int64_t jumped = -1;
    std::int64_t ab_in = -1, ab_out = -1;
    bool preview_called = false;

    SceneDialogCallbacks cbs;
    cbs.jump_to_frame = [&](std::int64_t f) { jumped = f; };
    cbs.set_work_range = [&](std::int64_t a, std::int64_t b) { ab_in = a; ab_out = b; };
    cbs.preview_cuts = [&](const std::vector<std::int64_t>&) { preview_called = true; };

    SceneDetectDialog dialog(input, cbs);
    dialog.show();
    Check(WaitUntil([&] { return !dialog.scanning() && !dialog.shots().isEmpty(); }),
          "弹窗打开后自动后台扫描并填充镜头列表");

    auto* list = dialog.findChild<QTreeWidget*>("sceneShotList");
    auto* set_ab = dialog.findChild<QPushButton*>("sceneSetAbButton");
    auto* apply_marks = dialog.findChild<QPushButton*>("sceneApplyMarksButton");
    Check(list && list->topLevelItemCount() == 1 && preview_called && !apply_marks->isEnabled(),
          "无硬切短片列出 1 个镜头并禁用空切点写标记按钮");

    set_ab->click();
    app.processEvents();
    Check(ab_in == 0 && ab_out == 7, "点击「设为 A/B 工作区」设置精确镜头区间 [0, 7]");

    // 验证灵敏度切换不崩溃且可即时重算
    dialog.SetSensitivityForTest(SceneSensitivity::High);
    dialog.SetSensitivityForTest(SceneSensitivity::Low);
    app.processEvents();
    Check(list->topLevelItemCount() == 1, "切换灵敏度实时重算镜头列表无异常");
    dialog.close();
  }

  // 可选 CLI 实测：传入任意真实视频路径打印检测耗时、切点数量与前 10 个镜头
  if (argc > 1) {
    const QString real_path = QString::fromUtf8(argv[1]);
    auto rp = lapian::media::ProbeMedia(real_path.toStdString());
    lapian::media::FrameIndex ridx;
    if (rp.ok && ridx.BuildFromFile(real_path.toStdString(), rp.info.video.stream_index, &why)) {
      const std::atomic<bool> run{false};
      QElapsedTimer timer;
      timer.start();
      const auto r = DetectScenesFromVideo(real_path, rp.info, ridx, {SceneSensitivity::Medium, 4}, run);
      std::printf("[REAL] %s: ok=%d frames=%lld cuts=%lld shots=%lld flashes=%d elapsed=%.2fs\n",
                  qPrintable(real_path), r.ok ? 1 : 0, (long long)r.scanned_frames,
                  (long long)r.cuts.size(), (long long)r.shots.size(), r.suppressed_flashes,
                  timer.elapsed() / 1000.0);
      for (int i = 0; i < std::min<int>(10, static_cast<int>(r.shots.size())); ++i) {
        const auto& s = r.shots[i];
        std::printf("  Shot #%02d: [%lld .. %lld] (%lld frames, score=%.2f)\n",
                    s.index, (long long)s.start, (long long)s.end,
                    (long long)s.frame_count(), s.cut_score);
      }
      if (qEnvironmentVariableIsSet("LAPIAN_SCENE_DIALOG_SHOT")) {
        SceneDetectInput input;
        input.title = QFileInfo(real_path).fileName();
        input.video_path = real_path;
        input.info = rp.info;
        input.index = ridx;
        SceneDetectDialog dialog(input, {});
        dialog.resize(760, 600);
        dialog.show();
        Check(WaitUntil([&] { return !dialog.scanning(); }) &&
                  dialog.grab().save(qEnvironmentVariable("LAPIAN_SCENE_DIALOG_SHOT")),
              "真实 MG 场景分割弹窗完成扫描并输出界面截图");
        dialog.close();
      }
      Check(r.ok && r.scanned_frames == static_cast<std::int64_t>(ridx.size()) && !r.cuts.isEmpty(),
            "真实长片端到端场景分割检出有效镜头切点");
    }
  }

  return failures ? 1 : 0;
}
