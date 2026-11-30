#include <QDir>
#include <QFileInfo>
#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>

#include <memory>

#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

class TestNoteLinkService : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();
  void ordinarySaveRegistersExistingTargetsAndRebuildPreservesThem();
  void unicodeReferenceSpansUseEditorCoordinates();
  void renameIsLazyAndUndoAfterSaveRetainsIdentity_data();
  void renameIsLazyAndUndoAfterSaveRetainsIdentity();
  void queuedSnapshotKeepsItsCapturedTarget();
  void coalescedSnapshotKeepsOnlyItsOwnBindings();
  void invalidExternalMetadataBlocksSeededDraftNavigation();
  void newlyTypedUrlDoesNotResurrectAnUndoneIdentity();
  void identityQueryDistinguishesEmptyAndUnavailable();
  void protectedSourcesNeverCaptureAWriter();

private:
  QString create(const QString &p_name);
  void edit(const QString &p_text, NoteLinkHistory p_history);
  bool save();
  QJsonArray storedLinks() const;
  QByteArray sourceBytes() const;

  QTemporaryDir m_directory;
  std::unique_ptr<QTemporaryDir> m_profile;
  QByteArray m_previousTemp;
  QByteArray m_previousTmp;
  VxCoreContextHandle m_context = nullptr;
  ServiceLocator m_services;
  NotebookIoGate m_gate;
  QObject m_writer;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<FileTypeCoreService> m_types;
  std::unique_ptr<NoteLinkService> m_links;
  QString m_notebook;
  QString m_target;
  QString m_text;
  Buffer2 m_source;
  NoteLinkHistory m_history;
  int m_knownBase = 0;
  quint64 m_writerToken = 0;
};

void TestNoteLinkService::init() {
  m_previousTemp = qgetenv("TEMP");
  m_previousTmp = qgetenv("TMP");
  m_profile =
      std::make_unique<QTemporaryDir>(m_directory.filePath(QStringLiteral("profile-XXXXXX")));
  QVERIFY(m_profile->isValid());
  const auto profile = QDir::toNativeSeparators(m_profile->path()).toLocal8Bit();
  qputenv("TEMP", profile);
  qputenv("TMP", profile);
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  m_hooks = std::make_unique<HookManager>();
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(m_hooks.get());
  m_notebooks->setNotebookIoGate(&m_gate);
  m_buffers =
      std::make_unique<BufferService>(m_context, m_hooks.get(), &m_gate, AutoSavePolicy::None);
  m_types = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_services.registerService(m_hooks.get());
  m_services.registerService(m_notebooks.get());
  m_services.registerService(m_buffers.get());
  m_services.registerService(m_types.get());
  m_services.registerService(&m_gate);
  m_links = std::make_unique<NoteLinkService>(m_services);
  m_services.registerService(m_links.get());
  m_buffers->setNoteLinkService(m_links.get());
  m_notebook = m_notebooks->createNotebook(
      m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"Links\"}"), NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  m_target = create(QStringLiteral("target.md"));
  QVERIFY(!m_target.isEmpty());
  QVERIFY(!create(QStringLiteral("source.md")).isEmpty());
  m_text = QStringLiteral("[target](target.md#heading)\n");
  QFile file(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(m_text.toUtf8()), m_text.toUtf8().size());
  file.close();
  QVERIFY(m_notebooks->updateFileMetadata(m_notebook, QStringLiteral("source.md"),
                                          QStringLiteral("{\"custom\":\"preserve\"}")));
  m_source = m_buffers->openBuffer({m_notebook, QStringLiteral("source.md")});
  QVERIFY(m_source.isValid());
  m_knownBase = m_source.getRevision();
  m_history = {};
  m_buffers->registerActiveWriter(m_source.id(), 1, [this]() { return m_text; });
  m_writerToken = m_buffers->registerSnapshotWriter(m_source.id(), &m_writer, 1,
                                                    [this]() { return m_knownBase; });
  m_links->registerDraftHistory(m_source.id(), &m_writer, 1, [this]() { return m_history; });
  QVERIFY(m_writerToken != 0);
}

