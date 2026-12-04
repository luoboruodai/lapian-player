#include "app/report/ReportDialog.h"
#include "app/report/ReportTextEdit.h"

#include "app/report/ReportDraftDialog.h"
#include "app/report/ReportMaterials.h"
#include "app/ui/Glyph.h"
#include "app/ui/Theme.h"
#include "app/ui/Tokens.h"

#include <QCloseEvent>
#include <QDialog>
#include <QThread>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QTabBar>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>

namespace lapian::report {
namespace {
using namespace lapian::ui;

QString SuggestedName(QString title) {
  for (const QChar bad : QStringLiteral("/\\:*?\"<>|")) title.replace(bad, QLatin1Char('_'));
  return title + QStringLiteral(" — 拉片报告.pdf");
}

class ReportWindow final : public QDialog {
 public:
  explicit ReportWindow(ReportData data, std::function<void()> refresh)
      : QDialog(nullptr, Qt::Window), data_(std::move(data)), refresh_(std::move(refresh)) {
    setObjectName("reportDialog");
    setWindowTitle(data_.title + QStringLiteral(" — 拉片报告"));
    setWindowModality(Qt::NonModal);
    setAttribute(Qt::WA_DeleteOnClose);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    BuildHeader(root);
    view_ = new QTabBar(this);
    view_->setObjectName("reportViewTabs");
    view_->setAccessibleName(QStringLiteral("报告视图"));
    view_->setDrawBase(false);
    view_->setExpanding(false);
    view_->addTab(QStringLiteral("画面"));
    view_->addTab(QStringLiteral("报告"));
    root->addWidget(view_, 0, Qt::AlignLeft);
    split_ = new QSplitter(Qt::Horizontal, this);
    split_->setObjectName("reportWorkspace");
    split_->setHandleWidth(1);
    split_->setChildrenCollapsible(false);
    materials_ = CreateReportMaterials(data_, split_);
    inspector_ = BuildInspector();
    split_->insertWidget(0, inspector_);
    split_->addWidget(materials_);
    split_->setStretchFactor(0, 1);
    split_->setStretchFactor(1, 0);
    split_->setSizes({480, 540});
    root->addWidget(split_, 1);
    BuildFooter(root);
    connect(view_, &QTabBar::currentChanged, this, [this] { Arrange(); });
    connect(title_, &QLineEdit::textChanged, this, [this] {
      setWindowTitle(title_->text() + QStringLiteral(" — 拉片报告"));
      UpdateDirty();
    });
    for (auto* field : {credit_, purpose_})
      connect(field, &QLineEdit::textChanged, this, [this] { UpdateDirty(); });
    connect(analysis_, &QPlainTextEdit::textChanged, this, [this] { UpdateDirty(); });
    saved_fields_ = Fields();
    UpdateDirty();
    QSize available(1100, 780);
    if (auto* screen = QGuiApplication::primaryScreen())
      available = screen->availableGeometry().size() - QSize(44, 74);
    setMinimumSize(QSize(420, 400).boundedTo(available));
    resize(QSize(1080, 710).boundedTo(available));
    Arrange();
  }

  ~ReportWindow() override {
    if (export_worker_) export_worker_->wait();
  }

  void RefreshMaterials(ReportData data) {
    data_.imageDirectory = std::move(data.imageDirectory);
    data_.frames = std::move(data.frames);
    data_.samples = std::move(data.samples);
    data_.looks = std::move(data.looks);
    data_.source = std::move(data.source);
    data_.format = std::move(data.format);
    data_.film = std::move(data.film);
    spec_->setText(data_.format);
    UpdateReportMaterialView(materials_, data_);
  }

