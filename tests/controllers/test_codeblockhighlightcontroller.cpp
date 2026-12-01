#include <QtTest>

#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <controllers/codeblockhighlightcontroller.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/syncworkqueuemanager.h>
#include <vxcore/vxcore.h>
#include <widgets/editors/markdownvieweradapter.h>

using namespace vnotex;

namespace tests {
namespace {
// Hold the actual shared executor; all results still come from the production engine.
class PoolBlocker {
public:
  PoolBlocker() : m_maximum(QThreadPool::globalInstance()->maxThreadCount()) {
    QThreadPool::globalInstance()->setMaxThreadCount(1);
    m_future = QtConcurrent::run([this]() {
      m_started.release();
      m_release.acquire();
    });
    m_running = m_started.tryAcquire(1, 10000);
  }
  ~PoolBlocker() {
    unblock();
    m_future.waitForFinished();
    QThreadPool::globalInstance()->setMaxThreadCount(m_maximum);
  }
  bool started() const { return m_running; }
  void unblock() {
    if (!m_unblocked) {
      m_unblocked = true;
      m_release.release();
    }
  }

private:
  int m_maximum;
  QSemaphore m_started;
  QSemaphore m_release;
  QFuture<void> m_future;
  bool m_running = false;
  bool m_unblocked = false;
};

QJsonObject block(const QString &p_text = QStringLiteral("int answer = 42;\n"),
                  const QString &p_language = QStringLiteral("cpp"),
                  const QString &p_id = QStringLiteral("block")) {
  return {{QStringLiteral("id"), p_id},
          {QStringLiteral("language"), p_language},
          {QStringLiteral("text"), p_text}};
}

QJsonObject result(const QSignalSpy &p_spy, qsizetype p_index) {
  return p_spy.at(p_index).at(2).toJsonObject();
}

QString status(const QSignalSpy &p_spy, qsizetype p_index) {
  return result(p_spy, p_index).value(QStringLiteral("status")).toString();
}
} // namespace

class TestCodeBlockHighlightController : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void cleanupTestCase();
  void sharedEngineRangesAndStyles();
  void invalidThemeFailsWithoutPartialOutput();
  void zeroBlocksAndSequentialCss();
  void oversizedSingleBlockIsNotTruncated();
  void invalidBatches_data();
  void invalidBatches();
  void latestPendingSettlesExactlyOnce();
  void generationAndPageRetirement();
  void themeRevisionRejectsLateTokens();
  void reentrantCancellationKeepsLatest();
  void completionCanSubmitNextBatch();
  void protectedAuthorizationAndDelivery();
  void protectedLockDropsPendingAndDrains();
  void destroyedControllerKeepsProtectedBarrier();
  void adapterOutcomesAndSavedContent();
  void sourceReplacementRetiresCaptureReentrantly();
  void adapterRetiredGenerationControl();
  void adapterProtectedRevokeRetiresCapture();
  void protectedZeroBlockCompletionRequiresAuthorization();

private:
  ServiceLocator m_services;
  QTemporaryDir m_directory;
  VxCoreContextHandle m_context = nullptr;
  HookManager m_hooks;
  NotebookIoGate m_gate;
  SyncWorkQueueManager m_queues;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  QString m_notebook;
  Buffer2 m_private;
  vte::SyntaxHighlighting::ThemeSnapshot m_theme;
};

