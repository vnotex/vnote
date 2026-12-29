#include <QtTest>

#include "../helpers/test_environment.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMovie>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPdfDocument>
#include <QPdfSelection>
#include <QPointer>
#include <QPrinter>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <QTextTable>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QtConcurrent/QtConcurrentRun>

#include <memory>
#include <utility>

#include <controllers/asciidocrendercontroller.h>
#include <controllers/asciidocresourcecontroller.h>
#include <controllers/asciidocviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hooknames.h>
#include <core/mainconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/commenttypes.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/htmltemplateservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/sessionconfig.h>
#include <gui/services/themeservice.h>
#include <gui/services/vxpdfschemehandler.h>
#include <gui/services/webengineprofileservice.h>
#include <gui/services/webviewservice.h>
#include <vtextedit/typstruntime.h>
#include <vtextedit/vasciidoceditor.h>
#include <vtextedit/vtextedit.h>
#include <vxcore/vxcore.h>
#include <widgets/asciidocviewwindow.h>
#include <widgets/commentprovider.h>
#include <widgets/dialogs/imageinsertdialog.h>
#include <widgets/dialogs/imagesizedialog.h>
#include <widgets/dialogs/selectdialog.h>
#include <widgets/editors/asciidocpreviewhelper.h>
#include <widgets/editors/markdownviewer.h>
#include <widgets/editors/markdownwebjobhost.h>
#include <widgets/editors/rendereddocumentadapter.h>
#include <widgets/editors/rendereddocumentviewer.h>
#include <widgets/editreaddiscardaction.h>
#include <widgets/imageviewer.h>
#include <widgets/outlineprovider.h>

using namespace vnotex;

