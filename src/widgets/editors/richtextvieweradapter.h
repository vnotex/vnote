#ifndef RICHTEXTVIEWERADAPTER_H
#define RICHTEXTVIEWERADAPTER_H

#include "webviewadapter.h"

#include <QJsonObject>
#include <QString>

namespace vnotex {

// QWebChannel bridge between RichTextViewWindow (C++) and Tiptap (JS).
// Mirrors the latest HTML snapshot in C++ so ViewWindow2::getLatestContent()
// remains synchronous without nested event loops.
class RichTextViewerAdapter : public WebViewAdapter {
  Q_OBJECT
public:
  struct SelectionState {
    bool m_editable = false;
    int m_headingLevel = 0;
    bool m_bold = false;
    bool m_italic = false;
    bool m_underline = false;
    bool m_strike = false;
    bool m_highlight = false;
    bool m_code = false;
    bool m_codeBlock = false;
    bool m_blockquote = false;
    bool m_bulletList = false;
    bool m_orderedList = false;
    bool m_taskList = false;
    bool m_link = false;
    QString m_linkHref;
    QString m_selectedText;
    bool m_inTable = false;
    bool m_canMergeCells = false;
    bool m_canSplitCell = false;
    bool m_canAddRowBefore = false;
    bool m_canAddRowAfter = false;
    bool m_canDeleteRow = false;
    bool m_canAddColumnBefore = false;
    bool m_canAddColumnAfter = false;
    bool m_canDeleteColumn = false;
    bool m_canDeleteTable = false;
    QString m_tableCellAlign;
    bool m_canUndo = false;
    bool m_canRedo = false;

    static SelectionState fromJson(const QJsonObject &p_obj);
  };

  explicit RichTextViewerAdapter(QObject *p_parent = nullptr);
  ~RichTextViewerAdapter() override = default;

  // Seed C++ cached HTML, advance load generation, and load into Tiptap.
  void loadContent(const QString &p_html, bool p_editable);

  void setEditable(bool p_editable);

  void execCommand(const QString &p_command, const QJsonObject &p_args = QJsonObject());

  void applyThemeCss(const QString &p_css);

  void scroll(bool p_up);

  // Latest HTML mirrored from JS (or seeded by loadContent before any edit).
  const QString &cachedHtml() const { return m_cachedHtml; }

  quint64 loadGeneration() const { return m_loadGeneration; }
  int dirtyRev() const { return m_dirtyRev; }
  int syncedRev() const { return m_syncedRev; }
  bool isSynced() const { return m_dirtyRev <= m_syncedRev; }

  const SelectionState &selectionState() const { return m_selectionState; }

  // Slots invoked from JS via QWebChannel.
public slots:
  void notifyDirty(quint64 p_generation, int p_rev);

  void syncHtml(quint64 p_generation, int p_rev, const QString &p_html);

  void setSelectionState(const QJsonObject &p_state);

  void requestSave();

  void openLink(const QString &p_href);

  void copyHtml(const QString &p_html);

  // Signals consumed on the C++ side.
signals:
  void dirtyChanged(bool p_dirty);

  void contentSynced(int p_rev);

  void selectionStateChanged();

  void saveRequested();

  void copyHtmlRequested(const QString &p_html);

  void linkOpenRequested(const QString &p_href);

  // Signals connected on the JS side via QWebChannel.
signals:
  void loadContentRequested(quint64 p_generation, const QString &p_html, bool p_editable);

  void setEditableRequested(bool p_editable);

  void commandRequested(const QString &p_command, const QJsonObject &p_args);

  void themeCssRequested(const QString &p_css);

  void scrollRequested(bool p_up);

private:
  QString m_cachedHtml;
  quint64 m_loadGeneration = 0;
  int m_dirtyRev = 0;
  int m_syncedRev = 0;
  SelectionState m_selectionState;
};

} // namespace vnotex

#endif // RICHTEXTVIEWERADAPTER_H
