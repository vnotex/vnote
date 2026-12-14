#include "richtexteditor.h"

#include <QAction>
#include <QContextMenuEvent>
#include <QMenu>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextFragment>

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
  const bool hasLinkMenu = prependLinkMenu(p_event, menu);
  if (hasLinkMenu) {
    const bool isKeyboard = p_event->reason() == QContextMenuEvent::Keyboard;
    const QPoint clickPos = p_event->pos();
    const QString href = isKeyboard ? linkAtCursor() : getTextEdit()->anchorAt(clickPos);
    if (!href.isEmpty()) {
      QAction *insertBefore = nullptr;
      const auto acts = menu->actions();
      for (int i = 0; i < acts.size(); ++i) {
        if (acts[i]->objectName() == QLatin1String("OpenLink")) {
          // Route context-menu "Open Link" through openLinkFromContextMenuRequested so
          // RichTextViewWindow opens it in a normal tab (p_fromContextMenu = true), while
          // Ctrl+Click / read-only click emits linkActivated (link preview overlay).
          acts[i]->disconnect(this);
          connect(acts[i], &QAction::triggered, this,
                  [this, href]() { emit openLinkFromContextMenuRequested(href); });
        } else if (acts[i]->objectName() == QLatin1String("CopyLink")) {
          // Route context-menu "Copy Link" through copyLinkRequested so RichTextViewWindow can
          // resolve relative local links to full file:// URLs (matching MarkdownEditor).
          acts[i]->disconnect(this);
          connect(acts[i], &QAction::triggered, this,
                  [this, href]() { emit copyLinkRequested(href); });
          insertBefore = (i + 1 < acts.size()) ? acts[i + 1] : nullptr;
        }
      }
      if (!isReadOnly()) {
        auto *editAct = new QAction(tr("Edit Link"), menu);
        editAct->setObjectName(QStringLiteral("EditLink"));
        connect(editAct, &QAction::triggered, this, [this, isKeyboard, clickPos, href]() {
          if (!isKeyboard) {
            QTextCursor c = getTextEdit()->cursorForPosition(clickPos);
            if (!c.isNull()) {
              // Resolve the exact link run matching the hit-tested href so right-clicking the
              // leading edge of the second of two adjacent links never picks the first link.
              const QTextBlock blk = c.block();
              const int pos = c.position();
              int bestStart = -1;
              int bestEnd = -1;
              for (auto it = blk.begin(); !it.atEnd(); ++it) {
                const QTextFragment frag = it.fragment();
                if (!frag.isValid()) {
                  continue;
                }
                const int fStart = frag.position();
                const int fEnd = fStart + frag.length();
                if (pos < fStart || pos > fEnd) {
                  continue;
                }
                const QTextCharFormat fmt = frag.charFormat();
                if (!fmt.isAnchor() || fmt.anchorHref() != href) {
                  continue;
                }
                bestStart = fStart;
                bestEnd = fEnd;
                auto prevIt = it;
                while (prevIt != blk.begin()) {
                  --prevIt;
                  const QTextFragment pf = prevIt.fragment();
                  if (pf.isValid() && pf.charFormat().isAnchor() &&
                      pf.charFormat().anchorHref() == href &&
                      pf.position() + pf.length() == bestStart) {
                    bestStart = pf.position();
                  } else {
                    break;
                  }
                }
                auto nextIt = it;
                ++nextIt;
                while (!nextIt.atEnd()) {
                  const QTextFragment nf = nextIt.fragment();
                  if (nf.isValid() && nf.charFormat().isAnchor() &&
                      nf.charFormat().anchorHref() == href && nf.position() == bestEnd) {
                    bestEnd = nf.position() + nf.length();
                    ++nextIt;
                  } else {
                    break;
                  }
                }
                break;
              }
              if (bestStart >= 0 && bestEnd > bestStart) {
                c.setPosition(bestStart);
                c.setPosition(bestEnd, QTextCursor::KeepAnchor);
              }
              getTextEdit()->setTextCursor(c);
            }
          }
          emit editLinkRequested();
        });
        menu->insertAction(insertBefore, editAct);
      }
    }
  }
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
