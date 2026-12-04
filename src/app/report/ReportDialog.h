#pragma once

#include "app/report/Report.h"
#include <functional>

class QDialog;

namespace lapian::report {

// The caller shows this independent window and retains its temporary images.
// Closing the window deletes it after any unsaved-edit confirmation.
QDialog* CreateReportWindow(ReportData data, std::function<void()> refresh = {});
void UpdateReportMaterials(QDialog* window, ReportData data);

}  // namespace lapian::report