 protected:
  void resizeEvent(QResizeEvent* event) override {
    QDialog::resizeEvent(event);
    if (inspector_) Arrange();
  }
  void reject() override { close(); }
  void closeEvent(QCloseEvent* event) override {
    if (export_worker_) { event->ignore(); return; }
    if (allow_close_ || Fields() == saved_fields_) {
      event->accept();
      return;
    }
    event->ignore();
    if (question_) {
      question_->raise();
      return;
    }
    auto* question = new QMessageBox(QMessageBox::Question, QStringLiteral("关闭报告"),
                                     QStringLiteral("报告有尚未导出的更改。"), QMessageBox::NoButton, this);
    question_ = question;
    question->setObjectName("reportCloseQuestion");
    question->setAttribute(Qt::WA_DeleteOnClose);
    question->setWindowModality(Qt::WindowModal);
    auto* stay = question->addButton(QStringLiteral("继续编辑"), QMessageBox::RejectRole);
    auto* discard = question->addButton(QStringLiteral("放弃更改"), QMessageBox::DestructiveRole);
    question->setDefaultButton(stay);
    question->setEscapeButton(stay);
    connect(question, &QMessageBox::finished, this, [this, question, discard] {
      if (question->clickedButton() == discard) {
        allow_close_ = true;
        close();
      }
    });
    question->open();
  }

