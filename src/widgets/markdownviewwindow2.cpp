#include "markdownviewwindow2.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QMenu>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QStringView>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QWebEngineLoadingInfo>
#include <QWebEngineProfile>
#include <QWindow>

#include <algorithm>
#include <stdexcept>

#include <vtextedit/markdowndocument.h>
#include <vtextedit/markdowneditorconfig.h>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/markdownutils.h>
#include <vtextedit/previewmgr.h>
#include <vtextedit/syntaxhighlighting.h>
#include <vtextedit/texteditutils.h>
#include <vtextedit/vtextedit.h>

#include "imageviewer.h"
#include <controllers/imagehostcontroller.h>
#include <controllers/markdowneditorcontroller.h>
#include <controllers/markdownrendercontroller.h>
#include <controllers/markdownviewwindowcontroller.h>
#include <controllers/markdownwebjobcontroller.h>
#include <controllers/notelinkcontroller.h>
#include <controllers/outlinesectioneditor.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/logging.h>
#include <core/markdowneditorconfig.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/htmltemplateservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notelinkservice.h>
#include <core/sessionconfig.h>
#include <core/theme.h>
#include <core/widgetconfig.h>
#include <gui/services/themeservice.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/services/webviewjobs.h>
#include <gui/utils/externallinkconfirmation.h>
#include <gui/utils/imageutils.h>
#include <gui/utils/printutils.h>
#include <gui/utils/widgetutils.h>
#include <imagehost/iimagehostprovider.h>
#include <utils/fileutils2.h>
#include <utils/markdownlinkrewriter.h>
#include <utils/pathutils.h>
#include <utils/sectionnumberutils.h>
#include <utils/urlutils.h>
#include <vxcore/notebook_json_keys.h>

#include "../utils/scrollpreservationpolicy.h"
#include "buttonpopup.h"
#include "editors/editorstatusbarbinder.h"
#include "editors/graphvizhelper.h"
#include "editors/markdowneditor.h"
#include "editors/markdownviewer.h"
#include "editors/markdownvieweradapter.h"
#include "editors/markdownviewerpool.h"
#include "editors/markdownwebjobhost.h"
#include "editors/plantumlhelper.h"
#include "editors/previewhelper.h"
#include "editors/statusbar.h"
#include "encodingbutton.h"
#include "legacyimagemigrationbar.h"
#include "markdowncomments.h"
#include "messageboxhelper.h"
#include "outlinepopup.h"
#include "outlineprovider.h"
#include "presentationtoolbareffect.h"
#include "propertydefs.h"
#include "tableinsertpopup.h"
#include "textviewwindowhelper.h"
#include "viewwindowtoolbarhelper2.h"
#include "webpage.h"
#include "webviewer.h"

using namespace vnotex;

struct MarkdownViewWindow2::ProtectedView {
  WebEngineProfileService::ProtectedPage page;
  bool documentPublished = false;
  QList<int> splitterSizesOnReady;
};

// ============ Constructor ============

MarkdownViewWindow2::MarkdownViewWindow2(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                         QWidget *p_parent, ViewWindowMode p_initialMode)
    : ViewWindow2(p_services, p_buffer, p_parent), m_images(p_services) {
  NoteOpenTrace perf("markdown.construct");
  // Start at Invalid so the first setMode() triggers full initialization.
  m_mode = ViewWindowMode::Invalid;
  m_inactiveReaderTimer = new QTimer(this);
  m_inactiveReaderTimer->setObjectName(QStringLiteral("inactiveReaderTimer"));
  m_inactiveReaderTimer->setSingleShot(true);
  connect(m_inactiveReaderTimer, &QTimer::timeout, this,
          &MarkdownViewWindow2::unloadInactiveReader);
  m_editorController = new MarkdownEditorController(p_services, this);
  m_comments = new MarkdownComments(*this);
  m_windowController = new MarkdownViewWindowController(p_services, this);
  m_noteLinkController = new NoteLinkController(p_services, this);
  connect(m_noteLinkController, &NoteLinkController::statusMessage, this,
          [this](const QString &message) { showMessage(message); });
  connect(this, &ViewWindow2::focused, this, [this]() {
    QTimer::singleShot(0, this, &MarkdownViewWindow2::checkNoteLinksOnForeground);
  });
  m_imageHostController = p_services.get<ImageHostController>();
  m_webJobs = new MarkdownWebJobController(p_services, getBuffer(), this);
  m_nativeRender = new MarkdownRenderController(p_services, getBuffer(), this);
  connect(m_nativeRender, &MarkdownRenderController::rendered, this,
          [this](const QString &p_token, const MarkdownHtmlResult &p_result) {
            if (!m_viewer || m_readerResourcesSuspended || m_readerLifecycleClosing ||
                m_nativeLocking || p_token != m_nativeRenderToken ||
                !m_nativeRender->isCurrent(p_token) || !nativeRenderSourceIsCurrent()) {
              return;
            }
            if (!p_result.error.isEmpty()) {
              showMessage(tr("Unable to render Markdown"));
              if (m_printPending) {
                resetPrinter();
              }
              return;
            }
            adapter()->setCommentRuns(p_token, p_result.commentRuns);
            adapter()->setRenderedHtml(p_token, p_result.html, m_nativeRenderLineNumber,
                                       p_result.document->source());
          });
  if (auto *buffers = p_services.get<BufferService>()) {
    m_nativeLocking = getBuffer().isEncrypted() && buffers->isProtectedLocking();
    connect(buffers->asQObject(), SIGNAL(protectedLockingChanged(bool)), this,
            SLOT(onNativeProtectedLockingChanged(bool)), Qt::DirectConnection);
  }
  m_webJobHost = new MarkdownWebJobHost(p_services, getBuffer(), this);
  connect(m_webJobs, &MarkdownWebJobController::protectedSessionRequested, m_webJobHost,
          &MarkdownWebJobHost::ensureProtectedSession);
  connect(m_webJobHost, &MarkdownWebJobHost::protectedSessionReady, m_webJobs,
          &MarkdownWebJobController::setProtectedSession);
  connect(m_webJobs, &MarkdownWebJobController::protectedSessionReleaseRequested, m_webJobHost,
          &MarkdownWebJobHost::releaseProtectedSession);
  connect(m_webJobs, &MarkdownWebJobController::ready, this, [this]() {
    // Readiness identifies a newly usable endpoint/generation. Its math scope has
    // no earlier declarations, so cached rasters must not skip ordered source replay.
    if (m_previewHelper) {
      m_previewHelper->invalidatePreviews();
    }
    refreshEditorWebJobs();
  });
  connect(m_webJobs, &MarkdownWebJobController::operationCancelled, this,
          [this](const QString &p_operation, quint64, quint64 p_timeStamp) {
            if (p_operation == QStringLiteral("markdown.htmlToMarkdown") &&
                m_htmlToMarkdownPending && m_htmlToMarkdownTimeStamp == p_timeStamp) {
              clearHtmlToMarkdownPending();
            }
          });
  connect(m_webJobs, &MarkdownWebJobController::operationFailed, this,
          [this](const QString &p_operation, quint64, quint64 p_timeStamp, const QString &) {
            if (p_operation == QStringLiteral("markdown.htmlToMarkdown")) {
              if (!m_htmlToMarkdownPending || m_htmlToMarkdownTimeStamp != p_timeStamp) {
                return;
              }
              clearHtmlToMarkdownPending();
              showMessage(tr("Unable to convert HTML to Markdown"));
            }
          });

  perf.checkpoint("controllers_done");
  setupOutlineProvider();
  perf.checkpoint("outline_setup_done");
  setupUI();
  perf.checkpoint("ui_setup_done");
  setupPreviewHelper();
  perf.checkpoint("preview_helper_done");

  // Trigger initial mode setup directly to the requested mode.
  // Going straight to Edit (Invalid -> Edit) avoids a visible Read -> Edit
  // transition (flash of blank viewer in QSplitter).
  setModeInternal(p_initialMode, true);
  perf.checkpoint("initial_mode_done");

  setupShortcuts();
  perf.checkpoint("shortcuts_done");

  m_images.bind(getBuffer());
  perf.checkpoint("initial_images_done");
  QTimer::singleShot(0, this, [this]() { updateInactiveReaderTimer(); });
}

namespace {
bool splitterHasUsableWidth(const QSplitter *p_splitter) {
  if (!p_splitter || p_splitter->count() < 2) {
    return false;
  }
  for (int i = 0; i < p_splitter->count(); ++i) {
    if (p_splitter->widget(i)->isHidden()) {
      return false;
    }
  }
  int totalWidth = 0;
  for (int sz : p_splitter->sizes()) {
    totalWidth += sz;
  }
  return totalWidth > 0;
}
} // namespace

void MarkdownViewWindow2::tryDistributePendingSplitter() {
  if (!m_pendingDistributeSplitter || m_mode != ViewWindowMode::Edit ||
      m_editViewMode != MarkdownEditorConfig::EditViewMode::EditPreview ||
      !splitterHasUsableWidth(m_splitter)) {
    return;
  }
  WidgetUtils::distributeWidgetsOfSplitter(m_splitter);
  m_pendingDistributeSplitter = false;
}

void MarkdownViewWindow2::showEvent(QShowEvent *p_event) {
  ViewWindow2::showEvent(p_event);
  tryDistributePendingSplitter();
  applyPendingPersistentLine();
  QTimer::singleShot(0, this, &MarkdownViewWindow2::checkNoteLinksOnForeground);
  if (!getServices()
           .get<ConfigMgr2>()
           ->getSessionConfig()
           .getHasConfirmedMarkdownEditorConcealment()) {
    QTimer::singleShot(0, this, &MarkdownViewWindow2::confirmMarkdownEditorConcealment);
  }
}

void MarkdownViewWindow2::checkNoteLinksOnForeground() {
  auto *buffers = getServices().get<BufferService>();
  if (!buffers || !m_sourceAvailable || m_rebindingBuffer || m_readerLifecycleClosing ||
      m_switchingMode || m_nativeLocking || !isEnabled() || !isVisible() ||
      !window()->isVisible() || window()->isMinimized() || !window()->isActiveWindow() ||
      !buffers->isActiveWriter(getBuffer().id(), reinterpret_cast<quintptr>(this))) {
    return;
  }
  if (QApplication::activeModalWidget()) {
    return;
  }
  if (auto *stack = qobject_cast<QStackedWidget *>(parentWidget());
      stack && stack->currentWidget() != this) {
    return;
  }
  const QPointer<MarkdownViewWindow2> guard(this);
  const auto generation = getBufferGeneration();
  const QPointer<MarkdownEditor> editor(m_editor);
  const auto contentGeneration = m_outlineContentGeneration;
  const auto plan = m_noteLinkController->beginOpenCheck(
      getBuffer(), [this]() { return getLatestContent(); }, generation);
  if (!guard || plan.isEmpty() || !plan.error.isEmpty()) {
    return;
  }

  const QPointer<QDialog> dialog(new QDialog(window()));
  dialog->setObjectName(QStringLiteral("noteLinkRepairDialog"));
  dialog->setWindowTitle(tr("Update moved note links?"));
  dialog->setWindowModality(Qt::ApplicationModal);
  auto *layout = new QVBoxLayout(dialog);
  auto *explanation = new QLabel(
      tr("These registered notes have moved. Update only the Markdown destinations below? "
         "A shared reference definition also changes every listed image use. "
         "Changes form one undo step and are saved by your normal save policy."),
      dialog);
  explanation->setWordWrap(true);
  if (getBuffer().isReadOnly()) {
    explanation->setText(explanation->text() +
                         tr(" This note is read-only; links cannot be updated."));
  }
  layout->addWidget(explanation);
  auto *table = new QTableWidget(plan.replacements.size(), 4, dialog);
  table->setObjectName(QStringLiteral("noteLinkRepairReplacements"));
  table->setHorizontalHeaderLabels(
      {tr("Current destination"), tr("New destination"), tr("Uses"), tr("Image uses")});
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
  table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
  table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  for (int index = 0; index < plan.replacements.size(); ++index) {
    const auto &replacement = plan.replacements[index];
    table->setItem(index, 0, new QTableWidgetItem(replacement.oldUrl));
    table->setItem(index, 1, new QTableWidgetItem(replacement.newUrl));
    table->setItem(index, 2, new QTableWidgetItem(QString::number(replacement.occurrenceCount)));
    table->setItem(index, 3, new QTableWidgetItem(QString::number(replacement.imageCount)));
  }
  layout->addWidget(table);
  auto *buttons = new QDialogButtonBox(dialog);
  auto *keep = buttons->addButton(tr("Keep unchanged"), QDialogButtonBox::RejectRole);
  auto *update = buttons->addButton(tr("Update links"), QDialogButtonBox::AcceptRole);
  keep->setObjectName(QStringLiteral("keepNoteLinksUnchanged"));
  update->setObjectName(QStringLiteral("updateNoteLinks"));
  update->setAutoDefault(false);
  update->setEnabled(!getBuffer().isReadOnly());
  keep->setDefault(true);
  keep->setFocus();
  connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
  layout->addWidget(buttons);
  dialog->resize(760, 350);
  const bool accepted = dialog->exec() == QDialog::Accepted;
  if (dialog) {
    dialog->deleteLater();
  }
  if (!guard || !accepted || generation != getBufferGeneration() || m_rebindingBuffer ||
      m_readerLifecycleClosing || !isVisible() || !isEnabled() || m_editor != editor.data() ||
      m_outlineContentGeneration != contentGeneration ||
      !buffers->isActiveWriter(getBuffer().id(), reinterpret_cast<quintptr>(this))) {
    return;
  }
  QString currentText;
  if (!tryGetLatestContent(&currentText) ||
      !m_noteLinkController->validateRepair(getBuffer(), currentText, generation, plan)) {
    return;
  }
  if (m_mode != ViewWindowMode::Edit) {
    setMode(ViewWindowMode::Edit);
  }
  if (guard && generation == getBufferGeneration()) {
    applyNoteLinkRepair(plan);
  }
}

bool MarkdownViewWindow2::applyNoteLinkRepair(const NoteLinkRepairPlan &p_plan) {
  auto *buffers = getServices().get<BufferService>();
  if (!buffers || !m_editor || !outlineSourceWriterCurrent() ||
      !buffers->isActiveWriter(getBuffer().id(), reinterpret_cast<quintptr>(this))) {
    return false;
  }
  const auto text = m_editor->getText();
  const auto generation = getBufferGeneration();
  const auto edits = p_plan.rewriter();
  if (!edits.isValid() || edits.source() != text || m_editor->document()->toPlainText() != text) {
    showMessage(tr("The Markdown destination changed; no repair was applied"));
    return false;
  }
  if (edits.isEmpty() ||
      !m_noteLinkController->acceptRepair(getBuffer(), text, generation, p_plan)) {
    return false;
  }
  // No modal work or snapshot recapture between remembering the transition and this edit.
  m_lastKnownRevision = getBuffer().getRevision();
  return edits.apply(m_editor->document());
}

void MarkdownViewWindow2::registerNoteLinkHistory() {
  auto *links = getServices().get<NoteLinkService>();
  if (!links || !m_editor || getBuffer().isEncrypted()) {
    return;
  }
  links->registerDraftHistory(getBuffer().id(), this, reinterpret_cast<quintptr>(this), [this]() {
    const auto *document = m_editor->document();
    return NoteLinkHistory{document->availableUndoSteps(), document->availableRedoSteps(),
                           m_noteLinkEditSerial};
  });
}

void MarkdownViewWindow2::scheduleNoteLinkHistory() {
  if (m_noteLinkHistoryQueued || !m_sourceAvailable || m_rebindingBuffer || !m_editor ||
      getBuffer().isEncrypted() || !getServices().get<NoteLinkService>()) {
    return;
  }
  m_noteLinkHistoryQueued = true;
  const auto generation = getBufferGeneration();
  QTimer::singleShot(0, this, [this, generation]() {
    m_noteLinkHistoryQueued = false;
    auto *buffers = getServices().get<BufferService>();
    auto *links = getServices().get<NoteLinkService>();
    if (!links || !buffers || !m_editor || generation != getBufferGeneration() ||
        !m_sourceAvailable || m_rebindingBuffer || m_readerLifecycleClosing ||
        !buffers->isActiveWriter(getBuffer().id(), reinterpret_cast<quintptr>(this))) {
      return;
    }
    const auto *document = m_editor->document();
    links->observeDraftHistory(
        getBuffer(), m_editor->getText(),
        {document->availableUndoSteps(), document->availableRedoSteps(), m_noteLinkEditSerial});
  });
}

void MarkdownViewWindow2::confirmMarkdownEditorConcealment() {
  if (m_readerLifecycleClosing || !isVisible() || !window()->isVisible() ||
      window()->isMinimized()) {
    return;
  }
  // Tab insertion briefly shows background pages before the host hides them.
  if (auto *stack = qobject_cast<QStackedWidget *>(parentWidget());
      stack && stack->currentWidget() != this) {
    return;
  }
  if (!m_editorController->beginConcealmentConfirmation()) {
    return;
  }

  auto *dialog = new QDialog(window());
  auto *dialogLayout = new QVBoxLayout(dialog);
  dialog->setObjectName(QStringLiteral("markdownConcealmentDialog"));
  dialog->setWindowTitle(tr("Choose Markdown Editing Experience"));
  dialog->setWindowModality(Qt::ApplicationModal);
  auto *widget = new QWidget(dialog);
  widget->setProperty(PropertyDefs::c_dialogCentralWidget, true);
  dialogLayout->addWidget(widget);
  auto *layout = new QVBoxLayout(widget);
  auto *choices = new QHBoxLayout();
  layout->addLayout(choices);

  const auto addChoice = [widget, choices](const QString &p_text, const QString &p_description,
                                           const QString &p_name) {
    auto *column = new QVBoxLayout();
    auto *radio = new QRadioButton(p_text, widget);
    radio->setObjectName(p_name);
    column->addWidget(radio);
    auto *description = new QLabel(p_description, widget);
    description->setWordWrap(true);
    description->setMinimumWidth(240);
    description->setMaximumWidth(320);
    column->addWidget(description);
    column->addStretch();
    choices->addLayout(column, 1);
    return radio;
  };
  auto *conceal = addChoice(tr("Conceal Markdown markers"),
                            tr("I prefer a beautiful look closer to what it is rendered"),
                            QStringLiteral("concealMarkdownMarkersRadio"));
  auto *separator = new QFrame(widget);
  separator->setFrameShape(QFrame::VLine);
  separator->setFrameShadow(QFrame::Sunken);
  choices->addWidget(separator);
  auto *moderate =
      addChoice(tr("Both the left and the right look correct"),
                tr("Conceal markers to make me attentive and reveal current ones to help me write"),
                QStringLiteral("moderateMarkdownMarkersRadio"));
  auto *rightSeparator = new QFrame(widget);
  rightSeparator->setFrameShape(QFrame::VLine);
  rightSeparator->setFrameShadow(QFrame::Sunken);
  choices->addWidget(rightSeparator);
  auto *show = addChoice(
      tr("Show Markdown markers"),
      tr("I prefer a strong control of what I have written and enjoy the muscles of Markdown"),
      QStringLiteral("showMarkdownMarkersRadio"));
  const auto mode = getServices()
                        .get<ConfigMgr2>()
                        ->getEditorConfig()
                        .getMarkdownEditorConfig()
                        .getConcealmentMode();
  conceal->setChecked(mode == MarkdownEditorConfig::ConcealmentMode::Aggressive);
  moderate->setChecked(mode == MarkdownEditorConfig::ConcealmentMode::Moderate);
  show->setChecked(mode == MarkdownEditorConfig::ConcealmentMode::None ||
                   mode == MarkdownEditorConfig::ConcealmentMode::Passive);

  auto *hint = new QLabel(
      tr("You could always change Markdown editing experience using the toolbar menu at the "
         "top right corner."),
      widget);
  hint->setWordWrap(true);
  layout->addWidget(hint);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, dialog);
  dialogLayout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
  connect(dialog, &QDialog::accepted, m_editorController,
          [controller = m_editorController, conceal, moderate, show]() {
            if (conceal->isChecked()) {
              controller->setConcealmentMode(MarkdownEditorConfig::ConcealmentMode::Aggressive);
            } else if (moderate->isChecked()) {
              controller->setConcealmentMode(MarkdownEditorConfig::ConcealmentMode::Moderate);
            } else if (show->isChecked()) {
              controller->setConcealmentMode(MarkdownEditorConfig::ConcealmentMode::Passive);
            }
          });
  connect(dialog, &QDialog::finished, dialog, &QObject::deleteLater);
  dialog->show();
}

// ============ Destructor ============

MarkdownViewWindow2::~MarkdownViewWindow2() {
  m_readerLifecycleClosing = true;
  m_comments->unbind();
  if (auto *links = getServices().get<NoteLinkService>()) {
    links->unregisterDraftHistory(getBuffer().id(), this);
  }
  stopInactiveReaderTimer();
  invalidateNativeRender(true);
  m_nativeRender->revoke();
  closeImageOverlay();
  setPresentationMode(false);
  if (m_viewer && m_debugViewer) {
    m_viewer->page()->setDevToolsPage(nullptr);
  }
  delete m_debugViewer;
  m_debugViewer = nullptr;
  clearHtmlToMarkdownPending();
  m_webJobs->revoke();
  m_webJobHost->releaseProtectedSession();
  releaseProtectedView();
  if (m_imageHostController) {
    disconnect(m_imageHostController, nullptr, this, nullptr);
  }

  // The StatusBar is a QObject child of the window and the binder is parented to
  // this; both are cleaned up automatically. The encoding button is owned by the
  // bar's Widget-column mount (raw overload).
}

void MarkdownViewWindow2::setVisible(bool p_visible) {
  if (p_visible && isHidden() && m_viewer && m_viewerReady && !m_viewer->isHidden() &&
      !m_readerResourcesSuspended && !m_readerLifecycleClosing && !m_rebindingBuffer &&
      !m_nativeLocking && m_sourceAvailable && (!parentWidget() || parentWidget()->isVisible())) {
    const QPointer<QWebEnginePage> page(m_viewer->page());
    if (!page->isVisible()) {
      // Qt shows rendering children before delivering QWebEngineView's Show event.
      // Restore the warm page first, so that first render does not draw a hidden
      // WebEngine item. Hiding still follows Qt's normal page-visibility policy.
      const QPointer<MarkdownViewWindow2> guard(this);
      page->setVisible(true);
      if (!guard) {
        return;
      }
    }
  }
  ViewWindow2::setVisible(p_visible);
}

void MarkdownViewWindow2::releaseProtectedView() {
  closeImageOverlay();
  setPresentationMode(false);
  ++m_navigationGeneration;
  if (m_viewer) {
    m_viewer->invalidateNavigationTargets();
  }
  if (!getBuffer().isEncrypted()) {
    return;
  }
  m_readerLifecycleClosing = true;
  m_pendingSourcePosition = {};
  invalidateOutlineSourceHistory();
  m_outlinePublishedRevision = -1;
  emit outlineSourceChanged();
  m_readerResourcesSuspended = true;
  stopInactiveReaderTimer();
  m_inactiveReaderFileOpenSettings.reset();
  m_restoreReaderStatePending = false;
  clearHtmlToMarkdownPending();
  m_webJobs->revoke();
  invalidateNativeRender(true);
  m_nativeRender->revoke();
  m_webJobHost->releaseProtectedSession();
  if (m_syncPreviewTimer) {
    m_syncPreviewTimer->stop();
  }
  m_viewerReady = false;
  m_pendingAnchor.clear();
  setEnabled(false);
  // Retire cached graph source/results and native resources before the page.
  // The off-the-record profile must outlive every page that used it.
  if (m_editor) {
    m_editor->revokeProtectedResources();
    disconnect(m_editor, nullptr, this, nullptr);
  }
  delete m_previewHelper;
  m_previewHelper = nullptr;
  m_htmlToMarkdownStatusColumn = -1;
  setStatusBarDef(StatusBarDef());
  delete m_statusBinder;
  m_statusBinder = nullptr;
  delete m_editor;
  m_editor = nullptr;
  m_outlineProvider->setOutline(QSharedPointer<Outline>());
  retireReader();
}

void MarkdownViewWindow2::retireReader() {
  setDebugVisible(false);
  delete m_debugViewer;
  m_debugViewer = nullptr;
  m_webJobs->setPreferredSession(nullptr);
  if (m_protectedView) {
    getServices().get<WebEngineProfileService>()->revokeProtectedProfile(
        m_protectedView->page.profile);
  }
  m_viewerReady = false;
  m_viewerPageInitialized = false;
  auto *oldViewer = m_viewer;
  m_viewer = nullptr;
  // The immutable authorization profile must outlive its page and channel.
  delete oldViewer;
  if (m_protectedView) {
    delete m_protectedView->page.profile;
    m_protectedView.reset();
  }
  m_printer.reset();
}

void MarkdownViewWindow2::releaseBufferResources() {
  m_activeHistoryReplayId = 0;
  m_recordNextTopLineAsJump = false;
  m_rebindingBuffer = true;
  clearHtmlToMarkdownPending();
  m_comments->unbind();
  m_pendingPersistentLine = -1;
  m_pendingSourcePosition = {};
  if (auto *links = getServices().get<NoteLinkService>()) {
    links->unregisterDraftHistory(getBuffer().id(), this);
  }
  m_noteLinkEditSerial = 0;
  m_noteLinkHistoryQueued = false;
  invalidateOutlineSourceHistory();
  m_outlinePublishedRevision = -1;
  emit outlineSourceChanged();
  invalidateNativeRender(true);
  m_readerResourcesSuspended = true;
  m_switchingMode = false;
  m_propagateEditorToBuffer = false;
  closeImageOverlay();
  setPresentationMode(false);
  setDebugVisible(false);
  updateEditSectionNumberOptions(false);
  stopInactiveReaderTimer();
  m_inactiveReaderFileOpenSettings.reset();
  m_restoreReaderStatePending = false;
  m_pendingAnchor.clear();
  ++m_navigationGeneration;
  if (m_viewer) {
    m_inactiveReaderState.m_zoomFactor = m_viewer->zoomFactor();
    m_inactiveReaderState.m_splitterSizes = m_splitter->sizes();
    m_viewer->invalidateNavigationTargets();
    m_viewer->jobSession()->invalidate();
    disconnect(m_viewer, nullptr, this, nullptr);
    disconnect(m_viewer->page(), nullptr, this, nullptr);
    disconnect(adapter(), nullptr, this, nullptr);
    m_viewer->stop();
    adapter()->reset();
    m_viewer->hide();
  }
  m_inactiveReaderState.m_topLineNumber = -1;
  m_inactiveReaderState.m_persistentReadRevision = -1;
  m_viewerReady = false;
  m_viewerPageInitialized = false;
  if (m_printer) {
    m_printer->abort();
  }
  invalidateWebJobs(true);
  if (m_editor) {
    m_editor->setInplacePreviewEnabled(false);
    m_editor->revokeProtectedResources();
    // Ordinary insertion/upload continuations also belong to the outgoing document.
    // Keep the protected marker until bind so setBuffer2 restores an ordinary reader.
    if (!getBuffer().isEncrypted()) {
      m_editor->setBuffer2(nullptr);
      m_editor->getPreviewMgr()->setResourceReader({}, true);
    }
    m_editor->setImageHostController(nullptr);
    m_editor->setReadOnly(true);
    m_editor->hide();
  }
  for (auto *dialog : findChildren<QDialog *>()) {
    dialog->reject();
  }
  for (auto *menu : findChildren<QMenu *>()) {
    menu->close();
  }
  finalizeBufferImages();
  finalizeBufferNoteLinks();
  if (getBuffer().isEncrypted()) {
    retireReader();
  }
  delete m_legacyImageBar;
  m_legacyImageBar = nullptr;
  m_legacyImageCheckDone = false;
  m_pendingLegacyMigration.clear();
  m_outlineProvider->setOutline(QSharedPointer<Outline>());
  m_outlineProvider->setCurrentHeadingIndex(-1);
  m_outlineProvider->setReorderSupported(false);
  m_textEditorBufferRevision = -1;
  m_viewerBufferRevision = -1;
  m_previousMode = ViewWindowMode::Invalid;
  m_sourceAvailable = false;
}

void MarkdownViewWindow2::bindBufferResources() {
  // Even an ordinary outgoing page cannot be retargeted to a protected identity.
  if (getBuffer().isEncrypted() && m_viewer) {
    retireReader();
  }
  m_previewHelper->setProtectedView(getBuffer().isEncrypted());
  if (m_editor) {
    m_editor->setBuffer2(&getBuffer());
    if (!getBuffer().isEncrypted()) {
      m_editor->getPreviewMgr()->setResourceReader({}, false);
    }
    m_editor->setImageHostController(getBuffer().isEncrypted() ? nullptr : m_imageHostController);
  }
  m_resetTextEditorForNewBuffer = true;
  const auto *buffers = getServices().get<BufferService>();
  m_nativeLocking = getBuffer().isEncrypted() && buffers && buffers->isProtectedLocking();
  updateNativeDocumentRetention();
  m_readerResourcesSuspended = false;
  if (m_viewer) {
    connectViewerSignals();
  }
  // Native and web jobs remain suspended until source, reader identity and mode are installed.
}

// ============ setupUI ============

