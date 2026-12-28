#include "momobrowsewidget.h"

#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDate>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "propertydefs.h"
#include <core/servicelocator.h>
#include <gui/services/themeservice.h>
#include <gui/utils/iconutils.h>
#include <gui/utils/treechildcountdelegate.h>
#include <vtextedit/vtextedit.h>

#include "editors/simplemarkdowneditor.h"
#include "inlinebanner.h"

using namespace vnotex;

namespace {

constexpr int c_cardOuterMarginH = 4;
constexpr int c_cardOuterMarginV = 6;
constexpr int c_cardPaddingH = 14;
constexpr int c_cardPaddingV = 12;
constexpr int c_cardRadius = 8;
constexpr int c_headerHeight = 20;
constexpr int c_tagRowHeight = 22;
constexpr int c_tagSpacing = 6;
constexpr int c_streamMaxWidth = 780;
constexpr int c_sidebarWidth = 220;
constexpr int c_inlineCardHeight = 250;
constexpr int c_docCacheCapacity = 256;
constexpr int c_sidebarCountRole = Qt::UserRole + 1;

void configureBodyDocument(QTextDocument &p_doc, const QString &p_body, const QFont &p_font,
                           int p_width) {
  p_doc.setDefaultFont(p_font);
  p_doc.setDocumentMargin(0);
  p_doc.setMarkdown(p_body);
  p_doc.setTextWidth(qMax(120, p_width));
}

} // namespace

MomoCardDelegate::MomoCardDelegate(QObject *p_parent)
    : QStyledItemDelegate(p_parent), m_docCache(c_docCacheCapacity) {}

void MomoCardDelegate::setEditingMemoId(const QString &p_id, int p_editingHeight) {
  m_editingMemoId = p_id;
  m_editingHeight = p_editingHeight;
}

void MomoCardDelegate::clearCache() { m_docCache.clear(); }

const MomoCardDelegate::CachedBodyDoc *MomoCardDelegate::cachedBody(const QModelIndex &p_index,
                                                                    const QFont &p_font,
                                                                    int p_bodyWidth) const {
  const QString id = p_index.data(MomoListModel::IdRole).toString();
  const QString modified = p_index.data(MomoListModel::ModifiedAtRole).toString();
  const QString body = p_index.data(MomoListModel::BodyRole).toString();
  const int width = qMax(120, p_bodyWidth);
  const QString key =
      QStringLiteral("%1|%2|%3|%4|%5")
          .arg(id, modified, QString::number(qHash(body)), QString::number(width), p_font.key());
  if (auto *existing = m_docCache.object(key)) {
    return existing;
  }
  auto *entry = new CachedBodyDoc();
  entry->m_doc = std::make_unique<QTextDocument>();
  configureBodyDocument(*entry->m_doc, body, p_font, width);
  entry->m_height = qMax(20, qCeil(entry->m_doc->size().height()));
  m_docCache.insert(key, entry);
  return m_docCache.object(key);
}

MomoCardDelegate::CardHitRects
MomoCardDelegate::computeHitRects(const QStyleOptionViewItem &p_option,
                                  const QModelIndex &p_index) const {
  CardHitRects hits;
  const QRect card = p_option.rect.adjusted(c_cardOuterMarginH, c_cardOuterMarginV,
                                            -c_cardOuterMarginH, -c_cardOuterMarginV);
  const QRect content =
      card.adjusted(c_cardPaddingH, c_cardPaddingV, -c_cardPaddingH, -c_cardPaddingV);

  QFont metaFont = p_option.font;
  if (metaFont.pointSize() > 2) {
    metaFont.setPointSize(metaFont.pointSize() - 1);
  }
  const QFontMetrics metaFm(metaFont);

  int right = content.right();
  const int top = content.top();
  auto placeRightAction = [&](const QString &p_label) {
    const int w = metaFm.horizontalAdvance(p_label) + 10;
    const QRect r(right - w + 1, top, w, c_headerHeight);
    right = r.left() - 6;
    return r;
  };

  const QString id = p_index.data(MomoListModel::IdRole).toString();
  const bool isCopied = !m_copiedMemoId.isEmpty() && id == m_copiedMemoId;
  if (m_editable) {
    hits.m_deleteRect = placeRightAction(tr("Delete"));
  }
  hits.m_copyRect = placeRightAction(isCopied ? tr("Copied") : tr("Copy"));
  if (m_editable) {
    hits.m_editRect = placeRightAction(tr("Edit"));
  }
  const QStringList tags = p_index.data(MomoListModel::TagsRole).toStringList();
  if (!tags.isEmpty()) {
    const int tagY = content.bottom() - c_tagRowHeight + 1;
    int x = content.left();
    for (const auto &tag : tags) {
      const QString chipText = QLatin1Char('#') + tag;
      const int w = metaFm.horizontalAdvance(chipText) + 14;
      if (x + w > content.right() && x > content.left()) {
        break;
      }
      hits.m_tagRects.append({QRect(x, tagY, w, c_tagRowHeight), tag});
      x += w + c_tagSpacing;
    }
  }
  return hits;
}

QSize MomoCardDelegate::sizeHint(const QStyleOptionViewItem &p_option,
                                 const QModelIndex &p_index) const {
  const int availableWidth =
      p_option.rect.width() > 0 ? p_option.rect.width() : (c_streamMaxWidth - 32);
  const QString id = p_index.data(MomoListModel::IdRole).toString();
  if (!m_editingMemoId.isEmpty() && id == m_editingMemoId) {
    return QSize(availableWidth, m_editingHeight + 2 * c_cardOuterMarginV);
  }

  const int bodyWidth = qMax(120, availableWidth - 2 * c_cardOuterMarginH - 2 * c_cardPaddingH);
  const CachedBodyDoc *cached = cachedBody(p_index, p_option.font, bodyWidth);
  const int bodyHeight = cached ? cached->m_height : 20;

  const QStringList tags = p_index.data(MomoListModel::TagsRole).toStringList();
  const int tagsHeight = tags.isEmpty() ? 0 : (c_tagRowHeight + 8);
  const int totalHeight =
      2 * c_cardOuterMarginV + 2 * c_cardPaddingV + c_headerHeight + 8 + bodyHeight + tagsHeight;
  return QSize(availableWidth, totalHeight);
}

