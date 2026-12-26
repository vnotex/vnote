#include "graphvieweditor.h"

#include <QAbstractItemDelegate>
#include <QApplication>
#include <QClipboard>
#include <QGraphicsView>
#include <QHideEvent>
#include <QKeyEvent>
#include <QListWidget>
#include <QPalette>
#include <QPointer>
#include <QScopeGuard>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QTimer>
#include <controllers/graphviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/mindmapeditorconfig.h>
#include <core/servicelocator.h>
#include <functional>
#include <gui/services/themeservice.h>

using namespace vnotex;

namespace {
class GraphLocationsWidget final : public QListWidget {
public:
  GraphLocationsWidget() {
    setFont(QApplication::font("QListWidget"));
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setDragDropMode(QAbstractItemView::NoDragDrop);
    setWordWrap(true);
    setTextElideMode(Qt::ElideNone);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setMinimumSize(280, 0);
    setMaximumSize(520, 240);
    auto policy = sizePolicy();
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
    setToolTip(GraphViewEditor::tr("Select an occurrence; double-click or press Enter to open it"));
  }

  QSize sizeHint() const override { return QSize(440, heightForWidth(440)); }

  QSize minimumSizeHint() const override {
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    option.features = QStyleOptionViewItem::HasDisplay;
    option.text = QStringLiteral(" ");
    const int rowHeight =
        qMax(fontMetrics().lineSpacing(),
             style()->sizeFromContents(QStyle::CT_ItemViewItem, &option, QSize(), this).height());
    return QSize(minimumWidth(), qMin(maximumHeight(), 3 * rowHeight + 2 * frameWidth()));
  }

  bool hasHeightForWidth() const override { return true; }

  int heightForWidth(int p_width) const override {
    QStyleOptionViewItem option;
    initViewItemOption(&option);
    const int scrollbar =
        count() > 3 ? style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this) : 0;
    option.rect = QRect(0, 0, qMax(1, p_width - 2 * frameWidth() - scrollbar), 1);
    option.features |= QStyleOptionViewItem::WrapText;
    int height = 2 * frameWidth();
    for (int row = 0; row < qMin(count(), 3); ++row) {
      const auto index = model()->index(row, 0);
      height += itemDelegateForIndex(index)->sizeHint(option, index).height();
      if (height >= maximumHeight())
        break;
    }
    return qBound(minimumSizeHint().height(), height, maximumHeight());
  }

  std::function<void(const QString &)> activateOccurrence;

protected:
  bool event(QEvent *p_event) override {
    if (p_event->type() == QEvent::ShortcutOverride) {
      auto *key = static_cast<QKeyEvent *>(p_event);
      switch (key->key()) {
      case Qt::Key_Return:
      case Qt::Key_Enter:
      case Qt::Key_Up:
      case Qt::Key_Down:
      case Qt::Key_Left:
      case Qt::Key_Right:
        if (key->modifiers() & Qt::AltModifier) {
          break;
        }
        p_event->accept();
        return true;
      case Qt::Key_Home:
      case Qt::Key_End:
      case Qt::Key_PageUp:
      case Qt::Key_PageDown:
      case Qt::Key_Escape:
      case Qt::Key_Delete:
      case Qt::Key_Space:
        p_event->accept();
        return true;
      default:
        if (key->matches(QKeySequence::Copy) || key->matches(QKeySequence::Undo) ||
            key->matches(QKeySequence::Redo)) {
          p_event->accept();
          return true;
        }
      }
    }
    return QListWidget::event(p_event);
  }

  void keyPressEvent(QKeyEvent *p_event) override {
    if (p_event->key() == Qt::Key_Return || p_event->key() == Qt::Key_Enter) {
      p_event->accept();
      const auto *item = currentItem();
      if (item && item->isSelected() && activateOccurrence) {
        const auto id = item->data(Qt::UserRole).toString();
        // The callback may replace the document or destroy the graph window.
        const auto activate = activateOccurrence;
        activate(id);
      }
      return;
    }
    if (p_event->matches(QKeySequence::Copy)) {
      p_event->accept();
      const auto *item = currentItem();
      if (item && item->isSelected())
        QApplication::clipboard()->setText(item->text());
      return;
    }
    QListWidget::keyPressEvent(p_event);
    p_event->accept(); // Unhandled list keys must not activate or navigate the source canvas.
  }
};

