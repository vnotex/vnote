#ifndef SEARCHRESULTVIEW_H
#define SEARCHRESULTVIEW_H

#include <QTreeView>

namespace vnotex {

// A QTreeView subclass for displaying search results.
// File-level items are expandable; line-level items are leaves.
// Emits signals for activation and context menu; no business logic.
class SearchResultView : public QTreeView {
  Q_OBJECT

public:
  explicit SearchResultView(QWidget *p_parent = nullptr, bool p_sidebar = false);
  ~SearchResultView() override;

  // Override to connect modelReset → expandAll
  void setModel(QAbstractItemModel *p_model) override;

signals:
  // The sidebar opens on click; the wide view requires double-click. Both support Enter.
  void resultActivated(const QModelIndex &p_index);

  // Emitted when context menu is requested on an item
  void contextMenuRequested(const QModelIndex &p_index, const QPoint &p_globalPos);

protected:
  void mouseDoubleClickEvent(QMouseEvent *p_event) override;
  void keyPressEvent(QKeyEvent *p_event) override;
  void contextMenuEvent(QContextMenuEvent *p_event) override;

private:
  void openResult(const QModelIndex &p_index);
  void expandInsertedGroups(const QModelIndex &p_parent, int p_first, int p_last);
  void setupView();

  const bool m_sidebar;
};

} // namespace vnotex

#endif // SEARCHRESULTVIEW_H