void MarkdownViewWindow2::setupUI() {
  installEventFilter(this);
  // Keep the inspector outside the editor/preview splitter.
  m_mainSplitter = new QSplitter(Qt::Vertical, this);
  m_mainSplitter->setContentsMargins(0, 0, 0, 0);
  m_mainSplitter->setChildrenCollapsible(false);

  // Inner splitter holds editor (index 0) and viewer (index 1).
  m_splitter = new QSplitter(m_mainSplitter);
  m_splitter->setContentsMargins(0, 0, 0, 0);
  m_mainSplitter->addWidget(m_splitter);
  m_mainSplitter->setFocusProxy(m_splitter);
  setCentralWidget(m_mainSplitter);
  // Get the focus event from splitter.
  m_splitter->installEventFilter(this);

  // Column-based status bar. Built eagerly with the editor columns empty (no
  // editor yet in Read mode) plus a trailing encoding column; the binder is
  // attached to the editor later in setupTextEditor().
  {
    m_statusBinder = new EditorStatusBarBinder(this);
    auto def = m_statusBinder->buildDef(); // no editor yet

    {
      StatusBarColumn converting;
      converting.type = StatusBarColumnType::Label;
      converting.visible = false;
      converting.text = tr("Converting HTML to Markdown...");
      m_htmlToMarkdownStatusColumn = def.size();
      def << converting;
    }

    int encodingIndex = -1;
    if (isEncodingSupported() && getBuffer().isFileBacked()) {
      StatusBarColumn encoding;
      encoding.type = StatusBarColumnType::Widget;
      encodingIndex = def.size();
      def << encoding;
    }

    setStatusBarDef(def);
    if (encodingIndex >= 0 && statusBar()) {
      statusBar()->setColumnWidget(encodingIndex, ensureEncodingButton());
    }
    // Read-mode auto-hide: only show the floating bar for transient messages.
    if (statusBar()) {
      connect(statusBar(), &StatusBar::messageVisibilityChanged, this, [this](bool p_visible) {
        if (m_mode == ViewWindowMode::Read && statusBar()) {
          statusBar()->setVisible(p_visible);
        }
      });
    }
  }

  setupToolBar();
}

void MarkdownViewWindow2::setDebugVisible(bool p_visible) {
  p_visible = p_visible && isReadMode() && m_viewer && !getBuffer().isEncrypted();
  if (m_debugAction) {
    const QSignalBlocker blocker(m_debugAction);
    m_debugAction->setChecked(p_visible);
  }

  if (!p_visible) {
    auto *focused = QApplication::focusWidget();
    const bool restoreFocus = m_debugViewer && focused &&
                              (focused == m_debugViewer || m_debugViewer->isAncestorOf(focused));
    if (m_viewer) {
      m_viewer->page()->setDevToolsPage(nullptr);
    }
    if (m_debugViewer) {
      m_debugViewer->hide();
    }
    if (restoreFocus && m_viewer && m_viewer->isVisible()) {
      m_viewer->setFocus();
    }
    return;
  }

  const bool firstOpen = (m_debugViewer == nullptr);
  if (firstOpen) {
    m_debugViewer =
        new WebViewer(getServices().get<ConfigMgr2>(),
                      getServices().get<ThemeService>()->getBaseBackground(), m_mainSplitter);
    m_mainSplitter->addWidget(m_debugViewer);
    connect(m_debugViewer->page(), &QWebEnginePage::windowCloseRequested, this,
            [this]() { setDebugVisible(false); });
  }
  m_debugViewer->show();
  m_viewer->page()->setDevToolsPage(m_debugViewer->page());
  if (firstOpen) {
    WidgetUtils::distributeWidgetsOfSplitter(m_mainSplitter);
  }
}

// ============ setupToolBar ============

void MarkdownViewWindow2::setupToolBar() {
  auto *toolBar = createToolBar(this);
  addToolBar(toolBar);

  addAction(toolBar, ViewWindowToolBarHelper2::EditRead);
  addLeftCommonToolBarActions(toolBar);
  const auto [undo, redo] = TextViewWindowHelper::addUndoRedoActions(toolBar, getServices(), this);
  m_undoAction = undo;
  m_redoAction = redo;

  // Separator between history and formatting actions (visible only in edit mode).
  auto *typeSeparator = toolBar->addSeparator();
  typeSeparator->setVisible(false);
  connect(this, &ViewWindow2::modeChanged, this,
          [typeSeparator, this]() { typeSeparator->setVisible(m_mode == ViewWindowMode::Edit); });

  addAction(toolBar, ViewWindowToolBarHelper2::TypeHeading);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeBold);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeItalic);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeStrikethrough);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeMark);
  auto *markSeparator = toolBar->addSeparator();
  markSeparator->setVisible(false);
  connect(this, &ViewWindow2::modeChanged, this,
          [markSeparator, this]() { markSeparator->setVisible(m_mode == ViewWindowMode::Edit); });
  addAction(toolBar, ViewWindowToolBarHelper2::TypeUnorderedList);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeOrderedList);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeTodoList);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeCheckedTodoList);
  auto *listSeparator = toolBar->addSeparator();
  listSeparator->setVisible(false);
  connect(this, &ViewWindow2::modeChanged, this,
          [listSeparator, this]() { listSeparator->setVisible(m_mode == ViewWindowMode::Edit); });
  addAction(toolBar, ViewWindowToolBarHelper2::TypeCode);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeCodeBlock);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeMath);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeMathBlock);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeQuote);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeLink);
  addAction(toolBar, ViewWindowToolBarHelper2::TypeImage);
  auto *tableAction = addAction(toolBar, ViewWindowToolBarHelper2::TypeTable);
  auto *tableButton = qobject_cast<QToolButton *>(toolBar->widgetForAction(tableAction));
  if (tableButton) {
    tableButton->setPopupMode(QToolButton::InstantPopup);
    tableButton->setProperty(PropertyDefs::c_toolButtonWithoutMenuIndicator, true);
    auto *tablePopup = new TableInsertPopup(tableButton, toolBar);
    tableAction->setMenu(tablePopup);
    connect(tablePopup, &TableInsertPopup::tableSelected, this,
            [this](int p_bodyRows, int p_columns) {
              if (m_editor) {
                m_editor->typeTable(p_bodyRows, p_columns);
              }
            });
    connect(tablePopup, &TableInsertPopup::dialogRequested, this,
            [this]() { handleTypeAction(TypeTable); });
  }

  m_comments->addTool(toolBar);
  addRightCommonToolBarActions(toolBar);
}

void MarkdownViewWindow2::addAdditionalRightToolBarActions(QToolBar *p_toolBar) {
  addAction(p_toolBar, ViewWindowToolBarHelper2::MindMap);
  // Keep Outline directly on the toolbar.
  {
    auto *outlineAct = addAction(p_toolBar, ViewWindowToolBarHelper2::Outline);
    auto *toolBtn = dynamic_cast<QToolButton *>(p_toolBar->widgetForAction(outlineAct));
    if (toolBtn) {
      auto *outlinePopup = dynamic_cast<OutlinePopup *>(toolBtn->menu());
      if (outlinePopup) {
        outlinePopup->setOutlineProvider(m_outlineProvider);
      }
    }
  }
}

void MarkdownViewWindow2::addAdditionalViewToolBarActions(QToolBar *p_toolBar) {
  const auto iconName = QStringLiteral("presentation_editor.svg");
  m_presentationAction = p_toolBar->addAction(
      ViewWindowToolBarHelper2::generateIcon(getServices(), iconName), tr("Presentation Mode"));
  m_presentationAction->setProperty("iconName", iconName);
  ViewWindowToolBarHelper2::addActionShortcut(
      m_presentationAction,
      getServices().get<ConfigMgr2>()->getEditorConfig().getShortcut(
          EditorConfig::Shortcut::PresentationMode),
      this);
  m_presentationAction->setCheckable(true);
  m_presentationEffect = new PresentationToolBarEffect(p_toolBar, this);

  connect(m_presentationAction, &QAction::triggered, this, [this]() {
    // QAction toggles before triggered(), but only the confirmed deck may be checked.
    {
      const QSignalBlocker blocker(m_presentationAction);
      m_presentationAction->setChecked(m_presentationActive && isViewFullScreen());
    }
    setPresentationMode(!m_presentationRequested);
  });
  connect(this, &ViewWindow2::viewFullScreenExitRequested, this,
          [this]() { setPresentationMode(false); });
  connect(this, &ViewWindow2::viewFullScreenChanged, this, [this](bool p_on) {
    if (!p_on && (m_presentationRequested || m_presentationActive)) {
      setPresentationMode(false);
    }
    if (p_on) {
      m_presentationBackground = QColor(
          getServices().get<ThemeService>()->paletteColor(QStringLiteral("base#content#bg")));
      const QPointer<MarkdownViewWindow2> self(this);
      const QPointer<MarkdownViewer> viewer(m_viewer);
      const auto generation = m_presentationGeneration;
      QTimer::singleShot(0, this, [self, viewer, generation]() {
        const auto current = [self, viewer, generation]() {
          return self && viewer && self->m_viewer == viewer.data() &&
                 self->m_presentationGeneration == generation && self->m_presentationRequested &&
                 self->m_presentationActive && self->m_viewerReady && self->isViewFullScreen();
        };
        if (!current()) {
          return;
        }
        if (self->layout()) {
          self->layout()->activate();
        }
        if (current()) {
          viewer->page()->runJavaScript(
              QStringLiteral("if (window.vxPresentation) { window.vxPresentation.layout(); }"));
        }
      });
    }
    updatePresentationUi();
  });
}

void MarkdownViewWindow2::setPresentationMode(bool p_on) {
  if (!p_on) {
    if (!m_presentationRequested && !m_presentationRequestSent && !m_presentationActive &&
        !isViewFullScreen()) {
      return;
    }
    const bool cancelWeb = m_presentationRequestSent;
    m_presentationRequested = false;
    m_presentationRequestSent = false;
    m_presentationActive = false;
    ++m_presentationGeneration;
    if (!m_imageReply) {
      qApp->removeEventFilter(this);
    }
    if (cancelWeb && adapter() && adapter()->isReady()) {
      adapter()->setPresentationMode(false, false);
    }
    setViewFullScreen(false);
    updatePresentationUi();
    return;
  }

  if (m_presentationRequested || m_switchingMode || !isEnabled() || !isVisible()) {
    return;
  }
  m_pendingPersistentLine = -1;
  m_presentationRequested = true;
  ++m_presentationGeneration;
  // The fullscreen host owns Escape once promoted; cover the pending page/deck too.
  qApp->installEventFilter(this);
  const QPointer<MarkdownViewWindow2> guard(this);
  m_preparingPresentation = true;
  // The normal Edit -> Read path syncs unsaved source through BufferService::syncNow().
  setMode(ViewWindowMode::Read);
  if (!guard) {
    return;
  }
  m_preparingPresentation = false;
  if (!isVisible() || !isEnabled()) {
    setPresentationMode(false);
    return;
  }
  if (!m_presentationRequested) {
    return;
  }
  if (!isReadMode() || !m_viewer) {
    setPresentationMode(false);
    showMessage(tr("Unable to start presentation"));
    return;
  }
  setDebugVisible(false);
  requestPresentationWhenReady();
}

void MarkdownViewWindow2::requestPresentationWhenReady() {
  if (!m_presentationRequested || m_presentationRequestSent || m_preparingPresentation ||
      m_switchingMode || !isReadMode() || !m_viewerReady || !adapter() ||
      !adapter()->isDocumentReady() ||
      !m_nativeRender->isCurrent(adapter()->documentGeneration()) ||
      !nativeRenderSourceIsCurrent()) {
    return;
  }
  m_presentationRequestSent = true;
  const auto *theme = getServices().get<ThemeService>();
  QColor background(theme->optionalPaletteColor(
      QStringLiteral("base#content#bg"))); // palette-token-optional: custom themes may omit this
  if (!background.isValid()) {
    background = theme->getBaseBackground();
  }
  adapter()->setPresentationMode(true, qGray(background.rgb()) < 128);
}

void MarkdownViewWindow2::handlePresentationStateChanged(bool p_active, const QString &p_error) {
  if (!p_error.isEmpty()) {
    qWarning() << "Markdown presentation failed:" << p_error;
  }
  if (!p_active || !p_error.isEmpty()) {
    // Rendering the initial page may report inactive before our request was dispatched.
    if (!m_presentationRequestSent && !m_presentationActive) {
      return;
    }
    const bool showError = m_presentationRequested && !p_error.isEmpty();
    setPresentationMode(false);
    if (showError) {
      showMessage(tr("Unable to start presentation"));
    }
    return;
  }

  if (!m_presentationRequested || !m_presentationRequestSent || !isReadMode() || !m_viewerReady ||
      !isEnabled() || !isVisible()) {
    setPresentationMode(false);
    // A ready callback can arrive after cancellation. Never resurrect the native window.
    if (adapter() && adapter()->isReady()) {
      adapter()->setPresentationMode(false, false);
    }
    return;
  }

  m_presentationActive = true;
  if (!m_imageReply) {
    qApp->removeEventFilter(this);
  }
  if (!isViewFullScreen() && !setViewFullScreen(true)) {
    handlePresentationStateChanged(false, QStringLiteral("Unable to enter native fullscreen"));
    return;
  }
  // Focus/layout events during promotion can cancel the request synchronously.
  if (!m_presentationRequested || !m_presentationActive) {
    setPresentationMode(false);
    return;
  }
  updatePresentationUi();
}

void MarkdownViewWindow2::updatePresentationUi() {
  const bool active = m_presentationActive && isViewFullScreen();
  if (m_presentationAction) {
    const QSignalBlocker blocker(m_presentationAction);
    m_presentationAction->setChecked(active);
  }
  if (m_presentationEffect) {
    m_presentationEffect->setActive(active);
  }
  update();
}

void MarkdownViewWindow2::paintEvent(QPaintEvent *p_event) {
  ViewWindow2::paintEvent(p_event);
  if (isViewFullScreen()) {
    QPainter painter(this);
    painter.fillRect(rect(), m_presentationBackground);
  }
}

void MarkdownViewWindow2::addAdditionalMenuActions(QMenu *p_menu) {
  p_menu->addSeparator();

  // Image hosts are not an available storage destination for protected notes.
  {
    auto *act = addAction(p_menu, ViewWindowToolBarHelper2::ImageHost);
    m_imageHostMenu = act->menu();
    updateImageHostMenu();
    connect(m_imageHostMenu, &QMenu::triggered, this,
            [this](QAction *p_act) { handleImageHostChanged(p_act->data().toString()); });
    if (m_imageHostController) {
      connect(m_imageHostController, &ImageHostController::providerChanged, this,
              &MarkdownViewWindow2::updateImageHostMenu);
    }

    // Image host button is only relevant while editing.
    act->setVisible(m_mode == ViewWindowMode::Edit && !getBuffer().isEncrypted());
    connect(this, &ViewWindow2::modeChanged, this, [act, this]() {
      act->setVisible(m_mode == ViewWindowMode::Edit && !getBuffer().isEncrypted());
    });
  }

  const auto &mdConfig =
      getServices().get<ConfigMgr2>()->getEditorConfig().getMarkdownEditorConfig();
  m_inplacePreviewEnabled = mdConfig.getInplacePreviewEnabled();

  // Live preview toggle (enabled only in Edit mode).
  {
    m_livePreviewAction = addAction(p_menu, ViewWindowToolBarHelper2::ToggleLivePreview);
    m_livePreviewAction->setObjectName(QStringLiteral("markdownLivePreview"));
    m_livePreviewAction->setChecked(mdConfig.getEditViewMode() ==
                                    MarkdownEditorConfig::EditViewMode::EditPreview);
    m_livePreviewAction->setEnabled(m_mode == ViewWindowMode::Edit);
    connect(this, &ViewWindow2::modeChanged, this,
            [this]() { m_livePreviewAction->setEnabled(m_mode == ViewWindowMode::Edit); });
    connect(m_livePreviewAction, &QAction::triggered, this, [this](bool p_checked) {
      if (m_mode != ViewWindowMode::Edit) {
        m_livePreviewAction->setChecked(m_editViewMode ==
                                        MarkdownEditorConfig::EditViewMode::EditPreview);
        return;
      }
      const auto mode = p_checked ? MarkdownEditorConfig::EditViewMode::EditPreview
                                  : MarkdownEditorConfig::EditViewMode::EditOnly;
      getServices().get<ConfigMgr2>()->getEditorConfig().getMarkdownEditorConfig().setEditViewMode(
          mode);
      setEditViewMode(mode);
    });
  }

  // In-place preview toggle.
  {
    m_inplacePreviewAction = addAction(p_menu, ViewWindowToolBarHelper2::InplacePreview);
    m_inplacePreviewAction->setObjectName(QStringLiteral("markdownInplacePreview"));
    m_inplacePreviewAction->setChecked(m_inplacePreviewEnabled);
    connect(m_inplacePreviewAction, &QAction::triggered, this, [this](bool p_checked) {
      m_inplacePreviewEnabled = p_checked;
      getServices()
          .get<ConfigMgr2>()
          ->getEditorConfig()
          .getMarkdownEditorConfig()
          .setInplacePreviewEnabled(p_checked);
      if (m_mode == ViewWindowMode::Edit && m_editor) {
        m_editor->setInplacePreviewEnabled(p_checked);
      }
    });
  }

  {
    using ConcealmentMode = MarkdownEditorConfig::ConcealmentMode;
    auto *menu = addAction(p_menu, ViewWindowToolBarHelper2::Concealment)->menu();
    auto *group = new QActionGroup(menu);
    group->setExclusive(true);
    const auto addPreset = [this, menu, group](const QString &p_text, const QString &p_name,
                                               const QString &p_toolTip, ConcealmentMode p_mode) {
      auto *action = menu->addAction(p_text);
      action->setObjectName(p_name);
      action->setToolTip(p_toolTip);
      action->setCheckable(true);
      action->setData(static_cast<int>(p_mode));
      group->addAction(action);
      connect(
          action, &QAction::triggered, m_editorController,
          [controller = m_editorController, p_mode]() { controller->setConcealmentMode(p_mode); });
    };
    addPreset(tr("None"), QStringLiteral("concealmentNoneAction"), tr("Show all Markdown source"),
              ConcealmentMode::None);
    addPreset(tr("Passive"), QStringLiteral("concealmentPassiveAction"),
              tr("Shorten long link, image and reference URLs while showing Markdown syntax"),
              ConcealmentMode::Passive);
    addPreset(
        tr("Moderate"), QStringLiteral("concealmentModerateAction"),
        tr("Hide supported Markdown markers and link syntax, reveal them on cursor entry, and "
           "shorten long image and reference URLs"),
        ConcealmentMode::Moderate);
    addPreset(tr("Aggressive"), QStringLiteral("concealmentAggressiveAction"),
              tr("Hide supported Markdown markers and link syntax, and shorten long image and "
                 "reference URLs; link syntax reveals on entry"),
              ConcealmentMode::Aggressive);
    const auto refreshConcealmentActions = [this, group]() {
      const auto mode = getServices()
                            .get<ConfigMgr2>()
                            ->getEditorConfig()
                            .getMarkdownEditorConfig()
                            .getConcealmentMode();
      for (auto *action : group->actions()) {
        action->setChecked(action->data().toInt() == static_cast<int>(mode));
      }
    };
    refreshConcealmentActions();
    connect(p_menu, &QMenu::aboutToShow, this, refreshConcealmentActions);
    connect(menu, &QMenu::aboutToShow, this, refreshConcealmentActions);
  }

  {
    auto *sectionNumberAction = addAction(p_menu, ViewWindowToolBarHelper2::AllowAutoSectionNumber);
    sectionNumberAction->setChecked(m_outlineProvider->getAutoSectionNumberAllowed());
    connect(sectionNumberAction, &QAction::toggled, this, [this](bool p_checked) {
      m_outlineProvider->setAutoSectionNumberAllowed(p_checked);
      updateSectionNumberOptions();
      updateEditSectionNumberOptions(true);
      if (!p_checked) {
        removeSessionHeadingSectionNumbers();
      }
    });
  }

  {
    m_debugAction = addAction(p_menu, ViewWindowToolBarHelper2::Debug);
    connect(m_debugAction, &QAction::toggled, this, &MarkdownViewWindow2::setDebugVisible);
    m_debugAction->setEnabled(isReadMode() && !getBuffer().isEncrypted());
    m_debugAction->setVisible(isReadMode() && !getBuffer().isEncrypted());
    connect(this, &ViewWindow2::modeChanged, this, [this]() {
      m_debugAction->setEnabled(isReadMode() && !getBuffer().isEncrypted());
      m_debugAction->setVisible(isReadMode() && !getBuffer().isEncrypted());
    });
  }
}

void MarkdownViewWindow2::handlePrint() {
  setPresentationMode(false);
  if (getBuffer().isEncrypted()) {
    showMessage(tr("Printing encrypted notes is not supported"));
    return;
  }
  if (m_printPending || m_printer || !m_sourceAvailable || m_rebindingBuffer) {
    return;
  }
  closeImageOverlay(true);
  const bool hasSelection = m_mode == ViewWindowMode::Edit
                                ? m_editor && m_editor->getTextEdit()->hasSelection()
                                : m_viewer && m_viewer->hasSelection();
  const QPointer<MarkdownViewWindow2> guard(this);
  const auto generation = getBufferGeneration();
  const auto printer = PrintUtils::promptForPrint(hasSelection, this);
  if (guard && generation == getBufferGeneration()) {
    printDocument(printer);
  }
}

void MarkdownViewWindow2::printDocument(const QSharedPointer<QPrinter> &p_printer) {
  if (!p_printer || m_printPending || m_printer || getBuffer().isEncrypted() || !isEnabled() ||
      !getBuffer().isValid() || !m_sourceAvailable || m_rebindingBuffer) {
    return;
  }
  if (m_readerResourcesSuspended && (!isVisible() || !resumeInactiveReader())) {
    return;
  }
  setPresentationMode(false);
  closeImageOverlay(true);
  m_printer = p_printer;
  m_printBufferGeneration = getBufferGeneration();
  if (m_mode == ViewWindowMode::Edit) {
    if (!m_editor) {
      resetPrinter();
      return;
    }
    const QPointer<MarkdownViewWindow2> guard(this);
    const auto generation = getBufferGeneration();
    m_editor->getTextEdit()->print(p_printer.get());
    if (!guard) {
      return;
    }
    if (generation != getBufferGeneration()) {
      if (m_printer == p_printer) {
        resetPrinter();
      }
      return;
    }
    const auto state = p_printer->printerState();
    onPrintFinished(state != QPrinter::Error && state != QPrinter::Aborted);
    return;
  }
  if (!m_viewer && !setupViewer()) {
    resetPrinter();
    return;
  }
  m_printPending = true;
  if (!m_viewerPageInitialized) {
    initializeViewerPage();
  }
  // Print the current draft, not the last debounce/save snapshot. The web work-finished
  // acknowledgement below waits for document rendering, not merely page readiness.
  if (m_editor) {
    requestEditorNativeRender();
  } else {
    requestNativeRender(getLatestContent());
  }
}

bool MarkdownViewWindow2::aboutToClose(bool p_force) {
  if (m_applyingOutlineSourceEdit) {
    return false;
  }
  closeImageOverlay();
  setPresentationMode(false);
  updateEditSectionNumberOptions(false);
  const QPointer<MarkdownViewWindow2> self(this);
  const bool result = ViewWindow2::aboutToClose(p_force);
  if (!self) {
    return false;
  }
  if (!result) {
    updateEditSectionNumberOptions(true);
    return false;
  }

  m_comments->flush();
  m_readerLifecycleClosing = true;
  m_pendingSourcePosition = {};
  invalidateOutlineSourceHistory();
  emit outlineSourceChanged();
  stopInactiveReaderTimer();
  m_inactiveReaderFileOpenSettings.reset();
  m_restoreReaderStatePending = false;
  invalidateNativeRender(true);
  m_nativeRender->revoke();
  clearHtmlToMarkdownPending();
  m_webJobs->revoke();
  m_webJobHost->releaseProtectedSession();
  if (getBuffer().isEncrypted()) {
    releaseProtectedView();
    return true;
  }
  finalizeBufferImages();
  finalizeBufferNoteLinks();

  return true;
}

void MarkdownViewWindow2::finalizeBufferImages() {
  if (getBuffer().isEncrypted() || !isLastWindowForBuffer()) {
    return;
  }
  // Clear abandoned staged copies before finalizing the originals. This is an
  // accepted-close/replacement gate, never an auto-save or preview side effect.
  if (!m_pendingLegacyMigration.isEmpty() && m_legacyImageController) {
    if (auto *bufferSvc = getServices().get<BufferService>()) {
      const auto bufferId = getBuffer().id();
      m_legacyImageController->finalize(getBuffer(), m_pendingLegacyMigration,
                                        bufferSvc->isDirty(bufferId),
                                        bufferSvc->isSaveQueueBusy(bufferId));
    }
    m_pendingLegacyMigration.clear();
  }
}

// ============ setupTextEditor (lazy init) ============

void MarkdownViewWindow2::setupTextEditor() {
  NoteOpenTrace perf("markdown.setup_editor");
  Q_ASSERT(!m_editor);

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &mdConfig = editorConfig.getMarkdownEditorConfig();

  m_editorController->checkAndUpdateConfigRevision();

  auto *themeService = getServices().get<ThemeService>();
  auto themeContent = themeService->fetchTextEditorStyle();
  auto syntaxTheme = themeService->getMarkdownEditorHighlightTheme();
  qreal scaleFactor = WidgetUtils::calculateScaleFactor();

  const auto &widgetConfig = configMgr->getWidgetConfig();
  int maxContentWidth =
      widgetConfig.getViewWindowLayoutMode() == ViewWindowLayoutMode::ReadableWidth
          ? widgetConfig.getReadableWidthMaxPx()
          : 0;

  // Create editor with the same grammar used by native reading/export.
  auto documentConfig = MarkdownEditorController::buildMarkdownEditorConfigFromContent(
      editorConfig, mdConfig, themeContent, syntaxTheme, scaleFactor, maxContentWidth);
  documentConfig->m_documentParseOptions =
      MarkdownHtmlRenderer::parseOptions(nativeRenderOptions());
  perf.checkpoint("editor_config_done");
  m_editor = new MarkdownEditor(
      getServices(), mdConfig, documentConfig,
      MarkdownEditorController::buildMarkdownEditorParameters(editorConfig, mdConfig), this);
  perf.checkpoint("editor_constructed");
  updateEditSectionNumberOptions(false);

  // Insert at index 0 in splitter (editor always first).
  m_splitter->insertWidget(0, m_editor);

  // Connect editor signals.
  connectEditorSignals();
  TextViewWindowHelper::connectUndoRedoActions(this, m_editor->getTextEdit(), m_undoAction,
                                               m_redoAction);
  attachTextEditPositionHistory(m_editor->getTextEdit());

  // Bind the editor to the status bar columns.
  if (m_statusBinder && statusBar()) {
    m_statusBinder->attach(m_editor, statusBar());
  }

  // Wire PreviewHelper <-> Editor.
  m_previewHelper->setMarkdownEditor(m_editor);
  m_editor->setPreviewHelper(m_previewHelper);

  // Apply the latest persisted in-place preview toggle state to the freshly created editor.
  m_inplacePreviewEnabled = getServices()
                                .get<ConfigMgr2>()
                                ->getEditorConfig()
                                .getMarkdownEditorConfig()
                                .getInplacePreviewEnabled();
  if (m_inplacePreviewAction) {
    m_inplacePreviewAction->setChecked(m_inplacePreviewEnabled);
  }
  m_editor->setInplacePreviewEnabled(m_inplacePreviewEnabled);

  // Set content path and base path from Buffer2.
  // contentPath: used by MarkdownEditor::getRelativeLink() for generating relative links.
  // basePath: used by vtextedit's PreviewMgr for resolving relative URLs to absolute paths.
  const auto basePath = getBuffer().getResourceBasePath();
  m_editor->setContentPath(basePath);
  m_editor->setBasePath(basePath);

  // Provide Buffer2 handle for asset/attachment operations.
  m_editor->setBuffer2(&getBuffer());

  // Encrypted notes default to embedded Base64, not implicit image-host uploads.
  if (!getBuffer().isEncrypted() && m_imageHostController) {
    m_editor->setImageHostController(m_imageHostController);
  }

  // Apply config.
  updateEditorFromConfig();
  updateNativeDocumentRetention();
  perf.checkpoint("editor_wiring_and_config_done");
  connect(m_editor->getHighlighter(), &vte::MarkdownHighlighter::documentReady, this,
          [this](quint64 p_generation, const vte::MarkdownDocumentPtr &p_document) {
            if (m_waitingNativeDocument && p_generation == m_renderEditorGeneration &&
                nativeRenderSourceIsCurrent() && !m_readerResourcesSuspended &&
                !m_readerLifecycleClosing && !m_nativeLocking) {
              m_waitingNativeDocument = false;
              if (p_document) {
                renderNativeDocument(p_document);
              } else {
                showMessage(tr("Unable to parse Markdown"));
              }
            }
          });

  connect(m_editor, &MarkdownEditor::htmlToMarkdownRequested, this,
          [this](quint64 p_id, TimeStamp p_timeStamp, const QString &p_html) {
            if (m_mode != ViewWindowMode::Edit || m_rebindingBuffer || !m_sourceAvailable ||
                m_readerLifecycleClosing || m_nativeLocking) {
              return;
            }
            setHtmlToMarkdownPending(true, p_timeStamp);
            m_webJobs->htmlToMarkdown(p_id, p_timeStamp, p_html);
          });
  connect(m_webJobs, &MarkdownWebJobController::htmlToMarkdownReady, this,
          [this](quint64 p_id, TimeStamp p_timeStamp, const QString &p_text) {
            if (!m_htmlToMarkdownPending || m_htmlToMarkdownTimeStamp != p_timeStamp) {
              return;
            }
            const QPointer<MarkdownViewWindow2> guard(this);
            if (m_editor && m_mode == ViewWindowMode::Edit && !m_rebindingBuffer &&
                m_sourceAvailable && !m_readerLifecycleClosing && !m_nativeLocking) {
              m_editor->handleHtmlToMarkdownData(p_id, p_timeStamp, p_text);
            }
            if (guard && m_htmlToMarkdownPending && m_htmlToMarkdownTimeStamp == p_timeStamp) {
              clearHtmlToMarkdownPending();
            }
          });
  // Save first to avoid losing unsaved changes (legacy: read(true) calls save).
  connect(m_editor, &MarkdownEditor::readRequested, this, [this]() {
    const QPointer<MarkdownViewWindow2> guard(this);
    const auto generation = getBufferGeneration();
    if ((!getBuffer().canSave() || save()) && guard && generation == getBufferGeneration()) {
      setMode(ViewWindowMode::Read);
    }
  });

  // Heading links use the same native ID table as reading, without starting WebEngine.
  m_editor->setHeadingLinkResolver([this](const QString &p_text, int p_line,
                                          std::function<void(bool, const QString &)> p_cb) {
    if (m_rebindingBuffer || !m_sourceAvailable || m_readerLifecycleClosing || m_nativeLocking) {
      p_cb(false, QString());
      return;
    }
    const QPointer<MarkdownViewWindow2> self(this);
    const auto generation = getBufferGeneration();
    const auto document = m_editor->getHighlighter()->currentDocument();
    const auto source = p_text.toUtf8();
    ++m_pendingHeadingLinks;
    m_nativeRender->fetchHeadingAnchor(
        source, p_line, nativeRenderOptions(), document,
        [self, generation, p_cb](const MarkdownRenderController::HeadingAnchorResult &p_result) {
          const auto finish = qScopeGuard([self]() {
            if (self) {
              --self->m_pendingHeadingLinks;
              self->scheduleReaderTrim();
            }
          });
          if (!self || generation != self->getBufferGeneration() || self->m_rebindingBuffer ||
              !self->m_sourceAvailable || !p_result.found || !p_result.error.isEmpty() ||
              p_result.cancelled) {
            if (self && generation == self->getBufferGeneration() && !self->m_rebindingBuffer &&
                !p_result.cancelled && !p_result.error.isEmpty()) {
              self->showMessage(tr("Unable to resolve heading link"));
            }
            p_cb(false, QString());
            return;
          }
          p_cb(true, MarkdownEditorController::composeHeadingLink(self->getBuffer().resolvedPath(),
                                                                  p_result.anchor));
        });
  });

  applyReadableWidth();
  updateJobRenderContext();
}

