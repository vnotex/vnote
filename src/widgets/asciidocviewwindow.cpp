#include "asciidocviewwindow.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QDropEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPrinter>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QShortcut>
#include <QShowEvent>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBlock>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <algorithm>
#include <stdexcept>
#include <utility>

#include <controllers/asciidocrendercontroller.h>
#include <controllers/asciidocresourcecontroller.h>
#include <controllers/asciidocviewwindowcontroller.h>
#include <controllers/attachmentcontroller.h>
#include <controllers/locationinputsearchcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/sessionconfig.h>
#include <core/widgetconfig.h>
#include <gui/services/themeservice.h>
#include <gui/services/webviewjobs.h>
#include <gui/utils/imageutils.h>
#include <gui/utils/printutils.h>
#include <gui/utils/widgetutils.h>
#include <utils/clipboardutils.h>
#include <vtextedit/vasciidoceditor.h>
#include <vtextedit/vtextedit.h>

#include "dialogs/addtodotasksdialog.h"
#include "dialogs/imagesizedialog.h"
#include "dialogs/linkinsertdialog.h"
#include "editors/asciidocpreviewhelper.h"
#include "editors/editorstatusbarbinder.h"
#include "editors/rendereddocumentadapter.h"
#include "editors/rendereddocumentviewer.h"
#include "encodingbutton.h"
#include "imageviewer.h"
#include "markdowncomments.h"
#include "outlinepopup.h"
#include "promoteattachmenthelper.h"
#include "propertydefs.h"
#include "tableinsertpopup.h"
#include "textviewwindowhelper.h"

using namespace vnotex;

namespace {
bool isResourceMime(const QMimeData *p_data) {
  if (!p_data || p_data->hasImage() || p_data->hasUrls()) {
    return p_data != nullptr;
  }
  for (const auto &format : p_data->formats()) {
    if (format.startsWith(QLatin1String("image/"))) {
      return true;
    }
  }
  return false;
}

void copyPreview(const QLabel *p_label) {
  const auto pixmap = p_label->pixmap();
  QImage image(pixmap.size(), QImage::Format_ARGB32);
  image.fill(p_label->autoFillBackground()
                 ? p_label->palette().color(QPalette::Window)
                 : p_label->parentWidget()->palette().color(QPalette::Base));
  QPainter painter(&image);
  painter.drawPixmap(image.rect(), pixmap);
  painter.end();
  ClipboardUtils::setImageToClipboard(QApplication::clipboard(), image);
}

vte::adoc::InlineSpan referenceAt(const vte::AsciiDocDocument &p_doc, int p_pos) {
  using Kind = vte::adoc::InlineKind;
  for (const auto &span : p_doc.inlines()) {
    if (span.m_start > p_pos) {
      break;
    }
    if ((span.m_kind == Kind::Link || span.m_kind == Kind::Xref || span.m_kind == Kind::Attribute ||
         span.m_kind == Kind::Image) &&
        p_pos < span.m_end && !span.m_target.isEmpty()) {
      return span;
    }
  }
  for (const auto &block : p_doc.blocks()) {
    if (block.m_kind == vte::adoc::BlockKind::Image && block.m_start <= p_pos &&
        p_pos < block.m_end && !block.m_target.isEmpty()) {
      return {Kind::Image, block.m_start, block.m_end, 0, 0, block.m_target};
    }
  }
  return {};
}

void copyDestination(const Buffer2 &p_buffer, const QString &p_target) {
  QUrl url(p_target);
  if (url.isRelative() && url.authority().isEmpty() && !p_target.startsWith(u'#')) {
    const auto base = p_buffer.getResourceBasePath();
    if (!base.isEmpty()) {
      url = QUrl::fromLocalFile(base + u'/').resolved(url);
    }
  }
  ClipboardUtils::setLinkToClipboard(url.toString(QUrl::FullyEncoded));
}
} // namespace

AsciiDocViewWindow::AsciiDocViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                       QWidget *p_parent, ViewWindowMode p_initialMode)
    : ViewWindow2(p_services, p_buffer, p_parent), m_outline(new OutlineProvider()) {
  m_splitter = new QSplitter(this);
  m_statusBinder = new EditorStatusBarBinder(this);
  m_comments = new MarkdownComments(*this);
  m_mode = ViewWindowMode::Invalid;
  m_splitter->setChildrenCollapsible(false);
  installEventFilter(this);
  m_splitter->installEventFilter(this);
  setCentralWidget(m_splitter);
  auto columns = m_statusBinder->buildDef();
  if (p_buffer.isFileBacked()) {
    StatusBarColumn encoding;
    encoding.type = StatusBarColumnType::Widget;
    columns.append(encoding);
  }
  setStatusBarDef(columns);
  if (statusBar()) {
    connect(statusBar(), &StatusBar::messageVisibilityChanged, this, [this](bool p_visible) {
      if (m_mode == ViewWindowMode::Read) {
        statusBar()->setVisible(p_visible);
      }
    });
  }
  if (p_buffer.isFileBacked() && statusBar()) {
    statusBar()->setColumnWidget(columns.size() - 1, ensureEncodingButton());
  }
  m_outline->setAutoSectionNumberAllowed(false);
  connect(m_outline.data(), &OutlineProvider::headingClicked, this, [this](int p_index) {
    const int line = m_headingLines.value(p_index, -1);
    if (line < 0) {
      return;
    }
    if (m_mode == ViewWindowMode::Edit && m_editor->currentDocument()) {
      performExplicitJump([this, line]() { m_editor->scrollToLine(line, true); });
    } else if (readerCurrent()) {
      m_activeHistoryReplayId = 0;
      recordJumpOrigin();
      m_recordNextTopLineAsJump = true;
      scrollReader(line, m_headingIds.value(p_index));
    }
  });
  setupToolBar();
  setupShortcuts();
  bindBufferResources();
  if (auto *buffers = getServices().get<BufferService>()) {
    connect(buffers->asQObject(), SIGNAL(bufferPublicationChanged(QString)), this,
            SLOT(onBufferPublicationChanged(QString)), Qt::QueuedConnection);
  }
  syncEditorFromBuffer();
  setMode(p_initialMode);
}

AsciiDocViewWindow::~AsciiDocViewWindow() { clearBufferResources(); }

bool AsciiDocViewWindow::acceptsBufferReplacement(const Buffer2 &p_buffer) const {
  return !p_buffer.isEncrypted();
}

void AsciiDocViewWindow::bindPreviewResources() {
  m_resources = new AsciiDocResourceController(getServices(), getBuffer(), this);
  m_preview = new AsciiDocPreviewHelper(getServices(), getBuffer(), m_resources, this);
  connect(m_resources, &AsciiDocResourceController::message, this,
          &AsciiDocViewWindow::showMessage);
  connect(m_preview, &AsciiDocPreviewHelper::sessionRequested, this, [this]() {
    if (!m_suspended && m_sourceAvailable && ensureViewer()) {
      m_preview->setSession(m_viewer->jobSession());
    }
  });
}

void AsciiDocViewWindow::bindBufferResources() {
  m_controller = new AsciiDocViewWindowController(getServices(), this);
  m_controller->checkAndUpdateConfigRevision();
  bindPreviewResources();
  m_render = new AsciiDocRenderController(getServices(), getBuffer(), this);
  connect(m_controller, &AsciiDocViewWindowController::message, this,
          &AsciiDocViewWindow::showMessage);
  connect(m_render, &AsciiDocRenderController::rendered, this,
          [this](const QString &p_token, const vte::AsciiDocDocumentPtr &p_document,
                 const vte::AsciiDocHtmlResult &p_result) {
            if (!m_viewer || !wantsReader() || p_token != m_token ||
                !m_render->isCurrent(p_token)) {
              return;
            }
            if (!p_document || p_result.m_html.isNull()) {
              m_pendingPrinter.clear();
              m_token.clear();
              showMessage(tr("Unable to render AsciiDoc"));
              return;
            }
            m_document = p_document;
            m_headingIds = p_result.m_headingIds;
            if (m_mode == ViewWindowMode::Read) {
              publishHeadings(p_document->headings());
            }
            m_viewer->adapter()->setAsciiDoc(p_token, p_document, p_result, m_pendingLine);
          });
}

void AsciiDocViewWindow::releaseBufferResources() {
  m_activeHistoryReplayId = 0;
  m_recordNextTopLineAsJump = false;
  const bool syncLinks = m_sourceAvailable;
  clearBufferResources();
  if (syncLinks) {
    finalizeBufferNoteLinks();
  }
}

void AsciiDocViewWindow::clearBufferResources() {
  if (!m_controller) {
    return;
  }
  m_sourceAvailable = false;
  m_mode = ViewWindowMode::Invalid;
  ++m_sourceEpoch;
  closeImage();
  m_pendingLine = m_persistentLine = -1;
  m_pendingAnchor.clear();
  m_pendingFind = {};
  m_pendingPrinter.clear();
  m_resources->invalidate();
  m_preview->invalidate();
  m_comments->unbind();
  m_comments->resetLayers();
  retireViewer();
  if (m_editor) {
    m_editor->setDocumentRetentionEnabled(false);
    m_editor->setInplacePreviewEnabled(false);
    m_editor->setInputMode(vte::NormalMode);
    m_statusBinder->attach(nullptr, statusBar());
    delete std::exchange(m_editor, nullptr);
  }
  delete std::exchange(m_preview, nullptr);
  delete std::exchange(m_resources, nullptr);
  delete std::exchange(m_render, nullptr);
  delete std::exchange(m_controller, nullptr);
  m_document.clear();
  m_headingIds.clear();
  publishHeadings({});
}

bool AsciiDocViewWindow::aboutToClose(bool p_force) {
  const QPointer<AsciiDocViewWindow> guard(this);
  if (!ViewWindow2::aboutToClose(p_force)) {
    return false;
  }
  if (guard) {
    m_comments->flush();
  }
  if (guard) {
    releaseBufferResources();
  }
  return true;
}

void AsciiDocViewWindow::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  if (!m_controller) {
    return;
  }
  m_comments->retarget(p_newNodeId);
  ++m_sourceEpoch;
  closeImage();
  m_resources->invalidate();
  m_preview->invalidate();
  retireViewer();
  delete std::exchange(m_preview, nullptr);
  delete std::exchange(m_resources, nullptr);
  bindPreviewResources();
  m_preview->setEditor(m_editor);
  configureEditor();
  refreshLayout();
  showMessage(tr("Relative links and images were preserved, not rewritten"));
}

