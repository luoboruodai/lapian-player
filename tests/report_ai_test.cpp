#include <QApplication>
#include <QComboBox>
#include <QSettings>
#include <QTemporaryDir>
#include "app/report/ReportModels.h"
#include "app/report/FilmAnalysis.h"
#include <QDialog>
#include <QEventLoop>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QPointer>
#include <QTabBar>
#include <QTextCursor>
#include <functional>

#include <cstdio>
#include <memory>

#include "app/report/ReportAi.h"
#include "app/report/ReportTextEdit.h"
#include "app/report/ReportFrameBatches.h"
#include "media/MediaProbe.h"
#include "app/report/ReportVideo.h"
#include "app/report/ReportDialog.h"
#include "app/report/ReportDraftDialog.h"
#include "app/report/ReportCredentials.h"
#include "app/ui/Theme.h"

namespace {
int failures = 0;
void Check(bool pass, const char* text) {
  std::printf("[%s] %s\n", pass ? " OK " : "FAIL", text);
  if (!pass) ++failures;
}

class LocalService {
 public:
  QTcpServer server;
  QByteArray last_body, last_path, last_auth, last_encoding, last_wire_body;
  QList<QByteArray> submitted_bodies;
  QList<QByteArray> completion_replies;
  QByteArray model_reply = R"({"data":[{"id":"vision-model"},{"id":"second-model","displayName":"第二视觉模型"},{"id":"vision-model"},{"id":"no-images","input_modalities":["text"]}]})";
  int model_status = 200;
  QByteArray next_page;
  QByteArray last_google_key;
  QByteArray response = R"({"choices":[{"message":{"content":"蓝色标题先于正文出现，00:00:00:12处的版式保持左对齐。"},"finish_reason":"stop"}]})";
  int status = 200;
  int requests = 0;
  int gzip_requests = 0;
  int reject_gzip_status = 0;
  bool stall = false;
  static QByteArray GunzipViaProcess(const QByteArray& gz) {
    QProcess proc;
#ifdef Q_OS_WIN
    proc.start(QStringLiteral("powershell"),
               {QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"), QStringLiteral("-Command"),
                QStringLiteral("[Console]::OpenStandardInput() | ForEach-Object { $g = New-Object System.IO.Compression.GZipStream($_, [System.IO.Compression.CompressionMode]::Decompress); $g.CopyTo([Console]::OpenStandardOutput()); $g.Dispose() }")});
#else
    proc.start(QStringLiteral("gzip"), {QStringLiteral("-dc")});
#endif
    if (!proc.waitForStarted(5000)) return {};
    proc.write(gz);
    proc.closeWriteChannel();
    if (!proc.waitForFinished(5000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
      return {};
    return proc.readAllStandardOutput();
  }
  LocalService() {
    server.listen(QHostAddress::LocalHost);
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this]() {
      auto* socket = server.nextPendingConnection();
      QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      auto bytes = std::make_shared<QByteArray>();
      auto handled = std::make_shared<bool>(false);
      QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, bytes, handled]() {
        bytes->append(socket->readAll());
        const auto head_end = bytes->indexOf("\r\n\r\n");
        if (head_end < 0 || *handled) return;
        qsizetype length = 0;
        for (const auto& header : bytes->left(head_end).split('\n')) {
          if (header.toLower().startsWith("content-length:")) length = header.mid(15).trimmed().toLongLong();
        }
        if (bytes->size() < head_end + 4 + length) return;
        *handled = true;
        ++requests;
        last_wire_body = bytes->mid(head_end + 4, length);
        last_path = bytes->first(bytes->indexOf("\r\n")).split(' ').value(1);
        last_auth.clear();
        last_google_key.clear();
        last_encoding.clear();
        for (const auto& line : bytes->left(head_end).split('\n')) {
          const auto lower = line.toLower();
          if (lower.startsWith("authorization:")) last_auth = line.mid(14).trimmed();
          else if (lower.startsWith("x-goog-api-key:")) last_google_key = line.mid(15).trimmed();
          else if (lower.startsWith("content-encoding:")) last_encoding = line.mid(17).trimmed().toLower();
        }
        const bool listing = bytes->startsWith("GET ");
        if (!listing && last_encoding == "gzip") {
          ++gzip_requests;
          if (reject_gzip_status > 0) {
            const QByteArray errBody = R"({"error":{"message":"unsupported content-encoding"}})";
            QByteArray message = "HTTP/1.1 " + QByteArray::number(reject_gzip_status) +
                                 " result\r\nContent-Type: application/json\r\nContent-Length: " +
                                 QByteArray::number(errBody.size()) + "\r\nConnection: close\r\n\r\n" + errBody;
            socket->write(message);
            socket->disconnectFromHost();
            return;
          }
          last_body = GunzipViaProcess(last_wire_body);
        } else {
          last_body = last_wire_body;
        }
        if (!listing) submitted_bodies.append(last_body);
        const bool next = last_path.contains("pageToken=") || last_path.contains("page_no=2");
        const auto body = listing ? (next ? next_page : model_reply) :
                          completion_replies.isEmpty() ? response : completion_replies.takeFirst();
        const int code = listing ? model_status : status;
        if (stall) return;
        QByteArray message = "HTTP/1.1 " + QByteArray::number(code) + " result\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        socket->write(message);
        socket->disconnectFromHost();
      });
    });
  }
  QString endpoint() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(server.serverPort()); }
};

bool Wait(lapian::report::ReportAi& client) {
  QEventLoop loop;
  QTimer watchdog;
  watchdog.setSingleShot(true);
  QObject::connect(&watchdog, &QTimer::timeout, &loop, &QEventLoop::quit);
  QObject::connect(&client, &lapian::report::ReportAi::completed, &loop, &QEventLoop::quit);
  QObject::connect(&client, &lapian::report::ReportAi::failed, &loop, &QEventLoop::quit);
  watchdog.start(5000);
  if (client.busy()) loop.exec();
  return !client.busy();
}

QString Instructions(const QByteArray& bytes) {
  const auto root = QJsonDocument::fromJson(bytes).object();
  if (root.contains("systemInstruction"))
    return root["systemInstruction"].toObject()["parts"].toArray().first().toObject()["text"].toString();
  return root["messages"].toArray().first().toObject()["content"].toString();
}

bool HasWholeFilmJudgment(const QString& instructions) {
  qsizetype previous=instructions.indexOf(QStringLiteral("全片风格判断"));
  if (previous<0 || !instructions.contains(QStringLiteral("定义"))) return false;
  for (const auto& label : {QStringLiteral("用色｜"),QStringLiteral("运动曲线｜"),
                           QStringLiteral("剪辑节奏｜"),QStringLiteral("字体与版式｜"),
                           QStringLiteral("设计意图｜")}) {
    const auto position=instructions.indexOf(label,previous+1);
    if (position<0) return false;
    previous=position;
  }
  return instructions.contains(QStringLiteral("起止帧号")) &&
         instructions.contains(QStringLiteral("剪辑密度")) &&
         instructions.contains(QStringLiteral("情绪曲线")) &&
         instructions.contains(QStringLiteral("每一维都贯通早、中、晚阶段")) &&
         instructions.contains(QStringLiteral("不能用单镜或单物位移概括整片")) &&
         instructions.contains(QStringLiteral("全片风格判断章及收尾不写帧号、时码、取证括注或图片指令"));
}

