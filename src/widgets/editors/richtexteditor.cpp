#include "richtexteditor.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QPointer>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextFragment>
#include <QTextImageFormat>

#include <vtextedit/vtextedit.h>

#include <utils/clipboardutils.h>
#include <utils/widgetutils.h>
#include <widgets/dialogs/imagesizedialog.h>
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
  prependAlignedImageMenu(p_event, menu);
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

bool RichTextEditor::prependAlignedImageMenu(QContextMenuEvent *p_event, QMenu *p_menu) {
  if (!p_event || !p_menu) {
    return false;
  }
  const QTextCursor imgCursor = findImageCursorAtContextMenuEvent(p_event);
  if (imgCursor.isNull()) {
    return false;
  }

  const QTextImageFormat imgFmt = imgCursor.charFormat().toImageFormat();
  const QString src = imgFmt.name();
  const QImage resolvedImg = resolveImageForFormat(imgFmt);
  const int declaredW = (imgFmt.hasProperty(QTextFormat::ImageWidth) && imgFmt.width() > 0.0)
                            ? qRound(imgFmt.width())
                            : 0;
  const int declaredH = (imgFmt.hasProperty(QTextFormat::ImageHeight) && imgFmt.height() > 0.0)
                            ? qRound(imgFmt.height())
                            : 0;

  QTextCursor trackedSpan(document());
  trackedSpan.setPosition(imgCursor.selectionStart());
  trackedSpan.setPosition(imgCursor.selectionEnd(), QTextCursor::KeepAnchor);

  const QList<QAction *> existing = p_menu->actions();
  QAction *firstAct = existing.isEmpty() ? nullptr : existing.first();

  auto *viewAct = new QAction(tr("&View Image"), p_menu);
  viewAct->setObjectName(QStringLiteral("ViewImage"));
  viewAct->setEnabled(!resolvedImg.isNull());
  connect(viewAct, &QAction::triggered, this, [this, trackedSpan, src, resolvedImg]() {
    if (!resolvedImg.isNull() && !revalidateTrackedImage(trackedSpan, src).isNull()) {
      emit viewImageRequested(resolvedImg, src);
    }
  });
  p_menu->insertAction(firstAct, viewAct);

  auto *copyImg = new QAction(tr("Copy Ima&ge"), p_menu);
  copyImg->setObjectName(QStringLiteral("CopyImage"));
  copyImg->setEnabled(!resolvedImg.isNull());
  connect(copyImg, &QAction::triggered, this, [resolvedImg]() {
    if (!resolvedImg.isNull()) {
      ClipboardUtils::setImageToClipboard(QApplication::clipboard(), resolvedImg);
    }
  });
  p_menu->insertAction(firstAct, copyImg);

  auto *copyAddr = new QAction(tr("Copy Image Address"), p_menu);
  copyAddr->setObjectName(QStringLiteral("CopyImageAddress"));
  copyAddr->setEnabled(!src.isEmpty());
  connect(copyAddr, &QAction::triggered, this, [this, src]() {
    if (!src.isEmpty()) {
      emit copyImageAddressRequested(src);
    }
  });
  p_menu->insertAction(firstAct, copyAddr);

  if (!isReadOnly()) {
    auto *resizeAct = new QAction(tr("Resize Image"), p_menu);
    resizeAct->setObjectName(QStringLiteral("ResizeImage"));
    connect(resizeAct, &QAction::triggered, this,
            [this, trackedSpan, src, declaredW, declaredH, naturalSize = resolvedImg.size()]() {
              if (isReadOnly() || revalidateTrackedImage(trackedSpan, src).isNull()) {
                return;
              }
              QPointer<RichTextEditor> selfGuard(this);
              QPointer<ImageSizeDialog> dlg(
                  new ImageSizeDialog(tr("Resize Image"), declaredW, declaredH, naturalSize, this));
              dlg->setAttribute(Qt::WA_DeleteOnClose);
              int newW = declaredW;
              int newH = declaredH;
              connect(dlg, &QDialog::accepted, dlg, [&newW, &newH, dlg]() {
                if (dlg) {
                  newW = dlg->getImageWidth();
                  newH = dlg->getImageHeight();
                }
              });
              const int rc = dlg->exec();
              if (!selfGuard || rc != QDialog::Accepted || isReadOnly()) {
                return;
              }
              if (newW == declaredW && newH == declaredH) {
                return;
              }
              applyTrackedImageSize(trackedSpan, src, newW, newH);
            });
    p_menu->insertAction(firstAct, resizeAct);

    auto *resetSizeAct = new QAction(tr("Reset Image Size"), p_menu);
    resetSizeAct->setObjectName(QStringLiteral("ResetImageSize"));
    resetSizeAct->setEnabled(declaredW > 0 || declaredH > 0);
    connect(resetSizeAct, &QAction::triggered, this,
            [this, trackedSpan, src]() { applyTrackedImageSize(trackedSpan, src, 0, 0); });
    p_menu->insertAction(firstAct, resetSizeAct);

    auto *delAct = new QAction(tr("Delete Image"), p_menu);
    delAct->setObjectName(QStringLiteral("DeleteImage"));
    connect(delAct, &QAction::triggered, this,
            [this, trackedSpan, src]() { deleteTrackedImage(trackedSpan, src); });
    p_menu->insertAction(firstAct, delAct);
  }

  if (firstAct) {
    p_menu->insertSeparator(firstAct);
  }
  return true;
}
