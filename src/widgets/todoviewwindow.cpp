#include "todoviewwindow.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QHideEvent>
#include <QJsonObject>
#include <QKeyEvent>
#include <QListView>
#include <QPointer>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShowEvent>
#include <QTextBlock>
#include <QTextCodec>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QUrl>

#include <stdexcept>
#include <utility>

#include <controllers/notelinkcontroller.h>
#include <controllers/todoviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/logging.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <gui/utils/externallinkconfirmation.h>
#include <utils/urlutils.h>
#include <vtextedit/textutils.h>
#include <vxcore/notebook_json_keys.h>

#include "editors/simplemarkdowneditor.h"
#include "editors/todoeditor.h"
#include "inlinebanner.h"
#include "linkpreviewoverlay.h"
#include "viewwindowtoolbarhelper2.h"

using namespace vnotex;

namespace {
QString normalizedSource(QString p_source) {
  vte::TextUtils::transformLineEnding(p_source, vte::LineEnding::CRLF, vte::LineEnding::LF);
  vte::TextUtils::transformLineEnding(p_source, vte::LineEnding::CR, vte::LineEnding::LF);
  return p_source;
}
} // namespace

TodoViewWindow::TodoViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                               QWidget *p_parent, ViewWindowMode p_mode)
    : ViewWindow2(p_services, p_buffer, p_parent), m_images(p_services) {
  NoteOpenTrace perf("todo.construct", true);
  setObjectName(QStringLiteral("todoViewWindow"));
  setLayoutMode(ViewWindowLayoutMode::FullWidth);
  m_mode = p_mode;
  m_buffers = p_services.get<BufferService>();
  m_boundBufferId = p_buffer.id();
  m_boundGeneration = getBufferGeneration();

  m_sourceDocument = new QTextDocument(this);
  m_sourceDocument->setObjectName(QStringLiteral("todoSourceDocument"));

  m_controller = new TodoViewWindowController(p_services, m_sourceDocument, p_buffer, this);
  perf.checkpoint("controller_done");
  m_noteLinkController = new NoteLinkController(p_services, this);
  connect(m_noteLinkController, &NoteLinkController::statusMessage, this,
          [this](const QString &p_message) { showMessage(p_message); });
  m_controller->setMutationGuard([this]() { return admitMutation(); });
  m_controller->setArchiveContext(reinterpret_cast<quintptr>(this), [this](const QString &p_text) {
    QString text = p_text;
    vte::TextUtils::transformLineEnding(text, vte::LineEnding::LF, m_lineEnding);
    // Initial archive bytes retain this file's ending/codec, not notebook/git save overrides.
    const auto encoding = getBuffer().encoding();
    if (encoding.compare(QLatin1String("UTF-8"), Qt::CaseInsensitive) == 0)
      return text.toUtf8();
    auto *codec = QTextCodec::codecForName(encoding.toUtf8());
    return codec ? codec->fromUnicode(text) : text.toUtf8();
  });
  perf.checkpoint("planner_begin");
  m_todoEditor = new TodoEditor(p_services, this);
  perf.checkpoint("planner_done");
  m_todoEditor->setObjectName(QStringLiteral("todoEditor"));
  m_todoEditor->bindController(m_controller);
  perf.checkpoint("bind_controller_done");
  updateNoteDocumentContext();
  setCentralWidget(m_todoEditor);
  setFocusProxy(m_todoEditor);
  setupToolBar();

  m_diagnosticBanner = new InlineBanner(this);
  m_diagnosticBanner->setObjectName(QStringLiteral("todoDiagnosticBanner"));
  m_diagnosticBanner->setAccessibleName(tr("TODO source diagnostic"));
  m_diagnosticBanner->setSeverity(InlineBanner::Severity::Error);
  addTopWidget(m_diagnosticBanner);
  m_diagnosticBanner->hide();

  connect(m_sourceDocument, &QTextDocument::contentsChanged, this, [this]() {
    if (!m_loading && m_sourceAvailable) {
      onEditorContentsChanged();
    }
  });
  connect(m_controller, &TodoViewWindowController::documentChanged, this, [this]() {
    m_pendingTaskScroll = {};
    if (!m_loading) {
      updateDiagnostics();
      updateEditability();
    }
  });
  connect(m_controller, &TodoViewWindowController::selectionChanged, this, [this]() {
    m_pendingTaskScroll = {};
    if (!m_loading && !m_waitingForSource) {
      recordPositionHistory();
    }
  });
  connect(m_controller, &TodoViewWindowController::projectionChanged, this, [this]() {
    if (!m_loading && !m_waitingForSource) {
      recordPositionHistory();
    }
  });
  connect(m_controller, &TodoViewWindowController::operationRejected, this,
          [this](const QString &p_message) { showMessage(p_message); });
  connect(m_controller, &TodoViewWindowController::archiveAssetsCommitted, this,
          [this](const QVector<ArchivedAsset> &p_assets) { m_images.trackArchive(p_assets); });
  connect(m_controller, &TodoViewWindowController::tasksArchived, this,
          [this](const QString &p_path) {
            // The controller reports success only after this writer's durable source save.
            m_editorDirty = false;
            setModified(false);
            emit statusChanged();
            showMessage(tr("Completed tasks archived to %1").arg(p_path));
          });
  connect(m_todoEditor, &TodoEditor::undoRequested, this, &TodoViewWindow::undo);
  connect(m_todoEditor, &TodoEditor::redoRequested, this, &TodoViewWindow::redo);
  connect(m_todoEditor, &TodoEditor::messageRequested, this,
          [this](const QString &p_message) { showMessage(p_message); });
  connect(m_todoEditor, &TodoEditor::imageInserted, this,
          [this](const QString &p_url) { m_images.track(p_url); });
  connect(m_todoEditor, &TodoEditor::linkActivated, this,
          [this](const QString &p_url, SimpleMarkdownEditor::LinkActivationType p_activationType) {
            handleOpenLink(p_url, p_activationType ==
                                      SimpleMarkdownEditor::LinkActivationType::ContextMenu);
          });
  connect(m_todoEditor, &TodoEditor::createdLinkInserted, this,
          &ViewWindow2::previewCreatedLinkTarget);
  connect(this, &ViewWindow2::statusChanged, this, [this]() { updateEditability(); });
  connect(this, &ViewWindow2::focused, this, [this](ViewWindow2 *) {
    updateToday();
    updateEditability();
  });

  m_dayTimer = new QTimer(this);
  m_dayTimer->setInterval(60000);
  connect(m_dayTimer, &QTimer::timeout, this, [this]() {
    if (isVisible() && m_boundGeneration == getBufferGeneration()) {
      updateToday();
    }
  });

  // The controller initially sees the empty editor, not the incoming file.
  // Establish its first real projection only after loading that file below.
  if (m_buffers) {
    connect(m_buffers->asQObject(), SIGNAL(bufferPublicationChanged(QString)), this,
            SLOT(handleBufferPublicationChanged(QString)));
    registerSnapshotWriter();
  }
  perf.checkpoint("wiring_and_snapshot_writer_done");
  m_controller->setBuffer(p_buffer);
  perf.checkpoint("set_buffer_done");
  syncEditorFromBuffer();
  perf.checkpoint("source_sync_done");
  setupShortcuts();
  perf.checkpoint("shortcuts_done");
  qApp->installEventFilter(this);
}

