#pragma once
#include <QImage>
#include <QRectF>
#include <QString>
#include <QVector>

namespace lapian::report {
struct TextLine {
  QString text;
  QRectF box; // Unit coordinates, measured from the top left.
};
bool ReadFilmText(const QImage &image, QVector<TextLine> *lines);
} // namespace lapian::report
