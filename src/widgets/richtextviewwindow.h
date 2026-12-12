#ifndef RICHTEXTVIEWWINDOW_H
#define RICHTEXTVIEWWINDOW_H

#include "viewwindow2.h"

#include <QVector>

class QAction;
class QToolBar;

namespace vnotex {
class InlineBanner;
class RichTextViewer;
class RichTextViewerAdapter;

// Concrete ViewWindow2 subclass for RichText (.vhtml) files.
// Hosts a Tiptap WYSIWYG editor inside QWebEngineView with native Qt toolbar
// actions and synchronous HTML mirroring via RichTextViewerAdapter.
class RichTextViewWindow : public ViewWindow2 {
  Q_OBJECT
public:
  explicit RichTextViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                              QWidget *p_parent = nullptr);
  ~RichTextViewWindow() override;

  QString getLatestContent() const override;

  void setMode(ViewWindowMode p_mode) override;

  bool isPrintSupported() const override { return false; }

public slots:
  void handleThemeChanged() override;

protected slots:
  void setModified(bool p_modified) override;

protected:
  void syncEditorFromBuffer() override;

  void scrollUp() override;

  void scrollDown() override;

  void zoom(bool p_zoomIn) override;

  void resetZoom() override;

  QString selectedText() const override;

private:
  void setupUI();
  void setupViewer();
  void setupToolBar();
  void syncToolBarState();
  void updateEditability();
  void handleTypeLink();
  void handleInsertTable(int p_bodyRows, int p_columns);
  void handleInsertTableDialog();
  void handleOpenLink(const QString &p_href);
  QString buildThemeCss() const;
  bool canEditBuffer() const;

  RichTextViewer *m_viewer = nullptr;
  RichTextViewerAdapter *m_adapter = nullptr;
  InlineBanner *m_unsupportedBanner = nullptr;

  QAction *m_undoAction = nullptr;
  QAction *m_redoAction = nullptr;
  QAction *m_headingAction = nullptr;
  QVector<QAction *> m_headingLevelActions;
  QAction *m_boldAction = nullptr;
  QAction *m_italicAction = nullptr;
  QAction *m_strikeAction = nullptr;
  QAction *m_markAction = nullptr;
  QAction *m_unorderedListAction = nullptr;
  QAction *m_orderedListAction = nullptr;
  QAction *m_todoListAction = nullptr;
  QAction *m_codeAction = nullptr;
  QAction *m_codeBlockAction = nullptr;
  QAction *m_quoteAction = nullptr;
  QAction *m_linkAction = nullptr;
  QAction *m_tableAction = nullptr;

  bool m_propagateEditorToBuffer = false;
  QAction *m_horizontalRuleAction = nullptr;
  bool m_sourceAvailable = false;
  bool m_viewerInitialized = false;
};

} // namespace vnotex

#endif // RICHTEXTVIEWWINDOW_H
