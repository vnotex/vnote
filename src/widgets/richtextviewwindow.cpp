#include "richtextviewwindow.h"

#include <QAction>
#include <QDesktopServices>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <stdexcept>

#include <vtextedit/textblockdata.h>
#include <vtextedit/vtextedit.h>

#include <QJsonArray>
#include <QJsonObject>
#include <controllers/richtextviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/fileopensettings.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/notelinkservice.h>
#include <core/services/workspacecoreservice.h>
#include <core/widgetconfig.h>
#include <gui/services/themeservice.h>
#include <gui/utils/externallinkconfirmation.h>
#include <gui/utils/printutils.h>
#include <gui/utils/widgetutils.h>
#include <utils/clipboardutils.h>

#include "dialogs/imageinsertdialog.h"
#include "dialogs/linkinsertdialog.h"
#include "dialogs/tableinsertdialog.h"
#include "editors/editorstatusbarbinder.h"
#include "editors/richtexteditor.h"
#include "outlinepopup.h"
#include "outlineprovider.h"
#include "presentationtoolbareffect.h"
#include "propertydefs.h"
#include "tableinsertpopup.h"
#include "textviewwindowhelper.h"
#include "viewwindowtoolbarhelper2.h"

using namespace vnotex;

RichTextViewWindow::RichTextViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                       QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent) {
  m_controller = new RichTextViewWindowController(p_services, this);
  connect(m_controller, &RichTextViewWindowController::statusMessage, this,
          &RichTextViewWindow::showMessage);
  m_mode = ViewWindowMode::Edit;
  setupUI();
}

RichTextViewWindow::~RichTextViewWindow() { setViewFullScreen(false); }

void RichTextViewWindow::setupUI() {
  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &richTextEditorConfig = editorConfig.getRichTextEditorConfig();

  m_controller->checkAndUpdateConfigRevision();

  auto *themeService = getServices().get<ThemeService>();
  const auto themeContent = themeService->fetchTextEditorStyle();
  const auto syntaxTheme = themeService->getEditorHighlightTheme();

  m_editor = new RichTextEditor(RichTextViewWindowController::buildRichTextEditorConfigFromContent(
                                    editorConfig, richTextEditorConfig, themeContent, syntaxTheme,
                                    getEditorMaxContentWidth()),
                                this);
  setCentralWidget(m_editor);

  m_editor->setApplySnippetShortcut(editorConfig.getShortcut(EditorConfig::Shortcut::ApplySnippet));
  updateEditorFromConfig();

  connectEditorSignals();

  // Column-based status bar driven by VRichTextEditor signals via the binder.
  m_statusBinder = new EditorStatusBarBinder(this);
  const auto def = m_statusBinder->buildRichTextDef(m_editor);
  setStatusBarDef(def);
  m_statusBinder->attachRichText(m_editor, statusBar());

  setupOutlineProvider();

  setupToolBar();

  m_propagateEditorToBuffer = false;
  syncEditorFromBuffer();
  m_propagateEditorToBuffer = true;

  setupShortcuts();
}

void RichTextViewWindow::setupToolBar() {
  auto *toolBar = createToolBar(this);
  addToolBar(toolBar);

  addLeftCommonToolBarActions(toolBar);

  const auto [undo, redo] = TextViewWindowHelper::addUndoRedoActions(toolBar, getServices(), this);
  TextViewWindowHelper::connectUndoRedoActions(this, m_editor->getTextEdit(), undo, redo);

  toolBar->addSeparator();

  auto addFmt = [&](ViewWindowToolBarHelper2::Action p_action, bool p_checkable,
                    const std::function<void()> &p_slot) -> QAction * {
    auto *act =
        ViewWindowToolBarHelper2::addFormattingAction(toolBar, p_action, getServices(), this);
    if (!act) {
      return nullptr;
    }
    if (p_checkable) {
      act->setCheckable(true);
    }
    if (p_slot) {
      connect(act, &QAction::triggered, this, [this, p_slot]() {
        if (m_sourceAvailable && m_editor && !m_editor->isReadOnly()) {
          p_slot();
        }
      });
    }
    return act;
  };

  m_headingAction = addFmt(ViewWindowToolBarHelper2::TypeHeading, false, nullptr);
  if (m_headingAction) {
    connect(m_headingAction, &QAction::triggered, this, [this]() {
      if (m_sourceAvailable && m_editor && !m_editor->isReadOnly()) {
        m_editor->setHeadingLevel(m_headingAction->data().toInt());
      }
    });
    if (auto *menu = m_headingAction->menu()) {
      for (QAction *sub : menu->actions()) {
        if (sub->isSeparator()) {
          continue;
        }
        const int level = sub->data().toInt();
        if (level >= 1 && level <= 6) {
          sub->setCheckable(true);
          m_headingLevelActions.append(sub);
        }
        connect(sub, &QAction::triggered, this, [this, level]() {
          if (m_sourceAvailable && m_editor && !m_editor->isReadOnly()) {
            m_editor->setHeadingLevel(level);
          }
        });
      }
    }
  }

  m_boldAction =
      addFmt(ViewWindowToolBarHelper2::TypeBold, true, [this]() { m_editor->toggleBold(); });
  m_italicAction =
      addFmt(ViewWindowToolBarHelper2::TypeItalic, true, [this]() { m_editor->toggleItalic(); });
  m_underlineAction = addFmt(ViewWindowToolBarHelper2::TypeUnderline, true,
                             [this]() { m_editor->toggleUnderline(); });
  m_strikeAction = addFmt(ViewWindowToolBarHelper2::TypeStrikethrough, true,
                          [this]() { m_editor->toggleStrikethrough(); });
  m_markAction = addFmt(ViewWindowToolBarHelper2::TypeMark, true, [this]() {
    const auto st = m_editor->formatState();
    if (st.m_inlineCode) {
      return;
    }
    m_editor->setBackgroundColor(st.m_backgroundColor.isValid() ? QColor() : QColor(255, 243, 160));
  });

  toolBar->addSeparator();

  m_unorderedListAction = addFmt(ViewWindowToolBarHelper2::TypeUnorderedList, true,
                                 [this]() { m_editor->toggleBulletList(); });
  m_orderedListAction = addFmt(ViewWindowToolBarHelper2::TypeOrderedList, true,
                               [this]() { m_editor->toggleNumberedList(); });
  m_taskListAction = addFmt(ViewWindowToolBarHelper2::TypeTodoList, true,
                            [this]() { m_editor->toggleTaskList(); });
  m_checkedTaskListAction = addFmt(ViewWindowToolBarHelper2::TypeCheckedTodoList, true,
                                   [this]() { m_editor->toggleCheckedTaskList(); });

  toolBar->addSeparator();

  m_codeAction =
      addFmt(ViewWindowToolBarHelper2::TypeCode, true, [this]() { m_editor->toggleInlineCode(); });
  m_codeBlockAction = addFmt(ViewWindowToolBarHelper2::TypeCodeBlock, true,
                             [this]() { m_editor->toggleCodeBlock(); });
  m_quoteAction =
      addFmt(ViewWindowToolBarHelper2::TypeQuote, true, [this]() { m_editor->toggleBlockquote(); });
  m_linkAction = addFmt(ViewWindowToolBarHelper2::TypeLink, true, [this]() { handleTypeLink(); });
  m_imageAction =
      addFmt(ViewWindowToolBarHelper2::TypeImage, false, [this]() { handleTypeImage(); });

  m_tableAction = addFmt(ViewWindowToolBarHelper2::TypeTable, false, nullptr);
  if (m_tableAction) {
    auto *tableBtn = qobject_cast<QToolButton *>(toolBar->widgetForAction(m_tableAction));
    if (tableBtn) {
      tableBtn->setPopupMode(QToolButton::InstantPopup);
      tableBtn->setProperty(PropertyDefs::c_toolButtonWithoutMenuIndicator, true);
      auto *popup = new TableInsertPopup(tableBtn, toolBar);
      m_tableAction->setMenu(popup);
      connect(popup, &TableInsertPopup::tableSelected, this,
              &RichTextViewWindow::handleInsertTable);
      connect(popup, &TableInsertPopup::dialogRequested, this,
              &RichTextViewWindow::handleInsertTableDialog);
    }
    connect(m_tableAction, &QAction::triggered, this, &RichTextViewWindow::handleInsertTableDialog);
  }

  m_horizontalRuleAction = addFmt(ViewWindowToolBarHelper2::TypeHorizontalRule, false,
                                  [this]() { m_editor->insertHorizontalRule(); });

  addRightCommonToolBarActions(toolBar);
  syncToolBarState();
}