void AsciiDocViewWindow::syncEditorFromBuffer() {
  ++m_sourceEpoch;
  closeImage();
  m_pendingAnchor.clear();
  m_pendingLine = m_persistentLine = -1;
  m_pendingFind = {};
  m_document.clear();
  m_headingIds.clear();
  m_pendingPrinter.clear();
  m_preview->invalidate();
  m_resources->invalidate();
  retireViewer();
  publishHeadings({});
  m_sourceAvailable = m_controller->load(getBuffer());
  m_lastKnownRevision = getBuffer().getRevision();
  if (m_editor) {
    loadEditor();
  }
  if (!m_sourceAvailable) {
    m_comments->unbind();
    showMessage(tr("Unable to read the AsciiDoc source"));
  } else {
    m_comments->syncSource(editorSource(), getBuffer().isModified());
    if (m_mode != ViewWindowMode::Invalid) {
      refreshLayout();
    }
  }
}

void AsciiDocViewWindow::loadEditor() {
  const QScopedValueRollback<bool> loading(m_loading, true);
  m_editor->setReadOnly(!m_sourceAvailable || getBuffer().isReadOnly());
  m_editor->setText(m_controller->source());
  m_editor->document()->clearUndoRedoStacks();
  m_editor->setModified(m_sourceAvailable && getBuffer().isModified());
}

QString AsciiDocViewWindow::editorSource() const {
  if (!m_editor) {
    return m_controller->source();
  }
  // toPlainText() folds non-breaking spaces. Match VTextEdit's native parser exactly.
  QString text = m_editor->document()->toRawText();
  text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  return text;
}

QString AsciiDocViewWindow::getLatestContent() const {
  if (!m_sourceAvailable || hasPendingEdits()) {
    throw std::runtime_error("AsciiDoc source is not ready for saving");
  }
  return m_controller->serialize(editorSource(), m_editor ? m_editor->getConfig().m_lineEndingPolicy
                                                          : vte::LineEndingPolicy::File);
}

bool AsciiDocViewWindow::hasPendingEdits() const { return m_editor && m_editor->hasPendingEdits(); }

bool AsciiDocViewWindow::flushPendingEdits() {
  if (!m_editor) {
    return true;
  }
  const QPointer<AsciiDocViewWindow> guard(this);
  const auto outcome = m_editor->flushPendingEdits();
  if (!guard) {
    return false;
  }
  using Outcome = vte::VAsciiDocEditor::FlushOutcome;
  if (outcome == Outcome::Settled) {
    return !hasPendingEdits();
  }
  showMessage(outcome == Outcome::Deferred
                  ? tr("Finish the current edit before continuing")
                  : tr("The table edit could not be applied to the source"));
  return false;
}

void AsciiDocViewWindow::setModified(bool p_modified) {
  if (m_editor) {
    m_editor->setModified(p_modified);
  }
}

bool AsciiDocViewWindow::writable() const {
  return m_mode == ViewWindowMode::Edit && m_sourceAvailable && m_editor && isEnabled() &&
         !m_imageViewer && !m_editor->isReadOnly() && !getBuffer().isReadOnly();
}

QSharedPointer<vte::AsciiDocEditorConfig> AsciiDocViewWindow::editorConfig() const {
  const auto *themes = getServices().get<ThemeService>();
  const auto &settings = getServices().get<ConfigMgr2>()->getEditorConfig();
  auto config = QSharedPointer<vte::AsciiDocEditorConfig>::create(
      TextViewWindowController::buildTextEditorConfigFromContent(
          settings, settings.getTextEditorConfig(), themes->fetchTextEditorStyle(),
          themes->getEditorHighlightTheme(), WidgetUtils::calculateScaleFactor()));
  m_preview->configure(*config);
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  switch (settings.getAsciiDocConcealmentMode()) {
  case Mode::None:
    break;
  case Mode::Passive:
    config->m_concealPreset = vte::MarkdownConcealPreset::Passive;
    break;
  case Mode::Moderate:
    config->m_concealPreset = vte::MarkdownConcealPreset::Moderate;
    break;
  case Mode::Aggressive:
    config->m_concealPreset = vte::MarkdownConcealPreset::Aggressive;
    break;
  }
  return config;
}

void AsciiDocViewWindow::ensureEditor() {
  if (m_editor) {
    return;
  }
  const auto &settings = getServices().get<ConfigMgr2>()->getEditorConfig();
  m_editor = new vte::VAsciiDocEditor(
      editorConfig(),
      m_controller->buildTextEditorParameters(settings, settings.getTextEditorConfig()), this);
  m_editor->setObjectName(QStringLiteral("asciidocEditor"));
  m_splitter->insertWidget(0, m_editor);
  m_preview->setEditor(m_editor);
  m_editor->setInplacePreviewEnabled(isInplacePreviewEnabled());
  const auto snapshot = m_controller->currentEditorConfig();
  const vte::Key leader(snapshot.shortcutLeaderKey);
  m_editor->setLeaderKeyToSkip(leader.m_key, leader.m_modifiers);
  if (snapshot.zoomDelta) {
    m_editor->zoom(snapshot.zoomDelta);
  }
  m_editor->enableInternalContextMenu();
  auto *edit = m_editor->getTextEdit();
  m_editor->installEventFilter(this);
  if (auto *shortcut = WidgetUtils::createShortcut(settings.getShortcut(EditorConfig::AltPaste),
                                                   edit, Qt::WidgetShortcut)) {
    connect(shortcut, &QShortcut::activated, this, &AsciiDocViewWindow::pastePlainText);
  }
  edit->installEventFilter(this);
  m_statusBinder->attach(m_editor, statusBar());
  TextViewWindowHelper::connectUndoRedoActions(this, edit, m_undo, m_redo);
  attachTextEditPositionHistory(edit);
  connect(m_editor, &vte::VTextEditor::focusIn, this, [this]() { emit focused(this); });
  connect(m_editor, &vte::VAsciiDocEditor::pendingEditsChanged, this, [this](bool p_pending) {
    if (!p_pending && m_editorConfigPending) {
      QTimer::singleShot(0, this, &AsciiDocViewWindow::handleEditorConfigChange);
    }
    if (!p_pending) {
      m_comments->refresh();
    }
    emit statusChanged();
  });
  m_comments->connectEditor();
  m_documentCharacters = m_editor->document()->characterCount();
  m_documentReset = false;
  connect(m_editor->document(), &QTextDocument::contentsChange, this,
          [this](int p_position, int p_removed, int p_added) {
            auto *doc = m_editor->document();
            const int characters = doc->characterCount();
            const int previousCharacters = m_documentCharacters;
            const bool reset = p_position == 0 && p_added == 0 &&
                               p_removed > previousCharacters - 1 && characters == 1;
            const bool formatOnly = !reset && !m_documentReset && p_position == 0 &&
                                    p_removed == p_added && p_removed == previousCharacters &&
                                    p_added == characters;
            m_documentCharacters = characters;
            if ((p_removed == 0 && p_added == 0) || formatOnly ||
                (!doc->isUndoRedoEnabled() && p_position == 0 && p_removed == 0 && p_added == 1 &&
                 characters == 1)) {
              return;
            }
            m_documentReset = reset && !doc->isUndoRedoEnabled();
            if (reset && previousCharacters == 1) {
              return;
            }
            m_comments->sourceChanged(p_position, p_removed, p_added);
          });
  connect(edit, &vte::VTextEdit::contentsChanged, this, [this]() {
    if (m_loading || !m_sourceAvailable) {
      return;
    }
    ++m_sourceEpoch;
    closeImage();
    m_document.clear();
    m_headingIds.clear();
    m_pendingAnchor.clear();
    m_pendingLine = m_persistentLine = -1;
    m_pendingFind = {};
    invalidateRender();
    m_resources->cancelImageRequests();
    // Retention publishes the latest full tree after the native parser's own debounce.
    m_waitingForDocument = wantsReader();
    onEditorContentsChanged();
  });
  connect(m_editor, &vte::VAsciiDocEditor::headingsUpdated, this,
          [this](const QVector<vte::adoc::HeadingInfo> &p_headings) {
            if (m_mode == ViewWindowMode::Edit) {
              publishHeadings(p_headings);
              if (!m_pendingAnchor.isEmpty()) {
                navigateAnchor(std::exchange(m_pendingAnchor, {}));
              }
            }
          });
  connect(m_editor, &vte::VAsciiDocEditor::documentReady, this,
          [this](const vte::AsciiDocDocumentPtr &p_document, quint64) {
            if (!m_waitingForDocument || !wantsReader() || !m_editor) {
              return;
            }
            if (!p_document) {
              m_waitingForDocument = false;
              showMessage(tr("Unable to render AsciiDoc"));
              return;
            }
            if (m_editor->currentDocument() == p_document) {
              m_waitingForDocument = false;
              renderDocument(p_document);
            }
          });
  connect(edit, &vte::VTextEdit::cursorLineChanged, this,
          &AsciiDocViewWindow::updateCurrentHeading);
  connect(m_editor, &vte::VTextEditor::topLineChanged, this, &AsciiDocViewWindow::syncScroll);
  connect(m_editor, &vte::VAsciiDocEditor::linkActivated, this,
          [this](const QString &p_target) { openLink(p_target, false); });
  connect(m_editor, &vte::VAsciiDocEditor::imageActivated, this,
          &AsciiDocViewWindow::viewImageTarget);
  edit->viewport()->installEventFilter(this);
  connect(edit, &vte::VTextEdit::canInsertFromMimeDataRequested, this,
          [this](const QMimeData *p_data, bool *p_handled, bool *p_allowed) {
            if (isResourceMime(p_data)) {
              *p_handled = true;
              *p_allowed = writable();
            }
          });
  connect(edit, &vte::VTextEdit::insertFromMimeDataRequested, this,
          [this](const QMimeData *p_data, bool *p_handled) {
            if (!*p_handled && writable()) {
              *p_handled = m_resources->insertMimeData(m_editor, p_data);
            }
          });
  connect(edit, &vte::VTextEdit::contextMenuEventRequested, this,
          [this](QContextMenuEvent *p_event, bool *, QScopedPointer<QMenu> *p_menu) {
            if (*p_menu && m_sourceAvailable && !m_imageViewer) {
              extendEditorMenu(p_menu->data(), p_event);
            }
          });
  loadEditor();
  m_comments->syncSource(editorSource(), getBuffer().isModified());
}

void AsciiDocViewWindow::pastePlainText() {
  if (!writable() || m_editor->getTextEdit()->isViewportWidgetFocused()) {
    return;
  }
  const auto text = QApplication::clipboard()->text();
  if (!text.isEmpty() && settlePendingEdits() && writable()) {
    // Bypass resource import, including for single-line URL text.
    m_editor->insertText(text);
  }
}