TodoViewWindow::~TodoViewWindow() {
  qApp->removeEventFilter(this);
  m_loading = true;
  m_controller->setMutationGuard({});
  if (m_buffers) {
    disconnect(m_buffers->asQObject(), nullptr, this, nullptr);
    m_buffers->unregisterActiveWriter(getBuffer().id(), reinterpret_cast<quintptr>(this));
    m_buffers->revokeSnapshotWriter(m_snapshotWriterToken);
  }
}

bool TodoViewWindow::aboutToClose(bool p_force) {
  clearPendingAnchor();
  const bool accepted = ViewWindow2::aboutToClose(p_force);
  if (accepted) {
    finalizeBufferNoteLinks();
  }
  return accepted;
}

void TodoViewWindow::registerSnapshotWriter() {
  if (!m_buffers)
    return;
  m_buffers->revokeSnapshotWriter(m_snapshotWriterToken);
  m_snapshotWriterToken = 0;
  if (!m_boundBufferId.isEmpty()) {
    m_buffers->forceAutoSave(m_boundBufferId);
    m_snapshotWriterToken = m_buffers->registerSnapshotWriter(
        m_boundBufferId, this, reinterpret_cast<quintptr>(this),
        [this]() { return m_sourceAvailable ? m_sourceBufferRevision : -1; });
  }
}

void TodoViewWindow::requestSourceRefresh() const {
  m_refreshPending = true;
  if (m_refreshQueued || m_loading)
    return;
  m_refreshQueued = true;
  const QPointer<TodoViewWindow> window(const_cast<TodoViewWindow *>(this));
  const auto generation = getBufferGeneration();
  const auto bufferId = m_boundBufferId;
  QMetaObject::invokeMethod(
      window.data(),
      [window, generation, bufferId]() {
        if (!window || window->getBufferGeneration() != generation ||
            window->m_boundBufferId != bufferId)
          return;
        window->m_refreshQueued = false;
        if (!window->m_refreshPending || window->m_loading || !window->m_buffers)
          return;
        const auto publication =
            window->m_buffers->snapshotPublication(bufferId, window->m_snapshotWriterToken);
        if (!publication.live) {
          window->m_sourceAvailable = false;
          window->m_waitingForSource = false;
          window->m_refreshPending = false;
        } else if (window->reconcileBufferRevision()) {
          // A foreign pending attempt may have failed without changing source. An
          // own publication must not replace a newer local draft with older bytes.
          window->m_refreshPending = false;
          window->m_waitingForSource = false;
          window->applyPendingAnchor();
          window->m_pendingAnchorApplied = false;
        } else if (publication.busy) {
          window->m_waitingForSource = true;
          // Completion/queue-state notification wakes us; never poll raw core data.
        } else {
          window->syncEditorFromBufferPreservingPosition();
          return;
        }
        window->updateDiagnostics();
        window->updateEditability();
      },
      Qt::QueuedConnection);
}

void TodoViewWindow::handleBufferPublicationChanged(const QString &p_bufferId) {
  if (p_bufferId != m_boundBufferId || m_loading || !m_buffers)
    return;
  if (m_refreshPending || !m_sourceAvailable)
    requestSourceRefresh();
  updateEditability();
}