void RichTextViewWindow::addAdditionalRightToolBarActions(QToolBar *p_toolBar) {
  addAction(p_toolBar, ViewWindowToolBarHelper2::MindMap);
  auto *action = addAction(p_toolBar, ViewWindowToolBarHelper2::Outline);
  if (auto *button = qobject_cast<QToolButton *>(p_toolBar->widgetForAction(action))) {
    if (auto *popup = qobject_cast<OutlinePopup *>(button->menu())) {
      popup->setOutlineProvider(m_outlineProvider);
    }
  }
}

void RichTextViewWindow::addAdditionalViewToolBarActions(QToolBar *p_toolBar) {
  const auto iconName = QStringLiteral("presentation_editor.svg");
  m_presentationAction = p_toolBar->addAction(
      ViewWindowToolBarHelper2::generateIcon(getServices(), iconName), tr("Presentation Mode"));
  m_presentationAction->setProperty("iconName", iconName);
  ViewWindowToolBarHelper2::addActionShortcut(
      m_presentationAction,
      getServices().get<ConfigMgr2>()->getEditorConfig().getShortcut(
          EditorConfig::Shortcut::PresentationMode),
      this);
  m_presentationAction->setCheckable(true);
  m_presentationAction->setChecked(false);
  m_presentationEffect = new PresentationToolBarEffect(p_toolBar, this);

  connect(m_presentationAction, &QAction::triggered, this, [this]() {
    setViewFullScreen(!isViewFullScreen());
    const QSignalBlocker blocker(m_presentationAction);
    m_presentationAction->setChecked(isViewFullScreen());
  });
  connect(this, &ViewWindow2::viewFullScreenExitRequested, this,
          [this]() { setViewFullScreen(false); });
  connect(this, &ViewWindow2::viewFullScreenChanged, this, [this](bool p_on) {
    const QSignalBlocker blocker(m_presentationAction);
    m_presentationAction->setChecked(p_on);
    if (p_on) {
      m_presentationBackground = QColor(
          getServices().get<ThemeService>()->paletteColor(QStringLiteral("base#content#bg")));
    }
    m_presentationEffect->setActive(p_on);
    update();
  });
}

void RichTextViewWindow::paintEvent(QPaintEvent *p_event) {
  ViewWindow2::paintEvent(p_event);
  if (isViewFullScreen()) {
    QPainter painter(this);
    painter.fillRect(rect(), m_presentationBackground);
  }
}

void RichTextViewWindow::connectEditorSignals() {
  connect(m_editor, &vte::VRichTextEditor::focusIn, this, [this]() { emit focused(this); });

  connect(m_editor->getTextEdit(), &vte::VTextEdit::contentsChanged, this, [this]() {
    if (m_propagateEditorToBuffer && m_sourceAvailable) {
      onEditorContentsChanged();
    }
  });

  connect(m_editor->document(), &QTextDocument::contentsChange, this,
          [this](int p_position, int p_removed, int p_added) {
            Q_UNUSED(p_position);
            if (!m_sourceAvailable ||
                (!m_propagateEditorToBuffer && !m_applyingOutlineSourceEdit)) {
              return;
            }
            if (p_removed != 0 || p_added != 0 || m_applyingOutlineSourceEdit) {
              ++m_outlineContentGeneration;
              if (!m_applyingOutlineSourceEdit) {
                invalidateOutlineSourceHistory();
                emit outlineSourceChanged();
              }
            }
          });

  connect(m_editor->document(), &QTextDocument::contentsChanged, this, [this]() {
    if (m_sourceAvailable && m_outlineTimer && !m_applyingOutlineSourceEdit) {
      m_outlineTimer->start();
    }
  });

  connect(m_editor->getTextEdit(), &QTextEdit::cursorPositionChanged, this,
          &RichTextViewWindow::updateCurrentOutlineHeading);

  connect(m_editor, &vte::VRichTextEditor::formatStateChanged, this,
          &RichTextViewWindow::syncToolBarState);
  connect(m_editor, &vte::VRichTextEditor::linkActivated, this,
          [this](const QString &p_href) { handleLinkActivated(p_href, false); });
  connect(m_editor, &RichTextEditor::openLinkFromContextMenuRequested, this,
          [this](const QString &p_href) { handleLinkActivated(p_href, true); });
  connect(m_editor, &RichTextEditor::editLinkRequested, this, &RichTextViewWindow::handleTypeLink);
  connect(m_editor, &RichTextEditor::applySnippetRequested, this,
          QOverload<>::of(&RichTextViewWindow::applySnippet));
}

void RichTextViewWindow::rebindResourceLoader() {
  if (!m_editor) {
    return;
  }
  m_editor->clearResourceCache();
  const Buffer2 buf = getBuffer();
  m_editor->setResourceLoader([buf](int p_type, const QUrl &p_url) -> QVariant {
    return RichTextViewWindowController::loadImageResource(buf, p_type, p_url);
  });
}

void RichTextViewWindow::syncEditorFromBuffer() {
  ++m_operationEpoch;
  const bool old = m_propagateEditorToBuffer;
  m_propagateEditorToBuffer = false;

  rebindResourceLoader();

  auto state = getBuffer().getBuffer().isEmpty()
                   ? RichTextViewWindowController::BufferState()
                   : RichTextViewWindowController::prepareBufferState(getBuffer());
  m_sourceAvailable = state.valid;
  if (m_sourceAvailable) {
    m_editor->setReadOnly(state.readOnly);
    m_editor->setHtml(state.html);
    m_editor->setModified(state.modified);
  } else {
    m_editor->setReadOnly(true);
    m_editor->setHtml(QString());
    m_editor->setModified(false);
  }
  m_editor->document()->clearUndoRedoStacks();

  m_lastKnownRevision = state.revision;
  m_propagateEditorToBuffer = old;
  syncToolBarState();
  invalidateOutlineSourceHistory();
  ++m_outlineContentGeneration;
  if (m_outlineTimer) {
    m_outlineTimer->stop();
  }
  updateOutline();
}

void RichTextViewWindow::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  ViewWindow2::handleNodeRetargeted(p_newNodeId);
  ++m_operationEpoch;
  rebindResourceLoader();
}

