#include "momoviewwindow.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>
#include <QLabel>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShortcut>
#include <QTextDocument>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <vtextedit/vtextedit.h>

#include <controllers/momoviewwindowcontroller.h>
#include <controllers/notelinkcontroller.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notebookcoreservice.h>
#include <gui/utils/externallinkconfirmation.h>
#include <stdexcept>
#include <utils/urlutils.h>
#include <vxcore/notebook_json_keys.h>

#include "editors/simplemarkdowneditor.h"
#include "viewwindowtoolbarhelper2.h"

using namespace vnotex;

namespace {

constexpr int c_composerMinWidth = 320;
constexpr int c_composerMaxWidth = 780;
constexpr int c_composerHorizontalMargin = 24;
constexpr int c_composerVerticalMargin = 24;

} // namespace

MomoViewWindow::MomoViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                               QWidget *p_parent, ViewWindowMode p_mode)
    : ViewWindow2(p_services, p_buffer, p_parent), m_images(p_services) {
  setObjectName(QStringLiteral("momoViewWindow"));
  setLayoutMode(ViewWindowLayoutMode::FullWidth);
  m_mode = p_mode;
  m_buffers = p_services.get<BufferService>();
  m_boundBufferId = p_buffer.id();
  m_boundGeneration = getBufferGeneration();

  m_controller = new MomoViewWindowController(p_services, this);
  m_noteLinkController = new NoteLinkController(p_services, this);
  connect(m_noteLinkController, &NoteLinkController::statusMessage, this,
          [this](const QString &p_message) { showMessage(p_message); });
  setupUi();
  setupToolBar();

  connect(m_editor, &SimpleMarkdownEditor::textChanged, this,
          &MomoViewWindow::handleComposerTextChanged);
  connect(m_editor, &SimpleMarkdownEditor::imageInserted, this,
          [this](const QString &p_url) { m_images.track(p_url); });
  connect(m_editor, &SimpleMarkdownEditor::createdLinkInserted, this,
          &ViewWindow2::previewCreatedLinkTarget);
  connect(m_editor, &SimpleMarkdownEditor::linkActivated, this,
          [this](const QString &p_url, SimpleMarkdownEditor::LinkActivationType p_activationType) {
            handleOpenLink(p_url, p_activationType ==
                                      SimpleMarkdownEditor::LinkActivationType::ContextMenu);
          });
  connect(m_submitButton, &QPushButton::clicked, this, &MomoViewWindow::submitMemo);
  connect(this, &ViewWindow2::statusChanged, this, [this]() { updateEditability(); });
  connect(this, &ViewWindow2::focused, this, [this](ViewWindow2 *) { updateEditability(); });

  auto *ctrlReturn = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), m_editor);
  ctrlReturn->setContext(Qt::WidgetWithChildrenShortcut);
  connect(ctrlReturn, &QShortcut::activated, this, &MomoViewWindow::submitMemo);

  auto *ctrlEnter = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), m_editor);
  ctrlEnter->setContext(Qt::WidgetWithChildrenShortcut);
  connect(ctrlEnter, &QShortcut::activated, this, &MomoViewWindow::submitMemo);

  if (m_buffers) {
    connect(m_buffers->asQObject(), SIGNAL(bufferPublicationChanged(QString)), this,
            SLOT(handleBufferPublicationChanged(QString)));
    registerSnapshotWriter();
  }

  updateNoteDocumentContext();
  syncEditorFromBuffer();
  setupShortcuts();
}

MomoViewWindow::~MomoViewWindow() {
  m_loading = true;
  if (m_buffers) {
    m_buffers->revokeSnapshotWriter(m_snapshotWriterToken);
  }
  m_snapshotWriterToken = 0;
}

