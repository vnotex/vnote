#include <QtTest>

#include "../helpers/test_environment.h"

#include <QAbstractItemView>
#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QChildEvent>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPointer>
#include <QPrinter>
#include <QPushButton>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QRadioButton>
#include <QRectF>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSemaphore>
#include <QSet>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <QWebChannel>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInfo>
#include <QWebEngineUrlRequestInterceptor>
#include <QWebEngineView>
#include <QWindow>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <memory>

#include <controllers/markdownrendercontroller.h>
#include <controllers/markdownwebjobcontroller.h>
#include <core/clipboarddata.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hooknames.h>
#include <core/mainconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffersavequeue.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/htmltemplateservice.h>
#include <core/services/memorybuffersource.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/services/tagcoreservice.h>
#include <core/sessionconfig.h>
#include <core/theme.h>
#include <export/exporter.h>
#include <export/webviewexporter.h>
#include <gui/services/themeservice.h>
#include <gui/services/vxpdfschemehandler.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/services/webviewservice.h>
#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/markdownutils.h>
#include <vtextedit/previewmgr.h>
#include <vtextedit/vtextedit.h>
#include <vxcore/vxcore.h>
#include <widgets/commentprovider.h>
#include <widgets/dialogs/selectdialog.h>
#include <widgets/dialogs/settings/markdowneditorpage.h>
#include <widgets/dialogs/tableinsertdialog.h>
#include <widgets/editors/markdowneditor.h>
#include <widgets/editors/markdownviewer.h>
#include <widgets/editors/markdownvieweradapter.h>
#include <widgets/editors/markdownviewerpool.h>
#include <widgets/editors/markdownwebjobhost.h>
#include <widgets/editors/previewhelper.h>
#include <widgets/editors/statusbar.h>
#include <widgets/editreaddiscardaction.h>
#include <widgets/imageviewer.h>
#include <widgets/markdownviewwindow2.h>
#include <widgets/outlineprovider.h>
#include <widgets/tableinsertpopup.h>

using namespace vnotex;

namespace tests {
namespace {
// Reopened exports may read only their relocated output folder, never the app's
// installation, profile, source note or network. Native token CSS must stand alone.
class OfflineExportRequests : public QWebEngineUrlRequestInterceptor {
public:
  explicit OfflineExportRequests(const QString &p_directory)
      : m_directory(QDir(p_directory).absolutePath() + QLatin1Char('/')) {}

  void interceptRequest(QWebEngineUrlRequestInfo &p_request) override {
    const auto url = p_request.requestUrl();
    if (url.scheme() == QStringLiteral("data") || url.scheme() == QStringLiteral("blob") ||
        url.scheme() == QStringLiteral("about") ||
        (url.isLocalFile() && url.toLocalFile().startsWith(m_directory, Qt::CaseInsensitive)))
      return;
    m_denied.store(true, std::memory_order_relaxed);
    p_request.block(true);
  }

  bool denied() const { return m_denied.load(std::memory_order_relaxed); }

private:
  const QString m_directory;
  std::atomic_bool m_denied{false};
};

class NativeShell : public QWidget {
public:
  bool m_recreatePending = false;
  bool m_recreated = false;

protected:
  bool eventFilter(QObject *, QEvent *p_event) override {
    if (m_recreatePending && p_event->type() == QEvent::ChildAdded &&
        !static_cast<QChildEvent *>(p_event)->child()->isWidgetType()) {
      // Recreate before the new adapter/viewer has connected page-lifecycle signals.
      m_recreatePending = false;
      const auto state = windowState();
      const bool visible = isVisible();
      QList<QPointer<QWidget>> visibleChildren;
      for (auto *child : findChildren<QWidget *>()) {
        if (child->isVisible()) {
          visibleChildren.append(child);
        }
      }
      destroy();
      create();
      if (auto *handle = windowHandle()) {
        handle->setWindowStates(state);
        setVisible(visible);
        // Windows has native overlay descendants; preserve their prior visibility too.
        for (const auto &child : visibleChildren) {
          if (child && !child->isVisible()) {
            child->show();
          }
        }
        m_recreated = true;
      }
    }
    return false;
  }
};

class Window : public MarkdownViewWindow2 {
public:
  using MarkdownViewWindow2::aboutToClose;
  using MarkdownViewWindow2::handleFindAndReplaceWidgetClosed;
  using MarkdownViewWindow2::handleFindNext;
  using MarkdownViewWindow2::initializeViewerPage;
  using MarkdownViewWindow2::MarkdownViewWindow2;
  using MarkdownViewWindow2::printDocument;
  using MarkdownViewWindow2::setupViewer;
  using ViewWindow2::fetchWordCountInfo;
  using ViewWindow2::isViewFullScreen;
  using ViewWindow2::onFocusGained;
  using ViewWindow2::statusBar;
  ~Window() override {
    getServices().get<BufferService>()->unregisterActiveWriter(getBuffer().id(),
                                                               reinterpret_cast<quintptr>(this));
  }
};

// Block the real shared executor so replacement races do not depend on parse duration.
class PoolBlocker {
public:
  PoolBlocker() : m_previousMaximum(QThreadPool::globalInstance()->maxThreadCount()) {
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    m_future = QtConcurrent::run([this]() {
      m_started.release();
      m_release.acquire();
    });
    m_didStart = m_started.tryAcquire(1, 10000);
  }
  ~PoolBlocker() {
    unblock();
    m_future.waitForFinished();
    QThreadPool::globalInstance()->setMaxThreadCount(m_previousMaximum);
  }
  bool started() const { return m_didStart; }
  void unblock() {
    if (!m_unblocked) {
      m_unblocked = true;
      m_release.release();
    }
  }

private:
  int m_previousMaximum;
  QSemaphore m_started;
  QSemaphore m_release;
  QFuture<void> m_future;
  bool m_didStart = false;
  bool m_unblocked = false;
};

int webViewCount() {
  int count = 0;
  for (auto *widget : QApplication::allWidgets()) {
    count += qobject_cast<QWebEngineView *>(widget) != nullptr;
  }
  return count;
}

QVariant evaluate(QWebEnginePage *p_page, const QString &p_script) {
  struct Result {
    bool finished = false;
    QVariant value;
  };
  const auto result = std::make_shared<Result>();
  p_page->runJavaScript(p_script, [result](const QVariant &p_value) {
    result->value = p_value;
    result->finished = true;
  });
  if (!QTest::qWaitFor([result]() { return result->finished; }, 10000)) {
    return {};
  }
  return result->value;
}

QColor sourceTokenColor(MarkdownEditor *p_editor, int p_line, int p_column = 0) {
  const auto block = p_editor->getTextEdit()->document()->findBlockByNumber(p_line);
  if (block.isValid() && block.layout()) {
    for (const auto &format : block.layout()->formats()) {
      if (format.start <= p_column && p_column < format.start + format.length &&
          format.format.foreground().style() != Qt::NoBrush) {
        return format.format.foreground().color();
      }
    }
  }
  return {};
}

QColor nativeTokenColor(const vte::SyntaxHighlighting::Result &p_result, qsizetype p_offset) {
  for (const auto &token : p_result.tokens) {
    if (token.offset <= p_offset && p_offset < token.offset + token.length) {
      const auto &foreground = p_result.styles.at(token.styleIndex).format.foreground();
      return foreground.style() == Qt::NoBrush ? QColor() : foreground.color();
    }
  }
  return {};
}

void appendDraft(MarkdownEditor *p_editor, const QString &p_text) {
  auto *edit = p_editor->getTextEdit();
  auto cursor = edit->textCursor();
  cursor.movePosition(QTextCursor::End);
  cursor.beginEditBlock();
  cursor.insertText(p_text);
  cursor.endEditBlock();
  edit->setTextCursor(cursor);
}

bool expireHiddenReader(Window &p_window) {
  auto *timer = p_window.findChild<QTimer *>(QStringLiteral("inactiveReaderTimer"));
  if (!timer || p_window.isVisible() || !timer->isActive()) {
    return false;
  }
  QSignalSpy expired(timer, &QTimer::timeout);
  timer->start(20);
  return QTest::qWaitFor([&]() { return expired.count() == 1; }, 5000);
}

bool waitForRenderedHeading(MarkdownViewer *p_viewer, const QString &p_heading) {
  const QPointer<MarkdownViewer> viewer(p_viewer);
  // QTRY re-evaluates its predicate after success. This JavaScript query pumps events,
  // so a subsequent preview generation could invalidate that successful observation.
  return QTest::qWaitFor(
      [&]() {
        if (!viewer || !viewer->adapter()->isDocumentReady()) {
          return false;
        }
        const auto generation = viewer->adapter()->documentGeneration();
        const auto text =
            evaluate(viewer->page(), QStringLiteral("document.body.innerText")).toString();
        return viewer && viewer->adapter()->isDocumentReady() &&
               viewer->adapter()->documentGeneration() == generation && text.contains(p_heading);
      },
      30000);
}

QByteArray longNote() {
  QByteArray source;
  for (int section = 0; section < 36; ++section) {
    source += "# Section " + QByteArray::number(section) + "\n\n";
    source += "- [ ] interactive task\n\n";
    for (int line = 0; line < 12; ++line) {
      source += "Paragraph " + QByteArray::number(section) + ":" + QByteArray::number(line) +
                " with enough text to occupy the reading viewport.\n\n";
    }
  }
  return source;
}
} // namespace

class TestMarkdownViewWindowLazy : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void init();
  void cleanup();
  void obsoleteImagesRespectSavedReferencesAndAttachments();
  void inlineTagSuggestions();
  void attachmentScanUsesLiveMarkdown_data();
  void attachmentScanUsesLiveMarkdown();
  void pasteLinkedImagesRewritesOnlyImageDestinations();
  void fetchImagesPreservesMarkdownAndHtmlAttributes();
  void highlightInReaderAndEditor();
  void highlightSplitButton();
  void highlightTracksSavedSource();
  void highlightDiscardAndReadOnly();
  void highlightRequiresFile();
  void initialMode_data();
  void initialMode();
  void statusPlacementFollowsMode();
  void linkHoverBridgesGaps();
  void sourcePositionRead_data();
  void sourcePositionRead();
  void sourcePositionEdit_data();
  void sourcePositionEdit();
  void sourcePositionRejectsStaleDeferred_data();
  void sourcePositionRejectsStaleDeferred();
  void sourceLinkContextMenu_data();
  void sourceLinkContextMenu();
  void sourceImageContextMenuAndCtrlClick();
  void tableCellImageContextMenuAndResize();
  void copyInPlacePreviewContextMenu();
  void previewTogglesPersistAndRestore();
  void sourceLinksDiscardStaleTargets();
  void noteLinkOpeningReview_data();
  void noteLinkOpeningReview();
  void assistanceBeforeReader();
  void parseToMarkdownIndicatorLifecycle();
  void sourceOnlySyntaxWithoutWebRuntime_data();
  void sourceOnlySyntaxWithoutWebRuntime();
  void mathNoteWithReadyRuntime_data();
  void mathNoteWithReadyRuntime();
  void endpointChangeReplaysCachedMath();
  void firstReaderUsesCurrentDraft_data();
  void firstReaderUsesCurrentDraft();
  void themeAndOptionsPreserveEditor();
  void concealmentMenuPreservesSourceAndPresets();
  void concealmentExperiencePrompt_data();
  void concealmentExperiencePrompt();
  void imagePopupCreatesOnlyRequestedSurface();
  void imagePopupTabSwitchPreservesUpdates_data();
  void imagePopupTabSwitchPreservesUpdates();
  void tableInsertionRoutes_data();
  void tableInsertionRoutes();
  void printUsesCurrentMode_data();
  void printUsesCurrentMode();
  void presentationCreatesReader_data();
  void presentationCreatesReader();
  void presentationHiddenDuringPreparationDoesNotResume();
  void protectedLockWithoutReader();
  void nativeGrammarPolicy_data();
  void nativeGrammarPolicy();
  void staleNativeTaskClickCannotEditNewDraft();
  void nativeRequestsAcrossRetainedReplacement();
  void retainedTaskAndExtractionUseIncomingGeneration();
  void editOnlyReplacementResumesHeadings();
  void unavailableReplacementCannotSaveOutgoingSource();
  void nativeHtmlExportIncludesEnhancements();
  void nativeSyntaxHtmlExport_data();
  void nativeSyntaxHtmlExport();
  void nativeSyntaxHtmlExport_independentSyntaxBackground_data();
  void nativeSyntaxHtmlExport_independentSyntaxBackground();
  void nativeSyntaxHtmlExportFailure();
  void legacyResourcesKeepCustomization();
  void syntaxResourceAvailability_data();
  void syntaxResourceAvailability();
  void hiddenReaderRetainsPageAcrossHosts_data();
  void hiddenReaderRetainsPageAcrossHosts();
  void inactiveTabPreservesDraft_data();
  void inactiveTabPreservesDraft();
  void inactiveTimeoutLivePolicy();
  void hiddenReaderLimit();
  void hiddenReaderLimitDefersWork_data();
  void hiddenReaderLimitDefersWork();
  void dormantModeChanges_data();
  void dormantModeChanges();
  void inactiveReadNavigation_data();
  void inactiveReadNavigation();
  void inactiveReadUnavailableActions();
  void inactiveProtectedResources();
  void printAfterReaderRestoration();
  void warmViewerPoolAdoptionAndIsolation();
  void firstReadRestoresWarmViewerScrollbars();
  void saveAndReadReusesUnchangedDocument();
  void readFirstTaskToggleThenSourceRevert();
  void closeFindInEditClearsRetainedReader();
  void changedFindInEditDoesNotRestoreOldReaderMatches();
  void editModeFirstOpenAnchorJumpWaitsForHeadings();

private:
  Buffer2 openNote(const QString &p_name, const QByteArray &p_source);
  Buffer2 openProtectedNote(const QByteArray &p_source);
  void showWindow(Window &p_window);
  MarkdownEditorConfig &markdownConfig() {
    return m_config->getEditorConfig().getMarkdownEditorConfig();
  }

  VxCoreContextHandle m_context = nullptr;
  QTemporaryDir m_directory;
  ServiceLocator m_services;
  std::unique_ptr<ConfigCoreService> m_configCore;
  std::unique_ptr<ConfigMgr2> m_config;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookIoGate> m_gate;
  std::unique_ptr<SyncWorkQueueManager> m_queues;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<CommentService> m_comments;
  std::unique_ptr<NoteLinkService> m_links;
  std::unique_ptr<FileTypeCoreService> m_linkFileTypes;
  std::unique_ptr<ThemeService> m_theme;
  std::unique_ptr<HtmlTemplateService> m_templates;
  std::unique_ptr<WebEngineProfileService> m_profiles;
  std::unique_ptr<WebViewService> m_webService;
  std::unique_ptr<QMimeData> m_clipboard;
  QJsonObject m_originalConfig;
  QStringList m_appSearchPaths;
  QString m_notebookId;
};

void TestMarkdownViewWindowLazy::initTestCase() {
  vxcore_set_test_mode(1);
  QVERIFY(m_directory.isValid());
}

void TestMarkdownViewWindowLazy::init() {
  m_appSearchPaths = QDir::searchPaths(QStringLiteral("app"));
  const QString rcc = QStringLiteral(VNOTE_TEST_EXTRA_RCC);
  QVERIFY2(QFileInfo::exists(rcc), qPrintable(rcc));
  QDir::setSearchPaths(QStringLiteral("app"), {QFileInfo(rcc).absolutePath()});
  m_clipboard = std::make_unique<QMimeData>();
  const auto *mime = QApplication::clipboard()->mimeData();
  if (mime) {
    for (const auto &format : mime->formats()) {
      m_clipboard->setData(format, mime->data(format));
    }
  }
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_configCore = std::make_unique<ConfigCoreService>(m_context);
  m_config = std::make_unique<ConfigMgr2>(m_configCore.get());
  m_config->init();
  TestEnvironment{}.apply(*m_config);
  // init() establishes the executable prefix; install the real bundled runtime from our build.
  QDir::setSearchPaths(QStringLiteral("app"), {QFileInfo(rcc).absolutePath()});
  m_config->initAfterQtAppStarted();
  QVERIFY(m_config->extraDataCopyFailures().isEmpty());
  m_originalConfig = m_config->getConfig().toJson();
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditOnly);
  markdownConfig().setInplacePreviewEnabled(true);
  markdownConfig().setAutoSectionNumberInEditModeEnabled(false);
  markdownConfig().setAutoFoldPreviewedBlocksEnabled(false);
  markdownConfig().setConcealmentMode(MarkdownEditorConfig::ConcealmentMode::None);
  markdownConfig().setMathRenderer(QStringLiteral("katex"));
  markdownConfig().setFetchImagesInParseAndPaste(false);
  m_hooks = std::make_unique<HookManager>();
  m_gate = std::make_unique<NotebookIoGate>();
  m_queues = std::make_unique<SyncWorkQueueManager>();
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(m_hooks.get());
  m_notebooks->setNotebookIoGate(m_gate.get());
  m_buffers =
      std::make_unique<BufferService>(m_context, m_hooks.get(), m_gate.get(), AutoSavePolicy::None);
  m_buffers->setSyncWorkQueueManager(m_queues.get());
  m_comments = std::make_unique<CommentService>(m_notebooks.get(), m_gate.get(), m_hooks.get());
  m_services.registerService(m_comments.get());
  ThemeServiceConfig themeConfig;
  themeConfig.themeName = QStringLiteral("pure");
  themeConfig.locale = QStringLiteral("en_US");
  const auto pure = QFINDTESTDATA("../../src/data/extra/themes/pure");
  QVERIFY(!pure.isEmpty());
  themeConfig.appDataPath = QFileInfo(QFileInfo(pure).absolutePath()).absolutePath();
  m_theme = std::make_unique<ThemeService>(themeConfig);
  m_templates = std::make_unique<HtmlTemplateService>(m_config.get());
  m_profiles = std::make_unique<WebEngineProfileService>(
      m_directory.filePath(QStringLiteral("profile")), m_config.get(), m_templates.get());
  m_services.registerService(m_configCore.get());
  m_services.registerService(m_config.get());
  m_services.registerService(m_hooks.get());
  m_services.registerService(m_gate.get());
  m_services.registerService(m_queues.get());
  m_services.registerService(m_notebooks.get());
  m_services.registerService(m_buffers.get());
  m_services.registerService(m_theme.get());
  m_services.registerService(m_templates.get());
  m_services.registerService(m_profiles.get());
  m_webService = std::make_unique<WebViewService>(
      m_services, m_profiles->profile(), MarkdownWebJobHost::createSharedRuntime(m_services));
  m_services.registerService(m_webService.get());
  // Same ordering as application integration: one global invalidation before tab refresh.
  connect(m_theme.get(), &ThemeService::themeAboutToChange, m_webService.get(),
          &WebViewService::invalidate);
  const auto notebookPath = m_directory.filePath(
      QStringLiteral("notebook-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
  m_notebookId = m_notebooks->createNotebook(
      notebookPath, QStringLiteral("{\"name\":\"Lazy reader regression\"}"), NotebookType::Bundled);
  QVERIFY(!m_notebookId.isEmpty());
}

void TestMarkdownViewWindowLazy::cleanup() {
  m_webService.reset();
  m_comments.reset();
  m_services.registerService<CommentService>(nullptr);
  m_profiles.reset();
  m_templates.reset();
  m_theme.reset();
  if (m_buffers) {
    m_buffers->cancelProtectedLocking();
  }
  if (m_notebooks && !m_notebookId.isEmpty()) {
    m_notebooks->closeNotebook(m_notebookId);
    m_notebooks->lockAllEncryption();
  }
  if (m_buffers) {
    m_buffers->setNoteLinkService(nullptr);
  }
  m_links.reset();
  m_services.registerService<NoteLinkService>(nullptr);
  m_linkFileTypes.reset();
  m_services.registerService<FileTypeCoreService>(nullptr);
  m_buffers.reset();
  m_notebooks.reset();
  m_queues.reset();
  m_gate.reset();
  m_hooks.reset();
  if (m_config) {
    m_config->updateMainConfig(m_originalConfig);
  }
  m_config.reset();
  m_configCore.reset();
  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
  m_notebookId.clear();
  if (m_clipboard) {
    QApplication::clipboard()->setMimeData(m_clipboard.release());
  }
  QDir::setSearchPaths(QStringLiteral("app"), m_appSearchPaths);
}

Buffer2 TestMarkdownViewWindowLazy::openNote(const QString &p_name, const QByteArray &p_source) {
  if (m_notebooks->createFile(m_notebookId, QString(), p_name).isEmpty()) {
    return {};
  }
  QFile file(m_notebooks->buildAbsolutePath(m_notebookId, p_name));
  if (!file.open(QIODevice::WriteOnly) || file.write(p_source) != p_source.size()) {
    return {};
  }
  file.close();
  return m_buffers->openBuffer({m_notebookId, p_name});
}

Buffer2 TestMarkdownViewWindowLazy::openProtectedNote(const QByteArray &p_source) {
  QString noteId;
  QString stage = QStringLiteral("prepare notebook encryption");
  const auto result =
      QtConcurrent::run([&]() {
        auto setup = m_notebooks->prepareNotebookEncryption(
            m_notebookId, QString(), QByteArrayLiteral("lazy-window-protected-password"));
        if (!setup.isValid())
          return setup.m_error;
        stage = QStringLiteral("acquire notebook maintenance");
        auto maintenance = m_queues->tryAcquireMaintenance({m_notebookId});
        if (!maintenance.isValid())
          return VXCORE_ERR_INVALID_STATE;
        NotebookIoGate::ScopedLock lock(*m_gate, m_notebookId);
        stage = QStringLiteral("commit notebook encryption");
        const auto error = m_notebooks->commitNotebookEncryption(setup);
        if (error != VXCORE_OK)
          return error;
        stage = QStringLiteral("create encrypted note");
        return m_notebooks->createEncryptedNote(m_notebookId, QString(),
                                                QStringLiteral("private.md"),
                                                QStringLiteral("markdown"), p_source, &noteId);
      }).result();
  if (result != VXCORE_OK) {
    qWarning().noquote() << "Protected fixture failed at" << stage << "with" << result
                         << QString::fromUtf8(vxcore_error_message(result))
                         << "notebook root length:"
                         << m_notebooks->buildAbsolutePath(m_notebookId, {}).size();
    return {};
  }
  auto buffer = m_buffers->openBufferByNodeId(noteId);
  if (!buffer.isValid()) {
    qWarning() << "Protected fixture could not open the created note identity" << noteId;
  }
  return buffer;
}

void TestMarkdownViewWindowLazy::showWindow(Window &p_window) {
  p_window.resize(1000, 720);
  p_window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&p_window));
  p_window.activateWindow();
  QApplication::setActiveWindow(&p_window);
  const QPointer<MarkdownEditor> editor = p_window.findChild<MarkdownEditor *>();
  if (editor && editor->isVisible() && editor->isEnabled() &&
      !(p_window.getBuffer().isEncrypted() && m_buffers->isProtectedLocking())) {
    editor->getTextEdit()->setFocus();
    QTRY_VERIFY(editor && editor->getTextEdit()->hasFocus());
  }
  QCoreApplication::processEvents();
}

void TestMarkdownViewWindowLazy::inlineTagSuggestions() {
  TagCoreService tags(m_context);
  m_services.registerService(&tags);
  const auto unregister =
      qScopeGuard([this]() { m_services.registerService<TagCoreService>(nullptr); });
  QVERIFY(tags.createTag(m_notebookId, QStringLiteral("Manual")));
  QVERIFY(tags.createTag(m_notebookId, QStringLiteral("two words")));
  const auto other =
      openNote(QStringLiteral("other.md"),
               "---\ntags: [reading, 工作计划]\n---\n#project/alpha #project/beta #Manual");
  QVERIFY(other.isValid());
  const auto buffer = openNote(QStringLiteral("typing.md"), "Text ");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  edit->moveCursor(QTextCursor::End);
  QTest::keyClicks(edit, "#");
  QTRY_VERIFY(editor->isCompletionActive());
  auto *popup = qobject_cast<QAbstractItemView *>(QApplication::activePopupWidget());
  QVERIFY(popup);
  QStringList names;
  for (int i = 0; i < popup->model()->rowCount(); ++i)
    names.append(popup->model()->index(i, 0).data().toString());
  QCOMPARE(names,
           QStringList({"#Manual", "#project/alpha", "#project/beta", "#reading", "#工作计划"}));
  QTest::keyClicks(popup, "pro");
  QCOMPARE(edit->toPlainText(), QStringLiteral("Text #pro"));
  QVERIFY(popup->isVisible());
  QCOMPARE(popup->model()->rowCount(), 2);
  const auto twoRows = popup->height();
  QTest::keyClicks(popup, "ject/b");
  QCOMPARE(popup->model()->rowCount(), 1);
  QTRY_VERIFY(popup->height() < twoRows);
  QTest::keyClick(popup, Qt::Key_Backspace);
  QCOMPARE(popup->model()->rowCount(), 2);
  QTRY_COMPARE(popup->height(), twoRows);
  QTest::keyClick(popup, Qt::Key_Down);
  QTest::keyClick(popup, Qt::Key_Tab);
  QCOMPARE(edit->toPlainText(), QStringLiteral("Text #project/beta"));
  edit->undo();
  QCOMPARE(edit->toPlainText(), QStringLiteral("Text #project/"));
  QTest::keyClick(edit, Qt::Key_Backspace);
  QTest::keyClicks(edit, "/");
  QTRY_VERIFY(popup->isVisible());
  QTest::keyClick(popup, Qt::Key_Escape);
  QCOMPARE(edit->toPlainText(), QStringLiteral("Text #project/"));
  QTest::keyClicks(edit, " #ma");
  QTRY_VERIFY(popup->isVisible());
  QTest::keyClick(popup, Qt::Key_Return);
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral(" #Manual")));
  QTest::keyClicks(edit, " #ma");
  QTRY_VERIFY(popup->isVisible());
  QTest::keyClick(popup, Qt::Key_Enter, Qt::KeypadModifier);
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral(" #Manual #Manual")));
  QTest::keyClicks(edit, " #rea");
  QTRY_VERIFY(popup->isVisible());
  QTest::mouseClick(popup->viewport(), Qt::LeftButton, Qt::NoModifier,
                    popup->visualRect(popup->currentIndex()).center());
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral(" #reading")));

  QTest::keyClicks(edit, " #");
  QTRY_VERIFY(popup->isVisible());
  QInputMethodEvent preedit(QStringLiteral("gong"), {});
  QApplication::sendEvent(edit, &preedit);
  QVERIFY(!popup->isVisible());
  QInputMethodEvent commit;
  commit.setCommitString(QStringLiteral("工作"));
  QApplication::sendEvent(edit, &commit);
  QTRY_VERIFY(popup->isVisible());
  QTest::keyClick(popup, Qt::Key_Down);
  QTest::keyClick(popup, Qt::Key_Tab);
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral(" #工作计划")));
  QVERIFY(m_notebooks->getFileInfo(m_notebookId, QStringLiteral("typing.md"))
              .value("tags")
              .toArray()
              .isEmpty());

  QTest::keyClicks(edit, " #pro");
  QTest::keyClick(edit, Qt::Key_Escape);
  QSignalSpy parsed(editor->getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted);
  QTRY_VERIFY(!parsed.isEmpty());
  QVERIFY(!popup->isVisible());
  QTest::keyClick(edit, Qt::Key_Return);
  QTest::keyClicks(edit, "#");
  QTRY_VERIFY(popup->isVisible());
  QTest::keyClick(popup, Qt::Key_Space);
  QVERIFY(!popup->isVisible());
  QTest::keyClicks(edit, "Heading");
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral("\n# Heading")));
  QTest::keyClicks(edit, " #pr");
  QTRY_VERIFY(popup->isVisible());
  QTest::keyClicks(popup, "z");
  QVERIFY(!popup->isVisible());
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral(" #prz")));
  QTest::keyClicks(edit, " #rea");
  QTRY_VERIFY(popup->isVisible());
  edit->moveCursor(QTextCursor::Left);
  QVERIFY(!popup->isVisible());
  edit->moveCursor(QTextCursor::End);
  QTest::keyClicks(edit, " #ma");
  QTRY_VERIFY(popup->isVisible());
  editor->setReadOnly(true);
  QVERIFY(!popup->isVisible());
  editor->setReadOnly(false);

  MarkdownEditorPage page(m_services);
  page.load();
  auto *automatic = page.findChild<QCheckBox *>(QStringLiteral("autoTagCompletionCheckBox"));
  QVERIFY(automatic && automatic->isChecked());
  automatic->click();
  QVERIFY(page.save());
  editor->updateFromConfig();
  QTest::keyClicks(edit, " #pro");
  parsed.clear();
  QTRY_VERIFY(!parsed.isEmpty());
  QVERIFY(!editor->isCompletionActive());
  QTest::keyClicks(edit, " Tex");
  QTest::keyClick(edit, Qt::Key_N, Qt::ControlModifier);
  QTRY_VERIFY(editor->isCompletionActive());
  QCOMPARE(QApplication::activePopupWidget(), popup);
  QCOMPARE(popup->currentIndex().data().toString(), QStringLiteral("Text"));
  QTest::keyClick(popup, Qt::Key_Return);
  QVERIFY(edit->toPlainText().endsWith(QStringLiteral(" #pro Text")));
  automatic->click();
  QVERIFY(page.save());
  editor->updateFromConfig();
  QTest::keyClicks(edit, " #pro");
  QTRY_VERIFY(editor->isCompletionActive());
  QCOMPARE(QApplication::activePopupWidget(), popup);
  QCOMPARE(popup->currentIndex().data().toString(), QStringLiteral("#project/alpha"));
  editor->setBuffer2(nullptr);
  QVERIFY(!popup->isVisible());
}

void TestMarkdownViewWindowLazy::pasteLinkedImagesRewritesOnlyImageDestinations() {
  markdownConfig().setRichPasteByDefaultEnabled(true);
  const auto buffer = openNote(QStringLiteral("paste.md"), "before");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  edit->selectAll();
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  QImage pixels(3, 5, QImage::Format_RGB32);
  pixels.fill(Qt::blue);
  QVERIFY(pixels.save(directory.filePath(QStringLiteral("a_b.png"))));
  const auto source =
      QStringLiteral("前\U0001F600 ![a](a\\_b.png \"caption\") ![b][id] ![c][id]\n\n"
                     "<img src=a_b.png class='keep'>\n\n"
                     "[id]: <a_b.png> \"title\"\n\n"
                     "![d][shared] [download][shared]\n\n[shared]: a_b.png\n");
  auto *mime = new QMimeData();
  mime->setData(c_contentSourceMimeType, directory.path().toUtf8());
  mime->setText(source);
  QApplication::clipboard()->setMimeData(mime);
  bool chose = false, summary = false;
  QTimer answer;
  connect(&answer, &QTimer::timeout, this, [&]() {
    auto *modal = QApplication::activeModalWidget();
    if (auto *dialog = qobject_cast<SelectDialog *>(modal)) {
      auto *list = dialog->findChild<QListWidget *>();
      if (list) {
        chose = true;
        QTest::keyClick(list, Qt::Key_A);
      } else {
        dialog->reject();
      }
    } else if (auto *box = qobject_cast<QMessageBox *>(modal)) {
      summary = box->detailedText().contains(QLatin1String("reference-style link"));
      box->accept();
    }
  });
  answer.start(10);
  QVERIFY(edit->canPaste());
  edit->paste();
  answer.stop();
  QVERIFY(chose && summary);
  const auto text = edit->toPlainText();
  const auto images = vte::MarkdownUtils::fetchImageLinks(text, buffer.getResourceBasePath(),
                                                          vte::MarkdownLink::LocalRelativeInternal);
  QVERIFY(!images.isEmpty());
  const auto url = images.first().m_urlInLink;
  QVERIFY(images.first().m_exists && url != QLatin1String("a_b.png"));
  QCOMPARE(QImage(images.first().m_path).size(), pixels.size());
  QCOMPARE(QDir(buffer.getAssetsFolder()).entryList({QStringLiteral("*.png")}, QDir::Files).size(),
           1);
  QCOMPARE(text, QStringLiteral("前\U0001F600 ![a](%1 \"caption\") ![b][id] ![c][id]\n\n"
                                "<img src=\"%1\" class='keep'>\n\n[id]: <%1> \"title\"\n\n"
                                "![d][shared] [download][shared]\n\n[shared]: a_b.png\n")
                     .arg(url));
  edit->undo();
  QCOMPARE(edit->toPlainText(), QStringLiteral("before"));
}

void TestMarkdownViewWindowLazy::fetchImagesPreservesMarkdownAndHtmlAttributes() {
  markdownConfig().setFetchImagesInParseAndPaste(true);
  const auto buffer = openNote(QStringLiteral("fetch.md"), "before");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const auto path = directory.filePath(QStringLiteral("picture.png"));
  QImage pixels(3, 5, QImage::Format_RGB32);
  pixels.fill(Qt::blue);
  QVERIFY(pixels.save(path));
  editor->getTextEdit()->selectAll();
  const auto source = QStringLiteral("![a *caption*](<%1> \"title\")\n\n"
                                     "<img src='%1' width='42' data-note='keep'>")
                          .arg(path);
  editor->handleHtmlToMarkdownData(0, 0, source);
  const auto text = editor->getTextEdit()->toPlainText();
  const auto images = vte::MarkdownUtils::fetchImageLinks(text, buffer.getResourceBasePath(),
                                                          vte::MarkdownLink::LocalRelativeInternal);
  QCOMPARE(images.size(), 2);
  for (const auto &image : images)
    QVERIFY(image.m_exists);
  QVERIFY(text.startsWith(QLatin1String("![a *caption*](<")));
  QVERIFY(text.contains(QLatin1String("> \"title\")")));
  QVERIFY(text.endsWith(QLatin1String("width='42' data-note='keep'>")));
}

void TestMarkdownViewWindowLazy::attachmentScanUsesLiveMarkdown_data() {
  QTest::addColumn<bool>("protectedNote");
  QTest::newRow("ordinary") << false;
  QTest::newRow("unlocked") << true;
}

void TestMarkdownViewWindowLazy::attachmentScanUsesLiveMarkdown() {
  QFETCH(bool, protectedNote);
  auto note =
      protectedNote ? openProtectedNote("initial") : openNote(QStringLiteral("scan.md"), "initial");
  QVERIFY(note.isValid());
  const auto live = note.insertAssetRaw(QStringLiteral("live #1.png"), "live");
  const auto loose = note.insertAssetRaw(QStringLiteral("loose.png"), "loose");
  const auto htmlImage = note.insertAssetRaw(QStringLiteral("embedded.png"), "inline");
  auto mixed = note.insertAssetRaw(QStringLiteral("space #2.png"), "mixed");
  QVERIFY(!mixed.isEmpty());
  mixed.replace(QLatin1Char(' '), QStringLiteral("%20"));
  QVERIFY(!htmlImage.isEmpty());
  QVERIFY(!live.isEmpty() && !loose.isEmpty());
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *scan = window.findChild<QAction *>(QStringLiteral("scanAttachments"));
  QVERIFY(editor && scan);
  const auto source =
      QStringLiteral("![live][id]\n\n[id]: ./%1#preview\n\n[link](%2)\n\n"
                     "<img src='./%3?size=1'>\n\n`![code](%2)`\n\n![mixed](./%4)")
          .arg(QString::fromLatin1(QUrl::toPercentEncoding(live, "/")), loose, htmlImage, mixed);
  QVERIFY(ViewWindow2::imagePathForAttachmentScan(QStringLiteral("file://server/share/loose.png"),
                                                  note.getResourceBasePath())
              .isEmpty());
  QVERIFY(ViewWindow2::imagePathForAttachmentScan(
              QStringLiteral("%5C%5Cserver%5Cshare%5Cloose.png"), note.getResourceBasePath())
              .isEmpty());
  editor->getTextEdit()->selectAll();
  editor->getTextEdit()->insertPlainText(source);
  if (protectedNote) {
    QVERIFY(m_buffers->beginProtectedLocking());
    scan->trigger();
    m_buffers->cancelProtectedLocking();
    QVERIFY(note.listAttachments().isEmpty());
  }
  scan->trigger();
  QCOMPARE(note.listAttachments(), QJsonArray{QStringLiteral("loose.png")});
  QCOMPARE(window.getLatestContent(), source);
}

