#include "markdowncomments.h"

#include <QAction>
#include <QApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>

#include <vtextedit/vtextedit.h>

#include <controllers/commentcontroller.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <gui/services/themeservice.h>
#include <gui/utils/commentcolorswatch.h>
#include <gui/utils/widgetutils.h>

#include "asciidocviewwindow.h"
#include "buttonpopup.h"
#include "commentprovider.h"
#include "editors/markdowneditor.h"
#include "editors/markdownviewer.h"
#include "editors/markdownvieweradapter.h"
#include "editors/rendereddocumentadapter.h"
#include "editors/rendereddocumentviewer.h"
#include "markdownviewwindow2.h"
#include "pdfannotationtoolbar.h"
#include "viewwindowtoolbarhelper2.h"

#include <vtextedit/vasciidoceditor.h>
using namespace vnotex;

namespace {
QString canonical(QString p_source) {
  if (p_source.startsWith(QChar::ByteOrderMark)) {
    p_source.remove(0, 1);
  }
  if (p_source.contains(QLatin1Char('\r'))) {
    p_source.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    p_source.replace(QLatin1Char('\r'), QLatin1Char('\n'));
  }
  return p_source;
}

int bomLength(const QTextDocument *p_document) {
  return p_document->characterAt(0) == QChar::ByteOrderMark ? 1 : 0;
}

bool attached(const Comment &p_comment, const QString &p_anchorType) {
  return p_comment.m_anchor.value(QStringLiteral("type")) == p_anchorType &&
         !MarkdownRangeAnchor::isDetached(p_comment.m_anchor);
}
} // namespace

namespace vnotex {
// Scoped to the service locator's store, not to a particular pane or a global registry.
class MarkdownCommentSession final : public CommentController {
  Q_OBJECT
public:
  using CommentController::CommentController;
  int views = 0;
  bool deferredDraft = false;
};
} // namespace vnotex

MarkdownComments::MarkdownComments(MarkdownViewWindow2 &p_window)
    : QObject(&p_window), m_window(p_window), m_markdownWindow(&p_window),
      m_anchorType(MarkdownRangeAnchor::type()),
      m_fingerprintKey(QStringLiteral("markdownSourceSha256")),
      m_actionObjectName(QStringLiteral("markdownHighlightSelection")) {}

MarkdownComments::MarkdownComments(AsciiDocViewWindow &p_window)
    : QObject(&p_window), m_window(p_window), m_asciiDocWindow(&p_window),
      m_anchorType(AsciiDocRangeAnchor::type()),
      m_fingerprintKey(QStringLiteral("asciidocSourceSha256")),
      m_actionObjectName(QStringLiteral("asciidocHighlightSelection")) {}

bool MarkdownComments::isReadMode() const { return m_window.getMode() == ViewWindowMode::Read; }
ServiceLocator &MarkdownComments::services() const {
  return m_markdownWindow ? m_markdownWindow->getServices() : m_asciiDocWindow->getServices();
}

void MarkdownComments::showMessage(const QString &p_message) const {
  if (m_markdownWindow) {
    m_markdownWindow->showMessage(p_message);
  } else if (m_asciiDocWindow) {
    m_asciiDocWindow->showMessage(p_message);
  }
}

quint64 MarkdownComments::bufferGeneration() const {
  return m_markdownWindow ? m_markdownWindow->getBufferGeneration()
                          : m_asciiDocWindow->getBufferGeneration();
}

vte::VTextEditor *MarkdownComments::editor() const {
  if (m_markdownWindow) {
    return m_markdownWindow->m_editor;
  }
  return m_asciiDocWindow ? m_asciiDocWindow->m_editor : nullptr;
}

RenderedDocumentViewer *MarkdownComments::viewer() const {
  if (m_markdownWindow) {
    return m_markdownWindow->m_viewer;
  }
  return m_asciiDocWindow ? m_asciiDocWindow->m_viewer : nullptr;
}

RenderedDocumentAdapter *MarkdownComments::adapter() const {
  if (m_markdownWindow) {
    return m_markdownWindow->adapter();
  }
  return m_asciiDocWindow && m_asciiDocWindow->m_viewer ? m_asciiDocWindow->m_viewer->adapter()
                                                        : nullptr;
}