void MomoViewWindow::setupUi() {
  auto *container = new QWidget(this);
  container->setObjectName(QStringLiteral("momoContainer"));

  auto *outerLayout = new QHBoxLayout(container);
  outerLayout->setContentsMargins(c_composerHorizontalMargin, c_composerVerticalMargin,
                                  c_composerHorizontalMargin, c_composerVerticalMargin);
  outerLayout->setSpacing(0);
  outerLayout->addStretch(1);

  auto *centerColumn = new QWidget(container);
  centerColumn->setObjectName(QStringLiteral("momoCenterColumn"));
  centerColumn->setMinimumWidth(c_composerMinWidth);
  centerColumn->setMaximumWidth(c_composerMaxWidth);
  centerColumn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

  auto *columnLayout = new QVBoxLayout(centerColumn);
  columnLayout->setContentsMargins(0, 0, 0, 0);
  columnLayout->setSpacing(8);

  columnLayout->addStretch(1);

  auto *sloganLabel = new QLabel(tr("Capture a thought, idea, or moment"), centerColumn);
  sloganLabel->setObjectName(QStringLiteral("momoSloganLabel"));
  sloganLabel->setAlignment(Qt::AlignCenter);
  sloganLabel->setWordWrap(true);
  sloganLabel->setProperty("MutedText", true);
  QFont sloganFont = sloganLabel->font();
  if (sloganFont.pointSize() > 0) {
    sloganFont.setPointSize(sloganFont.pointSize() + 3);
  }
  sloganFont.setWeight(QFont::Medium);
  sloganLabel->setFont(sloganFont);
  columnLayout->addWidget(sloganLabel);
  columnLayout->addSpacing(8);

  m_editor = new SimpleMarkdownEditor(getServices(), centerColumn,
                                      SimpleMarkdownEditor::SourcePolicy::Concealed);
  m_editor->setObjectName(QStringLiteral("momoComposerEditor"));
  m_editor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  columnLayout->addWidget(m_editor, 4);
  auto *footerLayout = new QHBoxLayout();
  footerLayout->setContentsMargins(0, 0, 0, 0);
  footerLayout->setSpacing(8);

  m_draftLabel = new QLabel(centerColumn);
  m_draftLabel->setObjectName(QStringLiteral("momoDraftLabel"));
  m_draftLabel->setProperty("MutedText", true);
  footerLayout->addWidget(m_draftLabel);
  footerLayout->addStretch(1);

  m_submitButton = new QPushButton(tr("Record"), centerColumn);
  m_submitButton->setObjectName(QStringLiteral("momoSubmitButton"));
  m_submitButton->setToolTip(tr("Record memo (Ctrl+Enter)"));
  m_submitButton->setEnabled(false);
  footerLayout->addWidget(m_submitButton);

  columnLayout->addLayout(footerLayout);
  columnLayout->addStretch(1);

  outerLayout->addWidget(centerColumn, 6);
  outerLayout->addStretch(1);

  setCentralWidget(container);
  setFocusProxy(m_editor->getTextEdit());
}

void MomoViewWindow::setupToolBar() {
  m_momoToolBar = createToolBar(this);
  m_momoToolBar->setObjectName(QStringLiteral("momoViewToolBar"));
  addToolBar(m_momoToolBar);
  if (getBuffer().isAttachmentSupported()) {
    m_momoAttachmentAction = addAction(m_momoToolBar, ViewWindowToolBarHelper2::Attachment);
  }
  const int beforeSpacer = m_momoToolBar->actions().size();
  ViewWindowToolBarHelper2::addSpacer(m_momoToolBar);
  m_momoToolBarSpacer = m_momoToolBar->actions().value(beforeSpacer);
  m_momoGraphAction = addGraphToolBarAction(m_momoToolBar);
  updateToolBarState();
}

void MomoViewWindow::updateToolBarState() {
  const auto &buffer = getBuffer();
  const bool attachmentVisible = buffer.isAttachmentSupported();
  if (attachmentVisible && !m_momoAttachmentAction && m_momoToolBar) {
    if (m_momoToolBarSpacer) {
      m_momoToolBar->removeAction(m_momoToolBarSpacer);
    }
    if (m_momoGraphAction) {
      m_momoToolBar->removeAction(m_momoGraphAction);
    }
    m_momoAttachmentAction = addAction(m_momoToolBar, ViewWindowToolBarHelper2::Attachment);
    if (m_momoToolBarSpacer) {
      m_momoToolBar->addAction(m_momoToolBarSpacer);
    }
    if (m_momoGraphAction) {
      m_momoToolBar->addAction(m_momoGraphAction);
    }
  }
  if (m_momoAttachmentAction) {
    m_momoAttachmentAction->setVisible(attachmentVisible);
  }
  if (m_momoToolBar) {
    m_momoToolBar->setVisible(attachmentVisible || buffer.isFileBacked());
  }
}