void TestMarkdownViewWindowLazy::obsoleteImagesRespectSavedReferencesAndAttachments() {
  auto note = openNote(QStringLiteral("images.md"), "initial");
  QVERIFY(note.isValid());
  const auto removed = note.insertAssetRaw(QStringLiteral("removed image.png"), "removed");
  const auto kept = note.insertAssetRaw(QStringLiteral("kept.png"), "kept");
  const auto attachment = note.insertAssetRaw(QStringLiteral("indexed.png"), "indexed");
  QVERIFY(!removed.isEmpty() && !kept.isEmpty() && !attachment.isEmpty());
  QVERIFY(note.registerAttachment(QStringLiteral("indexed.png")));
  const auto source =
      QStringLiteral("![remove](%1)\n\n![keep](%2)\n\n![attachment](%3)\n")
          .arg(QString(removed).replace(QLatin1Char(' '), QStringLiteral("%20")), kept, attachment);
  QVERIFY(note.setContentRaw(source.toUtf8()));
  QVERIFY(note.save());
  markdownConfig().setConfirmBeforeClearObsoleteImages(false);
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  editor->getTextEdit()->selectAll();
  editor->getTextEdit()->insertPlainText(QStringLiteral("![live][id]\n\n[id]: ./%1\n").arg(kept));
  QVERIFY(window.save());
  QVERIFY(window.aboutToClose(false));
  const QDir base(note.getResourceBasePath());
  QVERIFY(!QFileInfo::exists(base.filePath(removed)));
  QVERIFY(QFileInfo::exists(base.filePath(kept)));
  QVERIFY(QFileInfo::exists(base.filePath(attachment)));
}

void TestMarkdownViewWindowLazy::highlightInReaderAndEditor() {
  const auto source = QString::fromUtf8("# Read\n\n前文 😀 same and **same** &amp; [link](x.md)\n");
  auto crlf = source;
  crlf.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
  auto note = openNote(QStringLiteral("reader-comments.md"), (QChar(0xfeff) + crlf).toUtf8());
  QVERIFY(note.isValid());
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  Window window(m_services, note, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  auto *action = window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"));
  const auto provider = window.getCommentProvider();
  QVERIFY(reader && action && action->isEnabled() && provider && provider->isEditable());
  QTRY_VERIFY_WITH_TIMEOUT(reader->adapter()->isDocumentReady(), 10000);
  QVERIFY(!window.findChild<MarkdownEditor *>());
  QCOMPARE(evaluate(reader->page(), QStringLiteral(R"JS((() => {
    const node = document.querySelector('#vx-content strong');
    const range = document.createRange(); range.selectNodeContents(node.firstChild);
    const selection = getSelection(); selection.removeAllRanges(); selection.addRange(range);
    return selection.toString();
  })())JS"))
               .toString(),
           QStringLiteral("same"));
  QTRY_VERIFY(reader->hasSelection());
  const auto point = evaluate(reader->page(), QStringLiteral(R"JS((() => {
    const r = document.querySelector('#vx-content strong').getBoundingClientRect();
    return [r.left + r.width / 2, r.top + r.height / 2];
  })())JS"))
                         .toList();
  QCOMPARE(point.size(), 2);
  auto *surface = reader->focusProxy();
  QVERIFY(surface);
  QTest::mouseClick(surface, Qt::RightButton, Qt::NoModifier,
                    QPoint(qRound(point[0].toDouble() * reader->zoomFactor()),
                           qRound(point[1].toDouble() * reader->zoomFactor())));
  QPointer<QMenu> menu;
  QTRY_VERIFY((menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())));
  const auto items = menu->actions();
  QVERIFY(items.contains(reader->pageAction(QWebEnginePage::Copy)));
  QAction *readerHighlight = nullptr;
  for (auto *item : items) {
    if (item->text() == action->text()) {
      readerHighlight = item;
    }
  }
  QVERIFY(readerHighlight && readerHighlight->isEnabled());
  readerHighlight->trigger();
  if (menu) {
    menu->close();
  }
  QTRY_COMPARE(provider->getComments().m_comments.size(), 1);
  const auto comment = provider->getComments().m_comments.first();
  QCOMPARE(MarkdownRangeAnchor::start(comment.m_anchor),
           source.lastIndexOf(QStringLiteral("same")));
  QCOMPARE(MarkdownRangeAnchor::text(comment.m_anchor), QStringLiteral("same"));
  const auto highlighted = [&]() {
    return evaluate(reader->page(), QStringLiteral(R"JS((() => {
      const strong = document.querySelector('#vx-content strong');
      return [...CSS.highlights.values()].some(h => [...h].some(r =>
        strong.contains(r.startContainer) && r.toString() === 'same'));
    })())JS"))
        .toBool();
  };
  QTRY_VERIFY(highlighted());
  QVERIFY(!window.isModified());
  emit provider->textEditRequested(comment.m_id, QStringLiteral("review this"));
  emit provider->colorChangeRequested(comment.m_id, QStringLiteral("green"));
  const auto readGen = reader->adapter()->documentGeneration();
  window.setMode(ViewWindowMode::Edit);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor && !reader->isHidden());
  QTRY_VERIFY_WITH_TIMEOUT(reader->adapter()->documentGeneration() != readGen &&
                               reader->adapter()->isDocumentReady(),
                           10000);
  auto *edit = editor->getTextEdit();
  emit provider->activateRequested(comment.m_id);
  QCOMPARE(edit->textCursor().selectedText(), QStringLiteral("same"));
  // Split-view ambiguity: select distinct text in the reader (making reader the most recent
  // selection) while the editor still has "same" selected, then trigger Highlight from the editor
  // context menu and verify it highlights the editor selection ("same"), not the reader selection.
  QCOMPARE(evaluate(reader->page(), QStringLiteral(R"JS((() => {
    const p = document.querySelector('#vx-content p');
    const node = p.firstChild;
    const range = document.createRange();
    range.setStart(node, 0);
    range.setEnd(node, 2);
    const selection = getSelection();
    selection.removeAllRanges();
    selection.addRange(range);
    return selection.toString();
  })())JS"))
               .toString(),
           QStringLiteral("前文"));
  QTRY_VERIFY(reader->hasSelection());
  bool canCopy = false;
  bool hasHighlight = false;
  bool highlightInSeparateGroup = false;
  QTimer driver;
  connect(&driver, &QTimer::timeout, &driver, [&] {
    auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!popup)
      return;
    driver.stop();
    const auto popupActions = popup->actions();
    QAction *choice = nullptr;
    int highlightIdx = -1;
    for (int i = 0; i < popupActions.size(); ++i) {
      auto *item = popupActions.at(i);
      canCopy |= item->objectName() == QLatin1String("edit-copy") && item->isEnabled();
      if (item->text() == action->text() && item->isEnabled()) {
        hasHighlight = true;
        highlightIdx = i;
        choice = item;
      }
    }
    highlightInSeparateGroup = highlightIdx > 0 &&
                               popupActions.at(highlightIdx - 1)->isSeparator() &&
                               (highlightIdx + 1 == popupActions.size() ||
                                popupActions.at(highlightIdx + 1)->isSeparator());
    if (choice) {
      choice->trigger();
    }
    popup->close();
  });
  driver.start(10);
  const auto where = edit->cursorRect().center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, where, edit->viewport()->mapToGlobal(where));
  QApplication::sendEvent(edit->viewport(), &event);
  QVERIFY(canCopy && hasHighlight && highlightInSeparateGroup);
  QTRY_COMPARE(provider->getComments().m_comments.size(), 2);
  const auto editorComment = provider->getComments().m_comments.at(1);
  QCOMPARE(MarkdownRangeAnchor::text(editorComment.m_anchor), QStringLiteral("same"));
  QCOMPARE(MarkdownRangeAnchor::start(editorComment.m_anchor),
           source.lastIndexOf(QStringLiteral("same")));
  QVERIFY(!window.isModified());

  // Reverse split-view ambiguity: select "Read" in the editor (making editor the most recent
  // selection) while the reader still has "前文" selected, then trigger Highlight from the reader
  // context menu and verify it highlights the reader selection ("前文").
  edit->setTextCursor(edit->document()->find(QStringLiteral("Read")));
  QCOMPARE(edit->textCursor().selectedText(), QStringLiteral("Read"));
  const auto readerPoint = evaluate(reader->page(), QStringLiteral(R"JS((() => {
    const r = getSelection().getRangeAt(0).getBoundingClientRect();
    return [r.left + r.width / 2, r.top + r.height / 2];
  })())JS"))
                               .toList();
  QCOMPARE(readerPoint.size(), 2);
  auto *splitSurface = reader->focusProxy();
  QVERIFY(splitSurface);
  QTest::mouseClick(splitSurface, Qt::RightButton, Qt::NoModifier,
                    QPoint(qRound(readerPoint[0].toDouble() * reader->zoomFactor()),
                           qRound(readerPoint[1].toDouble() * reader->zoomFactor())));
  QPointer<QMenu> splitMenu;
  QTRY_VERIFY((splitMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget())));
  QAction *splitHighlight = nullptr;
  for (auto *item : splitMenu->actions()) {
    if (item->text() == action->text() && item->isEnabled()) {
      splitHighlight = item;
    }
  }
  QVERIFY(splitHighlight);
  splitHighlight->trigger();
  if (splitMenu) {
    splitMenu->close();
  }
  QTRY_COMPARE(provider->getComments().m_comments.size(), 3);
  const auto readerComment = provider->getComments().m_comments.at(2);
  QCOMPARE(MarkdownRangeAnchor::text(readerComment.m_anchor), QStringLiteral("前文"));
  QVERIFY(!window.isModified());

  // Without selection in editor, Highlight is omitted from the editor context menu.
  auto emptyCursor = edit->textCursor();
  emptyCursor.clearSelection();
  edit->setTextCursor(emptyCursor);
  bool hasHighlightWithoutSelection = false;
  QTimer noSelDriver;
  connect(&noSelDriver, &QTimer::timeout, &noSelDriver, [&] {
    auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!popup)
      return;
    noSelDriver.stop();
    for (auto *item : popup->actions()) {
      hasHighlightWithoutSelection |= item->text() == action->text();
    }
    popup->close();
  });
  noSelDriver.start(10);
  const auto emptyWhere = edit->cursorRect().center();
  QContextMenuEvent emptyEvent(QContextMenuEvent::Mouse, emptyWhere,
                               edit->viewport()->mapToGlobal(emptyWhere));
  QApplication::sendEvent(edit->viewport(), &emptyEvent);
  QVERIFY(!hasHighlightWithoutSelection);

  // Clean up the two extra split-view comments and restore selection on the first comment.
  emit provider->deleteRequested(readerComment.m_id);
  emit provider->deleteRequested(editorComment.m_id);
  QCOMPARE(provider->getComments().m_comments.size(), 1);
  emit provider->activateRequested(comment.m_id);
  QCOMPARE(edit->textCursor().selectionStart(),
           edit->toPlainText().lastIndexOf(QStringLiteral("same")));
  QTRY_VERIFY(highlighted());
  QVERIFY(!window.isModified());
  auto cursor = edit->textCursor();
  cursor.removeSelectedText();
  QTRY_VERIFY(MarkdownRangeAnchor::isDetached(provider->getComments().m_comments.first().m_anchor));
  edit->undo();
  QTRY_VERIFY(
      !MarkdownRangeAnchor::isDetached(provider->getComments().m_comments.first().m_anchor));
  QTRY_VERIFY(highlighted());
  edit->redo();
  QTRY_VERIFY(MarkdownRangeAnchor::isDetached(provider->getComments().m_comments.first().m_anchor));
  edit->setTextCursor(edit->document()->find(QStringLiteral("link")));
  emit provider->reattachRequested(comment.m_id);
  QTRY_COMPARE(MarkdownRangeAnchor::text(provider->getComments().m_comments.first().m_anchor),
               QStringLiteral("link"));
  QCOMPARE(provider->getComments().m_comments.first().m_text, QStringLiteral("review this"));
  QCOMPARE(provider->getComments().m_comments.first().m_color, QStringLiteral("green"));
  emit provider->deleteRequested(comment.m_id);
  QVERIFY(provider->getComments().m_comments.isEmpty());
  QTRY_VERIFY(
      evaluate(reader->page(), QStringLiteral("[...CSS.highlights.values()].every(h => !h.size)"))
          .toBool());
}

void TestMarkdownViewWindowLazy::highlightSplitButton() {
  const auto note =
      openNote(QStringLiteral("highlight-tool.md"), QByteArrayLiteral("first second **third**\n"));
  QVERIFY(note.isValid());
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *popup = window.findChild<TableInsertPopup *>();
  auto *action = window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"));
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(popup && action && editor);
  auto *bar = qobject_cast<QToolBar *>(popup->parentWidget());
  QVERIFY(bar);
  auto *button = qobject_cast<QToolButton *>(bar->widgetForAction(action));
  QVERIFY(button && button->menu());
  window.resize(qMax(window.width(), bar->sizeHint().width() + 100), window.height());
  QTRY_VERIFY(button->isVisible());
  QCOMPARE(button->popupMode(), QToolButton::MenuButtonPopup);
  QCOMPARE(action->text(), QStringLiteral("Highlight"));
  const auto actions = bar->actions();
  const auto table = actions.indexOf(popup->menuAction());
  QVERIFY(table >= 0 && table + 2 < actions.size());
  QVERIFY(actions.at(table + 1)->isSeparator() && actions.at(table + 1)->isVisible());
  QCOMPARE(actions.at(table + 2), action);
  const auto highlight = action->icon().pixmap(24, 24).toImage();
  QVERIFY(!highlight.isNull());
  QImage mark;
  for (const auto *item : actions) {
    if (item->text().section(QLatin1Char('\t'), 0, 0) == QLatin1String("Mark")) {
      mark = item->icon().pixmap(24, 24).toImage();
    }
  }
  QVERIFY(!mark.isNull() && mark != highlight);
  bool painted = false;
  for (int y = 0; y < mark.height(); ++y) {
    for (int x = 0; x < mark.width(); ++x) {
      painted |= mark.pixelColor(x, y).alpha() != 0;
    }
  }
  QVERIFY(painted);
  auto *menu = button->menu();
  QAction *blue = nullptr;
  QStringList colors;
  for (auto *item : menu->actions()) {
    const auto token = item->data().toString();
    QVERIFY(!item->icon().isNull());
    QCOMPARE(item->isChecked(), token == CommentColor::defaultToken());
    if (token == QLatin1String("blue")) {
      blue = item;
    }
    colors.append(token);
  }
  QCOMPARE(colors, CommentColor::all());
  QVERIFY(blue);
  menu->popup(button->mapToGlobal(button->rect().bottomLeft()));
  QTRY_VERIFY(menu->isVisible());
  QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(blue).center());
  QTRY_VERIFY(!menu->isVisible());
  QVERIFY(blue->isChecked() && !action->isChecked());
  m_theme->switchTheme(QStringLiteral("vscode-dark"));
  QVERIFY(blue->isChecked());
  auto *edit = editor->getTextEdit();
  auto provider = window.getCommentProvider();
  QVERIFY(provider && provider->getComments().m_comments.isEmpty());
  button->click();
  QVERIFY(action->isChecked());
  for (const auto &word : {QStringLiteral("first"), QStringLiteral("second")}) {
    const auto selection = edit->document()->find(word);
    const int count = provider->getComments().m_comments.size();
    QTextCursor point(edit->document());
    point.setPosition(selection.selectionStart());
    const auto start = edit->cursorRect(point).center();
    point.setPosition(selection.selectionEnd());
    const auto end = edit->cursorRect(point).center();
    QTest::mousePress(edit->viewport(), Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(edit->viewport(), end);
    QTest::mouseRelease(edit->viewport(), Qt::LeftButton, Qt::NoModifier, end);
    QTRY_COMPARE(provider->getComments().m_comments.size(), count + 1);
    const auto &comment = provider->getComments().m_comments.last();
    QCOMPARE(MarkdownRangeAnchor::text(comment.m_anchor), word);
    QCOMPARE(comment.m_color, QStringLiteral("blue"));
    QVERIFY(action->isChecked());
  }
  QTest::keyClick(edit, Qt::Key_Escape);
  QVERIFY(!action->isChecked());
  window.setMode(ViewWindowMode::Read);
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader && action->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(reader->adapter()->isDocumentReady(), 10000);
  const auto generation = reader->adapter()->documentGeneration();
  window.setMode(ViewWindowMode::Edit);
  QVERIFY(reader->isHidden());
  button->click();
  QVERIFY(action->isChecked());
  window.setMode(ViewWindowMode::Read);
  QCOMPARE(reader->adapter()->documentGeneration(), generation);
  QVERIFY(action->isChecked());
  QVERIFY(evaluate(reader->page(), QStringLiteral(R"JS((() => {
    const node = document.querySelector('#vx-content strong');
    const range = document.createRange(); range.selectNodeContents(node.firstChild);
    const selection = getSelection(); selection.removeAllRanges(); selection.addRange(range);
    node.dispatchEvent(new MouseEvent('mouseup', {button:0, bubbles:true}));
    return selection.isCollapsed;
  })())JS"))
              .toBool());
  QTRY_COMPARE(provider->getComments().m_comments.size(), 3);
  const auto &third = provider->getComments().m_comments.last();
  QCOMPARE(MarkdownRangeAnchor::text(third.m_anchor), QStringLiteral("third"));
  QCOMPARE(third.m_color, QStringLiteral("blue"));
  button->click();
  QVERIFY(!action->isChecked());
  QVERIFY(!window.isModified());
}

void TestMarkdownViewWindowLazy::highlightTracksSavedSource() {
  const auto note =
      openNote(QStringLiteral("editor-comments.md"), QByteArrayLiteral("first target\n"));
  QVERIFY(note.isValid());
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *action = window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"));
  auto provider = window.getCommentProvider();
  QVERIFY(editor && action && provider);
  auto *edit = editor->getTextEdit();
  auto *doc = edit->document();
  const auto before = doc->availableUndoSteps();
  edit->setTextCursor(doc->find(QStringLiteral("target")));
  action->trigger();
  QCOMPARE(provider->getComments().m_comments.size(), 1);
  QCOMPARE(doc->availableUndoSteps(), before);
  QVERIFY(!window.isModified());
  edit->setTextCursor(QTextCursor(doc));
  const auto decorated = [&]() {
    for (const auto &selection : edit->extraSelections()) {
      if (selection.cursor.selectedText() == QStringLiteral("target") &&
          selection.format.background().color().isValid())
        return true;
    }
    return false;
  };
  QTRY_VERIFY(decorated());
  const auto id = provider->getSelectedId();
  {
    Window sibling(m_services, note, nullptr, ViewWindowMode::Edit);
    auto other = sibling.getCommentProvider();
    QVERIFY(other);
    emit other->textEditRequested(id, QStringLiteral("shared body"));
    QCOMPARE(provider->getComments().m_comments.first().m_text, QStringLiteral("shared body"));
  }
  window.onFocusGained();
  QTextCursor(doc).insertText(QStringLiteral("draft "));
  QTRY_COMPARE(MarkdownRangeAnchor::start(provider->getComments().m_comments.first().m_anchor), 12);
  const auto flush = [&]() {
    return m_comments
               ->flushAndWaitForIdle(note.nodeId().notebookId, note.nodeId().relativePath, false,
                                     5000)
               .m_status == CommentService::FlushResult::Status::Succeeded;
  };
  QVERIFY(flush());
  auto saved = m_comments->load(note.nodeId()).m_comments;
  QCOMPARE(saved.m_comments.size(), 1);
  QCOMPARE(MarkdownRangeAnchor::start(saved.m_comments.first().m_anchor), 6);
  QCOMPARE(saved.m_comments.first().m_text, QStringLiteral("shared body"));
  const auto source = doc->toPlainText();
  {
    // Durability can precede the queued notification that updates the comment anchors.
    QString savedSource;
    QObject observer;
    m_buffers->observeSavedSource(note.id(), &observer,
                                  [&](const QString &text) { savedSource = text; });
    QVERIFY(window.save());
    QTRY_COMPARE(savedSource, source);
  }
  QVERIFY(flush());
  saved = m_comments->load(note.nodeId()).m_comments;
  QCOMPARE(MarkdownRangeAnchor::start(saved.m_comments.first().m_anchor), 12);
  bool done = false, success = false;
  QString error;
  QVERIFY(m_buffers->editTextSnapshot(
              note.nodeId(), source,
              [](const Buffer2 &, const QString &text, QString *replacement, QString *) {
                *replacement = QStringLiteral("new ") + text;
                return true;
              },
              [&](bool ok, const QString &message) {
                success = ok;
                error = message;
                done = true;
              }) > 0);
  QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
  QVERIFY2(success, qPrintable(error));
  QTRY_COMPARE(MarkdownRangeAnchor::start(provider->getComments().m_comments.first().m_anchor), 16);
  QVERIFY(flush());
  saved = m_comments->load(note.nodeId()).m_comments;
  QCOMPARE(MarkdownRangeAnchor::start(saved.m_comments.first().m_anchor), 16);
  const auto next = openNote(QStringLiteral("other.md"), QByteArrayLiteral("target\n"));
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  QVERIFY(window.replaceBuffer(next, settings));
  QVERIFY(window.getCommentProvider()->getComments().m_comments.isEmpty());
  QVERIFY(!provider->isEditable());
  QVERIFY(window.replaceBuffer(note, settings));
  provider = window.getCommentProvider();
  QCOMPARE(provider->getComments().m_comments.size(), 1);
  QCOMPARE(provider->getComments().m_comments.first().m_id, id);
  QTRY_VERIFY(decorated());
}

void TestMarkdownViewWindowLazy::highlightDiscardAndReadOnly() {
  auto note = openNote(QStringLiteral("discard-comments.md"), QByteArrayLiteral("original\n"));
  QVERIFY(note.isValid());
  const auto node = note.nodeId();
  {
    Window window(m_services, note, nullptr, ViewWindowMode::Edit);
    showWindow(window);
    auto *editor = window.findChild<MarkdownEditor *>();
    auto *action = window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"));
    auto provider = window.getCommentProvider();
    QVERIFY(editor && action && provider);
    auto *edit = editor->getTextEdit();
    edit->setTextCursor(edit->document()->find(QStringLiteral("original")));
    action->trigger();
    m_theme->switchTheme(QStringLiteral("vscode-dark"));
    QVERIFY(!window.isModified());
    QTextCursor(edit->document()).insertText(QStringLiteral("temporary "));
    edit->setTextCursor(edit->document()->find(QStringLiteral("temporary")));
    action->trigger();
    QCOMPARE(provider->getComments().m_comments.size(), 2);
    const auto id = provider->getSelectedId();
    emit provider->textEditRequested(id, QStringLiteral("retain this discussion"));
    const auto result =
        m_comments->flushAndWaitForIdle(node.notebookId, node.relativePath, false, 5000);
    QCOMPARE(result.m_status, CommentService::FlushResult::Status::Succeeded);
    const auto saved = m_comments->load(node).m_comments;
    const int index = saved.indexOfId(id);
    QVERIFY(index >= 0);
    QVERIFY(MarkdownRangeAnchor::isDetached(saved.m_comments.at(index).m_anchor));
    QTimer answer;
    connect(&answer, &QTimer::timeout, &window, []() {
      if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
        if (auto *button = box->button(QMessageBox::Discard)) {
          button->click();
        }
      }
    });
    answer.start(10);
    QVERIFY(window.reload());
    answer.stop();
    QCOMPARE(edit->toPlainText(), QStringLiteral("original\n"));
    const auto &live = provider->getComments();
    QCOMPARE(live.m_comments.size(), 2);
    QVERIFY(MarkdownRangeAnchor::isDetached(live.m_comments.at(live.indexOfId(id)).m_anchor));
    QCOMPARE(live.m_comments.at(live.indexOfId(id)).m_text,
             QStringLiteral("retain this discussion"));
    QCOMPARE(MarkdownRangeAnchor::start(live.m_comments.at(1 - live.indexOfId(id)).m_anchor), 0);
  }
  QVERIFY(m_buffers->closeBuffer(note.id()));
  FileOpenSettings readOnly;
  readOnly.m_readOnly = true;
  note = m_buffers->openBuffer(node, readOnly);
  QVERIFY(note.isReadOnly());
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  auto provider = window.getCommentProvider();
  QVERIFY(provider && !provider->isEditable());
  QCOMPARE(provider->getComments().m_comments.size(), 2);
  QVERIFY(!window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"))->isEnabled());
}

void TestMarkdownViewWindowLazy::highlightRequiresFile() {
  MemoryBufferSource source;
  source.address = QStringLiteral("vx://memory/note.md");
  source.displayName = QStringLiteral("note.md");
  source.editorType = QStringLiteral("markdown");
  source.content = QByteArrayLiteral("memory");
  const auto buffer = m_buffers->openMemoryBuffer(std::move(source));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  QVERIFY(!window.isCommentsSupported());
  QVERIFY(!window.getCommentProvider());
  QVERIFY(!window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"))->isVisible());
}

void TestMarkdownViewWindowLazy::sourcePositionRead_data() {
  QTest::addColumn<QString>("link");
  QTest::addColumn<QString>("label");
  QTest::addColumn<QString>("ending");
  QTest::addColumn<int>("route"); // 0: live, 1: initial, 2/3: suspended before/after show.
  QTest::addColumn<bool>("protectedNote");
  const auto link = QStringLiteral("[same](target.md)");
  QTest::newRow("live-same-line-unicode")
      << link << QStringLiteral("same") << QStringLiteral("\n") << 0 << false;
  QTest::newRow("initial-source-only")
      << link << QStringLiteral("same") << QStringLiteral("\n") << 1 << false;
  QTest::newRow("reference") << QStringLiteral("[same][ref]") << QStringLiteral("same")
                             << QStringLiteral("\n") << 0 << false;
  QTest::newRow("multiline") << QStringLiteral("[same\nlabel](target.md)")
                             << QStringLiteral("same label") << QStringLiteral("\n") << 0 << false;
  QTest::newRow("bom-crlf") << link << QStringLiteral("same") << QStringLiteral("\r\n") << 0
                            << false;
  QTest::newRow("bom-lone-cr") << link << QStringLiteral("same") << QStringLiteral("\r") << 0
                               << false;
  QTest::newRow("protected-source-metadata")
      << link << QStringLiteral("same") << QStringLiteral("\n") << 0 << true;
  QTest::newRow("suspended-before-show")
      << link << QStringLiteral("same") << QStringLiteral("\n") << 2 << false;
  QTest::newRow("suspended-after-show")
      << link << QStringLiteral("same") << QStringLiteral("\n") << 3 << false;
}

void TestMarkdownViewWindowLazy::sourcePositionRead() {
  QFETCH(QString, link);
  QFETCH(QString, label);
  QFETCH(QString, ending);
  QFETCH(int, route);
  QFETCH(bool, protectedNote);
  QString canonical = QStringLiteral("# Source positions\n\n");
  canonical += QStringLiteral("A paragraph before the target.\n\n").repeated(40);
  canonical += QString::fromUtf8("前文 😀 ") + link + QLatin1Char(' ') + link;
  canonical += QStringLiteral("\n\n[ref]: target.md\n\n");
  canonical += QStringLiteral("A paragraph after the target.\n\n").repeated(20);
  QString source = canonical;
  if (ending != QLatin1String("\n")) {
    source.replace(QStringLiteral("\n"), ending);
    source.prepend(QChar(0xfeff));
  }
  const auto buffer = protectedNote
                          ? openProtectedNote(source.toUtf8())
                          : openNote(QStringLiteral("source-position.md"), source.toUtf8());
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  FileOpenSettings settings;
  settings.m_sourcePosition = {int(canonical.lastIndexOf(link)),
                               int(canonical.lastIndexOf(link) + link.size())};
  if (route == 1) {
    // The request carries no legacy line, anchor or text-search admission hint.
    window.applyFileOpenSettings(settings);
  }
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Source positions")));
  if (route >= 2) {
    window.hide();
    QVERIFY(expireHiddenReader(window));
    QVERIFY(!window.findChild<MarkdownViewer *>());
    FileOpenSettings older;
    older.m_anchor = QStringLiteral("source-positions");
    window.applyFileOpenSettings(older);
    if (route == 2)
      window.applyFileOpenSettings(settings);
    window.show();
    if (route == 3)
      window.applyFileOpenSettings(settings);
    reader = window.findChild<MarkdownViewer *>();
    QVERIFY(reader);
    QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Source positions")));
  } else if (route == 0) {
    // Exact coordinates take precedence over every old positioning mechanism.
    settings.m_lineNumber = 0;
    settings.m_cursorOffset = 0;
    settings.m_anchor = QStringLiteral("source-positions");
    settings.m_searchHighlight.m_isValid = true;
    settings.m_searchHighlight.m_patterns = {QStringLiteral("paragraph")};
    settings.m_searchHighlight.m_currentMatchLine = 0;
    window.applyFileOpenSettings(settings);
  }
  const QString selectedSecond =
      QStringLiteral(
          "(() => { const links = document.querySelectorAll('a[data-sourcepos]');"
          " const a = links[1], s = window.getSelection();"
          " if (!a || !s || !s.rangeCount || !a.getAttribute('data-sourcepos')) return false;"
          " const r = a.getBoundingClientRect();"
          " return (s.anchorNode === a || a.contains(s.anchorNode)) &&"
          " (s.focusNode === a || a.contains(s.focusNode)) &&"
          " s.toString().replace(/\\s+/g, ' ') === '%1' &&"
          " r.top >= 0 && r.bottom <= innerHeight && window.scrollY > 0; })()")
          .arg(label);
  QVERIFY(
      QTest::qWaitFor([&] { return evaluate(reader->page(), selectedSecond).toBool(); }, 10000));
  // Passive line/anchor restoration must not win after the exact range is displayed.
  QTest::qWait(700);
  QVERIFY(evaluate(reader->page(), selectedSecond).toBool());
  QCOMPARE(window.getMode(), ViewWindowMode::Read);
  QVERIFY(!window.findChild<MarkdownEditor *>());
  QVERIFY(!window.navigateToSourcePosition({int(canonical.size() + 1), int(canonical.size() + 2)}));
  const int split = canonical.indexOf(QString::fromUtf8("😀")) + 1;
  QVERIFY(!window.navigateToSourcePosition({split, split + 1}));
}

void TestMarkdownViewWindowLazy::sourcePositionEdit_data() {
  QTest::addColumn<bool>("readOnly");
  QTest::newRow("editable") << false;
  QTest::newRow("read-only") << true;
}

void TestMarkdownViewWindowLazy::sourcePositionEdit() {
  QFETCH(bool, readOnly);
  const QString link = QStringLiteral("[same](target.md)");
  const QString canonical = QString::fromUtf8("前文 😀 ") + link + QLatin1Char(' ') + link +
                            QStringLiteral("\nlast line\n");
  const auto buffer = openNote(QStringLiteral("source-edit.md"), canonical.toUtf8());
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  // Keep a BOM in the actual document, not merely in bytes stripped by a codec.
  auto source = canonical;
  source.replace(QStringLiteral("\n"), QStringLiteral("\r\n"));
  editor->setText(QChar(0xfeff) + source);
  editor->setReadOnly(readOnly);
  auto *edit = editor->getTextEdit();
  QCOMPARE(edit->document()->characterAt(0), QChar(0xfeff));
  auto *focus = QApplication::focusWidget();
  FileOpenSettings settings;
  const int start = canonical.lastIndexOf(link);
  settings.m_sourcePosition = {start, int(start + link.size())};
  settings.m_cursorOffset = 0;
  settings.m_lineNumber = 1;
  settings.m_searchHighlight.m_isValid = true;
  settings.m_searchHighlight.m_patterns = {QStringLiteral("same")};
  window.applyFileOpenSettings(settings);
  QCOMPARE(edit->textCursor().selectionStart(), start + 1);
  QCOMPARE(edit->textCursor().selectionEnd(), start + 1 + link.size());
  QCOMPARE(edit->textCursor().selectedText(), link);
  QCOMPARE(editor->isReadOnly(), readOnly);
  QCOMPARE(window.getMode(), ViewWindowMode::Edit);
  QCOMPARE(QApplication::focusWidget(), focus);
  const auto selected = edit->textCursor();
  const int split = canonical.indexOf(QString::fromUtf8("😀")) + 1;
  QVERIFY(!window.navigateToSourcePosition({split, split + 1}));
  QVERIFY(!window.navigateToSourcePosition({0, split}));
  QVERIFY(!window.navigateToSourcePosition({0, int(canonical.size() + 1)}));
  QCOMPARE(edit->textCursor().selectionStart(), selected.selectionStart());
  QCOMPARE(edit->textCursor().selectionEnd(), selected.selectionEnd());

  if (!readOnly) {
    edit->selectAll();
    auto *action = window.findChild<QAction *>(QStringLiteral("markdownHighlightSelection"));
    QVERIFY(action);
    action->trigger();
    const auto &comments = window.getCommentProvider()->getComments().m_comments;
    QCOMPARE(comments.size(), 1);
    QCOMPARE(MarkdownRangeAnchor::start(comments.first().m_anchor), 0);
    QCOMPARE(MarkdownRangeAnchor::text(comments.first().m_anchor), canonical);
  }
}

void TestMarkdownViewWindowLazy::sourcePositionRejectsStaleDeferred_data() {
  QTest::addColumn<bool>("replace");
  QTest::newRow("buffer-rebind") << true;
  QTest::newRow("source-edit") << false;
}

void TestMarkdownViewWindowLazy::sourcePositionRejectsStaleDeferred() {
  QFETCH(bool, replace);
  const QByteArray source("# Old\n\n[same](target.md) [same](target.md)\n");
  const auto alpha = openNote(QStringLiteral("source-old.md"), source);
  const auto beta = openNote(QStringLiteral("source-new.md"),
                             "# Incoming\n\n[same](target.md) [same](target.md)\n");
  QVERIFY(alpha.isValid() && beta.isValid());
  Window window(m_services, alpha, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  PoolBlocker pool;
  QVERIFY(pool.started());
  window.setMode(ViewWindowMode::Read);
  FileOpenSettings settings;
  const int start = source.lastIndexOf("[same]");
  settings.m_sourcePosition = {start, start + int(QByteArray("[same](target.md)").size())};
  window.applyFileOpenSettings(settings);
  if (replace) {
    FileOpenSettings incoming;
    incoming.m_mode = ViewWindowMode::Read;
    QVERIFY(window.replaceBuffer(beta, incoming));
  } else {
    // A real source edit invalidates the pending range before a new render completes.
    window.setMode(ViewWindowMode::Edit);
    appendDraft(editor, QStringLiteral("\nNew source\n"));
    window.setMode(ViewWindowMode::Read);
  }
  pool.unblock();
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, replace ? QStringLiteral("Incoming")
                                                 : QStringLiteral("New source")));
  QCOMPARE(evaluate(reader->page(), QStringLiteral("window.getSelection().toString()")).toString(),
           QString());
  QVERIFY(window.aboutToClose(true));
  QVERIFY(!window.navigateToSourcePosition(settings.m_sourcePosition));
}