bool MarkdownViewWindow2::setupViewer() {
  NoteOpenTrace perf("markdown.setup_viewer");
  Q_ASSERT(!m_viewer);
  if (m_readerResourcesSuspended || m_readerLifecycleClosing) {
    return false;
  }

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &mdConfig = editorConfig.getMarkdownEditorConfig();

  m_editorController->checkAndUpdateConfigRevision();

  // Update HTML template via HtmlTemplateService.
  auto *htmlTemplateService = getServices().get<HtmlTemplateService>();
  auto *themeService = getServices().get<ThemeService>();
  if (getBuffer().isEncrypted()) {
    m_protectedView.reset(new ProtectedView());
    auto *profiles = getServices().get<WebEngineProfileService>();
    if (profiles && htmlTemplateService) {
      m_protectedView->page = profiles->createProtectedProfile(getBuffer());
    }
    if (m_protectedView->page.profile) {
      QHash<QString, QByteArray> resources;
      const auto &page = m_protectedView->page;
      QColor background(themeService->optionalPaletteColor(QStringLiteral(
          "base#content#bg"))); // palette-token-optional: custom themes may omit this
      if (!background.isValid()) {
        background = themeService->getBaseBackground();
      }
      const auto html = htmlTemplateService->protectedMarkdownViewerTemplate(
          page.token, page.nonce, themeService->getCurrentTheme().name(),
          qGray(background.rgb()) < 128, mdConfig.getMathRenderer(), resources);
      m_protectedView->documentPublished =
          profiles->setProtectedDocument(page.profile, html, resources);
    }
    if (!m_protectedView->documentPublished) {
      if (profiles) {
        profiles->revokeProtectedProfile(m_protectedView->page.profile);
      }
      delete m_protectedView->page.profile;
      m_protectedView.reset();
      showMessage(tr("Unable to open protected preview"));
      return false;
    }
  } else {
    htmlTemplateService->updateMarkdownViewerTemplate(mdConfig, themeService->fetchWebStyleSheet());
  }
  perf.checkpoint("html_template_done");

  auto bgColor = getServices().get<ThemeService>()->getBaseBackground();
  auto zoomFactor = m_rebindingBuffer && !m_inactiveReaderState.m_splitterSizes.isEmpty()
                        ? m_inactiveReaderState.m_zoomFactor
                        : configMgr->getSessionConfig().getMarkdownZoomFactorInReadMode();

  bool claimedFromPool = false;
  if (!m_protectedView) {
    if (auto *pool = getServices().get<MarkdownViewerPool>()) {
      m_viewer = pool->take(this, bgColor, zoomFactor);
      if (m_viewer) {
        claimedFromPool = true;
        m_viewer->setParent(this);
      } else {
        pool->scheduleWarmUp();
      }
    }
  }

  MarkdownViewerAdapter *adapterObj = nullptr;
  if (claimedFromPool) {
    adapterObj = m_viewer->adapter();
    perf.checkpoint("webengine_claimed_from_pool");
  } else {
    adapterObj = new MarkdownViewerAdapter(getServices(), this);
    m_viewer = new MarkdownViewer(adapterObj, this, getServices(), bgColor, zoomFactor, this,
                                  m_protectedView ? m_protectedView->page.profile : nullptr);
    perf.checkpoint("webengine_constructed");
  }
  if (m_protectedView) {
    auto *profiles = getServices().get<WebEngineProfileService>();
    auto *profile = m_protectedView->page.profile;
    adapterObj->setProtectedTypstAuthorization(m_protectedView->page.isAuthorized);
    adapterObj->setProtectedSyntaxContext(getBuffer(), m_protectedView->page.isAuthorized);
    connect(profiles, &WebEngineProfileService::protectedProfileRevoked, adapterObj,
            [adapterObj, profile](QWebEngineProfile *p_profile) {
              if (p_profile == profile) {
                adapterObj->revokeProtectedTypst();
                adapterObj->revokeProtectedSyntax();
              }
            });
    connect(profile, &QObject::destroyed, adapterObj, &MarkdownViewerAdapter::revokeProtectedTypst);
    connect(profiles, &QObject::destroyed, adapterObj,
            &MarkdownViewerAdapter::revokeProtectedTypst);
    connect(profile, &QObject::destroyed, adapterObj,
            &MarkdownViewerAdapter::revokeProtectedSyntax);
    connect(profiles, &QObject::destroyed, adapterObj,
            &MarkdownViewerAdapter::revokeProtectedSyntax);
  }
  m_viewer->setController(m_windowController);
  updateSectionNumberOptions();

  // Adding a visible pane would briefly halve the editor width and reflow the entire note.
  m_viewer->hide();
  m_splitter->addWidget(m_viewer);
  perf.checkpoint("viewer_mounted");

  m_viewerPageInitialized = claimedFromPool;
  m_viewerBufferRevision = -1;
  m_webJobs->setPreferredSession(m_viewer->jobSession());
  perf.checkpoint("viewer_session_bound");

  if (m_protectedView) {
    auto *webPage = qobject_cast<WebPage *>(m_viewer->page());
    webPage->setProtectedDocumentUrl(m_protectedView->page.url);
    webPage->setSensitiveContent(true);
  }
  // Keep a live printer until WebEngine finishes, even if its document was replaced.
  const QPointer<MarkdownViewWindow2> guard(this);
  connect(m_viewer, &MarkdownViewer::printFinished, m_viewer, [guard](bool p_ok) {
    if (guard) {
      guard->onPrintFinished(p_ok);
    }
  });
  connectViewerSignals();
  if (claimedFromPool) {
    // Bind this buffer's base URL, syntax theme, and section-number options immediately
    // so both Read and EditPreview (which skips syncViewerFromBuffer when initialized)
    // render against the note's real base URL and options.
    bindWarmViewerToBuffer();
    if (adapterObj->isReady()) {
      NoteOpenTrace::currentContext().mark("markdown.shell_ready");
      m_viewerReady = true;
      applyReadableWidth();
      if (m_restoreReaderStatePending && !m_inactiveReaderState.m_splitterSizes.isEmpty()) {
        m_splitter->setSizes(m_inactiveReaderState.m_splitterSizes);
      }
      // Complete any deferred readiness work (visibility/presentation) after the caller
      // finishes its own mode/splitter setup, avoiding reentrant setEditViewMode().
      const QPointer<MarkdownViewer> viewerGuard(m_viewer);
      const auto bufGen = getBufferGeneration();
      QTimer::singleShot(0, this, [this, viewerGuard, bufGen]() {
        if (viewerGuard && m_viewer == viewerGuard.data() && bufGen == getBufferGeneration()) {
          handleViewerReady();
        }
      });
    }
  }
  // An already hidden Edit Only tab can acquire a reader via a live mode/config change.
  if (m_inactiveReaderTimeoutMinutes >= 0 && !isVisible()) {
    updateInactiveReaderTimer();
  }
  return true;
}

void MarkdownViewWindow2::connectViewerSignals() {
  const auto openTrace = NoteOpenTrace::currentContext();
  auto *startup = getServices().get<StartupTrace>();
  if (startup && !startup->isStarting()) {
    startup = nullptr;
  }
  const QPointer<MarkdownViewer> viewer(m_viewer);
  auto *adapterObj = adapter();
  m_comments->connectReader();
  const auto generation = getBufferGeneration();
  const auto current = [this, viewer, generation]() {
    return generation == getBufferGeneration() && !m_readerResourcesSuspended &&
           !m_readerLifecycleClosing && viewer && m_viewer == viewer.data();
  };
  connect(adapterObj, &MarkdownViewerAdapter::linkRequested, this,
          [this, current](const QString &p_url) {
            if (current() && m_viewerReady) {
              handleOpenFileRequest(p_url, false);
            }
          });

  // Zoom persistence.
  connect(m_viewer, &MarkdownViewer::zoomFactorChanged, this, [this, current](qreal p_factor) {
    if (!current()) {
      return;
    }
    m_editorController->persistViewerZoomFactor(p_factor);
    showZoomFactor(p_factor);
  });

  // Link hover status message.
  connect(m_viewer, &WebViewer::linkHovered, this, [this, current](const QString &p_url) {
    if (current() && m_viewerReady && statusBar()) {
      statusBar()->showLinkHover(p_url);
    }
  });

  // Edit request from viewer (double-click or context menu).
  connect(m_viewer, &MarkdownViewer::editRequested, this, [this, current]() {
    if (current() && m_viewerReady) {
      setMode(ViewWindowMode::Edit);
    }
  });

  // Export request from viewer context menu; forward the inherited signal.
  connect(m_viewer, &MarkdownViewer::exportRequested, this, [this, current]() {
    if (current() && m_viewerReady) {
      emit exportRequested();
    }
  });

  // Viewer find text result.
  connect(adapterObj, &MarkdownViewerAdapter::findTextReady, this,
          [this, current](const QStringList &p_texts, int p_totalMatches, int p_currentMatchIndex) {
            if (current() && m_viewerReady) {
              showFindResult(p_texts, p_totalMatches, p_currentMatchIndex);
            }
          });

  connect(adapterObj, &RenderedDocumentAdapter::imageViewRequested, this,
          [this, current](const QString &p_url, const QString &p_background) {
            if (current()) {
              requestImageView(p_url, p_background, true);
            }
          });
  connect(adapterObj, &MarkdownViewerAdapter::presentationStateChanged, this,
          [this, current](bool p_active, const QString &p_error) {
            if (current() && m_viewerReady) {
              handlePresentationStateChanged(p_active, p_error);
            }
          });
  connect(adapterObj, &MarkdownViewerAdapter::htmlUpdated, this, [this, current]() {
    if (current() && m_presentationRequestSent) {
      setPresentationMode(false);
    }
  });
  connect(m_viewer->page(), &QWebEnginePage::loadStarted, this, [this, current]() {
    if (!current()) {
      return;
    }
    const bool wasReady = m_viewerReady;
    m_viewerReady = false;
    // A requested Edit -> Read transition may still be loading its initial page.
    if (!m_preparingPresentation && (wasReady || m_presentationRequestSent)) {
      setPresentationMode(false);
    }
  });
  connect(m_viewer->page(), &QWebEnginePage::renderProcessTerminated, this, [this, current]() {
    if (!current()) {
      return;
    }
    m_viewerReady = false;
    m_viewerPageInitialized = false;
    setPresentationMode(false);
    closeImageOverlay(true);
    if (m_mode == ViewWindowMode::Edit) {
      setEditViewMode(MarkdownEditorConfig::EditViewMode::EditOnly);
    }
    showMessage(tr("Preview renderer stopped"));
    if (m_printPending) {
      resetPrinter();
      showMessage(tr("Unable to prepare note for printing"));
    }
  });
  connect(m_viewer->page(), &QWebEnginePage::loadingChanged, this,
          [this, current](const QWebEngineLoadingInfo &p_info) {
            // Replacing a still-loading document stops the outgoing navigation.
            // Its late stop is not a failure of the incoming page.
            if (!current() || p_info.status() != QWebEngineLoadingInfo::LoadFailedStatus) {
              return;
            }
            m_viewerReady = false;
            m_viewerPageInitialized = false;
            closeImageOverlay(true);
            if (m_mode == ViewWindowMode::Edit) {
              setEditViewMode(MarkdownEditorConfig::EditViewMode::EditOnly);
            }
            showMessage(tr("Unable to load preview"));
            if (m_printPending) {
              resetPrinter();
              showMessage(tr("Unable to prepare note for printing"));
            }
            if (m_presentationRequested) {
              qWarning() << "Markdown presentation failed: viewer page did not load";
              setPresentationMode(false);
              showMessage(tr("Unable to start presentation"));
            }
          });

  // Viewer ready signal.
  connect(adapterObj, &MarkdownViewerAdapter::ready, this,
          [this, current, openTrace, reported = false]() mutable {
            if (!current() || !m_sourceAvailable || !m_viewerPageInitialized) {
              return;
            }
            if (!reported) {
              openTrace.mark("markdown.shell_ready");
              reported = true;
            }
            handleViewerReady();
          });
  connect(adapterObj, &MarkdownViewerAdapter::workFailed, this,
          [this, current](const QString &p_error) {
            if (!current()) {
              return;
            }
            if (m_printPending) {
              resetPrinter();
            }
            setPresentationMode(false);
            qWarning() << "Markdown highlighting failed:" << p_error;
            showMessage(tr("Unable to render Markdown"));
          });
  connect(adapterObj, &MarkdownViewerAdapter::workCancelled, this, [this, current]() {
    if (current()) {
      if (m_printPending) {
        resetPrinter();
      }
      setPresentationMode(false);
    }
  });

  // Drain explicit navigation only after the current native document is displayed.
  connect(adapterObj, &MarkdownViewerAdapter::workFinished, this,
          [this, current, openTrace, startup, reported = false]() mutable {
            if (!current() || !m_viewerReady || !adapter()->isDocumentReady() || m_nativeLocking ||
                adapter()->documentGeneration() != m_nativeRenderToken ||
                !m_nativeRender->isCurrent(adapter()->documentGeneration()) ||
                !nativeRenderSourceIsCurrent()) {
              return;
            }
            if (!reported) {
              openTrace.mark("markdown.document_ready");
              if (startup) {
                startup->firstMarkdownReady();
              }
              reported = true;
            }
            m_comments->refresh();
            requestPresentationWhenReady();
            if (m_printPending) {
              m_printPending = false;
              if (m_printer && m_printBufferGeneration == getBufferGeneration() && isEnabled() &&
                  isVisible()) {
                m_viewer->print(m_printer.get());
              } else {
                resetPrinter();
              }
            }
            if (m_restoreReaderStatePending || m_inactiveReaderFileOpenSettings) {
              const bool restoreInactive = m_restoreReaderStatePending;
              m_restoreReaderStatePending = false;
              auto settings = std::move(m_inactiveReaderFileOpenSettings);
              m_inactiveReaderFileOpenSettings.reset();
              const bool explicitPosition =
                  pendingSourcePositionIsCurrent() ||
                  (settings && (settings->m_sourcePosition.isValid() ||
                                !settings->m_anchor.isEmpty() || settings->m_lineNumber >= 0 ||
                                (settings->m_searchHighlight.m_isValid &&
                                 settings->m_searchHighlight.m_currentMatchLine >= 0)));
              if (settings) {
                applyFileOpenSettings(*settings);
              }
              if (restoreInactive && !explicitPosition && m_pendingPersistentLine < 0 &&
                  m_pendingAnchor.isEmpty() && m_inactiveReaderState.m_topLineNumber >= 0) {
                adapter()->scrollToPosition(MarkdownViewerAdapter::Position(
                    m_inactiveReaderState.m_topLineNumber, QString()));
              }
            }
            if (m_pendingSourcePosition.isValid()) {
              const auto position = m_pendingSourcePosition;
              const bool currentPosition = pendingSourcePositionIsCurrent();
              m_pendingSourcePosition = {};
              if (currentPosition) {
                navigateToSourcePosition(position);
              }
            }
            if (!m_pendingAnchor.isEmpty() && isReadMode() && adapter()) {
              adapter()->scrollToPosition(MarkdownViewerAdapter::Position(-1, m_pendingAnchor));
              m_pendingAnchor.clear();
            }
            applyPendingPersistentLine();
          });

  // Task list checkbox toggle from the preview.
  connect(adapterObj, &MarkdownViewerAdapter::taskListItemToggleRequested, this,
          [this, current](const QString &p_token, int p_line, bool p_checked) {
            if (current() && m_viewerReady && m_sourceAvailable && !m_rebindingBuffer) {
              onTaskListItemToggleRequested(p_token, p_line, p_checked);
            }
          });

  // Outline pipeline: viewer headings -> OutlineProvider.
  connect(adapterObj, &MarkdownViewerAdapter::headingsChanged, this, [this, current]() {
    if (!current() || !m_viewerReady) {
      return;
    }
    if (isReadMode()) {
      publishReaderOutline();
    }
  });
  connect(adapterObj, &MarkdownViewerAdapter::currentHeadingChanged, this, [this, current]() {
    if (!current() || !m_viewerReady) {
      return;
    }
    if (isReadMode()) {
      m_outlineProvider->setCurrentHeadingIndex(adapter()->getCurrentHeadingIndex());
    }
  });
  connect(adapterObj, &RenderedDocumentAdapter::topLineNumberChanged, this,
          [this, current](int p_line) {
            if (!current() || !m_viewerReady || !isReadMode() || m_rebindingBuffer) {
              return;
            }
            ViewPositionHistory::Entry entry;
            entry.m_mode = ViewWindowMode::Read;
            entry.m_topLineNumber = p_line;
            const bool forceNew = std::exchange(m_recordNextTopLineAsJump, false);
            recordPositionHistoryEntry(entry, forceNew);
          });
  connect(adapterObj, &RenderedDocumentAdapter::historyReplayCompleted, this,
          [this, current](quint64 p_requestId, int p_line) {
            if (!current() || !m_viewerReady || p_requestId == 0 ||
                p_requestId != m_activeHistoryReplayId) {
              return;
            }
            m_activeHistoryReplayId = 0;
            ViewPositionHistory::Entry entry;
            entry.m_mode = ViewWindowMode::Read;
            entry.m_topLineNumber = p_line;
            adoptAsyncRestoredPosition(entry);
          });

  // Read-mode link interception: open internal files via BufferService with anchor.
  connect(m_viewer, &WebViewer::localFileOpenRequested, this, [this, current](const QUrl &p_url) {
    if (!current() || !m_viewerReady || !p_url.isLocalFile()) {
      return;
    }
    QString localPath = p_url.toLocalFile();
    QString fragment = p_url.fragment();
    QString combined = localPath;
    if (!fragment.isEmpty()) {
      combined += QLatin1Char('#') + fragment;
    }
    handleOpenFileRequest(combined, false);
  });

  // Read-mode external link interception: route through the same policy sink as
  // edit mode so the security prompt lives in one place.
  connect(m_viewer, &WebViewer::externalLinkRequested, this, [this, current](const QUrl &p_url) {
    if (current() && m_viewerReady) {
      handleOpenFileRequest(p_url.toString(), false);
    }
  });
  connect(m_viewer, &MarkdownViewer::linkOpenRequested, this,
          [this, current](const QString &p_link) {
            if (current() && m_viewerReady) {
              handleOpenFileRequest(p_link, false);
            }
          });
  connect(m_viewer, &MarkdownViewer::contextLinkOpenRequested, this,
          [this, current](const QString &p_link) {
            if (current() && m_viewerReady) {
              handleOpenFileRequest(p_link, true);
            }
          });
}

void MarkdownViewWindow2::updateJobRenderContext() {
  if (m_editor) {
    auto *edit = m_editor->getTextEdit();
    m_webJobs->setRenderContext(edit->devicePixelRatioF(), edit->viewport()->width());
  }
}

bool MarkdownViewWindow2::canSuspendReader() const {
  return !isVisible() && isEnabled() && !m_readerLifecycleClosing && !m_readerResourcesSuspended &&
         !m_rebindingBuffer && m_sourceAvailable && getBuffer().isValid();
}

bool MarkdownViewWindow2::canEvictForCapacity() const {
  // Automatic renders can be cancelled, including those started by a settings refresh.
  return m_inactiveReaderTimer->isActive() && !m_printPending && !m_printer && !m_switchingMode &&
         !m_htmlToMarkdownPending && m_pendingHeadingLinks == 0;
}

void MarkdownViewWindow2::scheduleReaderTrim() {
  if (m_inactiveReaderTimer->isActive()) {
    if (auto *pool = getServices().get<MarkdownViewerPool>()) {
      pool->scheduleTrim();
    }
  }
}

void MarkdownViewWindow2::stopInactiveReaderTimer() {
  m_inactiveReaderTimer->stop();
  if (auto *pool = getServices().get<MarkdownViewerPool>()) {
    pool->forgetHiddenReader(this);
  }
}

void MarkdownViewWindow2::updateInactiveReaderTimer(bool p_restart, bool p_recent) {
  const auto timeout = getServices()
                           .get<ConfigMgr2>()
                           ->getEditorConfig()
                           .getMarkdownEditorConfig()
                           .getInactiveReaderTimeoutMinutes();
  p_restart |= timeout != m_inactiveReaderTimeoutMinutes;
  m_inactiveReaderTimeoutMinutes = timeout;
  if (!canSuspendReader()) {
    stopInactiveReaderTimer();
    return;
  }
  if (m_viewer && !m_protectedView) {
    if (auto *pool = getServices().get<MarkdownViewerPool>()) {
      pool->trackHiddenReader(this, p_recent);
    }
  }
  if (timeout <= 0) {
    m_inactiveReaderTimer->stop();
    return;
  }
  if (p_restart || !m_inactiveReaderTimer->isActive()) {
    m_inactiveReaderTimer->start(timeout * 60 * 1000);
  }
}

void MarkdownViewWindow2::unloadInactiveReader() {
  if (!canSuspendReader() || m_inactiveReaderTimeoutMinutes <= 0) {
    return;
  }
  if (m_printPending || m_printer || m_switchingMode) {
    updateInactiveReaderTimer(true);
    return;
  }

  // A second eviction can interrupt reconstruction. Keep the last validated line until a
  // current document replaces it; capture rechecks the revision and pending navigation.
  if (!m_restoreReaderStatePending) {
    m_inactiveReaderState.m_persistentReadRevision =
        !m_protectedView && canCaptureReadPosition() ? getBuffer().getRevision() : -1;
  }

  // Block reentrant refresh before retiring any endpoint or native preview cache.
  m_readerResourcesSuspended = true;
  stopInactiveReaderTimer();
  if (m_syncPreviewTimer) {
    m_syncPreviewTimer->stop();
  }
  closeImageOverlay();
  setPresentationMode(false);
  setDebugVisible(false);
  delete m_debugViewer;
  m_debugViewer = nullptr;
  if (m_viewer && !m_restoreReaderStatePending) {
    m_inactiveReaderState.m_topLineNumber = adapter()->getTopLineNumber();
    m_inactiveReaderState.m_zoomFactor = m_viewer->zoomFactor();
    m_inactiveReaderState.m_splitterSizes = m_splitter->sizes();
  }
  m_viewerReady = false;
  m_viewerPageInitialized = false;
  m_viewerBufferRevision = -1;
  ++m_navigationGeneration;
  if (m_viewer) {
    m_viewer->invalidateNavigationTargets();
  }
  invalidateWebJobs(true);
  retireReader();
}

bool MarkdownViewWindow2::resumeInactiveReader() {
  if (!m_readerResourcesSuspended) {
    return true;
  }
  if (m_readerLifecycleClosing || m_rebindingBuffer || !m_sourceAvailable || !isEnabled() ||
      !isVisible() || !getBuffer().isValid() ||
      (getBuffer().isEncrypted() && !getBuffer().acquireProtectedLease())) {
    return false;
  }
  m_readerResourcesSuspended = false;
  m_webJobs->setSuspended(false);
  m_nativeRender->setSuspended(false);
  updateNativeDocumentRetention();
  const bool needsReader =
      isReadMode() || m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview;
  if (needsReader) {
    m_restoreReaderStatePending = true;
    const auto pendingAnchor = m_pendingAnchor;
    if (isReadMode()) {
      if (setupViewer()) {
        m_viewer->setZoomFactor(m_inactiveReaderState.m_zoomFactor);
        syncViewerFromBuffer(false);
        m_viewer->show();
      }
    } else {
      setEditViewMode(m_editViewMode);
      if (m_viewer) {
        m_viewer->setZoomFactor(m_inactiveReaderState.m_zoomFactor);
      }
    }
    m_pendingAnchor = pendingAnchor;
    if (!m_viewer) {
      m_readerResourcesSuspended = true;
      invalidateWebJobs(true);
      return false;
    }
  } else {
    // Native editing resumes without a document reader or a synthetic ready event.
    m_restoreReaderStatePending = false;
    if (m_inactiveReaderFileOpenSettings) {
      const auto settings = std::move(*m_inactiveReaderFileOpenSettings);
      m_inactiveReaderFileOpenSettings.reset();
      applyFileOpenSettings(settings);
    }
  }
  refreshEditorWebJobs();
  return true;
}

void MarkdownViewWindow2::setHtmlToMarkdownPending(bool p_pending, TimeStamp p_timeStamp) {
  m_htmlToMarkdownPending = p_pending;
  m_htmlToMarkdownTimeStamp = p_pending ? p_timeStamp : 0;
  if (statusBar() && m_htmlToMarkdownStatusColumn >= 0) {
    statusBar()->setColumnVisible(m_htmlToMarkdownStatusColumn, p_pending);
    statusBar()->setPersistentIndicatorActive(p_pending);
  }
}

void MarkdownViewWindow2::clearHtmlToMarkdownPending() {
  if (m_htmlToMarkdownPending) {
    scheduleReaderTrim();
  }
  setHtmlToMarkdownPending(false, 0);
}

void MarkdownViewWindow2::invalidateWebJobs(bool p_suspend) {
  clearHtmlToMarkdownPending();
  invalidateNativeRender(p_suspend);
  if (m_printPending) {
    resetPrinter();
  }
  m_webJobs->setPreferredSession(nullptr);
  if (p_suspend) {
    m_webJobs->setSuspended(true);
  } else {
    m_webJobs->invalidate();
  }
  m_webJobHost->invalidate();
  if (m_previewHelper) {
    m_previewHelper->invalidatePreviews();
  }
  if (m_syncPreviewTimer) {
    m_syncPreviewTimer->stop();
  }
}

void MarkdownViewWindow2::refreshEditorWebJobs() {
  if (m_editor && m_sourceAvailable && !m_rebindingBuffer && isEnabled() &&
      !m_readerResourcesSuspended) {
    // A warm reader can become ready synchronously during the switch. Don't replay the
    // whole document's in-place previews for an editor that is about to be hidden.
    m_editorWebRefreshPending = isReadMode();
    if (m_editorWebRefreshPending) {
      return;
    }
    updateJobRenderContext();
    m_editor->refreshPreviewHighlight();
  }
}

