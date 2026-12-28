#ifndef VNOTEX_MOMOBROWSEWIDGET_H
#define VNOTEX_MOMOBROWSEWIDGET_H

#include <QCache>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QVector>
#include <QWidget>
#include <functional>
#include <memory>

#include <core/nodeidentifier.h>
#include <models/momomodels.h>

class QAction;
class QLabel;
class QToolButton;
class QLineEdit;
class QListView;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;

namespace vnotex {

class InlineBanner;
class ServiceLocator;
class SimpleMarkdownEditor;

// Virtualized delegate painting memo cards with theme palette colors,
// rendered Markdown body, clickable #tag chips, and Edit/Copy/Delete actions.
class MomoCardDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit MomoCardDelegate(QObject *p_parent = nullptr);

  void setEditable(bool p_editable) { m_editable = p_editable; }
  void setEditingMemoId(const QString &p_id, int p_editingHeight = 250);
  void setCopiedMemoId(const QString &p_id) { m_copiedMemoId = p_id; }
  QString copiedMemoId() const { return m_copiedMemoId; }
  void clearCache();

  void paint(QPainter *p_painter, const QStyleOptionViewItem &p_option,
             const QModelIndex &p_index) const override;
  QSize sizeHint(const QStyleOptionViewItem &p_option, const QModelIndex &p_index) const override;
  bool editorEvent(QEvent *p_event, QAbstractItemModel *p_model,
                   const QStyleOptionViewItem &p_option, const QModelIndex &p_index) override;

signals:
  void tagClicked(const QString &p_tag);
  void editRequested(const QString &p_id);
  void copyRequested(const QString &p_id);
  void deleteRequested(const QString &p_id);

private:
  struct CardHitRects {
    QRect m_editRect;
    QRect m_copyRect;
    QRect m_deleteRect;
    QVector<QPair<QRect, QString>> m_tagRects;
  };

  CardHitRects computeHitRects(const QStyleOptionViewItem &p_option,
                               const QModelIndex &p_index) const;

  struct CachedBodyDoc {
    std::unique_ptr<QTextDocument> m_doc;
    int m_height = 20;
  };

  const CachedBodyDoc *cachedBody(const QModelIndex &p_index, const QFont &p_font,
                                  int p_bodyWidth) const;

  QString m_editingMemoId;
  QString m_copiedMemoId;
  int m_editingHeight = 250;
  mutable QCache<QString, CachedBodyDoc> m_docCache;
  bool m_editable = true;
};

// Flomo-inspired Browse mode widget for MomoViewWindow:
// Left sidebar (quick filters + hierarchical #tag tree) and centered main stream
// (search/sort bar, active filter chip, optional draft resume banner, single-card
// inline SimpleMarkdownEditor, and virtualized QListView of memo cards).
class MomoBrowseWidget : public QWidget {
  Q_OBJECT
public:
  explicit MomoBrowseWidget(ServiceLocator &p_services, QWidget *p_parent = nullptr);
  ~MomoBrowseWidget() override = default;

  using DeleteConfirmCallback = std::function<bool(const QString &p_id, bool p_isEditingDirty)>;

  void resetForDocumentSwitch();
  void setDeleteConfirmCallback(DeleteConfirmCallback p_callback);
  void setEntries(QVector<MomoEntry> p_entries);
  void setHasDraft(bool p_hasDraft);
  void setEditable(bool p_editable);
  void setDocumentContext(const QString &p_notebookId, const QString &p_baseDir = QString(),
                          const QString &p_bufferId = QString());

  void requestDeleteMemo(const QString &p_id);
  void focusSearch();
  void startInlineEdit(const QString &p_id);
  void cancelInlineEdit();
  bool isInlineEditing() const { return !m_editingMemoId.isEmpty(); }
  bool hasUnsavedInlineEdit() const;
  QString editingSourceBody() const { return m_editingSourceBody; }
  bool hasEditingConflict() const { return m_editingConflict; }
  QString editingMemoId() const { return m_editingMemoId; }
  QString editingMemoBody() const;

  // Test/inspection accessors.
  MomoListModel *listModel() const { return m_listModel; }
  MomoFilterProxyModel *proxyModel() const { return m_proxyModel; }
  QLineEdit *searchEdit() const { return m_searchEdit; }
  QToolButton *sortButton() const { return m_sortButton; }
  QAction *sortNewestAction() const { return m_sortNewestAction; }
  QAction *sortOldestAction() const { return m_sortOldestAction; }
  QListWidget *scopeList() const { return m_scopeList; }
  QListView *streamView() const { return m_streamView; }
  QTreeWidget *tagTree() const { return m_tagTree; }
  SimpleMarkdownEditor *inlineEditor() const { return m_inlineEditor; }
  QPushButton *inlineSaveButton() const { return m_inlineSaveButton; }
  QWidget *inlineEditContainer() const { return m_inlineEditContainer; }

protected:
  void changeEvent(QEvent *p_event) override;
  bool eventFilter(QObject *p_watched, QEvent *p_event) override;

signals:
  void resumeDraftRequested();
  void memoEditCommitted(const QString &p_id, const QString &p_newBody);
  void memoDeleteRequested(const QString &p_id);
  void inlineEditDirtyChanged();
  void statusMessage(const QString &p_message);
  void imageInserted(const QString &p_url);
  void linkActivated(const QString &p_url, bool p_fromContextMenu);
  void createdLinkInserted(const QString &p_sourceBufferId, const NodeIdentifier &p_target);

private:
  void setupUi();
  void rebuildSidebar();
  void updateFilterHeader();
  void updateInlineEditButtons();
  void applyTagFilter(const QString &p_tag);
  void refreshThemeIcons();
  void updateScopeListHeight();
  void commitInlineEdit();
  void copyMemoToClipboard(const QString &p_id);
  void repositionInlineEditor();
  void showCardContextMenu(const QPoint &p_pos);

  ServiceLocator &m_services;
  MomoListModel *m_listModel = nullptr;
  MomoFilterProxyModel *m_proxyModel = nullptr;
  MomoCardDelegate *m_delegate = nullptr;

  QListWidget *m_scopeList = nullptr;
  QTreeWidget *m_tagTree = nullptr;
  InlineBanner *m_draftBanner = nullptr;
  QLineEdit *m_searchEdit = nullptr;
  QTimer *m_searchTimer = nullptr;
  QToolButton *m_sortButton = nullptr;
  QAction *m_sortNewestAction = nullptr;
  QAction *m_sortOldestAction = nullptr;
  QTimer *m_copiedResetTimer = nullptr;
  QPushButton *m_activeTagChip = nullptr;
  QTimer *m_relayoutTimer = nullptr;
  QLabel *m_countLabel = nullptr;

  QWidget *m_inlineEditContainer = nullptr;
  QLabel *m_inlineEditHeader = nullptr;
  SimpleMarkdownEditor *m_inlineEditor = nullptr;
  QPushButton *m_inlineCancelButton = nullptr;
  QPushButton *m_inlineSaveButton = nullptr;

  QListView *m_streamView = nullptr;
  QString m_editingSourceBody;
  bool m_editingConflict = false;
  bool m_pendingScrollToEditing = false;
  int m_lastViewportWidth = -1;
  quint64 m_documentGeneration = 0;

  QString m_editingMemoId;
  QString m_editingOriginalBody;
  QString m_lastInlineText;
  bool m_editable = true;
  bool m_updatingSidebar = false;
  bool m_loadingInline = false;
  DeleteConfirmCallback m_deleteConfirmCallback;
};

} // namespace vnotex

#endif // VNOTEX_MOMOBROWSEWIDGET_H
