#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <controllers/notelinkcontroller.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <memory>
#include <vxcore/vxcore.h>

using namespace vnotex;

class TestNoteLinkController : public QObject {
  Q_OBJECT
private slots:
  void init();
  void cleanup();
  void registeredNavigationKeepsIdentityAndOpenPolicy();
  void unavailableRegisteredTargetNeverFallsBack();
  void oneOpenCheckAcrossControllersAndNoWritesOnDecline();
  void staleProposalIsRejected();
  void backlinksRetainExactCanonicalRanges();
  void changedSourceDoesNotNavigateToAnOldRange();
  void identityActivationRejectsUnrelatedRoots();
  void mindMapBacklinkActivatesNodeIdAndDetectsStaleNode();

private:
  QTemporaryDir m_directory;
  const QByteArray m_processTemporaryRoot = qgetenv("TMP");
  VxCoreContextHandle m_context = nullptr;
  ServiceLocator m_services;
  NotebookIoGate m_gate;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<NoteLinkService> m_links;
  std::unique_ptr<FileTypeCoreService> m_types;
  QString m_notebook;
  QString m_target;
  Buffer2 m_source;
  const QByteArray m_text = "[target](target.md#heading)\n";
};

void TestNoteLinkController::init() {
  QVERIFY(m_directory.isValid());
  const auto runtime = m_directory.filePath(
      QStringLiteral("runtime-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
  QVERIFY(QDir().mkpath(runtime));
  const auto temporaryRoot = runtime.toLocal8Bit();
  qputenv("TMP", temporaryRoot);
  qputenv("TEMP", temporaryRoot);
  qputenv("TMPDIR", temporaryRoot);
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_hooks = std::make_unique<HookManager>();
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(m_hooks.get());
  m_notebooks->setNotebookIoGate(&m_gate);
  m_buffers =
      std::make_unique<BufferService>(m_context, m_hooks.get(), &m_gate, AutoSavePolicy::None);
  m_services.registerService(m_hooks.get());
  m_services.registerService(m_notebooks.get());
  m_services.registerService(m_buffers.get());
  m_services.registerService(&m_gate);
  m_types = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_services.registerService(m_types.get());
  m_links = std::make_unique<NoteLinkService>(m_services);
  m_services.registerService(m_links.get());
  m_buffers->setNoteLinkService(m_links.get());
  m_notebook = m_notebooks->createNotebook(
      m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"Links\"}"), NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  m_target = m_notebooks->createFile(m_notebook, {}, QStringLiteral("target.md"));
  QVERIFY(!m_target.isEmpty());
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, QStringLiteral("source.md")).isEmpty());
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::WriteOnly));
  QCOMPARE(source.write(m_text), m_text.size());
  source.close();
  const QJsonObject metadata{
      {QStringLiteral("links"),
       QJsonArray{QJsonObject{{QStringLiteral("url"), QStringLiteral("target.md#heading")},
                              {QStringLiteral("targetId"), m_target}}}}};
  QVERIFY(m_notebooks->updateFileMetadata(
      m_notebook, QStringLiteral("source.md"),
      QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact))));
  m_source = m_buffers->openBuffer({m_notebook, QStringLiteral("source.md")});
  QVERIFY(m_source.isValid());
}

void TestNoteLinkController::cleanup() {
  m_source = {};
  m_buffers->setNoteLinkService(nullptr);
  m_links.reset();
  m_types.reset();
  m_buffers.reset();
  m_notebooks.reset();
  m_hooks.reset();
  vxcore_context_destroy(m_context);
  m_context = nullptr;
  qputenv("TMP", m_processTemporaryRoot);
  qputenv("TEMP", m_processTemporaryRoot);
  qputenv("TMPDIR", m_processTemporaryRoot);
}

