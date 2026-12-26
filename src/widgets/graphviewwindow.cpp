#include "graphviewwindow.h"

#include "editors/graphvieweditor.h"
#include "editors/statuswidget.h"
#include "inlinebanner.h"
#include "viewwindowtoolbarhelper2.h"
#include "zoomtoolbar.h"
#include <QAction>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QHideEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QShowEvent>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <controllers/graphviewwindowcontroller.h>

using namespace vnotex;

namespace {
QString
unavailableTargetsKey(const QVector<GraphViewWindowController::UnavailableTarget> &p_targets) {
  QStringList parts;
  parts.reserve(p_targets.size());
  for (const auto &entry : p_targets) {
    parts.append(entry.sourcePath + QLatin1Char('\x1f') + entry.url + QLatin1Char('\x1f') +
                 entry.targetId);
  }
  return parts.join(QLatin1Char('\x1e'));
}
} // namespace

GraphViewWindow::GraphViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                 QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent) {
  setObjectName(QStringLiteral("graphViewWindow"));
  setFileType(QStringLiteral("GraphView"));
  // Factory admission owns provenance. Never read a file body, even for an invalid direct caller.
  if (p_buffer.isValid() && p_buffer.isMemoryBacked() && p_buffer.isReadOnly() &&
      !p_buffer.canSave() && !p_buffer.canReload())
    m_descriptor = p_buffer.getContentRaw();
  const auto rootId =
      QJsonDocument::fromJson(m_descriptor).object().value(QStringLiteral("rootId")).toString();
  m_controller = new GraphViewWindowController(p_services, rootId, this);
  m_editor = new GraphViewEditor(p_services, *m_controller, this);
  setupToolBar();
  m_queryError = new QLabel(this);
  m_queryError->setObjectName(QStringLiteral("graphQueryError"));
  m_queryError->setTextFormat(Qt::PlainText);
  m_queryError->setWordWrap(true);
  m_queryError->hide();
  addTopWidget(m_queryError);
  m_banner = new InlineBanner(this);
  m_banner->setObjectName(QStringLiteral("graphActionResult"));
  m_banner->hide();
  m_bannerDetailsButton = m_banner->addActionButton(tr("Details"));
  m_bannerDetailsButton->setObjectName(QStringLiteral("graphBannerDetailsButton"));
  m_bannerDetailsButton->hide();
  m_bannerCloseButton = m_banner->addActionButton(tr("Close"));
  m_bannerCloseButton->setObjectName(QStringLiteral("graphBannerCloseButton"));
  connect(m_bannerDetailsButton, &QPushButton::clicked, this,
          &GraphViewWindow::showUnavailableTargetsDialog);
  connect(m_bannerCloseButton, &QPushButton::clicked, this, &GraphViewWindow::dismissBanner);
  addTopWidget(m_banner);
  setCentralWidget(m_editor);
  setFocusProxy(m_editor);
  setStatusWidget(QSharedPointer<StatusWidget>::create());

  connect(m_controller, &GraphViewWindowController::graphChanged, this,
          &GraphViewWindow::applyGraph);
  connect(m_controller, &GraphViewWindowController::actionStateChanged, this,
          &GraphViewWindow::updateActions);
  connect(m_controller, &GraphViewWindowController::message, this,
          [this](const QString &text, bool error, bool unavailableTarget) {
            m_bannerKind =
                (error && unavailableTarget) ? BannerKind::UnavailableAction : BannerKind::Action;
            m_banner->setText(text);
            m_banner->setSeverity(error ? InlineBanner::Severity::Error
                                        : InlineBanner::Severity::Info);
            m_bannerDetailsButton->setVisible(error && unavailableTarget &&
                                              !m_controller->unavailableTargets().isEmpty());
            m_bannerCloseButton->setVisible(true);
            m_banner->show();
          });
  connect(m_editor, &GraphViewEditor::nodeOpenRequested, this, &GraphViewWindow::activateNode);
  connect(m_editor, &GraphViewEditor::nodeExpandRequested, this, [this](const QString &p_id) {
    if (getBuffer().isValid() && !m_loading && m_editor->isEnabled())
      m_controller->expandNode(p_id);
  });
  connect(m_editor, &m3::qt::MindMapEditor::selectionChanged, this, [this]() {
    if (!m_loading) {
      syncOccurrenceSelection();
      if (m_contentLoaded) {
        recordPositionHistory();
      }
    }
  });
  connect(m_editor, &GraphViewEditor::occurrenceSelected, this, [this](const QString &p_id) {
    if (getBuffer().isValid() && !m_loading && m_editor->isEnabled())
      m_controller->selectOccurrence(p_id);
  });
  connect(m_editor, &GraphViewEditor::occurrenceActivated, this, [this](const QString &p_id) {
    if (getBuffer().isValid() && !m_loading && m_editor->isEnabled())
      m_controller->activateOccurrence(p_id);
  });
  connect(m_refreshAction, &QAction::triggered, this, &GraphViewWindow::confirmRefresh);
  connect(m_resumeAction, &QAction::triggered, m_controller,
          &GraphViewWindowController::resumeMove);
  updateActions();
}