void TestCodeBlockHighlightController::initTestCase() {
  QVERIFY(m_directory.isValid());
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(&m_hooks);
  m_notebooks->setNotebookIoGate(&m_gate);
  m_buffers = std::make_unique<BufferService>(m_context, &m_hooks, &m_gate, AutoSavePolicy::None);
  m_buffers->setSyncWorkQueueManager(&m_queues);
  m_services.registerService(m_buffers.get());
  m_services.registerService(&m_hooks);
  m_theme = vte::SyntaxHighlighting::resolveTheme({});
  QVERIFY(m_theme.isValid());

  m_notebook = m_notebooks->createNotebook(m_directory.filePath(QStringLiteral("notebook")),
                                           QStringLiteral("{\"name\":\"Native syntax\"}"),
                                           NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  const QByteArray password("native-syntax-controller-password");
  QString node;
  QCOMPARE(QtConcurrent::run([&]() -> VxCoreError {
             auto setup = m_notebooks->prepareNotebookEncryption(m_notebook, {}, password);
             if (!setup.isValid())
               return setup.m_error;
             auto maintenance = m_queues.tryAcquireMaintenance({m_notebook});
             if (!maintenance.isValid())
               return VXCORE_ERR_INVALID_STATE;
             NotebookIoGate::ScopedLock lock(m_gate, m_notebook);
             const auto error = m_notebooks->commitNotebookEncryption(setup);
             return error == VXCORE_OK
                        ? m_notebooks->createEncryptedNote(
                              m_notebook, {}, QStringLiteral("private.md"),
                              QStringLiteral("markdown"), QByteArrayLiteral("# Private\n"), &node)
                        : error;
           }).result(),
           VXCORE_OK);
  QCOMPARE(m_notebooks->lockAllEncryption(), VXCORE_OK);
  QCOMPARE(QtConcurrent::run([&]() {
             return m_notebooks->unlockNoteEncryption(m_notebook, QStringLiteral("private.md.vne"),
                                                      password);
           }).result(),
           VXCORE_OK);
  m_private = m_buffers->openBufferByNodeId(node);
  QVERIFY(m_private.isValid());
  QVERIFY(m_private.isEncrypted());
}

void TestCodeBlockHighlightController::cleanupTestCase() {
  if (m_buffers) {
    m_buffers->cancelProtectedLocking();
    QTRY_VERIFY(m_buffers->protectedOperationsIdle());
    m_buffers->closeBuffer(m_private.id());
  }
  if (m_notebooks && !m_notebook.isEmpty())
    m_notebooks->closeNotebook(m_notebook);
  m_buffers.reset();
  m_notebooks.reset();
  if (m_context)
    vxcore_context_destroy(m_context);
}

void TestCodeBlockHighlightController::invalidThemeFailsWithoutPartialOutput() {
  CodeBlockHighlightController controller(&m_services, {});
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("invalid-theme"));
  controller.highlight(QStringLiteral("invalid-theme"), QStringLiteral("invalid-theme"), {block()});
  QTRY_COMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("error"));
  QVERIFY(!result(replies, 0).value(QStringLiteral("error")).toString().isEmpty());
  QVERIFY(result(replies, 0).value(QStringLiteral("blocks")).toArray().isEmpty());
  QVERIFY(result(replies, 0).value(QStringLiteral("css")).toString().isEmpty());
  controller.setTheme(m_theme);
  controller.setDocument(QStringLiteral("recovered"));
  controller.highlight(QStringLiteral("recovered"), QStringLiteral("recovered"), {block()});
  QTRY_COMPARE(replies.size(), 2);
  QCOMPARE(status(replies, 1), QStringLiteral("success"));
}

void TestCodeBlockHighlightController::sharedEngineRangesAndStyles() {
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("document"));
  const auto source = QString::fromUtf8("/* multiline\r\n\t\xf0\x9f\x98\x80 <script>& */\n"
                                        "const char *name = \"native\";\r\n\n");
  controller.highlight(QStringLiteral("request"), QStringLiteral("document"), {block(source)});
  QTRY_COMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("success"));
  const auto actual = result(replies, 0);
  const auto rendered = actual.value(QStringLiteral("blocks")).toArray().first().toObject();
  vte::SyntaxHighlighting syntax(m_theme);
  const auto expected = syntax.highlight(QStringView(source), QStringLiteral("cpp"));
  QVERIFY(expected.error.isEmpty());
  QVERIFY(!expected.tokens.isEmpty());
  QJsonArray tokens;
  for (const auto &token : expected.tokens)
    tokens.append(QJsonArray{qint64(token.offset), qint64(token.length), token.styleIndex});
  QJsonArray styles;
  for (const auto &style : expected.styles)
    styles.append(style.className);
  QCOMPARE(rendered.value(QStringLiteral("tokens")).toArray(), tokens);
  QCOMPARE(rendered.value(QStringLiteral("styles")).toArray(), styles);
  QCOMPARE(actual.value(QStringLiteral("themeClass")).toString(), m_theme.className);
  QVERIFY(actual.value(QStringLiteral("css")).toString().contains(expected.css));
  QVERIFY(controller.styleSheet().contains(expected.css));
  QVERIFY(!rendered.contains(QStringLiteral("text")));
  QVERIFY(!actual.value(QStringLiteral("css")).toString().contains(QStringLiteral("<script>")));
  QVERIFY(!controller.isBusy());
}