void MomoCardDelegate::paint(QPainter *p_painter, const QStyleOptionViewItem &p_option,
                             const QModelIndex &p_index) const {
  p_painter->save();
  p_painter->setRenderHint(QPainter::Antialiasing, true);

  const QRect card = p_option.rect.adjusted(c_cardOuterMarginH, c_cardOuterMarginV,
                                            -c_cardOuterMarginH, -c_cardOuterMarginV);
  const QRect content =
      card.adjusted(c_cardPaddingH, c_cardPaddingV, -c_cardPaddingH, -c_cardPaddingV);

  const QString id = p_index.data(MomoListModel::IdRole).toString();
  const bool editingThisCard = !m_editingMemoId.isEmpty() && id == m_editingMemoId;
  const bool selected = editingThisCard || (p_option.state & QStyle::State_Selected) != 0;
  const bool hovered = (p_option.state & QStyle::State_MouseOver) != 0;

  const QColor bg = selected ? p_option.palette.color(QPalette::AlternateBase)
                             : p_option.palette.color(QPalette::Base);
  const QColor border = selected ? p_option.palette.color(QPalette::Highlight)
                                 : p_option.palette.color(QPalette::Mid);
  p_painter->setPen(QPen(border, selected ? 1.5 : 1.0));
  p_painter->setBrush(bg);
  p_painter->drawRoundedRect(card, c_cardRadius, c_cardRadius);

  if (editingThisCard) {
    p_painter->restore();
    return;
  }
  QFont metaFont = p_option.font;
  if (metaFont.pointSize() > 2) {
    metaFont.setPointSize(metaFont.pointSize() - 1);
  }
  p_painter->setFont(metaFont);

  QColor mutedColor = p_option.palette.color(QPalette::PlaceholderText);
  if (!mutedColor.isValid()) {
    mutedColor = p_option.palette.color(QPalette::WindowText);
    mutedColor.setAlpha(150);
  }
  p_painter->setPen(mutedColor);

  QString headerText = p_index.data(MomoListModel::LocalCreatedTextRole).toString();
  const QString modifiedText = p_index.data(MomoListModel::LocalModifiedTextRole).toString();
  if (!modifiedText.isEmpty()) {
    headerText += QStringLiteral("  ·  ") + tr("edited");
  }
  const bool isCopied = !m_copiedMemoId.isEmpty() && id == m_copiedMemoId;
  const bool showActions = hovered || selected || isCopied;
  const CardHitRects hits = computeHitRects(p_option, p_index);
  const int headerRight =
      showActions && hits.m_editRect.isValid()
          ? hits.m_editRect.left() - 8
          : (showActions && hits.m_copyRect.isValid() ? hits.m_copyRect.left() - 8
                                                      : content.right());
  const QRect headerRect(content.left(), content.top(), qMax(40, headerRight - content.left()),
                         c_headerHeight);
  p_painter->drawText(headerRect, Qt::AlignVCenter | Qt::AlignLeft, headerText);

  if (showActions) {
    if ((hovered || selected) && m_editable && hits.m_editRect.isValid()) {
      p_painter->drawText(hits.m_editRect, Qt::AlignCenter, tr("Edit"));
    }
    if (hits.m_copyRect.isValid()) {
      if (isCopied) {
        p_painter->save();
        p_painter->setPen(p_option.palette.color(QPalette::Link));
        p_painter->drawText(hits.m_copyRect, Qt::AlignCenter, tr("Copied"));
        p_painter->restore();
      } else {
        p_painter->drawText(hits.m_copyRect, Qt::AlignCenter, tr("Copy"));
      }
    }
    if ((hovered || selected) && m_editable && hits.m_deleteRect.isValid()) {
      p_painter->drawText(hits.m_deleteRect, Qt::AlignCenter, tr("Delete"));
    }
  }

  // Render Markdown body.
  const int bodyTop = content.top() + c_headerHeight + 8;
  const int bodyBottom =
      hits.m_tagRects.isEmpty() ? content.bottom() : (content.bottom() - c_tagRowHeight - 6);
  const QRect bodyClip(content.left(), bodyTop, qMax(1, content.width()),
                       qMax(1, bodyBottom - bodyTop + 1));
  if (const CachedBodyDoc *cached = cachedBody(p_index, p_option.font, content.width())) {
    p_painter->save();
    p_painter->setClipRect(bodyClip);
    p_painter->translate(content.left(), bodyTop);
    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.palette = p_option.palette;
    cached->m_doc->documentLayout()->draw(p_painter, ctx);
    p_painter->restore();
  }

  // Render clickable #tag chips.
  if (!hits.m_tagRects.isEmpty()) {
    p_painter->setFont(metaFont);
    QColor chipBg = p_option.palette.color(QPalette::Highlight);
    chipBg.setAlpha(36);
    const QColor chipFg = p_option.palette.color(QPalette::Link);
    for (const auto &pair : hits.m_tagRects) {
      p_painter->setPen(Qt::NoPen);
      p_painter->setBrush(chipBg);
      p_painter->drawRoundedRect(pair.first, c_tagRowHeight / 2.0, c_tagRowHeight / 2.0);
      p_painter->setPen(chipFg);
      p_painter->drawText(pair.first, Qt::AlignCenter, QLatin1Char('#') + pair.second);
    }
  }

  p_painter->restore();
}

