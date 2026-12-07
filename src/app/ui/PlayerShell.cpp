#include "app/ui/PlayerShell.h"

#include <QApplication>
#include <QEasingCurve>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>

#include <algorithm>

#include "app/ui/BannerSlot.h"
#include "app/ui/InspectorPanel.h"
#include "app/ui/PlayerSplitter.h"
#include "app/ui/StageStack.h"
#include "app/ui/Theme.h"
#include "app/ui/TimelinePanel.h"
#include "app/ui/TopBar.h"
#include "app/ui/TransportBar.h"

using lapian::ui::InspectorPanel;

namespace {

constexpr int kVideoColumnMinHeightBase = 170;  // 规划 §7.4：画面留 ≥170

}  // namespace

PlayerShell::PlayerShell(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("v2PlayerShell"));
  lapian::ui::SetStyledBackground(this);
  setMinimumSize(0, 0);

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);

  top_bar_ = new TopBar(this);
  root->addWidget(top_bar_, 0);

  banner_ = new BannerSlot(this);
  root->addWidget(banner_, 0);

  workspace_ = new QWidget(this);
  workspace_->setObjectName(QStringLiteral("v2Workspace"));
  lapian::ui::SetStyledBackground(workspace_);
  auto* workspace_layout = new QHBoxLayout(workspace_);
  workspace_layout->setContentsMargins(tokens_.margin, tokens_.margin,
                                       tokens_.margin, tokens_.margin);
  workspace_layout->setSpacing(0);
  root->addWidget(workspace_, 1);

  // 上半区左右分栏：左侧是「视频画面 + 播放控制栏」，右侧是「检查器侧边栏」，
  // 两者共享上半区高度，底部与时间轴面板平齐；检查器内部页脚与播放栏等高对齐。
  v_split_ = new PlayerSplitter(Qt::Vertical, workspace_);
  v_split_->setObjectName(QStringLiteral("v2VSplit"));
  workspace_layout->addWidget(v_split_, 1);

  h_split_ = new PlayerSplitter(Qt::Horizontal, nullptr);
  h_split_->setObjectName(QStringLiteral("v2HSplit"));
  v_split_->addWidget(h_split_);

  video_column_ = new QWidget();
  video_column_->setObjectName(QStringLiteral("v2VideoCard"));
  lapian::ui::SetStyledBackground(video_column_);
  auto* video_layout = new QVBoxLayout(video_column_);
  video_layout->setContentsMargins(0, 0, 0, 0);
  video_layout->setSpacing(0);
  h_split_->addWidget(video_column_);

  stage_ = new StageStack(video_column_);
  video_layout->addWidget(stage_, 1);

  transport_ = new TransportBar(video_column_);
  video_layout->addWidget(transport_, 0);

  timeline_panel_ = new TimelinePanel();
  v_split_->addWidget(timeline_panel_);
  v_split_->setStretchFactor(0, 1);
  v_split_->setStretchFactor(1, 0);
  if (QSplitterHandle* vhandle = v_split_->handle(1)) {
    vhandle->installEventFilter(this);
  }

  inspector_host_ = new QWidget();
  inspector_host_->setObjectName(QStringLiteral("v2Inspector"));
  lapian::ui::SetStyledBackground(inspector_host_);
  inspector_host_->setMinimumWidth(tokens_.inspector_min);
  inspector_host_->setMaximumWidth(tokens_.inspector_max);
  auto* inspector_layout = new QHBoxLayout(inspector_host_);
  inspector_layout->setContentsMargins(0, 0, 0, 0);
  inspector_layout->setSpacing(0);
  h_split_->addWidget(inspector_host_);
  h_split_->setStretchFactor(0, 1);
  h_split_->setStretchFactor(1, 0);

  // 3C：检查器内部（三 tab + 折叠 rail + 页脚）全部由 InspectorPanel 承担；
  // 旧 MarkPanel 原对象由 MainWindow 通过 AdoptMarkPanel() 交给它。
  inspector_panel_ = new InspectorPanel(inspector_host_);
  inspector_layout->addWidget(inspector_panel_, 1);
  connect(inspector_panel_, &InspectorPanel::collapseRequested, this,
          [this]() { SetInspectorCollapsed(true, true); });
  connect(inspector_panel_, &InspectorPanel::expandRequested, this,
          [this]() { SetInspectorCollapsed(false, true); });

  connect(timeline_panel_, &TimelinePanel::fitRequested, this,
          &PlayerShell::fitTimelineRequested);
  connect(v_split_, &PlayerSplitter::resetRequested, this,
          &PlayerShell::ResetSplitSizes);
  connect(h_split_, &PlayerSplitter::resetRequested, this,
          &PlayerShell::ResetSplitSizes);
  connect(v_split_, &QSplitter::splitterMoved, this, [this](int, int) {
    if (applying_sizes_) {
      return;
    }
    timeline_user_resized_ = true;
    timeline_user_height_ = timeline_panel_->height();
  });
  connect(h_split_, &QSplitter::splitterMoved, this, [this](int, int) {
    if (applying_sizes_) {
      return;
    }
    inspector_user_resized_ = true;
    inspector_user_width_ = inspector_host_->width();
  });

  ApplyTokens();
}

