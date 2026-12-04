#include "app/report/ReportScopePlots.h"
#include "app/report/FilmScopes.h"
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <array>
#include <cmath>

namespace lapian::report {
namespace {
const QColor ground("#111a22"), light("#dbe5e9"), rule("#566572"), ink("#344650");
const std::array<QColor,4> channelInks{QColor("#d4e5ec"),QColor("#ee7867"),QColor("#75c58b"),QColor("#77a8ff")};

void Label(QPainter &p, QRectF box, const QString &text, QColor color, int align = Qt::AlignCenter) {
  QFont font; font.setFamilies({"PingFang SC","Microsoft YaHei","sans-serif"}); font.setPixelSize(10);
  p.setPen(color); p.setFont(font); p.drawText(box, align | Qt::AlignVCenter, text);
}
QColor Mix(QColor a, QColor b, double t) {
  return QColor(qRound(a.red()+(b.red()-a.red())*t), qRound(a.green()+(b.green()-a.green())*t),
                qRound(a.blue()+(b.blue()-a.blue())*t));
}
double Intensity(quint64 count, double scale) {
  return scale>0 ? std::sqrt(std::log1p(double(count))/scale) : 0;
}
void Raster(QPainter &p, QRectF box, const QImage &img) {
  p.setRenderHint(QPainter::LosslessImageRendering, true);
  p.setRenderHint(QPainter::SmoothPixmapTransform, false);
  p.drawImage(box, img);
}
void Guide(QPainter &p, QPointF a, QPointF b) { p.setPen(QPen(rule,.5,Qt::DotLine)); p.drawLine(a,b); }
QRectF Graph(QRectF space) { return space.adjusted(27,4,-12,-20); }
void VerticalScale(QPainter &p,QRectF r) {
  for(int c : {0,64,128,192,255}) {
    const qreal y=r.bottom()-r.height()*c/255.;
    Label(p,{r.left()-28,y-7,23,14},QString::number(c),ink,Qt::AlignRight);
    if(c>0 && c<255) Guide(p,{r.left(),y},{r.right(),y});
  }
}
double Ratio(quint64 count,quint64 total) { return total ? 100.*count/total : 0; }
} // namespace

void PlotWave(QPainter &p,QRectF area,const FilmScopes &data,WaveView view) {
  if (!data.pixels) return;
  p.save();
  const QRectF r=Graph(area);
  const int n=FilmScopes::waveWidth, panes=view==WaveView::Parade?3:1;
  QImage img(n*panes,256,QImage::Format_RGB32);
  quint64 peak=0;
  for(int i=view==WaveView::Luma?0:1;i<=(view==WaveView::Luma?0:3);++i)
    peak=std::max(peak,*std::max_element(data.waves[i].cbegin(),data.waves[i].cend()));
  const double scale=std::log1p(double(peak));
  for(int c=0;c<256;++c){
    auto *dst=reinterpret_cast<QRgb*>(img.scanLine(255-c));
    for(int x=0;x<n;++x){
      const int k=x*256+c;
      if(view==WaveView::Overlay) {
        const auto component=[&](int channel,int bg){
          return qRound(bg+(255-bg)*Intensity(data.waves[channel][k],scale));
        };
        dst[x]=qRgb(component(1,ground.red()),component(2,ground.green()),component(3,ground.blue()));
      } else {
        for(int j=0;j<panes;++j){
          const int channel=view==WaveView::Luma?0:j+1;
          dst[j*n+x]=Mix(ground,channelInks[channel],Intensity(data.waves[channel][k],scale)).rgb();
        }
      }
    }
  }
  Raster(p,r,img); VerticalScale(p,r);
  if (view == WaveView::Luma && data.frames == 1) {
    QPainterPath median;
    bool inTrace = false;
    for (int x = 0; x < n; ++x) {
      const auto *column = data.waves[0].constData() + x * 256;
      quint64 total = 0;
      for (int code = 0; code < 256; ++code) total += column[code];
      if (!total) { inTrace = false; continue; }
      int code = 0;
      quint64 accumulated = column[0];
      while (2 * accumulated < total && code < 255) accumulated += column[++code];
      const QPointF point(r.left() + r.width() * (x + .5) / n, r.bottom() - r.height() * code / 255.);
      if (inTrace) median.lineTo(point); else median.moveTo(point);
      inTrace = true;
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor("#ffd480"), 1.1)); p.drawPath(median);
  }
  for(int j=0;j<panes;++j){
    QRectF pane(r.left()+j*r.width()/panes,r.top(),r.width()/panes,r.height());
    if(j) {p.setPen(QPen(light,.6));p.drawLine(pane.topLeft(),pane.bottomLeft());}
    for(double f:{.25,.5,.75}) Guide(p,{pane.left()+f*pane.width(),r.top()},{pane.left()+f*pane.width(),r.bottom()});
    if (panes==3) Label(p,{pane.left(),r.bottom()+3,pane.width(),15},QStringList{"R","G","B"}[j],ink);
  }
  if(panes==1) for(int pct:{0,25,50,75,100}){
    const double x=r.left()+r.width()*pct/100.;
    Label(p,{x-18,r.bottom()+3,36,15},QString::number(pct)+"%",ink);
  }
  p.restore();
}