void MomoViewWindow::setMode(ViewWindowMode p_mode) {
  m_mode = p_mode;
  updateEditability();
}

bool MomoViewWindow::aboutToClose(bool p_force) {
  if (!p_force && isModified() && canEditSource() && getBuffer().canSave()) {
    save();
  }
  const bool accepted = ViewWindow2::aboutToClose(p_force);
  if (accepted) {
    finalizeBufferNoteLinks();
  }
  return accepted;
}

QString MomoViewWindow::getLatestContent() const {
  if (!m_sourceAvailable || !m_controller || !m_editor || !m_buffers ||
      !m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken).live) {
    requestSourceRefresh();
    throw std::runtime_error("Momo source is not available");
  }
  if (!reconcileBufferRevision()) {
    requestSourceRefresh();
    throw std::runtime_error(
        "The Momo source is changing in another view; please retry after refresh");
  }
  QString content;
  QString error;
  if (!m_controller->composeDocumentForSave(m_editor->toPlainText(), &content, &error)) {
    throw std::runtime_error(error.toUtf8().constData());
  }
  return content;
}

void MomoViewWindow::submitMemo() {
  if (m_submitting || m_loading || !canEditSource() || !getBuffer().canSave()) {
    return;
  }
  if (!reconcileBufferRevision()) {
    syncEditorFromBuffer();
    showMessage(tr("The document changed in another view. Please try again."));
    return;
  }
  const QString composerText = m_editor ? m_editor->toPlainText() : QString();
  if (composerText.trimmed().isEmpty()) {
    return;
  }
  QScopedValueRollback<bool> submittingGuard(m_submitting, true);
  QString submittedSource;
  QString error;
  if (!m_controller->prepareSubmission(composerText, &submittedSource, &error)) {
    showMessage(error.isEmpty() ? tr("Failed to format memo") : error);
    return;
  }

  // Commit the finalized snapshot into the backing source and clear the composer
  // before saving. If save() fails or is cancelled, we intentionally keep this
  // snapshot in the buffer (marked dirty) instead of rolling back and risking a
  // duplicate memo on retry.
  m_controller->commitSubmittedSource(submittedSource);
  m_lastComposerText.clear();
  {
    QScopedValueRollback<bool> loadingGuard(m_loading, true);
    m_editor->setPlainText(QString());
    m_editor->getTextEdit()->document()->clearUndoRedoStacks();
  }
  updateComposerActions();
  onEditorContentsChanged();

  const bool saved = save();
  if (saved) {
    showMessage(tr("Memo recorded"));
  } else {
    showMessage(tr("Memo added to buffer; save failed or cancelled"));
  }
  updateEditability();
  if (m_editor && m_editor->getTextEdit()) {
    m_editor->getTextEdit()->setFocus();
  }
}

void MomoViewWindow::syncEditorFromBuffer() {
  if (!m_buffers || !m_controller || !m_editor) {
    return;
  }
  const auto before = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  if (reconcileBufferRevision()) {
    m_lastKnownRevision = m_sourceBufferRevision;
    updateEditability();
    return;
  }
  if (before.live && before.busy) {
    m_waitingForSource = true;
    m_refreshPending = true;
    m_loading = false;
    updateEditability();
    requestSourceRefresh();
    return;
  }

  m_loading = true;
  m_waitingForSource = false;
  m_refreshPending = false;

  VxCoreError error = VXCORE_ERR_INVALID_STATE;
  const QByteArray raw = before.live ? getBuffer().getContentRaw(&error) : QByteArray();
  const auto after = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  if (after.live && (after.busy || after.bufferEpoch != before.bufferEpoch)) {
    m_waitingForSource = true;
    m_loading = false;
    updateEditability();
    requestSourceRefresh();
    return;
  }

  m_sourceAvailable = getBuffer().isValid() && after.live && error == VXCORE_OK;
  const QString decoded = m_sourceAvailable ? getBuffer().decode(raw) : QString();
  MomoDraftInfo draft;
  QString draftError;
  if (m_sourceAvailable && !m_controller->loadBackingSource(decoded, &draft, &draftError)) {
    m_sourceAvailable = false;
    showMessage(draftError.isEmpty() ? tr("Failed to read Momo document") : draftError);
  } else if (!m_sourceAvailable) {
    m_controller->reset();
  }

  m_editor->setPlainText(m_sourceAvailable && draft.m_valid ? draft.m_body : QString());
  m_editor->getTextEdit()->document()->clearUndoRedoStacks();
  m_lastComposerText = m_editor->toPlainText();
  m_editor->getTextEdit()->document()->setModified(m_sourceAvailable && getBuffer().isModified());

  if (m_sourceAvailable) {
    // Bind only the extracted draft body (explicitly passing empty string when no
    // draft exists) so MarkdownImageTracker never parses historical memos.
    m_images.bind(getBuffer(), &m_controller->getLoadedDraftBody());
    m_bufferEpoch = after.bufferEpoch;
    m_sourceBufferRevision = after.coreRevision;
    m_sourceWriterToken = after.writerToken;
  }
  m_lastKnownRevision = m_sourceBufferRevision;
  m_editorDirty = false;
  m_loading = false;
  updateEditability();
}

