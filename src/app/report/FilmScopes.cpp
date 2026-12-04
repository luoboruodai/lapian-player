#include "app/report/FilmScopes.h"
#include <algorithm>
#include <cmath>
extern "C" {
#include <libavutil/pixfmt.h>
}

namespace lapian::report {
namespace {
// Scene-linear reconstruction from the transfer characteristic tagged on SDR media.
std::array<double, 256> LinearTable(bool srgb) {
  std::array<double, 256> v{};
  for (int i = 0; i < 256; ++i) {
    const double e = i / 255.;
    v[i] = srgb ? (e <= .04045 ? e / 12.92 : std::pow((e + .055) / 1.055, 2.4))
                : (e < .081 ? e / 4.5 : std::pow((e + .099) / 1.099, 1. / .45));
  }
  return v;
}

int Cell(double unit, int bins) {
  return std::clamp(int(unit * bins), 0, bins - 1);
}
} // namespace

void FilmScopes::Add(const QImage &rgb, int primaries, int transfer) {
  if (rgb.isNull()) return;
  if (waves[0].isEmpty()) {
    for (auto &plane : waves) plane.fill(0, waveWidth * 256);
    vectors.fill(0, chromaSide * chromaSide);
  }
  static const auto bt709 = LinearTable(false), srgb = LinearTable(true);
  const auto &linear = transfer == AVCOL_TRC_IEC61966_2_1 ? srgb : bt709;
  const bool calibrated = primaries == AVCOL_PRI_BT709 &&
      (transfer == AVCOL_TRC_BT709 || transfer == AVCOL_TRC_IEC61966_2_1);
  if (calibrated) {
    if (xy.isEmpty()) xy.fill(0, xySide * xySide);
    ++calibratedFrames;
  }
  std::array<quint64*, 4> wave{};
  for (int c = 0; c < 4; ++c) wave[c] = waves[c].data();
  auto *chroma = vectors.data();
  auto *cie = calibrated ? xy.data() : nullptr;
  QSize grid = rgb.size();
  if (std::max(grid.width(), grid.height()) > waveWidth)
    grid.scale(waveWidth, waveWidth, Qt::KeepAspectRatio);
  grid = grid.expandedTo({1, 1});
  sampleSize = grid;
  std::array<int, waveWidth> sourceX{}, waveOffset{};
  for (int x = 0; x < grid.width(); ++x) {
    sourceX[x] = (2*x+1) * rgb.width() / (2*grid.width());
    waveOffset[x] = (2*x+1) * waveWidth / (2*grid.width()) * 256;
  }
  for (int y = 0; y < grid.height(); ++y) {
    const int sy = (2*y+1) * rgb.height() / (2*grid.height());
    const auto *row = reinterpret_cast<const QRgb*>(rgb.constScanLine(sy));
    for (int x = 0; x < grid.width(); ++x) {
      const auto rgbValue = row[sourceX[x]];
      const int r = qRed(rgbValue), g = qGreen(rgbValue), b = qBlue(rgbValue);
      const double l = .2126*r + .7152*g + .0722*b;
      const int code = qRound(l), offset = waveOffset[x];
      ++hist[0][code]; ++hist[1][r]; ++hist[2][g]; ++hist[3][b];
      ++wave[0][offset + code]; ++wave[1][offset + r];
      ++wave[2][offset + g]; ++wave[3][offset + b];
      const double cb = (b-l)/(255.*1.8556), cr = (r-l)/(255.*1.5748);
      ++chroma[Cell(cr+.5,chromaSide)*chromaSide + Cell(cb+.5,chromaSide)];
      if (cb*cb + cr*cr < .03*.03) ++neutral;
      if (!(r|g|b)) { ++blackPixels; continue; }
      if (cie) {
        const double lr = linear[r], lg = linear[g], lb = linear[b];
        const double X = .4123908*lr + .3575843*lg + .1804808*lb;
        const double Y = .2126390*lr + .7151687*lg + .0721923*lb;
        const double Z = .0193308*lr + .1191948*lg + .9505322*lb;
        const double sum = X + Y + Z;
        const int ix = Cell(X/(sum*.8),xySide), iy = Cell(Y/(sum*.9),xySide);
        ++cie[iy*xySide + ix];
        ++xyPixels;
      }
    }
  }
  pixels += quint64(grid.width())*grid.height();
  ++frames;
}

int FilmScopes::Percentile(int channel, int percent) const {
  if (!pixels) return -1;
  const auto rank = std::max<quint64>(1, quint64(std::ceil(pixels * (std::clamp(percent,0,100)/100.))));
  quint64 seen = 0;
  for (int i = 0; i < 256; ++i) {
    seen += hist.at(channel)[i];
    if (seen >= rank) return i;
  }
  return 255;
}
} // namespace lapian::report
