#include "app/ui/TransportBar.h"

#include <QAction>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QProgressBar>
#include <QSignalBlocker>
#include <QSlider>
#include <QToolButton>

#include <algorithm>
#include <cmath>

#include "app/ui/Glyph.h"
#include "app/ui/Theme.h"
#include "core/MediaClock.h"

namespace {

using lapian::ui::GlyphId;

// 按 Transport 自身宽度收起按钮。场景分割图标按钮、导出按钮与帧号预留宽度
// 增大了保留集，因此全量档需要更宽的空间；最窄档仍保留导出入口。
constexpr int kTierVolumeWidth = 930;
constexpr int kTierAbSpeedWidth = 850;
constexpr int kTierFirstLastWidth = 730;

QColor Dim() { return lapian::ui::Color(lapian::ui::kColorTextDim); }
QColor Accent() { return lapian::ui::Color(lapian::ui::kColorAccent); }
QColor Bright() { return lapian::ui::Color(lapian::ui::kColorText); }

}  // namespace

TransportBar::TransportBar(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("v2Transport"));
  lapian::ui::SetStyledBackground(this);

  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(16, 0, 12, 0);
  row->setSpacing(0);

  // ── 左组：首 / −1 / 播放 / +1 / 末 │ A / B │ 速度 / 静音 / 音量 ───────
  left_group_ = new QWidget(this);
  left_group_->setObjectName(QStringLiteral("v2TransportLeft"));
  auto* left = new QHBoxLayout(left_group_);
  left->setContentsMargins(0, 0, 0, 0);
  left->setSpacing(2);

  first_button_ = MakeIconButton("v2ToStart", left_group_);
  first_button_->setToolTip(QStringLiteral("首帧（Home）"));
  lapian::ui::BindGlyph(first_button_, GlyphId::kToStart, Dim(), Accent());
  left->addWidget(first_button_);

  prev_button_ = MakeIconButton("v2StepBack", left_group_);
  prev_button_->setToolTip(QStringLiteral("上一帧（PgUp / ←）"));
  lapian::ui::BindGlyph(prev_button_, GlyphId::kStepBack, Dim(), Accent());
  left->addWidget(prev_button_);

  play_button_ = MakeIconButton("v2PlayButton", left_group_);
  play_button_->setToolTip(QStringLiteral("播放 / 暂停（Space）"));
  lapian::ui::BindGlyph(play_button_, GlyphId::kPlay, Bright(), Bright());
  left->addWidget(play_button_);

  next_button_ = MakeIconButton("v2StepFwd", left_group_);
  next_button_->setToolTip(QStringLiteral("下一帧（PgDn / →）"));
  lapian::ui::BindGlyph(next_button_, GlyphId::kStepFwd, Dim(), Accent());
  left->addWidget(next_button_);

  last_button_ = MakeIconButton("v2ToEnd", left_group_);
  last_button_->setToolTip(QStringLiteral("末帧（End）"));
  lapian::ui::BindGlyph(last_button_, GlyphId::kToEnd, Dim(), Accent());
  left->addWidget(last_button_);

  sep_left_ = MakeSeparator(left_group_);
  left->addWidget(sep_left_);

  in_button_ = MakeIconButton("v2SetInButton", left_group_);
  in_button_->setToolTip(QStringLiteral("设入点 A（I）"));
  lapian::ui::BindGlyph(in_button_, GlyphId::kSetIn, Dim(), Accent());
  left->addWidget(in_button_);

  out_button_ = MakeIconButton("v2SetOutButton", left_group_);
  out_button_->setToolTip(QStringLiteral("设出点 B（O）"));
  lapian::ui::BindGlyph(out_button_, GlyphId::kSetOut, Dim(), Accent());
  left->addWidget(out_button_);

  sep_ab_ = MakeSeparator(left_group_);
  left->addWidget(sep_ab_);

  // 速度：3B 换成真按钮（26px 高，点击弹 0.25–2x 菜单，[ / ] 仍可用）。
  speed_button_ = new QToolButton(left_group_);
  speed_button_->setObjectName(QStringLiteral("v2SpeedButton"));
  speed_button_->setToolButtonStyle(Qt::ToolButtonTextOnly);
  speed_button_->setFocusPolicy(Qt::NoFocus);
  speed_button_->setAutoRaise(true);
  speed_button_->setText(QStringLiteral("1x"));
  speed_button_->setToolTip(QStringLiteral("播放速度（[ / ]）"));
  speed_button_->setFixedSize(34, 26);
  connect(speed_button_, &QToolButton::clicked, this,
          &TransportBar::ShowSpeedMenu);
  left->addWidget(speed_button_, 0, Qt::AlignVCenter);

  mute_button_ = MakeIconButton("v2MuteButton", left_group_);
  mute_button_->setToolTip(QStringLiteral("静音（M）"));
  lapian::ui::BindGlyph(mute_button_, GlyphId::kVolume, Dim(), Accent());
  left->addWidget(mute_button_);

  volume_slot_ = new QWidget(left_group_);
  volume_slot_->setObjectName(QStringLiteral("v2VolumeSlot"));
  auto* volume_layout = new QHBoxLayout(volume_slot_);
  volume_layout->setContentsMargins(4, 0, 4, 0);
  volume_layout->setSpacing(0);
  left->addWidget(volume_slot_);

  row->addWidget(left_group_, 0, Qt::AlignVCenter);
  row->addStretch(1);

  // ── 读数块：时间码与帧数同一行，时间码仍可点击输入 ────────────────
  readout_slot_ = new QWidget(this);
  readout_slot_->setObjectName(QStringLiteral("v2TransportReadout"));
  auto* readout_layout = new QHBoxLayout(readout_slot_);
  readout_layout->setContentsMargins(0, 0, 0, 0);
  readout_layout->setSpacing(8);
  timecode_slot_ = new QWidget(readout_slot_);
  // 名字给**标签本身**（规划 §7.7 的 v2Timecode）；外层 slot 用 v2TimecodeSlot。
  timecode_slot_->setObjectName(QStringLiteral("v2TimecodeSlot"));
  auto* timecode_layout = new QHBoxLayout(timecode_slot_);
  timecode_layout->setContentsMargins(0, 0, 0, 0);
  timecode_layout->setSpacing(0);
  // 3D：时间码主读数由 Transport 自己建（原 InfoBar 的标签在 3D 删除）。
  // objectName 仍是 `v2Timecode`（M5/M7 与 --readout-edit-test 依赖）。
  auto* timecode = new QLabel(QStringLiteral("--:--:--:--"), timecode_slot_);
  timecode->setObjectName(QStringLiteral("v2Timecode"));
  timecode->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  timecode->setTextFormat(Qt::PlainText);
  timecode->setFont(lapian::ui::MonoFont(26.0, QFont::DemiBold));
  timecode->installEventFilter(this);
  timecode_layout->addWidget(timecode, 0, Qt::AlignLeft | Qt::AlignVCenter);
  timecode_ = timecode;
  readout_layout->addWidget(timecode_slot_, 0, Qt::AlignVCenter);
  meta_slot_ = new QWidget(readout_slot_);
  meta_slot_->setObjectName(QStringLiteral("v2TransportMeta"));
  auto* meta_layout = new QHBoxLayout(meta_slot_);
  meta_layout->setContentsMargins(0, 0, 0, 0);
  meta_layout->setSpacing(2);
  // 3D：帧号/总帧次读数由 Transport 自己建（objectName 沿用 v2FrameNumber /
  // v2FrameTotal，--banner-test / M7 / 全屏断言依赖）。
  frame_ = new QLabel(QStringLiteral("帧 —"), meta_slot_);
  frame_->setObjectName(QStringLiteral("v2FrameNumber"));
  frame_->setMinimumWidth(0);
  frame_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
  meta_layout->addWidget(frame_, 0, Qt::AlignVCenter);
  auto* slash = new QLabel(QStringLiteral("/"), meta_slot_);
  slash->setObjectName(QStringLiteral("v2MetaSlash"));
  slash->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
  meta_layout->addWidget(slash, 0, Qt::AlignVCenter);
  total_ = new QLabel(meta_slot_);
  total_->setObjectName(QStringLiteral("v2FrameTotal"));
  total_->setAccessibleName(QStringLiteral("总帧数"));
  total_->setMinimumWidth(0);
  total_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
  meta_layout->addWidget(total_, 0, Qt::AlignVCenter);
  readout_layout->addWidget(meta_slot_, 0, Qt::AlignVCenter);
  row->insertWidget(0, readout_slot_, 0, Qt::AlignVCenter);
  row->insertSpacing(1, 4);
  row->insertStretch(1, 1);

  // ── 右组：缓冲槽 │ 循环 / 波形 / 标记 / 截图 / 全屏 / 检查器 ──────────
  right_group_ = new QWidget(this);
  right_group_->setObjectName(QStringLiteral("v2TransportRight"));
  auto* right = new QHBoxLayout(right_group_);
  right->setContentsMargins(0, 0, 0, 0);
  right->setSpacing(2);

  buffer_slot_ = new QWidget(right_group_);
  buffer_slot_->setObjectName(QStringLiteral("v2BufferSlot"));
  auto* buffer_layout = new QHBoxLayout(buffer_slot_);
  buffer_layout->setContentsMargins(2, 0, 6, 0);
  buffer_layout->setSpacing(6);
  buffer_bar_ = new QProgressBar(buffer_slot_);
  buffer_bar_->setObjectName(QStringLiteral("v2BufferBar"));
  buffer_bar_->setTextVisible(false);
  buffer_bar_->setRange(0, 1000);
  buffer_bar_->setValue(0);
  buffer_bar_->setFixedWidth(84);
  buffer_bar_->setFixedHeight(6);
  buffer_bar_->setFocusPolicy(Qt::NoFocus);
  buffer_layout->addWidget(buffer_bar_, 0, Qt::AlignVCenter);
  buffer_text_ = new QLabel(buffer_slot_);
  buffer_text_->setObjectName(QStringLiteral("v2BufferText"));
  buffer_text_->setText(QStringLiteral("等待缓存"));
  buffer_layout->addWidget(buffer_text_, 0, Qt::AlignVCenter);
  buffer_slot_->setVisible(false);
  right->addWidget(buffer_slot_);

  sep_right_ = MakeSeparator(right_group_);
  right->addWidget(sep_right_);

  loop_button_ = MakeIconButton("v2LoopButton", right_group_);
  loop_button_->setToolTip(QStringLiteral(
      "工作区循环开关（L）· 清除 A/B（Shift+L）· 双击轨道恢复全片"));
  loop_button_->setCheckable(true);
  lapian::ui::BindGlyph(loop_button_, GlyphId::kLoop, Dim(), Accent());
  right->addWidget(loop_button_);

  scene_button_ = MakeIconButton("v2SceneDetectButton", right_group_);
  scene_button_->setToolTip(QStringLiteral("自动场景分割（检测镜头硬切并生成切点/标记）"));
  lapian::ui::BindGlyph(scene_button_, GlyphId::kSceneCut, Dim(), Accent());
  right->addWidget(scene_button_);

  wave_button_ = MakeIconButton("v2WaveButton", right_group_);
  wave_button_->setToolTip(QStringLiteral("波形开关（W）"));
  lapian::ui::BindGlyph(wave_button_, GlyphId::kWave, Dim(), Accent());
  right->addWidget(wave_button_);

  mark_button_ = MakeIconButton("v2MarkButton", right_group_);
  mark_button_->setToolTip(QStringLiteral("在当前帧添加标记（Ctrl+M）"));
  lapian::ui::BindGlyph(mark_button_, GlyphId::kFlag, Dim(), Accent());
  right->addWidget(mark_button_);

  export_button_ = MakeIconButton("v2ExportClipButton", right_group_);
  export_button_->setToolTip(QStringLiteral("导出片段"));
  lapian::ui::BindGlyph(export_button_, GlyphId::kExport, Dim(), Accent());
  right->addWidget(export_button_);

  snap_button_ = MakeIconButton("v2SnapButton", right_group_);
  snap_button_->setToolTip(QStringLiteral("截图当前显示帧（S）"));
  lapian::ui::BindGlyph(snap_button_, GlyphId::kCamera, Dim(), Accent());
  right->addWidget(snap_button_);

  full_button_ = MakeIconButton("v2FullScreenButton", right_group_);
  full_button_->setToolTip(QStringLiteral("全屏（F / 双击画面）"));
  lapian::ui::BindGlyph(full_button_, GlyphId::kFull, Dim(), Accent());
  right->addWidget(full_button_);

  inspector_button_ = MakeIconButton("v2InspectorToggle", right_group_);
  inspector_button_->setToolTip(QStringLiteral("显示 / 隐藏检查器"));
  inspector_button_->setCheckable(true);
  inspector_button_->setChecked(true);
  lapian::ui::BindGlyph(inspector_button_, GlyphId::kPanel, Dim(), Accent());
  right->addWidget(inspector_button_);

  row->addWidget(right_group_, 0, Qt::AlignVCenter);

  connect(first_button_, &QToolButton::clicked, this,
          &TransportBar::firstFrameRequested);
  connect(last_button_, &QToolButton::clicked, this,
          &TransportBar::lastFrameRequested);
  connect(inspector_button_, &QToolButton::toggled, this, [this](bool on) {
    emit inspectorToggled(!on);
  });
}

