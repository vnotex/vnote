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

#include "buttonpopup.h"
#include "commentprovider.h"
#include "editors/markdowneditor.h"
#include "editors/markdownviewer.h"
#include "editors/markdownvieweradapter.h"
#include "markdownviewwindow2.h"
#include "pdfannotationtoolbar.h"
#include "viewwindowtoolbarhelper2.h"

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

bool attached(const Comment &p_comment) {
  return p_comment.m_anchor.value(QStringLiteral("type")) == MarkdownRangeAnchor::type() &&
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
    : QObject(&p_window), m_window(p_window) {}

bool MarkdownComments::supported() const {
  const auto &buffer = m_window.getBuffer();
  return m_window.m_sourceAvailable && buffer.isValid() && buffer.isFileBacked() &&
         !buffer.isEncrypted() && !buffer.nodeId().isVirtual() &&
         m_window.getServices().get<CommentService>();
}

QSharedPointer<CommentProvider> MarkdownComments::provider() const {
  return supported() ? m_provider : nullptr;
}

void MarkdownComments::addTool(QToolBar *p_toolbar) {
  m_separator = p_toolbar->addSeparator();
  m_separator->setVisible(false);
  m_tools = new PdfAnnotationToolBar({}, {}, this);
  m_tools->installHighlight(p_toolbar, [this](const QString &name) {
    return ViewWindowToolBarHelper2::generateIcon(m_window.getServices(), name);
  });
  const auto tool = PdfToolOptions::highlightTool();
  m_highlight = m_tools->toolAction(tool);
  m_highlight->setObjectName(QStringLiteral("markdownHighlightSelection"));
  m_highlight->setToolTip(m_highlight->text());
  m_highlight->setVisible(false);
  m_color = CommentColor::defaultToken();
  m_tools->syncState({}, {{tool, PdfViewerConfig::ToolOptions{m_color}}});
  auto *theme = m_window.getServices().get<ThemeService>();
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
      if (m_window.m_editor) {
        m_window.m_editor->getTextEdit()->viewport()->removeEventFilter(this);
      }
    } else {
      qApp->removeEventFilter(this);
      if (m_window.m_editor) {
        m_window.m_editor->getTextEdit()->viewport()->installEventFilter(this);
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
    const bool reader =
        m_window.m_viewer && !m_window.m_viewer->isHidden() && m_window.m_viewer->hasSelection();
    const bool editor = !m_window.isReadMode() && m_window.m_editor &&
                        m_window.m_editor->getTextEdit()->textCursor().hasSelection();
    if (editor || reader) {
      m_readerSelection = reader && (!editor || m_readerSelection);
      m_highlight->setChecked(false);
      requestHighlight();
    }
  });
}

void MarkdownComments::syncReaderTool() {
  if (auto *adapter = m_window.adapter()) {
    adapter->setCommentCaptureEnabled(m_highlight->isChecked() && readerCurrent());
  }
}

void MarkdownComments::addSelectionAction(QMenu *p_menu, bool p_reader) {
  if (!m_highlight->isVisible() || !m_highlight->isEnabled()) {
    return;
  }
  auto *action = new QAction(m_highlight->icon(), m_highlight->text(), p_menu);
  const auto generation = m_window.getBufferGeneration();
  connect(action, &QAction::triggered, this, [this, p_reader, generation]() {
    if (generation == m_window.getBufferGeneration()) {
      m_readerSelection = p_reader;
      requestHighlight();
    }
  });
  p_menu->insertAction(p_menu->actions().value(0), action);
}

void MarkdownComments::bind(const QString &p_source) {
  auto &services = m_window.getServices();
  auto *store = services.get<CommentService>();
  const auto id = m_window.getBuffer().id();
  m_session = store->findChild<MarkdownCommentSession *>(id, Qt::FindDirectChildrenOnly);
  const bool first = !m_session;
  if (first) {
    // A close can enqueue the last debounced write immediately before a reopen.
    const auto &node = m_window.getBuffer().nodeId();
    if (store->isBusy(node) &&
        store->flushAndWaitForIdle(node.notebookId, node.relativePath, false, 5000).m_status !=
            CommentService::FlushResult::Status::Succeeded) {
      m_window.showMessage(tr("Unable to load comments while the previous save is pending"));
      return;
    }
    m_session = new MarkdownCommentSession(services, store);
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
          [this](const QString &message) { m_window.showMessage(message); });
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
    session->initializeMarkdown(p_source);
    services.get<BufferService>()->observeSavedSource(
        id, session, [session](const QString &text) { session->markdownSaved(canonical(text)); });
  }
  provider->setComments(session->getComments());
  provider->setSelectedId(session->selectedId());
  updateEditable();
}

