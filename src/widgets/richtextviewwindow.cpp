#include "richtextviewwindow.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QDir>
#include <QDropEvent>
#include <QFileInfo>
#include <QFontDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPainter>
#include <QPointer>
#include <QPrinter>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTextLayout>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <stdexcept>

#include <m3/qt/editor.h>
#include <vtextedit/textblockdata.h>
#include <vtextedit/theme.h>
#include <vtextedit/vtextedit.h>

#include "dialogs/addtodotasksdialog.h"
#include "promoteattachmenthelper.h"
#include <QJsonObject>
#include <controllers/attachmentcontroller.h>
#include <controllers/locationinputsearchcontroller.h>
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
#include <utils/fileoutlineextractor.h>
#include <utils/fileutils2.h>
#include <utils/headingslugger.h>
#include <utils/pathutils.h>

#include "dialogs/imageinsertdialog.h"
#include "dialogs/linkinsertdialog.h"
#include "dialogs/selectdialog.h"
#include "dialogs/tableinsertdialog.h"
#include "editors/editorstatusbarbinder.h"
#include "editors/linkinsertutils.h"
#include "editors/richtexteditor.h"
#include "imageviewer.h"
#include "outlinepopup.h"
#include "outlineprovider.h"
#include "presentationtoolbareffect.h"
#include "propertydefs.h"
#include "tableinsertpopup.h"
#include "textviewwindowhelper.h"
#include "viewwindowtoolbarhelper2.h"

using namespace vnotex;

namespace {
QPair<QString, QString> getSelectDialogShortcutColors(ServiceLocator &p_services) {
  auto *themeService = p_services.get<ThemeService>();
  if (!themeService) {
    return {};
  }
  return qMakePair(
      themeService->paletteColor(QStringLiteral("widgets#quickselector#item_icon#fg")),
      themeService->paletteColor(QStringLiteral("widgets#quickselector#item_icon#border")));
}

RichTextViewWindowController::MimeSnapshot snapshotMimeData(const QMimeData *p_source) {
  RichTextViewWindowController::MimeSnapshot snap;
  if (!p_source) {
    return snap;
  }
  snap.urls = p_source->urls();
  snap.hasHtml = p_source->hasHtml();
  if (snap.hasHtml) {
    snap.html = p_source->html();
  }
  snap.hasText = p_source->hasText();
  if (snap.hasText) {
    snap.text = p_source->text();
  }
  snap.hasImage = p_source->hasImage();
  if (snap.hasImage) {
    snap.image = qvariant_cast<QImage>(p_source->imageData());
  }
  return snap;
}

bool isSingleLine(const QString &p_text) {
  return !p_text.isEmpty() && !p_text.contains(QLatin1Char('\n')) &&
         !p_text.contains(QLatin1Char('\r')) && !p_text.contains(QChar(0x2029));
}

bool looksLikeLinkUrl(const QString &p_text) {
  static const QRegularExpression urlReg(QStringLiteral("[\\.\\\\/]"));
  return p_text.contains(urlReg) && QUrl::fromUserInput(p_text).isValid();
}

bool rollbackLocationResources(ServiceLocator *p_services,
                               const RichTextViewWindowController::InsertionIdentity &p_op,
                               const QVector<LocationCreatedResource> &p_resources) {
  bool allOk = true;
  for (const auto &resource : p_resources) {
    bool ok = false;
    if (resource.kind == LocationCreatedResource::Kind::Attachment) {
      ok = RichTextViewWindowController::rollbackAttachmentIfCurrent(p_services, p_op,
                                                                     resource.relativePath);
    } else {
      ok = LocationInputSearchController::rollbackCreatedResource(p_services, resource,
                                                                  p_op.bufferSnapshot);
    }
    if (!ok) {
      allOk = false;
    }
  }
  return allOk;
}

// Wire RichTextViewWindowController::readImageData() to ImageInsertDialog::imageSourceRequested().
void wireRichTextImageAcquisition(const QPointer<RichTextViewWindow> &p_viewGuard,
                                  const QPointer<ImageInsertDialog> &p_dialog,
                                  const RichTextViewWindowController::InsertionIdentity &p_op,
                                  const std::function<bool()> &p_isCurrent,
                                  const std::function<void(const QString &)> &p_reportError) {
  QObject::connect(
      p_dialog, &ImageInsertDialog::imageSourceRequested, p_dialog,
      [p_viewGuard, p_dialog, p_op, p_isCurrent, p_reportError](const QString &p_source) {
        if (!p_viewGuard || !p_dialog || !p_isCurrent()) {
          return;
        }
        const quint64 revision = p_dialog->getImageSourceRevision();
        const QString source(p_source);
        QByteArray bytes;
        QString error;
        const bool ok = RichTextViewWindowController::readImageData(source, bytes, nullptr, &error);
        if (!p_viewGuard || !p_dialog || !p_isCurrent() ||
            revision != p_dialog->getImageSourceRevision() || p_dialog->getImagePath() != source) {
          return;
        }
        if (ok) {
          p_dialog->setSourceImageData(bytes);
        } else {
          p_dialog->setImage(QImage());
          if (!error.isEmpty() && p_reportError) {
            p_reportError(error);
          }
        }
      });
}

QStringList
headingAnchors(const QVector<RichTextViewWindowController::OutlineHeading> &p_headings) {
  HeadingSlugger slugger;
  QStringList anchors;
  anchors.reserve(p_headings.size());
  for (const auto &heading : p_headings) {
    const auto slug = heading.name.isEmpty() ? QString() : slugger.slug(heading.name);
    anchors.append(slug.isEmpty() ? heading.name : slug);
  }
  return anchors;
}

QVector<FileOutlineItem>
extractLiveOutlineItems(const QVector<RichTextViewWindowController::OutlineHeading> &p_headings) {
  const QStringList anchors = headingAnchors(p_headings);
  QVector<FileOutlineItem> items;
  items.reserve(p_headings.size());
  for (int i = 0; i < p_headings.size(); ++i) {
    const QString &anchor = anchors.at(i);
    if (anchor.isEmpty()) {
      continue;
    }
    FileOutlineItem item;
    item.title = p_headings.at(i).name;
    item.anchor = anchor;
    item.level = p_headings.at(i).level;
    items.append(std::move(item));
  }
  return items;
}
} // namespace

RichTextViewWindow::RichTextViewWindow(ServiceLocator &p_services, const Buffer2 &p_buffer,
                                       QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent) {
  m_controller = new RichTextViewWindowController(p_services, this);
  connect(m_controller, &RichTextViewWindowController::statusMessage, this,
          &RichTextViewWindow::showMessage);
  m_mode = ViewWindowMode::Edit;
  setupUI();
}

