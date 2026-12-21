#include "markdowntagcompleter.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QStringListModel>
#include <QTextBlock>
#include <QTextLayout>

#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/tagcoreservice.h>
#include <vtextedit/vtextedit.h>

#include "markdowneditor.h"

using namespace vnotex;

MarkdownTagCompleter::MarkdownTagCompleter(ServiceLocator &p_services, MarkdownEditor *p_editor,
                                           const QString &p_notebookId)
    : QCompleter(p_editor), m_services(p_services), m_editor(p_editor), m_notebookId(p_notebookId),
      m_names(new QStringListModel(this)) {
  auto *edit = m_editor->getTextEdit();
  setWidget(edit);
  setModel(m_names);
  setCaseSensitivity(Qt::CaseInsensitive);
  setWrapAround(false);
  setModelSorting(QCompleter::CaseInsensitivelySortedModel);
  m_retry.setSingleShot(true);
  connect(&m_retry, &QTimer::timeout, this, &MarkdownTagCompleter::suggest);
  connect(m_editor->getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted, this,
          &MarkdownTagCompleter::suggest);
  connect(edit->document(), &QTextDocument::contentsChange, this,
          &MarkdownTagCompleter::contentsChanged);
  connect(edit, &QTextEdit::cursorPositionChanged, this, [this, edit]() {
    if (m_end >= 0 && edit->textCursor().position() != m_end)
      cancel();
  });
  connect(this, QOverload<const QString &>::of(&QCompleter::activated), this,
          &MarkdownTagCompleter::insertTag);
}

bool MarkdownTagCompleter::canComplete() const {
  auto *edit = m_editor->getTextEdit();
  const auto cursor = edit->textCursor();
  return edit->hasFocus() && edit->isVisible() && !edit->isReadOnly() && !cursor.hasSelection() &&
         cursor.position() == m_end && cursor.block().layout()->preeditAreaText().isEmpty() &&
         vte::isTextInsertingEditorMode(m_editor->getEditorMode()) &&
         !m_editor->isCompletionActive();
}

void MarkdownTagCompleter::cancel() {
  m_retry.stop();
  m_commitLength = 0;
  m_inputPosition = m_end = -1;
  if (m_start >= 0) {
    m_start = -1;
    popup()->hide();
  }
}

bool MarkdownTagCompleter::eventFilter(QObject *p_object, QEvent *p_event) {
  const bool editor = p_object == widget();
  if (editor && (p_event->type() == QEvent::Hide || p_event->type() == QEvent::ReadOnlyChange ||
                 (p_event->type() == QEvent::FocusOut &&
                  static_cast<QFocusEvent *>(p_event)->reason() != Qt::PopupFocusReason))) {
    cancel();
  } else if (editor && p_event->type() == QEvent::InputMethod) {
    const auto *input = static_cast<QInputMethodEvent *>(p_event);
    // Let the IME own its candidate keys until it commits text.
    cancel();
    if (!input->commitString().isEmpty() && input->preeditString().isEmpty() &&
        !input->replacementLength()) {
      m_inputPosition = m_editor->getTextEdit()->textCursor().position();
      m_commitLength = input->commitString().size();
    }
  } else if (p_event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(p_event);
    if (m_start >= 0 && popup()->isVisible() && !(key->modifiers() & ~Qt::KeypadModifier)) {
      switch (key->key()) {
      case Qt::Key_Escape:
        cancel();
        return true;
      case Qt::Key_Enter:
      case Qt::Key_Return:
      case Qt::Key_Tab:
        insertTag(popup()->currentIndex().data().toString());
        return true;
      }
    }
    // QCompleter temporarily removes its editor filter when forwarding popup
    // keystrokes. Capture the pre-edit position on either delivery path.
    const bool typing = !key->text().isEmpty() && key->text().front().isPrint();
    if (typing || key->key() == Qt::Key_Backspace) {
      const auto cursor = m_editor->getTextEdit()->textCursor();
      m_inputPosition = cursor.hasSelection() ? -1 : cursor.position();
      m_commitLength = 0;
    } else if (key->key() != Qt::Key_Shift && key->key() != Qt::Key_AltGr &&
               key->key() != Qt::Key_Up && key->key() != Qt::Key_Down &&
               key->key() != Qt::Key_PageUp && key->key() != Qt::Key_PageDown) {
      cancel();
    }
  }
  return QCompleter::eventFilter(p_object, p_event);
}