void TodoViewWindow::syncEditorFromBuffer() {
  NoteOpenTrace perf("todo.load_source", true);
  if (!m_buffers)
    return;
  m_pendingAnchorApplied = false;
  const auto before = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  perf.checkpoint("publication_snapshot_done");
  // Focus can return after our worker publishes but before its GUI notifications.
  // An admitted own publication must not reload the document or retire its undo history.
  if (reconcileBufferRevision()) {
    m_lastKnownRevision = m_sourceBufferRevision;
    updateEditability();
    m_pendingAnchorApplied = applyPendingAnchor();
    return;
  }
  perf.checkpoint("revision_reconciliation_done");
  if (before.live && before.busy) {
    m_waitingForSource = true;
    m_refreshPending = true;
    m_loading = false;
    m_controller->setSourceRefreshEnabled(false);
    m_controller->setEditable(false);
    m_todoEditor->setEditable(false);
    requestSourceRefresh();
    updateDiagnostics();
    updateEditability();
    return;
  }

  m_loading = true;
  m_todoEditor->invalidateGestures();
  m_controller->endCoalescing();
  m_controller->setSourceRefreshEnabled(false);
  m_controller->setEditable(false);
  m_todoEditor->setEditable(false);
  m_waitingForSource = false;
  m_refreshPending = false;

  VxCoreError error = VXCORE_ERR_INVALID_STATE;
  perf.checkpoint("read_raw_begin");
  const auto raw = before.live ? getBuffer().getContentRaw(&error) : QByteArray();
  perf.checkpoint("read_raw_done");
  const auto after = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  perf.checkpoint("publication_recheck_done");
  if (after.live && (after.busy || after.bufferEpoch != before.bufferEpoch)) {
    m_waitingForSource = true;
    m_loading = false;
    requestSourceRefresh();
    updateDiagnostics();
    updateEditability();
    return;
  }
  m_sourceAvailable = getBuffer().isValid() && after.live && error == VXCORE_OK;
  m_originalSource = m_sourceAvailable ? getBuffer().decode(raw) : QString();
  perf.checkpoint("decode_done");
  m_originalNormalizedSource = normalizedSource(m_originalSource);
  perf.checkpoint("normalize_endings_done");
  m_lineEnding = m_originalSource.isEmpty() ? vte::LineEnding::LF
                                            : vte::TextUtils::detectLineEnding(m_originalSource);
  perf.checkpoint("detect_endings_done");
  m_sourceDocument->setPlainText(m_originalNormalizedSource);
  perf.checkpoint("set_text_done");
  m_sourceDocument->clearUndoRedoStacks();
  m_sourceDocument->setModified(m_sourceAvailable && getBuffer().isModified());
  if (m_sourceAvailable) {
    m_images.bind(getBuffer(), &m_originalSource);
    m_bufferEpoch = after.bufferEpoch;
    m_sourceBufferRevision = after.coreRevision;
    m_sourceWriterToken = after.writerToken;
  }
  m_lastKnownRevision = m_sourceBufferRevision;
  m_editorDirty = false;
  perf.checkpoint("source_projection_begin");
  m_controller->setSourceRefreshEnabled(true);
  perf.checkpoint("source_projection_done");
  m_loading = false;
  updateToday();
  perf.checkpoint("today_done");
  updateDiagnostics();
  perf.checkpoint("diagnostics_done");
  updateEditability();
  m_pendingAnchorApplied = applyPendingAnchor();
}

bool TodoViewWindow::reconcileBufferRevision() const {
  const auto &buffer = getBuffer();
  if (!m_buffers || !m_sourceAvailable || !buffer.isValid() || buffer.id() != m_boundBufferId ||
      getBufferGeneration() != m_boundGeneration)
    return false;
  const auto publication = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  if (!publication.live || publication.bufferEpoch != m_bufferEpoch || publication.foreignPending ||
      (publication.busy && !publication.ownPending))
    return false;
  const bool ownPublication =
      m_snapshotWriterToken && publication.writerToken == m_snapshotWriterToken;
  if (publication.coreRevision == m_sourceBufferRevision) {
    // Memory publication can change ownership without changing bytes or revision.
    if (!ownPublication && publication.writerToken != m_sourceWriterToken)
      return false;
  } else {
    if (!ownPublication || publication.chainStartRevision > m_sourceBufferRevision ||
        publication.coreRevision < m_sourceBufferRevision)
      return false;
    m_sourceBufferRevision = publication.coreRevision;
  }
  // An own zero-delta publication also retires the previously accepted foreign token.
  m_sourceWriterToken = publication.writerToken;
  return true;
}

QString TodoViewWindow::getLatestContent() const {
  if (!m_sourceAvailable || !m_buffers ||
      !m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken).live) {
    requestSourceRefresh();
    throw std::runtime_error("The note source is unavailable");
  }
  if (!reconcileBufferRevision()) {
    requestSourceRefresh();
    throw std::runtime_error(
        "The TODO source is changing in another view; please retry after refresh");
  }
  auto source = m_sourceDocument->toPlainText();
  // Modified flags are cleared by save/autosave; only actual text equality
  // proves that returning the original line-ending spelling is still correct.
  if (source == m_originalNormalizedSource)
    return m_originalSource;
  vte::TextUtils::transformLineEnding(source, vte::LineEnding::LF, m_lineEnding);
  return source;
}

bool TodoViewWindow::canEditSource() const {
  const auto &buffer = getBuffer();
  if (m_loading || m_bindingBuffer || !m_sourceAvailable || !isEnabled() ||
      getMode() != ViewWindowMode::Edit || !buffer.isValid() || buffer.isReadOnly() ||
      buffer.id() != m_boundBufferId || getBufferGeneration() != m_boundGeneration || !m_buffers)
    return false;
  const auto publication = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  return publication.live && !publication.foreignPending &&
         (!publication.busy || publication.ownPending);
}