namespace tests {
namespace {
const QByteArray tableSource("= Inventory\n\n|===\n| Name | Qty\n\n| Apple | 1\n|===\n\nAfter\n");

QByteArray readBytes(const QString &p_path) {
  QFile file(p_path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeBytes(const QString &p_path, const QByteArray &p_bytes) {
  QFile file(p_path);
  return file.open(QIODevice::WriteOnly) && file.write(p_bytes) == p_bytes.size();
}

class Window : public AsciiDocViewWindow {
public:
  using AsciiDocViewWindow::aboutToClose;
  using AsciiDocViewWindow::AsciiDocViewWindow;
  using AsciiDocViewWindow::printDocument;
  using AsciiDocViewWindow::zoom;

  vte::VAsciiDocEditor *editor() const {
    return findChild<vte::VAsciiDocEditor *>(QStringLiteral("asciidocEditor"));
  }

  RenderedDocumentViewer *reader() const {
    return findChild<RenderedDocumentViewer *>(QStringLiteral("asciidocViewer"));
  }

  vte::VTextEdit *sheet() const {
    for (auto *sheet : findChildren<vte::VTextEdit *>(QStringLiteral("asciidocTableSheet"))) {
      if (sheet->isVisible() && !sheet->document()->rootFrame()->childFrames().isEmpty())
        return sheet;
    }
    return nullptr;
  }

  void append(const QString &p_text) {
    auto *edit = editor()->getTextEdit();
    auto cursor = edit->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    cursor.insertText(p_text);
    cursor.endEditBlock();
    edit->setTextCursor(cursor);
  }

  // Wait for the accepted render, not a timer or the page's initial loadFinished.
  bool ready(const QString &p_previousGeneration = {}) const {
    const QPointer<RenderedDocumentViewer> view = reader();
    if (!view)
      return false;
    auto *adapter = view->adapter();
    QSignalSpy finished(adapter, &RenderedDocumentAdapter::workFinished);
    const auto current = [&] {
      return view && adapter->isDocumentReady() &&
             adapter->documentGeneration() != p_previousGeneration;
    };
    if (current() || (finished.wait(30000) && current())) {
      return true;
    }
    if (view) {
      qWarning() << "Unfinished reader workers"
                 << evaluate(QStringLiteral("JSON.stringify([...window.vxcore.ongoingWorkers])"));
    }
    return false;
  }

  QVariant evaluate(const QString &p_script) const {
    struct Result {
      bool done = false;
      QVariant value;
    };
    const auto result = std::make_shared<Result>();
    reader()->page()->runJavaScript(p_script, [result](const QVariant &value) {
      result->value = value;
      result->done = true;
    });
    return QTest::qWaitFor([result] { return result->done; }, 10000) ? result->value : QVariant();
  }
};

// Handle the real synchronous dialog even if it is entered from a nested event loop.
// An unexpected dialog is rejected instead of hanging the test runner.
class ModalAnswer : public QObject {
public:
  explicit ModalAnswer(QMessageBox::StandardButton p_button) : m_button(p_button) {
    qApp->installEventFilter(this);
  }
  ~ModalAnswer() override { qApp->removeEventFilter(this); }
  bool answered = false;

protected:
  bool eventFilter(QObject *p_object, QEvent *p_event) override {
    auto *dialog = qobject_cast<QDialog *>(p_object);
    if (p_event->type() != QEvent::Show || !dialog || !dialog->isModal())
      return false;
    QTimer::singleShot(0, this, [this, dialog = QPointer<QDialog>(dialog)] {
      if (!dialog || !dialog->isVisible())
        return;
      if (!answered) {
        if (auto *box = qobject_cast<QMessageBox *>(dialog.data())) {
          if (auto *button = box->button(m_button)) {
            answered = true;
            button->click();
            return;
          }
        }
      }
      QTest::qFail("Unexpected modal dialog", __FILE__, __LINE__);
      dialog->reject();
    });
    return false;
  }

private:
  QMessageBox::StandardButton m_button;
};

// Occupy the shared pool before queuing real native work. Release and restore it on assertion
// failures too; no assumptions about how long a parser or renderer normally takes.
class PoolGate {
public:
  PoolGate() : m_maximum(QThreadPool::globalInstance()->maxThreadCount()) {
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    m_worker = QtConcurrent::run([this] {
      m_started.release();
      m_release.acquire();
    });
  }
  ~PoolGate() {
    release();
    m_worker.waitForFinished();
    QThreadPool::globalInstance()->setMaxThreadCount(m_maximum);
  }
  bool started() { return m_started.tryAcquire(1, 10000); }
  void release() { m_release.release(); }

private:
  int m_maximum;
  QSemaphore m_started;
  QSemaphore m_release;
  QFuture<void> m_worker;
};

QTextCursor appleCell(vte::VTextEdit *p_sheet) {
  auto *table =
      qobject_cast<QTextTable *>(p_sheet->document()->rootFrame()->childFrames().value(0));
  if (!table || table->rows() < 2)
    return {};
  const auto cell = table->cellAt(1, 0);
  auto cursor = cell.firstCursorPosition();
  cursor.setPosition(cell.lastPosition(), QTextCursor::KeepAnchor);
  return cursor;
}

QStringList useEditorMenu(vte::VTextEdit *p_edit, const QPoint &p_point,
                          const QString &p_choose = {}, bool p_keyboard = false,
                          const std::function<void(const QMenu &)> &p_inspect = {}) {
  QStringList items;
  QTimer driver;
  QObject::connect(&driver, &QTimer::timeout, &driver, [&] {
    QPointer<QMenu> menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    driver.stop();
    if (p_inspect) {
      p_inspect(*menu);
    }
    QAction *choice = nullptr;
    for (auto *action : menu->actions()) {
      if (!action->isEnabled() || action->isSeparator()) {
        continue;
      }
      const auto name = action->text().section(u'\t', 0, 0).remove(u'&');
      items.append(name);
      if (name == p_choose) {
        choice = action;
      }
    }
    if (choice) {
      choice->trigger();
    }
    if (menu) {
      menu->close();
    }
  });
  driver.start(10);
  auto *viewport = p_edit->viewport();
  QContextMenuEvent event(p_keyboard ? QContextMenuEvent::Keyboard : QContextMenuEvent::Mouse,
                          p_keyboard ? QPoint(-1, -1) : p_point, viewport->mapToGlobal(p_point));
  QApplication::sendEvent(viewport, &event);
  return items;
}
} // namespace

class TestAsciiDocViewWindow : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void init();
  void cleanup();
  void cleanupTestCase();
  void directReadAndNavigation();
  void readerMenu();
  void sourceRoundTrip_data();
  void sourceRoundTrip();
  void reinterpretSourceEncoding();
  void splitPreviewAndExplicitActions();
  void concealmentPresets();
  void formattingAndFind();
  void sourceMenu();
  void imageMenu();
  void imageSizeEdits();
  void themeReusesNativeTree();
  void staleRenderAndRetiredWindow();
  void pendingTable_data();
  void pendingTable();
  void cancelAndComposition();
  void writerHandoff();
  void rejectedTableEdit();
  void nativeFoldingAndPreviewIdentity();
  void waveDromInPlace();
  void plantUmlWebService();
  void unsupportedTable();
  void insertImages_data();
  void insertImages();
  void dropAttachment();
  void rejectNonlocalImageDirectory();
  void restrictedReaderAndImages();
  void bundledRenderers();
  void printCurrentSurface_data();
  void printCurrentSurface();
  void highlightsInEditorAndReader();

private:
  Buffer2 openNote(const QByteArray &p_source, const QString &p_name = QStringLiteral("test.adoc"));
  void expose(Window &p_window);
  void selectCell(Window &p_window);
  QString path(const QString &p_name) const {
    return m_notebooks->buildAbsolutePath(m_notebook, p_name);
  }

  QTemporaryDir m_directory;
  QStringList m_searchPaths;
  VxCoreContextHandle m_context = nullptr;
  vte::TypstRuntime m_typst;
  ServiceLocator m_services;
  std::unique_ptr<ConfigCoreService> m_configCore;
  std::unique_ptr<ConfigMgr2> m_config;
  std::unique_ptr<FileTypeCoreService> m_fileTypes;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookIoGate> m_gate;
  std::unique_ptr<SyncWorkQueueManager> m_queues;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<CommentService> m_comments;
  std::unique_ptr<ThemeService> m_theme;
  std::unique_ptr<HtmlTemplateService> m_templates;
  std::unique_ptr<WebEngineProfileService> m_profiles;
  std::unique_ptr<WebViewService> m_web;
  QJsonObject m_originalConfig;
  QString m_notebook;
};

void TestAsciiDocViewWindow::initTestCase() {
  QVERIFY(m_directory.isValid());
  vxcore_set_test_mode(1);
  m_searchPaths = QDir::searchPaths(QStringLiteral("app"));
  const auto rcc = QStringLiteral(VNOTE_TEST_EXTRA_RCC);
  QVERIFY2(QFileInfo::exists(rcc), qPrintable(rcc));
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_configCore = std::make_unique<ConfigCoreService>(m_context);
  m_config = std::make_unique<ConfigMgr2>(m_configCore.get());
  m_config->init();
  TestEnvironment{}.apply(*m_config);
  QDir::setSearchPaths(QStringLiteral("app"), {QFileInfo(rcc).absolutePath()});
  m_config->initAfterQtAppStarted();
  QVERIFY(m_config->extraDataCopyFailures().isEmpty());
  m_originalConfig = m_config->getConfig().toJson();
  m_fileTypes = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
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
  m_services.registerService(&m_typst);
  m_services.registerService(m_configCore.get());
  m_services.registerService(m_config.get());
  m_services.registerService(m_fileTypes.get());
  m_services.registerService(m_hooks.get());
  m_services.registerService(m_gate.get());
  m_services.registerService(m_queues.get());
  m_services.registerService(m_notebooks.get());
  m_services.registerService(m_buffers.get());
  m_services.registerService(m_comments.get());
}

void TestAsciiDocViewWindow::init() {
  m_buffers->setAutoSavePolicy(AutoSavePolicy::None);
  auto &config = m_config->getEditorConfig();
  config.setAsciiDocLivePreviewEnabled(false);
  config.setAsciiDocInplacePreviewEnabled(true);
  config.setAsciiDocConcealmentMode(MarkdownEditorConfig::ConcealmentMode::None);
  // Fixtures must never submit diagrams to the public service.
  config.getMarkdownEditorConfig().setWebPlantUml(false);
  config.getMarkdownEditorConfig().setMathRenderer(QStringLiteral("katex"));
  config.getMarkdownEditorConfig().setWebGraphviz(true);
  config.getMarkdownEditorConfig().setProtectFromXss(false);
  m_config->getSessionConfig().setAsciiDocZoomFactor(1.0);
  ThemeServiceConfig theme;
  theme.themeName = QStringLiteral("pure");
  theme.locale = QStringLiteral("en_US");
  theme.appDataPath = QStringLiteral(VNOTE_SRC_DIR "/data/extra");
  m_theme = std::make_unique<ThemeService>(theme);
  m_templates = std::make_unique<HtmlTemplateService>(m_config.get());
  m_profiles = std::make_unique<WebEngineProfileService>(
      m_directory.filePath(QStringLiteral("profile")), m_config.get(), m_templates.get());
  m_services.registerService(m_theme.get());
  m_services.registerService(m_templates.get());
  m_services.registerService(m_profiles.get());
  m_web = std::make_unique<WebViewService>(m_services, m_profiles->profile(),
                                           MarkdownWebJobHost::createSharedRuntime(m_services));
  m_services.registerService(m_web.get());
  connect(m_theme.get(), &ThemeService::themeAboutToChange, m_web.get(),
          &WebViewService::invalidate);
  const auto root = m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
  m_notebook = m_notebooks->createNotebook(root, QStringLiteral("{\"name\":\"AsciiDoc\"}"),
                                           NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
}

void TestAsciiDocViewWindow::cleanup() {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  m_web.reset();
  m_profiles.reset();
  m_templates.reset();
  m_theme.reset();
  if (m_notebooks && !m_notebook.isEmpty())
    m_notebooks->closeNotebook(m_notebook);
  m_notebook.clear();
  m_config->updateMainConfig(m_originalConfig);
}

void TestAsciiDocViewWindow::cleanupTestCase() {
  m_typst.shutdown();
  m_buffers.reset();
  m_comments.reset();
  m_notebooks.reset();
  m_queues.reset();
  m_gate.reset();
  m_hooks.reset();
  m_fileTypes.reset();
  m_config.reset();
  m_configCore.reset();
  if (m_context)
    vxcore_context_destroy(m_context);
  QDir::setSearchPaths(QStringLiteral("app"), m_searchPaths);
}

Buffer2 TestAsciiDocViewWindow::openNote(const QByteArray &p_source, const QString &p_name) {
  if (m_notebooks->createFile(m_notebook, QString(), p_name).isEmpty() ||
      !writeBytes(path(p_name), p_source))
    return {};
  return m_buffers->openBuffer({m_notebook, p_name});
}

void TestAsciiDocViewWindow::expose(Window &p_window) {
  p_window.resize(1080, 800);
  p_window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&p_window));
  p_window.activateWindow();
  QApplication::setActiveWindow(&p_window);
  if (p_window.editor() && p_window.editor()->isVisible()) {
    auto *edit = p_window.editor()->getTextEdit();
    edit->setFocus();
    QTRY_VERIFY(edit->hasFocus());
    QTRY_VERIFY(m_buffers->isActiveWriter(p_window.getBuffer().id(),
                                          reinterpret_cast<quintptr>(&p_window)));
  }
}

void TestAsciiDocViewWindow::selectCell(Window &p_window) {
  QTRY_VERIFY(p_window.sheet() && !p_window.sheet()->isReadOnly());
  auto *sheet = p_window.sheet();
  sheet->setFocus();
  QTRY_VERIFY(sheet->hasFocus());
  const auto cursor = appleCell(sheet);
  QCOMPARE(cursor.selectedText(), QStringLiteral("Apple"));
  sheet->setTextCursor(cursor);
}

void TestAsciiDocViewWindow::readerMenu() {
  const auto buffer =
      openNote("= Reader\n:imagesdir: pics\n\nSelected *words* and link:other.adoc[other] "
               "then link:last.adoc[last].\n\n"
               "image::sample.png[Sample]\n\n[source,cpp]\n----\n"
               "one\ntwo\nthree\nfour\nfive\nsix\n----\n");
  QVERIFY(buffer.isValid());
  QVERIFY(QDir().mkpath(path(QStringLiteral("pics"))));
  QImage image(45, 24, QImage::Format_RGB32);
  image.fill(Qt::red);
  QVERIFY(image.save(path(QStringLiteral("pics/sample.png"))));
  Window window(m_services, buffer);
  expose(window);
  QVERIFY(window.ready());
  auto *reader = window.reader();
  reader->setFocus();
  auto *clipboard = QApplication::clipboard();
  const auto invoke = [&](const QString &p_selector, const QString &p_command,
                          bool p_select = false) {
    const auto coords = window
                            .evaluate(QStringLiteral(R"JS((() => {
      const element = document.querySelector('#vx-content %1');
      if (!element) return null;
      const selection = getSelection();
      selection.removeAllRanges();
      if (%2) selection.selectAllChildren(element);
      const r = element.getBoundingClientRect();
      // Cocoa selects the word under a right-click. Hit blank space past the short lines.
      if (!%2 && element.matches('p, pre')) {
        // The reader's right edge can be beyond the offscreen or hosted desktop.
        const text = document.createRange();
        text.selectNodeContents(element.querySelector('code') || element);
        const x = text.getBoundingClientRect().right + 12, y = r.top + Math.min(15, r.height / 2);
        return element.contains(document.elementFromPoint(x, y)) ? [x, y] : null;
      }
      return [r.left + Math.min(12,r.width / 2), r.top + Math.min(15,r.height / 2)];
    })())JS")
                                          .arg(p_selector, p_select ? QStringLiteral("true")
                                                                    : QStringLiteral("false")))
                            .toList();
    QCOMPARE(coords.size(), 2);
    QTRY_COMPARE(reader->hasSelection(), p_select);
    const auto global = reader->mapToGlobal(QPointF(coords[0].toDouble() * reader->zoomFactor(),
                                                    coords[1].toDouble() * reader->zoomFactor())
                                                .toPoint());
    auto *receiver = QApplication::widgetAt(global);
    QVERIFY(receiver && (receiver == reader || reader->isAncestorOf(receiver)));
    QTest::mouseClick(receiver, Qt::RightButton, Qt::NoModifier, receiver->mapFromGlobal(global));
    QPointer<QMenu> menu;
    const auto close = qScopeGuard([&] {
      if (menu)
        menu->close();
    });
    QTRY_VERIFY((menu = qobject_cast<QMenu *>(QApplication::activePopupWidget())));
    const auto find = [](QMenu *p_menu, const QString &p_text) -> QAction * {
      for (auto *item : p_menu->actions()) {
        if (item->isVisible() && item->isEnabled() &&
            item->text().section(u'\t', 0, 0).remove(u'&') == p_text)
          return item;
      }
      return nullptr;
    };
    const auto label = p_select ? QStringLiteral("Cross Copy") : p_command;
    QTRY_VERIFY(menu && find(menu, label));
    const bool plain =
        !p_select && p_selector != QStringLiteral("img") && p_selector != QStringLiteral("p a");
    // A native context click on link text can select the link on macOS.
    if (plain || p_select)
      QCOMPARE(reader->hasSelection(), p_select);
    QCOMPARE(bool(find(menu, QStringLiteral("Edit"))), plain);
    QCOMPARE(bool(find(menu, QStringLiteral("Export"))), plain);
    auto *action = find(menu, label);
    if (p_select) {
      auto *sub = action->menu();
      QVERIFY(sub && find(sub, p_command));
      sub->popup(menu->mapToGlobal(menu->actionGeometry(action).topRight()));
      QTRY_VERIFY(sub->isVisible());
      QTest::mouseClick(sub, Qt::LeftButton, Qt::NoModifier,
                        sub->actionGeometry(find(sub, p_command)).center());
    } else {
      QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                        menu->actionGeometry(action).center());
    }
  };
  QSignalSpy exported(reader, &RenderedDocumentViewer::exportRequested);
  invoke(QStringLiteral("p"), QStringLiteral("Export"));
  QCOMPARE(exported.size(), 1);
  invoke(QStringLiteral("p a"), QStringLiteral("Copy Link"));
  QCOMPARE(clipboard->text(), QStringLiteral("other.adoc"));
  invoke(QStringLiteral("p"), QStringLiteral("Raw HTML"), true);
  QTRY_VERIFY(clipboard->mimeData() && clipboard->mimeData()->hasHtml());
  const auto html = clipboard->mimeData()->html();
  QVERIFY2(html.contains(QStringLiteral("<strong>words</strong>")), qPrintable(html));
  QVERIFY(html.contains(QStringLiteral("href=\"other.adoc\">other</a>")));
  QVERIFY(html.contains(QStringLiteral("href=\"last.adoc\">last</a>")));
  QVERIFY(!html.contains(QStringLiteral("vxnote:")) &&
          !html.contains(QStringLiteral("data-source")));
  invoke(QStringLiteral("img"), QStringLiteral("Copy Image Address"));
  QCOMPARE(clipboard->text(), QStringLiteral("pics/sample.png"));
  invoke(QStringLiteral("img"), QStringLiteral("View Image"));
  QTRY_VERIFY(window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  QPointer<ImageViewer> readerOverlay =
      window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer"));
  QVERIFY(readerOverlay && readerOverlay->isVisible());
  QTRY_VERIFY(readerOverlay->getCamera().has_value());
  QTest::keyClick(readerOverlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!readerOverlay);
  // Strict AsciiDoc reader rejects raw SVG data URLs on the bridge, while double-clicking
  // an SVG diagram rasterizes it to a passive PNG for the native overlay.
  auto *adocViewer = window.findChild<RenderedDocumentViewer *>();
  QVERIFY(adocViewer);
  adocViewer->adapter()->openImageView(
      adocViewer->adapter()->documentGeneration(),
      QStringLiteral("data:image/svg+xml;charset=utf-8,%3Csvg%20xmlns%3D%22http%3A%2F%2Fwww.w3.org"
                     "%2F2000%2Fsvg%22%20width%3D%2216%22%20height%3D%2216%22%2F%3E"));
  QVERIFY(!window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  // Passive SVG bytes mislabeled with a PNG MIME header must also be rejected.
  const QByteArray passiveSvgBytes =
      QByteArrayLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"16\" height=\"16\">"
                        "<rect width=\"16\" height=\"16\" fill=\"red\"/></svg>");
  adocViewer->adapter()->openImageView(adocViewer->adapter()->documentGeneration(),
                                       QStringLiteral("data:image/png;base64,%1")
                                           .arg(QString::fromLatin1(passiveSvgBytes.toBase64())));
  QVERIFY(!window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  window.evaluate(QStringLiteral(
      "(() => {"
      "  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');"
      "  svg.setAttribute('width', '64'); svg.setAttribute('height', '32');"
      "  const rect = document.createElementNS('http://www.w3.org/2000/svg', 'rect');"
      "  rect.setAttribute('width', '64'); rect.setAttribute('height', '32');"
      "  rect.setAttribute('fill', '#cc0000'); svg.appendChild(rect);"
      "  document.body.appendChild(svg);"
      "  window.vxImageViewer.setupSVGToView(svg);"
      "  svg.dispatchEvent(new MouseEvent('dblclick', {bubbles: true}));"
      "  return true;"
      "})()"));
  QTRY_VERIFY(window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  QPointer<ImageViewer> svgOverlay =
      window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer"));
  QVERIFY(svgOverlay && svgOverlay->isVisible());
  QTRY_VERIFY(svgOverlay->getCamera().has_value());
  QTest::keyClick(svgOverlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!svgOverlay);
  const auto height = [&] {
    return window
        .evaluate(QStringLiteral("document.querySelector('.listingblock pre').clientHeight"))
        .toInt();
  };
  const int expanded = height();
  invoke(QStringLiteral(".listingblock pre"), QStringLiteral("Collapse"));
  QTRY_VERIFY(height() > 0 && height() < expanded);
  QVERIFY(window
              .evaluate(QStringLiteral(
                  "!vxcore.getWorker('document').snapshot().html.includes('data-vx-collapsed')"))
              .toBool());
  invoke(QStringLiteral(".listingblock pre"), QStringLiteral("Expand"));
  QTRY_COMPARE(height(), expanded);
  QVERIFY(!window.editor());
  invoke(QStringLiteral("p"), QStringLiteral("Edit"));
  QTRY_COMPARE(window.getMode(), ViewWindowMode::Edit);
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::directReadAndNavigation() {
  const auto source = QStringLiteral("= Guide\n\nSee <<jump,Jump>>.\n\n") +
                      QStringLiteral("Before.\n\n").repeated(55) +
                      QStringLiteral("[[jump]]\n== Section\n\n=== Nested\n\n"
                                     "|===\n| First | Second\n| Needle | Value\n|===\n\n") +
                      QStringLiteral("After.\n\n").repeated(55);
  const auto buffer = openNote(source.toUtf8());
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer);
  expose(window);
  QVERIFY(window.ready());
  QCOMPARE(window.getMode(), ViewWindowMode::Read);
  QVERIFY(!window.findChild<vte::VAsciiDocEditor *>());
  QVERIFY(!window.findChild<MarkdownViewer *>());
  const auto provider = window.getOutlineProvider();
  QVERIFY(provider && provider->getOutline());
  const auto outline = provider->getOutline();
  QVERIFY(!outline->m_reorderSupported && !provider->getAutoSectionNumberAllowed());
  QCOMPARE(outline->m_headings.size(), 3);
  QCOMPARE(outline->m_headings[0].m_name, QStringLiteral("Guide"));
  QCOMPARE(outline->m_headings[1].m_name, QStringLiteral("Section"));
  QCOMPARE(outline->m_headings[2].m_name, QStringLiteral("Nested"));
  for (int i = 0; i < 3; ++i)
    QCOMPARE(outline->m_headings[i].m_level, i + 1);
  const auto link = window
                        .evaluate(QStringLiteral(R"JS((() => {
    const heading = document.getElementById('jump');
    const cell = [...document.querySelectorAll('td')].find(c => c.textContent.includes('Needle'));
    const link = [...document.links].find(a => a.textContent === 'Jump');
    if (!document.querySelector('h1#_doctitle') || !heading || !cell || !link) return null;
    if (heading.dataset.sourceLine !== '115' || cell.dataset.sourceLine !== '121' ||
        cell.dataset.sourceLineEnd !== '121') return null;
    const r = link.getBoundingClientRect();
    return [r.x + r.width / 2, r.y + r.height / 2];
  })())JS"))
                        .toList();
  QCOMPARE(link.size(), 2);
  // Strict document links only accept trusted browser events, not scripted clicks.
  auto *surface = window.reader()->focusProxy();
  QVERIFY(surface);
  const QPoint point(qRound(link[0].toDouble()), qRound(link[1].toDouble()));
  QVERIFY(surface->rect().contains(point));
  QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, point);
  QTRY_COMPARE(window.reader()->adapter()->currentHeadingAnchor(), QStringLiteral("jump"));
  QTRY_COMPARE(provider->getCurrentHeadingIndex(), 1);
  QVERIFY(window.activateOutlineHeading(2));
  QTRY_COMPARE(provider->getCurrentHeadingIndex(), 2);
  QVERIFY(!window.activateOutlineHeading(-1));
  const int needle = int(source.indexOf(QStringLiteral("Needle")));
  QVERIFY(window.navigateToSourcePosition({needle, needle + 6}));
  QTRY_VERIFY(window
                  .evaluate(QStringLiteral(R"JS((() => {
    const cell = [...document.querySelectorAll('td')].find(c => c.textContent.includes('Needle'));
    const r = cell.getBoundingClientRect(); return r.top >= -1 && r.bottom < innerHeight;
  })())JS"))
                  .toBool());
  QTRY_VERIFY(window.capturePersistentViewStates().contains(QStringLiteral("asciidoc.read")));
  QVERIFY(!window.capturePersistentViewStates().contains(QStringLiteral("asciidoc.edit")));
  window.zoom(true);
  QTRY_VERIFY(m_config->getSessionConfig().getAsciiDocZoomFactor() > 1.0);
  QVERIFY(!window.editor());
  window.setMode(ViewWindowMode::Edit);
  auto *editor = window.editor();
  QVERIFY(editor);
  window.setInplacePreviewEnabled(false);
  QVERIFY(window.navigateToSourcePosition({needle, needle + 6}));
  QCOMPARE(editor->getTextEdit()->textCursor().selectedText(), QStringLiteral("Needle"));
  QVERIFY(window.capturePersistentViewStates().contains(QStringLiteral("asciidoc.edit")));
  QTRY_VERIFY(editor->currentDocument());
  const int target = editor->currentDocument()->targetPosition(QStringLiteral("jump"));
  QVERIFY(target >= 0);
  QVERIFY(editor->activateReferenceAt(int(source.indexOf(QStringLiteral("<<jump"))) + 2));
  QCOMPARE(editor->getTextEdit()->textCursor().position(), target);
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::reinterpretSourceEncoding() {
  const QByteArray bytes("= Caf\xe9\n");
  const auto buffer = openNote(bytes);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  QString hookEncoding;
  const auto after = m_hooks->addAction<BufferEvent>(
      HookNames::FileAfterReload, [&](HookContext &, const BufferEvent &p_event) {
        if (p_event.bufferId == buffer.id())
          hookEncoding = buffer.encoding();
      });
  const auto removeAfter = qScopeGuard([&] { m_hooks->removeAction(after); });
  const auto latin = QStringLiteral("ISO-8859-1");
  window.reinterpretWithEncoding(latin);
  QCOMPARE(hookEncoding, latin);
  QCOMPARE(window.getLatestContent(), QString::fromLatin1(bytes));
  const auto before = m_hooks->addAction<BufferEvent>(
      HookNames::FileBeforeReload,
      [](HookContext &p_context, const BufferEvent &) { p_context.cancel(); });
  const auto removeBefore = qScopeGuard([&] { m_hooks->removeAction(before); });
  window.reinterpretWithEncoding(QStringLiteral("UTF-8"));
  QCOMPARE(buffer.encoding(), latin);
  QCOMPARE(window.getLatestContent(), QString::fromLatin1(bytes));
  QCOMPARE(readBytes(buffer.resolvedPath()), bytes);
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::sourceRoundTrip_data() {
  QTest::addColumn<QByteArray>("bytes");
  QTest::newRow("empty") << QByteArray("");
  QTest::newRow("unicode-nbsp") << QStringLiteral("= \u4e2d\u6587\n\nA\u00a0B \U0001f680").toUtf8();
  QTest::newRow("bom-crlf") << QStringLiteral("\ufeff= Title\r\n\r\nA\u00a0B\r\n").toUtf8();
}

void TestAsciiDocViewWindow::sourceRoundTrip() {
  QFETCH(QByteArray, bytes);
  const auto buffer = openNote(bytes);
  QVERIFY(buffer.isValid());
  QString canonical = QString::fromUtf8(bytes);
  canonical.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  Window window(m_services, buffer);
  expose(window);
  QVERIFY(window.ready());
  QVERIFY(!window.editor());
  window.setMode(ViewWindowMode::Edit);
  auto *editor = window.editor();
  QVERIFY(editor && window.isEncodingSupported());
  QTRY_VERIFY(editor->currentDocument());
  QCOMPARE(editor->currentDocument()->source(), canonical);
  QVERIFY(!window.isModified());
  QVERIFY(window.save());
  QCOMPARE(readBytes(buffer.resolvedPath()), bytes);
  window.append(QStringLiteral("\n\nNew draft"));
  QVERIFY(window.isModified());
  window.setMode(ViewWindowMode::Read);
  QVERIFY(window.ready());
  QVERIFY(
      window.evaluate(QStringLiteral("document.body.innerText.includes('New draft')")).toBool());
  QCOMPARE(readBytes(buffer.resolvedPath()), bytes);
  const auto generation = window.reader()->adapter()->documentGeneration();
  window.setMode(ViewWindowMode::Edit);
  QCOMPARE(window.editor(), editor);
  editor->getTextEdit()->undo();
  QTRY_VERIFY(editor->currentDocument());
  QCOMPARE(editor->currentDocument()->source(), canonical);
  window.setMode(ViewWindowMode::Read);
  QVERIFY(window.ready(generation));
  QVERIFY(
      window.evaluate(QStringLiteral("!document.body.innerText.includes('New draft')")).toBool());
  QCOMPARE(readBytes(buffer.resolvedPath()), bytes);
}

void TestAsciiDocViewWindow::concealmentPresets() {
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  const auto buffer = openNote("**bold** text\n");
  const auto other = openNote("**second** text\n", QStringLiteral("other.adoc"));
  QVERIFY(buffer.isValid() && other.isValid());
  Window first(m_services, buffer, nullptr, ViewWindowMode::Edit);
  Window second(m_services, other, nullptr, ViewWindowMode::Edit);
  expose(first);
  expose(second);
  QTRY_VERIFY(first.editor()->currentDocument() && second.editor()->currentDocument());
  auto *menu = first.findChild<QAction *>(QStringLiteral("concealmentAction"));
  QVERIFY(menu && menu->isVisible() && menu->menu());
  const auto actions = menu->menu()->actions();
  QCOMPARE(actions.size(), 4);
  QVERIFY(actions[0]->isChecked());
  const auto &settings = m_config->getEditorConfig();
  const auto markdown = settings.getMarkdownEditorConfig().getConcealmentMode();
  const auto confirmed = m_config->getSessionConfig().getHasConfirmedMarkdownEditorConcealment();
  auto *edit = first.editor()->getTextEdit();
  auto *otherEdit = second.editor()->getTextEdit();
  QVERIFY(!first.isModified());
  QVERIFY(!second.isModified());
  otherEdit->moveCursor(QTextCursor::End);
  QInputMethodEvent composing(QStringLiteral("cha"), {});
  QApplication::sendEvent(otherEdit, &composing);
  QVERIFY(second.editor()->hasPendingEdits());
  int index = 0;
  for (auto mode : {Mode::None, Mode::Passive, Mode::Moderate, Mode::Aggressive}) {
    actions[index]->trigger();
    QCOMPARE(settings.getAsciiDocConcealmentMode(), mode);
    for (int i = 0; i < actions.size(); ++i) {
      QCOMPARE(actions[i]->isChecked(), i == index);
    }
    QCOMPARE(edit->isCursorProjectionEnabled(), mode == Mode::Aggressive);
    second.handleEditorConfigChange();
    QVERIFY(!otherEdit->isCursorProjectionEnabled());
    ++index;
  }
  QCOMPARE(settings.getMarkdownEditorConfig().getConcealmentMode(), markdown);
  QCOMPARE(m_config->getSessionConfig().getHasConfirmedMarkdownEditorConcealment(), confirmed);
  QInputMethodEvent commit;
  commit.setCommitString(QStringLiteral("\u8336"));
  QApplication::sendEvent(otherEdit, &commit);
  QTRY_VERIFY(otherEdit->isCursorProjectionEnabled());
  QVERIFY(!first.isModified());
  QVERIFY(second.isModified());
  QCOMPARE(otherEdit->toPlainText(), QStringLiteral("**second** text\n\u8336"));
  otherEdit->undo();
  QCOMPARE(otherEdit->toPlainText(), QStringLiteral("**second** text\n"));
  QTRY_VERIFY(second.editor()->currentDocument());
  // The projection edit is synchronous. Its applying/settled signals coalesce,
  // but a configuration change observed during the write still needs a wake-up.
  bool deferred = false;
  connect(
      otherEdit, &vte::VTextEdit::contentsChanged, &second,
      [&]() {
        deferred = second.editor()->hasPendingEdits();
        m_config->getEditorConfig().setAsciiDocConcealmentMode(Mode::Passive);
        second.handleEditorConfigChange();
      },
      Qt::SingleShotConnection);
  QTextCursor replacement(otherEdit->document());
  replacement.setPosition(2);
  replacement.setPosition(3, QTextCursor::KeepAnchor);
  QVERIFY(otherEdit->replaceTextInProjection(replacement, QStringLiteral("S")));
  QVERIFY(deferred);
  QTRY_VERIFY(!otherEdit->isCursorProjectionEnabled());
  QCOMPARE(otherEdit->toPlainText(), QStringLiteral("**Second** text\n"));
  QVERIFY(!edit->document()->isUndoAvailable());
  QTextCursor cursor(edit->document());
  cursor.setPosition(2);
  cursor.setPosition(6, QTextCursor::KeepAnchor);
  cursor.removeSelectedText();
  QVERIFY(first.editor()->hasPendingEdits());
  QVERIFY(!first.save());
  first.setMode(ViewWindowMode::Read);
  QCOMPARE(first.getMode(), ViewWindowMode::Edit);
  QCOMPARE(readBytes(buffer.resolvedPath()), QByteArray("**bold** text\n"));
  QTRY_VERIFY(!first.editor()->hasPendingEdits());
  QVERIFY(first.save());
  QTRY_COMPARE(readBytes(buffer.resolvedPath()), QByteArray(" text\n"));
  first.setMode(ViewWindowMode::Read);
  QVERIFY(!menu->isVisible());
}

void TestAsciiDocViewWindow::splitPreviewAndExplicitActions() {
  const QByteArray saved("= Saved\n\nOriginal.\n");
  const auto buffer = openNote(saved);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor && !window.reader());
  auto *live = window.findChild<QAction *>(QStringLiteral("asciidocLivePreview"));
  auto *inplace = window.findChild<QAction *>(QStringLiteral("asciidocInplacePreview"));
  auto *conceal = window.findChild<QAction *>(QStringLiteral("concealmentModerateAction"));
  auto *mode = window.findChild<EditReadDiscardAction *>();
  QVERIFY(live && inplace && conceal && mode);
  QVERIFY(!live->isChecked() && inplace->isChecked() && !conceal->isChecked());
  window.append(QStringLiteral("\n== Draft\n\nUnpublished text.\n"));
  const auto draft = editor->getText();
  const int undo = editor->document()->availableUndoSteps();
  live->trigger();
  QVERIFY(window.isLivePreviewEnabled() && window.ready());
  QVERIFY(editor->isVisible() && window.reader()->isVisible());
  QVERIFY(window.evaluate(QStringLiteral("document.body.innerText.includes('Unpublished text')"))
              .toBool());
  inplace->trigger();
  conceal->trigger();
  QVERIFY(!window.isInplacePreviewEnabled());
  const auto &config = m_config->getEditorConfig();
  QVERIFY(config.getAsciiDocLivePreviewEnabled());
  QVERIFY(!config.getAsciiDocInplacePreviewEnabled());
  QCOMPARE(config.getAsciiDocConcealmentMode(), MarkdownEditorConfig::ConcealmentMode::Moderate);
  QCOMPARE(editor->document()->availableUndoSteps(), undo);
  QCOMPARE(editor->getText(), draft);
  window.setMode(ViewWindowMode::Read);
  QVERIFY(window.isModified());
  QCOMPARE(readBytes(buffer.resolvedPath()), saved);
  mode->trigger();
  QCOMPARE(window.getMode(), ViewWindowMode::Edit);
  QCOMPARE(window.editor(), editor);
  {
    ModalAnswer cancel(QMessageBox::Cancel);
    mode->getDiscardAction()->trigger();
    QVERIFY(cancel.answered);
    QCOMPARE(window.getMode(), ViewWindowMode::Edit);
    QCOMPARE(editor->getText(), draft);
  }
  {
    ModalAnswer discard(QMessageBox::Discard);
    mode->getDiscardAction()->trigger();
    QVERIFY(discard.answered);
  }
  QCOMPARE(window.getMode(), ViewWindowMode::Read);
  QVERIFY(window.ready());
  QVERIFY(window.evaluate(QStringLiteral("!document.body.innerText.includes('Unpublished text')"))
              .toBool());
  QVERIFY(!window.isModified());
  mode->trigger();
  QCOMPARE(editor->getText().toUtf8(), saved);
  window.append(QStringLiteral("\nCommitted instead.\n"));
  mode->trigger();
  QCOMPARE(window.getMode(), ViewWindowMode::Read);
  QTRY_COMPARE(readBytes(buffer.resolvedPath()), saved + "\nCommitted instead.\n");
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::formattingAndFind() {
  const auto buffer = openNote("Guide\n\nSection\n\nFind me. Find me.\n");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  QAction *heading = nullptr;
  QAction *bold = nullptr;
  for (auto *action : window.findChildren<QAction *>()) {
    const auto icon = action->property("iconName").toString();
    if (icon == QStringLiteral("type_heading_editor.svg"))
      heading = action;
    else if (icon == QStringLiteral("type_bold_editor.svg"))
      bold = action;
  }
  QVERIFY(heading && heading->menu() && bold);
  const auto levels = heading->menu()->actions();
  QVERIFY(levels.size() >= 7);
  edit->moveCursor(QTextCursor::Start);
  heading->trigger();
  QCOMPARE(edit->document()->firstBlock().text(), QStringLiteral("= Guide"));
  for (int level = 1; level <= 5; ++level) {
    edit->setTextCursor(QTextCursor(edit->document()->findBlockByNumber(2)));
    levels[level]->trigger();
    QCOMPARE(edit->document()->findBlockByNumber(2).text(),
             QString(level + 1, QLatin1Char('=')) + QStringLiteral(" Section"));
  }
  levels.last()->trigger();
  QCOMPARE(edit->document()->findBlockByNumber(2).text(), QStringLiteral("Section"));
  edit->setTextCursor(edit->document()->find(QStringLiteral("Section")));
  bold->trigger();
  QCOMPARE(edit->document()->findBlockByNumber(2).text(), QStringLiteral("*Section*"));
  window.replaceAll(QStringLiteral("Find"), FindOption::FindNone, QStringLiteral("Found"));
  QCOMPARE(editor->getText().count(QStringLiteral("Found me.")), 2);
  edit->undo();
  QCOMPARE(editor->getText().count(QStringLiteral("Find me.")), 2);
  QVERIFY(window.isModified() && !window.reader());
}

void TestAsciiDocViewWindow::sourceMenu() {
  const QByteArray source("= Guide\n\n[[jump]]\n== Section\n\nSee <<jump,Jump>>.\n\n"
                          "link:https://example.org/page?q=1#test[Docs]\n");
  const auto buffer = openNote(source);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  auto *edit = editor->getTextEdit();
  QTRY_VERIFY(editor->currentDocument());
  const auto point = [edit](const QString &p_text) {
    auto cursor = edit->document()->find(p_text, 0, QTextDocument::FindCaseSensitively);
    cursor.setPosition(cursor.selectionStart() + 1);
    return edit->cursorRect(cursor).center();
  };
  auto *clipboard = QApplication::clipboard();
  const auto docs = point(QStringLiteral("Docs"));
  const auto copy = QStringLiteral("Copy Link");
  const auto open = QStringLiteral("Open Link");
  const auto menu = useEditorMenu(edit, docs, copy);
  QCOMPARE(menu.value(0), QStringLiteral("Read"));
  QVERIFY(menu.contains(open) && menu.contains(QStringLiteral("Insert Snippet")));
  QCOMPARE(clipboard->text(), QStringLiteral("https://example.org/page?q=1#test"));
  const auto xref = point(QStringLiteral("Jump"));
  useEditorMenu(edit, xref, copy);
  QCOMPARE(clipboard->text(), QStringLiteral("#jump"));
  useEditorMenu(edit, xref, open);
  QTRY_COMPARE(edit->textCursor().blockNumber(), 3);
  useEditorMenu(edit, docs, copy, true);
  const QUrl heading(clipboard->text());
  QCOMPARE(heading.toLocalFile(), buffer.resolvedPath());
  QCOMPARE(heading.fragment(), QStringLiteral("jump"));
  QVERIFY(!window.reader());

  auto *data = new QMimeData;
  data->setUrls({QUrl(QStringLiteral("https://example.org/other"))});
  const auto text = QStringLiteral("https://example.org/literal");
  data->setText(text);
  clipboard->setMimeData(data);
  edit->setTextCursor(edit->document()->find(QStringLiteral("Docs")));
  const auto selection = useEditorMenu(edit, docs, QStringLiteral("Paste as Plain Text"));
  QVERIFY(!selection.contains(copy) && !selection.contains(open));
  QVERIFY(!selection.contains(QStringLiteral("Read")));
  QVERIFY(!window.findChild<SelectDialog *>());
  const auto changed = QByteArray(source).replace("Docs", text.toUtf8());
  QCOMPARE(editor->getText().toUtf8(), changed);
  useEditorMenu(edit, docs, QStringLiteral("Read"));
  QTRY_COMPARE(window.getMode(), ViewWindowMode::Read);
  QTRY_COMPARE(readBytes(buffer.resolvedPath()), changed);
}

void TestAsciiDocViewWindow::imageMenu() {
  const QByteArray source("= Guide\n:imagesdir: pics\n\nimage::dot.png[Dot,12,8,role=left]\n\n"
                          "See image:dot.png[Inline,width=50%].\n");
  const auto buffer = openNote(source);
  QVERIFY(buffer.isValid());
  QVERIFY(QDir().mkpath(path(QStringLiteral("pics"))));
  const auto file = path(QStringLiteral("pics/dot.png"));
  QImage image(32, 16, QImage::Format_RGB32);
  image.fill(Qt::red);
  QVERIFY(image.save(file));
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  auto *edit = editor->getTextEdit();
  auto *clipboard = QApplication::clipboard();
  QTRY_VERIFY(editor->currentDocument());
  const int blockPos = source.indexOf("[Dot");
  QTRY_VERIFY(editor->previewAt(blockPos).m_widget &&
              editor->previewAt(blockPos).m_widget->isVisible());
  const auto preview = editor->previewAt(blockPos).m_widget->geometry().center();
  clipboard->setText(QStringLiteral("not an image"));
  const auto previewMenu = useEditorMenu(edit, preview, QStringLiteral("Copy In-Place Preview"));
  QVERIFY(previewMenu.contains(QStringLiteral("Resize Image")));
  QVERIFY(!previewMenu.contains(QStringLiteral("Open Link")));
  QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::ControlModifier, preview);
  QTRY_VERIFY(window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  QPointer<ImageViewer> previewOverlay =
      window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer"));
  QVERIFY(previewOverlay->isVisible());
  QTest::keyClick(previewOverlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!previewOverlay);
  QCOMPARE(clipboard->image().size(), image.size());
  clipboard->setText(QStringLiteral("source"));
  const auto sourcePoint =
      edit->cursorRect(edit->document()->find(QStringLiteral("[Dot"))).center();
  const auto sourceMenu = useEditorMenu(edit, sourcePoint, QStringLiteral("Copy In-Place Preview"));
  QVERIFY(sourceMenu.contains(QStringLiteral("Resize Image")));
  QCOMPARE(clipboard->image().size(), image.size());
  window.setInplacePreviewEnabled(false);
  const auto point = [edit](const QString &p_text) {
    return edit->cursorRect(edit->document()->find(p_text, 0, QTextDocument::FindCaseSensitively))
        .center();
  };
  const auto address = QStringLiteral("Copy Image Address");
  const auto resize = QStringLiteral("Resize Image");
  const auto inlineMenu = useEditorMenu(edit, point(QStringLiteral("Inline")), address);
  QVERIFY(!inlineMenu.contains(resize));
  QCOMPARE(QUrl(clipboard->text()).toLocalFile(), file);
  const auto block = point(QStringLiteral("Dot"));
  useEditorMenu(edit, block, QStringLiteral("Copy Image"));
  QTRY_COMPARE(clipboard->image().size(), image.size());
  QCOMPARE(clipboard->image().pixelColor(0, 0), image.pixelColor(0, 0));
  useEditorMenu(edit, block, QStringLiteral("View Image"));
  QTRY_VERIFY(window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  QPointer<ImageViewer> overlay =
      window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer"));
  QVERIFY(overlay->isVisible());
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!overlay);
  QCOMPARE(editor->getText().toUtf8(), source);
  QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::ControlModifier, block);
  QTRY_VERIFY(window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
  overlay = window.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer"));
  QVERIFY(overlay->isVisible());
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(!overlay);
  {
    const QByteArray animGif =
        QByteArray::fromHex("47494638396101000100800000ff00000000ff"
                            "21ff0b4e45545343415045322e300301000000"
                            "21f90404050000002c0000000001000100000202440100"
                            "21f90404050000002c00000000010001000002024c01003b");
    QFile gifFile(path(QStringLiteral("pics/anim.gif")));
    QVERIFY(gifFile.open(QIODevice::WriteOnly));
    QCOMPARE(gifFile.write(animGif), animGif.size());
    gifFile.close();
    const QByteArray gifSource("= Guide\n:imagesdir: pics\n\nimage::anim.gif[Anim]\n");
    const auto gifBuffer = openNote(gifSource, QStringLiteral("anim.adoc"));
    QVERIFY(gifBuffer.isValid());
    Window gifWindow(m_services, gifBuffer, nullptr, ViewWindowMode::Edit);
    expose(gifWindow);
    auto *gifEditor = gifWindow.editor();
    auto *gifEdit = gifEditor->getTextEdit();
    QTRY_VERIFY(gifEditor->currentDocument());
    const auto animPoint =
        gifEdit->cursorRect(gifEdit->document()->find(QStringLiteral("Anim"))).center();
    useEditorMenu(gifEdit, animPoint, QStringLiteral("View Image"));
    QTRY_VERIFY(gifWindow.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer")));
    QPointer<ImageViewer> gifOverlay =
        gifWindow.findChild<ImageViewer *>(QStringLiteral("asciiDocImageViewer"));
    QVERIFY(gifOverlay->isVisible());
    auto *gifMovie = gifOverlay->findChild<QMovie *>();
    QVERIFY(gifMovie);
    QCOMPARE(gifMovie->state(), QMovie::Running);
    auto *gifCanvas = gifOverlay->findChild<QGraphicsView *>();
    QVERIFY(gifCanvas);
    const auto gifPixel = [gifCanvas] {
      for (auto *item : gifCanvas->scene()->items()) {
        if (auto *pixmap = qgraphicsitem_cast<QGraphicsPixmapItem *>(item);
            pixmap && !pixmap->pixmap().isNull()) {
          return pixmap->pixmap().toImage().pixelColor(0, 0);
        }
      }
      return QColor();
    };
    QTRY_COMPARE(gifPixel(), QColor(Qt::blue));
    QTRY_COMPARE(gifPixel(), QColor(Qt::red));
    QTest::keyClick(gifOverlay->focusProxy(), Qt::Key_Escape);
    QTRY_VERIFY(!gifOverlay);
  }
  useEditorMenu(edit, block, resize);
  QPointer<ImageSizeDialog> dialog = window.findChild<ImageSizeDialog *>();
  QVERIFY(dialog && dialog->isVisible());
  QCOMPARE(dialog->getImageWidth(), 12);
  QCOMPARE(dialog->getImageHeight(), 8);
  dialog->findChild<QLineEdit *>(QStringLiteral("imageSizeWidthEdit"))
      ->setText(QStringLiteral("42"));
  dialog->accept();
  QCOMPARE(editor->getText().toUtf8(),
           QByteArray(source).replace("12,8,role=left", "role=left,width=42,height=8"));
  edit->undo();
  QCOMPARE(editor->getText().toUtf8(), source);
  QTRY_VERIFY(!dialog && editor->currentDocument());
  useEditorMenu(edit, block, resize);
  dialog = window.findChild<ImageSizeDialog *>();
  QVERIFY(dialog);
  dialog->findChild<QLineEdit *>(QStringLiteral("imageSizeHeightEdit"))->clear();
  window.append(QStringLiteral("Changed\n"));
  QTRY_VERIFY(!dialog);
  QCOMPARE(editor->getText().toUtf8(), source + "Changed\n");
  QTRY_VERIFY(editor->currentDocument());
  editor->setReadOnly(true);
  const auto readOnly = useEditorMenu(edit, block);
  QVERIFY(readOnly.contains(address) && !readOnly.contains(resize));
  QVERIFY(!readOnly.contains(QStringLiteral("Insert Snippet")));
}

void TestAsciiDocViewWindow::imageSizeEdits() {
  const auto resized = [](QString p_macro, int p_width, int p_height) {
    const auto edit = AsciiDocViewWindowController::imageSizeEdit(p_macro, 0, int(p_macro.size()));
    if (!edit) {
      return QString();
    }
    return p_macro.replace(edit->start, edit->end - edit->start,
                           edit->attributes(p_width, p_height));
  };
  QCOMPARE(resized(QStringLiteral("image:dot.png[]"), 25, 0),
           QStringLiteral("image:dot.png[width=25]"));
  QCOMPARE(resized(QStringLiteral("image:dot.png[Alt,width=20,height=30,role=left]"), 0, 0),
           QStringLiteral("image:dot.png[Alt,role=left]"));
  QVERIFY(resized(QStringLiteral("image::dot.png[Alt,20,width=10]"), 30, 0).isNull());
  QVERIFY(resized(QStringLiteral("image:dot.png[Alt,width={width}]"), 30, 0).isNull());
  QVERIFY(resized(QStringLiteral("image:dot.png[Alt,50%]"), 30, 0).isNull());
  const auto captioned = QStringLiteral("[width=100]\n.Caption\nimage::dot.png[Alt]");
  QVERIFY(!AsciiDocViewWindowController::imageSizeEdit(
      captioned, int(captioned.indexOf(QStringLiteral("image::"))), int(captioned.size())));
}

void TestAsciiDocViewWindow::themeReusesNativeTree() {
  const auto buffer = openNote("= Theme\n");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor);
  window.append(QStringLiteral("\n[source,cpp]\n----\nint answer() { return 42; }\n----\n"));
  window.setLivePreviewEnabled(true);
  QVERIFY(window.ready());
  auto *controller = window.findChild<AsciiDocRenderController *>();
  QVERIFY(controller);
  const auto tree = editor->currentDocument();
  QVERIFY(tree && tree->source() == editor->getText());
  const auto generation = window.reader()->adapter()->documentGeneration();
  const auto cursor = editor->getTextEdit()->textCursor();
  const auto undo = editor->document()->availableUndoSteps();
  const auto tokenColor = QStringLiteral(R"JS((() => {
    const token = [...document.querySelectorAll('pre.vx-codeblock code.lang-cpp span')]
        .find(s => s.textContent === 'return');
    return token ? getComputedStyle(token).color : '';
  })())JS");
  const auto before = window.evaluate(tokenColor).toString();
  QVERIFY(!before.isEmpty());
  vte::AsciiDocDocumentPtr rendered;
  QString css;
  const auto connection = connect(controller, &AsciiDocRenderController::rendered, this,
                                  [&](const QString &, const vte::AsciiDocDocumentPtr &doc,
                                      const vte::AsciiDocHtmlResult &result) {
                                    rendered = doc;
                                    css = result.m_styleSheet;
                                  });
  const auto disconnectRender = qScopeGuard([&] { disconnect(connection); });
  m_theme->switchTheme(QStringLiteral("vscode-dark"));
  QVERIFY(window.ready(generation));
  QCOMPARE(rendered.data(), tree.data());
  QVERIFY(!css.isEmpty());
  const auto after = window.evaluate(tokenColor).toString();
  QVERIFY(!after.isEmpty() && after != before);
  QCOMPARE(window.editor(), editor);
  QCOMPARE(editor->getText(), tree->source());
  QCOMPARE(editor->getTextEdit()->textCursor().position(), cursor.position());
  QCOMPARE(editor->document()->availableUndoSteps(), undo);
  QVERIFY(window.isModified());
  editor->getTextEdit()->undo();
  QCOMPARE(editor->getText(), QStringLiteral("= Theme\n"));
}