bool MomoCardDelegate::editorEvent(QEvent *p_event, QAbstractItemModel *p_model,
                                   const QStyleOptionViewItem &p_option,
                                   const QModelIndex &p_index) {
  Q_UNUSED(p_model);
  const QString id = p_index.data(MomoListModel::IdRole).toString();
  if (!m_editingMemoId.isEmpty() && id == m_editingMemoId) {
    return false;
  }
  if (p_event->type() == QEvent::MouseButtonRelease) {
    const auto *mouse = static_cast<QMouseEvent *>(p_event);
    if (mouse->button() == Qt::LeftButton) {
      const QPoint pos = mouse->pos();
      const CardHitRects hits = computeHitRects(p_option, p_index);
      if (m_editable && hits.m_editRect.contains(pos)) {
        emit editRequested(id);
        return true;
      }
      if (hits.m_copyRect.contains(pos)) {
        emit copyRequested(id);
        return true;
      }
      if (m_editable && hits.m_deleteRect.contains(pos)) {
        emit deleteRequested(id);
        return true;
      }
      for (const auto &pair : hits.m_tagRects) {
        if (pair.first.contains(pos)) {
          emit tagClicked(pair.second);
          return true;
        }
      }
    }
  } else if (p_event->type() == QEvent::MouseButtonDblClick) {
    const auto *mouse = static_cast<QMouseEvent *>(p_event);
    if (mouse->button() == Qt::LeftButton && m_editable) {
      emit editRequested(p_index.data(MomoListModel::IdRole).toString());
      return true;
    }
  }
  return QStyledItemDelegate::editorEvent(p_event, p_model, p_option, p_index);
}

MomoBrowseWidget::MomoBrowseWidget(ServiceLocator &p_services, QWidget *p_parent)
    : QWidget(p_parent), m_services(p_services) {
  setObjectName(QStringLiteral("momoBrowseWidget"));
  m_listModel = new MomoListModel(this);
  m_proxyModel = new MomoFilterProxyModel(this);
  m_proxyModel->setSourceModel(m_listModel);
  m_delegate = new MomoCardDelegate(this);

  setupUi();
}