void MarkdownComments::updateEditable() {
  const bool editable = m_session && supported() && m_session->isEditable() &&
                        !m_window.isNoteConversionFrozen() && !m_window.getBuffer().isReadOnly();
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
    auto *buffers = m_window.getServices().get<BufferService>();
    const auto id = m_window.getBuffer().id();
    if (m_session->views == 1 ||
        buffers->isActiveWriter(id, reinterpret_cast<quintptr>(&m_window)) ||
        buffers->isContentReplacementActive(id)) {
      m_session->deferredDraft = false;
      m_session->resetMarkdown(source, !p_modified && !buffers->isSaveQueueBusy(id));
    }
  }
  if (m_window.m_editor) {
    m_bom = bomLength(m_window.m_editor->document());
  }
  m_newCommand = false;
  updateEditable();
  refresh();
}

void MarkdownComments::connectEditor() {
  auto *editor = m_window.m_editor;
  auto *edit = editor->getTextEdit();
  if (!m_highlight->isChecked()) {
    edit->viewport()->installEventFilter(this);
  }
  connect(editor->document(), &QTextDocument::undoCommandAdded, this,
          [this]() { m_newCommand = true; });
  connect(edit, &QTextEdit::selectionChanged, this, [this, edit]() {
    if (edit->textCursor().hasSelection()) {
      m_readerSelection = false;
    }
  });
  connect(editor, &MarkdownEditor::selectionMenuRequested, this,
          [this](QMenu *menu) { addSelectionAction(menu, false); });
}

void MarkdownComments::sourceChanged(int p_position, int p_removed, int p_added) {
  const bool command = std::exchange(m_newCommand, false);
  if (!m_session || m_window.m_rebindingBuffer || m_window.getBuffer().isEncrypted() ||
      (!m_window.m_propagateEditorToBuffer && !m_window.m_applyingTaskToggle)) {
    return;
  }
  auto *doc = m_window.m_editor->document();
  const int bom = bomLength(doc);
  const int previousBom = std::exchange(m_bom, bom);
  if (m_session->views > 1 &&
      !m_window.getServices().get<BufferService>()->isActiveWriter(
          m_window.getBuffer().id(), reinterpret_cast<quintptr>(&m_window))) {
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
    m_session->resetMarkdown(canonical(doc->toPlainText()), false);
    return;
  }
  QTextCursor cursor(doc);
  cursor.setPosition(p_position);
  cursor.setPosition(p_position + p_added, QTextCursor::KeepAnchor);
  auto inserted = cursor.selectedText();
  inserted.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  inserted.replace(QChar::LineSeparator, QLatin1Char('\n'));
  inserted.replace(QChar::Nbsp, QLatin1Char(' '));
  m_session->updateMarkdown(inserted, p_position - bom, p_removed, p_added,
                            doc->availableUndoSteps(), doc->availableRedoSteps(), command);
}

bool MarkdownComments::readerCurrent() const {
  // After an edit the buffer revision can still match an obsolete preview until the
  // writer is pulled. Only a live native render token authorizes split-view intents.
  return m_session && supported() && m_window.readerDocumentCurrent() &&
         (m_window.isReadMode() || !m_window.m_nativeRenderToken.isEmpty()) &&
         !m_window.m_viewer->isHidden();
}

void MarkdownComments::connectReader() {
  // Use the window as receiver: releaseBufferResources disconnects reader-to-window
  // connections before retaining the page for another buffer.
  auto *viewer = m_window.m_viewer;
  auto *adapter = m_window.adapter();
  connect(viewer, &MarkdownViewer::selectionChanged, &m_window, [this, viewer]() {
    if (viewer->hasSelection()) {
      m_readerSelection = true;
    }
  });
  connect(viewer, &MarkdownViewer::selectionMenuRequested, &m_window, [this](QMenu *menu) {
    if (readerCurrent()) {
      addSelectionAction(menu, true);
    }
  });
  connect(adapter, &MarkdownViewerAdapter::commentSelectionReady, &m_window,
          [this, adapter](const QString &generation, int start, int end, const QString &reattach) {
            if (readerCurrent() && adapter == m_window.adapter() &&
                generation == adapter->documentGeneration()) {
              addHighlight(start, end, reattach);
            }
          });
  connect(adapter, &MarkdownViewerAdapter::commentActivated, &m_window,
          [this, adapter](const QString &generation, const QString &id) {
            if (readerCurrent() && adapter == m_window.adapter() &&
                generation == adapter->documentGeneration()) {
              m_session->selectComment(id);
            }
          });
}