QToolButton* TransportBar::MakeIconButton(const char* object_name,
                                          QWidget* parent) {
  auto* button = new QToolButton(parent);
  button->setObjectName(QString::fromLatin1(object_name));
  button->setToolButtonStyle(Qt::ToolButtonIconOnly);
  button->setFocusPolicy(Qt::NoFocus);
  button->setAutoRaise(true);
  button->setFixedSize(26, 26);
  button->setIconSize(QSize(16, 16));
  return button;
}

QWidget* TransportBar::MakeSeparator(QWidget* parent) {
  auto* wrap = new QWidget(parent);
  wrap->setFixedWidth(11);
  auto* layout = new QHBoxLayout(wrap);
  layout->setContentsMargins(5, 0, 5, 0);
  layout->setSpacing(0);
  auto* line = new QWidget(wrap);
  line->setObjectName(QStringLiteral("v2TransportSep"));
  line->setFixedWidth(1);
  line->setFixedHeight(18);
  lapian::ui::SetStyledBackground(line);
  layout->addWidget(line);
  return wrap;
}

void TransportBar::BindActions(QAction* play, QAction* prev, QAction* next,
                               QAction* loop_in, QAction* loop_out,
                               QAction* loop_toggle, QAction* waveform,
                               QAction* mark, QAction* export_clip,
                               QAction* snapshot,
                               QAction* fullscreen, QAction* mute,
                               QAction* scene_detect) {
  play_action_ = play;
  fullscreen_action_ = fullscreen;
  auto bind = [](QToolButton* button, QAction* action, GlyphId glyph) {
    if (button == nullptr || action == nullptr) {
      return;
    }
    // 不用 setDefaultAction：它在 action 每次 changed() 时把 icon 重置成
    // action->icon()（这些 action 没有 icon），自绘图标会消失成"…"。
    lapian::ui::BindToolAction(button, action, glyph, Dim(), Accent());
  };
  bind(prev_button_, prev, GlyphId::kStepBack);
  bind(next_button_, next, GlyphId::kStepFwd);
  bind(in_button_, loop_in, GlyphId::kSetIn);
  bind(out_button_, loop_out, GlyphId::kSetOut);
  bind(scene_button_, scene_detect, GlyphId::kSceneCut);
  bind(wave_button_, waveform, GlyphId::kWave);
  bind(mark_button_, mark, GlyphId::kFlag);
  bind(export_button_, export_clip, GlyphId::kExport);
  bind(snap_button_, snapshot, GlyphId::kCamera);
  bind(mute_button_, mute, GlyphId::kVolume);
  if (full_button_ != nullptr && fullscreen != nullptr) {
    lapian::ui::BindToolAction(full_button_, fullscreen, GlyphId::kFull, Dim(),
                               Accent());
    SetFullScreenActive(fullscreen_active_);
  }
  if (play_button_ != nullptr && play != nullptr) {
    // 播放按钮是唯一实心 accent 按钮：图标固定用亮色，播放/暂停换形。
    lapian::ui::BindToolAction(play_button_, play, GlyphId::kPlay, Bright(),
                               Bright());
    play_button_->setToolTip(QStringLiteral("播放 / 暂停（Space）"));
    connect(play, &QAction::changed, this, [this]() { UpdatePlayGlyph(); });
    UpdatePlayGlyph();
  }
  if (loop_button_ != nullptr) {
    if (loop_toggle != nullptr) {
      connect(loop_button_, &QToolButton::clicked, loop_toggle,
              &QAction::trigger);
      loop_button_->setToolTip(QStringLiteral(
          "工作区循环开关（L）· 清除 A/B（Shift+L）· 双击轨道恢复全片"));
    }
    SetLoopEnabled(false);
  }
}