void TestAsciiDocViewWindow::staleRenderAndRetiredWindow() {
  const auto buffer = openNote("= Original\n");
  QVERIFY(buffer.isValid());
  auto first = std::make_unique<Window>(m_services, buffer);
  expose(*first);
  QVERIFY(first->ready());
  const auto host = first->reader()->page()->url().host();
  QVERIFY(!host.isEmpty());
  PoolGate gate;
  QVERIFY(gate.started());
  first->handleThemeChanged();
  QPointer<RenderedDocumentViewer> retired = first->reader();
  QVERIFY(retired);
  QVERIFY(first->aboutToClose(false));
  first.reset();
  Window second(m_services, buffer);
  expose(second);
  auto *controller = second.findChild<AsciiDocRenderController *>();
  QVERIFY(controller && second.reader() && !second.editor());
  QStringList published;
  const auto connection = connect(
      controller, &AsciiDocRenderController::rendered, this,
      [&](const QString &, const vte::AsciiDocDocumentPtr &doc, const vte::AsciiDocHtmlResult &) {
        if (doc)
          published.append(doc->source());
      });
  const auto disconnectRender = qScopeGuard([&] { disconnect(connection); });
  second.setMode(ViewWindowMode::Edit);
  QVERIFY(second.editor());
  second.setLivePreviewEnabled(true);
  second.append(QStringLiteral("\nSuperseded.\n"));
  second.editor()->getTextEdit()->undo();
  QCOMPARE(second.editor()->getText(), QStringLiteral("= Original\n"));
  second.append(QStringLiteral("\n== Latest\n"));
  const auto latest = second.editor()->getText();
  second.setMode(ViewWindowMode::Read);
  QVERIFY(published.isEmpty());
  gate.release();
  QVERIFY(second.ready());
  QTRY_VERIFY(retired.isNull());
  QVERIFY(second.reader()->page()->url().host() != host);
  QVERIFY(controller->isCurrent(second.reader()->adapter()->documentGeneration()));
  QVERIFY(!published.isEmpty());
  for (const auto &source : std::as_const(published))
    QCOMPARE(source, latest);
  const auto text = second.evaluate(QStringLiteral("document.body.innerText")).toString();
  QVERIFY(text.contains(QStringLiteral("Latest")) && !text.contains(QStringLiteral("Superseded")));
  QCOMPARE(readBytes(buffer.resolvedPath()), QByteArray("= Original\n"));
}