void AsciiDocViewWindow::extendEditorMenu(QMenu *p_menu, QContextMenuEvent *p_event) {
  const auto &settings = getServices().get<ConfigMgr2>()->getEditorConfig();
  auto *edit = m_editor->getTextEdit();
  const auto actions = p_menu->actions();
  const auto current = [this, epoch = m_sourceEpoch]() {
    return epoch == m_sourceEpoch && m_sourceAvailable && m_mode == ViewWindowMode::Edit &&
           !m_suspended && isEnabled() && m_editor && !m_imageViewer && !m_resizeDialog;
  };
  if (writable()) {
    auto *paste = WidgetUtils::findActionByObjectName(actions, QStringLiteral("edit-paste"));
    if (paste && paste->isEnabled() && !QApplication::clipboard()->text().isEmpty()) {
      auto *plain = new QAction(tr("Paste as Plain Text"), p_menu);
      WidgetUtils::addActionShortcutText(plain, settings.getShortcut(EditorConfig::AltPaste));
      connect(plain, &QAction::triggered, this, [this, current] {
        if (current()) {
          pastePlainText();
        }
      });
      WidgetUtils::insertActionAfter(p_menu, paste, plain);
    }
    p_menu->addSeparator();
    auto *snippet = p_menu->addAction(tr("Insert Snippet"), this, [this, current] {
      if (current()) {
        applySnippet();
      }
    });
    WidgetUtils::addActionShortcutText(snippet, settings.getShortcut(EditorConfig::ApplySnippet));
    const bool hasSelection = edit->hasSelection() && !edit->isViewportWidgetFocused();
    if (hasSelection && getBuffer().isValid() && getBuffer().isAttachmentSupported() &&
        !getBuffer().isReadOnly()) {
      auto *promote = p_menu->addAction(tr("Promote as Attachment"), this, [this, current] {
        if (current()) {
          promoteSelectionAsAttachment();
        }
      });
      promote->setObjectName(QStringLiteral("promoteAsAttachment"));
    }
    if (hasSelection) {
      auto *addTodo = p_menu->addAction(tr("Add as TODO"));
      addTodo->setObjectName(QStringLiteral("addAsTodo"));
      connect(
          addTodo, &QAction::triggered, this,
          [this, edit, current] {
            if (!current() || !edit || !edit->hasSelection() || edit->isViewportWidgetFocused()) {
              return;
            }
            const auto buf = getBuffer();
            auto *bufSvc = getServices().get<BufferService>();
            if (buf.isValid() && buf.isEncrypted() && bufSvc && bufSvc->isProtectedLocking()) {
              return;
            }
            const QString selectedText = PromoteAttachmentHelper::extractSelectedText(edit);
            if (selectedText.trimmed().isEmpty()) {
              return;
            }
            AddTodoTasksDialog::SelectionOptions options;
            options.m_fromProtectedNote = buf.isValid() && buf.isEncrypted();
            if (buf.isValid() && buf.isFileBacked()) {
              options.m_sourceFilePath = buf.resolvedPath();
              options.m_sourceNotebookId = buf.nodeId().notebookId;
            }
            options.m_sourceValid = current;
            AddTodoTasksDialog::runFromSelection(getServices(), selectedText, this, options);
          },
          Qt::QueuedConnection);
    }
  } else if (edit->hasSelection() && !edit->isViewportWidgetFocused()) {
    p_menu->addSeparator();
    auto *addTodo = p_menu->addAction(tr("Add as TODO"));
    addTodo->setObjectName(QStringLiteral("addAsTodo"));
    connect(
        addTodo, &QAction::triggered, this,
        [this, edit, current] {
          if (!current() || !edit || !edit->hasSelection() || edit->isViewportWidgetFocused()) {
            return;
          }
          const auto buf = getBuffer();
          auto *bufSvc = getServices().get<BufferService>();
          if (buf.isValid() && buf.isEncrypted() && bufSvc && bufSvc->isProtectedLocking()) {
            return;
          }
          const QString selectedText = PromoteAttachmentHelper::extractSelectedText(edit);
          if (selectedText.trimmed().isEmpty()) {
            return;
          }
          AddTodoTasksDialog::SelectionOptions options;
          options.m_fromProtectedNote = buf.isValid() && buf.isEncrypted();
          if (buf.isValid() && buf.isFileBacked()) {
            options.m_sourceFilePath = buf.resolvedPath();
            options.m_sourceNotebookId = buf.nodeId().notebookId;
          }
          options.m_sourceValid = current;
          AddTodoTasksDialog::runFromSelection(getServices(), selectedText, this, options);
        },
        Qt::QueuedConnection);
  }
  if (edit->hasSelection()) {
    return;
  }

  auto *first = actions.value(0);
  const auto add = [this, p_menu, first, current](const QString &p_text, auto p_callback,
                                                  Qt::ConnectionType p_type = Qt::AutoConnection) {
    auto *action = new QAction(p_text, p_menu);
    connect(
        action, &QAction::triggered, this,
        [current, callback = std::move(p_callback)] {
          if (current()) {
            callback();
          }
        },
        p_type);
    p_menu->insertAction(first, action);
    return action;
  };
  auto *read = add(tr("&Read"), [this] { m_editRead->trigger(); });
  WidgetUtils::addActionShortcutText(read, settings.getShortcut(EditorConfig::EditRead));
  p_menu->insertSeparator(first);

  const auto doc = m_editor->currentDocument();
  if (!doc) {
    return;
  }
  const bool keyboard = p_event->reason() == QContextMenuEvent::Keyboard;
  const auto cursor = keyboard ? edit->textCursor() : edit->cursorForPosition(p_event->pos());
  const auto hit =
      m_editor->previewAt(cursor.position(), keyboard ? QPoint(-1, -1) : p_event->pos());
  QPointer<QLabel> preview = qobject_cast<QLabel *>(hit.m_widget);
  if (preview && preview->pixmap().isNull()) {
    preview.clear();
  }
  const bool imagePreview =
      preview && preview->objectName() == QLatin1String("asciidocImagePreview");
  const int pos = imagePreview ? hit.m_start : cursor.position();
  if (preview) {
    const int verifyPos = hit.m_anchorPos >= 0 ? hit.m_anchorPos : hit.m_start;
    add(tr("Copy In-Place Preview"), [this, preview, verifyPos] {
      if (preview && m_editor->previewAt(verifyPos).m_widget == preview &&
          !preview->pixmap().isNull()) {
        copyPreview(preview);
      }
    });
    if (!imagePreview && hit.m_onWidget) {
      p_menu->insertSeparator(first);
      return;
    }
  }

  using Kind = vte::adoc::InlineKind;
  const auto reference = referenceAt(*doc, pos);
  const auto kind = reference.m_kind;
  const auto &target = reference.m_target;
  if (kind == Kind::Image && !target.isEmpty()) {
    const auto copyImageAction = [this, target, current] {
      m_resources->requestImage(
          target, [this, current](const QByteArray &p_bytes, const QString &) {
            if (!current()) {
              return;
            }
            const auto image = QImage::fromData(p_bytes);
            if (image.isNull()) {
              showMessage(tr("This image is blocked or unavailable"));
            } else {
              ClipboardUtils::setImageToClipboard(QApplication::clipboard(), image);
            }
          });
    };
    add(tr("&View Image"), [this, target] { viewImageTarget(target); });
    add(tr("Copy Ima&ge"), copyImageAction);
    add(tr("Copy Image Address"), [this, target] { copyDestination(getBuffer(), target); });
    if (writable()) {
      const auto size = AsciiDocViewWindowController::imageSizeEdit(
          doc->source(), reference.m_start, reference.m_end);
      if (size) {
        add(tr("Resize Image"), [this, current, size = *size, preview] {
          if (!writable() || !settlePendingEdits() || !current()) {
            return;
          }
          auto *dialog =
              new ImageSizeDialog(tr("Resize Image"), size.width, size.height,
                                  preview ? preview->pixmap().size() : QSize(), m_editor);
          dialog->setAttribute(Qt::WA_DeleteOnClose);
          m_resizeDialog = dialog;
          connect(dialog, &QDialog::rejected, this, [this] { m_resizeDialog.clear(); });
          connect(dialog, &QDialog::accepted, this, [this, current, size, dialog] {
            m_resizeDialog.clear();
            if (!current() || !writable() || hasPendingEdits()) {
              return;
            }
            const int width = dialog->getImageWidth();
            const int height = dialog->getImageHeight();
            if (width == size.width && height == size.height) {
              return;
            }
            QTextCursor change(m_editor->document());
            change.setPosition(size.start);
            change.setPosition(size.end, QTextCursor::KeepAnchor);
            change.insertText(size.attributes(width, height));
          });
          dialog->open();
        });
      }
    }
    p_menu->insertSeparator(first);
    return;
  }
  if (kind != Kind::Image && !target.isEmpty()) {
    const bool local = kind == Kind::Attribute ||
                       (kind != Kind::Image && target.startsWith(u'#')) ||
                       (kind == Kind::Xref && !target.contains(u'#'));
    // External-link consent may enter a modal loop. Let the native menu unwind first.
    add(
        tr("Open Link"),
        [this, target, local, pos] {
          if (local) {
            m_editor->activateReferenceAt(pos);
          } else {
            openLink(target, true);
          }
        },
        Qt::QueuedConnection);
    if (kind == Kind::Xref || kind == Kind::Link) {
      add(tr("Copy Link"), [this, target, local] {
        copyDestination(getBuffer(), local && !target.startsWith(u'#') ? u'#' + target : target);
      });
    }
    p_menu->insertSeparator(first);
    return;
  }

  if (preview) {
    p_menu->insertSeparator(first);
  }
  const auto heading = m_headingLines.indexOf(cursor.blockNumber());
  if (heading >= 0 && getBuffer().isFileBacked()) {
    add(tr("Copy Link"), [this, doc, heading] {
      const auto id = doc->effectiveHeadingIds().value(heading);
      if (!id.isEmpty()) {
        auto url = QUrl::fromLocalFile(getBuffer().resolvedPath());
        url.setFragment(id, QUrl::DecodedMode);
        ClipboardUtils::setLinkToClipboard(url.toString(QUrl::FullyEncoded));
      }
    });
    p_menu->insertSeparator(first);
  }
}

void AsciiDocViewWindow::viewImageTarget(const QString &p_target) {
  if (p_target.isEmpty() || !m_sourceAvailable || m_mode != ViewWindowMode::Edit || m_suspended ||
      !isEnabled() || !m_editor || m_imageViewer || m_resizeDialog) {
    return;
  }
  if (m_viewer && m_viewer->adapter()) {
    m_viewer->adapter()->invalidateImageView();
  }
  const auto epoch = m_sourceEpoch;
  m_resources->requestImage(p_target, [this, epoch](const QByteArray &p_bytes, const QString &) {
    if (epoch != m_sourceEpoch || !m_sourceAvailable || m_mode != ViewWindowMode::Edit ||
        m_suspended || !isEnabled() || !m_editor || m_imageViewer || m_resizeDialog) {
      return;
    }
    showImageData(p_bytes, QColor(), false);
  });
}