void TransportBar::UpdatePlayGlyph() {
  if (play_button_ == nullptr || play_action_ == nullptr) {
    return;
  }
  const QString text = play_action_->text();
  const bool playing =
      text.contains(QStringLiteral("暂停")) || text.contains(QStringLiteral("缓冲"));
  lapian::ui::BindGlyph(play_button_,
                        playing ? GlyphId::kPause : GlyphId::kPlay, Bright(),
                        Bright());
}

void TransportBar::SetLoopEnabled(bool enabled) {
  if (loop_button_ != nullptr && loop_button_->isChecked() != enabled) {
    const QSignalBlocker blocker(loop_button_);
    loop_button_->setChecked(enabled);
  }
}

void TransportBar::SetInspectorCollapsed(bool collapsed) {
  if (inspector_button_ != nullptr &&
      inspector_button_->isChecked() != !collapsed) {
    const QSignalBlocker blocker(inspector_button_);
    inspector_button_->setChecked(!collapsed);
  }
}

bool TransportBar::inspector_toggle_checked() const {
  return inspector_button_ != nullptr && inspector_button_->isChecked();
}

void TransportBar::SetSpeedText(const QString& text) {
  if (speed_button_ == nullptr || speed_button_->text() == text) {
    return;
  }
  speed_button_->setText(text);
}

