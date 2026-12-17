#ifndef EDITORSTATUSBARBINDER_H
#define EDITORSTATUSBARBINDER_H

#include <QObject>
#include <QPointer>
#include <QSharedPointer>
#include <QVector>

#include "statusbar.h"

namespace vte {
class VTextEditor;
class VRichTextEditor;
} // namespace vte

namespace vnotex {

// Reusable View-layer glue that builds the editor status columns and wires a
// vte::VTextEditor's signals to a column-based StatusBar. Holds no services.
//
// Fixed column order (mirrors the embedded vtextedit StatusIndicator):
//   0 Widget  Vi input-mode widget
//   1 Label   cursor (line/col)
//   2 Spacer  stretch
//   3 Menu    spellcheck
//   4 Label   syntax
//   5 Label   mode
class EditorStatusBarBinder : public QObject {
  Q_OBJECT
public:
  explicit EditorStatusBarBinder(QObject *p_parent = nullptr);

  enum Column {
    ColViWidget = 0,
    ColCursor = 1,
    ColSpacer = 2,
    ColSpellCheck = 3,
    ColSyntax = 4,
    ColMode = 5,
  };

  // Build the 6-column def for @p_editor (may be null). Also records the editor
  // so the spellcheck callback can drive its setters. Call before
  // setStatusBarDef(). A null editor yields empty editor-derived columns; call
  // attach() later to populate them once the editor exists.
  StatusBarDef buildDef(vte::VTextEditor *p_editor = nullptr);

  // Connect the editor's signals to the bar and perform an initial sync.
  void attach(vte::VTextEditor *p_editor, StatusBar *p_bar);

  // Build and attach a 5-column def for vte::VRichTextEditor (omits spellcheck):
  //   0 Widget  Vi input-mode widget
  //   1 Label   cursor (line/col)
  //   2 Spacer  stretch
  //   3 Label   "RICHTEXT"
  //   4 Label   mode
  StatusBarDef buildRichTextDef(vte::VRichTextEditor *p_editor = nullptr);
  void attachRichText(vte::VRichTextEditor *p_editor, StatusBar *p_bar);

private:
  bool eventFilter(QObject *p_watched, QEvent *p_event) override;

  void syncCursor();
  void syncSyntax();
  void syncMode();
  void syncSpellCheck();
  void syncInputModeWidget(const QSharedPointer<QWidget> &p_widget);

  static QString formatCursorText(vte::VTextEditor *p_editor);

  // Editor mode label text with the " (Vi)" suffix stripped.
  static QString formatModeText(vte::VTextEditor *p_editor);

  QVector<StatusBarMenuItem> buildSpellCheckItems() const;

  vte::VTextEditor *m_editor = nullptr;

  vte::VRichTextEditor *m_richEditor = nullptr;
  QPointer<StatusBar> m_bar;
  QPointer<QWidget> m_inputModeWidget;
};

} // namespace vnotex

#endif // EDITORSTATUSBARBINDER_H