void TestCodeBlockHighlightController::zeroBlocksAndSequentialCss() {
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("document"));
  controller.highlight(QStringLiteral("zero"), QStringLiteral("document"), {});
  QTRY_COMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("success"));
  QVERIFY(result(replies, 0).value(QStringLiteral("blocks")).toArray().isEmpty());
  QCOMPARE(controller.styleSheet(), m_theme.css);
  controller.highlight(QStringLiteral("cpp"), QStringLiteral("document"), {block()});
  QTRY_COMPARE(replies.size(), 2);
  const auto cppCss = result(replies, 1).value(QStringLiteral("css")).toString();
  controller.highlight(
      QStringLiteral("python"), QStringLiteral("document"),
      {block(QStringLiteral("def example():\n    return True\n"), QStringLiteral("python"))});
  QTRY_COMPARE(replies.size(), 3);
  QVERIFY(controller.styleSheet().startsWith(cppCss));
  const auto accumulatedCss = controller.styleSheet();
  controller.highlight(QStringLiteral("plain"), QStringLiteral("document"),
                       {block(QStringLiteral("<&>\t\r\n"), QStringLiteral("unknown-native-tag")),
                        block({}, {}, QStringLiteral("empty"))});
  QTRY_COMPARE(replies.size(), 4);
  QCOMPARE(status(replies, 3), QStringLiteral("success"));
  for (const auto &value : result(replies, 3).value(QStringLiteral("blocks")).toArray())
    QVERIFY(value.toObject().value(QStringLiteral("tokens")).toArray().isEmpty());
  QCOMPARE(controller.styleSheet(), accumulatedCss);
  controller.setDocument(QStringLiteral("next"));
  QCOMPARE(controller.styleSheet(), m_theme.css);
}

void TestCodeBlockHighlightController::oversizedSingleBlockIsNotTruncated() {
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("large"));
  const auto source =
      QStringLiteral("// A complete source line with tabs\t and punctuation <&>.\r\n")
          .repeated(5000) +
      QStringLiteral("int tail = 42;");
  QVERIFY(source.size() > 256 * 1024);
  controller.highlight(QStringLiteral("whole"), QStringLiteral("large"), {block(source)});
  QTRY_COMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("success"));
  const auto tokens = result(replies, 0)
                          .value(QStringLiteral("blocks"))
                          .toArray()
                          .first()
                          .toObject()
                          .value(QStringLiteral("tokens"))
                          .toArray();
  QVERIFY(!tokens.isEmpty());
  const auto tail = tokens.last().toArray();
  QVERIFY(tail.at(0).toInteger() >= source.size() - 14);
  QVERIFY(tail.at(0).toInteger() + tail.at(1).toInteger() <= source.size());
}

void TestCodeBlockHighlightController::invalidBatches_data() {
  QTest::addColumn<QString>("requestId");
  QTest::addColumn<QJsonArray>("blocks");
  QTest::newRow("empty-request") << QString() << QJsonArray{block()};
  QTest::newRow("long-request") << QString(257, QLatin1Char('a')) << QJsonArray{block()};
  QTest::newRow("duplicate-block") << QStringLiteral("duplicate") << QJsonArray{block(), block()};
  QTest::newRow("long-language") << QStringLiteral("language")
                                 << QJsonArray{block({}, QString(257, QLatin1Char('a')))};
  auto wrongText = block();
  wrongText.insert(QStringLiteral("text"), 42);
  QTest::newRow("non-string-source") << QStringLiteral("wrong-type") << QJsonArray{wrongText};
  QTest::newRow("non-object-block") << QStringLiteral("wrong-block") << QJsonArray{42};
  QJsonArray many;
  for (int idx = 0; idx <= CodeBlockHighlightController::c_maxBlocks; ++idx)
    many.append(block({}, {}, QString::number(idx)));
  QTest::newRow("block-count") << QStringLiteral("many") << many;
  const QString half(CodeBlockHighlightController::c_maxSourceUnits / 2 + 1, QLatin1Char('a'));
  QTest::newRow("aggregate-source")
      << QStringLiteral("aggregate")
      << QJsonArray{block(half), block(half, {}, QStringLiteral("second"))};
}

