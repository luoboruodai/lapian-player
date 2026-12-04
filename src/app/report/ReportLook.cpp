#include "app/report/ReportLook.h"
#include "app/report/FilmAnalysis.h"
#include "app/report/Report.h"
#include <algorithm>
#include <cmath>

namespace lapian::report {
namespace {
const std::array<QString,12> hues{QStringLiteral("红"),QStringLiteral("橙"),QStringLiteral("黄"),
    QStringLiteral("黄绿"),QStringLiteral("绿"),QStringLiteral("青绿"),QStringLiteral("青"),
    QStringLiteral("青蓝"),QStringLiteral("蓝"),QStringLiteral("蓝紫"),QStringLiteral("紫红"),QStringLiteral("玫红")};
int HueBin(QColor c) { return ((c.hsvHue() + 15) % 360) / 30; }
int Percent(double share) { return qRound(100*share); }
}

ColorReading ReadLook(const QImage& source) {
  ColorReading result;
  if (source.isNull()) return result;
  const QImage rgb = source.convertToFormat(QImage::Format_RGB32);
  std::array<int,3> columns{};
  for (int y = 0; y < rgb.height(); ++y) {
    const auto *row = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
    for (int x = 0; x < rgb.width(); ++x) {
      const QColor c(row[x]);
      const double light = .2126*c.red()+.7152*c.green()+.0722*c.blue();
      result.luma += light;
      result.low += light < 64;
      result.high += light >= 192;
      result.saturation += c.hsvSaturationF();
      if (c.hsvSaturationF() >= .14 && c.value() >= 28) {
        ++result.hues[HueBin(c)];
        ++result.chromatic;
      }
      result.channels[0] += c.red(); result.channels[1] += c.green(); result.channels[2] += c.blue();
      const int zone = 3*x/rgb.width();
      result.thirds[zone] += light; ++columns[zone];
    }
  }
  const double count = double(rgb.width())*rgb.height();
  result.luma /= count; result.saturation /= count; result.high /= count; result.low /= count;
  result.chromatic /= count;
  for (double &hue : result.hues) hue /= count;
  for (int i=0;i<3;++i) {
    result.channels[i] /= count;
    if (columns[i]) result.thirds[i] /= columns[i];
  }
  return result;
}

QVector<int> SelectLooks(const QVector<ShotLook>& shots) {
  QVector<int> selected;
  if (shots.isEmpty()) return selected;
  // Prefer pictures with readable internal contrast; reject flat slates when alternatives exist.
  QVector<int> usable;
  for (int i=0;i<shots.size();++i) {
    const auto &s=shots[i].signal;
    if (s.luma > 8 && s.luma < 249 && (s.low < .97 && s.high < .97)) usable.append(i);
  }
  if (usable.isEmpty()) for (int i=0;i<shots.size();++i) usable.append(i);
  for (int role=0;role<3;++role) {
    int best=-1;
    double score=-1e9;
    for (int i : usable) {
      const auto &s=shots[i].signal;
      bool similar=false;
      for (int previous : selected) {
        const auto &other=shots[previous].signal;
        double difference=0;
        for (int k=0;k<3;++k) difference+=std::abs(s.channels[k]-other.channels[k])/3.;
        if (i==previous || (difference < 17 && std::abs(s.high-other.high)<.12 &&
                            std::abs(s.low-other.low)<.12)) similar=true;
      }
      if (similar) continue;
      const double value=role==0 ? s.luma/255. : role==1 ? s.saturation : -s.luma/255.;
      if (value>score) {best=i;score=value;}
    }
    if(best>=0) selected.append(best);
  }
  return selected;
}

QString DescribeShot(const ColorReading& s) {
  const auto dominant=std::max_element(s.hues.begin(),s.hues.end());
  QString text;
  if (s.high >= .50) text=QStringLiteral("亮部占画面 %1%，主要面积落在波形上方。").arg(Percent(s.high));
  else if (s.low >= .50) text=QStringLiteral("暗部占画面 %1%，主要面积压在波形下方。").arg(Percent(s.low));
  else text=QStringLiteral("中间调占画面 %1%，亮部占 %2%。").arg(Percent(1-s.low-s.high)).arg(Percent(s.high));
  if (s.chromatic == 0) {
    text += QStringLiteral("全幅取样都落在低饱和或近黑的范围。");
  } else if (s.chromatic < .04) {
    const QString area = s.chromatic < .001 ? QStringLiteral("不到 0.1%")
                                            : QStringLiteral("约 %1%").arg(100 * s.chromatic, 0, 'f', 1);
    text += QStringLiteral("有色像素只占全幅%1，其中以%2色最多。").arg(area, hues[dominant - s.hues.begin()]);
  } else {
    text += QStringLiteral("有色区域覆盖全幅约 %1%，其中约 %2% 归在%3色一组。")
        .arg(Percent(s.chromatic)).arg(Percent(*dominant/s.chromatic)).arg(hues[dominant-s.hues.begin()]);
  }
  return text;
}

QString DescribeFilmColor(const FilmAnalysis& film) {
  const auto &scopes=film.scopes;
  if (!scopes.pixels) return {};
  const auto &hist=scopes.hist[0];
  quint64 bright=0, dark=0;
  for (int i=0;i<64;++i) dark+=hist[i];
  for (int i=192;i<=255;++i) bright+=hist[i];
  const double light=double(bright)/scopes.pixels, shadow=double(dark)/scopes.pixels;
  QString text = light>.5 ? QStringLiteral("画面常把大块面积留给亮部，亮部占 %1%，暗部占 %2%。")
      : shadow>.5 ? QStringLiteral("暗调占据主要面积，亮部占 %1%，暗部占 %2%。")
      : QStringLiteral("亮部占 %1%，暗部占 %2%，其余取样落在中间调。");
  text=text.arg(Percent(light)).arg(Percent(shadow));
  double chromatic=0, peak=0; QColor dominant;
  for (const auto &ink : film.palette) {
    if (ink.color.hsvSaturationF()<.14 || ink.color.value()<28) continue;
    chromatic+=ink.share;
    if (ink.share>peak) {peak=ink.share;dominant=ink.color;}
  }
  if (peak>0 && chromatic>=.01) text+=QStringLiteral("在按色相归组的调色板中，%1色占全部取样的 %2%，是面积最大的有色组。").arg(hues[HueBin(dominant)]).arg(100*peak,0,'f',1);
  else text+=QStringLiteral("低饱和与近黑的取样占绝大多数。");
  if (film.intervals.size() >= 3) {
    const auto peak = std::max_element(film.intervals.begin(), film.intervals.end(),
         [](const auto& a, const auto& b) { return a.saturation < b.saturation; });
    const auto low = std::min_element(film.intervals.begin(), film.intervals.end(),
         [](const auto& a, const auto& b) { return a.saturation < b.saturation; });
    if (peak->saturation - low->saturation > .12)
      text += QStringLiteral("平均饱和度最高的测量窗在 %1 至 %2，达 %3%。")
             .arg(film.Timecode(peak->first),film.Timecode(peak->last)).arg(Percent(peak->saturation));
  }
  return text;
}

QString DescribeSpecimen(const QString& example) {
  const QString word=example.toLower();
  if(word.contains("mono") || word.contains(QStringLiteral("等宽")))
    return QStringLiteral("等宽。每个字符占相同横向空间，连续字母形成均匀的节拍。");
  if(word.contains("sans") || word.contains(QStringLiteral("无衬线")))
    return QStringLiteral("无衬线。观察笔画末端和字间空隙，短词的轮廓能在紧凑的行内辨认。");
  if(word.contains("serif") || word.contains(QStringLiteral("衬线")))
    return QStringLiteral("衬线。笔画末端伸出的短线让字母在相同字号下具有不同的轮廓。");
  if(word.contains(QStringLiteral("字重")))
    return QStringLiteral("字重对照。比较同一字形的粗细，可看到标题与较轻文字怎样分出层级。");
  return {};
}

QString ReportColorNotes(const ReportData& data) {
  QStringList lines;
  if (data.film) {
    const QString overall=DescribeFilmColor(*data.film);
    if (!overall.isEmpty()) lines << overall;
  }
  for (const auto &look : data.looks)
    lines << QStringLiteral("帧 %1　%2　%3").arg(look.frame).arg(look.heading,DescribeShot(look.signal));
  return lines.join('\n');
}
} // namespace lapian::report