void TodoViewWindow::updateEditability() {
  if (!m_controller || !m_todoEditor || m_updatingEditability) {
    return;
  }
  const QScopedValueRollback<bool> updating(m_updatingEditability, true);
  if (!m_loading) {
    // Base autosave notifications reach every view, not only the active writer.
    // Restore the last loaded/verified-own base, never an observed foreign stamp.
    const bool current = reconcileBufferRevision();
    m_lastKnownRevision = m_sourceBufferRevision;
    if (m_buffers) {
      const auto publication =
          m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
      if (publication.live && publication.foreignPending && !m_waitingForSource) {
        m_waitingForSource = true;
        requestSourceRefresh();
        updateDiagnostics();
      } else if (current && m_waitingForSource) {
        m_waitingForSource = false;
        updateDiagnostics();
      } else if (m_sourceAvailable && publication.live && !publication.busy && !current &&
                 !m_refreshPending && ownsWidget(QApplication::focusWidget())) {
        requestSourceRefresh();
      }
    }
  }
  const bool editable = canEditSource();
  const bool tasksEditable = editable && m_controller->getDocument().isValid();
  m_controller->setEditable(tasksEditable);
  m_todoEditor->setEditable(tasksEditable);
}

bool TodoViewWindow::admitMutation() {
  if (!canEditSource()) {
    updateEditability();
    return false;
  }
  if (!reconcileBufferRevision()) {
    // Refuse the captured gesture; the base reload/position path refreshes the
    // source, but this call never replays an old row/index on the new snapshot.
    m_controller->endCoalescing();
    syncEditorFromBufferPreservingPosition();
    showMessage(tr("The document changed in another view. Please try again."));
    return false;
  }
  m_lastKnownRevision = m_sourceBufferRevision;
  return true;
}

void TodoViewWindow::setModified(bool p_modified) {
  if (!m_sourceDocument) {
    return;
  }
  m_sourceDocument->setModified(p_modified);
  if (!m_loading) {
    updateEditability();
  }
}

void TodoViewWindow::setMode(ViewWindowMode p_mode) {
  const bool changed = m_mode != p_mode;
  if (changed && !m_bindingBuffer && !m_loading) {
    emit persistentViewStateRequested();
  }
  m_mode = p_mode;
  m_controller->endCoalescing();
  updateEditability();
  if (changed) {
    emit modeChanged();
  }
}

void TodoViewWindow::updateDiagnostics() {
  QStringList messages;
  m_diagnosticBanner->setSeverity(m_waitingForSource ? InlineBanner::Severity::Info
                                                     : InlineBanner::Severity::Error);
  if (m_waitingForSource) {
    messages.append(tr("Waiting for another view to finish saving this document"));
  } else if (!m_sourceAvailable) {
    messages.append(tr("The note source is unavailable. Reload the document to try again."));
  } else {
    for (const auto &diagnostic : m_controller->getDocument().m_diagnostics) {
      messages.append(tr("Line %1: %2").arg(diagnostic.m_line).arg(diagnostic.m_message));
    }
    if (!messages.isEmpty()) {
      messages.append(tr("Correct the task data at its source, then reload this document."));
    }
  }
  m_diagnosticBanner->setText(messages.join(QLatin1Char('\n')));
  m_diagnosticBanner->setVisible(!messages.isEmpty());
}

void TodoViewWindow::undo() {
  if (!admitMutation()) {
    return;
  }
  m_controller->endCoalescing();
  m_sourceDocument->undo();
  m_controller->refreshFromSource();
  updateDiagnostics();
  updateEditability();
}

void TodoViewWindow::redo() {
  if (!admitMutation()) {
    return;
  }
  m_controller->endCoalescing();
  m_sourceDocument->redo();
  m_controller->refreshFromSource();
  updateDiagnostics();
  updateEditability();
}

void TodoViewWindow::updateToday() {
  if (m_controller) {
    m_controller->setToday(QDate::currentDate());
  }
}

void TodoViewWindow::showEvent(QShowEvent *p_event) {
  ViewWindow2::showEvent(p_event);
  updateToday();
  scheduleTaskScroll();
  m_dayTimer->start();
}

void TodoViewWindow::hideEvent(QHideEvent *p_event) {
  m_dayTimer->stop();
  m_controller->endCoalescing();
  ViewWindow2::hideEvent(p_event);
}

void TodoViewWindow::changeEvent(QEvent *p_event) {
  ViewWindow2::changeEvent(p_event);
  if (p_event->type() == QEvent::EnabledChange) {
    updateEditability();
  } else if (p_event->type() == QEvent::ActivationChange && isActiveWindow()) {
    updateToday();
  }
}

bool TodoViewWindow::ownsWidget(const QWidget *p_widget) const {
  if (!p_widget || p_widget->window() != window()) {
    return false;
  }
  for (auto *widget = p_widget; widget; widget = widget->parentWidget()) {
    if (qobject_cast<const LinkPreviewOverlay *>(widget)) {
      return false;
    }
    if (auto *view = qobject_cast<const ViewWindow2 *>(widget)) {
      return view == this;
    }
  }
  return false;
}

bool TodoViewWindow::eventFilter(QObject *p_object, QEvent *p_event) {
  auto *widget = qobject_cast<QWidget *>(p_object);
  if (!m_controller || !ownsWidget(widget)) {
    return ViewWindow2::eventFilter(p_object, p_event);
  }
  if (p_event->type() == QEvent::FocusOut) {
    m_controller->endCoalescing();
  }
  if (p_event->type() == QEvent::ShortcutOverride || p_event->type() == QEvent::KeyPress) {
    if (const auto *focused = QApplication::focusWidget(); focused && !ownsWidget(focused)) {
      return ViewWindow2::eventFilter(p_object, p_event);
    }
    auto *key = static_cast<QKeyEvent *>(p_event);
    const bool undoKey = key->matches(QKeySequence::Undo);
    const bool redoKey = key->matches(QKeySequence::Redo);
    if ((undoKey || redoKey) && m_todoEditor->isAncestorOf(widget) &&
        widget->window() == window()) {
      // The native editor owns local field history and forwards committed source history.
      return false;
    }
    const bool findKey = key->matches(QKeySequence::Find);
    const bool replaceKey = key->matches(QKeySequence::Replace);
    if (undoKey || redoKey || findKey || replaceKey) {
      key->accept();
      if (p_event->type() == QEvent::KeyPress && isEnabled()) {
        if (undoKey) {
          undo();
        } else if (redoKey) {
          redo();
        } else if (replaceKey) {
          showMessage(tr("Edit task fields to change this document."));
        } else {
          showFindAndReplaceWidget();
        }
      }
      return true;
    }
  }
  return ViewWindow2::eventFilter(p_object, p_event);
}