void TestCodeBlockHighlightController::invalidBatches() {
  QFETCH(QString, requestId);
  QFETCH(QJsonArray, blocks);
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("invalid"));
  controller.highlight(requestId, QStringLiteral("invalid"), blocks);
  QCOMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("error"));
  QVERIFY(!result(replies, 0).value(QStringLiteral("error")).toString().isEmpty());
  QVERIFY(result(replies, 0).value(QStringLiteral("blocks")).toArray().isEmpty());
  QVERIFY(!controller.isBusy());
  controller.setDocument(QStringLiteral("recovery"));
  controller.highlight(QStringLiteral("valid"), QStringLiteral("recovery"), {block()});
  QTRY_COMPARE(replies.size(), 2);
  QCOMPARE(status(replies, 1), QStringLiteral("success"));
}

void TestCodeBlockHighlightController::latestPendingSettlesExactlyOnce() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  QSignalSpy drained(&controller, &CodeBlockHighlightController::drained);
  controller.setDocument(QStringLiteral("document"));
  controller.highlight(QStringLiteral("first"), QStringLiteral("document"), {block()});
  controller.highlight(QStringLiteral("middle"), QStringLiteral("document"), {block()});
  controller.highlight(QStringLiteral("latest"), QStringLiteral("document"), {block()});
  controller.highlight(QStringLiteral("latest"), QStringLiteral("document"), {block()});
  QCOMPARE(replies.size(), 2);
  QCOMPARE(replies.at(0).at(0).toString(), QStringLiteral("first"));
  QCOMPARE(replies.at(1).at(0).toString(), QStringLiteral("middle"));
  for (qsizetype idx = 0; idx < replies.size(); ++idx) {
    QCOMPARE(status(replies, idx), QStringLiteral("cancelled"));
    QVERIFY(result(replies, idx).value(QStringLiteral("blocks")).toArray().isEmpty());
    QVERIFY(result(replies, idx).value(QStringLiteral("css")).toString().isEmpty());
  }
  QVERIFY(controller.isBusy());
  QCOMPARE(drained.size(), 0);
  pool.unblock();
  QTRY_COMPARE(replies.size(), 3);
  QCOMPARE(replies.last().at(0).toString(), QStringLiteral("latest"));
  QCOMPARE(status(replies, 2), QStringLiteral("success"));
  QTRY_COMPARE(drained.size(), 1);
  controller.highlight(QStringLiteral("latest"), QStringLiteral("document"), {block()});
  QCOMPARE(replies.size(), 3);
}

void TestCodeBlockHighlightController::generationAndPageRetirement() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("old"));
  controller.highlight(QStringLiteral("old-request"), QStringLiteral("old"), {block()});
  controller.setDocument(QStringLiteral("new"));
  QCOMPARE(replies.size(), 1);
  QCOMPARE(replies.first().at(1).toString(), QStringLiteral("old"));
  QCOMPARE(status(replies, 0), QStringLiteral("cancelled"));
  controller.highlight(QStringLiteral("queued"), QStringLiteral("new"), {block()});
  controller.resetPage();
  QCOMPARE(replies.size(), 1); // The retired page gets no additional control or token payload.
  controller.setDocument(QStringLiteral("fresh-page"));
  controller.highlight(QStringLiteral("fresh"), QStringLiteral("fresh-page"), {block()});
  pool.unblock();
  QTRY_COMPARE(replies.size(), 2);
  QCOMPARE(replies.last().at(1).toString(), QStringLiteral("fresh-page"));
  QCOMPARE(status(replies, 1), QStringLiteral("success"));
  QTRY_VERIFY(!controller.isBusy());
}

