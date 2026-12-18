#include "simplemarkdowneditor.h"

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDir>
#include <QEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QShortcut>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <vtextedit/markdowneditorconfig.h>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/markdownutils.h>
#include <vtextedit/texteditutils.h>
#include <vtextedit/theme.h>
#include <vtextedit/vtextedit.h>

#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hooknames.h>
#include <core/logging.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <gui/services/themeservice.h>
#include <utils/clipboardutils.h>
#include <utils/editorthemecache.h>
#include <utils/pathutils.h>
#include <utils/urlutils.h>
#include <utils/widgetutils.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/dialogs/tableinsertdialog.h>
#include <widgets/viewwindowtoolbarhelper2.h>

#include "markdowntable.h"

using namespace vnotex;

namespace {
MarkdownEditorConfig::ConcealmentMode
resolveConcealmentMode(ServiceLocator &p_services,
                       SimpleMarkdownEditor::SourcePolicy p_sourcePolicy) {
  if (p_sourcePolicy == SimpleMarkdownEditor::SourcePolicy::Literal) {
    return MarkdownEditorConfig::ConcealmentMode::None;
  }
  auto *configMgr = p_services.get<ConfigMgr2>();
  Q_ASSERT(configMgr);
  return configMgr->getEditorConfig().getMarkdownEditorConfig().getConcealmentMode();
}

void applyConcealmentMode(vte::MarkdownEditorConfig &p_editorConfig,
                          MarkdownEditorConfig::ConcealmentMode p_mode) {
  switch (p_mode) {
  case MarkdownEditorConfig::ConcealmentMode::None:
    p_editorConfig.m_concealRules.clear();
    break;
  case MarkdownEditorConfig::ConcealmentMode::Passive:
    p_editorConfig.m_concealRules.setPreset(vte::MarkdownConcealPreset::Passive);
    break;
  case MarkdownEditorConfig::ConcealmentMode::Moderate:
    p_editorConfig.m_concealRules.setPreset(vte::MarkdownConcealPreset::Moderate);
    break;
  case MarkdownEditorConfig::ConcealmentMode::Aggressive:
    p_editorConfig.m_concealRules.setPreset(vte::MarkdownConcealPreset::Aggressive);
    break;
  }
}

QSharedPointer<vte::MarkdownEditorConfig>
createConfig(ServiceLocator &p_services, MarkdownEditorConfig::ConcealmentMode p_concealmentMode) {
  NoteOpenTrace perf("embedded_markdown.config", true);
  auto *themeService = p_services.get<ThemeService>();
  Q_ASSERT(themeService);
  auto textConfig = QSharedPointer<vte::TextEditorConfig>::create();
  const auto themeContent = themeService->fetchTextEditorStyle();
  perf.checkpoint("theme_style_fetch_done");
  textConfig->m_theme = EditorThemeCache::themeFromContent(themeContent);
  perf.checkpoint("theme_parse_done");
  textConfig->m_syntaxTheme = themeService->getEditorHighlightTheme();
  perf.checkpoint("highlight_theme_done");
  textConfig->m_scaleFactor = WidgetUtils::calculateScaleFactor();
  perf.checkpoint("scale_factor_done");
  textConfig->m_lineNumberType = vte::VTextEditor::LineNumberType::None;
  textConfig->m_textFoldingEnabled = false;

  auto config = QSharedPointer<vte::MarkdownEditorConfig>::create(textConfig);
  config->m_inplacePreviewSources = vte::MarkdownEditorConfig::NoInplacePreview;
  applyConcealmentMode(*config, p_concealmentMode);
  return config;
}
} // namespace