void PlayerShell::ApplyClientHeight(int client_height) {
  client_height_ = client_height;
  const lapian::ui::Density next =
      lapian::ui::ResolveDensity(client_height, has_density_, tokens_.density);
  has_density_ = true;
  if (next != tokens_.density) {
    SetDensity(next);
    return;
  }
  ApplyTokens();
}

void PlayerShell::SetDensity(lapian::ui::Density density) {
  tokens_ = lapian::ui::TokensFor(density);
  ApplyTokens();
}

void PlayerShell::ApplyTokens() {
  top_bar_->ApplyTokens(tokens_);
  banner_->SetHeightToken(tokens_.banner);
  transport_->ApplyTokens(tokens_);
  ApplyWorkspaceMargins();

  ApplyTimelineConstraints();
  timeline_panel_->ApplyTokens(tokens_);
  video_column_->setMinimumHeight(kVideoColumnMinHeightBase + tokens_.transport);
  v_split_->SetHandleWidthPx(fullscreen_chrome_ ? 0 : tokens_.handle);
  h_split_->SetHandleWidthPx(fullscreen_chrome_ ? 0 : tokens_.handle);

  StopInspectorAnimation();
  if (inspector_collapsed_) {
    inspector_host_->setMinimumWidth(tokens_.inspector_collapsed);
    inspector_host_->setMaximumWidth(tokens_.inspector_collapsed);
  } else {
    inspector_host_->setMinimumWidth(tokens_.inspector_min);
    inspector_host_->setMaximumWidth(tokens_.inspector_max);
  }
  if (inspector_panel_ != nullptr) {
    inspector_panel_->ApplyTokens(tokens_);
  }
  ApplySplitSizes();
}

QWidget* PlayerShell::timelineHost() const {
  return timeline_panel_ == nullptr ? nullptr : timeline_panel_->canvasHost();
}

void PlayerShell::ApplyTimelineConstraints() {
  if (timeline_panel_ == nullptr) {
    return;
  }
  if (timeline_user_resized_) {
    timeline_panel_->setMinimumHeight(tokens_.timeline_min);
    timeline_panel_->setMaximumHeight(tokens_.timeline_max);
    return;
  }
  // 未拖拽时时间轴高度**就是令牌**（min = max）：QSplitter 在多次嵌套 resize
  // 下会按比例重分配（实测 200% DPI 把 96 变成 123、把画面挤掉 27px），
  // 用 min/max 锁死才能保证 M4 的"每栏高度 = 令牌 ±2"。用户按下 handle 时
  // 临时放开到 96–340（见 eventFilter），松手后按新高度重新锁死。
  const int fixed_height =
      std::clamp(tokens_.timeline, tokens_.timeline_min, tokens_.timeline_max);
  timeline_panel_->setFixedHeight(fixed_height);
}