void TestCodeBlockHighlightController::themeRevisionRejectsLateTokens() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("light"));
  controller.highlight(QStringLiteral("light-request"), QStringLiteral("light"), {block()});
  const auto dark = vte::SyntaxHighlighting::resolveTheme({}, true);
  QVERIFY(dark.isValid());
  QVERIFY(dark.className != m_theme.className);
  controller.setTheme(dark);
  QCOMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("cancelled"));
  QCOMPARE(controller.styleSheet(), dark.css);
  controller.setDocument(QStringLiteral("dark"));
  controller.highlight(QStringLiteral("dark-request"), QStringLiteral("dark"), {block()});
  pool.unblock();
  QTRY_COMPARE(replies.size(), 2);
  QCOMPARE(status(replies, 1), QStringLiteral("success"));
  QCOMPARE(result(replies, 1).value(QStringLiteral("themeClass")).toString(), dark.className);
  QVERIFY(controller.styleSheet().startsWith(dark.css));
}

void TestCodeBlockHighlightController::reentrantCancellationKeepsLatest() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setDocument(QStringLiteral("document"));
  connect(&controller, &CodeBlockHighlightController::highlighted, this,
          [&](const QString &p_id, const QString &, const QJsonObject &) {
            if (p_id == QStringLiteral("first"))
              controller.highlight(QStringLiteral("nested"), QStringLiteral("document"), {block()});
          });
  controller.highlight(QStringLiteral("first"), QStringLiteral("document"), {block()});
  controller.highlight(QStringLiteral("outer"), QStringLiteral("document"), {block()});
  QCOMPARE(replies.size(), 2);
  QCOMPARE(replies.last().at(0).toString(), QStringLiteral("outer"));
  QCOMPARE(status(replies, 1), QStringLiteral("cancelled"));
  pool.unblock();
  QTRY_COMPARE(replies.size(), 3);
  QCOMPARE(replies.last().at(0).toString(), QStringLiteral("nested"));
  QCOMPARE(status(replies, 2), QStringLiteral("success"));
}

void TestCodeBlockHighlightController::completionCanSubmitNextBatch() {
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  QSignalSpy drained(&controller, &CodeBlockHighlightController::drained);
  controller.setDocument(QStringLiteral("document"));
  connect(&controller, &CodeBlockHighlightController::highlighted, this,
          [&](const QString &p_id, const QString &, const QJsonObject &) {
            if (p_id == QStringLiteral("first")) {
              controller.highlight(QStringLiteral("next"), QStringLiteral("document"), {block()});
              QCoreApplication::processEvents();
            }
          });
  controller.highlight(QStringLiteral("first"), QStringLiteral("document"), {block()});
  QTRY_COMPARE(replies.size(), 2);
  QCOMPARE(status(replies, 0), QStringLiteral("success"));
  QCOMPARE(status(replies, 1), QStringLiteral("success"));
  QTRY_COMPARE(drained.size(), 1);
}

void TestCodeBlockHighlightController::protectedAuthorizationAndDelivery() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  controller.setProtectedView(true);
  controller.setDocument(QStringLiteral("unbound"));
  controller.highlight(QStringLiteral("unbound"), QStringLiteral("unbound"), {block()});
  QCOMPARE(status(replies, 0), QStringLiteral("cancelled"));
  bool authorized = false;
  controller.setProtectedContext(m_private, [&]() { return authorized; });
  controller.setDocument(QStringLiteral("denied"));
  controller.highlight(QStringLiteral("denied"), QStringLiteral("denied"), {block()});
  QCOMPARE(status(replies, 1), QStringLiteral("cancelled"));
  QVERIFY(m_buffers->protectedOperationsIdle());
  authorized = true;
  controller.setDocument(QStringLiteral("admitted"));
  controller.highlight(QStringLiteral("admitted"), QStringLiteral("admitted"), {block()});
  QVERIFY(!m_buffers->protectedBufferOperationsIdle(m_private.id()));
  authorized = false;
  pool.unblock();
  QTRY_COMPARE(replies.size(), 3);
  QCOMPARE(status(replies, 2), QStringLiteral("cancelled"));
  QVERIFY(result(replies, 2).value(QStringLiteral("blocks")).toArray().isEmpty());
  QTRY_VERIFY(m_buffers->protectedOperationsIdle());
}