void TestMarkdownViewWindowLazy::sourceLinkContextMenu_data() {
  QTest::addColumn<QString>("source");
  QTest::addColumn<int>("position");
  QTest::addColumn<bool>("linkify");
  QTest::addColumn<QString>("target");
  const QString url = QStringLiteral("https://docs.vnote.fun");
  QTest::newRow("bare-https") << url << 8 << true << url;
  QTest::newRow("unicode-prose-punctuation")
      << QString::fromUtf8("文档 😀 (https://docs.vnote.fun/path?q=1#part).") << 15 << true
      << url + QStringLiteral("/path?q=1#part");
  QTest::newRow("second-url") << QStringLiteral("https://vnote.fun https://docs.vnote.fun") << 28
                              << true << url;
  QTest::newRow("explicit-link") << QStringLiteral("[docs](https://docs.vnote.fun)") << 3 << true
                                 << url;
  QTest::newRow("angle-autolink") << QStringLiteral("<https://docs.vnote.fun>") << 8 << false
                                  << url;
  QTest::newRow("reference-link") << QStringLiteral(
                                         "[docs][ref]\n\n[ref]: https://docs.vnote.fun\n")
                                  << 3 << true << url;
  QTest::newRow("email") << QStringLiteral("hello@example.com") << 5 << true
                         << QStringLiteral("mailto:hello@example.com");
  QTest::newRow("fuzzy-domain") << QStringLiteral("www.example.com") << 5 << true
                                << QStringLiteral("http://www.example.com");
  QTest::newRow("inline-code") << QStringLiteral("`https://docs.vnote.fun`") << 8 << true
                               << QString();
  QTest::newRow("fenced-code") << QStringLiteral("```\nhttps://docs.vnote.fun\n```\n") << 12 << true
                               << QString();
  QTest::newRow("linkify-disabled") << url << 8 << false << QString();
  QTest::newRow("trailing-punctuation")
      << url + QLatin1Char('.') << int(url.size()) << true << QString();
  QTest::newRow("after-link") << url + QStringLiteral(" text") << int(url.size() + 2) << true
                              << QString();
  QTest::newRow("relative-escaped-destination")
      << QStringLiteral("[note](Notes/Some%20note.md?a=1&amp;b=2#heading)") << 3 << true
      << QStringLiteral("Notes/Some%20note.md?a=1&b=2#heading");
  QTest::newRow("relative-reference-destination")
      << QStringLiteral("[note][n]\n\n[n]: Notes/Some%20note.md#heading\n") << 3 << true
      << QStringLiteral("Notes/Some%20note.md#heading");
}

void TestMarkdownViewWindowLazy::sourceLinkContextMenu() {
  QFETCH(QString, source);
  QFETCH(int, position);
  QFETCH(bool, linkify);
  QFETCH(QString, target);
  markdownConfig().setLinkifyEnabled(linkify);
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const auto buffer = openNote(QStringLiteral("links.md"), source.toUtf8());
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *textEdit = editor->getTextEdit();
  QSignalSpy highlighted(editor->getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted);
  editor->getHighlighter()->updateHighlight();
  QTRY_VERIFY(!highlighted.isEmpty());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  // Observe the real menu action without invoking the window's desktop URL opener.
  disconnect(editor, &MarkdownEditor::openFileRequested, &window, nullptr);
  QSignalSpy opened(editor, &MarkdownEditor::openFileRequested);
  auto cursor = textEdit->textCursor();
  cursor.setPosition(position);
  textEdit->setTextCursor(cursor);
  const QPoint point = textEdit->cursorRect(cursor).center();
  QCOMPARE(textEdit->cursorForPosition(point).position(), position);
  const auto original = editor->getText();
  const QString sentinel = QStringLiteral("unchanged clipboard");
  QApplication::clipboard()->setText(sentinel);

  const auto useMenu = [&](const QString &p_action) {
    bool inspected = false;
    bool hasOpen = false;
    bool hasCopy = false;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &window, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      driver.stop();
      inspected = true;
      QAction *selected = nullptr;
      for (auto *action : menu->actions()) {
        hasOpen |= action->text() == QStringLiteral("Open Link") && action->isEnabled();
        hasCopy |= action->text() == QStringLiteral("Copy Link") && action->isEnabled();
        if (action->text() == p_action) {
          selected = action;
        }
      }
      if (selected) {
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                          menu->actionGeometry(selected).center());
      } else {
        menu->close();
      }
    });
    driver.start(10);
    auto *viewport = textEdit->viewport();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, viewport->mapToGlobal(point));
    QCoreApplication::sendEvent(viewport, &event);
    QVERIFY(inspected);
    QCOMPARE(hasOpen, !target.isEmpty());
    QCOMPARE(hasCopy, !target.isEmpty());
  };
  useMenu(QStringLiteral("Copy Link"));
  // Clipboard URI text keeps its established encoded spelling; activation uses the raw parser key.
  const auto copied = QString::fromUtf8(QUrl(target).toEncoded());
  QCOMPARE(QApplication::clipboard()->text(), target.isEmpty() ? sentinel : copied);
  if (!target.isEmpty()) {
    useMenu(QStringLiteral("Open Link"));
    QCOMPARE(opened.size(), 1);
    QCOMPARE(opened.first().at(0).toString(), target);
    QCOMPARE(opened.first().at(1).toBool(), true);
    bool hinted = false;
    for (const auto &navigation : editor->getNavigationTargets()) {
      if (navigation.m_rect.contains(point)) {
        navigation.m_activate();
        hinted = true;
        break;
      }
    }
    QVERIFY(hinted);
    QCOMPARE(opened.size(), 2);
    QCOMPARE(opened.last().at(0).toString(), target);
    QCOMPARE(opened.last().at(1).toBool(), false);
    QTest::mouseClick(textEdit->viewport(), Qt::LeftButton, Qt::ControlModifier, point);
    QCOMPARE(opened.size(), 3);
    QCOMPARE(opened.last().at(0).toString(), target);
    QCOMPARE(opened.last().at(1).toBool(), false);
  }
  QCOMPARE(editor->getText(), original);
  QVERIFY(!window.isModified());
}