void TestAsciiDocViewWindow::pendingTable_data() {
  QTest::addColumn<QString>("operation");
  for (const auto *operation : {"save", "snapshot", "read", "reload-save", "reload-discard",
                                "close-save", "close-cancel", "close-discard", "disable-preview"})
    QTest::newRow(operation) << QString::fromLatin1(operation);
}

void TestAsciiDocViewWindow::pendingTable() {
  QFETCH(QString, operation);
  const auto buffer = openNote(tableSource);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  QVERIFY(window.editor());
  selectCell(window);
  auto *sheet = window.sheet();
  QVERIFY(sheet);
  const auto revision = m_buffers->currentRevision(buffer.id());
  QSignalSpy status(&window, &ViewWindow2::statusChanged);
  QSignalSpy pending(window.editor(), &vte::VAsciiDocEditor::pendingEditsChanged);
  QTest::keyClicks(sheet, "Pear");
  QVERIFY(!status.isEmpty() && !pending.isEmpty());
  QVERIFY(window.editor()->hasPendingEdits() && window.isModified());
  QCOMPARE(m_buffers->currentRevision(buffer.id()), revision);
  QCOMPARE(window.editor()->getText().toUtf8(), tableSource);
  const auto edited = QByteArray(tableSource).replace("Apple", "Pear");
  const auto file = buffer.resolvedPath();
  if (operation == QStringLiteral("snapshot")) {
    QString snapshot;
    QVERIFY(window.tryGetLatestContent(&snapshot));
    QCOMPARE(snapshot.toUtf8(), edited);
    QVERIFY(!window.editor()->hasPendingEdits() && window.isModified());
    QCOMPARE(readBytes(file), tableSource);
    return;
  }
  if (operation == QStringLiteral("save")) {
    QVERIFY(window.save());
    QVERIFY(!window.editor()->hasPendingEdits());
    QTRY_COMPARE(readBytes(file), edited);
    window.editor()->getTextEdit()->undo();
    QCOMPARE(window.editor()->getText().toUtf8(), tableSource);
    return;
  }
  if (operation == QStringLiteral("read")) {
    window.setMode(ViewWindowMode::Read);
    QCOMPARE(window.getMode(), ViewWindowMode::Read);
    QVERIFY(window.ready());
    QVERIFY(
        window
            .evaluate(QStringLiteral("document.querySelector('table').innerText.includes('Pear')"))
            .toBool());
    QVERIFY(window.isModified());
  } else if (operation == QStringLiteral("disable-preview")) {
    window.setInplacePreviewEnabled(false);
    QTRY_VERIFY(!window.sheet());
    QVERIFY(window.isModified());
  } else {
    const auto answer = operation.endsWith(QStringLiteral("save"))     ? QMessageBox::Save
                        : operation.endsWith(QStringLiteral("cancel")) ? QMessageBox::Cancel
                                                                       : QMessageBox::Discard;
    ModalAnswer dialog(answer);
    if (operation.startsWith(QStringLiteral("close"))) {
      QCOMPARE(window.aboutToClose(false), answer != QMessageBox::Cancel);
      if (answer == QMessageBox::Cancel) {
        QVERIFY(window.isModified());
        QVERIFY(window.save());
      }
    } else {
      QVERIFY(window.reload());
      QCOMPARE(window.getMode(), ViewWindowMode::Edit);
      QCOMPARE(window.editor()->getText().toUtf8(),
               answer == QMessageBox::Save ? edited : tableSource);
      QVERIFY(!window.isModified());
    }
    QVERIFY(dialog.answered);
    QTRY_COMPARE(readBytes(file), answer == QMessageBox::Discard ? tableSource : edited);
    return;
  }
  QCOMPARE(window.getLatestContent().toUtf8(), edited);
  QCOMPARE(readBytes(file), tableSource);
}