void TestNoteLinkService::cleanup() {
  const bool drained = m_buffers->shutdown(5000);
  m_links->unregisterDraftHistory(m_source.id(), &m_writer);
  m_buffers->unregisterActiveWriter(m_source.id(), 1);
  m_buffers->revokeSnapshotWriter(m_writerToken);
  m_source = {};
  m_links.reset();
  m_types.reset();
  m_buffers.reset();
  m_notebooks.reset();
  m_hooks.reset();
  vxcore_context_destroy(m_context);
  m_context = nullptr;
  if (m_previousTemp.isNull())
    qunsetenv("TEMP");
  else
    qputenv("TEMP", m_previousTemp);
  if (m_previousTmp.isNull())
    qunsetenv("TMP");
  else
    qputenv("TMP", m_previousTmp);
  m_profile.reset();
  QVERIFY(drained);
}

QString TestNoteLinkService::create(const QString &p_name) {
  return m_notebooks->createFile(m_notebook, {}, p_name);
}

void TestNoteLinkService::edit(const QString &p_text, NoteLinkHistory p_history) {
  m_text = p_text;
  m_history = p_history;
  m_links->observeDraftHistory(m_source, m_text, m_history);
  m_buffers->markDirty(m_source.id());
}

bool TestNoteLinkService::save() {
  VxCoreError error = VXCORE_OK;
  const bool result = m_source.save(&error);
  if (result)
    m_knownBase = m_source.getRevision();
  return result;
}

QJsonArray TestNoteLinkService::storedLinks() const {
  return m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"))
      .value(QLatin1String(vxcore::kJsonKeyLinks))
      .toArray();
}

QByteArray TestNoteLinkService::sourceBytes() const {
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  if (!source.open(QIODevice::ReadOnly))
    return {};
  return source.readAll();
}

void TestNoteLinkService::identityQueryDistinguishesEmptyAndUnavailable() {
  QString error;
  QVERIFY(m_links->links(m_target, false, &error).isEmpty());
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(m_links->links(QString(), false, &error).isEmpty());
  QVERIFY(!error.isEmpty());
  QVERIFY(
      m_links->links(QUuid::createUuid().toString(QUuid::WithoutBraces), true, &error).isEmpty());
  QVERIFY(!error.isEmpty());
  edit(m_text, {1, 0, 1});
  QVERIFY(save());
  const auto rootId = m_notebooks->getFileInfo(m_notebook, QStringLiteral("source.md"))
                          .value(QStringLiteral("id"))
                          .toString();
  const auto before = storedLinks();
  const auto bytes = sourceBytes();
  const auto rows = m_links->links(rootId, false, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(rows.size(), 1);
  QCOMPARE(rows.first().sourceId, rootId);
  QCOMPARE(rows.first().targetId, m_target);
  QCOMPARE(storedLinks(), before);
  QCOMPARE(sourceBytes(), bytes);
}

void TestNoteLinkService::protectedSourcesNeverCaptureAWriter() {
  edit(m_text, {1, 0, 1});
  QVERIFY(save());
  auto metadata = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  metadata.insert(QStringLiteral("encrypted"), true);
  QVERIFY(m_notebooks->updateFileMetadata(
      m_notebook, QStringLiteral("source.md"),
      QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact))));
  int captures = 0;
  m_buffers->registerActiveWriter(m_source.id(), 1, [&]() {
    ++captures;
    return QStringLiteral("private body must not be read");
  });
  const auto restore = qScopeGuard(
      [&]() { m_buffers->registerActiveWriter(m_source.id(), 1, [this]() { return m_text; }); });
  QString error;
  const auto rows = m_links->links(m_target, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(captures, 0);
  for (const auto &row : rows) {
    QVERIFY(row.context.isEmpty());
    QVERIFY(row.needsRefresh);
    QCOMPARE(row.sourceStart, -1);
  }
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), metadata);
}