void MomoBrowseWidget::setupUi() {
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  auto *splitter = new QSplitter(Qt::Horizontal, this);
  splitter->setObjectName(QStringLiteral("momoBrowseSplitter"));
  splitter->setChildrenCollapsible(true);

  // Left sidebar: quick filters + hierarchical #tag tree.
  auto *sidebar = new QWidget(splitter);
  sidebar->setObjectName(QStringLiteral("momoBrowseSidebar"));
  sidebar->setMinimumWidth(160);
  sidebar->setMaximumWidth(300);
  auto *sidebarLayout = new QVBoxLayout(sidebar);
  sidebarLayout->setContentsMargins(10, 12, 10, 12);
  sidebarLayout->setSpacing(8);

  auto *filtersLabel = new QLabel(tr("Filters"), sidebar);
  filtersLabel->setProperty("MutedText", true);
  sidebarLayout->addWidget(filtersLabel);

  m_scopeList = new QListWidget(sidebar);
  m_scopeList->setObjectName(QStringLiteral("momoScopeList"));
  m_scopeList->setFrameShape(QFrame::NoFrame);
  m_scopeList->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_scopeList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_scopeList->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  m_scopeList->setItemDelegate(new TreeChildCountDelegate(m_scopeList, c_sidebarCountRole));
  sidebarLayout->addWidget(m_scopeList);

  auto *tagsLabel = new QLabel(tr("Tags"), sidebar);
  tagsLabel->setProperty("MutedText", true);
  sidebarLayout->addWidget(tagsLabel);

  m_tagTree = new QTreeWidget(sidebar);
  m_tagTree->setObjectName(QStringLiteral("momoTagTree"));
  m_tagTree->setHeaderHidden(true);
  m_tagTree->setFrameShape(QFrame::NoFrame);
  m_tagTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_tagTree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_tagTree->setColumnCount(1);
  m_tagTree->setItemDelegate(new TreeChildCountDelegate(m_tagTree, c_sidebarCountRole));
  sidebarLayout->addWidget(m_tagTree, 1);
  splitter->addWidget(sidebar);

  // Right main stream area (centered column).
  auto *streamHost = new QWidget(splitter);
  auto *streamOuter = new QHBoxLayout(streamHost);
  streamOuter->setContentsMargins(16, 12, 16, 12);
  streamOuter->setSpacing(0);
  streamOuter->addStretch(1);

  auto *centerCol = new QWidget(streamHost);
  centerCol->setObjectName(QStringLiteral("momoBrowseCenterColumn"));
  centerCol->setMinimumWidth(340);
  centerCol->setMaximumWidth(c_streamMaxWidth);
  centerCol->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  auto *colLayout = new QVBoxLayout(centerCol);
  colLayout->setContentsMargins(0, 0, 0, 0);
  colLayout->setSpacing(8);

  // Draft resume banner (hidden unless Capture composer holds an unfinished draft).
  m_draftBanner = new InlineBanner(centerCol);
  m_draftBanner->setObjectName(QStringLiteral("momoDraftResumeBanner"));
  m_draftBanner->setSeverity(InlineBanner::Severity::Info);
  m_draftBanner->setText(tr("You have an unfinished memo draft"));
  auto *resumeBtn = m_draftBanner->addActionButton(tr("Resume Draft"));
  connect(resumeBtn, &QPushButton::clicked, this, &MomoBrowseWidget::resumeDraftRequested);
  m_draftBanner->hide();
  colLayout->addWidget(m_draftBanner);

  // Search + sort row.
  auto *searchRow = new QHBoxLayout();
  searchRow->setContentsMargins(0, 0, 0, 0);
  searchRow->setSpacing(8);

  m_searchEdit = new QLineEdit(centerCol);
  m_searchEdit->setObjectName(QStringLiteral("momoSearchEdit"));
  m_searchEdit->setPlaceholderText(tr("Search memos..."));
  m_searchEdit->setClearButtonEnabled(true);
  searchRow->addWidget(m_searchEdit, 1);

  m_sortButton = new QToolButton(centerCol);
  m_sortButton->setObjectName(QStringLiteral("momoSortButton"));
  m_sortButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
  m_sortButton->setPopupMode(QToolButton::InstantPopup);
  m_sortButton->setProperty(PropertyDefs::c_toolButtonWithoutMenuIndicator, true);
  m_sortButton->setAutoRaise(true);
  auto *sortMenu = new QMenu(m_sortButton);
  auto *sortGroup = new QActionGroup(sortMenu);
  sortGroup->setExclusive(true);
  m_sortNewestAction = sortMenu->addAction(tr("Newest first"));
  m_sortNewestAction->setObjectName(QStringLiteral("momoSortNewestAction"));
  m_sortNewestAction->setCheckable(true);
  m_sortNewestAction->setChecked(true);
  sortGroup->addAction(m_sortNewestAction);
  m_sortOldestAction = sortMenu->addAction(tr("Oldest first"));
  m_sortOldestAction->setObjectName(QStringLiteral("momoSortOldestAction"));
  m_sortOldestAction->setCheckable(true);
  sortGroup->addAction(m_sortOldestAction);
  m_sortButton->setMenu(sortMenu);
  searchRow->addWidget(m_sortButton);
  m_sortButton->setToolTip(tr("Sort By"));
  refreshThemeIcons();
  if (auto *theme = m_services.get<ThemeService>()) {
    connect(theme, &ThemeService::themeChanged, this, &MomoBrowseWidget::refreshThemeIcons);
  }
  colLayout->addLayout(searchRow);

  // Active tag filter chip + visible memo count.
  auto *metaRow = new QHBoxLayout();
  metaRow->setContentsMargins(0, 0, 0, 0);
  metaRow->setSpacing(8);

  m_activeTagChip = new QPushButton(centerCol);
  m_activeTagChip->setObjectName(QStringLiteral("momoActiveTagChip"));
  m_activeTagChip->setFlat(true);
  m_activeTagChip->hide();
  metaRow->addWidget(m_activeTagChip);

  m_countLabel = new QLabel(centerCol);
  m_countLabel->setObjectName(QStringLiteral("momoCountLabel"));
  m_countLabel->setProperty("MutedText", true);
  metaRow->addWidget(m_countLabel);
  metaRow->addStretch(1);

  colLayout->addLayout(metaRow);

  // Virtualized memo stream with batched variable-height layout.
  m_streamView = new QListView(centerCol);
  m_streamView->setObjectName(QStringLiteral("momoStreamView"));
  m_streamView->setModel(m_proxyModel);
  m_streamView->setItemDelegate(m_delegate);
  m_streamView->setFrameShape(QFrame::NoFrame);
  m_streamView->setLayoutMode(QListView::Batched);
  m_streamView->setBatchSize(32);
  m_streamView->setResizeMode(QListView::Adjust);
  m_streamView->setUniformItemSizes(false);
  m_streamView->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  m_streamView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  m_streamView->setMouseTracking(true);
  m_streamView->setWordWrap(true);
  m_streamView->setContextMenuPolicy(Qt::CustomContextMenu);
  m_streamView->viewport()->installEventFilter(this);
  colLayout->addWidget(m_streamView, 1);

  // Single-card in-place inline editor mounted inside the list viewport over the active card.
  m_inlineEditContainer = new QWidget(m_streamView->viewport());
  m_inlineEditContainer->setObjectName(QStringLiteral("momoInlineEditContainer"));
  auto *editLayout = new QVBoxLayout(m_inlineEditContainer);
  editLayout->setContentsMargins(8, 6, 8, 6);
  editLayout->setSpacing(6);

  m_inlineEditHeader = new QLabel(m_inlineEditContainer);
  m_inlineEditHeader->setProperty("MutedText", true);
  editLayout->addWidget(m_inlineEditHeader);

  m_inlineEditor = new SimpleMarkdownEditor(m_services, m_inlineEditContainer,
                                            SimpleMarkdownEditor::SourcePolicy::Concealed);
  m_inlineEditor->setObjectName(QStringLiteral("momoInlineEditor"));
  m_inlineEditor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  editLayout->addWidget(m_inlineEditor, 1);

  auto *editBtnRow = new QHBoxLayout();
  editBtnRow->setContentsMargins(0, 0, 0, 0);
  editBtnRow->setSpacing(8);
  editBtnRow->addStretch(1);
  m_inlineCancelButton = new QPushButton(tr("Cancel"), m_inlineEditContainer);
  m_inlineCancelButton->setObjectName(QStringLiteral("momoInlineCancelButton"));
  m_inlineSaveButton = new QPushButton(tr("Save"), m_inlineEditContainer);
  m_inlineSaveButton->setObjectName(QStringLiteral("momoInlineSaveButton"));
  editBtnRow->addWidget(m_inlineCancelButton);
  editBtnRow->addWidget(m_inlineSaveButton);
  editLayout->addLayout(editBtnRow);

  m_inlineEditContainer->hide();

  streamOuter->addWidget(centerCol, 6);
  streamOuter->addStretch(1);

  splitter->addWidget(streamHost);
  splitter->setSizes({c_sidebarWidth, c_streamMaxWidth});
  rootLayout->addWidget(splitter, 1);

  // Search debounce timer.
  m_searchTimer = new QTimer(this);
  m_searchTimer->setSingleShot(true);
  m_searchTimer->setInterval(120);
  connect(m_searchTimer, &QTimer::timeout, this, [this]() {
    m_proxyModel->setSearchText(m_searchEdit->text());
    updateFilterHeader();
  });
  connect(m_searchEdit, &QLineEdit::textChanged, this, [this]() { m_searchTimer->start(); });
  connect(m_searchEdit, &QLineEdit::returnPressed, this, [this]() {
    m_searchTimer->stop();
    m_proxyModel->setSearchText(m_searchEdit->text());
    updateFilterHeader();
  });

  connect(m_sortNewestAction, &QAction::triggered, this,
          [this]() { m_proxyModel->setNewestFirst(true); });
  connect(m_sortOldestAction, &QAction::triggered, this,
          [this]() { m_proxyModel->setNewestFirst(false); });

  connect(m_scopeList, &QListWidget::currentRowChanged, this, [this](int p_row) {
    if (m_updatingSidebar || p_row < 0) {
      return;
    }
    const auto scope = static_cast<MomoFilterProxyModel::Scope>(p_row);
    m_proxyModel->setScope(scope);
    if (scope == MomoFilterProxyModel::Scope::Untagged) {
      applyTagFilter(QString());
    } else {
      updateFilterHeader();
    }
  });

  connect(m_tagTree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem *p_item, int) {
    if (m_updatingSidebar || !p_item) {
      return;
    }
    const QString tag = p_item->data(0, Qt::UserRole).toString();
    applyTagFilter(m_proxyModel->tagFilter() == tag ? QString() : tag);
  });

  connect(m_activeTagChip, &QPushButton::clicked, this, [this]() { applyTagFilter(QString()); });

  connect(m_delegate, &MomoCardDelegate::tagClicked, this, &MomoBrowseWidget::applyTagFilter);
  connect(m_delegate, &MomoCardDelegate::editRequested, this, &MomoBrowseWidget::startInlineEdit);
  connect(m_delegate, &MomoCardDelegate::copyRequested, this,
          &MomoBrowseWidget::copyMemoToClipboard);
  connect(m_delegate, &MomoCardDelegate::deleteRequested, this,
          &MomoBrowseWidget::requestDeleteMemo);

  connect(m_streamView->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this](int) { repositionInlineEditor(); });
  connect(m_streamView->verticalScrollBar(), &QScrollBar::rangeChanged, this,
          [this](int, int) { repositionInlineEditor(); });
  m_relayoutTimer = new QTimer(this);
  m_relayoutTimer->setSingleShot(true);
  m_relayoutTimer->setInterval(0);
  connect(m_relayoutTimer, &QTimer::timeout, this, [this]() {
    if (m_delegate) {
      m_delegate->clearCache();
    }
    if (m_streamView) {
      m_streamView->doItemsLayout();
    }
    repositionInlineEditor();
  });
  m_copiedResetTimer = new QTimer(this);
  m_copiedResetTimer->setSingleShot(true);
  m_copiedResetTimer->setInterval(1500);
  connect(m_copiedResetTimer, &QTimer::timeout, this, [this]() {
    if (m_delegate) {
      m_delegate->setCopiedMemoId(QString());
    }
    if (m_streamView) {
      m_streamView->viewport()->update();
    }
  });
  connect(m_proxyModel, &QAbstractItemModel::layoutChanged, this,
          &MomoBrowseWidget::repositionInlineEditor);
  connect(m_proxyModel, &QAbstractItemModel::rowsInserted, this,
          [this]() { repositionInlineEditor(); });
  connect(m_proxyModel, &QAbstractItemModel::rowsRemoved, this,
          [this]() { repositionInlineEditor(); });
  connect(m_proxyModel, &QAbstractItemModel::modelReset, this,
          &MomoBrowseWidget::repositionInlineEditor);

  connect(m_streamView, &QWidget::customContextMenuRequested, this,
          &MomoBrowseWidget::showCardContextMenu);

  connect(m_inlineCancelButton, &QPushButton::clicked, this, &MomoBrowseWidget::cancelInlineEdit);
  connect(m_inlineSaveButton, &QPushButton::clicked, this, &MomoBrowseWidget::commitInlineEdit);
  connect(m_inlineEditor, &SimpleMarkdownEditor::textChanged, this, [this]() {
    if (m_loadingInline || m_editingMemoId.isEmpty()) {
      return;
    }
    const QString text = m_inlineEditor->toPlainText();
    if (text == m_lastInlineText) {
      return;
    }
    m_lastInlineText = text;
    updateInlineEditButtons();
    emit inlineEditDirtyChanged();
  });
  connect(m_inlineEditor, &SimpleMarkdownEditor::imageInserted, this,
          &MomoBrowseWidget::imageInserted);
  connect(m_inlineEditor, &SimpleMarkdownEditor::createdLinkInserted, this,
          &MomoBrowseWidget::createdLinkInserted);
  connect(m_inlineEditor, &SimpleMarkdownEditor::linkActivated, this,
          [this](const QString &p_url, SimpleMarkdownEditor::LinkActivationType p_type) {
            emit linkActivated(p_url,
                               p_type == SimpleMarkdownEditor::LinkActivationType::ContextMenu);
          });

  if (auto *textEdit = m_inlineEditor->getTextEdit()) {
    textEdit->installEventFilter(this);
  }
  auto *cancelEsc = new QShortcut(QKeySequence(Qt::Key_Escape), m_inlineEditContainer);
  cancelEsc->setContext(Qt::WidgetWithChildrenShortcut);
  connect(cancelEsc, &QShortcut::activated, this, &MomoBrowseWidget::cancelInlineEdit);

  rebuildSidebar();
  updateFilterHeader();
}