ViewPositionHistory::Entry GraphViewWindow::captureHistoryPosition() const {
  if (!m_contentLoaded || m_loading || !m_editor) {
    return {};
  }
  const QString nodeId = m_editor->selectedNodeId();
  const auto center = m_editor->cameraCenter();
  if (nodeId.isEmpty() && !center) {
    return {};
  }
  QJsonObject state;
  if (!nodeId.isEmpty()) {
    state.insert(QStringLiteral("nodeId"), nodeId);
  }
  if (center) {
    state.insert(QStringLiteral("centerX"), center->x());
    state.insert(QStringLiteral("centerY"), center->y());
  }
  ViewPositionHistory::Entry entry;
  entry.m_mode = m_mode;
  entry.m_anchorKey = nodeId;
  entry.m_customState = state;
  return entry;
}

bool GraphViewWindow::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  if (!m_contentLoaded || m_loading || !m_editor || !p_entry.hasCustomState()) {
    return false;
  }
  const QString nodeId = p_entry.m_customState.value(QStringLiteral("nodeId")).toString();
  if (!nodeId.isEmpty() && m_editor->focusNode(nodeId)) {
    return true;
  }
  const auto x = p_entry.m_customState.value(QStringLiteral("centerX"));
  const auto y = p_entry.m_customState.value(QStringLiteral("centerY"));
  if (x.isDouble() && y.isDouble() && qIsFinite(x.toDouble()) && qIsFinite(y.toDouble())) {
    m_editor->setCameraCenter(QPointF(x.toDouble(), y.toDouble()));
    return true;
  }
  return false;
}

void GraphViewWindow::setupToolBar() {
  auto *toolBar = createToolBar(this);
  toolBar->setObjectName(QStringLiteral("graphViewToolBar"));
  toolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
  addToolBar(toolBar);

  m_refreshAction = toolBar->addAction(
      ViewWindowToolBarHelper2::generateIcon(getServices(), QStringLiteral("reload.svg")),
      tr("Refresh Link Metadata"));
  m_refreshAction->setObjectName(QStringLiteral("refreshLinkMetadata"));
  m_refreshAction->setProperty("iconName", QStringLiteral("reload.svg"));
  m_resumeAction = toolBar->addAction(ViewWindowToolBarHelper2::generateIcon(
                                          getServices(), QStringLiteral("circle_fading_play.svg")),
                                      tr("Resume Note Move"));
  m_resumeAction->setObjectName(QStringLiteral("resumeNoteLinkMove"));
  m_resumeAction->setProperty("iconName", QStringLiteral("circle_fading_play.svg"));

  addRightCommonToolBarActions(toolBar);
}