void AsciiDocViewWindow::viewReaderImage(const QString &p_url, const QString &p_background) {
  if (p_url.isEmpty() || !m_sourceAvailable || m_suspended || !isEnabled() || !isVisible() ||
      m_imageViewer || m_resizeDialog || !readerCurrent()) {
    return;
  }
  // Strict AsciiDoc reader only accepts passive raster data URLs (SVGs are rasterized to PNG
  // via Chromium canvas before crossing the bridge).
  if (!p_url.startsWith(QLatin1String("data:image/"), Qt::CaseInsensitive) ||
      p_url.startsWith(QLatin1String("data:image/svg+xml"), Qt::CaseInsensitive)) {
    showMessage(tr("This image is blocked or unavailable"));
    return;
  }
  QByteArray bytes;
  if (!ImageUtils::decodeImageUrl(p_url, bytes)) {
    bytes.fill('\0');
    showMessage(tr("This image is blocked or unavailable"));
    return;
  }
  QBuffer probe(&bytes);
  QByteArray detectedFormat;
  if (probe.open(QIODevice::ReadOnly)) {
    QImageReader reader(&probe);
    reader.setDecideFormatFromContent(true);
    detectedFormat = reader.format().toLower();
    probe.close();
  }
  if (detectedFormat.isEmpty() || detectedFormat == "svg" || detectedFormat == "svgz") {
    bytes.fill('\0');
    showMessage(tr("This image is blocked or unavailable"));
    return;
  }
  const QColor bg(p_background.trimmed());
  showImageData(bytes, bg.isValid() && bg.alpha() > 0 ? bg : QColor(), true);
  bytes.fill('\0');
}

void AsciiDocViewWindow::ensureImageViewer(bool p_fromReader) {
  auto *focus = QApplication::focusWidget();
  if (focus && (focus == this || isAncestorOf(focus))) {
    m_imageOriginFocus = focus;
  } else if (p_fromReader && m_viewer) {
    m_imageOriginFocus = m_viewer;
  } else if (m_mode == ViewWindowMode::Read && m_viewer) {
    m_imageOriginFocus = m_viewer;
  } else if (m_editor) {
    m_imageOriginFocus = m_editor->getTextEdit();
  }
  m_imageViewer = new ImageViewer(getServices(), this, ImageViewer::Mode::Overlay);
  m_imageViewer->setObjectName(QStringLiteral("asciiDocImageViewer"));
  updateImageOverlayGeometry();
  connect(m_imageViewer, &ImageViewer::closeRequested, this, [this] {
    const auto restoreFocus = m_imageOriginFocus;
    closeImage();
    if (restoreFocus && restoreFocus->isVisible()) {
      restoreFocus->setFocus();
    } else if (m_mode == ViewWindowMode::Read && m_viewer) {
      m_viewer->setFocus();
    } else if (m_editor) {
      m_editor->getTextEdit()->setFocus();
    }
  });
}

void AsciiDocViewWindow::showImageData(const QByteArray &p_data, const QColor &p_background,
                                       bool p_fromReader) {
  ensureImageViewer(p_fromReader);
  if (!m_imageViewer->setImageData(p_data, QByteArray(), p_background)) {
    m_imageOriginFocus.clear();
    delete m_imageViewer;
    m_imageViewer.clear();
    showMessage(tr("This image is blocked or unavailable"));
    return;
  }
  m_imageViewer->show();
  m_imageViewer->raise();
  m_imageViewer->setFocus();
}

void AsciiDocViewWindow::updateImageOverlayGeometry() {
  if (m_imageViewer && m_splitter) {
    m_imageViewer->setGeometry(QRect(m_splitter->mapTo(this, QPoint(0, 0)), m_splitter->size()));
  }
}

void AsciiDocViewWindow::closeImage() {
  m_imageOriginFocus.clear();
  if (m_viewer && m_viewer->adapter()) {
    m_viewer->adapter()->invalidateImageView();
  }
  if (auto dialog = std::exchange(m_resizeDialog, {})) {
    dialog->reject();
  }
  if (auto viewer = std::exchange(m_imageViewer, {})) {
    viewer->setImage(QImage());
    viewer->hide();
    viewer->deleteLater();
  }
}

bool AsciiDocViewWindow::ensureViewer() {
  if (m_viewer) {
    return true;
  }
  if (!m_sourceAvailable || getBuffer().isEncrypted()) {
    return false;
  }
  const auto zoom = getServices().get<ConfigMgr2>()->getSessionConfig().getAsciiDocZoomFactor();
  m_viewer = RenderedDocumentViewer::createAsciiDoc(
      getServices(), m_resources, getServices().get<ThemeService>()->getBaseBackground(), zoom,
      this);
  if (!m_viewer) {
    showMessage(tr("Unable to load the AsciiDoc reader"));
    return false;
  }
  m_viewer->setObjectName(QStringLiteral("asciidocViewer"));
  m_splitter->addWidget(m_viewer);
  m_viewer->setVisible(wantsReader());
  m_preview->setSession(m_viewer->jobSession());
  auto *adapter = m_viewer->adapter();
  m_comments->connectReader();
  connect(adapter, &RenderedDocumentAdapter::workFinished, this, &AsciiDocViewWindow::readerReady);
  connect(adapter, &RenderedDocumentAdapter::workFailed, this, [this]() {
    m_pendingPrinter.clear();
    showMessage(tr("Unable to render AsciiDoc"));
  });
  connect(adapter, &RenderedDocumentAdapter::currentHeadingChanged, this,
          &AsciiDocViewWindow::updateCurrentHeading);
  connect(adapter, &RenderedDocumentAdapter::topLineNumberChanged, this, [this](int p_line) {
    if (m_mode != ViewWindowMode::Read || !readerCurrent() || m_loading) {
      return;
    }
    ViewPositionHistory::Entry entry;
    entry.m_mode = ViewWindowMode::Read;
    entry.m_topLineNumber = p_line;
    const bool forceNew = std::exchange(m_recordNextTopLineAsJump, false);
    recordPositionHistoryEntry(entry, forceNew);
  });
  connect(adapter, &RenderedDocumentAdapter::historyReplayCompleted, this,
          [this](quint64 p_requestId, int p_line) {
            if (!readerCurrent() || m_loading || p_requestId == 0 ||
                p_requestId != m_activeHistoryReplayId) {
              return;
            }
            m_activeHistoryReplayId = 0;
            ViewPositionHistory::Entry entry;
            entry.m_mode = ViewWindowMode::Read;
            entry.m_topLineNumber = p_line;
            adoptAsyncRestoredPosition(entry);
          });
  connect(adapter, &WebViewAdapter::findTextReady, this, &AsciiDocViewWindow::showFindResult);
  const auto open = [this](const QString &p_link) {
    if (readerCurrent()) {
      openLink(p_link, false);
    }
  };
  connect(adapter, &RenderedDocumentAdapter::linkRequested, this, open);
  connect(adapter, &RenderedDocumentAdapter::imageViewRequested, this,
          &AsciiDocViewWindow::viewReaderImage);
  connect(m_viewer, &RenderedDocumentViewer::linkOpenRequested, this, open);
  connect(m_viewer, &RenderedDocumentViewer::contextLinkOpenRequested, this,
          [this](const QString &p_link) {
            if (readerCurrent()) {
              openLink(p_link, true);
            }
          });
  connect(m_viewer, &RenderedDocumentViewer::editRequested, this,
          [this]() { setMode(ViewWindowMode::Edit); });
  connect(m_viewer, &RenderedDocumentViewer::exportRequested, this, &ViewWindow2::exportRequested);
  connect(m_viewer, &RenderedDocumentViewer::zoomFactorChanged, this, [this](qreal p_factor) {
    getServices().get<ConfigMgr2>()->getSessionConfig().setAsciiDocZoomFactor(p_factor);
    showZoomFactor(p_factor);
  });
  return true;
}

void AsciiDocViewWindow::retireViewer() {
  closeImage();
  invalidateRender();
  if (!m_viewer) {
    return;
  }
  m_preview->setSession(nullptr);
  m_viewer->jobSession()->invalidate();
  auto *viewer = std::exchange(m_viewer, nullptr);
  disconnect(viewer, nullptr, this, nullptr);
  disconnect(viewer->adapter(), nullptr, this, nullptr);
  viewer->hide();
  viewer->stop();
  delete viewer;
}

bool AsciiDocViewWindow::wantsReader() const {
  return m_sourceAvailable && !m_suspended &&
         (m_mode == ViewWindowMode::Read ||
          (m_mode == ViewWindowMode::Edit && isLivePreviewEnabled()));
}

bool AsciiDocViewWindow::readerCurrent() const {
  return wantsReader() && m_viewer && m_render->isCurrent(m_token) &&
         m_viewer->adapter()->documentGeneration() == m_token &&
         m_viewer->adapter()->isDocumentReady();
}

bool AsciiDocViewWindow::eventFilter(QObject *p_watched, QEvent *p_event) {
  if (p_event->type() == QEvent::ReadOnlyChange && m_resizeDialog && m_editor &&
      p_watched == m_editor->getTextEdit() && m_editor->isReadOnly()) {
    closeImage();
  }
  if ((p_watched == this || p_watched == m_splitter) && m_imageViewer) {
    if (p_event->type() == QEvent::Resize || p_event->type() == QEvent::Move) {
      updateImageOverlayGeometry();
    } else if (p_event->type() == QEvent::Hide || p_event->type() == QEvent::Close ||
               (p_event->type() == QEvent::EnabledChange && !isEnabled())) {
      closeImage();
    }
  }
  if (p_watched == m_editor && (m_imageViewer || m_resizeDialog)) {
    if (p_event->type() == QEvent::Hide ||
        (p_event->type() == QEvent::EnabledChange && !m_editor->isEnabled())) {
      closeImage();
    }
  }
  if (p_event->type() == QEvent::Drop && writable() &&
      p_watched == m_editor->getTextEdit()->viewport()) {
    auto *drop = static_cast<QDropEvent *>(p_event);
    if (isResourceMime(drop->mimeData())) {
      auto *edit = m_editor->getTextEdit();
      edit->setTextCursor(edit->cursorForPosition(drop->position().toPoint()));
      if (m_resources->insertMimeData(m_editor, drop->mimeData())) {
        drop->setDropAction(Qt::CopyAction);
        drop->accept();
        return true;
      }
    }
  }
  return ViewWindow2::eventFilter(p_watched, p_event);
}