SimpleMarkdownEditor::SimpleMarkdownEditor(ServiceLocator &p_services, QWidget *p_parent,
                                           SourcePolicy p_sourcePolicy)
    : vte::VMarkdownEditor(
          createConfig(p_services, resolveConcealmentMode(p_services, p_sourcePolicy)),
          QSharedPointer<vte::TextEditorParameters>::create(), p_parent),
      m_services(p_services), m_sourcePolicy(p_sourcePolicy),
      m_concealmentMode(resolveConcealmentMode(p_services, p_sourcePolicy)) {
  // The upstream editor base and configuration were constructed before this body.
  NoteOpenTrace perf("embedded_markdown.construct_body", true);
  connect(m_textEdit, &vte::VTextEdit::contextMenuEventRequested, this,
          &SimpleMarkdownEditor::handleContextMenuEvent);
  connect(m_textEdit, &vte::VTextEdit::mouseReleased, this,
          &SimpleMarkdownEditor::handleMouseReleased);
  setInplacePreviewEnabled(false);
  perf.checkpoint("preview_policy_done");
  setupToolBar();
  perf.checkpoint("toolbar_done");
  connect(getTextEdit(), &QTextEdit::textChanged, this, &SimpleMarkdownEditor::textChanged);
  connect(m_services.get<ThemeService>(), &ThemeService::themeChanged, this,
          [this]() { refreshConfig(true); });
  if (m_sourcePolicy == SourcePolicy::Concealed) {
    m_hookManager = m_services.get<HookManager>();
    if (m_hookManager) {
      const QPointer<SimpleMarkdownEditor> self(this);
      m_editorConfigHookId = m_hookManager->addAction(HookNames::ConfigEditorChanged,
                                                      [self](HookContext &, const QVariantMap &) {
                                                        if (self) {
                                                          self->handleEditorConfigChanged();
                                                        }
                                                      });
    }
  }
}

SimpleMarkdownEditor::~SimpleMarkdownEditor() {
  if (m_hookManager && m_editorConfigHookId >= 0) {
    m_hookManager->removeAction(m_editorConfigHookId);
  }
}

void SimpleMarkdownEditor::refreshConfig(bool p_refreshToolBarIcons) {
  m_concealmentMode = resolveConcealmentMode(m_services, m_sourcePolicy);
  if (m_fontPointSize > 0) {
    // setConfig() reloads theme sizes but does not reset the upstream zoom delta.
    zoom(0);
  }
  setConfig(createConfig(m_services, m_concealmentMode));
  if (m_fontPointSize > 0) {
    setFontPointSize(m_fontPointSize);
  }
  if (p_refreshToolBarIcons) {
    refreshToolBarIcons();
  }
}

void SimpleMarkdownEditor::handleEditorConfigChanged() {
  const auto mode = resolveConcealmentMode(m_services, m_sourcePolicy);
  if (mode == m_concealmentMode) {
    return;
  }
  refreshConfig(false);
}

QString SimpleMarkdownEditor::toPlainText() const { return getTextEdit()->toPlainText(); }

void SimpleMarkdownEditor::setPlainText(const QString &p_text) { setText(p_text); }

void SimpleMarkdownEditor::setFontPointSize(int p_pointSize) {
  m_fontPointSize = p_pointSize > 0 ? qMax(2, p_pointSize) : 0;
  zoom(m_fontPointSize > 0 ? zoomDelta() + m_fontPointSize - editorFontPointSize() : 0);
}

void SimpleMarkdownEditor::setDocumentContext(const QString &p_notebookId, const QString &p_baseDir,
                                              const QString &p_bufferId) {
  m_documentNotebookId = p_notebookId;
  m_documentBaseDir = p_baseDir;
  m_documentBufferId = p_bufferId;
}

void SimpleMarkdownEditor::setInsertionGuardFactory(InsertionGuardFactory p_factory) {
  m_insertionGuardFactory = std::move(p_factory);
}

