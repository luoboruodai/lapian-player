#pragma once
#include <QRectF>

class QPainter;
namespace lapian::report {
struct FilmScopes;
enum class WaveView { Luma, Parade, Overlay };
void PlotWave(QPainter &p, QRectF area, const FilmScopes &data, WaveView view);
void PlotHistogram(QPainter &p, QRectF area, const FilmScopes &data);
void PlotChromaticity(QPainter &p, QRectF area, const FilmScopes &data, bool cie);
void PlotExposure(QPainter &p, QRectF area, const FilmScopes &data);
} // namespace lapian::report
