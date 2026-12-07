#include "app/report/ReportDraftDialog.h"
#include "app/report/ReportTextEdit.h"
#include "app/report/ReportAi.h"
#include "app/report/ReportCredentials.h"
#include "app/report/ReportModels.h"
#include "app/ui/Glyph.h"
#include "app/ui/Theme.h"
#include "app/ui/Tokens.h"

#include "app/report/ReportVideo.h"

#include <QComboBox>
#include <QDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QSet>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace lapian::report {
namespace {
using namespace lapian::ui;
enum ModelRole { ModelId = Qt::UserRole, ChosenModel, ModelDetail };
enum class MediaChoice { CompactFrames = 0, AllFrames = 1, SampledFrames = 2, VideoProxy = 3 };

class ChevronCombo final : public QComboBox {
 public:
  using QComboBox::QComboBox;

 protected:
  void paintEvent(QPaintEvent* event) override {
    QComboBox::paintEvent(event);
    QPainter painter(this);
    painter.drawPixmap(QRect(width() - 25, (height() - 14) / 2, 14, 14),
                       GlyphPixmap(GlyphId::kChevronDown, 14,
                                   Color(isEnabled() ? kColorTextDim : kColorBorderStrong)));
  }
};

class ModelChoices final : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override {
    const bool subtitle = !index.data(ModelDetail).toString().isEmpty();
    return {250, subtitle ? 49 : 36};
  }
  void paint(QPainter* painter, const QStyleOptionViewItem& option,
             const QModelIndex& index) const override {
    painter->save();
    const QRect row = option.rect;
    const bool hover = option.state.testFlag(QStyle::State_Selected);
    painter->fillRect(row, Color(hover ? kColorAccentOnBg : kColorSurface2));
    const QString title = index.data().toString();
    const QString detail = index.data(ModelDetail).toString();
    const bool subtitle = !detail.isEmpty();
    const int endSpace = 32;
    painter->setFont(UiFont(13));
    painter->setPen(Color(kColorText));
    painter->drawText(
        QRect(row.left() + 12, row.top() + (subtitle ? 5 : 0), row.width() - endSpace - 12,
              subtitle ? 21 : row.height()),
        Qt::AlignVCenter,
        painter->fontMetrics().elidedText(title, Qt::ElideRight, row.width() - endSpace - 12));
    if (subtitle) {
      painter->setFont(UiFont(10));
      painter->setPen(Color(kColorTextDim));
      painter->drawText(QRect(row.left() + 12, row.top() + 26, row.width() - 44, 17), Qt::AlignVCenter,
                        painter->fontMetrics().elidedText(detail, Qt::ElideRight, row.width() - 44));
    }
    if (index.data(ChosenModel).toBool())
      painter->drawPixmap(QRect(row.right() - 24, row.center().y() - 7, 14, 14),
                          GlyphPixmap(GlyphId::kCheck, 14, Color(kColorAccent)));
    painter->restore();
  }
};

