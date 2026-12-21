#ifndef MARKDOWNCOMMENTANCHORTRACKER_H
#define MARKDOWNCOMMENTANCHORTRACKER_H

#include <deque>

#include <QHash>

#include <core/services/commenttypes.h>

namespace vnotex {

// Owned by CommentController. The controller's set always contains the live
// ranges. Only durableComments() may cross the sidecar write boundary.
class MarkdownCommentAnchorTracker {
public:
  explicit MarkdownCommentAnchorTracker(
      CommentSet &p_comments, QString p_anchorType = MarkdownRangeAnchor::type(),
      QString p_fingerprintKey = QStringLiteral("markdownSourceSha256"));

  bool initialize(const QString &p_source);
  const QString &source() const { return m_source; }
  const QString &anchorType() const { return m_anchorType; }
  bool isTrackedAnchor(const QJsonObject &p_anchor) const;
  bool update(const QString &p_inserted, int p_position, int p_removed, int p_undoSteps,
              int p_redoSteps, bool p_newCommand);
  void refreshQuotes();

  // Both return true only when the durable projection changed.
  bool reset(const QString &p_source, bool p_durable);
  bool saved(const QString &p_source);
  CommentSet durableComments() const;

  QJsonObject highlight(int p_start, int p_end, QJsonObject p_anchor = {}) const;
  void track(const Comment &p_comment);
  void remove(const QString &p_id);

private:
  // A reverse journal, not document or comment-set snapshots. Shifts and
  // interior edits are invertible. Only edits that lose boundary information
  // (e.g. deletion) need to remember individual anchors.
  struct Edit {
    int m_position = 0;
    int m_added = 0;
    QString m_removed;
    int m_undoSteps = -1;
    bool m_reset = false;
    QHash<QString, QJsonObject> m_exceptions;
    qsizetype m_cost = 0;
  };

  void remember(Edit &&p_edit);
  int findRevision(const QString &p_source, int p_steps = -1) const;
  QJsonObject rewind(const Comment &p_comment, int p_distance) const;
  bool setFingerprint();

  CommentSet &m_comments;
  QString m_anchorType;
  QString m_fingerprintKey;
  QString m_source;
  QString m_durableSource;
  QHash<QString, QJsonObject> m_durable;
  QHash<QString, quint64> m_attachedAt;
  quint64 m_revision = 0;
  std::deque<Edit> m_history;
  qsizetype m_historyCost = 0;
  int m_undoSteps = -1;
  int m_redoSteps = 0;
  bool m_undone = false;
  // Union of edits awaiting a quote refresh, in current source coordinates.
  int m_firstDirty = -1;
  int m_lastDirty = 0;

  // Only a paste of the same removed block can revive these detached IDs.
  QString m_cut;
  QHash<QString, int> m_cutOffsets;
};

} // namespace vnotex

#endif // MARKDOWNCOMMENTANCHORTRACKER_H