void SimpleMarkdownEditor::setupToolBar() {
  NoteOpenTrace perf("embedded_markdown.toolbar", true);
  m_toolBar = new QToolBar(this);
  m_toolBar->setObjectName(QStringLiteral("simpleMarkdownToolBar"));
  m_toolBar->setMovable(false);
  m_toolBar->setFloatable(false);
  m_toolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
  m_toolBar->setIconSize(QSize(16, 16));
  m_toolBar->setContentsMargins(0, 0, 0, 0);
  m_toolBar->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

  if (auto *extension = m_toolBar->findChild<QToolButton *>(QStringLiteral("qt_toolbar_ext_button"),
                                                            Qt::FindDirectChildrenOnly)) {
    // Match the main Markdown toolbar: leave room for the narrow extension's icon.
    extension->setStyleSheet(
        QStringLiteral("#qt_toolbar_ext_button { margin: 0; padding: 0; border: none; }"));
  }

  auto *mainLayout = qobject_cast<QBoxLayout *>(layout());
  Q_ASSERT(mainLayout);
  auto *textLayout = new QHBoxLayout;
  textLayout->setContentsMargins(0, 0, 0, 0);
  textLayout->setSpacing(0);
  while (auto *item = mainLayout->takeAt(0)) {
    textLayout->addItem(item);
  }
  mainLayout->setDirection(QBoxLayout::TopToBottom);
  mainLayout->addWidget(m_toolBar);
  mainLayout->addLayout(textLayout, 1);

  const auto addAction = [this](const QString &p_text, const QString &p_icon) {
    auto *action = m_toolBar->addAction(p_text);
    action->setProperty("iconName", p_icon);
    return action;
  };
  using Helper = ViewWindowToolBarHelper2;
  const auto addTypeAction = [this](Helper::Action p_action, vte::TypeAction p_type,
                                    const QVariant &p_data = QVariant()) {
    auto *action = Helper::addFormattingAction(m_toolBar, p_action, m_services, this);
    connect(action, &QAction::triggered, this, [this, p_type, p_data]() {
      if (isEnabled() && !isReadOnly()) {
        getTextEdit()->setFocus();
        handleTypeAction(p_type, p_data);
      }
    });
    return action;
  };

  auto *undo = addAction(QObject::tr("Undo"), QStringLiteral("undo_editor.svg"));
  auto *redo = addAction(QObject::tr("Redo"), QStringLiteral("redo_editor.svg"));
  undo->setEnabled(document()->isUndoAvailable());
  redo->setEnabled(document()->isRedoAvailable());
  connect(getTextEdit(), &QTextEdit::undoAvailable, undo, &QAction::setEnabled);
  connect(getTextEdit(), &QTextEdit::redoAvailable, redo, &QAction::setEnabled);
  connect(undo, &QAction::triggered, this, [this]() {
    if (isEnabled() && !isReadOnly()) {
      getTextEdit()->setFocus();
      getTextEdit()->undo();
    }
  });
  connect(redo, &QAction::triggered, this, [this]() {
    if (isEnabled() && !isReadOnly()) {
      getTextEdit()->setFocus();
      getTextEdit()->redo();
    }
  });
  m_toolBar->addSeparator();
  perf.checkpoint("layout_and_undo_done");

  auto *heading = addTypeAction(Helper::TypeHeading, vte::TypeAction::TypeHeading, 1);
  connect(heading->menu(), &QMenu::triggered, this, [this](QAction *p_action) {
    if (isEnabled() && !isReadOnly()) {
      getTextEdit()->setFocus();
      handleTypeAction(vte::TypeAction::TypeHeading, p_action->data().toInt());
    }
  });
  addTypeAction(Helper::TypeBold, vte::TypeAction::TypeBold);
  addTypeAction(Helper::TypeItalic, vte::TypeAction::TypeItalic);
  addTypeAction(Helper::TypeStrikethrough, vte::TypeAction::TypeStrikethrough);
  addTypeAction(Helper::TypeMark, vte::TypeAction::TypeMark);
  m_toolBar->addSeparator();
  addTypeAction(Helper::TypeUnorderedList, vte::TypeAction::TypeUnorderedList);
  addTypeAction(Helper::TypeOrderedList, vte::TypeAction::TypeOrderedList);
  addTypeAction(Helper::TypeTodoList, vte::TypeAction::TypeTodoList, false);
  addTypeAction(Helper::TypeCheckedTodoList, vte::TypeAction::TypeTodoList, true);
  m_toolBar->addSeparator();
  addTypeAction(Helper::TypeCode, vte::TypeAction::TypeCode);
  addTypeAction(Helper::TypeCodeBlock, vte::TypeAction::TypeCodeBlock);
  addTypeAction(Helper::TypeQuote, vte::TypeAction::TypeQuote);
  connect(Helper::addFormattingAction(m_toolBar, Helper::TypeLink, m_services, this),
          &QAction::triggered, this, &SimpleMarkdownEditor::typeLink);
  connect(Helper::addFormattingAction(m_toolBar, Helper::TypeTable, m_services, this),
          &QAction::triggered, this, &SimpleMarkdownEditor::typeTable);
  m_formattingShortcuts = findChildren<QShortcut *>(QString(), Qt::FindDirectChildrenOnly);
  perf.checkpoint("formatting_actions_done");

  for (auto *button : m_toolBar->findChildren<QToolButton *>()) {
    button->setFocusPolicy(Qt::NoFocus);
  }
  m_toolBar->setVisible(!isReadOnly());
  m_toolBar->setEnabled(!isReadOnly());
  for (auto *shortcut : m_formattingShortcuts) {
    shortcut->setEnabled(!isReadOnly());
  }
  perf.checkpoint("toolbar_policy_done");
  refreshToolBarIcons();
}

