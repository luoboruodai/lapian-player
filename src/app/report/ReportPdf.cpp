#include "app/report/Report.h"
#include "app/report/ReportFrames.h"
#include "app/report/ReportMotion.h"
#include "app/report/ReportReferences.h"
#include "app/report/ReportScopePlots.h"
#include <QPainterPath>

#include <QImageReader>
#include <QLocale>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QTextLayout>
#include <algorithm>
extern "C" {
#include <libavutil/pixfmt.h>
}
#include <cmath>

namespace lapian::report {
namespace {
const QColor kInk("#191b1b"), kMuted("#515753"), kRule("#d3d7d1"),
    kAccent("#2452ba");

QFont Font(int pixels, bool bold = false, bool serif = false) {
  QFont f;
  f.setFamilies(
      serif ? QStringList{"Songti SC", "Noto Serif CJK SC", "SimSun", "serif"}
            : QStringList{"PingFang SC", "Noto Sans CJK SC", "Microsoft YaHei",
                          "sans-serif"});
  f.setPixelSize(pixels);
  f.setBold(bold);
  return f;
}

QImage ReadPlate(const QString &file, const QSizeF &box) {
  if (file.isEmpty())
    return {};
  QImageReader reader(file);
  reader.setAutoTransform(true);
  const auto size = reader.size();
  if (size.isValid()) {
    const QSize limit = (box * 3.).toSize();
    if (size.width() > limit.width() || size.height() > limit.height())
      reader.setScaledSize(size.scaled(limit, Qt::KeepAspectRatio));
  }
  return reader.read();
}

struct PlateItem {
  const ReportFrame *frame = nullptr;
  QString image;
};

class Pages {
public:
  Pages(QPdfWriter &pdf, QPainter &p, const ReportData &data,
        const QVector<ReportFrame> &references)
      : pdf_(pdf), p_(p), data_(data), references_(references) {
    const auto paper = pdf.pageLayout().fullRect(QPageLayout::Point);
    width_ = paper.width();
    height_ = paper.height();
    p_.scale(pdf.resolution() / 72., pdf.resolution() / 72.);
    p_.setRenderHint(QPainter::SmoothPixmapTransform);
    Furniture();
  }

  void Draw() {
    auto article = data_.analysis.split('\n', Qt::SkipEmptyParts);
    QStringList synthesis;
    QVector<ReportReference> edgeRange;
    const auto fps = data_.source ? data_.source->info.video.frame_rate : media::Rational{};
    for (int i = article.size() - 2; i >= 0; --i) {
      QString title = article[i].trimmed();
      title.remove(QRegularExpression(QStringLiteral("^#{1,6}\\s+")));
      title.remove(QStringLiteral("**"));
      if (title == QStringLiteral("全片风格判断")) {
        synthesis = article.mid(i + 1);
        article = article.mid(0, i);
        break;
      }
    }
    const auto coverFrames = CoverFrames();
    const bool illustrated = data_.film && data_.film->complete && !article.isEmpty() &&
                             !coverFrames.isEmpty();
    if (illustrated) {
      QString deck;
      if (article.size() > 1 && ShortHeading(article[0]) && ShortHeading(article[1]))
        deck = article.takeFirst();
      Cover(deck, !synthesis.isEmpty(), coverFrames);
      section_ = QStringLiteral("镜头细读");
      NewPage();
    } else {
      BasicTitle();
    }
    if (!data_.analysis.trimmed().isEmpty()) {
      // Empty lines remain paragraph boundaries; short standalone lines are
      // editorial headings, never consumed as captions or rewritten prose.
      QString pendingHeading;
      for (const auto &paragraph : article) {
        if (paragraph.trimmed().isEmpty())
          continue;
        const auto part = ParseReportPassage(paragraph);
        if (edgeRange.isEmpty() && !part.motion.isEmpty())
          edgeRange = ReportReferences(part.motion, fps.num, fps.den);
        const auto refs = References(part.prose + ' ' + part.stills);
        if (refs.isEmpty() && ShortHeading(part.prose)) {
          if (!pendingHeading.isEmpty())
            Heading(pendingHeading);
          pendingHeading = part.prose;
        } else {
          Paragraph(part.prose, refs, pendingHeading);
          pendingHeading.clear();
        }
      }
      if (!pendingHeading.isEmpty())
        Heading(pendingHeading);
    }
    bool hasRecords = false;
    QVector<PlateItem> remainingPhotos;
    for (const auto &f : data_.frames) {
      if (!f.marked && f.note.trimmed().isEmpty() && f.label.trimmed().isEmpty() && !f.images.isEmpty()) {
        if (!used_.contains(f.frame))
          for (const auto& path : f.images) remainingPhotos.append({&f,path});
        continue;
      }
      if (!used_.contains(f.frame) || !f.note.trimmed().isEmpty() ||
          !f.label.trimmed().isEmpty()) {
        if (!hasRecords) {
          Heading(QStringLiteral("审片笔记"));
          hasRecords = true;
        }
        Record(f);
      }
    }
    if (!remainingPhotos.isEmpty()) {
      Ensure(220);
      Heading(QStringLiteral("审片截图"));
      Grid(remainingPhotos);
    }
    // Uncited automatic samples are working material, not a redundant appendix.
    // For an image-only report, show the samples as its main visual content.
    if (data_.analysis.trimmed().isEmpty() && data_.frames.isEmpty() &&
        !data_.samples.isEmpty()) {
      QVector<PlateItem> photos;
      for (const auto &f : data_.samples)
        for (const auto &path : f.images)
          photos.append({&f, path});
      Grid(photos);
    }
    if (data_.film) {
      section_ = QStringLiteral("影像测量");
      FilmPlates(*data_.film);
      if (data_.source && edgeRange.size()==2)
        EdgePlate(MeasureCitedEdge(*data_.source,edgeRange.front().frame,edgeRange.back().frame));
    }
    if (!synthesis.isEmpty()) Closing(synthesis, edgeRange.isEmpty());
  }
  bool good() const { return good_; }

private:
  static bool ShortHeading(const QString &line) {
    return !line.trimmed().isEmpty() && line.size() <= 28 &&
           !line.contains(QRegularExpression(QStringLiteral("[。！？.!?]")));
  }

  QVector<const ReportFrame*> CoverFrames() const {
    QVector<const ReportFrame*> frames;
    for (const auto& frame : references_)
      if (frame.frame >= 0 && !frame.images.isEmpty()) frames.append(&frame);
    if (frames.isEmpty())
      for (const auto& frame : data_.samples)
        if (frame.frame >= 0 && !frame.images.isEmpty()) frames.append(&frame);
    return frames;
  }