bool PlayerShell::eventFilter(QObject* watched, QEvent* event) {
  if (event != nullptr && v_split_ != nullptr && watched == v_split_->handle(1)) {
    if (event->type() == QEvent::MouseButtonPress) {
      // 拖拽期间放开 96–340，让 QSplitter 能移动这一栏。
      timeline_user_resized_ = true;
      timeline_user_height_ = timeline_panel_->height();
      timeline_panel_->setMinimumHeight(tokens_.timeline_min);
      timeline_panel_->setMaximumHeight(tokens_.timeline_max);
    } else if (event->type() == QEvent::MouseButtonRelease) {
      timeline_user_height_ = timeline_panel_->height();
    }
  }
  return QWidget::eventFilter(watched, event);
}
void PlayerShell::ApplyWorkspaceMargins() {
  if (workspace_ == nullptr || workspace_->layout() == nullptr) {
    return;
  }
  const int margin = fullscreen_chrome_ ? 0 : tokens_.margin;
  workspace_->layout()->setContentsMargins(margin, margin, margin, margin);
}

void PlayerShell::ApplySplitSizes() {
  if (applying_sizes_) {
    return;
  }
  applying_sizes_ = true;

  if (fullscreen_chrome_) {
    const int vtotal = v_split_->height();
    const int htotal = h_split_->width();
    if (vtotal > 0) {
      v_split_->setSizes(QList<int>{vtotal, 0});
    }
    if (htotal > 0) {
      h_split_->setSizes(QList<int>{htotal, 0});
    }
    applying_sizes_ = false;
    return;
  }

  const int handle = tokens_.handle;
  int timeline_h = timeline_user_resized_ ? timeline_user_height_ : tokens_.timeline;
  timeline_h = std::clamp(timeline_h, tokens_.timeline_min, tokens_.timeline_max);

  const int vtotal = v_split_->height();
  if (vtotal > 0) {
    const int min_video = kVideoColumnMinHeightBase + tokens_.transport;
    int video_h = vtotal - handle - timeline_h;
    if (video_h < min_video) {
      // 空间不足：先保画面下限，再让时间轴退到 min（避免把画面压成 0）。
      video_h = min_video;
      timeline_h = std::clamp(vtotal - handle - video_h, tokens_.timeline_min,
                              tokens_.timeline_max);
    }
    // 用**实际几何**判断，不用 QSplitter::sizes()：布局中间态里 sizes() 可能已经
    // 是目标值而控件几何还没跟上（200% DPI 下出现过 sizes()=292/96 但实际 265/123）。
    if (timeline_panel_->height() != timeline_h ||
        video_column_->height() != video_h) {
      v_split_->setSizes(QList<int>{video_h, timeline_h});
    }
  } else {
    v_split_->setSizes(QList<int>{512, timeline_h});
  }

  const bool anim_running =
      inspector_anim_ != nullptr &&
      inspector_anim_->state() == QAbstractAnimation::Running;
  if (!anim_running) {
    const int htotal = h_split_->width();
    int inspector_w = inspector_collapsed_
                          ? tokens_.inspector_collapsed
                          : (inspector_user_resized_ ? inspector_user_width_
                                                     : tokens_.inspector);
    if (inspector_collapsed_) {
      inspector_w = tokens_.inspector_collapsed;
    } else {
      inspector_w = std::clamp(inspector_w, tokens_.inspector_min,
                               tokens_.inspector_max);
    }
    if (htotal > 0) {
      int left_w = htotal - handle - inspector_w;
      if (left_w < 420) {
        left_w = std::min(htotal - handle, 420);
        inspector_w = std::max(0, htotal - handle - left_w);
      }
      if (inspector_host_->width() != inspector_w ||
          video_column_->width() != left_w) {
        h_split_->setSizes(QList<int>{left_w, inspector_w});
      }
    } else {
      h_split_->setSizes(QList<int>{760, inspector_w});
    }
  }

  applying_sizes_ = false;
}

void PlayerShell::ResetSplitSizes() {
  timeline_user_resized_ = false;
  inspector_user_resized_ = false;
  timeline_user_height_ = tokens_.timeline;
  inspector_user_width_ = tokens_.inspector;
  ApplySplitSizes();
}

void PlayerShell::SetSplitSizes(int timeline, int inspector) {
  timeline_user_height_ =
      std::clamp(timeline, tokens_.timeline_min, tokens_.timeline_max);
  timeline_user_resized_ = true;
  if (!inspector_collapsed_) {
    inspector_user_width_ =
        std::clamp(inspector, tokens_.inspector_min, tokens_.inspector_max);
    inspector_user_resized_ = true;
  }
  ApplySplitSizes();
}