void MomoViewWindow::setModified(bool p_modified) {
  if (m_editor && m_editor->getTextEdit()) {
    m_editor->getTextEdit()->document()->setModified(p_modified);
  }
}

void MomoViewWindow::scrollUp() {
  if (m_editor && m_editor->getTextEdit()) {
    auto *bar = m_editor->getTextEdit()->verticalScrollBar();
    bar->setValue(bar->value() - bar->singleStep() * 3);
  }
}

void MomoViewWindow::scrollDown() {
  if (m_editor && m_editor->getTextEdit()) {
    auto *bar = m_editor->getTextEdit()->verticalScrollBar();
    bar->setValue(bar->value() + bar->singleStep() * 3);
  }
}

void MomoViewWindow::zoom(bool p_zoomIn) {
  if (m_editor) {
    m_editor->zoom(p_zoomIn ? 1 : -1);
  }
}

QString MomoViewWindow::selectedText() const {
  return m_editor && m_editor->getTextEdit() ? m_editor->getTextEdit()->textCursor().selectedText()
                                             : QString();
}

void MomoViewWindow::handleFindNext(const QStringList &p_texts, FindOptions p_options) {
  Q_UNUSED(p_texts);
  Q_UNUSED(p_options);
}

void MomoViewWindow::handleReplace(const QString &p_text, FindOptions p_options,
                                   const QString &p_replaceText) {
  Q_UNUSED(p_text);
  Q_UNUSED(p_options);
  Q_UNUSED(p_replaceText);
}

void MomoViewWindow::handleReplaceAll(const QString &p_text, FindOptions p_options,
                                      const QString &p_replaceText) {
  Q_UNUSED(p_text);
  Q_UNUSED(p_options);
  Q_UNUSED(p_replaceText);
}

ViewWindow2::BufferCleanup MomoViewWindow::prepareBufferCleanup(bool p_force, bool p_discard) {
  return m_images.prepareCleanup(*this, p_force, p_discard);
}

void MomoViewWindow::prepareBufferReplacement() {
  if (m_editor && m_editor->getTextEdit()) {
    m_editor->getTextEdit()->clearFocus();
  }
}

void MomoViewWindow::releaseBufferResources() {
  finalizeBufferNoteLinks();
  m_loading = true;
  if (m_buffers) {
    m_buffers->revokeSnapshotWriter(m_snapshotWriterToken);
  }
  m_snapshotWriterToken = 0;
  m_refreshQueued = false;
  m_refreshPending = false;
  m_controller->reset();
  if (m_editor) {
    m_editor->setPlainText(QString());
    m_editor->getTextEdit()->document()->clearUndoRedoStacks();
    m_editor->setDocumentContext(QString());
    m_editor->setReadOnly(true);
  }
  m_lastComposerText.clear();
  m_sourceAvailable = false;
  m_boundBufferId.clear();
  m_bufferEpoch = 0;
  m_sourceBufferRevision = 0;
  m_sourceWriterToken = 0;
  m_waitingForSource = false;
  updateComposerActions();
}

void MomoViewWindow::bindBufferResources() {
  m_boundBufferId = getBuffer().id();
  m_boundGeneration = getBufferGeneration();
  registerSnapshotWriter();
  updateNoteDocumentContext();
  updateToolBarState();
}

