#pragma once

#include "app/report/ReportLook.h"
#include <QStringList>
#include <QVector>
#include <memory>

class QTemporaryDir;

namespace lapian::report {

struct ReportSource;
struct FilmAnalysis;

struct ReportFrame {
  qint64 frame = 0;
  QString timecode;
  QString label;
  QString note;
  QStringList images;
  bool marked = false;
};

struct ReportData {
  QString title;
  QString credit;
  QString purpose;
  QString analysis;
  QString format;
  QVector<ReportFrame> frames;
  QVector<ReportFrame> samples;
  // Frozen media identity/index used only to resolve exact editorial references at export.
  std::shared_ptr<const ReportSource> source;
  std::shared_ptr<QTemporaryDir> imageDirectory;
  std::shared_ptr<const FilmAnalysis> film;
  QVector<ShotLook> looks;
};

QString ReportColorNotes(const ReportData& data);
bool WriteReportPdf(const ReportData& data, const QString& path, QString* error);

}  // namespace lapian::report
