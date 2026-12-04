#pragma once

#include "app/ui/Tokens.h"
#include <QString>
#include <utility>

namespace lapian::report {
inline QString ReportWorkspaceStyle() {
  using namespace lapian::ui;
  QString qss = QStringLiteral(R"QSS(
    #reportDialog { background: @bg; }
    #reportHeader { background: @surface; border-bottom: 1px solid @border; }
    #reportTitle { background: transparent; color: @text; border: 1px solid transparent; padding: 3px 2px; }
    #reportTitle:focus { border-bottom-color: @accent; }
    #reportSpec { color: @dim; background: transparent; border: none; padding: 3px 8px; }
    #reportRefreshMaterials, #reportAiDraft { color: @text; background: transparent; border: 1px solid transparent; border-radius: 3px; padding: 4px 7px; }
    #reportRefreshMaterials:hover, #reportAiDraft:hover { background: @hover; }
    #reportRefreshMaterials:focus, #reportAiDraft:focus { border-color: @accent; }
    #reportExport { color: @bg; background: @accent; border: 1px solid @accent; border-radius: 3px; padding: 5px 9px; font-weight: 600; }
    #reportExport:hover { background: #80a7f4; }
    #reportExport:pressed { background: #507ed4; }
    #reportExport:focus { border-color: @text; }
    #reportWorkspace::handle { background: @border; }
    #reportRail { background: @bg; }
    #reportFrameReadout { background: @surface; border-top: 1px solid @border; border-bottom: 1px solid @border; }
    #reportFrameTimecode { color: @text; }
    #reportFrameNumber, #reportFrameName, #reportFrameIndex { color: @dim; }
    #reportFrameNote { color: @dim; background: @surface; border: none; padding: 4px 12px; }
    #reportMaterials { background: @surface; border: none; outline: none; }
    #reportInspector { background: @surface; border: none; }
    #reportInspectorPages, #reportDetailsScroll, #reportDetails { background: @surface; border: none; }
    #reportAnalysis { background: @surface; color: @text; border: none; padding: 12px 14px; selection-background-color: @selected; }
    #reportDetails QLineEdit { background: @surface2; color: @text; border: 1px solid @strong; border-radius: 3px; padding: 6px 8px; }
    #reportDetails QLineEdit:focus { border-color: @accent; }
    #reportDetails QLabel { color: @dim; }
    #reportInspectorTabs, #reportSourceTabs { background: @surface2; border-bottom: 1px solid @border; }
    #reportViewTabs { background: @surface; border-bottom: 1px solid @border; }
    #reportViewTabs::tab, #reportInspectorTabs::tab, #reportSourceTabs::tab { color: @dim; background: transparent; border: none; border-bottom: 2px solid transparent; padding: 7px 11px; }
    #reportViewTabs::tab:selected, #reportInspectorTabs::tab:selected, #reportSourceTabs::tab:selected { color: @text; background: @surface; border-bottom-color: @accent; }
    #reportViewTabs::tab:hover, #reportInspectorTabs::tab:hover, #reportSourceTabs::tab:hover { background: @hover; }
    #reportFooter { background: @surface; border-top: 1px solid @border; }
    #reportFilename { color: @dim; }
    #reportStatus { color: @dim; background: @chip; border: 1px solid @border; border-radius: 9px; padding: 2px 7px; }
    #reportStatus[saved="true"] { color: @ok; background: @okbg; border-color: @okborder; }
    #reportClose { color: @dim; background: transparent; border: 1px solid transparent; border-radius: 3px; padding: 2px 5px; }
    #reportClose:hover { color: @text; background: @hover; }
    #reportClose:focus { border-color: @accent; }
  )QSS");
  const std::pair<const char*, const char*> colors[] = {{"@selected", kColorAccentOnBg},
                                                        {"@surface2", kColorSurface2},
                                                        {"@surface", kColorSurface},
                                                        {"@border", kColorBorder},
                                                        {"@strong", kColorBorderStrong},
                                                        {"@text", kColorText},
                                                        {"@dim", kColorTextDim},
                                                        {"@chip", kColorChipBg},
                                                        {"@bg", kColorAppBg},
                                                        {"@accent", kColorAccent},
                                                        {"@hover", kColorSurface3},
                                                        {"@okborder", kColorOkBorder},
                                                        {"@okbg", kColorOkBg},
                                                        {"@ok", kColorOk}};
  for (const auto& [name, color] : colors)
    qss.replace(QString::fromLatin1(name), QString::fromLatin1(color));
  return qss;
}
}  // namespace lapian::report