  void Cover(const QString &deck, bool hasSynthesis, const QVector<const ReportFrame*> &candidates) {
    const auto opening = std::min_element(candidates.begin(), candidates.end(),
        [](const auto* a, const auto* b) { return a->frame < b->frame; });
    p_.fillRect(QRectF(margin_,y_,BodyWidth(),2.4),kInk);
    y_ += 13;
    OneLine(QStringLiteral("影片研究"), {margin_,y_,130,18}, Font(12,true), kAccent);
    OneLine(data_.format, {margin_+134,y_,BodyWidth()-134,18}, Font(10), kMuted,Qt::AlignRight);
    y_ += 35;
    Text(data_.title,Font(41,true,true),kInk,1.18);
    if (!deck.isEmpty()) {
      y_ += 5;
      Text(deck,Font(19,false,true),kInk,1.35);
    }
    y_ += 16;
    const auto* hero = *opening;
    const qreal imageH = BodyWidth() * 9/16;
    Ensure(imageH+35);
    const QRectF stage(margin_,y_,BodyWidth(),imageH);
    p_.fillRect(stage,QColor("#1c2023"));
    Still(ReadPlate(hero->images.first(),stage.size()),stage);
    y_ = stage.bottom()+5;
    OneLine(QStringLiteral("%1    帧 %2").arg(hero->timecode).arg(hero->frame),
            {margin_,y_,BodyWidth(),15},Font(10,true),kAccent);
    y_ += 30;
    if (!data_.purpose.trimmed().isEmpty()) {
      Text(data_.purpose.trimmed(), Font(15,false,true), kInk,1.5);
      y_ += 12;
    }
    if (!data_.credit.trimmed().isEmpty()) {
      Text(QStringLiteral("作者 / 组织    ") + data_.credit.trimmed(),Font(11),kMuted,1.5);
      y_ += 12;
    }
    Ensure(74);
    Rule(y_);
    y_ += 12;
    const QStringList sections = hasSynthesis ?
        QStringList{QStringLiteral("镜头细读"),QStringLiteral("影像测量"),QStringLiteral("全片风格判断")} :
        QStringList{QStringLiteral("镜头细读"),QStringLiteral("影像测量")};
    const qreal column = BodyWidth()/sections.size();
    for (int i=0; i<sections.size(); ++i) {
      const qreal x = margin_ + i*column;
      OneLine(QString::number(i+1).rightJustified(2,'0'), {x,y_,26,22},Font(10,true),kAccent);
      OneLine(sections[i], {x+26,y_,column-28,22},Font(13,true),kInk);
    }
    y_ += 33;
    qreal x=margin_;
    if (!data_.film->palette.isEmpty()) {
      OneLine(QStringLiteral("全片色彩占比"), {margin_,y_,BodyWidth(),14},Font(9),kMuted);
      y_ += 18;
    }
    for (const auto& color : data_.film->palette) {
      const qreal width=BodyWidth()*color.share;
      p_.fillRect(QRectF(x,y_,width,5),color.color);
      x+=width;
    }
  }

  void EdgePlate(const EdgeMotion &motion) {
    if (motion.points.isEmpty()) return;
    NewPage();
    Heading(QStringLiteral("从全片动势看一次横移"));
    const auto &rhythm=data_.film->rhythm;
    const double seconds=rhythm.DurationSeconds();
    if (data_.film->complete && seconds>0 && !rhythm.motion.isEmpty()) {
      QVector<double> changes;
      double top=.01;
      for (const auto &point : rhythm.motion) top=std::max(top,point.y());
      top=std::ceil(100*top)/100;
      for (const auto &point : rhythm.motion) changes.append(point.y()/top);
      Curve(QStringLiteral("全片画面变化幅度"),changes,kAccent,
            QString::number(qRound(top*100))+"%","0%");
      const qreal left=margin_+37, width=BodyWidth()-37;
      auto x=[&](qint64 pts){return left+width*std::clamp((pts-rhythm.originPtsUs)/(1e6*seconds),0.,1.);};
      const qreal start=x(motion.points.first().ptsUs),end=x(motion.points.last().ptsUs);
      p_.fillRect(QRectF(start,y_-65,std::max(1.,end-start),55),QColor(162,104,18,55));
      OneLine(QStringLiteral("0 秒"),{left,y_-7,80,14},Font(9),kMuted);
      OneLine(QStringLiteral("%1 秒").arg(seconds,0,'f',1),{left+width-80,y_-7,80,14},Font(9),kMuted,Qt::AlignRight);
      y_+=12;
      Text(QStringLiteral("蓝线表示相邻画面的平均颜色变化，剔除了候选切点与短闪。淡金色标出下方细读的时间段。"),Font(10),kMuted);
      y_+=12;
    }
    Text(QStringLiteral("局部横移　色边在画幅中的位置"),Font(13,true),kInk);
    y_ += 6;
    const int count=motion.points.size();
    const int steps[]{0,(count-1)/2,count-1};
    const qreal gap=9, cell=(BodyWidth()-2*gap)/3;
    for (int i=0;i<3;++i) {
      const qreal x=margin_+i*(cell+gap);
      const QRectF rect(x,y_,cell,cell*9/16);
      Still(motion.plates[i],rect);
      const auto number=motion.points[steps[i]].frame;
      OneLine(QStringLiteral("%1    帧 %2").arg(data_.film->Timecode(number)).arg(number),
              {x,rect.bottom()+3,cell,16},Font(9,true),kMuted);
    }
    y_ += cell*9/16 + 28;
    const QRectF plot(margin_+38,y_,BodyWidth()-50,116);
    p_.fillRect(plot,QColor("#eef2f5"));
    p_.save();
    const double duration=(motion.points.last().ptsUs-motion.points.first().ptsUs)/1e6;
    for (int percent : {0,25,50,75,100}) {
      const qreal h=plot.bottom()-plot.height()*percent/100.;
      p_.setPen(QPen(kRule,.6));
      p_.drawLine(QPointF(plot.left(),h),QPointF(plot.right(),h));
      OneLine(QString::number(percent)+"%",{margin_,h-8,32,16},Font(9),kMuted,Qt::AlignRight);
    }
    QPainterPath trace;
    double maxStep=0,finalStep=0;
    QVector<double> speeds;
    int fastest=1;
    for (int i=0;i<count;++i) {
      const auto& point=motion.points[i];
      const double time=(point.ptsUs-motion.points.first().ptsUs)/1e6;
      const QPointF pos(plot.left()+plot.width()*time/duration,plot.bottom()-plot.height()*point.across);
      if (i) {
        trace.lineTo(pos);
        finalStep=std::abs(point.across-motion.points[i-1].across);
        speeds.append(finalStep * 100.e6 / (point.ptsUs-motion.points[i-1].ptsUs));
        if (finalStep>maxStep) { maxStep=finalStep; fastest=i; }
      } else trace.moveTo(pos);
      p_.setPen(Qt::NoPen); p_.setBrush(kAccent); p_.drawEllipse(pos,1.9,1.9);
    }
    p_.setPen(QPen(kAccent,1.7)); p_.setBrush(Qt::NoBrush); p_.drawPath(trace);
    p_.restore();
    OneLine("0 s",{plot.left(),plot.bottom()+3,80,16},Font(10),kMuted);
    OneLine(QString::number(duration,'f',3)+" s",{plot.right()-90,plot.bottom()+3,90,16},
            Font(10),kMuted,Qt::AlignRight);
    y_=plot.bottom()+24;
    Text(QStringLiteral("横移速度"),Font(13,true),kInk);
    const double maxSpeed=*std::max_element(speeds.cbegin(),speeds.cend());
    const double ceiling=100*std::ceil(maxSpeed/100.);
    const QRectF velocity(plot.left(),y_+12,plot.width(),63);
    p_.fillRect(velocity,QColor("#eef2f5"));
    for (double tick : {0.,ceiling*.5,ceiling}) {
      const qreal height=velocity.bottom()-velocity.height()*tick/ceiling;
      p_.setPen(QPen(kRule,.6));
      p_.drawLine(QPointF(velocity.left(),height),QPointF(velocity.right(),height));
      OneLine(QString::number(qRound(tick)),{margin_,height-8,32,16},Font(9),kMuted,Qt::AlignRight);
    }
    for (int i=0;i<speeds.size();++i) {
      const auto timeX=[&](const EdgePoint &point) {
        return velocity.left()+velocity.width()*(point.ptsUs-motion.points.first().ptsUs)/(duration*1e6);
      };
      const qreal left=timeX(motion.points[i]), right=timeX(motion.points[i+1]);
      const qreal height=velocity.height()*speeds[i]/ceiling;
      p_.fillRect(QRectF(left,velocity.bottom()-height,std::max(.2,right-left-1.),height),kAccent);
    }
    y_=velocity.bottom()+6;
    OneLine(QStringLiteral("单位为每秒横移的画宽百分比，每柱对应相邻两帧。"),
            {velocity.left(),y_,velocity.width(),16},Font(9),kMuted);
    y_+=25;
    Text(QStringLiteral("色边移动最大的一步用去全幅的 %1%，最后一步为 %2%。").arg(maxStep*100,0,'f',1)
         .arg(finalStep*100,0,'f',1),Font(14,false,true),kInk);
    y_ += 7;
    Text(QStringLiteral("位置按画幅宽度计，左缘为 0%，右缘为 100%。三条扫描线追踪同一条垂直色边。最大一步起于 %1。")
         .arg(data_.film->Timecode(motion.points[fastest-1].frame)),Font(10),kMuted);
  }

