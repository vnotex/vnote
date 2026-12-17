#ifndef MARKDOWNCOMMENTS_H
#define MARKDOWNCOMMENTS_H

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSharedPointer>

class QAction;
class QMenu;
class QToolBar;

namespace vnotex {
class CommentProvider;
class MarkdownCommentSession;
class MarkdownViewWindow2;
class PdfAnnotationToolBar;
struct NodeIdentifier;

// Per-window projections of a single comment set shared by all views of a buffer.
class MarkdownComments : public QObject {
  Q_OBJECT
public:
  explicit MarkdownComments(MarkdownViewWindow2 &p_window);

  bool supported() const;
  QSharedPointer<CommentProvider> provider() const;
  void addTool(QToolBar *p_toolbar);
  void connectEditor();
  void connectReader();
  void syncSource(const QString &p_source, bool p_modified);
  void sourceChanged(int p_position, int p_removed, int p_added);
  void refresh(const QString &p_scrollId = {});
  void retarget(const NodeIdentifier &p_id);
  void flush();
  void unbind();

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override;

private:
  void bind(const QString &p_source);
  void updateEditable();
  void addSelectionAction(QMenu *p_menu, bool p_reader);
  void syncReaderTool();
  void requestHighlight(const QString &p_reattachId = {});
  void addHighlight(int p_start, int p_end, const QString &p_reattachId);
  void activate(const QString &p_id);
  void clearLayers();
  bool readerCurrent() const;

  MarkdownViewWindow2 &m_window;
  QPointer<MarkdownCommentSession> m_session;
  QSharedPointer<CommentProvider> m_provider;
  PdfAnnotationToolBar *m_tools = nullptr;
  QAction *m_separator = nullptr;
  QAction *m_highlight = nullptr;
  QString m_color;
  QHash<QString, int> m_layers;
  bool m_newCommand = false;
  bool m_readerSelection = false;
  int m_bom = 0;
  QString m_pendingScroll;
};
} // namespace vnotex

#endif // MARKDOWNCOMMENTS_H