void TestCodeBlockHighlightController::protectedLockDropsPendingAndDrains() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  CodeBlockHighlightController controller(&m_services, m_theme);
  QSignalSpy replies(&controller, &CodeBlockHighlightController::highlighted);
  QSignalSpy drained(&controller, &CodeBlockHighlightController::drained);
  bool idleAtDrain = false;
  connect(&controller, &CodeBlockHighlightController::drained, this,
          [&]() { idleAtDrain = m_buffers->protectedOperationsIdle(); });
  controller.setProtectedView(true);
  controller.setProtectedContext(m_private, []() { return true; });
  controller.setDocument(QStringLiteral("protected"));
  controller.highlight(QStringLiteral("active"), QStringLiteral("protected"), {block()});
  controller.highlight(QStringLiteral("pending"), QStringLiteral("protected"), {block()});
  QVERIFY(m_buffers->beginProtectedLocking());
  const auto restore = qScopeGuard([&]() { m_buffers->cancelProtectedLocking(); });
  QCOMPARE(replies.size(), 2);
  QCOMPARE(status(replies, 0), QStringLiteral("cancelled"));
  QCOMPARE(status(replies, 1), QStringLiteral("cancelled"));
  QVERIFY(!m_buffers->protectedOperationsIdle());
  QVERIFY(controller.isBusy());
  QCOMPARE(drained.size(), 0);
  pool.unblock();
  QTRY_COMPARE(drained.size(), 1);
  QVERIFY(idleAtDrain);
  QCOMPARE(replies.size(), 2);
  m_buffers->cancelProtectedLocking();
  controller.setDocument(QStringLiteral("still-revoked"));
  controller.highlight(QStringLiteral("refused"), QStringLiteral("still-revoked"), {block()});
  QCOMPARE(status(replies, 2), QStringLiteral("cancelled"));
  controller.setProtectedContext(m_private, []() { return true; });
  controller.setDocument(QStringLiteral("rebound"));
  controller.highlight(QStringLiteral("rebound"), QStringLiteral("rebound"), {block()});
  QTRY_COMPARE(replies.size(), 4);
  QCOMPARE(status(replies, 3), QStringLiteral("success"));
}

void TestCodeBlockHighlightController::destroyedControllerKeepsProtectedBarrier() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  auto controller = std::make_unique<CodeBlockHighlightController>(&m_services, m_theme);
  controller->setProtectedView(true);
  controller->setProtectedContext(m_private, []() { return true; });
  controller->setDocument(QStringLiteral("protected"));
  controller->highlight(QStringLiteral("owned"), QStringLiteral("protected"), {block()});
  QVERIFY(!m_buffers->protectedOperationsIdle());
  controller.reset();
  QVERIFY(!m_buffers->protectedOperationsIdle());
  QVERIFY(m_buffers->beginProtectedLocking());
  const auto restore = qScopeGuard([&]() { m_buffers->cancelProtectedLocking(); });
  pool.unblock();
  QTRY_VERIFY(m_buffers->protectedOperationsIdle());
}

void TestCodeBlockHighlightController::sourceReplacementRetiresCaptureReentrantly() {
  MarkdownViewerAdapter adapter(m_services);
  QSignalSpy content(&adapter, &MarkdownViewerAdapter::contentReady);
  adapter.setReady(true);
  adapter.setRenderedHtml(QStringLiteral("saved"), QStringLiteral("<p>Saved</p>"));
  adapter.setWorkFinished(QStringLiteral("saved"));
  adapter.saveContent();
  connect(&adapter, &MarkdownViewerAdapter::contentReady, this, [&]() {
    adapter.setRenderedHtml(QStringLiteral("nested"), QStringLiteral("<p>Nested</p>"));
    adapter.setWorkFinished(QStringLiteral("nested"));
  });
  adapter.setRenderedHtml(QStringLiteral("outer"), QStringLiteral("<p>Outer</p>"));
  QCOMPARE(content.size(), 1);
  QVERIFY(content.first().at(2).toString().isEmpty());
  QCOMPARE(adapter.documentGeneration(), QStringLiteral("nested"));
  QVERIFY(adapter.isDocumentReady());
  adapter.setSavedContent(QStringLiteral("saved"), {}, {}, QStringLiteral("stale"), {});
  QCOMPARE(content.size(), 1);
}