void RichTextViewWindow::syncToolBarState() {
  if (!m_editor) {
    return;
  }
  const bool editable = m_sourceAvailable && !m_editor->isReadOnly() && getBuffer().isValid() &&
                        !getBuffer().isReadOnly();
  const auto st = m_editor->formatState();

  auto setAction = [editable](QAction *p_act, bool p_checked = false) {
    if (!p_act) {
      return;
    }
    const QSignalBlocker blocker(p_act);
    p_act->setEnabled(editable);
    if (p_act->isCheckable()) {
      p_act->setChecked(editable && p_checked);
    }
  };

  setAction(m_headingAction);
  for (QAction *sub : m_headingLevelActions) {
    const QSignalBlocker blocker(sub);
    sub->setEnabled(editable);
    sub->setChecked(editable && sub->data().toInt() == st.m_headingLevel);
  }

  setAction(m_boldAction, st.m_bold);
  setAction(m_italicAction, st.m_italic);
  setAction(m_underlineAction, st.m_underline);
  setAction(m_strikeAction, st.m_strikethrough);
  if (m_markAction) {
    const QSignalBlocker blocker(m_markAction);
    const bool markEnabled = editable && !st.m_inlineCode;
    m_markAction->setEnabled(markEnabled);
    m_markAction->setChecked(markEnabled && st.m_backgroundColor.isValid());
  }
  const bool isTask = st.m_taskList || st.m_checkedTaskList;
  setAction(m_unorderedListAction, !isTask && st.m_listStyle == QTextListFormat::ListDisc);
  setAction(m_orderedListAction, !isTask && st.m_listStyle == QTextListFormat::ListDecimal);
  setAction(m_taskListAction, st.m_taskList);
  setAction(m_checkedTaskListAction, st.m_checkedTaskList);
  setAction(m_quoteAction, st.m_inBlockquote);
  setAction(m_codeAction, st.m_inlineCode);
  setAction(m_codeBlockAction, st.m_inCodeBlock);
  setAction(m_linkAction, !st.m_linkHref.isEmpty());
  setAction(m_imageAction);
  setAction(m_tableAction);
  setAction(m_horizontalRuleAction);
}

bool RichTextViewWindow::canMutateForEpoch(quint64 p_epoch) const {
  return m_operationEpoch == p_epoch && m_sourceAvailable && m_editor && !m_editor->isReadOnly() &&
         getBuffer().isValid() && !getBuffer().isReadOnly() && !getBuffer().isEncrypted();
}

void RichTextViewWindow::handleTypeLink() {
  const quint64 epoch = m_operationEpoch;
  if (!canMutateForEpoch(epoch)) {
    return;
  }

  QString initialText = selectedText();
  QString initialUrl = m_editor->linkAtCursor();
  if (initialText.isEmpty() && !initialUrl.isEmpty()) {
    // Cursor is inside an existing link without an explicit selection: pre-fill the link's text.
    const QTextCursor cur = m_editor->getTextEdit()->textCursor();
    const QTextBlock blk = cur.block();
    const int pos = cur.position();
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
      if (!fmt.isAnchor() || fmt.anchorHref() != initialUrl) {
        continue;
      }
      int rStart = fStart;
      int rEnd = fEnd;
      auto prevIt = it;
      while (prevIt != blk.begin()) {
        --prevIt;
        const QTextFragment pf = prevIt.fragment();
        if (pf.isValid() && pf.charFormat().isAnchor() &&
            pf.charFormat().anchorHref() == initialUrl && pf.position() + pf.length() == rStart) {
          rStart = pf.position();
        } else {
          break;
        }
      }
      auto nextIt = it;
      ++nextIt;
      while (!nextIt.atEnd()) {
        const QTextFragment nf = nextIt.fragment();
        if (nf.isValid() && nf.charFormat().isAnchor() &&
            nf.charFormat().anchorHref() == initialUrl && nf.position() == rEnd) {
          rEnd = nf.position() + nf.length();
          ++nextIt;
        } else {
          break;
        }
      }
      QTextCursor spanCur(m_editor->document());
      spanCur.setPosition(rStart);
      spanCur.setPosition(rEnd, QTextCursor::KeepAnchor);
      initialText = spanCur.selectedText();
      break;
    }
  }
  const QString title = initialUrl.isEmpty() ? tr("Insert Link") : tr("Edit Link");
  LinkInsertDialog dialog(title, initialText, initialUrl, false, this);
  const auto &nodeId = getBuffer().nodeId();
  dialog.setLocationSearchContext(&getServices(), nodeId.notebookId,
                                  getBuffer().getResourceBasePath(), false, getBuffer().id());

  const QPointer<RichTextViewWindow> guard(this);
  if (dialog.exec() != QDialog::Accepted || !guard || !canMutateForEpoch(epoch)) {
    return;
  }

  const QString newUrl = dialog.getLinkUrl();
  const QString newText = dialog.getLinkText();
  // When editing an existing link and the displayed text is unchanged, pass an empty text string
  // so RichTextFormatOps::insertOrUpdateLink() takes its mergeCharFormat() path and preserves
  // mixed inline formatting (e.g. bold + regular text) inside the link.
  const QString replacementText =
      (!initialUrl.isEmpty() && newText == initialText) ? QString() : newText;
  m_editor->insertOrUpdateLink(newUrl, replacementText);
}

void RichTextViewWindow::handleTypeImage() {
  const quint64 epoch = m_operationEpoch;
  if (!canMutateForEpoch(epoch)) {
    return;
  }

  auto *configMgr = getServices().get<ConfigMgr2>();
  ImageInsertDialog dialog(tr("Insert Image"), QString(), QString(), QString(), configMgr, true,
                           this);

  const QPointer<RichTextViewWindow> guard(this);
  const Buffer2 originalBuffer = getBuffer();
  if (dialog.exec() != QDialog::Accepted || !guard) {
    return;
  }

  if (!canMutateForEpoch(epoch)) {
    return;
  }

  QString error;
  QString imageUrl;
  QString importedAssetRelPath;
  Buffer2 targetBuffer = originalBuffer;

  if (dialog.insertAsBase64()) {
    if (dialog.getImageSource() == ImageInsertDialog::Source::LocalFile) {
      imageUrl =
          RichTextViewWindowController::buildImageDataUriFromFile(dialog.getImagePath(), &error);
    } else {
      imageUrl = RichTextViewWindowController::buildImageDataUri(dialog.getImageData(), &error);
    }
  } else {
    if (dialog.getImageSource() == ImageInsertDialog::Source::LocalFile) {
      importedAssetRelPath = RichTextViewWindowController::importImageFile(
          targetBuffer, dialog.getImagePath(), &error);
    } else {
      importedAssetRelPath = RichTextViewWindowController::importImageData(
          targetBuffer, dialog.getImageData(), dialog.getImageTitle(), &error);
    }
    imageUrl = importedAssetRelPath;
  }

  if (imageUrl.isEmpty()) {
    if (!error.isEmpty()) {
      showMessage(error);
    }
    return;
  }

  // Revalidate epoch before mutating document; roll back imported asset if invalidated.
  if (!guard || !canMutateForEpoch(epoch)) {
    if (!importedAssetRelPath.isEmpty()) {
      RichTextViewWindowController::rollbackImportedAsset(targetBuffer, importedAssetRelPath);
    }
    return;
  }

  m_editor->insertImage(imageUrl, dialog.getImageAltText(), dialog.getImageWidth(),
                        dialog.getImageHeight());
}

void RichTextViewWindow::handleInsertTable(int p_bodyRows, int p_columns) {
  if (!canMutateForEpoch(m_operationEpoch)) {
    return;
  }
  // Body rows + 1 header row.
  m_editor->insertTable(p_bodyRows + 1, p_columns);
}

void RichTextViewWindow::handleInsertTableDialog() {
  const quint64 epoch = m_operationEpoch;
  if (!canMutateForEpoch(epoch)) {
    return;
  }

  TableInsertDialog dialog(tr("Insert Table"), this);
  const QPointer<RichTextViewWindow> guard(this);
  if (dialog.exec() != QDialog::Accepted || !guard || !canMutateForEpoch(epoch)) {
    return;
  }
  m_editor->insertTable(dialog.getRowCount() + 1, dialog.getColumnCount());
}