bool HasChronologicalEvidenceContract(const QString& instructions) {
  return instructions.contains(QStringLiteral("正文按影片出现顺序，从开头叙述到片尾，不按主题打乱阶段")) &&
         instructions.contains(QStringLiteral("正文叙述中尽量不写帧号或时码")) &&
         instructions.contains(QStringLiteral("同一段末尾的独立括注")) &&
         instructions.contains(QStringLiteral("〔画面：帧 48、帧 122〕")) &&
         instructions.contains(QStringLiteral("〔位移：帧 1000 至 1018〕")) &&
         instructions.contains(QStringLiteral("数字仅示范格式")) &&
         instructions.contains(QStringLiteral("可核实的同一垂直色彩边界的连续移动，按需使用")) &&
         !instructions.contains(QStringLiteral("按设计问题组织文章")) &&
         !instructions.contains(QStringLiteral("时间顺序只用于")) &&
         !instructions.contains(QStringLiteral("在自然段内引用素材中准确的 HH:MM:SS:FF"));
}

QByteArray Completion(const QString& text) {
  return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{
      {"message", QJsonObject{{"content",text}}}, {"finish_reason","stop"}}}}}).toJson();
}
}  // namespace

// The dialog test exercises opening/editing/closing without creating a PDF.
namespace lapian::report {
bool WriteReportPdf(const ReportData&, const QString&, QString*) { return true; }
}  // namespace lapian::report