void TestNoteLinkController::registeredNavigationKeepsIdentityAndOpenPolicy() {
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto replacement = m_notebooks->createFile(m_notebook, {}, QStringLiteral("target.md"));
  QVERIFY(!replacement.isEmpty());
  QVERIFY(replacement != m_target);
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  NoteLinkController controller(m_services);
  FileOpenSettings settings;
  settings.m_detachedView = true;
  settings.m_targetWorkspaceId = QStringLiteral("existing-workspace");
  settings.m_alwaysNewWindow = true;
  QVERIFY(controller.openRegisteredLink(m_source, QStringLiteral("target.md#heading"), settings));
  QCOMPARE(opened.size(), 1);
  QCOMPARE(opened.first().filePath, QStringLiteral("moved.md"));
  QCOMPARE(opened.first().anchor, QStringLiteral("heading"));
  QVERIFY(opened.first().detachedView);
  QCOMPARE(opened.first().targetWorkspaceId, settings.m_targetWorkspaceId);
  QVERIFY(opened.first().alwaysNewWindow);
  m_hooks->removeAction(hook);
}

void TestNoteLinkController::unavailableRegisteredTargetNeverFallsBack() {
  // A well-formed binding to an unavailable identity is still registered.
  const auto missing = QUuid::createUuid().toString(QUuid::WithoutBraces);
  const QJsonObject metadata{
      {QStringLiteral("links"),
       QJsonArray{QJsonObject{{QStringLiteral("url"), QStringLiteral("target.md#heading")},
                              {QStringLiteral("targetId"), missing}}}}};
  QVERIFY(m_notebooks->updateFileMetadata(
      m_notebook, QStringLiteral("source.md"),
      QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact))));
  NoteLinkController controller(m_services);
  QSignalSpy status(&controller, &NoteLinkController::statusMessage);
  const auto count = m_buffers->listBuffers().size();
  QVERIFY(controller.openRegisteredLink(m_source, QStringLiteral("target.md#heading"), {}));
  QCOMPARE(m_buffers->listBuffers().size(), count);
  QCOMPARE(status.size(), 1);
  QVERIFY(!controller.openRegisteredLink(m_source, QStringLiteral("other.md"), {}));
}

void TestNoteLinkController::oneOpenCheckAcrossControllersAndNoWritesOnDecline() {
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto before = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  NoteLinkController first(m_services), split(m_services);
  int captures = 0;
  const auto snapshot = [&]() {
    ++captures;
    return QString::fromUtf8(m_text);
  };
  const auto plan = first.beginOpenCheck(m_source, snapshot, 7);
  QVERIFY(!plan.isEmpty());
  QCOMPARE(plan.replacements.first().oldUrl, QStringLiteral("target.md#heading"));
  QCOMPARE(plan.replacements.first().newUrl, QStringLiteral("moved.md#heading"));
  QVERIFY(split.beginOpenCheck(m_source, snapshot, 8).isEmpty());
  QCOMPARE(captures, 1);
  // Declining invokes no mutation API and consumes only this transient opening check.
  QCOMPARE(m_source.getContentRaw(), m_text);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), before);
  const auto id = m_source.id();
  QVERIFY(m_buffers->closeBuffer(id));
  m_source = m_buffers->openBuffer({m_notebook, QStringLiteral("source.md")});
  QVERIFY(!split.beginOpenCheck(m_source, snapshot, 9).isEmpty());
}

void TestNoteLinkController::staleProposalIsRejected() {
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  NoteLinkController controller(m_services);
  const auto plan =
      controller.beginOpenCheck(m_source, [this]() { return QString::fromUtf8(m_text); }, 1);
  QVERIFY(!plan.isEmpty());
  QVERIFY(!controller.acceptRepair(m_source, QString::fromUtf8(m_text) + QStringLiteral("changed"),
                                   1, plan));
  QVERIFY(!controller.acceptRepair(m_source, QString::fromUtf8(m_text), 2, plan));
  QVERIFY(m_notebooks->renameFile(m_notebook, QStringLiteral("moved.md"),
                                  QStringLiteral("moved-again.md")));
  QVERIFY(!controller.acceptRepair(m_source, QString::fromUtf8(m_text), 1, plan));
  QCOMPARE(m_source.getContentRaw(), m_text);
}