void AsciiDocViewWindow::invalidateRender() {
  m_token.clear();
  m_waitingForDocument = false;
  m_render->invalidate();
  if (m_viewer) {
    m_viewer->adapter()->invalidateDocument();
  }
}

void AsciiDocViewWindow::onBufferPublicationChanged(const QString &p_id) {
  if (!wantsReader() || p_id != getBuffer().id() || m_token.isEmpty() ||
      m_render->isCurrent(m_token)) {
    return;
  }
  // A save can advance the core revision before the worker delivers its result.
  // Never adopt an earlier worker's token, even when the source didn't change.
  invalidateRender();
  if (m_editorDirty || hasPendingEdits() || m_lastKnownRevision == getBuffer().getRevision()) {
    requestRender();
  } else if (!getBuffer().getBuffer().isEmpty()) {
    syncEditorFromBufferPreservingPosition();
  }
}

void AsciiDocViewWindow::requestRender() {
  if (!wantsReader() || !ensureViewer() || !m_token.isEmpty()) {
    return;
  }
  if (m_document || !m_editor) {
    renderDocument(m_document);
  } else {
    m_waitingForDocument = true;
    m_editor->requestDocument();
  }
}

void AsciiDocViewWindow::renderDocument(const vte::AsciiDocDocumentPtr &p_doc) {
  if (!wantsReader() || !m_viewer) {
    return;
  }
  if (!m_options.m_syntaxTheme.isValid()) {
    m_options = m_controller->renderOptions();
  }
  m_token = m_render->render(p_doc ? p_doc->source() : m_controller->source(), m_options, p_doc);
}

void AsciiDocViewWindow::readerReady() {
  if (!readerCurrent()) {
    return;
  }
  if (!m_pendingAnchor.isEmpty() || m_pendingLine >= 0) {
    scrollReader(std::exchange(m_pendingLine, -1), std::exchange(m_pendingAnchor, {}));
  } else if (m_persistentLine >= 0 && persistentRestoreAllowed()) {
    m_viewer->adapter()->restorePersistentLine(m_persistentLine);
  } else {
    syncScroll();
  }
  m_persistentLine = -1;
  if (m_pendingFind.m_isValid) {
    const auto highlight = std::exchange(m_pendingFind, {});
    m_viewer->adapter()->findText(highlight.m_patterns, highlight.m_options,
                                  highlight.m_currentMatchLine);
  }
  updateCurrentHeading();
  m_comments->refresh();
  if (m_pendingPrinter) {
    printDocument(std::exchange(m_pendingPrinter, {}));
  }
}

void AsciiDocViewWindow::setMode(ViewWindowMode p_mode) {
  if (!m_controller || m_mode == p_mode || !settlePendingEdits()) {
    return;
  }
  closeImage();
  const bool edit = p_mode == ViewWindowMode::Edit;
  const bool initial = m_mode == ViewWindowMode::Invalid;
  const auto previousLine = initial ? -1 : getScrollPosition();
  if (!initial) {
    emit persistentViewStateRequested();
    clearHighlights();
  }
  if (!edit && m_sourceAvailable && !ensureViewer()) {
    if (!initial) {
      return;
    }
    p_mode = ViewWindowMode::Edit;
  }
  if (m_editor && !edit) {
    m_pendingLine = m_editor->getTopLine();
  }
  m_mode = p_mode == ViewWindowMode::Edit ? ViewWindowMode::Edit : ViewWindowMode::Read;
  if (m_mode == ViewWindowMode::Edit) {
    ensureEditor();
    if (previousLine >= 0) {
      m_editor->scrollToLine(previousLine, false);
    }
    if (const auto current = m_editor->currentDocument()) {
      publishHeadings(current->headings());
    }
  } else if (m_document) {
    publishHeadings(m_document->headings());
  }
  refreshLayout();
  if (readerCurrent()) {
    readerReady();
  }
  emit modeChanged();
  emit statusChanged();
  if (!initial && isVisible()) {
    m_splitter->setFocus();
  }
}

void AsciiDocViewWindow::refreshLayout() {
  const bool edit = m_mode == ViewWindowMode::Edit;
  const bool read = wantsReader();
  const bool enteringSplit =
      edit && read && m_editor && (m_editor->isHidden() || !m_viewer || m_viewer->isHidden());
  if (m_editor) {
    m_editor->setVisible(edit);
    m_editor->setDocumentRetentionEnabled(read);
    m_editor->setInplacePreviewEnabled(edit && isInplacePreviewEnabled());
  }
  if (read) {
    requestRender();
  } else {
    invalidateRender();
    m_document.clear();
  }
  if (m_viewer) {
    m_viewer->setReadMode(!edit);
    m_viewer->setVisible(read);
    if (enteringSplit) {
      // A new splitter can still have zero available width before the first show.
      // Equal weights avoid using the very different native/web size hints.
      const int width = qMax(m_splitter->width(), m_splitter->minimumSizeHint().width());
      m_splitter->setSizes({width, width});
    }
  }
  m_splitter->setFocusProxy(edit ? static_cast<QWidget *>(m_editor) : m_viewer);
  setStatusBarFixed(edit);
  if (statusBar()) {
    statusBar()->setVisible(edit || statusBar()->isMessageVisible());
  }
  setFindAndReplaceReplaceEnabled(writable());
  applyReadableWidth();
  updateCurrentHeading();
  m_comments->refresh();
}

void AsciiDocViewWindow::showEvent(QShowEvent *p_event) {
  ViewWindow2::showEvent(p_event);
  if (m_suspended && m_controller) {
    m_suspended = false;
    refreshLayout();
  }
}

void AsciiDocViewWindow::hideEvent(QHideEvent *p_event) {
  if (m_controller && !m_suspended) {
    if (readerCurrent()) {
      m_pendingLine = m_viewer->adapter()->getTopLineNumber();
    }
    m_suspended = true;
    invalidateRender();
    m_preview->invalidate();
    m_resources->cancelImageRequests();
    if (m_editor) {
      m_editor->setDocumentRetentionEnabled(false);
    }
  }
  ViewWindow2::hideEvent(p_event);
}

void AsciiDocViewWindow::configureEditor() {
  if (!m_editor) {
    return;
  }
  const QScopedValueRollback<bool> loading(m_loading, true);
  const bool modified = m_editor->isModified();
  m_editor->setConfig(editorConfig());
  const auto snapshot = m_controller->currentEditorConfig();
  const vte::Key leader(snapshot.shortcutLeaderKey);
  m_editor->setLeaderKeyToSkip(leader.m_key, leader.m_modifiers);
  if (m_editor->zoomDelta() != snapshot.zoomDelta) {
    m_editor->zoom(snapshot.zoomDelta);
  }
  m_editor->setModified(modified);
}

void AsciiDocViewWindow::refreshPresentation() {
  if (!m_controller || !settlePendingEdits()) {
    return;
  }
  if (readerCurrent()) {
    m_pendingLine = m_viewer->adapter()->getTopLineNumber();
  }
  m_preview->invalidate();
  m_resources->invalidate();
  retireViewer();
  m_options = {};
  configureEditor();
  refreshLayout();
}

void AsciiDocViewWindow::handleThemeChanged() {
  ViewWindow2::handleThemeChanged();
  refreshPresentation();
  m_comments->refresh();
}

void AsciiDocViewWindow::handleEditorConfigChange() {
  ViewWindow2::handleEditorConfigChange();
  if (!m_controller) {
    return;
  }
  // Markdown settings have a separate revision from the text editor's settings.
  const bool serviceChanged = m_preview->updatePlantUmlEndpoint();
  if (m_controller->checkAndUpdateConfigRevision() || serviceChanged || m_editorConfigPending) {
    // Another tab can change the preset during composition or marker cleanup.
    // Don't consume the change until the editor can adopt the latest settings.
    m_editorConfigPending = hasPendingEdits();
    if (m_editorConfigPending) {
      return;
    }
    const auto &settings = getServices().get<ConfigMgr2>()->getEditorConfig();
    m_live->setChecked(settings.getAsciiDocLivePreviewEnabled());
    m_inplace->setChecked(settings.getAsciiDocInplacePreviewEnabled());
    refreshConcealmentActions();
    refreshPresentation();
  }
}

void AsciiDocViewWindow::applyReadableWidth() {
  if (m_editor) {
    const int width =
        getLayoutMode() == ViewWindowLayoutMode::ReadableWidth
            ? getServices().get<ConfigMgr2>()->getWidgetConfig().getReadableWidthMaxPx()
            : 0;
    m_editor->getTextEdit()->setMaxContentWidth(width);
  }
  ViewWindow2::applyReadableWidth();
}

void AsciiDocViewWindow::setupToolBar() {
  auto *bar = createToolBar(this);
  addToolBar(bar);
  using Tool = ViewWindowToolBarHelper2;
  m_editRead = addAction(bar, Tool::EditRead);
  addLeftCommonToolBarActions(bar);
  std::tie(m_undo, m_redo) = TextViewWindowHelper::addUndoRedoActions(bar, getServices(), this);
  const auto addEditSeparator = [this, bar]() {
    auto *separator = bar->addSeparator();
    separator->setVisible(m_mode == ViewWindowMode::Edit);
    connect(this, &ViewWindow2::modeChanged, separator,
            [this, separator]() { separator->setVisible(m_mode == ViewWindowMode::Edit); });
  };
  addEditSeparator();
  auto *heading = addAction(bar, Tool::TypeHeading);
  const auto setLabel = [](QAction *p_action, const QString &p_label) {
    const auto text = p_action->text();
    const auto shortcut = text.indexOf('\t');
    p_action->setText(shortcut < 0 ? p_label : p_label + text.mid(shortcut));
  };
  setLabel(heading, tr("Document Title"));
  for (auto *action : heading->menu()->actions()) {
    const int marker = action->data().toInt();
    if (marker > 0) {
      setLabel(action, marker == 1 ? tr("Document Title") : tr("Section %1").arg(marker - 1));
    }
  }
  addAction(bar, Tool::TypeBold);
  addAction(bar, Tool::TypeItalic);
  addAction(bar, Tool::TypeMark);
  addEditSeparator();
  addAction(bar, Tool::TypeUnorderedList);
  addAction(bar, Tool::TypeOrderedList);
  addAction(bar, Tool::TypeTodoList);
  addAction(bar, Tool::TypeCheckedTodoList);
  addEditSeparator();
  addAction(bar, Tool::TypeCode);
  setLabel(addAction(bar, Tool::TypeCodeBlock), tr("Source Block"));
  setLabel(addAction(bar, Tool::TypeMath), tr("Inline STEM"));
  setLabel(addAction(bar, Tool::TypeMathBlock), tr("Block STEM"));
  addAction(bar, Tool::TypeQuote);
  addAction(bar, Tool::TypeLink);
  addAction(bar, Tool::TypeImage);
  auto *table = addAction(bar, Tool::TypeTable);
  auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(table));
  button->setPopupMode(QToolButton::InstantPopup);
  button->setProperty(PropertyDefs::c_toolButtonWithoutMenuIndicator, true);
  auto *popup = new TableInsertPopup(button, bar);
  table->setMenu(popup);
  connect(popup, &TableInsertPopup::tableSelected, this,
          [this](int p_rows, int p_columns) { insertTable(QSize(p_columns, p_rows)); });
  connect(popup, &TableInsertPopup::dialogRequested, this,
          [this]() { handleTypeAction(TypeTable); });
  m_comments->addTool(bar);
  addRightCommonToolBarActions(bar);
}