bool MarkdownComments::canPropagateSourceChange() const {
  if (m_markdownWindow) {
    return !m_markdownWindow->m_rebindingBuffer &&
           (m_markdownWindow->m_propagateEditorToBuffer || m_markdownWindow->m_applyingTaskToggle);
  }
  return m_asciiDocWindow && !m_asciiDocWindow->m_loading && m_asciiDocWindow->m_sourceAvailable;
}

bool MarkdownComments::isAuthoringBlocked() const {
  return m_markdownWindow && m_markdownWindow->isNoteConversionFrozen();
}

bool MarkdownComments::hasPendingEdits() const {
  return m_asciiDocWindow && m_asciiDocWindow->hasPendingEdits();
}

bool MarkdownComments::settlePendingEdits() {
  return !m_asciiDocWindow || m_asciiDocWindow->settlePendingEdits();
}

QString MarkdownComments::latestCanonicalSource() const {
  if (m_asciiDocWindow) {
    return canonical(m_asciiDocWindow->editorSource());
  }
  return canonical(m_window.getLatestContent());
}

QString MarkdownComments::normalizeFragment(QString p_text) const {
  p_text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  if (m_markdownWindow) {
    p_text.replace(QChar::LineSeparator, QLatin1Char('\n'));
    p_text.replace(QChar::Nbsp, QLatin1Char(' '));
  }
  return p_text;
}

bool MarkdownComments::supported() const {
  const bool sourceAvailable = m_markdownWindow
                                   ? m_markdownWindow->m_sourceAvailable
                                   : (m_asciiDocWindow && m_asciiDocWindow->m_sourceAvailable);
  const auto &buffer = m_window.getBuffer();
  return sourceAvailable && buffer.isValid() && buffer.isFileBacked() && !buffer.isEncrypted() &&
         !buffer.nodeId().isVirtual() && services().get<CommentService>();
}
QSharedPointer<CommentProvider> MarkdownComments::provider() const {
  return supported() ? m_provider : nullptr;
}

void MarkdownComments::addTool(QToolBar *p_toolbar) {
  m_separator = p_toolbar->addSeparator();
  m_separator->setVisible(false);
  m_tools = new PdfAnnotationToolBar({}, {}, this);
  m_tools->installHighlight(p_toolbar, [this](const QString &name) {
    return ViewWindowToolBarHelper2::generateIcon(services(), name);
  });
  const auto tool = PdfToolOptions::highlightTool();
  m_highlight = m_tools->toolAction(tool);
  m_highlight->setObjectName(m_actionObjectName);
  m_highlight->setToolTip(m_highlight->text());
  m_highlight->setVisible(false);
  m_color = CommentColor::defaultToken();
  m_tools->syncState({}, {{tool, PdfViewerConfig::ToolOptions{m_color}}});
  auto *theme = services().get<ThemeService>();
  const auto refreshSwatches = [this, theme]() {
    m_tools->setSwatchResolver(
        [theme](const QString &token) { return theme->commentHighlightColor(token); },
        theme->paletteColor(QStringLiteral("base#normal#border")));
  };
  refreshSwatches();
  connect(theme, &ThemeService::themeChanged, this, refreshSwatches);
  connect(m_tools, &PdfAnnotationToolBar::colorPicked, this,
          [this](const QString &, const QString &color) { m_color = color; });
  connect(m_highlight, &QAction::visibleChanged, this,
          [this]() { m_separator->setVisible(m_highlight->isVisible()); });
  connect(m_highlight, &QAction::toggled, this, [this](bool armed) {
    if (armed) {
      qApp->installEventFilter(this);
      if (auto *ed = editor()) {
        ed->getTextEdit()->viewport()->removeEventFilter(this);
      }
    } else {
      qApp->removeEventFilter(this);
      if (auto *ed = editor()) {
        ed->getTextEdit()->viewport()->installEventFilter(this);
      }
    }
    syncReaderTool();
  });
  connect(m_tools, &PdfAnnotationToolBar::toolToggled, this, [this](const QString &, bool armed) {
    if (!armed) {
      return;
    }
    // An existing selection remains a one-shot operation. With no selection the
    // checked tool captures subsequent drags, as it does in the PDF reader.
    auto *vw = viewer();
    auto *ed = editor();
    const bool reader = vw && !vw->isHidden() && vw->hasSelection();
    const bool hasEditor = !isReadMode() && ed && ed->getTextEdit()->textCursor().hasSelection();
    if (hasEditor || reader) {
      m_readerSelection = reader && (!hasEditor || m_readerSelection);
      m_highlight->setChecked(false);
      requestHighlight();
    }
  });
}

