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
#include <utils/markdownlinkrewriter.h>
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
  void repairSharedDefinitionAndInlineLink();
  void renameIsLazyAndUndoAfterSaveRetainsIdentity_data();
  void renameIsLazyAndUndoAfterSaveRetainsIdentity();
  void queuedSnapshotKeepsItsCapturedTarget();
  void coalescedSnapshotKeepsOnlyItsOwnBindings();
  void invalidExternalMetadataBlocksSeededDraftNavigation();
  void newlyTypedUrlDoesNotResurrectAnUndoneIdentity();
  void identityQueryDistinguishesEmptyAndUnavailable();
  void protectedSourcesNeverCaptureAWriter();
  void autoSaveStopsAtMaxFailuresAndRecoversOnManualSave();
  void saveSucceedsWithMalformedUnrelatedFolderAndSyncSkipsWhenGateBusy();
  void linkEdgesReadsNoSourceFilesUntilExpandOccurrences();
  void pluggableExtractorsSupportMindMapAndTypstOccurrences();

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
  QVERIFY(m_links->syncBufferLinks(m_source));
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
  // Ordinary save does not mutate link metadata; syncBufferLinks does.
  QCOMPARE(storedLinks().size(), 0);
  QVERIFY(m_links->syncBufferLinks(m_source));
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
  const auto spans = NoteLinkService::parseMarkdownLinks(text, &error);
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

void TestNoteLinkService::repairSharedDefinitionAndInlineLink() {
  const auto source = QStringLiteral("[one][r] ![photo][r] [two](target.md#heading)\n\n"
                                     "[r]: <target.md#heading> \"title\"\n\n"
                                     "`[example](target.md#heading)`\n");
  edit(source, {1, 0, 1});
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
  QVERIFY(m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"),
                                  QStringLiteral("moved (1).md")));
  const auto plan = m_links->prepareRepair(m_source, m_text, 1);
  QVERIFY2(plan.error.isEmpty(), qPrintable(plan.error));
  QCOMPARE(plan.replacements.size(), 2);
  QCOMPARE(plan.replacements.first().occurrenceCount, 2);
  QCOMPARE(plan.replacements.first().imageCount, 1);
  QCOMPARE(plan.rewriter().rewritten(),
           QStringLiteral("[one][r] ![photo][r] [two](<moved%20(1).md#heading>)\n\n"
                          "[r]: <moved%20(1).md#heading> \"title\"\n\n"
                          "`[example](target.md#heading)`\n"));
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
  QVERIFY(m_links->syncBufferLinks(m_source));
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
  edit(plan.rewriter().rewritten(), {1, 0, 1});
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("url")).toString(),
           QStringLiteral("moved.md#heading"));
  edit(original, {0, 1, 1});
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
  QCOMPARE(sourceBytes(), original.toUtf8());
  QCOMPARE(storedLinks(), metadata);
  bool registered = false;
  const auto target =
      m_links->resolveLink(m_source, QStringLiteral("target.md#heading"), &registered);
  QVERIFY(registered);
  QCOMPARE(target.status, NoteLinkStatus::Unique);
  QCOMPARE(target.node.relativePath, QStringLiteral("moved.md"));
  edit(plan.rewriter().rewritten(), {1, 0, 1});
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(), m_target);
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("url")).toString(),
           QStringLiteral("moved.md#heading"));
}

void TestNoteLinkService::queuedSnapshotKeepsItsCapturedTarget() {
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  m_buffers->markDirty(m_source.id());
  QVERIFY(m_buffers->syncNow(m_source.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(m_source.id()), 5000);
  QCOMPARE(sourceBytes(), m_text.toUtf8());
  // Save alone does not touch link metadata; explicit sync updates it.
  QCOMPARE(storedLinks().size(), 0);
  QVERIFY(m_links->syncBufferLinks(m_source));
  QCOMPARE(storedLinks().size(), 1);
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(), m_target);
}