void SimpleMarkdownEditor::refreshToolBarIcons() {
  for (auto *action : m_toolBar->actions()) {
    const auto icon = action->property("iconName").toString();
    if (!icon.isEmpty()) {
      action->setIcon(ViewWindowToolBarHelper2::generateIcon(m_services, icon));
    }
  }
}

bool SimpleMarkdownEditor::eventFilter(QObject *p_object, QEvent *p_event) {
  if (p_object == getTextEdit() && p_event->type() == QEvent::ReadOnlyChange && m_toolBar) {
    m_toolBar->setVisible(!isReadOnly());
    m_toolBar->setEnabled(!isReadOnly());
    for (auto *shortcut : m_formattingShortcuts) {
      shortcut->setEnabled(!isReadOnly());
    }
  } else if (p_object == m_textEdit->viewport()) {
    switch (p_event->type()) {
    case QEvent::MouseButtonPress: {
      const auto *event = static_cast<QMouseEvent *>(p_event);
      m_linkPressActive = event->button() == Qt::LeftButton;
      m_linkSelectionDrag = false;
      if (m_linkPressActive) {
        m_linkPressPosition = event->pos();
      }
      break;
    }
    case QEvent::MouseMove:
      if (m_linkPressActive &&
          (static_cast<QMouseEvent *>(p_event)->pos() - m_linkPressPosition).manhattanLength() >
              QApplication::startDragDistance()) {
        m_linkSelectionDrag = true;
      }
      break;
    case QEvent::MouseButtonDblClick:
    case QEvent::Hide:
      m_linkPressActive = false;
      m_linkSelectionDrag = false;
      break;
    default:
      break;
    }
  }
  return vte::VMarkdownEditor::eventFilter(p_object, p_event);
}

void SimpleMarkdownEditor::handleContextMenuEvent(QContextMenuEvent *p_event, bool *p_handled,
                                                  QScopedPointer<QMenu> *p_menu) {
  *p_handled = true;
  p_menu->reset(m_textEdit->createStandardContextMenu(p_event->pos()));
  auto *menu = p_menu->data();

  const auto actions = menu->actions();
  QAction *firstAct = actions.isEmpty() ? nullptr : actions.first();
  prependLinkMenuAt(menu, firstAct, p_event->pos());

  appendSpellCheckMenu(p_event, menu);
}