void RichTextViewWindow::handleLinkActivated(const QString &p_href, bool p_fromContextMenu) {
  const quint64 epoch = m_operationEpoch;
  const FileOpenSettings openSettings = getLinkOpenSettings(p_fromContextMenu);
  if (!getBuffer().isEncrypted() &&
      m_controller->openRegisteredLink(getBuffer(), p_href, openSettings)) {
    return;
  }
  const QString basePath = getBuffer().isValid() ? getBuffer().getResourceBasePath() : QString();
  const auto resolved = RichTextViewWindowController::resolveLink(p_href, basePath);

  if (resolved.action == RichTextViewWindowController::LinkAction::ScrollToAnchor) {
    navigateToAnchor(resolved.fragment);
    return;
  }

  if (resolved.action == RichTextViewWindowController::LinkAction::OpenInternalFile) {
    m_controller->openInternalFile(resolved.targetPath, resolved.fragment, openSettings);
    return;
  }
  if (resolved.action == RichTextViewWindowController::LinkAction::OpenExternalUrl) {
    auto *configMgr = getServices().get<ConfigMgr2>();
    const QPointer<RichTextViewWindow> guard(this);
    const auto confirmation = ExternalLinkConfirmation::ask(resolved.externalUrl, configMgr, this);
    if (!guard || m_operationEpoch != epoch || !confirmation.accept()) {
      return;
    }
    QDesktopServices::openUrl(resolved.externalUrl);
  }
}

void RichTextViewWindow::handlePrint() {
  if (!m_sourceAvailable || !m_editor) {
    return;
  }
  if (getBuffer().isEncrypted()) {
    QMessageBox::information(this, tr("Protected Note"),
                             tr("Printing encrypted notes is not supported."));
    return;
  }
  const QPointer<RichTextViewWindow> guard(this);
  const quint64 epoch = m_operationEpoch;
  // Whole-document fail-closed printing; do not advertise selection-only printing.
  auto printer = PrintUtils::promptForPrint(false, this);
  if (guard && m_operationEpoch == epoch && m_sourceAvailable && printer) {
    m_editor->print(printer.data());
  }
}

int RichTextViewWindow::getEditorMaxContentWidth() const {
  if (isViewFullScreen() || getLayoutMode() != ViewWindowLayoutMode::ReadableWidth) {
    return 0;
  }
  return getServices().get<ConfigMgr2>()->getWidgetConfig().getReadableWidthMaxPx();
}

void RichTextViewWindow::applyReadableWidth() {
  if (!m_editor) {
    ViewWindow2::applyReadableWidth();
    return;
  }
  m_editor->getTextEdit()->setMaxContentWidth(getEditorMaxContentWidth());
}

QString RichTextViewWindow::getLatestContent() const {
  if (!m_sourceAvailable) {
    throw std::runtime_error("The note source is unavailable");
  }
  if (m_editor) {
    return m_editor->toHtml();
  }
  return QString::fromUtf8(getBuffer().getContentRaw());
}

QSharedPointer<OutlineProvider> RichTextViewWindow::getOutlineProvider() const {
  return m_outlineProvider;
}

bool RichTextViewWindow::activateOutlineHeading(int p_index) {
  return navigateToOutlineHeading(p_index, false);
}

void RichTextViewWindow::setupOutlineProvider() {
  m_outlineProvider = QSharedPointer<OutlineProvider>::create();
  m_outlineProvider->setOutline(QSharedPointer<Outline>::create());
  m_outlineProvider->setAutoSectionNumberAllowed(false);
  connect(m_outlineProvider.data(), &OutlineProvider::headingClicked, this,
          [this](int p_idx) { navigateToOutlineHeading(p_idx, true); });
  connect(m_outlineProvider.data(), &OutlineProvider::moveRequested, this,
          [this](const OutlineMove &p_move) {
            const auto snapshot = outlineSourceSnapshot();
            if (snapshot.m_revision < 0 || !snapshot.m_outline) {
              return;
            }
            OutlineSourceEdit edit;
            edit.m_kind = OutlineSourceEdit::Kind::Move;
            edit.m_placement = p_move;
            edit.m_expectedRevision = snapshot.m_revision;
            edit.m_expectedFingerprint = snapshot.m_outline->navigationFingerprint();
            applyOutlineSourceEdit(edit, true);
          });

  m_outlineTimer = new QTimer(this);
  m_outlineTimer->setSingleShot(true);
  m_outlineTimer->setInterval(250);
  connect(m_outlineTimer, &QTimer::timeout, this, &RichTextViewWindow::updateOutline);
}

void RichTextViewWindow::clearOutlineAnchors() {
  if (!m_editor || !m_editor->document() || m_outlineHeadings.isEmpty()) {
    return;
  }
  QSet<quint64> staleIds;
  staleIds.reserve(m_outlineHeadings.size());
  for (const auto &h : m_outlineHeadings) {
    if (h.anchorId != 0) {
      staleIds.insert(h.anchorId);
    }
  }
  if (staleIds.isEmpty()) {
    return;
  }
  // Single O(blocks) pass removes all stale outline anchor IDs even when
  // paragraph insertions/deletions shifted every heading's block number.
  auto *doc = m_editor->document();
  for (QTextBlock cur = doc->firstBlock(); cur.isValid() && !staleIds.isEmpty(); cur = cur.next()) {
    if (auto *data = static_cast<vte::TextBlockData *>(cur.userData())) {
      const auto &ids = data->floatingAnchorIds();
      for (int i = ids.size() - 1; i >= 0; --i) {
        const quint64 id = ids.at(i);
        if (staleIds.remove(id)) {
          data->removeFloatingAnchorId(id);
        }
      }
    }
  }
}

void RichTextViewWindow::updateOutline() {
  if (!m_outlineProvider) {
    return;
  }
  clearOutlineAnchors();
  if (!m_sourceAvailable || !m_editor) {
    m_outlineHeadings.clear();
    m_outlinePublishedRevision = -1;
    m_outlinePublishedGeneration = m_outlineContentGeneration;
    const auto current = m_outlineProvider->getOutline();
    if (!current || !current->isEmpty() || current->m_reorderSupported) {
      m_outlineProvider->setOutline(QSharedPointer<Outline>::create());
    }
    m_outlineProvider->setCurrentHeadingIndex(-1);
    reconcileOutlineSourceEdit();
    emit outlineSourceChanged();
    return;
  }

  m_outlineHeadings = RichTextViewWindowController::extractOutlineHeadings(m_editor->document(),
                                                                           &m_nextOutlineAnchorId);
  auto outline = QSharedPointer<Outline>::create();
  outline->m_maxLevel = 6;
  outline->m_hasSectionNumber = false;
  const auto &buffer = getBuffer();
  outline->m_reorderSupported = !m_editor->isReadOnly() && buffer.isValid() && !buffer.isReadOnly();
  outline->m_headings.reserve(m_outlineHeadings.size());
  for (const auto &h : m_outlineHeadings) {
    Outline::Heading heading(h.name, h.level);
    heading.m_reorderable = h.inRootFrame;
    heading.m_acceptsChildren = h.inRootFrame;
    outline->m_headings.append(heading);
  }

  m_outlinePublishedGeneration = m_outlineContentGeneration;
  m_outlinePublishedRevision = m_editor->document()->revision();

  // Only republish when displayed headings OR permissions changed so ordinary
  // body edits do not reset OutlineModel or collapse user-expanded tree nodes.
  const auto current = m_outlineProvider->getOutline();
  bool changed = !current || !(*current == *outline) ||
                 current->m_reorderSupported != outline->m_reorderSupported;
  if (!changed) {
    for (int i = 0; i < outline->m_headings.size(); ++i) {
      if (current->m_headings.at(i).m_reorderable != outline->m_headings.at(i).m_reorderable ||
          current->m_headings.at(i).m_acceptsChildren !=
              outline->m_headings.at(i).m_acceptsChildren) {
        changed = true;
        break;
      }
    }
  }
  if (changed) {
    m_outlineProvider->setOutline(outline);
  }
  updateCurrentOutlineHeading();
  reconcileOutlineSourceEdit();
  emit outlineSourceChanged();
}

void RichTextViewWindow::updateCurrentOutlineHeading() {
  if (!m_outlineProvider) {
    return;
  }
  const int idx = (m_sourceAvailable && m_editor)
                      ? RichTextViewWindowController::findCurrentHeadingIndex(
                            m_outlineHeadings, m_editor->getTextEdit()->textCursor().blockNumber())
                      : -1;
  m_outlineProvider->setCurrentHeadingIndex(idx);
}