void TestAsciiDocViewWindow::cancelAndComposition() {
  const auto buffer = openNote(tableSource);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  selectCell(window);
  auto *sheet = window.sheet();
  QVERIFY(sheet);
  QTest::keyClicks(sheet, "Discarded");
  QVERIFY(window.isModified());
  QTest::keyClick(sheet, Qt::Key_Escape);
  QVERIFY(!window.isModified() && !window.editor()->hasPendingEdits());
  QVERIFY(!m_buffers->isDirty(buffer.id()));
  QCOMPARE(appleCell(sheet).selectedText(), QStringLiteral("Apple"));
  window.editor()->getTextEdit()->setFocus();
  window.append(QStringLiteral("Draft outside the table.\n"));
  QTRY_VERIFY(window.editor()->currentDocument());
  selectCell(window);
  sheet = window.sheet();
  QVERIFY(sheet);
  QTest::keyClicks(sheet, "Cancel too");
  QTest::keyClick(sheet, Qt::Key_Escape);
  QVERIFY(window.isModified() && !window.editor()->hasPendingEdits());
  auto cursor = appleCell(sheet);
  cursor.clearSelection();
  sheet->setTextCursor(cursor);
  // Admit the real queue snapshot before composition, then begin composing without
  // pumping the event loop. Its GUI-thread completion must see the pending input.
  QSignalSpy saved(m_buffers->asQObject(), SIGNAL(bufferAutoSaved(QString)));
  QVERIFY(saved.isValid());
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  QVERIFY(m_buffers->isDirty(buffer.id()));
  QVERIFY(m_buffers->syncNow(buffer.id()));
  QInputMethodEvent composing(QStringLiteral("cha"), {});
  QApplication::sendEvent(sheet, &composing);
  QVERIFY(window.editor()->hasPendingEdits());
  const auto revision = m_buffers->currentRevision(buffer.id());
  QString captured;
  bool hasWriter = false;
  QVERIFY(!m_buffers->captureActiveWriterContent(buffer.id(), &captured, &hasWriter));
  QVERIFY(hasWriter);
  QCOMPARE(sheet->textCursor().block().layout()->preeditAreaText(), QStringLiteral("cha"));
  QCOMPARE(m_buffers->currentRevision(buffer.id()), revision);
  QTRY_COMPARE(saved.count(), 1);
  QCOMPARE(m_buffers->lastSavedRevision(buffer.id()), revision);
  QCOMPARE(readBytes(buffer.resolvedPath()), tableSource + "Draft outside the table.\n");
  m_buffers->setAutoSavePolicy(AutoSavePolicy::None);
  QVERIFY(window.isModified() && window.editor()->hasPendingEdits());
  QInputMethodEvent commit;
  commit.setCommitString(QStringLiteral("\u8336"), -5, 5);
  QApplication::sendEvent(sheet, &commit);
  QVERIFY(window.save());
  const auto edited = QByteArray(tableSource).replace("Apple", QStringLiteral("\u8336").toUtf8());
  QTRY_COMPARE(readBytes(buffer.resolvedPath()), edited + "Draft outside the table.\n");
}