  void Closing(const QStringList &lines, bool legacyMotion) {
    static const QRegularExpression labelPattern(QStringLiteral(
        R"(^\s*(用色|运动曲线|剪辑节奏|字体与版式|设计意图)\s*[｜|：:]\s*(.+)$)"));
    if (legacyMotion) for (const auto& line : lines) {
      const auto label=labelPattern.match(line);
      static const QRegularExpression edgeTerms(QStringLiteral("色边|竖边|竖直边|竖向边|垂直边|竖直分界|垂直分界|色面分界"));
      if (!data_.source || !data_.film || label.captured(1)!=QStringLiteral("运动曲线") ||
          !label.captured(2).contains(edgeTerms)) continue;
      const auto fps=data_.source->info.video.frame_rate;
      const auto refs=ReportReferences(label.captured(2),fps.num,fps.den);
      if (refs.size()>=2)
        EdgePlate(MeasureCitedEdge(*data_.source,refs[0].frame,refs[1].frame));
      break;
    }
    section_=QStringLiteral("全片风格判断");
    NewPage();
    Rule(y_);
    y_+=13;
    Text(section_,Font(28,true,true),kInk,1.35);
    y_+=12;
    // Place the opening, middle and end together. Only show the strip if all
    // four quarters contain real frames, so a few samples cannot stand in for an entire film.
    if (data_.film && data_.film->complete && data_.film->expected > 3) {
      const auto candidates=CoverFrames();
      QVector<const ReportFrame*> strip;
      for (int quarter=0; quarter<4; ++quarter) {
        const auto total=data_.film->expected;
        const double target=quarter*(total-1)/3.;
        const ReportFrame *nearest=nullptr;
        for (const auto *frame : candidates) {
          if (frame->frame*4/total!=quarter) continue;
          if (!nearest || std::abs(frame->frame-target)<std::abs(nearest->frame-target))
            nearest=frame;
        }
        if (nearest) strip.append(nearest);
      }
      if (strip.size()==4) {
        const qreal gap=6, cell=(BodyWidth()-3*gap)/4;
        for (int i=0;i<strip.size();++i) {
          const QRectF box(margin_+(cell+gap)*i,y_,cell,cell*9/16);
          Still(ReadPlate(strip[i]->images.first(),box.size()),box);
          OneLine(strip[i]->timecode,{box.x(),box.bottom()+2,cell,13},Font(9),kMuted);
        }
        y_+=cell*9/16+24;
      }
    }
    bool lead=true;
    for (const auto& line : lines) {
      if (line.trimmed().isEmpty()) continue;
      const auto part=ParseReportPassage(line);
      const auto fields=labelPattern.match(part.prose);
      if (!fields.hasMatch()) {
        Text(part.prose,lead ? Font(16,false,true) : Font(12),kInk,1.47);
        y_+=12; lead=false; continue;
      }
      lead=false;
      const auto body=fields.captured(2);
      const auto refs=References(body);
      const auto pictured=std::find_if(refs.begin(),refs.end(),[](const auto* f){return !f->images.isEmpty();});
      const bool hasPicture=pictured!=refs.end();
      const qreal gutter=hasPicture?116:0;
      const auto font=Font(12);
      const qreal textH=LayoutHeight(*Layout(body,font,BodyWidth()-gutter,1.43),font,1.43);
      Ensure(std::min(Bottom()-47.,35+std::max(textH,hasPicture?62.:0.)));
      Rule(y_); y_+=8;
      Text(fields.captured(1),Font(13,true),kAccent,1.3);
      y_+=4;
      const qreal start=y_;
      const int startPage=page_;
      if (hasPicture) {
        const auto *shot=*pictured;
        const QRectF rect(width_-margin_-104,start,104,51);
        Still(ReadPlate(shot->images.first(),rect.size()),rect);
        OneLine(shot->timecode,{rect.x(),rect.bottom()+1,rect.width(),12},Font(9,true),kMuted,Qt::AlignRight);
      }
      Text(body,font,kInk,1.43,margin_,BodyWidth()-gutter);
      if (hasPicture && page_==startPage) y_=std::max(y_,start+64);
      y_+=7;
    }
  }