bool SimpleMarkdownEditor::prependLinkMenuAt(QMenu *p_menu, QAction *p_before,
                                             const QPoint &p_viewportPos,
                                             std::function<bool()> p_guard) {
  if (!p_menu || m_textEdit->hasSelection()) {
    return false;
  }
  const auto cursor = m_textEdit->cursorForPosition(p_viewportPos);
  return prependLinkMenu(p_menu, p_before, cursor.position(), std::move(p_guard));
}

void SimpleMarkdownEditor::handleMouseReleased(QMouseEvent *p_event) {
  // VTextEdit emits after QTextEdit handles the release, so its final selection wins.
  const bool click =
      m_linkPressActive && !m_linkSelectionDrag &&
      (p_event->pos() - m_linkPressPosition).manhattanLength() <= QApplication::startDragDistance();
  m_linkPressActive = false;
  m_linkSelectionDrag = false;
  if (p_event->button() != Qt::LeftButton || !p_event->modifiers().testFlag(Qt::ControlModifier) ||
      !click || m_textEdit->textCursor().hasSelection()) {
    return;
  }

  const auto cursor = m_textEdit->cursorForPosition(p_event->pos());
  const QString linkUrl = resolveLinkUrlAt(cursor.position());
  if (linkUrl.isEmpty()) {
    return;
  }

  emit linkActivated(linkUrl, LinkActivationType::CtrlClick);
  p_event->accept();
}

bool SimpleMarkdownEditor::prependLinkMenu(QMenu *p_menu, QAction *p_before, int p_cursorPos,
                                           std::function<bool()> p_guard) {
  const QString linkUrl = resolveLinkUrlAt(p_cursorPos);
  if (linkUrl.isEmpty()) {
    return false;
  }

  const QString storedNotebookId = m_documentNotebookId;
  const QString storedBaseDir = resolveBaseDir();
  const QString storedBufferId = m_documentBufferId;
  const int storedRevision = document()->revision();
  const auto isValid = [this, storedNotebookId, storedBaseDir, storedBufferId, storedRevision,
                        guard = std::move(p_guard)]() {
    if (guard && !guard()) {
      return false;
    }
    return document()->revision() == storedRevision && m_documentNotebookId == storedNotebookId &&
           m_documentBufferId == storedBufferId && resolveBaseDir() == storedBaseDir;
  };

  auto *openAct = new QAction(tr("Open Link"), p_menu);
  connect(openAct, &QAction::triggered, this, [this, linkUrl, isValid]() {
    if (!isValid()) {
      return;
    }
    emit linkActivated(linkUrl, LinkActivationType::ContextMenu);
  });
  p_menu->insertAction(p_before, openAct);

  auto *copyAct = new QAction(tr("Copy Link"), p_menu);
  connect(copyAct, &QAction::triggered, this, [this, linkUrl, isValid]() {
    if (!isValid()) {
      return;
    }
    const QString resolved = resolveLinkUrl(linkUrl);
    if (!resolved.isEmpty()) {
      ClipboardUtils::setLinkToClipboard(resolved);
    } else {
      ClipboardUtils::setTextToClipboard(linkUrl);
    }
  });
  p_menu->insertAction(p_before, copyAct);

  if (p_before) {
    p_menu->insertSeparator(p_before);
  }

  return true;
}

QString SimpleMarkdownEditor::resolveLinkUrlAt(int p_cursorPos) const {
  for (const auto &link : getHighlighter()->getLinks()) {
    if (link.m_region.contains(p_cursorPos)) {
      return link.m_destination;
    }
  }
  return QString();
}