bool MarkdownViewWindow2::reloadProtectedViewer() {
  closeImageOverlay();
  Q_ASSERT(m_viewer && m_protectedView);
  if (m_readerResourcesSuspended) {
    return false;
  }
  const auto position = capturePositionState();
  const auto sizes = m_splitter->sizes();
  auto *oldViewer = m_viewer;
  const auto zoomFactor = oldViewer->zoomFactor();
  const bool visible = !oldViewer->isHidden();
  const bool focused =
      oldViewer->hasFocus() || oldViewer->isAncestorOf(QApplication::focusWidget());
  const bool wasReady = oldViewer->adapter()->isReady();
  QScopedPointer<ProtectedView> oldProtectedView;
  oldProtectedView.swap(m_protectedView);
  m_viewer = nullptr;

  // Profiles are immutable document generations. Keep the old one usable until
  // its replacement is published; never destroy the editor or its undo history.
  if (!setupViewer()) {
    m_viewer = oldViewer;
    oldProtectedView.swap(m_protectedView);
    m_viewerReady = wasReady;
    // The retained page belongs to the old renderer generation, not new assistance work.
    return false;
  }
  ++m_navigationGeneration;
  getServices().get<WebEngineProfileService>()->revokeProtectedProfile(
      oldProtectedView->page.profile);
  delete oldViewer;
  delete oldProtectedView->page.profile;

  m_viewer->setZoomFactor(zoomFactor);
  m_viewer->setVisible(visible);
  m_splitter->setSizes(sizes);
  m_protectedView->splitterSizesOnReady = sizes;
  if (focused) {
    m_viewer->setFocus();
  }
  syncViewerFromBuffer(false);
  restorePositionState(position);
  return true;
}

// ============ setupPreviewHelper ============

void MarkdownViewWindow2::setupPreviewHelper() {
  Q_ASSERT(!m_previewHelper);
  m_previewHelper = new PreviewHelper(nullptr, this);
  connect(m_previewHelper, &PreviewHelper::graphPreviewRequested, this,
          [this](quint64 p_id, TimeStamp p_stamp, const QString &p_language,
                 const QString &p_source, qreal p_scale) {
            updateJobRenderContext();
            m_webJobs->previewGraph(p_id, p_stamp, p_language, p_source, p_scale);
          });
  connect(m_previewHelper, &PreviewHelper::mathPreviewRequested, this,
          [this](quint64 p_id, TimeStamp p_stamp, const QString &p_source, qreal p_scale) {
            updateJobRenderContext();
            m_webJobs->previewMath(p_id, p_stamp, p_source, p_scale);
          });
  connect(m_webJobs, &MarkdownWebJobController::graphPreviewDataReady, m_previewHelper,
          &PreviewHelper::handleGraphPreviewData);
  connect(m_webJobs, &MarkdownWebJobController::mathPreviewDataReady, m_previewHelper,
          &PreviewHelper::handleMathPreviewData);
  if (getBuffer().isEncrypted()) {
    m_previewHelper->setProtectedView(true);
  }

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &mdConfig = configMgr->getEditorConfig().getMarkdownEditorConfig();
  updatePreviewHelperFromConfig(mdConfig);
}

// ============ setupOutlineProvider ============

void MarkdownViewWindow2::setupOutlineProvider() {
  m_outlineProvider.reset(new OutlineProvider(nullptr));

  // When the outline heading is clicked, scroll the active view to that heading.
  connect(m_outlineProvider.data(), &OutlineProvider::headingClicked, this, [this](int p_idx) {
    m_pendingPersistentLine = -1;
    switch (m_mode) {
    case ViewWindowMode::Read:
      if (adapter()) {
        m_activeHistoryReplayId = 0;
        recordJumpOrigin();
        m_recordNextTopLineAsJump = true;
        adapter()->scrollToHeading(p_idx);
      }
      break;
    case ViewWindowMode::Edit:
      if (m_editor) {
        performExplicitJump([this, p_idx]() { m_editor->scrollToHeading(p_idx); });
      }
      break;
    default:
      break;
    }
  });

  connect(m_outlineProvider.data(), &OutlineProvider::moveRequested, this,
          [this](const OutlineMove &p_move) {
            const auto snapshot = outlineSourceSnapshot();
            if (snapshot.m_revision < 0) {
              return;
            }
            OutlineSourceEdit edit;
            edit.m_kind = OutlineSourceEdit::Kind::Move;
            edit.m_placement = p_move;
            edit.m_expectedRevision = snapshot.m_revision;
            edit.m_expectedFingerprint = snapshot.m_outline->navigationFingerprint();
            applyOutlineSourceEdit(edit, true);
          });
}

QSharedPointer<OutlineProvider> MarkdownViewWindow2::getOutlineProvider() const {
  return m_outlineProvider;
}

bool MarkdownViewWindow2::isCommentsSupported() const {
  return m_comments && m_comments->supported();
}

QSharedPointer<CommentProvider> MarkdownViewWindow2::getCommentProvider() const {
  return m_comments ? m_comments->provider() : nullptr;
}

void MarkdownViewWindow2::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  m_images.retarget(getBuffer());
  m_comments->retarget(p_newNodeId);
}

bool MarkdownViewWindow2::isOutlineSourceEditBusy() const { return m_applyingOutlineSourceEdit; }

bool MarkdownViewWindow2::outlineSourceWriterCurrent() const {
  const auto buffer = getBuffer();
  auto *buffers = getServices().get<BufferService>();
  if (!buffer.isValid() || buffer.isReadOnly() || !buffers || !m_editor ||
      m_mode != ViewWindowMode::Edit || !isEnabled() || !m_editor->isEnabled() ||
      m_editor->isReadOnly() || !m_sourceAvailable || !m_propagateEditorToBuffer ||
      m_switchingMode || m_rebindingBuffer || m_readerLifecycleClosing || m_nativeLocking ||
      m_removingHeadingSectionNumbers || isNoteConversionFrozen() ||
      buffers->isContentReplacementActive(buffer.id()) ||
      (buffer.isEncrypted() && buffers->isProtectedLocking())) {
    return false;
  }
  const auto lease = buffer.isEncrypted() ? buffer.acquireProtectedLease() : nullptr;
  if (buffer.isEncrypted() && !lease) {
    return false;
  }
  const QPointer<const MarkdownViewWindow2> guard(this);
  const auto generation = getBufferGeneration();
  const auto contentGeneration = m_outlineContentGeneration;
  const auto historyEpoch = m_outlineHistoryEpoch;
  const auto revision = m_editor->document()->revision();
  QString text;
  bool hasWriter = false;
  if (!buffers->captureActiveWriterContent(buffer.id(), &text, &hasWriter) || !hasWriter ||
      !guard || generation != getBufferGeneration() || !m_editor ||
      contentGeneration != m_outlineContentGeneration || historyEpoch != m_outlineHistoryEpoch ||
      revision != m_editor->document()->revision() || text != m_editor->getText()) {
    return false;
  }
  // Snapshot callbacks are external code: permissions may change while capturing.
  if (m_mode != ViewWindowMode::Edit || !isEnabled() || !m_editor->isEnabled() ||
      m_editor->isReadOnly() || buffer.isReadOnly() || !m_sourceAvailable ||
      !m_propagateEditorToBuffer || m_switchingMode || m_rebindingBuffer ||
      m_readerLifecycleClosing || m_nativeLocking || isNoteConversionFrozen() ||
      buffers->isContentReplacementActive(buffer.id()) ||
      (buffer.isEncrypted() && buffers->isProtectedLocking())) {
    return false;
  }
  if (buffer.getRevision() != m_lastKnownRevision) {
    VxCoreError error = VXCORE_OK;
    const auto raw = buffer.peekContentRaw(&error);
    const auto encoded = buffers->encodeContent(buffer.id(), text);
    if (error != VXCORE_OK || raw != QByteArrayView(encoded)) {
      return false;
    }
  }
  return true;
}

OutlineSourceSnapshot MarkdownViewWindow2::outlineSourceSnapshot() const {
  OutlineSourceSnapshot snapshot;
  snapshot.m_outline = m_outlineProvider->getOutline();
  snapshot.m_contentGeneration = m_outlineContentGeneration;
  if (!outlineSourceWriterCurrent() || m_applyingOutlineSourceEdit || m_pendingOutlineSourceEdit ||
      m_outlinePublishedRevision < 0 ||
      m_outlinePublishedGeneration != m_outlineContentGeneration ||
      m_editor->sourceEditState() != vte::VMarkdownEditor::SourceEditState::Settled ||
      !snapshot.m_outline ||
      snapshot.m_outline->m_headings.size() != m_editor->getHeadings().size()) {
    return snapshot;
  }
  const auto &headings = m_editor->getHeadings();
  const int length = m_editor->document()->characterCount() - 1;
  int previousEnd = -1;
  snapshot.m_headingPositions.reserve(headings.size());
  for (int i = 0; i < headings.size(); ++i) {
    const auto &heading = headings[i];
    const auto &published = snapshot.m_outline->m_headings[i];
    if (heading.m_level != published.m_level || heading.m_name != published.m_name ||
        heading.m_isPlaceholder != published.m_isPlaceholder ||
        (!heading.m_isPlaceholder &&
         (heading.m_startPos < 0 || heading.m_startPos < previousEnd ||
          heading.m_endPos <= heading.m_startPos || heading.m_endPos > length))) {
      snapshot.m_headingPositions.clear();
      return snapshot;
    }
    snapshot.m_headingPositions.append(heading.m_isPlaceholder ? -1 : heading.m_startPos);
    if (!heading.m_isPlaceholder)
      previousEnd = heading.m_endPos;
  }
  snapshot.m_revision = m_editor->document()->revision();
  return snapshot;
}

void MarkdownViewWindow2::publishReaderOutline() {
  auto outline = headingsToOutline(adapter()->getHeadings());
  outline->m_hasSectionNumber = adapter()->getHeadingsHaveSectionNumber();
  m_outlineProvider->setOutline(outline);
}

void MarkdownViewWindow2::publishSourceOutline() {
  if (m_mode != ViewWindowMode::Edit || !m_editor || !m_sourceAvailable || m_rebindingBuffer) {
    return;
  }
  const auto &headings = m_editor->getHeadings();
  auto outline = headingsToOutline(headings);
  outline->m_hasSectionNumber = m_editor->getHeadingsHaveSectionNumber();
  for (int i = 0; i < headings.size(); ++i) {
    outline->m_headings[i].m_reorderable = !headings[i].m_isPlaceholder &&
                                           headings[i].m_startPos >= 0 &&
                                           headings[i].m_endPos > headings[i].m_startPos;
    outline->m_headings[i].m_acceptsChildren = outline->m_headings[i].m_reorderable;
  }
  const auto &buffer = getBuffer();
  outline->m_reorderSupported = !m_editor->isReadOnly() && buffer.isValid() && !buffer.isReadOnly();
  m_outlineProvider->setOutline(outline);
  reconcileOutlineSourceEdit();
  emit outlineSourceChanged();
}

void MarkdownViewWindow2::invalidateOutlineSourceHistory() {
  ++m_outlineHistoryEpoch;
  if (m_pendingOutlineSourceEdit) {
    m_pendingOutlineSourceEdit->m_stale = true;
    m_pendingOutlineSourceEdit->m_pending = false;
    m_pendingOutlineSourceEdit.reset();
  }
}

void MarkdownViewWindow2::reconcileOutlineSourceEdit() {
  if (!m_pendingOutlineSourceEdit || m_applyingOutlineSourceEdit || !m_editor ||
      m_outlinePublishedGeneration != m_outlineContentGeneration ||
      m_editor->sourceEditState() != vte::VMarkdownEditor::SourceEditState::Settled) {
    return;
  }
  const auto receipt = m_pendingOutlineSourceEdit;
  const auto &levels =
      receipt->m_awaitingBefore ? receipt->m_beforeHeadingLevels : receipt->m_afterHeadingLevels;
  auto &positions = receipt->m_awaitingBefore ? receipt->m_beforeHeadingPositions
                                              : receipt->m_afterHeadingPositions;
  int realIndex = 0;
  bool matches = receipt->m_document == m_editor->document() &&
                 levels.size() == receipt->m_trackedHeadingStarts.size();
  for (const auto &heading : m_editor->getHeadings()) {
    if (heading.m_isPlaceholder) {
      continue;
    }
    if (!matches || realIndex >= levels.size() || heading.m_level != levels[realIndex] ||
        heading.m_startPos != receipt->m_trackedHeadingStarts[realIndex].position()) {
      matches = false;
      break;
    }
    ++realIndex;
  }
  matches = matches && realIndex == levels.size();
  if (matches) {
    receipt->m_contentGeneration = m_outlineContentGeneration;
    for (int i = 0; i < positions.size(); ++i) {
      positions[i] = receipt->m_trackedHeadingStarts[i].position();
    }
    // Joined numbering/formatting can add Qt undo steps without adding an undo group.
    if (receipt->m_awaitingBefore) {
      receipt->m_beforeUndoSteps = m_editor->document()->availableUndoSteps();
      receipt->m_redoSteps = m_editor->document()->availableRedoSteps();
    } else {
      receipt->m_afterUndoSteps = m_editor->document()->availableUndoSteps();
    }
  }
  receipt->m_stale = !matches;
  receipt->m_pending = false;
  m_pendingOutlineSourceEdit.reset();
}

QSharedPointer<OutlineSourceEditReceipt>
MarkdownViewWindow2::applyOutlineSourceEdit(const OutlineSourceEdit &p_edit, bool p_focus) {
  const auto snapshot = outlineSourceSnapshot();
  if (snapshot.m_revision < 0 || snapshot.m_revision != p_edit.m_expectedRevision ||
      snapshot.m_outline->navigationFingerprint() != p_edit.m_expectedFingerprint) {
    return {};
  }
  const auto buffer = getBuffer();
  const auto lease = buffer.isEncrypted() ? buffer.acquireProtectedLease() : nullptr;
  if (buffer.isEncrypted() && !lease) {
    return {};
  }
  const auto &placement = p_edit.m_placement;
  const auto &editorHeadings = m_editor->getHeadings();
  const auto isReal = [&editorHeadings](int p_index) {
    return p_index >= 0 && p_index < editorHeadings.size() &&
           !editorHeadings[p_index].m_isPlaceholder;
  };
  if ((p_edit.m_kind != OutlineSourceEdit::Kind::Insert &&
       !isReal(placement.m_sourceHeadingIndex)) ||
      (p_edit.m_kind == OutlineSourceEdit::Kind::Insert && placement.m_sourceHeadingIndex != -1) ||
      (placement.m_beforeHeadingIndex != -1 && !isReal(placement.m_beforeHeadingIndex)) ||
      (placement.m_parentHeadingIndex != -1 && !isReal(placement.m_parentHeadingIndex))) {
    return {};
  }
  if (p_edit.m_kind == OutlineSourceEdit::Kind::Rename &&
      editorHeadings[placement.m_sourceHeadingIndex].m_name == p_edit.m_topic) {
    return {};
  }
  auto *textEdit = m_editor->getTextEdit();
  auto *document = textEdit->document();
  if (!document->isUndoRedoEnabled()) {
    return {};
  }
  QVector<OutlineSectionEditor::HeadingBlockInfo> headings;
  QVector<int> order;
  headings.reserve(editorHeadings.size());
  order.reserve(editorHeadings.size() + 1);
  const auto receipt = QSharedPointer<OutlineSourceEditReceipt>::create();
  receipt->m_document = document;
  receipt->m_beforeUndoSteps = document->availableUndoSteps();
  receipt->m_beforeHeadingPositions.reserve(editorHeadings.size());
  receipt->m_beforeHeadingLevels.reserve(editorHeadings.size());
  receipt->m_beforeVisibleHeadings.reserve(editorHeadings.size());
  for (int i = 0; i < editorHeadings.size(); ++i) {
    const auto &heading = editorHeadings[i];
    OutlineSectionEditor::HeadingBlockInfo info;
    info.level = heading.m_level;
    info.startPos = heading.m_isPlaceholder ? -1 : heading.m_startPos;
    info.endPos = heading.m_isPlaceholder ? -1 : heading.m_endPos;
    headings.append(info);
    if (!heading.m_isPlaceholder) {
      order.append(i);
      receipt->m_beforeHeadingPositions.append(heading.m_startPos);
      receipt->m_beforeHeadingLevels.append(heading.m_level);
      receipt->m_beforeVisibleHeadings.append(true);
    }
  }
  int sourceEnd = placement.m_sourceHeadingIndex + 1;
  int levelDelta = 0;
  if (p_edit.m_kind == OutlineSourceEdit::Kind::Move) {
    while (sourceEnd < headings.size() &&
           headings[sourceEnd].level > headings[placement.m_sourceHeadingIndex].level) {
      ++sourceEnd;
    }
    if (placement.m_targetLevel < 1 || placement.m_targetLevel > 6 ||
        (placement.m_beforeHeadingIndex >= placement.m_sourceHeadingIndex &&
         placement.m_beforeHeadingIndex < sourceEnd) ||
        (placement.m_parentHeadingIndex >= placement.m_sourceHeadingIndex &&
         placement.m_parentHeadingIndex < sourceEnd)) {
      return {};
    }
    levelDelta = placement.m_targetLevel - headings[placement.m_sourceHeadingIndex].level;
    const int first = order.indexOf(placement.m_sourceHeadingIndex);
    int end = first + 1;
    while (end < order.size() && order[end] < sourceEnd) {
      ++end;
    }
    int destination = placement.m_beforeHeadingIndex < 0
                          ? order.size()
                          : order.indexOf(placement.m_beforeHeadingIndex);
    if (destination < first) {
      std::rotate(order.begin() + destination, order.begin() + first, order.begin() + end);
    } else {
      std::rotate(order.begin() + first, order.begin() + end, order.begin() + destination);
      destination -= end - first;
    }
    int parent = -1;
    for (int i = destination - 1; i >= 0; --i) {
      if (headings[order[i]].level < placement.m_targetLevel) {
        parent = order[i];
        break;
      }
    }
    if (parent != placement.m_parentHeadingIndex) {
      return {};
    }
  } else if (p_edit.m_kind == OutlineSourceEdit::Kind::Insert) {
    const int destination = placement.m_beforeHeadingIndex < 0
                                ? order.size()
                                : order.indexOf(placement.m_beforeHeadingIndex);
    order.insert(destination, headings.size());
  }
  receipt->m_afterHeadingPositions.resize(order.size());
  receipt->m_afterHeadingLevels.reserve(order.size());
  receipt->m_afterVisibleHeadings.fill(true, order.size());
  receipt->m_trackedHeadingStarts.reserve(order.size());
  for (const int index : order) {
    int level = index == headings.size() ? placement.m_targetLevel : headings[index].level;
    if (p_edit.m_kind == OutlineSourceEdit::Kind::Move && index >= placement.m_sourceHeadingIndex &&
        index < sourceEnd) {
      level += levelDelta;
    }
    if (level < 1 || level > 6) {
      return {};
    }
    receipt->m_afterHeadingLevels.append(level);
    receipt->m_trackedHeadingStarts.append(QTextCursor(document));
  }
  const auto weakReceipt = receipt.toWeakRef();
  const QPointer<MarkdownViewWindow2> self(this);
  const auto generation = getBufferGeneration();
  const auto epoch = m_outlineHistoryEpoch;
  const auto bufferId = buffer.id();
  receipt->m_undo = [self, weakReceipt, bufferId, generation, epoch]() {
    const auto locked = weakReceipt.toStrongRef();
    return self && locked &&
           self->replayOutlineSourceEdit(locked, true, bufferId, generation, epoch);
  };
  receipt->m_redo = [self, weakReceipt, bufferId, generation, epoch]() {
    const auto locked = weakReceipt.toStrongRef();
    return self && locked &&
           self->replayOutlineSourceEdit(locked, false, bufferId, generation, epoch);
  };
  const QTextCursor cursor = textEdit->textCursor();
  const auto &selection = textEdit->getSelection();
  const bool overridden = selection.isValid() &&
                          (!cursor.hasSelection() || cursor.selectionStart() != selection.start() ||
                           cursor.selectionEnd() != selection.end());
  const int selectionStart = overridden ? selection.start() : -1;
  const int selectionEnd = overridden ? selection.end() : -1;
  const int scroll = textEdit->verticalScrollBar()->value();
  OutlineSectionEditor::HeadingEditResult result;
  QTextCursor restored(document);
  {
    QScopedValueRollback<bool> applying(m_applyingOutlineSourceEdit, true);
    if (!outlineSourceWriterCurrent() || document->revision() != p_edit.m_expectedRevision) {
      return {};
    }
    // Adopt the validated cache revision before changing this live writer. A later
    // replay must not mistake that already-observed revision for an external edit.
    m_lastKnownRevision = buffer.getRevision();
    getServices().get<BufferService>()->registerActiveWriter(
        bufferId, reinterpret_cast<quintptr>(this), [this]() { return getLatestContent(); });
    // Install before any document signal; the controller also enters its pending scope first.
    m_pendingOutlineSourceEdit = receipt;
    switch (p_edit.m_kind) {
    case OutlineSourceEdit::Kind::Move: {
      const auto moved = OutlineSectionEditor::reorderHeadingBlock(
          document, headings, placement.m_sourceHeadingIndex, placement.m_beforeHeadingIndex,
          placement.m_targetLevel, cursor.position(), cursor.anchor(), selectionStart, selectionEnd,
          OutlineSectionEditor::Syntax::Markdown, &result.headingPositions);
      result.changed = moved.moved;
      result.cursorPosition = moved.cursorPosition;
      result.cursorAnchor = moved.cursorAnchor;
      result.selectionStart = moved.selectionStart;
      result.selectionEnd = moved.selectionEnd;
      break;
    }
    case OutlineSourceEdit::Kind::Rename:
      result = OutlineSectionEditor::renameHeading(
          document, headings, placement.m_sourceHeadingIndex, p_edit.m_topic, cursor.position(),
          cursor.anchor(), selectionStart, selectionEnd);
      break;
    case OutlineSourceEdit::Kind::Insert:
      result = OutlineSectionEditor::insertHeading(
          document, headings, placement.m_beforeHeadingIndex, placement.m_parentHeadingIndex,
          placement.m_targetLevel, p_edit.m_topic, cursor.position(), cursor.anchor(),
          selectionStart, selectionEnd);
      break;
    }
    if (!result.changed) {
      m_pendingOutlineSourceEdit.reset();
      return {};
    }
    for (int i = 0; i < order.size(); ++i) {
      const int position = result.headingPositions[order[i]];
      receipt->m_afterHeadingPositions[i] = position;
      receipt->m_trackedHeadingStarts[i].setPosition(position);
      receipt->m_trackedHeadingStarts[i].setKeepPositionOnInsert(true);
    }
    receipt->m_afterUndoSteps = document->availableUndoSteps();
    restored.setPosition(result.cursorAnchor);
    restored.setPosition(result.cursorPosition, QTextCursor::KeepAnchor);
    textEdit->setTextCursor(restored);
    if (result.selectionStart >= 0 && result.selectionEnd > result.selectionStart) {
      textEdit->setOverriddenSelection(result.selectionStart, result.selectionEnd);
    }
    textEdit->verticalScrollBar()->setValue(scroll);
  }
  reconcileOutlineSourceEdit();
  emit outlineSourceChanged();
  if (p_focus && self) {
    focusEditor();
  }
  return receipt;
}

bool MarkdownViewWindow2::replayOutlineSourceEdit(
    const QSharedPointer<OutlineSourceEditReceipt> &p_receipt, bool p_undo,
    const QString &p_bufferId, quint64 p_bufferGeneration, quint64 p_historyEpoch) {
  if (m_applyingOutlineSourceEdit || !m_editor || getBuffer().id() != p_bufferId ||
      getBufferGeneration() != p_bufferGeneration || m_outlineHistoryEpoch != p_historyEpoch ||
      p_receipt->m_document != m_editor->document() || p_receipt->m_awaitingBefore == p_undo ||
      (m_pendingOutlineSourceEdit && m_pendingOutlineSourceEdit != p_receipt) ||
      !outlineSourceWriterCurrent()) {
    return false;
  }
  const auto state = m_editor->sourceEditState();
  if (state == vte::VMarkdownEditor::SourceEditState::ApplyingJoined ||
      state == vte::VMarkdownEditor::SourceEditState::ApplyingSeparate) {
    return false;
  }
  const auto buffer = getBuffer();
  const auto lease = buffer.isEncrypted() ? buffer.acquireProtectedLease() : nullptr;
  if (buffer.isEncrypted() && !lease) {
    return false;
  }
  auto *textEdit = m_editor->getTextEdit();
  auto *document = textEdit->document();
  if (!document->isUndoRedoEnabled() ||
      document->availableUndoSteps() !=
          (p_undo ? p_receipt->m_afterUndoSteps : p_receipt->m_beforeUndoSteps) ||
      (p_undo ? !document->isUndoAvailable()
              : !document->isRedoAvailable() ||
                    document->availableRedoSteps() != p_receipt->m_redoSteps)) {
    return false;
  }
  const auto &positions =
      p_undo ? p_receipt->m_beforeHeadingPositions : p_receipt->m_afterHeadingPositions;
  while (p_receipt->m_trackedHeadingStarts.size() < positions.size()) {
    p_receipt->m_trackedHeadingStarts.append(QTextCursor(document));
  }
  p_receipt->m_trackedHeadingStarts.resize(positions.size());
  QTextCursor cursor = textEdit->textCursor();
  QTextCursor selection(document);
  const auto &selected = textEdit->getSelection();
  const bool overridden = selected.isValid() &&
                          (!cursor.hasSelection() || cursor.selectionStart() != selected.start() ||
                           cursor.selectionEnd() != selected.end());
  if (overridden) {
    selection.setPosition(selected.start());
    selection.setPosition(selected.end(), QTextCursor::KeepAnchor);
  }
  const int scroll = textEdit->verticalScrollBar()->value();
  {
    QScopedValueRollback<bool> applying(m_applyingOutlineSourceEdit, true);
    m_lastKnownRevision = buffer.getRevision();
    getServices().get<BufferService>()->registerActiveWriter(
        p_bufferId, reinterpret_cast<quintptr>(this), [this]() { return getLatestContent(); });
    p_receipt->m_pending = true;
    p_receipt->m_stale = false;
    p_receipt->m_awaitingBefore = p_undo;
    m_pendingOutlineSourceEdit = p_receipt;
    if (p_undo) {
      document->undo();
      p_receipt->m_redoSteps = document->availableRedoSteps();
    } else {
      document->redo();
    }
    for (int i = 0; i < positions.size(); ++i) {
      p_receipt->m_trackedHeadingStarts[i].setPosition(positions[i]);
      p_receipt->m_trackedHeadingStarts[i].setKeepPositionOnInsert(true);
    }
    textEdit->setTextCursor(cursor);
    if (overridden && selection.hasSelection()) {
      textEdit->setOverriddenSelection(selection.selectionStart(), selection.selectionEnd());
    }
    textEdit->verticalScrollBar()->setValue(scroll);
  }
  reconcileOutlineSourceEdit();
  emit outlineSourceChanged();
  return true;
}

template <class T>
QSharedPointer<Outline> MarkdownViewWindow2::headingsToOutline(const QVector<T> &p_headings) {
  auto outline = QSharedPointer<Outline>::create();
  if (!p_headings.isEmpty()) {
    outline->m_headings.reserve(p_headings.size());
    for (const auto &heading : p_headings) {
      outline->m_headings.push_back(Outline::Heading(heading.m_name, heading.m_level));
      outline->m_headings.last().m_isPlaceholder = heading.m_isPlaceholder;
    }
  }

  return outline;
}

// ============ connectEditorSignals ============

namespace {
constexpr qint64 c_maxOverlayImageBytes = 32 * 1024 * 1024;

QColor parseCssOverlayColor(const QString &p_css) {
  const QString trimmed = p_css.trimmed();
  if (trimmed.isEmpty() ||
      trimmed.compare(QLatin1String("transparent"), Qt::CaseInsensitive) == 0) {
    return QColor();
  }
  static const QRegularExpression rgbaRe(
      QStringLiteral("^rgba?\\(\\s*(\\d{1,3})\\s*,\\s*(\\d{1,3})\\s*,\\s*(\\d{1,3})(?:\\s*,\\s*([0-"
                     "9.]+))?\\s*\\)$"),
      QRegularExpression::CaseInsensitiveOption);
  const auto match = rgbaRe.match(trimmed);
  if (match.hasMatch()) {
    const int r = qBound(0, match.captured(1).toInt(), 255);
    const int g = qBound(0, match.captured(2).toInt(), 255);
    const int b = qBound(0, match.captured(3).toInt(), 255);
    int a = 255;
    if (!match.captured(4).isEmpty()) {
      a = qBound(0, qRound(match.captured(4).toDouble() * 255.0), 255);
    }
    return a > 0 ? QColor(r, g, b, a) : QColor();
  }
  const QColor color(trimmed);
  return color.isValid() && color.alpha() > 0 ? color : QColor();
}

} // namespace