void TestCodeBlockHighlightController::adapterOutcomesAndSavedContent() {
  MarkdownViewerAdapter adapter(m_services);
  QSignalSpy replies(&adapter, &MarkdownViewerAdapter::codeBlocksHighlighted);
  QSignalSpy finished(&adapter, &MarkdownViewerAdapter::workFinished);
  QSignalSpy failed(&adapter, &MarkdownViewerAdapter::workFailed);
  QSignalSpy cancelled(&adapter, &MarkdownViewerAdapter::workCancelled);
  QSignalSpy content(&adapter, &MarkdownViewerAdapter::contentReady);
  adapter.setRenderedHtml(QStringLiteral("failed"), QStringLiteral("<pre><code>x</code></pre>"));
  adapter.highlightCodeBlocks(QStringLiteral("not-ready"), QStringLiteral("failed"), {block()});
  QCOMPARE(replies.size(), 0);
  adapter.setReady(true);
  QVERIFY(!adapter.isDocumentReady());
  adapter.highlightCodeBlocks(QStringLiteral("ready-channel"), QStringLiteral("failed"), {block()});
  QTRY_COMPARE(replies.size(), 1);
  QCOMPARE(status(replies, 0), QStringLiteral("success"));
  adapter.setWorkFailed(QStringLiteral("failed"), QStringLiteral("Visible native failure"));
  adapter.setWorkFailed(QStringLiteral("failed"), QStringLiteral("Duplicate"));
  adapter.setWorkCancelled(QStringLiteral("failed"));
  adapter.setWorkFinished(QStringLiteral("failed"));
  QCOMPARE(failed.size(), 1);
  QCOMPARE(failed.first().first().toString(), QStringLiteral("Visible native failure"));
  QCOMPARE(finished.size(), 0);
  QCOMPARE(cancelled.size(), 0);
  QVERIFY(!adapter.isDocumentReady());
  adapter.setRenderedHtml(QStringLiteral("cancelled"), QStringLiteral("<p>Cancelled</p>"));
  adapter.setWorkCancelled(QStringLiteral("cancelled"));
  adapter.setWorkCancelled(QStringLiteral("cancelled"));
  adapter.setWorkFinished(QStringLiteral("cancelled"));
  QCOMPARE(cancelled.size(), 1);
  QVERIFY(!adapter.isDocumentReady());
  adapter.setRenderedHtml(QStringLiteral("success"), QStringLiteral("<p>Success</p>"));
  adapter.setWorkFailed(QStringLiteral("failed"), QStringLiteral("Stale"));
  adapter.setWorkFinished(QStringLiteral("success"));
  adapter.setWorkFinished(QStringLiteral("success"));
  QCOMPARE(finished.size(), 1);
  QVERIFY(adapter.isDocumentReady());
  adapter.saveContent();
  adapter.reset();
  QCOMPARE(content.size(), 1);
  QVERIFY(content.first().at(2).toString().isEmpty());
  adapter.setSavedContent(QStringLiteral("success"), {}, {}, QStringLiteral("stale"), {});
  QCOMPARE(content.size(), 1);
  adapter.setReady(true);
  adapter.setRenderedHtml(QStringLiteral("fresh"), QStringLiteral("<p>Fresh</p>"));
  adapter.setWorkFinished(QStringLiteral("fresh"));
  adapter.saveContent();
  adapter.setSavedContent(QStringLiteral("fresh"), QStringLiteral("head"), QStringLiteral("style"),
                          QStringLiteral("body"), QStringLiteral("classes"));
  QCOMPARE(content.size(), 2);
  QCOMPARE(content.last().at(2).toString(), QStringLiteral("body"));
  adapter.setSavedContent(QStringLiteral("fresh"), {}, {}, QStringLiteral("duplicate"), {});
  QCOMPARE(content.size(), 2);
}