class DraftDialog final : public QDialog {
 public:
  DraftDialog(std::function<ReportData()> source, std::function<void(const QString&)> adopt,
              QWidget* parent)
      : QDialog(parent, Qt::Dialog | Qt::WindowTitleHint | Qt::WindowCloseButtonHint),
        source_(std::move(source)),
        adopt_(std::move(adopt)),
        ai_(this),
        catalog_(this) {
    setObjectName("reportDraftDialog");
    setWindowTitle(QStringLiteral("AI 起草"));
    setWindowModality(Qt::NonModal);
    setMinimumSize(360, 200);
    setFont(UiFont(12));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    BuildHeader(root);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("reportDraftScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    page_ = new QWidget(scroll);
    page_->setObjectName("reportDraftPage");
    auto* content = new QVBoxLayout(page_);
    content->setContentsMargins(20, 12, 20, 12);
    content->setSpacing(9);
    BuildConnection(content);
    BuildModelChoice(content);
    status_ = new QLabel(page_);
    status_->setObjectName("reportDraftStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    status_->hide();
    content->addWidget(status_);
    disclosure_ = new QLabel(page_);
    disclosure_->setObjectName("reportDraftDisclosure");
    disclosure_->setTextFormat(Qt::PlainText);
    disclosure_->setWordWrap(true);
    content->addWidget(disclosure_);
    result_ = new ReportTextEdit(page_);
    result_->setObjectName("reportDraftText");
    result_->setAccessibleName(QStringLiteral("待审阅的 AI 草稿"));
    result_->setMinimumHeight(160);
    result_->setFont(UiFont(13));
    result_->hide();
    content->addWidget(result_, 1);
    content->addStretch(0);
    scroll->setWidget(page_);
    root->addWidget(scroll, 1);
    BuildFooter(root);
    WireConnections();
    Instances().insert(this);

    const QString stored = prefs_.value("report/provider", OfficialReportEndpoint()).toString();
    for (int i = 0; i < ReportServices().size(); ++i)
      if (ReportServices()[i].base == stored) provider_->setCurrentIndex(i);
    SelectProvider();
    prefs_.setValue("report/source", QStringLiteral("api"));
    available_ = QSize(900, 720);
    if (auto* screen = parent ? parent->screen() : QGuiApplication::primaryScreen())
      available_ = screen->availableGeometry().size() - QSize(40, 70);
    resize(QSize(536, 280).boundedTo(available_));
    UpdateControls();
  }
  ~DraftDialog() override { Instances().remove(this); }

 private:
  static QSet<DraftDialog*>& Instances() {
    static QSet<DraftDialog*> dialogs;
    return dialogs;
  }
  const ServicePreset& Preset() const { return ReportServices().at(provider_->currentIndex()); }
  bool Custom() const { return Preset().service == ModelService::Custom; }
  QString Account() const {
    return ProviderCredentialAccount(Custom() ? endpoint_->text() : Preset().base, Custom());
  }
  bool OfficialEndpoint() const {
    QUrl chat;
    return ResolveReportAiEndpoint(endpoint_->text(), &chat, nullptr) && IsOfficialReportEndpoint(chat);
  }
  bool Generating() const {
    return ai_.busy();
  }
  QString ModelPreferenceKey() const {
    return QStringLiteral("report/models/%1").arg(QString::fromLatin1(QUrl::toPercentEncoding(Account())));
  }
  QString PreferredModel() const {
    QString preferred = prefs_.value(ModelPreferenceKey()).toString();
    if (preferred.isEmpty() && prefs_.value("report/provider", OfficialReportEndpoint()).toString() == Preset().base &&
        (!Custom() || prefs_.value("report/customBase").toString() == endpoint_->text().trimmed()))
      preferred = prefs_.value("report/model").toString();
    return preferred;
  }
  QString SelectedModel() const {
    return model_->isEditable() ? model_->currentText().trimmed() : model_->currentData(ModelId).toString();
  }
  void BuildHeader(QBoxLayout* root) {
    header_ = new QWidget(this);
    header_->setObjectName("draftToolbar");
    SetStyledBackground(header_);
    auto* row = new QHBoxLayout(header_);
    row->setContentsMargins(20, 9, 20, 9);
    title_ = new QLabel(QStringLiteral("模型设置"), header_);
    title_->setFont(UiFont(15, QFont::DemiBold));
    row->addWidget(title_);
    row->addStretch();
    badge_ = new QLabel(header_);
    badge_->setObjectName("draftBadge");
    badge_->setAlignment(Qt::AlignCenter);
    badge_->setMinimumWidth(
        badge_->fontMetrics().horizontalAdvance(QStringLiteral("手动填写模型")) + 18);
    row->addWidget(badge_);
    root->addWidget(header_);
  }
  void BuildConnection(QVBoxLayout* content) {
    api_panel_ = new QWidget(page_);
    api_panel_->setObjectName("reportDraftConnection");
    auto* api = new QVBoxLayout(api_panel_);
    api->setContentsMargins(0, 0, 0, 0);
    api->setSpacing(6);
    auto* providerLabel = new QLabel(QStringLiteral("服务商"), api_panel_);
    api->addWidget(providerLabel);
    provider_ = new ChevronCombo(api_panel_);
    provider_->setObjectName("reportDraftProvider");
    provider_->setAccessibleName(QStringLiteral("服务商"));
    for (const auto& preset : ReportServices())
      provider_->addItem(preset.label, static_cast<int>(preset.service));
    provider_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    provider_->setMinimumWidth(40);
    api->addWidget(provider_);
    endpointLabel_ = new QLabel(QStringLiteral("接口地址"), api_panel_);
    api->addWidget(endpointLabel_);
    endpoint_ = new QLineEdit(api_panel_);
    endpoint_->setObjectName("reportDraftEndpoint");
    endpoint_->setAccessibleName(QStringLiteral("接口地址"));
    endpoint_->setPlaceholderText(QStringLiteral("https://…/v1"));
    endpoint_->setMinimumWidth(30);
    api->addWidget(endpoint_);
    keyLabel_ = new QLabel(QStringLiteral("API Key"), api_panel_);
    keyLabel_->setObjectName("reportDraftKeyLabel");
    api->addWidget(keyLabel_);
    key_ = new QLineEdit(api_panel_);
    key_->setObjectName("reportDraftKey");
    key_->setEchoMode(QLineEdit::Password);
    key_->setAccessibleName(QStringLiteral("API Key"));
    key_->setMinimumWidth(30);
    api->addWidget(key_);
    connect_ = Button(QStringLiteral("连接"), "reportDraftConnect");
    clear_ = Button(QStringLiteral("清除配置"), "reportDraftClearConfig");
    api->addWidget(clear_, 0, Qt::AlignRight);
    content->addWidget(api_panel_);
  }
  void BuildModelChoice(QVBoxLayout* content) {
    model_panel_ = new QWidget(page_);
    model_panel_->setObjectName("reportDraftModelPanel");
    auto* section = new QVBoxLayout(model_panel_);
    section->setContentsMargins(0, 0, 0, 0);
    section->setSpacing(8);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(5);
    auto* label = new QLabel(QStringLiteral("选择模型"), model_panel_);
    label->setObjectName("reportDraftModelLabel");
    label->setFont(UiFont(13, QFont::DemiBold));
    row->addWidget(label);
    row->addStretch();
    refresh_ = Button(QStringLiteral("刷新"), "reportDraftRefreshModels");
    reconfigure_ = Button(QStringLiteral("更改连接"), "reportDraftReconfigure");
    clear_connected_ = Button(QStringLiteral("清除配置"), "reportDraftClearConnected");
    row->addWidget(refresh_);
    row->addWidget(reconfigure_);
    row->addWidget(clear_connected_);
    section->addLayout(row);
    model_ = new ChevronCombo(model_panel_);
    model_->setObjectName("reportDraftModel");
    model_->setAccessibleName(QStringLiteral("选择模型"));
    model_->setMinimumWidth(50);
    model_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    model_->setMinimumContentsLength(14);
    model_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    model_->setMaxVisibleItems(10);
    auto* choices = new QListView(model_);
    choices->setObjectName("reportDraftModelMenu");
    choices->setItemDelegate(new ModelChoices(choices));
    choices->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    choices->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    model_->setView(choices);
    model_->setFont(UiFont(14, QFont::DemiBold));
    section->addWidget(model_);
    media_ = new ChevronCombo(model_panel_);
    media_->setObjectName("reportDraftMedia");
    media_->setAccessibleName(QStringLiteral("发送素材"));
    media_->addItem(QStringLiteral("整片高密度逐帧（紧凑压缩，省批次）"), static_cast<int>(MediaChoice::CompactFrames));
    media_->addItem(QStringLiteral("整片高清逐帧与全部标记、截图"), static_cast<int>(MediaChoice::AllFrames));
    media_->addItem(QStringLiteral("关键帧取样"), static_cast<int>(MediaChoice::SampledFrames));
    section->addWidget(media_);
    content->addWidget(model_panel_);
  }
  void BuildFooter(QBoxLayout* root) {
    progress_ = new QProgressBar(this);
    progress_->setObjectName("reportDraftProgress");
    progress_->setTextVisible(false);
    progress_->setRange(0, 100);
    progress_->setValue(0);
    progress_->setFixedHeight(3);
    progress_->setProperty("idle", true);
    root->addWidget(progress_);
    footer_ = new QWidget(this);
    footer_->setObjectName("draftFooter");
    SetStyledBackground(footer_);
    auto* actions = new QHBoxLayout(footer_);
    actions->setContentsMargins(13, 7, 13, 7);
    actions->setSpacing(7);
    back_ = Button(QStringLiteral("返回报告"), "reportDraftBack");
    generate_ = Button(QStringLiteral("生成草稿"), "reportDraftGenerate");
    stop_ = Button(QStringLiteral("停止"), "reportDraftStop");
    use_ = Button(QStringLiteral("采用草稿"), "reportDraftUse");
    const int primary_w =
        std::max({84, generate_->fontMetrics().horizontalAdvance(QStringLiteral("重新生成")) + 26,
                  connect_->fontMetrics().horizontalAdvance(QStringLiteral("连接中…")) + 26,
                  stop_->fontMetrics().horizontalAdvance(QStringLiteral("停止")) + 26});
    connect_->setMinimumWidth(primary_w);
    generate_->setMinimumWidth(primary_w);
    stop_->setMinimumWidth(primary_w);
    actions->addWidget(back_);
    actions->addStretch();
    actions->addWidget(stop_);
    actions->addWidget(connect_);
    actions->addWidget(generate_);
    actions->addWidget(use_);
    root->addWidget(footer_);
  }
  void WireConnections() {
    connect(provider_, &QComboBox::currentIndexChanged, this, [this] { SelectProvider(); });
    connect(endpoint_, &QLineEdit::textEdited, this, [this] {
      key_->clear();
      RefreshSavedState();
    });
    connect(endpoint_, &QLineEdit::textChanged, this, [this] { ResetApi(); });
    connect(key_, &QLineEdit::textChanged, this, [this] { ResetApi(); });
    connect(connect_, &QPushButton::clicked, this, [this] { ConnectProvider(); });
    connect(refresh_, &QPushButton::clicked, this, [this] { ConnectProvider(); });
    connect(reconfigure_, &QPushButton::clicked, this, [this] { ResetApi(); });
    connect(clear_, &QPushButton::clicked, this, [this] { ClearSelectedConfig(); });
    connect(clear_connected_, &QPushButton::clicked, this, [this] { ClearSelectedConfig(); });
    connect(model_, &QComboBox::currentIndexChanged, this, [this] { SelectModel(); });
    connect(model_, &QComboBox::currentTextChanged, this, [this] {
      if (model_->isEditable()) SelectModel();
    });
    connect(&catalog_, &ReportModels::loaded, this, [this](const QStringList& ids) {
      connecting_ = false;
      const QString preferred = PreferredModel();
      {
        QSignalBlocker block(model_);
        int best = -1;
        int rank = -1;
        for (const auto& id : ids) {
          const auto support = catalog_.Images(id);
          const QString title = catalog_.DisplayName(id);
          const QString capability = support == ImageSupport::Supported ? QStringLiteral("支持图片") :
              support == ImageSupport::Unsupported ? QStringLiteral("不支持图文起草") : QStringLiteral("图片能力未标注");
          const int row = model_->count();
          model_->addItem(title, id);
          model_->setItemData(row,title == id ? capability : id + "    " + capability,ModelDetail);
          const int score = support == ImageSupport::Supported ? 2 : support == ImageSupport::Unreported ? 1 : 0;
          if (score > rank) { rank = score; best = row; }
        }
        int index = model_->findData(preferred, ModelId);
        if (index < 0) index = model_->findData(DefaultReportModel(), ModelId);
        model_->setCurrentIndex(index < 0 ? best : index);
      }
      connected_ = true;
      manual_ = false;
      prefs_.setValue("report/provider", Preset().base);
      if (Custom()) prefs_.setValue("report/customBase", endpoint_->text().trimmed());
      ShowStatus({});
      if (!key_->text().trimmed().isEmpty()) {
        const bool saved = StoreProviderKey(Account(), connectedKey_);
        hasStored_ = HasSavedProviderKey(Account());
        if (saved)
          key_->setPlaceholderText(QStringLiteral("使用本机密钥"));
        else
          ShowStatus(QStringLiteral("已连接，但本机安全存储未能保存新密钥；本窗口仍可使用。"), true);
      }
      SelectModel();
    });
    connect(&catalog_, &ReportModels::failed, this, [this](const QString& why, int status) {
      connecting_ = false;
      manual_ = Custom() && (status == 404 || status == 405 || status == 501);
      if (manual_) {
        model_->setEditable(true);
        model_->lineEdit()->setPlaceholderText(QStringLiteral("输入图像模型 ID"));
        model_->setEditText(PreferredModel());
        ShowStatus(QStringLiteral("此接口未提供模型清单，可手动填写模型 ID。"));
      } else {
        connectedKey_.clear();
        ShowStatus(why, true);
      }
      UpdateControls();
    });
    connect(media_, &QComboBox::currentIndexChanged, this, [this] { UpdateControls(); });
    connect(generate_, &QPushButton::clicked, this, [this] { Generate(); });
    connect(stop_, &QPushButton::clicked, this, [this] {
      if (connecting_) {
        ResetApi();
        ShowStatus(QStringLiteral("已取消连接。"));
      } else
        ai_.Cancel();
    });
    connect(back_, &QPushButton::clicked, this, &QDialog::hide);
    connect(use_, &QPushButton::clicked, this, [this] {
      const auto text = result_->reportText().trimmed();
      if (text.isEmpty()) return;
      adopt_(text);
      hide();
      if (parentWidget()) {
        parentWidget()->raise();
        parentWidget()->activateWindow();
      }
    });
    connect(result_, &QPlainTextEdit::textChanged, this, [this] { UpdateControls(); });
    connect(&ai_, &ReportAi::submitted, this, [this] { ShowStatus(QStringLiteral("正在起草…")); });
    connect(&ai_, &ReportAi::progress, this, [this](const QString& value) { ShowStatus(value); });
    connect(&ai_, &ReportAi::completed, this, [this](const QString& text) {
      FinishDraft(text);
      if (manual_) {
        prefs_.setValue("report/provider", Preset().base);
        prefs_.setValue("report/customBase", endpoint_->text().trimmed());
        prefs_.setValue("report/model", SelectedModel());
        prefs_.setValue(ModelPreferenceKey(), SelectedModel());
        if (!key_->text().trimmed().isEmpty()) {
          const bool saved = StoreProviderKey(Account(), connectedKey_);
          hasStored_ = HasSavedProviderKey(Account());
          if (!saved)
            ShowStatus(QStringLiteral("草稿已生成，但本机安全存储未能保存密钥；本窗口仍可使用。"), true);
        }
        UpdateControls();
      }
    });
    connect(&ai_, &ReportAi::failed, this, [this](const QString& why) {
      ShowStatus(why, !why.contains(QStringLiteral("取消")));
      UpdateControls();
    });
    auto* shortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    connect(shortcut, &QShortcut::activated, this, [this] {
      if (generate_->isEnabled()) Generate();
    });
  }
  void SelectProvider() {
    key_->clear();
    endpointLabel_->setVisible(Custom());
    endpoint_->setVisible(Custom());
    endpoint_->setText(Custom() ? prefs_.value("report/customBase").toString() : Preset().base);
    RefreshSavedState();
    ResetApi();
  }
  void RefreshSavedState() {
    hasStored_ = HasSavedProviderKey(Account());
    key_->setPlaceholderText(hasStored_ ? QStringLiteral("使用本机密钥")
                             : Custom()              ? QStringLiteral("本地服务可留空")
                                                     : QStringLiteral("输入服务商的 API Key"));
    UpdateControls();
  }
  void ClearSelectedConfig() {
    const auto account = Account();
    if (account.isEmpty() || !ClearProviderKey(account)) {
      ShowStatus(QStringLiteral("未能清除本机密钥，请重试。"), true);
      return;
    }
    prefs_.remove(ModelPreferenceKey());
    if (prefs_.value("report/provider").toString() == Preset().base &&
        (!Custom() || ProviderCredentialAccount(prefs_.value("report/customBase").toString(), true) == account))
      prefs_.remove("report/model");
    if (Custom() && ProviderCredentialAccount(prefs_.value("report/customBase").toString(), true) == account)
      prefs_.remove("report/customBase");
    for (auto* dialog : Instances()) dialog->ForgetAccount(account);
  }
  void ForgetAccount(const QString& account) {
    if (Account() != account) return;
    ai_.Cancel();
    key_->clear();
    hasStored_ = false;
    key_->setPlaceholderText(Custom() ? QStringLiteral("本地服务可留空")
                                      : QStringLiteral("输入服务商的 API Key"));
    ResetApi();
    ShowStatus(QStringLiteral("已清除此服务的配置。"));
  }
  void ResetApi() {
    catalog_.Cancel();
    connectedKey_.clear();
    connected_ = connecting_ = manual_ = false;
    model_->setEditable(false);
    model_->clear();
    ShowStatus({});
    UpdateControls();
  }
  void SelectModel() {
    for (int i = 0; i < model_->count(); ++i)
      model_->setItemData(i, i == model_->currentIndex(), ChosenModel);
    if (connected_ && !SelectedModel().isEmpty()) {
      prefs_.setValue("report/model", SelectedModel());
      prefs_.setValue(ModelPreferenceKey(), SelectedModel());
    }
    UpdateControls();
  }
  void UpdateControls() {
    const bool generating = Generating();
    const bool busy = generating || connecting_;
    const bool result = !result_->toPlainText().trimmed().isEmpty();
    const bool modelStage = connected_ || manual_;
    api_panel_->setVisible(!modelStage);
    model_panel_->setVisible(modelStage);
    title_->setText(modelStage ? Preset().label : QStringLiteral("模型设置"));
    provider_->setEnabled(!generating);
    endpoint_->setEnabled(!generating);
    key_->setEnabled(!generating);
    clear_->setEnabled(!busy && !Account().isEmpty() &&
                       (hasStored_ || prefs_.contains(ModelPreferenceKey())));
    clear_connected_->setEnabled(clear_->isEnabled());
    const QString host = QUrl(endpoint_->text().trimmed()).host();
    connect_->setEnabled(!busy && !host.isEmpty() &&
                         ((Custom() && !OfficialEndpoint()) || hasStored_ || !key_->text().trimmed().isEmpty()));
    connect_->setText(connecting_ ? QStringLiteral("连接中…") : QStringLiteral("连接"));
    connect_->setVisible(!modelStage && !busy);
    refresh_->setEnabled(!busy && modelStage);
    reconfigure_->setEnabled(!busy);
    model_->setEnabled(!busy && modelStage);
    model_->setPlaceholderText(manual_ ? QStringLiteral("输入图像模型 ID")
                                       : QStringLiteral("选择可用模型"));
    const bool ready = connected_;
    badge_->setText(busy      ? (connecting_ ? QStringLiteral("读取模型") : QStringLiteral("起草中"))
                    : ready   ? QStringLiteral("已连接")
                    : manual_ ? QStringLiteral("手动填写模型")
                              : QStringLiteral("待连接"));
    if (badge_->property("connected").toBool() != ready) {
      badge_->setProperty("connected", ready);
      badge_->style()->unpolish(badge_);
      badge_->style()->polish(badge_);
    }
    disclosure_->setVisible(modelStage);
    const bool supportsVideo = ReportVideoInput(QUrl(endpoint_->text()), SelectedModel()) != VideoInput::None;
    {
      QSignalBlocker block(media_);
      const int videoIndex = media_->findData(static_cast<int>(MediaChoice::VideoProxy));
      if (supportsVideo && videoIndex < 0)
        media_->addItem(QStringLiteral("整片视频小样（最高 1080p）"), static_cast<int>(MediaChoice::VideoProxy));
      if (!supportsVideo && videoIndex >= 0) {
        if (media_->currentIndex() == videoIndex) media_->setCurrentIndex(0);
        media_->removeItem(videoIndex);
      }
    }
    const bool acceptsImages = manual_ || catalog_.Images(SelectedModel()) != ImageSupport::Unsupported;
    media_->setEnabled(!busy && acceptsImages);
    const auto choice = static_cast<MediaChoice>(media_->currentData().toInt());
    const QString payload =
        choice == MediaChoice::CompactFrames
            ? QStringLiteral("每 36 帧拼成 6×6 高密度图分批发送（HTTP gzip 压缩传输），另附全部标记与截图。")
        : choice == MediaChoice::AllFrames
            ? QStringLiteral("每 16 帧拼成 4×4 高清图分批发送（HTTP gzip 压缩传输），另附全部标记与截图。")
        : choice == MediaChoice::SampledFrames
            ? QStringLiteral("发送分镜与关键帧图，最多 16 张（HTTP gzip 压缩传输）。")
            : QStringLiteral("发送含音轨的视频小样。");
    disclosure_->setText(acceptsImages ? host + "　" + payload : QStringLiteral("此模型不支持图文起草，请选择其他模型。"));
    generate_->setVisible(modelStage && !busy);
    generate_->setEnabled(!busy && modelStage && !SelectedModel().isEmpty() && acceptsImages);
    generate_->setText(result ? QStringLiteral("重新生成") : QStringLiteral("生成草稿"));
    if (generate_->property("secondary").toBool() != result) {
      generate_->setProperty("secondary", result);
      generate_->style()->unpolish(generate_);
      generate_->style()->polish(generate_);
    }
    stop_->setVisible(busy);
    use_->setVisible(result_->isVisibleTo(this));
    use_->setEnabled(!busy && result);
    if (progress_->property("idle").toBool() == busy) {
      progress_->setRange(0, busy ? 0 : 100);
      progress_->setValue(0);
      progress_->setProperty("idle", !busy);
      progress_->style()->unpolish(progress_);
      progress_->style()->polish(progress_);
    }
    result_->setReadOnly(generating);
    FitWindow();
  }
  void FitWindow() {
    if (!available_.isValid()) return;
    page_->layout()->activate();
    layout()->activate();
    const int desired = header_->sizeHint().height() + page_->sizeHint().height() +
                        footer_->sizeHint().height() + progress_->height() + 2;
    const int minHeight = result_->isVisibleTo(this) ? 470 : 200;
    resize(QSize(width(), qMin(available_.height(), qMax(minHeight, desired))).boundedTo(available_));
  }
  bool readyOrManual() const { return connected_ || manual_; }
  void ShowStatus(const QString& text, bool error = false) {
    status_->setProperty("error", error);
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
    status_->setMargin(error ? 8 : 0);
    status_->setMinimumHeight(error ? status_->fontMetrics().height() + 16 : 0);
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
    status_->updateGeometry();
    FitWindow();
  }
  void ConnectProvider() {
    QUrl chat;
    QString why;
    ResetApi();
    if (!ResolveReportAiEndpoint(endpoint_->text(), &chat, &why)) {
      ShowStatus(why, true);
      return;
    }
    auto key = key_->text().trimmed().toUtf8();
    if (key.contains('\r') || key.contains('\n')) {
      ShowStatus(QStringLiteral("密钥含换行，请重新粘贴。"), true);
      return;
    }
    if (key.isEmpty() && hasStored_) key = SavedProviderKey(Account());
    if (key.isEmpty() && (!Custom() || IsOfficialReportEndpoint(chat))) {
      ShowStatus(QStringLiteral("请填写此服务的 API Key。"), true);
      return;
    }
    connectedKey_ = key;
    connecting_ = true;
    UpdateControls();
    catalog_.Fetch(Preset().service, chat, key);
  }
  void Generate() {
    if (!readyOrManual() || SelectedModel().isEmpty()) return;
    if (OfficialEndpoint() && connectedKey_.isEmpty()) {
      ShowStatus(QStringLiteral("请填写 OpenAI API Key。"), true);
      return;
    }
    QString why;
    const auto choice = static_cast<MediaChoice>(media_->currentData().toInt());
    const bool sendVideo = choice == MediaChoice::VideoProxy;
    const bool allFrames = choice == MediaChoice::CompactFrames || choice == MediaChoice::AllFrames;
    const FrameBatchDensity density = choice == MediaChoice::CompactFrames
                                          ? FrameBatchDensity::Compact
                                          : FrameBatchDensity::Standard;
    if (sendVideo) ShowStatus(QStringLiteral("正在生成全片视频小样…"));
    const bool started = ai_.Start(source_(), endpoint_->text(), SelectedModel(),
                                   QString::fromUtf8(connectedKey_), &why, sendVideo, allFrames, density);
    if (!started) {
      ShowStatus(why, true);
      return;
    }
    UpdateControls();
  }
  void FinishDraft(const QString& text) {
    result_->setReportText(text);
    result_->document()->clearUndoRedoStacks();
    result_->show();
    ShowStatus(ai_.completedCoverage());
    UpdateControls();
    result_->setFocus();
  }
  QPushButton* Button(const QString& title, const char* name) {
    auto* button = new QPushButton(title, this);
    button->setObjectName(name);
    button->setAutoDefault(false);
    button->setCursor(Qt::PointingHandCursor);
    button->setFont(UiFont(12));
    return button;
  }
  std::function<ReportData()> source_;
  std::function<void(const QString&)> adopt_;
  ReportAi ai_;
  ReportModels catalog_;
  QSettings prefs_;
  QSize available_;
  QByteArray connectedKey_;
  bool connected_ = false, connecting_ = false, manual_ = false;
  bool hasStored_ = false;
  QWidget *page_, *api_panel_, *model_panel_, *header_, *footer_;
  QLabel *title_, *endpointLabel_, *keyLabel_;
  QComboBox* media_;
  QComboBox *provider_, *model_;
  QLineEdit *endpoint_, *key_;
  QLabel *badge_, *status_, *disclosure_;
  ReportTextEdit* result_;
  QProgressBar* progress_;
  QPushButton *connect_, *clear_, *clear_connected_, *back_, *generate_, *stop_, *use_, *refresh_, *reconfigure_;
};
}  // namespace

QDialog* CreateReportDraftDialog(std::function<ReportData()> source,
                                 std::function<void(const QString&)> adopt, QWidget* parent) {
  return new DraftDialog(std::move(source), std::move(adopt), parent);
}
}  // namespace lapian::report
