#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUuid>

#include <memory>

#include <controllers/graphviewwindowcontroller.h>
#include <controllers/notelinkcontroller.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/tododocument.h>
#include <notelinkextractors.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

class TestNoteLinkExtractors : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();
  void mindMapAndEmindTrackNodesOrphansAndDuplicates();
  void typstTracksUnicodeEscapedEncodedAndFailsClosedOnSyntaxError();
  void todoTracksTaskNoteLinksGraphAndFailsClosed();

private:
  QTemporaryDir m_dir;
  VxCoreContextHandle m_context = nullptr;
  ServiceLocator m_services;
  NotebookIoGate m_gate;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<NoteLinkService> m_links;
  std::unique_ptr<FileTypeCoreService> m_types;
  QString m_notebook;
  QString m_targetId;
};

void TestNoteLinkExtractors::init() {
  QVERIFY(m_dir.isValid());
  vxcore_set_test_mode(1);
  vxcore_clear_test_directory();
  const auto cfg =
      QStringLiteral("{\"appDataPath\":\"%1\",\"localDataPath\":\"%2\"}")
          .arg(m_dir.filePath(QStringLiteral("app")), m_dir.filePath(QStringLiteral("local")));
  QCOMPARE(vxcore_context_create(cfg.toUtf8().constData(), &m_context), VXCORE_OK);
  m_hooks = std::make_unique<HookManager>();
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(m_hooks.get());
  m_notebooks->setNotebookIoGate(&m_gate);
  m_buffers =
      std::make_unique<BufferService>(m_context, m_hooks.get(), &m_gate, AutoSavePolicy::None);
  m_types = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_services.registerService<HookManager>(m_hooks.get());
  m_services.registerService<NotebookCoreService>(m_notebooks.get());
  m_services.registerService<BufferService>(m_buffers.get());
  m_services.registerService<FileTypeCoreService>(m_types.get());
  m_services.registerService<NotebookIoGate>(&m_gate);
  m_links = std::make_unique<NoteLinkService>(m_services);
  m_services.registerService<NoteLinkService>(m_links.get());
  m_buffers->setNoteLinkService(m_links.get());
  registerNoteLinkExtractors(*m_notebooks);
  m_notebook = m_notebooks->createNotebook(
      m_dir.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"NB\"}"), NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  m_targetId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("target.md"));
  QVERIFY(!m_targetId.isEmpty());
}