void TodoViewWindow::showFindAndReplaceWidget() { m_todoEditor->focusSearch(); }

void TodoViewWindow::handleFindNext(const QStringList &p_texts, FindOptions) {
  m_controller->setSearch(p_texts.isEmpty() ? QString() : p_texts.constFirst());
  m_todoEditor->focusSearch();
}

void TodoViewWindow::handleReplace(const QString &, FindOptions, const QString &) {
  showMessage(tr("Edit task fields to change this document."));
}

void TodoViewWindow::handleReplaceAll(const QString &p_text, FindOptions p_options,
                                      const QString &p_replaceText) {
  handleReplace(p_text, p_options, p_replaceText);
}

QString TodoViewWindow::selectedText() const { return m_todoEditor->selectedText(); }

int TodoViewWindow::getCursorPosition() const {
  const auto &document = m_controller->getDocument();
  const auto *item = document.findItem(m_controller->getSelectedItemKey());
  return item ? item->m_line - 1 : -1;
}

int TodoViewWindow::getScrollPosition() const {
  return m_todoEditor->getTaskView()->verticalScrollBar()->value();
}

ViewWindow2::ViewPositionState TodoViewWindow::capturePositionState() const {
  ViewPositionState state;
  const auto *bar = m_todoEditor->getTaskView()->verticalScrollBar();
  state.m_scrollValue = bar->value();
  state.m_scrollMax = bar->maximum();
  state.m_cursorLine = getCursorPosition();
  state.m_cursorPositionInBlock = 0;
  return state;
}

void TodoViewWindow::restorePositionState(const ViewPositionState &p_state) {
  if (m_pendingAnchorApplied) {
    m_pendingAnchorApplied = false;
    return;
  }
  if (p_state.m_scrollValue >= 0) {
    auto *bar = m_todoEditor->getTaskView()->verticalScrollBar();
    const int value =
        p_state.m_scrollMax > 0
            ? qRound(qreal(p_state.m_scrollValue) * bar->maximum() / p_state.m_scrollMax)
            : p_state.m_scrollValue;
    bar->setValue(value);
  }
}

ViewPositionHistory::Entry TodoViewWindow::captureHistoryPosition() const {
  if (m_loading || m_waitingForSource || !m_controller) {
    return {};
  }
  auto snapshot = m_controller->captureNavigationSnapshot();
  if (snapshot.isEmpty()) {
    return {};
  }
  if (m_todoEditor && m_todoEditor->getTaskView()) {
    const auto *bar = m_todoEditor->getTaskView()->verticalScrollBar();
    snapshot.insert(QStringLiteral("scrollValue"), bar->value());
    snapshot.insert(QStringLiteral("scrollMax"), bar->maximum());
  }
  ViewPositionHistory::Entry entry;
  entry.m_mode = m_mode;
  entry.m_anchorKey = QStringLiteral("%1|%2|%3|%4|%5|%6")
                          .arg(snapshot.value(QStringLiteral("view")).toInt())
                          .arg(snapshot.value(QStringLiteral("listKey")).toString(),
                               snapshot.value(QStringLiteral("selectedItemKey")).toString(),
                               snapshot.value(QStringLiteral("search")).toString(),
                               snapshot.value(QStringLiteral("tag")).toString(),
                               snapshot.value(QStringLiteral("dueDate")).toString());
  entry.m_customState = snapshot;
  return entry;
}

bool TodoViewWindow::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  if (m_loading || m_waitingForSource || !m_controller || !p_entry.hasCustomState()) {
    return false;
  }
  if (!m_controller->restoreNavigationSnapshot(p_entry.m_customState)) {
    return false;
  }
  const int scrollValue = p_entry.m_customState.value(QStringLiteral("scrollValue")).toInt(-1);
  const int scrollMax = p_entry.m_customState.value(QStringLiteral("scrollMax")).toInt(-1);
  if (scrollValue >= 0 && m_todoEditor && m_todoEditor->getTaskView()) {
    auto *bar = m_todoEditor->getTaskView()->verticalScrollBar();
    const int value =
        scrollMax > 0 ? qRound(qreal(scrollValue) * bar->maximum() / scrollMax) : scrollValue;
    bar->setValue(value);
  }
  return true;
}

QJsonObject TodoViewWindow::capturePersistentViewStates() const {
  if (m_loading || m_waitingForSource || !reconcileBufferRevision()) {
    return {};
  }
  auto position = m_controller->captureViewPosition();
  if (position.isEmpty()) {
    return {};
  }
  const auto &projection = m_controller->getProjection();
  if (projection.m_search.isEmpty() && projection.m_tag.isEmpty() &&
      !projection.m_dueDate.isValid()) {
    // An unopened background tab still has its saved geometry, not a laid-out viewport.
    const bool pending = m_pendingTaskScroll.hasScroll() && persistentRestoreAllowed();
    const auto *bar = m_todoEditor->getTaskView()->verticalScrollBar();
    position.insert(QStringLiteral("scrollValue"),
                    pending ? m_pendingTaskScroll.m_scrollValue : bar->value());
    position.insert(QStringLiteral("scrollMax"),
                    pending ? m_pendingTaskScroll.m_scrollMax : bar->maximum());
  }
  return {{QStringLiteral("todo"), position}};
}