// ---- 3D：帧号 / 时间码 / 总帧（原 InfoBar 的显示侧，口径不变）----

void TransportBar::SetFrameRate(const lapian::core::FrameRate& rate, bool vfr) {
  rate_ = rate;
  vfr_ = vfr;
}

void TransportBar::SetFrame(qint64 frame_index) {
  current_frame_index_ = frame_index;
  const QString digits = QString::number(frame_index);
  const int wanted_digits = total_count_.has_value()
                                ? std::max(static_cast<int>(
                                               QString::number(total_count_.value()).size()),
                                           static_cast<int>(digits.size()))
                                : static_cast<int>(digits.size());
  if (wanted_digits != frame_digits_reserved_) {
    frame_digits_reserved_ = wanted_digits;
    UpdateFrameWidth();
    UpdateReadoutWidth();
  }
  if (auto* label = qobject_cast<QLabel*>(frame_)) {
    label->setText(QStringLiteral("帧 %1").arg(
        total_count_.has_value() && frame_index >= 0
            ? digits.rightJustified(frame_digits_reserved_, QLatin1Char('0'))
            : digits));
  }
  if (auto* label = qobject_cast<QLabel*>(timecode_)) {
    if (vfr_ || !rate_.valid()) {
      label->setText(QStringLiteral("--:--:--:--"));
    } else {
      const lapian::core::TimecodeFormatter formatter(rate_);
      label->setText(QString::fromStdString(
          formatter.FromFrame(frame_index).ToString()));
    }
  }
}

void TransportBar::SetTotal(const lapian::core::TotalFrameCount& total) {
  total_count_ = total;
  if (auto* label = qobject_cast<QLabel*>(total_)) {
    const QString value = QString::fromStdString(total.Display());
    label->setText(value);
    label->setToolTip(QStringLiteral("总帧数 %1").arg(value));
  }
  const int current_digits =
      current_frame_index_ >= 0
          ? static_cast<int>(QString::number(current_frame_index_).size())
          : 1;
  frame_digits_reserved_ =
      total.has_value()
          ? std::max(current_digits,
                     static_cast<int>(QString::number(total.value()).size()))
          : current_digits;
  UpdateFrameWidth();
  UpdateReadoutWidth();
  if (current_frame_index_ >= 0) {
    SetFrame(current_frame_index_);
  }
}

