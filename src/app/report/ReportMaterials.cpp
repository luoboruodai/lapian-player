#include "app/report/ReportMaterials.h"

#include "app/ui/Glyph.h"
#include "app/ui/Theme.h"
#include "app/ui/Tokens.h"

#include <QCache>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPlainTextEdit>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace lapian::report {
namespace {
using namespace lapian::ui;
enum ItemRole { Title = Qt::UserRole, Timecode, ImagePath, FrameNumber };

QImage ReadImage(const QString& path, QSize limit) {
  if (path.isEmpty()) return {};
  QImageReader reader(path);
  reader.setAutoTransform(true);
  const QSize size = reader.size();
  if (size.isValid() && (size.width() > limit.width() || size.height() > limit.height()))
    reader.setScaledSize(size.scaled(limit, Qt::KeepAspectRatio));
  return reader.read();
}

class FilmstripFrames final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {142, 102}; }
  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    painter->save();
    const QRect item = option.rect.adjusted(1, 2, -1, -2);
    const bool selected = option.state.testFlag(QStyle::State_Selected);
    const bool hover = option.state.testFlag(QStyle::State_MouseOver);
    painter->fillRect(item, QColor(selected ? kColorAccentOnBg : hover ? kColorSurface3 : kColorSurface2));
    const QRect box(item.left() + 5, item.top() + 5, item.width() - 10, 64);
    painter->fillRect(box, QColor(kColorAppBg));
    const QString path = index.data(ImagePath).toString();
    if (!path.isEmpty()) {
      auto* image = cache_.object(path);
      if (!image) {
        image = new QImage(ReadImage(path, {280, 160}));
        cache_.insert(path, image);
      }
      if (!image->isNull()) {
        QRect target({}, image->size().scaled(box.size(), Qt::KeepAspectRatio));
        target.moveCenter(box.center());
        painter->setRenderHint(QPainter::SmoothPixmapTransform);
        painter->drawImage(target, *image);
      }
    }
    painter->setFont(MonoFont(10));
    painter->setPen(QColor(selected ? kColorAccent : kColorTextDim));
    painter->drawText(QRect(item.left() + 6, item.top() + 72, 43, 17), Qt::AlignVCenter,
                      QStringLiteral("f%1").arg(index.data(FrameNumber).toLongLong()));
    painter->drawText(QRect(item.left() + 46, item.top() + 72, item.width() - 52, 17),
                      Qt::AlignVCenter | Qt::AlignRight, index.data(Timecode).toString());
    if (selected || option.state.testFlag(QStyle::State_HasFocus)) {
      painter->setBrush(Qt::NoBrush);
      painter->setPen(QColor(selected ? kColorAccentOnBorder : kColorBorderStrong));
      painter->drawRect(item.adjusted(0, 0, -1, -1));
    }
    painter->restore();
  }

 private:
  mutable QCache<QString, QImage> cache_{64};
};

class FramePreview final : public QWidget {
 public:
  explicit FramePreview(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMinimumHeight(100);
  }
  QSize sizeHint() const override { return {620, 350}; }
  void Show(const QString& path, const QString& empty) {
    image_ = ReadImage(path, {1800, 1200});
    empty_ = empty;
    update();
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(kColorAppBg));
    if (image_.isNull()) {
      painter.setFont(UiFont(12));
      painter.setPen(QColor(kColorTextDim));
      painter.drawText(rect(), Qt::AlignCenter, empty_);
      return;
    }
    QRect target({}, image_.size().scaled(size(), Qt::KeepAspectRatio));
    target.moveCenter(rect().center());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(target, image_);
  }

 private:
  QImage image_;
  QString empty_;
};

