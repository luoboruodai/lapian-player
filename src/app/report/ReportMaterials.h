#pragma once

#include "app/report/Report.h"

class QWidget;

namespace lapian::report {

QWidget* CreateReportMaterials(const ReportData& data, QWidget* parent);
void UpdateReportMaterialView(QWidget* materials, const ReportData& data);

}  // namespace lapian::report