void TestMarkdownViewWindowLazy::sourceLinksDiscardStaleTargets() {
  markdownConfig().setLinkifyEnabled(true);
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const auto buffer =
      openNote(QStringLiteral("stale-links.md"), QByteArrayLiteral("https://docs.vnote.fun"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *highlighter = editor->getHighlighter();
  QTRY_COMPARE(highlighter->getLinks().size(), 1);
  QCOMPARE(highlighter->getLinks().first().m_destination, QStringLiteral("https://docs.vnote.fun"));

  editor->setText(QStringLiteral("https://example.com"));
  QVERIFY(highlighter->getLinks().isEmpty());
  QTRY_COMPARE(highlighter->getLinks().size(), 1);
  QCOMPARE(highlighter->getLinks().first().m_destination, QStringLiteral("https://example.com"));

  markdownConfig().setLinkifyEnabled(false);
  window.handleEditorConfigChange();
  QVERIFY(highlighter->getLinks().isEmpty());
  QSignalSpy highlighted(highlighter, &vte::MarkdownHighlighter::highlightCompleted);
  highlighter->updateHighlight();
  QTRY_VERIFY(!highlighted.isEmpty());
  QVERIFY(highlighter->getLinks().isEmpty());

  markdownConfig().setLinkifyEnabled(true);
  window.handleEditorConfigChange();
  QTRY_COMPARE(highlighter->getLinks().size(), 1);
  QCOMPARE(highlighter->getLinks().first().m_destination, QStringLiteral("https://example.com"));
}

void TestMarkdownViewWindowLazy::initialMode_data() {
  QTest::addColumn<bool>("read");
  QTest::addColumn<bool>("preview");
  QTest::newRow("EditOnly") << false << false;
  QTest::newRow("EditPreview") << false << true;
  QTest::newRow("Read") << true << false;
}

void TestMarkdownViewWindowLazy::initialMode() {
  QFETCH(bool, read);
  QFETCH(bool, preview);
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  markdownConfig().setEditViewMode(preview ? MarkdownEditorConfig::EditPreview
                                           : MarkdownEditorConfig::EditOnly);
  const auto buffer = openNote(QStringLiteral("initial.md"), QByteArrayLiteral("A plain note.\n"));
  QVERIFY(buffer.isValid());
  const int previousViews = webViewCount();
  Window window(m_services, buffer, nullptr, read ? ViewWindowMode::Read : ViewWindowMode::Edit);
  showWindow(window);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QCOMPARE(viewer != nullptr, read || preview);
  QCOMPARE(window.findChild<MarkdownEditor *>() != nullptr, !read);
  QVERIFY(!window.isModified());
  if (viewer) {
    QCOMPARE(viewer->page()->webChannel()->registeredObjects().value(QStringLiteral("vxAdapter")),
             static_cast<QObject *>(viewer->adapter()));
    QCOMPARE(viewer->page()->webChannel()->registeredObjects().value(QStringLiteral("vxJobs")),
             static_cast<QObject *>(viewer->jobSession()));
    QTRY_VERIFY_WITH_TIMEOUT(viewer->jobSession()->isReady(), 30000);
  } else {
    QCOMPARE(webViewCount(), previousViews);
  }
}

void TestMarkdownViewWindowLazy::statusPlacementFollowsMode() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditOnly);
  const auto buffer = openNote(QStringLiteral("status-placement.md"),
                               QByteArrayLiteral("# Status placement\n\nA plain note.\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *surface = window.findChild<QSplitter *>(QString(), Qt::FindDirectChildrenOnly);
  auto *bar = window.statusBar();
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(surface && bar && viewer);
  QTRY_VERIFY_WITH_TIMEOUT(viewer->jobSession()->isReady(), 30000);
  const auto rectInWindow = [&](QWidget *p_widget) {
    return QRect(p_widget->mapTo(&window, QPoint()), p_widget->size());
  };
  QTRY_VERIFY(!bar->isVisible());
  QTRY_COMPARE(rectInWindow(surface).bottom(), window.contentsRect().bottom());
  const QRect initialReadSurface = rectInWindow(surface);

  window.setMode(ViewWindowMode::Edit);
  QTRY_VERIFY(bar->isVisible());
  QTRY_COMPARE(rectInWindow(surface).bottom() + 1, rectInWindow(bar).top());
  QVERIFY(!rectInWindow(surface).intersects(rectInWindow(bar)));
  QCOMPARE(rectInWindow(bar).bottom(), window.contentsRect().bottom());
  const QRect editSurface = rectInWindow(surface);
  const QRect editBar = rectInWindow(bar);
  QVERIFY(editSurface.height() < initialReadSurface.height());
  const QString message = QStringLiteral("https://example.com/") + QString(4096, QLatin1Char('x'));

  bar->showMessage(message, 0);
  QTRY_VERIFY(bar->isMessageVisible());
  QCoreApplication::processEvents();
  QCOMPARE(rectInWindow(surface), editSurface);
  QCOMPARE(rectInWindow(bar), editBar);
  bar->showMessage(QString());
  QTRY_VERIFY(!bar->isMessageVisible());
  QCoreApplication::processEvents();
  QVERIFY(bar->isVisible());
  QCOMPARE(rectInWindow(surface), editSurface);
  QCOMPARE(rectInWindow(bar), editBar);

  bar->showMessage(message, 100);
  QVERIFY(bar->isMessageVisible());
  QCoreApplication::processEvents();
  QCOMPARE(rectInWindow(surface), editSurface);
  QCOMPARE(rectInWindow(bar), editBar);
  QTRY_VERIFY_WITH_TIMEOUT(!bar->isMessageVisible(), 5000);
  QCoreApplication::processEvents();
  QVERIFY(bar->isVisible());
  QCOMPARE(rectInWindow(surface), editSurface);
  QCOMPARE(rectInWindow(bar), editBar);

  window.setMode(ViewWindowMode::Read);
  viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QTRY_VERIFY_WITH_TIMEOUT(viewer->jobSession()->isReady(), 30000);
  QTRY_VERIFY(!bar->isVisible());
  QTRY_COMPARE(rectInWindow(surface), initialReadSurface);
  const QRect readSurface = rectInWindow(surface);
  const QRect readViewer = rectInWindow(viewer);
  QCOMPARE(readSurface.bottom(), window.contentsRect().bottom());

  bar->showMessage(message, 0);
  QTRY_VERIFY(bar->isVisible() && bar->isMessageVisible());
  QCoreApplication::processEvents();
  QCOMPARE(rectInWindow(surface), readSurface);
  QCOMPARE(rectInWindow(viewer), readViewer);
  QVERIFY(rectInWindow(surface).intersects(rectInWindow(bar)));
  QVERIFY(rectInWindow(viewer).intersects(rectInWindow(bar)));
  QCOMPARE(rectInWindow(bar).bottom(), readSurface.bottom());
  bar->showMessage(QString());
  QTRY_VERIFY(!bar->isVisible() && !bar->isMessageVisible());
  QCoreApplication::processEvents();
  QCOMPARE(rectInWindow(surface), readSurface);
  QCOMPARE(rectInWindow(viewer), readViewer);

  bar->showMessage(message, 100);
  QVERIFY(bar->isVisible() && bar->isMessageVisible());
  QCoreApplication::processEvents();
  QCOMPARE(rectInWindow(surface), readSurface);
  QCOMPARE(rectInWindow(viewer), readViewer);
  QVERIFY(rectInWindow(viewer).intersects(rectInWindow(bar)));
  QTRY_VERIFY_WITH_TIMEOUT(!bar->isMessageVisible(), 5000);
  QTRY_VERIFY(!bar->isVisible());
  QCoreApplication::processEvents();
  QCOMPARE(rectInWindow(surface), readSurface);
  QCOMPARE(rectInWindow(viewer), readViewer);
  QCOMPARE(rectInWindow(surface).bottom(), window.contentsRect().bottom());

  window.setMode(ViewWindowMode::Edit);
  QTRY_VERIFY(bar->isVisible());
  QTRY_COMPARE(rectInWindow(surface).bottom() + 1, rectInWindow(bar).top());
  QVERIFY(!rectInWindow(surface).intersects(rectInWindow(bar)));
  QCOMPARE(rectInWindow(surface), editSurface);
  QCOMPARE(rectInWindow(bar), editBar);
}

void TestMarkdownViewWindowLazy::linkHoverBridgesGaps() {
  const auto buffer = openNote(QStringLiteral("link-hover.md"), QByteArrayLiteral("# Links\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *viewer = window.findChild<MarkdownViewer *>();
  auto *bar = window.statusBar();
  QVERIFY(viewer && bar);
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Links")));
  auto *label = bar->findChild<QLabel *>(QStringLiteral("StatusBarMessageLabel"));
  QVERIFY(label);
  QSignalSpy visibility(bar, &StatusBar::messageVisibilityChanged);

  const QString first = QStringLiteral("https://example.com/first");
  const QString second = QStringLiteral("https://example.com/second");
  emit viewer->linkHovered(first);
  QVERIFY(label->isVisible());
  emit viewer->linkHovered(QString());
  QCOMPARE(label->text(), first);
  emit viewer->linkHovered(second);
  QCOMPARE(label->text(), second);
  QTest::qWait(350); // Past the first link's pending dismissal.
  QVERIFY(label->isVisible());
  QCOMPARE(visibility.count(), 1);

  emit viewer->linkHovered(QString());
  QVERIFY(label->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 2000);
  QCOMPARE(visibility.count(), 2);

  emit viewer->linkHovered(first);
  bar->showMessage(QStringLiteral("Saved"), 0);
  emit viewer->linkHovered(QString());
  QTest::qWait(350);
  QVERIFY(label->isVisible());
  QCOMPARE(label->text(), QStringLiteral("Saved"));
}

void TestMarkdownViewWindowLazy::assistanceBeforeReader() {
  const auto first = openNote(QStringLiteral("first.md"), QByteArrayLiteral("# First\n"));
  const auto second = openNote(QStringLiteral("second.md"), QByteArrayLiteral("# Second\n"));
  QVERIFY(first.isValid() && second.isValid());
  const int previousViews = webViewCount();
  Window firstWindow(m_services, first, nullptr, ViewWindowMode::Edit);
  Window secondWindow(m_services, second, nullptr, ViewWindowMode::Edit);
  showWindow(firstWindow);
  showWindow(secondWindow);
  auto *editor = firstWindow.findChild<MarkdownEditor *>();
  auto *helper = firstWindow.findChild<PreviewHelper *>();
  auto *secondHelper = secondWindow.findChild<PreviewHelper *>();
  QVERIFY(editor && helper && secondHelper);
  bool graphPixels = false;
  bool mathPixels = false;
  connect(secondHelper, &PreviewHelper::inplacePreviewMathBlockUpdated, &secondWindow,
          [&](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
            for (const auto &item : p_items) {
              mathPixels |= item && !item->m_image.isNull();
            }
          });
  connect(helper, &PreviewHelper::inplacePreviewCodeBlockUpdated, &firstWindow,
          [&](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
            for (const auto &item : p_items) {
              graphPixels |= item && !item->m_image.isNull();
            }
          });
  appendDraft(editor, QStringLiteral("\n```javascript\nconst answer = 42;\n```\n\n"
                                     "```mermaid\ngraph TD; A-->B;\n```\n"));
  appendDraft(secondWindow.findChild<MarkdownEditor *>(),
              QStringLiteral("\n$$\n\\alpha^2 + 17\n$$\n"));
  QTRY_VERIFY_WITH_TIMEOUT(graphPixels && mathPixels, 30000);
  // Native fenced-code highlighting and both shared-runtime preview consumers
  // work without constructing a document reader for either editor.
  QTRY_VERIFY_WITH_TIMEOUT(sourceTokenColor(editor, 3).isValid() &&
                               sourceTokenColor(editor, 3, 15).isValid() &&
                               sourceTokenColor(editor, 3) != sourceTokenColor(editor, 3, 15),
                           30000);
  QCOMPARE(webViewCount(), previousViews + 1);
  QVERIFY(!firstWindow.findChild<MarkdownViewer *>());
  QVERIFY(!secondWindow.findChild<MarkdownViewer *>());

  auto *clipboard = new QMimeData();
  clipboard->setHtml(QStringLiteral("<p><strong>converted draft</strong></p>"));
  clipboard->setText(QStringLiteral("converted draft"));
  QApplication::clipboard()->setMimeData(clipboard);
  QVERIFY(QMetaObject::invokeMethod(editor, "parseToMarkdownAndPaste", Qt::DirectConnection));
  QTRY_VERIFY_WITH_TIMEOUT(editor->getText().contains(QStringLiteral("**converted draft**")),
                           30000);
  QVERIFY(!firstWindow.findChild<MarkdownViewer *>());
}

void TestMarkdownViewWindowLazy::parseToMarkdownIndicatorLifecycle() {
  const auto buffer = openNote(QStringLiteral("paste-indicator.md"), "initial\n");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *bar = window.statusBar();
  QVERIFY(bar);

  const auto findIndicator = [bar]() -> QLabel * {
    for (auto *label : bar->findChildren<QLabel *>()) {
      if (label->text().contains(QStringLiteral("Converting HTML to Markdown"))) {
        return label;
      }
    }
    return nullptr;
  };
  auto *indicator = findIndicator();
  QVERIFY(indicator);
  QVERIFY(!indicator->isVisible());

  // 1. Pre-existing and mid-flight transient messages do not hide the indicator;
  //    completion hides the indicator and inserts converted Markdown.
  bar->showMessage(QStringLiteral("Existing notice"), 10000);
  QVERIFY(bar->isMessageVisible());
  auto *clipboard = new QMimeData();
  clipboard->setHtml(QStringLiteral("<p><strong>pasted bold</strong></p>"));
  clipboard->setText(QStringLiteral("pasted bold"));
  QApplication::clipboard()->setMimeData(clipboard);
  QVERIFY(QMetaObject::invokeMethod(editor, "parseToMarkdownAndPaste", Qt::DirectConnection));
  QVERIFY(indicator->isVisible());
  QVERIFY(!bar->isMessageVisible());
  bar->showMessage(QStringLiteral("Mid-flight hover"), 10000);
  QVERIFY(indicator->isVisible());
  QVERIFY(!bar->isMessageVisible());
  QTRY_VERIFY_WITH_TIMEOUT(editor->getText().contains(QStringLiteral("**pasted bold**")), 30000);
  QVERIFY(!indicator->isVisible());
  bar->showMessage(QString());

  // 2. Switching to Read cancels pending paste indicator without error message or late insertion.
  auto *webJobs = window.findChild<MarkdownWebJobController *>();
  QVERIFY(webJobs);
  auto *clipboard2 = new QMimeData();
  clipboard2->setHtml(QStringLiteral("<p><em>cancelled paste</em></p>"));
  clipboard2->setText(QStringLiteral("cancelled paste"));
  QApplication::clipboard()->setMimeData(clipboard2);
  QVERIFY(QMetaObject::invokeMethod(editor, "parseToMarkdownAndPaste", Qt::DirectConnection));
  QVERIFY(indicator->isVisible());
  window.setMode(ViewWindowMode::Read);
  QVERIFY(!indicator->isVisible());
  QVERIFY(!bar->isMessageVisible());
  window.setMode(ViewWindowMode::Edit);
  QVERIFY(!indicator->isVisible());
  QTest::qWait(200);
  QVERIFY(!editor->getText().contains(QStringLiteral("*cancelled paste*")));

  // 3. Controller cancellation (invalidate) clears indicator silently without error message.
  auto *clipboardCancel = new QMimeData();
  clipboardCancel->setHtml(QStringLiteral("<p><em>invalidated paste</em></p>"));
  clipboardCancel->setText(QStringLiteral("invalidated paste"));
  QApplication::clipboard()->setMimeData(clipboardCancel);
  QVERIFY(QMetaObject::invokeMethod(editor, "parseToMarkdownAndPaste", Qt::DirectConnection));
  QVERIFY(indicator->isVisible());
  webJobs->invalidate();
  QVERIFY(!indicator->isVisible());
  QVERIFY(!bar->isMessageVisible());
  QVERIFY(!editor->getText().contains(QStringLiteral("*invalidated paste*")));

  // 4. Stale timestamp does not clear a newer pending indicator; failure clears it
  //    and shows the transient error message.
  auto *clipboard3 = new QMimeData();
  clipboard3->setHtml(QStringLiteral("<p><em>failure check</em></p>"));
  clipboard3->setText(QStringLiteral("failure check"));
  QApplication::clipboard()->setMimeData(clipboard3);
  QSignalSpy requested(editor, &MarkdownEditor::htmlToMarkdownRequested);
  QVERIFY(QMetaObject::invokeMethod(editor, "parseToMarkdownAndPaste", Qt::DirectConnection));
  QCOMPARE(requested.count(), 1);
  const auto activeStamp = requested.first().at(1).value<TimeStamp>();
  QVERIFY(indicator->isVisible());

  // Stale completion and failure must be ignored.
  emit webJobs->htmlToMarkdownReady(0, activeStamp - 1, QStringLiteral("stale"));
  QVERIFY(indicator->isVisible());
  QVERIFY(!editor->getText().contains(QStringLiteral("stale")));
  emit webJobs->operationFailed(QStringLiteral("markdown.htmlToMarkdown"), 0, activeStamp - 1,
                                QStringLiteral("stale error"));
  QVERIFY(indicator->isVisible());
  QVERIFY(!bar->isMessageVisible());

  // Matching failure clears the indicator and shows the transient error message.
  emit webJobs->operationFailed(QStringLiteral("markdown.htmlToMarkdown"), 0, activeStamp,
                                QStringLiteral("conversion failed"));
  QVERIFY(!indicator->isVisible());
  QVERIFY(bar->isMessageVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!bar->isMessageVisible(), 6000);
}

void TestMarkdownViewWindowLazy::sourceOnlySyntaxWithoutWebRuntime_data() {
  QTest::addColumn<QString>("renderer");
  QTest::addColumn<bool>("protectedNote");
  for (const auto &renderer :
       {QStringLiteral("katex"), QStringLiteral("mathjax"), QStringLiteral("typst")}) {
    QTest::newRow(qPrintable(renderer + QStringLiteral("-ordinary"))) << renderer << false;
    QTest::newRow(qPrintable(renderer + QStringLiteral("-protected"))) << renderer << true;
  }
}

void TestMarkdownViewWindowLazy::sourceOnlySyntaxWithoutWebRuntime() {
  QFETCH(QString, renderer);
  QFETCH(bool, protectedNote);
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  markdownConfig().setMathRenderer(renderer);
  const auto buffer = protectedNote ? openProtectedNote(QByteArrayLiteral("# Native source\n"))
                                    : openNote(QStringLiteral("native-source.md"),
                                               QByteArrayLiteral("# Native source\n"));
  QVERIFY(buffer.isValid());
  const int previousViews = webViewCount();
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  const auto math = renderer == QStringLiteral("typst") ? QStringLiteral("#let answer = 42")
                                                        : QStringLiteral("\\frac{42}{17}");
  appendDraft(editor,
              QStringLiteral("\n```javascript\nconst answer = 42;\n```\n\n$$\n%1\n$$\n").arg(math));
  const auto source = editor->getText();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->document()->availableUndoSteps();
  const auto mathLine = editor->document()->find(math).blockNumber();
  const auto numberColumn = math.indexOf(QStringLiteral("42"));
  QTRY_VERIFY_WITH_TIMEOUT(sourceTokenColor(editor, 3).isValid() &&
                               sourceTokenColor(editor, 3, 15).isValid() &&
                               sourceTokenColor(editor, 3) != sourceTokenColor(editor, 3, 15),
                           10000);
  const bool typst = renderer == QStringLiteral("typst");
  const auto delimiter = typst ? QStringLiteral("$") : QStringLiteral("$$");
  const auto nativeSource = delimiter + QLatin1Char('\n') + math + QLatin1Char('\n') + delimiter;
  vte::SyntaxHighlighting syntax(
      vte::SyntaxHighlighting::resolveTheme(m_theme->getMarkdownEditorHighlightTheme()));
  const auto expected = syntax.highlight(QStringView(nativeSource),
                                         typst ? QStringLiteral("Typst") : QStringLiteral("LaTeX"));
  QVERIFY2(expected.error.isEmpty(), qPrintable(expected.error));
  for (const int column : {0, static_cast<int>(numberColumn)}) {
    const auto color = nativeTokenColor(expected, delimiter.size() + 1 + column);
    QVERIFY(color.isValid());
    QTRY_COMPARE_WITH_TIMEOUT(sourceTokenColor(editor, mathLine, column), color, 10000);
  }
  QCOMPARE(editor->getText(), source);
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QCOMPARE(editor->document()->availableUndoSteps(), undo);
  QVERIFY(window.isModified());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QCOMPARE(webViewCount(), previousViews);
}

void TestMarkdownViewWindowLazy::mathNoteWithReadyRuntime_data() {
  QTest::addColumn<bool>("displayMath");
  QTest::newRow("inline") << false;
  QTest::newRow("display") << true;
}

void TestMarkdownViewWindowLazy::mathNoteWithReadyRuntime() {
  QFETCH(bool, displayMath);
  auto *session = m_webService->sharedSession();
  QVERIFY(session);
  QTRY_VERIFY_WITH_TIMEOUT(session->isReady(), 10000);
  // Window construction can process events, including the first display-math request.
  QSignalSpy requests(session, &WebViewJobSession::jobRequested);
  const int previousViews = webViewCount();
  const QStringList expressions =
      displayMath
          ? QStringList{QStringLiteral("\\frac{1}{2}"), QStringLiteral("\\sqrt{4} + \\alpha"),
                        QStringLiteral("\\sum_{i=1}^{3} i")}
          : QStringList{QStringLiteral("x^2"), QStringLiteral("y^2"), QStringLiteral("z^2")};
  QStringList formulas;
  for (const auto &expression : expressions) {
    formulas.append(displayMath ? QStringLiteral("$$\n%1\n$$").arg(expression)
                                : QStringLiteral("$%1$").arg(expression));
  }
  const auto source = (QStringLiteral("# Warm runtime\n\n") +
                       formulas.join(QStringLiteral("\n\n")) + QLatin1Char('\n'))
                          .toUtf8();
  const auto buffer = openNote(QStringLiteral("warm-math.md"), source);
  QVERIFY(buffer.isValid());
  QVector<QSharedPointer<vte::PreviewItem>> previews;
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  auto *helper = window.findChild<PreviewHelper *>();
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(helper && editor);
  connect(helper, &PreviewHelper::inplacePreviewMathBlockUpdated, &window,
          [&](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) { previews = p_items; });
  showWindow(window);
  QTRY_COMPARE_WITH_TIMEOUT(previews.size(), 3, 10000);
  std::unique_ptr<vte::SyntaxHighlighting> syntax;
  if (displayMath) {
    syntax = std::make_unique<vte::SyntaxHighlighting>(
        vte::SyntaxHighlighting::resolveTheme(m_theme->getMarkdownEditorHighlightTheme()));
  }
  for (int i = 0; i < previews.size(); ++i) {
    QVERIFY(previews[i]);
    QVERIFY(!previews[i]->m_image.isNull());
    QCOMPARE(previews[i]->m_blockNumber, displayMath ? 4 + i * 4 : 2 + i * 2);
    if (displayMath) {
      // Observe applied syntax styles, even if a result arrived during construction.
      const int line = 3 + i * 4;
      const int braceColumn = expressions[i].indexOf(QLatin1Char('{'));
      const auto expected = syntax->highlight(QStringView(formulas[i]), QStringLiteral("LaTeX"));
      QVERIFY2(expected.error.isEmpty(), qPrintable(expected.error));
      for (const int column : {0, braceColumn}) {
        const auto color = nativeTokenColor(expected, 3 + column);
        QVERIFY(color.isValid());
        QTRY_COMPARE_WITH_TIMEOUT(sourceTokenColor(editor, line, column), color, 10000);
      }
    }
  }
  QSet<QString> submittedMath;
  for (const auto &request : requests) {
    if (request[1].toString() == QStringLiteral("markdown.previewMath")) {
      submittedMath.insert(request[2].toJsonObject().value(QStringLiteral("source")).toString());
    }
  }
  QCOMPARE(submittedMath, QSet<QString>(formulas.cbegin(), formulas.cend()));
  QCOMPARE(editor->getText(), QString::fromUtf8(source));
  QVERIFY(!window.isModified());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QCOMPARE(webViewCount(), previousViews);
}

void TestMarkdownViewWindowLazy::endpointChangeReplaysCachedMath() {
  const QString mathJaxScript = QStringLiteral(VNOTE_TEST_MATHJAX_SCRIPT);
  QVERIFY2(QFile::exists(mathJaxScript), qPrintable(mathJaxScript));
  markdownConfig().setMathRenderer(QStringLiteral("mathjax"));
  markdownConfig().setMathJaxScript(QUrl::fromLocalFile(mathJaxScript).toString());
  const auto buffer =
      openNote(QStringLiteral("endpoint-math.md"), QByteArrayLiteral("# Math scope\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *jobs = window.findChild<MarkdownWebJobController *>();
  QVERIFY(editor && jobs);
  QHash<quint64, QImage> images;
  connect(jobs, &MarkdownWebJobController::mathPreviewDataReady, &window,
          [&](const MarkdownWebJobController::PreviewData &p_data) {
            const auto image = QImage::fromData(p_data.m_data);
            if (!image.isNull())
              images.insert(p_data.m_id, image);
          });
  appendDraft(editor, QStringLiteral("\n$$\n\\def\\vxendpointmacro{ABCD}\\vxendpointmacro\n$$\n\n"
                                     "$$\n\\vxendpointmacro\n$$\n"));
  QTRY_VERIFY_WITH_TIMEOUT(images.contains(0) && images.contains(1), 30000);
  QCOMPARE(images.value(0), images.value(1));
  QVERIFY(!window.findChild<MarkdownViewer *>());
  const auto expectedImage = images.value(1);
  const auto source = editor->getText();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  images.clear();

  // Initialize an empty reader without rendering the note so the new reader cannot
  // accidentally inherit macros from document rendering.
  QVERIFY(window.setupViewer());
  window.initializeViewerPage();
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QStringList replayed;
  connect(viewer->jobSession(), &WebViewJobSession::jobRequested, &window,
          [&](const QString &, const QString &p_operation, const QJsonObject &p_arguments) {
            if (p_operation == QStringLiteral("markdown.previewMath")) {
              replayed.append(p_arguments.value(QStringLiteral("source")).toString());
            }
          });
  QTRY_VERIFY_WITH_TIMEOUT(viewer->jobSession()->isReady(), 30000);
  QTRY_VERIFY_WITH_TIMEOUT(replayed.size() >= 2, 30000);
  QVERIFY(replayed.at(0).contains(QStringLiteral("\\def\\vxendpointmacro")));
  QVERIFY(!replayed.at(1).contains(QStringLiteral("\\def")));
  QVERIFY(replayed.at(1).contains(QStringLiteral("\\vxendpointmacro")));
  QTRY_VERIFY_WITH_TIMEOUT(images.contains(0) && images.contains(1), 30000);
  QCOMPARE(images.value(1), expectedImage);
  QCOMPARE(editor->getText(), source);
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  QVERIFY(window.isModified());
  QVERIFY(editor->isVisible() && viewer->isHidden());
}

void TestMarkdownViewWindowLazy::firstReaderUsesCurrentDraft_data() {
  QTest::addColumn<bool>("preview");
  QTest::newRow("Read") << false;
  QTest::newRow("EditPreview") << true;
}

void TestMarkdownViewWindowLazy::firstReaderUsesCurrentDraft() {
  QFETCH(bool, preview);
  const auto buffer = openNote(QStringLiteral("draft.md"), QByteArrayLiteral("# Saved heading\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  appendDraft(editor, QStringLiteral("\n# Current unsaved heading\n"));
  const auto source = editor->getText();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  QVERIFY(window.isModified());
  if (preview) {
    markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
    window.handleEditorConfigChange();
  } else {
    window.setMode(ViewWindowMode::Read);
  }
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QTRY_VERIFY_WITH_TIMEOUT(viewer->jobSession()->isReady(), 30000);
  QTRY_VERIFY_WITH_TIMEOUT(evaluate(viewer->page(), QStringLiteral("document.body.innerText"))
                               .toString()
                               .contains(QStringLiteral("Current unsaved heading")),
                           30000);
  QCOMPARE(window.getLatestContent(), source);
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QVERIFY(window.isModified());
  if (!preview)
    window.setMode(ViewWindowMode::Edit);
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  editor->getTextEdit()->document()->undo();
  QCOMPARE(editor->getText(), QStringLiteral("# Saved heading\n"));
}

void TestMarkdownViewWindowLazy::concealmentMenuPreservesSourceAndPresets() {
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const QString suffix = QStringLiteral("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
  const QString imageUrl = QStringLiteral("https://example.invalid/image/") + suffix;
  const QString linkUrl = QStringLiteral("https://example.invalid/link/") + suffix;
  const QString referenceUrl = QStringLiteral("https://example.invalid/reference/") + suffix;
  const QString source =
      QStringLiteral("# Heading ###\n\n*emphasis*\n\n**strong**\n\n~~strike~~\n\n==mark==\n\n"
                     "`code`\n\n[label](%1)\n\n$math$\n\n$$display$$\n\n"
                     "![image](%2)\n\n[reference]: %3\n\noutside")
          .arg(linkUrl, imageUrl, referenceUrl);
  const auto firstBuffer = openNote(QStringLiteral("conceal-first.md"), source.toUtf8());
  const auto secondBuffer = openNote(QStringLiteral("conceal-second.md"), source.toUtf8());
  QVERIFY(firstBuffer.isValid() && secondBuffer.isValid());
  Window first(m_services, firstBuffer, nullptr, ViewWindowMode::Edit);
  Window second(m_services, secondBuffer, nullptr, ViewWindowMode::Edit);
  showWindow(second);
  showWindow(first);
  auto *firstEditor = first.findChild<MarkdownEditor *>();
  auto *secondEditor = second.findChild<MarkdownEditor *>();
  QVERIFY(firstEditor && secondEditor);
  appendDraft(firstEditor, QStringLiteral(" draft"));
  auto firstCursor = firstEditor->getTextEdit()->textCursor();
  firstCursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, 3);
  firstEditor->getTextEdit()->setTextCursor(firstCursor);
  auto secondCursor = secondEditor->getTextEdit()->textCursor();
  secondCursor.movePosition(QTextCursor::End);
  secondCursor.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor, 3);
  secondEditor->getTextEdit()->setTextCursor(secondCursor);
  const auto firstUndo = firstEditor->document()->availableUndoSteps();
  const auto secondUndo = secondEditor->document()->availableUndoSteps();
  const auto firstRedo = firstEditor->document()->availableRedoSteps();
  const auto secondRedo = secondEditor->document()->availableRedoSteps();

  // Host the same editor-config notification boundary as ViewAreaController.
  int notifications = 0;
  const int hook =
      m_hooks->addAction(HookNames::ConfigEditorChanged, [&](HookContext &, const QVariantMap &) {
        ++notifications;
        first.handleEditorConfigChange();
        second.handleEditorConfigChange();
      });
  const auto removeHook = qScopeGuard([&] { m_hooks->removeAction(hook); });
  const QList<QPair<QString, Mode>> presets{
      {QStringLiteral("concealmentNoneAction"), Mode::None},
      {QStringLiteral("concealmentPassiveAction"), Mode::Passive},
      {QStringLiteral("concealmentModerateAction"), Mode::Moderate},
      {QStringLiteral("concealmentAggressiveAction"), Mode::Aggressive}};
  QList<QMenu *> menus;
  for (auto *window : {&first, &second}) {
    auto *action = window->findChild<QAction *>(QStringLiteral("concealmentAction"));
    QVERIFY(action && action->menu());
    QVERIFY(action->isVisible());
    auto *menu = action->menu();
    menus.append(menu);
    for (const auto &entry : presets) {
      auto *preset = menu->findChild<QAction *>(entry.first);
      QVERIFY(preset);
      QCOMPARE(preset->data().toInt(), static_cast<int>(entry.second));
      QCOMPARE(preset->isChecked(), entry.second == Mode::None);
    }
  }
  const auto verifyChecked = [](QMenu *p_menu, Mode p_mode) {
    for (auto *action : p_menu->actions()) {
      QCOMPARE(action->isChecked(), action->data().toInt() == static_cast<int>(p_mode));
    }
  };
  const auto width = [](MarkdownEditor *p_editor, const QString &p_token, int p_length) {
    const int position = p_editor->getText().indexOf(p_token);
    const auto block = p_editor->document()->findBlock(position);
    if (position < 0 || !block.isValid()) {
      return qreal(-1);
    }
    p_editor->document()->documentLayout()->blockBoundingRect(block);
    const auto line = block.layout()->lineForTextPosition(position - block.position());
    return line.isValid() ? qAbs(line.cursorToX(position + p_length - block.position()) -
                                 line.cursorToX(position - block.position()))
                          : qreal(-1);
  };
  const QList<QPair<QString, int>> syntax{
      {QStringLiteral("# Heading"), 1},  {QStringLiteral("###"), 3},
      {QStringLiteral("*emphasis*"), 1}, {QStringLiteral("**strong**"), 2},
      {QStringLiteral("~~strike~~"), 2}, {QStringLiteral("==mark=="), 2},
      {QStringLiteral("`code`"), 1},     {QStringLiteral("[label]"), 1},
      {QStringLiteral("$math$"), 1},     {QStringLiteral("$$display$$"), 2}};
  const QStringList urls{imageUrl, linkUrl, referenceUrl};
  QList<QList<qreal>> fullWidths;
  for (auto *editor : {firstEditor, secondEditor}) {
    QList<qreal> widths;
    for (const auto &url : urls) {
      QTRY_VERIFY(width(editor, url, url.size()) > 1.0);
      widths.append(width(editor, url, url.size()));
    }
    fullWidths.append(widths);
  }
  const auto hasDisplay = [&](Mode p_mode) {
    const bool hidesMarkers = p_mode == Mode::Moderate || p_mode == Mode::Aggressive;
    int editorIndex = 0;
    for (auto *editor : {firstEditor, secondEditor}) {
      for (const auto &span : syntax) {
        const qreal actual = width(editor, span.first, span.second);
        if (actual < 0 || (hidesMarkers ? actual > 0.1 : actual <= 0.1)) {
          return false;
        }
      }
      for (int index = 0; index < urls.size(); ++index) {
        const auto &url = urls.at(index);
        const qreal full = fullWidths.at(editorIndex).at(index);
        const qreal actual = width(editor, url, url.size());
        if (actual < 0 ||
            (p_mode == Mode::None ? qAbs(actual - full) >= 1.0 : actual + 1.0 >= full)) {
          return false;
        }
        if (url == linkUrl && hidesMarkers && actual > 0.1) {
          return false;
        }
      }
      ++editorIndex;
    }
    return true;
  };
  const auto verifySourceState = [&] {
    QCOMPARE(first.findChild<MarkdownEditor *>(), firstEditor);
    QCOMPARE(second.findChild<MarkdownEditor *>(), secondEditor);
    QCOMPARE(firstEditor->getText(), source + QStringLiteral(" draft"));
    QCOMPARE(secondEditor->getText(), source);
    QCOMPARE(firstEditor->getTextEdit()->textCursor().position(), firstCursor.position());
    QCOMPARE(firstEditor->getTextEdit()->textCursor().anchor(), firstCursor.anchor());
    QCOMPARE(secondEditor->getTextEdit()->textCursor().position(), secondCursor.position());
    QCOMPARE(secondEditor->getTextEdit()->textCursor().anchor(), secondCursor.anchor());
    QCOMPARE(firstEditor->document()->availableUndoSteps(), firstUndo);
    QCOMPARE(secondEditor->document()->availableUndoSteps(), secondUndo);
    QCOMPARE(firstEditor->document()->availableRedoSteps(), firstRedo);
    QCOMPARE(secondEditor->document()->availableRedoSteps(), secondRedo);
    QVERIFY(firstEditor->document()->isModified());
    QVERIFY(!secondEditor->document()->isModified());
    QVERIFY(first.isModified());
    QVERIFY(!second.isModified());
  };
  QTRY_VERIFY(hasDisplay(Mode::None));
  int transitions = 0;
  // Exercise every directed transition, alternating the editor that changes the global preset.
  for (const auto mode : {Mode::Passive, Mode::Moderate, Mode::Aggressive, Mode::None,
                          Mode::Moderate, Mode::Passive, Mode::Aggressive, Mode::Moderate,
                          Mode::None, Mode::Aggressive, Mode::Passive, Mode::None}) {
    auto *menu = menus.at(transitions % 2);
    auto *sibling = menus.at((transitions + 1) % 2);
    QAction *preset = nullptr;
    for (auto *action : menu->actions()) {
      if (action->data().toInt() == static_cast<int>(mode)) {
        preset = action;
        break;
      }
    }
    QVERIFY(preset);
    preset->trigger();
    ++transitions;
    QCOMPARE(markdownConfig().getConcealmentMode(), mode);
    QCOMPARE(notifications, transitions);
    verifyChecked(menu, mode);
    QTRY_VERIFY(hasDisplay(mode));
    verifySourceState();

    // Refresh through both opening boundaries, without native popup focus side effects.
    auto *parentMenu = qobject_cast<QMenu *>(sibling->parent());
    QVERIFY(parentMenu);
    auto *refreshMenu = transitions % 2 ? parentMenu : sibling;
    QVERIFY(QMetaObject::invokeMethod(refreshMenu, "aboutToShow", Qt::DirectConnection));
    verifyChecked(sibling, mode);
    QCOMPARE(notifications, transitions);
    preset->trigger();
    QCOMPARE(notifications, transitions);
    verifyChecked(menu, mode);
    verifySourceState();
  }
  firstEditor->getTextEdit()->document()->undo();
  QCOMPARE(firstEditor->getText(), source);
  firstEditor->getTextEdit()->document()->redo();
  QCOMPARE(firstEditor->getText(), source + QStringLiteral(" draft"));
}

void TestMarkdownViewWindowLazy::concealmentExperiencePrompt_data() {
  QTest::addColumn<int>("initialMode");
  QTest::addColumn<int>("response");
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  const QList<QPair<QString, Mode>> modes{{QStringLiteral("none"), Mode::None},
                                          {QStringLiteral("passive"), Mode::Passive},
                                          {QStringLiteral("moderate"), Mode::Moderate},
                                          {QStringLiteral("aggressive"), Mode::Aggressive}};
  const QList<QPair<QString, int>> responses{{QStringLiteral("close"), -2},
                                             {QStringLiteral("escape"), -1},
                                             {QStringLiteral("show"), 0},
                                             {QStringLiteral("moderate"), 1},
                                             {QStringLiteral("conceal"), 2}};
  for (const auto &mode : modes) {
    for (const auto &response : responses) {
      const auto name = mode.first + QLatin1Char('-') + response.first;
      QTest::newRow(qPrintable(name)) << static_cast<int>(mode.second) << response.second;
    }
  }
}

void TestMarkdownViewWindowLazy::concealmentExperiencePrompt() {
  QFETCH(int, initialMode);
  QFETCH(int, response);
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  const auto initial = static_cast<Mode>(initialMode);
  markdownConfig().setConcealmentMode(initial);
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const auto buffer = openNote(QStringLiteral("experience.md"), QByteArrayLiteral("**source**\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  appendDraft(editor, QStringLiteral("draft"));
  const auto source = editor->getText();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->document()->availableUndoSteps();
  const auto redo = editor->document()->availableRedoSteps();
  QVERIFY(window.isModified());
  int notifications = 0;
  const int hook =
      m_hooks->addAction(HookNames::ConfigEditorChanged, [&](HookContext &, const QVariantMap &) {
        ++notifications;
        window.handleEditorConfigChange();
      });
  const auto removeHook = qScopeGuard([&] { m_hooks->removeAction(hook); });
  auto &session = m_config->getSessionConfig();
  TestEnvironment environment;
  environment.m_markdownExperiencePromptEnabled = true;
  environment.apply(*m_config);
  window.hide();
  window.show();
  QTRY_VERIFY(window.findChild<QDialog *>(QStringLiteral("markdownConcealmentDialog")));
  QPointer<QDialog> dialog =
      window.findChild<QDialog *>(QStringLiteral("markdownConcealmentDialog"));
  QTRY_VERIFY(dialog->isVisible());
  auto *conceal = dialog->findChild<QRadioButton *>(QStringLiteral("concealMarkdownMarkersRadio"));
  auto *moderate =
      dialog->findChild<QRadioButton *>(QStringLiteral("moderateMarkdownMarkersRadio"));
  auto *show = dialog->findChild<QRadioButton *>(QStringLiteral("showMarkdownMarkersRadio"));
  QVERIFY(conceal && moderate && show);
  QCOMPARE(conceal->isChecked(), initial == Mode::Aggressive);
  QCOMPARE(moderate->isChecked(), initial == Mode::Moderate);
  QCOMPARE(show->isChecked(), initial == Mode::None || initial == Mode::Passive);
  QVERIFY(session.getHasConfirmedMarkdownEditorConcealment());
  QCOMPARE(notifications, 0);
  QCOMPARE(markdownConfig().getConcealmentMode(), initial);

  Mode expected = initial;
  if (response >= 0) {
    if (response == 0) {
      expected = Mode::Passive;
      show->setChecked(true);
    } else if (response == 1) {
      expected = Mode::Moderate;
      moderate->setChecked(true);
    } else {
      expected = Mode::Aggressive;
      conceal->setChecked(true);
    }
    dialog->accept();
  } else {
    // Even changing the pending choice must not mutate config on Escape or window close.
    (initial == Mode::Moderate ? conceal : moderate)->setChecked(true);
    if (response == -1) {
      QTest::keyClick(dialog.data(), Qt::Key_Escape);
    } else {
      dialog->close();
    }
  }
  QTRY_VERIFY(dialog.isNull());
  QCOMPARE(markdownConfig().getConcealmentMode(), expected);
  QCOMPARE(notifications, expected == initial ? 0 : 1);
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  QCOMPARE(editor->getText(), source);
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QCOMPARE(editor->getTextEdit()->textCursor().anchor(), cursor.anchor());
  QCOMPARE(editor->document()->availableUndoSteps(), undo);
  QCOMPARE(editor->document()->availableRedoSteps(), redo);
  QVERIFY(editor->document()->isModified());
  QVERIFY(window.isModified());
  QVERIFY(session.getHasConfirmedMarkdownEditorConcealment());

  // Cancellation and acceptance both consume the once-only session prompt, across views too.
  window.hide();
  showWindow(window);
  QVERIFY(!window.findChild<QDialog *>(QStringLiteral("markdownConcealmentDialog")));
  Window sibling(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(sibling);
  QVERIFY(!sibling.findChild<QDialog *>(QStringLiteral("markdownConcealmentDialog")));
  QCOMPARE(markdownConfig().getConcealmentMode(), expected);
  QCOMPARE(notifications, expected == initial ? 0 : 1);
}

void TestMarkdownViewWindowLazy::themeAndOptionsPreserveEditor() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const int previousViews = webViewCount();
  const auto buffer = openNote(QStringLiteral("theme.md"), QByteArrayLiteral("# Theme\n"));
  const auto cleanBuffer =
      openNote(QStringLiteral("clean-theme.md"), QByteArrayLiteral("Plain note\n"));
  QVERIFY(buffer.isValid() && cleanBuffer.isValid());
  Window cleanWindow(m_services, cleanBuffer, nullptr, ViewWindowMode::Edit);
  QVERIFY(!cleanWindow.isModified());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  appendDraft(editor, QStringLiteral("\n```javascript\nconst color = 42;\n```\n\n"
                                     "$$\n\\alpha^2 + 42\n$$\n"));
  const auto source = editor->getText();
  auto *textEdit = editor->getTextEdit();
  const auto cursor = textEdit->textCursor();
  const auto undo = textEdit->document()->availableUndoSteps();
  QTRY_VERIFY_WITH_TIMEOUT(sourceTokenColor(editor, 7).isValid(), 10000);
  const auto oldMathColor = sourceTokenColor(editor, 7);
  QTRY_VERIFY_WITH_TIMEOUT(sourceTokenColor(editor, 3).isValid(), 30000);
  const auto oldColor = sourceTokenColor(editor, 3);
  m_theme->switchTheme(QStringLiteral("vscode-dark"));
  QVERIFY(!cleanWindow.isModified());
  QVERIFY(!cleanWindow.findChild<MarkdownViewer *>());
  QTRY_VERIFY_WITH_TIMEOUT(
      sourceTokenColor(editor, 3).isValid() && sourceTokenColor(editor, 3) != oldColor, 30000);
  QTRY_VERIFY_WITH_TIMEOUT(
      sourceTokenColor(editor, 7).isValid() && sourceTokenColor(editor, 7) != oldMathColor, 10000);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QCOMPARE(editor->getText(), source);
  QCOMPARE(textEdit->textCursor().position(), cursor.position());
  QCOMPARE(textEdit->document()->availableUndoSteps(), undo);
  QVERIFY(window.isModified());
  const auto refreshedColor = sourceTokenColor(editor, 3);
  m_webService->invalidate();
  markdownConfig().setLinkifyEnabled(!markdownConfig().getLinkifyEnabled());
  cleanWindow.handleEditorConfigChange();
  QVERIFY(!cleanWindow.isModified());
  window.handleEditorConfigChange();
  QTRY_COMPARE(sourceTokenColor(editor, 3), refreshedColor);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QCOMPARE(editor->getText(), source);
  QCOMPARE(textEdit->textCursor().position(), cursor.position());
  QCOMPARE(textEdit->document()->availableUndoSteps(), undo);
  QCOMPARE(webViewCount(), previousViews);
  textEdit->document()->undo();
  QCOMPARE(editor->getText(), QStringLiteral("# Theme\n"));
}

void TestMarkdownViewWindowLazy::tableInsertionRoutes_data() {
  QTest::addColumn<int>("entry");
  QTest::newRow("toolbar-grid") << 0;
  QTest::newRow("popup-dialog") << 1;
  QTest::newRow("keyboard-dialog") << 2;
}

void TestMarkdownViewWindowLazy::tableInsertionRoutes() {
  QFETCH(int, entry);
  const auto buffer = openNote(QStringLiteral("table.md"), QByteArrayLiteral("\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *popup = window.findChild<TableInsertPopup *>();
  QVERIFY(editor && popup);
  auto *toolbar = qobject_cast<QToolBar *>(popup->parentWidget());
  QVERIFY(toolbar);
  auto *button = qobject_cast<QToolButton *>(toolbar->widgetForAction(popup->menuAction()));
  QVERIFY(button);
  window.resize(qMax(window.width(), toolbar->sizeHint().width() + 100), window.height());
  QTRY_VERIFY(button->isVisible());
  QVERIFY(toolbar->rect().contains(button->geometry()));
  const auto original = editor->getText();
  auto cursor = editor->getTextEdit()->textCursor();
  cursor.movePosition(QTextCursor::Start);
  editor->getTextEdit()->setTextCursor(cursor);

  int dialogs = 0;
  bool dialogWithPopup = false;
  QTimer dismissDialogs;
  connect(&dismissDialogs, &QTimer::timeout, &window, [&]() {
    for (auto *dialog : window.findChildren<TableInsertDialog *>()) {
      if (dialog->isVisible()) {
        ++dialogs;
        dialogWithPopup |= popup->isVisible();
        dialog->reject();
      }
    }
  });
  dismissDialogs.start(10);
  if (entry == 2) {
    const QKeySequence shortcut(m_config->getEditorConfig().getShortcut(EditorConfig::TypeTable));
    QVERIFY(!shortcut.isEmpty());
    QTest::keySequence(editor->getTextEdit(), shortcut);
    QTRY_COMPARE(dialogs, 1);
    QVERIFY(!popup->isVisible());
    QVERIFY(!dialogWithPopup);
    QCOMPARE(editor->getText(), original);
    return;
  }

  auto *buttonWindow = button->window()->windowHandle();
  QVERIFY(buttonWindow);
  const auto buttonPosition =
      buttonWindow->mapFromGlobal(button->mapToGlobal(button->rect().center()));

  bool finished = false;
  bool passed = false;
  QTimer watchdog;
  watchdog.setSingleShot(true);
  connect(&watchdog, &QTimer::timeout, popup, &QMenu::hide);
  QTimer drive;
  drive.setSingleShot(true);
  connect(&drive, &QTimer::timeout, &window, [&]() {
    const auto close = qScopeGuard([&]() {
      popup->hide();
      finished = true;
    });
    QVERIFY(popup->isVisible());
    // The opening press is still inside QToolButton::showMenu(). Use window-system
    // routing: a direct QWidget release bypasses the native popup's mouse grab.
    QTest::mouseRelease(buttonWindow, Qt::LeftButton, Qt::NoModifier, buttonPosition);
    QVERIFY(popup->isVisible());
    QCOMPARE(dialogs, 0);
    QVERIFY(!QApplication::activeModalWidget());
    QCOMPARE(editor->getText(), original);
    if (entry == 0) {
      auto *grid = popup->findChild<QWidget *>(QStringLiteral("tableInsertGrid"));
      QVERIFY(grid);
      QTest::mouseClick(grid, Qt::LeftButton, Qt::NoModifier,
                        QPoint(grid->width() * 3 / 14, grid->height() * 3 / 14));
      QCOMPARE(dialogs, 0);
    } else {
      auto *dialogButton =
          popup->findChild<QToolButton *>(QStringLiteral("tableInsertDialogButton"));
      QVERIFY(dialogButton);
      QTest::mouseClick(dialogButton, Qt::LeftButton);
      QCOMPARE(dialogs, 1);
      QVERIFY(!dialogWithPopup);
      QCOMPARE(editor->getText(), original);
    }
    QVERIFY(!popup->isVisible());
    passed = true;
  });
  watchdog.start(5000);
  drive.start(0);
  QTest::mousePress(buttonWindow, Qt::LeftButton, Qt::NoModifier, buttonPosition);
  drive.stop();
  watchdog.stop();
  QVERIFY(finished);
  QVERIFY(passed);
  if (entry == 0) {
    // Two body rows and two columns, excluding header/delimiter; no duplicate insertion.
    auto table = editor->getText();
    table.remove(QLatin1Char(' '));
    QCOMPARE(table, QStringLiteral("|||\n|---|---|\n|||\n|||\n"));
    editor->getTextEdit()->undo();
    QCOMPARE(editor->getText(), original);
  }
}

void TestMarkdownViewWindowLazy::imagePopupCreatesOnlyRequestedSurface() {
  const auto buffer = openNote(QStringLiteral("image.md"), QByteArrayLiteral("# Image draft\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  appendDraft(editor, QStringLiteral("Unsaved image source\n"));
  const auto source = editor->getText();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  const auto size = editor->size();
  QImage image(48, 24, QImage::Format_ARGB32);
  image.fill(Qt::red);
  QByteArray png;
  QBuffer bytes(&png);
  QVERIFY(bytes.open(QIODevice::WriteOnly));
  QVERIFY(image.save(&bytes, "PNG"));
  const auto url =
      QStringLiteral("data:image/png;base64,%1").arg(QString::fromLatin1(png.toBase64()));
  auto *splitter = qobject_cast<QSplitter *>(editor->parentWidget());
  QVERIFY(splitter);
  const int splitterCount = splitter->count();
  const auto splitterSizes = splitter->sizes();
  editor->imageViewRequested(url);
  // EditOnly uses the native ImageViewer overlay and must never spin up MarkdownViewer.
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QPointer<ImageViewer> overlay =
      window.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer"));
  QVERIFY(overlay && overlay->isVisible());
  QCOMPARE(splitter->count(), splitterCount);
  QCOMPARE(splitter->sizes(), splitterSizes);
  QVERIFY(editor->isVisible());
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!overlay);
  QTRY_VERIFY(editor->getTextEdit()->hasFocus());
  // Active/DTD SVG must be rejected by passive-image validation; passive SVG must open.
  const auto activeSvgUrl = QStringLiteral(
      "data:image/"
      "svg+xml;charset=utf-8,%3C!DOCTYPE%20svg%3E%3Csvg%20xmlns%3D%22http%3A%2F%2Fwww.w3."
      "org%2F2000%2Fsvg%22%20width%3D%2216%22%20height%3D%2216%22%3E%3Cscript%2F%3E%3C%2Fsvg%3E");
  editor->imageViewRequested(activeSvgUrl);
  QVERIFY(!window.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer")));
  const auto passiveSvgUrl = QStringLiteral(
      "data:image/svg+xml;charset=utf-8,%3Csvg%20xmlns%3D%22http%3A%2F%2Fwww.w3.org%2F2000%2Fsvg"
      "%22%20width%3D%2224%22%20height%3D%2224%22%3E%3Crect%20width%3D%2224%22%20height%3D%2224%22"
      "%20fill%3D%22red%22%2F%3E%3C%2Fsvg%3E");
  editor->imageViewRequested(passiveSvgUrl);
  QPointer<ImageViewer> svgOverlay =
      window.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer"));
  QVERIFY(svgOverlay && svgOverlay->isVisible());
  QTRY_VERIFY(svgOverlay->getCamera().has_value());
  QTest::keyClick(svgOverlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!svgOverlay);
  // Escape must cancel a pending remote HTTP image request before it completes.
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QPointer<QTcpSocket> pendingConn;
  QObject::connect(&server, &QTcpServer::newConnection, &server,
                   [&]() { pendingConn = server.nextPendingConnection(); });
  editor->imageViewRequested(
      QStringLiteral("http://127.0.0.1:%1/slow.png").arg(server.serverPort()));
  QTRY_VERIFY(pendingConn);
  QTest::keyClick(editor->getTextEdit(), Qt::Key_Escape);
  QCoreApplication::processEvents();
  if (pendingConn) {
    pendingConn->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: " +
                       QByteArray::number(png.size()) + "\r\n\r\n" + png);
    pendingConn->flush();
    pendingConn->disconnectFromHost();
  }
  QTest::qWait(100);
  QVERIFY(!window.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer")));
  QCOMPARE(editor->size(), size);
  QCOMPARE(editor->getText(), source);
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);

  // Cold EditPreview readiness must not dismiss an already-open editor image overlay.
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  Window coldWindow(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(coldWindow);
  auto *coldEditor = coldWindow.findChild<MarkdownEditor *>();
  auto *coldViewer = coldWindow.findChild<MarkdownViewer *>();
  QVERIFY(coldEditor && coldViewer);
  coldEditor->imageViewRequested(url);
  QPointer<ImageViewer> coldOverlay =
      coldWindow.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer"));
  QVERIFY(coldOverlay && coldOverlay->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(coldViewer->adapter()->isDocumentReady(), 30000);
  QVERIFY(coldOverlay && coldOverlay->isVisible());
  // A delayed reader callback must not close or replace an already-open overlay.
  QSignalSpy readerImageSpy(coldViewer->adapter(), &RenderedDocumentAdapter::imageViewRequested);
  coldViewer->adapter()->openImageView(coldViewer->adapter()->documentGeneration(), url);
  QCOMPARE(readerImageSpy.size(), 1);
  QVERIFY(coldOverlay && coldOverlay->isVisible());
  QCOMPARE(coldWindow.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer")),
           coldOverlay.data());
  QSignalSpy invalidatedSpy(coldViewer->adapter(), &RenderedDocumentAdapter::imageViewInvalidated);
  QTest::keyClick(coldOverlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!coldOverlay);
  QVERIFY(invalidatedSpy.size() >= 1);
  // A stale reader callback carrying an earlier epoch must not abort a newer pending HTTP download.
  const quint64 staleEpoch = coldViewer->adapter()->imageViewEpoch();
  QTcpServer raceServer;
  QVERIFY(raceServer.listen(QHostAddress::LocalHost, 0));
  QPointer<QTcpSocket> raceConn;
  QObject::connect(&raceServer, &QTcpServer::newConnection, &raceServer,
                   [&]() { raceConn = raceServer.nextPendingConnection(); });
  coldEditor->imageViewRequested(
      QStringLiteral("http://127.0.0.1:%1/race.png").arg(raceServer.serverPort()));
  QTRY_VERIFY(raceConn);
  QSignalSpy staleReaderSpy(coldViewer->adapter(), &RenderedDocumentAdapter::imageViewRequested);
  coldViewer->adapter()->openImageView(coldViewer->adapter()->documentGeneration(), url, QString(),
                                       static_cast<qint64>(staleEpoch));
  QCOMPARE(staleReaderSpy.size(), 0);
  QVERIFY(!coldWindow.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer")));
  raceConn->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: " +
                  QByteArray::number(png.size()) + "\r\n\r\n" + png);
  raceConn->flush();
  raceConn->disconnectFromHost();
  QTRY_VERIFY(coldWindow.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer")));
  QPointer<ImageViewer> downloadedOverlay =
      coldWindow.findChild<ImageViewer *>(QStringLiteral("markdownImageViewer"));
  QVERIFY(downloadedOverlay && downloadedOverlay->isVisible());
  QTest::keyClick(downloadedOverlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!downloadedOverlay);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditOnly);
}

void TestMarkdownViewWindowLazy::imagePopupTabSwitchPreservesUpdates_data() {
  QTest::addColumn<int>("mode");
  QTest::newRow("EditOnly") << 0;
  QTest::newRow("EditPreview") << 1;
  QTest::newRow("Read") << 2;
}

void TestMarkdownViewWindowLazy::imagePopupTabSwitchPreservesUpdates() {
  QFETCH(int, mode);
  const bool preview = mode == 1;
  const bool readOnly = mode == 2;
  markdownConfig().setEditViewMode(preview ? MarkdownEditorConfig::EditPreview
                                           : MarkdownEditorConfig::EditOnly);
  const auto buffer = openNote(QStringLiteral("tab-image.md"), QByteArrayLiteral("# Tab image\n"));
  QVERIFY(buffer.isValid());
  QTabWidget tabs;
  tabs.resize(1000, 700);
  auto *other = new QWidget(&tabs);
  tabs.addTab(other, QStringLiteral("other"));
  auto *window =
      new Window(m_services, buffer, &tabs, readOnly ? ViewWindowMode::Read : ViewWindowMode::Edit);
  tabs.addTab(window, QStringLiteral("tab-image.md"));
  tabs.setCurrentWidget(window);
  tabs.show();
  QCoreApplication::processEvents();

  QImage image(48, 24, QImage::Format_ARGB32);
  image.fill(Qt::red);
  QByteArray png;
  QBuffer bytes(&png);
  QVERIFY(bytes.open(QIODevice::WriteOnly));
  QVERIFY(image.save(&bytes, "PNG"));
  const auto url =
      QStringLiteral("data:image/png;base64,%1").arg(QString::fromLatin1(png.toBase64()));

  auto *editor = window->findChild<MarkdownEditor *>();
  auto *viewer = window->findChild<MarkdownViewer *>();
  if (readOnly) {
    QVERIFY(viewer);
    QTRY_VERIFY_WITH_TIMEOUT(viewer->adapter()->isDocumentReady(), 30000);
    // Dispatch a real JS double-click on a cold reader whose native epoch may already be > 0.
    viewer->page()->runJavaScript(
        QStringLiteral("(() => {"
                       "  const img = document.createElement('img');"
                       "  img.src = '%1';"
                       "  document.body.appendChild(img);"
                       "  window.vxImageViewer.setupIMGToView(img);"
                       "  img.dispatchEvent(new MouseEvent('dblclick', {bubbles: true}));"
                       "})()")
            .arg(url));
    QTRY_VERIFY_WITH_TIMEOUT(
        window->findChild<ImageViewer *>(QStringLiteral("markdownImageViewer")), 10000);
  } else {
    QVERIFY(editor);
    if (preview) {
      QVERIFY(viewer);
      QTRY_VERIFY_WITH_TIMEOUT(viewer->adapter()->isReady(), 30000);
    }
    editor->imageViewRequested(url);
  }

  QPointer<ImageViewer> overlay =
      window->findChild<ImageViewer *>(QStringLiteral("markdownImageViewer"));
  QVERIFY(overlay && overlay->isVisible());
  QWidget *pane = editor ? static_cast<QWidget *>(editor) : static_cast<QWidget *>(viewer);
  auto *splitter = qobject_cast<QSplitter *>(pane->parentWidget());
  QVERIFY(splitter);

  tabs.setCurrentWidget(other);
  QCoreApplication::processEvents();
  QTRY_VERIFY(!overlay);
  tabs.setCurrentWidget(window);
  QCoreApplication::processEvents();

  QVERIFY(!splitter->testAttribute(Qt::WA_ForceUpdatesDisabled));
  QVERIFY(splitter->updatesEnabled());
  if (readOnly) {
    QVERIFY(viewer->isVisible());
    QVERIFY(viewer->updatesEnabled());
  } else {
    QVERIFY(editor->isVisible());
    QVERIFY(editor->updatesEnabled());
    QVERIFY(editor->getTextEdit()->updatesEnabled());
    QCOMPARE(viewer != nullptr && viewer->isVisible(), preview);
    if (preview) {
      QVERIFY(viewer->updatesEnabled());
    } else {
      QVERIFY(!window->findChild<MarkdownViewer *>());
      QCOMPARE(editor->width(), splitter->contentsRect().width());
    }
  }
}

void TestMarkdownViewWindowLazy::printUsesCurrentMode_data() {
  QTest::addColumn<bool>("read");
  QTest::addColumn<bool>("preview");
  QTest::addColumn<bool>("selection");
  QTest::newRow("Read") << true << false << false;
  QTest::newRow("EditOnly") << false << false << false;
  QTest::newRow("EditPreview") << false << true << false;
  QTest::newRow("EditOnlySelection") << false << false << true;
  QTest::newRow("EditPreviewSelection") << false << true << true;
}

void TestMarkdownViewWindowLazy::printUsesCurrentMode() {
  QFETCH(bool, read);
  QFETCH(bool, preview);
  QFETCH(bool, selection);
  markdownConfig().setEditViewMode(preview ? MarkdownEditorConfig::EditPreview
                                           : MarkdownEditorConfig::EditOnly);
  const auto buffer = openNote(QStringLiteral("print.md"), QByteArrayLiteral("# Saved heading\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  appendDraft(editor, QStringLiteral("\n**Unsaved draft**\n"));
  if (read) {
    window.setMode(ViewWindowMode::Read);
  }
  if (selection) {
    auto cursor = editor->getTextEdit()->document()->find(QStringLiteral("**Unsaved draft**"));
    QVERIFY(!cursor.isNull());
    editor->getTextEdit()->setTextCursor(cursor);
  }
  const auto source = editor->getText();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  const auto output = m_directory.filePath(
      QStringLiteral("print-%1.pdf").arg(QString::fromLatin1(QTest::currentDataTag())));
  window.printDocument({});
  QVERIFY(!QFileInfo::exists(output));
  auto printer = QSharedPointer<QPrinter>::create();
  printer->setOutputFormat(QPrinter::PdfFormat);
  printer->setOutputFileName(output);
  if (selection) {
    printer->setPrintRange(QPrinter::Selection);
  }
  if (read) {
    auto *viewer = window.findChild<MarkdownViewer *>();
    QVERIFY(viewer);
    QSignalSpy printed(viewer, &MarkdownViewer::printFinished);
    window.printDocument(printer);
    QTRY_COMPARE_WITH_TIMEOUT(printed.count(), 1, 30000);
    QVERIFY(printed.first().first().toBool());
  } else {
    window.printDocument(printer);
    if (!preview) {
      QVERIFY(!window.findChild<MarkdownViewer *>());
    }
  }
  QPdfDocument pdf;
  QCOMPARE(pdf.load(output), QPdfDocument::Error::None);
  QString text;
  if (read) {
    // QWebEngineView::print rasterizes the page, so inspect its rendered text.
    text = evaluate(window.findChild<MarkdownViewer *>()->page(),
                    QStringLiteral("document.body.innerText"))
               .toString();
  } else {
    for (int page = 0; page < pdf.pageCount(); ++page) {
      text += pdf.getAllText(page).text();
    }
  }
  QVERIFY2(text.contains(QStringLiteral("Unsaved draft")), qPrintable(text));
  QCOMPARE(text.contains(QStringLiteral("Saved heading")), !selection);
  QCOMPARE(text.contains(QStringLiteral("**Unsaved draft**")), !read);
  QCOMPARE(text.contains(QStringLiteral("# Saved heading")), !read && !selection);
  QCOMPARE(window.getMode(), read ? ViewWindowMode::Read : ViewWindowMode::Edit);
  QCOMPARE(editor->getText(), source);
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QCOMPARE(editor->getTextEdit()->textCursor().anchor(), cursor.anchor());
  QVERIFY(window.isModified());
}

void TestMarkdownViewWindowLazy::presentationCreatesReader_data() {
  QTest::addColumn<bool>("delayNativeRender");
  QTest::newRow("normal-ordering") << false;
  QTest::newRow("bridge-before-document") << true;
}

void TestMarkdownViewWindowLazy::presentationCreatesReader() {
  QFETCH(bool, delayNativeRender);
  const auto buffer =
      openNote(QStringLiteral("slides.md"), QByteArrayLiteral("# Slides\n\n## First\n"));
  QVERIFY(buffer.isValid());
  NativeShell shell;
  QVBoxLayout layout(&shell);
  Window window(m_services, buffer, &shell, ViewWindowMode::Edit);
  layout.addWidget(&window);
  shell.resize(1100, 800);
  shell.show();
  QVERIFY(QTest::qWaitForWindowExposed(&shell));
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  // Presentation flushes the draft through the focus-registered active writer.
  shell.activateWindow();
  QApplication::setActiveWindow(&shell);
  editor->getTextEdit()->setFocus();
  QTRY_VERIFY(editor->getTextEdit()->hasFocus());
  appendDraft(editor, QStringLiteral("\nUnsaved slide text\n"));
  QAction *presentation = nullptr;
  for (auto *action : window.findChildren<QAction *>()) {
    if (action->property("iconName").toString() == QStringLiteral("presentation_editor.svg")) {
      presentation = action;
      break;
    }
  }
  QVERIFY(presentation);
  QSignalSpy fullscreen(&window, &ViewWindow2::viewFullScreenChanged);
  std::unique_ptr<PoolBlocker> pool;
  if (delayNativeRender) {
    pool = std::make_unique<PoolBlocker>();
    QVERIFY(pool->started());
  }
  window.installEventFilter(&shell);
  shell.m_recreatePending = true;
  presentation->trigger();
  QVERIFY(shell.m_recreated);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QSignalSpy requests(viewer->adapter(), &MarkdownViewerAdapter::presentationModeRequested);
  QSignalSpy states(viewer->adapter(), &MarkdownViewerAdapter::presentationStateChanged);
  // Cocoa can deliver the reader's focus gain after the mode-switch call has returned,
  // without a preceding dirty focus loss to acknowledge our own buffer sync.
  window.onFocusGained();
  if (pool) {
    // Exercise real bridge readiness while the initial native HTML is still queued.
    QTRY_VERIFY_WITH_TIMEOUT(viewer->adapter()->isReady(), 30000);
    QVERIFY(!viewer->adapter()->isDocumentReady());
    QVERIFY(!window.isViewFullScreen());
    QVERIFY(!presentation->isChecked());
    QCOMPARE(requests.size(), 0);
    pool->unblock();
  }
  const bool entered = QTest::qWaitFor([&] { return window.isViewFullScreen(); }, 30000);
  QString failureDetails;
  if (!entered) {
    QDebug(&failureDetails)
        << "fullscreen transitions:" << fullscreen << "post-trigger requests/states:" << requests
        << states << "adapter ready/document ready:" << viewer->adapter()->isReady()
        << viewer->adapter()->isDocumentReady() << "native fullscreen:" << window.isFullScreen()
        << "viewer visible:" << viewer->isVisible() << "mode:" << static_cast<int>(window.getMode())
        << "web state:"
        << evaluate(viewer->page(),
                    QStringLiteral("JSON.stringify({requested: vxPresentation.requested,"
                                   "active: vxPresentation.isActive(),"
                                   "ready: vxPresentation.session && vxPresentation.session.ready,"
                                   "workers: vxcore.numOfOngoingWorkers,pending: "
                                   "vxcore.pendingData.document !== null})"));
  }
  QVERIFY2(entered, qPrintable(failureDetails));
  QVERIFY(presentation->isChecked());
  if (delayNativeRender) {
    QCOMPARE(requests.size(), 1);
    QVERIFY(requests.first().at(0).toBool());
  }
  // Inactive slides are intentionally absent from innerText; the deck still owns their draft.
  QVERIFY(evaluate(viewer->page(), QStringLiteral("document.body.textContent"))
              .toString()
              .contains(QStringLiteral("Unsaved slide text")));
  presentation->trigger();
  QTRY_VERIFY(!window.isViewFullScreen());
  window.setMode(ViewWindowMode::Edit);
  QVERIFY(editor->getText().contains(QStringLiteral("Unsaved slide text")));
  QVERIFY(editor->getTextEdit()->document()->isUndoAvailable());
}

void TestMarkdownViewWindowLazy::presentationHiddenDuringPreparationDoesNotResume() {
  const auto buffer =
      openNote(QStringLiteral("hidden-slides.md"), QByteArrayLiteral("# Hidden presentation\n"));
  QVERIFY(buffer.isValid());
  QWidget shell;
  QVBoxLayout layout(&shell);
  Window window(m_services, buffer, &shell, ViewWindowMode::Edit);
  layout.addWidget(&window);
  shell.resize(1100, 800);
  shell.show();
  QVERIFY(QTest::qWaitForWindowExposed(&shell));
  shell.activateWindow();
  QApplication::setActiveWindow(&shell);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  editor->getTextEdit()->setFocus();
  QTRY_VERIFY(editor->getTextEdit()->hasFocus());
  appendDraft(editor, QStringLiteral("\nHidden draft remains\n"));
  QAction *presentation = nullptr;
  for (auto *action : window.findChildren<QAction *>()) {
    if (action->property("iconName").toString() == QStringLiteral("presentation_editor.svg")) {
      presentation = action;
      break;
    }
  }
  QVERIFY(presentation);
  PoolBlocker pool;
  QVERIFY(pool.started());
  const auto hide = connect(&window, &ViewWindow2::modeChanged, &shell, [&]() {
    if (window.getMode() == ViewWindowMode::Read) {
      shell.hide();
    }
  });
  presentation->trigger();
  disconnect(hide);
  QVERIFY(!shell.isVisible());
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QSignalSpy requests(viewer->adapter(), &MarkdownViewerAdapter::presentationModeRequested);
  shell.show();
  pool.unblock();
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Hidden draft remains")));
  QCOMPARE(requests.size(), 0);
  QVERIFY(!window.isViewFullScreen());
  QVERIFY(!presentation->isChecked());
  QVERIFY(editor->getText().contains(QStringLiteral("Hidden draft remains")));
}

void TestMarkdownViewWindowLazy::nativeGrammarPolicy_data() {
  QTest::addColumn<bool>("protectedNote");
  QTest::addColumn<bool>("userOptionsEnabled");
  QTest::newRow("ordinary-defaults") << false << true;
  QTest::newRow("ordinary-disabled") << false << false;
  QTest::newRow("protected-defaults") << true << true;
  QTest::newRow("protected-disabled") << true << false;
}

void TestMarkdownViewWindowLazy::nativeGrammarPolicy() {
  QFETCH(bool, protectedNote);
  QFETCH(bool, userOptionsEnabled);
  markdownConfig().setHtmlTagEnabled(userOptionsEnabled);
  markdownConfig().setAutoBreakEnabled(userOptionsEnabled);
  markdownConfig().setLinkifyEnabled(userOptionsEnabled);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  const auto body = QByteArrayLiteral("First soft line\nSecond soft line\n\n"
                                      "First hard line  \nSecond hard line\n\n"
                                      "<strong>Raw HTML</strong>\n\nhttps://example.com/grammar\n");
  const auto source = QByteArrayLiteral("# Saved grammar\n\n") + body;
  const auto buffer =
      protectedNote ? openProtectedNote(source) : openNote(QStringLiteral("grammar.md"), source);
  QVERIFY(buffer.isValid());
  QCOMPARE(buffer.isEncrypted(), protectedNote);
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(!window.findChild<MarkdownEditor *>());
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Saved grammar")));

  // The protected template historically used fixed HTML/linkify on and soft
  // newlines, not the ordinary editor preferences. Inspect the installed DOM.
  const auto grammar = QStringLiteral(R"JS((() => {
    const content = document.querySelector('#vx-content');
    const paragraphs = Array.from(content.querySelectorAll('p'));
    const soft = paragraphs.find(p => p.textContent.startsWith('First soft line'));
    const hard = paragraphs.find(p => p.textContent.startsWith('First hard line'));
    return [soft ? soft.querySelectorAll('br').length : -1,
            hard ? hard.querySelectorAll('br').length : -1,
            content.querySelectorAll('strong').length,
            content.querySelectorAll('a[href="https://example.com/grammar"]').length];
  })())JS");
  const auto renderedGrammar = evaluate(reader->page(), grammar).toList();
  QCOMPARE(renderedGrammar.size(), 4);
  QCOMPARE(renderedGrammar.at(0).toInt(), !protectedNote && userOptionsEnabled ? 1 : 0);
  QCOMPARE(renderedGrammar.at(1).toInt(), 1);
  QCOMPARE(renderedGrammar.at(2).toInt(), protectedNote || userOptionsEnabled ? 1 : 0);
  QCOMPARE(renderedGrammar.at(3).toInt(), protectedNote || userOptionsEnabled ? 1 : 0);

  window.setMode(ViewWindowMode::Edit);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(editor && native);
  QSignalSpy rendered(native, &MarkdownRenderController::rendered);
  const auto draft = QString::fromUtf8(QByteArrayLiteral("# Draft grammar\n\n") + body);
  QTextCursor cursor(editor->getTextEdit()->document());
  cursor.select(QTextCursor::Document);
  cursor.insertText(draft);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Draft grammar")));
  QCOMPARE(evaluate(reader->page(), grammar).toList(), renderedGrammar);
  QTRY_VERIFY_WITH_TIMEOUT(editor->getHighlighter()->currentDocument(), 30000);
  const auto document = editor->getHighlighter()->currentDocument();
  QCOMPARE(document->source(), draft.toUtf8());
  QVERIFY(!rendered.isEmpty());
  const auto result = qvariant_cast<MarkdownHtmlResult>(rendered.last().at(1));
  QVERIFY(result.error.isEmpty());
  QCOMPARE(result.document, document);
  QCOMPARE(editor->getText(), draft);
  QVERIFY(window.isModified());
  editor->getTextEdit()->document()->undo();
  QCOMPARE(editor->getText(), QString::fromUtf8(source));
}

void TestMarkdownViewWindowLazy::staleNativeTaskClickCannotEditNewDraft() {
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  const auto buffer =
      openNote(QStringLiteral("native-task.md"), QByteArrayLiteral("# Task\n\n- [ ] item\n"));
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(editor && viewer);
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Task")));
  const auto previous = viewer->adapter()->documentGeneration();
  QVERIFY(!previous.isEmpty());

  QTextCursor cursor(editor->getTextEdit()->document());
  cursor.setPosition(0);
  cursor.insertText(QStringLiteral("Prefix\n"));
  const auto draft = editor->getText();
  QSignalSpy rejected(viewer->adapter(), &MarkdownViewerAdapter::taskListToggleRejected);
  viewer->adapter()->toggleTaskListItem(previous, 2, true);
  QCOMPARE(rejected.size(), 1);
  QCOMPARE(rejected.first().at(0).toString(), previous);
  QCOMPARE(editor->getText(), draft);

  QTRY_VERIFY_WITH_TIMEOUT(viewer->adapter()->isDocumentReady() &&
                               !viewer->adapter()->documentGeneration().isEmpty() &&
                               viewer->adapter()->documentGeneration() != previous,
                           30000);
  const auto current = viewer->adapter()->documentGeneration();
  viewer->adapter()->toggleTaskListItem(current, 3, true);
  QCOMPARE(editor->getText(),
           QString(draft).replace(QStringLiteral("[ ] item"), QStringLiteral("[x] item")));
  QCOMPARE(rejected.size(), 1);
}

void TestMarkdownViewWindowLazy::nativeRequestsAcrossRetainedReplacement() {
  const auto alpha = openNote(QStringLiteral("native-alpha.md"), QByteArrayLiteral("# Alpha\n"));
  const auto beta = openNote(QStringLiteral("native-beta.md"), QByteArrayLiteral("# Beta\n"));
  QVERIFY(alpha.isValid() && beta.isValid());
  Window window(m_services, alpha, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(reader && native);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Alpha")));
  const auto alphaToken = reader->adapter()->documentGeneration();
  QVERIFY(native->isCurrent(alphaToken));
  auto *page = reader->page();
  QSignalSpy nativeHtml(native, &MarkdownRenderController::rendered);
  QSignalSpy printed(reader, &MarkdownViewer::printFinished);

  // Queue real native printing work on the shared executor, then keep reusing the
  // view while it is active. The original controller must retain its bounded slots.
  PoolBlocker pool;
  QVERIFY(pool.started());
  const auto oldOutput = m_directory.filePath(QStringLiteral("retired-native-print.pdf"));
  auto oldPrinter = QSharedPointer<QPrinter>::create();
  oldPrinter->setOutputFormat(QPrinter::PdfFormat);
  oldPrinter->setOutputFileName(oldOutput);
  window.printDocument(oldPrinter);
  QVERIFY(native->isBusy());
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Read;
  for (int replacement = 0; replacement < 9; ++replacement) {
    const auto &incoming = replacement % 2 == 0 ? beta : alpha;
    QVERIFY(window.replaceBuffer(incoming, settings));
    QCOMPARE(window.findChild<MarkdownRenderController *>(), native);
    QCOMPARE(window.findChildren<MarkdownRenderController *>().size(), 1);
    QCOMPARE(window.findChild<MarkdownViewer *>(), reader);
    QCOMPARE(reader->page(), page);
    QVERIFY(native->isBusy());
    QVERIFY(!native->isCurrent(alphaToken));
  }
  QCOMPARE(nativeHtml.size(), 0);
  pool.unblock();
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Beta")));
  QTRY_VERIFY_WITH_TIMEOUT(!native->isBusy(), 30000);
  QCOMPARE(nativeHtml.size(), 1);
  const auto token = reader->adapter()->documentGeneration();
  QVERIFY(!token.isEmpty() && token != alphaToken && native->isCurrent(token));
  QCOMPARE(nativeHtml.first().at(0).toString(), token);
  const auto result = qvariant_cast<MarkdownHtmlResult>(nativeHtml.first().at(1));
  QVERIFY(result.error.isEmpty() && result.document && !result.html.isEmpty());
  QCOMPARE(result.document->source(), QByteArrayLiteral("# Beta\n"));
  QVERIFY(result.html.contains(QStringLiteral("Beta")));
  QVERIFY(!result.html.contains(QStringLiteral("Alpha")));
  QCOMPARE(reader->jobSession()->property("markdownJobBufferId").toString(), beta.id());
  QCOMPARE(printed.size(), 0);
  QVERIFY(!QFileInfo::exists(oldOutput));

  // Cancellation of the old print must not disable printing the incoming document.
  const auto output = m_directory.filePath(QStringLiteral("incoming-native-print.pdf"));
  auto printer = QSharedPointer<QPrinter>::create();
  printer->setOutputFormat(QPrinter::PdfFormat);
  printer->setOutputFileName(output);
  window.printDocument(printer);
  QTRY_COMPARE_WITH_TIMEOUT(printed.size(), 1, 30000);
  QVERIFY(printed.first().first().toBool());
  QPdfDocument pdf;
  QCOMPARE(pdf.load(output), QPdfDocument::Error::None);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Beta")));
  QVERIFY(!QFileInfo::exists(oldOutput));
}

void TestMarkdownViewWindowLazy::retainedTaskAndExtractionUseIncomingGeneration() {
  const auto alpha =
      openNote(QStringLiteral("task-alpha.md"), QByteArrayLiteral("# Alpha\n\n- [ ] alpha task\n"));
  const auto beta =
      openNote(QStringLiteral("task-beta.md"), QByteArrayLiteral("# Beta\n\n- [ ] beta task\n"));
  QVERIFY(alpha.isValid() && beta.isValid());
  Window window(m_services, alpha, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(reader && native);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Alpha")));
  const auto alphaToken = reader->adapter()->documentGeneration();
  int staleWordCounts = 0;
  window.fetchWordCountInfo([&](const WordCountInfo &) { ++staleWordCounts; });
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Read;
  // No event processing between the real JavaScript extraction and buffer replacement.
  QVERIFY(window.replaceBuffer(beta, settings));
  QCOMPARE(window.findChild<MarkdownViewer *>(), reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Beta")));
  const auto betaToken = reader->adapter()->documentGeneration();
  QVERIFY(betaToken != alphaToken && native->isCurrent(betaToken));
  QCOMPARE(staleWordCounts, 0);
  QSignalSpy rejected(reader->adapter(), &MarkdownViewerAdapter::taskListToggleRejected);
  reader->adapter()->toggleTaskListItem(alphaToken, 2, true);
  QCOMPARE(rejected.size(), 1);
  QCOMPARE(window.getLatestContent(), QStringLiteral("# Beta\n\n- [ ] beta task\n"));
  QCOMPARE(alpha.getContentRaw(), QByteArrayLiteral("# Alpha\n\n- [ ] alpha task\n"));

  // Old saved-content replies cannot satisfy an incoming extraction either.
  QSignalSpy content(reader->adapter(), &MarkdownViewerAdapter::contentReady);
  reader->adapter()->saveContent();
  reader->adapter()->setSavedContent(alphaToken, {}, {}, QStringLiteral("retired alpha"), {});
  QCOMPARE(content.size(), 0);
  QTRY_COMPARE_WITH_TIMEOUT(content.size(), 1, 10000);
  QVERIFY(content.first().at(2).toString().contains(QStringLiteral("Beta")));
  QVERIFY(!content.first().at(2).toString().contains(QStringLiteral("retired alpha")));

  evaluate(reader->page(),
           QStringLiteral("document.querySelector('input[type=checkbox]').click()"));
  QTRY_COMPARE_WITH_TIMEOUT(window.getLatestContent(),
                            QStringLiteral("# Beta\n\n- [x] beta task\n"), 10000);
  QCOMPARE(rejected.size(), 1);
  bool currentCounted = false;
  window.fetchWordCountInfo(
      [&](const WordCountInfo &p_info) { currentCounted = p_info.m_wordCount > 0; });
  QTRY_VERIFY_WITH_TIMEOUT(currentCounted, 10000);
  QCOMPARE(staleWordCounts, 0);
}

void TestMarkdownViewWindowLazy::editOnlyReplacementResumesHeadings() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const auto alpha = openNote(QStringLiteral("heading-alpha.md"), QByteArrayLiteral("# Alpha\n"));
  const auto beta = openNote(QStringLiteral("heading-beta.md"), QByteArrayLiteral("# Beta\n"));
  QVERIFY(alpha.isValid() && beta.isValid());
  Window window(m_services, alpha, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(editor && native);
  QSignalSpy nativeHtml(native, &MarkdownRenderController::rendered);
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  QVERIFY(window.replaceBuffer(beta, settings));
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  QCOMPARE(window.findChild<MarkdownRenderController *>(), native);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  int callbacks = 0;
  MarkdownRenderController::HeadingAnchorResult heading;
  native->fetchHeadingAnchor(editor->getText().toUtf8(), 0, {}, {},
                             [&](const MarkdownRenderController::HeadingAnchorResult &p_result) {
                               heading = p_result;
                               ++callbacks;
                             });
  QTRY_COMPARE_WITH_TIMEOUT(callbacks, 1, 10000);
  QVERIFY(heading.found && !heading.cancelled && heading.error.isEmpty());
  QCOMPARE(heading.anchor, QStringLiteral("beta"));
  QCOMPARE(nativeHtml.size(), 0);
  QVERIFY(!editor->getHighlighter()->currentDocument());
  QVERIFY(!window.findChild<MarkdownViewer *>());

  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  window.handleEditorConfigChange();
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Beta")));
  QVERIFY(native->isCurrent(reader->adapter()->documentGeneration()));
  QVERIFY(!nativeHtml.isEmpty());
  const auto result = qvariant_cast<MarkdownHtmlResult>(nativeHtml.last().at(1));
  QVERIFY(result.error.isEmpty() && !result.html.isEmpty() && result.document);
  QCOMPARE(result.document->source(), QByteArrayLiteral("# Beta\n"));
}

void TestMarkdownViewWindowLazy::unavailableReplacementCannotSaveOutgoingSource() {
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  const auto alpha = openNote(QStringLiteral("available-alpha.md"), QByteArrayLiteral("# Alpha\n"));
  const auto missing = openNote(QStringLiteral("missing-beta.md"), QByteArrayLiteral("# Beta\n"));
  const auto gamma = openNote(QStringLiteral("available-gamma.md"), QByteArrayLiteral("# Gamma\n"));
  QVERIFY(alpha.isValid() && missing.isValid() && gamma.isValid());
  Window window(m_services, alpha, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *reader = window.findChild<MarkdownViewer *>();
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(editor && reader && native);
  appendDraft(editor, QStringLiteral("\nOutgoing draft\n"));
  const auto draft = editor->getText();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  QVERIFY(!window.replaceBuffer(Buffer2(), settings));
  QCOMPARE(window.getBuffer().id(), alpha.id());
  QCOMPARE(editor->getText(), draft);
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Outgoing draft")));
  QTRY_VERIFY(native->isCurrent(reader->adapter()->documentGeneration()));
  QVERIFY(window.save());
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(alpha.id()) && !window.isModified(), 10000);
  QFile saved(alpha.resolvedPath());
  QVERIFY(saved.open(QIODevice::ReadOnly));
  QCOMPARE(saved.readAll(), draft.toUtf8());
  saved.close();

  // The real file disappears after obtaining a valid, still-unloaded buffer handle.
  QVERIFY(QFile::remove(missing.resolvedPath()));
  QVERIFY(window.replaceBuffer(missing, settings));
  QCOMPARE(window.getBuffer().id(), missing.id());
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  QString snapshot, error;
  QVERIFY(!window.tryGetLatestContent(&snapshot, &error));
  QVERIFY(!error.isEmpty());
  QVERIFY(editor->isReadOnly());
  QVERIFY(editor->getText().isEmpty());
  QVERIFY(!window.save());
  QVERIFY(!QFileInfo::exists(missing.resolvedPath()));
  QVERIFY(native->render(QByteArrayLiteral("# Must stay unavailable\n"), {}).isEmpty());
  QVERIFY(!reader->adapter()->isDocumentReady());
  QVERIFY(saved.open(QIODevice::ReadOnly));
  QCOMPARE(saved.readAll(), draft.toUtf8());
  saved.close();

  QVERIFY(window.replaceBuffer(gamma, settings));
  QCOMPARE(window.findChild<MarkdownRenderController *>(), native);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Gamma")));
  QTRY_VERIFY(native->isCurrent(reader->adapter()->documentGeneration()));
  QCOMPARE(editor->getText(), QStringLiteral("# Gamma\n"));
  QVERIFY(!editor->isReadOnly());
}

void TestMarkdownViewWindowLazy::nativeHtmlExportIncludesEnhancements() {
  const auto source =
      QByteArrayLiteral("# Native export\n\n[[target.md|Native link]]\n\n- [x] done\n\n"
                        "Inline $x^2$ and :smile:.\n\n```mermaid\ngraph LR; A-->B;\n```\n");
  const auto buffer = openNote(QStringLiteral("native-export.md"), source);
  QVERIFY(buffer.isValid());
  ExportInput input;
  input.file.filePath = buffer.resolvedPath();
  input.file.fileName = QStringLiteral("native-export.md");
  input.file.fileTypeName = QStringLiteral("Markdown");
  input.content = QString::fromUtf8(source);
  ExportHtmlRequest request;
  request.purpose = ExportHtmlPurpose::Standalone;
  request.options.m_htmlOption.m_completePage = true;
  request.options.m_htmlOption.m_embedStyles = true;
  request.options.m_htmlOption.m_embedImages = false;
  request.options.m_htmlOption.m_addOutlinePanel = false;
  request.options.m_rasterizeMathEnabled = false;
  request.options.m_rasterizeDiagramsEnabled = false;
  const QString output = m_directory.filePath(QStringLiteral("native-export.html"));
  QStringList errors;
  WebViewExporter exporter(m_services, nullptr, nullptr);
  connect(&exporter, &ExportRenderer::logRequested, this,
          [&](const QString &p_message) { errors.append(p_message); });
  QVERIFY2(exporter.renderHtml(input, request, output), qPrintable(errors.join(QLatin1Char('\n'))));
  QFile file(output);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto html = QString::fromUtf8(file.readAll());
  QVERIFY(html.contains(QStringLiteral("id=\"native-export\"")));
  QVERIFY(html.contains(QStringLiteral("class=\"wikilink\"")));
  QVERIFY(!html.contains(QStringLiteral("[[target.md|Native link]]")));
  QVERIFY(html.contains(QStringLiteral("task-list-item-checkbox")));
  QVERIFY(html.contains(QStringLiteral("katex")));
  QVERIFY(html.contains(QStringLiteral("<svg")));
  QVERIFY(html.contains(QStringLiteral(":smile:")));
}

void TestMarkdownViewWindowLazy::nativeSyntaxHtmlExport_data() {
  QTest::addColumn<bool>("embedStyles");
  QTest::addColumn<bool>("explicitTheme");
  QTest::newRow("embedded-follow-current") << true << false;
  QTest::newRow("linked-follow-current") << false << false;
  QTest::newRow("embedded-explicit-snapshot") << true << true;
  QTest::newRow("linked-explicit-snapshot") << false << true;
}

void TestMarkdownViewWindowLazy::nativeSyntaxHtmlExport() {
  QFETCH(bool, embedStyles);
  QFETCH(bool, explicitTheme);
  markdownConfig().setHtmlTagEnabled(true);
  const auto code = QString::fromUtf8("const answer = 42;\n\t/* multiline\n comment */\n"
                                      "const text = \"<tag>&\xF0\x9F\x98\x80\";\n\n");
  const auto raw = QStringLiteral("def answer():\n\treturn 42");
  const auto source = QStringLiteral("# Standalone syntax\n\n```javascript\n%1```\n\n"
                                     "<pre><code class=\"language-python\">%2</code></pre>\n")
                          .arg(code, raw.toHtmlEscaped());
  const auto buffer = openNote(QStringLiteral("standalone-syntax.md"), source.toUtf8());
  QVERIFY(buffer.isValid());
  ExportInput input;
  input.file.filePath = buffer.resolvedPath();
  input.file.fileName = QStringLiteral("standalone-syntax.md");
  input.file.fileTypeName = QStringLiteral("Markdown");
  input.content = source;
  ExportHtmlRequest request;
  request.purpose = ExportHtmlPurpose::Standalone;
  request.options.m_htmlOption.m_completePage = true;
  request.options.m_htmlOption.m_embedStyles = embedStyles;
  request.options.m_htmlOption.m_embedImages = false;
  request.options.m_htmlOption.m_addOutlinePanel = false;
  request.options.m_syntaxHighlightTheme =
      explicitTheme ? vte::SyntaxHighlighting::resolveTheme(QString()).name : QString();
  QString diagnostic;
  request.options.m_syntaxHighlighting = ExportSyntaxHighlighting::capture(
      m_services, request.options.m_syntaxHighlightTheme, diagnostic);
  QVERIFY2(request.options.m_syntaxHighlighting, qPrintable(diagnostic));
  QVERIFY2(diagnostic.isEmpty(), qPrintable(diagnostic));
  const auto snapshot = request.options.m_syntaxHighlighting;
  vte::SyntaxHighlighting syntax(snapshot->theme);
  const auto expected = syntax.highlight(QStringView(code), QStringLiteral("javascript"));
  QVERIFY(expected.error.isEmpty() && !expected.tokens.isEmpty());
  QTemporaryDir output(m_directory.filePath(QStringLiteral("syntax-output-XXXXXX")));
  QTemporaryDir relocated(m_directory.filePath(QStringLiteral("syntax-offline-XXXXXX")));
  QVERIFY(output.isValid() && relocated.isValid());
  const auto outputFile = output.filePath(QStringLiteral("standalone.html"));
  bool themeChanged = false;
  {
    WebViewExporter exporter(m_services, nullptr, nullptr);
    QStringList errors;
    connect(&exporter, &ExportRenderer::logRequested, this,
            [&](const QString &p_message) { errors.append(p_message); });
    // renderHtml's native parse/page load is asynchronous. Change the UI theme
    // while it waits: both explicit and follow-current selections are already frozen.
    QTimer::singleShot(0, &exporter, [&] {
      m_theme->switchTheme(QStringLiteral("vscode-dark"));
      themeChanged = true;
    });
    QVERIFY2(exporter.renderHtml(input, request, outputFile),
             qPrintable(errors.join(QLatin1Char('\n'))));
    QVERIFY(themeChanged);
    QVERIFY(snapshot->styleSheet().contains(snapshot->theme.css));
  }
  const auto offlineFile = relocated.filePath(QStringLiteral("standalone.html"));
  QVERIFY(QFile::copy(outputFile, offlineFile));
  if (!embedStyles) {
    const auto relative = QStringLiteral("standalone_files/styles.css");
    QFile css(output.filePath(relative));
    QVERIFY(css.open(QIODevice::ReadOnly));
    const auto content = QString::fromUtf8(css.readAll());
    QVERIFY(!content.isEmpty());
    QVERIFY(content.contains(snapshot->theme.css));
    QVERIFY(!content.contains(QStringLiteral("<tag>")));
    QVERIFY(QDir().mkpath(relocated.filePath(QStringLiteral("standalone_files"))));
    QVERIFY(QFile::copy(css.fileName(), relocated.filePath(relative)));
  }
  QVERIFY(output.remove());
  OfflineExportRequests requests(relocated.path());
  QWebEngineProfile profile;
  profile.setUrlRequestInterceptor(&requests);
  QWebEnginePage page(&profile);
  page.settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
  QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
  page.load(QUrl::fromLocalFile(offlineFile));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.first().first().toBool());
  const auto dom =
      QJsonDocument::fromJson(evaluate(&page, QStringLiteral(R"JS(JSON.stringify((() => {
    const blocks = Array.from(document.querySelectorAll('pre > code'), code => ({
      text:code.textContent, unsafe:!!code.querySelector('tag, script'),
      runs:Array.from(code.children, node => ({text:node.textContent,
        color:getComputedStyle(node).color, bold:Number(getComputedStyle(node).fontWeight) >= 700,
        italic:getComputedStyle(node).fontStyle === 'italic'}))
    }));
    return {blocks, links:Array.from(document.querySelectorAll('link[rel="stylesheet"]'),
      link => link.getAttribute('href')), nativeBridge:!!window.vxMarkdownAdapter};
  })()))JS"))
                                  .toString()
                                  .toUtf8())
          .object();
  const auto blocks = dom.value(QStringLiteral("blocks")).toArray();
  QCOMPARE(blocks.size(), 2);
  QCOMPARE(blocks.at(0).toObject().value(QStringLiteral("text")).toString(), code);
  QCOMPARE(blocks.at(1).toObject().value(QStringLiteral("text")).toString(), raw);
  for (const auto &block : blocks)
    QVERIFY(!block.toObject().value(QStringLiteral("unsafe")).toBool());
  QVERIFY(!dom.value(QStringLiteral("nativeBridge")).toBool());
  const auto runs = blocks.first().toObject().value(QStringLiteral("runs")).toArray();
  QCOMPARE(runs.size(), expected.tokens.size());
  for (int i = 0; i < runs.size(); ++i) {
    const auto run = runs.at(i).toObject();
    const auto &token = expected.tokens.at(i);
    const auto &format = expected.styles.at(token.styleIndex).format;
    QCOMPARE(run.value(QStringLiteral("text")).toString(), code.mid(token.offset, token.length));
    if (format.foreground().style() != Qt::NoBrush) {
      const auto color = format.foreground().color();
      QCOMPARE(
          run.value(QStringLiteral("color")).toString(),
          QStringLiteral("rgb(%1, %2, %3)").arg(color.red()).arg(color.green()).arg(color.blue()));
    }
    QCOMPARE(run.value(QStringLiteral("bold")).toBool(), format.fontWeight() >= QFont::Bold);
    QCOMPARE(run.value(QStringLiteral("italic")).toBool(), format.fontItalic());
  }
  const auto links = dom.value(QStringLiteral("links")).toArray();
  if (embedStyles) {
    QVERIFY(links.isEmpty());
  } else {
    QVERIFY(links.contains(QStringLiteral("standalone_files/styles.css")));
    for (const auto &link : links)
      QVERIFY(QUrl(link.toString()).isRelative());
  }
  QVERIFY(!requests.denied());

  // PDF consumes this same completed, relocated HTML; there is no native adapter
  // left to recolor it or supply missing styles during printing.
  const auto pdfPath = relocated.filePath(QStringLiteral("standalone.pdf"));
  QSignalSpy printed(&page, &QWebEnginePage::pdfPrintingFinished);
  page.printToPdf(pdfPath);
  QTRY_COMPARE_WITH_TIMEOUT(printed.count(), 1, 10000);
  QCOMPARE(printed.first().at(0).toString(), pdfPath);
  QVERIFY(printed.first().at(1).toBool());
  QPdfDocument pdf;
  QCOMPARE(pdf.load(pdfPath), QPdfDocument::Error::None);
  QCOMPARE(pdf.pageCount(), 1);
  const auto pdfText = pdf.getAllText(0).text();
  QVERIFY(pdfText.contains(QStringLiteral("const answer = 42;")));
  QVERIFY(pdfText.contains(QStringLiteral("<tag>")));
  QVERIFY(pdfText.contains(QStringLiteral("def answer():")));
  // Measure the actual PDF glyphs, not the DOM's own gutter calculation: a
  // trailing text-node rect can otherwise make consecutive printed numbers overlap.
  const auto allText = pdf.getAllText(0);
  QVector<QRectF> digits;
  for (int i = allText.startIndex(); i < allText.endIndex(); ++i) {
    const auto selected = pdf.getSelectionAtIndex(0, i, 1);
    if (selected.text().size() == 1 && selected.text().front().isDigit() &&
        !selected.boundingRectangle().isEmpty()) {
      digits.append(selected.boundingRectangle());
    }
  }
  QVERIFY(!digits.isEmpty());
  const auto leftmost = std::min_element(digits.cbegin(), digits.cend(),
                                         [](const QRectF &a, const QRectF &b) {
                                           return a.center().x() < b.center().x();
                                         })
                            ->center()
                            .x();
  QVector<QRectF> gutters;
  for (const auto &digit : digits) {
    if (digit.center().x() < leftmost + 4)
      gutters.append(digit);
  }
  QCOMPARE(gutters.size(), 7);
  std::sort(gutters.begin(), gutters.end(),
            [](const QRectF &a, const QRectF &b) { return a.center().y() < b.center().y(); });
  for (int i = 1; i < gutters.size(); ++i) {
    QVERIFY(gutters[i].center().y() - gutters[i - 1].center().y() >
            qMin(gutters[i].height(), gutters[i - 1].height()) * 0.8);
  }
  const auto stringOffset = code.indexOf(QStringLiteral("<tag>"));
  QColor stringColor;
  for (const auto &token : expected.tokens) {
    if (token.offset <= stringOffset && stringOffset < token.offset + token.length) {
      stringColor = expected.styles.at(token.styleIndex).format.foreground().color();
      break;
    }
  }
  QVERIFY(stringColor.isValid() && stringColor.saturation() > 20);
  const auto raster = pdf.render(0, QSize(1200, 1600)).convertToFormat(QImage::Format_RGB32);
  QVERIFY(!raster.isNull());
  int nativeColorPixels = 0;
  for (int y = 0; y < raster.height() && nativeColorPixels <= 20; ++y) {
    const auto *pixels = reinterpret_cast<const QRgb *>(raster.constScanLine(y));
    for (int x = 0; x < raster.width() && nativeColorPixels <= 20; ++x) {
      nativeColorPixels += qAbs(qRed(pixels[x]) - stringColor.red()) <= 8 &&
                           qAbs(qGreen(pixels[x]) - stringColor.green()) <= 8 &&
                           qAbs(qBlue(pixels[x]) - stringColor.blue()) <= 8;
    }
  }
  QVERIFY(nativeColorPixels > 20);
  QVERIFY(!requests.denied());
  const auto artifacts = qEnvironmentVariable("VNOTE_TEST_SYNTAX_ARTIFACTS");
  if (!artifacts.isEmpty()) {
    QVERIFY(QDir().mkpath(artifacts));
    QTemporaryDir capture(QDir(artifacts).filePath(QString::fromLatin1(QTest::currentDataTag()) +
                                                   QStringLiteral("-XXXXXX")));
    QVERIFY(capture.isValid());
    capture.setAutoRemove(false);
    QVERIFY(QFile::copy(offlineFile, capture.filePath(QStringLiteral("standalone.html"))));
    if (!embedStyles) {
      const auto relative = QStringLiteral("standalone_files/styles.css");
      QVERIFY(QDir().mkpath(capture.filePath(QStringLiteral("standalone_files"))));
      QVERIFY(QFile::copy(relocated.filePath(relative), capture.filePath(relative)));
    }
    QVERIFY(QFile::copy(pdfPath, capture.filePath(QStringLiteral("standalone.pdf"))));
    QVERIFY(raster.save(capture.filePath(QStringLiteral("standalone.png"))));
    qInfo() << "Native syntax artifacts:" << capture.path();
  }
}

void TestMarkdownViewWindowLazy::nativeSyntaxHtmlExport_independentSyntaxBackground_data() {
  QTest::addColumn<QString>("activeTheme");
  QTest::addColumn<QString>("switchAfterCapture");
  QTest::addColumn<QString>("renderingTheme");
  QTest::addColumn<bool>("looseCss");
  QTest::addColumn<bool>("preCaptureSnapshot");
  QTest::addColumn<QString>("syntaxTheme");
  QTest::addColumn<bool>("translucentNativeBg");
  QTest::addColumn<QString>("expectedBg");
  QTest::addColumn<QString>("expectedInitialFallbackBg");
  QTest::newRow("light-rendering-dark-syntax")
      << QStringLiteral("pure") << QString() << QStringLiteral("pure") << false << true
      << QStringLiteral("Breeze Dark") << false << QStringLiteral("rgb(35, 38, 41)") << QString();
  QTest::newRow("dark-rendering-light-syntax")
      << QStringLiteral("moonlight") << QString() << QStringLiteral("moonlight") << false << true
      << QStringLiteral("Catppuccin Latte") << false << QStringLiteral("rgb(239, 241, 245)")
      << QString();
  QTest::newRow("different-rendering-follow-current")
      << QStringLiteral("pure") << QString() << QStringLiteral("moonlight") << false << true
      << QString() << false << QStringLiteral("rgb(239, 241, 245)") << QString();
  QTest::newRow("direct-render-different-rendering-no-snapshot")
      << QStringLiteral("pure") << QString() << QStringLiteral("moonlight") << false << false
      << QString() << false << QStringLiteral("rgb(239, 241, 245)") << QString();
  QTest::newRow("loose-css-dark-syntax")
      << QStringLiteral("pure") << QString() << QString() << true << true
      << QStringLiteral("Breeze Dark") << false << QStringLiteral("rgb(35, 38, 41)") << QString();
  QTest::newRow("mid-batch-theme-switch")
      << QStringLiteral("pure") << QStringLiteral("moonlight") << QStringLiteral("moonlight")
      << false << true << QString() << false << QStringLiteral("rgb(239, 241, 245)") << QString();
  QTest::newRow("matched-current-theme")
      << QStringLiteral("moonlight") << QString() << QString() << false << true << QString()
      << false << QStringLiteral("rgb(45, 50, 59)") << QStringLiteral("rgb(51, 56, 66)");
  QTest::newRow("matched-pure-theme")
      << QStringLiteral("pure") << QString() << QString() << false << true << QString() << false
      << QStringLiteral("rgb(245, 245, 245)") << QStringLiteral("rgb(239, 241, 245)");
  QTest::newRow("matched-translucent-native-bg")
      << QStringLiteral("pure") << QString() << QString() << false << true << QString() << true
      << QStringLiteral("rgb(245, 245, 245)") << QStringLiteral("rgba(171, 205, 239, 0.5)");
}

void TestMarkdownViewWindowLazy::nativeSyntaxHtmlExport_independentSyntaxBackground() {
  QFETCH(QString, activeTheme);
  QFETCH(QString, switchAfterCapture);
  QFETCH(QString, renderingTheme);
  QFETCH(bool, looseCss);
  QFETCH(bool, preCaptureSnapshot);
  QFETCH(QString, syntaxTheme);
  QFETCH(bool, translucentNativeBg);
  QFETCH(QString, expectedBg);
  QFETCH(QString, expectedInitialFallbackBg);

  m_theme->switchTheme(activeTheme);
  markdownConfig().setCodeBlockLineNumberEnabled(false);
  const auto source = QStringLiteral("# Export bg\n\n```javascript\nconst a = 1;\n```\n");
  const auto buffer = openNote(QStringLiteral("export-bg.md"), source.toUtf8());
  QVERIFY(buffer.isValid());
  ExportInput input;
  input.file.filePath = buffer.resolvedPath();
  input.file.fileName = QStringLiteral("export-bg.md");
  input.file.fileTypeName = QStringLiteral("Markdown");
  input.content = source;

  QTemporaryDir output(m_directory.filePath(QStringLiteral("syntax-bg-XXXXXX")));
  QVERIFY(output.isValid());

  ExportHtmlRequest request;
  request.purpose = ExportHtmlPurpose::Standalone;
  request.options.m_htmlOption.m_completePage = true;
  request.options.m_htmlOption.m_embedStyles = true;
  request.options.m_htmlOption.m_embedImages = false;
  request.options.m_htmlOption.m_addOutlinePanel = false;
  if (looseCss) {
    const QString cssPath = output.filePath(QStringLiteral("loose.css"));
    QFile cssFile(cssPath);
    QVERIFY(cssFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    cssFile.write("body { --vx-code-block-bg: #ffffff; background-color: #ffffff; color: rgb(12, "
                  "34, 56); }\n");
    cssFile.close();
    request.options.m_renderingStyleFile = cssPath;
  } else if (!renderingTheme.isEmpty()) {
    request.options.m_renderingStyleFile =
        QDir(QStringLiteral(VNOTE_SRC_DIR))
            .filePath(QStringLiteral("data/extra/themes/%1/web.css").arg(renderingTheme));
  }
  request.options.m_syntaxHighlightTheme = syntaxTheme;
  if (translucentNativeBg) {
    const QString themePath = output.filePath(QStringLiteral("translucent-bg.theme"));
    QFile themeFile(themePath);
    QVERIFY(themeFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    themeFile.write(R"json({
      "metadata": { "name": "Translucent Bg Fixture", "revision": 1 },
      "text-styles": { "Normal": { "text-color": "#222222" } },
      "editor-colors": {
        "background-color": "#80abcdef",
        "selection": "#123456",
        "icon-border": "#eeeeee",
        "line-numbers": "#777777",
        "separator": "#999999"
      }
    })json");
    themeFile.close();
    const auto snapshot = vte::SyntaxHighlighting::resolveTheme(themePath, false);
    QVERIFY(snapshot.isValid());
    request.options.m_syntaxHighlighting = QSharedPointer<ExportSyntaxHighlighting>::create(
        snapshot, m_theme->getFile(Theme::File::WebStyleSheet));
  } else if (preCaptureSnapshot) {
    QString diagnostic;
    request.options.m_syntaxHighlighting = ExportSyntaxHighlighting::capture(
        m_services, request.options.m_syntaxHighlightTheme, diagnostic);
    QVERIFY2(request.options.m_syntaxHighlighting, qPrintable(diagnostic));
    QVERIFY2(diagnostic.isEmpty(), qPrintable(diagnostic));
  }
  if (!switchAfterCapture.isEmpty()) {
    m_theme->switchTheme(switchAfterCapture);
  }

  const auto outputFile = output.filePath(QStringLiteral("standalone.html"));
  WebViewExporter exporter(m_services, nullptr, nullptr);
  QStringList errors;
  connect(&exporter, &ExportRenderer::logRequested, this,
          [&](const QString &p_message) { errors.append(p_message); });
  QVERIFY2(exporter.renderHtml(input, request, outputFile),
           qPrintable(errors.join(QLatin1Char('\n'))));

  QWebEngineProfile profile;
  QWebEnginePage page(&profile);
  QSignalSpy loaded(&page, &QWebEnginePage::loadFinished);
  page.load(QUrl::fromLocalFile(outputFile));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 10000);
  QVERIFY(loaded.first().first().toBool());
  const auto dom =
      QJsonDocument::fromJson(evaluate(&page, QStringLiteral(R"JS(JSON.stringify((() => {
    const pre = document.querySelector('pre.vx-codeblock');
    const code = pre ? pre.querySelector('code') : null;
    return {
      found: !!(pre && code),
      bodyColor: getComputedStyle(document.body).color,
      preBg: pre ? getComputedStyle(pre).backgroundColor : '',
      codeBg: code ? getComputedStyle(code).backgroundColor : ''
    };
  })()))JS"))
                                  .toString()
                                  .toUtf8())
          .object();
  QVERIFY(dom.value(QStringLiteral("found")).toBool());
  if (looseCss) {
    QCOMPARE(dom.value(QStringLiteral("bodyColor")).toString(), QStringLiteral("rgb(12, 34, 56)"));
  }
  QCOMPARE(dom.value(QStringLiteral("preBg")).toString(), expectedBg);
  QCOMPARE(dom.value(QStringLiteral("codeBg")).toString(), expectedBg);
  // Modern reset semantics: setting --vx-code-block-bg: initial must still fall back to the
  // native syntax theme background rather than the web theme background.
  if (!expectedInitialFallbackBg.isEmpty()) {
    const auto resetDom =
        QJsonDocument::fromJson(evaluate(&page, QStringLiteral(R"JS(JSON.stringify((() => {
      document.body.style.setProperty('--vx-code-block-bg', 'initial');
      const pre = document.querySelector('pre.vx-codeblock');
      const code = pre ? pre.querySelector('code') : null;
      return {
        preBg: pre ? getComputedStyle(pre).backgroundColor : '',
        codeBg: code ? getComputedStyle(code).backgroundColor : ''
      };
    })()))JS"))
                                    .toString()
                                    .toUtf8())
            .object();
    QCOMPARE(resetDom.value(QStringLiteral("preBg")).toString(), expectedInitialFallbackBg);
    QCOMPARE(resetDom.value(QStringLiteral("codeBg")).toString(), expectedInitialFallbackBg);
  }
  // Legacy WebKit (wkhtmltopdf) compatibility: no 8-digit hex in syntax rules, and stripping
  // CSS custom-property declarations must still paint the expected concrete background color.
  QFile exportedFile(outputFile);
  QVERIFY(exportedFile.open(QIODevice::ReadOnly));
  QString legacyHtml = QString::fromUtf8(exportedFile.readAll());
  exportedFile.close();
  QVERIFY(!QRegularExpression(QStringLiteral("pre\\.vx-codeblock[^}]*#[0-9a-fA-F]{8}\\b"))
               .match(legacyHtml)
               .hasMatch());
  legacyHtml.replace(
      QRegularExpression(QStringLiteral("background-color\\s*:\\s*var\\([^;{}]+\\);?")), QString());
  const auto legacyFile = output.filePath(QStringLiteral("legacy-wkhtmltopdf.html"));
  QFile legacyOut(legacyFile);
  QVERIFY(legacyOut.open(QIODevice::WriteOnly | QIODevice::Truncate));
  legacyOut.write(legacyHtml.toUtf8());
  legacyOut.close();
  QSignalSpy legacyLoaded(&page, &QWebEnginePage::loadFinished);
  page.load(QUrl::fromLocalFile(legacyFile));
  QTRY_COMPARE_WITH_TIMEOUT(legacyLoaded.count(), 1, 10000);
  QVERIFY(legacyLoaded.first().first().toBool());
  const auto legacyDom =
      QJsonDocument::fromJson(evaluate(&page, QStringLiteral(R"JS(JSON.stringify((() => {
    const pre = document.querySelector('pre.vx-codeblock');
    const code = pre ? pre.querySelector('code') : null;
    return {
      preBg: pre ? getComputedStyle(pre).backgroundColor : '',
      codeBg: code ? getComputedStyle(code).backgroundColor : ''
    };
  })()))JS"))
                                  .toString()
                                  .toUtf8())
          .object();
  QCOMPARE(legacyDom.value(QStringLiteral("preBg")).toString(), expectedBg);
  QCOMPARE(legacyDom.value(QStringLiteral("codeBg")).toString(), expectedBg);
}

void TestMarkdownViewWindowLazy::nativeSyntaxHtmlExportFailure() {
  markdownConfig().setHtmlTagEnabled(true);
  const auto source = QStringLiteral("<pre><code class=\"language-%1\">secret failure</code></pre>")
                          .arg(QString(257, QLatin1Char('x')));
  const auto buffer = openNote(QStringLiteral("syntax-failure.md"), source.toUtf8());
  QVERIFY(buffer.isValid());
  ExportInput input;
  input.file.filePath = buffer.resolvedPath();
  input.file.fileName = QStringLiteral("syntax-failure.md");
  input.file.fileTypeName = QStringLiteral("Markdown");
  input.content = source;
  ExportHtmlRequest request;
  request.purpose = ExportHtmlPurpose::Standalone;
  request.options.m_htmlOption.m_addOutlinePanel = false;
  const auto output = m_directory.filePath(QStringLiteral("failed-native-syntax.html"));
  WebViewExporter exporter(m_services, nullptr, nullptr);
  QStringList errors;
  connect(&exporter, &ExportRenderer::logRequested, this,
          [&](const QString &p_message) { errors.append(p_message); });
  QVERIFY(!exporter.renderHtml(input, request, output));
  QVERIFY(!errors.isEmpty());
  QVERIFY(!QFileInfo::exists(output));
  input.content = QStringLiteral("```cpp\nint recovered_value = 42;\n```\n");
  const auto recovered = m_directory.filePath(QStringLiteral("recovered-native-syntax.html"));
  QVERIFY2(exporter.renderHtml(input, request, recovered),
           qPrintable(errors.join(QLatin1Char('\n'))));
  QFile file(recovered);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto html = file.readAll();
  QVERIFY(html.contains("recovered_value"));
  QVERIFY(!html.contains("secret failure"));
}

void TestMarkdownViewWindowLazy::legacyResourcesKeepCustomization() {
  const auto scriptName = QStringLiteral("web/js/native-custom-smoke.js");
  const auto styleName = QStringLiteral("web/css/native-custom-smoke.css");
  QFile script(m_config->getFileFromConfigFolder(scriptName));
  QVERIFY(script.open(QIODevice::WriteOnly));
  const QByteArray scriptBytes =
      QByteArrayLiteral("window.vxcore.on('basicMarkdownRendered', function() {"
                        " const heading = document.querySelector('#vx-content h1');"
                        " if (heading) heading.classList.add('custom-preserved');"
                        "});");
  QCOMPARE(script.write(scriptBytes), qint64(scriptBytes.size()));
  script.close();
  QFile style(m_config->getFileFromConfigFolder(styleName));
  QVERIFY(style.open(QIODevice::WriteOnly));
  const QByteArray styleBytes = QByteArrayLiteral("h1.custom-preserved { font-style: italic; }");
  QCOMPARE(style.write(styleBytes), qint64(styleBytes.size()));
  style.close();

  auto config = markdownConfig().toJson();
  auto viewer = config.value(QStringLiteral("viewerResource")).toObject();
  auto resources = viewer.value(QStringLiteral("resources")).toArray();
  bool replaced = false;
  for (int i = 0; i < resources.size(); ++i) {
    auto resource = resources[i].toObject();
    if (resource.value(QStringLiteral("name")).toString() != QStringLiteral("document"))
      continue;
    resource.insert(QStringLiteral("name"), QStringLiteral("markdown_it"));
    resource.insert(QStringLiteral("scripts"),
                    QJsonArray{QStringLiteral("web/js/markdown-it/markdown-it.min.js"),
                               QStringLiteral("web/js/markdownit.js"), scriptName});
    resource.insert(QStringLiteral("styles"),
                    QJsonArray{QStringLiteral("web/css/markdownit.css"), styleName});
    resources[i] = resource;
    replaced = true;
  }
  QVERIFY(replaced);
  viewer.insert(QStringLiteral("resources"), resources);
  config.insert(QStringLiteral("viewerResource"), viewer);
  markdownConfig().fromJson(config);
  m_templates->updateMarkdownViewerTemplate(markdownConfig(), m_theme->fetchWebStyleSheet(), true);

  const auto buffer = openNote(QStringLiteral("legacy-resources.md"),
                               QByteArrayLiteral("# Native customization\n\n- [x] retained\n"));
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Native customization")));
  QVERIFY(!window.findChild<MarkdownEditor *>());
  QCOMPARE(evaluate(reader->page(),
                    QStringLiteral(
                        "getComputedStyle(document.querySelector('#vx-content h1')).fontStyle"))
               .toString(),
           QStringLiteral("italic"));
  QVERIFY(
      evaluate(reader->page(),
               QStringLiteral(
                   "document.querySelector('#vx-content input.task-list-item-checkbox').checked"))
          .toBool());
}

void TestMarkdownViewWindowLazy::syntaxResourceAvailability_data() {
  QTest::addColumn<int>("syntaxGroup"); // 0: enabled, 1: disabled, 2: absent.
  QTest::addColumn<bool>("actionsEnabled");
  QTest::addColumn<bool>("emptyDocument");
  QTest::newRow("zero-code-blocks") << 0 << true << true;
  QTest::newRow("disabled-syntax") << 1 << true << false;
  QTest::newRow("absent-syntax") << 2 << true << false;
  QTest::newRow("disabled-actions") << 0 << false << false;
}

void TestMarkdownViewWindowLazy::syntaxResourceAvailability() {
  QFETCH(int, syntaxGroup);
  QFETCH(bool, actionsEnabled);
  QFETCH(bool, emptyDocument);
  auto config = markdownConfig().toJson();
  auto viewer = config.value(QStringLiteral("viewerResource")).toObject();
  auto resources = viewer.value(QStringLiteral("resources")).toArray();
  bool foundSyntax = false;
  bool foundActions = false;
  for (int i = resources.size() - 1; i >= 0; --i) {
    auto resource = resources.at(i).toObject();
    const auto scripts = resource.value(QStringLiteral("scripts")).toArray();
    if (scripts.contains(QStringLiteral("web/js/codeblockhighlighter.js"))) {
      foundSyntax = true;
      if (syntaxGroup == 2) {
        resources.removeAt(i);
        continue;
      }
      resource.insert(QStringLiteral("enabled"), syntaxGroup == 0);
    }
    if (scripts.contains(QStringLiteral("web/js/codeblockactions.js"))) {
      foundActions = true;
      resource.insert(QStringLiteral("enabled"), actionsEnabled);
    }
    resources[i] = resource;
  }
  QVERIFY(foundSyntax && foundActions);
  viewer.insert(QStringLiteral("resources"), resources);
  config.insert(QStringLiteral("viewerResource"), viewer);
  markdownConfig().fromJson(config);
  m_templates->updateMarkdownViewerTemplate(markdownConfig(), m_theme->fetchWebStyleSheet(), true);
  const auto code = QStringLiteral("const answer = 42;\n// second\n// third\n// fourth\n");
  const auto source =
      QStringLiteral("# Resource round\n\n") +
      (emptyDocument ? QString() : QStringLiteral("```javascript\n%1```\n").arg(code));
  const auto buffer = openNote(QStringLiteral("syntax-resources.md"), source.toUtf8());
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Resource round")));
  QCOMPARE(evaluate(reader->page(), QStringLiteral("vxcore.numOfOngoingWorkers")).toInt(), 0);
  QVERIFY(!evaluate(reader->page(), QStringLiteral("vxcore.finishingRound")).toBool());
  if (emptyDocument) {
    QCOMPARE(
        evaluate(reader->page(), QStringLiteral("document.querySelectorAll('pre > code').length"))
            .toInt(),
        0);
    return;
  }
  QCOMPARE(
      evaluate(reader->page(), QStringLiteral("document.querySelector('pre > code').textContent"))
          .toString(),
      code);
  QCOMPARE(evaluate(reader->page(), QStringLiteral("!!document.querySelector('pre > code > span')"))
               .toBool(),
           syntaxGroup == 0);
  QCOMPARE(
      evaluate(reader->page(), QStringLiteral("!!document.querySelector('.vx-copy-btn')")).toBool(),
      actionsEnabled);
  QCOMPARE(evaluate(reader->page(), QStringLiteral("!!document.querySelector('.vx-collapse-btn')"))
               .toBool(),
           actionsEnabled);
  if (actionsEnabled) {
    QVERIFY(evaluate(reader->page(), QStringLiteral(R"JS((() => {
      const button = document.querySelector('.vx-collapse-btn');
      button.click();
      const collapsed = button.getAttribute('aria-expanded') === 'false';
      button.click();
      return collapsed && button.getAttribute('aria-expanded') === 'true';
    })())JS"))
                .toBool());
    reader->setFocus(Qt::OtherFocusReason);
    QVERIFY(evaluate(reader->page(), QStringLiteral(R"JS((() => {
      const button = document.querySelector('.vx-copy-btn');
      button.focus();
      return document.activeElement === button;
    })())JS"))
                .toBool());
    auto *input = reader->focusProxy();
    QVERIFY(input);
    // Clipboard writes require a real user gesture, not a script-generated click.
    QTest::keyClick(input, Qt::Key_Space);
    QTRY_COMPARE(QApplication::clipboard()->text(), code);
  }
}

void TestMarkdownViewWindowLazy::protectedLockWithoutReader() {
  const auto buffer = openProtectedNote(QByteArrayLiteral("# Protected draft\n"));
  QVERIFY(buffer.isValid() && buffer.isEncrypted());
  const int previousViews = webViewCount();
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  QVERIFY(!window.isCommentsSupported());
  QVERIFY(!window.getCommentProvider());
  QPointer<MarkdownEditor> editor = window.findChild<MarkdownEditor *>();
  auto *jobs = window.findChild<MarkdownWebJobController *>();
  auto *host = window.findChild<MarkdownWebJobHost *>();
  QVERIFY(editor && jobs && host);
  QPointer<WebViewJobSession> fallback;
  connect(host, &MarkdownWebJobHost::protectedSessionReady, &window,
          [&](WebViewJobSession *p_session) { fallback = p_session; });
  bool mathPixels = false;
  auto *helper = window.findChild<PreviewHelper *>();
  QVERIFY(helper);
  connect(helper, &PreviewHelper::inplacePreviewMathBlockUpdated, &window,
          [&](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
            for (const auto &item : p_items)
              mathPixels |= item && !item->m_image.isNull();
          });
  appendDraft(editor, QStringLiteral("\n$$\n\\alpha^2 + 42\n$$\n"));
  QTRY_VERIFY_WITH_TIMEOUT(mathPixels, 30000);
  QVERIFY(fallback);
  QVERIFY(fallback->property("markdownJobProtected").toBool());
  QCOMPARE(webViewCount(), previousViews + 1);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  const auto draft = editor->getText();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  QVERIFY(window.isModified());

  // Cancelling lock restores authorization, not the buffer's older saved text.
  QVERIFY(m_buffers->beginProtectedLocking());
  QVERIFY(!fallback);
  QCOMPARE(editor->getText(), draft);
  m_buffers->cancelProtectedLocking();
  QCOMPARE(editor->getText(), draft);
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  QVERIFY(window.isModified());

  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(native);
  int callbacks = 0;
  bool cancelled = false;
  native->fetchHeadingAnchor(QByteArrayLiteral("# Pending secret\n"), 0, {}, {},
                             [&](const MarkdownRenderController::HeadingAnchorResult &p_result) {
                               ++callbacks;
                               cancelled = p_result.cancelled;
                             });
  QVERIFY(m_buffers->beginProtectedLocking());
  QVERIFY(!fallback);
  QCOMPARE(callbacks, 1);
  QVERIFY(cancelled);
  QTRY_VERIFY(m_buffers->protectedOperationsIdle());
  // Lock must save the frozen writer before accepted close retires the editor.
  QVERIFY(!window.aboutToClose(true));
  QVERIFY(editor);
  QCOMPARE(editor->getText(), draft);
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  QString error;
  QVERIFY2(m_buffers->saveForSnapshot(buffer.id(), 1000, &error), qPrintable(error));

  // Application settings can already be queued when the lock accepts close.
  bool settingsApplied = false;
  QTimer::singleShot(0, &window, [&]() {
    markdownConfig().setLinkifyEnabled(!markdownConfig().getLinkifyEnabled());
    window.handleEditorConfigChange();
    m_theme->switchTheme(QStringLiteral("vscode-dark"));
    window.setMode(ViewWindowMode::Read);
    window.setMode(ViewWindowMode::Edit);
    settingsApplied = true;
  });
  QVERIFY(window.aboutToClose(true));
  QVERIFY(!editor);
  QVERIFY(!window.findChild<PreviewHelper *>());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QVERIFY(!window.isEnabled());
  QCOMPARE(webViewCount(), previousViews);
  QTRY_VERIFY(settingsApplied);
  // Releasing the global lock cannot reauthorize this already closed window.
  m_buffers->cancelProtectedLocking();
  QCoreApplication::processEvents();
  QCOMPARE(buffer.getContentRaw(), draft.toUtf8());
  QCOMPARE(callbacks, 1);
  QVERIFY(!window.findChild<MarkdownEditor *>());
  QVERIFY(!window.findChild<PreviewHelper *>());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QCOMPARE(webViewCount(), previousViews);
}

void TestMarkdownViewWindowLazy::hiddenReaderRetainsPageAcrossHosts_data() {
  QTest::addColumn<bool>("preview");
  QTest::newRow("Read") << false;
  QTest::newRow("Live Preview") << true;
}

void TestMarkdownViewWindowLazy::hiddenReaderRetainsPageAcrossHosts() {
  QFETCH(bool, preview);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  const auto buffer = openNote(QStringLiteral("moving.md"), QByteArrayLiteral("# Moving reader\n"));
  QVERIFY(buffer.isValid());
  QTabWidget first, second;
  QWidget firstOther, secondOther;
  first.addTab(&firstOther, QStringLiteral("Other"));
  second.addTab(&secondOther, QStringLiteral("Other"));
  Window window(m_services, buffer, &first, preview ? ViewWindowMode::Edit : ViewWindowMode::Read);
  first.addTab(&window, QStringLiteral("Note"));
  first.setCurrentWidget(&window);
  first.resize(1000, 720);
  first.show();
  // Switch away immediately, without waiting for the cold reader's JavaScript handshake.
  first.setCurrentWidget(&firstOther);
  first.setCurrentWidget(&window);
  QVERIFY(QTest::qWaitForWindowExposed(&first));
  QPointer<MarkdownViewer> viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Moving reader")));
  QPointer<QWebEnginePage> page = viewer->page();
  const auto sentinel = QStringLiteral("window.__readerState");
  QCOMPARE(evaluate(page, sentinel + QStringLiteral(" = 42")).toInt(), 42);

  const auto currentScene = [&viewer]() {
    auto *quick = viewer ? viewer->findChild<QQuickWidget *>(Qt::FindDirectChildrenOnly) : nullptr;
    return quick ? quick->quickWindow() : nullptr;
  };
  for (auto *host : {&first, &second}) {
    if (host == &second) {
      first.removeTab(first.indexOf(&window));
      second.addTab(&window, QStringLiteral("Note"));
      second.setCurrentWidget(&window);
      second.resize(1000, 720);
      second.show();
      QVERIFY(QTest::qWaitForWindowExposed(&second));
    }
    QVERIFY(viewer && viewer->isVisible());
    QPointer<QQuickWindow> scene = currentScene();
    // A software backend may not have a render hardware interface to invalidate.
    const bool hasRhi = scene && scene->rhi();
    if (hasRhi) {
      QTRY_VERIFY(scene && scene->isSceneGraphInitialized());
    }
    host->setCurrentIndex(0);
    if (hasRhi) {
      QTRY_VERIFY(!scene || !scene->isSceneGraphInitialized());
    }
    host->setCurrentWidget(&window);
    QVERIFY(viewer && page && viewer->page() == page);
    QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Moving reader")));
    QCOMPARE(evaluate(page, sentinel).toInt(), 42);
    if (hasRhi) {
      scene = currentScene();
      QTRY_VERIFY(scene && scene->isSceneGraphInitialized());
    }
  }
}

void TestMarkdownViewWindowLazy::inactiveTabPreservesDraft_data() {
  QTest::addColumn<bool>("preview");
  QTest::newRow("Read") << false;
  QTest::newRow("EditPreview") << true;
}

void TestMarkdownViewWindowLazy::inactiveTabPreservesDraft() {
  QFETCH(bool, preview);
  markdownConfig().setEditViewMode(preview ? MarkdownEditorConfig::EditPreview
                                           : MarkdownEditorConfig::EditOnly);
  const auto buffer =
      openNote(QStringLiteral("inactive-draft.md"), QByteArrayLiteral("# Saved heading\n"));
  QVERIFY(buffer.isValid());
  QTabWidget tabs;
  Window window(m_services, buffer, &tabs, ViewWindowMode::Edit);
  QWidget other;
  tabs.addTab(&window, QStringLiteral("note"));
  tabs.addTab(&other, QStringLiteral("other"));
  tabs.resize(1100, 760);
  tabs.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tabs));
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  tabs.activateWindow();
  QApplication::setActiveWindow(&tabs);
  editor->getTextEdit()->setFocus();
  QTRY_VERIFY(editor->getTextEdit()->hasFocus());
  appendDraft(editor, QStringLiteral("\n# Unsaved inactive heading\n"));
  if (!preview) {
    window.setMode(ViewWindowMode::Read);
  }
  auto *textEdit = editor->getTextEdit();
  auto selection = textEdit->document()->find(QStringLiteral("Unsaved inactive heading"));
  QVERIFY(!selection.isNull());
  textEdit->setTextCursor(selection);
  const auto source = editor->getText();
  const auto undo = textEdit->document()->availableUndoSteps();
  QPointer<MarkdownViewer> retired = window.findChild<MarkdownViewer *>();
  QVERIFY(retired);
  QVERIFY(waitForRenderedHeading(retired, QStringLiteral("Unsaved inactive heading")));
  retired->setZoomFactor(1.25);
  auto *splitter = qobject_cast<QSplitter *>(retired->parentWidget());
  QVERIFY(splitter);
  if (preview) {
    splitter->setSizes({320, 740});
  }
  const auto sizes = splitter->sizes();
  QPointer<QWebEnginePage> page = retired->page();
  QPointer<MarkdownViewerAdapter> adapter = retired->adapter();
  QPointer<WebViewJobSession> session = retired->jobSession();
  auto *timer = window.findChild<QTimer *>(QStringLiteral("inactiveReaderTimer"));
  QVERIFY(timer);
  tabs.setCurrentWidget(&other);
  QVERIFY(timer->isActive());
  tabs.setCurrentWidget(&window);
  QVERIFY(!timer->isActive());
  QCOMPARE(window.findChild<MarkdownViewer *>(), retired.data());
  tabs.setCurrentWidget(&other);
  QVERIFY(expireHiddenReader(window));
  QVERIFY(!retired && !page && !adapter && !session);
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  QCOMPARE(editor->getText(), source);
  QCOMPARE(textEdit->document()->availableUndoSteps(), undo);
  QCOMPARE(textEdit->textCursor().position(), selection.position());
  QCOMPARE(textEdit->textCursor().anchor(), selection.anchor());
  QVERIFY(window.isModified());
  tabs.setCurrentWidget(&window);
  auto *restored = window.findChild<MarkdownViewer *>();
  QVERIFY(restored);
  QVERIFY(waitForRenderedHeading(restored, QStringLiteral("Unsaved inactive heading")));
  QCOMPARE(restored->zoomFactor(), 1.25);
  if (preview) {
    QTRY_VERIFY(qAbs(splitter->sizes().at(0) - sizes.at(0)) <= 2);
  }
  QCOMPARE(editor->getText(), source);
  QCOMPARE(textEdit->document()->availableUndoSteps(), undo);
  QCOMPARE(textEdit->textCursor().position(), selection.position());
  QCOMPARE(textEdit->textCursor().anchor(), selection.anchor());
  if (!preview) {
    window.setMode(ViewWindowMode::Edit);
  }
  textEdit->document()->undo();
  QCOMPARE(editor->getText(), QStringLiteral("# Saved heading\n"));
}

void TestMarkdownViewWindowLazy::inactiveTimeoutLivePolicy() {
  markdownConfig().setInactiveReaderTimeoutMinutes(0);
  const auto buffer =
      openNote(QStringLiteral("inactive-policy.md"), QByteArrayLiteral("# Policy\n"));
  QVERIFY(buffer.isValid());
  QWidget shell;
  QHBoxLayout layout(&shell);
  Window first(m_services, buffer, &shell, ViewWindowMode::Read);
  Window second(m_services, buffer, &shell, ViewWindowMode::Read);
  layout.addWidget(&first);
  layout.addWidget(&second);
  shell.resize(1200, 720);
  shell.show();
  QVERIFY(QTest::qWaitForWindowExposed(&shell));
  QPointer<MarkdownViewer> reader = first.findChild<MarkdownViewer *>();
  QPointer<MarkdownViewer> sibling = second.findChild<MarkdownViewer *>();
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Policy")));
  QVERIFY(waitForRenderedHeading(sibling, QStringLiteral("Policy")));
  auto *timer = first.findChild<QTimer *>(QStringLiteral("inactiveReaderTimer"));
  auto *siblingTimer = second.findChild<QTimer *>(QStringLiteral("inactiveReaderTimer"));
  QVERIFY(timer && siblingTimer);
  first.hide();
  QVERIFY(!timer->isActive());
  QTest::qWait(60);
  QVERIFY(reader);
  QVERIFY(!reader->page()->isVisible());
  shell.hide();
  first.show();
  // An explicit show under a hidden ancestor must not wake Chromium early.
  QVERIFY(!reader->page()->isVisible());
  shell.show();
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Policy")));
  QVERIFY(reader->page()->isVisible());
  first.hide();
  QVERIFY(!reader->page()->isVisible());
  markdownConfig().setInactiveReaderTimeoutMinutes(12);
  first.handleEditorConfigChange();
  second.handleEditorConfigChange();
  QVERIFY(timer->isActive());
  QCOMPARE(timer->interval(), 12 * 60 * 1000);
  QVERIFY(!siblingTimer->isActive());
  markdownConfig().setInactiveReaderTimeoutMinutes(1);
  first.handleEditorConfigChange();
  QCOMPARE(timer->interval(), 60 * 1000);
  timer->start(5000);
  first.handleEditorConfigChange();
  QCOMPARE(timer->interval(), 5000);
  QVERIFY(expireHiddenReader(first));
  QVERIFY(!reader);
  QVERIFY(sibling && second.isVisible());
  markdownConfig().setInactiveReaderTimeoutMinutes(0);
  first.handleEditorConfigChange();
  QVERIFY(!timer->isActive());
  QVERIFY(!first.findChild<MarkdownViewer *>());
  // Showing while disabled cannot allocate; visible re-enable must resume.
  first.setEnabled(false);
  first.show();
  QVERIFY(!first.findChild<MarkdownViewer *>());
  first.setEnabled(true);
  auto *restored = first.findChild<MarkdownViewer *>();
  QVERIFY(restored);
  QVERIFY(waitForRenderedHeading(restored, QStringLiteral("Policy")));
  QVERIFY(sibling);
  // Constructor-completion eligibility includes tabs that have never been shown.
  markdownConfig().setInactiveReaderTimeoutMinutes(1);
  Window neverShown(m_services, buffer, nullptr, ViewWindowMode::Read);
  QPointer<MarkdownViewer> unshownReader = neverShown.findChild<MarkdownViewer *>();
  QVERIFY(unshownReader);
  auto *unshownTimer = neverShown.findChild<QTimer *>(QStringLiteral("inactiveReaderTimer"));
  QVERIFY(unshownTimer);
  QTRY_VERIFY(unshownTimer->isActive());
  QVERIFY(expireHiddenReader(neverShown));
  QVERIFY(!unshownReader);
}

void TestMarkdownViewWindowLazy::hiddenReaderLimit() {
  MarkdownViewerPool pool(m_services);
  m_services.registerService(&pool);
  const auto unregister =
      qScopeGuard([&]() { m_services.registerService<MarkdownViewerPool>(nullptr); });
  markdownConfig().setInactiveReaderTimeoutMinutes(5);
  const auto buffer = openNote(QStringLiteral("recent.md"), QByteArrayLiteral("# Recent\n"));
  const auto secret = openProtectedNote(QByteArrayLiteral("# Private\n"));
  QVERIFY(buffer.isValid() && secret.isValid() && secret.isEncrypted());

  // Distinct views of the same buffer, including a visible sibling in a separate host.
  Window visible(m_services, buffer), first(m_services, buffer), second(m_services, buffer),
      third(m_services, buffer), protectedTab(m_services, secret);
  for (auto *view : {&visible, &first, &second, &third, &protectedTab}) {
    showWindow(*view);
    QVERIFY(waitForRenderedHeading(view->findChild<MarkdownViewer *>(),
                                   view == &protectedTab ? QStringLiteral("Private")
                                                         : QStringLiteral("Recent")));
  }
  QPointer<MarkdownViewer> active = visible.findChild<MarkdownViewer *>();
  QPointer<MarkdownViewer> a = first.findChild<MarkdownViewer *>();
  QPointer<MarkdownViewer> b = second.findChild<MarkdownViewer *>();
  QPointer<MarkdownViewer> c = third.findChild<MarkdownViewer *>();
  QPointer<MarkdownViewer> isolated = protectedTab.findChild<MarkdownViewer *>();
  first.hide();
  protectedTab.hide();
  second.hide();
  QCoreApplication::sendPostedEvents(&pool, QEvent::MetaCall);
  QVERIFY(active && a && b && c && isolated);

  // Hide-before-show is one switch, not a reason to evict its destination.
  third.hide();
  first.show();
  QCoreApplication::sendPostedEvents(&pool, QEvent::MetaCall);
  QVERIFY(active && a && b && c && isolated);
  first.hide();
  QTRY_VERIFY(!b);
  QVERIFY(active && a && c && isolated);
  second.show();
  QVERIFY(waitForRenderedHeading(second.findChild<MarkdownViewer *>(), QStringLiteral("Recent")));
  b = second.findChild<MarkdownViewer *>();

  // Opt out while a trim is queued; restoring the setting must keep the original recency.
  second.hide();
  markdownConfig().setInactiveReaderTimeoutMinutes(0);
  for (auto *view : {&second, &first, &third}) {
    view->handleEditorConfigChange();
  }
  QCoreApplication::sendPostedEvents(&pool, QEvent::MetaCall);
  QVERIFY(active && a && b && c && isolated);
  markdownConfig().setInactiveReaderTimeoutMinutes(5);
  for (auto *view : {&first, &second, &third}) {
    view->handleEditorConfigChange();
  }
  QTRY_VERIFY(!c);
  QVERIFY(active && a && b && isolated);
  QVERIFY(expireHiddenReader(first));
  QVERIFY(!a && active && b && isolated);
  QVERIFY(expireHiddenReader(protectedTab));
  QVERIFY(!isolated);
}

void TestMarkdownViewWindowLazy::hiddenReaderLimitDefersWork_data() {
  QTest::addColumn<bool>("printing");
  QTest::newRow("paste") << false;
  QTest::newRow("printing") << true;
}

void TestMarkdownViewWindowLazy::hiddenReaderLimitDefersWork() {
  QFETCH(bool, printing);
  MarkdownViewerPool pool(m_services);
  m_services.registerService(&pool);
  const auto unregister =
      qScopeGuard([&]() { m_services.registerService<MarkdownViewerPool>(nullptr); });
  markdownConfig().setInactiveReaderTimeoutMinutes(5);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  const auto buffer = openNote(QStringLiteral("busy.md"), QByteArrayLiteral("# Busy reader\n"));
  const auto other = openNote(QStringLiteral("other.md"), QByteArrayLiteral("# Other\n"));
  QVERIFY(buffer.isValid() && other.isValid());
  Window second(m_services, other), third(m_services, other);
  Window first(m_services, buffer, nullptr, printing ? ViewWindowMode::Read : ViewWindowMode::Edit);
  showWindow(second);
  showWindow(third);
  showWindow(first);
  QPointer<MarkdownViewer> reader = first.findChild<MarkdownViewer *>();
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Busy reader")));
  bool survived = false;
  const auto hideUnderPressure = [&]() {
    first.hide();
    second.hide();
    third.hide();
    QCoreApplication::sendPostedEvents(&pool, QEvent::MetaCall);
    survived = !reader.isNull();
  };
  if (printing) {
    const auto output = m_directory.filePath(QStringLiteral("busy-reader.pdf"));
    auto printer = QSharedPointer<QPrinter>::create();
    printer->setOutputFormat(QPrinter::PdfFormat);
    printer->setOutputFileName(output);
    QSignalSpy printed(reader, &MarkdownViewer::printFinished);
    // The window's earlier workFinished connection dispatches print() before this hide.
    connect(reader->adapter(), &MarkdownViewerAdapter::workFinished, &first, hideUnderPressure,
            Qt::SingleShotConnection);
    first.printDocument(printer);
    QTRY_COMPARE_WITH_TIMEOUT(printed.count(), 1, 30000);
    QVERIFY(survived && printed.first().first().toBool());
    QPdfDocument pdf;
    QCOMPARE(pdf.load(output), QPdfDocument::Error::None);
    QTRY_VERIFY(!reader);
  } else {
    auto *editor = first.findChild<MarkdownEditor *>();
    QVERIFY(editor);
    const auto original = editor->getText();
    auto *clipboard = new QMimeData();
    clipboard->setHtml(QStringLiteral("<p><strong>pending paste</strong></p>"));
    QApplication::clipboard()->setMimeData(clipboard);
    QVERIFY(QMetaObject::invokeMethod(editor, "parseToMarkdownAndPaste", Qt::DirectConnection));
    hideUnderPressure();
    QVERIFY(survived);
    QTRY_VERIFY_WITH_TIMEOUT(editor->getText().contains(QStringLiteral("**pending paste**")),
                             30000);
    QTRY_VERIFY(!reader);
    QVERIFY(first.isModified());
    first.show();
    QVERIFY(waitForRenderedHeading(first.findChild<MarkdownViewer *>(),
                                   QStringLiteral("pending paste")));
    editor->getTextEdit()->document()->undo();
    QCOMPARE(editor->getText(), original);
  }
  QVERIFY(second.findChild<MarkdownViewer *>() && third.findChild<MarkdownViewer *>());
}

void TestMarkdownViewWindowLazy::dormantModeChanges_data() {
  QTest::addColumn<bool>("initialPreview");
  QTest::addColumn<bool>("finalPreview");
  QTest::newRow("EditOnly-to-EditPreview") << false << true;
  QTest::newRow("EditPreview-to-EditOnly") << true << false;
  QTest::newRow("EditOnly-assistance") << false << false;
}

void TestMarkdownViewWindowLazy::dormantModeChanges() {
  QFETCH(bool, initialPreview);
  QFETCH(bool, finalPreview);
  markdownConfig().setEditViewMode(initialPreview ? MarkdownEditorConfig::EditPreview
                                                  : MarkdownEditorConfig::EditOnly);
  const auto buffer = openNote(QStringLiteral("dormant-mode.md"), QByteArrayLiteral("# Modes\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *jobs = window.findChild<MarkdownWebJobController *>();
  QVERIFY(editor && jobs);
  if (initialPreview) {
    QVERIFY(waitForRenderedHeading(window.findChild<MarkdownViewer *>(), QStringLiteral("Modes")));
  }
  window.hide();
  QVERIFY(expireHiddenReader(window));
  QVERIFY(!window.findChild<MarkdownViewer *>());
  markdownConfig().setEditViewMode(finalPreview ? MarkdownEditorConfig::EditPreview
                                                : MarkdownEditorConfig::EditOnly);
  markdownConfig().setLinkifyEnabled(true);
  window.handleEditorConfigChange();
  m_theme->switchTheme(QStringLiteral("vscode-dark"));
  appendDraft(editor, QStringLiteral("\n# Changed while dormant\n\nhttps://example.org/dormant\n"));
  QCoreApplication::processEvents();
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  showWindow(window);
  if (finalPreview) {
    auto *viewer = window.findChild<MarkdownViewer *>();
    QVERIFY(viewer);
    QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Changed while dormant")));
    QTRY_VERIFY_WITH_TIMEOUT(
        evaluate(
            viewer->page(),
            QStringLiteral("!!document.querySelector('a[href=\"https://example.org/dormant\"]')"))
            .toBool(),
        10000);
    appendDraft(editor, QStringLiteral("\n# Continuous live update\n"));
    QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Continuous live update")));
  } else {
    QVERIFY(!window.findChild<MarkdownViewer *>());
    appendDraft(editor, QStringLiteral("\n```javascript\nconst resumed = 42;\n```\n"));
    const auto code = editor->getTextEdit()->document()->find(QStringLiteral("const resumed"));
    QVERIFY(!code.isNull());
    QTRY_VERIFY_WITH_TIMEOUT(sourceTokenColor(editor, code.blockNumber()).isValid() &&
                                 sourceTokenColor(editor, code.blockNumber(), 16).isValid() &&
                                 sourceTokenColor(editor, code.blockNumber()) !=
                                     sourceTokenColor(editor, code.blockNumber(), 16),
                             30000);
    auto *helper = window.findChild<PreviewHelper *>();
    QVERIFY(helper);
    bool mathPixels = false;
    connect(helper, &PreviewHelper::inplacePreviewMathBlockUpdated, &window,
            [&](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
              for (const auto &item : p_items) {
                mathPixels |= item && !item->m_image.isNull();
              }
            });
    appendDraft(editor, QStringLiteral("\n$$\n\\alpha^2 + 42\n$$\n"));
    QTRY_VERIFY_WITH_TIMEOUT(mathPixels, 30000);
    const auto math = editor->document()->find(QStringLiteral("\\alpha^2 + 42"));
    QVERIFY(!math.isNull());
    QTRY_VERIFY_WITH_TIMEOUT(sourceTokenColor(editor, math.blockNumber()).isValid(), 10000);
    QVERIFY(!window.findChild<MarkdownViewer *>());
  }
  QVERIFY(window.isModified());
}

void TestMarkdownViewWindowLazy::inactiveReadNavigation_data() {
  QTest::addColumn<QString>("target");
  QTest::addColumn<bool>("afterShow");
  QTest::newRow("saved-position") << QStringLiteral("saved") << false;
  QTest::newRow("anchor-before-show") << QStringLiteral("anchor") << false;
  QTest::newRow("anchor-after-show") << QStringLiteral("anchor") << true;
  QTest::newRow("line-before-show") << QStringLiteral("line") << false;
  QTest::newRow("line-after-show") << QStringLiteral("line") << true;
  QTest::newRow("search-before-show") << QStringLiteral("search") << false;
  QTest::newRow("search-after-show") << QStringLiteral("search") << true;
}

void TestMarkdownViewWindowLazy::inactiveReadNavigation() {
  QFETCH(QString, target);
  QFETCH(bool, afterShow);
  const auto buffer = openNote(QStringLiteral("inactive-navigation.md"), longNote());
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  QPointer<MarkdownViewer> old = window.findChild<MarkdownViewer *>();
  QVERIFY(waitForRenderedHeading(old, QStringLiteral("Section 35")));
  old->setZoomFactor(1.25);
  old->adapter()->scrollToPosition(MarkdownViewerAdapter::Position(10 * 28, QString()));
  QTest::qWait(700);
  const auto position = window.capturePositionState();
  QVERIFY(position.m_topLineNumber > 0);
  window.hide();
  QVERIFY(expireHiddenReader(window));
  QVERIFY(!old);
  QCOMPARE(window.capturePositionState().m_topLineNumber, position.m_topLineNumber);
  window.restorePositionState(position);
  FileOpenSettings settings;
  if (target == QStringLiteral("anchor")) {
    settings.m_anchor = QStringLiteral("section-20");
  } else if (target != QStringLiteral("saved")) {
    settings.m_lineNumber = 20 * 28;
    if (target == QStringLiteral("search")) {
      settings.m_searchHighlight.m_isValid = true;
      settings.m_searchHighlight.m_patterns = {QStringLiteral("Section 20")};
      settings.m_searchHighlight.m_currentMatchLine = 20 * 28;
    }
  }
  // Seed an older deferred anchor: the latest line/search request must supersede it.
  if (target == QStringLiteral("line") || target == QStringLiteral("search")) {
    FileOpenSettings older;
    older.m_anchor = QStringLiteral("section-5");
    window.applyFileOpenSettings(older);
  }
  if (!afterShow) {
    window.applyFileOpenSettings(settings);
  }
  window.show();
  if (afterShow) {
    // ViewAreaController activates (shows) before applying explicit navigation.
    window.applyFileOpenSettings(settings);
  }
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Section 35")));
  QCOMPARE(viewer->zoomFactor(), 1.25);
  const auto expected = target == QStringLiteral("saved") ? 10 : 20;
  const auto headingTop =
      QStringLiteral("Array.from(document.querySelectorAll('h1')).find(h => "
                     "h.textContent.includes('Section %1')).getBoundingClientRect().top")
          .arg(expected);
  QTRY_VERIFY_WITH_TIMEOUT(qAbs(evaluate(viewer->page(), headingTop).toDouble()) < 200, 10000);
  // The JS source-line path is delayed; an older passive scroll must not win later.
  QTest::qWait(700);
  QVERIFY(qAbs(evaluate(viewer->page(), headingTop).toDouble()) < 200);
  // Exercise a live reader action, not just DOM restoration.
  evaluate(viewer->page(),
           QStringLiteral("document.querySelector('input[type=checkbox]').click()"));
  QTRY_VERIFY_WITH_TIMEOUT(
      window.getLatestContent().contains(QStringLiteral("- [x] interactive task")), 10000);
}

void TestMarkdownViewWindowLazy::inactiveReadUnavailableActions() {
  const auto buffer =
      openNote(QStringLiteral("unavailable.md"), QByteArrayLiteral("# Unavailable\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  QVERIFY(
      waitForRenderedHeading(window.findChild<MarkdownViewer *>(), QStringLiteral("Unavailable")));
  window.hide();
  QVERIFY(expireHiddenReader(window));
  window.clearHighlights();
  window.handleFindAndReplaceWidgetClosed();
  QVERIFY(!window.findChild<MarkdownViewer *>());
  window.handleFindNext({QStringLiteral("Unavailable")}, FindNone);
  bool counted = false;
  window.fetchWordCountInfo([&](const WordCountInfo &) { counted = true; });
  QVERIFY(!counted);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  bool unavailable = false;
  for (auto *label : window.findChildren<QLabel *>()) {
    unavailable |= label->text().contains(QStringLiteral("Unable to load preview"));
  }
  QVERIFY(unavailable);
  showWindow(window);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Unavailable")));
  window.fetchWordCountInfo([&](const WordCountInfo &p_info) { counted = p_info.m_wordCount > 0; });
  QTRY_VERIFY_WITH_TIMEOUT(counted, 10000);
}

void TestMarkdownViewWindowLazy::inactiveProtectedResources() {
  const auto buffer = openProtectedNote(QByteArrayLiteral("# Protected saved\n"));
  QVERIFY(buffer.isValid() && buffer.isEncrypted());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *jobs = window.findChild<MarkdownWebJobController *>();
  auto *host = window.findChild<MarkdownWebJobHost *>();
  QVERIFY(editor && jobs && host);
  QPointer<WebViewJobSession> fallback;
  QPointer<QWebEngineProfile> fallbackProfile;
  int fallbackCreations = 0;
  connect(host, &MarkdownWebJobHost::protectedSessionReady, &window,
          [&](WebViewJobSession *p_session) {
            ++fallbackCreations;
            fallback = p_session;
            if (p_session) {
              auto *page = qobject_cast<QWebEnginePage *>(p_session->parent());
              if (page) {
                fallbackProfile = page->profile();
              }
            }
          });
  bool mathPixels = false;
  auto *helper = window.findChild<PreviewHelper *>();
  QVERIFY(helper);
  connect(helper, &PreviewHelper::inplacePreviewMathBlockUpdated, &window,
          [&](const QVector<QSharedPointer<vte::PreviewItem>> &p_items) {
            for (const auto &item : p_items)
              mathPixels |= item && !item->m_image.isNull();
          });
  appendDraft(editor, QStringLiteral("\n$$\n\\alpha^2 + 42\n$$\n\n"
                                     "```javascript\nconst secret = 42;\n```\n"));
  QTRY_VERIFY_WITH_TIMEOUT(mathPixels, 30000);
  QVERIFY(fallback && fallbackProfile);
  appendDraft(editor, QStringLiteral("\n# Protected unsaved draft\n"));
  const auto draft = editor->getText();
  const auto undo = editor->getTextEdit()->document()->availableUndoSteps();
  // First retire the EditOnly protected assistance runtime with no reader at all.
  window.hide();
  QVERIFY(expireHiddenReader(window));
  QVERIFY(!fallback && !fallbackProfile);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  const auto creations = fallbackCreations;
  int cancelled = 0;
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(native);
  native->fetchHeadingAnchor(QByteArrayLiteral("# Late protected work\n"), 0, {}, {},
                             [&](const MarkdownRenderController::HeadingAnchorResult &p_result) {
                               if (p_result.cancelled) {
                                 ++cancelled;
                               }
                             });
  QCoreApplication::processEvents();
  QCOMPARE(cancelled, 1);
  QCOMPARE(fallbackCreations, creations);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  window.handleEditorConfigChange();
  QVERIFY(!window.findChild<MarkdownViewer *>());
  showWindow(window);
  QPointer<MarkdownViewer> reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Protected unsaved draft")));
  QCOMPARE(
      evaluate(reader->page(), QStringLiteral("document.querySelector('pre > code').textContent"))
          .toString(),
      QStringLiteral("const secret = 42;\n"));
  QVERIFY(!reader->adapter()->syntaxStyleSheet().isEmpty());
  QPointer<QWebEngineProfile> profile = reader->page()->profile();
  QVERIFY(profile && profile->isOffTheRecord());
  window.hide();
  QVERIFY(expireHiddenReader(window));
  QVERIFY(!reader && !profile && !fallback && !fallbackProfile);
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  QCOMPARE(editor->getText(), draft);
  QCOMPARE(editor->getTextEdit()->document()->availableUndoSteps(), undo);
  showWindow(window);
  reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader);
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Protected unsaved draft")));
  QCOMPARE(
      evaluate(reader->page(), QStringLiteral("document.querySelector('pre > code').textContent"))
          .toString(),
      QStringLiteral("const secret = 42;\n"));
  QVERIFY(!reader->adapter()->syntaxStyleSheet().isEmpty());
  profile = reader->page()->profile();
  QVERIFY(profile && profile->isOffTheRecord());
  window.hide();
  QVERIFY(expireHiddenReader(window));
  QVERIFY(!reader && !profile);
  QVERIFY(m_buffers->beginProtectedLocking());
  showWindow(window);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  // Lock retains the native writer through the normal save/close barrier.
  QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
  QCOMPARE(editor->getText(), draft);
  QTRY_VERIFY(m_buffers->protectedOperationsIdle());
  QString error;
  QVERIFY2(m_buffers->saveForSnapshot(buffer.id(), 1000, &error), qPrintable(error));
  QVERIFY(window.aboutToClose(true));
  QVERIFY(!window.findChild<MarkdownEditor *>());
  QVERIFY(!window.findChild<PreviewHelper *>());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QVERIFY(!window.isEnabled());
}

void TestMarkdownViewWindowLazy::printAfterReaderRestoration() {
  const auto buffer = openNote(QStringLiteral("restored-print.md"),
                               QByteArrayLiteral("# Restored printable heading\n\nFresh body\n"));
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Read);
  showWindow(window);
  QVERIFY(waitForRenderedHeading(window.findChild<MarkdownViewer *>(),
                                 QStringLiteral("Restored printable heading")));
  window.hide();
  QVERIFY(expireHiddenReader(window));
  const auto output = m_directory.filePath(QStringLiteral("restored-print.pdf"));
  auto printer = QSharedPointer<QPrinter>::create();
  printer->setOutputFormat(QPrinter::PdfFormat);
  printer->setOutputFileName(output);
  window.printDocument(printer);
  QVERIFY(!window.findChild<MarkdownViewer *>());
  QVERIFY(!QFileInfo::exists(output));
  window.show();
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer);
  QSignalSpy printed(viewer, &MarkdownViewer::printFinished);
  // Printing immediately after Show must await fresh document workFinished.
  window.printDocument(printer);
  QTRY_COMPARE_WITH_TIMEOUT(printed.count(), 1, 30000);
  QVERIFY(printed.first().first().toBool());
  QPdfDocument pdf;
  QCOMPARE(pdf.load(output), QPdfDocument::Error::None);
  const auto text = evaluate(viewer->page(), QStringLiteral("document.body.innerText")).toString();
  QVERIFY(text.contains(QStringLiteral("Restored printable heading")));
  QVERIFY(text.contains(QStringLiteral("Fresh body")));
}

void TestMarkdownViewWindowLazy::noteLinkOpeningReview_data() {
  QTest::addColumn<int>("decision");
  QTest::addColumn<bool>("reading");
  QTest::newRow("decline-editor") << 0 << false;
  QTest::newRow("decline-reader") << 0 << true;
  QTest::newRow("accept-editor-save-undo-redo") << 1 << false;
  QTest::newRow("accept-reader-save-undo-redo") << 1 << true;
  QTest::newRow("source-changed-during-review") << 2 << false;
  QTest::newRow("target-changed-during-review") << 3 << false;
  QTest::newRow("read-only") << 4 << false;
}

void TestMarkdownViewWindowLazy::noteLinkOpeningReview() {
  QFETCH(int, decision);
  QFETCH(bool, reading);
  m_buffers->setAutoSavePolicy(AutoSavePolicy::None);
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  m_linkFileTypes = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_services.registerService(m_linkFileTypes.get());
  m_links = std::make_unique<NoteLinkService>(m_services);
  m_services.registerService(m_links.get());
  m_buffers->setNoteLinkService(m_links.get());
  const auto targetId = m_notebooks->createFile(m_notebookId, {}, QStringLiteral("target.md"));
  QVERIFY(!targetId.isEmpty());
  const auto original =
      QString::fromUtf8("\xF0\x9F\x98\x80 [Target][r] and [Again][r].\n![Image][r]\n\n[r]: "
                        "target.md#section \"Title\"\n");
  auto buffer = openNote(QStringLiteral("repair.md"), original.toUtf8());
  QVERIFY(buffer.isValid());
  const QJsonObject metadata{
      {QStringLiteral("links"),
       QJsonArray{QJsonObject{{QStringLiteral("url"), QStringLiteral("target.md#section")},
                              {QStringLiteral("targetId"), targetId}}}}};
  QVERIFY(m_notebooks->updateFileMetadata(
      m_notebookId, QStringLiteral("repair.md"),
      QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact))));
  QVERIFY(m_notebooks->renameFile(m_notebookId, QStringLiteral("target.md"),
                                  QStringLiteral("moved.md")));
  const auto before = m_notebooks->getFileMetadata(m_notebookId, QStringLiteral("repair.md"));
  if (decision == 4) {
    QVERIFY(m_buffers->closeBuffer(buffer.id()));
    FileOpenSettings settings;
    settings.m_readOnly = true;
    buffer = m_buffers->openBuffer({m_notebookId, QStringLiteral("repair.md")}, settings);
    QVERIFY(buffer.isReadOnly());
  }
  Window window(m_services, buffer, nullptr, reading ? ViewWindowMode::Read : ViewWindowMode::Edit);
  int prompts = 0;
  bool defaultKeep = false;
  bool sharedImageDisclosed = false;
  bool updateEnabled = false;
  QTimer driver;
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, &window, [&]() {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog || dialog->objectName() != QStringLiteral("noteLinkRepairDialog")) {
      return;
    }
    ++prompts;
    auto *keep = dialog->findChild<QPushButton *>(QStringLiteral("keepNoteLinksUnchanged"));
    auto *update = dialog->findChild<QPushButton *>(QStringLiteral("updateNoteLinks"));
    auto *table = dialog->findChild<QTableWidget *>(QStringLiteral("noteLinkRepairReplacements"));
    defaultKeep = keep && keep->isDefault();
    updateEnabled = update && update->isEnabled();
    sharedImageDisclosed = table && table->rowCount() == 1 && table->item(0, 3) &&
                           table->item(0, 3)->text() == QStringLiteral("1");
    if (decision == 2) {
      auto *editor = window.findChild<MarkdownEditor *>();
      QTextCursor cursor(editor->document());
      cursor.movePosition(QTextCursor::End);
      cursor.insertText(QStringLiteral("Changed during review\n"));
    } else if (decision == 3) {
      m_notebooks->renameFile(m_notebookId, QStringLiteral("moved.md"), QStringLiteral("again.md"));
    }
    if (decision != 0 && decision != 4 && update) {
      update->click();
    } else if (keep) {
      keep->click();
    } else {
      dialog->reject();
    }
  });
  driver.start();
  showWindow(window);
  QTRY_COMPARE(prompts, 1);
  QVERIFY(defaultKeep && sharedImageDisclosed);
  QCOMPARE(updateEnabled, decision != 4);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebookId, QStringLiteral("repair.md")), before);
  QFile source(m_notebooks->buildAbsolutePath(m_notebookId, QStringLiteral("repair.md")));
  QVERIFY(source.open(QIODevice::ReadOnly));
  QCOMPARE(source.readAll(), original.toUtf8());
  source.close();
  if (decision == 1) {
    const auto repaired = QString(original).replace(QStringLiteral("target.md#section"),
                                                    QStringLiteral("moved.md#section"));
    QCOMPARE(window.getMode(), ViewWindowMode::Edit);
    auto *editor = window.findChild<MarkdownEditor *>();
    QVERIFY(editor);
    QCOMPARE(editor->getText(), repaired);
    QVERIFY(editor->document()->isUndoAvailable());
    const QJsonArray oldBindings{
        QJsonObject{{QStringLiteral("url"), QStringLiteral("target.md#section")},
                    {QStringLiteral("targetId"), targetId}}};
    const QJsonArray newBindings{
        QJsonObject{{QStringLiteral("url"), QStringLiteral("moved.md#section")},
                    {QStringLiteral("targetId"), targetId}}};
    auto *queue = m_buffers->asQObject()->findChild<BufferSaveQueue *>();
    QVERIFY(queue);
    QSignalSpy receipts(queue, &BufferSaveQueue::snapshotFinished);
    const auto repairedRevision = m_buffers->currentRevision(buffer.id());
    QVERIFY(m_buffers->isDirty(buffer.id()));
    m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
    QVERIFY(m_buffers->syncNow(buffer.id()));
    QTRY_VERIFY(!receipts.isEmpty());
    QVERIFY2(receipts.last().at(5).toBool() && receipts.last().at(6).toBool(),
             qPrintable(receipts.last().at(7).toString()));
    QTRY_COMPARE(m_buffers->lastSavedRevision(buffer.id()), repairedRevision);
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
    QCOMPARE(editor->getText(), repaired);
    QVERIFY(m_links->syncBufferLinks(buffer));
    auto committed = m_notebooks->getFileMetadata(m_notebookId, QStringLiteral("repair.md"));
    QCOMPARE(committed.value(QStringLiteral("links")).toArray(), newBindings);
    receipts.clear();
    editor->document()->undo();
    QCOMPARE(editor->getText(), original);
    QTRY_VERIFY(m_buffers->currentRevision(buffer.id()) > repairedRevision);
    QVERIFY(m_buffers->isDirty(buffer.id()));
    const auto undoRevision = m_buffers->currentRevision(buffer.id());
    QVERIFY(m_buffers->syncNow(buffer.id()));
    QTRY_VERIFY(!receipts.isEmpty());
    QVERIFY2(receipts.last().at(5).toBool() && receipts.last().at(6).toBool(),
             qPrintable(receipts.last().at(7).toString()));
    QTRY_COMPARE(m_buffers->lastSavedRevision(buffer.id()), undoRevision);
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
    QCOMPARE(editor->getText(), original);
    QVERIFY(m_links->syncBufferLinks(buffer));
    committed = m_notebooks->getFileMetadata(m_notebookId, QStringLiteral("repair.md"));
    QCOMPARE(committed.value(QStringLiteral("links")).toArray(), oldBindings);
    receipts.clear();
    editor->document()->redo();
    QCOMPARE(editor->getText(), repaired);
    QTRY_VERIFY(m_buffers->currentRevision(buffer.id()) > undoRevision);
    QVERIFY(m_buffers->isDirty(buffer.id()));
    const auto redoRevision = m_buffers->currentRevision(buffer.id());
    QVERIFY(m_buffers->syncNow(buffer.id()));
    QTRY_VERIFY(!receipts.isEmpty());
    QVERIFY2(receipts.last().at(5).toBool() && receipts.last().at(6).toBool(),
             qPrintable(receipts.last().at(7).toString()));
    QTRY_COMPARE(m_buffers->lastSavedRevision(buffer.id()), redoRevision);
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
    QCOMPARE(editor->getText(), repaired);
    QVERIFY(m_links->syncBufferLinks(buffer));
    committed = m_notebooks->getFileMetadata(m_notebookId, QStringLiteral("repair.md"));
    QCOMPARE(committed.value(QStringLiteral("links")).toArray(), newBindings);
  } else {
    QCOMPARE(window.getLatestContent(),
             decision == 2 ? original + QStringLiteral("Changed during review\n") : original);
  }
  // A separately hosted view shares the buffer-lifetime lease, even after a decline.
  Window detached(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(detached);
  QCoreApplication::processEvents();
  QCOMPARE(prompts, 1);
  driver.stop();
}

