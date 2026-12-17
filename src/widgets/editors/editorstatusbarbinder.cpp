#include "editorstatusbarbinder.h"

#include <QDynamicPropertyChangeEvent>
#include <QTextDocument>

#include <vtextedit/global.h>
#include <vtextedit/vrichtexteditor.h>
#include <vtextedit/vtextedit.h>
#include <vtextedit/vtexteditor.h>

using namespace vnotex;

namespace {
constexpr char c_promptActive[] = "vteInputModePromptActive";

QString formatSyntaxText(vte::VTextEditor *p_editor) {
  const auto syntax = p_editor->getSyntax();
  return syntax == QStringLiteral("richmarkdown") ? QStringLiteral("MARKDOWN") : syntax.toUpper();
}
} // namespace

EditorStatusBarBinder::EditorStatusBarBinder(QObject *p_parent) : QObject(p_parent) {}

QString EditorStatusBarBinder::formatCursorText(vte::VTextEditor *p_editor) {
  // Cursor position is 0-based <line, positionInLine>. Present line/lineCount
  // 1-based, column as-is. Replicates StatusIndicator::generateCursorLabelText.
  const auto pos = p_editor->getCursorPosition();
  auto *doc = p_editor->document();
  int lineCount = doc ? doc->blockCount() : 1;
  if (lineCount <= 0) {
    lineCount = 1;
  }
  const int line = pos.first + 1;
  const int column = pos.second;
  return tr("Line: %1 - %2 (%3%)   Col: %4")
      .arg(line)
      .arg(lineCount)
      .arg((int)(line * 1.0 / lineCount * 100), 2)
      .arg(column, -3);
}

QString EditorStatusBarBinder::formatModeText(vte::VTextEditor *p_editor) {
  // Drop the " (Vi)" qualifier the vtextedit label carries (e.g. "Normal (Vi)"
  // -> "Normal"); the mode column already sits next to the Vi indicator widget.
  QString text = vte::editorModeToString(p_editor->getEditorMode());
  return text.remove(QStringLiteral(" (Vi)"));
}

QString formatRichCursorText(vte::VRichTextEditor *p_editor) {
  const auto pos = p_editor->getCursorPosition();
  auto *doc = p_editor->document();
  int lineCount = doc ? doc->blockCount() : 1;
  if (lineCount <= 0) {
    lineCount = 1;
  }
  const int line = pos.first + 1;
  const int column = pos.second;
  return EditorStatusBarBinder::tr("Line: %1 - %2 (%3%)   Col: %4")
      .arg(line)
      .arg(lineCount)
      .arg((int)(line * 1.0 / lineCount * 100), 2)
      .arg(column, -3);
}

QString formatRichModeText(vte::VRichTextEditor *p_editor) {
  QString text = vte::editorModeToString(p_editor->getEditorMode());
  return text.remove(QStringLiteral(" (Vi)"));
}

QVector<StatusBarMenuItem> EditorStatusBarBinder::buildSpellCheckItems() const {
  QVector<StatusBarMenuItem> items;
  if (!m_editor) {
    return items;
  }

  StatusBarMenuItem enable;
  enable.text = tr("Enable Spell Check");
  enable.checkable = true;
  enable.checked = m_editor->isSpellCheckEnabled();
  items.append(enable);

  StatusBarMenuItem autoDetect;
  autoDetect.text = tr("Auto Detect Language");
  autoDetect.checkable = true;
  autoDetect.checked = m_editor->isAutoDetectLanguageEnabled();
  items.append(autoDetect);

  StatusBarMenuItem sep;
  sep.separator = true;
  items.append(sep);

  const auto dicts = m_editor->availableSpellCheckDictionaries();
  const QString current = m_editor->currentSpellCheckLanguage();
  for (auto it = dicts.begin(); it != dicts.end(); ++it) {
    StatusBarMenuItem dict;
    dict.text = it.key();
    dict.data = it.value();
    dict.checkable = true;
    dict.exclusiveGroupId = 0;
    dict.checked = (it.value() == current);
    items.append(dict);
  }

  return items;
}

StatusBarDef EditorStatusBarBinder::buildDef(vte::VTextEditor *p_editor) {
  m_editor = p_editor;

  StatusBarDef def;

  StatusBarColumn viWidget;
  viWidget.type = StatusBarColumnType::Widget;

  StatusBarColumn cursor;
  cursor.type = StatusBarColumnType::Label;
  cursor.text = p_editor ? formatCursorText(p_editor) : QString();

  StatusBarColumn spacer;
  spacer.type = StatusBarColumnType::Spacer;

  StatusBarColumn spellCheck;
  spellCheck.type = StatusBarColumnType::Menu;
  spellCheck.text = tr("Spelling");
  spellCheck.menuItems = buildSpellCheckItems();
  spellCheck.onMenuTriggered = [this](int p_index, bool p_checked) {
    if (!m_editor) {
      return;
    }
    if (p_index == 0) {
      m_editor->setSpellCheckEnabled(p_checked);
    } else if (p_index == 1) {
      m_editor->setAutoDetectLanguageEnabled(p_checked);
    } else {
      // Dictionary rows start after the separator (index 2).
      const int dictIndex = p_index - 3;
      if (dictIndex < 0) {
        return;
      }
      const auto dicts = m_editor->availableSpellCheckDictionaries();
      int i = 0;
      for (auto it = dicts.begin(); it != dicts.end(); ++it, ++i) {
        if (i == dictIndex) {
          m_editor->setSpellCheckLanguage(it.value());
          break;
        }
      }
    }
  };

  StatusBarColumn syntax;
  syntax.type = StatusBarColumnType::Label;
  syntax.text = p_editor ? formatSyntaxText(p_editor) : QString();

  StatusBarColumn mode;
  mode.type = StatusBarColumnType::Label;
  mode.text = p_editor ? formatModeText(p_editor) : QString();

  def << viWidget << cursor << spacer << spellCheck << syntax << mode;
  return def;
}