void MarkdownComments::requestHighlight(const QString &p_reattachId) {
  if (!m_session || !supported() || !m_provider->isEditable() || !m_window.isEnabled()) {
    return;
  }
  const auto *editor = m_window.m_editor;
  if (m_window.isReadMode() ||
      (m_readerSelection && m_window.m_viewer && !m_window.m_viewer->isHidden() &&
       m_window.m_viewer->hasSelection())) {
    if (readerCurrent()) {
      m_window.adapter()->requestCommentSelection(p_reattachId);
    } else {
      m_window.showMessage(tr("Wait for the preview to finish updating"));
    }
  } else if (editor) {
    const auto cursor = editor->getTextEdit()->textCursor();
    addHighlight(qMax(0, cursor.selectionStart() - m_bom), cursor.selectionEnd() - m_bom,
                 p_reattachId);
  }
}

void MarkdownComments::addHighlight(int p_start, int p_end, const QString &p_reattachId) {
  if (!m_provider->isEditable() || !m_window.isEnabled() || m_window.getBuffer().isReadOnly()) {
    return;
  }
  if (m_session->deferredDraft || m_session->views > 1) {
    const auto source = canonical(m_window.getLatestContent());
    if (m_session->deferredDraft) {
      m_session->deferredDraft = false;
      m_session->resetMarkdown(source, false);
    } else if (source != m_session->markdownSource()) {
      m_window.showMessage(tr("The note has changed in another view"));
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
  if (!attached(comment)) {
    return;
  }
  if (!m_window.isReadMode()) {
    m_window.navigateToSourcePosition(
        {MarkdownRangeAnchor::start(comment.m_anchor), MarkdownRangeAnchor::end(comment.m_anchor)});
  }
  if (m_window.isReadMode() || (m_window.m_viewer && !m_window.m_viewer->isHidden())) {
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
  if (p_event->type() == QEvent::MouseButtonRelease && m_session && m_window.m_editor &&
      p_object == m_window.m_editor->getTextEdit()->viewport() &&
      static_cast<QMouseEvent *>(p_event)->button() == Qt::LeftButton) {
    auto *edit = m_window.m_editor->getTextEdit();
    if (m_highlight->isChecked()) {
      // The viewport filter runs before QTextEdit finalizes or clears the selection.
      const auto generation = m_window.getBufferGeneration();
      QTimer::singleShot(0, this, [this, edit, generation]() {
        if (generation != m_window.getBufferGeneration() || !m_highlight->isChecked() ||
            !m_session || m_window.isReadMode() || !m_window.isEnabled()) {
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
        if (attached(comment) && MarkdownRangeAnchor::start(comment.m_anchor) <= pos &&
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
  for (int layer : std::as_const(m_layers)) {
    m_window.m_editor->setHighlightLayer(layer, {}, {});
  }
}

void MarkdownComments::refresh(const QString &p_scrollId) {
  if (!m_session || !supported()) {
    return;
  }
  auto *editor = m_window.m_editor;
  const bool reader = readerCurrent();
  // Returning to an unchanged reader reuses its DOM without another workFinished.
  if (auto *adapter = m_window.adapter()) {
    adapter->setCommentCaptureEnabled(reader && m_highlight->isChecked());
  }
  const auto *theme = m_window.getServices().get<ThemeService>();
  QHash<QString, QList<QTextCursor>> cursors;
  QJsonArray ranges;
  const auto &comments = m_session->getComments().m_comments;
  const bool current = m_session->views == 1 || comments.isEmpty() ||
                       canonical(m_window.getLatestContent()) == m_session->markdownSource();
  if (current) {
    for (const auto &comment : comments) {
      if (!attached(comment)) {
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
      if (editor && !m_window.isReadMode() && start >= 0 &&
          end < editor->document()->characterCount() - m_bom) {
        QTextCursor cursor(editor->document());
        cursor.setPosition(start + m_bom);
        cursor.setPosition(end + m_bom, QTextCursor::KeepAnchor);
        const auto key = selected ? comment.m_color + QLatin1Char('*') : comment.m_color;
        cursors[key].append(cursor);
        if (!m_layers.contains(key)) {
          m_layers.insert(key, editor->registerHighlightLayer());
        }
      }
    }
  }
  for (auto it = m_layers.cbegin(); it != m_layers.cend(); ++it) {
    const bool selected = it.key().endsWith(QLatin1Char('*'));
    const auto token = selected ? it.key().chopped(1) : it.key();
    auto color = CommentColorSwatch::parseCssColor(theme->commentHighlightColor(token));
    if (selected) {
      color.setAlphaF(qMin(1.0, color.alphaF() * 1.5));
    }
    editor->setHighlightLayer(it.value(), color, cursors.value(it.key()));
  }
  if (reader) {
    m_window.adapter()->showCommentHighlights(ranges,
                                              p_scrollId.isEmpty() ? m_pendingScroll : p_scrollId);
    m_pendingScroll.clear();
  }
}

#include "markdowncomments.moc"