void AsciiDocViewWindow::addAdditionalRightToolBarActions(QToolBar *p_bar) {
  addAction(p_bar, ViewWindowToolBarHelper2::MindMap);
  auto *outline = addAction(p_bar, ViewWindowToolBarHelper2::Outline);
  auto *button = qobject_cast<QToolButton *>(p_bar->widgetForAction(outline));
  qobject_cast<OutlinePopup *>(button->menu())->setOutlineProvider(m_outline);
}

void AsciiDocViewWindow::addAdditionalMenuActions(QMenu *p_menu) {
  const auto &settings = getServices().get<ConfigMgr2>()->getEditorConfig();
  m_live = addAction(p_menu, ViewWindowToolBarHelper2::ToggleLivePreview);
  m_live->setObjectName(QStringLiteral("asciidocLivePreview"));
  m_live->setChecked(settings.getAsciiDocLivePreviewEnabled());
  connect(m_live, &QAction::triggered, this, &AsciiDocViewWindow::setLivePreviewEnabled);
  m_inplace = addAction(p_menu, ViewWindowToolBarHelper2::InplacePreview);
  m_inplace->setObjectName(QStringLiteral("asciidocInplacePreview"));
  m_inplace->setChecked(settings.getAsciiDocInplacePreviewEnabled());
  connect(m_inplace, &QAction::triggered, this, &AsciiDocViewWindow::setInplacePreviewEnabled);
  connect(this, &ViewWindow2::modeChanged, this,
          [this]() { m_live->setEnabled(m_mode == ViewWindowMode::Edit); });

  using Mode = MarkdownEditorConfig::ConcealmentMode;
  auto *menu = addAction(p_menu, ViewWindowToolBarHelper2::Concealment)->menu();
  m_concealmentActions = new QActionGroup(menu);
  const auto addPreset = [this, menu](Mode p_mode, const QString &p_text, const QString &p_name,
                                      const QString &p_toolTip) {
    auto *action = menu->addAction(p_text);
    action->setObjectName(p_name);
    action->setToolTip(p_toolTip);
    action->setCheckable(true);
    action->setData(static_cast<int>(p_mode));
    m_concealmentActions->addAction(action);
  };
  addPreset(Mode::None, tr("None"), QStringLiteral("concealmentNoneAction"),
            tr("Show all AsciiDoc source"));
  addPreset(
      Mode::Passive, tr("Passive"), QStringLiteral("concealmentPassiveAction"),
      tr("Shorten long link, image and cross-reference targets while showing AsciiDoc syntax"));
  addPreset(Mode::Moderate, tr("Moderate"), QStringLiteral("concealmentModerateAction"),
            tr("Hide formatting markers and link syntax until the cursor enters, and shorten long "
               "destinations"));
  addPreset(Mode::Aggressive, tr("Aggressive"), QStringLiteral("concealmentAggressiveAction"),
            tr("Keep formatting markers hidden, reveal links on cursor entry and shorten long "
               "destinations"));
  refreshConcealmentActions();
  connect(m_concealmentActions, &QActionGroup::triggered, this, [this](QAction *p_action) {
    if (!settlePendingEdits()) {
      refreshConcealmentActions();
      return;
    }
    m_controller->setConcealmentMode(static_cast<Mode>(p_action->data().toInt()));
    // Standalone windows don't receive the view area's configuration broadcast.
    handleEditorConfigChange();
  });
}

void AsciiDocViewWindow::refreshConcealmentActions() {
  const auto mode = getServices().get<ConfigMgr2>()->getEditorConfig().getAsciiDocConcealmentMode();
  for (auto *action : m_concealmentActions->actions()) {
    action->setChecked(action->data().toInt() == static_cast<int>(mode));
  }
}

bool AsciiDocViewWindow::isLivePreviewEnabled() const { return m_live->isChecked(); }

void AsciiDocViewWindow::setLivePreviewEnabled(bool p_enabled) {
  m_live->setChecked(p_enabled);
  getServices().get<ConfigMgr2>()->getEditorConfig().setAsciiDocLivePreviewEnabled(p_enabled);
  if (m_mode == ViewWindowMode::Edit) {
    refreshLayout();
    syncScroll();
  }
}

bool AsciiDocViewWindow::isInplacePreviewEnabled() const { return m_inplace->isChecked(); }

void AsciiDocViewWindow::setInplacePreviewEnabled(bool p_enabled) {
  if (!settlePendingEdits()) {
    m_inplace->setChecked(
        getServices().get<ConfigMgr2>()->getEditorConfig().getAsciiDocInplacePreviewEnabled());
    return;
  }
  m_inplace->setChecked(p_enabled);
  getServices().get<ConfigMgr2>()->getEditorConfig().setAsciiDocInplacePreviewEnabled(p_enabled);
  if (!p_enabled) {
    m_preview->invalidate();
  }
  if (m_editor && m_mode == ViewWindowMode::Edit) {
    m_editor->setInplacePreviewEnabled(p_enabled);
  }
}

void AsciiDocViewWindow::insertTable(const QSize &p_size) {
  if (writable()) {
    m_editor->handleTypeAction(vte::AsciiDocAction::Table, p_size);
  }
}

void AsciiDocViewWindow::handleTypeAction(int p_action) {
  if (!writable()) {
    return;
  }
  using Action = vte::AsciiDocAction;
  const QPointer<vte::VAsciiDocEditor> editor(m_editor);
  const auto epoch = m_sourceEpoch;
  const auto current = [this, editor, epoch]() {
    return editor && editor == m_editor && epoch == m_sourceEpoch && writable();
  };
  const auto type = [editor](Action p_type, const QVariant &p_data = {}) {
    editor->handleTypeAction(p_type, p_data);
  };
  switch (p_action) {
  case TypeHeadingNone:
    type(Action::ClearHeading);
    break;
  case TypeHeading1:
    type(Action::DocumentTitle);
    break;
  case TypeHeading2:
  case TypeHeading3:
  case TypeHeading4:
  case TypeHeading5:
  case TypeHeading6:
    type(Action::Section, p_action - 1);
    break;
  case TypeBold:
    type(Action::Bold);
    break;
  case TypeItalic:
    type(Action::Italic);
    break;
  case TypeMark:
    type(Action::Mark);
    break;
  case TypeCode:
    type(Action::Code);
    break;
  case TypeUnorderedList:
    type(Action::UnorderedList);
    break;
  case TypeOrderedList:
    type(Action::OrderedList);
    break;
  case TypeTodoList:
  case TypeCheckedTodoList:
    type(Action::Checklist, p_action == TypeCheckedTodoList);
    break;
  case TypeQuote:
    type(Action::Quote);
    break;
  case TypeMath:
    type(Action::Stem);
    break;
  case TypeMathBlock:
    type(Action::StemBlock);
    break;
  case TypeImage:
    m_resources->insertImage(editor);
    break;
  case TypeLink: {
    const bool inWidget = editor->getTextEdit()->isViewportWidgetFocused();
    QString tableSelected;
    const quint64 tableTarget = editor->beginTableAction(&tableSelected);
    if (inWidget && tableTarget == 0) {
      break;
    }
    QPointer<LinkInsertDialog> dialog(new LinkInsertDialog(
        tr("Insert Link"), tableTarget != 0 ? tableSelected : selectedText(), {}, true, this));
    dialog->setLocationSearchContext(&getServices(), getNodeId().notebookId,
                                     getBuffer().getResourceBasePath(), false, getBuffer().id());
    QVector<LocationCreatedResource> createdResources;
    dialog->setResourceCreatedCallback(
        [&createdResources](const LocationCreatedResource &p_resource) {
          createdResources.append(p_resource);
        });
    const Buffer2 bufferSnapshot = getBuffer();
    ServiceLocator *services = &getServices();
    bool inserted = false;
    const int execResult = dialog->exec();
    const bool targetValid = tableTarget != 0 ? (editor && editor == m_editor && writable() &&
                                                 getBuffer().id() == bufferSnapshot.id())
                                              : current();
    if (execResult == QDialog::Accepted && targetValid && dialog) {
      const QStringList args{dialog->getLinkText(), dialog->getLinkUrl()};
      if (tableTarget != 0) {
        inserted = editor->completeTableAction(tableTarget, Action::Link, args);
      } else {
        inserted = editor->handleTypeAction(Action::Link, args);
      }
    } else if (tableTarget != 0 && editor) {
      editor->cancelTableAction(tableTarget);
    }
    if (!inserted) {
      for (const auto &resource : createdResources) {
        LocationInputSearchController::rollbackCreatedResource(services, resource, bufferSnapshot);
      }
    }
    delete dialog.data();
    break;
  }
  case TypeCodeBlock: {
    auto languages = AsciiDocRenderController::diagramLanguages();
    for (const auto &language : vte::SyntaxHighlighting::languages()) {
      if (!language.second.contains(' ')) {
        languages.append(language.second);
      }
    }
    languages.removeDuplicates();
    languages.sort(Qt::CaseInsensitive);
    languages.prepend(QString());
    bool ok = false;
    const auto language =
        QInputDialog::getItem(this, tr("Source Block"), tr("Language"), languages, 0, true, &ok)
            .trimmed();
    if (ok && current() && !editor->handleTypeAction(Action::SourceBlock, language)) {
      showMessage(tr("Invalid source language"));
    }
    break;
  }
  case TypeTable: {
    // The shared grid is the quick path. Its Markdown dialog also exposes alignment,
    // which the native AsciiDoc insertion action does not accept.
    QPointer<QDialog> dialog(new QDialog(this));
    dialog->setWindowTitle(tr("Insert Table"));
    auto *form = new QFormLayout(dialog);
    auto *columns = new QSpinBox(dialog);
    auto *rows = new QSpinBox(dialog);
    for (auto *field : {columns, rows}) {
      field->setRange(1, 256);
      field->setValue(2);
    }
    form->addRow(tr("Columns"), columns);
    form->addRow(tr("Rows"), rows);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    if (dialog->exec() == QDialog::Accepted && current() && dialog) {
      insertTable(QSize(columns->value(), rows->value()));
    }
    delete dialog.data();
    break;
  }
  }
}