void MarkdownComments::syncReaderTool() {
  if (auto *ad = adapter()) {
    ad->setCommentCaptureEnabled(m_highlight->isChecked() && readerCurrent());
  }
}

void MarkdownComments::bind(const QString &p_source) {
  auto &svc = services();
  auto *store = svc.get<CommentService>();
  const auto id = m_window.getBuffer().id();
  m_session = store->findChild<MarkdownCommentSession *>(id, Qt::FindDirectChildrenOnly);
  const bool first = !m_session;
  if (first) {
    // A close can enqueue the last debounced write immediately before a reopen.
    const auto &node = m_window.getBuffer().nodeId();
    if (store->isBusy(node) &&
        store->flushAndWaitForIdle(node.notebookId, node.relativePath, false, 5000).m_status !=
            CommentService::FlushResult::Status::Succeeded) {
      showMessage(tr("Unable to load comments while the previous save is pending"));
      return;
    }
    m_session = new MarkdownCommentSession(svc, store);
    m_session->setObjectName(id);
  }
  ++m_session->views;
  m_provider = QSharedPointer<CommentProvider>::create();
  auto *provider = m_provider.data();
  auto *session = m_session.data();
  connect(provider, &CommentProvider::textEditRequested, session,
          &CommentController::setCommentText);
  connect(provider, &CommentProvider::colorChangeRequested, session,
          &CommentController::setCommentColor);
  connect(provider, &CommentProvider::deleteRequested, session, &CommentController::deleteComment);
  connect(provider, &CommentProvider::activateRequested, this, &MarkdownComments::activate);
  connect(provider, &CommentProvider::reattachRequested, this, &MarkdownComments::requestHighlight);
  connect(session, &CommentController::flushing, provider,
          &CommentProvider::flushPendingTextEditRequested);
  connect(session, &CommentController::failed, this,
          [this](const QString &message) { showMessage(message); });
  connect(session, &CommentController::editableChanged, this, &MarkdownComments::updateEditable);
  connect(session, &CommentController::commentsChanged, this, [this](const CommentSet &comments) {
    m_provider->setComments(comments);
    refresh();
  });
  connect(session, &CommentController::selectionChanged, this, [this](const QString &id) {
    m_provider->setSelectedId(id);
    refresh();
  });
  if (first) {
    session->setActiveFile(m_window.getBuffer().nodeId());
    session->initializeMarkdown(p_source, m_anchorType, m_fingerprintKey);
    svc.get<BufferService>()->observeSavedSource(
        id, session, [session](const QString &text) { session->markdownSaved(canonical(text)); });
  }
  provider->setComments(session->getComments());
  provider->setSelectedId(session->selectedId());
  updateEditable();
}

void MarkdownComments::updateEditable() {
  const bool editable = m_session && supported() && m_session->isEditable() &&
                        !isAuthoringBlocked() && !m_window.getBuffer().isReadOnly();
  if (m_provider) {
    m_provider->setEditable(editable);
  }
  m_highlight->setVisible(m_session && supported());
  if (!editable) {
    m_highlight->setChecked(false);
  }
  m_tools->setAuthoringEnabled(editable);
}

void MarkdownComments::retarget(const NodeIdentifier &p_id) {
  if (m_session) {
    m_session->retargetActiveFile(p_id);
    updateEditable();
  }
}

void MarkdownComments::flush() {
  if (m_session) {
    m_session->flushPendingSave();
  }
}