bool RichTextViewWindow::navigateToOutlineHeading(int p_index, bool p_focus) {
  if (!m_sourceAvailable || !isEnabled() || !m_editor || p_index < 0 ||
      p_index >= m_outlineHeadings.size()) {
    return false;
  }

  const quint64 targetAnchorId = m_outlineHeadings.at(p_index).anchorId;
  int resolvedIndex = p_index;

  if (m_outlineTimer && m_outlineTimer->isActive()) {
    m_outlineTimer->stop();
    // Locate the surviving block carrying targetAnchorId BEFORE updateOutline()
    // clears and reassigns anchor IDs. If the heading block was deleted, Qt
    // destroyed its TextBlockData so no block will carry targetAnchorId.
    int survivingBlockNum = -1;
    if (targetAnchorId != 0) {
      for (QTextBlock cur = m_editor->document()->firstBlock(); cur.isValid(); cur = cur.next()) {
        if (auto *data = static_cast<vte::TextBlockData *>(cur.userData());
            data && data->hasFloatingAnchorId(targetAnchorId)) {
          survivingBlockNum = cur.blockNumber();
          break;
        }
      }
    }
    updateOutline();
    resolvedIndex = -1;
    if (survivingBlockNum >= 0) {
      for (int i = 0; i < m_outlineHeadings.size(); ++i) {
        if (m_outlineHeadings.at(i).blockNumber == survivingBlockNum) {
          resolvedIndex = i;
          break;
        }
      }
    }
    if (resolvedIndex < 0) {
      return false;
    }
  }

  if (resolvedIndex < 0 || resolvedIndex >= m_outlineHeadings.size()) {
    return false;
  }
  const int blockNumber = m_outlineHeadings.at(resolvedIndex).blockNumber;
  if (blockNumber < 0 || blockNumber >= m_editor->document()->blockCount()) {
    return false;
  }

  m_editor->scrollToLine(blockNumber, true);
  if (p_focus) {
    m_editor->getTextEdit()->setFocus();
  }
  if (m_outlineProvider) {
    m_outlineProvider->setCurrentHeadingIndex(resolvedIndex);
  }
  return true;
}

bool RichTextViewWindow::outlineSourceWriterCurrent() const {
  const auto buffer = getBuffer();
  auto *buffers = getServices().get<BufferService>();
  if (!buffer.isValid() || buffer.isReadOnly() || buffer.isEncrypted() || !buffers || !m_editor ||
      !isEnabled() || !m_editor->isEnabled() || m_editor->isReadOnly() || !m_sourceAvailable ||
      !m_propagateEditorToBuffer || isNoteConversionFrozen() ||
      buffers->isContentReplacementActive(buffer.id())) {
    return false;
  }
  const QPointer<const RichTextViewWindow> guard(this);
  const auto generation = getBufferGeneration();
  const auto contentGeneration = m_outlineContentGeneration;
  const auto historyEpoch = m_outlineHistoryEpoch;
  const auto revision = m_editor->document()->revision();
  QString html;
  bool hasWriter = false;
  if (!buffers->captureActiveWriterContent(buffer.id(), &html, &hasWriter) || !hasWriter ||
      !guard || generation != getBufferGeneration() || !m_editor ||
      contentGeneration != m_outlineContentGeneration || historyEpoch != m_outlineHistoryEpoch ||
      revision != m_editor->document()->revision() || html != m_editor->toHtml()) {
    return false;
  }
  if (!isEnabled() || !m_editor->isEnabled() || m_editor->isReadOnly() || buffer.isReadOnly() ||
      !m_sourceAvailable || !m_propagateEditorToBuffer || isNoteConversionFrozen() ||
      buffers->isContentReplacementActive(buffer.id())) {
    return false;
  }
  if (buffer.getRevision() != m_lastKnownRevision) {
    VxCoreError error = VXCORE_OK;
    const auto raw = buffer.peekContentRaw(&error);
    const auto encoded = buffers->encodeContent(buffer.id(), html);
    if (error != VXCORE_OK || raw != QByteArrayView(encoded)) {
      return false;
    }
  }
  return true;
}

OutlineSourceSnapshot RichTextViewWindow::outlineSourceSnapshot() const {
  OutlineSourceSnapshot snapshot;
  snapshot.m_outline = m_outlineProvider ? m_outlineProvider->getOutline() : nullptr;
  snapshot.m_contentGeneration = m_outlineContentGeneration;
  if (!outlineSourceWriterCurrent() || m_applyingOutlineSourceEdit || m_pendingOutlineSourceEdit ||
      m_outlinePublishedRevision < 0 ||
      m_outlinePublishedGeneration != m_outlineContentGeneration ||
      (m_outlineTimer && m_outlineTimer->isActive()) || !snapshot.m_outline ||
      snapshot.m_outline->m_headings.size() != m_outlineHeadings.size()) {
    return snapshot;
  }
  const int length = m_editor->document()->characterCount() - 1;
  int previousEnd = -1;
  snapshot.m_headingPositions.reserve(m_outlineHeadings.size());
  for (int i = 0; i < m_outlineHeadings.size(); ++i) {
    const auto &heading = m_outlineHeadings.at(i);
    const auto &published = snapshot.m_outline->m_headings.at(i);
    // Empty headings (created by Mind Map Add before inline editing) have startPos == endPos.
    if (heading.level != published.m_level || heading.name != published.m_name ||
        published.m_isPlaceholder || heading.startPos < 0 || heading.startPos < previousEnd ||
        heading.endPos < heading.startPos || heading.endPos > length) {
      snapshot.m_headingPositions.clear();
      return snapshot;
    }
    snapshot.m_headingPositions.append(heading.startPos);
    previousEnd = heading.endPos;
  }
  snapshot.m_revision = m_editor->document()->revision();
  return snapshot;
}

void RichTextViewWindow::invalidateOutlineSourceHistory() {
  ++m_outlineHistoryEpoch;
  if (m_pendingOutlineSourceEdit) {
    m_pendingOutlineSourceEdit->m_stale = true;
    m_pendingOutlineSourceEdit->m_pending = false;
    m_pendingOutlineSourceEdit.reset();
  }
}

void RichTextViewWindow::reconcileOutlineSourceEdit() {
  if (!m_pendingOutlineSourceEdit || m_applyingOutlineSourceEdit || !m_editor ||
      m_outlinePublishedGeneration != m_outlineContentGeneration) {
    return;
  }
  const auto receipt = m_pendingOutlineSourceEdit;
  const auto &levels =
      receipt->m_awaitingBefore ? receipt->m_beforeHeadingLevels : receipt->m_afterHeadingLevels;
  auto &positions = receipt->m_awaitingBefore ? receipt->m_beforeHeadingPositions
                                              : receipt->m_afterHeadingPositions;
  bool matches = receipt->m_document == m_editor->document() &&
                 levels.size() == receipt->m_trackedHeadingStarts.size() &&
                 m_outlineHeadings.size() == levels.size();
  for (int i = 0; matches && i < m_outlineHeadings.size(); ++i) {
    if (m_outlineHeadings.at(i).level != levels.at(i) ||
        m_outlineHeadings.at(i).startPos != receipt->m_trackedHeadingStarts.at(i).position()) {
      matches = false;
    }
  }
  if (matches) {
    receipt->m_contentGeneration = m_outlineContentGeneration;
    for (int i = 0; i < positions.size(); ++i) {
      positions[i] = receipt->m_trackedHeadingStarts.at(i).position();
    }
    if (receipt->m_awaitingBefore) {
      receipt->m_beforeUndoSteps = m_editor->document()->availableUndoSteps();
      receipt->m_redoSteps = m_editor->document()->availableRedoSteps();
    } else {
      receipt->m_afterUndoSteps = m_editor->document()->availableUndoSteps();
    }
  }
  receipt->m_stale = !matches;
  receipt->m_pending = false;
  m_pendingOutlineSourceEdit.reset();
}

