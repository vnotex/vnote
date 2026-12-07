#ifndef SIMPLEMARKDOWNEDITOR_H
#define SIMPLEMARKDOWNEDITOR_H

#include <vtextedit/vmarkdowneditor.h>

#include <functional>

class QShortcut;
class QToolBar;

namespace vnotex {
class ServiceLocator;

// In-memory Markdown source editor. Requires ThemeService and ConfigMgr2, but no buffer or view
// window. Like setPlainText(), inherited setText() loads literal source, never auto-detected HTML.
class SimpleMarkdownEditor : public vte::VMarkdownEditor {
  Q_OBJECT
public:
  enum class SourcePolicy { Concealed, Literal };

  explicit SimpleMarkdownEditor(ServiceLocator &p_services, QWidget *p_parent = nullptr,
                                SourcePolicy p_sourcePolicy = SourcePolicy::Concealed);

  QString toPlainText() const;

  // Override this instance's font size in whole points (minimum 2), including after theme changes.
  // Nonpositive values restore the active theme's size. Markdown heading size offsets are retained.
  void setFontPointSize(int p_pointSize);

  // Optional document context (notebook, base directory for relative links, and buffer ID for
  // attachment lookup/creation). Empty values disable those features.
  void setDocumentContext(const QString &p_notebookId, const QString &p_baseDir = QString(),
                          const QString &p_bufferId = QString());

  // Optional factory invoked before opening a modal insertion dialog. The returned predicate is
  // checked after the dialog closes; returning false aborts insertion and rolls back created
  // resources.
  using InsertionGuardFactory = std::function<std::function<bool()>()>;
  void setInsertionGuardFactory(InsertionGuardFactory p_factory);

public slots:
  void setPlainText(const QString &p_text);

signals:
  void textChanged();

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void setupToolBar();
  void refreshToolBarIcons();
  void typeLink();
  void typeTable();

  ServiceLocator &m_services;
  const SourcePolicy m_sourcePolicy;
  int m_fontPointSize = 0;
  QToolBar *m_toolBar = nullptr;
  QList<QShortcut *> m_formattingShortcuts;
  QString m_documentNotebookId;
  QString m_documentBaseDir;
  QString m_documentBufferId;
  InsertionGuardFactory m_insertionGuardFactory;
};
} // namespace vnotex

#endif // SIMPLEMARKDOWNEDITOR_H
