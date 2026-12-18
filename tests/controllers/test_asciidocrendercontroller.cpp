#include <QtTest>

#include <QSemaphore>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <controllers/asciidocrendercontroller.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {
namespace {
// Hold the real executor. No renderer substitution, large input or timing assumptions.
class PoolGate {
public:
  PoolGate() {
    m_pool->setMaxThreadCount(1);
    m_worker = QtConcurrent::run([this]() {
      m_started.release();
      m_release.acquire();
    });
  }
  ~PoolGate() {
    m_release.release();
    m_worker.waitForFinished();
    m_pool->setMaxThreadCount(m_previousMaximum);
  }
  bool started() { return m_started.tryAcquire(1, 5000); }

private:
  QThreadPool *m_pool = QThreadPool::globalInstance();
  int m_previousMaximum = m_pool->maxThreadCount();
  QSemaphore m_started;
  QSemaphore m_release;
  QFuture<void> m_worker;
};

vte::AsciiDocDocumentPtr document(const QSignalSpy &p_spy) {
  return qvariant_cast<vte::AsciiDocDocumentPtr>(p_spy.last().at(1));
}

vte::AsciiDocHtmlResult result(const QSignalSpy &p_spy) {
  return qvariant_cast<vte::AsciiDocHtmlResult>(p_spy.last().at(2));
}
} // namespace

class TestAsciiDocRenderController : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void cleanupTestCase();
  void init();
  void cleanup();
  void directReadAndExactReuse();
  void latestWinsEvenForIdenticalSource();
  void invalidationAndDestructionReleaseSnapshots();
  void completedWorkLosesAuthorityOnRevisionAndReopen();
  void emptyAndFailureAreDistinct();
  void diagramAliasesPreserveLiteralSource();

private:
  Buffer2 openDocument();
  VxCoreContextHandle m_context = nullptr;
  HookManager m_hooks;
  std::unique_ptr<BufferService> m_buffers;
  ServiceLocator m_services;
  Buffer2 m_buffer;
};

void TestAsciiDocRenderController::initTestCase() {
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_buffers = std::make_unique<BufferService>(m_context, &m_hooks, AutoSavePolicy::None);
  m_services.registerService(m_buffers.get());
}

void TestAsciiDocRenderController::cleanupTestCase() {
  m_buffers.reset();
  if (m_context)
    vxcore_context_destroy(m_context);
}

Buffer2 TestAsciiDocRenderController::openDocument() {
  MemoryBufferSource source;
  source.address = QStringLiteral("vx://asciidoc-render");
  source.displayName = QStringLiteral("Render.adoc");
  source.editorType = QStringLiteral("asciidoc");
  return m_buffers->openMemoryBuffer(std::move(source));
}

void TestAsciiDocRenderController::init() {
  m_buffer = openDocument();
  QVERIFY(m_buffer.isValid());
}

void TestAsciiDocRenderController::cleanup() {
  if (m_buffer.isValid())
    QVERIFY(m_buffers->closeBuffer(m_buffer.id()));
}

void TestAsciiDocRenderController::directReadAndExactReuse() {
  AsciiDocRenderController controller(m_services, m_buffer);
  QSignalSpy rendered(&controller, &AsciiDocRenderController::rendered);
  const auto source = QStringLiteral("= Book\n\n[[intro]]\n== Introduction\n\n"
                                     "See <<intro>>. A\u00a0B \U00020000\n\n"
                                     "[source,cpp]\n----\nreturn 42;\n----\n");
  const auto first = controller.render(source, {});
  QVERIFY(controller.isCurrent(first));
  QVERIFY(rendered.isEmpty());
  QTRY_COMPARE(rendered.size(), 1);
  const auto tree = document(rendered);
  QVERIFY(tree);
  QCOMPARE(tree->source(), source);
  QCOMPARE(tree->headings().size(), 2);
  QCOMPARE(tree->headings().last().m_line, 3);
  const auto direct = result(rendered);
  QCOMPARE(direct.m_headingIds,
           QStringList({QStringLiteral("_doctitle"), QStringLiteral("intro")}));
  QCOMPARE(direct.m_resources.size(), 1);
  QCOMPARE(direct.m_resources.first().m_url, QStringLiteral("#intro"));
  QVERIFY(direct.m_html.contains(QStringLiteral("data-source-line=\"3\"")));
  QVERIFY(direct.m_styleSheet.isEmpty());

  vte::AsciiDocHtmlOptions options;
  options.m_syntaxTheme = vte::SyntaxHighlighting::resolveTheme(QStringLiteral("Breeze Light"));
  QVERIFY(options.m_syntaxTheme.isValid());
  options.m_headingIds = {QStringLiteral("title"), QStringLiteral("chapter")};
  const auto restyled = controller.render(source, options, tree);
  QVERIFY(!controller.isCurrent(first));
  QVERIFY(controller.isCurrent(restyled));
  QTRY_COMPARE(rendered.size(), 2);
  QCOMPARE(document(rendered).data(), tree.data());
  const auto updated = result(rendered);
  QCOMPARE(updated.m_headingIds, options.m_headingIds);
  QCOMPARE(updated.m_resources.size(), 1);
  QCOMPARE(updated.m_resources.first().m_url, QStringLiteral("#chapter"));
  QVERIFY(updated.m_styleSheet.contains(options.m_syntaxTheme.css));
  QVERIFY(updated.m_html.contains(options.m_syntaxTheme.className));

  auto changed = source;
  changed.replace(QChar(0x00a0), QLatin1Char(' '));
  QCOMPARE(changed.size(), source.size());
  controller.render(changed, {}, tree);
  QTRY_COMPARE(rendered.size(), 3);
  const auto reparsed = document(rendered);
  QVERIFY(reparsed && reparsed != tree);
  QCOMPARE(reparsed->source(), changed);
}