void TestCodeBlockHighlightController::adapterRetiredGenerationControl() {
  PoolBlocker pool;
  QVERIFY(pool.started());
  MarkdownViewerAdapter adapter(m_services);
  QSignalSpy replies(&adapter, &MarkdownViewerAdapter::codeBlocksHighlighted);
  adapter.setReady(true);
  adapter.setRenderedHtml(QStringLiteral("old"), QStringLiteral("<p>Old</p>"));
  adapter.highlightCodeBlocks(QStringLiteral("old"), QStringLiteral("old"), {block()});
  adapter.setRenderedHtml(QStringLiteral("new"), QStringLiteral("<p>New</p>"));
  QCOMPARE(adapter.documentGeneration(), QStringLiteral("new"));
  QCOMPARE(replies.size(), 1);
  QCOMPARE(replies.first().at(1).toString(), QStringLiteral("old"));
  QCOMPARE(status(replies, 0), QStringLiteral("cancelled"));
  adapter.highlightCodeBlocks(QStringLiteral("new"), QStringLiteral("new"), {block()});
  pool.unblock();
  QTRY_COMPARE(replies.size(), 2);
  QCOMPARE(replies.last().at(1).toString(), QStringLiteral("new"));
  QCOMPARE(status(replies, 1), QStringLiteral("success"));
  QVERIFY(adapter.syntaxStyleSheet().contains(
      result(replies, 1).value(QStringLiteral("css")).toString()));
  adapter.setWorkFinished(QStringLiteral("new"));
  QVERIFY(adapter.isDocumentReady());
}

void TestCodeBlockHighlightController::protectedZeroBlockCompletionRequiresAuthorization() {
  MarkdownViewerAdapter adapter(m_services);
  QSignalSpy finished(&adapter, &MarkdownViewerAdapter::workFinished);
  QSignalSpy cancelled(&adapter, &MarkdownViewerAdapter::workCancelled);
  adapter.setProtectedView(true);
  adapter.setProtectedSyntaxContext(m_private, []() { return true; });
  adapter.setReady(true);
  adapter.setRenderedHtml(QStringLiteral("zero"), QStringLiteral("<p>No code</p>"));
  QVERIFY(m_buffers->beginProtectedLocking());
  const auto restore = qScopeGuard([&]() { m_buffers->cancelProtectedLocking(); });
  adapter.setWorkFinished(QStringLiteral("zero"));
  adapter.setWorkFinished(QStringLiteral("zero"));
  QCOMPARE(finished.size(), 0);
  QCOMPARE(cancelled.size(), 1);
  QVERIFY(!adapter.isDocumentReady());
}

void TestCodeBlockHighlightController::adapterProtectedRevokeRetiresCapture() {
  MarkdownViewerAdapter adapter(m_services);
  QSignalSpy content(&adapter, &MarkdownViewerAdapter::contentReady);
  adapter.setProtectedView(true);
  adapter.setProtectedSyntaxContext(m_private, []() { return true; });
  adapter.setReady(true);
  adapter.setRenderedHtml(QStringLiteral("protected"), QStringLiteral("<p>Protected</p>"));
  adapter.setWorkFinished(QStringLiteral("protected"));
  QVERIFY(adapter.isDocumentReady());
  adapter.saveContent();
  adapter.revokeProtectedSyntax();
  QCOMPARE(content.size(), 1);
  QVERIFY(content.first().at(2).toString().isEmpty());
  QVERIFY(!adapter.isDocumentReady());
  adapter.setSavedContent(QStringLiteral("protected"), {}, {}, QStringLiteral("late"), {});
  QCOMPARE(content.size(), 1);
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
  QCoreApplication app(argc, argv);
  tests::TestCodeBlockHighlightController test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_codeblockhighlightcontroller.moc"