void TestNoteLinkExtractors::cleanup() {
  m_links.reset();
  m_buffers.reset();
  m_types.reset();
  m_notebooks.reset();
  m_hooks.reset();
  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestNoteLinkExtractors::mindMapAndEmindTrackNodesOrphansAndDuplicates() {
  const auto mmmId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("board.mmm"));
  const auto emindId =
      m_notebooks->createFile(m_notebook, QString(), QStringLiteral("legacy.emind"));
  QVERIFY(!mmmId.isEmpty());
  QVERIFY(!emindId.isEmpty());

  const QByteArray mmmJson = R"({
    "schemaVersion": 1,
    "rootId": "r",
    "orphanIds": ["o"],
    "nodes": [
      {"id": "r", "topic": "Root", "children": ["a"]},
      {"id": "a", "topic": "Branch A", "hyperLink": "target.md#s1"},
      {"id": "o", "topic": "Orphan B", "hyperLink": "target.md#s1"}
    ],
    "crossLinks": []
  })";
  const QByteArray emindJson = R"({
    "nodeData": {
      "id": "me-root",
      "topic": "Legacy Root",
      "hyperLink": "target.md",
      "children": []
    }
  })";

  auto mmmBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("board.mmm")});
  auto emindBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("legacy.emind")});
  QVERIFY(m_links->supports(mmmBuf));
  QVERIFY(m_links->supports(emindBuf));
  QVERIFY(mmmBuf.setContentRaw(mmmJson));
  QVERIFY(emindBuf.setContentRaw(emindJson));
  QVERIFY(m_buffers->saveBuffer(mmmBuf.id()));
  QVERIFY(m_buffers->saveBuffer(emindBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(mmmBuf.id()), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(emindBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(mmmBuf));
  QVERIFY(m_links->syncBufferLinks(emindBuf));

  QString error;
  const auto rows = m_links->links(m_targetId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(rows.size(), 3);

  QStringList nodeIds;
  for (const auto &row : rows) {
    nodeIds.append(row.nodeId);
  }
  QVERIFY(nodeIds.contains(QStringLiteral("a")));
  QVERIFY(nodeIds.contains(QStringLiteral("o")));
  QVERIFY(nodeIds.contains(QStringLiteral("me-root")));

  // GraphViewWindowController renders node topics (not "Source passage unavailable")
  // and keeps distinct occurrence IDs for duplicate URLs on different nodes.
  GraphViewWindowController graph(m_services, m_targetId);
  graph.setVisible(true);
  QTRY_VERIFY_WITH_TIMEOUT(!graph.projection().isEmpty(), 5000);
  const auto json = QJsonDocument::fromJson(graph.projection()).object();
  const auto crossLinks = json.value(QStringLiteral("crossLinks")).toArray();
  QVERIFY(crossLinks.size() >= 2);
  bool checkedMmm = false;
  for (const auto &entry : crossLinks) {
    const auto linkId = entry.toObject().value(QStringLiteral("id")).toString();
    const auto occs = graph.occurrencesForLink(linkId);
    if (occs.size() == 2) {
      checkedMmm = true;
      QVERIFY(occs.at(0) != occs.at(1));
      const QString t0 = graph.occurrenceText(occs.at(0));
      const QString t1 = graph.occurrenceText(occs.at(1));
      QVERIFY(t0 == QStringLiteral("Branch A") || t1 == QStringLiteral("Branch A"));
      QVERIFY(t0 == QStringLiteral("Orphan B") || t1 == QStringLiteral("Orphan B"));
    }
  }
  QVERIFY(checkedMmm);

  // Non-JSON whitespace bytes (\f, \v) must fail closed and preserve persisted bindings.
  QVERIFY(mmmBuf.setContentRaw(QByteArrayLiteral("\f\v")));
  QVERIFY(m_buffers->saveBuffer(mmmBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(mmmBuf.id()), 5000);
  QVERIFY(!m_links->syncBufferLinks(mmmBuf));
  const auto preservedMmm = m_links->bindings(mmmBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(preservedMmm.size(), 1);
}

void TestNoteLinkExtractors::typstTracksUnicodeEscapedEncodedAndFailsClosedOnSyntaxError() {
  const auto uniId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("世界.md"));
  const auto typId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("doc.typst"));
  QVERIFY(!uniId.isEmpty());
  QVERIFY(!typId.isEmpty());

  const QByteArray typSource = "See #link(\"%74arget.md#h1\")[Encoded]\n"
                               "#std.link(\"世界.md\")[Unicode]\n"
                               "`#link(\"target.md\")[RawIgnored]`\n"
                               "#link(..(\"target.md\",), \"世界.md\")\n";
  auto typBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("doc.typst")});
  QVERIFY(m_links->supports(typBuf));
  QVERIFY(typBuf.setContentRaw(typSource));
  QVERIFY(m_buffers->saveBuffer(typBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(typBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(typBuf));

  // Verify both %74arget.md#h1 and 世界.md are registered, and spread/raw were ignored.
  QString error;
  const auto bindings = m_links->bindings(typBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(bindings.size(), 2);

  // Rename target.md and reuse the old path; registered %74arget.md#h1 still resolves to
  // m_targetId.
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto imposterId =
      m_notebooks->createFile(m_notebook, QString(), QStringLiteral("target.md"));
  QVERIFY(!imposterId.isEmpty());
  bool registered = false;
  const auto loc = m_links->resolveLink(typBuf, QStringLiteral("%74arget.md#h1"), &registered);
  QVERIFY(registered);
  QCOMPARE(loc.status, NoteLinkStatus::Unique);
  QCOMPARE(loc.targetId, m_targetId);
  QCOMPARE(loc.node.relativePath, QStringLiteral("moved.md"));

  // Syntax error in .typ fails closed during sync/refresh and preserves persisted bindings.
  QVERIFY(typBuf.setContentRaw("#link(\"moved.md\" [broken"));
  QVERIFY(m_buffers->saveBuffer(typBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(typBuf.id()), 5000);
  QVERIFY(!m_links->syncBufferLinks(typBuf));
  const auto preserved = m_links->bindings(typBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(preserved.size(), 2);
}

void TestNoteLinkExtractors::todoTracksTaskNoteLinksGraphAndFailsClosed() {
  const auto specId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("spec.md"));
  const auto todoId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("tasks.todo"));
  QVERIFY(!specId.isEmpty());
  QVERIFY(!todoId.isEmpty());

  const QByteArray todoSource = "<!-- todo: {\"version\":1} -->\n\n"
                                "## Work\n"
                                "<!-- todo-list: {\"id\":\"list-work\"} -->\n\n"
                                "> List description [IgnoredDesc](target.md)\n\n"
                                "- [ ] Review design\n"
                                "  <!-- todo-item: {\"id\":\"t1\"} -->\n"
                                "  > See [Design](target.md#arch) and [Again](target.md#arch).\n"
                                "  > Also [Spec][s], `[Code](target.md)`, and ![Img](target.md).\n"
                                "  >\n"
                                "  > [s]: spec.md\n\n"
                                "- [ ] [TitleLink](target.md)\n"
                                "  <!-- todo-item: {\"id\":\"t4\"} -->\n\n"
                                "## Home\n"
                                "<!-- todo-list: {\"id\":\"list-home\"} -->\n\n"
                                "- [ ] Follow up\n"
                                "  <!-- todo-item: {\"id\":\"t2\"} -->\n"
                                "  > Re-read [Design2](target.md#arch).\n\n"
                                "- [ ] Legacy task\n"
                                "  > Old note [Legacy](target.md).\n";

  auto todoBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("tasks.todo")});
  QVERIFY(m_links->supports(todoBuf));
  QVERIFY(todoBuf.setContentRaw(todoSource));
  QVERIFY(m_buffers->saveBuffer(todoBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(todoBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(todoBuf));

  QString error;
  const auto targetRows = m_links->links(m_targetId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(targetRows.size(), 3);

  const auto specRows = m_links->links(specId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(specRows.size(), 1);
  QCOMPARE(specRows.first().nodeId, QStringLiteral("id:t1"));
  QCOMPARE(specRows.first().context, QStringLiteral("Review design"));

  NoteLinkRow legacyRow;
  QStringList contexts;
  for (const auto &row : targetRows) {
    contexts.append(row.context);
    if (row.context == QStringLiteral("Legacy task")) {
      legacyRow = row;
    }
  }
  QVERIFY(contexts.contains(QStringLiteral("Review design")));
  QVERIFY(contexts.contains(QStringLiteral("Follow up")));
  QVERIFY(contexts.contains(QStringLiteral("Legacy task")));
  QVERIFY(legacyRow.nodeId.startsWith(QStringLiteral("source:")));
  QVERIFY(legacyRow.nodeId.count(QLatin1Char(':')) >= 2);

  // Unchanged ID-less task anchor resolves to Legacy task in TodoDocument.
  const auto parsedDoc = TodoDocument::parse(QString::fromUtf8(todoSource));
  QVERIFY(parsedDoc.isValid());
  const TodoList *foundList = nullptr;
  const TodoItem *foundItem = parsedDoc.findItemByAnchor(legacyRow.nodeId, &foundList);
  QVERIFY(foundItem && foundList);
  QCOMPARE(foundItem->m_fields.m_title, QStringLiteral("Legacy task"));

  // GraphViewWindowController renders task titles with distinct occurrence IDs.
  GraphViewWindowController graph(m_services, m_targetId);
  graph.setVisible(true);
  QTRY_VERIFY_WITH_TIMEOUT(!graph.projection().isEmpty(), 5000);
  const auto json = QJsonDocument::fromJson(graph.projection()).object();
  const auto crossLinks = json.value(QStringLiteral("crossLinks")).toArray();
  QCOMPARE(crossLinks.size(), 1);
  const auto linkId = crossLinks.first().toObject().value(QStringLiteral("id")).toString();
  const auto occs = graph.occurrencesForLink(linkId);
  QCOMPARE(occs.size(), 3);
  QSet<QString> occIds(occs.begin(), occs.end());
  QCOMPARE(occIds.size(), 3);
  QStringList occTexts;
  for (const auto &occId : occs) {
    occTexts.append(graph.occurrenceText(occId));
  }
  QVERIFY(occTexts.contains(QStringLiteral("Review design")));
  QVERIFY(occTexts.contains(QStringLiteral("Follow up")));
  QVERIFY(occTexts.contains(QStringLiteral("Legacy task")));

  // Replacing an ID-less task at the same offset with a different task linking to the same URL
  // must invalidate the old occurrence anchor so activation rejects it instead of revealing the
  // wrong task.
  QByteArray replacedSource = todoSource;
  replacedSource.replace("- [ ] Legacy task\n  > Old note [Legacy](target.md).\n",
                         "- [ ] Other task!\n  > New note [Other](target.md).\n");
  QVERIFY(replacedSource != todoSource);
  QVERIFY(todoBuf.setContentRaw(replacedSource));
  QVERIFY(m_buffers->saveBuffer(todoBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(todoBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(todoBuf));

  const auto replacedDoc = TodoDocument::parse(QString::fromUtf8(replacedSource));
  QVERIFY(replacedDoc.isValid());
  QCOMPARE(replacedDoc.findItemByAnchor(legacyRow.nodeId), nullptr);

  NoteLinkController controller(m_services);
  QSignalSpy statusSpy(&controller, &NoteLinkController::statusMessage);
  controller.activate(m_targetId, legacyRow, true);
  QCOMPARE(statusSpy.count(), 1);

  // Rename target.md and reuse the old path; registered target.md#arch still resolves to
  // m_targetId.
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto imposterId =
      m_notebooks->createFile(m_notebook, QString(), QStringLiteral("target.md"));
  QVERIFY(!imposterId.isEmpty());
  bool registered = false;
  const auto loc = m_links->resolveLink(todoBuf, QStringLiteral("target.md#arch"), &registered);
  QVERIFY(registered);
  QCOMPARE(loc.status, NoteLinkStatus::Unique);
  QCOMPARE(loc.targetId, m_targetId);
  QCOMPARE(loc.node.relativePath, QStringLiteral("moved.md"));

  // Invalid TODO syntax fails closed during sync and preserves persisted bindings.
  QVERIFY(todoBuf.setContentRaw("Not a valid todo block\n"));
  QVERIFY(m_buffers->saveBuffer(todoBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(todoBuf.id()), 5000);
  QVERIFY(!m_links->syncBufferLinks(todoBuf));
  const auto preserved = m_links->bindings(todoBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(preserved.size(), 3);

  // Empty TODO document is valid and clears bindings.
  QVERIFY(todoBuf.setContentRaw(QByteArray()));
  QVERIFY(m_buffers->saveBuffer(todoBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(todoBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(todoBuf));
  const auto cleared = m_links->bindings(todoBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(cleared.isEmpty());
}

QTEST_GUILESS_MAIN(TestNoteLinkExtractors)
#include "test_notelinkextractors.moc"