void MarkdownComments::unbind() {
  if (!m_session) {
    return;
  }
  flush();
  clearLayers();
  auto *provider = m_provider.data();
  disconnect(provider, nullptr, this, nullptr);
  disconnect(provider, nullptr, m_session, nullptr);
  disconnect(m_session, nullptr, provider, nullptr);
  disconnect(m_session, nullptr, this, nullptr);
  if (--m_session->views == 0) {
    delete m_session.data();
  }
  m_session.clear();
  provider->setEditable(false);
  m_provider.clear();
  updateEditable();
  m_pendingScroll.clear();
  m_readerSelection = false;
}

void MarkdownComments::syncSource(const QString &p_source, bool p_modified) {
  if (!supported()) {
    unbind();
    return;
  }
  const auto source = canonical(p_source);
  if (!m_session) {
    bind(source);
  } else if (source != m_session->markdownSource() || m_session->deferredDraft) {
    auto *buffers = services().get<BufferService>();
    const auto id = m_window.getBuffer().id();
    if (m_session->views == 1 ||
        buffers->isActiveWriter(id, reinterpret_cast<quintptr>(&m_window)) ||
        buffers->isContentReplacementActive(id)) {
      m_session->deferredDraft = false;
      m_session->resetMarkdown(source, !p_modified && !buffers->isSaveQueueBusy(id));
    }
  }
  if (auto *ed = editor()) {
    m_bom = bomLength(ed->document());
  }
  m_newCommand = false;
  updateEditable();
  refresh();
}

void MarkdownComments::connectEditor() {
  auto *ed = editor();
  if (!ed) {
    return;
  }
  auto *edit = ed->getTextEdit();
  if (!m_highlight->isChecked()) {
    edit->viewport()->installEventFilter(this);
  }
  connect(ed->document(), &QTextDocument::undoCommandAdded, this,
          [this]() { m_newCommand = true; });
  connect(edit, &QTextEdit::selectionChanged, this, [this, edit]() {
    if (edit->textCursor().hasSelection()) {
      m_readerSelection = false;
    }
  });
  connect(edit, &vte::VTextEdit::contextMenuEventRequested, this,
          [this, edit](QContextMenuEvent *, bool *, QScopedPointer<QMenu> *p_menu) {
            if (p_menu && *p_menu && !isReadMode() && edit->textCursor().hasSelection() &&
                canHighlight()) {
              addContextHighlightAction(p_menu->data(), false);
            }
          });
}

void MarkdownComments::sourceChanged(int p_position, int p_removed, int p_added) {
  const bool command = std::exchange(m_newCommand, false);
  if (!m_session || m_window.getBuffer().isEncrypted() || !canPropagateSourceChange()) {
    return;
  }
  auto *ed = editor();
  if (!ed) {
    return;
  }
  auto *doc = ed->document();
  const int bom = bomLength(doc);
  const int previousBom = std::exchange(m_bom, bom);
  if (m_session->views > 1 &&
      !services().get<BufferService>()->isActiveWriter(m_window.getBuffer().id(),
                                                       reinterpret_cast<quintptr>(&m_window))) {
    return;
  }
  if (m_session->getComments().m_comments.isEmpty()) {
    // An unannotated editor needs no shadow document maintenance on each keystroke.
    m_session->deferredDraft = true;
    return;
  }
  if (p_position < previousBom || bom != previousBom || !doc->isUndoRedoEnabled() ||
      p_position + p_added >= doc->characterCount() ||
      m_session->markdownSource().size() + p_added - p_removed != doc->characterCount() - 1 - bom) {
    m_session->resetMarkdown(latestCanonicalSource(), false);
    return;
  }
  QTextCursor cursor(doc);
  cursor.setPosition(p_position);
  cursor.setPosition(p_position + p_added, QTextCursor::KeepAnchor);
  const auto inserted = normalizeFragment(cursor.selectedText());
  m_session->updateMarkdown(inserted, p_position - bom, p_removed, p_added,
                            doc->availableUndoSteps(), doc->availableRedoSteps(), command);
}

