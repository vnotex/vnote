#include "pdfviewwindow2.h"

#include <stdexcept>
#include <utility>

#include <QActionGroup>
#include <QDesktopServices>
#include <QEvent>
#include <QEventLoop>
#include <QJsonArray>
#include <QKeySequence>
#include <QLayout>
#include <QMenu>
#include <QPainter>
#include <QPointer>
#include <QSignalBlocker>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QWebChannel>
#include <QWebEngineLoadingInfo>
#include <QWebEnginePage>

#include <controllers/commentcontroller.h>
#include <controllers/pdfviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/pdfviewerconfig.h>
#include <core/servicelocator.h>
#include <core/services/commenttypes.h>
#include <core/services/htmltemplateservice.h>
#include <gui/services/themeservice.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/utils/commentcolorswatch.h>

#include "commentprovider.h"
#include "editors/pdfviewer.h"
#include "editors/pdfvieweradapter.h"
#include "inlinebanner.h"
#include "outlinepopup.h"
#include "pdfannotationtoolbar.h"
#include "pdftooloptionsrouter.h"
#include "pdfviewertoolbar.h"

using namespace vnotex;

namespace {
// Publish names, levels and placeholder metadata; destinations stay in the adapter.
QSharedPointer<Outline> outlineFromHeadings(const QVector<PdfViewerAdapter::Heading> &p_headings) {
  auto outline = QSharedPointer<Outline>::create();
  outline->m_headings.reserve(p_headings.size());
  for (const auto &heading : p_headings) {
    outline->m_headings.push_back(Outline::Heading(heading.m_name, heading.m_level));
    outline->m_headings.last().m_isPlaceholder = heading.m_isPlaceholder;
  }

  return outline;
}

QString pdfThemeCss(const ThemeService &p_themeService) {
  // Chromium can paint its dark canvas behind a transparent body.
  return p_themeService.commentHighlightCssVariables() +
         QStringLiteral("\nbody { background-color: %1; }\n")
             .arg(p_themeService.getBaseBackground().name(QColor::HexRgb));
}

} // namespace

PdfViewWindow2::PdfViewWindow2(ServiceLocator &p_services, const Buffer2 &p_buffer,
                               QWidget *p_parent)
    : ViewWindow2(p_services, p_buffer, p_parent) {
  m_controller = new PdfViewWindowController(p_services, this);
  m_mode = ViewWindowMode::Read;

  m_presentationFitTimer.setSingleShot(true);
  m_presentationFitTimer.setInterval(0);
  connect(&m_presentationFitTimer, &QTimer::timeout, this, [this]() {
    const bool entering = m_presentationFitOnEntry;
    m_presentationFitOnEntry = false;
    if (!isViewFullScreen()) {
      return;
    }
    auto *a = adapter();
    if (!a || !a->getViewerState().m_valid ||
        (!entering && a->getViewerState().m_scaleValue != QStringLiteral("page-fit"))) {
      return;
    }
    // Let the toolbar/Find rows reserve their height before fitting the viewport.
    layout()->activate();
    if (entering) {
      a->setScrollMode(3); // pdf.js ScrollMode::PAGE; may itself recalculate scale.
    }
    a->setZoom(QStringLiteral("page-fit"));
  });

  // MUST run before setupUI(): setupToolBar() hands the provider to the Outline
  // popup. The headingClicked lambda resolves adapter() lazily, so the adapter
  // does not need to exist yet.
  setupOutlineProvider();

  setupUI();

  // AFTER setupUI(): the intents are wired onto the adapter that setupViewer()
  // created, and the first publish needs the viewer to exist.
  setupComments();
}

PdfViewWindow2::~PdfViewWindow2() {
  m_readerFlushLease.reset();
  // The confirmed-exit connection still needs the adapter and saved view state.
  setPresentationMode(false);
  // The debounce timer would otherwise drop the user's last edit when the tab
  // is closed within the window.
  if (m_commentController) {
    m_commentController->flushPendingSave();
  }
  revokeDocumentToken();
}

void PdfViewWindow2::setupUI() {
  setupViewer();
  setCentralWidget(m_viewer);

  setupToolBar();

  // Initial sync from buffer.
  syncEditorFromBuffer();
}

void PdfViewWindow2::setupToolBar() {
  auto *toolBar = createToolBar(this);
  addToolBar(toolBar);

  // A leading separator stands in for the Edit/Read toggle that opens
  // MarkdownViewWindow2's toolbar. A PDF is not editable, so there is no toggle
  // here, and without it the first action sits flush against the dock edge.
  toolBar->addSeparator();

  addLeftCommonToolBarActions(toolBar);

  // The authoring tools sit in the LEFT group, next to Save/Tag/Attachment and
  // separated from them, exactly where MarkdownViewWindow2 puts its formatting
  // actions. They are the content-authoring verbs for this window; the right
  // group is for view-level chrome (outline, layout, find).
  if (getBuffer().isFileBacked()) {
    toolBar->addSeparator();
    setupAnnotationToolBarActions(toolBar);
  }

  addRightCommonToolBarActions(toolBar, false);
}

void PdfViewWindow2::addAdditionalRightToolBarActions(QToolBar *p_toolBar) {
  // The native replacements for pdf.js's hidden built-in strip. The Outline
  // popup, Find And Replace, and Presentation Mode precede the page controls.
  setupViewerToolBarActions(p_toolBar);
  // The base appends Menu, then adds
  // Readable Width to Menu. Print is opted out of; see isPrintSupported().
}

QAction *PdfViewWindow2::addAdditionalToolBarMenuAction(QToolBar *p_toolBar) {
  Q_ASSERT(m_viewerToolBar);
  auto &services = getServices();
  return m_viewerToolBar->installOverflowAction(p_toolBar, [&services](const QString &p_iconName) {
    return ViewWindowToolBarHelper2::generateIcon(services, p_iconName);
  });
}

