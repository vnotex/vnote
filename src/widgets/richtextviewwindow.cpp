#include "richtextviewwindow.h"

#include <QAction>
#include <QColor>
#include <QJsonObject>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <stdexcept>

#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/htmltemplateservice.h>
#include <gui/services/themeservice.h>
#include <gui/utils/widgetutils.h>
#include <utils/pathutils.h>

#include "dialogs/linkinsertdialog.h"
#include "dialogs/tableinsertdialog.h"
#include "editors/richtextviewer.h"
#include "editors/richtextvieweradapter.h"
#include "inlinebanner.h"
#include "propertydefs.h"
#include "tableinsertpopup.h"
#include "textviewwindowhelper.h"
#include "viewwindowtoolbarhelper2.h"

using namespace vnotex;

RichTextViewWindow::RichTextViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                       QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent) {
  m_mode = ViewWindowMode::Edit;
  setupUI();
}

RichTextViewWindow::~RichTextViewWindow() { setViewFullScreen(false); }

void RichTextViewWindow::setupUI() {
  setupViewer();
  setupToolBar();

  m_propagateEditorToBuffer = false;
  syncEditorFromBuffer();
  m_propagateEditorToBuffer = true;

  setupShortcuts();
}

void RichTextViewWindow::setupViewer() {
  auto *themeService = getServices().get<ThemeService>();
  const QColor bg(themeService->paletteColor(QStringLiteral("widgets#markdownviewer#bg")));

  m_adapter = new RichTextViewerAdapter(this);
  m_viewer = new RichTextViewer(m_adapter, getServices(), bg, 1.0, this);
  setCentralWidget(m_viewer);

  connect(m_adapter, &RichTextViewerAdapter::dirtyChanged, this, [this](bool p_dirty) {
    if (p_dirty && m_propagateEditorToBuffer && m_sourceAvailable) {
      onEditorContentsChanged();
    }
  });
  connect(m_adapter, &RichTextViewerAdapter::contentSynced, this, [this](int) {
    // Re-notify dirty state when an async HTML snapshot lands so auto-save/buffer
    // revision tracking always sees the newly mirrored content.
    if (m_propagateEditorToBuffer && m_sourceAvailable && m_adapter->dirtyRev() > 0) {
      onEditorContentsChanged();
    }
  });
  connect(m_adapter, &RichTextViewerAdapter::selectionStateChanged, this,
          &RichTextViewWindow::syncToolBarState);
  connect(m_adapter, &RichTextViewerAdapter::saveRequested, this, [this]() {
    if (m_sourceAvailable && canEditBuffer()) {
      save();
    }
  });
  connect(m_adapter, &RichTextViewerAdapter::linkOpenRequested, this,
          &RichTextViewWindow::handleOpenLink);
  connect(m_viewer, &WebViewer::externalLinkRequested, this,
          [this](const QUrl &p_url) { handleOpenLink(p_url.toString()); });
}