RichTextViewWindow::~RichTextViewWindow() {
  closeImage();
  setViewFullScreen(false);
}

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
  m_editor->installEventFilter(this);
  if (m_editor->getTextEdit() && m_editor->getTextEdit()->viewport()) {
    m_editor->getTextEdit()->viewport()->installEventFilter(this);
  }

  m_editor->setApplySnippetShortcut(editorConfig.getShortcut(EditorConfig::Shortcut::ApplySnippet));
  updateEditorFromConfig();
  if (auto *shortcut =
          WidgetUtils::createShortcut(editorConfig.getShortcut(EditorConfig::Shortcut::AltPaste),
                                      m_editor->getTextEdit(), Qt::WidgetShortcut)) {
    connect(shortcut, &QShortcut::activated, this, [this]() { pastePlainText(m_operationEpoch); });
  }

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

  const auto fontsIcon = QStringLiteral("textbox_editor.svg");
  m_fontsAction = toolBar->addAction(
      ViewWindowToolBarHelper2::generateIcon(getServices(), fontsIcon), tr("Fonts"));
  m_fontsAction->setProperty("iconName", fontsIcon);
  connect(m_fontsAction, &QAction::triggered, this, &RichTextViewWindow::handleFonts);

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
    if (st.m_inlineCode || st.m_inCodeBlock) {
      return;
    }
    m_editor->setBackgroundColor(st.m_backgroundColor.isValid() ? QColor() : QColor(255, 243, 160));
  });

  auto addColorAction = [this, toolBar](const QString &p_label, const QString &p_icon,
                                        bool p_background) {
    auto *action =
        toolBar->addAction(ViewWindowToolBarHelper2::generateIcon(getServices(), p_icon), p_label);
    action->setProperty("iconName", p_icon);
    action->setMenu(m3::qt::createColorMenu(
        toolBar, p_background ? tr("Clear background color") : tr("Clear text color"),
        [this, p_background]() {
          m_colorMenuEpoch = m_operationEpoch;
          const auto format = m_editor->getTextEdit()->currentCharFormat();
          const auto brush = p_background ? format.background() : format.foreground();
          return brush.style() == Qt::NoBrush ? QColor() : brush.color();
        },
        [this, p_background](const QColor &p_color) {
          const auto st = m_editor ? m_editor->formatState() : vte::RichTextFormatState();
          if (m_colorMenuEpoch != m_operationEpoch || !canFormatText() || st.m_inCodeBlock ||
              (p_background && st.m_inlineCode)) {
            return;
          }
          const QPointer<RichTextEditor> editor(m_editor);
          if (p_background) {
            editor->setBackgroundColor(p_color);
          } else {
            editor->setTextColor(p_color);
          }
          if (editor && editor->window()->isActiveWindow()) {
            editor->getTextEdit()->setFocus();
          }
        }));
    if (auto *button = qobject_cast<QToolButton *>(toolBar->widgetForAction(action))) {
      button->setPopupMode(QToolButton::InstantPopup);
      button->setProperty(PropertyDefs::c_toolButtonWithoutMenuIndicator, true);
      const auto shortcut =
          p_background ? EditorConfig::TypeBackgroundColor : EditorConfig::TypeTextColor;
      const auto &config = getServices().get<ConfigMgr2>()->getEditorConfig();
      ViewWindowToolBarHelper2::addButtonShortcut(button, config.getShortcut(shortcut), this);
    }
    return action;
  };
  m_textColorAction =
      addColorAction(tr("Text Color"), QStringLiteral("text_color_editor.svg"), false);
  m_backgroundColorAction =
      addColorAction(tr("Background Color"), QStringLiteral("fill_color_editor.svg"), true);

  const auto clearIcon = QStringLiteral("type_clear_formatting_editor.svg");
  m_clearFormattingAction = toolBar->addAction(
      ViewWindowToolBarHelper2::generateIcon(getServices(), clearIcon), tr("Clear Format"));
  m_clearFormattingAction->setProperty("iconName", clearIcon);
  connect(m_clearFormattingAction, &QAction::triggered, this, [this]() {
    if (canFormatText()) {
      m_editor->clearFormatting();
    }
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
  if (auto *buffers = getServices().get<BufferService>()) {
    connect(buffers->asQObject(), SIGNAL(bufferContentSynced(QString)), this,
            SLOT(onBufferContentSynced(QString)));
  }
  connect(m_editor, &vte::VRichTextEditor::focusIn, this, [this]() { emit focused(this); });

  connect(m_editor, &vte::VRichTextEditor::focusIn, this,
          &RichTextViewWindow::scheduleSectionNumbers);
  connect(m_editor->document(), &QTextDocument::undoCommandAdded, this,
          [this]() { m_sectionNumbersUndone = false; });
  connect(m_editor->getTextEdit(), &vte::VTextEdit::contextMenuEventRequested, this,
          [this](QContextMenuEvent *p_event, bool *p_handled, QScopedPointer<QMenu> *p_menu) {
            if (m_imageViewer) {
              if (p_handled) {
                *p_handled = true;
              }
              if (p_menu) {
                p_menu->reset();
              }
              return;
            }
            if (p_menu && *p_menu) {
              addHeadingLinkAction(p_event, p_menu->data());
              addPastePlainTextAction(p_menu->data());
              addPromoteAttachmentAction(p_menu->data());
            }
          });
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
              if (!m_applyingSectionNumbers && !m_applyingOutlineSourceEdit) {
                if (m_editor->document()->isRedoAvailable()) {
                  // Leave undo/redo intact until the user starts a new edit.
                  m_sectionNumbersUndone = true;
                }
                scheduleSectionNumbers();
              }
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
  attachTextEditPositionHistory(m_editor->getTextEdit());

  connect(m_editor, &vte::VRichTextEditor::formatStateChanged, this,
          &RichTextViewWindow::syncToolBarState);
  connect(m_editor, &vte::VRichTextEditor::linkActivated, this,
          [this](const QString &p_href) { handleLinkActivated(p_href, false); });
  connect(m_editor, &vte::VRichTextEditor::linkHovered, this, [this](const QString &p_href) {
    if (p_href.isEmpty()) {
      showMessage(QString());
      return;
    }
    const QString basePath = getBuffer().isValid() ? getBuffer().getResourceBasePath() : QString();
    showMessage(RichTextViewWindowController::formatLinkHoverText(p_href, basePath));
  });
  connect(m_editor, &RichTextEditor::openLinkFromContextMenuRequested, this,
          [this](const QString &p_href) { handleLinkActivated(p_href, true); });
  connect(m_editor, &RichTextEditor::copyLinkRequested, this, [this](const QString &p_href) {
    if (p_href.isEmpty()) {
      return;
    }
    const QString basePath = getBuffer().isValid() ? getBuffer().getResourceBasePath() : QString();
    const auto resolved = RichTextViewWindowController::resolveLink(p_href, basePath);
    if (resolved.action == RichTextViewWindowController::LinkAction::OpenInternalFile) {
      QUrl fileUrl = QUrl::fromLocalFile(resolved.targetPath);
      if (!resolved.fragment.isEmpty()) {
        fileUrl.setFragment(resolved.fragment);
      }
      ClipboardUtils::setLinkToClipboard(fileUrl.toString(QUrl::FullyEncoded));
    } else if (resolved.action == RichTextViewWindowController::LinkAction::OpenExternalUrl) {
      ClipboardUtils::setLinkToClipboard(resolved.externalUrl.toString(QUrl::FullyEncoded));
    } else {
      ClipboardUtils::setTextToClipboard(
          RichTextViewWindowController::formatLinkHoverText(p_href, basePath));
    }
  });
  connect(m_editor, &RichTextEditor::viewImageRequested, this, &RichTextViewWindow::showImage);
  connect(m_editor, &vte::VRichTextEditor::imageActivated, this, &RichTextViewWindow::showImage);
  connect(m_editor, &RichTextEditor::copyImageAddressRequested, this, [this](const QString &p_src) {
    if (p_src.isEmpty()) {
      return;
    }
    QUrl url(p_src);
    if (url.isRelative() && url.authority().isEmpty() && !p_src.startsWith(QLatin1Char('#'))) {
      const QString base = getBuffer().isValid() ? getBuffer().getResourceBasePath() : QString();
      if (!base.isEmpty()) {
        url = QUrl::fromLocalFile(base + QLatin1Char('/')).resolved(url);
      }
    }
    ClipboardUtils::setLinkToClipboard(url.toString(QUrl::FullyEncoded));
  });
  connect(m_editor, &RichTextEditor::editLinkRequested, this, &RichTextViewWindow::handleTypeLink);
  connect(m_editor, &RichTextEditor::applySnippetRequested, this,
          QOverload<>::of(&RichTextViewWindow::applySnippet));
  connect(m_editor, &vte::VRichTextEditor::canInsertFromMimeDataRequested, this,
          &RichTextViewWindow::handleCanInsertFromMimeData);
  connect(m_editor, &vte::VRichTextEditor::insertFromMimeDataRequested, this,
          &RichTextViewWindow::handleInsertFromMimeData);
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
  closeImage();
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
  m_sectionNumbersUndone = false;
  scheduleSectionNumbers();
}

void RichTextViewWindow::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  ViewWindow2::handleNodeRetargeted(p_newNodeId);
  ++m_operationEpoch;
  rebindResourceLoader();
}

bool RichTextViewWindow::canFormatText() const {
  return m_sourceAvailable && m_editor && !m_editor->isReadOnly() && getBuffer().isValid() &&
         !getBuffer().isReadOnly();
}

void RichTextViewWindow::syncToolBarState() {
  if (!m_editor) {
    return;
  }
  const bool editable = canFormatText();
  const auto st = m_editor->formatState();

  const bool canInlineStyle = editable && !st.m_inCodeBlock;
  auto setAction = [](QAction *p_act, bool p_enabled, bool p_checked = false) {
    if (!p_act) {
      return;
    }
    const QSignalBlocker blocker(p_act);
    p_act->setEnabled(p_enabled);
    if (p_act->isCheckable()) {
      p_act->setChecked(p_enabled && p_checked);
    }
  };

  setAction(m_headingAction, canInlineStyle);
  for (QAction *sub : m_headingLevelActions) {
    const QSignalBlocker blocker(sub);
    sub->setEnabled(canInlineStyle);
    sub->setChecked(canInlineStyle && sub->data().toInt() == st.m_headingLevel);
  }

  m_fontsAction->setEnabled(canInlineStyle);
  setAction(m_boldAction, canInlineStyle, st.m_bold);
  setAction(m_italicAction, canInlineStyle, st.m_italic);
  setAction(m_underlineAction, canInlineStyle, st.m_underline);
  setAction(m_strikeAction, canInlineStyle, st.m_strikethrough);
  if (m_markAction) {
    const QSignalBlocker blocker(m_markAction);
    const bool markEnabled = canInlineStyle && !st.m_inlineCode;
    m_markAction->setEnabled(markEnabled);
    m_markAction->setChecked(markEnabled && st.m_backgroundColor.isValid());
  }
  if (m_textColorAction) {
    m_textColorAction->setEnabled(canInlineStyle);
  }
  if (m_backgroundColorAction) {
    m_backgroundColorAction->setEnabled(canInlineStyle && !st.m_inlineCode);
  }
  m_clearFormattingAction->setEnabled(editable);
  const bool isTask = st.m_taskList || st.m_checkedTaskList;
  setAction(m_unorderedListAction, editable,
            !isTask && st.m_listStyle == QTextListFormat::ListDisc);
  setAction(m_orderedListAction, editable,
            !isTask && st.m_listStyle == QTextListFormat::ListDecimal);
  setAction(m_taskListAction, editable, st.m_taskList);
  setAction(m_checkedTaskListAction, editable, st.m_checkedTaskList);
  setAction(m_quoteAction, editable, st.m_inBlockquote);
  setAction(m_codeAction, canInlineStyle, st.m_inlineCode);
  setAction(m_codeBlockAction, editable, st.m_inCodeBlock);
  setAction(m_linkAction, editable, !st.m_linkHref.isEmpty());
  setAction(m_imageAction, editable);
  setAction(m_tableAction, editable);
  setAction(m_horizontalRuleAction, editable);
}

void RichTextViewWindow::handleFonts() {
  if (!canFormatText() || m_editor->formatState().m_inCodeBlock ||
      QApplication::activeModalWidget()) {
    return;
  }

  auto *edit = m_editor->getTextEdit();
  edit->setFocus();
  auto *dialog = new QFontDialog(this);
  dialog->setOption(QFontDialog::DontUseNativeDialog);
  dialog->setCurrentFont(edit->currentFont());
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(tr("Fonts"));
  // Compare with the chooser's normalized font, not the possibly zoomed or fractional source.
  const auto initial = dialog->currentFont();
  connect(dialog, &QFontDialog::fontSelected, this,
          [this, edit, initial, epoch = m_operationEpoch](const QFont &p_font) {
            if (epoch != m_operationEpoch || !canFormatText() ||
                m_editor->formatState().m_inCodeBlock) {
              return;
            }

            // Preserve mixed formatting for every attribute the user left alone.
            QTextCharFormat format;
            if (p_font.family() != initial.family()) {
              format.setFontFamilies({p_font.family()});
            }
            if (p_font.weight() != initial.weight()) {
              format.setFontWeight(p_font.weight());
            }
            if (p_font.italic() != initial.italic()) {
              format.setFontItalic(p_font.italic());
            }
            if (p_font.underline() != initial.underline()) {
              format.setFontUnderline(p_font.underline());
            }
            if (p_font.strikeOut() != initial.strikeOut()) {
              format.setFontStrikeOut(p_font.strikeOut());
            }

            const bool resize = p_font.pointSize() > 0 && p_font.pointSize() != initial.pointSize();
            if (resize) {
              format.setFontPointSize(p_font.pointSize());
            }
            if (format.propertyCount() > 0) {
              m_editor->mergeCharFormat(format);
            }
          });
  dialog->open();
}