m3::qt::EditorConfig graphConfig(ServiceLocator &p_services) {
  m3::qt::EditorConfig config;
  config.showTreeEdges = false;
  config.autoSectionNumbering = false;
  config.autoRandomBranchColor = false;
  config.initialVisibleLevels = 0;
  config.separateNodePropertiesPanel = true;
  config.resolveRelativeUrls = false;
  if (auto *manager = p_services.get<ConfigMgr2>()) {
    const auto &settings = manager->getEditorConfig().getMindMapEditorConfig();
    config.style = {settings.getFontFamily(), settings.getFontPointSize()};
  }
  auto &keys = config.shortcuts;
  keys.undo.clear();
  keys.redo.clear();
  keys.addChild.clear();
  keys.addSibling.clear();
  keys.addSiblingBefore.clear();
  keys.editSelection.clear();
  keys.acceptTopic.clear();
  keys.deleteSelection.clear();
  keys.moveNode.clear();
  keys.moveUp.clear();
  keys.moveDown.clear();
  keys.toggleBold.clear();
  keys.toggleItalic.clear();
  keys.resetStyle.clear();
  keys.textColor.clear();
  keys.fillColor.clear();
  keys.editTags.clear();
  keys.editIcons.clear();
  keys.editNote.clear();
  keys.editTopic.clear();
  keys.toggleProperties.clear();
  keys.activateNode = {QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter)};
  return config;
}
} // namespace

GraphViewEditor::GraphViewEditor(ServiceLocator &p_services,
                                 GraphViewWindowController &p_controller, QWidget *p_parent)
    : m3::qt::MindMapEditor(graphConfig(p_services), p_parent), m_services(p_services),
      m_controller(&p_controller), m_expansionTimer(this) {
  setObjectName(QStringLiteral("graphViewEditor"));
  setToolTip(tr("Select a note to reveal its direct links\n\u25cb Untraversed   \u25cf Traversed"));
  m_expansionTimer.setSingleShot(true);
  m_expansionTimer.setTimerType(Qt::PreciseTimer);
  connect(&m_expansionTimer, &QTimer::timeout, this, [this]() {
    if (QApplication::mouseButtons() != Qt::NoButton)
      return; // The viewport release observer rearms this held selection without polling.
    const auto node = m_pendingExpansion;
    cancelExpansion();
    if (m_loaded && !m_loadingProjection && isEnabled() && isVisible() && !node.isEmpty() &&
        selectedNodeId() == node)
      emit nodeExpandRequested(node);
  });
  if (auto *canvas = findChild<QGraphicsView *>())
    canvas->viewport()->installEventFilter(this);
  setReadOnly(true);
  connect(this, &m3::qt::MindMapEditor::documentChanged, this, [this]() {
    ++m_nativeGeneration;
    cancelExpansion();
  });
  connect(this, &m3::qt::MindMapEditor::selectionChanged, this, [this]() {
    const QPointer<GraphViewEditor> guard(this);
    ++m_selectionGeneration;
    cancelExpansion();
    if (!m_loadingProjection) {
      syncLocationState();
      if (!guard)
        return;
      scheduleExpansion();
    }
  });
  setLayoutDirection(LayoutDirection::Balanced);
  applyConfig();
}

void GraphViewEditor::applyConfig() {
  const QPointer<GraphViewEditor> guard(this);
  QPalette colors = QApplication::palette();
  m3::qt::IncidentLinkHighlighting highlighting;
  highlighting.enabled = true;
  if (auto *theme = m_services.get<ThemeService>()) {
    const QColor background(theme->paletteColor(QStringLiteral("base#content#bg")));
    const QColor foreground(theme->paletteColor(QStringLiteral("base#content#fg")));
    if (background.isValid()) {
      colors.setColor(QPalette::Base, background);
      colors.setColor(QPalette::Window, background);
      colors.setColor(QPalette::Button, background);
    }
    if (foreground.isValid()) {
      colors.setColor(QPalette::Text, foreground);
      colors.setColor(QPalette::WindowText, foreground);
      colors.setColor(QPalette::ButtonText, foreground);
    }
    highlighting.incoming = QColor(theme->paletteColor(QStringLiteral("base#info#fg")));
    highlighting.outgoing = QColor(theme->paletteColor(QStringLiteral("base#success#fg")));
    highlighting.both = QColor(theme->paletteColor(QStringLiteral("base#warning#fg")));
    highlighting.undirected = foreground;
  }
  setPalette(colors);
  if (!guard)
    return;
  setIncidentLinkHighlighting(highlighting);
  const QPointer<QWidget> widget(linkWidget());
  if (widget) {
    widget->setPalette(colors);
    if (!guard)
      return;
    // The canvas stylesheet boundary stops QWidget palette propagation to scroll viewports.
    if (widget && linkWidget() == widget) {
      if (auto *list = qobject_cast<QListWidget *>(widget.data()))
        list->viewport()->setPalette(colors);
      if (!guard)
        return;
    }
    if (widget && linkWidget() == widget)
      widget->setFont(QApplication::font("QListWidget"));
    if (!guard)
      return;
  }
  if (auto *manager = m_services.get<ConfigMgr2>()) {
    const auto &settings = manager->getEditorConfig().getMindMapEditorConfig();
    setStyle({settings.getFontFamily(), settings.getFontPointSize()});
    if (!guard)
      return;
  }
  setReadOnly(true);
}

