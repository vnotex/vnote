#include "richtextviewwindow.h"

#include <QAction>
#include <QDesktopServices>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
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

#include <controllers/richtextviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/fileopensettings.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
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

  connect(m_editor->document(), &QTextDocument::contentsChanged, this, [this]() {
    if (m_sourceAvailable && m_outlineTimer) {
      m_outlineTimer->start();
    }
  });

  connect(m_editor->getTextEdit(), &QTextEdit::cursorPositionChanged, this,
          &RichTextViewWindow::updateCurrentOutlineHeading);

  connect(m_editor, &vte::VRichTextEditor::formatStateChanged, this,
          &RichTextViewWindow::syncToolBarState);
  connect(m_editor, &vte::VRichTextEditor::linkActivated, this,
          &RichTextViewWindow::handleLinkActivated);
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

  const QString initialText = selectedText();
  const QString initialUrl = m_editor->formatState().m_linkHref;
  LinkInsertDialog dialog(tr("Insert Link"), initialText, initialUrl, false, this);
  const auto &nodeId = getBuffer().nodeId();
  dialog.setLocationSearchContext(&getServices(), nodeId.notebookId,
                                  getBuffer().getResourceBasePath(), false, getBuffer().id());

  const QPointer<RichTextViewWindow> guard(this);
  if (dialog.exec() != QDialog::Accepted || !guard || !canMutateForEpoch(epoch)) {
    return;
  }

  m_editor->insertOrUpdateLink(dialog.getLinkUrl(), dialog.getLinkText());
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

void RichTextViewWindow::handleLinkActivated(const QString &p_href) {
  const quint64 epoch = m_operationEpoch;
  const QString basePath = getBuffer().isValid() ? getBuffer().getResourceBasePath() : QString();
  const auto resolved = RichTextViewWindowController::resolveLink(p_href, basePath);

  if (resolved.action == RichTextViewWindowController::LinkAction::OpenInternalFile) {
    m_controller->openInternalFile(resolved.targetPath);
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
    const auto current = m_outlineProvider->getOutline();
    if (!current || !current->isEmpty()) {
      m_outlineProvider->setOutline(QSharedPointer<Outline>::create());
    }
    m_outlineProvider->setCurrentHeadingIndex(-1);
    return;
  }

  m_outlineHeadings = RichTextViewWindowController::extractOutlineHeadings(m_editor->document(),
                                                                           &m_nextOutlineAnchorId);
  auto outline = QSharedPointer<Outline>::create();
  outline->m_maxLevel = 6;
  outline->m_hasSectionNumber = false;
  outline->m_reorderSupported = false;
  outline->m_headings.reserve(m_outlineHeadings.size());
  for (const auto &h : m_outlineHeadings) {
    outline->m_headings.append(Outline::Heading(h.name, h.level));
  }
  // Only republish when the displayed outline actually changed so ordinary
  // body edits do not reset OutlineModel or collapse user-expanded tree nodes.
  const auto current = m_outlineProvider->getOutline();
  if (!current || !(*current == *outline)) {
    m_outlineProvider->setOutline(outline);
  }
  updateCurrentOutlineHeading();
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

void RichTextViewWindow::applyFileOpenSettings(const FileOpenSettings &p_settings) {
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