void PlotHistogram(QPainter &p,QRectF area,const FilmScopes &data) {
  if(!data.pixels) return;
  p.save();const QRectF r=Graph(area);p.fillRect(r,ground);
  quint64 max=0;for(const auto &counts:data.hist)max=std::max(max,*std::max_element(counts.begin(),counts.end()));
  const double full=std::log10(1.+max);
  auto y=[&](double count){return r.bottom()-r.height()*std::log10(1.+count)/full;};
  for(double fraction:{1e-4,.001,.01,.1,1.}){
    const double count=data.pixels*fraction;if(count>max || count<1)continue;
    Guide(p,{r.left(),y(count)},{r.right(),y(count)});
    const int decimals = fraction < .001 ? 2 : (fraction < .01 ? 1 : 0);
    Label(p,{area.left()-8,y(count)-7,33,14},QString::number(fraction*100,'f',decimals)+"%",ink,Qt::AlignRight);
  }
  p.setRenderHint(QPainter::Antialiasing);
  for(int c : {1,2,3,0}) {
    QPainterPath trace;for(int code=0;code<256;++code){
      QPointF point(r.left()+code*r.width()/255.,y(data.hist[c][code]));
      if(code)trace.lineTo(point);else trace.moveTo(point);
    }
    p.setPen(QPen(channelInks[c],c?.85:1.05,c?Qt::SolidLine:Qt::DashLine));p.setBrush(Qt::NoBrush);p.drawPath(trace);
  }
  for(int v:{0,64,128,192,255})Label(p,{r.left()+v*r.width()/255.-13,r.bottom()+2,26,15},QString::number(v),ink);
  p.restore();
}