void GraphViewWindow::addAdditionalViewToolBarActions(QToolBar *p_toolBar) {
  m_zoomToolBar = ViewWindowToolBarHelper2::addZoomToolBar(p_toolBar, getServices());
  m_zoomToolBar->setShortcutTips(QKeySequence(Qt::CTRL | Qt::Key_Equal),
                                 QKeySequence(Qt::CTRL | Qt::Key_Minus));
  connect(m_zoomToolBar, &ZoomToolBar::zoomRequested, this, &GraphViewWindow::zoom);
  connect(m_zoomToolBar, &ZoomToolBar::zoomSelected, this, [this](qreal p_zoom) {
    if (p_zoom == -1.0) {
      m_editor->fitToWidth();
    } else if (p_zoom == 0.0) {
      m_editor->fitToContents();
    } else {
      m_editor->zoom(p_zoom / m_editor->zoomFactor());
    }
    syncZoomControls();
  });
  connect(m_editor, &m3::qt::MindMapEditor::zoomChanged, this, &GraphViewWindow::syncZoomControls);
  syncZoomControls();
}

void GraphViewWindow::syncZoomControls() {
  using ZoomMode = m3::qt::MindMapEditor::ZoomMode;
  const auto mode = m_editor->zoomMode();
  m_zoomToolBar->setEnabled(m_editor->isEnabled());
  m_zoomToolBar->setZoom(mode == ZoomMode::Width  ? -1.0
                         : mode == ZoomMode::Page ? 0.0
                                                  : m_editor->zoomFactor());
}

void GraphViewWindow::setRefreshNotebookId(const QString &p_id) {
  m_controller->setRefreshNotebookId(p_id);
}

QString GraphViewWindow::getName() const {
  return m_controller && !m_controller->rootLabel().isEmpty()
             ? tr("Graph: %1").arg(m_controller->rootLabel())
             : tr("Graph");
}

void GraphViewWindow::setMode(ViewWindowMode) {
  // There is no Edit mode or graph writer, regardless of inherited open settings.
  m_mode = ViewWindowMode::Read;
  m_editor->setReadOnly(true);
}

QString GraphViewWindow::getLatestContent() const { return QString::fromUtf8(m_descriptor); }

void GraphViewWindow::setModified(bool) {
  // Generated content has no editable document or dirty state.
}

void GraphViewWindow::syncEditorFromBuffer() {
  // The descriptor is immutable; a refresh re-queries its UUID without changing the buffer.
  m_controller->invalidate();
}

void GraphViewWindow::showEvent(QShowEvent *p_event) {
  ViewWindow2::showEvent(p_event);
  m_controller->setVisible(true);
}

void GraphViewWindow::hideEvent(QHideEvent *p_event) {
  m_controller->setVisible(false);
  ViewWindow2::hideEvent(p_event);
}

void GraphViewWindow::applyGraph() {
  const QPointer<GraphViewWindow> guard(this);
  m_loading = true;
  const bool loaded = m_editor->loadProjection(m_controller->projection());
  if (!guard)
    return;
  m_contentLoaded = loaded;
  m_loading = false;
  m_editor->setEnabled(loaded);
  syncZoomControls();
  m_queryError->setText(loaded ? m_controller->queryError() : m_editor->lastError());
  m_queryError->setVisible(!m_queryError->text().isEmpty());
  syncUnavailableTargetsBanner();
  syncOccurrenceSelection();
  if (m_contentLoaded) {
    recordPositionHistory();
  }
  if (guard)
    emit nameChanged();
}