bool RichTextViewWindow::canMutateForEpoch(quint64 p_epoch) const {
  return m_operationEpoch == p_epoch && canFormatText() && !getBuffer().isEncrypted();
}

RichTextViewWindowController::InsertionIdentity
RichTextViewWindow::captureInsertionIdentity() const {
  RichTextViewWindowController::InsertionIdentity id;
  id.epoch = m_operationEpoch;
  id.bufferSnapshot = getBuffer();
  if (id.bufferSnapshot.isValid()) {
    id.bufferId = id.bufferSnapshot.id();
    id.nodeId = id.bufferSnapshot.nodeId();
    id.resolvedPath = id.bufferSnapshot.resolvedPath();
    id.resourceBasePath = id.bufferSnapshot.getResourceBasePath();
    id.attachmentsFolder = id.bufferSnapshot.getAttachmentsFolder();
  }
  return id;
}

bool RichTextViewWindow::isOperationCurrent(
    const RichTextViewWindowController::InsertionIdentity &p_op) const {
  if (!canMutateForEpoch(p_op.epoch)) {
    return false;
  }
  const Buffer2 &buf = getBuffer();
  return buf.id() == p_op.bufferId && buf.nodeId() == p_op.nodeId &&
         buf.resolvedPath() == p_op.resolvedPath;
}

void RichTextViewWindow::insertLinkAtCursor(const QString &p_url, const QString &p_text) {
  if (!m_editor || m_editor->isReadOnly() || p_url.isEmpty()) {
    return;
  }
  m_editor->enterInsertModeIfApplicable();
  auto *textEdit = m_editor->getTextEdit();
  QTextCursor cursor = textEdit->textCursor();
  const QString display = p_text.isEmpty() ? p_url : p_text;

  // Delegate to VRichTextEditor::insertOrUpdateLink() so link formatting and theme-owned color
  // properties (c_richTextThemeOwnedFgProperty / BgProperty) match RichTextFormatOps exactly.
  // When the cursor has no selection and sits inside or at the boundary of an existing link,
  // insert and select the new display text in one atomic edit block first so insertOrUpdateLink()
  // takes its explicit-selection branch instead of expanding to the surrounding link.
  cursor.beginEditBlock();
  if (!cursor.hasSelection() && !m_editor->linkAtCursor().isEmpty()) {
    const int startPos = cursor.position();
    QTextCharFormat neutralFmt = cursor.charFormat();
    neutralFmt.setAnchor(false);
    neutralFmt.clearProperty(QTextFormat::AnchorHref);
    cursor.insertText(display, neutralFmt);
    cursor.setPosition(startPos);
    cursor.setPosition(startPos + display.size(), QTextCursor::KeepAnchor);
    textEdit->setTextCursor(cursor);
    m_editor->insertOrUpdateLink(p_url, QString());
    QTextCursor endCur = textEdit->textCursor();
    endCur.setPosition(startPos + display.size());
    textEdit->setTextCursor(endCur);
  } else {
    m_editor->insertOrUpdateLink(p_url, display);
  }
  cursor.endEditBlock();
}