void TestNoteLinkService::coalescedSnapshotKeepsOnlyItsOwnBindings() {
  const auto second = create(QStringLiteral("second.md"));
  QVERIFY(!second.isEmpty());
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  edit(QStringLiteral("[old](target.md)\n"), {1, 0, 1});
  QVERIFY(m_buffers->syncNow(m_source.id()));
  edit(QStringLiteral("[new](second.md)\n"), {2, 0, 2});
  QVERIFY(m_buffers->syncNow(m_source.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(m_source.id()), 5000);
  QCOMPARE(sourceBytes(), m_text.toUtf8());
  QVERIFY(m_links->syncBufferLinks(m_source));
  const QJsonArray expected{QJsonObject{{QStringLiteral("url"), QStringLiteral("second.md")},
                                        {QStringLiteral("targetId"), second}}};
  QCOMPARE(storedLinks(), expected);
}

void TestNoteLinkService::invalidExternalMetadataBlocksSeededDraftNavigation() {
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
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
  QVERIFY(m_links->syncBufferLinks(m_source));
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto replacement = create(QStringLiteral("target.md"));
  QVERIFY(!replacement.isEmpty());
  edit(QStringLiteral("No links.\n"), {1, 0, 1});
  QVERIFY(save());
  // Even BEFORE syncing links to disk, retyping the deleted URL must not resurrect old UUID.
  edit(QStringLiteral("[replacement](target.md#heading)\n"), {2, 0, 2});
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(),
           replacement);
}