QString SimpleMarkdownEditor::resolveBaseDir() const {
  if (!m_documentBufferId.isEmpty()) {
    if (auto *bufferSvc = m_services.get<BufferService>()) {
      const Buffer2 buffer = bufferSvc->getBufferHandle(m_documentBufferId);
      if (buffer.isValid()) {
        return buffer.getResourceBasePath();
      }
    }
  }
  if (!m_documentBaseDir.isEmpty()) {
    return m_documentBaseDir;
  }
  return getBasePath();
}

QString SimpleMarkdownEditor::resolveLinkUrl(const QString &p_linkText) const {
  if (p_linkText.isEmpty() || p_linkText.startsWith(QLatin1Char('#'))) {
    return p_linkText;
  }
  const auto fragment = vnotex::splitUrlFragment(p_linkText);
  const auto withFragment = [&fragment](QUrl p_url) {
    if (!fragment.fragment.isEmpty()) {
      p_url.setFragment(fragment.fragment, QUrl::DecodedMode);
    }
    return QString::fromUtf8(p_url.toEncoded());
  };

  if (fragment.path.startsWith(QLatin1String(":/"))) {
    return withFragment(PathUtils::pathToUrl(fragment.path));
  }

  const QUrl url(fragment.path);
  if (url.isLocalFile()) {
    return withFragment(url);
  }
  if (QDir::isAbsolutePath(fragment.path)) {
    const QString rawPath = QDir::cleanPath(fragment.path);
    if (QFileInfo::exists(rawPath)) {
      return withFragment(QUrl::fromLocalFile(rawPath));
    }
    const QString decodedPath = QDir::cleanPath(QUrl::fromPercentEncoding(fragment.path.toUtf8()));
    return withFragment(QUrl::fromLocalFile(decodedPath));
  }
  if (!url.isRelative()) {
    return withFragment(url);
  }

  const QString baseDir = resolveBaseDir();
  if (baseDir.isEmpty()) {
    return {};
  }

  const QString path = vte::MarkdownUtils::linkUrlToPath(baseDir, fragment.path);
  if (QDir::isAbsolutePath(path)) {
    return withFragment(QUrl::fromLocalFile(path));
  }
  const QString decodedRelative = QUrl::fromPercentEncoding(fragment.path.toUtf8());
  return withFragment(
      QUrl::fromLocalFile(QDir::cleanPath(QDir(baseDir).filePath(decodedRelative))));
}