void TestAsciiDocRenderController::latestWinsEvenForIdenticalSource() {
  AsciiDocRenderController controller(m_services, m_buffer);
  QSignalSpy rendered(&controller, &AsciiDocRenderController::rendered);
  const auto source = QStringLiteral("= Same\n");
  QString last;
  {
    PoolGate gate;
    QVERIFY(gate.started());
    const auto first = controller.render(source, {});
    auto obsolete = vte::AsciiDocDocument::parse(QStringLiteral("= Obsolete\n"));
    QVERIFY(obsolete);
    const auto weak = obsolete.toWeakRef();
    const auto second = controller.render(obsolete->source(), {}, obsolete);
    obsolete.clear();
    QVERIFY(!weak.isNull());
    vte::AsciiDocHtmlOptions options;
    options.m_headingIds = {QStringLiteral("latest")};
    last = controller.render(source, options);
    options.m_headingIds.clear();
    QVERIFY(weak.isNull()); // Superseded pending input was never sent to the pool.
    QVERIFY(!controller.isCurrent(first));
    QVERIFY(!controller.isCurrent(second));
    QVERIFY(controller.isCurrent(last));
    QVERIFY(rendered.isEmpty());
  }
  QTRY_COMPARE(rendered.size(), 1);
  QCOMPARE(rendered.first().first().toString(), last);
  QVERIFY(document(rendered));
  QCOMPARE(document(rendered)->source(), source);
  QCOMPARE(result(rendered).m_headingIds, QStringList{QStringLiteral("latest")});

  // A completed native result is also stale after an identical-source rebind.
  const auto completed = controller.render(source, {});
  QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
  controller.invalidate();
  const auto replacement = controller.render(source, {});
  QVERIFY(!controller.isCurrent(completed));
  QTRY_COMPARE(rendered.size(), 2);
  QCOMPARE(rendered.last().first().toString(), replacement);
}

void TestAsciiDocRenderController::invalidationAndDestructionReleaseSnapshots() {
  AsciiDocRenderController controller(m_services, m_buffer);
  QSignalSpy rendered(&controller, &AsciiDocRenderController::rendered);
  auto active = vte::AsciiDocDocument::parse(QStringLiteral("= Active\n"));
  auto pending = vte::AsciiDocDocument::parse(QStringLiteral("= Pending\n"));
  auto retiring = vte::AsciiDocDocument::parse(QStringLiteral("= Retiring\n"));
  QVERIFY(active && pending && retiring);
  const auto activeRef = active.toWeakRef();
  const auto pendingRef = pending.toWeakRef();
  const auto retiringRef = retiring.toWeakRef();
  {
    PoolGate gate;
    QVERIFY(gate.started());
    controller.render(active->source(), {}, active);
    const auto token = controller.render(pending->source(), {}, pending);
    active.clear();
    pending.clear();
    controller.invalidate();
    controller.invalidate();
    QVERIFY(!controller.isCurrent(token));
    QVERIFY(pendingRef.isNull());
    QVERIFY(!activeRef.isNull());
    {
      AsciiDocRenderController other(m_services, m_buffer);
      QVERIFY(!other.render(retiring->source(), {}, retiring).isEmpty());
      retiring.clear();
    }
    QVERIFY(!retiringRef.isNull());
  }
  QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
  QCoreApplication::processEvents();
  QVERIFY(activeRef.isNull());
  QVERIFY(retiringRef.isNull());
  QVERIFY(rendered.isEmpty());
}