bool MarkdownComments::readerCurrent() const {
  if (!m_session || !supported()) {
    return false;
  }
  auto *vw = viewer();
  if (!vw || vw->isHidden()) {
    return false;
  }
  if (m_markdownWindow) {
    // After an edit the buffer revision can still match an obsolete preview until the
    // writer is pulled. Only a live native render token authorizes split-view intents.
    return m_markdownWindow->readerDocumentCurrent() &&
           (isReadMode() || !m_markdownWindow->m_nativeRenderToken.isEmpty());
  }
  return m_asciiDocWindow && m_asciiDocWindow->readerCurrent();
}

void MarkdownComments::connectReader() {
  // Use the window as receiver: releaseBufferResources disconnects reader-to-window
  // connections before retaining the page for another buffer.
  auto *vw = viewer();
  auto *ad = adapter();
  if (!vw || !ad) {
    return;
  }
  connect(vw, &RenderedDocumentViewer::selectionChanged, &m_window, [this, vw]() {
    if (vw->hasSelection()) {
      m_readerSelection = true;
    }
  });
  connect(
      vw, &RenderedDocumentViewer::contextMenuAboutToShow, &m_window, [this, vw](QMenu *p_menu) {
        if (p_menu && vw == viewer() && !vw->isHidden() && vw->hasSelection() && canHighlight()) {
          addContextHighlightAction(p_menu, true);
        }
      });
  connect(ad, &RenderedDocumentAdapter::commentSelectionReady, &m_window,
          [this, ad](const QString &generation, int start, int end, const QString &reattach) {
            if (readerCurrent() && ad == adapter() && generation == ad->documentGeneration()) {
              addHighlight(start, end, reattach);
            }
          });
  connect(ad, &RenderedDocumentAdapter::commentActivated, &m_window,
          [this, ad](const QString &generation, const QString &id) {
            if (readerCurrent() && ad == adapter() && generation == ad->documentGeneration()) {
              m_session->selectComment(id);
            }
          });
}

bool MarkdownComments::canHighlight() const {
  if (!m_session || !supported() || !m_provider || !m_provider->isEditable() ||
      isAuthoringBlocked() || m_window.getBuffer().isReadOnly() || !m_window.isEnabled()) {
    return false;
  }
  if (m_asciiDocWindow && (m_asciiDocWindow->m_suspended || m_asciiDocWindow->m_imageViewer ||
                           m_asciiDocWindow->m_resizeDialog)) {
    return false;
  }
  return true;
}

void MarkdownComments::addContextHighlightAction(QMenu *p_menu, bool p_forReader) {
  auto *action = new QAction(tr("Highlight"), p_menu);
  const auto generation = bufferGeneration();
  const auto sourceEpoch = m_asciiDocWindow ? m_asciiDocWindow->m_sourceEpoch : quint64(0);
  if (p_forReader) {
    const QPointer<RenderedDocumentViewer> vw(viewer());
    const QPointer<RenderedDocumentAdapter> ad(adapter());
    const auto docGeneration = ad ? ad->documentGeneration() : QString();
    connect(action, &QAction::triggered, this,
            [this, generation, sourceEpoch, vw, ad, docGeneration]() {
              if (generation != bufferGeneration() || !canHighlight() ||
                  (m_asciiDocWindow && sourceEpoch != m_asciiDocWindow->m_sourceEpoch) || !vw ||
                  vw != viewer() || vw->isHidden() || !vw->hasSelection() || !ad ||
                  ad != adapter() || ad->documentGeneration() != docGeneration) {
                return;
              }
              highlightSelection(true);
            });
    p_menu->addSeparator();
    p_menu->addAction(action);
    return;
  }

  const QPointer<vte::VTextEditor> ed(editor());
  const auto cursor = ed ? ed->getTextEdit()->textCursor() : QTextCursor();
  const int docRevision = ed ? ed->document()->revision() : -1;
  const int selStart = cursor.selectionStart();
  const int selEnd = cursor.selectionEnd();
  connect(action, &QAction::triggered, this,
          [this, generation, sourceEpoch, ed, docRevision, selStart, selEnd]() {
            if (generation != bufferGeneration() || !canHighlight() || isReadMode() ||
                (m_asciiDocWindow && sourceEpoch != m_asciiDocWindow->m_sourceEpoch) || !ed ||
                ed != editor() || ed->document()->revision() != docRevision) {
              return;
            }
            const auto current = ed->getTextEdit()->textCursor();
            if (!current.hasSelection() || current.selectionStart() != selStart ||
                current.selectionEnd() != selEnd) {
              return;
            }
            highlightSelection(false);
          });
  auto *copy = WidgetUtils::findActionByObjectName(p_menu->actions(), QStringLiteral("edit-copy"));
  if (copy) {
    WidgetUtils::insertActionAfter(p_menu, copy, action);
  } else {
    p_menu->addSeparator();
    p_menu->addAction(action);
  }
}