void SimpleMarkdownEditor::typeLink() {
  if (!isEnabled() || isReadOnly()) {
    return;
  }
  QString text;
  const auto &selection = getTextEdit()->getSelection();
  if (selection.isValid()) {
    auto cursor = getTextEdit()->textCursor();
    cursor.setPosition(selection.start());
    cursor.setPosition(selection.end(), QTextCursor::KeepAnchor);
    text = vte::TextEditUtils::getSelectedText(cursor).trimmed();
    if (text.contains(QLatin1Char('\n'))) {
      text.clear();
    }
  }
  // Keep modal inputs outside the host view's document-wide shortcut routing.
  ServiceLocator *services = &m_services;
  const QString storedNotebookId = m_documentNotebookId;
  const QString storedBaseDir = m_documentBaseDir;
  const QString bufferId = m_documentBufferId;
  Buffer2 bufferSnapshot;
  if (!bufferId.isEmpty()) {
    if (auto *bufferSvc = services->get<BufferService>()) {
      bufferSnapshot = bufferSvc->getBufferHandle(bufferId);
    }
  }
  const NodeIdentifier nodeId =
      bufferSnapshot.isValid() ? bufferSnapshot.nodeId() : NodeIdentifier();
  const QString notebookId =
      bufferSnapshot.isValid() ? bufferSnapshot.nodeId().notebookId : storedNotebookId;
  const QString baseDir =
      bufferSnapshot.isValid() ? bufferSnapshot.getResourceBasePath() : storedBaseDir;
  bool prependDot = false;
  if (auto *configMgr = services->get<ConfigMgr2>()) {
    prependDot =
        configMgr->getEditorConfig().getMarkdownEditorConfig().getPrependDotInRelativeLink();
  }
  const auto insertionGuard =
      m_insertionGuardFactory ? m_insertionGuardFactory() : std::function<bool()>();
  LinkInsertDialog dialog(QObject::tr("Link"), text, QString(), false, nullptr);
  dialog.setLocationSearchContext(services, notebookId, baseDir, prependDot, bufferId);
  QVector<LocationCreatedResource> createdResources;
  dialog.setResourceCreatedCallback([&createdResources](const LocationCreatedResource &p_resource) {
    createdResources.append(p_resource);
  });
  const QPointer<SimpleMarkdownEditor> guard(this);
  connect(this, &QObject::destroyed, &dialog, &QDialog::reject);
  bool contextChanged = false;
  const int result = dialog.exec();
  if (guard) {
    contextChanged = m_documentNotebookId != storedNotebookId ||
                     m_documentBaseDir != storedBaseDir || m_documentBufferId != bufferId;
    if (!contextChanged && !bufferId.isEmpty() && bufferSnapshot.isValid()) {
      auto *bufferSvc = services->get<BufferService>();
      const Buffer2 currentBuffer = bufferSvc ? bufferSvc->getBufferHandle(bufferId) : Buffer2();
      contextChanged = !currentBuffer.isValid() || currentBuffer.nodeId() != nodeId ||
                       currentBuffer.getResourceBasePath() != baseDir;
    }
  }
  if (result != QDialog::Accepted || !guard || !isEnabled() || isReadOnly() || contextChanged ||
      (insertionGuard && !insertionGuard())) {
    for (const auto &resource : createdResources) {
      LocationInputSearchController::rollbackCreatedResource(services, resource, bufferSnapshot);
    }
    return;
  }
  const QString beforeText = toPlainText();
  getTextEdit()->setFocus();
  handleTypeAction(vte::TypeAction::TypeLink,
                   QStringList{dialog.getLinkText(), dialog.getLinkUrl()});
  if (!guard || toPlainText() == beforeText) {
    for (const auto &resource : createdResources) {
      LocationInputSearchController::rollbackCreatedResource(services, resource, bufferSnapshot);
    }
  } else if (!createdResources.isEmpty()) {
    emit createdLinkInserted(bufferId, createdResources.constLast().openTarget());
  }
}

void SimpleMarkdownEditor::typeTable() {
  if (!isEnabled() || isReadOnly()) {
    return;
  }
  const auto insertionGuard =
      m_insertionGuardFactory ? m_insertionGuardFactory() : std::function<bool()>();
  TableInsertDialog dialog(QObject::tr("Table"), nullptr);
  const QPointer<SimpleMarkdownEditor> guard(this);
  connect(this, &QObject::destroyed, &dialog, &QDialog::reject);
  if (dialog.exec() != QDialog::Accepted || !guard || !isEnabled() || isReadOnly() ||
      (insertionGuard && !insertionGuard())) {
    return;
  }
  getTextEdit()->setFocus();
  auto cursor = getTextEdit()->textCursor();
  cursor.beginEditBlock();
  if (cursor.hasSelection()) {
    cursor.setPosition(cursor.selectionEnd());
  }
  const auto blockText = cursor.block().text().trimmed();
  if (!cursor.atBlockEnd() ||
      (!cursor.atBlockStart() && !blockText.isEmpty() && blockText != QLatin1String(">"))) {
    const auto indentation = vte::TextEditUtils::fetchIndentationSpaces(cursor.block());
    vte::TextEditUtils::insertBlock(cursor, false);
    cursor.insertText(indentation);
  }
  getTextEdit()->setTextCursor(cursor);
  MarkdownTable table(getTextEdit(), dialog.getRowCount(), dialog.getColumnCount(),
                      dialog.getAlignment());
  table.write();
  cursor.endEditBlock();
}