void TestNoteLinkService::ordinarySaveRegistersExistingTargetsAndRebuildPreservesThem() {
  edit(QStringLiteral("[first](target.md#heading) [second](target.md#heading)\n"
                      "[missing](does-not-exist.md) [web](https://example.test/)\n"
                      "`[code](target.md)`\n"),
       {1, 0, 1});
  QVERIFY(save());
  const QJsonArray expected{
      QJsonObject{{QStringLiteral("url"), QStringLiteral("target.md#heading")},
                  {QStringLiteral("targetId"), m_target}}};
  QCOMPARE(storedLinks(), expected);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"))
               .value(QStringLiteral("custom"))
               .toString(),
           QStringLiteral("preserve"));
  QCOMPARE(vxcore_notebook_rebuild_cache(m_context, m_notebook.toUtf8().constData()), VXCORE_OK);
  QCOMPARE(storedLinks(), expected);
  QString error;
  const auto rootId = m_notebooks->getFileInfo(m_notebook, QStringLiteral("source.md"))
                          .value(QStringLiteral("id"))
                          .toString();
  const auto rows = m_links->links(rootId, false, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(rows.size(), 2);
  QCOMPARE(rows.first().context,
           QStringLiteral("[first](target.md#heading) [second](target.md#heading)"));
  QCOMPARE(rows.first().columnStart, 0);
  QCOMPARE(rows.first().sourceStart, 0);
  QCOMPARE(rows.first().sourceEnd, QStringLiteral("[first](target.md#heading)").size());
  QCOMPARE(rows.last().sourceStart, m_text.indexOf(QStringLiteral("[second]")));
  QCOMPARE(m_text.mid(rows.last().sourceStart, rows.last().sourceEnd - rows.last().sourceStart),
           QStringLiteral("[second](target.md#heading)"));
  QCOMPARE(rows.first().targetId, m_target);
  QVERIFY(!QFileInfo::exists(
      m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("does-not-exist.md"))));
}

void TestNoteLinkService::unicodeReferenceSpansUseEditorCoordinates() {
  const QString text = QString::fromUtf8("前😀 [标题][r]\n\n> [r]: <target.md#heading> \"保留\"\n"
                                         "> [r]: wrong.md\n");
  QString error;
  const auto spans = m_links->parseLinks(text, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(spans.size(), 1);
  const auto &span = spans.first();
  QCOMPARE(text.mid(span.sourceStart, span.sourceEnd - span.sourceStart),
           QString::fromUtf8("[标题][r]"));
  QCOMPARE(text.mid(span.destinationStart, span.destinationEnd - span.destinationStart),
           QStringLiteral("<target.md#heading>"));
  QCOMPARE(span.url, QStringLiteral("target.md#heading"));
  QVERIFY(span.isReference);
}

void TestNoteLinkService::renameIsLazyAndUndoAfterSaveRetainsIdentity_data() {
  QTest::addColumn<bool>("tokenless");
  QTest::newRow("snapshot-writer") << false;
  QTest::newRow("legacy-active-writer") << true;
}

void TestNoteLinkService::renameIsLazyAndUndoAfterSaveRetainsIdentity() {
  QFETCH(bool, tokenless);
  if (tokenless) {
    m_buffers->revokeSnapshotWriter(m_writerToken);
    m_writerToken = 0;
  }
  QVERIFY(save());
  m_links->observeDraftHistory(m_source, m_text, m_history);
  const auto original = m_text;
  const auto metadata = storedLinks();
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  QCOMPARE(sourceBytes(), original.toUtf8());
  QCOMPARE(storedLinks(), metadata);
  const auto plan = m_links->prepareRepair(m_source, m_text, 1);
  QVERIFY2(plan.error.isEmpty(), qPrintable(plan.error));
  QCOMPARE(plan.replacements.size(), 1);
  QString error;
  QVERIFY2(m_links->rememberRepair(m_source, plan, &error), qPrintable(error));
  edit(NoteLinkService::repairedText(plan), {1, 0, 1});
  QVERIFY(save());
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("url")).toString(),
           QStringLiteral("moved.md#heading"));
  edit(original, {0, 1, 1});
  QVERIFY(save());
  QCOMPARE(sourceBytes(), original.toUtf8());
  QCOMPARE(storedLinks(), metadata);
  bool registered = false;
  const auto target =
      m_links->resolveLink(m_source, QStringLiteral("target.md#heading"), &registered);
  QVERIFY(registered);
  QCOMPARE(target.status, NoteLinkStatus::Unique);
  QCOMPARE(target.node.relativePath, QStringLiteral("moved.md"));
  edit(NoteLinkService::repairedText(plan), {1, 0, 1});
  QVERIFY(save());
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(), m_target);
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("url")).toString(),
           QStringLiteral("moved.md#heading"));
}