void MarkdownComments::requestHighlight(const QString &p_reattachId) {
  auto *vw = viewer();
  const bool useReader =
      isReadMode() || (m_readerSelection && vw && !vw->isHidden() && vw->hasSelection());
  highlightSelection(useReader, p_reattachId);
}

void MarkdownComments::highlightSelection(bool p_forReader, const QString &p_reattachId) {
  if (!canHighlight()) {
    return;
  }
  if (hasPendingEdits() && !settlePendingEdits()) {
    return;
  }
  if (p_forReader) {
    m_readerSelection = true;
    if (readerCurrent()) {
      adapter()->requestCommentSelection(p_reattachId);
    } else {
      showMessage(tr("Wait for the preview to finish updating"));
    }
  } else if (auto *ed = editor()) {
    m_readerSelection = false;
    const auto cursor = ed->getTextEdit()->textCursor();
    addHighlight(qMax(0, cursor.selectionStart() - m_bom), cursor.selectionEnd() - m_bom,
                 p_reattachId);
  }
}

void MarkdownComments::addHighlight(int p_start, int p_end, const QString &p_reattachId) {
  if (!m_provider->isEditable() || !m_window.isEnabled() || m_window.getBuffer().isReadOnly()) {
    return;
  }
  if (hasPendingEdits()) {
    return;
  }
  if (m_session->deferredDraft || m_session->views > 1) {
    const auto source = latestCanonicalSource();
    if (m_session->deferredDraft) {
      m_session->deferredDraft = false;
      m_session->resetMarkdown(source, false);
    } else if (source != m_session->markdownSource()) {
      showMessage(tr("The note has changed in another view"));
      return;
    }
  }
  m_session->addMarkdownHighlight(p_start, p_end, m_color, p_reattachId);
}

void MarkdownComments::activate(const QString &p_id) {
  const auto &set = m_session->getComments();
  const int index = set.indexOfId(p_id);
  if (index < 0) {
    return;
  }
  const auto comment = set.m_comments.at(index);
  m_session->selectComment(p_id);
  if (!attached(comment, m_anchorType)) {
    return;
  }
  if (!isReadMode()) {
    m_window.navigateToSourcePosition(
        {MarkdownRangeAnchor::start(comment.m_anchor), MarkdownRangeAnchor::end(comment.m_anchor)});
  }
  auto *vw = viewer();
  if (isReadMode() || (vw && !vw->isHidden())) {
    m_pendingScroll = p_id;
    refresh(p_id);
  }
}

bool MarkdownComments::eventFilter(QObject *p_object, QEvent *p_event) {
  if (m_highlight->isChecked() &&
      (p_event->type() == QEvent::ShortcutOverride || p_event->type() == QEvent::KeyPress) &&
      static_cast<QKeyEvent *>(p_event)->key() == Qt::Key_Escape &&
      !QApplication::activePopupWidget() && !ButtonPopup::activePopupWidget()) {
    const auto *target = qobject_cast<QWidget *>(p_object);
    if (target && (target == &m_window || m_window.isAncestorOf(target))) {
      p_event->accept();
      if (p_event->type() == QEvent::KeyPress) {
        m_highlight->setChecked(false);
      }
      return true;
    }
  }
  auto *ed = editor();
  if (p_event->type() == QEvent::MouseButtonRelease && m_session && ed &&
      p_object == ed->getTextEdit()->viewport() &&
      static_cast<QMouseEvent *>(p_event)->button() == Qt::LeftButton) {
    auto *edit = ed->getTextEdit();
    if (m_highlight->isChecked()) {
      // The viewport filter runs before QTextEdit finalizes or clears the selection.
      const auto generation = bufferGeneration();
      QTimer::singleShot(0, this, [this, edit, generation]() {
        if (generation != bufferGeneration() || !m_highlight->isChecked() || !m_session ||
            isReadMode() || !m_window.isEnabled() || editor() == nullptr ||
            editor()->getTextEdit() != edit) {
          return;
        }
        auto cursor = edit->textCursor();
        if (cursor.hasSelection()) {
          m_readerSelection = false;
          requestHighlight();
          cursor.clearSelection();
          edit->setTextCursor(cursor);
        }
      });
    } else if (!edit->textCursor().hasSelection()) {
      const auto point = static_cast<QMouseEvent *>(p_event)->position().toPoint();
      const int pos = edit->cursorForPosition(point).position() - m_bom;
      for (const auto &comment : m_session->getComments().m_comments) {
        if (attached(comment, m_anchorType) &&
            MarkdownRangeAnchor::start(comment.m_anchor) <= pos &&
            pos < MarkdownRangeAnchor::end(comment.m_anchor)) {
          m_session->selectComment(comment.m_id);
          break;
        }
      }
    }
  }
  return QObject::eventFilter(p_object, p_event);
}