QString PlayerShell::SplitterState() const {
  // 诊断用：时间轴/检查器实际尺寸 + 拖拽状态（--dpi-test 的 split= 键）。
  const QList<int> vsizes = v_split_ == nullptr ? QList<int>() : v_split_->sizes();
  QString vs;
  for (int value : vsizes) {
    vs += QString::number(value) + QLatin1Char('/');
  }
  return QStringLiteral("tl=%1 ins=%2 vtotal=%3 vcount=%4 user=%5 vsizes=%6")
      .arg(timeline_panel_ == nullptr ? 0 : timeline_panel_->height())
      .arg(inspector_host_ == nullptr ? 0 : inspector_host_->width())
      .arg(v_split_ == nullptr ? 0 : v_split_->height())
      .arg(vsizes.size())
      .arg(timeline_user_resized_ ? 1 : 0)
      .arg(vs);
}

void PlayerShell::DragSplitter(bool vertical, int delta) {
  PlayerSplitter* splitter = vertical ? v_split_ : h_split_;
  if (splitter == nullptr || splitter->count() < 2) {
    return;
  }
  QSplitterHandle* handle = splitter->handle(1);
  if (handle == nullptr) {
    return;
  }
  const QPoint local = handle->rect().center();
  const QPoint global = handle->mapToGlobal(local);
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(local), QPointF(global),
                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &press);
  const QPoint to = vertical ? local + QPoint(0, delta) : local + QPoint(delta, 0);
  const QPoint to_global = vertical ? global + QPoint(0, delta)
                                    : global + QPoint(delta, 0);
  QMouseEvent move(QEvent::MouseMove, QPointF(to), QPointF(to_global),
                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &move);
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(to), QPointF(to_global),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(handle, &release);
}

void PlayerShell::StopInspectorAnimation() {
  if (inspector_anim_ != nullptr &&
      inspector_anim_->state() == QAbstractAnimation::Running) {
    inspector_anim_->stop();
  }
}

void PlayerShell::ApplyInspectorWidthNow(int width) {
  if (h_split_ == nullptr || inspector_host_ == nullptr) {
    return;
  }
  const int htotal = h_split_->width();
  const int handle = tokens_.handle;
  const int clamped = std::clamp(
      width, tokens_.inspector_collapsed,
      std::max(tokens_.inspector_collapsed, htotal - handle - 420));
  applying_sizes_ = true;
  inspector_host_->setMinimumWidth(clamped);
  inspector_host_->setMaximumWidth(clamped);
  if (htotal > 0) {
    h_split_->setSizes(QList<int>{std::max(420, htotal - handle - clamped),
                                  clamped});
  }
  applying_sizes_ = false;
}

