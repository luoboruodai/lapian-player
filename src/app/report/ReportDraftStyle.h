#pragma once

#include "app/ui/Tokens.h"
#include <QString>
#include <utility>

namespace lapian::report {
inline QString ReportDraftStyle() {
  using namespace lapian::ui;
  QString qss = QStringLiteral(R"QSS(
    #reportDraftDialog { color: @text; background: @surface; }
    #reportDraftScroll, #reportDraftPage { background: @surface; border: none; }
    #draftToolbar { background: @band; border-bottom: 1px solid @border; }
    #draftFooter { background: @band; border-top: 1px solid @border; }
    #reportDraftDialog QLabel#draftBadge { color: @dim; background: @bg; border: 1px solid @strong; border-radius: 4px; padding: 2px 7px; }
    #reportDraftDialog QLabel#draftBadge[connected="true"] { color: @ok; border-color: @greenline; background: @green; }
    #reportDraftDisclosure { color: @dim; }
    #reportDraftDialog QLineEdit, #reportDraftDialog QComboBox, #reportDraftDialog QPlainTextEdit {
      background: @bg; color: @text; border: 1px solid @strong; border-radius: 4px; padding: 6px 8px; selection-background-color: @selected;
    }
    #reportDraftDialog QLineEdit:focus, #reportDraftDialog QComboBox:focus, #reportDraftDialog QPlainTextEdit:focus { border-color: @accent; }
    #reportDraftDialog QComboBox { padding-right: 25px; }
    #reportDraftDialog QComboBox::drop-down { width: 30px; border: none; background: transparent; }
    #reportDraftDialog QComboBox::down-arrow { image: none; }
    #reportDraftDialog #reportDraftModel { background: @band; border-color: @strong; min-height: 28px; padding: 7px 26px 7px 12px; }
    #reportDraftDialog #reportDraftModel:hover { border-color: @accent; }
    #reportDraftDialog QComboBox:disabled, #reportDraftDialog QLineEdit:disabled { color: @dim; border-color: @border; }
    #reportDraftDialog QComboBox QAbstractItemView { background: @band; color: @text; border: 1px solid @strong; outline: none; selection-background-color: @selected; }
    #reportDraftDialog QCheckBox { color: @dim; }
    #reportDraftDialog #reportDraftText { padding: 10px; }
    #reportDraftDialog QPushButton { background: @band; color: @text; border: 1px solid @strong; border-radius: 4px; min-height: 18px; padding: 5px 10px; }
    #reportDraftDialog QPushButton:hover { background: @hover; }
    #reportDraftDialog QPushButton:focus { border-color: @accent; }
    #reportDraftDialog #reportDraftRefreshModels, #reportDraftDialog #reportDraftReconfigure { color: @dim; background: transparent; border-color: transparent; }
    #reportDraftDialog #reportDraftRefreshModels:hover, #reportDraftDialog #reportDraftReconfigure:hover { color: @text; background: @hover; }
    #reportDraftDialog #reportDraftConnect, #reportDraftDialog #reportDraftGenerate, #reportDraftDialog #reportDraftUse { background: @accent; color: @bg; border-color: @accent; font-weight: 600; }
    #reportDraftDialog #reportDraftGenerate[secondary="true"] { background: @band; color: @text; border-color: @strong; font-weight: 400; }
    #reportDraftDialog #reportDraftConnect:hover, #reportDraftDialog #reportDraftGenerate:hover, #reportDraftDialog #reportDraftUse:hover { background: #78a2f4; }
    #reportDraftDialog QPushButton:disabled, #reportDraftDialog #reportDraftConnect:disabled, #reportDraftDialog #reportDraftGenerate:disabled, #reportDraftDialog #reportDraftUse:disabled { background: @surface; color: @dim; border-color: @border; }
    #reportDraftDialog #reportDraftStatus { color: @dim; }
    #reportDraftDialog #reportDraftStatus[error="true"] { color: @error; background: @errorbg; border: 1px solid @errorline; border-radius: 4px; }
    #reportDraftDialog #reportDraftProgress { background: @surface; border: none; }
    #reportDraftDialog #reportDraftProgress[idle="true"] { background: transparent; }
    #reportDraftDialog #reportDraftProgress::chunk { background: @accent; }
    #reportDraftDialog #reportDraftProgress[idle="true"]::chunk { background: transparent; }
  )QSS");
  const std::pair<const char*, const char*> colors[] = {{"@bg", kColorAppBg},
                                                        {"@text", kColorText},
                                                        {"@surface", kColorSurface},
                                                        {"@border", kColorBorder},
                                                        {"@strong", kColorBorderStrong},
                                                        {"@dim", kColorTextDim},
                                                        {"@selected", kColorAccentOnBg},
                                                        {"@accent", kColorAccent},
                                                        {"@hover", kColorSurface3},
                                                        {"@band", kColorSurface2},
                                                        {"@ok", kColorOk},
                                                        {"@greenline", kColorOkBorder},
                                                        {"@green", kColorOkBg},
                                                        {"@errorline", kColorErrBorder},
                                                        {"@errorbg", kColorErrBg},
                                                        {"@error", kColorErr}};
  for (const auto& [name, value] : colors)
    qss.replace(QString::fromLatin1(name), QString::fromLatin1(value));
  return qss;
}
}  // namespace lapian::report