void TestNoteLinkController::backlinksRetainExactCanonicalRanges() {
  QVERIFY(m_buffers->closeBuffer(m_source.id()));
  m_source = {};
  const QString canonical =
      QString::fromUtf8("前😀 [target](target.md#heading), [target](target.md#heading)\n"
                        "[multi\nline](target.md#heading)\n");
  auto raw = canonical;
  raw.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
  raw.prepend(QChar(0xfeff));
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const auto bytes = raw.toUtf8();
  QCOMPARE(source.write(bytes), bytes.size());
  source.close();
  const auto target = m_buffers->openBuffer({m_notebook, QStringLiteral("target.md")});
  QVERIFY(target.isValid());
  NoteLinkController controller(m_services);
  const auto rows = controller.links(m_target, true);
  QCOMPARE(rows.size(), 3);
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  FileOpenSettings settings;
  settings.m_targetWorkspaceId = QStringLiteral("source-workspace");
  settings.m_sourcePosition = {0, 1};
  settings.m_lineNumber = 99;
  settings.m_anchor = QStringLiteral("unrelated");
  settings.m_searchHighlight.m_isValid = true;
  settings.m_searchHighlight.m_patterns = {QStringLiteral("old search")};
  controller.activate(m_target, rows.at(1), true, settings);
  QCOMPARE(opened.size(), 1);
  QCOMPARE(opened.last().filePath, QStringLiteral("source.md"));
  const int second = canonical.indexOf(QStringLiteral("[target]"), rows.first().sourceEnd);
  QCOMPARE(opened.last().sourcePosition.m_start, second);
  QCOMPARE(opened.last().sourcePosition.m_end,
           second + QStringLiteral("[target](target.md#heading)").size());
  QCOMPARE(opened.last().targetWorkspaceId, settings.m_targetWorkspaceId);
  QCOMPARE(opened.last().lineNumber, -1);
  QVERIFY(opened.last().anchor.isEmpty());
  QVERIFY(opened.last().searchPatterns.isEmpty());
  controller.activate(m_target, rows.last(), true);
  QCOMPARE(opened.size(), 2);
  const auto position = opened.last().sourcePosition;
  QCOMPARE(canonical.mid(position.m_start, position.m_end - position.m_start),
           QStringLiteral("[multi\nline](target.md#heading)"));
  m_hooks->removeAction(hook);
}

void TestNoteLinkController::changedSourceDoesNotNavigateToAnOldRange() {
  const auto target = m_buffers->openBuffer({m_notebook, QStringLiteral("target.md")});
  QVERIFY(target.isValid());
  NoteLinkController controller(m_services);
  const auto rows = controller.links(m_target, true);
  QCOMPARE(rows.size(), 1);
  QVERIFY(m_buffers->closeBuffer(m_source.id()));
  m_source = {};
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QVERIFY(source.write("prefix [target](target.md#heading)\n") > 0);
  source.close();
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  QSignalSpy warning(&controller, &NoteLinkController::statusMessage);
  FileOpenSettings settings;
  settings.m_sourcePosition = {0, 5};
  controller.activate(m_target, rows.first(), true, settings);
  QCOMPARE(opened.size(), 1);
  QCOMPARE(opened.last().filePath, QStringLiteral("source.md"));
  QVERIFY(!opened.last().sourcePosition.isValid());
  QCOMPARE(opened.last().lineNumber, -1);
  QVERIFY(opened.last().searchPatterns.isEmpty());
  QCOMPARE(warning.size(), 1);
  m_hooks->removeAction(hook);
}

void TestNoteLinkController::identityActivationRejectsUnrelatedRoots() {
  NoteLinkController controller(m_services);
  const auto rows = controller.links(m_target, true);
  QCOMPARE(rows.size(), 1);
  int opened = 0;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen, [&](HookContext &, const FileOpenEvent &) { ++opened; });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  QSignalSpy warnings(&controller, &NoteLinkController::statusMessage);
  controller.activate(rows.first().sourceId, rows.first(), true);
  QCOMPARE(opened, 0);
  QCOMPARE(warnings.size(), 1);
  controller.activate(m_target, rows.first(), true);
  QCOMPARE(opened, 1);
}