void TransportBar::ClearReadouts() {
  rate_ = lapian::core::FrameRate();
  vfr_ = false;
  total_count_ = lapian::core::TotalFrameCount{};
  if (auto* label = qobject_cast<QLabel*>(frame_)) {
    label->setText(QStringLiteral("帧 —"));
  }
  if (auto* label = qobject_cast<QLabel*>(timecode_)) {
    label->setText(QStringLiteral("--:--:--:--"));
  }
  if (auto* label = qobject_cast<QLabel*>(total_)) {
    label->clear();
    label->setToolTip(QString());
  }
  current_frame_index_ = -1;
  frame_digits_reserved_ = 1;
  UpdateFrameWidth();
  UpdateReadoutWidth();
}

QString TransportBar::FrameText() const {
  auto* label = qobject_cast<QLabel*>(frame_);
  return label == nullptr ? QString() : label->text();
}

QString TransportBar::TotalText() const {
  auto* label = qobject_cast<QLabel*>(total_);
  return label == nullptr ? QString() : label->text();
}

QString TransportBar::TimecodeText() const {
  auto* label = qobject_cast<QLabel*>(timecode_);
  return label == nullptr ? QString() : label->text();
}

void TransportBar::SetFullScreenActive(bool fullscreen) {
  fullscreen_active_ = fullscreen;
  if (full_button_ == nullptr) {
    return;
  }
  full_button_->setToolTip(fullscreen
                               ? QStringLiteral("退出全屏（Esc）")
                               : QStringLiteral("全屏（F / 双击画面）"));
}

void TransportBar::SetBufferState(bool visible, qint64 cached_bytes,
                                  qint64 total_bytes) {
  if (buffer_slot_ == nullptr) {
    return;
  }
  if (!visible) {
    if (buffer_slot_->isVisible()) {
      buffer_slot_->setVisible(false);
      UpdatePlayAlignment();
    }
    return;
  }
  constexpr double kMegabyte = 1024.0 * 1024.0;
  const double cached_mb = static_cast<double>(std::max<qint64>(0, cached_bytes)) /
                           kMegabyte;
  const double total_mb = static_cast<double>(std::max<qint64>(0, total_bytes)) /
                          kMegabyte;
  if (buffer_text_ != nullptr) {
    buffer_text_->setText(
        total_mb > 0.0
            ? QStringLiteral("已缓存 %1/%2 MB")
                  .arg(cached_mb, 0, 'f', 1)
                  .arg(total_mb, 0, 'f', 1)
            : QStringLiteral("已缓存 %1 MB").arg(cached_mb, 0, 'f', 1));
  }
  if (buffer_bar_ != nullptr) {
    const int value =
        total_bytes > 0
            ? static_cast<int>(std::lround(
                  1000.0 * static_cast<double>(cached_bytes) /
                  static_cast<double>(total_bytes)))
            : 0;
    buffer_bar_->setValue(std::clamp(value, 0, 1000));
  }
  if (!buffer_slot_->isVisible()) {
    buffer_slot_->setVisible(true);
    UpdatePlayAlignment();
  }
}

void TransportBar::SetTimecodeCommit(TimecodeCommit commit) {
  commit_ = std::move(commit);
}

void TransportBar::AdoptVolume(QWidget* volume) {
  if (volume == nullptr || volume_slot_ == nullptr) {
    return;
  }
  auto* layout = qobject_cast<QHBoxLayout*>(volume_slot_->layout());
  if (layout == nullptr) {
    return;
  }
  volume_ = volume;
  // 音量条可被压缩（原型窄档先收音量），但不能没有下限高度。
  volume->setMinimumWidth(0);
  volume->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  layout->addWidget(volume);
}

void TransportBar::ApplyReadoutFont(bool small) {
  readout_px_ = small ? tokens_.fs_readout_sm : tokens_.fs_readout;
  const double px = std::max(11.0, readout_px_);
  if (auto* label = qobject_cast<QLabel*>(timecode_)) {
    QFont font = lapian::ui::MonoFont(px, QFont::Medium);
    font.setLetterSpacing(QFont::PercentageSpacing, 100.0);
    label->setFont(font);
    label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    // 按实际字体字形 advance 锁定时码槽，不留与字体无关的最小宽度。
    if (timecode_slot_ != nullptr) {
      const QFontMetrics metrics(font);
      int widest_digit = 0;
      for (int digit = 0; digit <= 9; ++digit) {
        widest_digit = std::max(
            widest_digit, metrics.horizontalAdvance(QChar(u'0' + digit)));
      }
      const int width =
          std::max({8 * widest_digit +
                        3 * metrics.horizontalAdvance(QLatin1Char(':')),
                    metrics.horizontalAdvance(QStringLiteral("00:00:00:00")),
                    metrics.horizontalAdvance(QStringLiteral("88:88:88:88"))}) +
          1;
      label->setFixedWidth(width);
      timecode_slot_->setFixedWidth(width);
    }
  }
  if (readout_edit_ != nullptr) {
    QFont font = lapian::ui::MonoFont(px, QFont::Medium);
    font.setLetterSpacing(QFont::PercentageSpacing, 100.0);
    readout_edit_->setFont(font);
  }
  UpdateReadoutWidth();
}