void GraphViewWindow::syncUnavailableTargetsBanner() {
  const auto &unavailable = m_controller->unavailableTargets();
  if (!m_contentLoaded || !m_controller->queryError().isEmpty() || unavailable.isEmpty()) {
    m_lastUnavailableKey.clear();
    m_dismissedUnavailableKey.clear();
    if (m_bannerKind == BannerKind::UnavailableSummary ||
        m_bannerKind == BannerKind::UnavailableAction) {
      m_bannerKind = BannerKind::None;
      m_banner->hide();
    }
    m_bannerDetailsButton->setVisible(false);
    return;
  }
  const auto key = unavailableTargetsKey(unavailable);
  const bool changed = key != m_lastUnavailableKey;
  m_lastUnavailableKey = key;
  if (key == m_dismissedUnavailableKey) {
    return;
  }
  if (!m_banner->isVisible() || m_bannerKind == BannerKind::UnavailableSummary || changed) {
    const int count = m_controller->unavailableTargetCount();
    m_banner->setText(tr("%n link target(s) unavailable (missing or closed notebook)", "", count));
    m_banner->setSeverity(InlineBanner::Severity::Warning);
    m_bannerDetailsButton->setVisible(true);
    m_bannerCloseButton->setVisible(true);
    m_bannerKind = BannerKind::UnavailableSummary;
    m_banner->show();
  }
}

void GraphViewWindow::dismissBanner() {
  if (m_bannerKind == BannerKind::UnavailableSummary ||
      m_bannerKind == BannerKind::UnavailableAction) {
    m_dismissedUnavailableKey = m_lastUnavailableKey;
  }
  m_bannerKind = BannerKind::None;
  m_banner->hide();
}

void GraphViewWindow::showUnavailableTargetsDialog() {
  const auto unavailable = m_controller->unavailableTargets();
  if (unavailable.isEmpty())
    return;
  const QPointer<QDialog> dialog(new QDialog(this));
  dialog->setObjectName(QStringLiteral("graphUnavailableTargetsDialog"));
  dialog->setWindowTitle(tr("Unavailable Link Targets"));
  dialog->resize(640, 360);

  auto *layout = new QVBoxLayout(dialog);
  auto *summary = new QLabel(
      tr("The following link targets are unavailable (deleted or in a closed notebook):"), dialog);
  summary->setTextFormat(Qt::PlainText);
  summary->setWordWrap(true);
  layout->addWidget(summary);

  auto *tree = new QTreeWidget(dialog);
  tree->setObjectName(QStringLiteral("graphUnavailableTargetsTree"));
  tree->setColumnCount(3);
  tree->setHeaderLabels({tr("Link"), tr("Source Note"), tr("Target ID")});
  tree->setRootIsDecorated(false);
  tree->setAlternatingRowColors(true);
  tree->setSelectionMode(QAbstractItemView::SingleSelection);
  tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
  tree->setAllColumnsShowFocus(true);
  tree->setUniformRowHeights(true);
  tree->header()->setStretchLastSection(true);
  for (const auto &entry : unavailable) {
    auto *item = new QTreeWidgetItem(tree, {entry.url, entry.sourcePath, entry.targetId});
    item->setToolTip(0, entry.url);
    item->setToolTip(1, entry.sourcePath);
    item->setToolTip(2, entry.targetId);
  }
  tree->resizeColumnToContents(0);
  tree->resizeColumnToContents(1);
  layout->addWidget(tree, 1);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
  connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
  layout->addWidget(buttons);

  dialog->exec();
  if (dialog)
    dialog->deleteLater();
}

void GraphViewWindow::syncOccurrenceSelection() {
  // Native selection has already resolved an explicit retained row, a sole row, or no row.
  // Aggregate link IDs never identify a reference and must not become recovery authority.
  m_controller->selectOccurrence(m_editor->isEnabled() ? m_editor->selectedOccurrenceId()
                                                       : QString());
}

void GraphViewWindow::updateActions() {
  m_refreshAction->setEnabled(getBuffer().isValid() && m_controller->canRefresh());
  m_resumeAction->setEnabled(m_editor->isEnabled() && m_controller->canResumeMove());
}

void GraphViewWindow::activateNode(const QString &p_id) {
  if (!getBuffer().isValid() || !m_controller->queryError().isEmpty())
    return;
  if (p_id == m_controller->rootId()) {
    emit sourceNoteRequested();
    return;
  }
  m_controller->activateNode(p_id);
}

