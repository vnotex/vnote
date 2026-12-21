#ifndef TAGVIEWER2_H
#define TAGVIEWER2_H

#include <QFrame>
#include <QHash>
#include <QIcon>
#include <QList>
#include <QSet>
#include <QString>
#include <QTimer>

#include <core/nodeidentifier.h>
#include <core/notebookresulttypes.h>

class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace vnotex {

class ServiceLocator;

// Tag viewer widget for the new MVC architecture.
// Displays a flat list of tags with search, toggle, and inline creation.
// Designed to be embedded in a popup (TagPopup/ButtonPopup) or a dialog.
//
// The displayed state combines all sources. Only the independent manual state
// participates in popup saves and the batch dialog's added/removed deltas.
class TagViewer2 : public QFrame {
  Q_OBJECT

public:
  enum class TagState { None = 0, Partial = 1, All = 2 };

  explicit TagViewer2(ServiceLocator &p_services, QWidget *p_parent = nullptr);

  // Load tags for a specific node. Always reloads from services.
  void setNodeId(const NodeIdentifier &p_nodeId);

  // Load tags for a set of nodes. All nodes are expected to belong to the SAME
  // notebook (the caller enforces this).
  void setNodeIds(const QList<NodeIdentifier> &p_nodeIds);

  // Tags whose state is now All but was not All originally.
  QSet<QString> addedTags() const;

  // Tags whose state is now None but was not None originally.
  QSet<QString> removedTags() const;

  // Number of target nodes whose current tags could NOT be read. Those targets
  // are excluded from the tri-state counts AND from the denominator, because a
  // failed read is indistinguishable from "no tags" and would otherwise show a
  // universally applied tag as Partial. Callers should warn when this is > 0.
  int unreadableTargetCount() const;

  // Promote only suggestions the user actually applied, never on cancel.
  bool prepareAssignments();

  // Save tag changes. Returns true if save succeeded or no changes needed.
  // LEGACY single-node overwrite path used only by TagPopup2; returns false for
  // a multi-node selection.
  bool save();

  // Check if the current notebook supports tags (bundled notebooks only).
  bool isTagSupported() const;

protected:
  bool eventFilter(QObject *p_obj, QEvent *p_event) override;
  void hideEvent(QHideEvent *p_event) override;

private:
  void setupUI();

  void updateTagList();
  void loadTagSources();
  bool isContentOnly(const QString &p_name) const;
  TagState stateForCount(int p_count) const;
  TagState effectiveState(const QString &p_name, TagState p_manual) const;

  void addTagItem(const QString &p_tagName, TagState p_state, bool p_prepend = false);

  QString itemTag(const QListWidgetItem *p_item) const;

  const QIcon &tagIcon(const QString &p_name, TagState p_manual) const;

  void setItemTagState(QListWidgetItem *p_item, TagState p_state);

  void toggleItemTag(QListWidgetItem *p_item);

  QListWidgetItem *findItem(const QString &p_tagName) const;

  void filterTags(const QString &p_text);

  void handleReturnPressed();

  void initIcons();

  QString tooltipForState(const QString &p_tagName, TagState p_state) const;

  // The notebook shared by all targets (empty when there is no target).
  QString notebookId() const;

private slots:
  void refreshIcons();

private:
  ServiceLocator &m_services;

  QList<NodeIdentifier> m_nodeIds;

  int m_readableCount = 0;
  QByteArray m_fileIdsJson;
  QStringList m_assigned;
  QTimer m_loadTimer;
  QHash<QString, TagSourceCounts> m_sources;
  QSet<QString> m_suggestions;

  QLineEdit *m_searchEdit = nullptr;

  QListWidget *m_tagList = nullptr;

  // Manual assignments only. Content-derived tags are rendered, never saved here.
  QHash<QString, TagState> m_tagStates;

  // Per-tag state when setNodeIds() was called (for delta detection).
  QHash<QString, TagState> m_originalStates;

  // How many target files currently carry the tag (as loaded).
  QHash<QString, int> m_tagCounts;

  QIcon m_tagIcon;

  QIcon m_selectedTagIcon;
  QIcon m_inlineTagIcon;
  QIcon m_yamlTagIcon;
};

} // namespace vnotex

#endif // TAGVIEWER2_H
