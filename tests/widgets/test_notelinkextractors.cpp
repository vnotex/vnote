#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextDocument>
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
  void asciiDocLinksUseNativeSpansAndLazyOccurrences();
  void asciiDocRefreshTracksClosedNotes();
  void typstTracksUnicodeEscapedEncodedAndFailsClosedOnSyntaxError();
  void todoTracksTaskNoteLinksGraphAndFailsClosed();
  void richTextTracksHtmlLinksGraphBacklinksAndFailsClosed();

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

void TestNoteLinkExtractors::asciiDocLinksUseNativeSpansAndLazyOccurrences() {
  const auto sourceId = m_notebooks->createFile(m_notebook, {}, QStringLiteral("source.adoc"));
  const auto otherId = m_notebooks->createFile(m_notebook, {}, QStringLiteral("other note.vhtml"));
  QVERIFY(!sourceId.isEmpty() && !otherId.isEmpty());
  const auto source = QStringLiteral(
      "\ufeff= Links\r\n:page: target.md\r\n\r\n"
      "\U0001f30d \u4e2d link:{page}[First] and link:target.md[Second]\r\n\r\n"
      "* xref:other%20note.vhtml#intro[Other]\r\n\r\n"
      "xref:target.md[Local] <<target.md>> link:#target.md[Here] image:target.md[]\r\n\r\n"
      "`link:target.md[Code]` \\link:target.md[Escaped]\r\n\r\n"
      "// link:target.md[Comment]\r\n\r\n----\r\nlink:target.md[Listing]\r\n----\r\n");
  QString error;
  const auto spans = m_links->parseLinks(QStringLiteral("AsciiDoc"), source, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(spans.size(), 3);
  const QStringList macros{QStringLiteral("link:{page}[First]"),
                           QStringLiteral("link:target.md[Second]"),
                           QStringLiteral("xref:other%20note.vhtml#intro[Other]")};
  for (int i = 0; i < spans.size(); ++i) {
    const auto &span = spans.at(i);
    QCOMPARE(source.mid(span.sourceStart, span.sourceEnd - span.sourceStart), macros.at(i));
    QCOMPARE(span.lineNumber, i == 2 ? 6 : 4);
    QCOMPARE(span.destinationStart, -1);
    QCOMPARE(span.destinationEnd, -1);
  }
  auto buffer = m_buffers->openBuffer({m_notebook, QStringLiteral("source.adoc")});
  QVERIFY(m_links->supports(buffer));
  QVERIFY(buffer.setContentRaw(source.toUtf8()));
  QVERIFY(m_buffers->saveBuffer(buffer.id()));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QVERIFY(m_links->linkEdges(sourceId, false, &error).isEmpty());
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY2(m_links->syncBufferLinks(buffer, &error), qPrintable(error));
  const auto edges = m_links->linkEdges(sourceId, false, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(edges.size(), 2);
  for (const auto &edge : edges) {
    QVERIFY(edge.context.isEmpty());
    QCOMPARE(edge.sourceStart, -1);
  }
  const auto incoming = m_links->links(m_targetId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(incoming.size(), 2);
  auto canonical = source.mid(1);
  canonical.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  for (int i = 0; i < incoming.size(); ++i) {
    const auto &row = incoming.at(i);
    QCOMPARE(row.url, QStringLiteral("target.md"));
    QCOMPARE(row.sourceId, sourceId);
    QCOMPARE(row.lineNumber, 4);
    QCOMPARE(canonical.mid(row.sourceStart, row.sourceEnd - row.sourceStart), macros.at(i));
    QCOMPARE(row.context.mid(row.columnStart, row.columnEnd - row.columnStart), macros.at(i));
  }
  const auto other = m_links->links(otherId, true, &error);
  QCOMPARE(other.size(), 1);
  QCOMPARE(other.first().url, QStringLiteral("other%20note.vhtml#intro"));

  QVERIFY(buffer.setContentRaw("= No more links\n"));
  QVERIFY(m_buffers->saveBuffer(buffer.id()));
  QTRY_VERIFY(!m_buffers->isSaveQueueBusy(buffer.id()));
  QCOMPARE(m_links->linkEdges(sourceId, false).size(), 2);
  QVERIFY(m_links->syncBufferLinks(buffer));
  QVERIFY(m_links->linkEdges(sourceId, false).isEmpty());
  QVERIFY(m_links->linkEdges(m_targetId, true).isEmpty());
}

void TestNoteLinkExtractors::asciiDocRefreshTracksClosedNotes() {
  const auto path = QStringLiteral("source.AsCiiDoc");
  const auto sourceId = m_notebooks->createFile(m_notebook, {}, path);
  QVERIFY(!sourceId.isEmpty());
  QFile file(m_notebooks->buildAbsolutePath(m_notebook, path));
  const QByteArray body("= Source\n\nlink:target.md[Target]\n");
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(body), body.size());
  file.close();
  QSignalSpy refreshed(m_links.get(), &NoteLinkService::refreshFinished);
  m_links->refreshNotebook(m_notebook);
  QTRY_COMPARE(refreshed.size(), 1);
  QVERIFY2(refreshed.first().at(1).toBool(), qPrintable(refreshed.first().at(2).toString()));
  const auto edges = m_links->linkEdges(m_targetId, true);
  QCOMPARE(edges.size(), 1);
  QCOMPARE(edges.first().sourceId, sourceId);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), body);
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

void TestNoteLinkExtractors::richTextTracksHtmlLinksGraphBacklinksAndFailsClosed() {
  const auto cafeId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("café.md"));
  const auto euroId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("€.md"));
  const auto richId = m_notebooks->createFile(m_notebook, QString(), QStringLiteral("note.vhtml"));
  QVERIFY(!cafeId.isEmpty());
  QVERIFY(!euroId.isEmpty());
  QVERIFY(!richId.isEmpty());

  // Install a global resource provider trap to prove SealedRichTextDocument never invokes it.
  bool globalResourceProviderHit = false;
  const auto prevProvider = QTextDocument::defaultResourceProvider();
  QTextDocument::setDefaultResourceProvider([&globalResourceProviderHit](const QUrl &) -> QVariant {
    globalResourceProviderHit = true;
    return QVariant(QStringLiteral("body { white-space: pre; }"));
  });
  const auto restoreProvider =
      qScopeGuard([&prevProvider]() { QTextDocument::setDefaultResourceProvider(prevProvider); });

  // HTML exercises:
  // - entity decoding in double-quoted href (caf&eacute;.md -> café.md, &#128;.md -> €.md)
  // - single-quoted href (Qt does NOT decode entities inside single-quoted attributes)
  // - adjacent merged anchor runs, cross-node whitespace collapse, non-anchor <img> split,
  //   empty anchor non-split, <address> inline, <pre> newline split, white-space:pre-wrap split
  // - comments, <style>, <script>, quoted fake anchors, and <img> must NOT be extracted.
  const QByteArray richHtml =
      "<!DOCTYPE html><html><head>"
      "<link rel=\"stylesheet\" href=\"trap.css\"/>"
      "<style>/* <a href=\"target.md\">StyleFake</a> */</style>"
      "<script>var s = '<a href=\"target.md\">ScriptFake</a>';</script>"
      "</head><body>"
      "<!-- <a href=\"target.md\">CommentFake</a> -->"
      "<p><span title=\"<a href='target.md'>QuotedFake</a>\">plain</span></p>"
      "<p><a href=\"target.md#s1\">First </a> <a href=\"target.md#s1\"><b>Merged</b></a>"
      "<img src=\"pic.png\"/><a href=\"target.md#s1\">AfterImg</a></p>"
      "<p><a href=\"caf&eacute;.md\">Caf&eacute;&nbsp;Link</a>"
      "<a href=\"empty.md\"></a>"
      "<a href=\"caf&eacute;.md\">Cont</a></p>"
      "<p><a href=\"&#128;.md\">Euro &amp;lt;</a></p>"
      "<pre><a href=\"target.md\">Pre1\nPre2</a></pre>"
      "<p style=\"white-space:pre-wrap\"><a href=\"target.md\">Wrap1\nWrap2</a></p>"
      "</body></html>";

  auto richBuf = m_buffers->openBuffer({m_notebook, QStringLiteral("note.vhtml")});
  QVERIFY(m_links->supports(richBuf));
  QVERIFY(richBuf.setContentRaw(richHtml));
  QVERIFY(m_buffers->saveBuffer(richBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(richBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(richBuf));
  QVERIFY(!globalResourceProviderHit);

  // Verify bindings: target.md#s1, target.md, café.md, €.md.
  QString error;
  const auto bindings = m_links->bindings(richBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(bindings.size(), 4);

  // Backlinks on target.md: 2 from target.md#s1 ("First Merged", "AfterImg")
  // + 2 from <pre> ("Pre1", "Pre2") + 2 from pre-wrap ("Wrap1", "Wrap2") = 6 occurrences.
  const auto targetRows = m_links->links(m_targetId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(targetRows.size(), 6);

  // Verify parity against a QTextDocument loaded with the exact same HTML.
  QTextDocument parityDoc;
  parityDoc.setResourceProvider([](const QUrl &) -> QVariant { return {}; });
  parityDoc.setHtml(QString::fromUtf8(richHtml));
  const auto docRuns = extractRichTextLinkRuns(&parityDoc);
  QSet<QString> docAnchors;
  for (const auto &r : docRuns) {
    docAnchors.insert(r.m_anchor);
  }
  for (const auto &row : targetRows) {
    QVERIFY2(docAnchors.contains(row.nodeId), qPrintable(row.nodeId));
  }

  // Verify café.md backlink merged across empty anchor and normalized &nbsp;.
  const auto cafeRows = m_links->links(cafeId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(cafeRows.size(), 1);
  QCOMPARE(cafeRows.first().context, QStringLiteral("Café LinkCont"));
  QVERIFY(docAnchors.contains(cafeRows.first().nodeId));

  // Verify €.md backlink decoded &#128; -> € and single-pass &amp;lt; -> &lt;.
  const auto euroRows = m_links->links(euroId, true, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(euroRows.size(), 1);
  QCOMPARE(euroRows.first().context, QStringLiteral("Euro &lt;"));

  // GraphViewWindowController renders readable anchor text with distinct occurrence IDs.
  GraphViewWindowController graph(m_services, m_targetId);
  graph.setVisible(true);
  QTRY_VERIFY_WITH_TIMEOUT(!graph.projection().isEmpty(), 5000);
  const auto json = QJsonDocument::fromJson(graph.projection()).object();
  const auto crossLinks = json.value(QStringLiteral("crossLinks")).toArray();
  QCOMPARE(crossLinks.size(), 1);
  const auto linkId = crossLinks.first().toObject().value(QStringLiteral("id")).toString();
  const auto occs = graph.occurrencesForLink(linkId);
  QCOMPARE(occs.size(), 6);
  QSet<QString> occIds(occs.begin(), occs.end());
  QCOMPARE(occIds.size(), 6);
  QStringList occTexts;
  for (const auto &occId : occs) {
    occTexts.append(graph.occurrenceText(occId));
  }
  QVERIFY(occTexts.contains(QStringLiteral("First Merged")));
  QVERIFY(occTexts.contains(QStringLiteral("AfterImg")));
  QVERIFY(occTexts.contains(QStringLiteral("Pre1")));
  QVERIFY(occTexts.contains(QStringLiteral("Pre2")));
  QVERIFY(occTexts.contains(QStringLiteral("Wrap1")));
  QVERIFY(occTexts.contains(QStringLiteral("Wrap2")));

  // Rename target.md and place an imposter at target.md; registered link still resolves to
  // m_targetId.
  QVERIFY(
      m_notebooks->renameFile(m_notebook, QStringLiteral("target.md"), QStringLiteral("moved.md")));
  const auto imposterId =
      m_notebooks->createFile(m_notebook, QString(), QStringLiteral("target.md"));
  QVERIFY(!imposterId.isEmpty());
  bool registered = false;
  const auto loc = m_links->resolveLink(richBuf, QStringLiteral("target.md#s1"), &registered);
  QVERIFY(registered);
  QCOMPARE(loc.status, NoteLinkStatus::Unique);
  QCOMPARE(loc.targetId, m_targetId);
  QCOMPARE(loc.node.relativePath, QStringLiteral("moved.md"));

  // Stale backlink detection: changing link text invalidates the old nodeId anchor.
  NoteLinkRow staleRow;
  for (const auto &row : targetRows) {
    if (row.context == QStringLiteral("First Merged")) {
      staleRow = row;
      break;
    }
  }
  QVERIFY(!staleRow.nodeId.isEmpty());
  QByteArray mutatedHtml = richHtml;
  mutatedHtml.replace("First ", "Changed ");
  QVERIFY(richBuf.setContentRaw(mutatedHtml));
  QVERIFY(m_buffers->saveBuffer(richBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(richBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(richBuf));
  NoteLinkController controller(m_services);
  QSignalSpy statusSpy(&controller, &NoteLinkController::statusMessage);
  controller.activate(m_targetId, staleRow, true);
  QCOMPARE(statusSpy.count(), 1);

  // Background worker-thread refresh (NoteLinkService::refreshNotebook) succeeds cleanly.
  QSignalSpy refreshSpy(m_links.get(), &NoteLinkService::refreshFinished);
  m_links->refreshNotebook(m_notebook);
  QTRY_COMPARE_WITH_TIMEOUT(refreshSpy.count(), 1, 10000);
  QVERIFY(refreshSpy.first().at(1).toBool());
  QVERIFY(!globalResourceProviderHit);

  // Malformed HTML (NUL byte, unterminated tag after valid link, unterminated comment,
  // unterminated <style>, unterminated quote in </style x=">, and adversarial repeated
  // unclosed </style sequences) must fail closed in linear time and preserve persisted bindings.
  QByteArray adversarialStyle("<style>");
  adversarialStyle.reserve(7 + 5000 * 8);
  for (int i = 0; i < 5000; ++i) {
    adversarialStyle.append("</style ");
  }
  const QVector<QByteArray> malformedSamples = {
      QByteArray("<p><a href=\"moved.md\">Ok</a></p>\0", 33),
      QByteArray("<p><a href=\"moved.md\">Ok</a></p><a href=\"broken"),
      QByteArray("<p><a href=\"moved.md\">Ok</a></p><!-- unterminated"),
      QByteArray("<p><a href=\"moved.md\">Ok</a></p><style>body{color:red}"),
      QByteArray("<style></style x=\">"),
      adversarialStyle,
  };
  for (const auto &bad : malformedSamples) {
    QVERIFY(richBuf.setContentRaw(bad));
    QVERIFY(m_buffers->saveBuffer(richBuf.id()));
    QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(richBuf.id()), 5000);
    QVERIFY(!m_links->syncBufferLinks(richBuf));
    const auto preserved = m_links->bindings(richBuf, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(preserved.size(), 4);
  }

  // Empty .vhtml is valid and clears bindings.
  QVERIFY(richBuf.setContentRaw(QByteArray()));
  QVERIFY(m_buffers->saveBuffer(richBuf.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!m_buffers->isSaveQueueBusy(richBuf.id()), 5000);
  QVERIFY(m_links->syncBufferLinks(richBuf));
  const auto cleared = m_links->bindings(richBuf, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QVERIFY(cleared.isEmpty());
}

QTEST_MAIN(TestNoteLinkExtractors)
#include "test_notelinkextractors.moc"