void GraphViewWindow::findText(const QString &p_text, FindOptions p_options, bool p_incremental) {
  const QPointer<GraphViewWindow> guard(this);
  const auto generation = m_controller->generation();
  m3::qt::FindResult result;
  if (m_contentLoaded && !m_loading && m_editor->isEnabled() &&
      !m_controller->projection().isEmpty() && m_controller->queryError().isEmpty()) {
    result = m_editor->findText(p_text,
                                p_options.testFlag(FindOption::CaseSensitive) ? Qt::CaseSensitive
                                                                              : Qt::CaseInsensitive,
                                p_options.testFlag(FindOption::FindBackward), p_incremental);
  }
  if (guard && generation == m_controller->generation()) {
    showFindResult(QStringList(p_text), result.totalMatches, result.currentMatch);
  }
}

void GraphViewWindow::handleFindTextChanged(const QString &p_text, FindOptions p_options) {
  if (p_text.isEmpty() || p_options.testFlag(FindOption::IncrementalSearch)) {
    findText(p_text, p_options, true);
  }
}

void GraphViewWindow::handleFindNext(const QStringList &p_texts, FindOptions p_options) {
  findText(p_texts.isEmpty() ? QString() : p_texts.constFirst(), p_options, false);
}

void GraphViewWindow::handleFindAndReplaceWidgetOpened() {
  setFindAndReplaceReplaceEnabled(false);
  setFindAndReplaceOptionsEnabled(FindOption::WholeWordOnly | FindOption::RegularExpression, false);
}

void GraphViewWindow::handleFindAndReplaceWidgetClosed() { clearHighlights(); }

void GraphViewWindow::clearHighlights() { m_editor->clearFind(); }

void GraphViewWindow::confirmRefresh() {
  if (!getBuffer().isValid() || !m_controller->canRefresh())
    return;
  const auto notebookId = m_controller->refreshNotebookId();
  const auto context = m_controller->refreshContextGeneration();
  const auto bufferGeneration = getBufferGeneration();
  const QPointer<GraphViewWindow> guard(this);
  const QPointer<QMessageBox> dialog(new QMessageBox(
      QMessageBox::Question, m_refreshAction->text(),
      tr("Scan ordinary Markdown notes in the selected notebook “%1” and update their link "
         "metadata? "
         "Note bodies will not be changed. Protected notes and notes with unsaved edits or active "
         "saves are skipped. Targets must already exist in open notebooks.")
          .arg(m_controller->refreshNotebookLabel()),
      QMessageBox::NoButton, this));
  dialog->setObjectName(QStringLiteral("refreshLinkMetadataDialog"));
  dialog->setTextFormat(Qt::PlainText);
  auto *keep = dialog->addButton(QMessageBox::Cancel);
  auto *refresh = dialog->addButton(QMessageBox::Ok);
  refresh->setAutoDefault(false);
  dialog->setDefaultButton(keep);
  dialog->setEscapeButton(keep);
  dialog->exec();
  const bool accepted = dialog && dialog->clickedButton() == refresh;
  if (dialog)
    dialog->deleteLater();
  if (!guard || !accepted || !getBuffer().isValid() || bufferGeneration != getBufferGeneration())
    return;
  m_controller->refreshNotebook(notebookId, context);
}

void GraphViewWindow::handleEditorConfigChange() {
  ViewWindow2::handleEditorConfigChange();
  m_editor->applyConfig();
}

void GraphViewWindow::handleThemeChanged() {
  ViewWindow2::handleThemeChanged();
  m_editor->applyConfig();
}

void GraphViewWindow::scrollUp() { m_editor->scrollSteps(0, -1); }
void GraphViewWindow::scrollDown() { m_editor->scrollSteps(0, 1); }
void GraphViewWindow::zoom(bool p_zoomIn) { m_editor->zoom(p_zoomIn ? 1.2 : 1.0 / 1.2); }
void GraphViewWindow::resetZoom() { m_editor->resetZoom(); }
QString GraphViewWindow::selectedText() const { return m_editor->selectedText(); }