QSharedPointer<OutlineSourceEditReceipt>
RichTextViewWindow::applyOutlineSourceEdit(const OutlineSourceEdit &p_edit, bool p_focus) {
  const auto snapshot = outlineSourceSnapshot();
  if (snapshot.m_revision < 0 || !snapshot.m_outline ||
      snapshot.m_revision != p_edit.m_expectedRevision ||
      snapshot.m_outline->navigationFingerprint() != p_edit.m_expectedFingerprint) {
    return {};
  }
  const auto &placement = p_edit.m_placement;
  const auto isReal = [this](int p_idx) { return p_idx >= 0 && p_idx < m_outlineHeadings.size(); };
  if ((p_edit.m_kind != OutlineSourceEdit::Kind::Insert &&
       !isReal(placement.m_sourceHeadingIndex)) ||
      (p_edit.m_kind == OutlineSourceEdit::Kind::Insert && placement.m_sourceHeadingIndex != -1) ||
      (placement.m_beforeHeadingIndex != -1 && !isReal(placement.m_beforeHeadingIndex)) ||
      (placement.m_parentHeadingIndex != -1 && !isReal(placement.m_parentHeadingIndex))) {
    return {};
  }
  if (p_edit.m_kind == OutlineSourceEdit::Kind::Rename &&
      m_outlineHeadings.at(placement.m_sourceHeadingIndex).name == p_edit.m_topic.trimmed()) {
    const QTextBlock blk = m_editor->document()->findBlockByNumber(
        m_outlineHeadings.at(placement.m_sourceHeadingIndex).blockNumber);
    if (blk.isValid() && blk.text() == p_edit.m_topic) {
      return {};
    }
  }
  auto *textEdit = m_editor->getTextEdit();
  auto *document = textEdit->document();
  if (!document->isUndoRedoEnabled()) {
    return {};
  }

  const auto headings = m_outlineHeadings;
  QVector<int> order;
  order.reserve(headings.size() + 1);
  const auto receipt = QSharedPointer<OutlineSourceEditReceipt>::create();
  receipt->m_document = document;
  receipt->m_beforeUndoSteps = document->availableUndoSteps();
  receipt->m_beforeHeadingPositions.reserve(headings.size());
  receipt->m_beforeHeadingLevels.reserve(headings.size());
  receipt->m_beforeVisibleHeadings.reserve(headings.size());
  for (int i = 0; i < headings.size(); ++i) {
    order.append(i);
    receipt->m_beforeHeadingPositions.append(headings.at(i).startPos);
    receipt->m_beforeHeadingLevels.append(headings.at(i).level);
    receipt->m_beforeVisibleHeadings.append(true);
  }

  int sourceEnd = placement.m_sourceHeadingIndex + 1;
  int levelDelta = 0;
  if (p_edit.m_kind == OutlineSourceEdit::Kind::Move) {
    while (sourceEnd < headings.size() &&
           headings.at(sourceEnd).level > headings.at(placement.m_sourceHeadingIndex).level) {
      ++sourceEnd;
    }
    if (placement.m_targetLevel < 1 || placement.m_targetLevel > 6 ||
        (placement.m_beforeHeadingIndex >= placement.m_sourceHeadingIndex &&
         placement.m_beforeHeadingIndex < sourceEnd) ||
        (placement.m_parentHeadingIndex >= placement.m_sourceHeadingIndex &&
         placement.m_parentHeadingIndex < sourceEnd)) {
      return {};
    }
    levelDelta = placement.m_targetLevel - headings.at(placement.m_sourceHeadingIndex).level;
    int destination =
        placement.m_beforeHeadingIndex < 0 ? order.size() : placement.m_beforeHeadingIndex;
    if (destination < placement.m_sourceHeadingIndex) {
      std::rotate(order.begin() + destination, order.begin() + placement.m_sourceHeadingIndex,
                  order.begin() + sourceEnd);
    } else {
      std::rotate(order.begin() + placement.m_sourceHeadingIndex, order.begin() + sourceEnd,
                  order.begin() + destination);
      destination -= sourceEnd - placement.m_sourceHeadingIndex;
    }
    int parent = -1;
    for (int i = destination - 1; i >= 0; --i) {
      if (headings.at(order.at(i)).level < placement.m_targetLevel) {
        parent = order.at(i);
        break;
      }
    }
    if (parent != placement.m_parentHeadingIndex) {
      return {};
    }
  } else if (p_edit.m_kind == OutlineSourceEdit::Kind::Insert) {
    const int destination =
        placement.m_beforeHeadingIndex < 0 ? order.size() : placement.m_beforeHeadingIndex;
    order.insert(destination, headings.size());
  }

  receipt->m_afterHeadingPositions.resize(order.size());
  receipt->m_afterHeadingLevels.reserve(order.size());
  receipt->m_afterVisibleHeadings.fill(true, order.size());
  receipt->m_trackedHeadingStarts.reserve(order.size());
  for (const int idx : order) {
    int level = (idx == headings.size()) ? placement.m_targetLevel : headings.at(idx).level;
    if (p_edit.m_kind == OutlineSourceEdit::Kind::Move && idx >= placement.m_sourceHeadingIndex &&
        idx < sourceEnd) {
      level += levelDelta;
    }
    if (level < 1 || level > 6) {
      return {};
    }
    receipt->m_afterHeadingLevels.append(level);
    receipt->m_trackedHeadingStarts.append(QTextCursor(document));
  }

  const auto buffer = getBuffer();
  const auto bufferId = buffer.id();
  const auto generation = getBufferGeneration();
  const auto epoch = m_outlineHistoryEpoch;
  const auto weakReceipt = receipt.toWeakRef();
  const QPointer<RichTextViewWindow> self(this);
  receipt->m_undo = [self, weakReceipt, bufferId, generation, epoch]() {
    const auto locked = weakReceipt.toStrongRef();
    return self && locked &&
           self->replayOutlineSourceEdit(locked, true, bufferId, generation, epoch);
  };
  receipt->m_redo = [self, weakReceipt, bufferId, generation, epoch]() {
    const auto locked = weakReceipt.toStrongRef();
    return self && locked &&
           self->replayOutlineSourceEdit(locked, false, bufferId, generation, epoch);
  };

  const QTextCursor cursor = textEdit->textCursor();
  const auto &selection = textEdit->getSelection();
  const bool overridden = selection.isValid() &&
                          (!cursor.hasSelection() || cursor.selectionStart() != selection.start() ||
                           cursor.selectionEnd() != selection.end());
  const int selectionStart = overridden ? selection.start() : -1;
  const int selectionEnd = overridden ? selection.end() : -1;
  const int scroll = textEdit->verticalScrollBar()->value();

  RichTextViewWindowController::RichTextHeadingEditResult result;
  const quint64 generationBeforeEdit = m_outlineContentGeneration;
  {
    QScopedValueRollback<bool> applying(m_applyingOutlineSourceEdit, true);
    if (!outlineSourceWriterCurrent() || document->revision() != p_edit.m_expectedRevision) {
      return {};
    }
    m_lastKnownRevision = buffer.getRevision();
    getServices().get<BufferService>()->registerActiveWriter(
        bufferId, reinterpret_cast<quintptr>(this), [this]() { return getLatestContent(); });
    m_pendingOutlineSourceEdit = receipt;

    switch (p_edit.m_kind) {
    case OutlineSourceEdit::Kind::Move:
      result = RichTextViewWindowController::moveOutlineHeadingSection(
          document, headings, placement.m_sourceHeadingIndex, placement.m_beforeHeadingIndex,
          placement.m_targetLevel, cursor.position(), cursor.anchor(), selectionStart,
          selectionEnd);
      break;
    case OutlineSourceEdit::Kind::Rename:
      result = RichTextViewWindowController::renameOutlineHeading(
          document, headings, placement.m_sourceHeadingIndex, p_edit.m_topic, cursor.position(),
          cursor.anchor(), selectionStart, selectionEnd);
      break;
    case OutlineSourceEdit::Kind::Insert:
      result = RichTextViewWindowController::insertOutlineHeading(
          document, headings, placement.m_beforeHeadingIndex, placement.m_parentHeadingIndex,
          placement.m_targetLevel, p_edit.m_topic, cursor.position(), cursor.anchor(),
          selectionStart, selectionEnd);
      break;
    }

    if (!result.changed) {
      m_pendingOutlineSourceEdit.reset();
      // Restore the externally visible content generation for a rejected or fully
      // rolled-back transaction so an already-open Mind Map preview stays current.
      m_outlineContentGeneration = generationBeforeEdit;
      m_outlinePublishedGeneration = generationBeforeEdit;
      m_outlinePublishedRevision = document->revision();
      return {};
    }
    for (int i = 0; i < order.size(); ++i) {
      const int pos = result.headingPositions.at(order.at(i));
      receipt->m_afterHeadingPositions[i] = pos;
      receipt->m_trackedHeadingStarts[i].setPosition(pos);
      receipt->m_trackedHeadingStarts[i].setKeepPositionOnInsert(true);
    }
    receipt->m_afterUndoSteps = document->availableUndoSteps();
    QTextCursor restored(document);
    restored.setPosition(result.cursorAnchor);
    restored.setPosition(result.cursorPosition, QTextCursor::KeepAnchor);
    textEdit->setTextCursor(restored);
    if (result.selectionStart >= 0 && result.selectionEnd > result.selectionStart) {
      textEdit->setOverriddenSelection(result.selectionStart, result.selectionEnd);
    }
    textEdit->verticalScrollBar()->setValue(scroll);
  }
  // m_applyingOutlineSourceEdit is now false so updateOutline() settles the receipt cleanly.
  if (m_outlineTimer) {
    m_outlineTimer->stop();
  }
  updateOutline();
  if (p_focus && self) {
    textEdit->setFocus();
  }
  return receipt;
}