void MomoBrowseWidget::setDeleteConfirmCallback(DeleteConfirmCallback p_callback) {
  m_deleteConfirmCallback = std::move(p_callback);
}

void MomoBrowseWidget::resetForDocumentSwitch() {
  ++m_documentGeneration;
  if (m_searchTimer) {
    m_searchTimer->stop();
  }
  cancelInlineEdit();
  if (m_copiedResetTimer) {
    m_copiedResetTimer->stop();
  }
  if (m_delegate) {
    m_delegate->setCopiedMemoId(QString());
  }
  {
    QScopedValueRollback<bool> guard(m_updatingSidebar, true);
    if (m_searchEdit) {
      const QSignalBlocker blocker(m_searchEdit);
      m_searchEdit->clear();
    }
    if (m_sortNewestAction) {
      m_sortNewestAction->setChecked(true);
    }
    if (m_proxyModel) {
      m_proxyModel->setScope(MomoFilterProxyModel::Scope::All);
      m_proxyModel->setTagFilter(QString());
      m_proxyModel->setSearchText(QString());
      m_proxyModel->setNewestFirst(true);
    }
  }
  setEntries({});
  setHasDraft(false);
  setDocumentContext(QString());
  setEditable(false);
}

void MomoBrowseWidget::setEntries(QVector<MomoEntry> p_entries) {
  if (m_delegate) {
    m_delegate->clearCache();
  }
  m_proxyModel->setLocalToday(QDate::currentDate());
  m_listModel->setEntries(std::move(p_entries));
  rebuildSidebar();
  updateFilterHeader();
  if (!m_editingMemoId.isEmpty()) {
    const int row = m_listModel->findRowById(m_editingMemoId);
    const MomoEntry *entry = m_listModel->entryAt(row);
    if (!entry) {
      if (!hasUnsavedInlineEdit()) {
        cancelInlineEdit();
      } else {
        m_editingConflict = true;
        emit statusMessage(
            tr("The memo being edited was removed externally; unsaved text was preserved"));
      }
    } else if (entry->m_body != m_editingSourceBody) {
      if (!hasUnsavedInlineEdit()) {
        m_editingSourceBody = entry->m_body;
        QScopedValueRollback<bool> guard(m_loadingInline, true);
        m_inlineEditor->setPlainText(entry->m_body);
        m_editingOriginalBody = m_inlineEditor->toPlainText();
        m_lastInlineText = m_editingOriginalBody;
      } else {
        m_editingConflict = true;
        emit statusMessage(
            tr("This memo changed externally; save was blocked to prevent overwriting"));
      }
    }
  }
  repositionInlineEditor();
}