void TestAsciiDocViewWindow::writerHandoff() {
  const auto buffer = openNote(tableSource);
  QVERIFY(buffer.isValid());
  QWidget host;
  QHBoxLayout layout(&host);
  Window first(m_services, buffer, &host, ViewWindowMode::Edit);
  Window second(m_services, buffer, &host, ViewWindowMode::Edit);
  layout.addWidget(&first);
  layout.addWidget(&second);
  host.resize(1200, 720);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  host.activateWindow();
  QApplication::setActiveWindow(&host);
  QVERIFY(first.editor() && second.editor());
  first.editor()->getTextEdit()->setFocus();
  QTRY_VERIFY(first.editor()->getTextEdit()->hasFocus());
  selectCell(first);
  QVERIFY(first.sheet());
  QTest::keyClicks(first.sheet(), "Pear");
  QVERIFY(first.editor()->hasPendingEdits());
  second.editor()->getTextEdit()->setFocus();
  QTRY_VERIFY(m_buffers->isActiveWriter(buffer.id(), reinterpret_cast<quintptr>(&second)));
  QVERIFY(!first.editor()->hasPendingEdits());
  const auto edited = QByteArray(tableSource).replace("Apple", "Pear");
  QCOMPARE(second.getLatestContent().toUtf8(), edited);
  QCOMPARE(readBytes(buffer.resolvedPath()), tableSource);
  second.append(QStringLiteral("From the new writer.\n"));
  QVERIFY(second.save());
  QTRY_COMPARE(readBytes(buffer.resolvedPath()), edited + "From the new writer.\n");
}

void TestAsciiDocViewWindow::rejectedTableEdit() {
  const auto buffer = openNote(tableSource);
  const auto other = openNote("= Replacement\n", QStringLiteral("other.adoc"));
  QVERIFY(buffer.isValid() && other.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  selectCell(window);
  QPointer<vte::VTextEdit> sheet = window.sheet();
  QVERIFY(sheet);
  // A raw field separator cannot be serialized losslessly as one cell.
  sheet->insertPlainText(QStringLiteral("unsafe|split"));
  QVERIFY(window.editor()->hasPendingEdits());
  QVERIFY(!window.save());
  QString snapshot;
  QVERIFY(!window.tryGetLatestContent(&snapshot));
  window.setMode(ViewWindowMode::Read);
  QCOMPARE(window.getMode(), ViewWindowMode::Edit);
  QVERIFY(!window.replaceBuffer(other, {}));
  QVERIFY(!window.aboutToClose(true));
  QCOMPARE(window.getBuffer().id(), buffer.id());
  QVERIFY(window.isModified() && window.editor()->hasPendingEdits());
  QVERIFY(sheet && sheet == window.sheet());
  QCOMPARE(appleCell(sheet).selectedText(), QStringLiteral("unsafe|split"));
  QCOMPARE(window.editor()->getText().toUtf8(), tableSource);
  QCOMPARE(readBytes(buffer.resolvedPath()), tableSource);
  QTest::keyClick(sheet, Qt::Key_Escape);
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::nativeFoldingAndPreviewIdentity() {
  const auto source = tableSource + "\n[source,cpp]\n----\nreturn 42;\n----\n\n"
                                    "[source,mermaid]\n----\ngraph LR; A-->B;\n----\n\n"
                                    "[latexmath]\n++++\nx^2\n++++\n\n"
                                    "[asciimath]\n++++\nsqrt(x)\n++++\n";
  const auto buffer = openNote(source);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor);
  const auto block = [editor](const QString &text) {
    return editor->document()->find(text).block();
  };
  QTRY_VERIFY(window.sheet());
  QPointer<vte::VTextEdit> sheet = window.sheet();
  QVERIFY(!block(QStringLiteral("Apple")).isVisible());
  QVERIFY(block(QStringLiteral("return 42;")).isVisible());
  const bool diagramFolded =
      QTest::qWaitFor([&] { return !block(QStringLiteral("graph LR")).isVisible(); }, 30000);
  if (!diagramFolded && window.reader()) {
    qWarning() << "Preview job state"
               << window.evaluate(QStringLiteral(
                      "JSON.stringify([typeof mermaid, typeof katex, "
                      "vxcore.getWorker('mermaid').initialized,"
                      "document.getElementById('vx-inplace-preview').childElementCount])"));
  }
  QVERIFY(diagramFolded);
  QTRY_VERIFY_WITH_TIMEOUT(!block(QStringLiteral("x^2")).isVisible(), 30000);
  QVERIFY(block(QStringLiteral("sqrt(x)")).isVisible());
  // The first web-backed preview can create a private jobs shell, never a visible reader
  // or a complete document render while the user is in Edit Only.
  QVERIFY(window.reader() && !window.reader()->isVisible());
  QVERIFY(window.reader()->page()->profile()->isOffTheRecord());
  QVERIFY(window.reader()->adapter()->documentGeneration().isEmpty());
  const auto previewName = QStringLiteral("asciidocDiagramPreview");
  QPointer<QLabel> diagram = editor->findChild<QLabel *>(previewName);
  QVERIFY(diagram && !diagram->pixmap().isNull());
  QCOMPARE(diagram->accessibleName(), QStringLiteral("mermaid"));
  auto *edit = editor->getTextEdit();
  const auto graphOpen = editor->document()->find(QStringLiteral("graph LR")).block().previous();
  // Folded: first block offers Copy In-Place Preview.
  edit->setTextCursor(QTextCursor(graphOpen));
  edit->ensureCursorVisible();
  QApplication::clipboard()->setText(QStringLiteral("not the graph"));
  useEditorMenu(edit, edit->cursorRect().center(), QStringLiteral("Copy In-Place Preview"));
  QCOMPARE(QApplication::clipboard()->image().size(), diagram->pixmap().size());
  edit->setTextCursor(QTextCursor(block(QStringLiteral("|==="))));
  QVERIFY(editor->unfoldAtCursor());
  QVERIFY(block(QStringLiteral("Apple")).isVisible());
  window.append(QStringLiteral("\nUnrelated paragraph.\n"));
  QTRY_VERIFY(editor->currentDocument());
  QVERIFY(sheet && sheet == window.sheet());
  QVERIFY(diagram && diagram == editor->findChild<QLabel *>(previewName));
  QVERIFY(block(QStringLiteral("Apple")).isVisible());
  QVERIFY(!block(QStringLiteral("graph LR")).isVisible());
  // Unfold diagram: first and body blocks do not offer Copy In-Place Preview;
  // last block and preview widget do and copy the diagram pixels.
  const auto graphBody = graphOpen.next();
  const auto graphClose = graphBody.next();
  edit->setTextCursor(QTextCursor(graphOpen));
  QVERIFY(editor->unfoldAtCursor());
  QVERIFY(graphBody.isVisible());
  edit->setTextCursor(QTextCursor(graphOpen));
  edit->ensureCursorVisible();
  const auto openMenu = useEditorMenu(edit, edit->cursorRect().center(), QString());
  QVERIFY(!openMenu.isEmpty());
  QVERIFY(!openMenu.contains(QStringLiteral("Copy In-Place Preview")));
  edit->setTextCursor(QTextCursor(graphBody));
  edit->ensureCursorVisible();
  const auto bodyMenu = useEditorMenu(edit, edit->cursorRect().center(), QString());
  QVERIFY(!bodyMenu.isEmpty());
  QVERIFY(!bodyMenu.contains(QStringLiteral("Copy In-Place Preview")));
  edit->setTextCursor(QTextCursor(graphClose));
  edit->ensureCursorVisible();
  QApplication::clipboard()->setText(QStringLiteral("not the graph"));
  useEditorMenu(edit, edit->cursorRect().center(), QStringLiteral("Copy In-Place Preview"));
  QCOMPARE(QApplication::clipboard()->image().size(), diagram->pixmap().size());
  QTRY_VERIFY(diagram && diagram->isVisible());
  QApplication::clipboard()->setText(QStringLiteral("not the graph"));
  const QPoint diagramCenter = diagram->geometry().intersected(edit->viewport()->rect()).center();
  useEditorMenu(edit, diagramCenter, QStringLiteral("Copy In-Place Preview"));
  QCOMPARE(QApplication::clipboard()->image().size(), diagram->pixmap().size());
  window.setInplacePreviewEnabled(false);
  QTRY_VERIFY(block(QStringLiteral("x^2")).isVisible());
  QCOMPARE(editor->getText().toUtf8(), source + "\nUnrelated paragraph.\n");
}

void TestAsciiDocViewWindow::waveDromInPlace() {
  const QByteArray source(
      "=== WaveDrom\n\n[source,wavedrom]\n----\n"
      R"({"signal":[{"name":"clock","wave":"p......."},)"
      R"({"name":"sample","wave":"01..0.1."},{"name":"ready","wave":"0..10..1"}]})"
      "\n----\n");
  const auto buffer = openNote(source);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor);
  const auto diagram = [editor] {
    return editor->findChild<QLabel *>(QStringLiteral("asciidocDiagramPreview"));
  };
  QTRY_VERIFY_WITH_TIMEOUT(diagram() && diagram()->isVisible(), 30000);
  const auto image = diagram()->pixmap().toImage();
  QVERIFY(!image.isNull());
  // Labels and grid lines alone do not prove that the referenced transition paths painted.
  for (int lane = 0; lane < 3; ++lane) {
    int columns = 0;
    for (int x = image.width() / 2; x < image.width(); ++x) {
      for (int y = lane * image.height() / 3; y < (lane + 1) * image.height() / 3; ++y) {
        const auto pixel = image.pixelColor(x, y);
        if (pixel.alpha() > 64 && pixel.lightness() < 128) {
          ++columns;
          break;
        }
      }
    }
    QVERIFY2(columns > image.width() / 3, qPrintable(QStringLiteral("lane %1").arg(lane)));
  }
  QCOMPARE(editor->getText().toUtf8(), source);
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::plantUmlWebService() {
  auto &settings = m_config->getEditorConfig().getMarkdownEditorConfig();
  const auto endpoint = [this] { return AsciiDocPreviewHelper::plantUmlEndpoint(m_services); };
  QVERIFY(endpoint().isEmpty());
  settings.setWebPlantUml(true);
  settings.setPlantUmlWebService(QString());
  QCOMPARE(endpoint(), QUrl(QStringLiteral("https://www.plantuml.com/plantuml/png")));
  settings.setPlantUmlWebService(QStringLiteral("http://example.invalid/uml"));
  QVERIFY(endpoint().isEmpty());

  // Observe a real TLS connection attempt without trusting a test CA or sending note data.
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QSignalSpy connections(&server, &QTcpServer::newConnection);
  connect(&server, &QTcpServer::newConnection, &server, [&server] {
    while (auto *socket = server.nextPendingConnection()) {
      socket->abort();
      socket->deleteLater();
    }
  });
  const auto url = QStringLiteral("https://127.0.0.1:%1/uml").arg(server.serverPort());
  settings.setPlantUmlWebService(url + QStringLiteral("/"));

  // A short literal-only DEFLATE vector checks the server alphabet and final zero padding.
  QNetworkAccessManager manager;
  QUrl requested;
  connect(&manager, &QNetworkAccessManager::finished, &manager, [&](QNetworkReply *reply) {
    if (reply->operation() == QNetworkAccessManager::GetOperation)
      requested = reply->url();
  });
  bool failed = false;
  AsciiDocPreviewHelper::requestPlantUml(endpoint(), QStringLiteral("A -> B: caf\u00e9"), &manager,
                                         [&](const QByteArray &png) { failed = png.isEmpty(); });
  QTRY_COMPARE(requested, QUrl(url + QStringLiteral("/png/SrJGjLDmib98Jamxl180")));
  QTRY_VERIFY(failed);
  connections.clear();

  QCOMPARE(endpoint(), QUrl(url + QStringLiteral("/png")));
  settings.setWebPlantUml(false);
  const auto buffer = openNote("= UML\n\n[source,puml]\n----\n@startuml\nA -> B\n@enduml\n----\n");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  QVERIFY(window.editor());
  QTRY_VERIFY(window.editor()->currentDocument());
  QVERIFY(connections.isEmpty());
  settings.setWebPlantUml(true);
  window.handleEditorConfigChange();
  QTRY_VERIFY(!connections.isEmpty());
  connections.clear();
  window.setMode(ViewWindowMode::Read);
  QVERIFY(window.ready());
  QVERIFY(!connections.isEmpty());
  QVERIFY(window.evaluate(QStringLiteral("document.body.innerText.includes('A -> B')")).toBool());
}

void TestAsciiDocViewWindow::unsupportedTable() {
  const QByteArray source(
      "= Multiline\n\n[cols=\"1,1\"]\n|===\n| First\ncontinued\n| Second\n|===\n");
  const auto buffer = openNote(source);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  QTRY_VERIFY(window.sheet());
  QVERIFY(window.sheet()->isReadOnly());
  window.sheet()->setFocus();
  QTest::keyClicks(window.sheet(), "denied");
  QCOMPARE(window.editor()->getText().toUtf8(), source);
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::insertImages_data() {
  QTest::addColumn<bool>("clipboard");
  QTest::addColumn<bool>("cancel");
  QTest::newRow("disk") << false << false;
  QTest::newRow("paste") << true << false;
  QTest::newRow("cancel") << true << true;
}

void TestAsciiDocViewWindow::insertImages() {
  QFETCH(bool, clipboard);
  QFETCH(bool, cancel);
  const auto buffer = openNote("= Art\n:root: assets\n:imagesdir: {root}/figures\n\n");
  QVERIFY(buffer.isValid() && buffer.isAttachmentSupported());
  QVERIFY(QDir().mkpath(path(QStringLiteral("assets/figures"))));
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor);
  QTRY_VERIFY(editor->currentDocument());
  QCOMPARE(editor->currentDocument()->imagesDir(), QStringLiteral("assets/figures"));
  auto *edit = editor->getTextEdit();
  edit->moveCursor(QTextCursor::End);
  const auto original = editor->getText();
  QImage image(39, 23, QImage::Format_RGB32);
  image.fill(Qt::darkGreen);
  const auto file = m_directory.filePath(QStringLiteral("input.png"));
  QVERIFY(image.save(file));
  auto savedClipboard = std::make_unique<QMimeData>();
  if (const auto *mime = QApplication::clipboard()->mimeData()) {
    for (const auto &format : mime->formats())
      savedClipboard->setData(format, mime->data(format));
  }
  const auto restoreClipboard = qScopeGuard([&] {
    if (clipboard)
      QApplication::clipboard()->setMimeData(savedClipboard.release());
  });
  if (clipboard) {
    QApplication::clipboard()->setImage(image);
    edit->paste();
  } else {
    auto *resources = window.findChild<AsciiDocResourceController *>();
    QVERIFY(resources);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(file)});
    QVERIFY(resources->insertMimeData(editor, &mime));
    auto *picker = window.findChild<SelectDialog *>();
    QVERIFY(picker && picker->isVisible());
    auto *choices = picker->findChild<QListWidget *>();
    QVERIFY(choices && choices->currentItem());
    QCOMPARE(choices->currentItem()->text(), QStringLiteral("Insert As Image"));
    QTest::keyClick(choices, Qt::Key_Return);
  }
  QTRY_VERIFY(window.findChild<ImageInsertDialog *>());
  QPointer<ImageInsertDialog> dialog = window.findChild<ImageInsertDialog *>();
  QTRY_VERIFY(dialog && dialog->isVisible() && !dialog->getImage().isNull());
  QCOMPARE(dialog->getImage().size(), image.size());
  QVERIFY(!dialog->insertAsBase64());
  if (cancel) {
    dialog->reject();
    QCOMPARE(editor->getText(), original);
    QVERIFY(!window.isModified());
    QVERIFY(buffer.listAttachments().isEmpty() && buffer.listUnindexedAttachments().isEmpty());
    QVERIFY(QDir(buffer.getAssetsFolder()).entryList(QDir::Files).isEmpty());
    return;
  }
  dialog->accept();
  // The dialog releases focus before the insertion is applied to the captured cell.
  QTRY_VERIFY(window.isModified());
  QVERIFY(editor->getText().startsWith(original));
  QVERIFY(editor->getText().contains(QStringLiteral("image:")));
  QTRY_VERIFY(editor->currentDocument());
  const auto rendered = editor->currentDocument()->renderHtml({});
  QCOMPARE(rendered.m_resources.size(), 1);
  const auto &resource = rendered.m_resources.first();
  QCOMPARE(resource.m_kind, vte::adoc::InlineKind::Image);
  QVERIFY(QDir::isRelativePath(resource.m_target));
  const auto inserted =
      QDir::cleanPath(QDir(buffer.getResourceBasePath())
                          .filePath(QUrl::fromPercentEncoding(resource.m_target.toUtf8())));
  QCOMPARE(QImage(inserted).size(), image.size());
  QVERIFY(inserted != file);
  QCOMPARE(QFileInfo(inserted).absolutePath(), QDir(buffer.getAssetsFolder()).absolutePath());
  window.setMode(ViewWindowMode::Read);
  QVERIFY(window.ready());
  QTRY_COMPARE(
      window.evaluate(QStringLiteral("document.querySelector('img')?.naturalWidth")).toInt(),
      image.width());
  window.setMode(ViewWindowMode::Edit);
  edit->undo();
  QCOMPARE(editor->getText(), original);
  QVERIFY(QFileInfo::exists(inserted));
}