int main(int argc, char** argv) {
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("OPENAI_API_KEY", "unit-test-official-key");
  qunsetenv("OPENAI_BASE_URL");
  QApplication app(argc, argv);
  lapian::ui::ApplyTheme(app);
  using namespace lapian::report;
  {
    ReportTextEdit editor;
    const QString tagged=QStringLiteral("开场的图形留下清楚的阅读线索。〔画面：帧 48、帧 122〕");
    editor.setReportText(tagged);
    Check(editor.toPlainText()==QStringLiteral("开场的图形留下清楚的阅读线索。※") &&
          !editor.toPlainText().contains(QStringLiteral("帧 48")) &&
          editor.reportText()==tagged,
          "report editor hides a paragraph evidence suffix while restoring the complete report text");
    QTextCursor cursor=editor.textCursor();
    cursor.movePosition(QTextCursor::Start);
    cursor.insertText(QStringLiteral("补充："));
    Check(editor.toPlainText().startsWith(QStringLiteral("补充：")) &&
          editor.reportText()==QStringLiteral("补充：")+tagged,
          "editing the paragraph preserves its hidden evidence suffix");
    editor.undo();
    Check(editor.reportText()==tagged && !editor.toPlainText().contains(QStringLiteral("帧 48")),
          "undo restores paragraph prose without losing or exposing its evidence suffix");
    const QString motion=QStringLiteral("色边迅速推进，随后放慢。〔位移：帧 1000 至 1018〕");
    editor.setReportText(motion);
    Check(editor.toPlainText()==QStringLiteral("色边迅速推进，随后放慢。※") &&
          !editor.toPlainText().contains(QStringLiteral("帧 1000")) && editor.reportText()==motion,
          "local displacement evidence also round-trips outside the editable prose");
    const QString legacy=QStringLiteral("旧正文直接写帧 48 和 00:00:01:18。\n第二行的末尾空格保留。  \n");
    editor.setReportText(legacy);
    Check(editor.toPlainText()==legacy && editor.reportText()==legacy,
          "legacy user text without an evidence suffix is preserved character for character");
  }
  QTemporaryDir temp;
  app.setOrganizationName("LapianReportTests");
  app.setApplicationName("DraftDialog");
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
  QSettings().setValue("report/source", "api");
  const QString image_path = temp.filePath(QStringLiteral("private-source-image.png"));
  QImage image(1920, 1080, QImage::Format_RGB32);
  image.fill(QColor(30, 70, 190));
  Check(image.save(image_path), "准备临时测试图片");
  ReportData data;
  data.title = QStringLiteral("字体与版式实验");
  data.credit = QStringLiteral("用户填写的作者");
  data.analysis = QStringLiteral("人工判断：标题字距压紧，使短暂的停留更像一道完整的横向色带。");
  data.frames.append({12, QStringLiteral("00:00:00:12"), QStringLiteral("标题出现"), QStringLiteral("文字在此处左对齐"), {image_path}, true});
  data.samples = data.frames;
  data.looks.append({12,image,ReadLook(image),QStringLiteral("00:00:00:12 源帧颜色样本")});
  auto scan = std::make_shared<FilmAnalysis>();
  scan->decoded = scan->measured = scan->expected = 17;
  scan->complete = true;
  scan->encoding = QStringLiteral("bt709");
  scan->fpsNum = 30; scan->fpsDen = 1;
  scan->fonts.append({QStringLiteral("Test Serif"),QStringLiteral("typeface"),12,2});
  data.film = scan;
  ReportAiRequest payload;
  QString error;
  Check(BuildReportAiRequest(data, QStringLiteral("vision-model"), &payload, &error), "请求包含视觉模型资料");
  Check(HasWholeFilmJudgment(Instructions(payload.body)),
        "final judgment spans early/middle/late stages, separates motion/cuts/emotion and leaves evidence codes out of the closing prose");
  Check(HasChronologicalEvidenceContract(Instructions(payload.body)),
        "final draft follows film order and places accurate evidence only in paragraph-end annotations with nonbinding example numbers");
  Check(ReportObservationInstructions().contains(QStringLiteral("记录准确帧号与 HH:MM:SS:FF")) &&
        ReportCompactionInstructions().contains(QStringLiteral("每项保留准确帧号和时间码")) &&
        ReportCompactionInstructions().contains(QStringLiteral("按影片出现顺序保存覆盖首尾的阶段范围")),
        "observation and compaction retain exact research evidence while preserving chronological stages");
  Check(Instructions(payload.body) == ReportWritingInstructions() &&
        payload.body.contains(data.analysis.toUtf8()) &&
        payload.body.contains(QStringLiteral("抽样之间的动作和切点未经逐帧观察").toUtf8()),
        "sample route carries shared editorial contract, manual analysis and honest evidence scope");
  Check(payload.body.contains("FFmpeg") && payload.body.contains("bt709") &&
        payload.body.contains("Test Serif") && payload.body.contains("00:00:00:12"),
        "request carries measured coverage, color metadata and timed font evidence");
  Check(payload.body.contains(ReportColorNotes(data).toUtf8()),
        "representative source-frame color readings enter sampled-image context");
  Check(payload.image_count == 1 && payload.note_count == 1, "取样和标记相同图片只发送一次");
  Check(!payload.body.contains(image_path.toUtf8()) && !payload.body.contains("private-source-image"), "请求正文不含本地图片路径");
  const auto content = QJsonDocument::fromJson(payload.body).object().value("messages").toArray()[1].toObject().value("content").toArray();
  const auto encoded = content[2].toObject().value("image_url").toObject().value("url").toString().section(',', 1).toLatin1();
  const auto uploaded = QImage::fromData(QByteArray::fromBase64(encoded));
  Check(uploaded.width() == 1280 && uploaded.height() == 720, "上传压缩图保持比例且限制尺寸");
  const QUrl deepseek(QStringLiteral("https://api.deepseek.com/chat/completions"));
  Check(BuildReportAiRequest(data,"deepseek-flash",&payload,&error,deepseek) &&
        QJsonDocument::fromJson(payload.body).object().value("thinking").toObject().value("type") == "disabled" &&
        !payload.body.contains("video_url"), "DeepSeek Flash reserves generation for the report and takes timed images");
  Check(!BuildReportAiRequest(data,"deepseek-flash",&payload,&error,deepseek,"test-mp4"),
        "unsupported model cannot receive video bytes");
  const QUrl google("https://generativelanguage.googleapis.com/v1beta/openai");
  const QUrl kimi("https://api.moonshot.cn/v1");
  const QUrl qwen("https://dashscope.aliyuncs.com/compatible-mode/v1");
  const QList<QPair<QUrl,QString>> services{{QUrl(OfficialReportEndpoint()),"gpt-4.1"},
      {deepseek,"deepseek-flash"},{google,"gemini-2.5-flash"},{kimi,"kimi-k2.5"},{qwen,"qwen3-vl-plus"},
      {QUrl("http://127.0.0.1:8080/v1"),"local-vision"}};
  for (const auto& example : services) {
    Check(BuildReportAiRequest(data,example.second,&payload,&error,example.first) &&
          Instructions(payload.body) == ReportWritingInstructions() &&
          HasWholeFilmJudgment(Instructions(payload.body)) &&
          HasChronologicalEvidenceContract(Instructions(payload.body)) &&
          payload.body.contains(data.analysis.toUtf8()) && payload.body.contains("Test Serif") &&
          payload.body.contains(ReportColorNotes(data).toUtf8()),
          "all provider image payloads use one editorial contract and retain source evidence");
  }
  for (const auto& example : QList<QPair<QUrl,QString>>{{google,"gemini-2.5-flash"},{kimi,"kimi-k2.5"},{qwen,"qwen3-vl-plus"}}) {
    Check(BuildReportAiRequest(data,example.second,&payload,&error,example.first,"test-mp4") &&
          payload.image_count == 0 && payload.body.contains(QByteArray("test-mp4").toBase64()) &&
          payload.body.contains(example.first == google ? "inlineData" : "video_url") &&
          !payload.body.contains("image/jpeg") && Instructions(payload.body) == ReportWritingInstructions() &&
          HasWholeFilmJudgment(Instructions(payload.body)) &&
          HasChronologicalEvidenceContract(Instructions(payload.body)) &&
          payload.body.contains(data.analysis.toUtf8()) && payload.body.contains(ReportColorNotes(data).toUtf8()) &&
          payload.body.contains(QStringLiteral("不可据此声称核实每个源帧").toUtf8()),
          "video payloads share editorial contract, source text and accurate proxy scope");
  }
  QUrl endpoint;
  Check(ResolveReportAiEndpoint(OfficialReportEndpoint(), &endpoint, &error) &&
        IsOfficialReportEndpoint(endpoint), "官方接口识别正确");
  const auto openai_account = ProviderCredentialAccount(OfficialReportEndpoint());
  const auto deepseek_account = ProviderCredentialAccount(QStringLiteral("https://api.deepseek.com"));
  const auto custom_account = ProviderCredentialAccount(QStringLiteral("https://example.com/v1/"), true);
  Check(openai_account == OfficialReportEndpoint() &&
        ProviderCredentialAccount(QStringLiteral("https://api.openai.com:443/v1/")) == openai_account &&
        deepseek_account == QStringLiteral("https://api.deepseek.com"),
        "预设服务账户规范化，DeepSeek 使用无尾斜杠地址");
  Check(ReportServices().at(1).service == ModelService::DeepSeek &&
        ReportServices().at(1).base == deepseek_account &&
        ReportServices().constLast().service == ModelService::Custom,
        "DeepSeek 为第二个预设服务且自定义接口保持末项");
  Check(custom_account == ProviderCredentialAccount(QStringLiteral("https://example.com/v1"), true) &&
        custom_account != ProviderCredentialAccount(QStringLiteral("https://example.com/v1")) &&
        custom_account != ProviderCredentialAccount(QStringLiteral("https://example.com/v2"), true),
        "自定义完整接口地址与预设、其他路径隔离");
  Check(StoreProviderKey(openai_account, "manual-openai-key") &&
        SavedProviderKey(QStringLiteral("https://api.openai.com:443/v1/")) == "manual-openai-key" &&
        StoreProviderKey(deepseek_account, "deepseek-key") &&
        StoreProviderKey(custom_account, "custom-key"),
        "测试专用内存安全存储支持各服务独立保存");
  Check(ClearProviderKey(openai_account) && !HasSavedProviderKey(openai_account) &&
        SavedProviderKey(openai_account).isEmpty() &&
        SavedProviderKey(deepseek_account) == "deepseek-key" &&
        SavedProviderKey(custom_account) == "custom-key",
        "清除 OpenAI 不影响其他服务或自定义端点");
  Check(ClearProviderKey(deepseek_account) && ClearProviderKey(custom_account) &&
        !HasSavedProviderKey(openai_account) && !HasSavedProviderKey(deepseek_account) &&
        !HasSavedProviderKey(custom_account),
        "测试用凭据清空，旧环境变量不能恢复连接");
  Check(ResolveReportAiEndpoint(QStringLiteral("https://example.com/v1/"), &endpoint, &error) && endpoint.path() == QStringLiteral("/v1/chat/completions"), "补全 Chat Completions 接口路径");
  Check(!ResolveReportAiEndpoint(QStringLiteral("http://example.com/v1"), &endpoint, &error), "远程明文连接不会发送 Key");
  Check(!ResolveReportAiEndpoint(QStringLiteral("https://name:key@example.com/v1"), &endpoint, &error), "接口地址拒绝嵌入凭据");
  Check(ResolveReportAiEndpoint(QStringLiteral("http://[::1]:8080/v1/chat/completions"), &endpoint, &error), "本机 IPv6 接口可用");
  Check(!BuildReportAiRequest(data, QString(), &payload, &error), "未填模型时保留报告并提示");

  LocalService local;
  {
    auto movie = std::make_shared<ReportSource>();
    movie->path = QString::fromUtf8(REPORT_TEST_CLIP);
    auto probe = lapian::media::ProbeMedia(movie->path.toStdString());
    movie->info = probe.info;
    std::string why;
    Check(probe.ok && movie->index.BuildFromFile(movie->path.toStdString(),movie->info.video.stream_index,&why) &&
          movie->index.size()==8, "真实八帧素材与播放索引一致");
    const QString proxyPath = temp.filePath("review.mp4");
    QProcess proxy;
    bool proxyOk = PrepareProxyCommand(*movie, kimi, proxyPath, &proxy, &error);
    if (proxyOk) {
      proxy.start();
      proxyOk = proxy.waitForFinished(30000) && proxy.exitStatus() == QProcess::NormalExit &&
                proxy.exitCode() == 0;
      if (!proxyOk) qWarning() << proxy.readAllStandardError();
    }
    lapian::media::FrameIndex proxyIndex;
    Check(proxyOk && proxyIndex.BuildFromFile(proxyPath.toStdString(), 0, &why) &&
          proxyIndex.size() == movie->index.size(), "随包编码器离线生成完整视频小样");
    ReportData full;
    full.source = movie;
    full.analysis = data.analysis;
    full.film = scan;
    full.looks = data.looks;
    full.frames.append({2, "00:00:00:02", "one mark", "one note", {}, true});
    for (int n = 0; n < 17; ++n) full.frames.first().images.append(image_path);
    ReportFrameBatches reader(full);
    const std::atomic<bool> running{false};
    const auto sheet = reader.Next(running);
    const auto plateUrl = sheet.parts.last().toObject()["image_url"].toObject()["url"].toString();
    const QImage plate = QImage::fromData(QByteArray::fromBase64(plateUrl.section(',',1).toLatin1()));
    Check(sheet.error.isEmpty() && sheet.frames==8 && sheet.range.contains("0 至 7") && !plate.isNull() &&
          plate.pixelColor(0,0)!=plate.pixelColor(0,plate.height()/2), "尾批含全部八个格子并保持前后镜头顺序");
    {
      ReportFrameBatches compactReader(full, FrameBatchDensity::Compact);
      const auto compactSheet = compactReader.Next(running);
      const auto compactCaption = compactSheet.parts.first().toObject()["text"].toString();
      const auto compactUrl = compactSheet.parts.last().toObject()["image_url"].toObject()["url"].toString();
      const QImage compactPlate = QImage::fromData(QByteArray::fromBase64(compactUrl.section(',', 1).toLatin1()));
      // For an 8-frame 160x90 clip: 6 columns -> 6x2 grid (960x180), vs 4 columns -> 4x2 grid (640x180).
      // Also verify the reference image batch uses the tighter 960px/Q74 compact budget.
      const auto compactRefs = compactReader.Next(running);
      const auto stdRefBatch = reader.Next(running);
      const auto compactRefUrl = compactRefs.parts.last().toObject()["image_url"].toObject()["url"].toString();
      const auto stdRefUrl = stdRefBatch.parts.last().toObject()["image_url"].toObject()["url"].toString();
      const QImage compactRefImg = QImage::fromData(QByteArray::fromBase64(compactRefUrl.section(',', 1).toLatin1()));
      Check(compactSheet.error.isEmpty() && compactSheet.frames == 8 && !compactPlate.isNull() &&
            compactCaption.contains(QStringLiteral("每行六格")) &&
            compactPlate.width() == 6 * 160 && compactPlate.height() == 2 * 90 &&
            compactRefs.images == 8 && compactRefImg.width() == 960 &&
            compactRefUrl.size() < stdRefUrl.size(),
            "高密度紧凑逐帧使用6列拼图并将参考图限制到960px以显著降低传输体积");
    }
    for (int n : {8,1}) {
      const auto refs = reader.Next(running);
      Check(refs.images==n && refs.error.isEmpty(), "超过16张参考图也逐张入批，同帧多图均保留");
    }
    Check(reader.Next(running).parts.isEmpty(), "最后一个参考批次后才进入汇总");
    // Verify HTTP request body gzip compression and automatic fallback when a server rejects gzip (415).
    {
      const QByteArray sampleJson = QByteArray(R"({"model":"vision","messages":[{"role":"user","content":")") +
                                    QByteArray(8000, 'A') + R"("}]})";
      const QByteArray gz = GzipCompressHttpBody(sampleJson);
      Check(!gz.isEmpty() && gz.size() < sampleJson.size() / 4 &&
            LocalService::GunzipViaProcess(gz) == sampleJson,
            "HTTP请求体gzip编码符合RFC1952且可无损还原");
      Check(GzipCompressHttpBody(QByteArray("small")).isEmpty(),
            "小于阈值的小请求体保持明文不强行压缩");
    }
    ReportAi fullClient;
    QString result, failure;
    QObject::connect(&fullClient,&ReportAi::completed,[&](const QString& v){result=v;});
    QObject::connect(&fullClient,&ReportAi::failed,[&](const QString& v){failure=v;});
    const auto before = local.requests;
    const auto beforeSubmitted = local.submitted_bodies.size();
    const auto beforeGzip = local.gzip_requests;
    Check(fullClient.Start(full,local.endpoint(),"vision",{},&error,false,true) && Wait(fullClient) &&
          !result.isEmpty() && local.requests-before==5 && local.gzip_requests > beforeGzip &&
          local.last_body.contains(QStringLiteral("逐帧审阅记录").toUtf8()), "所有图像批次得到回复后汇总并启用gzip压缩");
    bool observed = true;
    for (int i = 0; i < 4; ++i)
      observed = observed && Instructions(local.submitted_bodies.at(beforeSubmitted+i)) == ReportObservationInstructions();
    Check(observed && Instructions(local.last_body) == ReportWritingInstructions() &&
          HasWholeFilmJudgment(Instructions(local.last_body)) &&
          HasChronologicalEvidenceContract(Instructions(local.last_body)) &&
          local.last_body.contains(data.analysis.toUtf8()) && local.last_body.contains("Test Serif") &&
          local.last_body.contains(ReportColorNotes(full).toUtf8()) &&
          local.last_body.contains(QStringLiteral("不按记录顺序照抄").toUtf8()),
          "actual HTTP batches collect design evidence separately from final shared editorial synthesis");
    {
      ReportAi fallbackClient;
      QString fbResult, fbError;
      QObject::connect(&fallbackClient, &ReportAi::completed, [&](const QString& v) { fbResult = v; });
      QObject::connect(&fallbackClient, &ReportAi::failed, [&](const QString& v) { fbError = v; });
      local.reject_gzip_status = 415;
      const int reqBefore = local.requests;
      const int gzBefore = local.gzip_requests;
      Check(fallbackClient.Start(data, local.endpoint(), "vision-model", {}, &error) && Wait(fallbackClient) &&
            !fbResult.isEmpty() && fbError.isEmpty() &&
            local.gzip_requests == gzBefore + 1 && local.requests == reqBefore + 2 &&
            local.last_encoding.isEmpty(),
            "接口返回415拒绝gzip时自动回退明文并成功完成");
      const int reqSecond = local.requests;
      const int gzSecond = local.gzip_requests;
      fbResult.clear();
      Check(fallbackClient.Start(data, local.endpoint(), "vision-model", {}, &error) && Wait(fallbackClient) &&
            !fbResult.isEmpty() && local.gzip_requests == gzSecond && local.requests == reqSecond + 1,
            "同一来源已降级后后续请求直接发明文不再重复试探gzip");
      local.reject_gzip_status = 0;
    }
    ReportData compact = full;
    compact.frames.clear();
    local.completion_replies = {Completion(QString(29000, QChar('x'))),
        Completion(QStringLiteral("00:00:00:02 帧 2：蓝底与重字对比；连续镜头中的文字保持左对齐。")),
        Completion(QStringLiteral("人工判断与蓝底重字共同建立阅读顺序。"))};
    const auto compactBefore = local.submitted_bodies.size();
    Check(fullClient.Start(compact,local.endpoint(),"vision",{},&error,false,true) && Wait(fullClient) &&
          local.submitted_bodies.size() == compactBefore+3 &&
          Instructions(local.submitted_bodies.at(compactBefore+1)) == ReportCompactionInstructions() &&
          Instructions(local.last_body) == ReportWritingInstructions() &&
          local.last_body.contains(QStringLiteral("蓝底与重字对比").toUtf8()) &&
          local.last_body.contains(data.analysis.toUtf8()),
          "long batch evidence passes through shared compaction before final synthesis without dropping manual analysis");
    // Intermediate observation batch truncated by max_tokens still carries forward its notes; final synthesis stays strict.
    local.completion_replies = {
        QByteArray(R"({"choices":[{"message":{"content":"00:00:00:00 帧 0：开场黑底高对比镜头观察完整保留。"},"finish_reason":"length"}]})"),
        Completion(QStringLiteral("基于已保留的阶段观察完成最终报告。"))};
    result.clear(); failure.clear();
    Check(fullClient.Start(compact, local.endpoint(), "vision", {}, &error, false, true, FrameBatchDensity::Compact) &&
          Wait(fullClient) && result.contains(QStringLiteral("最终报告")) && failure.isEmpty() &&
          local.last_body.contains(QStringLiteral("开场黑底高对比镜头观察完整保留").toUtf8()),
          "观察阶段触及max_tokens但已有正文时保留观察继续汇总，成文阶段仍严格校验完整");
    result.clear();
    full.frames.first().images.last() = temp.filePath("missing.jpg");
    Check(fullClient.Start(full,local.endpoint(),"vision",{},&error,false,true) && Wait(fullClient) &&
          result.isEmpty() && failure.contains(QStringLiteral("8 / 8 帧，16 张参考图")), "参考图缺失时不会把部分观察作为全片草稿");
    failure.clear();
    Check(fullClient.Start(full,local.endpoint(),"vision",{},&error,false,true), "逐帧任务可重新启动");
    fullClient.Cancel();
    Check(Wait(fullClient) && result.isEmpty() && failure.contains(QStringLiteral("取消")), "准备或发送中可取消整项逐帧任务");
  }
  ReportAi client;
  const int before_missing_key = local.requests;
  Check(!client.Start(data, OfficialReportEndpoint(), "gpt-4.1-mini", {}, &error) &&
        error.contains(QStringLiteral("OpenAI API Key")) && !client.busy() &&
        local.requests == before_missing_key,
        "环境存在 OpenAI Key 时，未手输密钥仍拒绝最终生成");
  QString analysis;
  QObject::connect(&client, &ReportAi::completed, [&](const QString& result) { analysis = result; });
  QObject::connect(&client, &ReportAi::failed, [&](const QString& reason) { error = reason; });
  Check(client.Start(data, local.endpoint(), QStringLiteral("vision-model"), QStringLiteral("dummy-test-key"), &error) && Wait(client), "本地假接口完成真实 HTTP 请求");
  Check(analysis.contains(QStringLiteral("左对齐")) && local.requests == before_missing_key + 1, "分析正文由请求结果返回");
  Check(local.last_body.contains("data:image/jpeg;base64,") && !local.last_body.contains("dummy-test-key"), "图片在消息中，Key只用于HTTP头");
  local.status = 401;
  local.response = R"({"error":{"message":"echo dummy-test-key"}})";
  analysis.clear(); error.clear();
  Check(client.Start(data, local.endpoint(), QStringLiteral("vision-model"), "dummy-test-key", &error) && Wait(client), "接口授权错误结束请求");
  Check(analysis.isEmpty() && error.contains("401") && !error.contains("dummy-test-key"), "错误提示不回显Key与服务原始响应");
  local.status = 200; local.response = "not-json"; error.clear();
  Check(client.Start(data, local.endpoint(), "vision-model", "", &error) && Wait(client) && error.contains(QStringLiteral("解析")), "非JSON响应可恢复");
  local.response = R"({"choices":[{"message":{"content":"","reasoning_content":"private"},"finish_reason":"length"}]})";
  error.clear();
  Check(client.Start(data, local.endpoint(),"vision-model","",&error) && Wait(client) &&
        error.contains(QStringLiteral("长度上限")) && !error.contains("private"), "an exhausted reasoning budget reports length before checking empty content");
  local.response = R"({"choices":[{"message":{"content":"","reasoning_content":"private"},"finish_reason":"stop"}]})";
  error.clear();
  Check(client.Start(data, local.endpoint(),"vision-model","",&error) && Wait(client) &&
        error.contains(QStringLiteral("只返回了推理")), "reasoning-only completion is distinguished from unsupported images");
  local.status = 302; error.clear();
  const int before_redirect = local.requests;
  Check(client.Start(data, local.endpoint(), "vision-model", "", &error) && Wait(client) &&
        error.contains(QStringLiteral("跳转")) && local.requests == before_redirect + 1,
        "接口跳转需要用户填写最终地址，不会转发请求");
  local.status = 200;
  local.response = R"({"choices":[{"message":{"content":[{"type":"text","text":"分段格式的正文"}]},"finish_reason":"stop"}]})";
  Check(client.Start(data, local.endpoint(), "vision-model", "", &error) && Wait(client) &&
        analysis == QStringLiteral("分段格式的正文"), "兼容文本块形式的模型响应");
  local.stall = true; error.clear();
  Check(client.Start(data, local.endpoint(), "vision-model", "", &error), "发起可取消请求");
  QTimer::singleShot(40, &client, &ReportAi::Cancel);
  Check(Wait(client) && error.contains(QStringLiteral("取消")), "停止按钮可取消等待");
  local.stall = false;
  local.response = R"({"choices":[{"message":{"content":"仍可继续分析"},"finish_reason":"stop"}]})";
  Check(client.Start(data, local.endpoint(), "vision-model", "", &error) && Wait(client) && analysis == QStringLiteral("仍可继续分析"), "取消后可以再次请求");

  data.analysis = QStringLiteral("用户原有正文");
  const auto original = data.analysis;
  QWidget player;
  player.setWindowTitle("test player");
  player.show();
  auto* player_action = new QPushButton(QStringLiteral("添加标记"), &player);
  int player_actions = 0;
  QObject::connect(player_action, &QPushButton::clicked, [&] { ++player_actions; });
  QPointer<QDialog> report = CreateReportWindow(data);
  report->resize(1020, 700);
  report->show();
  app.processEvents();
  Check(report->isWindow() && report->parentWidget() == nullptr &&
        report->windowModality() == Qt::NonModal && !report->isModal() &&
        !app.activeModalWidget(), "报告是可独立移动的非模态窗口");
  player_action->click();
  Check(player_actions == 1 && player.isEnabled(), "报告打开期间主窗口仍可执行操作");
  auto* body = report->findChild<QPlainTextEdit*>("reportAnalysis");
  auto* title = report->findChild<QLineEdit*>("reportTitle");
  auto* credit = report->findChild<QLineEdit*>("reportCredit");
  auto* purpose = report->findChild<QLineEdit*>("reportPurpose");
  auto* draft_button = report->findChild<QPushButton*>("reportAiDraft");
  auto* export_button = report->findChild<QPushButton*>("reportExport");
  Check(body && title && credit && purpose && draft_button && export_button, "正文、影片资料和操作入口完整");
  draft_button->click();
  app.processEvents();
  auto* popup = report->findChild<QDialog*>("reportDraftDialog");
  Check(popup && popup->isWindow() && popup->isVisible() && !popup->isModal() && !app.activeModalWidget(),
        "AI起草是独立弹窗，播放器与正文可继续操作");
  if (!popup) return 1;
  auto* endpoint_field = popup->findChild<QLineEdit*>("reportDraftEndpoint");
  auto* model_field = popup->findChild<QComboBox*>("reportDraftModel");
  auto* provider = popup->findChild<QComboBox*>("reportDraftProvider");
  auto* key_field = popup->findChild<QLineEdit*>("reportDraftKey");
  auto* link = popup->findChild<QPushButton*>("reportDraftConnect");
  auto* status = report->findChild<QLabel*>("reportDraftStatus");
  auto* model_panel = popup->findChild<QWidget*>("reportDraftModelPanel");
  auto* refresh_models = popup->findChild<QPushButton*>("reportDraftRefreshModels");
  auto* reconfigure = popup->findChild<QPushButton*>("reportDraftReconfigure");
  Check(!popup->findChild<QTabBar*>("reportDraftSource") &&
        QSettings().value("report/source").toString() == QStringLiteral("api") &&
        !model_panel->isVisible(), "API起草只有连接表单，旧来源设置迁移到API且未提前展示模型");
  Check(endpoint_field->text() == OfficialReportEndpoint() && !endpoint_field->isVisible() &&
        !model_field->isEnabled() && model_field->count() == 0, "首次只需选服务和密钥，尚未显示任何账户模型");
  Check(key_field->echoMode() == QLineEdit::Password && key_field->text().isEmpty() &&
        !key_field->placeholderText().contains(QStringLiteral("本机")) &&
        !link->isEnabled() && !popup->findChild<QWidget*>("reportDraftRememberKey") &&
        status->text().isEmpty(),
        "OpenAI 初次空密钥不可连接，旧勾选步骤已移除");
  key_field->setText("manual-openai-test-key");
  Check(link->isEnabled(), "OpenAI 手输密钥可连接");
  const int custom = provider->findData(static_cast<int>(ModelService::Custom));
  key_field->setText("first-provider-secret");
  provider->setCurrentIndex(custom);
  Check(key_field->text().isEmpty() && !key_field->placeholderText().contains(QStringLiteral("本机")),
        "切换服务不会携带其他服务的密钥");
  endpoint_field->setText(OfficialReportEndpoint());
  Check(!link->isEnabled(), "自定义接口指向 OpenAI 时空密钥也不可连接");
  endpoint_field->setText(local.endpoint());
  key_field->setText("window-test-key");
  auto* generate = report->findChild<QPushButton*>("reportDraftGenerate");
  auto* stop = report->findChild<QPushButton*>("reportDraftStop");
  auto* result = report->findChild<QPlainTextEdit*>("reportDraftText");
  auto* use = report->findChild<QPushButton*>("reportDraftUse");
  auto until = [&](std::function<bool()> predicate) {
    if (predicate()) return true;
    QEventLoop loop;
    QTimer timer, timeout;
    timer.setInterval(8);
    timeout.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { if (predicate()) loop.quit(); });
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(); timeout.start(5000); loop.exec();
    return predicate();
  };
  Check(!generate->isVisible() && link->isVisible() &&
        key_field->width() == provider->width(), "连接阶段密钥占满字段行且主操作只显示连接");
  local.model_status = 401;
  link->click();
  Check(until([&] { return status->text().contains("401"); }) && !model_field->isEnabled(),
        "密钥被拒绝时不显示成功或模型");
  const auto local_account = ProviderCredentialAccount(local.endpoint(), true);
  Check(!HasSavedProviderKey(local_account), "连接失败不保存手输密钥");
  Check(status->minimumHeight() >= status->fontMetrics().height() + 12,
        "错误提示为文字保留足够高度，避免上下剪裁");
  local.model_status = 200;
  link->click();
  Check(until([&] { return model_field->isEnabled(); }) && model_field->count() == 3 &&
        model_panel->isVisible() && !link->isVisible() && generate->isVisible() &&
        refresh_models->isVisible() && reconfigure->isVisible(),
        "连接后从真实HTTP响应填充模型并去重，保留纯文字条目");
  Check(model_field->itemText(model_field->findData("second-model")) == QStringLiteral("第二视觉模型"),
        "模型选择器显示服务返回名称并保留独立模型ID");
  Check(local.last_path == "/v1/models" && local.last_body.isEmpty() && local.last_auth == "Bearer window-test-key",
        "连接只提交此服务密钥，没有上传报告和画面");
  Check(SavedProviderKey(local_account) == "window-test-key",
        "连接成功后自动保存手输密钥，无需勾选");
  model_field->setCurrentText("vision-model");
  const int before_refresh = local.requests;
  refresh_models->click();
  Check(until([&] { return model_field->isEnabled() && local.requests > before_refresh; }) &&
        model_field->currentText() == "vision-model", "模型区可刷新清单并保留已选模型");
  reconfigure->click();
  Check(!model_panel->isVisible() && link->isVisible() && !generate->isEnabled(),
        "更改连接返回紧凑表单且不会自动提交报告");
  link->click();
  Check(until([&] { return model_field->isEnabled(); }), "重新连接后仍可选择模型");
  const auto before_change = local.requests;
  key_field->setText("rotated-test-key");
  Check(!generate->isEnabled() && model_field->count() == 0 && local.requests == before_change,
        "更改密钥会清空过期连接且不自动发请求");
  local.model_status = 401;
  link->click();
  Check(until([&] { return status->text().contains("401"); }) &&
        SavedProviderKey(local_account) == "window-test-key",
        "手输更换失败不覆盖已保存的有效密钥");
  local.model_status = 200;
  link->click();
  Check(until([&] { return model_field->isEnabled(); }) && model_field->currentText() == "vision-model",
        "重新连接后恢复选用的模型");
  Check(SavedProviderKey(local_account) == "rotated-test-key", "更换成功后更新此服务的已保存密钥");
  Check(ModelServiceHttpError(429, R"({"error":{"type":"exceeded_current_quota_error"}})", {}).contains(QStringLiteral("额度不足")) &&
        ModelServiceHttpError(429, R"({"error":{"code":"insufficient_quota"}})", {}).contains(QStringLiteral("额度不足")) &&
        ModelServiceHttpError(429, R"({"error":{"code":"rate_limit_exceeded"}})", "15").contains(QStringLiteral("15 秒")) &&
        ModelServiceHttpError(429, "{}", {}).contains(QStringLiteral("速率限制")),
        "429额度不足、限流和未知原因给出相应提示");
  auto* mediaChoice = report->findChild<QComboBox*>("reportDraftMedia");
  Check(mediaChoice && mediaChoice->currentIndex() == 0 && mediaChoice->count() == 3 &&
        mediaChoice->currentText().contains(QStringLiteral("高密度")),
        "默认选择整片高密度逐帧并提供高清逐帧与关键帧取样三档");
  model_field->setCurrentIndex(model_field->findData("no-images"));
  Check(!generate->isEnabled(), "纯文字模型可见且禁止提交图像");
  model_field->setCurrentIndex(model_field->findData("vision-model"));
  mediaChoice->setCurrentIndex(2);
  local.status = 401;
  local.response = R"({"error":{"message":"unauthorized"}})";
  generate->click();
  Check(!generate->isEnabled() && stop->isVisible(), "生成期间显示停止并阻止重复提交");
  Check(until([&] { return generate->isEnabled(); }) && status->text().contains("401"),
        "失败在原工作区显示并允许重试");
  Check(body->toPlainText() == original && !use->isVisible(), "错误后保留正文");
  local.status = 200;
  const auto taggedDraft = QStringLiteral("模型返回的待审阅草稿。〔画面：帧 12〕");
  local.response = Completion(taggedDraft);
  generate->click();
  Check(until([&] { return result->isVisible() && !result->toPlainText().isEmpty(); }), "模型结果进入可编辑的审阅区");
  Check(body->toPlainText() == original && use->isEnabled(), "生成结果等待明确采用");
  Check(!result->toPlainText().contains(QStringLiteral("帧 12")), "审阅区将截图地址收成图注标记");
  QTextCursor revision(result->document());
  revision.insertText(QStringLiteral("修订后的"));
  const auto reviewed=QStringLiteral("修订后的")+taggedDraft;
  const auto visibleReview=result->toPlainText();
  use->click();
  const auto *adopted = dynamic_cast<const ReportTextEdit*>(body);
  Check(adopted && adopted->reportText()==reviewed && body->toPlainText()==visibleReview,
        "采用将修订后的内容及准确图注地址传入导出编辑器");
  body->undo();
  Check(body->toPlainText() == original, "一次撤销恢复采用前的正文");
  draft_button->click();
  Check(popup == report->findChild<QDialog*>("reportDraftDialog") && popup->isVisible() &&
        result->toPlainText()==visibleReview, "重开复用弹窗并保留草稿与连接");
  auto refreshed = data;
  refreshed.frames.append({31, "00:00:01:07", "新增标记", "刷新后的新备注", {image_path}, true});
  const QString draft_before = result->toPlainText();
  const auto credit_before = credit->text();
  UpdateReportMaterials(report, refreshed);
  Check(body->toPlainText() == original && credit->text() == credit_before && result->toPlainText() == draft_before,
        "刷新素材保留正文、署名与AI草稿");
  model_field->setCurrentIndex(model_field->findData("second-model"));
  generate->click();
  Check(until([&] { return generate->isEnabled(); }) && local.last_body.contains(QStringLiteral("刷新后的新备注").toUtf8()) &&
        QJsonDocument::fromJson(local.last_body).object().value("model").toString() == QStringLiteral("second-model"),
        "再次起草使用刷新后的素材并提交模型ID而非显示名");
  local.stall = true;
  generate->click();
  stop->click();
  Check(until([&] { return generate->isEnabled(); }) && status->text().contains(QStringLiteral("取消")),
        "停止后可以在同一工作区继续");
  Check(body->toPlainText() == original, "停止请求保留原有正文");
  local.stall = false;
  model_field->setCurrentIndex(model_field->findData("second-model"));
  LocalService other_service;
  reconfigure->click();
  endpoint_field->setText(other_service.endpoint());
  key_field->setText("other-service-key");
  link->click();
  Check(until([&] { return model_field->isEnabled(); }), "第二个自定义地址可单独连接");
  model_field->setCurrentText("vision-model");
  reconfigure->click();
  endpoint_field->setText(local.endpoint());
  key_field->setText("window-test-key");
  link->click();
  Check(until([&] { return model_field->isEnabled(); }) &&
        model_field->currentData().toString() == "second-model" &&
        model_field->currentText() == QStringLiteral("第二视觉模型"),
        "不同自定义地址各自恢复已选模型");
  Check(SavedProviderKey(ProviderCredentialAccount(other_service.endpoint(), true)) == "other-service-key" &&
        SavedProviderKey(local_account) == "window-test-key",
        "自定义地址分别保存密钥，切回不会串用");
  QPointer<QDialog> second_draft = CreateReportDraftDialog([&] { return data; },
                                                           [](const QString&) {}, &player);
  second_draft->show();
  app.processEvents();
  auto* second_key = second_draft->findChild<QLineEdit*>("reportDraftKey");
  auto* second_model = second_draft->findChild<QComboBox*>("reportDraftModel");
  auto* second_link = second_draft->findChild<QPushButton*>("reportDraftConnect");
  Check(second_key->text().isEmpty() && second_link->isEnabled() &&
        second_key->placeholderText().contains(QStringLiteral("本机")),
        "新窗口对已配置自定义服务可直接连接");
  second_link->click();
  Check(until([&] { return second_model->isEnabled(); }) &&
        local.last_auth == "Bearer window-test-key",
        "新窗口从所选服务安全存储恢复密钥");
  auto* clear_connected = popup->findChild<QPushButton*>("reportDraftClearConnected");
  clear_connected->click();
  Check(!HasSavedProviderKey(local_account) && !model_field->isEnabled() &&
        !second_model->isEnabled() && second_key->text().isEmpty() &&
        !second_key->placeholderText().contains(QStringLiteral("本机")) &&
        SavedProviderKey(ProviderCredentialAccount(other_service.endpoint(), true)) == "other-service-key",
        "清除当前服务使两个窗口连接失效，其他服务密钥保持");
  Check(!QSettings().contains(QStringLiteral("report/models/%1").arg(
            QString::fromLatin1(QUrl::toPercentEncoding(local_account)))),
        "清除当前服务同时移除其模型偏好");
  delete second_draft.data();
  report->resize(460, 480);
  app.processEvents();
  auto* views = report->findChild<QTabBar*>("reportViewTabs");
  Check(views->isVisible() && views->count() == 2, "窄窗口可切换画面和报告");
  views->setCurrentIndex(0);
  app.processEvents();
  Check(!body->isVisible() && export_button->isVisible() && draft_button->isVisible(), "窄窗口仍可访问弹窗和导出");
  views->setCurrentIndex(1);
  Check(body->isVisible() && body->toPlainText() == original, "切换视图保留正文");
  popup->close();
  // Some existing local Chat Completions deployments do not publish a catalogue.
  draft_button->click();
  local.model_status = 404;
  link->click();
  Check(until([&] { return model_field->isEditable(); }) && !generate->isEnabled() &&
        !HasSavedProviderKey(local_account),
        "缺少清单的自定义接口可手填模型，HTTP 404 本身不保存密钥");
  key_field->setText("manual-fallback-key");
  link->click();
  Check(until([&] { return model_field->isEditable(); }) && !HasSavedProviderKey(local_account),
        "手输新密钥后的模型清单 404 仍不保存密钥");
  model_field->setEditText("local-manual-vision");
  Check(generate->isEnabled(), "手动模型可生成，状态不冒充密钥已经验证");
  local.status = 401;
  generate->click();
  Check(until([&] { return status->text().contains("401"); }) &&
        !HasSavedProviderKey(local_account),
        "手填模型生成失败不保存密钥或模型");
  local.status = 200;
  local.response = R"({"choices":[{"message":{"content":"手动模型成功生成的草稿"},"finish_reason":"stop"}]})";
  generate->click();
  Check(until([&] { return result->toPlainText() == QStringLiteral("手动模型成功生成的草稿"); }) &&
        SavedProviderKey(local_account) == "manual-fallback-key" &&
        local.last_auth == "Bearer manual-fallback-key",
        "手填模型首次成功生成后才保存该端点密钥");
  QPointer<QDialog> recovered_manual = CreateReportDraftDialog([&] { return data; },
                                                               [](const QString&) {}, &player);
  recovered_manual->show();
  app.processEvents();
  auto* recovered_key = recovered_manual->findChild<QLineEdit*>("reportDraftKey");
  auto* recovered_model = recovered_manual->findChild<QComboBox*>("reportDraftModel");
  auto* recovered_link = recovered_manual->findChild<QPushButton*>("reportDraftConnect");
  Check(recovered_key->text().isEmpty() && recovered_link->isEnabled() &&
        recovered_key->placeholderText().contains(QStringLiteral("本机")),
        "新窗口可直接连接已成功生成的手填模型服务");
  recovered_link->click();
  Check(until([&] { return recovered_model->isEditable(); }) &&
        recovered_model->currentText() == QStringLiteral("local-manual-vision") &&
        recovered_manual->findChild<QPushButton*>("reportDraftGenerate")->isEnabled(),
        "重新打开在清单 404 后恢复手填模型与已保存密钥");
  delete recovered_manual.data();
  popup->hide();

  // Exercise the native provider schemas and their second pages against a local service.
  local.model_status = 200;
  ReportModels catalogs;
  QStringList discovered;
  QObject::connect(&catalogs, &ReportModels::loaded, [&](const QStringList& models) { discovered = models; });
  QUrl chat;
  ResolveReportAiEndpoint(local.endpoint(), &chat, &error);
  QString missing_key_error;
  QObject::connect(&catalogs, &ReportModels::failed,
                   [&](const QString& why, int) { missing_key_error = why; });
  const int before_catalog_without_key = local.requests;
  catalogs.Fetch(ModelService::Custom, QUrl(QStringLiteral("https://api.openai.com/v1/chat/completions")), {});
  Check(missing_key_error.contains(QStringLiteral("OpenAI API Key")) &&
        local.requests == before_catalog_without_key,
        "自定义服务指向 OpenAI 时不带手输密钥不得查询模型");
  local.model_reply = R"({"models":[{"name":"models/gemini-unit-flash","supportedGenerationMethods":["generateContent"]}],"nextPageToken":"opaque"})";
  local.next_page = R"({"models":[{"name":"models/gemini-unit-pro","supportedGenerationMethods":["generateContent"]}]})";
  catalogs.Fetch(ModelService::Gemini, chat, "google-test-key");
  Check(until([&] { return discovered.size() == 2; }) && discovered.contains("gemini-unit-pro") &&
        local.last_google_key == "google-test-key" && local.last_auth.isEmpty(), "Gemini取得分页模型并使用独立授权请求头");
  discovered.clear();
  local.model_reply = R"({"output":{"total":2,"page_size":1,"models":[{"model":"qwen-vl-one","capabilities":["VU"]}]}})";
  local.next_page = R"({"output":{"total":2,"page_size":1,"models":[{"model":"qwen-vl-two","capabilities":["VU"]}]}})";
  catalogs.Fetch(ModelService::Bailian, chat, "bailian-test-key");
  Check(until([&] { return discovered.size() == 2; }) && local.last_path.startsWith("/api/v1/models?") &&
        local.last_auth == "Bearer bailian-test-key" && local.last_google_key.isEmpty(), "百炼按视觉理解能力筛选并合并第二页");
  discovered.clear();
  local.model_reply = R"({"data":[{"id":"kimi-k2.5"},{"id":"moonshot-v1-8k"},{"id":"kimi-k2-thinking"}]})";
  catalogs.Fetch(ModelService::Kimi, chat, "kimi-test-key");
  Check(until([&] { return !discovered.isEmpty(); }) && discovered.size()==3 && discovered.contains("moonshot-v1-8k") &&
        local.last_path == "/v1/models", "Kimi清单列出所有模型");
  discovered.clear();
  local.model_reply = R"({"data":[{"id":"deepseek-flash","input_modalities":["text","image"]},{"id":"deepseek-v4-pro","input_modalities":["text"]}]})";
  QUrl deepseek_chat = chat;
  deepseek_chat.setPath(QStringLiteral("/chat/completions"));
  catalogs.Fetch(ModelService::DeepSeek, deepseek_chat, "deepseek-test-key");
  Check(until([&] { return !discovered.isEmpty(); }) &&
        discovered.size()==2 && catalogs.Images("deepseek-v4-pro")==ImageSupport::Unsupported && catalogs.Images("deepseek-flash")==ImageSupport::Supported && local.last_path == "/models" &&
        local.last_auth == "Bearer deepseek-test-key",
        "DeepSeek 根目录模型清单保留两种模型并按元数据区分能力");
  discovered.clear();
  local.stall = true;
  catalogs.Fetch(ModelService::OpenAI, chat, "old-request");
  catalogs.Cancel();
  local.stall = false;
  local.model_reply = R"({"data":[{"id":"gpt-4.1-mini"},{"id":"gpt-4o-transcribe"},{"id":"text-embedding-3-small"}]})";
  catalogs.Fetch(ModelService::OpenAI, chat, "new-request");
  Check(until([&] { return !discovered.isEmpty(); }) && discovered.size()==3 && discovered.contains("text-embedding-3-small") &&
        local.last_auth == "Bearer new-request", "切换连接后忽略先前响应，OpenAI清单保留所有模型");

  // A saved local-source preference must no longer start or expose a local account.
  QSettings().setValue("report/source", "codex");
  QPointer<QDialog> migrated = CreateReportDraftDialog([&] { return data; },
                                             [](const QString&) {}, &player);
  migrated->show();
  app.processEvents();
  auto* migratedGenerate = migrated->findChild<QPushButton*>("reportDraftGenerate");
  auto* migratedModel = migrated->findChild<QComboBox*>("reportDraftModel");
  Check(!migrated->findChild<QTabBar*>("reportDraftSource") &&
        migrated->findChild<QComboBox*>("reportDraftProvider")->isVisible() &&
        !migratedGenerate->isEnabled() && migratedModel->count() == 0 &&
        QSettings().value("report/source").toString() == QStringLiteral("api"),
        "旧本机来源设置只显示API连接，不自动查询模型或生成");
  migrated->resize(380, 300);
  app.processEvents();
  const auto inWindow = [migrated](QWidget* control) {
    return migrated->rect().contains(QRect(control->mapTo(migrated, QPoint()), control->size()));
  };
  Check(inWindow(migratedGenerate) && inWindow(migrated->findChild<QPushButton*>("reportDraftBack")),
        "紧凑模型窗口的底部操作始终可见");
  delete migrated.data();

  body->setPlainText(QStringLiteral("尚未导出的更改"));
  report->close();
  app.processEvents();
  auto* question = report->findChild<QMessageBox*>("reportCloseQuestion");
  Check(question && question->isVisible() && question->windowModality() == Qt::WindowModal,
        "关闭保护仅作用于报告窗口");
  if (question) {
    Check(question->defaultButton()->text() == QStringLiteral("继续编辑"), "关闭提示默认继续编辑");
    question->defaultButton()->click();
    app.processEvents();
  }
  Check(report && report->isVisible() && body->toPlainText().contains(QStringLiteral("尚未")), "继续编辑保留更改");
  report->close();
  app.processEvents();
  question = report->findChild<QMessageBox*>("reportCloseQuestion");
  if (question) for (auto* button : question->buttons()) {
    if (button->text() == QStringLiteral("放弃更改")) { button->click(); break; }
  }
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  app.processEvents();
  Check(report.isNull(), "放弃更改后窗口及临时UI资源正常释放");
  return failures ? 1 : 0;
}