void MarkdownTagCompleter::contentsChanged(int p_position, int p_removed, int p_added) {
  if (!p_removed && !p_added)
    return;
  const int input = m_inputPosition;
  m_inputPosition = -1;
  m_retry.stop();
  // On commit QTextEdit can report the entire preedit block as replaced.
  // Only resume after a fresh parse at the end of the committed string.
  if (m_commitLength && input >= 0 && p_added - p_removed == m_commitLength) {
    m_end = input + m_commitLength;
    m_commitLength = 0;
    return;
  }
  if (input != p_position + p_removed || (p_removed && p_added)) {
    cancel();
    return;
  }
  const bool active = m_start >= 0 && popup()->isVisible() && input == m_end;
  m_end = p_position + p_added;
  if (!active) {
    // Wait for the normal full Markdown parse, not a sliced fast highlight.
    m_start = -1;
    return;
  }
  if (p_position <= m_start) {
    cancel();
    return;
  }
  // The full parse already confirmed the start of this tag.
  // Filter contiguous edits synchronously so Tab works before the next parse.
  QTextCursor range(m_editor->document());
  range.setPosition(m_start);
  range.setPosition(m_end, QTextCursor::KeepAnchor);
  filter(range.selectedText());
}

void MarkdownTagCompleter::suggest() {
  if (m_end < 0 || m_start >= 0 || QApplication::activePopupWidget())
    return;
  const auto prefix =
      m_editor->getHighlighter()->hashtagPrefix(m_editor->getTextEdit()->textCursor());
  if (prefix.isEmpty() || !canComplete())
    return;
  auto *tags = m_services.get<TagCoreService>();
  if (!m_bundled) {
    auto *notebooks = m_services.get<NotebookCoreService>();
    m_bundled =
        notebooks &&
        notebooks->getNotebookConfig(m_notebookId).value(QStringLiteral("type")).toString() ==
            QStringLiteral("bundled");
  }
  if (!tags || !m_bundled) {
    cancel();
    // The binding is fixed until setBuffer2() replaces this completer.
    setWidget(nullptr);
    return;
  }
  bool pending = false;
  const auto discovered = tags->tagSources(m_notebookId, QByteArrayLiteral("[]"), pending);
  if (pending) {
    m_retry.start(0);
    return;
  }
  QStringList names;
  const auto append = [&names](const QString &p_name) {
    if (vte::MarkdownHighlighter::isHashtagName(p_name))
      names.append(QLatin1Char('#') + p_name);
  };
  for (const auto &tag : tags->listTags(m_notebookId))
    append(tag.m_name);
  for (const auto &tag : discovered)
    append(tag.m_name);
  names.removeDuplicates();
  names.sort(Qt::CaseInsensitive);
  m_names->setStringList(names);
  m_start = m_end - prefix.size();
  filter(prefix);
}

void MarkdownTagCompleter::filter(const QString &p_prefix) {
  setCompletionPrefix(p_prefix);
  if (!setCurrentRow(0) || (currentCompletion() == p_prefix && completionCount() == 1)) {
    cancel();
    return;
  }
  auto *edit = m_editor->getTextEdit();
  auto rect = edit->cursorRect().translated(edit->viewport()->pos());
  rect.setWidth(qMin(360, qMax(180, edit->viewport()->width() / 3)));
  complete(rect);
  popup()->setCurrentIndex(currentIndex());
}

void MarkdownTagCompleter::insertTag(const QString &p_tag) {
  // QCompleter hides its popup before emitting activated() on a mouse click.
  if (m_start < 0 || p_tag.isEmpty() || !canComplete()) {
    cancel();
    return;
  }
  auto *edit = m_editor->getTextEdit();
  auto cursor = edit->textCursor();
  cursor.setPosition(m_start, QTextCursor::KeepAnchor);
  const auto prefix = completionPrefix();
  cancel();
  if (cursor.selectedText() != prefix || !p_tag.startsWith(prefix, Qt::CaseInsensitive))
    return;
  cursor.beginEditBlock();
  cursor.insertText(p_tag);
  cursor.endEditBlock();
  edit->setTextCursor(cursor);
}
