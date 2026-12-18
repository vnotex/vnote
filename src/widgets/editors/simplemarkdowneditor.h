#ifndef SIMPLEMARKDOWNEDITOR_H
#define SIMPLEMARKDOWNEDITOR_H

#include <core/markdowneditorconfig.h>
#include <core/nodeidentifier.h>
#include <vtextedit/vmarkdowneditor.h>

#include <QPoint>
#include <QPointer>
#include <QScopedPointer>
#include <functional>

class QAction;
class QContextMenuEvent;
class QMenu;
class QMimeData;
class QMouseEvent;
class QShortcut;
class QToolBar;

namespace vnotex {
class HookManager;
class ServiceLocator;
// In-memory Markdown source editor. Requires ThemeService and ConfigMgr2, but no buffer or view
// window. Like setPlainText(), inherited setText() loads literal source, never auto-detected HTML.
class SimpleMarkdownEditor : public vte::VMarkdownEditor {
  Q_OBJECT
public:
  enum class SourcePolicy { Concealed, Literal };
  enum class LinkActivationType { CtrlClick, ContextMenu };
  Q_ENUM(LinkActivationType)

  explicit SimpleMarkdownEditor(ServiceLocator &p_services, QWidget *p_parent = nullptr,
                                SourcePolicy p_sourcePolicy = SourcePolicy::Concealed);
  ~SimpleMarkdownEditor() override;

  QString toPlainText() const;

  // Override this instance's font size in whole points (minimum 2), including after theme changes.
  // Nonpositive values restore the active theme's size. Markdown heading size offsets are retained.
  void setFontPointSize(int p_pointSize);

  // Optional document context (notebook, base directory for relative links, and buffer ID for
  // attachment lookup/creation and file-backed images). Empty values disable those features.
  void setDocumentContext(const QString &p_notebookId, const QString &p_baseDir = QString(),
                          const QString &p_bufferId = QString());

  // Optional factory invoked before opening a modal insertion dialog. The returned predicate is
  // checked after the dialog closes; returning false aborts insertion and rolls back created
  // resources.
  using InsertionGuardFactory = std::function<std::function<bool()>()>;
  void setInsertionGuardFactory(InsertionGuardFactory p_factory);

  // Prepend Open Link / Copy Link actions to p_menu before p_before when viewport position
  // p_viewportPos lies on a parsed Markdown link and there is no active selection.
  // Optional p_guard is rechecked before executing Open Link or Copy Link.
  bool prependLinkMenuAt(QMenu *p_menu, QAction *p_before, const QPoint &p_viewportPos,
                         std::function<bool()> p_guard = {});

public slots:
  void setPlainText(const QString &p_text);

signals:
  void textChanged();
  void imageInserted(const QString &p_url);

  // Parser-cleaned Markdown destination, before resource/path resolution.
  void linkActivated(const QString &p_url, LinkActivationType p_activationType);
  void createdLinkInserted(const QString &p_sourceBufferId, const NodeIdentifier &p_target);

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void setupToolBar();
  void refreshConfig(bool p_refreshToolBarIcons);
  void handleEditorConfigChanged();
  void refreshToolBarIcons();
  void updateImageAction();
  void updateImagePreview();
  void typeImage(const QMimeData *p_source);
  void typeLink();
  void typeTable();
  void handleContextMenuEvent(QContextMenuEvent *p_event, bool *p_handled,
                              QScopedPointer<QMenu> *p_menu);
  void handleMouseReleased(QMouseEvent *p_event);
  bool prependLinkMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                       std::function<bool()> p_guard = {});
  QString resolveLinkUrlAt(int p_cursorPos) const;
  QString resolveLinkUrl(const QString &p_linkText) const;
  QString resolveBaseDir() const;

  ServiceLocator &m_services;
  const SourcePolicy m_sourcePolicy;
  MarkdownEditorConfig::ConcealmentMode m_concealmentMode =
      MarkdownEditorConfig::ConcealmentMode::None;
  QPointer<HookManager> m_hookManager;
  int m_editorConfigHookId = -1;
  int m_fontPointSize = 0;
  QToolBar *m_toolBar = nullptr;
  QList<QShortcut *> m_formattingShortcuts;
  QAction *m_imageAction = nullptr;
  QShortcut *m_imageShortcut = nullptr;
  QString m_documentNotebookId;
  QString m_documentBaseDir;
  QString m_documentBufferId;
  InsertionGuardFactory m_insertionGuardFactory;
  QPoint m_linkPressPosition;
  bool m_linkPressActive = false;
  bool m_linkSelectionDrag = false;
};
} // namespace vnotex

#endif // SIMPLEMARKDOWNEDITOR_H