void MarkdownViewWindow2::requestImageView(const QString &p_url, const QString &p_background,
                                           bool p_fromReader) {
  if (p_url.isEmpty() || !m_sourceAvailable || m_rebindingBuffer || m_readerLifecycleClosing ||
      m_nativeLocking || !isEnabled() || !isVisible()) {
    return;
  }
  if (p_fromReader) {
    // A modal overlay already covers the splitter; ignore delayed reader callbacks.
    if (m_imageOverlay && m_imageOverlay->isVisible()) {
      return;
    }
    const bool readerVisible =
        m_viewer && m_viewer->isVisible() &&
        (m_mode == ViewWindowMode::Read ||
         (m_mode == ViewWindowMode::Edit &&
          m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview));
    if (!readerVisible) {
      return;
    }
  } else if (m_mode != ViewWindowMode::Edit || !m_editor || !m_editor->isVisible()) {
    return;
  }

  closeImageOverlay();

  const bool encrypted = getBuffer().isEncrypted();
  const auto lease = encrypted ? getBuffer().acquireProtectedLease() : nullptr;
  if (encrypted) {
    if (!lease || !lease->isCurrent()) {
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    if (p_fromReader && (!m_protectedView || !m_protectedView->page.isAuthorized ||
                         !m_protectedView->page.isAuthorized())) {
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
  }

  auto *focus = QApplication::focusWidget();
  if (focus && (focus == this || isAncestorOf(focus))) {
    m_imageOriginalFocus = focus;
  } else if (p_fromReader && m_viewer) {
    m_imageOriginalFocus = m_viewer;
  } else if (m_mode == ViewWindowMode::Edit && m_editor) {
    m_imageOriginalFocus = m_editor->getTextEdit();
  } else if (m_viewer) {
    m_imageOriginalFocus = m_viewer;
  }

  const QColor bgColor = parseCssOverlayColor(p_background);

  // 1. Data URI (inline images, protected editor bytes, rasterized/serialized SVG diagrams).
  if (p_url.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
    QByteArray bytes;
    if (!ImageUtils::decodeImageUrl(p_url, bytes)) {
      bytes.fill('\0');
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    if (encrypted && !lease->isCurrent()) {
      bytes.fill('\0');
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    showImageOverlayData(bytes, QByteArray(), bgColor);
    bytes.fill('\0');
    return;
  }

  const QUrl url(p_url);

  // 2. Protected reader resource (vxnote://<token>/files/<base64url>).
  if (encrypted) {
    static const QRegularExpression filesRe(QStringLiteral("^/files/([A-Za-z0-9_-]{1,8192})$"));
    const QString path = url.path(QUrl::FullyEncoded);
    const auto match = filesRe.match(path);
    if (!m_protectedView || !url.isValid() || url.scheme() != QLatin1String("vxnote") ||
        url.host() != m_protectedView->page.token || !url.userInfo().isEmpty() ||
        url.port() != -1 || url.hasQuery() || url.hasFragment() || !match.hasMatch()) {
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    const QByteArray decoded = QByteArray::fromBase64(match.captured(1).toLatin1(),
                                                      QByteArray::Base64UrlEncoding |
                                                          QByteArray::AbortOnBase64DecodingErrors);
    const QString source = QString::fromUtf8(decoded);
    const QUrl relative(source, QUrl::StrictMode);
    if (decoded.isEmpty() || source.toUtf8() != decoded || !relative.isValid() ||
        !relative.isRelative() || relative.hasQuery() || relative.hasFragment() ||
        !relative.authority().isEmpty() || relative.path().startsWith(QLatin1Char('/')) ||
        relative.path().contains(QChar(92)) || relative.path().contains(QChar::Null)) {
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    const QString local = QDir::cleanPath(relative.path(QUrl::FullyDecoded));
    if (local.isEmpty() || QDir::isAbsolutePath(local) || local == QLatin1String("..") ||
        local.startsWith(QLatin1String("../")) || local.contains(QLatin1Char(':')) ||
        local.contains(QChar(92)) || local.contains(QChar::Null)) {
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    const QString base = QFileInfo(getBuffer().nodeId().relativePath).path();
    const QString resource = QDir::cleanPath(QDir(base).filePath(local));
    VxCoreError error = VXCORE_OK;
    QByteArray input = getBuffer().readResource(resource, &error);
    if (error != VXCORE_OK || !lease->isCurrent()) {
      input.fill('\0');
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    showImageOverlayData(input, QByteArray(), bgColor);
    input.fill('\0');
    return;
  }

  // 3. Ordinary local file.
  if (url.isLocalFile()) {
    QByteArray data;
    if (!ImageUtils::readImageFile(url.toLocalFile(), data)) {
      data.fill('\0');
      showMessage(tr("This image is blocked or unavailable"));
      return;
    }
    showImageOverlayData(data, QByteArray(), bgColor);
    data.fill('\0');
    return;
  }

  // 4. Ordinary remote HTTP(S) image (cancellable, size-bounded, timed out).
  if (url.isValid() && (url.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0 ||
                        url.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0)) {
    if (!m_imageNetwork) {
      m_imageNetwork = new QNetworkAccessManager(this);
    }
    if (!m_imageReplyTimer) {
      m_imageReplyTimer = new QTimer(this);
      m_imageReplyTimer->setSingleShot(true);
      connect(m_imageReplyTimer, &QTimer::timeout, this, [this]() {
        if (m_imageReply) {
          m_imageReply->abort();
        }
      });
    }
    constexpr int c_imageTimeoutMs = 15000;
    const auto generation = ++m_imageOverlayGeneration;
    const QString readerDocGen =
        (p_fromReader && adapter()) ? adapter()->documentGeneration() : QString();
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(c_imageTimeoutMs);
    QNetworkReply *reply = m_imageNetwork->get(request);
    reply->setReadBufferSize(64 * 1024);
    m_imageReply = reply;
    qApp->installEventFilter(this);
    m_imageReplyTimer->start(c_imageTimeoutMs);
    struct Download {
      ~Download() { bytes.fill('\0'); }
      QByteArray bytes;
      bool rejected = false;
    };
    const auto download = std::make_shared<Download>();
    const auto receive = [reply, download]() {
      if (download->rejected || reply->error() != QNetworkReply::NoError) {
        return;
      }
      const auto length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
      const auto originalLength =
          reply->attribute(QNetworkRequest::OriginalContentLengthAttribute).toLongLong();
      const auto available = reply->bytesAvailable();
      if (length > c_maxOverlayImageBytes || originalLength > c_maxOverlayImageBytes ||
          available > c_maxOverlayImageBytes - download->bytes.size()) {
        download->rejected = true;
        download->bytes.fill('\0');
        if (!reply->isFinished()) {
          reply->abort();
        }
        return;
      }
      if (available > 0) {
        const auto previousSize = download->bytes.size();
        download->bytes.resize(previousSize + available);
        const auto received = reply->read(download->bytes.data() + previousSize, available);
        if (received < 0) {
          download->rejected = true;
          download->bytes.fill('\0');
          if (!reply->isFinished()) {
            reply->abort();
          }
          return;
        }
        download->bytes.resize(previousSize + received);
      }
    };
    connect(reply, &QNetworkReply::metaDataChanged, this, receive);
    connect(reply, &QNetworkReply::readyRead, this, receive);
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, download, receive, generation, bgColor, p_fromReader, readerDocGen]() {
              receive();
              if (m_imageReply == reply) {
                m_imageReply.clear();
                if (m_imageReplyTimer) {
                  m_imageReplyTimer->stop();
                }
                if (!m_presentationRequested) {
                  qApp->removeEventFilter(this);
                }
              }
              const auto status =
                  reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
              const bool valid = !download->rejected && reply->error() == QNetworkReply::NoError &&
                                 status >= 200 && status < 300 && !download->bytes.isEmpty();
              disconnect(reply, nullptr, this, nullptr);
              reply->deleteLater();
              if (generation != m_imageOverlayGeneration || !m_sourceAvailable ||
                  m_rebindingBuffer || m_readerLifecycleClosing || !isEnabled() || !isVisible()) {
                download->bytes.fill('\0');
                return;
              }
              if (p_fromReader &&
                  (!adapter() || !adapter()->isDocumentReady() ||
                   adapter()->documentGeneration() != readerDocGen || !readerDocumentCurrent())) {
                download->bytes.fill('\0');
                return;
              }
              if (!valid) {
                download->bytes.fill('\0');
                showMessage(tr("This image is blocked or unavailable"));
                return;
              }
              showImageOverlayData(download->bytes, QByteArray(), bgColor);
              download->bytes.fill('\0');
            });
    return;
  }

  showMessage(tr("This image is blocked or unavailable"));
}

void MarkdownViewWindow2::showImageOverlayData(const QByteArray &p_data, const QByteArray &p_format,
                                               const QColor &p_background) {
  if (!m_imageOverlay) {
    m_imageOverlay = new ImageViewer(getServices(), this, ImageViewer::Mode::Overlay);
    m_imageOverlay->setObjectName(QStringLiteral("markdownImageViewer"));
    connect(m_imageOverlay, &ImageViewer::closeRequested, this,
            [this]() { closeImageOverlay(true); });
  }
  updateImageOverlayGeometry();
  if (!m_imageOverlay->setImageData(p_data, p_format, p_background)) {
    m_imageOriginalFocus.clear();
    delete m_imageOverlay;
    m_imageOverlay.clear();
    showMessage(tr("This image is blocked or unavailable"));
    return;
  }
  m_imageOverlay->show();
  m_imageOverlay->raise();
  m_imageOverlay->setFocus();
}

void MarkdownViewWindow2::updateImageOverlayGeometry() {
  if (m_imageOverlay && m_splitter) {
    m_imageOverlay->setGeometry(QRect(m_splitter->mapTo(this, QPoint(0, 0)), m_splitter->size()));
  }
}

void MarkdownViewWindow2::closeImageOverlay(bool p_restoreFocus) {
  ++m_imageOverlayGeneration;
  if (adapter()) {
    adapter()->invalidateImageView();
  }
  if (m_imageReplyTimer) {
    m_imageReplyTimer->stop();
  }
  if (auto reply = std::exchange(m_imageReply, {})) {
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    if (!m_presentationRequested) {
      qApp->removeEventFilter(this);
    }
  }
  const auto focus = m_imageOriginalFocus;
  m_imageOriginalFocus.clear();
  if (auto overlay = std::exchange(m_imageOverlay, {})) {
    overlay->setImage(QImage());
    overlay->hide();
    overlay->deleteLater();
  }
  if (p_restoreFocus && isVisible() && isEnabled()) {
    if (focus && focus->isVisible()) {
      focus->setFocus(Qt::OtherFocusReason);
    } else {
      focusEditor();
    }
  }
}

void MarkdownViewWindow2::connectEditorSignals() {
  m_comments->connectEditor();
  registerNoteLinkHistory();
  connect(m_editor->document(), &QTextDocument::undoCommandAdded, this, [this]() {
    ++m_noteLinkEditSerial;
    scheduleNoteLinkHistory();
  });
  connect(m_editor, &MarkdownEditor::imageViewRequested, this,
          [this](const QString &p_url) { requestImageView(p_url, QString(), false); });
  // Focus forwarding.
  connect(m_editor, &vte::VTextEditor::focusIn, this, [this]() { emit focused(this); });
  m_outlineDocumentCharacters = m_editor->document()->characterCount();
  m_outlineDocumentReset = false;

  connect(m_editor->document(), &QTextDocument::contentsChange, this,
          [this](int p_position, int p_removed, int p_added) {
            auto *document = m_editor->document();
            const int characters = document->characterCount();
            const int previousCharacters = m_outlineDocumentCharacters;
            const bool reset = p_position == 0 && p_added == 0 &&
                               p_removed > previousCharacters - 1 && characters == 1;
            // Qt's whole-document formatting notification includes the terminal character;
            // a source replacement through a cursor does not. Match the normalizer's filter.
            const bool formatOnly = !reset && !m_outlineDocumentReset && p_position == 0 &&
                                    p_removed == p_added && p_removed == previousCharacters &&
                                    p_added == characters;
            m_outlineDocumentCharacters = characters;
            if ((p_removed == 0 && p_added == 0) || formatOnly ||
                (!document->isUndoRedoEnabled() && p_position == 0 && p_removed == 0 &&
                 p_added == 1 && characters == 1)) {
              return;
            }
            m_outlineDocumentReset = reset && !document->isUndoRedoEnabled();
            if (reset && previousCharacters == 1) {
              return;
            }
            m_comments->sourceChanged(p_position, p_removed, p_added);
            ++m_outlineContentGeneration;
            m_pendingSourcePosition = {};
            scheduleNoteLinkHistory();
            const auto state = m_editor->sourceEditState();
            using State = vte::VMarkdownEditor::SourceEditState;
            const bool joined = m_pendingOutlineSourceEdit && state == State::ApplyingJoined;
            if (state == State::ApplyingSeparate || (!m_applyingOutlineSourceEdit && !joined)) {
              invalidateOutlineSourceHistory();
            }
            emit outlineSourceChanged();
          });
  connect(m_editor->document(), &QTextDocument::contentsChanged, this, [this]() {
    if (m_outlinePublishedGeneration == m_outlineContentGeneration &&
        m_outlinePublishedRevision >= 0) {
      // Formatting revisions do not retire a binding to unchanged source text.
      m_outlinePublishedRevision = m_editor->document()->revision();
    }
    if (m_pendingOutlineSourceEdit &&
        m_editor->sourceEditState() == vte::VMarkdownEditor::SourceEditState::ApplyingJoined) {
      if (m_pendingOutlineSourceEdit->m_awaitingBefore) {
        m_pendingOutlineSourceEdit->m_beforeUndoSteps = m_editor->document()->availableUndoSteps();
      } else {
        m_pendingOutlineSourceEdit->m_afterUndoSteps = m_editor->document()->availableUndoSteps();
      }
    }
    emit outlineSourceChanged();
  });

  // Content change -> auto-save dirty flag.
  connect(m_editor->getTextEdit(), &vte::VTextEdit::contentsChanged, this, [this]() {
    if (!m_applyingTaskToggle && m_renderUsesEditor &&
        m_editor->getHighlighter()->documentGeneration() != m_renderEditorGeneration) {
      invalidateNativeRender();
    }
    if (m_propagateEditorToBuffer && m_sourceAvailable && !m_rebindingBuffer) {
      onEditorContentsChanged();
    }
  });

  connect(m_editor, &MarkdownEditor::headingsChanged, this, [this]() {
    if (!m_sourceAvailable || m_rebindingBuffer) {
      return;
    }
    m_outlinePublishedGeneration = m_outlineContentGeneration;
    m_outlinePublishedRevision = m_editor->document()->revision();
    publishSourceOutline();
    if (!m_pendingAnchor.isEmpty() && !isReadMode()) {
      const QString anchor = m_pendingAnchor;
      m_pendingAnchor.clear();
      handleAnchorJump(anchor);
    }
  });
  connect(m_editor, &vte::VMarkdownEditor::sourceEditStateChanged, this, [this]() {
    // headingsChanged runs inside the normalizer's publication. Only its later
    // acknowledgement can settle the receipt; idle flags alone are insufficient.
    reconcileOutlineSourceEdit();
    emit outlineSourceChanged();
  });
  connect(m_editor, &MarkdownEditor::currentHeadingChanged, this, [this]() {
    if (!isReadMode() && m_sourceAvailable && !m_rebindingBuffer) {
      m_outlineProvider->setCurrentHeadingIndex(m_editor->getCurrentHeadingIndex());
    }
  });

  // Snippet apply from context menu / shortcut.
  connect(m_editor, &MarkdownEditor::applySnippetRequested, this,
          QOverload<>::of(&MarkdownViewWindow2::applySnippet));

  // Track newly inserted images for obsolete-image cleanup.
  connect(m_editor, &MarkdownEditor::imageInserted, this,
          [this](const QString &, const QString &p_url) { m_images.track(p_url); });

  connect(m_editor, &MarkdownEditor::createdLinkInserted, this,
          &ViewWindow2::previewCreatedLinkTarget);

  // Self-file anchor link resolution.
  connect(m_editor, &MarkdownEditor::openFileRequested, this,
          [this](const QString &p_filePath, bool p_fromContextMenu) {
            handleOpenFileRequest(p_filePath, p_fromContextMenu);
          });
}

void MarkdownViewWindow2::handleOpenFileRequest(const QString &p_filePath, bool p_fromContextMenu) {
  if (!m_sourceAvailable || m_rebindingBuffer || !isEnabled()) {
    return;
  }
  if (p_filePath.startsWith(QLatin1Char('#'))) {
    handleAnchorJump(p_filePath.mid(1));
    return;
  }

  // Binding lookup precedes all URL/path conversion and old-path existence checks.
  if (m_noteLinkController->openRegisteredLink(getBuffer(), p_filePath,
                                               getLinkOpenSettings(p_fromContextMenu))) {
    return;
  }
  // External links (http/https/ftp/mailto) are opened by the system. This is the
  // single policy sink shared by edit-mode (direct click, context-menu "Open Link")
  // and read-mode navigation, so the security prompt lives in one place.
  const QUrl url(p_filePath);
  const auto scheme = url.scheme();
  if (getBuffer().isEncrypted()) {
    if ((!scheme.isEmpty() && scheme != QStringLiteral("http") &&
         scheme != QStringLiteral("https")) ||
        p_filePath.startsWith(QLatin1Char('/')) || p_filePath.startsWith(QLatin1Char('\\'))) {
      return;
    }
  }
  if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https") ||
      scheme == QStringLiteral("ftp") || scheme == QStringLiteral("mailto")) {
    const QPointer<MarkdownViewWindow2> guard(this);
    const auto generation = getBufferGeneration();
    const auto confirmation =
        ExternalLinkConfirmation::ask(url, getServices().get<ConfigMgr2>(), this);
    if (!guard || generation != getBufferGeneration() || m_rebindingBuffer) {
      return;
    }
    if (confirmation.accept()) {
      QDesktopServices::openUrl(url);
    }
    return;
  }

  auto result = splitUrlFragment(p_filePath);
  if (url.isLocalFile()) {
    result.path = url.toLocalFile();
    result.fragment = url.fragment(QUrl::FullyDecoded);
  } else if (url.isRelative()) {
    result.path = url.path(QUrl::FullyDecoded);
  }
  if (result.path.isEmpty()) {
    return;
  }

  QString basePath = getBuffer().getResourceBasePath();
  if (basePath.isEmpty() && QDir::isRelativePath(result.path)) {
    return;
  }
  const QString absPath = QDir::isAbsolutePath(result.path)
                              ? result.path
                              : QDir(basePath).absoluteFilePath(result.path);
  if (!QFileInfo::exists(absPath)) {
    qWarning() << "Cross-file link target not found:" << absPath;
    return;
  }

  auto *nbSvc = getServices().get<NotebookCoreService>();
  if (!nbSvc) {
    return;
  }
  QJsonObject resolved = nbSvc->resolvePathToNotebook(absPath);
  if (resolved.isEmpty()) {
    if (getBuffer().isEncrypted()) {
      showMessage(tr("Protected note links can open only indexed notebook notes"));
      return;
    }
    qWarning() << "File not in any notebook:" << absPath;
    WidgetUtils::openUrlByDesktop(QUrl::fromLocalFile(absPath), getServices().get<ConfigMgr2>(),
                                  this);
    return;
  }

  NodeIdentifier nodeId;
  nodeId.notebookId = resolved[QLatin1String(vxcore::kJsonKeyNotebookId)].toString();
  nodeId.relativePath = resolved[QStringLiteral("relativePath")].toString();

  if (getBuffer().isEncrypted() &&
      nbSvc->getFileInfo(nodeId.notebookId, nodeId.relativePath).isEmpty()) {
    showMessage(tr("Protected note links can open only indexed notebook notes"));
    return;
  }
  auto settings = getLinkOpenSettings(p_fromContextMenu);
  settings.m_anchor = result.fragment;
  auto *bufSvc = getServices().get<BufferService>();
  if (bufSvc) {
    bufSvc->openBuffer(nodeId, settings);
  }
}

void MarkdownViewWindow2::handleAnchorJump(const QString &p_anchor) {
  if (!m_editor || p_anchor.isEmpty()) {
    return;
  }
  const auto &headings = m_editor->getHeadings();
  for (int i = 0; i < headings.size(); ++i) {
    if (headings[i].m_anchor == p_anchor) {
      m_editor->scrollToHeading(i);
      return;
    }
  }
  qWarning() << "Anchor not found:" << p_anchor;
}

// ============ setMode / setModeInternal ============

void MarkdownViewWindow2::setMode(ViewWindowMode p_mode) {
  if (!m_rebindingBuffer) {
    setModeInternal(p_mode, true);
    return;
  }
  if (m_switchingMode) {
    return;
  }
  const QPointer<MarkdownViewWindow2> guard(this);
  const auto generation = getBufferGeneration();
  m_restoreReaderStatePending =
      p_mode == m_mode &&
      (p_mode == ViewWindowMode::Read ||
       m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview) &&
      !m_inactiveReaderState.m_splitterSizes.isEmpty();
  // This is a new document, not an Edit -> Read sync of the outgoing writer.
  m_mode = ViewWindowMode::Invalid;
  m_previousMode = ViewWindowMode::Invalid;
  setModeInternal(p_mode, true);
  if (!guard || generation != getBufferGeneration()) {
    return;
  }
  m_rebindingBuffer = false;
  registerNoteLinkHistory();
  QTimer::singleShot(0, this, &MarkdownViewWindow2::checkNoteLinksOnForeground);
  if (m_sourceAvailable) {
    m_nativeRender->setSuspended(false);
    updateNativeDocumentRetention();
    // Earlier mode setup installed the page but could not admit work while rebinding.
    if (isReadMode() || m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview) {
      syncViewerFromBuffer(false);
    }
    if (m_editor) {
      m_editor->setInplacePreviewEnabled(m_inplacePreviewEnabled);
    }
    m_images.bind(getBuffer());
    m_webJobs->setSuspended(false);
    refreshEditorWebJobs();
  } else {
    showMessage(tr("Unable to load note content"));
  }
  updateInactiveReaderTimer(true);
}

void MarkdownViewWindow2::fetchNavigationTargets(NavigationTargetsCallback p_callback) {
  const auto generation = ++m_navigationGeneration;
  if (!p_callback) {
    return;
  }
  const QPointer<MarkdownViewWindow2> self(this);
  const QPointer<MarkdownEditor> editor(m_editor);
  const QPointer<MarkdownViewer> viewer(m_viewer);
  const auto mode = m_mode;
  const auto editMode = m_editViewMode;
  const auto bufferGeneration = getBufferGeneration();
  const auto current = [self, editor, viewer, generation, bufferGeneration, mode, editMode]() {
    return self && self->getBufferGeneration() == bufferGeneration && self->m_sourceAvailable &&
           !self->m_rebindingBuffer && self->isVisible() && self->isEnabled() &&
           !self->m_switchingMode && self->m_navigationGeneration == generation &&
           self->m_mode == mode && self->m_editViewMode == editMode &&
           self->m_editor == editor.data() && self->m_viewer == viewer.data();
  };
  if (!current()) {
    p_callback({});
    return;
  }

  QVector<NavigationTarget> editorTargets;
  if (mode == ViewWindowMode::Edit && editor && editor->isVisible()) {
    editorTargets = editor->getNavigationTargets();
  }
  auto complete = [self, current, editorTargets = std::move(editorTargets),
                   p_callback =
                       std::move(p_callback)](QVector<NavigationTarget> p_targets) mutable {
    if (!current()) {
      p_callback({});
      return;
    }
    editorTargets.reserve(editorTargets.size() + p_targets.size());
    for (auto &target : p_targets) {
      editorTargets.append(std::move(target));
    }
    editorTargets.erase(std::remove_if(editorTargets.begin(), editorTargets.end(),
                                       [self](const NavigationTarget &p_target) {
                                         return !p_target.m_widget ||
                                                !p_target.m_widget->isVisible() ||
                                                !self->isAncestorOf(p_target.m_widget) ||
                                                p_target.m_rect.isEmpty() || !p_target.m_activate;
                                       }),
                        editorTargets.end());
    std::stable_sort(editorTargets.begin(), editorTargets.end(),
                     [self](const NavigationTarget &p_left, const NavigationTarget &p_right) {
                       const auto left = p_left.m_widget->mapTo(self, p_left.m_rect.topLeft());
                       const auto right = p_right.m_widget->mapTo(self, p_right.m_rect.topLeft());
                       return left.y() == right.y() ? left.x() < right.x() : left.y() < right.y();
                     });
    for (auto &target : editorTargets) {
      auto activate = std::move(target.m_activate);
      target.m_activate = [current, activate = std::move(activate)]() {
        if (current()) {
          activate();
        }
      };
    }
    p_callback(std::move(editorTargets));
  };
  if (viewer && viewer->isVisible() && m_viewerReady &&
      (mode == ViewWindowMode::Read ||
       (mode == ViewWindowMode::Edit &&
        editMode == MarkdownEditorConfig::EditViewMode::EditPreview))) {
    viewer->fetchNavigationTargets(std::move(complete));
  } else {
    complete({});
  }
}

static void syncEditorPositionFromReadMode(MarkdownEditor *p_editor, int p_lineNumber) {
  if (p_lineNumber < 0) {
    return;
  }

  // Keep the exact edit cursor and selection when the mapped source is already on screen.
  // The range also covers folded source represented by an in-place preview.
  const auto range = vte::TextEditUtils::visibleBlockRange(p_editor->getTextEdit());
  if (p_lineNumber < range.first || p_lineNumber > range.second) {
    p_editor->scrollToLine(p_lineNumber, false);
  }
}

void MarkdownViewWindow2::setModeInternal(ViewWindowMode p_mode, bool p_syncBuffer) {
  NoteOpenTrace perf("markdown.set_mode");
  qCInfo(lcPerfNoteOpen) << "[noteopen] span=" << NoteOpenTrace::currentContext().m_spanId
                         << "mode=" << int(p_mode) << "sync_buffer=" << p_syncBuffer;
  if (m_readerLifecycleClosing || m_applyingOutlineSourceEdit) {
    return;
  }
  const QPointer<MarkdownViewWindow2> guard(this);
  const auto generation = getBufferGeneration();
  closeImageOverlay();
  if (p_mode == m_mode) {
    if (isVisible() && m_readerResourcesSuspended) {
      resumeInactiveReader();
    }
    return;
  }

  // Reentrancy guard: processEvents() below can trigger signals that
  // re-enter this method. Skip if already switching.
  if (m_switchingMode) {
    return;
  }
  invalidateOutlineSourceHistory();
  emit outlineSourceChanged();
  if (m_protectedView) {
    m_protectedView->splitterSizesOnReady.clear();
  }
  if (!m_preparingPresentation) {
    setPresentationMode(false);
  }
  ++m_navigationGeneration;
  if (m_viewer) {
    m_viewer->invalidateNavigationTargets();
  }
  m_switchingMode = true;
  const auto retryTrim = qScopeGuard([guard]() {
    if (guard) {
      guard->scheduleReaderTrim();
    }
  });
  if (isReadMode()) {
    setDebugVisible(false);
  }
  updateEditSectionNumberOptions(false);

  m_outlineProvider->setReorderSupported(false);

  // When leaving Edit mode, sync editor content to buffer immediately
  // so the buffer has the latest content for the viewer to read.
  if (m_mode == ViewWindowMode::Edit && m_editor && p_syncBuffer && m_sourceAvailable) {
    auto *bufferService = getServices().get<BufferService>();
    if (bufferService && !bufferService->syncNow(getBuffer().id())) {
      m_switchingMode = false;
      updateEditSectionNumberOptions(true);
      showMessage(tr("Unable to read the editor content"));
      return;
    }
    // A delayed reader focus gain must not mistake our own sync for an external edit.
    m_lastKnownRevision = getBuffer().getRevision();
  }

  if (!m_rebindingBuffer && m_mode != ViewWindowMode::Invalid) {
    emit persistentViewStateRequested();
    if (!guard || generation != getBufferGeneration()) {
      return;
    }
  }
  m_pendingPersistentLine = -1;
  m_previousMode = m_mode;
  m_mode = p_mode;

  // Disable propagation during mode switch to avoid false dirty marking.
  m_propagateEditorToBuffer = false;

  const auto desiredEditViewMode = m_editor ? m_editViewMode
                                            : getServices()
                                                  .get<ConfigMgr2>()
                                                  ->getEditorConfig()
                                                  .getMarkdownEditorConfig()
                                                  .getEditViewMode();
  auto transition = MarkdownViewWindowController::computeModeTransition(
      static_cast<int>(m_previousMode), static_cast<int>(m_mode), desiredEditViewMode,
      m_editor != nullptr, m_viewer != nullptr, p_syncBuffer);

  // Diagnostics: the two preview pipelines (read-mode render and edit-mode
  // in-place preview) share one JS main thread, and their overlap is invisible
  // without a timestamp on each boundary. See
  // .kilo/plans/1788310000000-trace-edit-mode-preview-perf.md.
  qCDebug(lcPerfPreview) << "setModeInternal prevMode=" << static_cast<int>(m_previousMode)
                         << "mode=" << static_cast<int>(m_mode)
                         << "setupViewer=" << transition.needSetupViewer
                         << "setupEditor=" << transition.needSetupEditor
                         << "syncEditorFromBuffer=" << transition.syncEditorFromBuffer
                         << "syncViewerFromBuffer=" << transition.syncViewerFromBuffer
                         << "atMs=" << QDateTime::currentMSecsSinceEpoch();

  // An unavailable preview must not prevent editing the document.
  bool previewUnavailable = false;
  if (m_sourceAvailable && !m_readerResourcesSuspended && transition.needSetupViewer &&
      !setupViewer()) {
    if (m_mode == ViewWindowMode::Read && !m_rebindingBuffer) {
      m_mode = m_previousMode;
      m_propagateEditorToBuffer = m_mode == ViewWindowMode::Edit && m_editor;
      m_switchingMode = false;
      updateEditSectionNumberOptions(true);
      return;
    }
    previewUnavailable = true;
    transition.syncViewerFromBuffer = false;
  }
  if (transition.needSetupEditor) {
    setupTextEditor();
  }

  updateSectionNumberOptions();

  // Sync content from buffer to the target view.
  if (transition.syncEditorFromBuffer) {
    syncTextEditorFromBuffer(transition.syncPositionFromPrevMode);
  }
  if (transition.syncViewerFromBuffer ||
      (p_syncBuffer && m_mode == ViewWindowMode::Read && m_viewer && !m_viewerPageInitialized)) {
    syncViewerFromBuffer(transition.syncPositionFromPrevMode);
  }

  // The initial buffer read above lazily loaded the content and bumped the
  // vxcore revision past what ViewWindow2's constructor captured. Adopt it now,
  // before the show/focus/processEvents() sequence below delivers a focus event:
  // onFocusGained() would otherwise read the stale revision as an external
  // modification and re-sync -- a full viewer page reload that discards any
  // render pass already running in the page.
  if (transition.adoptInitialRevision) {
    m_lastKnownRevision = getBuffer().isValid() ? getBuffer().getRevision() : 0;
  }

  // Show/hide widgets and set focus.
  switch (m_mode) {
  case ViewWindowMode::Read:
    if (m_editor) {
      m_editor->hide();
      // Hide splitter handle to avoid visible border in readable-width mode.
      if (m_splitter->count() > 1) {
        m_splitter->handle(1)->setVisible(false);
      }
    }
    if (m_legacyImageBar) {
      m_legacyImageBar->hide();
    }
    clearHtmlToMarkdownPending();
    // Release the editor status row; Read only overlays transient messages.
    showMessage(QString());
    if (statusBar()) {
      statusBar()->hide();
    }
    setStatusBarFixed(false);
    if (m_viewer) {
      // QSplitter gives a hidden pane zero width and only lays it out after Show.
      // Don't make Chromium reflow the previous document at one CSS pixel first.
      if (m_viewer->isHidden() && m_splitter->isVisible()) {
        layout()->activate();
        m_viewer->setGeometry(m_splitter->contentsRect());
        // As in setVisible(), restore the page before Qt shows its rendering children.
        if (m_viewerReady && m_sourceAvailable && !m_rebindingBuffer && !m_nativeLocking &&
            !m_readerResourcesSuspended && !m_readerLifecycleClosing &&
            !m_viewer->page()->isVisible()) {
          m_viewer->page()->setVisible(true);
          if (!guard || generation != getBufferGeneration() || !m_viewer) {
            return;
          }
        }
      }
      m_viewer->setVisible(m_sourceAvailable && (!m_rebindingBuffer || m_viewerReady));
      m_viewer->setFocus();
    }
    break;

  case ViewWindowMode::Edit:
    // Find now targets the editor. Its next query must not leave the previous reader
    // matches behind when we reuse the DOM, even if the Find bar stays open.
    if (m_previousMode == ViewWindowMode::Read && adapter()) {
      adapter()->findText({}, FindOption::FindNone);
    }
    if (m_viewer && desiredEditViewMode == MarkdownEditorConfig::EditOnly) {
      // Keep the outgoing page at its reading width until hidden, not at a transient split.
      m_viewer->hide();
    }
    m_editor->setInplacePreviewEnabled(m_inplacePreviewEnabled);
    m_editor->setVisible(m_sourceAvailable);
    m_editor->setFocus();
    if (m_legacyImageBar) {
      m_legacyImageBar->show();
    }
    setEditViewMode(previewUnavailable ? MarkdownEditorConfig::EditViewMode::EditOnly
                                       : desiredEditViewMode);
    // Clear any transient message left over from Read mode (e.g. a hovered link
    // URL) so we don't carry it into Edit's editor status surface.
    showMessage(QString());
    setStatusBarFixed(true);
    if (statusBar()) {
      statusBar()->show();
    }
    break;

  default:
    Q_ASSERT(false);
    break;
  }

  // Let widgets show before scrolling (processEvents needed for geometry).
  perf.checkpoint("process_events_begin");
  QCoreApplication::processEvents();
  perf.checkpoint("process_events_done");
  if (!guard || generation != getBufferGeneration()) {
    return;
  }

  // Post-switch: sync buffer content to active view (content-only, no template reload).
  // Uses revision check to skip if already synced during initial setup.
  if (m_sourceAvailable && transition.syncBufferToActiveView) {
    auto bufferRevision = getBuffer().isValid() ? getBuffer().getRevision() : 0;
    switch (m_mode) {
    case ViewWindowMode::Read:
      if (m_viewer && !m_rebindingBuffer && !m_readerResourcesSuspended) {
        const bool returning = transition.syncPositionFromPrevMode && !transition.needSetupViewer;
        if (m_viewerBufferRevision != bufferRevision || (returning && !readerDocumentCurrent())) {
          const auto state = MarkdownEditorController::prepareBufferState(getBuffer());
          if (!state.valid) {
            break;
          }
          if (!returning || !reuseReaderForBuffer(state.content, state.revision)) {
            requestNativeRender(state.content,
                                transition.syncPositionFromPrevMode ? getEditLineNumber() : -1);
            m_viewerBufferRevision = state.revision;
            break;
          }
        }
        if (transition.syncPositionFromPrevMode) {
          adapter()->scrollToPosition(
              MarkdownViewerAdapter::Position(getEditLineNumber(), QString()));
          if (returning) {
            const auto heading = adapter()->getCurrentHeadingIndex();
            publishReaderOutline();
            if (!guard || generation != getBufferGeneration()) {
              return;
            }
            m_outlineProvider->setCurrentHeadingIndex(heading);
          }
        }
      }
      break;
    case ViewWindowMode::Edit:
      if (m_editor && m_textEditorBufferRevision != bufferRevision) {
        syncTextEditorFromBuffer(transition.syncPositionFromPrevMode);
      } else if (m_editor && transition.syncPositionFromPrevMode) {
        syncEditorPositionFromReadMode(m_editor, getReadLineNumber());
      }
      break;
    default:
      break;
    }
  }

  m_switchingMode = false;
  if (isVisible() && m_readerResourcesSuspended) {
    resumeInactiveReader();
  }
  if (previewUnavailable) {
    showMessage(isReadMode() ? tr("Unable to open preview")
                             : tr("Unable to open preview; the editor remains available"));
  }

  // Enable editor-to-buffer propagation now that initial sync is done.
  // This must happen after all sync calls to avoid marking the buffer dirty
  // from the initial content load.
  if (m_mode == ViewWindowMode::Edit && m_editor && m_sourceAvailable) {
    // Replay only after syncing the editor, still under the initial-load propagation guard.
    if (m_editorWebRefreshPending) {
      refreshEditorWebJobs();
    }
    m_propagateEditorToBuffer = true;

    // Republish the existing editor snapshot when returning from Read mode;
    // unchanged content does not necessarily emit headingsChanged again.
    publishSourceOutline();
  }

  updateEditSectionNumberOptions(true);
  m_comments->refresh();
  emit modeChanged();

  // Legacy image-folder check: deferred off this call stack, at most once per
  // bound document. Detection is itself a cmark parse, so it IS "after the markdown
  // parse"; a highlighter signal would only add latency without removing it.
  if (m_mode == ViewWindowMode::Edit) {
    scheduleLegacyImageCheck();
  }

  // Update find-and-replace replace-enabled state on mode switch.
  if (findAndReplaceWidgetVisible()) {
    setFindAndReplaceReplaceEnabled(m_sourceAvailable && !isReadMode());
  }
}

// ============ Sync Paths ============

// Path 1: Buffer -> Editor.
void MarkdownViewWindow2::syncTextEditorFromBuffer(bool p_syncPositionFromReadMode) {
  NoteOpenTrace perf("markdown.load_editor");
  if (!m_editor) {
    return;
  }

  updateEditSectionNumberOptions(false);
  const bool old = m_propagateEditorToBuffer;
  m_propagateEditorToBuffer = false;

  auto state = m_sourceAvailable ? MarkdownEditorController::prepareBufferState(getBuffer())
                                 : MarkdownEditorController::BufferState();
  perf.checkpoint("prepare_buffer_state_done");
  m_sourceAvailable = state.valid;
  if (m_sourceAvailable) {
    m_editor->setReadOnly(state.readOnly);
    if (getBuffer().isMemoryBacked()) {
      state.basePath = getBuffer().getResourceBasePath();
    }
    m_editor->setContentPath(state.basePath);
    m_editor->setBasePath(state.basePath);
    // Saving our own text may advance the buffer revision without changing the document.
    // Avoid resetting the cursor, selection and undo history in that case.
    const bool contentChanged =
        m_resetTextEditorForNewBuffer || m_editor->getText() != state.content;
    if (contentChanged) {
      perf.checkpoint("set_text_begin");
      m_editor->setText(state.content);
      perf.checkpoint("set_text_done");
    }
    if (m_resetTextEditorForNewBuffer) {
      auto *edit = m_editor->getTextEdit();
      edit->setTextCursor(QTextCursor(edit->document()));
      edit->verticalScrollBar()->setValue(0);
      edit->horizontalScrollBar()->setValue(0);
      TextViewWindowHelper::clearSearchHighlights(this);
    }
    m_editor->setModified(state.modified);

    if (p_syncPositionFromReadMode) {
      if (contentChanged) {
        m_editor->scrollToLine(getReadLineNumber(), false);
      } else {
        syncEditorPositionFromReadMode(m_editor, getReadLineNumber());
      }
    }
  } else {
    m_editor->setReadOnly(true);
    m_editor->setContentPath(QString());
    m_editor->setBasePath(QString());
    m_editor->setText(QString());
    m_editor->setModified(false);
  }

  if (m_resetTextEditorForNewBuffer) {
    m_editor->getTextEdit()->document()->clearUndoRedoStacks();
  }
  m_resetTextEditorForNewBuffer = false;
  m_textEditorBufferRevision = state.revision;
  m_propagateEditorToBuffer = old;
  updateEditSectionNumberOptions(true);
  m_comments->syncSource(state.content, state.modified);
}

void MarkdownViewWindow2::initializeViewerPage() {
  NoteOpenTrace perf("markdown.initialize_page");
  Q_ASSERT(m_viewer);
  invalidateNativeRender();
  m_viewerReady = false;
  m_viewerPageInitialized = true;
  m_viewerBufferRevision = -1;
  m_viewer->jobSession()->invalidate();
  adapter()->reset();
  m_viewer->jobSession()->setProperty("markdownJobBufferId", getBuffer().id());
  m_viewer->jobSession()->setProperty("markdownJobProtected", getBuffer().isEncrypted());
  m_webJobs->setPreferredSession(m_viewer->jobSession());
  auto *themeService = getServices().get<ThemeService>();
  adapter()->setSyntaxHighlightTheme(
      vte::SyntaxHighlighting::resolveTheme(themeService->getMarkdownEditorHighlightTheme(),
                                            qGray(themeService->getBaseBackground().rgb()) < 128));
  if (m_protectedView) {
    m_viewer->load(m_protectedView->page.url);
  } else {
    auto html = getServices().get<HtmlTemplateService>()->getMarkdownViewerTemplate();
    QUrl baseUrl = PathUtils::pathToUrl(getBuffer().resolvedPath());
    if (getBuffer().isMemoryBacked()) {
      const auto base = getBuffer().getResourceBasePath();
      if (base.isEmpty()) {
        // The shell needs a local origin to load its absolute file: scripts.
        // Its real template path is not a document resource base: an inert first
        // <base> prevents relative note URLs from probing that folder or cwd.
        auto *config = getServices().get<ConfigMgr2>();
        const auto &resource =
            config->getEditorConfig().getMarkdownEditorConfig().getViewerResource();
        baseUrl = PathUtils::pathToUrl(config->getFileFromConfigFolder(resource.m_template));
        static const QRegularExpression head(QStringLiteral("<head\\b[^>]*>"),
                                             QRegularExpression::CaseInsensitiveOption);
        const auto match = head.match(html);
        int insertion = match.hasMatch() ? match.capturedEnd() : 0;
        if (!match.hasMatch()) {
          // HTML may omit <head>; insert into its implicit head after the
          // doctype so the template keeps its standards-mode rendering.
          static const QRegularExpression doctype(QStringLiteral("^\\s*<!doctype\\b[^>]*>"),
                                                  QRegularExpression::CaseInsensitiveOption);
          const auto declaration = doctype.match(html);
          insertion = declaration.hasMatch() ? declaration.capturedEnd() : 0;
        }
        html.insert(insertion, QStringLiteral("\n<base href=\"about:blank\">"));
      } else {
        baseUrl = QUrl::fromLocalFile(base + QLatin1Char('/'));
      }
    }
    m_viewer->setHtml(html, baseUrl);
  }
}

void MarkdownViewWindow2::handleViewerReady() {
  if (!m_viewer || !m_sourceAvailable || !m_viewerPageInitialized || m_readerResourcesSuspended ||
      m_readerLifecycleClosing) {
    return;
  }
  m_viewerReady = true;
  applyReadableWidth();
  if (isReadMode()) {
    m_viewer->show();
  }
  if (m_mode == ViewWindowMode::Edit) {
    setEditViewMode(m_editViewMode);
  }
  if (m_protectedView && !m_protectedView->splitterSizesOnReady.isEmpty()) {
    // Live-preview readiness distributes panes; preserve a theme reload's ratio
    // afterward.
    m_splitter->setSizes(m_protectedView->splitterSizesOnReady);
    m_protectedView->splitterSizesOnReady.clear();
  }
  if (m_restoreReaderStatePending && !m_inactiveReaderState.m_splitterSizes.isEmpty()) {
    m_splitter->setSizes(m_inactiveReaderState.m_splitterSizes);
  }
  requestPresentationWhenReady();
}

void MarkdownViewWindow2::bindWarmViewerToBuffer() {
  Q_ASSERT(m_viewer && !m_protectedView);
  m_viewer->jobSession()->setProperty("markdownJobBufferId", getBuffer().id());
  m_viewer->jobSession()->setProperty("markdownJobProtected", false);
  auto *themeService = getServices().get<ThemeService>();
  adapter()->setSyntaxHighlightTheme(
      vte::SyntaxHighlighting::resolveTheme(themeService->getMarkdownEditorHighlightTheme(),
                                            qGray(themeService->getBaseBackground().rgb()) < 128));
  QString baseHref = QStringLiteral("about:blank");
  if (getBuffer().isMemoryBacked()) {
    const auto base = getBuffer().getResourceBasePath();
    if (!base.isEmpty()) {
      baseHref = QUrl::fromLocalFile(base + QLatin1Char('/')).toString();
    }
  } else {
    const auto resolved = getBuffer().resolvedPath();
    if (!resolved.isEmpty()) {
      baseHref = PathUtils::pathToUrl(resolved).toString();
    }
  }
  adapter()->setBaseUrl(baseHref);
  // Push section-number options explicitly so they arrive before htmlUpdated,
  // bypassing QWebChannel's 50ms property-update batching interval.
  adapter()->pushSectionNumberOptions();
}

MarkdownHtmlOptions MarkdownViewWindow2::nativeRenderOptions() const {
  MarkdownHtmlOptions options;
  options.commentMapping = isCommentsSupported();
  if (getBuffer().isEncrypted()) {
    // Preserve the protected template's fixed grammar, including soft newlines,
    // independently of ordinary preferences and the native renderer's defaults.
    options.htmlEnabled = true;
    options.autoBreaks = false;
    options.linkify = true;
  } else {
    const auto &config =
        getServices().get<ConfigMgr2>()->getEditorConfig().getMarkdownEditorConfig();
    options.htmlEnabled = config.getHtmlTagEnabled();
    options.autoBreaks = config.getAutoBreakEnabled();
    options.linkify = config.getLinkifyEnabled();
  }
  return options;
}

void MarkdownViewWindow2::updateNativeDocumentRetention() {
  if (!m_editor) {
    return;
  }
  auto *highlighter = m_editor->getHighlighter();
  highlighter->setDocumentParseOptions(MarkdownHtmlRenderer::parseOptions(nativeRenderOptions()));
  const bool needed = m_viewer && m_sourceAvailable && !m_rebindingBuffer &&
                      !m_readerResourcesSuspended && !m_readerLifecycleClosing &&
                      !m_nativeLocking &&
                      (isReadMode() || m_printPending ||
                       m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview);
  highlighter->setDocumentRetentionEnabled(needed);
}

void MarkdownViewWindow2::invalidateNativeRender(bool p_suspend) {
  m_waitingNativeDocument = false;
  m_nativeRenderToken.clear();
  m_renderBufferGeneration = 0;
  m_renderEditorGeneration = 0;
  m_renderBufferRevision = -1;
  m_nativeRenderLineNumber = -1;
  m_renderUsesEditor = false;
  if (m_nativeRender) {
    if (p_suspend) {
      m_nativeRender->setSuspended(true);
    } else {
      m_nativeRender->invalidate();
    }
  }
  if (p_suspend && m_editor) {
    m_editor->getHighlighter()->setDocumentRetentionEnabled(false);
  }
}

bool MarkdownViewWindow2::nativeRenderSourceIsCurrent() const {
  if (m_rebindingBuffer || !m_sourceAvailable || !getBuffer().isValid() ||
      m_renderBufferGeneration != getBufferGeneration()) {
    return false;
  }
  if (m_renderUsesEditor) {
    return m_editor && m_editor->getHighlighter()->documentGeneration() == m_renderEditorGeneration;
  }
  return getBuffer().getRevision() == m_renderBufferRevision;
}

bool MarkdownViewWindow2::reuseReaderForBuffer(const QString &p_content, int p_revision) {
  // Save and Read can advance the buffer revision without changing the source. Keep the
  // installed generation (including fold state), never an unfinished or retired render.
  if (!m_editor || m_protectedView || !m_viewerReady || m_waitingNativeDocument ||
      m_renderBufferGeneration != getBufferGeneration() || !adapter()->isDocumentReady() ||
      adapter()->documentGeneration() != m_nativeRenderToken ||
      !m_nativeRender->isCurrent(m_nativeRenderToken)) {
    return false;
  }
  // The parser uses LF, whereas getText() restores the editor's file line endings.
  if (m_renderUsesEditor ? !nativeRenderSourceIsCurrent() || p_content != m_editor->getText()
                         : !adapter()->matchesRenderedSource(p_content)) {
    return false;
  }
  m_renderBufferRevision = m_viewerBufferRevision = p_revision;
  return true;
}

void MarkdownViewWindow2::requestNativeRender(const QString &p_text, int p_lineNumber) {
  if (!m_viewer || m_rebindingBuffer || !m_sourceAvailable || m_readerResourcesSuspended ||
      m_readerLifecycleClosing || m_nativeLocking) {
    return;
  }
  if (m_editor && p_text == m_editor->getText()) {
    requestEditorNativeRender(p_lineNumber);
    return;
  }
  m_waitingNativeDocument = false;
  m_nativeRenderLineNumber = p_lineNumber;
  m_renderBufferGeneration = getBufferGeneration();
  m_renderBufferRevision = getBuffer().getRevision();
  m_renderUsesEditor = false;
  m_nativeRenderToken = m_nativeRender->render(p_text.toUtf8(), nativeRenderOptions());
}

void MarkdownViewWindow2::requestEditorNativeRender(int p_lineNumber) {
  if (!m_editor || !m_viewer || m_rebindingBuffer || !m_sourceAvailable ||
      m_readerResourcesSuspended || m_readerLifecycleClosing || m_nativeLocking) {
    return;
  }
  m_waitingNativeDocument = false;
  m_nativeRenderLineNumber = p_lineNumber;
  m_renderBufferGeneration = getBufferGeneration();
  m_renderBufferRevision = getBuffer().getRevision();
  m_renderUsesEditor = true;
  auto *highlighter = m_editor->getHighlighter();
  highlighter->setDocumentParseOptions(MarkdownHtmlRenderer::parseOptions(nativeRenderOptions()));
  highlighter->setDocumentRetentionEnabled(true);
  m_renderEditorGeneration = highlighter->documentGeneration();
  const auto document = highlighter->currentDocument();
  if (document) {
    // The full parse already owns canonical UTF-8; do not serialize the editor again.
    renderNativeDocument(document);
  } else if (highlighter->hasCurrentDocumentParse()) {
    m_nativeRender->invalidate();
    m_nativeRenderToken.clear();
    m_waitingNativeDocument = true;
    highlighter->requestDocument();
  } else {
    // Metadata may already be current while EditOnly discarded the tree. Parse
    // only for rendering, rather than redoing editor projections/highlighting.
    m_nativeRenderToken = m_nativeRender->render(
        m_editor->getTextEdit()->document()->toPlainText().toUtf8(), nativeRenderOptions());
  }
}

void MarkdownViewWindow2::renderNativeDocument(
    const QSharedPointer<const vte::MarkdownDocument> &p_document) {
  if (!p_document || !nativeRenderSourceIsCurrent() || !m_viewer || m_readerResourcesSuspended ||
      m_readerLifecycleClosing || m_nativeLocking) {
    return;
  }
  m_nativeRenderToken =
      m_nativeRender->render(p_document->source(), nativeRenderOptions(), p_document);
}

void MarkdownViewWindow2::onNativeProtectedLockingChanged(bool p_locking) {
  if (!getBuffer().isEncrypted() || m_readerLifecycleClosing) {
    return;
  }
  m_nativeLocking = p_locking;
  if (p_locking) {
    clearHtmlToMarkdownPending();
    invalidateOutlineSourceHistory();
    m_pendingSourcePosition = {};
    closeImageOverlay();
  }
  emit outlineSourceChanged();
  invalidateNativeRender();
  updateNativeDocumentRetention();
  if (!p_locking && isEnabled() && !m_readerResourcesSuspended && m_viewer) {
    syncViewerFromBuffer(false);
  }
}

// Path 2: Buffer -> Viewer. A live editor remains authoritative during refresh.
void MarkdownViewWindow2::syncViewerFromBuffer(bool p_syncPositionFromEditMode) {
  NoteOpenTrace perf("markdown.load_viewer");
  closeImageOverlay();
  if (!m_preparingPresentation) {
    setPresentationMode(false);
  }
  if (!m_viewer) {
    return;
  }
  m_pendingAnchor.clear();
  const auto state = m_sourceAvailable ? MarkdownEditorController::prepareBufferState(getBuffer())
                                       : MarkdownEditorController::BufferState();
  perf.checkpoint("prepare_buffer_state_done");
  if (!state.valid) {
    m_sourceAvailable = false;
    m_comments->unbind();
    invalidateNativeRender(true);
    m_viewerReady = false;
    m_viewerPageInitialized = false;
    adapter()->reset();
    m_viewer->hide();
    showMessage(tr("Unable to load note content"));
    return;
  }
  if (!m_editor || isReadMode()) {
    m_comments->syncSource(state.content, state.modified);
  }
  if (!m_viewerPageInitialized) {
    initializeViewerPage();
  }
  const bool useDraft = m_editor && m_mode == ViewWindowMode::Edit;
  const auto content = useDraft ? m_editor->getText() : state.content;
  const bool matchesBuffer = content == state.content;
  const int line = !m_restoreReaderStatePending && p_syncPositionFromEditMode && m_editor
                       ? m_editor->getTopLine()
                       : -1;
  if (useDraft) {
    requestEditorNativeRender(line);
  } else {
    requestNativeRender(content, line);
  }
  perf.checkpoint("native_render_requested");
  m_viewerBufferRevision = matchesBuffer ? state.revision : -1;
}

// Path 4: Editor -> Viewer (debounced preview).
void MarkdownViewWindow2::syncEditorContentsToPreview() {
  if (!m_sourceAvailable || m_readerResourcesSuspended || !m_viewerReady || isReadMode() ||
      m_editViewMode == MarkdownEditorConfig::EditViewMode::EditOnly) {
    return;
  }
  // NOTE: Do NOT update m_viewerBufferRevision here.
  // This is visual preview sync only, not a buffer sync event.
  requestEditorNativeRender(m_restoreReaderStatePending ? -1 : m_editor->getTopLine());
}

void MarkdownViewWindow2::syncEditorPositionToPreview() {
  if (m_restoreReaderStatePending || !m_viewerReady || isReadMode() ||
      m_editViewMode == MarkdownEditorConfig::EditViewMode::EditOnly) {
    return;
  }
  adapter()->scrollToPosition(MarkdownViewerAdapter::Position(m_editor->getTopLine(), QString()));
}

// ViewWindow2 pure virtual override.
void MarkdownViewWindow2::syncEditorFromBuffer() {
  m_pendingPersistentLine = -1;
  closeImageOverlay();
  setPresentationMode(false);
  VxCoreError error = VXCORE_OK;
  getBuffer().peekContentRaw(&error);
  m_sourceAvailable = error == VXCORE_OK && !getBuffer().getBuffer().isEmpty();
  syncTextEditorFromBuffer(false);
  if (m_sourceAvailable && !m_rebindingBuffer && !m_readerResourcesSuspended) {
    m_nativeRender->setSuspended(false);
  }
  if (m_sourceAvailable && !m_rebindingBuffer && !m_readerResourcesSuspended && !m_viewer &&
      (isReadMode() || m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview)) {
    setupViewer();
  }
  syncViewerFromBuffer(false);
  m_lastKnownRevision = getBuffer().isValid() ? getBuffer().getRevision() : 0;
  if (!m_rebindingBuffer && m_sourceAvailable) {
    if (m_editor) {
      m_editor->setVisible(!isReadMode());
      m_editor->setInplacePreviewEnabled(m_inplacePreviewEnabled);
    }
    if (!m_readerResourcesSuspended) {
      m_webJobs->setSuspended(false);
      refreshEditorWebJobs();
    }
  }
}

// ============ Content ============

QString MarkdownViewWindow2::getLatestContent() const {
  if (!m_sourceAvailable) {
    throw std::runtime_error("The Markdown source is unavailable");
  }
  if (m_editor) {
    return m_editor->getText();
  }
  // In read mode, m_editor is null. Fall back to buffer content.
  VxCoreError error = VXCORE_OK;
  const auto content = getBuffer().peekContentRaw(&error);
  if (error != VXCORE_OK) {
    throw std::runtime_error("The Markdown source is unavailable");
  }
  return getBuffer().decode(content);
}

void MarkdownViewWindow2::setModified(bool p_modified) {
  if (m_editor) {
    m_editor->setModified(p_modified);
  }
}

// ============ Scroll / Zoom ============

void MarkdownViewWindow2::scrollUp() {
  m_pendingPersistentLine = -1;
  const auto *focus = QApplication::focusWidget();
  const bool viewerFocused = m_viewer && m_viewer->isVisible() && focus &&
                             (focus == m_viewer || m_viewer->isAncestorOf(focus));
  if (isReadMode() || viewerFocused) {
    if (adapter()) {
      adapter()->scroll(true);
    }
  } else if (m_editor) {
    auto *vbar = m_editor->getTextEdit()->verticalScrollBar();
    if (vbar && (vbar->minimum() != vbar->maximum())) {
      vbar->triggerAction(QAbstractSlider::SliderSingleStepSub);
    }
  }
}

void MarkdownViewWindow2::scrollDown() {
  m_pendingPersistentLine = -1;
  const auto *focus = QApplication::focusWidget();
  const bool viewerFocused = m_viewer && m_viewer->isVisible() && focus &&
                             (focus == m_viewer || m_viewer->isAncestorOf(focus));
  if (isReadMode() || viewerFocused) {
    if (adapter()) {
      adapter()->scroll(false);
    }
  } else if (m_editor) {
    auto *vbar = m_editor->getTextEdit()->verticalScrollBar();
    if (vbar && (vbar->minimum() != vbar->maximum())) {
      vbar->triggerAction(QAbstractSlider::SliderSingleStepAdd);
    }
  }
}

void MarkdownViewWindow2::zoom(bool p_zoomIn) {
  if (isReadMode()) {
    if (m_viewer) {
      if (p_zoomIn) {
        m_viewer->zoomIn();
      } else {
        m_viewer->zoomOut();
      }
      // Persistence + status message handled by zoomFactorChanged signal
      // (wired in setupViewer).
    }
    return;
  }
  if (m_editor) {
    m_editor->zoom(m_editor->zoomDelta() + (p_zoomIn ? 1 : -1));
    m_previewHelper->editorZoomChanged();
    int delta = m_editorController->persistZoomDelta(m_editor->zoomDelta());
    showZoomDelta(delta);
  }
}

void MarkdownViewWindow2::resetZoom() {
  if (isReadMode()) {
    if (m_viewer) {
      m_viewer->restoreZoom();
      // Persistence + status message handled by zoomFactorChanged signal.
    }
    return;
  }
  if (m_editor) {
    m_editor->zoom(0);
    m_previewHelper->editorZoomChanged();
    int delta = m_editorController->persistZoomDelta(m_editor->zoomDelta());
    showZoomDelta(delta);
  }
}

QPoint MarkdownViewWindow2::getFloatingWidgetPosition() {
  if (m_editor) {
    return TextViewWindowHelper::getFloatingWidgetPosition(this);
  }
  return ViewWindow2::getFloatingWidgetPosition();
}

// ============ selectedText ============

QString MarkdownViewWindow2::selectedText() const {
  switch (m_mode) {
  case ViewWindowMode::Read:
    if (m_viewer) {
      return m_viewer->selectedText();
    }
    break;
  case ViewWindowMode::Edit:
    if (m_editor) {
      return m_editor->getTextEdit()->selectedText();
    }
    break;
  default:
    break;
  }
  return QString();
}

// ============ Editor Config Change ============

void MarkdownViewWindow2::updateSectionNumberOptions() {
  auto *configMgr = getServices().get<ConfigMgr2>();
  if (!m_viewer || !configMgr) {
    return;
  }
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &mdConfig = editorConfig.getMarkdownEditorConfig();
  adapter()->setSectionNumberOptions(m_outlineProvider->getAutoSectionNumberAllowed() &&
                                         isReadMode() && mdConfig.getAutoSectionNumberEnabled(),
                                     editorConfig.getSectionNumberPattern(),
                                     editorConfig.getDetectHeading1ForSectionNumber());
}

void MarkdownViewWindow2::updateEditSectionNumberOptions(bool p_activate) {
  if (!m_editor) {
    return;
  }
  m_editor->setHeadingSectionNumberingActive(false);
  auto *configMgr = getServices().get<ConfigMgr2>();
  if (!configMgr) {
    m_editor->setHeadingSectionNumberProvider({});
    m_editSectionNumberEnabled = false;
    return;
  }
  const auto &editorConfig = configMgr->getEditorConfig();
  const bool enabled =
      m_outlineProvider->getAutoSectionNumberAllowed() &&
      editorConfig.getMarkdownEditorConfig().getAutoSectionNumberInEditModeEnabled();
  const auto pattern = SectionNumberUtils::normalizePattern(editorConfig.getSectionNumberPattern());
  const bool detectHeading1ForSectionNumber = editorConfig.getDetectHeading1ForSectionNumber();
  if (enabled != m_editSectionNumberEnabled || pattern != m_editSectionNumberPattern ||
      detectHeading1ForSectionNumber != m_editDetectHeading1ForSectionNumber) {
    m_editSectionNumberEnabled = enabled;
    m_editSectionNumberPattern = pattern;
    m_editDetectHeading1ForSectionNumber = detectHeading1ForSectionNumber;
    if (enabled) {
      m_editor->setHeadingSectionNumberProvider(
          [pattern,
           detectHeading1ForSectionNumber](const QVector<vte::md::HeadingInfo> &p_headings) {
            return MarkdownEditorController::generateSectionNumbers(p_headings, pattern,
                                                                    detectHeading1ForSectionNumber);
          });
    } else {
      m_editor->setHeadingSectionNumberProvider({});
    }
  }
  const auto &buffer = getBuffer();
  m_editor->setHeadingSectionNumberingActive(
      p_activate && m_mode == ViewWindowMode::Edit && m_propagateEditorToBuffer &&
      !m_switchingMode && buffer.isValid() && !buffer.isReadOnly() && !m_editor->isReadOnly());
}

void MarkdownViewWindow2::removeSessionHeadingSectionNumbers() {
  // Without an editor, this window has no session-owned source prefixes.
  if (!m_editor) {
    return;
  }
  const auto unavailable = [this]() {
    showMessage(tr("Section numbers could not be restored now. Auto section numbering remains off. "
                   "Make this note current and editable, then turn Allow Auto Section Number on "
                   "and off to retry."));
  };
  auto &buffer = getBuffer();
  auto *bufferService = getServices().get<BufferService>();
  const bool readMode = m_mode == ViewWindowMode::Read;
  if (!buffer.isValid() || buffer.isReadOnly() || !isEnabled() || isNoteConversionFrozen() ||
      !m_editor->isEnabled() || m_editor->isReadOnly() || m_switchingMode ||
      m_removingHeadingSectionNumbers || !bufferService ||
      bufferService->isContentReplacementActive(buffer.id()) ||
      (buffer.isEncrypted() && bufferService->isProtectedLocking()) ||
      (readMode ? m_propagateEditorToBuffer || !adapter()
                : m_mode != ViewWindowMode::Edit || !m_propagateEditorToBuffer)) {
    unavailable();
    return;
  }
  QScopedValueRollback<bool> removing(m_removingHeadingSectionNumbers, true);

  // A different split may still own unsaved text. Never replace its writer with
  // this document until both the writer and any external revision agree.
  QString writerText;
  if (!bufferService->captureActiveWriterContent(buffer.id(), &writerText) ||
      writerText != m_editor->getText()) {
    unavailable();
    return;
  }
  if (buffer.getRevision() != m_lastKnownRevision) {
    VxCoreError error = VXCORE_OK;
    const auto raw = buffer.peekContentRaw(&error);
    const auto encoded = bufferService->encodeContent(buffer.id(), writerText);
    if (error != VXCORE_OK || raw != QByteArrayView(encoded)) {
      unavailable();
      return;
    }
  }
  bufferService->registerActiveWriter(buffer.id(), reinterpret_cast<quintptr>(this),
                                      [this]() { return getLatestContent(); });

  using RemovalResult = vte::VMarkdownEditor::HeadingSectionNumberRemovalResult;
  const auto result = m_editor->removeHeadingSectionNumbers();
  if (result == RemovalResult::Unavailable) {
    unavailable();
    return;
  }
  if (result == RemovalResult::Unchanged || !readMode) {
    // Edit mode uses the ordinary contentsChanged dirty/preview path.
    return;
  }

  // Read mode keeps the same hidden document and undo stack authoritative.
  // Commit without reloading either the editor or the viewer page.
  const auto text = m_editor->getText();
  if (!buffer.setContentRaw(bufferService->encodeContent(buffer.id(), text))) {
    m_editor->getTextEdit()->document()->undo();
    unavailable();
    return;
  }
  onEditorContentsChanged();
  const int revision = buffer.getRevision();
  m_textEditorBufferRevision = revision;
  m_lastKnownRevision = revision;
  requestEditorNativeRender(adapter()->getTopLineNumber());
  m_viewerBufferRevision = revision;
}

void MarkdownViewWindow2::handleEditorConfigChange() {
  // Accepted close has retired the editor and helper, even while this window
  // remains alive for queued application-wide configuration notifications.
  if (m_readerLifecycleClosing) {
    return;
  }
  closeImageOverlay();
  setPresentationMode(false);
  updateEditSectionNumberOptions(false);
  updateSectionNumberOptions();
  // Always update layout mode (WidgetConfig changes don't affect editor config revision).
  ViewWindow2::handleEditorConfigChange();
  updateInactiveReaderTimer();

  if (!m_editorController->checkAndUpdateConfigRevision()) {
    updateEditSectionNumberOptions(true);
    return;
  }

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &mdConfig = editorConfig.getMarkdownEditorConfig();

  invalidateWebJobs();

  updatePreviewHelperFromConfig(mdConfig);

  // Update HTML template.
  auto *htmlTemplateService = getServices().get<HtmlTemplateService>();
  auto *themeService = getServices().get<ThemeService>();
  if (!getBuffer().isEncrypted()) {
    htmlTemplateService->updateMarkdownViewerTemplate(mdConfig, themeService->fetchWebStyleSheet());
  }

  if (m_editor) {
    auto themeContent = themeService->fetchTextEditorStyle();
    auto syntaxTheme = themeService->getMarkdownEditorHighlightTheme();
    qreal scaleFactor = WidgetUtils::calculateScaleFactor();

    const auto &widgetConfig = configMgr->getWidgetConfig();
    int maxContentWidth =
        widgetConfig.getViewWindowLayoutMode() == ViewWindowLayoutMode::ReadableWidth
            ? widgetConfig.getReadableWidthMaxPx()
            : 0;

    auto config = MarkdownEditorController::buildMarkdownEditorConfigFromContent(
        editorConfig, mdConfig, themeContent, syntaxTheme, scaleFactor, maxContentWidth);

    config->m_documentParseOptions = MarkdownHtmlRenderer::parseOptions(nativeRenderOptions());

    // Guard: config application (e.g. applyLineSpacing) modifies block formats,
    // which fires contentsChanged. Suppress propagation so this is not treated
    // as a user edit.
    const bool old = m_propagateEditorToBuffer;
    m_propagateEditorToBuffer = false;
    m_editor->setConfig(config);
    m_editor->updateFromConfig();
    m_propagateEditorToBuffer = old;

    updateEditorFromConfig();
  }

  if (m_viewer) {
    if (m_protectedView) {
      reloadProtectedViewer();
    } else {
      m_viewerPageInitialized = false;
      syncViewerFromBuffer(m_mode == ViewWindowMode::Edit);
    }
    updateWebViewerConfig();
  }
  m_inplacePreviewEnabled = mdConfig.getInplacePreviewEnabled();
  if (m_inplacePreviewAction) {
    m_inplacePreviewAction->setChecked(m_inplacePreviewEnabled);
  }
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    m_editor->setInplacePreviewEnabled(m_inplacePreviewEnabled);
    if (m_readerResourcesSuspended) {
      m_editViewMode = mdConfig.getEditViewMode();
      if (m_livePreviewAction) {
        m_livePreviewAction->setChecked(m_editViewMode ==
                                        MarkdownEditorConfig::EditViewMode::EditPreview);
      }
    } else {
      setEditViewMode(mdConfig.getEditViewMode());
    }
  } else {
    if (m_editor) {
      m_editViewMode = mdConfig.getEditViewMode();
    }
    if (m_livePreviewAction) {
      m_livePreviewAction->setChecked(mdConfig.getEditViewMode() ==
                                      MarkdownEditorConfig::EditViewMode::EditPreview);
    }
  }
  refreshEditorWebJobs();
  updateEditSectionNumberOptions(true);
}

void MarkdownViewWindow2::handleThemeChanged() {
  if (m_readerLifecycleClosing) {
    return;
  }
  closeImageOverlay();
  invalidateWebJobs();
  setPresentationMode(false);
  updateEditSectionNumberOptions(false);
  ViewWindow2::handleThemeChanged(); // base: refreshes toolbar icons

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &mdConfig = editorConfig.getMarkdownEditorConfig();
  auto *themeService = getServices().get<ThemeService>();

  // ---- Editor refresh ----
  if (m_editor) {
    auto themeContent = themeService->fetchTextEditorStyle();
    auto syntaxTheme = themeService->getMarkdownEditorHighlightTheme();
    qreal scaleFactor = WidgetUtils::calculateScaleFactor();

    const auto &widgetConfig = configMgr->getWidgetConfig();
    int maxContentWidth =
        widgetConfig.getViewWindowLayoutMode() == ViewWindowLayoutMode::ReadableWidth
            ? widgetConfig.getReadableWidthMaxPx()
            : 0;

    auto config = MarkdownEditorController::buildMarkdownEditorConfigFromContent(
        editorConfig, mdConfig, themeContent, syntaxTheme, scaleFactor, maxContentWidth);

    config->m_documentParseOptions = MarkdownHtmlRenderer::parseOptions(nativeRenderOptions());

    // Propagation guard: prevent setConfig from triggering false "modified" state.
    const bool old = m_propagateEditorToBuffer;
    m_propagateEditorToBuffer = false;
    m_editor->setConfig(config);
    m_editor->updateFromConfig();
    m_propagateEditorToBuffer = old;

    updateEditorFromConfig();
  }

  // ---- Viewer refresh ----
  if (m_viewer) {
    // Force-regenerate HTML template with new theme CSS.
    auto *htmlTemplateService = getServices().get<HtmlTemplateService>();
    if (!getBuffer().isEncrypted()) {
      htmlTemplateService->updateMarkdownViewerTemplate(
          mdConfig, themeService->fetchWebStyleSheet(), /*p_force=*/true);
    }

    // Update WebEngine page background.
    m_viewer->page()->setBackgroundColor(themeService->getBaseBackground());

    // Reload viewer with new template (preserves buffer content, does not sync scroll from editor).
    if (m_protectedView) {
      reloadProtectedViewer();
    } else {
      m_viewerPageInitialized = false;
      syncViewerFromBuffer(false);
    }

    // Re-apply readable width colors if in readable-width mode.
    applyReadableWidth();
  }

  if (m_debugViewer) {
    m_debugViewer->page()->setBackgroundColor(themeService->getBaseBackground());
  }

  refreshEditorWebJobs();
  m_comments->refresh();
  updateEditSectionNumberOptions(true);
}

void MarkdownViewWindow2::applyReadableWidth() {
  if (isViewFullScreen()) {
    ViewWindow2::applyReadableWidth();
    return;
  }
  auto mode = getLayoutMode();
  auto &widgetConfig = getServices().get<ConfigMgr2>()->getWidgetConfig();
  int maxPx = widgetConfig.getReadableWidthMaxPx();

  bool hasEditorOrViewer = false;

  if (m_editor) {
    hasEditorOrViewer = true;
    m_editor->getTextEdit()->setMaxContentWidth(mode == ViewWindowLayoutMode::ReadableWidth ? maxPx
                                                                                            : 0);
  }

  if (m_viewer) {
    hasEditorOrViewer = true;
    if (m_viewerReady) {
      if (mode == ViewWindowLayoutMode::ReadableWidth) {
        m_viewer->page()->runJavaScript(
            QStringLiteral("window.vxcore.setContentMaxWidth(%1)").arg(maxPx));
      } else {
        m_viewer->page()->runJavaScript(QStringLiteral("window.vxcore.setContentMaxWidth(0)"));
      }
    }
  }

  if (!hasEditorOrViewer) {
    ViewWindow2::applyReadableWidth();
  }
}

void MarkdownViewWindow2::updateEditorFromConfig() {
  Q_ASSERT(m_editor);
  auto snapshot = m_editorController->currentEditorConfig();
  m_editor->zoom(snapshot.zoomDelta);
  m_previewHelper->editorZoomChanged();
  vte::Key leaderKey(snapshot.shortcutLeaderKey);
  m_editor->setLeaderKeyToSkip(leaderKey.m_key, leaderKey.m_modifiers);
}

void MarkdownViewWindow2::updatePreviewHelperFromConfig(const MarkdownEditorConfig &p_mdConfig) {
  auto phConfig = MarkdownEditorController::getPreviewHelperConfig(p_mdConfig);
  m_previewHelper->setWebGraphvizEnabled(phConfig.webGraphvizEnabled);
  m_previewHelper->setInplacePreviewCodeBlocksEnabled(phConfig.inplacePreviewCodeBlocksEnabled);
  m_previewHelper->setInplacePreviewMathBlocksEnabled(phConfig.inplacePreviewMathBlocksEnabled);
  if (getBuffer().isEncrypted()) {
    return;
  }

  // Feed the local-render helpers from the new-architecture config (ConfigMgr2).
  // These are process-wide singletons used by both the in-place preview
  // (PreviewHelper) and the read-mode viewer (MarkdownViewerAdapter). The legacy
  // ViewArea::editorConfigChanged path that used to call update() does not run in
  // the new ViewArea2/MarkdownViewWindow2 UI, and the legacy ConfigMgr singleton
  // they lazy-init from is never loaded from disk, so without this they render
  // with an empty PlantUml JAR / Graphviz path (a broken `java -jar <dir>` command).
  //
  // update() clears the shared render cache, and this method runs on every
  // MarkdownViewWindow2 setup (per note open), so only push into the singletons
  // when the resolved inputs actually change to avoid thrashing the cache and
  // re-spawning java for already-rendered graphs on each note open.
  const auto plantUmlJar = p_mdConfig.getPlantUmlJar();
  const auto graphvizExe = p_mdConfig.getGraphvizExe();
  const auto plantUmlCommand = p_mdConfig.getPlantUmlCommand();
  static QString s_plantUmlJar;
  static QString s_graphvizExe;
  static QString s_plantUmlCommand;
  static bool s_graphHelpersInitialized = false;
  if (!s_graphHelpersInitialized || plantUmlJar != s_plantUmlJar || graphvizExe != s_graphvizExe ||
      plantUmlCommand != s_plantUmlCommand) {
    s_graphHelpersInitialized = true;
    s_plantUmlJar = plantUmlJar;
    s_graphvizExe = graphvizExe;
    s_plantUmlCommand = plantUmlCommand;
    PlantUmlHelper::getInst().update(plantUmlJar, graphvizExe, plantUmlCommand);
    GraphvizHelper::getInst().update(graphvizExe);
  }
}

void MarkdownViewWindow2::updateWebViewerConfig() {
  if (!m_viewer) {
    return;
  }
  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &mdConfig = configMgr->getEditorConfig().getMarkdownEditorConfig();
  m_viewer->setZoomFactor(configMgr->getSessionConfig().getMarkdownZoomFactorInReadMode());
  m_viewer->page()->runJavaScript(
      QStringLiteral("if (window.vxcore) { window.vxcore.setHeadingFoldingEnabled(%1); }")
          .arg(mdConfig.getHeadingFoldingEnabled() ? QStringLiteral("true")
                                                   : QStringLiteral("false")));
}

// ============ Edit View Mode ============

void MarkdownViewWindow2::setEditViewMode(MarkdownEditorConfig::EditViewMode p_mode) {
  Q_ASSERT(m_mode == ViewWindowMode::Edit);
  const auto syncLivePreviewAction = qScopeGuard([this]() {
    if (m_livePreviewAction) {
      m_livePreviewAction->setChecked(m_editViewMode ==
                                      MarkdownEditorConfig::EditViewMode::EditPreview);
    }
  });
  if (!m_sourceAvailable) {
    m_editViewMode = p_mode;
    if (m_viewer) {
      m_viewer->hide();
    }
    return;
  }
  if (m_readerResourcesSuspended) {
    m_editViewMode = p_mode;
    if (isVisible()) {
      resumeInactiveReader();
    }
    return;
  }
  ++m_navigationGeneration;
  if (m_viewer) {
    m_viewer->invalidateNavigationTargets();
  }
  bool modeChanged = false;
  if (m_editViewMode != p_mode) {
    closeImageOverlay();
    m_pendingPersistentLine = -1;
    m_editViewMode = p_mode;
    modeChanged = true;
    if (m_protectedView) {
      m_protectedView->splitterSizesOnReady.clear();
    }
  }

  switch (p_mode) {
  case MarkdownEditorConfig::EditViewMode::EditOnly:
    m_pendingDistributeSplitter = false;
    // Hide splitter handle to avoid visible border in readable-width mode.
    if (m_splitter->count() > 1) {
      m_splitter->handle(1)->setVisible(false);
    }
    // Always hide viewer in EditOnly mode. Even if the viewer is still
    // loading (m_viewerReady == false), hide it immediately to avoid a
    // visible blank pane in the QSplitter while the WebEngine initializes.
    if (m_viewer) {
      m_viewer->hide();
    }
    if (m_syncPreviewTimer) {
      m_syncPreviewTimer->stop();
    }
    if (m_syncPreviewTimer) {
      disconnect(m_editor->getTextEdit(), &vte::VTextEdit::contentsChanged, m_syncPreviewTimer,
                 QOverload<>::of(&QTimer::start));
    }
    disconnect(m_editor, &MarkdownEditor::topLineChanged, this,
               &MarkdownViewWindow2::syncEditorPositionToPreview);
    if (m_protectedView || !readerDocumentCurrent()) {
      invalidateNativeRender();
    }
    updateNativeDocumentRetention();
    break;

  case MarkdownEditorConfig::EditViewMode::EditPreview:
    if (!m_viewer && !setupViewer()) {
      if (!m_restoreReaderStatePending) {
        m_editViewMode = MarkdownEditorConfig::EditViewMode::EditOnly;
      }
      return;
    }
    if (!m_viewerPageInitialized) {
      syncViewerFromBuffer(true);
    }
    // Restore splitter handle for draggable split.
    if (m_splitter->count() > 1) {
      m_splitter->handle(1)->setVisible(true);
    }
    m_viewer->setVisible(!m_rebindingBuffer || m_viewerReady);
    if (modeChanged) {
      m_pendingDistributeSplitter = true;
    }
    tryDistributePendingSplitter();
    if (!m_syncPreviewTimer) {
      m_syncPreviewTimer = new QTimer(this);
      m_syncPreviewTimer->setSingleShot(true);
      m_syncPreviewTimer->setInterval(MarkdownViewWindowController::previewSyncIntervalMs());
      connect(m_syncPreviewTimer, &QTimer::timeout, this,
              &MarkdownViewWindow2::syncEditorContentsToPreview);
    }
    connect(m_editor->getTextEdit(), &vte::VTextEdit::contentsChanged, m_syncPreviewTimer,
            QOverload<>::of(&QTimer::start), Qt::UniqueConnection);
    connect(m_editor, &MarkdownEditor::topLineChanged, this,
            &MarkdownViewWindow2::syncEditorPositionToPreview, Qt::UniqueConnection);
    updateNativeDocumentRetention();
    syncEditorContentsToPreview();
    break;

  default:
    Q_ASSERT(false);
    break;
  }
  if (modeChanged && !m_switchingMode) {
    m_comments->refresh();
  }
  if (m_imageOverlay && m_imageOverlay->isVisible()) {
    updateImageOverlayGeometry();
    m_imageOverlay->raise();
  }
}

// ============ Find and Replace ============

void MarkdownViewWindow2::handleFindTextChanged(const QString &p_text, FindOptions p_options) {
  if (isReadMode()) {
    if (p_options & FindOption::IncrementalSearch) {
      m_pendingPersistentLine = -1;
      if (isVisible() && m_readerResourcesSuspended) {
        resumeInactiveReader();
      }
      if (auto *a = adapter()) {
        a->findText(QStringList(p_text), p_options);
      } else {
        showMessage(tr("Unable to load preview"));
      }
    }
  } else {
    TextViewWindowHelper::handleFindTextChanged(this, p_text, p_options);
  }
}

void MarkdownViewWindow2::handleFindNext(const QStringList &p_texts, FindOptions p_options) {
  m_pendingPersistentLine = -1;
  if (isReadMode()) {
    if (isVisible() && m_readerResourcesSuspended) {
      resumeInactiveReader();
    }
    if (auto *a = adapter()) {
      a->findText(p_texts, p_options);
    } else {
      showMessage(tr("Unable to load preview"));
    }
  } else {
    TextViewWindowHelper::handleFindNext(this, p_texts, p_options);
  }
}

void MarkdownViewWindow2::handleReplace(const QString &p_text, FindOptions p_options,
                                        const QString &p_replaceText) {
  if (isReadMode()) {
    showMessage(tr("Replace is not supported in read mode"));
  } else {
    TextViewWindowHelper::handleReplace(this, p_text, p_options, p_replaceText);
  }
}

void MarkdownViewWindow2::handleReplaceAll(const QString &p_text, FindOptions p_options,
                                           const QString &p_replaceText) {
  if (isReadMode()) {
    showMessage(tr("Replace is not supported in read mode"));
  } else {
    TextViewWindowHelper::handleReplaceAll(this, p_text, p_options, p_replaceText);
  }
}

void MarkdownViewWindow2::handleFindAndReplaceWidgetClosed() { clearHighlights(); }

void MarkdownViewWindow2::handleFindAndReplaceWidgetOpened() {
  // Disable replace in Read mode.
  setFindAndReplaceReplaceEnabled(!isReadMode());
}

// ============ Focus ============

void MarkdownViewWindow2::focusEditor() {
  if (m_imageOverlay && m_imageOverlay->isVisible()) {
    m_imageOverlay->setFocus();
    return;
  }
  switch (m_mode) {
  case ViewWindowMode::Read:
    if (m_viewer) {
      m_viewer->setFocus();
    }
    break;
  case ViewWindowMode::Edit:
    if (m_editor) {
      m_editor->setFocus();
    }
    break;
  default:
    break;
  }
}

// ============ Word Count ============

void MarkdownViewWindow2::fetchWordCountInfo(
    const std::function<void(const WordCountInfo &)> &p_callback) const {
  if (!m_sourceAvailable || m_rebindingBuffer) {
    showMessage(tr("Unable to load note content"));
    return;
  }
  auto text = selectedText();
  if (!text.isEmpty()) {
    auto info = WordCountPanel::calculateWordCount(text);
    info.m_isSelection = true;
    p_callback(info);
    return;
  }

  switch (m_mode) {
  case ViewWindowMode::Read: {
    if (!m_viewer || !adapter()->isDocumentReady() ||
        !m_nativeRender->isCurrent(adapter()->documentGeneration()) ||
        !nativeRenderSourceIsCurrent()) {
      showMessage(tr("Unable to load preview"));
      return;
    }
    const QPointer<const MarkdownViewWindow2> self(this);
    const auto bufferGeneration = getBufferGeneration();
    const auto generation = adapter()->documentGeneration();
    m_viewer->saveContent([self, bufferGeneration, generation,
                           p_callback](const QString &p_content) {
      if (!self || bufferGeneration != self->getBufferGeneration() || self->m_rebindingBuffer) {
        return;
      }
      if (p_content.isNull() || !self->m_viewer ||
          self->adapter()->documentGeneration() != generation ||
          !self->m_nativeRender->isCurrent(generation) || !self->nativeRenderSourceIsCurrent()) {
        self->showMessage(tr("Unable to load preview"));
        return;
      }
      p_callback(WordCountPanel::calculateWordCount(p_content));
    });
    break;
  }

  case ViewWindowMode::Edit: {
    auto info = WordCountPanel::calculateWordCount(getLatestContent());
    p_callback(info);
    break;
  }

  default:
    p_callback(WordCountInfo());
    break;
  }
}

// ============ Snippet Support ============

void MarkdownViewWindow2::applySnippet(const QString &p_name) {
  if (isReadMode()) {
    showMessage(tr("Snippet insertion is not supported in read mode"));
    return;
  }
  TextViewWindowHelper::applySnippetByName2(this, p_name);
}

void MarkdownViewWindow2::applySnippet() {
  if (isReadMode()) {
    showMessage(tr("Snippet insertion is not supported in read mode"));
    return;
  }
  TextViewWindowHelper::applySnippetPrompt2(this);
}

void MarkdownViewWindow2::clearHighlights() {
  // A retained page can return without replacing its DOM. Clear both surfaces, but
  // never resume an evicted reader just to clear a search.
  if (auto *a = adapter()) {
    a->findText({}, FindOption::FindNone);
  }
  if (m_editor) {
    TextViewWindowHelper::clearSearchHighlights(this);
  }
}

bool MarkdownViewWindow2::pendingSourcePositionIsCurrent() const {
  return m_pendingSourcePosition.isValid() &&
         m_sourcePositionBufferGeneration == getBufferGeneration() &&
         m_sourcePositionBufferRevision == getBuffer().getRevision() &&
         m_sourcePositionEditorGeneration == m_outlineContentGeneration;
}

bool MarkdownViewWindow2::navigateToSourcePosition(const SourcePosition &p_position) {
  if (!p_position.isValid() || !m_sourceAvailable || m_rebindingBuffer ||
      m_readerLifecycleClosing || m_nativeLocking || !isEnabled() || !getBuffer().isValid()) {
    return false;
  }
  m_pendingPersistentLine = -1;
  m_pendingAnchor.clear();
  m_inactiveReaderFileOpenSettings.reset();
  m_pendingSourcePosition = {};
  if (!isReadMode()) {
    return m_editor && applySourcePosition(m_editor->getTextEdit(), p_position);
  }
  if (m_viewer && m_viewerReady && !m_readerResourcesSuspended && adapter()->isDocumentReady() &&
      adapter()->documentGeneration() == m_nativeRenderToken &&
      m_nativeRender->isCurrent(m_nativeRenderToken) && nativeRenderSourceIsCurrent()) {
    const bool applied = adapter()->navigateToSourcePosition(p_position);
    if (applied) {
      m_inactiveReaderState.m_topLineNumber = -1;
    }
    return applied;
  }
  m_pendingSourcePosition = p_position;
  m_inactiveReaderState.m_topLineNumber = -1;
  m_sourcePositionBufferGeneration = getBufferGeneration();
  m_sourcePositionBufferRevision = getBuffer().getRevision();
  m_sourcePositionEditorGeneration = m_outlineContentGeneration;
  if (isVisible() && m_readerResourcesSuspended) {
    resumeInactiveReader();
  }
  return true;
}

void MarkdownViewWindow2::applyFileOpenSettings(const FileOpenSettings &p_settings) {
  if (!m_sourceAvailable) {
    return;
  }
  if (p_settings.m_sourcePosition.isValid()) {
    navigateToSourcePosition(p_settings.m_sourcePosition);
    return;
  }
  if (p_settings.m_lineNumber < 0 && p_settings.m_anchor.isEmpty() &&
      p_settings.m_cursorOffset < 0 && !p_settings.m_searchHighlight.m_isValid) {
    return;
  }
  m_pendingSourcePosition = {};
  m_pendingPersistentLine = -1;

  // A ready WebChannel shell can still contain the previous document or no HTML at all.
  if ((isReadMode() && !readerDocumentCurrent()) || m_restoreReaderStatePending) {
    m_inactiveReaderFileOpenSettings = p_settings;
    if (isVisible() && m_readerResourcesSuspended) {
      resumeInactiveReader();
    }
    return;
  }
  if (!p_settings.m_anchor.isEmpty() || p_settings.m_lineNumber >= 0 ||
      (p_settings.m_searchHighlight.m_isValid &&
       p_settings.m_searchHighlight.m_currentMatchLine >= 0)) {
    m_pendingAnchor.clear();
  }

  // Place the caret at an explicit document position (e.g. a template "@@" mark).
  // Edit mode only — ignored in read mode. Applied after content load; clamped.
  if (p_settings.m_cursorOffset >= 0 && !isReadMode() && m_editor && !m_editor->isReadOnly()) {
    WidgetUtils::applyCursorOffset(m_editor->getTextEdit(), p_settings.m_cursorOffset);
  }

  // Anchor takes precedence over lineNumber when both are set.
  if (!p_settings.m_anchor.isEmpty()) {
    if (isReadMode()) {
      adapter()->scrollToPosition(MarkdownViewerAdapter::Position(-1, p_settings.m_anchor));
    } else if (m_editor) {
      const bool headingsReady = m_outlinePublishedRevision >= 0 &&
                                 m_outlinePublishedGeneration == m_outlineContentGeneration;
      if (headingsReady) {
        handleAnchorJump(p_settings.m_anchor);
      } else {
        // Initial async highlighter parse has not published headings yet — defer until
        // MarkdownEditor::headingsChanged fires.
        m_pendingAnchor = p_settings.m_anchor;
      }
    }
  } else if (p_settings.m_lineNumber >= 0) {
    // In read mode, skip scrollToPosition when findText will handle scrolling
    // to the current match. The JS findText already calls scrollIntoView() on
    // the matched node, and scrollToPosition defers by 300ms which creates a
    // race condition that overrides the findText scroll.
    const bool searchWillScroll = p_settings.m_searchHighlight.m_isValid &&
                                  p_settings.m_searchHighlight.m_currentMatchLine >= 0;
    if (isReadMode()) {
      if (adapter() && !searchWillScroll) {
        adapter()->scrollToPosition(
            MarkdownViewerAdapter::Position(p_settings.m_lineNumber, QString()));
      }
    } else if (m_editor) {
      m_editor->scrollToLine(p_settings.m_lineNumber, true);
    }
  }

  if (!p_settings.m_searchHighlight.m_isValid) {
    return;
  }

  if (isReadMode()) {
    if (adapter()) {
      adapter()->findText(p_settings.m_searchHighlight.m_patterns,
                          p_settings.m_searchHighlight.m_options,
                          p_settings.m_searchHighlight.m_currentMatchLine);
    }
  } else if (m_editor) {
    const auto result = m_editor->findText(
        p_settings.m_searchHighlight.m_patterns,
        TextViewWindowHelper::toEditorFindFlags(p_settings.m_searchHighlight.m_options), 0, -1,
        p_settings.m_searchHighlight.m_currentMatchLine);
    showFindResult(p_settings.m_searchHighlight.m_patterns, result.m_totalMatches,
                   result.m_currentMatchIndex);
  }
}

// ============ Type Actions ============

void MarkdownViewWindow2::handleTypeAction(int p_action) {
  if (isReadMode() || !m_editor) {
    return;
  }
  switch (p_action) {
  case TypeHeadingNone:
    m_editor->typeHeading(0);
    break;
  case TypeHeading1:
    m_editor->typeHeading(1);
    break;
  case TypeHeading2:
    m_editor->typeHeading(2);
    break;
  case TypeHeading3:
    m_editor->typeHeading(3);
    break;
  case TypeHeading4:
    m_editor->typeHeading(4);
    break;
  case TypeHeading5:
    m_editor->typeHeading(5);
    break;
  case TypeHeading6:
    m_editor->typeHeading(6);
    break;
  case TypeBold:
    m_editor->typeBold();
    break;
  case TypeItalic:
    m_editor->typeItalic();
    break;
  case TypeStrikethrough:
    m_editor->typeStrikethrough();
    break;
  case TypeMark:
    m_editor->typeMark();
    break;
  case TypeUnorderedList:
    m_editor->typeUnorderedList();
    break;
  case TypeOrderedList:
    m_editor->typeOrderedList();
    break;
  case TypeTodoList:
    m_editor->typeTodoList(false);
    break;
  case TypeCheckedTodoList:
    m_editor->typeTodoList(true);
    break;
  case TypeCode:
    m_editor->typeCode();
    break;
  case TypeCodeBlock:
    m_editor->typeCodeBlock();
    break;
  case TypeMath:
    m_editor->typeMath();
    break;
  case TypeMathBlock:
    m_editor->typeMathBlock();
    break;
  case TypeQuote:
    m_editor->typeQuote();
    break;
  case TypeLink:
    m_editor->typeLink();
    break;
  case TypeImage:
    m_editor->typeImage();
    break;
  case TypeTable:
    m_editor->typeTable();
    break;
  default:
    qWarning() << "Unknown type action" << p_action;
    break;
  }
}

// ============ Helpers ============

bool MarkdownViewWindow2::eventFilter(QObject *p_obj, QEvent *p_event) {
  if (p_obj == this) {
    switch (p_event->type()) {
    case QEvent::Show: {
      // ViewSplit2 briefly shows newly mounted background tabs even when not selected.
      const auto *stack = qobject_cast<QStackedWidget *>(parentWidget());
      m_shownAsCurrent = !stack || stack->currentWidget() == this;
      stopInactiveReaderTimer();
      resumeInactiveReader();
      break;
    }
    case QEvent::Hide:
      updateInactiveReaderTimer(true, m_shownAsCurrent);
      break;
    case QEvent::EnabledChange:
      if (isEnabled() && isVisible()) {
        resumeInactiveReader();
      }
      updateInactiveReaderTimer();
      break;
    case QEvent::Close:
      stopInactiveReaderTimer();
      break;
    default:
      break;
    }
  }
  if (p_obj == this && p_event->type() == QEvent::Resize) {
    updateImageOverlayGeometry();
  }
  if (p_obj == m_splitter && p_event->type() == QEvent::Resize && m_pendingDistributeSplitter &&
      m_mode == ViewWindowMode::Edit &&
      m_editViewMode == MarkdownEditorConfig::EditViewMode::EditPreview) {
    // Run after QSplitter::resizeEvent() has updated child sizes.
    QMetaObject::invokeMethod(this, &MarkdownViewWindow2::tryDistributePendingSplitter,
                              Qt::QueuedConnection);
  }
  if (p_obj == this && (p_event->type() == QEvent::Hide || p_event->type() == QEvent::Close ||
                        (p_event->type() == QEvent::EnabledChange && !isEnabled()))) {
    closeImageOverlay();
    if (m_printPending) {
      resetPrinter();
    }
  }
  if (m_presentationRequested && !m_presentationActive) {
    // A first WebEngine view may rebuild its native ancestor, transiently hiding this
    // widget during preparation. setPresentationMode() still cancels a settled hidden view.
    if (p_obj == this &&
        ((p_event->type() == QEvent::Hide && !p_event->spontaneous() && !m_preparingPresentation) ||
         p_event->type() == QEvent::Close ||
         (p_event->type() == QEvent::EnabledChange && !isEnabled()))) {
      setPresentationMode(false);
    } else if ((p_event->type() == QEvent::KeyPress ||
                p_event->type() == QEvent::ShortcutOverride) &&
               static_cast<QKeyEvent *>(p_event)->key() == Qt::Key_Escape &&
               !ButtonPopup::activePopupWidget()) {
      auto *widget = qobject_cast<QWidget *>(p_obj);
      auto *focus = QApplication::focusWidget();
      const bool belongsToView =
          (widget && (widget == this || isAncestorOf(widget)) && widget->window() == window()) ||
          (qobject_cast<QWindow *>(p_obj) && focus && (focus == this || isAncestorOf(focus)) &&
           QApplication::activeWindow() == window());
      if (belongsToView) {
        p_event->accept();
        if (p_event->type() == QEvent::KeyPress) {
          setPresentationMode(false);
        }
        return true;
      }
    }
  }
  if (m_imageReply &&
      (p_event->type() == QEvent::KeyPress || p_event->type() == QEvent::ShortcutOverride) &&
      static_cast<QKeyEvent *>(p_event)->key() == Qt::Key_Escape &&
      !ButtonPopup::activePopupWidget()) {
    auto *widget = qobject_cast<QWidget *>(p_obj);
    auto *focus = QApplication::focusWidget();
    const bool belongsToView =
        (widget && (widget == this || isAncestorOf(widget)) && widget->window() == window()) ||
        (qobject_cast<QWindow *>(p_obj) && focus && (focus == this || isAncestorOf(focus)) &&
         QApplication::activeWindow() == window());
    if (belongsToView) {
      p_event->accept();
      if (p_event->type() == QEvent::KeyPress) {
        closeImageOverlay(true);
      }
      return true;
    }
  }
  if (p_obj == m_splitter) {
    if (p_event->type() == QEvent::Resize || p_event->type() == QEvent::Move) {
      updateImageOverlayGeometry();
    } else if (p_event->type() == QEvent::FocusIn) {
      focusEditor();
    }
  }

  return ViewWindow2::eventFilter(p_obj, p_event);
}

void MarkdownViewWindow2::resetPrinter() {
  m_printPending = false;
  m_printer.reset();
  scheduleReaderTrim();
}

void MarkdownViewWindow2::onPrintFinished(bool p_succeeded) {
  const bool current =
      m_printer && m_printBufferGeneration == getBufferGeneration() && !m_rebindingBuffer;
  resetPrinter();
  if (current) {
    showMessage(p_succeeded ? tr("Printing completed") : tr("Failed to print"));
  }
}

MarkdownViewerAdapter *MarkdownViewWindow2::adapter() const {
  if (m_viewer) {
    return m_viewer->adapter();
  }
  return nullptr;
}

int MarkdownViewWindow2::getEditLineNumber() const {
  if (m_previousMode == ViewWindowMode::Edit && m_editor) {
    return m_editor->getTopLine();
  }
  return -1;
}

int MarkdownViewWindow2::getReadLineNumber() const {
  if (m_previousMode == ViewWindowMode::Read) {
    return adapter() ? adapter()->getTopLineNumber() : m_inactiveReaderState.m_topLineNumber;
  }
  return -1;
}

bool MarkdownViewWindow2::isReadMode() const { return m_mode == ViewWindowMode::Read; }

std::optional<QStringList> MarkdownViewWindow2::getAttachmentScanExcludedPaths() const {
  QString source;
  if (m_rebindingBuffer ||
      !BufferService::fetchEditorContent([this]() { return getLatestContent(); }, &source)) {
    return std::nullopt;
  }
  return m_images.excludedPaths({source}, getBuffer().getResourceBasePath());
}

ViewWindow2::BufferCleanup MarkdownViewWindow2::prepareBufferCleanup(bool p_force, bool p_discard) {
  return m_images.prepareCleanup(*this, p_force, p_discard, m_imageHostController);
}

// ============ Legacy image folder migration ============

void MarkdownViewWindow2::scheduleLegacyImageCheck() {
  if (getBuffer().isEncrypted() || !m_sourceAvailable || m_legacyImageCheckDone) {
    return;
  }

  const auto generation = getBufferGeneration();
  QTimer::singleShot(0, this, [this, generation]() {
    if (generation == getBufferGeneration() && !m_rebindingBuffer) {
      runLegacyImageCheck();
    }
  });
}

void MarkdownViewWindow2::runLegacyImageCheck() {
  // Re-verify the mode FIRST. modeChanged() is synchronous and a slot can flip
  // back to Read before this timer fires; consuming the once-only check in the
  // wrong mode would disable the feature for this bound document.
  if (m_mode != ViewWindowMode::Edit || !m_editor || !m_sourceAvailable ||
      getBuffer().isEncrypted() || m_rebindingBuffer) {
    return;
  }

  if (m_legacyImageCheckDone) {
    return;
  }
  m_legacyImageCheckDone = true;

  auto &buffer = getBuffer();
  if (!buffer.isValid() || buffer.isReadOnly()) {
    return;
  }

  const QString notebookId = buffer.nodeId().notebookId;
  if (notebookId.isEmpty()) {
    // External (non-notebook) file: deleteAsset() has no notebook root to
    // resolve against.
    return;
  }

  const QString assetsFolder = buffer.getAssetsFolder();
  if (assetsFolder.isEmpty()) {
    return;
  }

  auto *notebookSvc = getServices().get<NotebookCoreService>();
  if (!notebookSvc) {
    return;
  }
  const QString notebookRoot = notebookSvc->buildAbsolutePath(notebookId, QString());
  if (notebookRoot.isEmpty() ||
      !LegacyImageMigrationController::isPathContained(notebookRoot, assetsFolder)) {
    // An assets folder configured outside the notebook root is unsupported:
    // deleteAsset() is notebook-root relative. The check is CANONICAL, so an
    // in-notebook junction pointing outside does not slip through. No bar is
    // better than a bar that half-delivers.
    return;
  }

  if (!m_legacyImageController) {
    m_legacyImageController = new LegacyImageMigrationController(getServices(), this);
  }
  if (m_legacyImageController->isOptedOut(notebookId)) {
    return;
  }

  const QString resolved = buffer.resolvedPath();
  if (resolved.isEmpty()) {
    return;
  }

  // Use the same base path as the image tracker.
  const auto refs = LegacyImageMigrationController::detect(
      m_editor->getTextEdit()->document()->toPlainText(), QFileInfo(resolved).path(), assetsFolder);
  if (refs.isEmpty()) {
    return;
  }

  m_legacyImageBar = new LegacyImageMigrationBar(this);
  m_legacyImageBar->setImageCount(refs.size());
  // addToolBar() has already run in setupUI(), which addTopWidget() requires.
  addTopWidget(m_legacyImageBar);

  connect(m_legacyImageBar, &LegacyImageMigrationBar::migrateRequested, this,
          &MarkdownViewWindow2::applyLegacyImageMigration);
  connect(m_legacyImageBar, &LegacyImageMigrationBar::dismissRequested, this, [this]() {
    if (m_legacyImageBar) {
      m_legacyImageBar->deleteLater();
      m_legacyImageBar = nullptr;
    }
  });
  connect(m_legacyImageBar, &LegacyImageMigrationBar::neverRequested, this, [this]() {
    const QString nbId = getBuffer().nodeId().notebookId;
    if (m_legacyImageController && !m_legacyImageController->setOptedOut(nbId)) {
      showMessage(tr("Failed to save the preference."));
    }
    if (m_legacyImageBar) {
      m_legacyImageBar->deleteLater();
      m_legacyImageBar = nullptr;
    }
  });
}

void MarkdownViewWindow2::applyLegacyImageMigration() {
  if (!m_editor || !m_legacyImageController) {
    return;
  }

  auto &buffer = getBuffer();
  if (!buffer.isValid()) {
    return;
  }

  const QString resolved = buffer.resolvedPath();
  const QString assetsFolder = buffer.getAssetsFolder();
  if (resolved.isEmpty() || assetsFolder.isEmpty()) {
    return;
  }

  auto *doc = m_editor->getTextEdit()->document();

  // Re-run detection: the user may have typed since the bar appeared.
  MarkdownLinkRewriter edits(doc->toPlainText());
  const auto refs = LegacyImageMigrationController::detect(
      edits.source(), QFileInfo(resolved).path(), assetsFolder);
  if (refs.isEmpty()) {
    if (m_legacyImageBar) {
      m_legacyImageBar->deleteLater();
      m_legacyImageBar = nullptr;
    }
    return;
  }

  QString err;
  const auto rewrites = LegacyImageMigrationController::stageAssets(
      refs, [this](const QString &p_src) { return getBuffer().insertAsset(p_src); }, assetsFolder,
      [this](const QString &p_abs) { return m_editor->getRelativeLink(p_abs); }, &err);
  if (rewrites.isEmpty()) {
    // All-or-nothing: nothing was copied and nothing was rewritten. Keep the
    // bar so the user can retry.
    MessageBoxHelper::notify(MessageBoxHelper::Warning,
                             err.isEmpty() ? tr("Failed to migrate the images.") : err, this);
    return;
  }

  for (const auto &rw : rewrites) {
    edits.replaceDestination(rw.urlStart, rw.urlEnd, rw.newUrlInLink);
  }
  if (!edits.apply(doc)) {
    for (const auto &rw : rewrites)
      m_images.track(rw.newUrlInLink);
    showMessage(tr("The Markdown destination changed; no repair was applied"));
    return;
  }

  // Push the rewritten text into the vxcore buffer so the in-memory state is
  // coherent immediately. Not fatal on failure — the close-time gate reads the
  // file on DISK and is the real authority.
  auto *bufferSvc = getServices().get<BufferService>();
  if (bufferSvc) {
    if (!buffer.setContentRaw(bufferSvc->encodeContent(buffer.id(), doc->toPlainText()))) {
      qWarning() << "MarkdownViewWindow2: failed to push migrated content into the buffer";
    }
  }

  // Only the staged copies can become obsolete on undo. Migration owns the originals.
  QSet<QString> distinctDestinations;
  for (const auto &rw : rewrites) {
    m_images.migrate(rw.oldUrlInLink, rw.newUrlInLink);
    if (!rw.destAbsolutePath.isEmpty()) {
      distinctDestinations.insert(rw.destAbsolutePath);
    }
  }

  m_pendingLegacyMigration = rewrites;

  // Best-effort, plain Ctrl+S semantics. The return value is NOT a correctness
  // gate — see LegacyImageMigrationController::finalize().
  const QPointer<MarkdownViewWindow2> guard(this);
  const auto generation = getBufferGeneration();
  save();
  if (!guard || generation != getBufferGeneration()) {
    return;
  }

  if (m_legacyImageBar) {
    m_legacyImageBar->deleteLater();
    m_legacyImageBar = nullptr;
  }

  showMessage(tr("Migrated %n image(s) to the assets folder.", "", distinctDestinations.size()));
}

void MarkdownViewWindow2::onTaskListItemToggleRequested(const QString &p_generation,
                                                        int p_lineNumber, bool p_checked) {
  const auto reject = [this, p_generation, p_lineNumber](const QString &p_msg) {
    if (adapter()) {
      adapter()->emitTaskListToggleRejected(p_generation, p_lineNumber);
    }
    if (!p_msg.isEmpty()) {
      showMessage(p_msg);
    }
  };

  if (p_lineNumber < 0 || !m_sourceAvailable || m_rebindingBuffer ||
      (!isReadMode() && m_editViewMode == MarkdownEditorConfig::EditOnly) ||
      p_generation != m_nativeRenderToken || !m_nativeRender->isCurrent(p_generation) ||
      !nativeRenderSourceIsCurrent()) {
    reject(QString());
    return;
  }

  const QScopedValueRollback<bool> applyingToggle(m_applyingTaskToggle, true);
  auto &buffer = getBuffer();
  if (!buffer.isValid()) {
    reject(QString());
    return;
  }
  if (buffer.isReadOnly()) {
    reject(tr("This note is read-only."));
    return;
  }

  auto *bufferSvc = getServices().get<BufferService>();
  if (!bufferSvc) {
    reject(QString());
    return;
  }

  if (m_editor) {
    // Hazard: getLatestContent() returns the editor text whenever the editor
    // exists, even in Read mode. The edit MUST therefore go through the editor
    // document, or the next active-writer pull reverts it.
    auto *doc = m_editor->getTextEdit()->document();
    const auto block = doc->findBlockByNumber(p_lineNumber);
    if (!block.isValid()) {
      reject(QString());
      return;
    }

    const QString newLine =
        MarkdownViewWindowController::rewriteTaskListLine(block.text(), p_checked);
    if (newLine.isNull()) {
      reject(QString());
      return;
    }

    QTextCursor cur(block);
    cur.beginEditBlock();
    cur.setPosition(block.position());
    cur.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
    cur.insertText(newLine);
    cur.endEditBlock();

    if (isReadMode()) {
      // m_propagateEditorToBuffer is false in Read mode, so push explicitly.
      // getText() (not toPlainText()) re-applies the file/platform EOL policy.
      if (!buffer.setContentRaw(bufferSvc->encodeContent(buffer.id(), m_editor->getText()))) {
        // Roll the cursor edit back. Safe: nothing has run since endEditBlock(),
        // so it is still the topmost undo command.
        doc->undo();
        reject(QString());
        return;
      }
      // markDirty + m_editorDirty + statusChanged, so the tab's modified
      // indicator updates immediately. Plain markDirty() emits nothing.
      onEditorContentsChanged();
    }
    // Edit mode: contentsChanged -> onEditorContentsChanged -> markDirty and the
    // preview debounce take over.
  } else {
    // Read mode with no editor: operate on the buffer content directly.
    const QString text = buffer.decode(buffer.getContentRaw());
    QStringList lines = text.split(QLatin1Char('\n'));
    if (p_lineNumber >= lines.size()) {
      reject(QString());
      return;
    }

    const QString newLine =
        MarkdownViewWindowController::rewriteTaskListLine(lines.at(p_lineNumber), p_checked);
    if (newLine.isNull()) {
      reject(QString());
      return;
    }

    lines[p_lineNumber] = newLine;
    const auto updated = lines.join(QLatin1Char('\n'));
    if (!buffer.setContentRaw(bufferSvc->encodeContent(buffer.id(), updated))) {
      reject(QString());
      return;
    }
    // A later edit can restore the exact pre-toggle bytes. They no longer describe
    // the installed checkbox and must not qualify that page for reuse.
    adapter()->updateTaskSource(updated);
    onEditorContentsChanged();
    m_comments->syncSource(updated, true);
  }

  // Do NOT re-render the viewer: the DOM is already correct and a re-render
  // would reset the scroll position. setContentRaw bumped the vxcore content
  // revision, so every sync cache must be advanced to it or the next focus /
  // mode change forces a reload (destroying undo history).
  const int rev = buffer.getRevision();
  m_renderBufferRevision = rev;
  if (m_editor) {
    // The installed checkbox now reflects the editor, not the pre-toggle source bytes.
    m_renderUsesEditor = true;
    m_renderEditorGeneration = m_editor->getHighlighter()->documentGeneration();
  }
  m_viewerBufferRevision = rev;
  m_lastKnownRevision = rev;
  if (m_editor) {
    // Never set this to -1: a forced mismatch makes the next Read->Edit switch
    // call VTextEditor::setText(), which wipes the undo stack.
    m_textEditorBufferRevision = rev;
  }
}

int MarkdownViewWindow2::getCursorPosition() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return m_editor->getTextEdit()->textCursor().blockNumber();
  }
  return -1;
}

int MarkdownViewWindow2::getScrollPosition() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return m_editor->getTextEdit()->verticalScrollBar()->value();
  }
  return -1;
}