bool GraphViewEditor::loadProjection(const QByteArray &p_json) {
  const auto node = selectedNodeId();
  const auto link = selectedLinkId();
  const auto mode = zoomMode();
  const auto factor = zoomFactor();
  // The public native zoom API plus Qt's standard scrollbars retain the camera; no scene edits.
  const QPointer<QGraphicsView> canvas(findChild<QGraphicsView *>());
  const int horizontal = canvas ? canvas->horizontalScrollBar()->value() : 0;
  const int vertical = canvas ? canvas->verticalScrollBar()->value() : 0;
  const QPointer<GraphViewEditor> guard(this);
  cancelExpansion();
  m_loadingProjection = true;
  const auto restoreLoading = qScopeGuard([guard]() {
    if (guard)
      guard->m_loadingProjection = false;
  });
  const bool loaded = loadJson(p_json);
  if (!guard)
    return false;
  setReadOnly(true);
  if (!guard || !loaded)
    return false;
  if (m_loaded) {
    if (!link.isEmpty())
      selectLink(link);
    else if (!node.isEmpty())
      selectNode(node);
    else
      clearSelection();
    if (!guard)
      return false;
    if (mode == ZoomMode::Page)
      fitToContents();
    else if (mode == ZoomMode::Width)
      fitToWidth();
    else {
      zoom(factor);
      if (guard && canvas) {
        canvas->horizontalScrollBar()->setValue(horizontal);
        if (!guard || !canvas)
          return false;
        canvas->verticalScrollBar()->setValue(vertical);
      }
    }
  } else {
    fitToContents();
  }
  if (!guard)
    return false;
  syncLocationState();
  if (!guard)
    return false;
  m_loaded = true;
  return true;
}

void GraphViewEditor::syncLocationState() {
  const QPointer<GraphViewEditor> guard(this);
  const auto selectionGeneration = m_selectionGeneration;
  const auto link = selectedLinkId();
  if (link != m_locationId) {
    m_locationId = link;
    m_scrollOccurrence.clear();
    m_scrollOffset = 0;
  }
  if (m_controller) {
    m_controller->setSelectedLink(link);
    if (!guard || selectionGeneration != m_selectionGeneration)
      return;
  }
  const auto ids = m_controller ? m_controller->occurrencesForLink(link) : QStringList();
  if (!guard || selectionGeneration != m_selectionGeneration)
    return;
  // Resolve before native factory publication and before the Window copies recovery state.
  // Node, group and empty selection have no occurrence or recovery authority.
  if (!ids.contains(m_selectedOccurrence))
    m_selectedOccurrence = ids.size() == 1 ? ids.first() : QString();
  if (!ids.contains(m_scrollOccurrence)) {
    m_scrollOccurrence.clear();
    m_scrollOffset = 0;
  }
}