void RichTextViewWindow::setupToolBar() {
  auto *toolBar = createToolBar(this);
  addToolBar(toolBar);

  addLeftCommonToolBarActions(toolBar);

  const auto [undo, redo] = TextViewWindowHelper::addUndoRedoActions(toolBar, getServices(), this);
  m_undoAction = undo;
  m_redoAction = redo;
  connect(m_undoAction, &QAction::triggered, this,
          [this]() { m_adapter->execCommand(QStringLiteral("undo")); });
  connect(m_redoAction, &QAction::triggered, this,
          [this]() { m_adapter->execCommand(QStringLiteral("redo")); });

  toolBar->addSeparator();

  auto addFmt = [&](ViewWindowToolBarHelper2::Action p_action, const QString &p_cmd,
                    bool p_checkable = true) -> QAction * {
    auto *act =
        ViewWindowToolBarHelper2::addFormattingAction(toolBar, p_action, getServices(), this);
    if (!act) {
      return nullptr;
    }
    if (p_checkable) {
      act->setCheckable(true);
    }
    if (!p_cmd.isEmpty()) {
      connect(act, &QAction::triggered, this, [this, p_cmd]() { m_adapter->execCommand(p_cmd); });
    }
    return act;
  };

  m_headingAction = addFmt(ViewWindowToolBarHelper2::TypeHeading, QString(), false);
  if (m_headingAction) {
    connect(m_headingAction, &QAction::triggered, this, [this]() {
      const int level = m_headingAction->data().toInt();
      m_adapter->execCommand(QStringLiteral("setHeading"),
                             QJsonObject{{QStringLiteral("level"), level}});
    });
    if (auto *menu = m_headingAction->menu()) {
      for (auto *subAct : menu->actions()) {
        if (subAct->isSeparator()) {
          continue;
        }
        subAct->setCheckable(true);
        m_headingLevelActions.append(subAct);
        connect(subAct, &QAction::triggered, this, [this, subAct]() {
          const int level = subAct->data().toInt();
          m_adapter->execCommand(QStringLiteral("setHeading"),
                                 QJsonObject{{QStringLiteral("level"), level}});
        });
      }
    }
  }

  m_boldAction = addFmt(ViewWindowToolBarHelper2::TypeBold, QStringLiteral("toggleBold"));
  m_italicAction = addFmt(ViewWindowToolBarHelper2::TypeItalic, QStringLiteral("toggleItalic"));
  m_strikeAction =
      addFmt(ViewWindowToolBarHelper2::TypeStrikethrough, QStringLiteral("toggleStrike"));
  m_markAction = addFmt(ViewWindowToolBarHelper2::TypeMark, QStringLiteral("toggleHighlight"));

  toolBar->addSeparator();

  m_unorderedListAction =
      addFmt(ViewWindowToolBarHelper2::TypeUnorderedList, QStringLiteral("toggleBulletList"));
  m_orderedListAction =
      addFmt(ViewWindowToolBarHelper2::TypeOrderedList, QStringLiteral("toggleOrderedList"));
  m_todoListAction =
      addFmt(ViewWindowToolBarHelper2::TypeTodoList, QStringLiteral("toggleTaskList"));

  toolBar->addSeparator();

  m_codeAction = addFmt(ViewWindowToolBarHelper2::TypeCode, QStringLiteral("toggleCode"));
  m_codeBlockAction =
      addFmt(ViewWindowToolBarHelper2::TypeCodeBlock, QStringLiteral("toggleCodeBlock"));
  m_quoteAction = addFmt(ViewWindowToolBarHelper2::TypeQuote, QStringLiteral("toggleBlockquote"));

  m_linkAction = addFmt(ViewWindowToolBarHelper2::TypeLink, QString(), true);
  if (m_linkAction) {
    connect(m_linkAction, &QAction::triggered, this, &RichTextViewWindow::handleTypeLink);
  }

  m_tableAction = addFmt(ViewWindowToolBarHelper2::TypeTable, QString(), false);
  if (m_tableAction) {
    if (auto *btn = qobject_cast<QToolButton *>(toolBar->widgetForAction(m_tableAction))) {
      btn->setPopupMode(QToolButton::InstantPopup);
      btn->setProperty(PropertyDefs::c_toolButtonWithoutMenuIndicator, true);
      auto *popup = new TableInsertPopup(btn, toolBar);
      m_tableAction->setMenu(popup);
      connect(popup, &TableInsertPopup::tableSelected, this,
              &RichTextViewWindow::handleInsertTable);
      connect(popup, &TableInsertPopup::dialogRequested, this,
              &RichTextViewWindow::handleInsertTableDialog);
    }
    connect(m_tableAction, &QAction::triggered, this, &RichTextViewWindow::handleInsertTableDialog);
  }

  {
    const auto iconName = QStringLiteral("type_horizontal_rule_editor.svg");
    m_horizontalRuleAction = toolBar->addAction(
        ViewWindowToolBarHelper2::generateIcon(getServices(), iconName), tr("Horizontal Rule"));
    m_horizontalRuleAction->setProperty("iconName", iconName);
    connect(m_horizontalRuleAction, &QAction::triggered, this,
            [this]() { m_adapter->execCommand(QStringLiteral("setHorizontalRule")); });
  }

  addRightCommonToolBarActions(toolBar, /*p_addFindAndReplace=*/false);
  syncToolBarState();
}

bool RichTextViewWindow::canEditBuffer() const {
  const auto &buf = getBuffer();
  return buf.isValid() && !buf.isEncrypted() && !buf.isReadOnly();
}

QString RichTextViewWindow::buildThemeCss() const {
  auto *themeService = getServices().get<ThemeService>();
  if (!themeService) {
    return QString();
  }
  return themeService->fetchWebStyleSheet();
}