  void BasicTitle() {
    Text(QStringLiteral("影片研究 / 拉片报告"), Font(11, true), kAccent, 1.35);
    y_ += 12;
    Text(data_.title, Font(33, true, true), kInk, 1.2);
    y_ += 8;
    if (!data_.credit.trimmed().isEmpty())
      Text(QStringLiteral("作者 / 组织　") + data_.credit.trimmed(), Font(12),
           kInk, 1.45);
    if (!data_.format.isEmpty())
      Text(data_.format, Font(11), kMuted, 1.5);
    y_ += 16;
    Rule(y_);
    y_ += 17;
    if (!data_.purpose.trimmed().isEmpty()) {
      Heading(QStringLiteral("创作目的"));
      Text(data_.purpose, Font(13), kInk);
      y_ += 13;
    }
  }

  qreal BodyWidth() const { return width_ - 2 * margin_; }
  qreal Bottom() const { return height_ - 51; }
  void OneLine(const QString &text, const QRectF &rect, const QFont &font,
               QColor color, int align = Qt::AlignLeft) {
    p_.setPen(color);
    p_.setFont(font);
    p_.drawText(
        rect, align | Qt::AlignVCenter,
        QFontMetricsF(font).elidedText(text, Qt::ElideRight, rect.width()));
  }
  void Rule(qreal y) {
    p_.setPen(QPen(kRule, .6));
    p_.drawLine(QPointF(margin_, y), QPointF(width_ - margin_, y));
  }
  void Furniture() {
    p_.fillRect(QRectF(0, 0, width_, height_), QColor("#fffefa"));
    if (page_ > 1) {
      p_.fillRect(QRectF(margin_, 22, 5, 5), kAccent);
      OneLine(data_.title, QRectF(margin_ + 12, 17, BodyWidth() - 12, 16),
              Font(10), kMuted);
    }
    Rule(height_ - 35);
    OneLine(section_.isEmpty() ? QStringLiteral("拉片 / 影片研究") : section_,
            QRectF(margin_, height_ - 32, BodyWidth() - 55, 18), Font(10),
            kMuted);
    OneLine(QStringLiteral("%1").arg(page_, 2, 10, QChar('0')),
            QRectF(width_ - margin_ - 40, height_ - 32, 40, 18), Font(11, true),
            kInk, Qt::AlignRight);
  }
  void NewPage() {
    if (!pdf_.newPage()) {
      good_ = false;
      return;
    }
    ++page_;
    y_ = 47;
    Furniture();
  }
  void Ensure(qreal space) {
    if (y_ + space > Bottom() && y_ > 48)
      NewPage();
  }
  std::unique_ptr<QTextLayout> Layout(const QString &text, const QFont &font,
                                      qreal width, qreal leading = 1.58) const {
    auto layout = std::make_unique<QTextLayout>(text, font);
    QTextOption opt;
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout->setTextOption(opt);
    layout->beginLayout();
    qreal y = 0;
    while (true) {
      auto line = layout->createLine();
      if (!line.isValid())
        break;
      line.setLineWidth(width);
      line.setPosition(QPointF(0, y));
      y += std::max<qreal>(line.height(), font.pixelSize() * leading);
    }
    layout->endLayout();
    return layout;
  }
  qreal LayoutHeight(const QTextLayout &layout, const QFont &font,
                     qreal leading = 1.58) const {
    if (!layout.lineCount())
      return 0;
    const auto last = layout.lineAt(layout.lineCount() - 1);
    return last.y() +
           std::max<qreal>(last.height(), font.pixelSize() * leading);
  }
  void Text(const QString &value, const QFont &font, QColor ink,
            qreal leading = 1.58, qreal x = -1, qreal width = -1,
            qreal trailingSpace = 0) {
    if (x < 0)
      x = margin_;
    if (width < 0)
      width = BodyWidth();
    for (const auto &paragraph : value.split('\n')) {
      if (paragraph.isEmpty()) {
        y_ += 5;
        continue;
      }
      const auto layout = Layout(paragraph, font, width, leading);
      for (int i = 0; i < layout->lineCount(); ++i) {
        const auto line = layout->lineAt(i);
        const qreal h =
            std::max<qreal>(line.height(), font.pixelSize() * leading);
        // Keep at least two opening lines together, and avoid a last-line
        // orphan.
        const bool tail = i >= layout->lineCount() - 2;
        Ensure(h * ((i == 0 || i == layout->lineCount() - 2) ? 2 : 1) +
               (tail ? trailingSpace : 0));
        p_.setPen(ink);
        line.draw(&p_, QPointF(x, y_ - line.y()));
        y_ += h;
      }
    }
  }
  void Curve(const QString &label, const QVector<double> &values,
             const QColor &color, const QString &top, const QString &bottom) {
    const qreal left = margin_ + 37, w = BodyWidth() - 37, h = 55;
    Text(label, Font(12, true), kInk, 1.35);
    y_ += 5;
    QRectF plot(left, y_, w, h);
    p_.fillRect(plot, QColor("#f0f2ef"));
    OneLine(top, {margin_, y_ - 2, 34, 14}, Font(9), kMuted);
    OneLine(bottom, {margin_, y_ + h - 12, 34, 14}, Font(9), kMuted);
    p_.setPen(QPen(kRule, .6));
    p_.drawLine(QPointF(left, y_ + h / 2), QPointF(left + w, y_ + h / 2));
    QPolygonF line;
    auto draw = [&] {
      p_.setPen(QPen(color, 1.6));
      if (line.size() == 1)
        p_.drawPoint(line.first());
      else
        p_.drawPolyline(line);
      line.clear();
    };
    for (int i = 0; i < values.size(); ++i) {
      if (values[i] < 0) {
        draw();
        continue;
      }
      line << QPointF(left + w * (i + .5) / values.size(),
                      y_ + h * (1 - std::clamp(values[i], 0., 1.)));
    }
    draw();
    y_ += h + 10;
  }
  void EditingPlate(const FilmAnalysis &film) {
    NewPage();
    Heading(QStringLiteral("剪辑节奏曲线"));
    Text(QStringLiteral("沿播放时间读取。蓝线抬升表示附近的候选剪辑边界更密，竖线标出边界位置，下轨显示剔除候选切点和短闪后的帧间变化，可与原片中的运动和转场对照。"),Font(12),kInk);
    y_+=14;
    const qreal height=BodyWidth()*360./520.;
    DrawRhythm(p_,{margin_,y_,BodyWidth(),height},film);
    y_+=height+12;
    const auto &r=film.rhythm;
    if(r.candidates.isEmpty() || r.density.isEmpty())return;
    Heading(QStringLiteral("相邻候选边界之间的时长"));
    QVector<double> boundaries{0.};
    for(const auto& cut:r.candidates) boundaries << (cut.ptsUs-r.originPtsUs)/1.e6;
    boundaries << r.DurationSeconds();
    QVector<double> spans;
    for(int i=1;i<boundaries.size();++i)spans<<boundaries[i]-boundaries[i-1];
    const double ceiling=*std::max_element(spans.cbegin(),spans.cend());
    const QRectF box(margin_+32,y_+4,BodyWidth()-47,84);
    p_.fillRect(box,QColor("#f0f3f4"));
    QPainterPath path;
    for(int i=0;i<spans.size();++i){
      const qreal x=box.left()+box.width()*boundaries[i]/boundaries.last();
      const qreal end=box.left()+box.width()*boundaries[i+1]/boundaries.last();
      const qreal y=box.bottom()-box.height()*spans[i]/ceiling;
      if(i)path.lineTo(x,y);else path.moveTo(x,y);
      path.lineTo(end,y);
    }
    p_.save();p_.setPen(QPen(kAccent,1.25));p_.setBrush(Qt::NoBrush);p_.drawPath(path);p_.restore();
    OneLine(QString::number(ceiling,'f',1)+" s",{margin_,box.top()-5,30,14},Font(9),kMuted);
    OneLine("0 s",{margin_,box.bottom()-7,28,14},Font(9),kMuted);
    OneLine("0 s",{box.left(),box.bottom()+2,55,14},Font(9),kMuted);
    OneLine(QString::number(boundaries.last(),'f',2)+" s",{box.right()-65,box.bottom()+2,65,14},Font(9),kMuted,Qt::AlignRight);
    y_=box.bottom()+26;
    const auto peak=std::max_element(r.density.cbegin(),r.density.cend(),[](auto a,auto b){return a.y()<b.y();});
    Text(QStringLiteral("密度最高处在 %1，约 %2 个候选／秒。上图每级台阶从一个候选延续至下一个，片首与片尾也计入区间。溶解、相似画面间的切换和短暂插帧需结合原片判断。")
        .arg(RhythmTimecode(qRound64(peak->x()*1e6))).arg(peak->y(),0,'f',2),Font(11),kMuted);
  }