void AsciiDocViewWindow::publishHeadings(const QVector<vte::adoc::HeadingInfo> &p_headings) {
  auto outline = QSharedPointer<Outline>::create();
  const bool title = !p_headings.isEmpty() && p_headings.first().m_documentTitle;
  outline->m_headings.reserve(p_headings.size());
  m_headingLines.clear();
  m_headingLines.reserve(p_headings.size());
  for (const auto &heading : p_headings) {
    outline->m_headings.append(Outline::Heading(
        heading.m_title, heading.m_documentTitle ? 1 : qMax(1, heading.m_level + int(title))));
    m_headingLines.append(heading.m_line);
  }
  m_outline->setOutline(outline);
  updateCurrentHeading();
}

bool AsciiDocViewWindow::isCommentsSupported() const {
  return m_comments && m_comments->supported();
}

QSharedPointer<CommentProvider> AsciiDocViewWindow::getCommentProvider() const {
  return m_comments ? m_comments->provider() : nullptr;
}

void AsciiDocViewWindow::updateCurrentHeading() {
  int index = -1;
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    const auto line = m_editor->getCursorPosition().first;
    const auto it = std::upper_bound(m_headingLines.cbegin(), m_headingLines.cend(), line);
    index = int(it - m_headingLines.cbegin()) - 1;
  } else if (readerCurrent()) {
    index = m_headingIds.indexOf(m_viewer->adapter()->currentHeadingAnchor());
  }
  m_outline->setCurrentHeadingIndex(index);
}

void AsciiDocViewWindow::scrollReader(int p_line, const QString &p_anchor) {
  m_persistentLine = -1;
  if (readerCurrent()) {
    m_viewer->adapter()->scrollToPosition({p_line, p_anchor});
  } else {
    m_pendingLine = p_line;
    m_pendingAnchor = p_anchor;
  }
}

void AsciiDocViewWindow::syncScroll() {
  if (!m_loading && m_mode == ViewWindowMode::Edit && m_editor && wantsReader()) {
    scrollReader(m_editor->getTopLine());
  }
}

void AsciiDocViewWindow::navigateAnchor(const QString &p_anchor) {
  if (m_mode == ViewWindowMode::Read) {
    scrollReader(-1, p_anchor);
    return;
  }
  const auto doc = m_editor->currentDocument();
  if (!doc) {
    m_pendingAnchor = p_anchor;
    return;
  }
  const auto index = doc->effectiveHeadingIds().indexOf(p_anchor);
  if (index >= 0) {
    m_editor->scrollToLine(doc->headings().at(index).m_line, true);
  } else if (const int pos = doc->targetPosition(p_anchor); pos >= 0) {
    m_editor->scrollToLine(m_editor->document()->findBlock(pos).blockNumber(), true);
    applySourcePosition(m_editor->getTextEdit(), {pos, pos});
  }
}

void AsciiDocViewWindow::openLink(const QString &p_link, bool p_contextMenu) {
  if (!m_sourceAvailable || !isEnabled() || m_suspended) {
    return;
  }
  if (p_link.startsWith('#')) {
    navigateAnchor(QUrl(p_link).fragment(QUrl::FullyDecoded));
    return;
  }
  m_controller->openLink(getBuffer(), p_link, getLinkOpenSettings(p_contextMenu), this);
}

bool AsciiDocViewWindow::navigateToSourcePosition(const SourcePosition &p_position) {
  if (!m_sourceAvailable || !p_position.isValid()) {
    return false;
  }
  if (m_mode == ViewWindowMode::Edit) {
    return applySourcePosition(m_editor->getTextEdit(), p_position);
  }
  const auto text = editorSource();
  if (p_position.m_end > text.size() ||
      (p_position.m_start < text.size() && text.at(p_position.m_start).isLowSurrogate()) ||
      (p_position.m_end < text.size() && text.at(p_position.m_end).isLowSurrogate())) {
    return false;
  }
  scrollReader(QStringView(text).left(p_position.m_start).count(QLatin1Char('\n')));
  return true;
}

void AsciiDocViewWindow::fetchNavigationTargets(NavigationTargetsCallback p_callback) {
  if (!p_callback) {
    return;
  }
  QVector<NavigationTarget> targets;
  if (m_editor && m_mode == ViewWindowMode::Edit && m_sourceAvailable) {
    const auto doc = m_editor->currentDocument();
    if (doc) {
      auto *edit = m_editor->getTextEdit();
      const auto add = [this, &targets, edit, &doc](int p_pos) {
        QTextCursor cursor(edit->document());
        cursor.setPosition(p_pos);
        const auto rect = edit->cursorRect(cursor);
        if (cursor.block().isVisible() && rect.intersects(edit->viewport()->rect())) {
          const QPointer<vte::VAsciiDocEditor> editor(m_editor);
          targets.append({edit->viewport(), rect, [editor, doc, p_pos]() {
                            if (editor && editor->isVisible() && editor->currentDocument() == doc) {
                              editor->activateReferenceAt(p_pos);
                            }
                          }});
        }
      };
      using Kind = vte::adoc::InlineKind;
      for (const auto &span : doc->inlines()) {
        if (span.m_kind == Kind::Link || span.m_kind == Kind::Xref || span.m_kind == Kind::Image ||
            span.m_kind == Kind::Attribute) {
          add(span.m_start);
        }
      }
      for (const auto &block : doc->blocks()) {
        if (block.m_kind == vte::adoc::BlockKind::Image) {
          add(block.m_start);
        }
      }
    }
  }
  if (!readerCurrent()) {
    p_callback(std::move(targets));
    return;
  }
  m_viewer->fetchNavigationTargets([targets = std::move(targets), callback = std::move(p_callback)](
                                       QVector<NavigationTarget> p_more) mutable {
    targets.append(std::move(p_more));
    callback(std::move(targets));
  });
}

int AsciiDocViewWindow::getCursorPosition() const {
  return m_mode == ViewWindowMode::Edit && m_editor ? m_editor->getCursorPosition().first : -1;
}

int AsciiDocViewWindow::getScrollPosition() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return m_editor->getTextEdit()->verticalScrollBar()->value();
  }
  return readerCurrent() ? m_viewer->adapter()->getTopLineNumber() : m_pendingLine;
}

ViewWindow2::ViewPositionState AsciiDocViewWindow::capturePositionState() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return captureEditorPositionState(m_editor->getTextEdit());
  }
  ViewPositionState state;
  state.m_topLineNumber = getScrollPosition();
  return state;
}

void AsciiDocViewWindow::restorePositionState(const ViewPositionState &p_state) {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    applyEditorPositionState(m_editor->getTextEdit(), p_state);
    syncScroll();
  } else if (p_state.m_topLineNumber >= 0) {
    scrollReader(p_state.m_topLineNumber);
  }
}

ViewPositionHistory::Entry AsciiDocViewWindow::captureHistoryPosition() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return captureTextEditHistoryPosition(m_editor->getTextEdit(), ViewWindowMode::Edit);
  }
  ViewPositionHistory::Entry entry;
  entry.m_mode = ViewWindowMode::Read;
  entry.m_topLineNumber = getScrollPosition();
  return entry;
}

bool AsciiDocViewWindow::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    if (applyTextEditHistoryPosition(m_editor->getTextEdit(), p_entry)) {
      syncScroll();
      return true;
    }
    return false;
  }
  const int targetLine =
      p_entry.hasTopLine() ? p_entry.m_topLineNumber : p_entry.effectiveCursorLine();
  if (targetLine < 0) {
    return false;
  }
  if (!readerCurrent() || !m_viewer) {
    return false;
  }
  const quint64 requestId = m_viewer->adapter()->replayHistoryLine(targetLine);
  if (requestId == 0) {
    return false;
  }
  m_activeHistoryReplayId = requestId;
  return true;
}

QJsonObject AsciiDocViewWindow::capturePersistentViewStates() const {
  if (!m_sourceAvailable || !getBuffer().isValid() || !isEnabled()) {
    return {};
  }
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    return {{QStringLiteral("asciidoc.edit"), encodePosition(capturePositionState())}};
  }
  if (!readerCurrent() || m_persistentLine >= 0 || getScrollPosition() < 0) {
    return {};
  }
  return {{QStringLiteral("asciidoc.read"), encodePosition(capturePositionState())}};
}

void AsciiDocViewWindow::restorePersistentViewStates(const QJsonObject &p_states) {
  if (!m_sourceAvailable || !m_pendingAnchor.isEmpty() || m_pendingLine >= 0) {
    return;
  }
  if (m_mode == ViewWindowMode::Edit) {
    restorePositionState(
        decodePosition(p_states.value(QStringLiteral("asciidoc.edit")).toObject()));
  } else {
    m_persistentLine =
        decodePosition(p_states.value(QStringLiteral("asciidoc.read")).toObject()).m_topLineNumber;
    if (readerCurrent() && m_persistentLine >= 0) {
      m_viewer->adapter()->restorePersistentLine(std::exchange(m_persistentLine, -1));
    }
  }
}

void AsciiDocViewWindow::applyFileOpenSettings(const FileOpenSettings &p_settings) {
  if (!m_sourceAvailable) {
    return;
  }
  if (p_settings.m_sourcePosition.isValid()) {
    navigateToSourcePosition(p_settings.m_sourcePosition);
    return;
  }
  const auto &search = p_settings.m_searchHighlight;
  if (!p_settings.m_anchor.isEmpty()) {
    navigateAnchor(p_settings.m_anchor);
  } else if (p_settings.m_lineNumber >= 0) {
    if (m_mode == ViewWindowMode::Edit) {
      m_editor->scrollToLine(p_settings.m_lineNumber, true);
    } else if (!search.m_isValid) {
      scrollReader(p_settings.m_lineNumber);
    }
  }
  if (writable() && p_settings.m_cursorOffset >= 0) {
    WidgetUtils::applyCursorOffset(m_editor->getTextEdit(), p_settings.m_cursorOffset);
  }
  if (search.m_isValid) {
    if (m_mode == ViewWindowMode::Edit) {
      const auto result = m_editor->findText(
          search.m_patterns, TextViewWindowHelper::toEditorFindFlags(search.m_options), 0, -1,
          search.m_currentMatchLine);
      showFindResult(search.m_patterns, result.m_totalMatches, result.m_currentMatchIndex);
    } else if (readerCurrent()) {
      m_viewer->adapter()->findText(search.m_patterns, search.m_options, search.m_currentMatchLine);
    } else {
      m_pendingFind = search;
    }
  }
}