void TestMarkdownViewWindowLazy::warmViewerPoolAdoptionAndIsolation() {
  auto pool = std::make_unique<MarkdownViewerPool>(m_services);
  m_services.registerService(pool.get());
  const auto unregisterPool = qScopeGuard([&]() {
    m_services.registerService<MarkdownViewerPool>(nullptr);
    pool.reset();
  });

  // 1. Warm up a spare shell and wait until it is ready.
  pool->scheduleWarmUp(0);
  QTRY_VERIFY_WITH_TIMEOUT(pool->isSpareReady(), 15000);
  // Capture a JS sentinel on the warm spare to prove adoption reuses the exact shell without
  // reload.
  auto *readSpare = pool->spareForTesting();
  QVERIFY(readSpare);
  QCOMPARE(evaluate(readSpare->page(), QStringLiteral("window.__poolSentinel = 'read-warm';"))
               .toString(),
           QStringLiteral("read-warm"));

  // 2. Opening an ordinary Read-mode note claims the exact warm spare, retargets <base href>
  //    to the note's directory, and renders without reloading the shell.
  auto note = openNote(QStringLiteral("pooled-read.md"), "# Pooled Heading\n\nBody text\n");
  Window readWindow(m_services, note, nullptr, ViewWindowMode::Read);
  showWindow(readWindow);
  auto *viewer = readWindow.findChild<MarkdownViewer *>();
  QCOMPARE(viewer, readSpare);
  QTRY_VERIFY_WITH_TIMEOUT(viewer->adapter()->isDocumentReady(), 15000);
  QVERIFY(viewer->isVisible());
  const auto baseResult = evaluate(viewer->page(), QStringLiteral(R"JS(
    ({ baseURI: document.baseURI, sentinel: window.__poolSentinel,
       text: document.getElementById('vx-content').textContent.trim() })
  )JS"))
                              .toMap();
  QCOMPARE(baseResult.value(QStringLiteral("sentinel")).toString(), QStringLiteral("read-warm"));
  QVERIFY2(baseResult.value(QStringLiteral("baseURI"))
               .toString()
               .endsWith(QStringLiteral("/pooled-read.md")),
           qPrintable(baseResult.value(QStringLiteral("baseURI")).toString()));
  QVERIFY(baseResult.value(QStringLiteral("text"))
              .toString()
              .contains(QStringLiteral("Pooled Heading")));

  // 3. EditOnly -> EditPreview: update config first, then warm a compatible spare so
  //    handleEditorConfigChange() claims the warm shell instead of falling back to cold creation.
  auto editNote = openNote(QStringLiteral("pooled-edit.md"), "# Edit Preview\n\nContent\n");
  Window editWindow(m_services, editNote, nullptr, ViewWindowMode::Edit);
  showWindow(editWindow);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditPreview);
  pool->invalidate(true);
  QTRY_VERIFY_WITH_TIMEOUT(pool->isSpareReady(), 15000);
  auto *editSpare = pool->spareForTesting();
  QVERIFY(editSpare);
  QCOMPARE(evaluate(editSpare->page(), QStringLiteral("window.__poolSentinel = 'edit-warm';"))
               .toString(),
           QStringLiteral("edit-warm"));
  editWindow.handleEditorConfigChange();
  auto *previewViewer = editWindow.findChild<MarkdownViewer *>();
  QCOMPARE(previewViewer, editSpare);
  QTRY_VERIFY_WITH_TIMEOUT(previewViewer->adapter()->isDocumentReady(), 15000);
  const auto editResult = evaluate(previewViewer->page(), QStringLiteral(R"JS(
    ({ baseURI: document.baseURI, sentinel: window.__poolSentinel })
  )JS"))
                              .toMap();
  QCOMPARE(editResult.value(QStringLiteral("sentinel")).toString(), QStringLiteral("edit-warm"));
  QVERIFY2(editResult.value(QStringLiteral("baseURI"))
               .toString()
               .endsWith(QStringLiteral("/pooled-edit.md")),
           qPrintable(editResult.value(QStringLiteral("baseURI")).toString()));

  // 4. Encrypted/protected notes NEVER claim from the ordinary pool.
  QTRY_VERIFY_WITH_TIMEOUT(pool->isSpareReady(), 15000);
  auto *protectedCheckSpare = pool->spareForTesting();
  QVERIFY(protectedCheckSpare);
  auto secret = openProtectedNote("# Protected\n");
  Window secretWindow(m_services, secret, nullptr, ViewWindowMode::Read);
  showWindow(secretWindow);
  QCOMPARE(pool->spareForTesting(), protectedCheckSpare);

  // 5. Invalidation cleanly discards the spare; deferred teardown also leaves no crash.
  pool->invalidate(false);
  QVERIFY(!pool->hasSpare());
}

void TestMarkdownViewWindowLazy::firstReadRestoresWarmViewerScrollbars() {
  MarkdownViewerPool pool(m_services);
  m_services.registerService(&pool);
  const auto unregister =
      qScopeGuard([&]() { m_services.registerService<MarkdownViewerPool>(nullptr); });
  const auto note = openNote(QStringLiteral("first-read.md"), longNote());
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  QVERIFY(!window.findChild<MarkdownViewer *>());

  pool.scheduleWarmUp(0);
  QTRY_VERIFY_WITH_TIMEOUT(pool.isSpareReady(), 15000);
  QPointer<MarkdownViewer> spare = pool.spareForTesting();
  QVERIFY(
      evaluate(spare->page(), QStringLiteral("innerWidth === document.documentElement.clientWidth"))
          .toBool());

  window.setMode(ViewWindowMode::Read);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer && viewer == spare);
  QVERIFY(waitForRenderedHeading(viewer, QStringLiteral("Section 35")));
  QVERIFY(viewer->settings()->testAttribute(QWebEngineSettings::ShowScrollBars));
#ifdef Q_OS_WIN
  // Pure uses a non-overlay scrollbar on Windows, where the stale thumb was visible.
  QTRY_VERIFY(
      evaluate(viewer->page(), QStringLiteral("innerWidth > document.documentElement.clientWidth"))
          .toBool());
#endif
  QVERIFY(evaluate(viewer->page(), QStringLiteral("window.scrollTo(0, 200); window.scrollY > 0"))
              .toBool());
}