  void Still(const QImage& image, const QRectF& area) {
    QSizeF size = image.size();
    size.scale(area.size(), Qt::KeepAspectRatio);
    QRectF target(QPointF{}, size);
    target.moveCenter(area.center());
    p_.drawImage(target, image);
  }

  void ShotScopes(const FilmAnalysis& film) {
    if (data_.looks.isEmpty()) return;
    NewPage();
    Heading(QStringLiteral("镜头中的明暗结构"));
    Text(QStringLiteral("左边是原画，右边是同一帧的亮度波形。沿画面左右位置对读，金线标出每列的中位亮度。亮部取 Y′ 192 及以上，暗部取 64 以下，按解码后全范围 0 至 255 计。"), Font(11), kMuted);
    for (const auto& look : data_.looks) {
      if (look.image.isNull()) continue;
      Ensure(214);
      y_ += 9;
      Rule(y_); y_ += 9;
      Text(QStringLiteral("%1    %2    帧 %3").arg(look.heading, film.Timecode(look.frame)).arg(look.frame),
           Font(13, true), kInk);
      const qreal photoWidth = BodyWidth() * .38, h = 110;
      Still(look.image, {margin_, y_, photoWidth, h});
      FilmScopes frameScope;
      frameScope.Add(look.image, AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_UNSPECIFIED);
      PlotWave(p_, {margin_ + photoWidth + 8, y_, BodyWidth() - photoWidth - 8, h + 13}, frameScope, WaveView::Luma);
      y_ += h + 14;
      const auto& thirds = look.signal.thirds;
      Text(QStringLiteral("%1 左、中、右三等分的平均亮度为 %2、%3、%4。")
               .arg(DescribeShot(look.signal)).arg(qRound(thirds[0])).arg(qRound(thirds[1])).arg(qRound(thirds[2])),
           Font(11), kInk, 1.36);
    }

    NewPage();
    Heading(QStringLiteral("同一镜头的三路颜色"));
    Text(QStringLiteral("并列波形中，每一栏展开同一帧的完整画宽。叠加波形把红、绿、蓝放回相同的横向位置，便于把通道分离的位置和原画里的物体相对照。"), Font(11), kMuted);
    const qreal gap = 12, width = (BodyWidth() - gap)/2;
    for (const auto& look : data_.looks) {
      if (look.image.isNull()) continue;
      Ensure(202);
      Rule(y_ + 8); y_ += 16;
      const qreal thumbWidth=79;
      Still(look.image, {margin_, y_, thumbWidth, 44});
      const auto& channels = look.signal.channels;
      Text(QStringLiteral("%1    %2").arg(look.heading, film.Timecode(look.frame)), Font(13,true), kInk,
           1.35, margin_+thumbWidth+11, BodyWidth()-thumbWidth-11);
      Text(QStringLiteral("通道均值　R %1　G %2　B %3").arg(qRound(channels[0])).arg(qRound(channels[1])).arg(qRound(channels[2])),
           Font(11), kMuted, 1.35, margin_+thumbWidth+11, BodyWidth()-thumbWidth-11);
      y_ += 15;
      OneLine(QStringLiteral("RGB 分量并列"), {margin_,y_,width,17}, Font(11,true), kInk);
      OneLine(QStringLiteral("RGB 叠加"), {margin_+width+gap,y_,width,17}, Font(11,true), kInk);
      y_ += 18;
      FilmScopes frameScope;
      frameScope.Add(look.image, AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_UNSPECIFIED);
      PlotWave(p_, {margin_,y_,width,112}, frameScope, WaveView::Parade);
      PlotWave(p_, {margin_+width+gap,y_,width,112}, frameScope, WaveView::Overlay);
      y_ += 118;
      const auto bounds = std::minmax_element(channels.begin(), channels.end());
      if (*bounds.second - *bounds.first >= 24) {
        const QStringList inks{QStringLiteral("红"), QStringLiteral("绿"), QStringLiteral("蓝")};
        Text(QStringLiteral("%1与%2的全幅均值相差约 %3 级。对照原画，可以在叠加图上找出两路轨迹分开的位置。")
                 .arg(inks[bounds.second - channels.begin()], inks[bounds.first - channels.begin()])
                 .arg(qRound(*bounds.second - *bounds.first)), Font(10), kMuted, 1.3);
      } else if (look.signal.chromatic < .05) {
        Text(QStringLiteral("这幅画面的颜色大多接近中性，叠加图里三路重合的笔迹呈灰白色。"), Font(10), kMuted, 1.3);
      }
    }
  }

