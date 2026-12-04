#include "searchresultview.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPointer>

#include <gui/utils/treeviewutils.h>

using namespace vnotex;

SearchResultView::SearchResultView(QWidget *p_parent, bool p_sidebar)
    : QTreeView(p_parent), m_sidebar(p_sidebar) {
  setupView();
  if (m_sidebar) {
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(this, &QTreeView::clicked, this, [this](const QModelIndex &p_index) {
      if (QApplication::keyboardModifiers() == Qt::NoModifier) {
        openResult(p_index);
      }
    });
  }
}

SearchResultView::~SearchResultView() {}

void SearchResultView::setupView() {
  setHeaderHidden(true);
  setAlternatingRowColors(false);
  setSelectionMode(QAbstractItemView::ExtendedSelection);
  setSelectionBehavior(QAbstractItemView::SelectRows);
  setRootIsDecorated(true);
  setUniformRowHeights(true);
  setAnimated(true);
  setEditTriggers(QAbstractItemView::NoEditTriggers);
  TreeViewUtils::applyIndentation(this);
}

void SearchResultView::setModel(QAbstractItemModel *p_model) {
  // Disconnect from old model
  if (model()) {
    disconnect(model(), &QAbstractItemModel::modelReset, this, &SearchResultView::expandAll);
    disconnect(model(), &QAbstractItemModel::rowsInserted, this,
               &SearchResultView::expandInsertedGroups);
  }

  QTreeView::setModel(p_model);

  // Connect to new model's modelReset to auto-expand
  if (p_model) {
    connect(p_model, &QAbstractItemModel::modelReset, this, &SearchResultView::expandAll);
    if (m_sidebar) {
      connect(p_model, &QAbstractItemModel::rowsInserted, this,
              &SearchResultView::expandInsertedGroups);
    }
    expandAll();
  }
}

void SearchResultView::expandInsertedGroups(const QModelIndex &p_parent, int p_first, int p_last) {
  if (!p_parent.isValid()) {
    for (int row = p_first; row <= p_last; ++row) {
      expand(model()->index(row, 0));
    }
  }
}

void SearchResultView::openResult(const QModelIndex &p_index) {
  const QPointer<SearchResultView> guard(this);
  const bool keepFocus = m_sidebar && hasFocus();
  emit resultActivated(p_index);
  if (guard && keepFocus && isVisible() && isActiveWindow() && !QApplication::activeModalWidget()) {
    setFocus(Qt::OtherFocusReason);
  }
}

void SearchResultView::mouseDoubleClickEvent(QMouseEvent *p_event) {
  if (m_sidebar && p_event->button() == Qt::LeftButton) {
    p_event->accept();
    return;
  }
  QModelIndex idx = indexAt(p_event->pos());
  if (idx.isValid()) {
    openResult(idx);
    p_event->accept();
    return;
  }

  QTreeView::mouseDoubleClickEvent(p_event);
}

void SearchResultView::keyPressEvent(QKeyEvent *p_event) {
  switch (p_event->key()) {
  case Qt::Key_Return:
  case Qt::Key_Enter: {
    QModelIndex idx = currentIndex();
    if (idx.isValid()) {
      openResult(idx);
      p_event->accept();
      return;
    }
    break;
  }
  default:
    break;
  }

  QTreeView::keyPressEvent(p_event);
}

void SearchResultView::contextMenuEvent(QContextMenuEvent *p_event) {
  QModelIndex idx = indexAt(p_event->pos());
  emit contextMenuRequested(idx, p_event->globalPos());
  p_event->accept();
}