void MomoBrowseWidget::setHasDraft(bool p_hasDraft) {
  if (m_draftBanner) {
    m_draftBanner->setVisible(p_hasDraft);
  }
}

void MomoBrowseWidget::setEditable(bool p_editable) {
  m_editable = p_editable;
  if (m_delegate) {
    m_delegate->setEditable(p_editable);
  }
  if (m_inlineEditor) {
    m_inlineEditor->setReadOnly(!p_editable);
  }
  updateInlineEditButtons();
  if (m_streamView) {
    m_streamView->viewport()->update();
  }
}

void MomoBrowseWidget::setDocumentContext(const QString &p_notebookId, const QString &p_baseDir,
                                          const QString &p_bufferId) {
  if (m_inlineEditor) {
    m_inlineEditor->setDocumentContext(p_notebookId, p_baseDir, p_bufferId);
  }
}

void MomoBrowseWidget::focusSearch() {
  if (m_searchEdit) {
    m_searchEdit->setFocus();
    m_searchEdit->selectAll();
  }
}

void MomoBrowseWidget::startInlineEdit(const QString &p_id) {
  if (!m_editable || p_id.isEmpty()) {
    return;
  }
  if (m_editingMemoId == p_id) {
    repositionInlineEditor();
    if (m_inlineEditor) {
      m_inlineEditor->getTextEdit()->setFocus();
    }
    return;
  }
  if (!m_editingMemoId.isEmpty()) {
    if (hasUnsavedInlineEdit()) {
      emit statusMessage(tr("Save or cancel the current edit before editing another memo"));
      repositionInlineEditor();
      if (m_inlineEditor) {
        m_inlineEditor->getTextEdit()->setFocus();
      }
      return;
    }
    cancelInlineEdit();
  }
  const int row = m_listModel->findRowById(p_id);
  const MomoEntry *entry = m_listModel->entryAt(row);
  if (!entry) {
    return;
  }
  m_editingMemoId = entry->m_id;
  m_editingSourceBody = entry->m_body;
  m_editingConflict = false;
  m_pendingScrollToEditing = true;
  m_inlineEditHeader->setText(tr("Editing memo · %1").arg(entry->localCreatedText()));
  {
    QScopedValueRollback<bool> guard(m_loadingInline, true);
    m_inlineEditor->setPlainText(entry->m_body);
    m_inlineEditor->getTextEdit()->document()->clearUndoRedoStacks();
    // Capture baseline from the editor's normalized text so CRLF memos do not
    // appear dirty merely from opening the inline editor.
    m_editingOriginalBody = m_inlineEditor->toPlainText();
    m_lastInlineText = m_editingOriginalBody;
  }
  m_delegate->setEditingMemoId(m_editingMemoId, c_inlineCardHeight);
  m_streamView->doItemsLayout();
  const QModelIndex srcIdx = m_listModel->index(row, 0);
  const QModelIndex proxyIdx = m_proxyModel->mapFromSource(srcIdx);
  if (proxyIdx.isValid()) {
    m_streamView->scrollTo(proxyIdx, QAbstractItemView::EnsureVisible);
  }
  repositionInlineEditor();
  QTimer::singleShot(0, this, &MomoBrowseWidget::repositionInlineEditor);
  updateInlineEditButtons();
  m_inlineEditor->getTextEdit()->setFocus();
  emit inlineEditDirtyChanged();
}

void MomoBrowseWidget::cancelInlineEdit() {
  if (m_editingMemoId.isEmpty()) {
    return;
  }
  m_editingMemoId.clear();
  m_editingOriginalBody.clear();
  m_editingSourceBody.clear();
  m_editingConflict = false;
  m_pendingScrollToEditing = false;
  m_lastInlineText.clear();
  {
    QScopedValueRollback<bool> guard(m_loadingInline, true);
    m_inlineEditor->setPlainText(QString());
    m_inlineEditor->getTextEdit()->document()->clearUndoRedoStacks();
  }
  m_inlineEditContainer->hide();
  if (m_delegate) {
    m_delegate->setEditingMemoId(QString());
  }
  if (m_streamView) {
    m_streamView->doItemsLayout();
  }
  emit inlineEditDirtyChanged();
}