  void SignalPlates(const FilmAnalysis &film) {
    const auto &s=film.scopes;
    if(!s.pixels)return;
    ShotScopes(film);
    NewPage();
    Heading(QStringLiteral("色度矢量与 CIE 色度图"));
    Text(QStringLiteral("将整片的有色像素按色相和色度放回同一张图，观察颜色集中在哪些方向。两图按 1024 × 1024 格累计。"),Font(11),kInk);
    const qreal panel=std::min<qreal>(BodyWidth()*.55,290);
    const qreal textX=margin_+panel+13, textW=BodyWidth()-panel-13;
    y_+=10;Text(QStringLiteral("色度矢量示波器  Cb / Cr"),Font(14,true),kInk);
    const qreal vtop=y_; PlotChromaticity(p_,{margin_,vtop,panel,panel},s,false);
    y_=vtop+13;
    Text(QStringLiteral("中心聚集黑、白、灰和低色度像素。向外伸出的色团才显示全片常用的有色方向。方框对应 Rec.709 的六个 75% 彩条。"),
         Font(12),kInk,1.50,textX,textW);
    y_+=9;
    Text(QStringLiteral("%1% 的取样落在中心半径 0.03 以内；其余取样的方向可与前文的主色和镜头对读。")
         .arg(100.*s.neutral/s.pixels,0,'f',1),Font(11),kMuted,1.45,textX,textW);
    y_=vtop+panel+10;Rule(y_);y_+=14;
    Text(QStringLiteral("CIE 1931 xy 色度图"),Font(14,true),kInk);
    const qreal ctop=y_;
    if(s.xyPixels){
      PlotChromaticity(p_,{margin_,ctop,panel,panel},s,true);
      y_=ctop+13;
      Text(QStringLiteral("横轴 x，纵轴 y。白实线为 Rec.709 原色三角形，金色虚线为 Display P3 参照边界。十字是 D65 白点。"),
           Font(12),kInk,1.50,textX,textW);
      y_+=9;
      Text(QStringLiteral("读取 SDR 原色与传递标签，逆传递后将线性 RGB 转为 XYZ，再归一为 xy。共 %1 帧具备适用标签，排除纯黑后绘入 %2 个像素。")
           .arg(s.calibratedFrames).arg(QLocale().toString(s.xyPixels)),Font(11),kMuted,1.45,textX,textW);
    }else{
      Text(s.calibratedFrames ? QStringLiteral("此段可标定的取样均为纯黑，色度坐标未定义。"):
            QStringLiteral("当前素材缺少受支持的 SDR 原色与传递标签。CIE xy 需有可核对的色彩空间，故此片不绘制色度坐标。"),Font(12),kMuted);
    }

    NewPage();Heading(QStringLiteral("直方图与曝光分区"));
    Text(QStringLiteral("亮度和三通道直方图共享刻度。横轴为解码后全范围 RGB 及其重建 Y′ 的码值，纵轴为该码值占全片取样的比例，采用对数尺度。虚线为 Y′，其余三条线对应红、绿、蓝通道。"),Font(11),kInk);
    y_+=12;PlotHistogram(p_,{margin_+5,y_,BodyWidth()-8,185},s);y_+=199;
    QStringList stats;
    const QStringList names{QStringLiteral("Y′"),"R","G","B"};
    for(int c=0;c<4;++c)stats<<QStringLiteral("%1    %2 / %3 / %4").arg(names[c])
        .arg(s.Percentile(c,10)).arg(s.Percentile(c,50)).arg(s.Percentile(c,90));
    Text(QStringLiteral("第 10、50、90 百分位"),Font(13,true),kInk);
    for(int i=0;i<4;++i){
      const qreal left=margin_+(i%2)*BodyWidth()/2;
      OneLine(stats[i],{left,y_+(i/2)*21,BodyWidth()/2,19},Font(12),kInk);
    }
    y_+=60;Rule(y_);y_+=15;
    if(!s.witness.isNull()){
      Text(QStringLiteral("伪色曝光图"),Font(15,true),kInk);
      Text(QStringLiteral("%1　帧 %2　左图为全片中点，右图以解码后全范围 RGB 重建的 Y′ 划分六档。").arg(film.Timecode(s.witnessFrame)).arg(s.witnessFrame),Font(11),kMuted);
      y_+=8;PlotExposure(p_,{margin_,y_,BodyWidth(),215},s);y_+=215;
      Text(QStringLiteral("图例下方为本帧各档面积占比。颜色表示信号分区，高亮一档也可能是设计中的白底。源文件的编码范围与画面中高亮所占面积需要分别判断。"),Font(11),kMuted);
    }
  }

  void FilmPlates(const FilmAnalysis &film) {
    if (!film.measured || film.intervals.isEmpty()) {
      Heading(QStringLiteral("分析范围"));
      Text(film.status, Font(12), kMuted);
      return;
    }
    NewPage();
    Heading(QStringLiteral("全片的明暗与主色"));
    Text(DescribeFilmColor(film), Font(14), kInk);
    y_ += 7;
    Text(QStringLiteral("FFmpeg 实测 %1 / %2 帧　%3")
             .arg(film.measured)
             .arg(film.expected)
             .arg(film.complete ? QStringLiteral("全片") : film.status),
         Font(12, true), kInk);
    Text(film.encoding, Font(10), kMuted);
    y_ += 14;
    Text(QStringLiteral("主色分布"), Font(14, true), kInk);
    Text(QStringLiteral("按画面面积和帧数统计。色值为同组像素均值。"), Font(10),
         kMuted);
    qreal x = margin_;
    for (const auto &ink : film.palette) {
      const qreal w = BodyWidth() * ink.share;
      p_.fillRect(QRectF(x, y_ + 5, w, 23), ink.color);
      x += w;
    }
    y_ += 35;
    const auto inks = film.palette.mid(0, 6);
    for (int i = 0; i < inks.size(); ++i) {
      const qreal cell = BodyWidth() / 3, cx = margin_ + cell * (i % 3),
                  cy = y_ + (i / 3) * 20;
      p_.fillRect(QRectF(cx, cy + 3, 10, 10), inks[i].color);
      p_.setPen(QPen(kRule, .5));
      p_.setBrush(Qt::NoBrush);
      p_.drawRect(QRectF(cx, cy + 3, 10, 10));
      OneLine(QStringLiteral("%1   %2%")
                  .arg(inks[i].color.name().toUpper())
                  .arg(100 * inks[i].share, 0, 'f', 1),
              QRectF(cx + 16, cy, cell - 18, 16), Font(10), kInk);
    }
    y_ += ((inks.size() + 2) / 3) * 20 + 12;
    Text(QStringLiteral("沿时间轴的主色"), Font(12, true), kInk);
    const auto n = film.intervals.size();
    QVector<double> light, sat, movement, sound;
    for (qsizetype i = 0; i < n; ++i) {
      const auto &b = film.intervals[i];
      p_.fillRect(QRectF(margin_ + BodyWidth() * i / n, y_ + 4,
                         BodyWidth() / n + .1, 20),
                  b.color);
      light.append(b.luma);
      sat.append(b.saturation);
      movement.append(b.change);
      sound.append(
          b.sound < 0
              ? -1
              : (std::max(-60., 20. * std::log10(std::max(b.sound, .000001))) +
                 60.) /
                    60.);
    }
    y_ += 28;
    OneLine(film.Timecode(film.intervals.first().first), {margin_, y_, 120, 15},
            Font(9), kMuted);
    OneLine(film.Timecode(film.intervals.last().last),
            {width_ - margin_ - 120, y_, 120, 15}, Font(9), kMuted,
            Qt::AlignRight);
    y_ += 23;
    Curve(QStringLiteral("画面亮度  Y′"), light, QColor("#345e89"), "100%",
          "0%");
    Curve(QStringLiteral("饱和度  HSV S"), sat, QColor("#a96032"), "100%",
          "0%");
    const double peak = *std::max_element(movement.cbegin(), movement.cend());
    const double ceiling = std::max(.01, std::ceil(peak * 100.) / 100.);
    for (double &v : movement)
      v /= ceiling;
    Curve(QStringLiteral("相邻帧画面变化"), movement, QColor("#426b65"),
          QStringLiteral("%1%").arg(qRound(ceiling * 100.)), "0%");
    if (std::any_of(sound.cbegin(), sound.cend(),
                    [](double v) { return v >= 0; }))
      Curve(QStringLiteral("音轨电平  RMS / dBFS"), sound, QColor("#796183"),
            "0", "−60");
    Text(QStringLiteral("各图横轴按帧序排列。以每帧 96 × 54 像素测量，亮度取 "
                        "Rec.709 系数加权的编码 RGB，饱和度取 HSV "
                        "S。画面变化取相邻帧 RGB 绝对差。"),
         Font(10), kMuted, 1.45);
    EditingPlate(film);
    SignalPlates(film);
    FontPlates(film);
  }