void TestAsciiDocRenderController::completedWorkLosesAuthorityOnRevisionAndReopen() {
  const auto source = QStringLiteral("= Same\n");
  AsciiDocRenderController old(m_services, m_buffer);
  QSignalSpy stale(&old, &AsciiDocRenderController::rendered);
  const auto beforeChange = old.render(source, {});
  QVERIFY(old.isCurrent(beforeChange));
  // The real job has finished; hold its watcher delivery on this event-loop turn.
  QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
  QVERIFY(m_buffer.setContentRaw(source.toUtf8()));
  QVERIFY(!old.isCurrent(beforeChange));
  QCoreApplication::processEvents();
  QVERIFY(stale.isEmpty());

  const auto beforeClose = old.render(source, {});
  QVERIFY(old.isCurrent(beforeClose));
  QVERIFY(QThreadPool::globalInstance()->waitForDone(5000));
  QVERIFY(m_buffers->closeBuffer(m_buffer.id()));
  m_buffer = openDocument();
  QVERIFY(m_buffer.isValid());
  QVERIFY(!old.isCurrent(beforeClose));
  QCoreApplication::processEvents();
  QVERIFY(stale.isEmpty());
  QVERIFY(old.render(source, {}).isEmpty());
  AsciiDocRenderController reopened(m_services, m_buffer);
  QSignalSpy rendered(&reopened, &AsciiDocRenderController::rendered);
  const auto current = reopened.render(source, {});
  QVERIFY(reopened.isCurrent(current));
  QVERIFY(!reopened.isCurrent(beforeClose));
  QTRY_COMPARE(rendered.size(), 1);
  QCOMPARE(rendered.first().first().toString(), current);
  QVERIFY(stale.isEmpty());
}

void TestAsciiDocRenderController::emptyAndFailureAreDistinct() {
  AsciiDocRenderController controller(m_services, m_buffer);
  QSignalSpy rendered(&controller, &AsciiDocRenderController::rendered);
  vte::AsciiDocHtmlOptions bad;
  bad.m_headingIds = {QStringLiteral("invalid id")};
  controller.render(QStringLiteral("= Title\n"), bad);
  QTRY_COMPARE(rendered.size(), 1);
  QVERIFY(document(rendered));
  QVERIFY(result(rendered).m_html.isNull());
  controller.render({}, {});
  QTRY_COMPARE(rendered.size(), 2);
  QVERIFY(document(rendered));
  const auto empty = result(rendered);
  QVERIFY(empty.m_html.isEmpty());
  QVERIFY(!empty.m_html.isNull());
  QVERIFY(empty.m_headingIds.isEmpty());
}

void TestAsciiDocRenderController::diagramAliasesPreserveLiteralSource() {
  AsciiDocRenderController controller(m_services, m_buffer);
  QSignalSpy rendered(&controller, &AsciiDocRenderController::rendered);
  vte::AsciiDocHtmlOptions options;
  options.m_diagramLanguages = AsciiDocRenderController::diagramLanguages();
  options.m_syntaxTheme = vte::SyntaxHighlighting::resolveTheme(QStringLiteral("Breeze Light"));
  QVERIFY(options.m_syntaxTheme.isValid());
  const auto expected =
      QStringLiteral("mermaid flow flowchart wavedrom wave graphviz dot neato "
                     "twopi circo fdp patchwork osage plantuml puml typst mathjax")
          .split(QLatin1Char(' '));
  QCOMPARE(options.m_diagramLanguages.size(), expected.size());
  QString source;
  for (const auto &language : expected) {
    QVERIFY2(options.m_diagramLanguages.contains(language), qPrintable(language));
    source += QStringLiteral("[source,%1]\n----\nA < B & C\n----\n\n").arg(language);
  }
  controller.render(source, options);
  QTRY_COMPARE(rendered.size(), 1);
  const auto html = result(rendered);
  QVERIFY(html.m_styleSheet.isEmpty());
  QCOMPARE(html.m_html.count(QStringLiteral("A &lt; B &amp; C")), expected.size());
  for (const auto &language : expected)
    QVERIFY(html.m_html.contains(QStringLiteral("lang-%1\"").arg(language)));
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
  QCoreApplication app(argc, argv);
  tests::TestAsciiDocRenderController test;
  return QTest::qExec(&test, argc, argv);
}

#include "test_asciidocrendercontroller.moc"