void AsciiDocViewWindow::handleFindTextChanged(const QString &p_text, FindOptions p_options) {
  if (m_mode == ViewWindowMode::Edit) {
    TextViewWindowHelper::handleFindTextChanged(this, p_text, p_options);
  } else if (p_options & FindOption::IncrementalSearch) {
    handleFindNext({p_text}, p_options);
  }
}

void AsciiDocViewWindow::handleFindNext(const QStringList &p_texts, FindOptions p_options) {
  if (m_mode == ViewWindowMode::Edit) {
    TextViewWindowHelper::handleFindNext(this, p_texts, p_options);
  } else if (readerCurrent()) {
    m_viewer->adapter()->findText(p_texts, p_options);
  } else {
    m_pendingFind = {p_texts, p_options, -1, true};
  }
}

void AsciiDocViewWindow::handleReplace(const QString &p_text, FindOptions p_options,
                                       const QString &p_replace) {
  if (writable() && settlePendingEdits()) {
    TextViewWindowHelper::handleReplace(this, p_text, p_options, p_replace);
  }
}

void AsciiDocViewWindow::handleReplaceAll(const QString &p_text, FindOptions p_options,
                                          const QString &p_replace) {
  if (writable() && settlePendingEdits()) {
    TextViewWindowHelper::handleReplaceAll(this, p_text, p_options, p_replace);
  }
}

void AsciiDocViewWindow::handleFindAndReplaceWidgetOpened() {
  setFindAndReplaceReplaceEnabled(writable());
}

void AsciiDocViewWindow::handleFindAndReplaceWidgetClosed() { clearHighlights(); }

void AsciiDocViewWindow::clearHighlights() {
  m_pendingFind = {};
  if (m_editor) {
    TextViewWindowHelper::clearSearchHighlights(this);
  }
  if (readerCurrent()) {
    m_viewer->adapter()->findText({}, FindOption::FindNone);
  }
}

void AsciiDocViewWindow::applySnippet(const QString &p_name) {
  if (writable() && settlePendingEdits()) {
    TextViewWindowHelper::applySnippetByName2(this, p_name);
  }
}

void AsciiDocViewWindow::applySnippet() {
  if (writable() && settlePendingEdits()) {
    TextViewWindowHelper::applySnippetPrompt2(this);
  }
}

QString AsciiDocViewWindow::selectedText() const {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    if (m_editor->getTextEdit()->isViewportWidgetFocused()) {
      return m_editor->focusedPreviewSelectedText();
    }
    return m_editor->getTextEdit()->selectedText();
  }
  return readerCurrent() ? m_viewer->selectedText() : QString();
}

QPoint AsciiDocViewWindow::getFloatingWidgetPosition() {
  return m_mode == ViewWindowMode::Edit ? TextViewWindowHelper::getFloatingWidgetPosition(this)
                                        : ViewWindow2::getFloatingWidgetPosition();
}

void AsciiDocViewWindow::scrollUp() { scroll(true); }
void AsciiDocViewWindow::scrollDown() { scroll(false); }

void AsciiDocViewWindow::scroll(bool p_up) {
  const auto *focus = QApplication::focusWidget();
  const bool viewerFocused = m_viewer && m_viewer->isVisible() && focus &&
                             (focus == m_viewer || m_viewer->isAncestorOf(focus));
  if (readerCurrent() && (m_mode == ViewWindowMode::Read || viewerFocused)) {
    m_viewer->adapter()->scroll(p_up);
  } else if (m_mode == ViewWindowMode::Edit && m_editor) {
    auto *vbar = m_editor->getTextEdit()->verticalScrollBar();
    if (vbar && (vbar->minimum() != vbar->maximum())) {
      vbar->triggerAction(p_up ? QAbstractSlider::SliderSingleStepSub
                               : QAbstractSlider::SliderSingleStepAdd);
    }
  }
}

void AsciiDocViewWindow::zoom(bool p_zoomIn) { setZoom(p_zoomIn ? 1 : -1); }
void AsciiDocViewWindow::resetZoom() { setZoom(0); }

void AsciiDocViewWindow::setZoom(int p_steps) {
  if (m_mode == ViewWindowMode::Edit && m_editor) {
    m_editor->zoom(p_steps ? m_editor->zoomDelta() + p_steps : 0);
    showZoomDelta(m_controller->persistZoomDelta(m_editor->zoomDelta()));
  } else if (m_viewer) {
    const auto factor = p_steps ? qBound(0.25, m_viewer->zoomFactor() + 0.1 * p_steps, 5.0) : 1.0;
    m_viewer->setZoomFactor(factor);
    getServices().get<ConfigMgr2>()->getSessionConfig().setAsciiDocZoomFactor(factor);
    showZoomFactor(factor);
  }
}

void AsciiDocViewWindow::handlePrint() {
  if (!m_sourceAvailable || !settlePendingEdits()) {
    return;
  }
  const QPointer<AsciiDocViewWindow> guard(this);
  const auto epoch = m_sourceEpoch;
  const auto mode = m_mode;
  const auto printer = PrintUtils::promptForPrint(!selectedText().isEmpty(), this);
  if (guard && epoch == m_sourceEpoch && mode == m_mode) {
    printDocument(printer);
  }
}

void AsciiDocViewWindow::printDocument(const QSharedPointer<QPrinter> &p_printer) {
  if (!p_printer || !m_sourceAvailable || !isEnabled() || !settlePendingEdits()) {
    return;
  }
  if (m_mode == ViewWindowMode::Edit) {
    m_editor->getTextEdit()->print(p_printer.get());
  } else if (readerCurrent()) {
    // WebEngine retains a raw printer pointer until printFinished.
    connect(
        m_viewer, &QWebEngineView::printFinished, m_viewer,
        [printer = p_printer](bool) { Q_UNUSED(printer); }, Qt::SingleShotConnection);
    m_viewer->print(p_printer.get());
  } else {
    m_pendingPrinter = p_printer;
    requestRender();
  }
}

void AsciiDocViewWindow::promoteSelectionAsAttachment() {
  if (!writable() || !m_editor || m_imageViewer || m_resizeDialog) {
    return;
  }
  auto *edit = m_editor->getTextEdit();
  if (!edit || !edit->hasSelection() || edit->isViewportWidgetFocused()) {
    return;
  }

  ServiceLocator *services = &getServices();
  auto *bufSvc = services->get<BufferService>();
  if (!bufSvc) {
    return;
  }

  Buffer2 bufferSnapshot = getBuffer();
  if (!bufferSnapshot.isValid() || !bufferSnapshot.isAttachmentSupported() ||
      bufferSnapshot.isReadOnly() ||
      (bufferSnapshot.isEncrypted() && bufSvc->isProtectedLocking())) {
    return;
  }

  const quint64 epoch = m_sourceEpoch;
  const QString bufferId = bufferSnapshot.id();
  const NodeIdentifier nodeId = bufferSnapshot.nodeId();
  const QString resolvedPath = bufferSnapshot.resolvedPath();
  const QString baseDir = bufferSnapshot.getResourceBasePath();
  const bool encrypted = bufferSnapshot.isEncrypted();
  const auto selection = edit->getSelection();
  const QString selectedText = PromoteAttachmentHelper::extractSelectedText(edit);
  if (!selection.isValid() || baseDir.isEmpty()) {
    return;
  }

  const QPointer<AsciiDocViewWindow> guard(this);
  const QPointer<QObject> bufSvcGuard(bufSvc->asQObject());
  bool contentChanged = false;
  const auto watch = connect(edit, &vte::VTextEdit::contentsChanged, this,
                             [&contentChanged]() { contentChanged = true; });
  const auto unwatch = qScopeGuard([&]() { QObject::disconnect(watch); });

  const auto current = [&]() {
    if (!guard || !bufSvcGuard || contentChanged || epoch != m_sourceEpoch || !m_sourceAvailable ||
        m_mode != ViewWindowMode::Edit || m_suspended || !isEnabled() || !m_editor ||
        m_imageViewer || m_resizeDialog || !writable() || edit->isViewportWidgetFocused() ||
        getBuffer().id() != bufferId || !(edit->getSelection() == selection)) {
      return false;
    }
    const Buffer2 live = bufSvc->getBufferHandle(bufferId);
    return live.isValid() && live.isAttachmentSupported() && !live.isReadOnly() &&
           (!live.isEncrypted() || !bufSvc->isProtectedLocking()) && live.nodeId() == nodeId &&
           live.resolvedPath() == resolvedPath;
  };

  const QString fileName = PromoteAttachmentHelper::promptForAttachmentFileName(
      this, bufSvc, encrypted, QFileInfo(resolvedPath).suffix());
  if (fileName.isEmpty() || !current() || !settlePendingEdits() || !current()) {
    return;
  }

  const QByteArray expectedUtf8 = selectedText.toUtf8();
  const auto result = AttachmentController::createAttachmentWithContent(services, bufferSnapshot,
                                                                        fileName, selectedText);
  if (!result.isSuccess()) {
    if (!result.filename.isEmpty() && bufSvcGuard) {
      if (!AttachmentController::rollbackCreatedAttachment(services, bufferId, nodeId, resolvedPath,
                                                           result.filename, expectedUtf8) &&
          guard) {
        showMessage(tr("Unable to clean up uncommitted attachment: %1").arg(result.filename));
      }
    }
    if (guard && !result.errorMessage.isEmpty()) {
      showMessage(result.errorMessage);
    }
    return;
  }

  const QString relPath = QDir(baseDir).relativeFilePath(result.absolutePath);
  const QString encoded = QDir::isRelativePath(relPath)
                              ? QString::fromLatin1(QUrl::toPercentEncoding(relPath, "/"))
                              : QString();
  const bool verified = AttachmentController::verifyCreatedAttachmentMatches(
      services, bufferId, nodeId, resolvedPath, result.filename, expectedUtf8);
  bool inserted = false;
  if (current() && verified && !encoded.isEmpty()) {
    auto editBlockCursor = edit->textCursor();
    editBlockCursor.beginEditBlock();
    edit->removeSelectedText();
    edit->clearOverriddenSelection();
    inserted = m_editor->handleTypeAction(vte::AsciiDocAction::Link,
                                          QStringList{result.filename, encoded});
    editBlockCursor.endEditBlock();
    if (!inserted && guard && m_editor) {
      edit->undo();
    }
  }
  if (!inserted) {
    if (bufSvcGuard) {
      if (!AttachmentController::rollbackCreatedAttachment(services, bufferId, nodeId, resolvedPath,
                                                           result.filename, expectedUtf8) &&
          guard) {
        showMessage(tr("Unable to clean up uncommitted attachment: %1").arg(result.filename));
      }
    }
    return;
  }
}
