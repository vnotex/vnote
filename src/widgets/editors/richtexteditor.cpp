#include "richtexteditor.h"

#include <QContextMenuEvent>
#include <QMenu>

#include <vtextedit/vtextedit.h>

#include <utils/widgetutils.h>

using namespace vnotex;

RichTextEditor::RichTextEditor(const QSharedPointer<vte::RichTextEditorConfig> &p_config,
                               QWidget *p_parent)
    : vte::VRichTextEditor(p_config, p_parent) {
  connect(getTextEdit(), &vte::VTextEdit::contextMenuEventRequested, this,
          &RichTextEditor::handleContextMenuEvent);
}

void RichTextEditor::setApplySnippetShortcut(const QString &p_shortcut) {
  m_applySnippetShortcut = p_shortcut;
}

void RichTextEditor::handleContextMenuEvent(QContextMenuEvent *p_event, bool *p_handled,
                                            QScopedPointer<QMenu> *p_menu) {
  *p_handled = true;
  prepareTableContextMenuCursor(p_event);
  p_menu->reset(getTextEdit()->createStandardContextMenu(p_event->pos()));
  auto *menu = p_menu->data();

  prependTableMenu(p_event, menu);
  prependImageMenu(p_event, menu);
  prependLinkMenu(p_event, menu);
  appendSpellCheckMenu(p_event, menu);

  if (!isReadOnly()) {
    menu->addSeparator();
    auto *snippetAct =
        menu->addAction(tr("Insert Snippet"), this, &RichTextEditor::applySnippetRequested);
    if (!m_applySnippetShortcut.isEmpty()) {
      WidgetUtils::addActionShortcutText(snippetAct, m_applySnippetShortcut);
    }
  }
}