 private:
  void BuildHeader(QBoxLayout* root) {
    auto* header = new QWidget(this);
    header->setObjectName("reportHeader");
    SetStyledBackground(header);
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(16, 8, 16, 8);
    row->setSpacing(7);
    auto* icon = new QLabel(header);
    icon->setPixmap(GlyphPixmap(GlyphId::kReport, 16, QColor(kColorTextDim)));
    row->addWidget(icon);
    title_ = new QLineEdit(data_.title, header);
    title_->setObjectName("reportTitle");
    title_->setAccessibleName(QStringLiteral("片名"));
    title_->setFont(UiFont(13, QFont::DemiBold));
    title_->setMinimumWidth(45);
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title_->setCursorPosition(0);
    title_->setPlaceholderText(QStringLiteral("片名"));
    row->addWidget(title_, 1);
    spec_ = new QLabel(data_.format, header);
    spec_->setObjectName("reportSpec");
    spec_->setFont(UiFont(11));
    row->addWidget(spec_);
    refresh_button_ = new QToolButton(header);
    refresh_button_->setObjectName("reportRefreshMaterials");
    refresh_button_->setText(QStringLiteral("刷新"));
    refresh_button_->setToolTip(QStringLiteral("更新这部影片的标记与截图"));
    refresh_button_->setAccessibleName(QStringLiteral("刷新素材"));
    refresh_button_->setIcon(QIcon(GlyphPixmap(GlyphId::kLoop, 15, QColor(kColorTextDim))));
    refresh_button_->setVisible(bool(refresh_));
    refresh_button_->setAutoRaise(true);
    refresh_button_->setCursor(Qt::PointingHandCursor);
    connect(refresh_button_, &QToolButton::clicked, this, [this] {
      if (refresh_) refresh_();
    });
    row->addWidget(refresh_button_);
    auto* draft = new QPushButton(QStringLiteral("AI 起草"), header);
    draft->setObjectName("reportAiDraft");
    draft->setAutoDefault(false);
    draft->setIcon(QIcon(GlyphPixmap(GlyphId::kPencil, 15, QColor(kColorTextDim))));
    draft->setIconSize({15, 15});
    draft->setFont(UiFont(12));
    draft->setCursor(Qt::PointingHandCursor);
    row->addWidget(draft);
    connect(draft, &QPushButton::clicked, this, [this] {
      if (!draft_)
        draft_ = CreateReportDraftDialog([this] { return EditedData(); },
                                         [this](const QString& text) { Adopt(text); }, this);
      if (draft_->isMinimized())
        draft_->showNormal();
      else
        draft_->show();
      draft_->raise();
      draft_->activateWindow();
    });
    auto* save = export_button_ = new QPushButton(QStringLiteral("导出 PDF…"), header);
    save->setObjectName("reportExport");
    save->setAutoDefault(false);
    save->setIcon(QIcon(GlyphPixmap(GlyphId::kExport, 14, QColor(kColorAppBg))));
    save->setIconSize({14, 14});
    save->setFont(UiFont(12));
    save->setCursor(Qt::PointingHandCursor);
    row->addWidget(save);
    connect(save, &QPushButton::clicked, this, [this] { Export(); });
    root->addWidget(header);
  }
  QWidget* BuildInspector() {
    auto* panel = new QWidget(split_);
    panel->setObjectName("reportInspector");
    panel->setMinimumWidth(275);
    SetStyledBackground(panel);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    inspector_tabs_ = new QTabBar(panel);
    inspector_tabs_->setObjectName("reportInspectorTabs");
    inspector_tabs_->setAccessibleName(QStringLiteral("报告检查器"));
    inspector_tabs_->setDrawBase(false);
    inspector_tabs_->setExpanding(false);
    inspector_tabs_->addTab(QStringLiteral("分析正文"));
    inspector_tabs_->addTab(QStringLiteral("影片资料"));
    layout->addWidget(inspector_tabs_, 0, Qt::AlignLeft);
    auto* pages = new QStackedWidget(panel);
    pages->setObjectName("reportInspectorPages");
    analysis_ = new ReportTextEdit(pages);
    analysis_->setObjectName("reportAnalysis");
    analysis_->setAccessibleName(QStringLiteral("分析正文"));
    analysis_->setFont(UiFont(14));
    analysis_->document()->setDocumentMargin(8);
    analysis_->setFrameShape(QFrame::NoFrame);
    analysis_->setReportText(data_.analysis);
    analysis_->document()->clearUndoRedoStacks();
    analysis_->setMinimumHeight(80);
    analysis_->setPlaceholderText(QStringLiteral("写下镜头分析"));
    pages->addWidget(analysis_);
    auto* scroll = new QScrollArea(pages);
    scroll->setObjectName("reportDetailsScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    auto* details = new QWidget(scroll);
    details->setObjectName("reportDetails");
    auto* form = new QFormLayout(details);
    form->setContentsMargins(14, 14, 14, 14);
    form->setSpacing(8);
    form->setRowWrapPolicy(QFormLayout::WrapAllRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto field = [&](const QString& label, const char* id, const QString& text) {
      auto* input = new QLineEdit(text, details);
      input->setObjectName(id);
      input->setAccessibleName(label);
      input->setPlaceholderText(QStringLiteral("选填"));
      input->setMinimumWidth(40);
      input->setFont(UiFont(13));
      input->setCursorPosition(0);
      form->addRow(label, input);
      return input;
    };
    credit_ = field(QStringLiteral("作者 / 组织"), "reportCredit", data_.credit);
    purpose_ = field(QStringLiteral("创作目的"), "reportPurpose", data_.purpose);
    scroll->setWidget(details);
    pages->addWidget(scroll);
    layout->addWidget(pages, 1);
    connect(inspector_tabs_, &QTabBar::currentChanged, pages, &QStackedWidget::setCurrentIndex);
    return panel;
  }
  void BuildFooter(QBoxLayout* root) {
    auto* footer = new QWidget(this);
    footer->setObjectName("reportFooter");
    SetStyledBackground(footer);
    auto* row = new QHBoxLayout(footer);
    row->setContentsMargins(10, 4, 10, 4);
    row->setSpacing(8);
    filename_ = new QLabel(footer);
    filename_->setObjectName("reportFilename");
    filename_->setFont(UiFont(11));
    filename_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(filename_, 1);
    status_ = new QLabel(footer);
    status_->setObjectName("reportStatus");
    status_->setFont(UiFont(10));
    row->addWidget(status_);
    auto* close = new QPushButton(QStringLiteral("关闭"), footer);
    close->setObjectName("reportClose");
    close->setAutoDefault(false);
    close->setFont(UiFont(11));
    row->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QWidget::close);
    root->addWidget(footer);
  }
  void Arrange() {
    const bool compact = width() < 800;
    view_->setVisible(compact);
    spec_->setVisible(!compact && !data_.format.isEmpty());
    refresh_button_->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    materials_->setVisible(!compact || view_->currentIndex() == 0);
    inspector_->setVisible(!compact || view_->currentIndex() == 1);
    UpdateFilename();
  }
  QStringList Fields() const {
    return {title_->text(), credit_->text(), purpose_->text(), analysis_->reportText()};
  }
  ReportData EditedData() const {
    auto data = data_;
    data.title = title_->text().trimmed();
    data.credit = credit_->text().trimmed();
    data.purpose = purpose_->text().trimmed();
    data.analysis = analysis_->reportText().trimmed();
    return data;
  }
  void Adopt(const QString& text) {
    if (text == analysis_->reportText()) return;
    analysis_->setReportText(text);
    inspector_tabs_->setCurrentIndex(0);
    if (width() < 800) view_->setCurrentIndex(1);
    analysis_->setFocus();
  }
  void UpdateDirty() {
    const bool dirty = Fields() != saved_fields_;
    status_->setText(export_worker_ ? QStringLiteral("正在导出")
                     : dirty       ? QStringLiteral("未导出")
                     : exported_ ? QStringLiteral("已导出")
                                 : QStringLiteral("草稿"));
    status_->setProperty("saved", !dirty && exported_);
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
    UpdateFilename();
  }
  void UpdateFilename() {
    if (!filename_) return;
    const QString name = SuggestedName(title_->text().trimmed());
    filename_->setText(filename_->fontMetrics().elidedText(name, Qt::ElideMiddle, qMax(40, width() - 165)));
    filename_->setToolTip(name);
  }
  void Export() {
    if (export_worker_) return;
    const auto report = EditedData();
    if (report.title.isEmpty()) {
      view_->setCurrentIndex(1);
      title_->setFocus();
      return;
    }
    if (picker_) {
      picker_->raise();
      return;
    }
    auto* picker = new QFileDialog(this, QStringLiteral("导出拉片报告"));
    picker_ = picker;
    picker->setObjectName("reportPdfPicker");
    picker->setAttribute(Qt::WA_DeleteOnClose);
    picker->setWindowModality(Qt::WindowModal);
    picker->setAcceptMode(QFileDialog::AcceptSave);
    picker->setNameFilter(QStringLiteral("PDF (*.pdf)"));
    picker->setDefaultSuffix(QStringLiteral("pdf"));
    picker->selectFile(SuggestedName(report.title));
    const auto fields = Fields();
    connect(picker, &QFileDialog::accepted, this, [this, picker, report, fields] {
      if (picker->selectedFiles().isEmpty()) return;
      const auto path = picker->selectedFiles().first();
      auto error = std::make_shared<QString>();
      export_worker_.reset(QThread::create([report, path, error] {
        if (!WriteReportPdf(report, path, error.get()) && error->isEmpty())
          *error = QStringLiteral("无法写入 PDF 文件。");
      }));
      export_button_->setEnabled(false);
      UpdateDirty();
      connect(export_worker_.get(), &QThread::finished, this, [this, error, path, fields] {
        export_worker_->wait();
        export_worker_.reset();
        export_button_->setEnabled(true);
        if (!error->isEmpty()) {
          UpdateDirty();
          auto* message = new QMessageBox(QMessageBox::Warning, tr("导出失败"), *error, QMessageBox::Ok, this);
          message->setAttribute(Qt::WA_DeleteOnClose);
          message->setWindowModality(Qt::WindowModal);
          message->open();
          return;
        }
        saved_fields_ = fields;
        exported_ = true;
        UpdateDirty();
        filename_->setText(QFileInfo(path).fileName());
        filename_->setToolTip(path);
      });
      export_worker_->start();
    });
    picker->open();
  }

  ReportData data_;
  std::function<void()> refresh_;
  QStringList saved_fields_;
  bool allow_close_ = false;
  bool exported_ = false;
  QPointer<QMessageBox> question_;
  QPointer<QFileDialog> picker_;
  std::unique_ptr<QThread> export_worker_;
  QPushButton* export_button_ = nullptr;
  QPointer<QDialog> draft_;
  QTabBar *view_ = nullptr, *inspector_tabs_ = nullptr;
  QSplitter* split_ = nullptr;
  QWidget *materials_ = nullptr, *inspector_ = nullptr;
  QToolButton* refresh_button_ = nullptr;
  QLabel *spec_ = nullptr, *status_ = nullptr, *filename_ = nullptr;
  QLineEdit *title_ = nullptr, *credit_ = nullptr, *purpose_ = nullptr;
  ReportTextEdit* analysis_ = nullptr;
};
}  // namespace

QDialog* CreateReportWindow(ReportData data, std::function<void()> refresh) {
  return new ReportWindow(std::move(data), std::move(refresh));
}
void UpdateReportMaterials(QDialog* window, ReportData data) {
  if (auto* report = dynamic_cast<ReportWindow*>(window)) report->RefreshMaterials(std::move(data));
}
}  // namespace lapian::report