class Materials final : public QWidget {
 public:
  Materials(const ReportData& data, QWidget* parent)
      : QWidget(parent), records_(data.frames), samples_(data.samples) {
    setObjectName("reportRail");
    SetStyledBackground(this);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    preview_ = new FramePreview(this);
    preview_->setObjectName("reportFramePreview");
    layout->addWidget(preview_, 1);
    auto* readout = new QWidget(this);
    readout->setObjectName("reportFrameReadout");
    SetStyledBackground(readout);
    auto* caption = new QHBoxLayout(readout);
    caption->setContentsMargins(12, 6, 9, 6);
    caption->setSpacing(9);
    tc_ = new QLabel(this);
    tc_->setObjectName("reportFrameTimecode");
    tc_->setFont(MonoFont(17, QFont::DemiBold));
    caption->addWidget(tc_);
    frame_ = new QLabel(this);
    frame_->setObjectName("reportFrameNumber");
    frame_->setFont(MonoFont(11));
    caption->addWidget(frame_);
    name_ = new QLabel(this);
    name_->setObjectName("reportFrameName");
    name_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    caption->addWidget(name_, 1);
    position_ = new QLabel(this);
    position_->setObjectName("reportFrameIndex");
    position_->setFont(MonoFont(11));
    caption->addWidget(position_);
    previous_ = Arrow(GlyphId::kChevronLeft, QStringLiteral("上一张截图"));
    next_ = Arrow(GlyphId::kChevronRight, QStringLiteral("下一张截图"));
    caption->addWidget(previous_);
    caption->addWidget(next_);
    layout->addWidget(readout);
    note_ = new QPlainTextEdit(this);
    note_->setObjectName("reportFrameNote");
    note_->setReadOnly(true);
    note_->setFrameStyle(QFrame::NoFrame);
    note_->setFont(UiFont(12));
    note_->setMaximumHeight(45);
    note_->setMinimumHeight(30);
    layout->addWidget(note_);
    tabs_ = new QTabBar(this);
    tabs_->setObjectName("reportSourceTabs");
    tabs_->setAccessibleName(QStringLiteral("画面来源"));
    tabs_->setDrawBase(false);
    tabs_->setExpanding(false);
    tabs_->addTab(QString());
    tabs_->addTab(QString());
    layout->addWidget(tabs_, 0, Qt::AlignLeft);
    list_ = new QListWidget(this);
    list_->setObjectName("reportMaterials");
    list_->setAccessibleName(QStringLiteral("参考画面胶片条"));
    list_->setFrameStyle(QFrame::NoFrame);
    list_->setUniformItemSizes(true);
    list_->setViewMode(QListView::IconMode);
    list_->setFlow(QListView::LeftToRight);
    list_->setMovement(QListView::Static);
    list_->setResizeMode(QListView::Adjust);
    list_->setWrapping(false);
    list_->setSpacing(4);
    list_->setGridSize({146, 104});
    list_->setFixedHeight(118);
    list_->setMouseTracking(true);
    list_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    list_->setItemDelegate(new FilmstripFrames(list_));
    layout->addWidget(list_);
    connect(tabs_, &QTabBar::currentChanged, this, [this] { Populate(); });
    connect(list_, &QListWidget::currentRowChanged, this, [this] {
      image_index_ = 0;
      UpdatePreview();
    });
    connect(previous_, &QToolButton::clicked, this, [this] {
      --image_index_;
      UpdatePreview();
    });
    connect(next_, &QToolButton::clicked, this, [this] {
      ++image_index_;
      UpdatePreview();
    });
    UpdateCounts();
    if (records_.isEmpty() && !samples_.isEmpty())
      tabs_->setCurrentIndex(1);
    else
      Populate();
  }
  void Update(const ReportData& data) {
    const int old = list_->currentRow();
    const qint64 frame = old >= 0 && old < Group().size() ? Group()[old].frame : -1;
    records_ = data.frames;
    samples_ = data.samples;
    UpdateCounts();
    Populate();
    for (int i = 0; i < Group().size(); ++i) {
      if (Group()[i].frame == frame) {
        list_->setCurrentRow(i);
        break;
      }
    }
  }

 private:
  QToolButton* Arrow(GlyphId glyph, const QString& name) {
    auto* button = new QToolButton(this);
    BindGlyph(button, glyph, QColor(kColorTextDim), QColor(kColorAccent), 12);
    button->setFixedSize(23, 22);
    button->setAccessibleName(name);
    button->setToolTip(name);
    return button;
  }
  const QVector<ReportFrame>& Group() const { return tabs_->currentIndex() == 0 ? records_ : samples_; }
  void UpdateCounts() {
    tabs_->setTabText(0, QStringLiteral("标记与截图  %1").arg(records_.size()));
    tabs_->setTabText(1, QStringLiteral("取样  %1").arg(samples_.size()));
  }
  void Populate() {
    list_->clear();
    for (const auto& frame : Group()) {
      const QString title = frame.label.isEmpty()
                                ? (frame.marked ? QStringLiteral("标记") : QStringLiteral("截图"))
                                : frame.label;
      const QString description =
          QStringLiteral("%1  %2  帧 %3").arg(title, frame.timecode).arg(frame.frame);
      auto* item = new QListWidgetItem(description, list_);
      item->setData(Title, title);
      item->setData(Timecode, frame.timecode);
      item->setData(ImagePath, frame.images.value(0));
      item->setData(FrameNumber, frame.frame);
      item->setToolTip(description);
    }
    if (list_->count())
      list_->setCurrentRow(0);
    else
      UpdatePreview();
  }
  void UpdatePreview() {
    const int row = list_->currentRow();
    const auto& group = Group();
    const ReportFrame* selected = row >= 0 && row < group.size() ? &group[row] : nullptr;
    const int count = selected ? selected->images.size() : 0;
    preview_->Show(selected ? selected->images.value(image_index_) : QString(),
                   !selected ? (tabs_->currentIndex() == 0 ? QStringLiteral("暂无标记或截图")
                                                           : QStringLiteral("暂无取样画面"))
                             : QStringLiteral("画面不可用"));
    tc_->setText(selected ? selected->timecode : QStringLiteral("—"));
    frame_->setText(selected ? QStringLiteral("f%1").arg(selected->frame) : QString());
    name_->setText(selected ? selected->label : QString());
    name_->setToolTip(selected ? selected->label : QString());
    position_->setText(count > 1 ? QStringLiteral("%1 / %2").arg(image_index_ + 1).arg(count) : QString());
    previous_->setVisible(count > 1);
    next_->setVisible(count > 1);
    previous_->setEnabled(image_index_ > 0);
    next_->setEnabled(image_index_ + 1 < count);
    note_->setPlainText(selected ? selected->note : QString());
    note_->setVisible(selected && !selected->note.trimmed().isEmpty());
    preview_->setToolTip(
        selected ? QStringLiteral("%1 · 帧 %2").arg(selected->timecode).arg(selected->frame) : QString());
  }
  QVector<ReportFrame> records_, samples_;
  int image_index_ = 0;
  FramePreview* preview_;
  QLabel *tc_, *frame_, *name_, *position_;
  QPlainTextEdit* note_;
  QTabBar* tabs_;
  QListWidget* list_;
  QToolButton *previous_, *next_;
};
}  // namespace

QWidget* CreateReportMaterials(const ReportData& data, QWidget* parent) {
  return new Materials(data, parent);
}
void UpdateReportMaterialView(QWidget* materials, const ReportData& data) {
  if (auto* view = dynamic_cast<Materials*>(materials)) view->Update(data);
}
}  // namespace lapian::report