bool MomoBrowseWidget::eventFilter(QObject *p_watched, QEvent *p_event) {
  if (m_streamView && p_watched == m_streamView->viewport() && p_event->type() == QEvent::Resize) {
    const int newWidth = m_streamView->viewport()->width();
    if (m_lastViewportWidth >= 0 && newWidth != m_lastViewportWidth && m_relayoutTimer) {
      m_relayoutTimer->start();
    }
    m_lastViewportWidth = newWidth;
    repositionInlineEditor();
  } else if (m_inlineEditor && p_watched == m_inlineEditor->getTextEdit() && p_event) {
    if (p_event->type() == QEvent::ShortcutOverride || p_event->type() == QEvent::KeyPress) {
      auto *keyEvent = static_cast<QKeyEvent *>(p_event);
      const bool isCtrlEnter =
          (keyEvent->modifiers() & Qt::ControlModifier) &&
          !(keyEvent->modifiers() & (Qt::AltModifier | Qt::ShiftModifier)) &&
          (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter);
      if (isCtrlEnter) {
        keyEvent->accept();
        if (p_event->type() == QEvent::KeyPress) {
          commitInlineEdit();
        }
        return true;
      }
    }
  }
  return QWidget::eventFilter(p_watched, p_event);
}
void MomoBrowseWidget::changeEvent(QEvent *p_event) {
  QWidget::changeEvent(p_event);
  if (p_event &&
      (p_event->type() == QEvent::StyleChange || p_event->type() == QEvent::FontChange)) {
    updateScopeListHeight();
  }
}

void MomoBrowseWidget::repositionInlineEditor() {
  if (!m_inlineEditContainer || !m_streamView) {
    return;
  }
  if (m_editingMemoId.isEmpty()) {
    m_inlineEditContainer->hide();
    return;
  }
  const int row = m_listModel->findRowById(m_editingMemoId);
  if (row < 0) {
    // Memo was removed externally while dirty: keep editor visible at top of viewport
    // so the user can still copy or cancel their unsaved text.
    if (hasUnsavedInlineEdit()) {
      const int w = qMax(200, m_streamView->viewport()->width() - 2 * c_cardOuterMarginH - 12);
      m_inlineEditContainer->setGeometry(c_cardOuterMarginH + 6, c_cardOuterMarginV + 6, w,
                                         c_inlineCardHeight - 12);
      m_inlineEditContainer->show();
      m_inlineEditContainer->raise();
    } else {
      m_inlineEditContainer->hide();
    }
    return;
  }
  const QModelIndex proxyIdx = m_proxyModel->mapFromSource(m_listModel->index(row, 0));
  if (!proxyIdx.isValid()) {
    // Filtered out temporarily; preserve editing state without displaying over another row.
    m_inlineEditContainer->hide();
    return;
  }
  QRect rect = m_streamView->visualRect(proxyIdx);
  if (!rect.isValid()) {
    // Batched layout may not have laid out rows past the first batch yet; schedule retry.
    m_streamView->scrollTo(proxyIdx, QAbstractItemView::EnsureVisible);
    rect = m_streamView->visualRect(proxyIdx);
    if (!rect.isValid()) {
      QTimer::singleShot(16, this, &MomoBrowseWidget::repositionInlineEditor);
      m_inlineEditContainer->hide();
      return;
    }
  }
  if (m_pendingScrollToEditing) {
    m_pendingScrollToEditing = false;
    m_streamView->scrollTo(proxyIdx, QAbstractItemView::EnsureVisible);
    rect = m_streamView->visualRect(proxyIdx);
  }
  if (!rect.isValid() || !rect.intersects(m_streamView->viewport()->rect())) {
    m_inlineEditContainer->hide();
    return;
  }
  const QRect inner = rect.adjusted(c_cardOuterMarginH + 6, c_cardOuterMarginV + 6,
                                    -c_cardOuterMarginH - 6, -c_cardOuterMarginV - 6);
  m_inlineEditContainer->setGeometry(inner);
  m_inlineEditContainer->show();
  m_inlineEditContainer->raise();
}

void MomoBrowseWidget::requestDeleteMemo(const QString &p_id) {
  if (!m_editable || p_id.isEmpty()) {
    return;
  }
  const int preRow = m_listModel->findRowById(p_id);
  const MomoEntry *preEntry = m_listModel->entryAt(preRow);
  if (!preEntry) {
    return;
  }
  const quint64 gen = m_documentGeneration;
  const QString snapshotBody = preEntry->m_body;
  const QDateTime snapshotModifiedAt = preEntry->m_modifiedAtUtc;
  const bool editingDirty = (m_editingMemoId == p_id) && hasUnsavedInlineEdit();
  bool confirmed = false;
  if (m_deleteConfirmCallback) {
    confirmed = m_deleteConfirmCallback(p_id, editingDirty);
  } else {
    const QString text = editingDirty ? tr("Delete this memo and discard its unsaved changes?")
                                      : tr("Delete this memo? This cannot be undone.");
    confirmed =
        QMessageBox::question(this, tr("Delete Memo"), text, QMessageBox::Yes | QMessageBox::No,
                              QMessageBox::No) == QMessageBox::Yes;
  }
  if (!confirmed || gen != m_documentGeneration || !m_editable) {
    return;
  }
  const MomoEntry *postEntry = m_listModel->entryAt(m_listModel->findRowById(p_id));
  if (!postEntry || postEntry->m_body != snapshotBody ||
      postEntry->m_modifiedAtUtc != snapshotModifiedAt) {
    emit statusMessage(tr("This memo changed externally; delete was cancelled"));
    return;
  }
  emit memoDeleteRequested(p_id);
}

bool MomoBrowseWidget::hasUnsavedInlineEdit() const {
  return !m_editingMemoId.isEmpty() && m_inlineEditor &&
         m_inlineEditor->toPlainText() != m_editingOriginalBody;
}

QString MomoBrowseWidget::editingMemoBody() const {
  return m_inlineEditor ? m_inlineEditor->toPlainText() : QString();
}