void TestNoteLinkController::mindMapBacklinkActivatesNodeIdAndDetectsStaleNode() {
  auto mindMapExtractor = [](const char *p_utf8, size_t p_size, VxCoreNoteLinkEmitFn p_emit,
                             void *p_emitCtx, void *) -> VxCoreError {
    const auto doc = QJsonDocument::fromJson(QByteArray(p_utf8, static_cast<qsizetype>(p_size)));
    if (!doc.isArray())
      return VXCORE_ERR_JSON_PARSE;
    for (const auto &v : doc.array()) {
      const auto obj = v.toObject();
      const auto url = obj.value(QStringLiteral("url")).toString().toUtf8();
      const auto nodeId = obj.value(QStringLiteral("nodeId")).toString().toUtf8();
      const auto topic = obj.value(QStringLiteral("topic")).toString().toUtf8();
      VxCoreNoteLinkExtractedSpan span{};
      span.url = url.constData();
      span.url_size = static_cast<size_t>(url.size());
      span.source_start = std::numeric_limits<size_t>::max();
      span.source_end = std::numeric_limits<size_t>::max();
      span.destination_start = std::numeric_limits<size_t>::max();
      span.destination_end = std::numeric_limits<size_t>::max();
      span.node_id = nodeId.constData();
      span.node_id_size = static_cast<size_t>(nodeId.size());
      span.context = topic.constData();
      span.context_size = static_cast<size_t>(topic.size());
      const auto err = p_emit(p_emitCtx, &span);
      if (err != VXCORE_OK)
        return err;
    }
    return VXCORE_OK;
  };
  QVERIFY(m_notebooks->registerNoteLinkExtractor(QStringLiteral("MindMap"), mindMapExtractor));
  const auto unregister = qScopeGuard(
      [this]() { m_notebooks->registerNoteLinkExtractor(QStringLiteral("MindMap"), nullptr); });
  const auto mapId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("map.mmm"));
  QVERIFY(!mapId.isEmpty());
  auto mapBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("map.mmm")});
  QVERIFY(mapBuf.isValid());
  QVERIFY(mapBuf.setContentRaw(R"([{"nodeId":"node-42","topic":"Design","url":"target.md"}])"));
  QVERIFY(m_buffers->saveBuffer(mapBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(mapBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(mapBuf));
  QVERIFY(m_buffers->closeBuffer(mapBuf.id()));

  NoteLinkController controller(m_services);
  const auto rows = controller.links(m_target, true);
  NoteLinkRow mapRow;
  for (const auto &row : rows) {
    if (row.sourceId == mapId) {
      mapRow = row;
      break;
    }
  }
  QCOMPARE(mapRow.nodeId, QStringLiteral("node-42"));

  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto removeHook = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  controller.activate(m_target, mapRow, true);
  QCOMPARE(opened.size(), 1);
  QCOMPARE(opened.last().filePath, QStringLiteral("map.mmm"));
  QCOMPARE(opened.last().anchor, QStringLiteral("node-42"));
  QVERIFY(!opened.last().sourcePosition.isValid());

  // Delete the node from disk; activation warns and clears anchor.
  QFile mapFile(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("map.mmm")));
  QVERIFY(mapFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QVERIFY(mapFile.write("[]") > 0);
  mapFile.close();
  QSignalSpy warning(&controller, &NoteLinkController::statusMessage);
  controller.activate(m_target, mapRow, true);
  QCOMPARE(opened.size(), 2);
  QVERIFY(opened.last().anchor.isEmpty());
  QCOMPARE(warning.size(), 1);
}

int main(int argc, char **argv) {
  QTemporaryDir storage;
  if (!storage.isValid())
    return 1;
  const auto temporaryRoot = storage.path().toLocal8Bit();
  qputenv("TMP", temporaryRoot);
  qputenv("TEMP", temporaryRoot);
  qputenv("TMPDIR", temporaryRoot);
  QCoreApplication app(argc, argv);
  TestNoteLinkController test;
  return QTest::qExec(&test, argc, argv);
}
#include "test_notelinkcontroller.moc"