void EditorStatusBarBinder::attach(vte::VTextEditor *p_editor, StatusBar *p_bar) {
  m_editor = p_editor;
  m_bar = p_bar;
  if (!m_editor || !m_bar) {
    return;
  }

  connect(m_editor->getTextEdit(), &QTextEdit::cursorPositionChanged, this,
          &EditorStatusBarBinder::syncCursor);
  connect(m_editor, &vte::VTextEditor::syntaxChanged, this, &EditorStatusBarBinder::syncSyntax);
  connect(m_editor, &vte::VTextEditor::modeChanged, this, &EditorStatusBarBinder::syncMode);
  connect(m_editor, &vte::VTextEditor::spellCheckStateChanged, this,
          &EditorStatusBarBinder::syncSpellCheck);
  connect(m_editor, &vte::VTextEditor::inputModeStatusWidgetChanged, this,
          &EditorStatusBarBinder::syncInputModeWidget);

  // Initial sync.
  syncCursor();
  syncSyntax();
  syncMode();
  syncSpellCheck();
  syncInputModeWidget(m_editor->inputModeStatusWidget());
}

StatusBarDef EditorStatusBarBinder::buildRichTextDef(vte::VRichTextEditor *p_editor) {
  m_editor = nullptr;
  m_richEditor = p_editor;

  StatusBarDef def;

  StatusBarColumn viWidget;
  viWidget.type = StatusBarColumnType::Widget;

  StatusBarColumn cursor;
  cursor.type = StatusBarColumnType::Label;
  cursor.text = p_editor ? formatRichCursorText(p_editor) : QString();

  StatusBarColumn spacer;
  spacer.type = StatusBarColumnType::Spacer;

  StatusBarColumn syntax;
  syntax.type = StatusBarColumnType::Label;
  syntax.text = QStringLiteral("RICHTEXT");

  StatusBarColumn mode;
  mode.type = StatusBarColumnType::Label;
  mode.text = p_editor ? formatRichModeText(p_editor) : QString();

  def << viWidget << cursor << spacer << syntax << mode;
  return def;
}

void EditorStatusBarBinder::attachRichText(vte::VRichTextEditor *p_editor, StatusBar *p_bar) {
  m_editor = nullptr;
  m_richEditor = p_editor;
  m_bar = p_bar;
  if (!m_richEditor || !m_bar) {
    return;
  }

  connect(m_richEditor->getTextEdit(), &QTextEdit::cursorPositionChanged, this,
          &EditorStatusBarBinder::syncCursor);
  connect(m_richEditor, &vte::VRichTextEditor::modeChanged, this, &EditorStatusBarBinder::syncMode);
  connect(m_richEditor, &vte::VRichTextEditor::inputModeStatusWidgetChanged, this,
          &EditorStatusBarBinder::syncInputModeWidget);

  syncCursor();
  syncMode();
  syncInputModeWidget(m_richEditor->inputModeStatusWidget());
}

void EditorStatusBarBinder::syncCursor() {
  if (!m_bar) {
    return;
  }
  if (m_editor) {
    m_bar->setColumnText(ColCursor, formatCursorText(m_editor));
  } else if (m_richEditor) {
    m_bar->setColumnText(1, formatRichCursorText(m_richEditor));
  }
}

void EditorStatusBarBinder::syncSyntax() {
  if (m_bar && m_editor) {
    m_bar->setColumnText(ColSyntax, formatSyntaxText(m_editor));
  }
}

void EditorStatusBarBinder::syncMode() {
  if (!m_bar) {
    return;
  }
  if (m_editor) {
    m_bar->setColumnText(ColMode, formatModeText(m_editor));
  } else if (m_richEditor) {
    m_bar->setColumnText(4, formatRichModeText(m_richEditor));
  }
}

void EditorStatusBarBinder::syncSpellCheck() {
  if (m_bar && m_editor) {
    m_bar->setColumnMenuItems(ColSpellCheck, buildSpellCheckItems());
  }
}

void EditorStatusBarBinder::syncInputModeWidget(const QSharedPointer<QWidget> &p_widget) {
  if (!m_bar || (p_widget && m_inputModeWidget.data() == p_widget.data() &&
                 m_bar->isAncestorOf(p_widget.data()))) {
    return;
  }
  if (m_inputModeWidget) {
    m_inputModeWidget->removeEventFilter(this);
  }
  m_bar->setColumnWidget(ColViWidget, p_widget);
  m_inputModeWidget = p_widget.data();
  if (m_inputModeWidget) {
    m_inputModeWidget->installEventFilter(this);
  }
  m_bar->setInputModePromptActive(p_widget && p_widget->property(c_promptActive).toBool());
}

bool EditorStatusBarBinder::eventFilter(QObject *p_watched, QEvent *p_event) {
  // The editor requests focus immediately after changing the property. The
  // prompt must already be on the visible page when setProperty() returns.
  if (p_event->type() == QEvent::DynamicPropertyChange && p_watched == m_inputModeWidget.data() &&
      m_bar) {
    auto *change = static_cast<QDynamicPropertyChangeEvent *>(p_event);
    if (change->propertyName() == c_promptActive) {
      m_bar->setInputModePromptActive(p_watched->property(c_promptActive).toBool());
    }
  }
  return QObject::eventFilter(p_watched, p_event);
}