void MomoBrowseWidget::commitInlineEdit() {
  if (!m_editable || m_editingMemoId.isEmpty() || !m_inlineEditor) {
    return;
  }
  const QString newBody = m_inlineEditor->toPlainText();
  if (newBody.trimmed().isEmpty()) {
    emit statusMessage(tr("Memo cannot be empty"));
    return;
  }
  const QString id = m_editingMemoId;
  emit memoEditCommitted(id, newBody);
}

void MomoBrowseWidget::copyMemoToClipboard(const QString &p_id) {
  const int row = m_listModel->findRowById(p_id);
  const MomoEntry *entry = m_listModel->entryAt(row);
  if (!entry) {
    return;
  }
  if (auto *clipboard = QApplication::clipboard()) {
    clipboard->setText(entry->m_body);
    if (m_delegate) {
      m_delegate->setCopiedMemoId(p_id);
    }
    if (m_streamView) {
      m_streamView->viewport()->update();
    }
    if (m_copiedResetTimer) {
      m_copiedResetTimer->start();
    }
    emit statusMessage(tr("Memo copied to clipboard"));
  }
}

void MomoBrowseWidget::showCardContextMenu(const QPoint &p_pos) {
  const QModelIndex idx = m_streamView->indexAt(p_pos);
  if (!idx.isValid()) {
    return;
  }
  const QString id = idx.data(MomoListModel::IdRole).toString();
  QMenu menu(this);
  if (m_editable) {
    menu.addAction(tr("Edit"), this, [this, id]() { startInlineEdit(id); });
  }
  menu.addAction(tr("Copy"), this, [this, id]() { copyMemoToClipboard(id); });
  if (m_editable) {
    menu.addSeparator();
    menu.addAction(tr("Delete"), this, [this, id]() { requestDeleteMemo(id); });
  }
  menu.exec(m_streamView->viewport()->mapToGlobal(p_pos));
}

void MomoBrowseWidget::applyTagFilter(const QString &p_tag) {
  m_proxyModel->setTagFilter(p_tag);
  if (!p_tag.isEmpty() && m_proxyModel->scope() == MomoFilterProxyModel::Scope::Untagged) {
    QScopedValueRollback<bool> guard(m_updatingSidebar, true);
    m_proxyModel->setScope(MomoFilterProxyModel::Scope::All);
    m_scopeList->setCurrentRow(0);
  }
  updateFilterHeader();
}

void MomoBrowseWidget::rebuildSidebar() {
  QScopedValueRollback<bool> guard(m_updatingSidebar, true);
  const int currentScope = static_cast<int>(m_proxyModel->scope());
  const QDate today = QDate::currentDate();

  m_scopeList->clear();
  auto addScopeItem = [this](const QString &p_label, int p_count) {
    auto *item = new QListWidgetItem(p_label, m_scopeList);
    item->setData(c_sidebarCountRole, p_count);
  };
  addScopeItem(tr("All Memos"), m_listModel->totalCount());
  addScopeItem(tr("Today"), m_listModel->todayCount(today));
  addScopeItem(tr("Last 7 Days"), m_listModel->last7DaysCount(today));
  addScopeItem(tr("Untagged"), m_listModel->untaggedCount());
  m_scopeList->setCurrentRow(qBound(0, currentScope, m_scopeList->count() - 1));
  updateScopeListHeight();

  m_tagTree->clear();
  const QMap<QString, int> counts = m_listModel->hierarchicalTagCounts();
  QMap<QString, QTreeWidgetItem *> nodes;
  for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
    const QString &fullTag = it.key();
    const int slash = fullTag.lastIndexOf(QLatin1Char('/'));
    const QString leaf = slash >= 0 ? fullTag.mid(slash + 1) : fullTag;
    const QString parentKey = slash >= 0 ? fullTag.left(slash) : QString();

    auto *item = new QTreeWidgetItem();
    item->setText(0, QLatin1Char('#') + leaf);
    item->setData(0, Qt::UserRole, fullTag);
    item->setData(0, c_sidebarCountRole, it.value());

    if (!parentKey.isEmpty() && nodes.contains(parentKey)) {
      nodes.value(parentKey)->addChild(item);
    } else {
      m_tagTree->addTopLevelItem(item);
    }
    nodes.insert(fullTag, item);
  }
  m_tagTree->expandAll();
}

void MomoBrowseWidget::refreshThemeIcons() {
  if (!m_sortButton) {
    return;
  }
  if (auto *theme = m_services.get<ThemeService>()) {
    m_sortButton->setIcon(
        IconUtils::fetchIconWithDisabledState(theme->getIconFile(QStringLiteral("sort.svg"))));
  }
}

void MomoBrowseWidget::updateScopeListHeight() {
  if (!m_scopeList) {
    return;
  }
  int total = m_scopeList->frameWidth() * 2 + m_scopeList->contentsMargins().top() +
              m_scopeList->contentsMargins().bottom();
  for (int i = 0; i < m_scopeList->count(); ++i) {
    const int rowH = m_scopeList->sizeHintForRow(i);
    total += (rowH > 0 ? rowH : 28) + m_scopeList->spacing() * 2;
  }
  m_scopeList->setFixedHeight(qMax(1, total));
}

void MomoBrowseWidget::updateFilterHeader() {
  const QString &tag = m_proxyModel->tagFilter();
  if (tag.isEmpty()) {
    m_activeTagChip->hide();
  } else {
    m_activeTagChip->setText(QStringLiteral("#%1  ×").arg(tag));
    m_activeTagChip->show();
  }
  const int shown = m_proxyModel->rowCount();
  m_countLabel->setText(tr("%n memo(s)", "", shown));
}

void MomoBrowseWidget::updateInlineEditButtons() {
  if (!m_inlineSaveButton) {
    return;
  }
  const bool valid = m_editable && !m_editingMemoId.isEmpty() && m_inlineEditor &&
                     !m_inlineEditor->toPlainText().trimmed().isEmpty();
  m_inlineSaveButton->setEnabled(valid);
}