void PlayerShell::SetInspectorCollapsed(bool collapsed, bool animate) {
  if (inspector_collapsed_ == collapsed) {
    return;
  }
  StopInspectorAnimation();
  const int start_width =
      inspector_host_ == nullptr ? tokens_.inspector : inspector_host_->width();
  inspector_collapsed_ = collapsed;
  if (collapsed) {
    if (start_width > tokens_.inspector_collapsed) {
      inspector_user_width_ = std::clamp(start_width, tokens_.inspector_min,
                                         tokens_.inspector_max);
    }
  } else if (inspector_user_width_ < tokens_.inspector_min) {
    inspector_user_width_ = tokens_.inspector;
  }

  const int htotal = h_split_ == nullptr ? 0 : h_split_->width();
  const int max_allowed =
      htotal > 0 ? std::max(tokens_.inspector_collapsed,
                            htotal - tokens_.handle - 420)
                 : tokens_.inspector_max;
  int target_width = collapsed
                         ? tokens_.inspector_collapsed
                         : std::clamp(inspector_user_resized_
                                          ? inspector_user_width_
                                          : tokens_.inspector,
                                      tokens_.inspector_min,
                                      std::min(tokens_.inspector_max, max_allowed));

  const bool can_animate =
      animate && isVisible() && htotal > 0 && start_width > 0 &&
      start_width != target_width &&
      QGuiApplication::platformName() != QStringLiteral("offscreen");

  // 面板内部先切（折叠 = rail 44 / 展开 = 头 + stack + 页脚），再改 host 宽度；
  // MarkPanel 原对象只 hide，不销毁（--mark-test 的计数/选中不变）。
  if (inspector_panel_ != nullptr) {
    inspector_panel_->SetCollapsed(collapsed);
  }
  h_split_->SetCollapsed(collapsed);

  if (can_animate) {
    if (inspector_anim_ == nullptr) {
      inspector_anim_ = new QVariantAnimation(this);
      inspector_anim_->setDuration(190);
      inspector_anim_->setEasingCurve(QEasingCurve::OutCubic);
      connect(inspector_anim_, &QVariantAnimation::valueChanged, this,
              [this](const QVariant& value) {
                ApplyInspectorWidthNow(value.toInt());
              });
      connect(inspector_anim_, &QVariantAnimation::finished, this, [this]() {
        if (inspector_host_ == nullptr) {
          return;
        }
        if (inspector_collapsed_) {
          inspector_host_->setMinimumWidth(tokens_.inspector_collapsed);
          inspector_host_->setMaximumWidth(tokens_.inspector_collapsed);
        } else {
          inspector_host_->setMinimumWidth(tokens_.inspector_min);
          inspector_host_->setMaximumWidth(tokens_.inspector_max);
        }
        ApplySplitSizes();
      });
    }
    inspector_anim_->setStartValue(start_width);
    inspector_anim_->setEndValue(target_width);
    ApplyInspectorWidthNow(start_width);
    inspector_anim_->start();
  } else {
    if (collapsed) {
      inspector_host_->setMinimumWidth(tokens_.inspector_collapsed);
      inspector_host_->setMaximumWidth(tokens_.inspector_collapsed);
    } else {
      inspector_host_->setMinimumWidth(tokens_.inspector_min);
      inspector_host_->setMaximumWidth(tokens_.inspector_max);
    }
    ApplySplitSizes();
  }
  emit inspectorCollapsedChanged(inspector_collapsed_);
}

void PlayerShell::SetFullScreenChrome(bool fullscreen) {
  fullscreen_chrome_ = fullscreen;
  StopInspectorAnimation();
  // 全屏画面只显示纯视频画面，隐藏全部软件壳层元素（顶栏/横幅/检查器/播放栏/时间轴）。
  top_bar_->setVisible(!fullscreen);
  banner_->setVisible(!fullscreen);
  inspector_host_->setVisible(!fullscreen);
  transport_->setVisible(!fullscreen);
  timeline_panel_->setVisible(!fullscreen);
  v_split_->setHandleWidth(fullscreen ? 0 : tokens_.handle);
  h_split_->setHandleWidth(fullscreen ? 0 : tokens_.handle);
  ApplyWorkspaceMargins();
  ApplySplitSizes();
  // 隐藏/显示检查器与时间轴会让 QSplitter 重新分配一次空间；本帧的几何还没跟上，
  // 下一帧再落一次尺寸，保证退出全屏后画面尺寸完整恢复。
  QTimer::singleShot(0, this, [this]() { ApplySplitSizes(); });
  updateGeometry();
}

int PlayerShell::TimelineHeight() const {
  return timeline_panel_ == nullptr || timeline_panel_->isHidden()
             ? 0
             : timeline_panel_->height();
}

int PlayerShell::InspectorWidth() const {
  return inspector_host_ == nullptr || inspector_host_->isHidden()
             ? 0
             : inspector_host_->width();
}

int PlayerShell::TransportHeight() const {
  return transport_ == nullptr || transport_->isHidden()
             ? 0
             : transport_->height();
}

int PlayerShell::TopBarHeight() const {
  return top_bar_ == nullptr || top_bar_->isHidden() ? 0 : top_bar_->height();
}

int PlayerShell::BannerHeight() const {
  return banner_ == nullptr || banner_->isHidden() ? 0 : banner_->height();
}

void PlayerShell::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  // 布局落定后再按令牌夹一次：QSplitter 的 setSizes 在控件还没有真实
  // 尺寸时会被推迟/按比例改写，所以在每次 resize 后重放。
  ApplySplitSizes();
}