void TestAsciiDocViewWindow::dropAttachment() {
  const auto buffer = openNote("= Attachments\n\n");
  QVERIFY(buffer.isValid() && buffer.isAttachmentSupported());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  edit->moveCursor(QTextCursor::End);
  const auto point = edit->cursorRect().center();
  const auto file = m_directory.filePath(QStringLiteral("report.txt"));
  QVERIFY(writeBytes(file, "Attachment contents"));
  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(file)});
  QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(edit->viewport(), &enter);
  QVERIFY(enter.isAccepted());
  QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(edit->viewport(), &drop);
  QVERIFY(drop.isAccepted());
  QTRY_VERIFY(window.findChild<SelectDialog *>());
  // The heading may be styled while the picker is open. That isn't a source edit.
  QTRY_VERIFY(editor->currentDocument());
  auto *choices = window.findChild<SelectDialog *>()->findChild<QListWidget *>();
  QVERIFY(choices);
  const auto attach =
      choices->findItems(QStringLiteral("Attach And Insert Link"), Qt::MatchExactly);
  QCOMPARE(attach.size(), 1);
  choices->setCurrentItem(attach.first());
  QTest::keyClick(choices, Qt::Key_Return);
  QTRY_COMPARE(buffer.listAttachments().size(), 1);
  const auto filename = buffer.listAttachments().first().toString();
  QCOMPARE(readBytes(QDir(buffer.getAttachmentsFolder()).filePath(filename)), readBytes(file));
  QVERIFY(editor->getText().contains(QStringLiteral("link:")));
  QVERIFY(editor->getText().contains(filename));
  QVERIFY(window.isModified());
}

void TestAsciiDocViewWindow::rejectNonlocalImageDirectory() {
  const auto buffer = openNote("= No write\n:imagesdir: https://example.invalid/pics\n\n");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  auto *editor = window.editor();
  auto *resources = window.findChild<AsciiDocResourceController *>();
  QVERIFY(editor && resources);
  QTRY_VERIFY(editor->currentDocument());
  editor->getTextEdit()->moveCursor(QTextCursor::End);
  QMimeData mime;
  QImage image(20, 15, QImage::Format_RGB32);
  image.fill(Qt::blue);
  mime.setImageData(image);
  QSignalSpy message(resources, &AsciiDocResourceController::message);
  resources->insertImage(editor, &mime);
  auto *dialog = window.findChild<ImageInsertDialog *>();
  QVERIFY(dialog && !dialog->getImage().isNull());
  dialog->accept();
  QTRY_VERIFY(!message.isEmpty());
  QVERIFY(!window.isModified());
  QVERIFY(QDir(buffer.getAssetsFolder()).entryList(QDir::Files).isEmpty());
}

void TestAsciiDocViewWindow::restrictedReaderAndImages() {
  const auto buffer = openNote(R"ADOC(= Untrusted
:folder: art
:imagesdir: {folder}
:file: leaf.png

image::{file}[Leaf]

image::../../outside.png[Outside]

image::https://example.invalid/image.png[Remote]

++++
<script>window.authoredCodeRan = 1</script>
<iframe src="file:///missing.html"></iframe>
<img src="file:///missing.png" onerror="window.authoredCodeRan = 2">
<a href="javascript:window.authoredCodeRan=3">Evil</a>
<div style="background:url(https://example.invalid/track)">Inert</div>
<pre><code class="lang-mermaid">graph LR; forged--&gt;job;</code></pre>
++++
)ADOC");
  QVERIFY(buffer.isValid());
  QVERIFY(QDir().mkpath(path(QStringLiteral("art"))));
  QImage allowed(37, 19, QImage::Format_RGB32);
  allowed.fill(Qt::red);
  QVERIFY(allowed.save(path(QStringLiteral("art/leaf.png"))));
  QImage denied(53, 11, QImage::Format_RGB32);
  denied.fill(Qt::blue);
  QVERIFY(denied.save(m_directory.filePath(QStringLiteral("outside.png"))));
  // HTTPS images ask on first use, with no menu opt-in. Switching to the editor
  // must reuse this refusal rather than asking again for the same origin.
  ModalAnswer deny(QMessageBox::No);
  Window window(m_services, buffer);
  expose(window);
  QVERIFY(window.ready());
  QTRY_VERIFY(deny.answered);
  auto *page = window.reader()->page();
  QCOMPARE(page->url().scheme(), QStringLiteral("vxnote"));
  QVERIFY(page->profile()->isOffTheRecord());
  QVERIFY(page->profile() != m_profiles->profile());
  QVERIFY(!page->settings()->testAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls));
  QVERIFY(!m_config->getEditorConfig().getMarkdownEditorConfig().getProtectFromXss());
  QTRY_COMPARE(
      window.evaluate(QStringLiteral("document.querySelector('img[alt=Leaf]')?.naturalWidth"))
          .toInt(),
      37);
  QVERIFY(window
              .evaluate(QStringLiteral(R"JS((() => {
    const root = document.getElementById('vx-content');
    if (!root || window.authoredCodeRan || root.querySelector('script,iframe,object,embed,form,base,style,' +
        '[onerror],[onclick],[srcset],.vx-mermaid-graph svg')) return false;
    if ([...root.querySelectorAll('[style]')].some(el => /url\s*\(/i.test(el.getAttribute('style')))) return false;
    if ([...root.querySelectorAll('a[href]')].some(a => /^(javascript|file|data):/i.test(a.href))) return false;
    const images = [...root.querySelectorAll('img')];
    return images.filter(i => i.naturalWidth).length === 1 &&
           images.every(i => !i.getAttribute('src') || /^(data:image\/(png|jpeg|webp|gif);base64,|blob:)/.test(i.src));
  })())JS"))
              .toBool());
  window.setMode(ViewWindowMode::Edit);
  auto *editor = window.editor();
  QVERIFY(editor);
  const auto images = [editor] {
    return editor->findChildren<QLabel *>(QStringLiteral("asciidocImagePreview"));
  };
  QTRY_COMPARE_WITH_TIMEOUT(images().size(), 1, 10000);
  QCOMPARE(images().first()->accessibleName(), QStringLiteral("art/leaf.png"));
  QCOMPARE(images().first()->pixmap().size(), allowed.size());
  QVERIFY(!window.isModified());
}