// The sidebar / outline / page / zoom / overflow controls that stand in for
// pdf.js's own toolbar (hidden by pdfviewer.css). The construction lives in
// PdfViewerToolBar so it is testable with a bare QToolBar and no WebEngine
// profile; this function is only the wiring.
//
// The adapter is resolved LAZILY inside every lambda, matching the headingClicked
// comment above: setupToolBar() runs after setupViewer() today, but nothing in
// the toolbar's contract depends on that ordering.
void PdfViewWindow2::setupViewerToolBarActions(QToolBar *p_toolBar) {
  m_viewerToolBar = new PdfViewerToolBar(this);
  connect(this, &ViewWindow2::viewFullScreenChanged, this, [this](bool p_on) {
    if (p_on) {
      m_presentationBackground = QColor(
          getServices().get<ThemeService>()->paletteColor(QStringLiteral("base#content#bg")));
    }
    update();
    m_viewerToolBar->setPresentationMode(p_on);
    if (!p_on) {
      m_presentationFitTimer.stop();
      m_presentationFitOnEntry = false;
      if (auto *a = adapter()) {
        if (!m_prePresentationZoom.isEmpty()) {
          a->setZoom(m_prePresentationZoom);
        }
        a->setScrollMode(m_prePresentationScrollMode);
      }
      // Exit commands cross the WebChannel. Keep checkpointing the ordinary
      // settings until both have actually returned, including on immediate close.
      syncViewerToolBarState();
    }
  });

  auto &services = getServices();
  m_viewerToolBar->install(
      p_toolBar,
      [&services](const QString &p_iconName) {
        return ViewWindowToolBarHelper2::generateIcon(services, p_iconName);
      },
      [this, p_toolBar]() {
        addAction(p_toolBar, ViewWindowToolBarHelper2::MindMap);
        // Outline popup button: wire it to this window's outline provider. It
        // needs the ServiceLocator and the provider, which is exactly why
        // PdfViewerToolBar takes a hook rather than building it itself.
        auto *outlineAct = addAction(p_toolBar, ViewWindowToolBarHelper2::Outline);
        auto *toolBtn = dynamic_cast<QToolButton *>(p_toolBar->widgetForAction(outlineAct));
        if (toolBtn) {
          auto *outlinePopup = dynamic_cast<OutlinePopup *>(toolBtn->menu());
          if (outlinePopup) {
            outlinePopup->setOutlineProvider(m_outlineProvider);
          }
        }
        addAction(p_toolBar, ViewWindowToolBarHelper2::FindAndReplace);

        auto &services = getServices();
        auto *action = m_viewerToolBar->installPresentationAction(
            p_toolBar, [&services](const QString &p_iconName) {
              return ViewWindowToolBarHelper2::generateIcon(services, p_iconName);
            });
        ViewWindowToolBarHelper2::addActionShortcut(
            action,
            services.get<ConfigMgr2>()->getEditorConfig().getShortcut(
                EditorConfig::Shortcut::PresentationMode),
            this);
        m_viewerToolBar->setPresentationMode(isViewFullScreen());
      });
  m_viewerToolBar->setShortcutTips(QKeySequence(Qt::CTRL | Qt::Key_Equal),
                                   QKeySequence(Qt::CTRL | Qt::Key_Minus));

  connect(m_viewerToolBar, &PdfViewerToolBar::pageRequested, this, [this](int p_page) {
    if (auto *a = adapter()) {
      a->gotoPage(p_page);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::zoomRequested, this, [this](const QString &p_value) {
    if (auto *a = adapter()) {
      a->setZoom(p_value);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::zoomStepRequested, this, [this](bool p_zoomIn) {
    if (auto *a = adapter()) {
      a->stepZoom(p_zoomIn);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::rotationRequested, this, [this](int p_degrees) {
    if (auto *a = adapter()) {
      a->setRotation(p_degrees);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::scrollModeRequested, this, [this](int p_mode) {
    if (auto *a = adapter()) {
      a->setScrollMode(p_mode);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::spreadModeRequested, this, [this](int p_mode) {
    if (auto *a = adapter()) {
      a->setSpreadMode(p_mode);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::cursorToolRequested, this, [this](int p_tool) {
    if (auto *a = adapter()) {
      a->setCursorTool(p_tool);
    }
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::sidebarToggleRequested, this, [this]() {
    if (auto *a = adapter()) {
      a->toggleSidebar();
    }
    // The tick is NOT set from the click: pdf.js answers with
    // 'sidebarviewchanged', and the toolbar repaints from that. Repaint now so a
    // refused toggle snaps back rather than showing a state that never happened.
    syncViewerToolBarState();
  });
  connect(m_viewerToolBar, &PdfViewerToolBar::presentationModeRequested, this,
          &PdfViewWindow2::togglePresentationMode);
  connect(m_viewerToolBar, &PdfViewerToolBar::documentPropertiesRequested, this, [this]() {
    if (auto *a = adapter()) {
      a->showDocumentProperties();
    }
  });

  if (auto *a = adapter()) {
    connect(a, &PdfViewerAdapter::viewerStateChanged, this,
            &PdfViewWindow2::syncViewerToolBarState);
    // Without this the find bar shows no match count at all -- the analogue of
    // MarkdownViewWindow2's findTextReady connection.
    connect(a, &PdfViewerAdapter::findTextReady, this,
            [this](const QStringList &p_texts, int p_totalMatches, int p_currentMatchIndex) {
              showFindResult(p_texts, p_totalMatches, p_currentMatchIndex);
            });
  }

  syncViewerToolBarState();
}

void PdfViewWindow2::syncViewerToolBarState() {
  if (!m_viewerToolBar) {
    return;
  }
  auto *a = adapter();
  if (a && !isViewFullScreen() && !m_prePresentationZoom.isEmpty()) {
    const auto &state = a->getViewerState();
    if (state.m_valid && state.m_scaleValue == m_prePresentationZoom &&
        state.m_scrollMode == m_prePresentationScrollMode) {
      m_prePresentationZoom.clear();
    }
  }
  m_viewerToolBar->syncState(a ? a->getViewerState() : PdfViewerAdapter::ViewerState());
}

// The three authoring tools, mirroring pdf.js's own toolbar layout. A MODE is
// what makes this cheap: arm Highlight once and every selection is captured,
// instead of a per-selection context-menu round trip.
//
// Each button carries its OWN settings menu (colour, plus width or font size),
// opened by the dropdown indicator; the button body still arms/disarms. The
// construction lives in PdfAnnotationToolBar so it is testable without a window
// and a WebEngine profile.
void PdfViewWindow2::setupAnnotationToolBarActions(QToolBar *p_toolBar) {
  m_annotationToolBar = new PdfAnnotationToolBar({}, QString(), this);

  auto &services = getServices();
  m_annotationToolBar->install(p_toolBar, [&services](const QString &p_iconName) {
    return ViewWindowToolBarHelper2::generateIcon(services, p_iconName);
  });

  connect(m_annotationToolBar, &PdfAnnotationToolBar::toolToggled, this,
          [this](const QString &p_tool, bool p_armed) {
            setActiveTool(p_armed ? PdfViewerAdapter::toolFromString(p_tool)
                                  : PdfViewerAdapter::Tool::None);
          });
  connect(m_annotationToolBar, &PdfAnnotationToolBar::colorPicked, this,
          &PdfViewWindow2::setToolColor);
  connect(m_annotationToolBar, &PdfAnnotationToolBar::scalarPicked, this,
          &PdfViewWindow2::setToolScalar);
  connect(m_annotationToolBar, &PdfAnnotationToolBar::opacityPicked, this,
          &PdfViewWindow2::setToolOpacity);

  applySwatchResolvers();
}

void PdfViewWindow2::setActiveTool(PdfViewerAdapter::Tool p_tool) {
  if (auto *a = adapter()) {
    a->setTool(p_tool);
  }
  syncToolBarState();
}

QHash<QString, PdfViewerConfig::ToolOptions> PdfViewWindow2::currentToolOptions() const {
  QHash<QString, PdfViewerConfig::ToolOptions> options;
  auto *configMgr = getServices().get<ConfigMgr2>();
  if (!configMgr) {
    return options;
  }
  const auto &config = configMgr->getEditorConfig().getPdfViewerConfig();
  for (const auto &tool : PdfViewerConfig::toolNames()) {
    options.insert(tool, config.getToolOptions(tool));
  }
  return options;
}

void PdfViewWindow2::applyToolOptions(const QString &p_tool, bool p_isColor, const QString &p_token,
                                      double p_value) {
  auto *configMgr = getServices().get<ConfigMgr2>();
  if (!configMgr) {
    return;
  }
  auto &config = configMgr->getEditorConfig().getPdfViewerConfig();

  if (p_isColor) {
    PdfToolOptionsRouter::applyColor(config, adapter(), p_tool, p_token);
  } else {
    PdfToolOptionsRouter::applyScalar(config, adapter(), p_tool, p_value);
  }
  syncToolBarState();
}

void PdfViewWindow2::setToolColor(const QString &p_tool, const QString &p_token) {
  applyToolOptions(p_tool, /*p_isColor=*/true, p_token, 0.0);
}

void PdfViewWindow2::setToolScalar(const QString &p_tool, double p_value) {
  applyToolOptions(p_tool, /*p_isColor=*/false, QString(), p_value);
}

void PdfViewWindow2::setToolOpacity(const QString &p_tool, double p_value) {
  auto *configMgr = getServices().get<ConfigMgr2>();
  if (!configMgr) {
    return;
  }
  auto &config = configMgr->getEditorConfig().getPdfViewerConfig();
  PdfToolOptionsRouter::applyOpacity(config, adapter(), p_tool, p_value);
  syncToolBarState();
}

void PdfViewWindow2::hydrateToolOptions() {
  auto *configMgr = getServices().get<ConfigMgr2>();
  if (!configMgr) {
    return;
  }
  PdfToolOptionsRouter::hydrate(configMgr->getEditorConfig().getPdfViewerConfig(), adapter());
}

void PdfViewWindow2::applySwatchResolvers() {
  auto *themeService = getServices().get<ThemeService>();
  if (!themeService) {
    return;
  }

  // Captured by pointer, which is safe: ThemeService is constructed before
  // MainWindow2 (src/main.cpp), so reverse destruction tears down every widget
  // holding it first.
  CommentColorSwatch::ColorResolver resolver = [themeService](const QString &p_token) {
    return themeService->commentHighlightColor(p_token);
  };
  const auto borderCss = themeService->paletteColor(QStringLiteral("base#normal#border"));

  if (m_annotationToolBar) {
    m_annotationToolBar->setSwatchResolver(resolver, borderCss);
  }
  if (m_viewer) {
    m_viewer->setSwatchResolver(resolver, borderCss);
  }
}

void PdfViewWindow2::setAuthoringEnabled(bool p_enabled) {
  if (m_annotationToolBar) {
    m_annotationToolBar->setAuthoringEnabled(p_enabled);
  }

  // Disarm whatever was active, or the page would stay in a tool the toolbar
  // can no longer show or cancel.
  if (!p_enabled) {
    setActiveTool(PdfViewerAdapter::Tool::None);
  }
}

void PdfViewWindow2::syncToolBarState() {
  auto *a = adapter();
  if (!a || !m_annotationToolBar) {
    return;
  }

  m_annotationToolBar->syncState(PdfViewerAdapter::toolToString(a->getTool()),
                                 currentToolOptions());
}

void PdfViewWindow2::setupOutlineProvider() {
  m_outlineProvider.reset(new OutlineProvider(nullptr));

  connect(m_outlineProvider.data(), &OutlineProvider::headingClicked, this, [this](int p_idx) {
    if (adapter()) {
      recordJumpOrigin();
      m_recordNextPositionAsJump = true;
      adapter()->scrollToOutlineItem(p_idx);
    }
  });
}

QSharedPointer<OutlineProvider> PdfViewWindow2::getOutlineProvider() const {
  return m_outlineProvider;
}

bool PdfViewWindow2::activateOutlineHeading(int p_index) {
  auto *viewer = adapter();
  if (!isEnabled() || !viewer || p_index < 0 || p_index >= viewer->getOutlineHeadings().size() ||
      viewer->getOutlineHeadings()[p_index].m_index < 0) {
    return false;
  }
  viewer->scrollToOutlineItem(p_index, false);
  return true;
}

QSharedPointer<CommentProvider> PdfViewWindow2::getCommentProvider() const {
  return m_commentProvider;
}

void PdfViewWindow2::setupComments() {
  if (!getBuffer().isFileBacked()) {
    if (auto *a = adapter()) {
      a->setCommentsEditable(false);
    }
    return;
  }
  m_commentProvider.reset(new CommentProvider(nullptr));
  m_commentController = new CommentController(getServices(), this);

  auto *pdfAdapter = adapter();

  // === Controller -> provider (the dock) and the overlay ===
  connect(m_commentController, &CommentController::commentsChanged, this,
          [this](const CommentSet &p_comments) {
            m_commentProvider->setComments(p_comments);
            publishCommentsToViewer();
          });

  connect(m_commentController, &CommentController::selectionChanged, this,
          [this, pdfAdapter](const QString &p_id) {
            m_commentProvider->setSelectedId(p_id);
            if (pdfAdapter && !p_id.isEmpty()) {
              recordJumpOrigin();
              m_recordNextPositionAsJump = true;
              pdfAdapter->scrollToComment(p_id);
            }
          });

  connect(m_commentController, &CommentController::editableChanged, this, [this](bool p_editable) {
    m_commentProvider->setEditable(p_editable);
    // Authoring must be impossible, not merely rejected: a stroke drawn
    // on a read-only file would be dispatched, refused, and leave the
    // user looking at something that was never saved.
    setAuthoringEnabled(p_editable);
    // The overlay needs it too, or a double-click would open an inline editor
    // whose every keystroke the store is going to throw away.
    if (auto *a = adapter()) {
      a->setCommentsEditable(p_editable);
    }
  });

  // The Text tool is a PLACE-then-TYPE gesture, and the typing half lives on
  // the page. Connected after commentsChanged above, so the overlay already
  // holds the new comment by the time the editor is opened on it.
  connect(m_commentController, &CommentController::commentAdded, this,
          &PdfViewWindow2::beginInlineTextEdit);

  connect(m_commentController, &CommentController::failed, this, [this](const QString &p_message) {
    // Surfaced without touching the buffer's modified state: comments are not
    // buffer content, and the PDF itself genuinely never changes.
    qWarning() << "PdfViewWindow2: comment store error:" << p_message;
    if (!m_commentBanner) {
      m_commentBanner = new InlineBanner(InlineBanner::Severity::Error, p_message, this);
      addTopWidget(m_commentBanner);
    } else {
      m_commentBanner->setText(p_message);
      m_commentBanner->show();
    }
  });

  // === Overlay (view) -> controller ===
  if (pdfAdapter) {
    connect(pdfAdapter, &PdfViewerAdapter::addCommentRequested, m_commentController,
            &CommentController::addComment);
    connect(pdfAdapter, &PdfViewerAdapter::selectCommentRequested, m_commentController,
            &CommentController::selectComment);
    connect(pdfAdapter, &PdfViewerAdapter::deleteCommentRequested, m_commentController,
            &CommentController::deleteComment);
    connect(pdfAdapter, &PdfViewerAdapter::setCommentTextRequested, m_commentController,
            &CommentController::setCommentText);
    connect(pdfAdapter, &PdfViewerAdapter::moveCommentRequested, m_commentController,
            &CommentController::moveComment);
  }

  // === Page context menu (view) -> overlay ===
  // The discoverable way to create a highlight. It has to round-trip through
  // the adapter because only the web side knows what is selected and where.
  //
  // It goes through the SAME router the toolbar menu uses, so the pick is also
  // persisted as the highlight tool's colour and the two pickers cannot
  // disagree.
  connect(m_viewer, &PdfViewer::highlightSelectionRequested, this, [this](const QString &p_color) {
    if (m_documentResetPending || m_contextMenuGeneration != getBufferGeneration()) {
      return;
    }
    auto *configMgr = getServices().get<ConfigMgr2>();
    if (!configMgr) {
      return;
    }
    PdfToolOptionsRouter::captureHighlight(configMgr->getEditorConfig().getPdfViewerConfig(),
                                           adapter(), p_color);
    syncToolBarState();
  });

  // === Dock (view) -> controller ===
  connect(m_commentProvider.data(), &CommentProvider::activateRequested, m_commentController,
          &CommentController::selectComment);
  connect(m_commentProvider.data(), &CommentProvider::textEditRequested, m_commentController,
          &CommentController::setCommentText);
  connect(m_commentProvider.data(), &CommentProvider::colorChangeRequested, m_commentController,
          &CommentController::setCommentColor);
  connect(m_commentProvider.data(), &CommentProvider::deleteRequested, m_commentController,
          &CommentController::deleteComment);
  connect(m_commentProvider.data(), &CommentProvider::flushBeforeExportRequested, this,
          [this](bool *p_ok) {
            if (!flushPendingReaderComments() && p_ok) {
              *p_ok = false;
            }
          });

  const auto &buffer = getBuffer();
  m_commentController->setActiveFile(buffer.isValid() ? buffer.nodeId() : NodeIdentifier());
  registerReaderFlushParticipant();

  // The web side can leave a tool by itself (Esc, or the one-shot Text tool
  // completing), so the toolbar follows the adapter rather than assuming its
  // own toggles are authoritative.
  if (pdfAdapter) {
    connect(pdfAdapter, &PdfViewerAdapter::toolFinished, this, &PdfViewWindow2::syncToolBarState);

    // BEFORE the first ready transition, so the reload latch republishes the
    // persisted settings rather than the adapter's own defaults.
    hydrateToolOptions();
  }
  syncToolBarState();
}

void PdfViewWindow2::registerReaderFlushParticipant() {
  m_readerFlushLease.reset();
  auto *comments = getServices().get<CommentService>();
  const auto &buffer = getBuffer();
  if (!comments || !buffer.isValid() || buffer.nodeId().isVirtual()) {
    return;
  }
  m_readerFlushLease = comments->registerFlushParticipant(
      buffer.nodeId(), [guard = QPointer<PdfViewWindow2>(this)]() {
        // CommentService treats a failed participant as a failed checkpoint.
        if (guard && !guard->flushPendingReaderComments()) {
          throw std::runtime_error("PDF comment draft could not be read");
        }
      });
}

bool PdfViewWindow2::flushPendingReaderComments() {
  if (!getBuffer().isFileBacked()) {
    return true;
  }
  if (m_documentResetPending) {
    // The incoming document is not exposed to JavaScript yet; only the dock
    // can have edits, and its controller is already a flush participant.
    return true;
  }
  if (!m_viewer || !m_commentController) {
    return false;
  }

  // Free-text typing has a JS debounce as well as the controller's save timer.
  // Snapshot its last streamed body before the durable checkpoint, not during
  // pagehide after that checkpoint. Apply the returned body synchronously so
  // correctness does not depend on WebChannel/JavaScript callback ordering.
  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
  const QPointer<PdfViewWindow2> guard(this);
  const QPointer<QEventLoop> loopGuard(&loop);
  const auto generation = getBufferGeneration();
  const auto node = getBuffer().nodeId();
  bool completed = false;
  bool succeeded = false;
  timeout.start(1000);
  m_viewer->page()->runJavaScript(
      QStringLiteral(R"JS((function() {
        const core = window.vxcore;
        if (!core || !core.editingCommentId) return {};
        if (core.currentFreeTextEditText() === null) return null;
        core.flushFreeTextDraft();
        return typeof core.editingFlushedText === 'string'
          ? { id: core.editingCommentId, text: core.editingFlushedText } : {};
      })())JS"),
      [guard, loopGuard, generation, node, &completed, &succeeded](const QVariant &p_result) {
        // The callback can outlive the bounded wait or the window itself.
        if (!loopGuard) {
          return;
        }
        completed = true;
        if (guard && guard->getBufferGeneration() == generation &&
            guard->getBuffer().nodeId() == node && p_result.canConvert<QVariantMap>()) {
          const auto draft = p_result.toMap();
          const auto id = draft.value(QStringLiteral("id"));
          const auto text = draft.value(QStringLiteral("text"));
          if (draft.isEmpty() ||
              (id.typeId() == QMetaType::QString && text.typeId() == QMetaType::QString)) {
            if (!draft.isEmpty()) {
              guard->adapter()->requestSetCommentText(id.toString(), text.toString());
            }
            if (guard) {
              guard->m_commentController->flushPendingSave();
              succeeded = true;
            }
          }
        }
        loopGuard->quit();
      });
  if (!completed) {
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
  return succeeded;
}

void PdfViewWindow2::handleNodeRetargeted(const NodeIdentifier &p_newNodeId) {
  // Without this the controller keeps saving to the pre-rename path: the sidecar
  // visible under the new name would silently stop receiving edits.
  if (m_commentController) {
    m_commentController->retargetActiveFile(p_newNodeId);
  }
  m_readerFlushLease.retarget(p_newNodeId, 0);
}

void PdfViewWindow2::publishCommentsToViewer() {
  auto *pdfAdapter = adapter();
  if (!pdfAdapter || !m_commentController) {
    return;
  }

  QJsonArray payload;
  for (const auto &comment : m_commentController->getComments().m_comments) {
    payload.append(comment.toJson());
  }
  pdfAdapter->setComments(payload);
}

void PdfViewWindow2::beginInlineTextEdit(const QString &p_id) {
  auto *pdfAdapter = adapter();
  if (!pdfAdapter || !m_commentController) {
    return;
  }

  const auto &comments = m_commentController->getComments();
  const int idx = comments.indexOfId(p_id);
  if (idx < 0) {
    return;
  }

  const auto &comment = comments.m_comments[idx];
  if (comment.m_anchor.value(QStringLiteral("type")).toString() != PdfFreeTextAnchor::type()) {
    // A highlight or a stroke has no on-page body; its note is written in the
    // dock.
    return;
  }

  pdfAdapter->beginCommentTextEdit(p_id);
}

void PdfViewWindow2::setupViewer() {
  Q_ASSERT(!m_viewer);

  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &editorConfig = configMgr->getEditorConfig();
  const auto &pdfViewerConfig = editorConfig.getPdfViewerConfig();

  m_controller->checkAndUpdateConfigRevision();

  auto *themeService = getServices().get<ThemeService>();

  // Prepare the PDF.js HTML template via HtmlTemplateService (DI, not legacy singleton).
  // The theme styles are RESOLVED here, in the view layer, and passed down as
  // plain content — HtmlTemplateService must stay free of GUI dependencies.
  auto *tmplService = getServices().get<HtmlTemplateService>();
  tmplService->updatePdfViewerTemplate(pdfViewerConfig, pdfThemeCss(*themeService),
                                       themeService->fetchWebStyleSheet());

  auto *pdfAdapter = new PdfViewerAdapter(nullptr);
  auto *profileService = getServices().get<WebEngineProfileService>();
  m_viewer = new PdfViewer(
      configMgr, pdfAdapter, themeService->getBaseBackground(), 1.0, this,
      profileService ? profileService->profile() : nullptr,
      [themeService](const QString &p_token) {
        return themeService->commentHighlightColor(p_token);
      },
      themeService->paletteColor(QStringLiteral("base#normal#border")));
  m_viewer->installEventFilter(this);
  connect(pdfAdapter, &PdfViewerAdapter::viewerStateChanged, this,
          &PdfViewWindow2::tryRestorePosition);
  connect(pdfAdapter, &PdfViewerAdapter::ready, this, &PdfViewWindow2::tryRestorePosition);
  connect(pdfAdapter, &PdfViewerAdapter::positionChanged, this, [this]() {
    if (m_documentResetPending || m_documentToken.isEmpty() || !m_pendingPosition.isEmpty()) {
      return;
    }
    if (m_suppressNextPositionChange) {
      m_suppressNextPositionChange = false;
      return;
    }
    const bool forceNew = std::exchange(m_recordNextPositionAsJump, false);
    recordPositionHistory(forceNew);
  });
  connect(m_viewer, &WebViewer::localFileOpenRequested, this, [this](const QUrl &p_url) {
    if (getBuffer().isFileBacked()) {
      QDesktopServices::openUrl(QUrl::fromLocalFile(p_url.toLocalFile()));
    }
  });

  // Escape leaves presentation mode. Driven entirely from Qt: see
  // togglePresentationMode() for why pdf.js's own HTML5-fullscreen presentation
  // mode is not used.
  connect(this, &ViewWindow2::viewFullScreenExitRequested, this,
          [this]() { setPresentationMode(false); });

  // Outline pipeline: PDF bookmarks -> OutlineProvider.
  connect(pdfAdapter, &PdfViewerAdapter::outlineChanged, this, [this]() {
    m_outlineProvider->setOutline(outlineFromHeadings(adapter()->getOutlineHeadings()));
  });
}

// ============ Printing is deliberately not offered ============
//
// A pdf.js viewer cannot be printed reliably from Qt, and a Print button that
// produces a blank or partial document is worse than no Print button. The
// user's PDF is a file on disk; the OS reader prints it correctly.
//
// The two obvious routes are both broken:
//
//   * QWebEngineView::print() alone prints the LIVE DOM, which holds only the
//     pages Chromium has scrolled into view. pdf.js's print service -- the
//     thing that renders every page into #printContainer -- is unreachable
//     that way: pdf.js installs a `beforeprint` listener that calls
//     stopImmediatePropagation() on any event whose detail is not "custom"
//     (web/viewer.mjs:14134), and the native beforeprint Qt fires is exactly
//     that.
//
//   * Driving pdf.js's own window.print() first and printing from
//     QWebEngineView::printRequested does reach the print service, but races
//     it: performPrint() calls abort() on a hardcoded 20 ms timer
//     (web/viewer.mjs:14052), which empties #printContainer and revokes every
//     page's blob URL, while QWebEngineView::print() is asynchronous and gives
//     no signal that Chromium has captured the DOM. Nothing on the Qt side can
//     win that race deterministically.
//
// Closing the gap needs either a patch to the vendored pdf.js (which every
// upgrade would have to re-apply) or a VNote-owned print pipeline -- most
// plausibly rendering the file with QPdfDocument and painting it onto a
// QPrinter, with no pdf.js involvement at all. Until one of those exists, the
// action is omitted rather than shipped dead.
bool PdfViewWindow2::isPrintSupported() const { return false; }

QString PdfViewWindow2::getLatestContent() const { return QString(); }

QJsonObject PdfViewWindow2::capturePersistentViewStates() const {
  auto *a = adapter();
  if (!a || m_documentResetPending || m_documentToken.isEmpty() || !m_pendingPosition.isEmpty()) {
    return {};
  }
  auto state = a->capturePersistentViewState();
  if (state.isEmpty()) {
    return {};
  }
  if (!m_prePresentationZoom.isEmpty()) {
    state.insert(QStringLiteral("zoom"), m_prePresentationZoom);
    state.insert(QStringLiteral("scrollMode"), m_prePresentationScrollMode);
  }
  return {{QStringLiteral("pdf"), state}};
}

void PdfViewWindow2::restorePersistentViewStates(const QJsonObject &p_states) {
  m_pendingPosition = p_states.value(QStringLiteral("pdf")).toObject();
  tryRestorePosition();
}

ViewPositionHistory::Entry PdfViewWindow2::captureHistoryPosition() const {
  auto *a = adapter();
  if (!a || m_documentResetPending || m_documentToken.isEmpty()) {
    return {};
  }
  const auto state = a->capturePersistentViewState();
  if (state.isEmpty()) {
    return {};
  }
  ViewPositionHistory::Entry entry;
  entry.m_mode = ViewWindowMode::Read;
  entry.m_anchorKey = QStringLiteral("pdf:%1").arg(state.value(QStringLiteral("page")).toInt());
  entry.m_customState = state;
  return entry;
}

bool PdfViewWindow2::restoreHistoryPosition(const ViewPositionHistory::Entry &p_entry) {
  auto *a = adapter();
  if (!a || m_documentResetPending || m_documentToken.isEmpty() || !p_entry.hasCustomState()) {
    return false;
  }
  m_suppressNextPositionChange = true;
  if (!a->navigateToPosition(p_entry.m_customState)) {
    m_suppressNextPositionChange = false;
    return false;
  }
  return true;
}

void PdfViewWindow2::tryRestorePosition() {
  if (m_pendingPosition.isEmpty() || m_documentResetPending) {
    return;
  }
  auto *a = adapter();
  if (!a || !persistentRestoreAllowed() || isViewFullScreen() || a->isViewerReplayPending()) {
    m_pendingPosition = {};
    return;
  }
  if (m_documentToken.isEmpty() || !a->isReady() || !a->getViewerState().m_valid) {
    return;
  }
  const auto position = std::exchange(m_pendingPosition, QJsonObject());
  a->restorePersistentViewState(position);
}

void PdfViewWindow2::setMode(ViewWindowMode p_mode) {
  Q_UNUSED(p_mode);
  // File-open settings may request Edit; PDFs always remain read-only.
  m_mode = ViewWindowMode::Read;
}

void PdfViewWindow2::handleEditorConfigChange() {
  // Always update layout mode (WidgetConfig changes don't affect editor config revision).
  ViewWindow2::handleEditorConfigChange();

  if (m_controller->checkAndUpdateConfigRevision()) {
    auto *configMgr = getServices().get<ConfigMgr2>();
    const auto &editorConfig = configMgr->getEditorConfig();
    const auto &pdfViewerConfig = editorConfig.getPdfViewerConfig();

    auto *themeService = getServices().get<ThemeService>();
    auto *tmplService = getServices().get<HtmlTemplateService>();
    tmplService->updatePdfViewerTemplate(pdfViewerConfig, pdfThemeCss(*themeService),
                                         themeService->fetchWebStyleSheet());
  }
}

void PdfViewWindow2::handleThemeChanged() {
  ViewWindow2::handleThemeChanged();

  if (!m_viewer) {
    return;
  }

  // Force-regenerate PDF template (theme may have changed background colors in CSS,
  // and the comment highlight custom properties are theme-resolved).
  auto *configMgr = getServices().get<ConfigMgr2>();
  const auto &pdfViewerConfig = configMgr->getEditorConfig().getPdfViewerConfig();
  auto *themeService = getServices().get<ThemeService>();
  auto *tmplService = getServices().get<HtmlTemplateService>();
  tmplService->updatePdfViewerTemplate(pdfViewerConfig, pdfThemeCss(*themeService),
                                       themeService->fetchWebStyleSheet(), /*p_force=*/true);

  // Update WebEngine page background color.
  m_viewer->page()->setBackgroundColor(themeService->getBaseBackground());
  m_presentationBackground = QColor(themeService->paletteColor(QStringLiteral("base#content#bg")));
  update();

  // The colour chips are theme-dependent, and the BORDER travels as a value
  // rather than a callback, so both must be re-supplied — not merely redrawn.
  applySwatchResolvers();

  // Reload the viewer content with the new template.
  syncEditorFromBuffer();
}

void PdfViewWindow2::setModified(bool p_modified) { Q_UNUSED(p_modified); }

void PdfViewWindow2::releaseBufferResources() {
  m_suppressNextPositionChange = false;
  m_recordNextPositionAsJump = false;
  m_pendingPosition = {};
  setPresentationMode(false);
  m_presentationFitTimer.stop();
  m_presentationFitOnEntry = false;
  m_prePresentationZoom.clear();
  m_prePresentationScrollMode = 0;

  m_documentResetPending = true;
  disconnect(m_documentResetConnection);
  if (m_viewer) {
    m_viewer->hide();
    for (auto *menu : findChildren<QMenu *>()) {
      menu->close();
    }
    auto *channel = m_viewer->page()->webChannel();
    // Keep the page's transport bound once; only retire the document's object.
    channel->deregisterObject(adapter());
    m_viewer->stop();
  }
  revokeDocumentToken();
  if (auto *a = adapter()) {
    a->resetForNewDocument();
  }

  // The base has already obtained the outgoing file's durable checkpoint.
  // Detach the controller before any new identity can reach the retained page.
  m_readerFlushLease.reset();
  if (m_commentController) {
    m_commentController->setActiveFile(NodeIdentifier());
  }
  if (m_commentBanner) {
    m_commentBanner->hide();
  }
  setAuthoringEnabled(false);
  syncToolBarState();
}

void PdfViewWindow2::bindBufferResources() {
  if (m_commentController) {
    const auto &buffer = getBuffer();
    m_commentController->setActiveFile(buffer.isValid() ? buffer.nodeId() : NodeIdentifier());
  }
  registerReaderFlushParticipant();
  if (!m_viewer) {
    return;
  }

  // Merely setting not-ready cannot reject a late QWebChannel call from A:
  // the same adapter now represents B. Keep it deregistered until an inert
  // document has replaced A, including its selection and JS callbacks.
  // The viewer, page, channel transport and toolbar all survive this navigation.
  const auto generation = getBufferGeneration();
  const auto resetUrl = QUrl::fromEncoded(
      QByteArrayLiteral("data:text/html,") +
      QUrl::toPercentEncoding(QStringLiteral("<!--vnote-pdf-%1-->").arg(generation)));
  m_documentResetConnection =
      connect(m_viewer->page(), &QWebEnginePage::loadingChanged, this,
              [this, generation, resetUrl](const QWebEngineLoadingInfo &p_info) {
                if (generation != getBufferGeneration() || p_info.url() != resetUrl ||
                    p_info.status() == QWebEngineLoadingInfo::LoadStartedStatus) {
                  return;
                }
                disconnect(m_documentResetConnection);
                if (p_info.status() != QWebEngineLoadingInfo::LoadSucceededStatus) {
                  showMessage(tr("Unable to load PDF document"));
                  return;
                }
                // Calls already queued from the outgoing page can recapture its replay
                // during retirement. Reset again now that the inert document owns the page.
                adapter()->resetForNewDocument();
                auto *channel = m_viewer->page()->webChannel();
                channel->registerObject(QStringLiteral("vxAdapter"), adapter());
                m_documentResetPending = false;
                syncEditorFromBuffer();
                m_viewer->show();
              });
  m_viewer->load(resetUrl);
}

void PdfViewWindow2::syncEditorFromBuffer() {
  if (m_documentResetPending) {
    return;
  }

  // Every path below reloads (or blanks) the page. The adapter outlives the web
  // page and WebViewAdapter::setReady() early-returns when already ready, so
  // without this the previous document's headings would linger until the new
  // page happens to publish its own. clearOutline() -> outlineChanged -> the
  // provider is emptied for free.
  //
  // setReady(false) is the page-generation handshake: the replacement page's
  // setReady(true) would otherwise be a no-op and nothing queued would ever be
  // republished to the replacement page through the retained QWebChannel.
  if (auto *pdfAdapter = adapter()) {
    // Invalidate the retired URL even if registering the next document fails. A pdf.js
    // pagesdestroy within a live URL, by contrast, does not retire its token.
    pdfAdapter->setViewerDocumentToken({});
    pdfAdapter->clearOutline();
    pdfAdapter->clearComments();
    // Drops the DOCUMENT-dependent viewer state (page count, validity) and ARMS
    // the page/zoom/rotation/mode replay. The replay VALUES deliberately
    // survive: this runs on every reload, and a theme switch is a reload -- so
    // without it a theme change would silently jump back to page 1.
    pdfAdapter->clearViewerState();
    // The find highlight belongs to the page being torn down.
    pdfAdapter->clearFind();
    pdfAdapter->setReady(false);
  }
  // Re-disables every viewer control until the replacement document reports a
  // state.
  syncViewerToolBarState();

  // Replace-then-revoke: the new token is registered before the old one is
  // dropped, so the two can never collide and a failed registration leaves the
  // window blank rather than pointing at a stale document.
  const auto previousToken = m_documentToken;
  m_documentToken.clear();

  auto *profileService = getServices().get<WebEngineProfileService>();

  const auto &buffer = getBuffer();
  if (buffer.isValid() && profileService) {
    auto *tmplService = getServices().get<HtmlTemplateService>();
    const auto &templateHtml = tmplService->getPdfViewerTemplate();

    if (!templateHtml.isEmpty()) {
      if (buffer.isMemoryBacked()) {
        VxCoreError error = VXCORE_OK;
        auto content = buffer.getContentRaw(&error);
        if (error == VXCORE_OK) {
          m_documentToken = profileService->registerPdfDocument(std::move(content));
        }
      } else if (buffer.isFileBacked()) {
        const auto contentPath = m_controller->buildAbsolutePath(buffer.nodeId());
        m_documentToken = profileService->registerPdfDocument(contentPath);
      }
      auto urlState = PdfViewWindowController::preparePdfUrl(m_documentToken);
      if (urlState.valid) {
        adapter()->setViewerDocumentToken(m_documentToken);
        m_viewer->load(urlState.templateUrl);
      } else {
        m_viewer->setHtml(QString());
      }
    } else {
      m_viewer->setHtml(QString());
    }
  } else {
    m_viewer->setHtml(QString());
  }

  if (!previousToken.isEmpty() && profileService) {
    profileService->unregisterPdfDocument(previousToken);
  }

  // Re-latch the current set onto the (not-yet-ready) replacement page. The
  // adapter publishes it exactly once when the replacement page becomes ready.
  publishCommentsToViewer();
}

void PdfViewWindow2::revokeDocumentToken() {
  if (m_documentToken.isEmpty()) {
    return;
  }
  if (auto *profileService = getServices().get<WebEngineProfileService>()) {
    profileService->unregisterPdfDocument(m_documentToken);
  }
  m_documentToken.clear();
}

void PdfViewWindow2::scrollUp() {
  if (auto *a = adapter()) {
    a->scroll(true);
  }
}

void PdfViewWindow2::scrollDown() {
  if (auto *a = adapter()) {
    a->scroll(false);
  }
}

void PdfViewWindow2::zoom(bool p_zoomIn) {
  if (auto *a = adapter()) {
    a->stepZoom(p_zoomIn);
  }
}

// ============ Presentation mode ============
//
// Driven entirely from Qt, and deliberately NOT through pdf.js's own
// presentation mode.
//
// pdf.js builds that on HTML5 fullscreen, and Chromium requires transient
// renderer USER ACTIVATION for requestFullscreen(). A click on a Qt QAction
// relayed over QWebChannel carries none, so the request is refused -- and
// pdf.js swallows the rejected promise, which makes the whole feature a
// silently dead button. (pdf.js does not even CONSTRUCT its presentation-mode
// object unless `document.fullscreenEnabled` is true, which additionally
// requires QWebEngineSettings::FullScreenSupportEnabled; see the note in
// webviewer.h for why that is not turned on globally.)
//
// VNote promotes the whole ViewWindow, retaining its toolbar and Find layout.
// The adapter supplies page-fit + page-at-a-time scrolling; confirmed exit
// restores the captured zoom and scroll mode through viewFullScreenChanged.

void PdfViewWindow2::togglePresentationMode() {
  setPresentationMode(!isViewFullScreen());
  m_viewerToolBar->setPresentationMode(isViewFullScreen());
}

void PdfViewWindow2::setPresentationMode(bool p_on) {
  if (p_on == isViewFullScreen()) {
    return;
  }

  auto *a = adapter();

  if (p_on) {
    if (!a || !a->getViewerState().m_valid) {
      // No document: a fullscreen blank page is worse than an inert button.
      return;
    }
    // Captured BEFORE the switch, so leaving restores what the user was
    // actually looking at rather than a hardcoded default.
    m_prePresentationZoom = a->getViewerState().m_scaleValue;
    m_prePresentationScrollMode = a->getViewerState().m_scrollMode;

    if (!setViewFullScreen(true)) {
      m_prePresentationZoom.clear();
      return;
    }
    m_presentationFitOnEntry = true;
    m_presentationFitTimer.start();
    return;
  }

  setViewFullScreen(false);
}

bool PdfViewWindow2::eventFilter(QObject *p_obj, QEvent *p_event) {
  if (p_obj == m_viewer && p_event->type() == QEvent::ContextMenu) {
    m_contextMenuGeneration = getBufferGeneration();
  }

  // Watch the viewport, not only the outer window: Find and banners resize it too.
  if (p_obj == m_viewer && p_event->type() == QEvent::Resize && isViewFullScreen() &&
      !m_presentationFitTimer.isActive()) {
    auto *a = adapter();
    if (a && a->getViewerState().m_valid &&
        a->getViewerState().m_scaleValue == QStringLiteral("page-fit")) {
      m_presentationFitTimer.start();
    }
  }
  return ViewWindow2::eventFilter(p_obj, p_event);
}

void PdfViewWindow2::paintEvent(QPaintEvent *p_event) {
  ViewWindow2::paintEvent(p_event);
  if (isViewFullScreen()) {
    // The whole toolbar (including its background) already has an opacity
    // effect. A matching toolbar-colored parent makes only the buttons look
    // faded, so composite it against the theme's content surface instead.
    QPainter painter(this);
    painter.fillRect(rect(), m_presentationBackground);
  }
}

// ============ Find and Replace ============
//
// VNote's find bar drives pdf.js's findController rather than
// QWebEngineView::findText, because pdf.js builds a text layer only for VISIBLE
// pages -- a native find would silently miss every page never scrolled into
// view.

void PdfViewWindow2::handleFindTextChanged(const QString &p_text, FindOptions p_options) {
  if (!(p_options & FindOption::IncrementalSearch)) {
    return;
  }
  if (auto *a = adapter()) {
    a->findText(QStringList(p_text), p_options);
  }
}

void PdfViewWindow2::handleFindNext(const QStringList &p_texts, FindOptions p_options) {
  if (auto *a = adapter()) {
    recordJumpOrigin();
    m_recordNextPositionAsJump = true;
    a->findText(p_texts, p_options);
  }
}

void PdfViewWindow2::handleFindAndReplaceWidgetOpened() {
  // A PDF is never written, so Replace has nothing to do -- and the base class's
  // handleReplace/handleReplaceAll are no-ops, so leaving the buttons live would
  // make them silently do nothing. Regular expressions are unsupported by
  // pdf.js's findController and are refused on the JS side; disabling the box
  // says so before the user tries.
  setFindAndReplaceReplaceEnabled(false);
  setFindAndReplaceOptionsEnabled(FindOption::RegularExpression, false);
}

void PdfViewWindow2::handleFindAndReplaceWidgetClosed() {
  if (auto *a = adapter()) {
    a->clearFind();
  }
}

PdfViewerAdapter *PdfViewWindow2::adapter() const {
  if (m_viewer) {
    return dynamic_cast<PdfViewerAdapter *>(m_viewer->adapter());
  }

  return nullptr;
}
