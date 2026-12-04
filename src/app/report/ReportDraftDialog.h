#pragma once

#include "app/report/Report.h"
#include <functional>

class QWidget;
class QDialog;

namespace lapian::report {
QDialog* CreateReportDraftDialog(std::function<ReportData()> source,
                                 std::function<void(const QString&)> adopt, QWidget* parent);
}  // namespace lapian::report