void TransportBar::UpdateFrameWidth() {
  auto* label = qobject_cast<QLabel*>(frame_);
  if (label == nullptr) {
    return;
  }
  // 帧号每逢 9→10、99→100 会改变 sizeHint；预留可用位数，
  // 让时间码后的帧号、播放键和右侧按钮在播放中保持原位。
  const QFontMetrics metrics(label->font());
  int widest_digit = 0;
  for (int digit = 0; digit <= 9; ++digit) {
    widest_digit = std::max(
        widest_digit,
        metrics.horizontalAdvance(QChar(u'0' + digit)));
  }
  const int width =
      std::max(metrics.horizontalAdvance(QStringLiteral("帧 —")),
               metrics.horizontalAdvance(QStringLiteral("帧 ")) +
                   frame_digits_reserved_ * widest_digit) +
      1;
  if (label->minimumWidth() != width || label->maximumWidth() != width) {
    label->setFixedWidth(width);
  }
}

void TransportBar::UpdateReadoutWidth() {
  if (readout_slot_ == nullptr || timecode_slot_ == nullptr ||
      meta_slot_ == nullptr) {
    return;
  }
  auto* readout_layout = qobject_cast<QHBoxLayout*>(readout_slot_->layout());
  auto* meta_layout = qobject_cast<QHBoxLayout*>(meta_slot_->layout());
  if (readout_layout == nullptr || meta_layout == nullptr) {
    return;
  }
  // 字号切换后 QWidget::sizeHint 可能还缓存着旧值。按两个子槽的实际需求
  // 固定读数宽度，避免布局压缩时把“帧”挤到时间码最后一位上。
  meta_layout->invalidate();
  const int meta_width = meta_layout->sizeHint().width();
  if (meta_slot_->minimumWidth() != meta_width ||
      meta_slot_->maximumWidth() != meta_width) {
    meta_slot_->setFixedWidth(meta_width);
  }
  const QMargins margins = readout_layout->contentsMargins();
  const int width = margins.left() + timecode_slot_->minimumWidth() +
                    readout_layout->spacing() + meta_width + margins.right();
  if (readout_slot_->minimumWidth() != width ||
      readout_slot_->maximumWidth() != width) {
    readout_slot_->setFixedWidth(width);
    UpdatePlayAlignment();
  }
}

void TransportBar::ApplyTokens(const lapian::ui::Tokens& tokens) {
  tokens_ = tokens;
  setFixedHeight(tokens.transport);
  if (timecode_slot_ != nullptr) {
    timecode_slot_->setFixedHeight(tokens.transport);
  }
  if (meta_slot_ != nullptr) {
    meta_slot_->setFixedHeight(tokens.transport);
  }
  if (readout_slot_ != nullptr) {
    readout_slot_->setFixedHeight(tokens.transport);
  }
  // 读数不写 QSS 字号：这里按令牌下发 setPixelSize（规划 §4.7）。
  ApplyReadoutFont(small_readout_);
  const double meta_px = tokens.density == lapian::ui::Density::kDense
                             ? 10.0
                             : tokens.fs_meta;
  for (QWidget* widget : {frame_, total_}) {
    if (auto* label = qobject_cast<QLabel*>(widget)) {
      label->setFont(lapian::ui::UiFont(meta_px));
      label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    }
  }
  UpdateFrameWidth();
  UpdateReadoutWidth();
  if (speed_button_ != nullptr) {
    const QFont speed_font =
        lapian::ui::MonoFont(tokens.fs_meta + 1.0, QFont::DemiBold);
    speed_button_->setFont(speed_font);
    const QFontMetrics sm(speed_font);
    const int widest_speed = std::max({
        38,
        sm.horizontalAdvance(QStringLiteral("0.25x")) + 10,
        sm.horizontalAdvance(QStringLiteral("0.75x")) + 10,
        sm.horizontalAdvance(QStringLiteral("1.25x")) + 10,
    });
    speed_button_->setFixedSize(widest_speed, tokens.btn);
  }
  if (buffer_text_ != nullptr) {
    const QFont buf_font = lapian::ui::MonoFont(meta_px);
    buffer_text_->setFont(buf_font);
    const int min_buf_w =
        QFontMetrics(buf_font).horizontalAdvance(QStringLiteral("已缓存 999.9/999.9 MB")) + 4;
    buffer_text_->setMinimumWidth(min_buf_w);
  }
  if (buffer_bar_ != nullptr) {
    buffer_bar_->setFixedHeight(std::max(4, tokens.btn - 20));
  }
  if (readout_edit_ != nullptr) {
    readout_edit_->setFixedHeight(tokens.input);
    readout_edit_->move(0, (tokens.transport - tokens.input) / 2);
  }
  if (volume_ != nullptr) {
    volume_->setFixedHeight(
        std::max(12, std::min(tokens.btn, tokens.transport - 10)));
    volume_->setMinimumWidth(0);
    volume_->setMaximumWidth(78);
  }
  if (play_button_ != nullptr) {
    // 唯一的实心 accent 按钮：34×26（令牌 h-play）。
    play_button_->setFixedSize(tokens.play, tokens.btn);
  }
  for (QToolButton* button :
       {first_button_, prev_button_, next_button_, last_button_, in_button_,
        out_button_, mute_button_, loop_button_, scene_button_, wave_button_,
        mark_button_, export_button_, snap_button_, full_button_,
        inspector_button_}) {
    if (button == nullptr) {
      continue;
    }
    button->setFixedSize(tokens.btn, tokens.btn);
  }
  if (buffer_slot_ != nullptr) {
    buffer_slot_->setFixedHeight(tokens.btn);
  }
  // 令牌变了（档位切换）：强制按新宽度/新字号重算一次。
  narrow_state_valid_ = false;
  UpdateNarrowState();
  UpdatePlayAlignment();
}