void TestMarkdownViewWindowLazy::saveAndReadReusesUnchangedDocument() {
  const auto note = openNote(QStringLiteral("save-read.md"),
                             "[^a]: # Footnote\r\n\r\n# Body\r\n\r\n- [ ] Task\r\n\r\nUse[^a]\r\n");
  Window window(m_services, note, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *action = window.findChild<EditReadDiscardAction *>();
  QVERIFY(action);
  action->trigger();
  auto *reader = window.findChild<MarkdownViewer *>();
  QVERIFY(reader && waitForRenderedHeading(reader, QStringLiteral("Body")));
  auto *adapter = reader->adapter();
  const auto generation = adapter->documentGeneration();
  auto *editor = window.findChild<MarkdownEditor *>();
  auto *native = window.findChild<MarkdownRenderController *>();
  QVERIFY(editor && native);
  QSignalSpy renders(native, &MarkdownRenderController::rendered);
  struct ReaderViewport : QObject {
    QSize sizeOnShow;
    bool pageVisible = false;
    bool eventFilter(QObject *p_object, QEvent *p_event) override {
      if (p_event->type() == QEvent::Show) {
        auto *viewer = static_cast<MarkdownViewer *>(p_object);
        sizeOnShow = viewer->size();
        pageVisible = viewer->page()->isVisible();
      }
      return false;
    }
  } viewport;
  reader->installEventFilter(&viewport);
  for (int i = 0; i < 2; ++i) {
    action->trigger();
    QVERIFY2(native->isCurrent(generation), "Entering EditOnly retired a completed document");
    QCOMPARE(window.getMode(), ViewWindowMode::Edit);
    viewport.sizeOnShow = {};
    viewport.pageVisible = false;
    QTRY_VERIFY(!m_buffers->isSaveQueueBusy(note.id()));
    action->trigger();
    QCOMPARE(window.getMode(), ViewWindowMode::Read);
    QVERIFY(!viewport.sizeOnShow.isEmpty());
    QCOMPARE(viewport.sizeOnShow, reader->size());
    QVERIFY(viewport.pageVisible);
    QVERIFY2(native->isCurrent(generation), i ? "Task round trip" : "Clean round trip");
    QCOMPARE(adapter->documentGeneration(), generation);
    const auto provider = window.getOutlineProvider();
    const auto outline = provider->getOutline();
    QVERIFY(outline);
    QCOMPARE(outline->m_headings.size(), 2);
    QCOMPARE(outline->m_headings.first().m_name, QStringLiteral("Body"));
    QSignalSpy jump(adapter, &MarkdownViewerAdapter::anchorScrollRequested);
    emit provider->headingClicked(1);
    QCOMPARE(jump.size(), 1);
    QCOMPARE(jump.first().first().toString(), adapter->getHeadings().last().m_anchor);
    if (i == 0) {
      QVERIFY(evaluate(reader->page(),
                       QStringLiteral(
                           "document.querySelector('.task-list-item-checkbox').click(); true"))
                  .toBool());
      QTRY_VERIFY(editor->getText().contains(QStringLiteral("[x] Task")));
    }
  }
  QCOMPARE(renders.size(), 0);
  action->trigger();
  appendDraft(editor, QStringLiteral("\n# Updated\n"));
  action->trigger();
  QVERIFY(waitForRenderedHeading(reader, QStringLiteral("Updated")));
  QVERIFY(adapter->documentGeneration() != generation);
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(note.id()));
}

