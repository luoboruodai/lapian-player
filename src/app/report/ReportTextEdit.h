#pragma once

#include "app/report/ReportReferences.h"
#include <QMimeData>
#include <QPlainTextEdit>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocumentFragment>

namespace lapian::report {
// The small reference mark is one editable character. Its attached addresses
// move with the text and participate in Qt's ordinary selection and undo.
class ReportTextEdit final : public QPlainTextEdit {
 public:
  using QPlainTextEdit::QPlainTextEdit;

  void setReportText(const QString &source) {
    auto cursor = textCursor();
    cursor.beginEditBlock();
    cursor.select(QTextCursor::Document);
    insertPassages(cursor, source);
    cursor.endEditBlock();
    cursor.movePosition(QTextCursor::Start);
    setTextCursor(cursor);
  }

  QString reportText() const { return manuscript(*document()); }

 protected:
  QMimeData *createMimeDataFromSelection() const override {
    auto *mime = QPlainTextEdit::createMimeDataFromSelection();
    QTextDocument selection;
    QTextCursor cursor(&selection);
    cursor.insertFragment(textCursor().selection());
    const QString source = manuscript(selection);
    if (source != selection.toPlainText()) {
      mime->setData(kMime, source.toUtf8());
      mime->setText(manuscript(selection, false));
    }
    return mime;
  }
  void insertFromMimeData(const QMimeData *mime) override {
    if (!mime || !mime->hasFormat(kMime)) {
      QPlainTextEdit::insertFromMimeData(mime);
      return;
    }
    auto cursor = textCursor();
    cursor.beginEditBlock();
    insertPassages(cursor, QString::fromUtf8(mime->data(kMime)));
    cursor.endEditBlock();
    setTextCursor(cursor);
  }

 private:
  static constexpr int kAddresses = QTextFormat::UserProperty + 1;
  static constexpr char kMime[] = "application/x-lapian-report-selection";
  static constexpr QChar kMark{0x203B};

  static void insertPassages(QTextCursor &cursor, const QString &source) {
    cursor.removeSelectedText();
    const auto lines = source.split('\n');
    for (int i = 0; i < lines.size(); ++i) {
      if (i) cursor.insertBlock(QTextBlockFormat(), QTextCharFormat());
      const auto part = ParseReportPassage(lines[i]);
      cursor.insertText(part.prose, QTextCharFormat());
      if (part.suffix.isEmpty()) continue;
      QTextCharFormat caption;
      caption.setProperty(kAddresses, part.suffix);
      caption.setToolTip(part.suffix.trimmed());
      caption.setVerticalAlignment(QTextCharFormat::AlignSuperScript);
      cursor.insertText(QString(kMark), caption);
      cursor.setCharFormat(QTextCharFormat());
    }
  }

  static QString manuscript(const QTextDocument &document, bool includeAddresses = true) {
    QStringList lines;
    for (auto block = document.begin(); block.isValid(); block = block.next()) {
      QString line, addresses;
      for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto fragment = it.fragment();
        QString text = fragment.text();
        const auto tag = fragment.charFormat().stringProperty(kAddresses);
        if (!tag.isEmpty() && text.contains(kMark)) {
          if (includeAddresses) addresses += tag;
          text.remove(kMark);
        }
        line += text;
      }
      lines << line + addresses;
    }
    return lines.join('\n');
  }
};
}  // namespace lapian::report