void TodoViewWindow::restorePersistentViewStates(const QJsonObject &p_states) {
  const auto position = p_states.value(QStringLiteral("todo")).toObject();
  if (position.isEmpty() || !m_pendingAnchor.isEmpty() || !m_buffers) {
    return;
  }
  if (m_waitingForSource || !reconcileBufferRevision()) {
    if (m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken).live) {
      m_pendingPersistentPosition = position;
      requestSourceRefresh();
    }
    return;
  }
  applyPersistentPosition(position);
}

bool TodoViewWindow::applyPersistentPosition(const QJsonObject &p_position) {
  if (!m_controller->restoreViewPosition(p_position)) {
    return false;
  }
  const int value = p_position.value(QStringLiteral("scrollValue")).toInt(-1);
  const int maximum = p_position.value(QStringLiteral("scrollMax")).toInt(-1);
  if (value >= 0 && maximum > 0 && value <= maximum) {
    m_pendingTaskScroll.m_scrollValue = value;
    m_pendingTaskScroll.m_scrollMax = maximum;
    scheduleTaskScroll();
  }
  return true;
}

void TodoViewWindow::scheduleTaskScroll() {
  if (!isVisible() || !m_pendingTaskScroll.hasScroll()) {
    return;
  }
  // QListView defers word-wrapped row layout after model resets and tab activation.
  QTimer::singleShot(0, this, [this, generation = getBufferGeneration()]() {
    if (generation != getBufferGeneration() || !isVisible() || !m_pendingTaskScroll.hasScroll()) {
      return;
    }
    const auto scroll = std::exchange(m_pendingTaskScroll, {});
    if (persistentRestoreAllowed() && reconcileBufferRevision()) {
      m_todoEditor->getTaskView()->doItemsLayout();
      restorePositionState(scroll);
    }
  });
}

bool TodoViewWindow::navigateToSourcePosition(const SourcePosition &p_position) {
  clearPendingAnchor();
  if (!m_sourceAvailable || !m_controller->getDocument().isValid()) {
    return false;
  }
  const auto cursor = sourcePositionCursor(m_sourceDocument, p_position);
  if (cursor.isNull()) {
    return false;
  }
  // The projection uses the editor's offsets, including a retained leading BOM.
  const QPointer<QWidget> focus = QApplication::focusWidget();
  const bool applied = navigateToSourceOffset(cursor.selectionStart());
  if (focus && focus->isVisible() && focus->isEnabled()) {
    focus->setFocus(Qt::OtherFocusReason);
  } else if (!focus && QApplication::focusWidget()) {
    QApplication::focusWidget()->clearFocus();
  }
  return applied;
}

void TodoViewWindow::fetchNavigationTargets(NavigationTargetsCallback p_callback) {
  if (!p_callback) {
    return;
  }
  const QPointer<TodoViewWindow> self(this);
  const auto current = [self, generation = getBufferGeneration(), mode = m_mode]() {
    return self && self->isVisible() && self->isEnabled() && self->m_mode == mode &&
           self->getBufferGeneration() == generation && self->reconcileBufferRevision();
  };
  if (!current()) {
    p_callback({});
    return;
  }
  auto targets = m_todoEditor->getNavigationTargets();
  for (auto &target : targets) {
    target.m_activate = [current, activate = std::move(target.m_activate)]() {
      if (current()) {
        activate();
      }
    };
  }
  p_callback(std::move(targets));
}

void TodoViewWindow::applyFileOpenSettings(const FileOpenSettings &p_settings) {
  // Replacement applies the resolved open mode; ordinary navigation on an existing
  // tab retains its Read/Edit choice unless the request forces a mode.
  if (p_settings.m_forceMode || m_bindingBuffer) {
    m_bindingBuffer = false;
    setMode(p_settings.m_mode);
  }
  clearPendingAnchor();
  if (!p_settings.m_anchor.isEmpty()) {
    if (m_sourceAvailable && reconcileBufferRevision()) {
      if (m_controller->revealTask(p_settings.m_anchor)) {
        m_todoEditor->focusTasks(true);
      }
    } else if (m_buffers && !m_boundBufferId.isEmpty() &&
               m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken).live) {
      m_pendingAnchor = p_settings.m_anchor;
      m_pendingAnchorBufferId = m_boundBufferId;
      m_pendingAnchorGeneration = getBufferGeneration();
      requestSourceRefresh();
    }
    return;
  }
  if (p_settings.m_sourcePosition.isValid()) {
    navigateToSourcePosition(p_settings.m_sourcePosition);
    return;
  }
  const auto &document = m_controller->getDocument();
  if (!m_sourceAvailable || !document.isValid()) {
    return;
  }
  int position = -1;
  if (p_settings.m_cursorOffset >= 0) {
    position = qMin(p_settings.m_cursorOffset, m_sourceDocument->characterCount() - 1);
  } else {
    const int line = p_settings.m_searchHighlight.m_isValid &&
                             p_settings.m_searchHighlight.m_currentMatchLine >= 0
                         ? p_settings.m_searchHighlight.m_currentMatchLine
                         : p_settings.m_lineNumber;
    const auto block = m_sourceDocument->findBlockByNumber(line);
    if (block.isValid()) {
      position = block.position();
    }
  }
  navigateToSourceOffset(position);
}