QSize TransportBar::minimumSizeHint() const {
  // 允许被压窄：窄档由 UpdateNarrowState() 按自身宽度隐藏次要控件，
  // 否则 820 宽窗口会被"13 个按钮 + 读数 + 音量"顶住而缩不下去。
  // 下限取 <560 档保留集的实测需要（约 400），再小必裁切。
  return QSize(400, height());
}

void TransportBar::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  UpdateNarrowState();
  UpdatePlayAlignment();
}

void TransportBar::UpdatePlayAlignment() {
  auto* row = qobject_cast<QHBoxLayout*>(layout());
  if (row == nullptr || readout_slot_ == nullptr || left_group_ == nullptr ||
      right_group_ == nullptr || play_button_ == nullptr) {
    return;
  }
  // row: readout, stretch, 4px gap, controls, stretch, right actions.
  // 把播放键尽量放在画面中线；空间不足时仍由既有宽度档位收起次要按钮。
  constexpr int kReadoutGap = 4;
  const QMargins margins = row->contentsMargins();
  const int fixed = margins.left() + margins.right() + kReadoutGap +
                    readout_slot_->sizeHint().width() +
                    left_group_->sizeHint().width() +
                    right_group_->sizeHint().width();
  const int spare = std::max(0, width() - fixed);
  const int controls_before_play =
      (!first_button_->isHidden() ? first_button_->width() + 2 : 0) +
      prev_button_->width() + 2;
  const int play_center_without_stretch =
      margins.left() + readout_slot_->sizeHint().width() + kReadoutGap +
      controls_before_play + play_button_->width() / 2;
  const int before = std::clamp(width() / 2 - play_center_without_stretch, 0,
                                spare);
  const int before_weight = spare == 0 ? 500 : (1000 * before) / spare;
  row->setStretch(1, before_weight);
  row->setStretch(4, 1000 - before_weight);
}

void TransportBar::UpdateNarrowState() {
  if (left_group_ == nullptr) {
    return;
  }
  const int w = width();
  const bool hide_volume = w < kTierVolumeWidth;
  const bool hide_ab = w < kTierAbSpeedWidth;
  const bool hide_speed = w < kTierAbSpeedWidth;
  const bool hide_first_last = w < kTierFirstLastWidth;
  const bool hide_mark_snap = w < kTierFirstLastWidth;
  const bool small = w < kTierAbSpeedWidth;
  if (narrow_state_valid_ && hide_volume == hide_volume_ &&
      hide_ab == hide_ab_ && hide_speed == hide_speed_ &&
      hide_first_last == hide_first_last_ &&
      hide_mark_snap == hide_mark_snap_ && small == small_readout_) {
    return;
  }
  hide_volume_ = hide_volume;
  hide_ab_ = hide_ab;
  hide_speed_ = hide_speed;
  hide_first_last_ = hide_first_last;
  hide_mark_snap_ = hide_mark_snap;
  small_readout_ = small;
  narrow_state_valid_ = true;

  if (volume_slot_ != nullptr) {
    volume_slot_->setVisible(!hide_volume_);
  }
  if (sep_ab_ != nullptr) {
    sep_ab_->setVisible(!hide_ab_);
  }
  if (in_button_ != nullptr) {
    in_button_->setVisible(!hide_ab_);
  }
  if (out_button_ != nullptr) {
    out_button_->setVisible(!hide_ab_);
  }
  if (speed_button_ != nullptr) {
    speed_button_->setVisible(!hide_speed_);
  }
  if (first_button_ != nullptr) {
    first_button_->setVisible(!hide_first_last_);
  }
  if (last_button_ != nullptr) {
    last_button_->setVisible(!hide_first_last_);
  }
  if (mark_button_ != nullptr) {
    mark_button_->setVisible(!hide_mark_snap_);
  }
  // 最窄档保留循环和导出入口；场景分割/波形/全屏仍可通过菜单或较宽视图使用。
  for (QToolButton* button : {scene_button_, wave_button_, full_button_}) {
    if (button != nullptr) {
      button->setVisible(!hide_mark_snap_);
    }
  }
  if (export_button_ != nullptr) {
    export_button_->setVisible(true);
  }
  if (snap_button_ != nullptr) {
    snap_button_->setVisible(!hide_mark_snap_);
  }
  // 次读数（帧号/总帧）**任何档位都保留**：M7 要求播放/暂停/拖动/全屏四态
  // 帧号可见且位置不变；读数只是从 26px 收到 22px。
  ApplyReadoutFont(small_readout_);
  tier_need_ = RetainedNeedWidth();
}

int TransportBar::RetainedNeedWidth() const {
  // 实测校准（规划 §3.3 ±10%）：只累加**当前仍可见**的组（隐藏项在
  // QBoxLayout::sizeHint 里被跳过），再加左右内边距。
  int need = 16;
  for (QWidget* group : {left_group_, readout_slot_, right_group_}) {
    if (group != nullptr && group->isVisible()) {
      need += group->sizeHint().width();
    }
  }
  return need;
}