  void FontPlates(const FilmAnalysis& film) {
    if (film.fonts.isEmpty()) return;
    auto fonts = film.fonts;
    std::stable_sort(fonts.begin(), fonts.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
    NewPage();
    Heading(QStringLiteral("字体选择与字样对照"));
    Text(QStringLiteral("样张上的名称可以核对家族。其他镜头是否沿用同一款字，还要结合字形细节和作品署名。"), Font(11), kMuted);
    int start = 0;
    while (start < fonts.size()) {
      int end = start + 1;
      const auto span = film.fpsDen > 0 ? qint64(film.fpsNum) / film.fpsDen : 0;
      while (end < fonts.size() && fonts[end].frame - fonts[start].frame <= span) ++end;
      const auto n = fonts[end-1].frame;
      const auto sample = std::find_if(data_.samples.begin(), data_.samples.end(), [n](const auto& f) {
        return f.frame == n && !f.images.isEmpty();
      });
      const bool hasPlate = sample != data_.samples.end();
      Ensure(hasPlate ? 215 : 70);
      y_ += 12; Rule(y_); y_ += 10;
      if (hasPlate) {
        const QRectF box(margin_, y_, BodyWidth(), 162);
        const QImage picture = ReadPlate(sample->images.first(),box.size());
        if (!picture.isNull()) {
          Still(picture,box);
          y_ += box.height()+4;
          Text(QStringLiteral("%1    帧 %2").arg(film.Timecode(n)).arg(n),Font(10,true),kAccent);
        }
      }
      for (int i=start; i<end; ++i) {
        const auto& font=fonts[i];
        Ensure(48); y_+=4;
        Text(font.family + QStringLiteral("    ") + font.example,Font(13,true),kInk,1.35);
        const auto reading=DescribeSpecimen(font.example);
        if (!reading.isEmpty()) Text(reading,Font(11),kMuted,1.4);
      }
      start=end;
    }
  }
  void Heading(const QString &text) {
    Ensure(86);
    y_ += 7;
    p_.fillRect(QRectF(margin_, y_ + 4, 3, 17), kAccent);
    Text(text, Font(19, true, true), kInk, 1.3, margin_ + 13, BodyWidth() - 13);
    y_ += 12;
  }
  QVector<const ReportFrame *> References(const QString &paragraph) {
    const auto *source = data_.source.get();
    const auto fps = source ? source->info.video.frame_rate : media::Rational{};
    QVector<const ReportFrame *> result;
    for (const auto &ref : ReportReferences(paragraph, fps.num, fps.den)) {
      for (const auto &frame : references_) {
        if ((ref.frame >= 0 ? frame.frame == ref.frame
                            : (!ref.timecode.isEmpty() &&
                               frame.timecode == ref.timecode)) ||
            frame.label == ref.token) {
          if (!result.contains(&frame))
            result.append(&frame);
          if (frame.frame >= 0)
            used_.insert(frame.frame);
          break;
        }
      }
    }
    return result;
  }
  void Plate(const PlateItem &item, const QRectF &box) {
    const auto image = ReadPlate(item.image, box.size());
    if (image.isNull()) {
      p_.fillRect(box, QColor("#eff0eb"));
      OneLine(QStringLiteral("该引用未取得画面"), box, Font(11), kMuted,
              Qt::AlignHCenter);
    } else {
      QSizeF size = image.size();
      size.scale(box.size(), Qt::KeepAspectRatio);
      QRectF target(QPointF(), size);
      target.moveCenter(box.center());
      p_.drawImage(target, image);
    }
    const auto *f = item.frame;
    QString caption = f->timecode;
    if (caption.isEmpty())
      caption = f->label;
    // Frame number on a separate line keeps both addresses readable at 3
    // columns.
    OneLine(caption, QRectF(box.x(), box.bottom() + 3, box.width(), 15),
            Font(11, true), kAccent);
    if (f->frame >= 0)
      OneLine(QStringLiteral("帧 %1").arg(f->frame),
              QRectF(box.x(), box.bottom() + 18, box.width(), 14), Font(10),
              kMuted);
  }
  void Paragraph(const QString &text, const QVector<const ReportFrame *> &refs,
                 const QString &heading) {
    auto startBlock = [&](qreal space) {
      const qreal headingHeight =
          heading.isEmpty()
              ? 0
              : 20 + LayoutHeight(*Layout(heading, Font(19, true, true),
                                          BodyWidth() - 13, 1.3),
                                  Font(19, true, true), 1.3);
      Ensure(std::min(Bottom() - 47., space + headingHeight));
      if (!heading.isEmpty())
        Heading(heading);
    };
    QVector<PlateItem> photos;
    for (const auto *f : refs) {
      if (f->images.isEmpty())
        photos.append(PlateItem{f, {}});
      else
        for (const auto &path : f->images)
          photos.append({f, path});
    }
    if (photos.size() == 1) {
      const qreal photoW = 222, gap = 22, textW = BodyWidth() - photoW - gap;
      const auto font = Font(13);
      const auto layout = Layout(text, font, textW);
      static const QRegularExpression signalTerm(QStringLiteral("亮度|波形|饱和度|通道|曝光|Y[′’']|中间调"));
      QImage scopeImage;
      if (signalTerm.match(text).hasMatch() && !photos.first().image.isEmpty())
        scopeImage = ReadPlate(photos.first().image, {320, 320}).convertToFormat(QImage::Format_RGB32);
      const qreal textH = LayoutHeight(*layout, font);
      const qreal stillH = photoW / 1.78 + 35;
      const qreal imageH = stillH + (scopeImage.isNull() ? 0 : 92);
      const qreal blockH = std::max(textH, imageH);
      // Keep short narrative and its shot side by side. Long paragraphs use
      // ordinary line pagination and an adjacent strip instead of clipping.
      if (blockH < Bottom() - 47) {
        startBlock(blockH + 15);
        const qreal start = y_;
        Plate(photos.first(), QRectF(margin_, start, photoW, photoW / 1.78));
        if (!scopeImage.isNull()) {
          FilmScopes scope;
          scope.Add(scopeImage, AVCOL_PRI_UNSPECIFIED, AVCOL_TRC_UNSPECIFIED);
          OneLine(QStringLiteral("图版亮度波形　金线为列中位数"), {margin_,start+stillH,photoW,17},Font(10),kMuted);
          PlotWave(p_, {margin_, start+stillH+18, photoW, 70}, scope, WaveView::Luma);
        }
        p_.setPen(kInk);
        layout->draw(&p_, QPointF(margin_ + photoW + gap, start));
        y_ = start + blockH + 18;
        return;
      }
    }
    // Multi-shot passages form a local contact strip directly beside the prose
    // in reading order, not a detached gallery at the end of the document.
    if (photos.isEmpty()) {
      startBlock(55);
      Text(text, Font(13), kInk);
      y_ += 15;
      return;
    }
    const int cols = photos.size() == 1                         ? 1
                     : photos.size() == 2 || photos.size() == 4 ? 2
                                                                : 3;
    const qreal photoW = (BodyWidth() - (cols - 1) * 12) / cols;
    const qreal firstRow =
        std::min<qreal>(photos.size() == 4 ? 114 : 245, photoW / 1.78) + 38;
    const auto font = Font(13);
    const auto layout = Layout(text, font, BodyWidth());
    const qreal textH = LayoutHeight(*layout, font);
    // A normal paragraph plus first strip stays together when it fits. A very
    // long paragraph may cross pages; the final lines remain with its images.
    startBlock(textH + firstRow + 12 < Bottom() - 47 ? textH + firstRow + 12
                                                     : 55);
    Text(text, font, kInk, 1.58, -1, -1, firstRow + 9);
    y_ += 9;
    Grid(photos);
    y_ += 13;
  }
  void Grid(const QVector<PlateItem> &photos) {
    const int cols = photos.size() == 1                         ? 1
                     : photos.size() == 2 || photos.size() == 4 ? 2
                                                                : 3;
    const qreal width = (BodyWidth() - (cols - 1) * 12) / cols;
    const qreal h =
        std::min<qreal>(photos.size() == 4 ? 114 : 245, width / 1.78);
    for (int i = 0; i < photos.size(); i += cols) {
      Ensure(h + 37);
      for (int j = 0; j < cols && i + j < photos.size(); ++j)
        Plate(photos[i + j], QRectF(margin_ + j * (width + 12), y_, width, h));
      y_ += h + 38;
    }
  }
  void Record(const ReportFrame &f) {
    QVector<PlateItem> photos;
    if (!used_.contains(f.frame))
      for (const auto &path : f.images)
        photos.append({&f, path});
    qreal imageSpace = 0;
    if (!photos.isEmpty()) {
      const int cols = photos.size() == 1                         ? 1
                       : photos.size() == 2 || photos.size() == 4 ? 2
                                                                  : 3;
      const qreal width = (BodyWidth() - (cols - 1) * 12) / cols;
      imageSpace =
          std::min<qreal>(photos.size() == 4 ? 114 : 245, width / 1.78) + 45;
    }
    QString caption = f.timecode;
    if (caption.isEmpty())
      caption = QStringLiteral("帧 %1").arg(f.frame);
    else
      caption += QStringLiteral(" / 帧 %1").arg(f.frame);
    qreal headerSpace = 18;
    if (!f.label.trimmed().isEmpty())
      headerSpace +=
          LayoutHeight(*Layout(f.label, Font(14, true, true), BodyWidth(), 1.4),
                       Font(14), 1.4);
    const qreal noteSpace =
        LayoutHeight(*Layout(f.note, Font(13), BodyWidth()), Font(13));
    if (headerSpace + noteSpace + imageSpace < Bottom() - 47)
      Ensure(headerSpace + noteSpace + imageSpace);
    else
      Ensure(headerSpace + 42);
    Text(caption, Font(11, true), kAccent, 1.4);
    if (!f.label.trimmed().isEmpty())
      Text(f.label, Font(14, true, true), kInk, 1.4);
    if (!f.note.trimmed().isEmpty())
      Text(f.note, Font(13), kInk, 1.58, -1, -1, imageSpace);
    if (!photos.isEmpty()) {
      y_ += 7;
      Grid(photos);
    } else if (!used_.contains(f.frame) && f.marked)
      Text(QStringLiteral("该标记未取得画面"), Font(11), kMuted);
    y_ += 14;
  }
  QPdfWriter &pdf_;
  QPainter &p_;
  const ReportData &data_;
  const QVector<ReportFrame> &references_;
  QSet<qint64> used_;
  const qreal margin_ = 40;
  qreal width_ = 595, height_ = 842, y_ = 43;
  int page_ = 1;
  bool good_ = true;
  QString section_;
};
} // namespace

bool WriteReportPdf(const ReportData &data, const QString &path,
                    QString *error) {
  QSaveFile file(path);
  auto fail = [&](const QString &message) {
    if (error)
      *error = message;
    return false;
  };
  if (!file.open(QIODevice::WriteOnly))
    return fail(file.errorString());
  QTemporaryDir plates;
  if (!plates.isValid())
    return fail(QStringLiteral("无法创建 PDF 截图临时目录"));
  const auto references = CollectReferencedFrames(data, plates.path());
  {
    QPdfWriter pdf(&file);
    pdf.setTitle(data.title);
    pdf.setCreator(QStringLiteral("拉片播放器"));
    pdf.setPageSize(QPageSize(QPageSize::A4));
    pdf.setPageMargins(QMarginsF(), QPageLayout::Point);
    pdf.setResolution(144);
    QPainter painter;
    if (!painter.begin(&pdf))
      return fail(QStringLiteral("无法写入 PDF"));
    Pages pages(pdf, painter, data, references);
    pages.Draw();
    if (!painter.end() || !pages.good())
      return fail(QStringLiteral("PDF 分页写入失败"));
  }
  if (file.error() != QFileDevice::NoError || !file.commit())
    return fail(file.errorString());
  return true;
}
} // namespace lapian::report
