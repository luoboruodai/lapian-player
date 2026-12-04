#pragma once

#include <QImage>
#include <QString>
#include <QVector>
#include <array>

namespace lapian::report {
struct ReportData;
struct FilmAnalysis;

struct ColorReading {
  double luma = 0, saturation = 0;
  double low = 0, high = 0, chromatic = 0;
  std::array<double, 3> channels{};
  std::array<double, 3> thirds{};
  std::array<double, 12> hues{};
};

struct ShotLook {
  qint64 frame = -1;
  QImage image;
  ColorReading signal;
  QString heading;
};

ColorReading ReadLook(const QImage &image);
QVector<int> SelectLooks(const QVector<ShotLook>& candidates);
QString DescribeShot(const ColorReading& signal);
QString DescribeFilmColor(const FilmAnalysis& film);
QString DescribeSpecimen(const QString& specimen);
} // namespace lapian::report