bool TodoViewWindow::navigateToSourceOffset(int p_position) {
  clearPendingAnchor();
  if (p_position < 0 || !m_sourceDocument) {
    return false;
  }
  const auto &document = m_controller->getDocument();
  if (p_position >= document.m_source.size()) {
    return false;
  }
  const int line = m_sourceDocument->findBlock(p_position).blockNumber() + 1;
  for (const auto &list : document.m_lists) {
    if (line < list.m_line || line > list.m_endLine) {
      continue;
    }
    QString itemKey;
    for (const auto &item : list.m_items) {
      if (line >= item.m_line && line <= item.m_endLine) {
        itemKey = item.m_key;
        break;
      }
    }
    if (!itemKey.isEmpty() && m_controller->revealTask(itemKey)) {
      m_todoEditor->focusTasks(true);
      return true;
    }
    m_controller->setView(TodoViewKind::List, list.m_key);
    m_controller->setSearch(QString());
    m_controller->setTagFilter(QString());
    m_controller->setSelectedItemKey(QString());
    m_todoEditor->focusTasks(true);
    return true;
  }
  for (const auto &group : document.m_groups) {
    if (line >= group.m_line && line <= group.m_endLine) {
      const auto key = group.m_key;
      m_controller->setSelectedItemKey(QString());
      m_todoEditor->focusGroup(key);
      return true;
    }
  }
  return false;
}

void TodoViewWindow::scrollUp() { m_todoEditor->scroll(true); }

void TodoViewWindow::scrollDown() { m_todoEditor->scroll(false); }

// The TODO planner keeps theme/configured fonts; shared host zoom gestures are ignored.
void TodoViewWindow::zoom(bool p_zoomIn) { Q_UNUSED(p_zoomIn); }

void TodoViewWindow::prepareBufferReplacement() {
  m_controller->endCoalescing();
  m_todoEditor->resetForBuffer();
}

void TodoViewWindow::releaseBufferResources() {
  clearPendingAnchor();
  finalizeBufferNoteLinks();
  m_loading = true;
  if (m_buffers)
    m_buffers->revokeSnapshotWriter(m_snapshotWriterToken);
  m_snapshotWriterToken = 0;
  m_refreshQueued = false;
  m_refreshPending = false;
  m_controller->setSourceRefreshEnabled(false);
  m_controller->setEditable(false);
  m_controller->setBuffer(Buffer2());
  m_todoEditor->resetForBuffer();
  m_todoEditor->setDocumentContext(QString());
  m_sourceAvailable = false;
  m_boundBufferId.clear();
  m_bufferEpoch = 0;
  m_sourceBufferRevision = 0;
  m_sourceWriterToken = 0;
  m_waitingForSource = false;
}

void TodoViewWindow::bindBufferResources() {
  m_bindingBuffer = true;
  m_boundBufferId = getBuffer().id();
  m_boundGeneration = getBufferGeneration();
  m_controller->setBuffer(getBuffer());
  registerSnapshotWriter();
  updateNoteDocumentContext();
  updateToolBarState();
}

void TodoViewWindow::clearPendingAnchor() {
  m_pendingPersistentPosition = {};
  m_pendingTaskScroll = {};
  m_pendingAnchor.clear();
  m_pendingAnchorBufferId.clear();
  m_pendingAnchorGeneration = 0;
  m_pendingAnchorApplied = false;
}

bool TodoViewWindow::applyPendingAnchor() {
  if (m_pendingAnchor.isEmpty() && !m_pendingPersistentPosition.isEmpty()) {
    const auto position = std::exchange(m_pendingPersistentPosition, {});
    return m_sourceAvailable && persistentRestoreAllowed() &&
           m_boundGeneration == getBufferGeneration() && applyPersistentPosition(position);
  }
  if (m_pendingAnchor.isEmpty() || !m_sourceAvailable ||
      m_pendingAnchorBufferId != m_boundBufferId ||
      m_pendingAnchorGeneration != getBufferGeneration()) {
    return false;
  }
  const QString anchor = m_pendingAnchor;
  clearPendingAnchor();
  if (m_controller->revealTask(anchor)) {
    m_todoEditor->focusTasks(true);
    return true;
  }
  return false;
}

ViewWindow2::BufferCleanup TodoViewWindow::prepareBufferCleanup(bool p_force, bool p_discard) {
  return m_images.prepareCleanup(*this, p_force, p_discard);
}

std::optional<QStringList> TodoViewWindow::getAttachmentScanExcludedPaths() const {
  if (!m_sourceAvailable || m_waitingForSource || m_loading ||
      m_controller->getSnapshotRevision() != m_sourceDocument->revision()) {
    return std::nullopt;
  }
  const auto &document = m_controller->getDocument();
  QStringList sources{document.m_source};
  // The task editor renders each note independently. Reference labels can be reused
  // across tasks even though the full Markdown source resolves only the first one.
  for (const auto &list : document.m_lists) {
    for (const auto &item : list.m_items) {
      if (!item.m_fields.m_note.isEmpty()) {
        sources.append(item.m_fields.m_note);
      }
    }
  }
  return m_images.excludedPaths(sources, getBuffer().getResourceBasePath());
}

void TodoViewWindow::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  Q_UNUSED(p_newNodeId);
  m_images.retarget(getBuffer());
  updateNoteDocumentContext();
}

void TodoViewWindow::updateNoteDocumentContext() {
  if (!m_todoEditor) {
    return;
  }
  const auto &buffer = getBuffer();
  if (!buffer.isValid()) {
    m_todoEditor->setDocumentContext(QString());
    return;
  }
  m_todoEditor->setDocumentContext(buffer.nodeId().notebookId, buffer.getResourceBasePath(),
                                   buffer.id());
}