void MomoViewWindow::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  Q_UNUSED(p_newNodeId);
  m_images.retarget(getBuffer());
  updateNoteDocumentContext();
}

std::optional<QStringList> MomoViewWindow::getAttachmentScanExcludedPaths() const {
  if (!m_sourceAvailable || m_waitingForSource || m_loading || !m_controller || !m_editor) {
    return std::nullopt;
  }
  const QString &backing = m_controller->getBackingSource();
  QJsonObject parsed;
  if (!MomoViewWindowController::parseDocument(backing, &parsed)) {
    return std::nullopt;
  }
  QStringList sources{backing};
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  for (const auto &item : items) {
    const QString body = item.toObject().value(QStringLiteral("body")).toString();
    if (!body.isEmpty()) {
      sources.append(body);
    }
  }
  const QString composerText = m_editor->toPlainText();
  if (!composerText.isEmpty()) {
    sources.append(composerText);
  }
  return m_images.excludedPaths(sources, getBuffer().getResourceBasePath());
}

void MomoViewWindow::handleOpenLink(const QString &p_url, bool p_fromContextMenu) {
  if (!m_sourceAvailable || m_loading || !isEnabled() || p_url.isEmpty()) {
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
    showMessage(tr("The linked file does not exist"));
    return;
  }

  auto *nbSvc = getServices().get<NotebookCoreService>();
  if (!nbSvc) {
    return;
  }
  const QJsonObject resolved = nbSvc->resolvePathToNotebook(absPath);
  if (resolved.isEmpty()) {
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

void MomoViewWindow::confirmAndOpenExternalUrl(const QUrl &p_url) {
  if (m_externalLinkConfirmationActive) {
    return;
  }
  const QPointer<MomoViewWindow> guard(this);
  const auto generation = getBufferGeneration();
  const auto bufferId = m_boundBufferId;
  m_externalLinkConfirmationActive = true;
  const auto decision = ExternalLinkConfirmation::ask(p_url, getServices().get<ConfigMgr2>(), this);
  if (!guard) {
    return;
  }
  m_externalLinkConfirmationActive = false;
  if (!m_sourceAvailable || m_loading || getBufferGeneration() != generation ||
      m_boundBufferId != bufferId || !isEnabled() || !decision.accept()) {
    return;
  }
  QDesktopServices::openUrl(p_url);
}

void MomoViewWindow::handleBufferPublicationChanged(const QString &p_bufferId) {
  if (p_bufferId != m_boundBufferId || m_loading || !m_buffers) {
    return;
  }
  if (m_refreshPending || !m_sourceAvailable) {
    requestSourceRefresh();
  }
  updateEditability();
}

void MomoViewWindow::handleComposerTextChanged() {
  if (m_loading || !m_sourceAvailable || !m_controller || !m_editor) {
    return;
  }
  const QString text = m_editor->toPlainText();
  if (text == m_lastComposerText) {
    return;
  }
  m_lastComposerText = text;
  if (!text.trimmed().isEmpty()) {
    m_controller->ensureDraftIdentity();
  } else {
    m_controller->clearDraftIdentity();
  }
  updateComposerActions();
  onEditorContentsChanged();
}

bool MomoViewWindow::canEditSource() const {
  const auto &buffer = getBuffer();
  if (m_loading || !m_sourceAvailable || m_waitingForSource || m_refreshPending ||
      m_refreshQueued || !isEnabled() || !buffer.isValid() || buffer.isReadOnly() ||
      buffer.id() != m_boundBufferId || getBufferGeneration() != m_boundGeneration || !m_buffers) {
    return false;
  }
  const auto publication = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  return publication.live && !publication.foreignPending &&
         (!publication.busy || publication.ownPending) && reconcileBufferRevision();
}

void MomoViewWindow::updateEditability() {
  if (!m_editor || m_updatingEditability) {
    return;
  }
  const QScopedValueRollback<bool> updating(m_updatingEditability, true);
  if (!m_loading) {
    const bool current = reconcileBufferRevision();
    m_lastKnownRevision = m_sourceBufferRevision;
    if (m_buffers) {
      const auto publication =
          m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
      if (publication.live && publication.foreignPending && !m_waitingForSource) {
        m_waitingForSource = true;
        requestSourceRefresh();
      } else if (current && m_waitingForSource) {
        m_waitingForSource = false;
      } else if (m_sourceAvailable && publication.live && !publication.busy && !current &&
                 !m_refreshPending) {
        m_waitingForSource = true;
        requestSourceRefresh();
      }
    }
  }
  const bool editable = canEditSource();
  m_editor->setReadOnly(!editable);
  updateComposerActions();
}

void MomoViewWindow::updateComposerActions() {
  const bool editable = canEditSource();
  const bool hasText = m_editor && !m_editor->toPlainText().trimmed().isEmpty();
  if (m_draftLabel) {
    m_draftLabel->setText(hasText ? tr("Draft") : QString());
  }
  if (m_submitButton) {
    m_submitButton->setEnabled(editable && hasText && getBuffer().canSave() && !m_submitting);
  }
}

void MomoViewWindow::updateNoteDocumentContext() {
  if (!m_editor) {
    return;
  }
  const auto &buffer = getBuffer();
  if (!buffer.isValid()) {
    m_editor->setDocumentContext(QString());
    return;
  }
  m_editor->setDocumentContext(buffer.nodeId().notebookId, buffer.getResourceBasePath(),
                               buffer.id());
}

void MomoViewWindow::registerSnapshotWriter() {
  if (!m_buffers) {
    return;
  }
  m_buffers->revokeSnapshotWriter(m_snapshotWriterToken);
  m_snapshotWriterToken = 0;
  if (!m_boundBufferId.isEmpty()) {
    m_buffers->forceAutoSave(m_boundBufferId);
    m_snapshotWriterToken = m_buffers->registerSnapshotWriter(
        m_boundBufferId, this, reinterpret_cast<quintptr>(this),
        [this]() { return m_sourceAvailable ? m_sourceBufferRevision : -1; });
  }
}

bool MomoViewWindow::reconcileBufferRevision() const {
  const auto &buffer = getBuffer();
  if (!m_buffers || !m_sourceAvailable || !buffer.isValid() || buffer.id() != m_boundBufferId ||
      getBufferGeneration() != m_boundGeneration) {
    return false;
  }
  const auto publication = m_buffers->snapshotPublication(m_boundBufferId, m_snapshotWriterToken);
  if (!publication.live || publication.bufferEpoch != m_bufferEpoch || publication.foreignPending ||
      (publication.busy && !publication.ownPending)) {
    return false;
  }
  const bool ownPublication =
      m_snapshotWriterToken && publication.writerToken == m_snapshotWriterToken;
  if (publication.coreRevision == m_sourceBufferRevision) {
    if (!ownPublication && publication.writerToken != m_sourceWriterToken) {
      return false;
    }
  } else {
    if (!ownPublication || publication.chainStartRevision > m_sourceBufferRevision ||
        publication.coreRevision < m_sourceBufferRevision) {
      return false;
    }
    m_sourceBufferRevision = publication.coreRevision;
  }
  m_sourceWriterToken = publication.writerToken;
  return true;
}

void MomoViewWindow::requestSourceRefresh() const {
  m_refreshPending = true;
  if (m_refreshQueued || m_loading) {
    return;
  }
  m_refreshQueued = true;
  const QPointer<MomoViewWindow> window(const_cast<MomoViewWindow *>(this));
  const auto generation = getBufferGeneration();
  const auto bufferId = m_boundBufferId;
  QMetaObject::invokeMethod(
      window.data(),
      [window, generation, bufferId]() {
        if (!window) {
          return;
        }
        window->m_refreshQueued = false;
        if (window->m_loading || window->getBufferGeneration() != generation ||
            window->m_boundBufferId != bufferId || !window->m_buffers) {
          return;
        }
        window->m_refreshPending = false;
        const auto publication =
            window->m_buffers->snapshotPublication(bufferId, window->m_snapshotWriterToken);
        if (!publication.live) {
          window->m_sourceAvailable = false;
          window->m_waitingForSource = false;
        } else if (window->reconcileBufferRevision()) {
          window->m_lastKnownRevision = window->m_sourceBufferRevision;
          window->m_waitingForSource = false;
        } else if (publication.busy) {
          window->m_waitingForSource = true;
          window->m_refreshPending = true;
        } else {
          window->syncEditorFromBuffer();
        }
        window->updateEditability();
      },
      Qt::QueuedConnection);
}
