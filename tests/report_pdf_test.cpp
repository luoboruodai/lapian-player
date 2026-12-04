#include "app/report/ReportFrames.h"
#include "app/report/ReportFrameBatches.h"
#include "app/report/ReportMotion.h"
#include "media/MediaProbe.h"
#include <algorithm>
#include <cmath>
extern "C" {
#include <libavutil/pixfmt.h>
}
#include "app/report/ReportReferences.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <cstdio>

namespace {
int failures = 0;
void Check(bool ok, const char *name) {
  std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
  if (!ok)
    ++failures;
}
int PdfObjects(const QByteArray& pdf, const QString& pattern) {
  auto matches = QRegularExpression(pattern).globalMatch(QString::fromLatin1(pdf));
  int count = 0;
  while (matches.hasNext()) { matches.next(); ++count; }
  return count;
}
QByteArray PdfBytes(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
} // namespace
int main(int argc, char **argv) {
  QGuiApplication app(argc, argv);
  using namespace lapian::report;
  QTemporaryDir temp;
  QDir out(argc > 1 ? QString::fromUtf8(argv[1]) : temp.path());
  out.mkpath(".");
  const QString marked = QStringLiteral("两页颜色依次铺开。〔画面：帧 5、帧 9〕〔位移：帧 12 至 19〕");
  const auto passage = ParseReportPassage(marked);
  const auto pictures = ReportReferences(passage.stills);
  const auto track = ReportReferences(passage.motion);
  Check(passage.prose == QStringLiteral("两页颜色依次铺开。") && passage.prose+passage.suffix == marked &&
        pictures.size()==2 && pictures[0].frame==5 && pictures[1].frame==9 &&
        track.size()==2 && track[0].frame==12 && track[1].frame==19,
        "figure anchors and tracked movement address independent evidence without appearing in prose");
  const QString ordinary = QStringLiteral("帧 12 的注释〔画面：帧 12 还没站稳〕");
  Check(ParseReportPassage(ordinary).prose == ordinary, "freeform user notes remain literal");
  ReportSource clip;
  clip.path = QStringLiteral(REPORT_TEST_CLIP);
  clip.info = lapian::media::ProbeMedia(clip.path.toStdString()).info;
  std::string scanError;
  const std::atomic<bool> running(false);
  Check(clip.index.BuildFromFile(clip.path.toStdString(), clip.info.video.stream_index, &scanError),
        "eight-frame test clip can be indexed");
  {
    // report-wipe.mp4: 128x72 RGB rows (20,60,140) | (20,180,240),
    // boundary x={32,32,32,32,32,48,80,104,112}, 30fps, nine H.264 intra frames.
    // The initial hold provides a true stationary spatial edge, not a blank slate.
    ReportSource wipe;
    wipe.path=QFileInfo(QStringLiteral(REPORT_TEST_CLIP)).dir().filePath("report-wipe.mp4");
    const auto probe=lapian::media::ProbeMedia(wipe.path.toStdString());
    wipe.info=probe.info;
    std::string why;
    Check(probe.ok && wipe.index.BuildFromFile(wipe.path.toStdString(),wipe.info.video.stream_index,&why) &&
          wipe.index.size()==9 && wipe.index.IsReliable(),
          "known nine-frame wipe fixture has a reliable source index");
    const auto motion=MeasureCitedEdge(wipe,0,8);
    const int boundary[]={32,32,32,32,32,48,80,104,112};
    bool exact=motion.points.size()==9;
    for (int i=0;i<motion.points.size();++i) {
      const auto& point=motion.points[i];
      exact=exact && i<9 && point.frame==i && point.ptsUs==wipe.index.PtsOfFrame(i) &&
          std::abs(point.across*128-boundary[i])<2.;
    }
    Check(exact && motion.plates.size()==3 &&
          std::all_of(motion.plates.cbegin(),motion.plates.cend(),[](const auto& image) {return !image.isNull();}),
          "motion evidence follows the known boundary at every exact source frame with three review plates");
    bool timing=motion.points.size()==9;
    if (timing) {
      const auto step=[&](int i) {return motion.points[i].across-motion.points[i-1].across;};
      timing=std::abs(step(1))<1./128 && std::abs(step(4))<1./128 &&
          step(5)>.10 && step(6)>step(5) && step(7)<step(6) && step(8)<step(7) &&
          step(6)>3*step(8);
      for (int i=1;i<9;++i)
        timing=timing && std::abs((motion.points[i].ptsUs-motion.points[i-1].ptsUs)-1000000./30)<2;
    }
    Check(timing,"measured positions retain the initial hold, acceleration and deceleration at real frame intervals");
    const auto stationary=MeasureCitedEdge(wipe,0,4);
    const auto flash=MeasureCitedEdge(clip,0,7);
    Check(stationary.points.isEmpty() && stationary.plates.isEmpty(),
          "a visible but stationary color boundary produces no movement curve or evidence plates");
    Check(clip.index.IsReliable() && flash.points.isEmpty() && flash.plates.isEmpty(),
          "a single red flash among neutral frames is not reported as a moving spatial boundary");
  }
  const auto film = AnalyzeFilm(clip, running);
  Check(film->complete && film->measured == 8 && film->expected == film->decoded,
        "FFmpeg measures every frame including a single red flash");
  double sum = 0, red = 0;
  for (const auto& bin : film->palette) {
    sum += bin.share;
    if (bin.color.red() > 180 && bin.color.green() < 80 && bin.color.blue() < 80) red += bin.share;
  }
  Check(std::abs(sum - 1.) < .00001 && std::abs(red - .125) < .01, "one red frame occupies one eighth of the palette");
  const auto& scopes = film->scopes;
  quint64 lumaTotal = 0, chromaTotal = 0, waveTotal = 0;
  for (auto count : scopes.hist[0]) lumaTotal += count;
  for (auto count : scopes.vectors) chromaTotal += count;
  for (auto count : scopes.waves[0]) waveTotal += count;
  Check(scopes.frames == 8 && scopes.pixels > 0 && lumaTotal == scopes.pixels &&
        chromaTotal == lumaTotal && waveTotal == lumaTotal,
        "scopes count every frame on the same spatial grid");
  Check(scopes.Percentile(0,10) <= scopes.Percentile(0,50) &&
        scopes.Percentile(0,50) <= scopes.Percentile(0,90) && film->quietPairs + film->jumpPairs <= 7,
        "percentiles are ordered and adjacent frame thresholds exclude the first frame");
  {
    // Unequal RGB counts and padded RGB888 rows catch channel swaps and stride errors.
    QImage bars(9,2,QImage::Format_RGB888);
    const QRgb colors[] = {qRgb(0,0,0),qRgb(255,255,255),qRgb(128,128,128),
        qRgb(255,0,0),qRgb(255,0,0),qRgb(0,255,0),
        qRgb(0,0,255),qRgb(0,0,255),qRgb(0,0,255)};
    for (int y=0;y<bars.height();++y)
      for (int x=0;x<bars.width();++x) bars.setPixel(x,y,colors[x]);
    const auto reading = ReadLook(bars);
    const auto near = [](double a,double b) { return std::abs(a-b)<1e-8; };
    Check(near(reading.luma,729.035/9.) && near(reading.low,6./9.) &&
          near(reading.high,1./9.) && near(reading.saturation,2./3.) &&
          near(reading.chromatic,2./3.),
          "RGB color bars calibrate luma, dark/bright area and chromatic coverage independently");
    Check(near(reading.channels[0],893./9.) && near(reading.channels[1],638./9.) &&
          near(reading.channels[2],1148./9.) && near(reading.thirds[0],383./3.) &&
          near(reading.thirds[1],96.934) && near(reading.thirds[2],18.411) &&
          near(reading.hues[0],2./9.) && near(reading.hues[4],1./9.) && near(reading.hues[8],3./9.),
          "color bars preserve RGB order, left/middle/right position and whole-image hue proportions");
    const auto nothing = ReadLook({});
    Check(nothing.luma==0 && nothing.chromatic==0 && nothing.channels==std::array<double,3>{} &&
          nothing.thirds==std::array<double,3>{} && nothing.hues==std::array<double,12>{},
          "missing pictures have empty readings rather than fabricated color evidence");

    auto split = [](QColor left,QColor right) {
      QImage image(8,2,QImage::Format_RGB32);
      for (int y=0;y<2;++y) for (int x=0;x<8;++x)
        image.setPixelColor(x,y,x<4?left:right);
      return image;
    };
    const QImage bright=split(Qt::white,QColor(160,160,160));
    const QImage duplicate=split(Qt::white,QColor(158,158,158));
    const QImage saturated=split(Qt::green,Qt::blue);
    const QImage dark=split(QColor(32,32,32),QColor(96,96,96));
    QVector<ShotLook> choices;
    for (const auto& picture : {split(Qt::black,Qt::black),split(Qt::white,Qt::white),
                               bright,duplicate,saturated,dark})
      choices.append({choices.size(),picture,ReadLook(picture),{}});
    Check(SelectLooks(choices)==QVector<int>({2,4,5}),
          "representative roles choose bright, saturated and dark pictures while excluding slates and near duplicates");
    Check(SelectLooks({choices[2],choices[3]}).size()==1 && SelectLooks({}).isEmpty(),
          "similar-only or empty candidate sets do not invent three distinct representative shots");
    const auto slates=SelectLooks({choices[0],choices[1]});
    Check(slates.size()==2 && slates.contains(0) && slates.contains(1),
          "all-slate footage still has usable fallback representatives without duplication");
  }
  out.mkpath("collected");
  auto measured = CollectFrames(clip,out.filePath("collected"),running,film);
  Check(measured.film==film && !measured.looks.isEmpty() && measured.looks.size()<=3,
        "real clip collection reuses the completed scan and produces bounded representative shots");
  lapian::media::VideoDecoder sequential;
  std::string decodeError;
  QVector<QImage> originals;
  if (sequential.Open(clip.path.toStdString(),clip.info.video.stream_index,false,&decodeError)) {
    lapian::media::DecodedFrameInfo decoded;
    while (sequential.DecodeNextFrame(&decoded,&decodeError))
      originals.append(ReportFrameImage(decoded.av_frame,clip.info.rotation.counterclockwise_degrees,
                                       {960,960}).convertToFormat(QImage::Format_RGB32));
  }
  bool sameFrame=originals.size()==8 && !measured.looks.isEmpty();
  bool redSelected=false, neutralSelected=false;
  QSet<qint64> uniqueLooks;
  const auto notes=ReportColorNotes(measured);
  for (const auto& look : measured.looks) {
    uniqueLooks.insert(look.frame);
    const auto sample=std::find_if(measured.samples.cbegin(),measured.samples.cend(),
        [&](const auto& item) { return item.frame==look.frame; });
    const bool valid=look.frame>=0 && look.frame<originals.size() && !look.image.isNull();
    sameFrame = sameFrame && valid && sample!=measured.samples.cend() && !sample->images.isEmpty();
    if (!valid || sample==measured.samples.cend() || sample->images.isEmpty()) continue;
    sameFrame = sameFrame && look.image==originals[int(look.frame)] &&
        QImage(sample->images.first()).convertToFormat(QImage::Format_RGB32)==look.image;
    const auto color=look.image.pixelColor(look.image.width()/2,look.image.height()/2);
    redSelected = redSelected || (color.red()>180 && color.green()<80 && color.blue()<80);
    neutralSelected = neutralSelected || std::abs(color.red()-color.blue())<5;
    const auto actual=ReadLook(look.image);
    sameFrame = sameFrame && std::abs(actual.luma-look.signal.luma)<1e-8 &&
        actual.channels==look.signal.channels && actual.thirds==look.signal.thirds &&
        notes.contains(QStringLiteral("帧 %1").arg(look.frame)) && notes.contains(look.heading) &&
        notes.contains(DescribeShot(actual));
  }
  Check(sameFrame && uniqueLooks.size()==measured.looks.size(),
        "each collected still, saved upload sample, frame address and color reading match independent sequential decoding");
  Check(redSelected && neutralSelected,
        "the real one-frame red flash survives representative selection alongside a neutral shot");
  Check(notes.contains(DescribeFilmColor(*film)) && notes.contains(QStringLiteral("红色")) &&
        ReportColorNotes(ReportData{}).isEmpty(),
        "model color notes combine measured whole-film context and identified shot evidence, with no empty-data claims");
  {
    FilmScopes probe;
    QImage bars(2,1,QImage::Format_RGB32);
    bars.setPixel(0,0,qRgb(255,0,0)); bars.setPixel(1,0,qRgb(0,0,0));
    probe.Add(bars,AVCOL_PRI_BT709,AVCOL_TRC_BT709);
    const int xyX = int(.64 / .8 * FilmScopes::xySide),
              xyY = int(.33 / .9 * FilmScopes::xySide);
    quint64 redPrimary=0;
    for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i)
      redPrimary+=probe.xy[(xyY+j)*FilmScopes::xySide+xyX+i];
    Check(probe.pixels==2 && probe.xyPixels==1 && redPrimary==1 && probe.neutral==1 &&
          probe.hist[0][54]==1 && probe.waves[1][128*256+255]==1 &&
          probe.waves[1][384*256]==1,
          "red-primary CIE, waveform position, neutral black and luma are calibrated");
    probe.Add(bars,AVCOL_PRI_BT2020,AVCOL_TRC_SMPTE2084);
    Check(probe.calibratedFrames==1 && probe.frames==2 && probe.xyPixels==1,
          "HDR frames do not enter the SDR chromaticity grid");
  }
  clip.complete = false;
  Check(!AnalyzeFilm(clip, running)->complete, "incomplete media is never presented as whole-film coverage");
  clip.complete = true;
  const std::atomic<bool> stopped(true);
  Check(!AnalyzeFilm(clip, stopped)->complete, "cancelled scans never claim completeness");
  const auto refs = ReportReferences(
      QStringLiteral("00:00:32:19，帧 979 至 1019；00:00:33:29；帧号 83。"),
      30000, 1001);
  Check(refs.size() == 3 && refs[0].frame == 979 && refs[1].frame == 1019 &&
            refs[2].frame == 83,
        "NDF timecodes and frame range endpoints deduplicate by exact frame");
  const auto technical = ReportReferences(
      QStringLiteral("每帧 96×54 像素，等帧 1080p 小样。对照帧 1002 与帧 1006。"), 30, 1);
  Check(technical.size() == 2 && technical[0].frame == 1002 && technical[1].frame == 1006,
        "sampling sizes and video resolutions do not create shot references");
  const auto bad = ReportReferences(
      QStringLiteral("00:00:02:30，00:61:00:00，帧 0。"), 30, 1);
  Check(bad.size() == 3 && bad[0].frame == -1 && bad[1].frame == -1 &&
            bad[2].frame == 0,
        "invalid timecodes remain references without a fabricated frame");
  auto source = std::make_shared<ReportSource>();
  source->info.video.frame_rate = {30000, 1001};
  ReportData data;
  data.source = source;
  data.title = QStringLiteral("PDF 排版边界验证");
  data.credit =
      QStringLiteral("边署名在长标题与多页文稿中保持十二点字号，可正常阅读。");
  data.format = QStringLiteral("30000/1001 fps / NDF 精确帧地址");
  data.analysis =
      QStringLiteral("00:00:02:23 的画面必须精确，不能按错误时间码取其他帧。");
  data.samples = {{999,
                   QStringLiteral("00:00:02:23"),
                   {},
                   {},
                   {QStringLiteral("wrong-image.jpg")},
                   false}};
  auto collected = CollectReferencedFrames(data, out.path());
  Check(
      collected.size() == 1 && collected[0].frame == 83 &&
          collected[0].images.isEmpty(),
      "known fps never accepts a different frame with a conflicting timecode");
  QImage stored(64, 36, QImage::Format_RGB32);
  stored.fill(Qt::blue);
  const auto storedPath = out.filePath("stored.png");
  Check(stored.save(storedPath), "stored exact plate saved");
  data.source.reset();
  data.samples.front().frame = 83;
  data.samples.front().images = {storedPath};
  collected = CollectReferencedFrames(data, out.path());
  Check(collected.size() == 1 && collected[0].frame == 83 &&
            collected[0].images.size() == 1,
        "reports without source metadata can reuse an exact stored timecode");
  data.source = source;
  data.samples.clear();
  QStringList images;
  for (int i = 0; i < 5; ++i) {
    QImage image(1280, 720, QImage::Format_RGB32);
    image.fill(QColor::fromHsv(i * 45, 180, 190));
    QPainter p(&image);
    p.setPen(Qt::white);
    p.setFont(QFont("sans-serif", 80));
    p.drawText(image.rect(), Qt::AlignCenter,
               QStringLiteral("SHOT %1").arg(i + 1));
    p.end();
    QString path = out.filePath(QStringLiteral("shot%1.png").arg(i));
    Check(image.save(path), "test plate saved");
    images.append(path);
  }
  data.frames = {
      {83,
       QStringLiteral("00:00:02:23"),
       QStringLiteral("同帧的两个截图"),
       {},
       images.mid(0, 2),
       true},
      {99, QStringLiteral("00:00:03:09"), QStringLiteral("未引用标记"),
       QStringLiteral("这条笔记必须保留，原图也必须出现在补充画面中。"),
       images.mid(2), true},
      {100,
       QStringLiteral("00:00:03:10"),
       QStringLiteral("无图标记"),
       QStringLiteral("标记说明保留。"),
       {},
       true}};
  data.samples = {
      {83, QStringLiteral("00:00:02:23"), {}, {}, {images[2]}, false}};
  collected = CollectReferencedFrames(data, out.path());
  Check(collected.size() == 1 && collected[0].images == images.mid(0, 2),
        "all readable user screenshots take precedence over an automatic image "
        "of the same frame");
  data.analysis =
      QStringLiteral(
          "00:00:02:23 "
          "展示同一帧对应的两个截图。两图都须就近出现，时间码与帧号完整可读。\n"
          "\n"
          "无引用段落也必须保持原文，不凭位置绑定一张自动抽样图。\n\n"
          "00:00:04:00 "
          "这个引用没有可读图片，保留准确时间码并显示未取得画面。\n\n") +
      QStringLiteral("长段落起点。") +
      QStringLiteral("长正文在正常行宽内分页，不能被截断或漏掉。 ")
          .repeated(85) +
      QStringLiteral("长段落终点，帧 83。\n\n00:00:02:30 "
                     "是无效时间码，不能变成下一秒的照片。\n\n末尾校验完成。");
  const auto original = data.analysis;
  QString error;
  Check(WriteReportPdf(data, out.filePath("edge-cases.pdf"), &error),
        "edge case PDF export succeeds");
  Check(data.analysis == original, "PDF export leaves source draft unchanged");
  QFile text(out.filePath("edge-cases-source.txt"));
  if (text.open(QIODevice::WriteOnly))
    text.write(original.toUtf8());
  ReportData empty;
  empty.title = QStringLiteral("无引用纯文本报告");
  empty.analysis =
      QStringLiteral("没有图像引用也可以导出，正文保持原文。END-NO-REF");
  Check(WriteReportPdf(empty, out.filePath("no-references.pdf"), &error),
        "text-only report exports without source or samples");
  measured.analysis = empty.analysis;
  measured.samples.clear();
  const auto draftBefore = measured.analysis;
  auto withoutLooks=measured;
  withoutLooks.looks.clear();
  Check(WriteReportPdf(withoutLooks,out.filePath("measured-no-looks.pdf"),&error) &&
        WriteReportPdf(measured, out.filePath("measured-clip.pdf"), &error),
        "offline reports export measured color and rhythm with and without representative shot comparisons");
  const auto basePdf=PdfBytes(out.filePath("measured-no-looks.pdf"));
  const auto shotPdf=PdfBytes(out.filePath("measured-clip.pdf"));
  Check(shotPdf.startsWith("%PDF-") && shotPdf.contains("%%EOF") &&
        PdfObjects(shotPdf,QStringLiteral("/Type\\s*/Page\\b"))>=
            PdfObjects(basePdf,QStringLiteral("/Type\\s*/Page\\b"))+2 &&
        PdfObjects(shotPdf,QStringLiteral("/Subtype\\s*/Image\\b"))>=
            PdfObjects(basePdf,QStringLiteral("/Subtype\\s*/Image\\b"))+measured.looks.size(),
        "measured PDF contains the additional shot-scope pages and embedded representative still images");
  Check(measured.analysis==draftBefore && !measured.looks.isEmpty() && ReportColorNotes(measured)==notes,
        "shot-comparison PDF export preserves the editable manuscript and measured color evidence");
  std::printf("failures=%d\n", failures);
  return failures ? 1 : 0;
}