bool RichTextViewWindow::openLinkInsertDialog(
    const QString &p_title, const QString &p_initialText, const QString &p_initialUrl,
    bool p_allowRelativeBaseDir, bool p_editExistingLink,
    const RichTextViewWindowController::InsertionIdentity &p_op, bool p_initialTextAutoGenerated) {
  if (!isOperationCurrent(p_op)) {
    return false;
  }

  const QPointer<RichTextViewWindow> guard(this);
  ServiceLocator *services = &getServices();
  QPointer<LinkInsertDialog> dialog(
      new LinkInsertDialog(p_title, p_initialText, p_initialUrl, false, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->setLocationSearchContext(services, p_op.nodeId.notebookId,
                                   p_allowRelativeBaseDir ? p_op.resourceBasePath : QString(),
                                   false, p_op.bufferId);
  if (!p_allowRelativeBaseDir && !p_op.resourceBasePath.isEmpty()) {
    dialog->setSelfLinkBaseDir(p_op.resourceBasePath);
  }
  if (m_sourceAvailable && m_editor && m_editor->document() && !getBuffer().isEncrypted()) {
    const auto liveHeadings =
        m_outlinePublishedGeneration == m_outlineContentGeneration
            ? m_outlineHeadings
            : RichTextViewWindowController::extractOutlineHeadings(m_editor->document());
    dialog->setCurrentBufferOutlineOverride(extractLiveOutlineItems(liveHeadings));
  }
  if (p_initialTextAutoGenerated) {
    dialog->setInitialLinkTextAutoGenerated();
  }
  QVector<LocationCreatedResource> createdResources;
  dialog->setResourceCreatedCallback(
      [&createdResources](const LocationCreatedResource &p_resource) {
        createdResources.append(p_resource);
      });

  const int result = dialog->exec();
  if (result != QDialog::Accepted || !guard || !dialog || !guard->isOperationCurrent(p_op)) {
    if (!createdResources.isEmpty()) {
      const bool rolledBack = rollbackLocationResources(services, p_op, createdResources);
      if (!rolledBack && guard) {
        guard->showMessage(tr("Unable to clean up uncommitted resource."));
      }
    }
    return false;
  }

  const QString newUrl = dialog->getLinkUrl();
  const QString newText = dialog->getLinkText();
  m_editor->enterInsertModeIfApplicable();
  const auto revision = m_editor->getTextEdit()->document()->revision();
  if (p_editExistingLink) {
    // When editing an existing link and the displayed text is unchanged, pass an empty text string
    // so RichTextFormatOps::insertOrUpdateLink() takes its mergeCharFormat() path and preserves
    // mixed inline formatting (e.g. bold + regular text) inside the link.
    const QString replacementText =
        (!p_initialUrl.isEmpty() && newText == p_initialText) ? QString() : newText;
    m_editor->insertOrUpdateLink(newUrl, replacementText);
  } else {
    insertLinkAtCursor(newUrl, newText);
  }
  if (guard && !createdResources.isEmpty() && isOperationCurrent(p_op) &&
      m_editor->getTextEdit()->document()->revision() != revision) {
    previewCreatedLinkTarget(p_op.bufferId, createdResources.constLast().openTarget());
  }
  return true;
}

void RichTextViewWindow::handleTypeLink() {
  const auto op = captureInsertionIdentity();
  if (!isOperationCurrent(op)) {
    return;
  }

  QString initialText = selectedText();
  QString initialUrl = m_editor->linkAtCursor();
  const bool editingExisting = !initialUrl.isEmpty();
  if (initialText.isEmpty() && editingExisting) {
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
  } else if (!editingExisting) {
    // New link insertion: mirror MarkdownEditor::typeLink() selection and clipboard prefill.
    const QString sel = initialText.trimmed();
    initialText.clear();
    if (isSingleLine(sel)) {
      if (looksLikeLinkUrl(sel)) {
        initialUrl = sel;
      } else {
        initialText = sel;
      }
    }
    if (initialUrl.isEmpty() && initialText.isEmpty()) {
      if (const auto *clipboard = QApplication::clipboard()) {
        if (const auto *mimeData = clipboard->mimeData()) {
          const QString clipText = mimeData->text().trimmed();
          if (isSingleLine(clipText)) {
            if (looksLikeLinkUrl(clipText)) {
              initialUrl = clipText;
            } else {
              initialText = clipText;
            }
          }
        }
      }
    }
  }

  const QString title = editingExisting ? tr("Edit Link") : tr("Insert Link");
  openLinkInsertDialog(title, initialText, initialUrl, true, editingExisting, op);
}

bool RichTextViewWindow::insertImageFromDialog(
    const ImageInsertDialog &p_dialog,
    const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (!isOperationCurrent(p_op)) {
    return false;
  }

  const QPointer<RichTextViewWindow> guard(this);
  ServiceLocator *services = &getServices();
  QString error;
  QString imageUrl;
  QString importedAssetRelPath;
  Buffer2 targetBuffer = p_op.bufferSnapshot;

  const QByteArray imageData = p_dialog.getImageData();
  if (p_dialog.insertAsBase64()) {
    imageUrl = RichTextViewWindowController::buildImageDataUri(imageData, &error);
  } else {
    importedAssetRelPath = RichTextViewWindowController::importImageData(
        targetBuffer, imageData, p_dialog.getImageTitle(), &error);
    if (!importedAssetRelPath.isEmpty()) {
      imageUrl =
          RichTextViewWindowController::assetUrlForBuffer(targetBuffer, importedAssetRelPath);
    }
  }

  if (imageUrl.isEmpty()) {
    if (!error.isEmpty() && guard) {
      guard->showMessage(error);
    }
    return false;
  }

  // Revalidate identity before mutating document; roll back imported asset if invalidated.
  if (!guard || !guard->isOperationCurrent(p_op)) {
    if (!importedAssetRelPath.isEmpty()) {
      const bool rolledBack = RichTextViewWindowController::rollbackAssetIfCurrent(
          services, p_op, importedAssetRelPath);
      if (!rolledBack && guard) {
        guard->showMessage(tr("Unable to clean up uncommitted image asset."));
      }
    }
    return false;
  }

  m_editor->enterInsertModeIfApplicable();
  m_editor->insertImage(imageUrl, p_dialog.getImageAltText(), p_dialog.getImageWidth(),
                        p_dialog.getImageHeight());
  return true;
}

void RichTextViewWindow::handleTypeImage() {
  const auto op = captureInsertionIdentity();
  if (!isOperationCurrent(op)) {
    return;
  }

  const QString sel = selectedText().trimmed();
  const QString initialTitle = isSingleLine(sel) ? sel : QString();

  const QPointer<RichTextViewWindow> guard(this);
  auto *configMgr = getServices().get<ConfigMgr2>();
  QPointer<ImageInsertDialog> dialog(new ImageInsertDialog(
      tr("Insert Image"), initialTitle, QString(), QString(), configMgr, true, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->setRichTextMode();
  wireRichTextImageAcquisition(
      guard, dialog, op, [guard, op]() { return guard && guard->isOperationCurrent(op); },
      [guard](const QString &p_msg) {
        if (guard) {
          guard->showMessage(p_msg);
        }
      });

  // Prefill from clipboard (mirrors MarkdownEditor::showImageInsertDialog()).
  if (const auto *clipboard = QApplication::clipboard()) {
    if (const auto *mimeData = clipboard->mimeData()) {
      QUrl url;
      if (mimeData->hasImage()) {
        const QImage im = qvariant_cast<QImage>(mimeData->imageData());
        if (!im.isNull()) {
          dialog->setImage(im);
          dialog->setImageSource(ImageInsertDialog::Source::ImageData);
        }
      } else if (mimeData->hasUrls()) {
        const QList<QUrl> urls = mimeData->urls();
        if (urls.size() == 1) {
          url = urls.first();
        }
      } else if (mimeData->hasText()) {
        const QString clipText = mimeData->text().trimmed();
        if (isSingleLine(clipText)) {
          if (QFileInfo::exists(clipText)) {
            url = QUrl::fromLocalFile(clipText);
          } else {
            const QUrl parsed(clipText);
            const QString scheme = parsed.scheme().toLower();
            if (parsed.isValid() && !parsed.host().isEmpty() &&
                (scheme == QLatin1String("http") || scheme == QLatin1String("https"))) {
              url = parsed;
            }
          }
        }
      }

      if (url.isValid()) {
        if (url.isLocalFile()) {
          dialog->setImagePath(url.toLocalFile());
        } else {
          dialog->setImagePath(url.toString());
        }
      }
    }
  }

  if (!guard || !dialog || !guard->isOperationCurrent(op)) {
    return;
  }
  const int result = dialog->exec();
  if (result != QDialog::Accepted || !guard || !dialog || !guard->isOperationCurrent(op)) {
    return;
  }
  insertImageFromDialog(*dialog, op);
}

bool RichTextViewWindow::insertImageFromPixels(
    const QImage &p_image, bool p_base64,
    const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (p_image.isNull() || !isOperationCurrent(p_op)) {
    return false;
  }
  const QPointer<RichTextViewWindow> guard(this);
  auto *configMgr = getServices().get<ConfigMgr2>();
  QPointer<ImageInsertDialog> dialog(new ImageInsertDialog(
      tr("Insert Image From Clipboard"), QString(), QString(), QString(), configMgr, false, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->setRichTextMode();
  dialog->setImage(p_image);
  dialog->setImageSource(ImageInsertDialog::Source::ImageData);
  dialog->setInsertAsBase64(p_base64);

  const int result = dialog->exec();
  if (result != QDialog::Accepted || !guard || !dialog || !guard->isOperationCurrent(p_op)) {
    return false;
  }
  return insertImageFromDialog(*dialog, p_op);
}

bool RichTextViewWindow::insertImageFromUrl(
    const QString &p_url, bool p_quiet, bool p_base64,
    const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (p_url.isEmpty() || !isOperationCurrent(p_op)) {
    return false;
  }
  const QPointer<RichTextViewWindow> guard(this);
  ServiceLocator *services = &getServices();
  if (p_quiet) {
    QByteArray bytes;
    QString error;
    const bool ok = RichTextViewWindowController::readImageData(p_url, bytes, nullptr, &error);
    if (!guard || !guard->isOperationCurrent(p_op)) {
      return false;
    }
    if (!ok) {
      if (!error.isEmpty()) {
        guard->showMessage(error);
      }
      return false;
    }

    QString imageUrl;
    QString importedAssetRelPath;
    Buffer2 targetBuffer = p_op.bufferSnapshot;
    if (p_base64) {
      imageUrl = RichTextViewWindowController::buildImageDataUri(bytes, &error);
    } else {
      const QString hint = p_url.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)
                               ? QString()
                               : QFileInfo(QUrl::fromUserInput(p_url).path()).baseName();
      importedAssetRelPath =
          RichTextViewWindowController::importImageData(targetBuffer, bytes, hint, &error);
      if (!importedAssetRelPath.isEmpty()) {
        imageUrl =
            RichTextViewWindowController::assetUrlForBuffer(targetBuffer, importedAssetRelPath);
      }
    }
    if (imageUrl.isEmpty()) {
      if (!error.isEmpty() && guard) {
        guard->showMessage(error);
      }
      return false;
    }
    if (!guard || !guard->isOperationCurrent(p_op)) {
      if (!importedAssetRelPath.isEmpty()) {
        const bool rolledBack = RichTextViewWindowController::rollbackAssetIfCurrent(
            services, p_op, importedAssetRelPath);
        if (!rolledBack && guard) {
          guard->showMessage(tr("Unable to clean up uncommitted image asset."));
        }
      }
      return false;
    }
    m_editor->enterInsertModeIfApplicable();
    m_editor->insertImage(imageUrl);
    return true;
  }

  auto *configMgr = services->get<ConfigMgr2>();
  QPointer<ImageInsertDialog> dialog(new ImageInsertDialog(
      tr("Insert Image From URL"), QString(), QString(), QString(), configMgr, false, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->setRichTextMode();
  dialog->setInsertAsBase64(p_base64);
  wireRichTextImageAcquisition(
      guard, dialog, p_op, [guard, p_op]() { return guard && guard->isOperationCurrent(p_op); },
      [guard](const QString &p_msg) {
        if (guard) {
          guard->showMessage(p_msg);
        }
      });
  dialog->setImagePath(p_url);
  if (!guard || !dialog || !guard->isOperationCurrent(p_op)) {
    return false;
  }

  const int result = dialog->exec();
  if (result != QDialog::Accepted || !guard || !dialog || !guard->isOperationCurrent(p_op)) {
    return false;
  }
  return insertImageFromDialog(*dialog, p_op);
}

void RichTextViewWindow::handleCanInsertFromMimeData(const QMimeData *p_source, bool *p_handled,
                                                     bool *p_allowed) {
  if (!p_source) {
    return;
  }
  if (p_source->hasImage() || p_source->hasUrls()) {
    *p_handled = true;
    *p_allowed = canMutateForEpoch(m_operationEpoch);
  }
}

void RichTextViewWindow::handleInsertFromMimeData(const QMimeData *p_source, bool *p_handled) {
  if (m_nativeInternalDrop || !p_source) {
    return;
  }
  if (m_mimeInsertionActive) {
    *p_handled = true;
    return;
  }
  if (!canMutateForEpoch(m_operationEpoch)) {
    *p_handled = true;
    return;
  }
  const auto snap = snapshotMimeData(p_source);
  const auto result = handleMimeInsertion(snap, MimeOrigin::Clipboard);
  if (result != MimeInsertionResult::NotHandled) {
    *p_handled = true;
  }
}

bool RichTextViewWindow::eventFilter(QObject *p_watched, QEvent *p_event) {
  if (p_watched == m_editor && m_imageViewer) {
    if (p_event->type() == QEvent::Resize) {
      m_imageViewer->setGeometry(m_editor->rect());
    } else if (p_event->type() == QEvent::Hide ||
               (p_event->type() == QEvent::EnabledChange && !m_editor->isEnabled())) {
      closeImage();
    }
  }
  if (!m_editor || !m_editor->getTextEdit() || p_watched != m_editor->getTextEdit()->viewport() ||
      (p_event->type() != QEvent::DragEnter && p_event->type() != QEvent::DragMove &&
       p_event->type() != QEvent::Drop)) {
    return ViewWindow2::eventFilter(p_watched, p_event);
  }

  auto *drop = static_cast<QDropEvent *>(p_event);
  for (QObject *source = drop->source(); source; source = source->parent()) {
    if (source == m_editor || source == m_editor->getTextEdit()) {
      if (p_event->type() == QEvent::Drop) {
        m_nativeInternalDrop = true;
        QTimer::singleShot(0, this, [this]() { m_nativeInternalDrop = false; });
      }
      return ViewWindow2::eventFilter(p_watched, p_event);
    }
  }

  const auto snap = snapshotMimeData(drop->mimeData());
  const auto classification = RichTextViewWindowController::classifyMimeData(snap);
  if (classification.kind == RichTextViewWindowController::MimeKind::NotHandled) {
    return ViewWindow2::eventFilter(p_watched, p_event);
  }

  if (!canMutateForEpoch(m_operationEpoch) || m_mimeInsertionActive ||
      !(drop->possibleActions() & Qt::CopyAction) ||
      !m_editor->getTextEdit()->viewport()->rect().contains(drop->position().toPoint())) {
    drop->ignore();
    return true;
  }

  if (p_event->type() != QEvent::Drop) {
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
    return true;
  }

  QTextCursor target = m_editor->getTextEdit()->cursorForPosition(drop->position().toPoint());
  target.clearSelection();
  m_editor->getTextEdit()->setTextCursor(target);

  const auto result = handleMimeInsertion(snap, MimeOrigin::Drop);
  if (result == MimeInsertionResult::Inserted) {
    drop->setDropAction(Qt::CopyAction);
    drop->accept();
  } else {
    drop->ignore();
  }
  return true;
}

RichTextViewWindow::MimeInsertionResult
RichTextViewWindow::handleMimeInsertion(const RichTextViewWindowController::MimeSnapshot &p_snap,
                                        MimeOrigin p_origin) {
  const auto classification = RichTextViewWindowController::classifyMimeData(p_snap);
  if (classification.kind == RichTextViewWindowController::MimeKind::NotHandled) {
    return MimeInsertionResult::NotHandled;
  }

  const auto op = captureInsertionIdentity();
  if (!isOperationCurrent(op)) {
    return MimeInsertionResult::Cancelled;
  }

  const QPointer<RichTextViewWindow> guard(this);
  m_mimeInsertionActive = true;
  const auto resetActive = qScopeGuard([guard]() {
    if (guard) {
      guard->m_mimeInsertionActive = false;
    }
  });
  bool inserted = false;
  switch (classification.kind) {
  case RichTextViewWindowController::MimeKind::HtmlImage:
    inserted = handleHtmlImageMime(p_snap, classification.htmlImageSrc,
                                   classification.hasImagePixels, p_origin, op);
    break;
  case RichTextViewWindowController::MimeKind::ImagePixels:
    inserted = handleImagePixelsMime(p_snap, p_origin, op);
    break;
  case RichTextViewWindowController::MimeKind::SingleUrl:
    inserted = handleSingleUrlMime(p_snap, classification.urls.first(), p_origin, op);
    break;
  case RichTextViewWindowController::MimeKind::MultipleUrls:
    inserted = handleMultipleUrlsMime(classification.urls, p_origin, op);
    break;
  case RichTextViewWindowController::MimeKind::NotHandled:
    return MimeInsertionResult::NotHandled;
  }
  return inserted ? MimeInsertionResult::Inserted : MimeInsertionResult::Cancelled;
}

bool RichTextViewWindow::handleHtmlImageMime(
    const RichTextViewWindowController::MimeSnapshot &p_snap, const QString &p_imgSrc,
    bool p_hasPixels, MimeOrigin p_origin,
    const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (!p_hasPixels) {
    return insertImageFromUrl(p_imgSrc, false, false, p_op);
  }

  const QPointer<RichTextViewWindow> guard(this);
  const auto colors = getSelectDialogShortcutColors(getServices());
  QPointer<SelectDialog> dialog(new SelectDialog(
      p_origin == MimeOrigin::Drop ? tr("Insert From Drop") : tr("Insert From Clipboard"),
      colors.first, colors.second, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->addSelection(tr("Insert From URL"), 0);
  dialog->addSelection(tr("Insert From Image Data"), 1);
  dialog->addSelection(tr("Insert as Base64"), 2);

  const int res = dialog->exec();
  if (res != QDialog::Accepted || !guard || !dialog || !guard->isOperationCurrent(p_op)) {
    return false;
  }
  const int choice = dialog->getSelection();
  if (choice == 1 || choice == 2) {
    return insertImageFromPixels(p_snap.image, choice == 2, p_op);
  }
  return insertImageFromUrl(p_imgSrc, false, false, p_op);
}

bool RichTextViewWindow::handleImagePixelsMime(
    const RichTextViewWindowController::MimeSnapshot &p_snap, MimeOrigin p_origin,
    const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (!p_snap.hasText || p_snap.text.isEmpty()) {
    return insertImageFromPixels(p_snap.image, false, p_op);
  }

  const QPointer<RichTextViewWindow> guard(this);
  const auto colors = getSelectDialogShortcutColors(getServices());
  QPointer<SelectDialog> dialog(new SelectDialog(
      p_origin == MimeOrigin::Drop ? tr("Insert From Drop") : tr("Insert From Clipboard"),
      colors.first, colors.second, this));
  const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
  dialog->addSelection(tr("Insert As Image"), 0);
  dialog->addSelection(tr("Insert As Text"), 1);
  dialog->addSelection(tr("Insert as Base64"), 2);

  const int res = dialog->exec();
  if (res != QDialog::Accepted || !guard || !dialog || !guard->isOperationCurrent(p_op)) {
    return false;
  }
  const int choice = dialog->getSelection();
  if (choice == 1) {
    m_editor->enterInsertModeIfApplicable();
    m_editor->insertText(p_snap.text);
    return true;
  }
  return insertImageFromPixels(p_snap.image, choice == 2, p_op);
}

bool RichTextViewWindow::handleSingleUrlMime(
    const RichTextViewWindowController::MimeSnapshot &p_snap, const QUrl &p_url,
    MimeOrigin p_origin, const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (!p_url.isValid()) {
    return false;
  }

  const bool isImage = PathUtils::isImageUrl(PathUtils::urlToPath(p_url));
  const QString urlFragment = p_url.fragment(QUrl::FullyEncoded);
  QString localFile = p_url.isLocalFile() ? p_url.toLocalFile() : QString();
  if (!localFile.isEmpty() && !QFileInfo::exists(localFile)) {
    localFile.clear();
  }

  bool isTextFile = false;
  if (!isImage && !localFile.isEmpty() && QFileInfo(localFile).isFile()) {
    const auto mimeType = QMimeDatabase().mimeTypeForFile(localFile);
    if (mimeType.isValid() && mimeType.inherits(QStringLiteral("text/plain"))) {
      isTextFile = true;
    }
  }

  const bool canAttach = !localFile.isEmpty() && p_op.bufferSnapshot.isAttachmentSupported() &&
                         !PathUtils::isDir(localFile) &&
                         (p_op.attachmentsFolder.isEmpty() ||
                          !PathUtils::pathContains(p_op.attachmentsFolder, localFile));

  const QPointer<RichTextViewWindow> guard(this);
  ServiceLocator *services = &getServices();
  int selection = -1;
  {
    const auto colors = getSelectDialogShortcutColors(*services);
    QPointer<SelectDialog> dialog(new SelectDialog(
        p_origin == MimeOrigin::Drop ? tr("Insert From Drop") : tr("Insert From Clipboard"),
        colors.first, colors.second, this));
    const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
    if (isImage) {
      dialog->addSelection(tr("Insert As Image"), 0);
      dialog->addSelection(tr("Insert as Base64"), 8);
    }
    dialog->addSelection(tr("Insert As Link"), 2);
    if (!localFile.isEmpty()) {
      dialog->addSelection(tr("Insert As Relative Link"), 3);
      if (canAttach) {
        dialog->addSelection(tr("Attach And Insert Link"), 6);
      }
    }
    dialog->addSelection(tr("Insert As Text"), 4);
    if (!localFile.isEmpty() && isTextFile) {
      dialog->addSelection(tr("Insert File Content"), 5);
    }

    if (dialog->exec() == QDialog::Accepted && guard && dialog && guard->isOperationCurrent(p_op)) {
      selection = dialog->getSelection();
    }
  }

  if (!guard || !guard->isOperationCurrent(p_op) || selection == -1) {
    return false;
  }

  bool relativeLink = false;
  QString createdAttachmentName;
  switch (selection) {
  case 8:
  case 0:
    return insertImageFromUrl(PathUtils::urlToPath(p_url), false, selection == 8, p_op);

  case 6: {
    QString attachError;
    QString attachedAbsPath;
    Buffer2 targetBuffer = p_op.bufferSnapshot;
    createdAttachmentName = RichTextViewWindowController::importAttachment(
        targetBuffer, localFile, &attachedAbsPath, &attachError);
    if (!guard || !guard->isOperationCurrent(p_op)) {
      if (!createdAttachmentName.isEmpty()) {
        const bool rolledBack = RichTextViewWindowController::rollbackAttachmentIfCurrent(
            services, p_op, createdAttachmentName);
        if (!rolledBack && guard) {
          guard->showMessage(tr("Unable to clean up uncommitted attachment."));
        }
      }
      return false;
    }
    if (createdAttachmentName.isEmpty() || attachedAbsPath.isEmpty()) {
      if (!attachError.isEmpty()) {
        guard->showMessage(attachError);
      }
      return false;
    }
    localFile = attachedAbsPath;
    relativeLink = true;
    Q_FALLTHROUGH();
  }

  case 3:
    relativeLink = true;
    Q_FALLTHROUGH();

  case 2: {
    const bool sameFile =
        RichTextViewWindowController::isCurrentFile(p_op.bufferSnapshot, localFile);
    QString linkText;
    if (!localFile.isEmpty()) {
      linkText = QFileInfo(localFile).fileName();
      if (sameFile && !urlFragment.isEmpty() && selection != 6) {
        const QString decodedFrag = p_url.fragment(QUrl::FullyDecoded);
        const auto headings =
            m_outlinePublishedGeneration == m_outlineContentGeneration
                ? m_outlineHeadings
                : RichTextViewWindowController::extractOutlineHeadings(m_editor->document());
        const QStringList anchors = headingAnchors(headings);
        QString headingTitle;
        const int idx = anchors.indexOf(decodedFrag);
        if (idx >= 0) {
          headingTitle = headings.at(idx).name;
        } else {
          for (const auto &h : headings) {
            if (h.name.compare(decodedFrag, Qt::CaseInsensitive) == 0) {
              headingTitle = h.name;
              break;
            }
          }
        }
        linkText = LinkInsertUtils::resolveSelfHeadingLinkText(headingTitle, decodedFrag, linkText);
      }
    }
    QString linkUrl;
    if (relativeLink) {
      linkUrl = RichTextViewWindowController::getRelativeLink(p_op.resourceBasePath, localFile);
      if (selection == 3) {
        linkUrl = LinkInsertUtils::composeRelativeLink(linkUrl, urlFragment, sameFile);
      }
    } else {
      linkUrl = p_url.toString(QUrl::EncodeSpaces);
    }
    const bool inserted =
        openLinkInsertDialog(tr("Insert Link"), linkText, linkUrl, relativeLink, false, p_op, true);
    if (!inserted && !createdAttachmentName.isEmpty()) {
      const bool rolledBack = RichTextViewWindowController::rollbackAttachmentIfCurrent(
          services, p_op, createdAttachmentName);
      if (!rolledBack && guard) {
        guard->showMessage(tr("Unable to clean up uncommitted attachment."));
      }
    }
    return inserted;
  }

  case 4:
    m_editor->enterInsertModeIfApplicable();
    m_editor->insertText((p_snap.hasText && !p_snap.text.isEmpty()) ? p_snap.text
                                                                    : p_url.toString());
    return true;

  case 5: {
    QString fileContent;
    const Error err = FileUtils2::readTextFile(localFile, &fileContent);
    if (err) {
      showMessage(tr("Failed to read file: %1").arg(err.what()));
      return false;
    }
    m_editor->enterInsertModeIfApplicable();
    m_editor->insertText(fileContent);
    return true;
  }

  default:
    return false;
  }
}

bool RichTextViewWindow::handleMultipleUrlsMime(
    const QList<QUrl> &p_urls, MimeOrigin p_origin,
    const RichTextViewWindowController::InsertionIdentity &p_op) {
  if (p_urls.size() <= 1) {
    return false;
  }

  bool isAllImage = true;
  bool allLocalExisting = true;
  bool allAttachable = p_op.bufferSnapshot.isAttachmentSupported();
  for (const QUrl &u : p_urls) {
    if (!PathUtils::isImageUrl(PathUtils::urlToPath(u))) {
      isAllImage = false;
    }
    const QString local = u.isLocalFile() ? u.toLocalFile() : QString();
    const bool exists = !local.isEmpty() && QFileInfo::exists(local);
    if (!exists) {
      allLocalExisting = false;
      allAttachable = false;
    } else if (allAttachable) {
      if (PathUtils::isDir(local) || (!p_op.attachmentsFolder.isEmpty() &&
                                      PathUtils::pathContains(p_op.attachmentsFolder, local))) {
        allAttachable = false;
      }
    }
  }

  const QPointer<RichTextViewWindow> guard(this);
  ServiceLocator *services = &getServices();
  int selection = -1;
  {
    const auto colors = getSelectDialogShortcutColors(*services);
    const QString title = p_origin == MimeOrigin::Drop
                              ? tr("Insert From Drop (%n items)", "", p_urls.size())
                              : tr("Insert From Clipboard (%n items)", "", p_urls.size());
    QPointer<SelectDialog> dialog(new SelectDialog(title, colors.first, colors.second, this));
    const auto cleanup = qScopeGuard([dialog] { delete dialog.data(); });
    if (isAllImage) {
      dialog->addSelection(tr("Insert As Image"), 0);
      dialog->addSelection(tr("Insert as Base64"), 2);
    }
    if (allAttachable) {
      dialog->addSelection(tr("Attach And Insert Link"), 1);
    }
    dialog->addSelection(tr("Insert As Link"), 3);
    if (allLocalExisting) {
      dialog->addSelection(tr("Insert As Relative Link"), 4);
    }
    dialog->setMinimumWidth(400);

    if (dialog->exec() == QDialog::Accepted && guard && dialog && guard->isOperationCurrent(p_op)) {
      selection = dialog->getSelection();
    }
  }

  if (!guard || !guard->isOperationCurrent(p_op) || selection == -1) {
    return false;
  }

  bool anyInserted = false;
  switch (selection) {
  case 0:
  case 2: {
    const bool asBase64 = (selection == 2);
    for (int i = 0; i < p_urls.size(); ++i) {
      if (!guard || !guard->isOperationCurrent(p_op)) {
        break;
      }
      const bool ok = insertImageFromUrl(PathUtils::urlToPath(p_urls.at(i)), true, asBase64, p_op);
      if (!guard || !guard->isOperationCurrent(p_op)) {
        break;
      }
      if (ok) {
        anyInserted = true;
        if (i + 1 < p_urls.size()) {
          m_editor->getTextEdit()->textCursor().insertBlock();
        }
      }
    }
    return anyInserted;
  }

  case 1: {
    Buffer2 targetBuffer = p_op.bufferSnapshot;
    QStringList attachedNames;
    QStringList attachedPaths;
    for (const QUrl &u : p_urls) {
      if (!guard || !guard->isOperationCurrent(p_op)) {
        break;
      }
      QString absPath;
      QString error;
      const QString name = RichTextViewWindowController::importAttachment(
          targetBuffer, u.toLocalFile(), &absPath, &error);
      if (!name.isEmpty()) {
        attachedNames.append(name);
      }
      if (!guard || !guard->isOperationCurrent(p_op)) {
        break;
      }
      if (!name.isEmpty() && !absPath.isEmpty()) {
        attachedPaths.append(absPath);
      } else if (!error.isEmpty()) {
        guard->showMessage(error);
      }
    }
    if (!guard || !guard->isOperationCurrent(p_op)) {
      bool allRolledBack = true;
      for (const QString &name : attachedNames) {
        if (!RichTextViewWindowController::rollbackAttachmentIfCurrent(services, p_op, name)) {
          allRolledBack = false;
        }
      }
      if (!allRolledBack && guard) {
        guard->showMessage(tr("Unable to clean up uncommitted attachment."));
      }
      return false;
    }
    for (int i = 0; i < attachedPaths.size(); ++i) {
      if (!guard || !guard->isOperationCurrent(p_op)) {
        break;
      }
      const QString &path = attachedPaths.at(i);
      const QString rel =
          RichTextViewWindowController::getRelativeLink(p_op.resourceBasePath, path);
      insertLinkAtCursor(rel, QFileInfo(path).fileName());
      anyInserted = true;
      if (i + 1 < attachedPaths.size()) {
        m_editor->getTextEdit()->textCursor().insertBlock();
      }
    }
    return anyInserted;
  }

  case 3:
  case 4: {
    const bool relative = (selection == 4);
    QVector<RichTextViewWindowController::OutlineHeading> batchHeadings;
    QStringList batchAnchors;
    bool batchOutlineLoaded = false;
    auto resolveSelfHeading = [&](const QUrl &p_u, const QString &p_fallback) -> QString {
      const QString decodedFrag = p_u.fragment(QUrl::FullyDecoded);
      if (decodedFrag.isEmpty()) {
        return p_fallback;
      }
      if (!batchOutlineLoaded) {
        batchHeadings =
            m_outlinePublishedGeneration == m_outlineContentGeneration
                ? m_outlineHeadings
                : RichTextViewWindowController::extractOutlineHeadings(m_editor->document());
        batchAnchors = headingAnchors(batchHeadings);
        batchOutlineLoaded = true;
      }
      QString headingTitle;
      const int idx = batchAnchors.indexOf(decodedFrag);
      if (idx >= 0) {
        headingTitle = batchHeadings.at(idx).name;
      } else {
        for (const auto &h : batchHeadings) {
          if (h.name.compare(decodedFrag, Qt::CaseInsensitive) == 0) {
            headingTitle = h.name;
            break;
          }
        }
      }
      return LinkInsertUtils::resolveSelfHeadingLinkText(headingTitle, decodedFrag, p_fallback);
    };
    for (int i = 0; i < p_urls.size(); ++i) {
      if (!guard || !guard->isOperationCurrent(p_op)) {
        break;
      }
      const QUrl &u = p_urls.at(i);
      QString linkUrl;
      QString linkText;
      if (relative && u.isLocalFile()) {
        const QString local = u.toLocalFile();
        const bool sameFile =
            RichTextViewWindowController::isCurrentFile(p_op.bufferSnapshot, local);
        linkText = QFileInfo(local).fileName();
        if (sameFile && u.hasFragment()) {
          linkText = resolveSelfHeading(u, linkText);
        }
        linkUrl = LinkInsertUtils::composeRelativeLink(
            RichTextViewWindowController::getRelativeLink(p_op.resourceBasePath, local),
            u.fragment(QUrl::FullyEncoded), sameFile);
      } else {
        linkUrl = u.toString(QUrl::EncodeSpaces);
        if (u.isLocalFile()) {
          const QString local = u.toLocalFile();
          linkText = QFileInfo(local).fileName();
          if (RichTextViewWindowController::isCurrentFile(p_op.bufferSnapshot, local) &&
              u.hasFragment()) {
            linkText = resolveSelfHeading(u, linkText);
          }
        } else {
          linkText = linkUrl;
        }
      }
      insertLinkAtCursor(linkUrl, linkText);
      anyInserted = true;
      if (i + 1 < p_urls.size()) {
        m_editor->getTextEdit()->textCursor().insertBlock();
      }
    }
    return anyInserted;
  }

  default:
    return false;
  }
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

void RichTextViewWindow::addHeadingLinkAction(QContextMenuEvent *p_event, QMenu *p_menu) {
  if (!p_event || !m_sourceAvailable || getBuffer().nodeId().isVirtual() ||
      getBuffer().resolvedPath().isEmpty() ||
      p_menu->findChild<QAction *>(QStringLiteral("CopyLink"))) {
    return;
  }
  auto *edit = m_editor->getTextEdit();
  const auto cursor = p_event->reason() == QContextMenuEvent::Keyboard
                          ? edit->textCursor()
                          : edit->cursorForPosition(p_event->pos());
  if (cursor.blockFormat().headingLevel() <= 0 ||
      vte::VRichTextEditor::isCodeBlockFormat(cursor.blockFormat())) {
    return;
  }
  const auto headings =
      m_outlinePublishedGeneration == m_outlineContentGeneration
          ? m_outlineHeadings
          : RichTextViewWindowController::extractOutlineHeadings(edit->document());
  const int index =
      RichTextViewWindowController::findCurrentHeadingIndex(headings, cursor.blockNumber());
  if (index < 0 || headings[index].blockNumber != cursor.blockNumber()) {
    return;
  }
  const auto anchor = headingAnchors(headings).at(index);
  if (anchor.isEmpty()) {
    return;
  }
  auto *first = p_menu->actions().value(0);
  auto *action = new QAction(tr("Copy Link"), p_menu);
  action->setObjectName(QStringLiteral("richTextCopyHeadingLink"));
  connect(action, &QAction::triggered, this,
          [this, anchor, epoch = m_operationEpoch, generation = m_outlineContentGeneration]() {
            if (epoch != m_operationEpoch || generation != m_outlineContentGeneration ||
                !m_sourceAvailable || !isEnabled()) {
              return;
            }
            auto url = QUrl::fromLocalFile(getBuffer().resolvedPath());
            url.setFragment(anchor, QUrl::DecodedMode);
            ClipboardUtils::setLinkToClipboard(url.toString(QUrl::FullyEncoded));
          });
  p_menu->insertAction(first, action);
  p_menu->insertSeparator(first);
}

void RichTextViewWindow::addPastePlainTextAction(QMenu *p_menu) {
  if (!p_menu || !m_editor || m_editor->isReadOnly()) {
    return;
  }
  auto *pasteAct =
      WidgetUtils::findActionByObjectName(p_menu->actions(), QStringLiteral("edit-paste"));
  if (!pasteAct) {
    return;
  }
  const auto &editorConfig = getServices().get<ConfigMgr2>()->getEditorConfig();
  const bool hasText = QApplication::clipboard() && !QApplication::clipboard()->text().isEmpty();
  auto *plainAct = new QAction(tr("Paste as Plain Text"), p_menu);
  plainAct->setObjectName(QStringLiteral("edit-paste-plain-text"));
  plainAct->setEnabled(pasteAct->isEnabled() && hasText);
  const QString shortcut = editorConfig.getShortcut(EditorConfig::Shortcut::AltPaste);
  if (!shortcut.isEmpty()) {
    WidgetUtils::addActionShortcutText(plainAct, shortcut);
  }
  connect(plainAct, &QAction::triggered, this,
          [this, epoch = m_operationEpoch]() { pastePlainText(epoch); });
  WidgetUtils::insertActionAfter(p_menu, pasteAct, plainAct);
}

void RichTextViewWindow::pastePlainText(quint64 p_epoch) {
  if (!m_editor || !m_editor->getTextEdit() || !canMutateForEpoch(p_epoch) ||
      m_mimeInsertionActive || m_editor->getTextEdit()->isViewportWidgetFocused()) {
    return;
  }
  const QString text = QApplication::clipboard() ? QApplication::clipboard()->text() : QString();
  if (text.isEmpty()) {
    return;
  }
  auto *edit = m_editor->getTextEdit();
  QTextCursor cursor = edit->textCursor();
  cursor.beginEditBlock();
  cursor.insertText(text);
  cursor.endEditBlock();
  edit->setTextCursor(cursor);
}

void RichTextViewWindow::showImage(const QImage &p_image, const QString &p_src) {
  if (p_image.isNull() || !m_sourceAvailable || !isEnabled() || !m_editor) {
    return;
  }
  closeImage();
  m_imageViewer = new ImageViewer(getServices(), m_editor, ImageViewer::Mode::Overlay);
  m_imageViewer->setObjectName(QStringLiteral("richTextImageViewer"));
  m_imageViewer->setGeometry(m_editor->rect());
  QByteArray rawBytes;
  bool loaded = false;
  if (!p_src.isEmpty() &&
      RichTextViewWindowController::loadImageResourceBytes(getBuffer(), p_src, rawBytes)) {
    loaded = m_imageViewer->setImageData(rawBytes);
    rawBytes.fill('\0');
  }
  if (!loaded) {
    m_imageViewer->setImage(p_image);
  }
  connect(m_imageViewer, &ImageViewer::closeRequested, this, [this]() {
    closeImage();
    if (m_editor && m_editor->getTextEdit()) {
      m_editor->getTextEdit()->setFocus();
    }
  });
  m_imageViewer->show();
  m_imageViewer->raise();
  m_imageViewer->setFocus();
}

void RichTextViewWindow::closeImage() {
  if (auto viewer = std::exchange(m_imageViewer, {})) {
    viewer->hide();
    viewer->deleteLater();
  }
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
    if (!resolved.fragment.isEmpty() && resolved.targetPath == getBuffer().resolvedPath()) {
      navigateToAnchor(resolved.fragment);
      return;
    }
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

std::optional<QStringList> RichTextViewWindow::getAttachmentScanExcludedPaths() const {
  if (!m_sourceAvailable || !m_propagateEditorToBuffer) {
    return std::nullopt;
  }
  const auto base = getBuffer().getResourceBasePath();
  if (base.isEmpty()) {
    return std::nullopt;
  }
  const auto origin = vte::VRichTextEditor::opaqueResourceBaseUrl();
  QStringList paths;
  // Walk the live document, including table cells, without serializing or loading images.
  for (auto block = m_editor->document()->begin(); block.isValid(); block = block.next()) {
    for (auto it = block.begin(); !it.atEnd(); ++it) {
      const auto format = it.fragment().charFormat();
      if (!format.isImageFormat()) {
        continue;
      }
      auto source = format.toImageFormat().name();
      if (source.startsWith(QLatin1String("data:"), Qt::CaseInsensitive)) {
        continue;
      }
      // Like the document loader, resolve /foo against vxnote://note/, not the drive root.
      const auto resolved = origin.resolved(QUrl(source));
      if (resolved.scheme() == origin.scheme() && resolved.authority() == origin.authority()) {
        source = resolved.path(QUrl::FullyEncoded).mid(1);
      }
      const auto path = imagePathForAttachmentScan(source, base);
      if (!path.isEmpty()) {
        paths.append(path);
      }
    }
  }
  return paths;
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
  m_sectionNumberTimer = new QTimer(this);
  m_sectionNumberTimer->setSingleShot(true);
  m_sectionNumberTimer->setInterval(500);
  connect(m_sectionNumberTimer, &QTimer::timeout, this, [this]() { applySectionNumbers(); });
  connect(m_outlineProvider.data(), &OutlineProvider::headingClicked, this, [this](int p_idx) {
    performExplicitJump([this, p_idx]() { navigateToOutlineHeading(p_idx, true); });
  });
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

void RichTextViewWindow::scheduleSectionNumbers() {
  if (!m_sectionNumberPattern.isEmpty() && !m_sectionNumbersUndone && canFormatText()) {
    m_sectionNumberTimer->start();
  } else {
    m_sectionNumberTimer->stop();
  }
}

void RichTextViewWindow::onBufferContentSynced(const QString &p_bufferId) {
  if (!m_sourceAvailable || p_bufferId != getBuffer().id()) {
    return;
  }
  auto *buffers = getServices().get<BufferService>();
  if (!buffers->isActiveWriter(p_bufferId, reinterpret_cast<quintptr>(this))) {
    return;
  }
  // In-memory sync installs a writer snapshot without emitting bufferAutoSaved. Don't
  // acknowledge queued saves, reloads or a different writer's revision as our base.
  const auto publication = buffers->snapshotPublication(p_bufferId);
  if (publication.live && !publication.busy && publication.editorRevision != 0 &&
      publication.editorRevision == buffers->currentRevision(p_bufferId)) {
    m_lastKnownRevision = publication.coreRevision;
  }
}

void RichTextViewWindow::applySectionNumbers(bool p_joinPrevious) {
  m_sectionNumberTimer->stop();
  const auto &config = getServices().get<ConfigMgr2>()->getEditorConfig();
  if (!config.getRichTextEditorConfig().getAutoSectionNumberEnabled() || m_applyingSectionNumbers ||
      !m_propagateEditorToBuffer || !canFormatText() ||
      !m_editor->document()->isUndoRedoEnabled()) {
    return;
  }
  auto *edit = m_editor->getTextEdit();
  auto *doc = edit->document();
  if (!p_joinPrevious) {
    auto *buffers = getServices().get<BufferService>();
    const auto &buffer = getBuffer();
    if (m_sectionNumbersUndone || m_applyingOutlineSourceEdit || m_pendingOutlineSourceEdit ||
        !isEnabled() || !edit->isEnabled() || isNoteConversionFrozen() || !buffers ||
        !buffers->isActiveWriter(buffer.id(), reinterpret_cast<quintptr>(this)) ||
        buffers->isContentReplacementActive(buffer.id()) ||
        (m_lastKnownRevision != buffer.getRevision() && !outlineSourceWriterCurrent())) {
      return;
    }
    const auto *layout = edit->textCursor().block().layout();
    if ((layout && !layout->preeditAreaText().isEmpty()) || QApplication::activePopupWidget() ||
        QApplication::activeModalWidget() ||
        !edit->getSelections().getAdditionalSelections().isEmpty()) {
      m_sectionNumberTimer->start();
      return;
    }
  }

  QScopedValueRollback<bool> applying(m_applyingSectionNumbers, true);
  const int scroll = edit->verticalScrollBar()->value();
  const auto &overridden = edit->getSelections().getOverriddenSelection();
  QTextCursor selection(doc);
  if (overridden.isValid()) {
    selection.setPosition(overridden.start());
    selection.setPosition(overridden.end(), QTextCursor::KeepAnchor);
  }
  const auto &headings = m_outlinePublishedGeneration == m_outlineContentGeneration
                             ? m_outlineHeadings
                             : RichTextViewWindowController::extractOutlineHeadings(doc);
  if (RichTextViewWindowController::numberHeadings(doc, headings, config, p_joinPrevious)) {
    if (selection.hasSelection()) {
      edit->setOverriddenSelection(selection.selectionStart(), selection.selectionEnd());
    }
    edit->verticalScrollBar()->setValue(scroll);
    if (!p_joinPrevious) {
      m_outlineTimer->stop();
      updateOutline();
    }
  }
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
  outline->m_hasSectionNumber = RichTextViewWindowController::headingsHaveSectionNumbers(
      m_outlineHeadings,
      getServices().get<ConfigMgr2>()->getEditorConfig().getDetectHeading1ForSectionNumber());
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
    QTextCursor restored(document);
    restored.setPosition(result.cursorAnchor);
    restored.setPosition(result.cursorPosition, QTextCursor::KeepAnchor);
    textEdit->setTextCursor(restored);
    if (result.selectionStart >= 0 && result.selectionEnd > result.selectionStart) {
      textEdit->setOverriddenSelection(result.selectionStart, result.selectionEnd);
    }
    applySectionNumbers(true);
    receipt->m_afterUndoSteps = document->availableUndoSteps();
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
    m_sectionNumberTimer->stop();
    m_sectionNumbersUndone = true;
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

ViewPositionHistory::Entry RichTextViewWindow::captureHistoryPosition() const {
  return m_editor ? captureTextEditHistoryPosition(m_editor->getTextEdit(), m_mode)
                  : ViewPositionHistory::Entry{};
}

bool RichTextViewWindow::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  return m_editor && applyTextEditHistoryPosition(m_editor->getTextEdit(), p_entry);
}

QJsonObject RichTextViewWindow::capturePersistentViewStates() const {
  return m_sourceAvailable
             ? QJsonObject{{QStringLiteral("richtext"), encodePosition(capturePositionState())}}
             : QJsonObject{};
}

void RichTextViewWindow::restorePersistentViewStates(const QJsonObject &p_states) {
  const auto state = decodePosition(p_states.value(QStringLiteral("richtext")).toObject());
  if (m_sourceAvailable && state.hasCursor()) {
    restorePositionState(state);
  }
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

  const auto &config = getServices().get<ConfigMgr2>()->getEditorConfig();
  const auto pattern = config.getRichTextEditorConfig().getAutoSectionNumberEnabled()
                           ? config.getSectionNumberPattern()
                           : QString();
  if (pattern != m_sectionNumberPattern ||
      m_detectHeading1 != config.getDetectHeading1ForSectionNumber()) {
    m_sectionNumberPattern = pattern;
    m_detectHeading1 = config.getDetectHeading1ForSectionNumber();
    m_sectionNumbersUndone = false;
    if (m_sectionNumberTimer) {
      scheduleSectionNumbers();
    }
  }

  vte::Key leaderKey(snapshot.shortcutLeaderKey);
  m_editor->setLeaderKeyToSkip(leaderKey.m_key, leaderKey.m_modifiers);
}

void RichTextViewWindow::scrollUp() {
  QScrollBar *vbar = m_editor->getTextEdit()->verticalScrollBar();
  if (vbar && (vbar->minimum() != vbar->maximum())) {
    vbar->triggerAction(QAbstractSlider::SliderSingleStepSub);
  }
}

void RichTextViewWindow::scrollDown() {
  QScrollBar *vbar = m_editor->getTextEdit()->verticalScrollBar();
  if (vbar && (vbar->minimum() != vbar->maximum())) {
    vbar->triggerAction(QAbstractSlider::SliderSingleStepAdd);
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
  const int slugIndex = headingAnchors(m_outlineHeadings).indexOf(p_anchor);
  if (slugIndex >= 0) {
    return navigateToOutlineHeading(slugIndex, true);
  }
  for (int i = 0; i < m_outlineHeadings.size(); ++i) {
    if (m_outlineHeadings.at(i).name.compare(p_anchor, Qt::CaseInsensitive) == 0) {
      return navigateToOutlineHeading(i, true);
    }
  }
  return false;
}

bool RichTextViewWindow::save() {
  if (m_sectionNumberTimer->isActive() && getBuffer().canSave()) {
    applySectionNumbers();
  }
  return ViewWindow2::save();
}

bool RichTextViewWindow::aboutToClose(bool p_force) {
  if (isOutlineSourceEditBusy()) {
    return false;
  }
  if (m_editorDirty && m_sectionNumberTimer->isActive()) {
    applySectionNumbers();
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
  closeImage();
  finalizeBufferNoteLinks();
  ViewWindow2::releaseBufferResources();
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

void RichTextViewWindow::addPromoteAttachmentAction(QMenu *p_menu) {
  if (!p_menu || !m_editor || !m_editor->getTextEdit()->hasSelection()) {
    return;
  }
  const auto &buf = getBuffer();
  const bool canPromote = canMutateForEpoch(m_operationEpoch) && buf.isValid() &&
                          buf.isAttachmentSupported() && !buf.isReadOnly() && !buf.isEncrypted();
  p_menu->addSeparator();
  if (canPromote) {
    auto *promoteAct = p_menu->addAction(tr("Promote as Attachment"), this,
                                         &RichTextViewWindow::promoteSelectionAsAttachment);
    promoteAct->setObjectName(QStringLiteral("promoteAsAttachment"));
  }
  auto *addTodoAct = p_menu->addAction(tr("Add as TODO"));
  addTodoAct->setObjectName(QStringLiteral("addAsTodo"));
  connect(addTodoAct, &QAction::triggered, this, &RichTextViewWindow::addSelectionAsTodo,
          Qt::QueuedConnection);
}

void RichTextViewWindow::addSelectionAsTodo() {
  const quint64 epoch = m_operationEpoch;
  if (!m_editor) {
    return;
  }
  auto *textEdit = m_editor->getTextEdit();
  if (!textEdit || !textEdit->hasSelection()) {
    return;
  }
  const auto buf = getBuffer();
  auto *bufSvc = getServices().get<BufferService>();
  if (buf.isValid() && buf.isEncrypted() && bufSvc && bufSvc->isProtectedLocking()) {
    return;
  }
  const QString selectedText = PromoteAttachmentHelper::extractSelectedText(textEdit);
  if (selectedText.trimmed().isEmpty()) {
    return;
  }
  const QPointer<RichTextViewWindow> self(this);
  AddTodoTasksDialog::SelectionOptions options;
  options.m_fromProtectedNote = buf.isValid() && buf.isEncrypted();
  if (buf.isValid() && buf.isFileBacked()) {
    options.m_sourceFilePath = buf.resolvedPath();
    options.m_sourceNotebookId = buf.nodeId().notebookId;
  }
  options.m_sourceValid = [self, epoch]() { return self && self->m_operationEpoch == epoch; };
  AddTodoTasksDialog::runFromSelection(getServices(), selectedText, this, options);
}

void RichTextViewWindow::promoteSelectionAsAttachment() {
  const quint64 epoch = m_operationEpoch;
  if (!canMutateForEpoch(epoch) || !m_editor) {
    return;
  }
  auto *textEdit = m_editor->getTextEdit();
  if (!textEdit || !textEdit->hasSelection()) {
    return;
  }

  ServiceLocator *services = &getServices();
  auto *bufSvc = services->get<BufferService>();
  if (!bufSvc) {
    return;
  }

  // Capture buffer identity without calling Buffer2::getAttachmentsFolder(), which creates
  // the assets directory on disk even if the user cancels the dialog.
  Buffer2 bufferSnapshot = getBuffer();
  const QString bufferId = bufferSnapshot.id();
  const NodeIdentifier nodeId = bufferSnapshot.nodeId();
  const QString resolvedPath = bufferSnapshot.resolvedPath();
  const QString resourceBasePath = bufferSnapshot.getResourceBasePath();
  if (!bufferSnapshot.isValid() || !bufferSnapshot.isAttachmentSupported() ||
      bufferSnapshot.isReadOnly() || bufferSnapshot.isEncrypted() || resourceBasePath.isEmpty()) {
    return;
  }

  const auto selection = textEdit->getSelection();
  const QString selectedText = PromoteAttachmentHelper::extractSelectedText(textEdit);
  if (!selection.isValid()) {
    return;
  }

  const QPointer<RichTextViewWindow> guard(this);
  const QPointer<QObject> bufSvcGuard(bufSvc->asQObject());
  bool contentChanged = false;
  const auto watch = connect(textEdit, &vte::VTextEdit::contentsChanged, this,
                             [&contentChanged]() { contentChanged = true; });
  const auto unwatch = qScopeGuard([&]() { QObject::disconnect(watch); });

  const auto current = [&]() {
    if (!guard || !bufSvcGuard || contentChanged || !canMutateForEpoch(epoch) ||
        getBuffer().id() != bufferId || getBuffer().nodeId() != nodeId ||
        getBuffer().resolvedPath() != resolvedPath || !(textEdit->getSelection() == selection)) {
      return false;
    }
    const Buffer2 live = bufSvc->getBufferHandle(bufferId);
    return live.isValid() && live.isAttachmentSupported() && !live.isReadOnly() &&
           !live.isEncrypted() && live.nodeId() == nodeId && live.resolvedPath() == resolvedPath;
  };

  const QString fileName = PromoteAttachmentHelper::promptForAttachmentFileName(
      this, bufSvc, false, QFileInfo(resolvedPath).suffix());
  if (fileName.isEmpty() || !current()) {
    return;
  }

  const QByteArray expectedUtf8 = selectedText.toUtf8();
  const auto result = AttachmentController::createAttachmentWithContent(services, bufferSnapshot,
                                                                        fileName, selectedText);
  if (!result.isSuccess()) {
    if (!result.filename.isEmpty() && bufSvcGuard) {
      if (!AttachmentController::rollbackCreatedAttachment(services, bufferId, nodeId, resolvedPath,
                                                           result.filename, expectedUtf8) &&
          guard) {
        showMessage(tr("Unable to clean up uncommitted attachment: %1").arg(result.filename));
      }
    }
    if (guard && !result.errorMessage.isEmpty()) {
      showMessage(result.errorMessage);
    }
    return;
  }

  const QString relLink =
      RichTextViewWindowController::getRelativeLink(resourceBasePath, result.absolutePath);
  const bool verified = AttachmentController::verifyCreatedAttachmentMatches(
      services, bufferId, nodeId, resolvedPath, result.filename, expectedUtf8);
  if (!current() || !verified || relLink.isEmpty()) {
    if (bufSvcGuard) {
      if (!AttachmentController::rollbackCreatedAttachment(services, bufferId, nodeId, resolvedPath,
                                                           result.filename, expectedUtf8) &&
          guard) {
        showMessage(tr("Unable to clean up uncommitted attachment: %1").arg(result.filename));
      }
    }
    return;
  }

  auto selCur = textEdit->textCursor();
  selCur.setPosition(selection.start());
  selCur.setPosition(selection.end(), QTextCursor::KeepAnchor);
  textEdit->setTextCursor(selCur);
  textEdit->clearOverriddenSelection();
  insertLinkAtCursor(relLink, result.filename);
}