void PlotChromaticity(QPainter &p,QRectF area,const FilmScopes &data,bool cie) {
  const auto &grid=cie?data.xy:data.vectors;if(grid.isEmpty())return;
  p.save();
  const int n=cie?FilmScopes::xySide:FilmScopes::chromaSide;
  const double peak=std::log1p(double(*std::max_element(grid.begin(),grid.end())));
  QImage img(n,n,QImage::Format_RGB32);const QColor beam=cie?QColor("#94ddca"):QColor("#ade6f0");
  // Print a faint two-cell footprint under the measured vectorscope bins.
  // Sparse 8-bit chroma samples otherwise disappear at normal page scale.
  for (int y = 0; y < n; y += 2) {
    for (int x = 0; x < n; x += 2) {
      const auto *block = grid.constData() + y*n + x;
      const quint64 count = block[0] + block[1] + block[n] + block[n+1];
      const double base = cie ? 0. : .75 * Intensity(count / 4, peak);
      for (int dy = 0; dy < 2; ++dy) {
        auto *row = reinterpret_cast<QRgb*>(img.scanLine(n-1-y-dy));
        for (int dx = 0; dx < 2; ++dx) {
          const double hit = Intensity(block[dy*n+dx], peak);
          const double level = std::max(hit, base);
          row[x+dx] = level > 0 ? Mix(ground, beam, level).rgb() : ground.rgb();
        }
      }
    }
  }
  const qreal side=std::min(area.width()-30,area.height()-24);
  const QRectF r(area.center().x()-side/2+5,area.top()+4,side,side);
  Raster(p,r,img);p.setRenderHint(QPainter::Antialiasing);
  auto point=[&](double x,double y){return QPointF(r.left()+r.width()*x,r.bottom()-r.height()*y);};
  if(cie) {
    auto xy=[&](double x,double y){return point(x/.8,y/.9);};
    for(int i=0;i<=4;++i){
      double v=i*.2;auto pos=xy(v,v);
      Guide(p,{pos.x(),r.top()},{pos.x(),r.bottom()}); Guide(p,{r.left(),pos.y()},{r.right(),pos.y()});
      Label(p,{pos.x()-12,r.bottom()+2,24,14},QString::number(v,'f',1),ink);
      Label(p,{r.left()-24,pos.y()-7,21,14},QString::number(v,'f',1),ink);
    }
    auto triangle=[&](QPointF red,QPointF green,QPointF blue,QPen pen){
      p.setPen(pen);p.setBrush(Qt::NoBrush);p.drawPolygon(QPolygonF({red,green,blue}));
    };
    triangle(xy(.68,.32),xy(.265,.69),xy(.15,.06),QPen(QColor("#e9bc77"),.85,Qt::DashLine));
    triangle(xy(.64,.33),xy(.30,.60),xy(.15,.06),QPen(light,1.0));
    const auto d=xy(.3127,.3290);p.setPen(QPen(Qt::white,1));p.drawLine(d-QPointF(4,0),d+QPointF(4,0));
    p.drawLine(d-QPointF(0,4),d+QPointF(0,4)); Label(p,{d.x()+2,d.y()-15,28,13},"D65",light);
  } else {
    const QPointF center=r.center();Guide(p,{r.left(),center.y()},{r.right(),center.y()});Guide(p,{center.x(),r.top()},{center.x(),r.bottom()});
    p.setPen(QPen(rule,.55,Qt::DashLine));p.setBrush(Qt::NoBrush);
    for(double radius:{.125,.25,.375,.5})p.drawEllipse(center,r.width()*radius,r.height()*radius);
    const std::array<QColor,6> bars{Qt::red,Qt::yellow,Qt::green,Qt::cyan,Qt::blue,Qt::magenta};
    const QStringList names{"R","Y","G","C","B","M"};
    for(int i=0;i<6;++i){
      const double red=.75*bars[i].redF(),green=.75*bars[i].greenF(),blue=.75*bars[i].blueF();
      const double y=.2126*red+.7152*green+.0722*blue;
      const QPointF pos=point(.5+(blue-y)/1.8556,.5+(red-y)/1.5748);
      p.setPen(QPen(bars[i].lighter(130),.8));p.drawRect(QRectF(pos.x()-3,pos.y()-3,6,6));
      Label(p,{pos.x()+4,pos.y()-9,14,14},names[i],light);
    }
    Label(p,{r.left(),r.bottom()+2,r.width(),15},QStringLiteral("Cb →     Cr ↑"),ink);
  }
  p.restore();
}

void PlotExposure(QPainter &p,QRectF area,const FilmScopes &data) {
  if(data.witness.isNull())return;
  p.save();const QImage &frame=data.witness;
  const std::array<QColor,6> colors{QColor("#55477f"),QColor("#4373aa"),QColor("#5ba7b0"),
      QColor("#9ebd89"),QColor("#efc260"),QColor("#dd654c")};
  const std::array<int,7> edges{0,13,51,115,179,243,256};
  QImage mapped(frame.size(),QImage::Format_RGB32);std::array<quint64,6> total{};
  for(int y=0;y<frame.height();++y){
    const auto* src=reinterpret_cast<const QRgb*>(frame.constScanLine(y));auto* dst=reinterpret_cast<QRgb*>(mapped.scanLine(y));
    for(int x=0;x<frame.width();++x){
      const double l=.2126*qRed(src[x])+.7152*qGreen(src[x])+.0722*qBlue(src[x]);
      const int band=int(std::upper_bound(edges.begin()+1,edges.end(),qRound(l))-edges.begin())-1;
      dst[x]=colors[band].rgb();++total[band];
    }
  }
  const double gap=12,w=(area.width()-gap)/2;
  const double height=std::min(area.height()-62,w*9/16.);
  for(int i=0;i<2;++i){
    const QRectF slot(area.left()+i*(w+gap),area.top(),w,height);p.fillRect(slot,ground);
    QSizeF size=frame.size();size.scale(slot.size(),Qt::KeepAspectRatio);
    QRectF target(QPointF(),size);target.moveCenter(slot.center());Raster(p,target,i?mapped:frame);
  }
  const QStringList legends{"0–12","13–50","51–114","115–178","179–242","243–255"};
  const qreal width=area.width()/6;
  for(int i=0;i<6;++i){
    QRectF zone(area.left()+i*width,area.top()+height+10,width-2,5);p.fillRect(zone,colors[i]);
    Label(p,{zone.left(),zone.bottom()+1,width,16},legends[i],ink);
    Label(p,{zone.left(),zone.bottom()+16,width,16},QString::number(Ratio(total[i],quint64(frame.width())*frame.height()),'f',1)+"%",ink);
  }
  p.restore();
}
} // namespace lapian::report