ViewWindow2::ViewPositionState MarkdownViewWindow2::capturePositionState() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return captureEditorPositionState(m_editor->getTextEdit());
  }

  ViewPositionState s;
  if (m_mode == ViewWindowMode::Read) {
    // Read mode has no caret; only the top line is preserved.
    s.m_topLineNumber =
        adapter() ? adapter()->getTopLineNumber() : m_inactiveReaderState.m_topLineNumber;
  }
  return s;
}

void MarkdownViewWindow2::restorePositionState(const ViewPositionState &p_state) {
  m_pendingPersistentLine = -1;
  if (pendingSourcePositionIsCurrent()) {
    return;
  }
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    applyEditorPositionState(m_editor->getTextEdit(), p_state);
  } else if (m_mode == ViewWindowMode::Read && p_state.m_topLineNumber >= 0) {
    m_inactiveReaderState.m_topLineNumber = p_state.m_topLineNumber;
    if (auto *a = adapter()) {
      const int line =
          ScrollPreservationPolicy::computeRestoredReadModeLine(p_state.m_topLineNumber);
      if (line >= 0) {
        // Use the PUBLIC scrollToPosition API. The QWebChannel + JS bridge
        // handle async timing internally. Do NOT call the private
        // scrollToLine(int) at adapter.h:224.
        a->scrollToPosition(MarkdownViewerAdapter::Position(line, QString()));
      }
    }
  }
}