bool RichTextViewWindow::replayOutlineSourceEdit(
    const QSharedPointer<OutlineSourceEditReceipt> &p_receipt, bool p_undo,
    const QString &p_bufferId, quint64 p_bufferGeneration, quint64 p_historyEpoch) {
  if (m_applyingOutlineSourceEdit || !m_editor || getBuffer().id() != p_bufferId ||
      getBufferGeneration() != p_bufferGeneration || m_outlineHistoryEpoch != p_historyEpoch ||
      p_receipt->m_document != m_editor->document() || p_receipt->m_awaitingBefore == p_undo ||
      (m_pendingOutlineSourceEdit && m_pendingOutlineSourceEdit != p_receipt) ||
      !outlineSourceWriterCurrent()) {
    return false;
  }
  auto *textEdit = m_editor->getTextEdit();
  auto *document = textEdit->document();
  if (!document->isUndoRedoEnabled() ||
      document->availableUndoSteps() !=
          (p_undo ? p_receipt->m_afterUndoSteps : p_receipt->m_beforeUndoSteps) ||
      (p_undo ? !document->isUndoAvailable()
              : !document->isRedoAvailable() ||
                    document->availableRedoSteps() != p_receipt->m_redoSteps)) {
    return false;
  }
  const auto &positions =
      p_undo ? p_receipt->m_beforeHeadingPositions : p_receipt->m_afterHeadingPositions;
  while (p_receipt->m_trackedHeadingStarts.size() < positions.size()) {
    p_receipt->m_trackedHeadingStarts.append(QTextCursor(document));
  }
  p_receipt->m_trackedHeadingStarts.resize(positions.size());
  QTextCursor cursor = textEdit->textCursor();
  QTextCursor selection(document);
  const auto &selected = textEdit->getSelection();
  const bool overridden = selected.isValid() &&
                          (!cursor.hasSelection() || cursor.selectionStart() != selected.start() ||
                           cursor.selectionEnd() != selected.end());
  if (overridden) {
    selection.setPosition(selected.start());
    selection.setPosition(selected.end(), QTextCursor::KeepAnchor);
  }
  const int scroll = textEdit->verticalScrollBar()->value();
  {
    QScopedValueRollback<bool> applying(m_applyingOutlineSourceEdit, true);
    m_lastKnownRevision = getBuffer().getRevision();
    getServices().get<BufferService>()->registerActiveWriter(
        p_bufferId, reinterpret_cast<quintptr>(this), [this]() { return getLatestContent(); });
    p_receipt->m_pending = true;
    p_receipt->m_stale = false;
    p_receipt->m_awaitingBefore = p_undo;
    m_pendingOutlineSourceEdit = p_receipt;
    if (p_undo) {
      document->undo();
      p_receipt->m_redoSteps = document->availableRedoSteps();
    } else {
      document->redo();
    }
    for (int i = 0; i < positions.size(); ++i) {
      p_receipt->m_trackedHeadingStarts[i].setPosition(positions.at(i));
      p_receipt->m_trackedHeadingStarts[i].setKeepPositionOnInsert(true);
    }
    textEdit->setTextCursor(cursor);
    if (overridden && selection.hasSelection()) {
      textEdit->setOverriddenSelection(selection.selectionStart(), selection.selectionEnd());
    }
    textEdit->verticalScrollBar()->setValue(scroll);
  }
  if (m_outlineTimer) {
    m_outlineTimer->stop();
  }
  updateOutline();
  return true;
}
void RichTextViewWindow::setModified(bool p_modified) {
  if (m_editor) {
    m_editor->setModified(p_modified);
  }
}

void RichTextViewWindow::setMode(ViewWindowMode p_mode) {
  Q_UNUSED(p_mode);
  m_mode = ViewWindowMode::Edit;
}

int RichTextViewWindow::getCursorPosition() const {
  if (m_editor) {
    return m_editor->getTextEdit()->textCursor().blockNumber();
  }
  return -1;
}

int RichTextViewWindow::getScrollPosition() const {
  if (m_editor) {
    return m_editor->getTextEdit()->verticalScrollBar()->value();
  }
  return -1;
}

ViewWindow2::ViewPositionState RichTextViewWindow::capturePositionState() const {
  if (!m_editor) {
    return {};
  }
  return captureEditorPositionState(m_editor->getTextEdit());
}

void RichTextViewWindow::restorePositionState(const ViewPositionState &p_state) {
  if (!m_editor) {
    return;
  }
  applyEditorPositionState(m_editor->getTextEdit(), p_state);
}

void RichTextViewWindow::handleEditorConfigChange() {
  ViewWindow2::handleEditorConfigChange();

  if (m_controller->checkAndUpdateConfigRevision() && m_editor) {
    auto *configMgr = getServices().get<ConfigMgr2>();
    const auto &editorConfig = configMgr->getEditorConfig();
    const auto &richTextEditorConfig = editorConfig.getRichTextEditorConfig();
    auto *themeService = getServices().get<ThemeService>();
    const auto themeContent = themeService->fetchTextEditorStyle();
    const auto syntaxTheme = themeService->getEditorHighlightTheme();

    auto config = RichTextViewWindowController::buildRichTextEditorConfigFromContent(
        editorConfig, richTextEditorConfig, themeContent, syntaxTheme, getEditorMaxContentWidth());
    const bool old = m_propagateEditorToBuffer;
    m_propagateEditorToBuffer = false;
    m_editor->setConfig(config);
    m_propagateEditorToBuffer = old;

    updateEditorFromConfig();
  }
}