void TestAsciiDocViewWindow::bundledRenderers() {
  QByteArray source("= Jobs\n\nInline latexmath:[x^2] and asciimath:[sqrt(x)].\n\n");
  const auto add = [&](const QByteArray &language, const QByteArray &body) {
    source += "[source," + language + "]\n----\n" + body + "\n----\n\n";
  };
  add("mermaid", "graph LR; A-->B;");
  for (const auto *language : {"flowchart", "flow"})
    add(language, "st=>start: Start\ne=>end: End\nst->e");
  for (const auto *language : {"wave", "wavedrom"})
    add(language, R"({"signal":[{"name":"clk","wave":"p..."}]})");
  for (const auto *language :
       {"graphviz", "dot", "neato", "twopi", "circo", "fdp", "patchwork", "osage"})
    add(language, "digraph G { a -> b; }");
  add("plantuml", "@startuml\nAlice -> Bob\n@enduml");
  add("puml", "@startuml\nCarol -> David\n@enduml");
  add("typst", "*Local typesetting*");
  add("mathjax", "x^2 + y^2");
  const auto buffer = openNote(source);
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer);
  expose(window);
  QVERIFY(window.ready());
  const auto counts = window
                          .evaluate(QStringLiteral(R"JS((() => {
    const count = selector => document.querySelectorAll(selector).length;
    const node = document.querySelector('.vx-mermaid-graph svg .node');
    const label = node?.querySelector('text');
    const shape = node?.querySelector('rect');
    return {math:count('.katex'), ascii:document.body.innerText.includes('sqrt(x)'),
      readable:!!(label && shape && label.textContent.trim() &&
          getComputedStyle(label).fill !== getComputedStyle(shape).fill),
      mermaid:count('.vx-mermaid-graph svg'), flow:count('.vx-flowchartjs-graph svg'),
      wave:count('.vx-wavedrom-graph svg'), graphviz:count('.vx-graphviz-graph svg'),
      typst:count('.typst-block-container svg.typst-block'),
      plant:count('.vx-plantuml-graph, img[src^="https:"], img[src^="http:"]')};
  })())JS"))
                          .toMap();
  QCOMPARE(counts.value(QStringLiteral("math")).toInt(), 2);
  QVERIFY(counts.value(QStringLiteral("ascii")).toBool());
  QCOMPARE(counts.value(QStringLiteral("mermaid")).toInt(), 1);
  QVERIFY(counts.value(QStringLiteral("readable")).toBool());
  QCOMPARE(counts.value(QStringLiteral("flow")).toInt(), 2);
  QCOMPARE(counts.value(QStringLiteral("wave")).toInt(), 2);
  QCOMPARE(counts.value(QStringLiteral("graphviz")).toInt(), 8);
  QCOMPARE(counts.value(QStringLiteral("typst")).toInt(), m_typst.isAvailable() ? 1 : 0);
  QCOMPARE(counts.value(QStringLiteral("plant")).toInt(), 0);
  QVERIFY(!window.editor());
}

void TestAsciiDocViewWindow::printCurrentSurface_data() {
  QTest::addColumn<bool>("read");
  QTest::newRow("split-source") << false;
  QTest::newRow("reader") << true;
}

void TestAsciiDocViewWindow::printCurrentSurface() {
  QFETCH(bool, read);
  const auto buffer = openNote("= Print\n");
  QVERIFY(buffer.isValid());
  Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
  expose(window);
  QVERIFY(window.editor());
  window.append(QStringLiteral("\n*Unsaved print*\n"));
  if (read)
    window.setMode(ViewWindowMode::Read);
  else
    window.setLivePreviewEnabled(true);
  QVERIFY(window.ready());
  const auto output =
      m_directory.filePath(QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".pdf"));
  auto printer = QSharedPointer<QPrinter>::create();
  printer->setOutputFormat(QPrinter::PdfFormat);
  printer->setOutputFileName(output);
  QSignalSpy finished(window.reader(), &RenderedDocumentViewer::printFinished);
  window.printDocument(printer);
  if (read) {
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY(finished.first().first().toBool());
  } else {
    QVERIFY(finished.isEmpty());
  }
  QPdfDocument pdf;
  QCOMPARE(pdf.load(output), QPdfDocument::Error::None);
  QVERIFY(pdf.pageCount() > 0);
  // Qt rasterizes QWebEngineView::print; examine the live page for the printed text.
  const auto text = read ? window.evaluate(QStringLiteral("document.body.innerText")).toString()
                         : pdf.getAllText(0).text();
  QVERIFY2(text.contains(QStringLiteral("Unsaved print")), qPrintable(text));
  QCOMPARE(text.contains(QStringLiteral("*Unsaved print*")), !read);
  QVERIFY(window.isModified());
  QCOMPARE(readBytes(buffer.resolvedPath()), QByteArray("= Print\n"));
}

void TestAsciiDocViewWindow::highlightsInEditorAndReader() {
  const QByteArray source = "= Doc Title\n"
                            "\n"
                            "Hello *bold* world.\n"
                            "Second wrapped line.\n"
                            "\n"
                            "NOTE: Important note.\n"
                            "\n"
                            "|===\n"
                            "| Same | Same\n"
                            "|===\n";
  const auto buffer = openNote(source, QStringLiteral("highlights.adoc"));
  QVERIFY(buffer.isValid());

  {
    Window window(m_services, buffer, nullptr, ViewWindowMode::Edit);
    expose(window);
    QVERIFY(window.isCommentsSupported());
    auto provider = window.getCommentProvider();
    QVERIFY(provider);
    auto *highlightAct = window.findChild<QAction *>(QStringLiteral("asciidocHighlightSelection"));
    QVERIFY(highlightAct);
    QVERIFY(highlightAct->isVisible());
    QVERIFY(highlightAct->isEnabled());

    // Without selection in editor, Highlight is not in the context menu.
    QTRY_VERIFY(window.editor()->currentDocument());
    auto *edit = window.editor()->getTextEdit();
    const auto noSelItems = useEditorMenu(edit, edit->cursorRect().center());
    QVERIFY(!noSelItems.contains(QStringLiteral("Highlight")));

    // Context-menu highlight in Edit mode on the wrapped second line.
    const QString text = edit->toPlainText();
    const int start = static_cast<int>(text.indexOf(QStringLiteral("wrapped")));
    QVERIFY(start >= 0);
    auto cursor = edit->textCursor();
    cursor.setPosition(start);
    cursor.setPosition(start + 7, QTextCursor::KeepAnchor);
    edit->setTextCursor(cursor);
    bool highlightInSeparateGroup = false;
    const auto selItems =
        useEditorMenu(edit, edit->cursorRect().center(), QStringLiteral("Highlight"), false,
                      [&highlightInSeparateGroup](const QMenu &p_menu) {
                        const auto actions = p_menu.actions();
                        int idx = -1;
                        for (int i = 0; i < actions.size(); ++i) {
                          if (!actions.at(i)->isSeparator() &&
                              actions.at(i)->text().section(u'\t', 0, 0).remove(u'&') ==
                                  QStringLiteral("Highlight")) {
                            idx = i;
                            break;
                          }
                        }
                        highlightInSeparateGroup =
                            idx > 0 && actions.at(idx - 1)->isSeparator() &&
                            (idx + 1 == actions.size() || actions.at(idx + 1)->isSeparator());
                      });
    QVERIFY(selItems.contains(QStringLiteral("Highlight")));
    QVERIFY(highlightInSeparateGroup);
    QTRY_COMPARE(provider->getComments().m_comments.size(), 1);
    const auto first = provider->getComments().m_comments.first();
    QCOMPARE(first.m_anchor.value(QStringLiteral("type")).toString(), AsciiDocRangeAnchor::type());
    QCOMPARE(AsciiDocRangeAnchor::text(first.m_anchor), QStringLiteral("wrapped"));
    QVERIFY(!window.isModified());

    // Switch to Read mode and verify CSS highlight projects onto wrapped paragraph.
    window.setMode(ViewWindowMode::Read);
    QVERIFY(window.ready());
    QTRY_COMPARE(window.evaluate(QStringLiteral("CSS.highlights.size")).toInt(), 1);

    // Without selection in reader, Highlight is not in the context menu.
    auto *reader = window.reader();
    auto *surface = reader->focusProxy();
    QVERIFY(surface);
    QTest::mouseClick(surface, Qt::RightButton, Qt::NoModifier, surface->rect().center());
    QPointer<QMenu> noSelReaderMenu;
    QTRY_VERIFY((noSelReaderMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget())));
    for (auto *item : noSelReaderMenu->actions()) {
      QVERIFY(item->text() != QStringLiteral("Highlight"));
    }
    noSelReaderMenu->close();

    // Select inside the NOTE admonition and highlight it via the reader context menu.
    const auto notePoint =
        window
            .evaluate(
                QStringLiteral("(() => {"
                               "  const td = document.querySelector('.admonitionblock td.content');"
                               "  if (!td) return null;"
                               "  const range = document.createRange();"
                               "  range.selectNodeContents(td);"
                               "  const sel = window.getSelection();"
                               "  sel.removeAllRanges();"
                               "  sel.addRange(range);"
                               "  const r = td.getBoundingClientRect();"
                               "  return [r.left + r.width / 2, r.top + r.height / 2];"
                               "})()"))
            .toList();
    QCOMPARE(notePoint.size(), 2);
    QTRY_VERIFY(reader->hasSelection());
    QTest::mouseClick(surface, Qt::RightButton, Qt::NoModifier,
                      QPoint(qRound(notePoint[0].toDouble() * reader->zoomFactor()),
                             qRound(notePoint[1].toDouble() * reader->zoomFactor())));
    QPointer<QMenu> readerMenu;
    QTRY_VERIFY((readerMenu = qobject_cast<QMenu *>(QApplication::activePopupWidget())));
    QAction *readerHighlight = nullptr;
    for (auto *item : readerMenu->actions()) {
      if (item->text() == QStringLiteral("Highlight") && item->isEnabled()) {
        readerHighlight = item;
      }
    }
    QVERIFY(readerHighlight);
    readerHighlight->trigger();
    if (readerMenu) {
      readerMenu->close();
    }
    QTRY_COMPARE(provider->getComments().m_comments.size(), 2);
    QCOMPARE(AsciiDocRangeAnchor::text(provider->getComments().m_comments.at(1).m_anchor),
             QStringLiteral("Important note."));
    QVERIFY(!window.isModified());
    // Select the second "Same" cell in the table and trigger one-shot highlight.
    const bool selected =
        window
            .evaluate(QStringLiteral("(() => {"
                                     "  const cells = document.querySelectorAll('table.tableblock "
                                     "td, table.tableblock th');"
                                     "  if (cells.length < 2) return false;"
                                     "  const range = document.createRange();"
                                     "  range.selectNodeContents(cells[1]);"
                                     "  const sel = window.getSelection();"
                                     "  sel.removeAllRanges();"
                                     "  sel.addRange(range);"
                                     "  return true;"
                                     "})()"))
            .toBool();
    QVERIFY(selected);
    QTRY_VERIFY(window.reader()->hasSelection());
    highlightAct->trigger();
    QTRY_COMPARE(provider->getComments().m_comments.size(), 3);
    const auto third = provider->getComments().m_comments.at(2);
    QCOMPARE(AsciiDocRangeAnchor::text(third.m_anchor), QStringLiteral("Same"));
    const int thirdStart = AsciiDocRangeAnchor::start(third.m_anchor);
    QCOMPARE(thirdStart, QString::fromUtf8(source).lastIndexOf(QStringLiteral("Same")));

    QVERIFY(window.aboutToClose(true));
  }

  // Sidecar persisted and reloads cleanly on reopen.
  QTRY_VERIFY(!m_comments->isBusy(buffer.nodeId()));
  const auto loaded = m_comments->load(buffer.nodeId());
  QCOMPARE(loaded.m_status, CommentService::LoadResult::Status::Loaded);
  QCOMPARE(loaded.m_comments.m_comments.size(), 3);

  Window reopened(m_services, buffer, nullptr, ViewWindowMode::Read);
  expose(reopened);
  QVERIFY(reopened.ready());
  QCOMPARE(reopened.getCommentProvider()->getComments().m_comments.size(), 3);
  QTRY_VERIFY(reopened.evaluate(QStringLiteral("CSS.highlights.size")).toInt() >= 1);
  QVERIFY(reopened.aboutToClose(true));
}

} // namespace tests

int main(int argc, char **argv) {
  QTemporaryDir storage;
  if (!storage.isValid())
    return 1;
  const auto root = storage.path().toLocal8Bit();
  qputenv("TMP", root);
  qputenv("TEMP", root);
  qputenv("TMPDIR", root);
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  WebEngineProfileService::registerProtectedScheme();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  VxPdfSchemeHandler::registerScheme();
#endif
  QApplication app(argc, argv);
  tests::TestAsciiDocViewWindow test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_asciidocviewwindow.moc"