ViewPositionHistory::Entry MarkdownViewWindow2::captureHistoryPosition() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return captureTextEditHistoryPosition(m_editor->getTextEdit(), ViewWindowMode::Edit);
  }
  ViewPositionHistory::Entry entry;
  if (m_mode == ViewWindowMode::Read) {
    entry.m_mode = ViewWindowMode::Read;
    entry.m_topLineNumber =
        adapter() ? adapter()->getTopLineNumber() : m_inactiveReaderState.m_topLineNumber;
  }
  return entry;
}

bool MarkdownViewWindow2::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  m_pendingPersistentLine = -1;
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return applyTextEditHistoryPosition(m_editor->getTextEdit(), p_entry);
  }
  if (m_mode == ViewWindowMode::Read) {
    const int targetLine =
        p_entry.hasTopLine() ? p_entry.m_topLineNumber : p_entry.effectiveCursorLine();
    if (targetLine < 0) {
      return false;
    }
    m_inactiveReaderState.m_topLineNumber = targetLine;
    if (auto *a = adapter()) {
      const quint64 requestId = a->replayHistoryLine(targetLine);
      if (requestId == 0) {
        return false;
      }
      m_activeHistoryReplayId = requestId;
      return true;
    }
  }
  return false;
}

bool MarkdownViewWindow2::readerDocumentCurrent() const {
  if (!m_viewer || !m_viewerReady || m_readerResourcesSuspended || m_readerLifecycleClosing ||
      m_nativeLocking || m_rebindingBuffer || !m_sourceAvailable || !getBuffer().isValid() ||
      !adapter()->isDocumentReady() || m_waitingNativeDocument) {
    return false;
  }
  return adapter()->documentGeneration() == m_nativeRenderToken &&
         m_nativeRender->isCurrent(m_nativeRenderToken) && nativeRenderSourceIsCurrent();
}