void RichTextViewWindow::syncEditorFromBuffer() {
  const bool oldProp = m_propagateEditorToBuffer;
  m_propagateEditorToBuffer = false;

  const auto &buf = getBuffer();
  if (!buf.isValid() || buf.isEncrypted()) {
    m_sourceAvailable = false;
    if (!m_unsupportedBanner) {
      m_unsupportedBanner = new InlineBanner(
          InlineBanner::Severity::Warning,
          tr("Encrypted rich text notes are not supported yet. Opening read-only."), this);
      addTopWidget(m_unsupportedBanner);
    }
    m_unsupportedBanner->show();
    if (m_adapter) {
      m_adapter->loadContent(QString(), false);
    }
    updateEditability();
    m_propagateEditorToBuffer = oldProp;
    return;
  }

  if (m_unsupportedBanner) {
    m_unsupportedBanner->hide();
  }

  m_sourceAvailable = true;
  const QString html = buf.decode(buf.getContentRaw());
  const bool editable = canEditBuffer();

  if (!m_viewerInitialized) {
    auto *templateService = getServices().get<HtmlTemplateService>();
    if (templateService) {
      templateService->updateRichTextEditorTemplate(buildThemeCss());
      const QUrl baseUrl = PathUtils::pathToUrl(buf.resolvedPath());
      m_viewer->setHtml(templateService->getRichTextEditorTemplate(), baseUrl);
      m_viewerInitialized = true;
    }
  }

  m_adapter->loadContent(html, editable);
  m_lastKnownRevision = buf.getRevision();
  syncToolBarState();

  m_propagateEditorToBuffer = oldProp;
}

QString RichTextViewWindow::getLatestContent() const {
  if (!m_sourceAvailable) {
    throw std::runtime_error("The rich text note source is unavailable");
  }
  if (m_adapter) {
    if (!m_adapter->isSynced()) {
      // Request an immediate flush from JS; refuse to return a stale snapshot so
      // BufferService::fetchEditorContent() fails safely and preserves dirty state.
      m_adapter->execCommand(QStringLiteral("flush"));
      throw std::runtime_error("Rich text editor content is still syncing");
    }
    return m_adapter->cachedHtml();
  }
  return getBuffer().decode(getBuffer().getContentRaw());
}

void RichTextViewWindow::setMode(ViewWindowMode p_mode) {
  Q_UNUSED(p_mode);
  m_mode = canEditBuffer() ? ViewWindowMode::Edit : ViewWindowMode::Read;
  updateEditability();
}

void RichTextViewWindow::setModified(bool p_modified) { Q_UNUSED(p_modified); }

void RichTextViewWindow::handleThemeChanged() {
  ViewWindow2::handleThemeChanged();
  if (auto *themeService = getServices().get<ThemeService>()) {
    const QColor bg(themeService->paletteColor(QStringLiteral("widgets#markdownviewer#bg")));
    if (bg.isValid() && m_viewer && m_viewer->page()) {
      m_viewer->page()->setBackgroundColor(bg);
    }
  }
  if (m_adapter) {
    m_adapter->applyThemeCss(buildThemeCss());
  }
}

void RichTextViewWindow::scrollUp() {
  if (m_adapter) {
    m_adapter->scroll(true);
  }
}

void RichTextViewWindow::scrollDown() {
  if (m_adapter) {
    m_adapter->scroll(false);
  }
}

void RichTextViewWindow::zoom(bool p_zoomIn) {
  if (!m_viewer) {
    return;
  }
  if (p_zoomIn) {
    m_viewer->zoomIn();
  } else {
    m_viewer->zoomOut();
  }
}

void RichTextViewWindow::resetZoom() {
  if (m_viewer) {
    m_viewer->restoreZoom();
  }
}

QString RichTextViewWindow::selectedText() const {
  return m_adapter ? m_adapter->selectionState().m_selectedText : QString();
}

void RichTextViewWindow::updateEditability() {
  const bool editable = m_sourceAvailable && canEditBuffer();
  if (m_adapter) {
    m_adapter->setEditable(editable);
  }
  syncToolBarState();
}