QString TransportBar::TierStateForTest() const {
  const char* tier = "full";
  if (hide_first_last_) {
    tier = "bare";
  } else if (hide_ab_) {
    tier = "basic";
  } else if (hide_volume_) {
    tier = "no-volume";
  }
  // need 现算（构造期/首次 resize 前的缓存值恒为 0，不可信）。
  const int need = RetainedNeedWidth();
  return QStringLiteral(
             "tier=%1 w=%2 need=%3 volume=%4 ab=%5 speed=%6 first_last=%7 "
             "mark_snap=%8 readout=%9")
      .arg(QString::fromLatin1(tier))
      .arg(width())
      .arg(need)
      .arg(hide_volume_ ? 0 : 1)
      .arg(hide_ab_ ? 0 : 1)
      .arg(hide_speed_ ? 0 : 1)
      .arg(hide_first_last_ ? 0 : 1)
      .arg(hide_mark_snap_ ? 0 : 1)
      .arg(readout_px_, 0, 'f', 0);
}

void TransportBar::ShowSpeedMenu() {
  if (speed_button_ == nullptr) {
    return;
  }
  // 菜单点击时建（规划 §7.6：不预建菜单/对话框）。
  if (speed_menu_ == nullptr) {
    speed_menu_ = new QMenu(this);
    speed_menu_->setObjectName(QStringLiteral("v2SpeedMenu"));
    for (const double rate : lapian::core::kPlaybackRates) {
      const QString text = QString::number(rate, 'g', 3) + QStringLiteral("x");
      QAction* action = speed_menu_->addAction(text);
      action->setCheckable(true);
      connect(action, &QAction::triggered, this,
              [this, rate]() { emit speedSelected(rate); });
    }
  }
  const QString current = speed_button_->text();
  for (QAction* action : speed_menu_->actions()) {
    action->setChecked(action->text() == current);
  }
  speed_menu_->popup(
      speed_button_->mapToGlobal(QPoint(0, speed_button_->height() + 2)));
}

void TransportBar::BeginTimecodeEdit() {
  if (editing_timecode_ || timecode_ == nullptr || timecode_slot_ == nullptr) {
    return;
  }
  auto* label = qobject_cast<QLabel*>(timecode_);
  if (label == nullptr) {
    return;
  }
  if (readout_edit_ == nullptr) {
    readout_edit_ = new QLineEdit(timecode_slot_);
    readout_edit_->setObjectName(QStringLiteral("v2ReadoutEdit"));
    readout_edit_->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    readout_edit_->setFixedHeight(tokens_.input);
    readout_edit_->move(0, (timecode_slot_->height() - tokens_.input) / 2);
    readout_edit_->setToolTip(QStringLiteral("帧号（0 基）或 HH:MM:SS:FF"));
    readout_edit_->installEventFilter(this);
    readout_edit_->hide();
    ApplyReadoutFont(small_readout_);
  }
  if (label->text().startsWith(QStringLiteral("--"))) {
    return;  // 空态：没有可跳转的会话
  }
  readout_edit_->setText(label->text());
  readout_edit_->setFixedWidth(std::max(80, timecode_slot_->width()));
  editing_timecode_ = true;
  label->hide();
  readout_edit_->show();
  readout_edit_->setFocus(Qt::OtherFocusReason);
  readout_edit_->selectAll();
}

void TransportBar::FinishTimecodeEdit(bool commit) {
  if (!editing_timecode_ || readout_edit_ == nullptr) {
    return;
  }
  editing_timecode_ = false;
  const QString text = readout_edit_->text().trimmed();
  if (commit && !text.isEmpty() && commit_) {
    // 提交失败 = 非法输入/超出范围：静默回滚（标签文本没变过）。
    commit_(text);
  }
  readout_edit_->hide();
  if (timecode_ != nullptr) {
    timecode_->show();
  }
  readout_edit_->clearFocus();
}

bool TransportBar::eventFilter(QObject* watched, QEvent* event) {
  if (watched == timecode_ && event->type() == QEvent::MouseButtonRelease) {
    auto* mouse = static_cast<QMouseEvent*>(event);
    if (mouse->button() == Qt::LeftButton) {
      BeginTimecodeEdit();
      return true;
    }
  }
  if (readout_edit_ != nullptr && watched == readout_edit_) {
    if (event->type() == QEvent::ShortcutOverride) {
      auto* key = static_cast<QKeyEvent*>(event);
      // spec §3.7：输入框聚焦时全局快捷键必须让位（Esc 留给输入框取消）。
      if (key->key() != Qt::Key_Escape) {
        event->accept();
        return true;
      }
      return false;
    }
    if (event->type() == QEvent::KeyPress) {
      auto* key = static_cast<QKeyEvent*>(event);
      if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
        FinishTimecodeEdit(true);
        return true;
      }
      if (key->key() == Qt::Key_Escape) {
        FinishTimecodeEdit(false);
        return true;
      }
    }
    if (event->type() == QEvent::FocusOut && editing_timecode_) {
      // 失焦提交（点别处 = 确认输入）。
      FinishTimecodeEdit(true);
      return false;
    }
  }
  return QWidget::eventFilter(watched, event);
}