QJsonObject MarkdownViewWindow2::capturePersistentViewStates() const {
  if (m_rebindingBuffer || !m_sourceAvailable || m_readerLifecycleClosing || !isEnabled() ||
      !getBuffer().isValid() || getBuffer().isEncrypted()) {
    return {};
  }
  if (m_mode == ViewWindowMode::Edit && m_editor && !m_resetTextEditorForNewBuffer) {
    return {{QStringLiteral("markdown.edit"), encodePosition(capturePositionState())}};
  }
  if (!canCaptureReadPosition()) {
    return {};
  }
  return {{QStringLiteral("markdown.read"), encodePosition(capturePositionState())}};
}

bool MarkdownViewWindow2::canCaptureReadPosition() const {
  if (!isReadMode() || m_pendingPersistentLine >= 0 || m_inactiveReaderFileOpenSettings ||
      pendingSourcePositionIsCurrent() || !m_pendingAnchor.isEmpty() || m_presentationRequested) {
    return false;
  }
  if (m_readerResourcesSuspended) {
    return m_inactiveReaderState.m_persistentReadRevision >= 0 &&
           m_inactiveReaderState.m_persistentReadRevision == getBuffer().getRevision() &&
           m_inactiveReaderState.m_topLineNumber >= 0;
  }
  return !m_restoreReaderStatePending && readerDocumentCurrent() && !m_viewer->isHidden() &&
         adapter()->getTopLineNumber() >= 0;
}

void MarkdownViewWindow2::restorePersistentViewStates(const QJsonObject &p_states) {
  m_pendingPersistentLine = -1;
  if (m_rebindingBuffer || !m_sourceAvailable || m_readerLifecycleClosing || !isEnabled() ||
      !getBuffer().isValid() || getBuffer().isEncrypted() || pendingSourcePositionIsCurrent() ||
      !m_pendingAnchor.isEmpty() || m_inactiveReaderFileOpenSettings) {
    return;
  }
  if (m_mode == ViewWindowMode::Edit && m_editor && !m_resetTextEditorForNewBuffer) {
    const auto state = decodePosition(p_states.value(QStringLiteral("markdown.edit")).toObject());
    if (!state.hasCursor()) {
      return;
    }
    applyEditorPositionState(m_editor->getTextEdit(), state);
    if (m_editViewMode != MarkdownEditorConfig::EditViewMode::EditPreview) {
      return;
    }
    // A live preview follows the restored source, never a previous Read-mode snapshot.
    m_pendingPersistentLine = m_editor->getTopLine();
  } else if (isReadMode()) {
    // ViewArea2 restores on the first Show, before our own filter recreates an evicted reader.
    m_pendingPersistentLine = p_states.value(QStringLiteral("markdown.read"))
                                  .toObject()
                                  .value(QStringLiteral("topLine"))
                                  .toInt(-1);
  }
  applyPendingPersistentLine();
}

void MarkdownViewWindow2::applyPendingPersistentLine() {
  if (m_pendingPersistentLine < 0) {
    return;
  }
  if (!persistentRestoreAllowed() || m_presentationRequested || m_imageOverlay ||
      pendingSourcePositionIsCurrent() || !m_pendingAnchor.isEmpty() ||
      m_inactiveReaderFileOpenSettings) {
    m_pendingPersistentLine = -1;
    return;
  }
  if (m_restoreReaderStatePending || !readerDocumentCurrent() || !m_viewer->isVisible() ||
      !isEnabled()) {
    return;
  }
  const int line = isReadMode() ? m_pendingPersistentLine : m_editor->getTopLine();
  m_pendingPersistentLine = -1;
  adapter()->restorePersistentLine(line);
}

void MarkdownViewWindow2::updateImageHostMenu() {
  if (!m_imageHostMenu) {
    return;
  }
  m_imageHostMenu->clear();

  auto *actionGroup = new QActionGroup(m_imageHostMenu);

  // "Local" option (no image host).
  auto *localAct = actionGroup->addAction(tr("Local"));
  localAct->setCheckable(true);
  localAct->setData(QString());
  m_imageHostMenu->addAction(localAct);

  if (m_imageHostController) {
    auto providers = m_imageHostController->getProviders();
    auto *defaultProvider = m_imageHostController->getDefaultProvider();
    for (auto *provider : providers) {
      auto *act = actionGroup->addAction(provider->getName());
      act->setCheckable(true);
      act->setData(provider->getName());
      m_imageHostMenu->addAction(act);
      if (provider == defaultProvider) {
        act->setChecked(true);
      }
    }
    if (!defaultProvider) {
      localAct->setChecked(true);
    }
  } else {
    localAct->setChecked(true);
  }
}

void MarkdownViewWindow2::handleImageHostChanged(const QString &p_providerName) {
  if (getBuffer().isEncrypted() || !m_imageHostController) {
    return;
  }
  if (p_providerName.isEmpty()) {
    // "Local" selected — clear image host on editor.
    m_editor->setImageHostController(nullptr);
  } else {
    m_imageHostController->setDefaultProvider(p_providerName);
    m_editor->setImageHostController(m_imageHostController);
  }
}