void TodoViewWindow::setupToolBar() {
  m_todoToolBar = createToolBar(this);
  m_todoToolBar->setObjectName(QStringLiteral("todoViewToolBar"));
  addToolBar(m_todoToolBar);
  if (getBuffer().isAttachmentSupported()) {
    m_todoAttachmentAction = addAction(m_todoToolBar, ViewWindowToolBarHelper2::Attachment);
  }
  const int beforeSpacer = m_todoToolBar->actions().size();
  ViewWindowToolBarHelper2::addSpacer(m_todoToolBar);
  m_todoToolBarSpacer = m_todoToolBar->actions().value(beforeSpacer);
  m_todoGraphAction = addGraphToolBarAction(m_todoToolBar);
  updateToolBarState();
}

void TodoViewWindow::updateToolBarState() {
  const auto &buffer = getBuffer();
  const bool attachmentVisible = buffer.isAttachmentSupported();
  if (attachmentVisible && !m_todoAttachmentAction && m_todoToolBar) {
    if (m_todoToolBarSpacer) {
      m_todoToolBar->removeAction(m_todoToolBarSpacer);
    }
    if (m_todoGraphAction) {
      m_todoToolBar->removeAction(m_todoGraphAction);
    }
    m_todoAttachmentAction = addAction(m_todoToolBar, ViewWindowToolBarHelper2::Attachment);
    if (m_todoToolBarSpacer) {
      m_todoToolBar->addAction(m_todoToolBarSpacer);
    }
    if (m_todoGraphAction) {
      m_todoToolBar->addAction(m_todoGraphAction);
    }
  }
  if (m_todoAttachmentAction) {
    m_todoAttachmentAction->setVisible(attachmentVisible);
  }
  if (m_todoToolBar) {
    m_todoToolBar->setVisible(attachmentVisible || buffer.isFileBacked());
  }
}

void TodoViewWindow::handleOpenLink(const QString &p_url, bool p_fromContextMenu) {
  if (!m_sourceAvailable || m_bindingBuffer || m_loading || !isEnabled() || p_url.isEmpty()) {
    return;
  }
  if (p_url.startsWith(QLatin1Char('#'))) {
    return;
  }

  if (m_noteLinkController && m_noteLinkController->openRegisteredLink(
                                  getBuffer(), p_url, getLinkOpenSettings(p_fromContextMenu))) {
    return;
  }

  const QUrl url(p_url);
  const auto scheme = url.scheme();
  if (scheme == QStringLiteral("http") || scheme == QStringLiteral("https") ||
      scheme == QStringLiteral("ftp") || scheme == QStringLiteral("mailto")) {
    confirmAndOpenExternalUrl(url);
    return;
  }

  const bool isDrivePath = scheme.size() == 1 && QDir::isAbsolutePath(p_url);
  if (!scheme.isEmpty() && !url.isLocalFile() && !isDrivePath) {
    return;
  }

  auto result = splitUrlFragment(p_url);
  if (url.isLocalFile()) {
    result.path = url.toLocalFile();
    result.fragment = url.fragment(QUrl::FullyDecoded);
  } else if (QDir::isAbsolutePath(result.path)) {
    const QString rawPath = QDir::cleanPath(result.path);
    if (!QFileInfo::exists(rawPath)) {
      result.path = QUrl::fromPercentEncoding(result.path.toUtf8());
    }
  } else if (url.isRelative()) {
    result.path = url.path(QUrl::FullyDecoded);
  }
  if (result.path.isEmpty()) {
    return;
  }

  const QString basePath = getBuffer().getResourceBasePath();
  if (basePath.isEmpty() && QDir::isRelativePath(result.path)) {
    return;
  }

  const QString absPath = QDir::cleanPath(QDir::isAbsolutePath(result.path)
                                              ? result.path
                                              : QDir(basePath).absoluteFilePath(result.path));
  if (!QFileInfo::exists(absPath)) {
    qWarning() << "Cross-file link target not found:" << absPath;
    showMessage(tr("The linked file does not exist"));
    return;
  }

  auto *nbSvc = getServices().get<NotebookCoreService>();
  if (!nbSvc) {
    return;
  }
  const QJsonObject resolved = nbSvc->resolvePathToNotebook(absPath);
  if (resolved.isEmpty()) {
    qWarning() << "File not in any notebook:" << absPath;
    confirmAndOpenExternalUrl(QUrl::fromLocalFile(absPath));
    return;
  }

  NodeIdentifier nodeId;
  nodeId.notebookId = resolved[QLatin1String(vxcore::kJsonKeyNotebookId)].toString();
  nodeId.relativePath = resolved[QStringLiteral("relativePath")].toString();
  auto settings = getLinkOpenSettings(p_fromContextMenu);
  settings.m_anchor = result.fragment;
  if (m_buffers) {
    m_buffers->openBuffer(nodeId, settings);
  }
}

void TodoViewWindow::confirmAndOpenExternalUrl(const QUrl &p_url) {
  if (m_externalLinkConfirmationActive) {
    return;
  }
  const QPointer<TodoViewWindow> guard(this);
  const auto generation = getBufferGeneration();
  const auto bufferId = m_boundBufferId;
  m_externalLinkConfirmationActive = true;
  const auto confirmation =
      ExternalLinkConfirmation::ask(p_url, getServices().get<ConfigMgr2>(), this);
  if (!guard) {
    return;
  }
  m_externalLinkConfirmationActive = false;
  if (generation != getBufferGeneration() || m_boundBufferId != bufferId || !m_sourceAvailable ||
      m_bindingBuffer || m_loading || !isEnabled()) {
    return;
  }
  if (confirmation.accept()) {
    QDesktopServices::openUrl(p_url);
  }
}