void TestNoteLinkService::autoSaveStopsAtMaxFailuresAndRecoversOnManualSave() {
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  m_buffers->revokeSnapshotWriter(m_writerToken);
  m_writerToken = 0;
  const auto path = m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md"));
  // Replace backing file with a directory so disk writes deterministically fail.
  QVERIFY(QFile::remove(path));
  QVERIFY(QDir().mkdir(path));
  QSignalSpy failedSpy(m_buffers->asQObject(), SIGNAL(bufferAutoSaveFailed(QString)));
  QSignalSpy abortedSpy(m_buffers->asQObject(), SIGNAL(bufferAutoSaveAborted(QString)));
  m_buffers->markDirty(m_source.id());
  QVERIFY(m_buffers->syncNow(m_source.id()));
  QTRY_COMPARE_WITH_TIMEOUT(abortedSpy.size(), 1, 15000);
  QCOMPARE(failedSpy.size(), 3);
  // Further edits / syncNow must not exceed 3 failures or re-emit abort.
  m_buffers->markDirty(m_source.id());
  QVERIFY(!m_buffers->syncNow(m_source.id()));
  QTest::qWait(150);
  QCOMPARE(failedSpy.size(), 3);
  QCOMPARE(abortedSpy.size(), 1);
  // Restore file and verify manual save succeeds and clears failure count.
  QVERIFY(QDir().rmdir(path));
  QFile restored(path);
  QVERIFY(restored.open(QIODevice::WriteOnly));
  restored.close();
  QVERIFY(m_buffers->saveBuffer(m_source.id()));
  edit(QStringLiteral("recovered\n"), {1, 0, 1});
  QVERIFY(m_buffers->syncNow(m_source.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(m_source.id()), 5000);
  QCOMPARE(sourceBytes(), QByteArray("recovered\n"));
}

void TestNoteLinkService::saveSucceedsWithMalformedUnrelatedFolderAndSyncSkipsWhenGateBusy() {
  // Create an unrelated folder with malformed vx.json (trailing space name).
  QVERIFY(!m_notebooks->createFolder(m_notebook, QString(), QStringLiteral("unrelated")).isEmpty());
  QVERIFY(
      !m_notebooks->createFile(m_notebook, QStringLiteral("unrelated"), QStringLiteral("bad.md"))
           .isEmpty());
  const auto nbPath =
      m_notebooks->getNotebookConfig(m_notebook).value(QStringLiteral("rootFolder")).toString();
  const auto badVxPath = nbPath + QStringLiteral("/vx_notebook/contents/unrelated/vx.json");
  QFile badVx(badVxPath);
  QVERIFY(badVx.open(QIODevice::ReadOnly));
  auto badJson = QJsonDocument::fromJson(badVx.readAll()).object();
  badVx.close();
  auto files = badJson.value(QStringLiteral("files")).toArray();
  auto entry = files.first().toObject();
  entry.insert(QStringLiteral("name"), QStringLiteral("trailing space "));
  files[0] = entry;
  badJson.insert(QStringLiteral("files"), files);
  QVERIFY(badVx.open(QIODevice::WriteOnly | QIODevice::Truncate));
  badVx.write(QJsonDocument(badJson).toJson(QJsonDocument::Indented));
  badVx.close();

  // Ordinary autosave of source.md must succeed without touching unrelated/vx.json.
  m_buffers->setAutoSavePolicy(AutoSavePolicy::AutoSave);
  edit(QStringLiteral("[target](target.md#heading)\n"), {1, 0, 1});
  QVERIFY(m_buffers->syncNow(m_source.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(m_source.id()), 5000);
  QCOMPARE(sourceBytes(), m_text.toUtf8());

  // When NotebookIoGate is held, syncBufferLinks skips non-blockingly.
  {
    NotebookIoGate::ScopedTryLock held(m_gate, m_notebook, 0);
    QVERIFY(held.isLocked());
    QVERIFY(!m_links->syncBufferLinks(m_source));
  }

  // Once gate is free, targeted sync succeeds despite unrelated malformed vx.json.
  QVERIFY(m_links->syncBufferLinks(m_source));
  QCOMPARE(storedLinks().size(), 1);
  QCOMPARE(storedLinks().first().toObject().value(QStringLiteral("targetId")).toString(), m_target);
}

void TestNoteLinkService::linkEdgesReadsNoSourceFilesUntilExpandOccurrences() {
  edit(QStringLiteral("[one](target.md#a) [two](target.md#a)\n"), {1, 0, 1});
  QVERIFY(save());
  QVERIFY(m_links->syncBufferLinks(m_source));
  const auto rootId = m_notebooks->getFileInfo(m_notebook, QStringLiteral("source.md"))
                          .value(QStringLiteral("id"))
                          .toString();
  int captures = 0;
  m_buffers->registerActiveWriter(m_source.id(), 1, [&]() {
    ++captures;
    return m_text;
  });
  const auto restore = qScopeGuard(
      [&]() { m_buffers->registerActiveWriter(m_source.id(), 1, [this]() { return m_text; }); });
  QString error;
  const auto edges = m_links->linkEdges(rootId, false, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(edges.size(), 1);
  QCOMPARE(captures, 0);
  QVERIFY(edges.first().context.isEmpty());
  QCOMPARE(edges.first().sourceStart, -1);

  const auto expanded = m_links->expandOccurrences(edges);
  QCOMPARE(captures, 1);
  QCOMPARE(expanded.size(), 2);
  QCOMPARE(expanded.first().context, m_text.trimmed());
  QVERIFY(expanded.first().sourceStart >= 0);
  QVERIFY(expanded.last().sourceStart > expanded.first().sourceStart);
}

void TestNoteLinkService::pluggableExtractorsSupportMindMapAndTypstOccurrences() {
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
  const auto mapId = create(QStringLiteral("board.mmm"));
  QVERIFY(!mapId.isEmpty());
  auto mapBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("board.mmm")});
  QVERIFY(mapBuf.isValid());
  QVERIFY(m_links->supports(mapBuf));
  const QByteArray mapContent =
      R"([{"nodeId":"n1","topic":"First Node","url":"target.md"},{"nodeId":"n2","topic":"Second Node","url":"target.md"}])";
  QVERIFY(mapBuf.setContentRaw(mapContent));
  QVERIFY(m_buffers->saveBuffer(mapBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(mapBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(mapBuf));

  QString error;
  const auto rows = m_links->links(m_target, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(rows.size(), 2);
  QCOMPARE(rows.at(0).nodeId, QStringLiteral("n1"));
  QCOMPARE(rows.at(0).context, QStringLiteral("First Node"));
  QCOMPARE(rows.at(0).sourceStart, -1);
  QCOMPARE(rows.at(1).nodeId, QStringLiteral("n2"));
  QCOMPARE(rows.at(1).context, QStringLiteral("Second Node"));
  QVERIFY(m_notebooks->registerNoteLinkExtractor(QStringLiteral("MindMap"), nullptr));
}

QTEST_GUILESS_MAIN(TestNoteLinkService)
#include "test_notelinkservice.moc"