void TestMarkdownViewWindowLazy::readFirstTaskToggleThenSourceRevert() {
  const auto note = openNote(QStringLiteral("revert-task.md"), "# Tasks\n\n- [ ] item\n");
  Window window(m_services, note, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer && waitForRenderedHeading(viewer, QStringLiteral("Tasks")));
  QVERIFY(!window.findChild<MarkdownEditor *>());
  const auto generation = viewer->adapter()->documentGeneration();
  const auto checkbox = QStringLiteral("document.querySelector('input[type=checkbox]')");
  evaluate(viewer->page(), checkbox + QStringLiteral(".click()"));
  QTRY_VERIFY(window.getLatestContent().contains(QStringLiteral("[x] item")));
  window.setMode(ViewWindowMode::Edit);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto cursor = editor->document()->find(QStringLiteral("[x]"));
  QVERIFY(!cursor.isNull());
  cursor.insertText(QStringLiteral("[ ]"));
  auto *action = window.findChild<EditReadDiscardAction *>();
  QVERIFY(action);
  action->trigger();
  QCOMPARE(window.getMode(), ViewWindowMode::Read);
  QTRY_VERIFY_WITH_TIMEOUT(viewer->adapter()->documentGeneration() != generation &&
                               viewer->adapter()->isDocumentReady(),
                           15000);
  QVERIFY(evaluate(viewer->page(), checkbox + QStringLiteral(".checked === false")).toBool());
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(note.id()));
}

