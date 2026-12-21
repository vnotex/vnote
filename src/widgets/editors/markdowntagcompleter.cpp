#include "markdowntagcompleter.h"

#include <QApplication>
#include <QInputMethodEvent>
#include <QKeyEvent>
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
    : QObject(p_editor), m_services(p_services), m_editor(p_editor), m_notebookId(p_notebookId) {
  auto *edit = m_editor->getTextEdit();
  edit->installEventFilter(this);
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
}

void MarkdownTagCompleter::cancel() {
  m_retry.stop();
  m_commitLength = 0;
  m_inputPosition = m_end = -1;
}

bool MarkdownTagCompleter::eventFilter(QObject *p_object, QEvent *p_event) {
  Q_UNUSED(p_object);
  if (p_event->type() == QEvent::Hide || p_event->type() == QEvent::ReadOnlyChange ||
      (p_event->type() == QEvent::FocusOut &&
       static_cast<QFocusEvent *>(p_event)->reason() != Qt::PopupFocusReason)) {
    cancel();
  } else if (p_event->type() == QEvent::InputMethod) {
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
    if (m_editor->isCompletionActive()) {
      // The shared popup filters edits synchronously for the active session.
      cancel();
      return false;
    }
    const bool typing = !key->text().isEmpty() && key->text().front().isPrint();
    if (typing || key->key() == Qt::Key_Backspace) {
      const auto cursor = m_editor->getTextEdit()->textCursor();
      m_inputPosition = cursor.hasSelection() ? -1 : cursor.position();
      m_commitLength = 0;
    } else if (key->key() != Qt::Key_Shift && key->key() != Qt::Key_AltGr) {
      cancel();
    }
  }
  return false;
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
  m_end = p_position + p_added;
}

void MarkdownTagCompleter::suggest() {
  if (m_end < 0 || QApplication::activePopupWidget() || m_editor->isCompletionActive())
    return;
  auto *edit = m_editor->getTextEdit();
  auto cursor = edit->textCursor();
  if (!edit->hasFocus() || !edit->isVisible() || edit->isReadOnly() || cursor.hasSelection() ||
      cursor.position() != m_end || !cursor.block().layout()->preeditAreaText().isEmpty() ||
      !vte::isTextInsertingEditorMode(m_editor->getEditorMode()))
    return;
  const auto prefix = m_editor->getHighlighter()->hashtagPrefix(cursor);
  if (prefix.isEmpty())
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
    edit->removeEventFilter(this);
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
  cursor.setPosition(m_end - prefix.size(), QTextCursor::KeepAnchor);
  cancel();
  auto anchor = edit->cursorRect();
  anchor.setWidth(qBound(180, edit->viewport()->width() / 3, 360));
  m_editor->showCompletion(names, cursor, anchor, true);
}