void MarkdownComments::clearLayers() {
  if (auto *ed = editor()) {
    for (int layer : std::as_const(m_layers)) {
      ed->setHighlightLayer(layer, {}, {});
    }
  }
}

void MarkdownComments::resetLayers() {
  clearLayers();
  m_layers.clear();
}

void MarkdownComments::refresh(const QString &p_scrollId) {
  if (!m_session || !supported()) {
    return;
  }
  auto *ed = editor();
  const bool reader = readerCurrent();
  // Returning to an unchanged reader reuses its DOM without another workFinished.
  if (auto *ad = adapter()) {
    ad->setCommentCaptureEnabled(reader && m_highlight->isChecked());
  }
  const auto *theme = services().get<ThemeService>();
  QHash<QString, QList<QTextCursor>> cursors;
  QJsonArray ranges;
  const auto &comments = m_session->getComments().m_comments;
  const bool current =
      !hasPendingEdits() && (m_session->views == 1 || comments.isEmpty() ||
                             latestCanonicalSource() == m_session->markdownSource());
  if (current) {
    for (const auto &comment : comments) {
      if (!attached(comment, m_anchorType)) {
        continue;
      }
      const int start = MarkdownRangeAnchor::start(comment.m_anchor);
      const int end = MarkdownRangeAnchor::end(comment.m_anchor);
      const bool selected = comment.m_id == m_session->selectedId();
      if (reader) {
        ranges.append(
            QJsonObject{{QStringLiteral("id"), comment.m_id},
                        {QStringLiteral("start"), start},
                        {QStringLiteral("end"), end},
                        {QStringLiteral("selected"), selected},
                        {QStringLiteral("color"), theme->commentHighlightColor(comment.m_color)}});
      }
      if (ed && !isReadMode() && start >= 0 && end < ed->document()->characterCount() - m_bom) {
        QTextCursor cursor(ed->document());
        cursor.setPosition(start + m_bom);
        cursor.setPosition(end + m_bom, QTextCursor::KeepAnchor);
        const auto key = selected ? comment.m_color + QLatin1Char('*') : comment.m_color;
        cursors[key].append(cursor);
        if (!m_layers.contains(key)) {
          m_layers.insert(key, ed->registerHighlightLayer());
        }
      }
    }
  }
  if (ed) {
    for (auto it = m_layers.cbegin(); it != m_layers.cend(); ++it) {
      const bool selected = it.key().endsWith(QLatin1Char('*'));
      const auto token = selected ? it.key().chopped(1) : it.key();
      auto color = CommentColorSwatch::parseCssColor(theme->commentHighlightColor(token));
      if (selected) {
        color.setAlphaF(qMin(1.0, color.alphaF() * 1.5));
      }
      ed->setHighlightLayer(it.value(), color, cursors.value(it.key()));
    }
  }
  if (reader) {
    adapter()->showCommentHighlights(ranges, p_scrollId.isEmpty() ? m_pendingScroll : p_scrollId);
    m_pendingScroll.clear();
  }
}

#include "markdowncomments.moc"