QWidget *GraphViewEditor::createLinkWidget(const QString &p_linkId) {
  const QPointer<GraphViewEditor> guard(this);
  const auto selectionGeneration = m_selectionGeneration;
  if (!m_controller || !m_controller->queryError().isEmpty())
    return nullptr;
  const auto ids = m_controller->occurrencesForLink(p_linkId);
  if (!guard || !m_controller || !m_controller->queryError().isEmpty() ||
      selectionGeneration != m_selectionGeneration || selectedLinkId() != p_linkId)
    return nullptr;
  if (ids.isEmpty())
    return nullptr;
  auto *list = new GraphLocationsWidget;
  list->setPalette(palette());
  list->viewport()->setPalette(palette());
  const auto controllerGeneration = m_controller->generation();
  const auto nativeGeneration = m_nativeGeneration;
  const QPointer<GraphViewEditor> editor(this);
  const QPointer<GraphLocationsWidget> widget(list);
  const auto current = [editor, widget, p_linkId, controllerGeneration, nativeGeneration,
                        selectionGeneration]() {
    return editor && widget && editor->m_controller && editor->isEnabled() &&
           editor->m_locationId == p_linkId && editor->selectedLinkId() == p_linkId &&
           editor->linkWidget() == widget &&
           editor->m_controller->generation() == controllerGeneration &&
           editor->m_nativeGeneration == nativeGeneration &&
           editor->m_selectionGeneration == selectionGeneration;
  };
  int selectedRow = -1;
  int scrollRow = -1;
  for (const auto &id : ids) {
    if (!m_controller->occurrence(id))
      continue;
    auto *item = new QListWidgetItem(m_controller->occurrenceText(id), list);
    item->setData(Qt::UserRole, id);
    item->setToolTip(item->text());
    if (id == m_selectedOccurrence)
      selectedRow = list->count() - 1;
    if (id == m_scrollOccurrence)
      scrollRow = list->count() - 1;
  }
  if (selectedRow >= 0)
    list->setCurrentRow(selectedRow);
  const int scrollOffset = m_scrollOffset;
  connect(list, &QListWidget::itemSelectionChanged, this, [this, widget, current]() {
    if (!current())
      return;
    const auto *item = widget->currentItem();
    m_selectedOccurrence =
        item && item->isSelected() ? item->data(Qt::UserRole).toString() : QString();
    const auto id = m_selectedOccurrence;
    emit occurrenceSelected(id);
  });
  list->activateOccurrence = [this, current](const QString &p_id) {
    if (current())
      emit occurrenceActivated(p_id);
  };
  connect(list, &QListWidget::itemDoubleClicked, this, [this, current](QListWidgetItem *p_item) {
    if (current() && p_item && p_item->isSelected()) {
      const auto id = p_item->data(Qt::UserRole).toString();
      emit occurrenceActivated(id);
    }
  });
  const auto rememberScroll = [this, widget, current]() {
    if (!current())
      return;
    const auto *item = widget->itemAt(QPoint(1, 1));
    m_scrollOccurrence = item ? item->data(Qt::UserRole).toString() : QString();
    m_scrollOffset = item ? widget->visualItemRect(item).top() : 0;
  };
  connect(list->verticalScrollBar(), &QScrollBar::valueChanged, this, rememberScroll);
  // Publish selection only after native adoption, never during its factory/layout stack.
  QTimer::singleShot(0, list, [this, widget, current, scrollRow, scrollOffset, rememberScroll]() {
    if (!current())
      return;
    if (scrollRow >= 0) {
      widget->scrollToItem(widget->item(scrollRow), QAbstractItemView::PositionAtTop);
      if (!current())
        return;
      widget->verticalScrollBar()->setValue(widget->verticalScrollBar()->value() - scrollOffset);
      if (!current())
        return;
    }
    rememberScroll();
    const auto *item = widget->currentItem();
    m_selectedOccurrence =
        item && item->isSelected() ? item->data(Qt::UserRole).toString() : QString();
    const auto id = m_selectedOccurrence;
    emit occurrenceSelected(id);
  });
  return list;
}

void GraphViewEditor::scheduleExpansion() {
  cancelExpansion();
  const auto node = selectedNodeId();
  if (!m_loaded || m_loadingProjection || !isVisible() || !isEnabled() || node.isEmpty() ||
      !m_controller || m_controller->isTraversedNode(node))
    return;
  m_pendingExpansion = node;
  m_expansionTimer.start(QApplication::doubleClickInterval());
}

void GraphViewEditor::cancelExpansion() {
  m_expansionTimer.stop();
  m_pendingExpansion.clear();
}

void GraphViewEditor::hideEvent(QHideEvent *p_event) {
  cancelExpansion();
  m3::qt::MindMapEditor::hideEvent(p_event);
}

void GraphViewEditor::changeEvent(QEvent *p_event) {
  if (p_event->type() == QEvent::EnabledChange && !isEnabled())
    cancelExpansion();
  m3::qt::MindMapEditor::changeEvent(p_event);
}

bool GraphViewEditor::eventFilter(QObject *p_watched, QEvent *p_event) {
  if (p_event->type() == QEvent::MouseButtonRelease && !m_pendingExpansion.isEmpty())
    m_expansionTimer.start(QApplication::doubleClickInterval());
  return m3::qt::MindMapEditor::eventFilter(p_watched, p_event);
}

void GraphViewEditor::onNodeClicked(const QString &) { scheduleExpansion(); }

void GraphViewEditor::onNodeDoubleClicked(const QString &p_nodeId) {
  cancelExpansion();
  emit nodeOpenRequested(p_nodeId);
}

void GraphViewEditor::onNodeActivated(const QString &p_nodeId) {
  cancelExpansion();
  emit nodeOpenRequested(p_nodeId);
}