void RichTextViewWindow::handleThemeChanged() {
  ViewWindow2::handleThemeChanged();
  if (isViewFullScreen()) {
    m_presentationBackground =
        QColor(getServices().get<ThemeService>()->paletteColor(QStringLiteral("base#content#bg")));
    update();
  }

  if (!m_editor) {
    return;
  }

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &richTextEditorConfig = editorConfig.getRichTextEditorConfig();
  auto *themeService = getServices().get<ThemeService>();
  const auto themeContent = themeService->fetchTextEditorStyle();
  const auto syntaxTheme = themeService->getEditorHighlightTheme();

  auto config = RichTextViewWindowController::buildRichTextEditorConfigFromContent(
      editorConfig, richTextEditorConfig, themeContent, syntaxTheme, getEditorMaxContentWidth());
  const bool old = m_propagateEditorToBuffer;
  m_propagateEditorToBuffer = false;
  m_editor->setConfig(config);
  m_propagateEditorToBuffer = old;

  updateEditorFromConfig();
}

void RichTextViewWindow::updateEditorFromConfig() {
  if (!m_editor) {
    return;
  }
  const auto snapshot = m_controller->currentEditorConfig();
  m_editor->zoom(snapshot.zoomDelta);

  vte::Key leaderKey(snapshot.shortcutLeaderKey);
  m_editor->setLeaderKeyToSkip(leaderKey.m_key, leaderKey.m_modifiers);
}

void RichTextViewWindow::scrollUp() {
  QScrollBar *vbar = m_editor->getTextEdit()->verticalScrollBar();
  if (vbar && (vbar->minimum() != vbar->maximum())) {
    vbar->triggerAction(QAbstractSlider::SliderSingleStepAdd);
  }
}

void RichTextViewWindow::scrollDown() {
  QScrollBar *vbar = m_editor->getTextEdit()->verticalScrollBar();
  if (vbar && (vbar->minimum() != vbar->maximum())) {
    vbar->triggerAction(QAbstractSlider::SliderSingleStepSub);
  }
}

void RichTextViewWindow::zoom(bool p_zoomIn) {
  m_editor->zoom(m_editor->zoomDelta() + (p_zoomIn ? 1 : -1));
  const int delta = m_controller->persistZoomDelta(m_editor->zoomDelta());
  showZoomDelta(delta);
}

void RichTextViewWindow::resetZoom() {
  m_editor->zoom(0);
  const int delta = m_controller->persistZoomDelta(m_editor->zoomDelta());
  showZoomDelta(delta);
}

void RichTextViewWindow::handleFindTextChanged(const QString &p_text, FindOptions p_options) {
  TextViewWindowHelper::handleFindTextChanged(this, p_text, p_options);
}

void RichTextViewWindow::handleFindNext(const QStringList &p_texts, FindOptions p_options) {
  TextViewWindowHelper::handleFindNext(this, p_texts, p_options);
}

void RichTextViewWindow::handleReplace(const QString &p_text, FindOptions p_options,
                                       const QString &p_replaceText) {
  TextViewWindowHelper::handleReplace(this, p_text, p_options, p_replaceText);
}

void RichTextViewWindow::handleReplaceAll(const QString &p_text, FindOptions p_options,
                                          const QString &p_replaceText) {
  TextViewWindowHelper::handleReplaceAll(this, p_text, p_options, p_replaceText);
}

void RichTextViewWindow::handleFindAndReplaceWidgetClosed() {
  TextViewWindowHelper::clearSearchHighlights(this);
}

QPoint RichTextViewWindow::getFloatingWidgetPosition() {
  return TextViewWindowHelper::getFloatingWidgetPosition(this);
}

QString RichTextViewWindow::selectedText() const {
  if (m_editor) {
    return m_editor->getTextEdit()->selectedText();
  }
  return QString();
}

void RichTextViewWindow::fetchWordCountInfo(
    const std::function<void(const WordCountInfo &)> &p_callback) const {
  const auto sel = selectedText();
  if (!sel.isEmpty()) {
    auto info = WordCountPanel::calculateWordCount(sel);
    info.m_isSelection = true;
    p_callback(info);
    return;
  }
  const QString plain = m_editor ? m_editor->document()->toPlainText() : QString();
  p_callback(WordCountPanel::calculateWordCount(plain));
}

void RichTextViewWindow::applySnippet(const QString &p_name) {
  TextViewWindowHelper::applySnippetByName2(this, p_name);
}

void RichTextViewWindow::applySnippet() { TextViewWindowHelper::applySnippetPrompt2(this); }

void RichTextViewWindow::clearHighlights() { TextViewWindowHelper::clearSearchHighlights(this); }

bool RichTextViewWindow::navigateToAnchor(const QString &p_anchor) {
  if (!m_sourceAvailable || !m_editor || !m_editor->document() || p_anchor.isEmpty()) {
    return false;
  }
  int start = -1;
  int end = -1;
  if (RichTextViewWindowController::navigateToLinkAnchor(m_editor->document(), p_anchor, &start,
                                                         &end)) {
    QTextCursor cursor(m_editor->document());
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    m_editor->getTextEdit()->setTextCursor(cursor);
    m_editor->getTextEdit()->ensureCursorVisible();
    return true;
  }
  if (m_outlineTimer && m_outlineTimer->isActive()) {
    m_outlineTimer->stop();
    updateOutline();
  }
  for (int i = 0; i < m_outlineHeadings.size(); ++i) {
    if (m_outlineHeadings.at(i).name.compare(p_anchor, Qt::CaseInsensitive) == 0) {
      return navigateToOutlineHeading(i, true);
    }
  }
  return false;
}

bool RichTextViewWindow::aboutToClose(bool p_force) {
  if (isOutlineSourceEditBusy()) {
    return false;
  }
  const QPointer<RichTextViewWindow> guard(this);
  const auto generation = getBufferGeneration();
  const bool accepted = ViewWindow2::aboutToClose(p_force);
  if (accepted && guard && guard->getBufferGeneration() == generation) {
    finalizeBufferNoteLinks();
  }
  return accepted;
}

void RichTextViewWindow::releaseBufferResources() {
  finalizeBufferNoteLinks();
  ViewWindow2::releaseBufferResources();
}

void RichTextViewWindow::finalizeBufferNoteLinks() {
  if (getBuffer().isEncrypted() || !isLastWindowForBuffer()) {
    return;
  }
  if (auto *links = getServices().get<NoteLinkService>()) {
    links->syncBufferLinks(getBuffer());
  }
}

bool RichTextViewWindow::isLastWindowForBuffer() const {
  auto *wsSvc = getServices().get<WorkspaceCoreService>();
  if (!wsSvc || !getBuffer().isValid()) {
    return true;
  }
  const auto bufferId = getBuffer().id();
  if (bufferId.isEmpty()) {
    return true;
  }
  int count = 0;
  for (const auto &workspaceValue : wsSvc->listWorkspaces()) {
    const auto bufferIds = workspaceValue.toObject().value(QStringLiteral("bufferIds")).toArray();
    for (const auto &bufferIdValue : bufferIds) {
      if (bufferIdValue.toString() == bufferId && ++count > 1) {
        return false;
      }
    }
  }
  return true;
}

void RichTextViewWindow::applyFileOpenSettings(const FileOpenSettings &p_settings) {
  if (!p_settings.m_anchor.isEmpty() && navigateToAnchor(p_settings.m_anchor)) {
    return;
  }
  if (p_settings.m_lineNumber >= 0 && m_editor) {
    m_editor->scrollToLine(p_settings.m_lineNumber, true);
  }
  if (p_settings.m_cursorOffset >= 0 && m_editor && !m_editor->isReadOnly()) {
    WidgetUtils::applyCursorOffset(m_editor->getTextEdit(), p_settings.m_cursorOffset);
  }
  if (p_settings.m_searchHighlight.m_isValid && m_editor) {
    const auto result = m_editor->findText(
        p_settings.m_searchHighlight.m_patterns,
        TextViewWindowHelper::toEditorFindFlags(p_settings.m_searchHighlight.m_options), 0, -1,
        p_settings.m_searchHighlight.m_currentMatchLine);
    showFindResult(p_settings.m_searchHighlight.m_patterns, result.m_totalMatches,
                   result.m_currentMatchIndex);
  }
}
