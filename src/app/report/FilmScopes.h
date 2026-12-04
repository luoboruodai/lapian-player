#pragma once

#include <QImage>
#include <QVector>
#include <array>

namespace lapian::report {

struct FilmScopes {
  static constexpr int waveWidth = 512;
  static constexpr int chromaSide = 1024;
  static constexpr int xySide = 1024;
  // Waveforms use image x, then code value; chromaticity grids use y, then x.
  std::array<QVector<quint64>, 4> waves; // Y', R', G', B'
  std::array<std::array<quint64, 256>, 4> hist{};
  QVector<quint64> vectors, xy;
  quint64 pixels = 0, xyPixels = 0, blackPixels = 0, neutral = 0;
  qint64 frames = 0, calibratedFrames = 0;
  QSize sampleSize;
  QImage witness;
  qint64 witnessFrame = -1;

  void Add(const QImage &rgb, int primaries, int transfer);
  int Percentile(int channel, int percent) const;
};
} // namespace lapian::report