void TestNoteLinkService::queuedSnapshotKeepsItsCapturedTarget() {
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  m_buffers->markDirty(m_source.id());
  QVERIFY(m_buffers->syncNow(m_source.id()));
  // No event loop has run: the owner preparation has not started, but identity was captured.
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto replacement = create(QStringLiteral("target.md"));
  QVERIFY(!replacement.isEmpty());
  QVERIFY(replacement != m_target);
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(m_source.id()), 5000);
  QCOMPARE(storedLinks().size(), 1);
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(), m_target);
  QCOMPARE(sourceBytes(), m_text.toUtf8());
}

void TestNoteLinkService::coalescedSnapshotKeepsOnlyItsOwnBindings() {
  const auto second = create(QStringLiteral("second.md"));
  QVERIFY(!second.isEmpty());
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  edit(QStringLiteral("[old](target.md)\n"), {1, 0, 1});
  QVERIFY(m_buffers->syncNow(m_source.id()));
  edit(QStringLiteral("[new](second.md)\n"), {2, 0, 2});
  QVERIFY(m_buffers->syncNow(m_source.id()));
  QVERIFY(m_notebooks->renameFile(m_notebook, QStringLiteral("second.md"),
                                  QStringLiteral("renamed.md")));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(m_source.id()), 5000);
  QCOMPARE(sourceBytes(), m_text.toUtf8());
  const QJsonArray expected{QJsonObject{{QStringLiteral("url"), QStringLiteral("second.md")},
                                        {QStringLiteral("targetId"), second}}};
  QCOMPARE(storedLinks(), expected);
}

void TestNoteLinkService::invalidExternalMetadataBlocksSeededDraftNavigation() {
  QVERIFY(save());
  const auto seeded = m_links->prepareRepair(m_source, m_text, 1);
  QVERIFY(seeded.error.isEmpty());
  QVERIFY(m_notebooks->updateFileMetadata(m_notebook, QStringLiteral("source.md"),
                                          QStringLiteral("{\"links\":\"invalid\"}")));
  bool registered = false;
  const auto target =
      m_links->resolveLink(m_source, QStringLiteral("target.md#heading"), &registered);
  QVERIFY(registered);
  QCOMPARE(target.status, NoteLinkStatus::RecoveryError);
}

void TestNoteLinkService::newlyTypedUrlDoesNotResurrectAnUndoneIdentity() {
  QVERIFY(save());
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto replacement = create(QStringLiteral("target.md"));
  QVERIFY(!replacement.isEmpty());
  edit(QStringLiteral("No links.\n"), {1, 0, 1});
  QVERIFY(save());
  QCOMPARE(storedLinks().size(), 0);
  edit(QStringLiteral("[replacement](target.md#heading)\n"), {2, 0, 2});
  QVERIFY(save());
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(),
           replacement);
}

QTEST_GUILESS_MAIN(TestNoteLinkService)
#include "test_notelinkservice.moc"