void RichTextViewWindow::syncToolBarState() {
  const bool editable = m_sourceAvailable && canEditBuffer();
  const auto &st =
      m_adapter ? m_adapter->selectionState() : RichTextViewerAdapter::SelectionState{};

  auto syncAct = [editable](QAction *p_act, bool p_checked) {
    if (!p_act) {
      return;
    }
    p_act->setEnabled(editable);
    if (p_act->isCheckable()) {
      const QSignalBlocker blocker(p_act);
      p_act->setChecked(editable && p_checked);
    }
  };

  if (m_undoAction) {
    m_undoAction->setEnabled(editable && st.m_canUndo);
  }
  if (m_redoAction) {
    m_redoAction->setEnabled(editable && st.m_canRedo);
  }

  if (m_headingAction) {
    m_headingAction->setEnabled(editable);
    for (auto *subAct : m_headingLevelActions) {
      const QSignalBlocker blocker(subAct);
      subAct->setChecked(editable && subAct->data().toInt() == st.m_headingLevel);
    }
  }

  syncAct(m_boldAction, st.m_bold);
  syncAct(m_italicAction, st.m_italic);
  syncAct(m_strikeAction, st.m_strike);
  syncAct(m_markAction, st.m_highlight);
  syncAct(m_unorderedListAction, st.m_bulletList);
  syncAct(m_orderedListAction, st.m_orderedList);
  syncAct(m_todoListAction, st.m_taskList);
  syncAct(m_codeAction, st.m_code);
  syncAct(m_codeBlockAction, st.m_codeBlock);
  syncAct(m_quoteAction, st.m_blockquote);
  syncAct(m_linkAction, st.m_link);
  if (m_tableAction) {
    m_tableAction->setEnabled(editable && !st.m_inTable);
  }
  if (m_horizontalRuleAction) {
    m_horizontalRuleAction->setEnabled(editable);
  }
}

void RichTextViewWindow::handleTypeLink() {
  if (!m_adapter || !canEditBuffer()) {
    return;
  }
  const auto &st = m_adapter->selectionState();
  LinkInsertDialog dialog(tr("Insert Link"), st.m_selectedText, st.m_linkHref, true, this);
  if (!st.m_selectedText.isEmpty() || st.m_link) {
    dialog.setUrlOnly(/*p_allowEmpty=*/st.m_link);
  }
  if (dialog.exec() != QDialog::Accepted) {
    syncToolBarState();
    return;
  }
  const QString url = dialog.getLinkUrl().trimmed();
  const QString text = dialog.getLinkText();
  if (url.isEmpty()) {
    m_adapter->execCommand(QStringLiteral("unsetLink"));
  } else {
    m_adapter->execCommand(QStringLiteral("setLink"), QJsonObject{{QStringLiteral("href"), url},
                                                                  {QStringLiteral("text"), text}});
  }
}

void RichTextViewWindow::handleInsertTable(int p_bodyRows, int p_columns) {
  if (!m_adapter || !canEditBuffer()) {
    return;
  }
  m_adapter->execCommand(QStringLiteral("insertTable"),
                         QJsonObject{{QStringLiteral("rows"), p_bodyRows + 1},
                                     {QStringLiteral("cols"), p_columns},
                                     {QStringLiteral("withHeaderRow"), true}});
}

void RichTextViewWindow::handleInsertTableDialog() {
  if (!m_adapter || !canEditBuffer()) {
    return;
  }
  TableInsertDialog dialog(tr("Insert Table"), this);
  if (dialog.exec() == QDialog::Accepted) {
    handleInsertTable(dialog.getRowCount(), dialog.getColumnCount());
  }
}

void RichTextViewWindow::handleOpenLink(const QString &p_href) {
  const QString trimmed = p_href.trimmed();
  if (trimmed.isEmpty()) {
    return;
  }
  QUrl url(trimmed);
  if (url.isRelative()) {
    const QUrl baseUrl = PathUtils::pathToUrl(getBuffer().resolvedPath());
    if (baseUrl.isValid()) {
      url = baseUrl.resolved(url);
    }
  }
  if (!url.isValid() || url.scheme().isEmpty()) {
    url = QUrl::fromUserInput(trimmed);
  }
  if (!url.isValid()) {
    return;
  }
  const QString scheme = url.scheme().toLower();
  if (scheme != QLatin1String("http") && scheme != QLatin1String("https") &&
      scheme != QLatin1String("mailto") && scheme != QLatin1String("file")) {
    return;
  }
  WidgetUtils::openUrlByDesktop(url, getServices().get<ConfigMgr2>(), this);
}