void TestMarkdownViewWindowLazy::closeFindInEditClearsRetainedReader() {
  const auto note = openNote(QStringLiteral("close-find.md"), "# Reading\n\nFind this phrase\n");
  Window window(m_services, note, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer && waitForRenderedHeading(viewer, QStringLiteral("Reading")));
  const auto generation = viewer->adapter()->documentGeneration();
  const auto matches = QStringLiteral("document.querySelectorAll('.vx-search-match').length");
  window.handleFindNext({QStringLiteral("phrase")}, FindNone);
  QTRY_COMPARE(evaluate(viewer->page(), matches).toInt(), 1);
  window.setMode(ViewWindowMode::Edit);
  window.handleFindAndReplaceWidgetClosed();
  window.setMode(ViewWindowMode::Read);
  QCOMPARE(viewer->adapter()->documentGeneration(), generation);
  QTRY_COMPARE(evaluate(viewer->page(), matches).toInt(), 0);
  QVERIFY(evaluate(viewer->page(), QStringLiteral("document.body.innerText.includes('phrase')"))
              .toBool());
}

void TestMarkdownViewWindowLazy::changedFindInEditDoesNotRestoreOldReaderMatches() {
  const auto note = openNote(QStringLiteral("change-find.md"), "# Reading\n\nalpha beta\n");
  Window window(m_services, note, nullptr, ViewWindowMode::Read);
  showWindow(window);
  auto *viewer = window.findChild<MarkdownViewer *>();
  QVERIFY(viewer && waitForRenderedHeading(viewer, QStringLiteral("Reading")));
  const auto generation = viewer->adapter()->documentGeneration();
  const auto match =
      QStringLiteral("document.querySelector('.vx-search-match')?.textContent || ''");
  window.handleFindNext({QStringLiteral("alpha")}, FindNone);
  QTRY_COMPARE(evaluate(viewer->page(), match).toString(), QStringLiteral("alpha"));
  window.setMode(ViewWindowMode::Edit);
  window.handleFindNext({QStringLiteral("beta")}, FindNone);
  window.setMode(ViewWindowMode::Read);
  QCOMPARE(viewer->adapter()->documentGeneration(), generation);
  QTRY_VERIFY(
      evaluate(viewer->page(), QStringLiteral("!document.querySelector('.vx-search-match')"))
          .toBool());
  window.handleFindNext({QStringLiteral("beta")}, FindNone);
  QTRY_COMPARE(evaluate(viewer->page(), match).toString(), QStringLiteral("beta"));
}

void TestMarkdownViewWindowLazy::editModeFirstOpenAnchorJumpWaitsForHeadings() {
  const auto buffer = openNote(QStringLiteral("edit-first-anchor.md"), longNote());
  QVERIFY(buffer.isValid());

  // Open directly in Edit mode and apply an anchor immediately (before async highlighter
  // headingsChanged has fired), mirroring clicking a link to a newly opened md#anchor file.
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);

  FileOpenSettings settings;
  settings.m_anchor = QStringLiteral("section-20");
  window.applyFileOpenSettings(settings);

  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *textEdit = editor->getTextEdit();
  QVERIFY(textEdit);

  // Once headings are published, the editor must jump to "# Section 20" (not stay at line 0).
  QTRY_VERIFY_WITH_TIMEOUT(
      textEdit->textCursor().block().text().contains(QStringLiteral("Section 20")), 10000);
}

void TestMarkdownViewWindowLazy::sourceImageContextMenuAndCtrlClick() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::NoInplacePreview);
  const QString content = QStringLiteral("[![Dot](dot.png)](https://example.org/)\n");
  const auto buffer = openNote(QStringLiteral("img_ctx.md"), content.toUtf8());
  QVERIFY(buffer.isValid());
  QImage dot(10, 10, QImage::Format_ARGB32);
  dot.fill(Qt::red);
  QVERIFY(dot.save(QDir(buffer.getResourceBasePath()).filePath(QStringLiteral("dot.png")), "PNG"));

  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *textEdit = editor->getTextEdit();
  QSignalSpy highlighted(editor->getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted);
  editor->getHighlighter()->updateHighlight();
  QTRY_VERIFY(!highlighted.isEmpty());
  QTRY_VERIFY(!editor->getHighlighter()->getImageLinks().isEmpty());
  disconnect(editor, &MarkdownEditor::openFileRequested, &window, nullptr);
  disconnect(editor, &MarkdownEditor::imageViewRequested, &window, nullptr);

  QTextCursor cursor(textEdit->document());
  cursor.setPosition(content.indexOf(QStringLiteral("dot.png")) + 2);
  const QPoint point = textEdit->cursorRect(cursor).center();

  auto inspectMenu = [&](QContextMenuEvent::Reason p_reason, const QPoint &p_pos,
                         QStringList &p_texts) {
    p_texts.clear();
    bool inspected = false;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &window, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      driver.stop();
      inspected = true;
      for (auto *action : menu->actions()) {
        if (!action->isSeparator()) {
          p_texts.append(action->text().remove(QLatin1Char('&')));
        }
      }
      menu->close();
    });
    driver.start(10);
    auto *viewport = textEdit->viewport();
    QContextMenuEvent event(p_reason, p_pos, viewport->mapToGlobal(p_pos));
    QCoreApplication::sendEvent(viewport, &event);
    QVERIFY(inspected);
  };

  // Linked image offers both image actions and enclosing link actions at top level.
  QStringList linkedMenu;
  inspectMenu(QContextMenuEvent::Mouse, point, linkedMenu);
  QVERIFY(linkedMenu.contains(QStringLiteral("View Image")));
  QVERIFY(linkedMenu.contains(QStringLiteral("Copy Image")));
  QVERIFY(linkedMenu.contains(QStringLiteral("Copy Image Address")));
  QVERIFY(linkedMenu.contains(QStringLiteral("Resize Image")));
  QVERIFY(linkedMenu.contains(QStringLiteral("Open Link")));
  QVERIFY(linkedMenu.contains(QStringLiteral("Copy Link")));

  // Keyboard context menu uses the caret position instead of event pos.
  textEdit->setTextCursor(cursor);
  QStringList kbMenu;
  inspectMenu(QContextMenuEvent::Keyboard, QPoint(0, 0), kbMenu);
  QVERIFY(kbMenu.contains(QStringLiteral("View Image")));
  QVERIFY(kbMenu.contains(QStringLiteral("Resize Image")));

  // Read-only mode hides Resize Image.
  editor->setReadOnly(true);
  QStringList roMenu;
  inspectMenu(QContextMenuEvent::Mouse, point, roMenu);
  QVERIFY(roMenu.contains(QStringLiteral("View Image")));
  QVERIFY(!roMenu.contains(QStringLiteral("Resize Image")));
  editor->setReadOnly(false);

  // Ctrl+Click on the linked image triggers View Image rather than opening the enclosing link.
  QSignalSpy viewed(editor, &MarkdownEditor::imageViewRequested);
  QSignalSpy opened(editor, &MarkdownEditor::openFileRequested);
  QTest::mouseClick(textEdit->viewport(), Qt::LeftButton, Qt::ControlModifier, point);
  QCOMPARE(viewed.size(), 1);
  QCOMPARE(opened.size(), 0);

  // Ctrl+Click in empty viewport space below a final image block does not trigger View Image.
  editor->setText(QStringLiteral("![Dot](dot.png)"));
  highlighted.clear();
  editor->getHighlighter()->updateHighlight();
  QTRY_VERIFY(!highlighted.isEmpty());
  const QPoint belowDoc(20, textEdit->viewport()->height() - 10);
  QTest::mouseClick(textEdit->viewport(), Qt::LeftButton, Qt::ControlModifier, belowDoc);
  QCOMPARE(viewed.size(), 1);
  QCOMPARE(opened.size(), 0);
}

void TestMarkdownViewWindowLazy::tableCellImageContextMenuAndResize() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::Table);
  const QString content = QStringLiteral("| Col1 | Col2 |\n"
                                         "| --- | --- |\n"
                                         "| before ![Dot](dot.png) after | plain |\n"
                                         "\n"
                                         "<table>\n"
                                         "<tr><td><img src=\"dot.png\" width=\"20\"></td></tr>\n"
                                         "</table>\n");
  const auto buffer = openNote(QStringLiteral("table_img_ctx.md"), content.toUtf8());
  QVERIFY(buffer.isValid());
  QImage dot(10, 10, QImage::Format_ARGB32);
  dot.fill(Qt::red);
  QVERIFY(dot.save(QDir(buffer.getResourceBasePath()).filePath(QStringLiteral("dot.png")), "PNG"));

  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *textEdit = editor->getTextEdit();
  disconnect(editor, &MarkdownEditor::openFileRequested, &window, nullptr);
  disconnect(editor, &MarkdownEditor::imageViewRequested, &window, nullptr);

  QList<vte::VTextEdit *> sheets;
  QTRY_VERIFY_WITH_TIMEOUT(
      [&]() {
        sheets = textEdit->viewport()->findChildren<vte::VTextEdit *>();
        return sheets.size() >= 2;
      }(),
      3000);
  std::sort(sheets.begin(), sheets.end(), [](const vte::VTextEdit *a, const vte::VTextEdit *b) {
    return a->mapTo(a->parentWidget(), QPoint(0, 0)).y() <
           b->mapTo(b->parentWidget(), QPoint(0, 0)).y();
  });
  vte::VTextEdit *mdSheet = sheets.at(0);
  vte::VTextEdit *htmlSheet = sheets.at(1);

  auto pointInSheetText = [](vte::VTextEdit *p_sheet, const QString &p_needle) -> QPoint {
    const QString text = p_sheet->document()->toPlainText();
    const int idx = text.indexOf(p_needle);
    if (idx < 0) {
      return QPoint(-1, -1);
    }
    QTextCursor cur(p_sheet->document());
    cur.setPosition(idx + 2);
    return p_sheet->cursorRect(cur).center();
  };

  auto runSheetMenu = [&](vte::VTextEdit *p_sheet, const QPoint &p_pos,
                          const QString &p_triggerText, QStringList *p_textsOut) {
    if (p_textsOut) {
      p_textsOut->clear();
    }
    bool inspected = false;
    QAction *toTrigger = nullptr;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &window, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      driver.stop();
      inspected = true;
      for (auto *action : menu->actions()) {
        if (!action->isSeparator()) {
          const QString label = action->text().remove(QLatin1Char('&'));
          if (p_textsOut) {
            p_textsOut->append(label);
          }
          if (!p_triggerText.isEmpty() && label == p_triggerText) {
            toTrigger = action;
          }
        }
      }
      if (toTrigger) {
        toTrigger->trigger();
      }
      menu->close();
    });
    driver.start(10);
    QContextMenuEvent ev(QContextMenuEvent::Mouse, p_pos, p_sheet->viewport()->mapToGlobal(p_pos));
    QCoreApplication::sendEvent(p_sheet->viewport(), &ev);
    QVERIFY(inspected);
  };

  const QPoint imgPos = pointInSheetText(mdSheet, QStringLiteral("dot.png"));
  QVERIFY(imgPos.x() >= 0);

  // 1. Image actions appear before Table submenu.
  QStringList actions;
  runSheetMenu(mdSheet, imgPos, QString(), &actions);
  QVERIFY(actions.contains(QStringLiteral("View Image")));
  QVERIFY(actions.contains(QStringLiteral("Copy Image")));
  QVERIFY(actions.contains(QStringLiteral("Copy Image Address")));
  QVERIFY(actions.contains(QStringLiteral("Resize Image")));
  const int viewIdx = actions.indexOf(QStringLiteral("View Image"));
  const int tableIdx = actions.indexOf(QStringLiteral("Table"));
  QVERIFY(viewIdx >= 0);
  QVERIFY(tableIdx > viewIdx);

  // 2. Read-only mode hides Resize Image while keeping View/Copy actions.
  editor->setReadOnly(true);
  QStringList roActions;
  runSheetMenu(mdSheet, imgPos, QString(), &roActions);
  QVERIFY(roActions.contains(QStringLiteral("View Image")));
  QVERIFY(!roActions.contains(QStringLiteral("Resize Image")));
  editor->setReadOnly(false);

  // 3. View Image emits imageViewRequested.
  QSignalSpy viewed(editor, &MarkdownEditor::imageViewRequested);
  runSheetMenu(mdSheet, imgPos, QStringLiteral("View Image"), nullptr);
  QCOMPARE(viewed.size(), 1);
  QVERIFY(viewed.first().first().toString().contains(QStringLiteral("dot.png")));

  // 4. Resize Image updates the cell (preserving surrounding text) and writes back to source.
  {
    bool resizedDialog = false;
    QTimer dialogDriver;
    connect(&dialogDriver, &QTimer::timeout, &window, [&]() {
      auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dlg) {
        return;
      }
      dialogDriver.stop();
      const auto edits = dlg->findChildren<QLineEdit *>();
      if (!edits.isEmpty()) {
        edits.first()->setText(QStringLiteral("64"));
      }
      resizedDialog = true;
      dlg->accept();
    });
    dialogDriver.start(15);
    runSheetMenu(mdSheet, imgPos, QStringLiteral("Resize Image"), nullptr);
    QVERIFY(resizedDialog);
  }
  QTRY_VERIFY_WITH_TIMEOUT(editor->getText().contains(QStringLiteral(
                               "before <img src=\"dot.png\" alt=\"Dot\" width=\"64\"")),
                           3000);
  QVERIFY(editor->getText().contains(QStringLiteral(" after |")));

  // Undo restores original Markdown image inside the table cell.
  mdSheet->setFocus();
  QTest::keyClick(mdSheet, Qt::Key_Z, Qt::ControlModifier);
  QTRY_VERIFY_WITH_TIMEOUT(
      editor->getText().contains(QStringLiteral("before ![Dot](dot.png) after")), 3000);

  // 5. Clearing dimensions on an HTML-only table <img> keeps HTML syntax (no Markdown conversion).
  const QPoint htmlImgPos = pointInSheetText(htmlSheet, QStringLiteral("dot.png"));
  QVERIFY(htmlImgPos.x() >= 0);
  {
    bool clearedDialog = false;
    QTimer dialogDriver;
    connect(&dialogDriver, &QTimer::timeout, &window, [&]() {
      auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dlg) {
        return;
      }
      dialogDriver.stop();
      const auto edits = dlg->findChildren<QLineEdit *>();
      for (auto *edit : edits) {
        edit->clear();
      }
      clearedDialog = true;
      dlg->accept();
    });
    dialogDriver.start(15);
    runSheetMenu(htmlSheet, htmlImgPos, QStringLiteral("Resize Image"), nullptr);
    QVERIFY(clearedDialog);
  }
  QTRY_VERIFY_WITH_TIMEOUT(
      editor->getText().contains(QStringLiteral("<td><img src=\"dot.png\"></td>")), 3000);

  // 6. Protected HTML-only table: Import Image... with default Base64 option replaces <img>
  //    with a valid HTML <img src="data:image/png;base64,..."> tag.
  {
    const auto protectedBuf = openProtectedNote(
        QByteArrayLiteral("<table>\n<tr><td><img src=\"old.png\"></td></tr>\n</table>\n"));
    QVERIFY(protectedBuf.isValid());
    Window pWindow(m_services, protectedBuf, nullptr, ViewWindowMode::Edit);
    showWindow(pWindow);
    auto *pEditor = pWindow.findChild<MarkdownEditor *>();
    QVERIFY(pEditor);
    auto *pTextEdit = pEditor->getTextEdit();

    vte::VTextEdit *pSheet = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(
        [&]() {
          pSheet = pTextEdit->viewport()->findChild<vte::VTextEdit *>();
          return pSheet != nullptr;
        }(),
        3000);

    QImage clipImg(8, 8, QImage::Format_ARGB32);
    clipImg.fill(Qt::blue);
    QApplication::clipboard()->setImage(clipImg);

    const QPoint pImgPos = pointInSheetText(pSheet, QStringLiteral("old.png"));
    QVERIFY(pImgPos.x() >= 0);

    bool importedDialog = false;
    QTimer dialogDriver;
    connect(&dialogDriver, &QTimer::timeout, &pWindow, [&]() {
      auto *dlg = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dlg) {
        return;
      }
      dialogDriver.stop();
      importedDialog = true;
      dlg->accept();
    });
    dialogDriver.start(15);
    runSheetMenu(pSheet, pImgPos, QStringLiteral("Import Image..."), nullptr);
    QVERIFY(importedDialog);
    QTRY_VERIFY_WITH_TIMEOUT(
        pEditor->getText().contains(QStringLiteral("<td><img src=\"data:image/png;base64,")), 3000);
    QVERIFY(!pEditor->getText().contains(QStringLiteral("old.png")));
  }
}

void TestMarkdownViewWindowLazy::copyInPlacePreviewContextMenu() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::CodeBlock |
                                            MarkdownEditorConfig::Math);
  const QString content = QStringLiteral("```mermaid\ngraph TD\nA-->B\n```\n\nbottom\n");
  const auto buffer = openNote(QStringLiteral("copy_preview.md"), content.toUtf8());
  QVERIFY(buffer.isValid());

  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  showWindow(window);
  auto *editor = window.findChild<MarkdownEditor *>();
  QVERIFY(editor);
  auto *textEdit = editor->getTextEdit();
  auto *doc = textEdit->document();

  QSignalSpy highlighted(editor->getHighlighter(), &vte::MarkdownHighlighter::highlightCompleted);
  editor->getHighlighter()->updateHighlight();
  QTRY_VERIFY(!highlighted.isEmpty());

  const auto openBlock = doc->findBlockByNumber(0);
  const auto bodyBlock = doc->findBlockByNumber(1);
  const auto closeBlock = doc->findBlockByNumber(3);
  const auto bottomBlock = doc->findBlockByNumber(5);
  QVERIFY(openBlock.isValid() && bodyBlock.isValid() && closeBlock.isValid() &&
          bottomBlock.isValid());

  // Park caret at bottom and supply a painted code-block preview on the closing fence.
  textEdit->setTextCursor(QTextCursor(bottomBlock));
  QPixmap pix(64, 32);
  pix.fill(Qt::darkGreen);
  auto item = QSharedPointer<vte::PreviewItem>::create();
  item->m_blockNumber = closeBlock.blockNumber();
  item->m_blockPos = closeBlock.position();
  item->m_startPos = closeBlock.position();
  item->m_endPos = closeBlock.position() + qMax(1, closeBlock.length() - 1);
  item->m_padding = 0;
  item->m_isBlockwise = true;
  item->m_name = QStringLiteral("mermaid_copy_test");
  item->m_image = pix;
  editor->getPreviewMgr()->updateCodeBlocks({item});

  auto runMenu = [&](const QPoint &p_pos, const QString &p_trigger, QStringList &p_texts) {
    p_texts.clear();
    bool inspected = false;
    QTimer driver;
    connect(&driver, &QTimer::timeout, &window, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      driver.stop();
      inspected = true;
      QAction *target = nullptr;
      for (auto *action : menu->actions()) {
        if (!action->isSeparator()) {
          const QString label = action->text().remove(QLatin1Char('&'));
          p_texts.append(label);
          if (!p_trigger.isEmpty() && label == p_trigger) {
            target = action;
          }
        }
      }
      if (target) {
        target->trigger();
      }
      menu->close();
    });
    driver.start(10);
    auto *viewport = textEdit->viewport();
    QContextMenuEvent event(QContextMenuEvent::Mouse, p_pos, viewport->mapToGlobal(p_pos));
    QCoreApplication::sendEvent(viewport, &event);
    QVERIFY(inspected);
  };

  auto pointInBlock = [&](const QTextBlock &p_block, int p_offset = 0) {
    QTextCursor c(p_block);
    c.setPosition(p_block.position() + qMin(p_offset, p_block.text().size()));
    return textEdit->cursorRect(c).center();
  };

  const auto copyAction = QStringLiteral("Copy In-Place Preview");

  // Ensure unfolded state first.
  if (!closeBlock.isVisible()) {
    textEdit->setTextCursor(QTextCursor(openBlock));
    QVERIFY(editor->unfoldAtCursor());
    QTRY_VERIFY(closeBlock.isVisible());
  }

  // Unfolded: first block and body do NOT show Copy In-Place Preview.
  QStringList actions;
  runMenu(pointInBlock(openBlock, 2), QString(), actions);
  QVERIFY(!actions.contains(copyAction));
  runMenu(pointInBlock(bodyBlock, 2), QString(), actions);
  QVERIFY(!actions.contains(copyAction));

  // Unfolded: last block shows Copy In-Place Preview and copies pixels.
  QApplication::clipboard()->clear();
  runMenu(pointInBlock(closeBlock, 1), copyAction, actions);
  QVERIFY(actions.contains(copyAction));
  QCOMPARE(QApplication::clipboard()->image().size(), pix.size());

  // Unfolded: clicking on the painted preview region below the last block shows Copy.
  const QRectF closeRect = doc->documentLayout()->blockBoundingRect(closeBlock);
  const QPoint previewPt(qRound(closeRect.left() + 20) - textEdit->horizontalScrollBar()->value(),
                         qRound(closeRect.bottom() - 10) - textEdit->verticalScrollBar()->value());
  QApplication::clipboard()->clear();
  runMenu(previewPt, copyAction, actions);
  QVERIFY(actions.contains(copyAction));
  QCOMPARE(QApplication::clipboard()->image().size(), pix.size());

  // Fold the code block: first block (even past closing fence length) and preview region show Copy.
  textEdit->setTextCursor(QTextCursor(openBlock));
  QVERIFY(editor->foldAtCursor());
  QTRY_VERIFY(!closeBlock.isVisible());
  QApplication::clipboard()->clear();
  runMenu(pointInBlock(openBlock, 8), copyAction, actions);
  QVERIFY(actions.contains(copyAction));
  QCOMPARE(QApplication::clipboard()->image().size(), pix.size());

  const QRectF openRect = doc->documentLayout()->blockBoundingRect(openBlock);
  const QPoint foldedPreviewPt(
      qRound(openRect.left() + 20) - textEdit->horizontalScrollBar()->value(),
      qRound(openRect.bottom() - 10) - textEdit->verticalScrollBar()->value());
  QApplication::clipboard()->clear();
  runMenu(foldedPreviewPt, copyAction, actions);
  QVERIFY(actions.contains(copyAction));
  QCOMPARE(QApplication::clipboard()->image().size(), pix.size());
}

void TestMarkdownViewWindowLazy::previewTogglesPersistAndRestore() {
  markdownConfig().setInplacePreviewSources(MarkdownEditorConfig::ImageLink);
  markdownConfig().setEditViewMode(MarkdownEditorConfig::EditOnly);
  markdownConfig().setInplacePreviewEnabled(true);

  const auto buffer =
      openNote(QStringLiteral("preview_toggles.md"), QByteArray("# Title\n\nBody text.\n"));
  QVERIFY(buffer.isValid());

  auto imagePreviewActive = [](MarkdownEditor *p_editor) {
    QSignalSpy spy(p_editor->getPreviewMgr(), &vte::PreviewMgr::requestUpdateImageLinks);
    p_editor->getPreviewMgr()->refreshPreview();
    return spy.count() > 0;
  };

  {
    Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
    showWindow(window);
    auto *editor = window.findChild<MarkdownEditor *>();
    QVERIFY(editor);
    auto *live = window.findChild<QAction *>(QStringLiteral("markdownLivePreview"));
    auto *inplace = window.findChild<QAction *>(QStringLiteral("markdownInplacePreview"));
    QVERIFY(live && inplace);
    QVERIFY(live->isEnabled());
    QVERIFY(!live->isChecked());
    QVERIFY(inplace->isChecked());
    QVERIFY(imagePreviewActive(editor));

    live->trigger();
    QCOMPARE(markdownConfig().getEditViewMode(), MarkdownEditorConfig::EditPreview);
    QVERIFY(live->isChecked());
    auto *viewer = window.findChild<MarkdownViewer *>();
    QVERIFY(viewer && viewer->isVisible());
    auto *splitter = qobject_cast<QSplitter *>(editor->parentWidget());
    QVERIFY(splitter && splitter->count() >= 2);
    QTRY_VERIFY(splitter->sizes().at(0) > 0 && splitter->sizes().at(1) > 0);

    inplace->trigger();
    QVERIFY(!markdownConfig().getInplacePreviewEnabled());
    QVERIFY(!inplace->isChecked());
    QVERIFY(!imagePreviewActive(editor));
  }

  // A newly opened window restores both persisted preferences and distributes the split panes.
  {
    Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
    showWindow(window);
    auto *editor = window.findChild<MarkdownEditor *>();
    auto *viewer = window.findChild<MarkdownViewer *>();
    auto *live = window.findChild<QAction *>(QStringLiteral("markdownLivePreview"));
    auto *inplace = window.findChild<QAction *>(QStringLiteral("markdownInplacePreview"));
    QVERIFY(editor && viewer && live && inplace);
    QVERIFY(live->isEnabled());
    QVERIFY(live->isChecked());
    QVERIFY(!inplace->isChecked());
    QVERIFY(viewer->isVisible());
    QVERIFY(!imagePreviewActive(editor));

    auto *splitter = qobject_cast<QSplitter *>(editor->parentWidget());
    QVERIFY(splitter && splitter->count() >= 2);
    QTRY_VERIFY(splitter->sizes().at(0) > 0 && splitter->sizes().at(1) > 0);
    const int totalWidth = splitter->sizes().at(0) + splitter->sizes().at(1);
    QVERIFY(qAbs(splitter->sizes().at(0) - splitter->sizes().at(1)) <= totalWidth / 4 + 20);

    // User-adjusted split ratio survives a hide/show cycle.
    const int customLeft = totalWidth / 4;
    const int customRight = totalWidth - customLeft;
    splitter->setSizes({customLeft, customRight});
    QApplication::processEvents();
    const int adjustedLeft = splitter->sizes().at(0);
    const int adjustedRight = splitter->sizes().at(1);
    QVERIFY(adjustedRight > adjustedLeft + totalWidth / 4);
    window.hide();
    showWindow(window);
    QCOMPARE(splitter->sizes().at(0), adjustedLeft);
    QCOMPARE(splitter->sizes().at(1), adjustedRight);

    // Edit -> Read -> config change in Read -> Edit with the same cached editor instance.
    window.setMode(ViewWindowMode::Read);
    QVERIFY(!live->isEnabled());
    markdownConfig().setInplacePreviewEnabled(true);
    window.handleEditorConfigChange();
    QVERIFY(inplace->isChecked());

    window.setMode(ViewWindowMode::Edit);
    QVERIFY(live->isEnabled());
    QCOMPARE(window.findChild<MarkdownEditor *>(), editor);
    QVERIFY(imagePreviewActive(editor));
  }

  // Mounted inside a QTabWidget with the viewer initially hidden during Show (so showEvent()
  // leaves distribution pending), then revealed and resized once: the deferred m_splitter Resize
  // handler distributes 50:50 and preserves a user-adjusted ratio across tab switches.
  {
    QWidget host;
    host.resize(1200, 760);
    QTabWidget tabs(&host);
    tabs.setGeometry(0, 0, 1200, 760);
    QWidget otherTab;
    tabs.addTab(&otherTab, QStringLiteral("Other"));
    auto *window = new Window(m_services, buffer, nullptr, ViewWindowMode::Edit);
    auto *editor = window->findChild<MarkdownEditor *>();
    auto *viewer = window->findChild<MarkdownViewer *>();
    QVERIFY(editor && viewer);
    auto *splitter = qobject_cast<QSplitter *>(editor->parentWidget());
    QVERIFY(splitter && splitter->count() >= 2);
    viewer->hide();
    const int tabIndex = tabs.addTab(window, QStringLiteral("Note"));
    tabs.setCurrentIndex(tabIndex);
    host.show();
    QApplication::processEvents();
    QVERIFY(window->isVisible() && viewer->isHidden());
    QCOMPARE(splitter->sizes().at(1), 0);

    viewer->show();
    splitter->setSizes({200, 900});
    host.resize(1201, 760);
    tabs.setGeometry(0, 0, 1201, 760);
    QCoreApplication::sendPostedEvents(window, QEvent::MetaCall);
    QVERIFY(splitter->sizes().at(0) > 0 && splitter->sizes().at(1) > 0);
    QVERIFY(qAbs(splitter->sizes().at(0) - splitter->sizes().at(1)) <= 20);
    const int totalWidth = splitter->sizes().at(0) + splitter->sizes().at(1);

    const int customLeft = totalWidth / 4;
    const int customRight = totalWidth - customLeft;
    splitter->setSizes({customLeft, customRight});
    QApplication::processEvents();
    const int adjustedLeft = splitter->sizes().at(0);
    const int adjustedRight = splitter->sizes().at(1);
    QVERIFY(adjustedRight > adjustedLeft + totalWidth / 4);

    tabs.setCurrentIndex(0);
    QApplication::processEvents();
    tabs.setCurrentIndex(tabIndex);
    QApplication::processEvents();
    QCOMPARE(splitter->sizes().at(0), adjustedLeft);
    QCOMPARE(splitter->sizes().at(1), adjustedRight);
  }
}

} // namespace tests

int main(int argc, char **argv) {
  QTemporaryDir storage;
  if (!storage.isValid())
    return 1;
  const auto temporaryRoot = storage.path().toLocal8Bit();
  qputenv("TMP", temporaryRoot);
  qputenv("TEMP", temporaryRoot);
  qputenv("TMPDIR", temporaryRoot);
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  WebEngineProfileService::registerProtectedScheme();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  VxPdfSchemeHandler::registerScheme();
#endif
  QApplication app(argc, argv);
  tests::TestMarkdownViewWindowLazy test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_markdownviewwindow_lazy.moc"
