#ifndef COMMENTPROVIDER_H
#define COMMENTPROVIDER_H

#include <QObject>
#include <QString>

#include <core/services/commenttypes.h>

namespace vnotex {

// Per-ViewWindow handle onto that window's comments, mirroring OutlineProvider.
//
// It exists so the comment dock can be re-pointed at whatever window is current
// without knowing the document type, just as MainWindow2 re-points the Outline
// dock on currentViewWindowChanged.
//
// This is a pure DATA + SIGNALS object: it never writes the store, and it holds
// no service. The dock emits intents into it; CommentController listens and owns
// every mutation.
class CommentProvider : public QObject {
  Q_OBJECT

public:
  explicit CommentProvider(QObject *p_parent = nullptr);

  const CommentSet &getComments() const;

  // Called by the owning window/controller when the set changes.
  void setComments(const CommentSet &p_comments);

  const QString &getSelectedId() const;

  void setSelectedId(const QString &p_id);

  // Whether this window can accept edits at all (a read-only notebook, or a
  // file whose store could not be located, cannot).
  bool isEditable() const;

  void setEditable(bool p_editable);

signals:
  void commentsChanged();

  void selectionChanged();

  void editableChanged();

  // Ask the dock to deliver its debounced edit synchronously while the current
  // controller is still connected, before a flush, close or tab reuse.
  void flushPendingTextEditRequested();

  // Ask the owning window (e.g. a PDF inline free-text editor) to commit any
  // view-side draft synchronously before exporting the full comment set.
  // Slots that fail must set *p_ok to false so export aborts instead of
  // writing stale data.
  void flushBeforeExportRequested(bool *p_ok);

  // === Intents, emitted BY the view, consumed by CommentController ===

  void activateRequested(const QString &p_id);

  void textEditRequested(const QString &p_id, const QString &p_text);

  void colorChangeRequested(const QString &p_id, const QString &p_color);

  void deleteRequested(const QString &p_id);

  // The owning window resolves its current document selection, not the dock.
  void reattachRequested(const QString &p_id);

private:
  CommentSet m_comments;

  QString m_selectedId;

  bool m_editable = true;
};

} // namespace vnotex

#endif // COMMENTPROVIDER_H
