#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGraphicsScene>
#include <QGraphicsTextItem>
#include <QGraphicsView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QUuid>
#include <QWheelEvent>
#include <QWidgetAction>
#include <QtTest>
#include <controllers/graphviewwindowcontroller.h>
#include <controllers/notificationrouter.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/mindmapeditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/memorybuffersource.h>
#include <core/services/nodetransferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/services/notificationservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/widgetconfig.h>
#include <gui/services/themeservice.h>
#include <memory>
#include <vxcore/vxcore.h>
#include <widgets/editors/graphvieweditor.h>
#include <widgets/findandreplacewidget2.h>
#include <widgets/graphviewwindow.h>
#include <widgets/inlinebanner.h>
#include <widgets/notificationtoast.h>
#include <widgets/propertydefs.h>

using namespace vnotex;

class TestGraphViewWindow : public QObject {
  Q_OBJECT
private slots:
  void init();
  void cleanup();
  void lazyNativeGraphAndCoalescedInvalidation();
  void backlinksShowSourcePassagesAndNavigate();
  void directedRepeatedReciprocalAndSelfLinks();
  void filenameTopicsKeepDistinctNoteIdentities();
  void linkArrowShowsAllReferencesReadonly();
  void linkIdentitySurvivesReferencesAndRename();
  void nodeGesturesSelectOrActivateExactlyOnce();
  void selectionExpandsOneHopWithTraversalMarkers();
  void traversalGesturesCancelStaleRequests();
  void traversalQueriesAreAtomic_data();
  void traversalQueriesAreAtomic();
  void traversalFailureAndRefreshKeepExploration();
  void linkLocationsStayBoundedAndRefreshSurvivingState();
  void referenceRowsFitTheirContent();
  void readonlyGraphNeverWrites();
  void stalePassageIsNotFabricated();
  void metadataRefreshRequiresExplicitConsent();
  void refreshSelectionChangesCancelConsent();
  void pendingMoveResumeUsesDurableTransaction_data();
  void pendingMoveResumeUsesDurableTransaction();
  void validEmptyGraphDiffersFromUnavailableRoot();
  void invalidationDuringSourceReadIsNotLost();
  void themeAndFontChangesPreserveReadonlyProjection();
  void incidentLinksFollowSelectionAndTheme();
  void toolbarUsesThemedIconsAndSharedZoom();
  void findAndReadableWidthKeepGraphReadonly();
  void lazySnippetLoadingDefersSourceReadsAndHandlesReentrancy();
  void unavailableTargetsBannerDetailsAndClose();

private:
  void openGraph(const Buffer2 &p_root);
  QString nodeId(const Buffer2 &p_buffer) const;
  GraphViewEditor *editor() const;
  QString linkId(const QString &p_source, const QString &p_target) const;
  QListWidget *details() const;
  QPoint locationPoint(int p_row) const;
  QGraphicsTextItem *topicItem(const QString &p_id) const;
  Buffer2 createNote(const QString &p_name, const QByteArray &p_text,
                     const QString &p_notebook = QString());
  bool setBindings(const Buffer2 &p_buffer, const QJsonArray &p_links);
  bool hasTraversalMarker(const QString &p_id, bool p_traversed) const;
  QTemporaryDir m_directory;
  const QByteArray m_processTemporaryRoot = qgetenv("TMP");
  VxCoreContextHandle m_context = nullptr;
  ServiceLocator m_services;
  NotebookIoGate m_gate;
  std::unique_ptr<ConfigCoreService> m_configCore;
  std::unique_ptr<ConfigMgr2> m_config;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<NoteLinkService> m_links;
  std::unique_ptr<FileTypeCoreService> m_types;
  std::unique_ptr<SyncWorkQueueManager> m_queues;
  std::unique_ptr<CommentService> m_comments;
  std::unique_ptr<NodeTransferService> m_transfers;
  std::unique_ptr<GraphViewWindow> m_graph;
  QString m_notebook;
  Buffer2 m_graphBuffer;
  Buffer2 m_source;
  Buffer2 m_target;
  const QByteArray m_text =
      "First [target](target.md).\nSecond [target](target.md), [target](target.md).\n";
};

void TestGraphViewWindow::init() {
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
  m_configCore = std::make_unique<ConfigCoreService>(m_context);
  m_config = std::make_unique<ConfigMgr2>(m_configCore.get());
  m_config->init();
  m_services.registerService(m_configCore.get());
  m_services.registerService(m_config.get());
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
  m_queues = std::make_unique<SyncWorkQueueManager>();
  m_buffers->setSyncWorkQueueManager(m_queues.get());
  m_services.registerService(m_queues.get());
  m_comments = std::make_unique<CommentService>(m_notebooks.get(), &m_gate, m_hooks.get());
  m_services.registerService(m_comments.get());
  m_transfers = std::make_unique<NodeTransferService>(
      m_notebooks.get(), m_buffers.get(), m_comments.get(), m_queues.get(), &m_gate, m_hooks.get());
  m_services.registerService(m_transfers.get());
  m_types = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_services.registerService(m_types.get());
  m_links = std::make_unique<NoteLinkService>(m_services);
  m_services.registerService(m_links.get());
  m_buffers->setNoteLinkService(m_links.get());
  m_notebook = m_notebooks->createNotebook(
      m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"Graph links\"}"), NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  const auto targetId = m_notebooks->createFile(m_notebook, {}, QStringLiteral("target.md"));
  QVERIFY(!targetId.isEmpty());
  QVERIFY(!m_notebooks->createFile(m_notebook, {}, QStringLiteral("source.md")).isEmpty());
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::WriteOnly));
  QCOMPARE(source.write(m_text), m_text.size());
  source.close();
  const QJsonObject metadata{
      {QStringLiteral("links"),
       QJsonArray{QJsonObject{{QStringLiteral("url"), QStringLiteral("target.md")},
                              {QStringLiteral("targetId"), targetId}}}}};
  QVERIFY(m_notebooks->updateFileMetadata(
      m_notebook, QStringLiteral("source.md"),
      QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact))));
  m_source = m_buffers->openBuffer({m_notebook, QStringLiteral("source.md")});
  m_target = m_buffers->openBuffer({m_notebook, QStringLiteral("target.md")});
  QVERIFY(m_source.isValid() && m_target.isValid());
  openGraph(m_source);
}

QString TestGraphViewWindow::nodeId(const Buffer2 &p_buffer) const {
  return m_notebooks->getFileInfo(p_buffer.nodeId().notebookId, p_buffer.nodeId().relativePath)
      .value(QStringLiteral("id"))
      .toString();
}

void TestGraphViewWindow::openGraph(const Buffer2 &p_root) {
  m_graph.reset();
  if (m_graphBuffer.isValid())
    QVERIFY(m_buffers->closeBuffer(m_graphBuffer.id()));
  MemoryBufferSource source;
  source.address = QStringLiteral("vx://note-links-graph/%1/test").arg(nodeId(p_root));
  source.displayName = QStringLiteral("Graph");
  source.editorType = QStringLiteral("GraphView");
  source.readOnly = true;
  source.content = QJsonDocument(QJsonObject{{QStringLiteral("rootId"), nodeId(p_root)}})
                       .toJson(QJsonDocument::Compact);
  FileOpenSettings settings;
  settings.m_readOnly = true;
  settings.m_forceMode = true;
  settings.m_previewSourceWindowId = 123;
  settings.m_previewSourceGeneration = 7;
  m_graphBuffer = m_buffers->openMemoryBuffer(std::move(source), settings);
  QVERIFY(m_graphBuffer.isValid());
  m_graph = std::make_unique<GraphViewWindow>(m_services, m_graphBuffer);
  m_graph->applyFileOpenSettings(settings);
  m_graph->setRefreshNotebookId(m_notebook);
  m_graph->resize(1000, 700);
}

GraphViewEditor *TestGraphViewWindow::editor() const {
  return m_graph->findChild<GraphViewEditor *>();
}

QListWidget *TestGraphViewWindow::details() const {
  return qobject_cast<QListWidget *>(editor()->linkWidget());
}

QString TestGraphViewWindow::linkId(const QString &p_source, const QString &p_target) const {
  const auto edges = QJsonDocument::fromJson(editor()->toJson())
                         .object()
                         .value(QStringLiteral("crossLinks"))
                         .toArray();
  for (const auto &value : edges) {
    const auto edge = value.toObject();
    if (edge.value(QStringLiteral("source")).toString() == p_source &&
        edge.value(QStringLiteral("target")).toString() == p_target)
      return edge.value(QStringLiteral("id")).toString();
  }
  return {};
}

QPoint TestGraphViewWindow::locationPoint(int p_row) const {
  auto *list = details();
  list->scrollToItem(list->item(p_row));
  return list->visualItemRect(list->item(p_row)).center();
}

QGraphicsTextItem *TestGraphViewWindow::topicItem(const QString &p_id) const {
  const auto topic = QJsonDocument::fromJson(editor()->nodeJson(p_id))
                         .object()
                         .value(QStringLiteral("topic"))
                         .toString();
  auto *canvas = editor()->findChild<QGraphicsView *>();
  if (!canvas || !canvas->scene())
    return nullptr;
  for (auto *item : canvas->scene()->items()) {
    auto *text = dynamic_cast<QGraphicsTextItem *>(item);
    if (text && text->isVisible() && text->toPlainText() == topic)
      return text;
  }
  return nullptr;
}

Buffer2 TestGraphViewWindow::createNote(const QString &p_name, const QByteArray &p_text,
                                        const QString &p_notebook) {
  const auto &notebook = p_notebook.isEmpty() ? m_notebook : p_notebook;
  if (m_notebooks->createFile(notebook, {}, p_name).isEmpty())
    return {};
  QFile file(m_notebooks->buildAbsolutePath(notebook, p_name));
  if (!file.open(QIODevice::WriteOnly) || file.write(p_text) != p_text.size())
    return {};
  file.close();
  return m_buffers->openBuffer({notebook, p_name});
}

bool TestGraphViewWindow::setBindings(const Buffer2 &p_buffer, const QJsonArray &p_links) {
  return m_notebooks->updateFileMetadata(
      p_buffer.nodeId().notebookId, p_buffer.nodeId().relativePath,
      QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("links"), p_links}})
                            .toJson(QJsonDocument::Compact)));
}

bool TestGraphViewWindow::hasTraversalMarker(const QString &p_id, bool p_traversed) const {
  auto *topic = topicItem(p_id);
  if (!topic || !topic->parentItem())
    return false;
  const auto marker = p_traversed ? QStringLiteral("\u25cf") : QStringLiteral("\u25cb");
  for (auto *item : topic->parentItem()->childItems()) {
    auto *text = dynamic_cast<QGraphicsTextItem *>(item);
    if (text && text->isVisible() && text->toPlainText() == marker)
      return true;
  }
  return false;
}

void TestGraphViewWindow::selectionExpandsOneHopWithTraversalMarkers() {
  const int interval = QApplication::doubleClickInterval();
  QApplication::setDoubleClickInterval(80);
  const auto restoreInterval =
      qScopeGuard([&]() { QApplication::setDoubleClickInterval(interval); });
  const auto rootId = nodeId(m_source), targetId = nodeId(m_target);
  const auto tail = createNote(QStringLiteral("tail.md"), "# Tail\n");
  const QByteArray childText("[back](target.md)\n[tail](tail.md)\n");
  const auto child = createNote(QStringLiteral("child.md"), childText);
  const auto incoming = createNote(QStringLiteral("incoming.md"), "[target](target.md)\n");
  QVERIFY(tail.isValid() && child.isValid() && incoming.isValid());
  const auto childId = nodeId(child), tailId = nodeId(tail), incomingId = nodeId(incoming);
  const QByteArray targetText(
      "[next](child.md#deep)\n[next again](./child.md#deep)\n[self](target.md)\n");
  QCOMPARE(m_target.getContentRaw(), QByteArray());
  QVERIFY(m_target.setContentRaw(targetText));
  QVERIFY(setBindings(m_target,
                      QJsonArray{QJsonObject{{"url", "child.md#deep"}, {"targetId", childId}},
                                 QJsonObject{{"url", "./child.md#deep"}, {"targetId", childId}},
                                 QJsonObject{{"url", "target.md"}, {"targetId", targetId}}}));
  QVERIFY(setBindings(child, QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}},
                                        QJsonObject{{"url", "tail.md"}, {"targetId", tailId}}}));
  QVERIFY(
      setBindings(incoming, QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}}}));
  const auto metadata = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("target.md"));
  const auto descriptor = m_graphBuffer.getContentRaw();
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(controller->isTraversedNode(rootId));
  QCOMPARE(editor()->outline().size(), 2);
  QVERIFY(hasTraversalMarker(rootId, true) && hasTraversalMarker(targetId, false));
  const auto originalEdge = linkId(rootId, targetId);
  const auto originalRows = controller->occurrencesForLink(originalEdge);
  QCOMPARE(originalRows.size(), 3);
  auto *canvas = editor()->findChild<QGraphicsView *>();
  QVERIFY(canvas);
  const auto point = canvas->mapFromScene(topicItem(targetId)->sceneBoundingRect().center());
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QVERIFY(!controller->isTraversedNode(targetId));
  QTRY_VERIFY(controller->isTraversedNode(targetId));
  QCOMPARE(editor()->selectedNodeId(), targetId);
  QCOMPARE(editor()->outline().size(), 4);
  QVERIFY(hasTraversalMarker(targetId, true));
  QVERIFY(hasTraversalMarker(childId, false) && hasTraversalMarker(incomingId, false));
  for (const auto &entry : editor()->outline())
    QVERIFY(entry.id != tailId);
  QVERIFY(!editor()->nodeWidget());
  QCOMPARE(controller->occurrencesForLink(originalEdge), originalRows);
  QCOMPARE(controller->occurrencesForLink(linkId(targetId, childId)).size(), 2);
  QCOMPARE(controller->occurrencesForLink(linkId(targetId, targetId)).size(), 1);
  const auto back = controller->occurrencesForLink(linkId(childId, targetId));
  QCOMPARE(back.size(), 1);
  QVERIFY(controller->occurrence(back.first())->incoming);
  controller->expandNode(tailId); // A valid but undiscovered UUID is not an expansion target.
  QVERIFY(!controller->isTraversedNode(tailId));

  int rootReads = 0, targetReads = 0;
  m_buffers->registerActiveWriter(m_source.id(), 994, [&]() {
    ++rootReads;
    return QString::fromUtf8(m_text);
  });
  m_buffers->registerActiveWriter(m_target.id(), 995, [&]() {
    ++targetReads;
    return QString::fromUtf8(targetText);
  });
  auto freshChild = childText;
  freshChild.replace("[back]", "[BACK]");
  m_buffers->registerActiveWriter(child.id(), 996, [&]() { return QString::fromUtf8(freshChild); });
  const auto unregister = qScopeGuard([&]() {
    m_buffers->unregisterActiveWriter(m_source.id(), 994);
    m_buffers->unregisterActiveWriter(m_target.id(), 995);
    m_buffers->unregisterActiveWriter(child.id(), 996);
  });
  QVERIFY(editor()->selectNode(rootId));
  QVERIFY(editor()->selectNode(targetId));
  QTest::qWait(100);
  QCOMPARE(rootReads, 0);
  QCOMPARE(targetReads, 0); // Already traversed selections never query again.
  QVERIFY(editor()->selectNode(childId));
  QTRY_VERIFY(controller->isTraversedNode(childId));
  QCOMPARE(rootReads, 0); // No BFS or root-neighborhood reload while expanding C.
  QCOMPARE(editor()->outline().size(), 5);
  QVERIFY(hasTraversalMarker(childId, true) && hasTraversalMarker(tailId, false));
  QCOMPARE(controller->occurrencesForLink(originalEdge), originalRows);
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  QVERIFY(editor()->selectLink(linkId(childId, targetId)));
  QTRY_VERIFY(details() && details()->count() == 1);
  const auto *backRow = controller->occurrence(details()->item(0)->data(Qt::UserRole).toString());
  QVERIFY(backRow && backRow->incoming);
  QVERIFY(backRow->row.context.contains(QStringLiteral("[BACK]")));
  QTest::keyClick(details(), Qt::Key_Return);
  QCOMPARE(opened.size(), 1);
  QCOMPARE(opened.last().filePath, QStringLiteral("child.md"));
  QCOMPARE(opened.last().sourcePosition.m_start, 0);
  QCOMPARE(opened.last().sourcePosition.m_end, childText.indexOf('\n'));
  QVERIFY(editor()->selectLink(linkId(targetId, childId)));
  QTRY_VERIFY(details() && details()->count() == 2);
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(0));
  QTest::keyClick(details(), Qt::Key_Return);
  QCOMPARE(opened.size(), 2);
  QCOMPARE(opened.last().anchor, QStringLiteral("deep"));
  QVERIFY(!opened.last().readOnly && !opened.last().forceMode);
  QCOMPARE(opened.last().previewSourceWindowId, ID(0));
  QVERIFY(editor()->selectNode(tailId));
  editor()->commandAction(QStringLiteral("activateNode"))->trigger();
  QCOMPARE(opened.size(), 3);
  QCOMPARE(opened.last().filePath, QStringLiteral("tail.md"));
  QVERIFY(!opened.last().sourcePosition.isValid() && opened.last().anchor.isEmpty());
  QCOMPARE(controller->rootId(), rootId);
  QCOMPARE(m_graphBuffer.getContentRaw(), descriptor);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("target.md")), metadata);
  QCOMPARE(m_target.getContentRaw(), targetText);
  QVERIFY(editor()->isReadOnly() && !editor()->canUndo() && !m_graphBuffer.isModified());
}

void TestGraphViewWindow::traversalGesturesCancelStaleRequests() {
  const int interval = QApplication::doubleClickInterval();
  QApplication::setDoubleClickInterval(120);
  const auto restore = qScopeGuard([&]() { QApplication::setDoubleClickInterval(interval); });
  const auto tail = createNote(QStringLiteral("tail.md"), "Tail\n");
  const QByteArray childText("[tail](tail.md)\n");
  const auto child = createNote(QStringLiteral("child.md"), childText);
  QVERIFY(child.isValid() && tail.isValid());
  QVERIFY(
      setBindings(child, QJsonArray{QJsonObject{{"url", "tail.md"}, {"targetId", nodeId(tail)}}}));
  const auto rootId = nodeId(m_source), targetId = nodeId(m_target), childId = nodeId(child);
  QCOMPARE(m_target.getContentRaw(), QByteArray());
  const QByteArray text("[child](child.md)\n");
  QVERIFY(m_target.setContentRaw(text));
  QVERIFY(
      setBindings(m_target, QJsonArray{QJsonObject{{"url", "child.md"}, {"targetId", childId}}}));
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(controller->isTraversedNode(rootId));
  auto *canvas = editor()->findChild<QGraphicsView *>();
  const auto point = [&]() {
    return canvas->mapFromScene(topicItem(targetId)->sceneBoundingRect().center());
  };
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, point());
  QTest::mouseDClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, point());
  QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, point());
  QTest::qWait(150);
  QVERIFY(!controller->isTraversedNode(targetId));
  for (int cancellation = 0; cancellation < 4; ++cancellation) {
    QVERIFY(editor()->selectNode(rootId));
    QVERIFY(editor()->selectNode(targetId));
    switch (cancellation) {
    case 0:
      canvas->setFocus();
      QTest::keyClick(canvas, Qt::Key_Return);
      break;
    case 1:
      m_graph->hide();
      m_graph->show();
      break;
    case 2:
      editor()->setEnabled(false);
      editor()->setEnabled(true);
      break;
    case 3:
      QVERIFY(editor()->loadProjection(controller->projection()));
      break;
    }
    QTest::qWait(150);
    QVERIFY(!controller->isTraversedNode(targetId));
    QCOMPARE(editor()->outline().size(), 2);
  }
  QVERIFY(editor()->selectNode(rootId));
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::ControlModifier, point());
  QCOMPARE(editor()->selectedNodeIds().size(), 2);
  QTest::qWait(150);
  QVERIFY(!controller->isTraversedNode(targetId));
  QVERIFY(editor()->selectNode(targetId));
  QTest::qWait(70);
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, point());
  QTest::qWait(70);
  QVERIFY(!controller->isTraversedNode(targetId)); // Same-node click restarts the one timer.
  QTRY_VERIFY(controller->isTraversedNode(targetId));
  QCOMPARE(editor()->outline().size(), 3);
  QVERIFY(editor()->selectNode(rootId));
  QGraphicsTextItem *marker = nullptr;
  for (auto *item : topicItem(childId)->parentItem()->childItems()) {
    auto *textItem = dynamic_cast<QGraphicsTextItem *>(item);
    if (textItem && textItem->toPlainText() == QStringLiteral("\u25cb"))
      marker = textItem;
  }
  QVERIFY(marker);
  const auto markerPoint = canvas->viewport()->mapTo(
      m_graph.get(), canvas->mapFromScene(marker->sceneBoundingRect().center()));
  {
    QTest::mousePress(m_graph->windowHandle(), Qt::LeftButton, Qt::NoModifier, markerPoint);
    const auto release = qScopeGuard([&]() {
      QTest::mouseRelease(m_graph->windowHandle(), Qt::LeftButton, Qt::NoModifier, markerPoint);
    });
    QTest::qWait(150);
    QVERIFY(!controller->isTraversedNode(childId)); // Do not reflow during a held press.
  }
  QTRY_VERIFY(controller->isTraversedNode(childId)); // Icon release must rearm without a body hook.
  QCOMPARE(editor()->outline().size(), 4);
  int reads = 0;
  m_buffers->registerActiveWriter(child.id(), 997, [&]() {
    ++reads;
    return QString::fromUtf8(childText);
  });
  const auto unregister =
      qScopeGuard([&]() { m_buffers->unregisterActiveWriter(child.id(), 997); });
  QVERIFY(editor()->selectNode(nodeId(tail)));
  m_graph.reset();
  QTest::qWait(150);
  QCOMPARE(reads, 0); // A retired preview cannot query the tail's incoming source.
}

void TestGraphViewWindow::traversalQueriesAreAtomic_data() {
  QTest::addColumn<QString>("interrupt");
  QTest::newRow("request-during-query") << QStringLiteral("queue");
  QTest::newRow("invalidation-during-query") << QStringLiteral("invalidate");
  QTest::newRow("hide-during-query") << QStringLiteral("hide");
}

void TestGraphViewWindow::traversalQueriesAreAtomic() {
  QFETCH(QString, interrupt);
  const auto child = createNote(QStringLiteral("child.md"), "Child\n");
  const auto tail = createNote(QStringLiteral("tail.md"), "Tail\n");
  const auto other = createNote(QStringLiteral("other.md"), "[tail](tail.md)\n");
  QVERIFY(child.isValid() && tail.isValid() && other.isValid());
  const auto rootId = nodeId(m_source), targetId = nodeId(m_target), otherId = nodeId(other);
  const auto childId = nodeId(child), tailId = nodeId(tail);
  const QByteArray rootText = m_text + "[other](other.md)\n";
  QCOMPARE(m_source.getContentRaw(), m_text);
  QVERIFY(m_source.setContentRaw(rootText));
  QCOMPARE(m_target.getContentRaw(), QByteArray());
  QVERIFY(m_target.setContentRaw("[child](child.md)\n"));
  QVERIFY(
      setBindings(m_source, QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}},
                                       QJsonObject{{"url", "other.md"}, {"targetId", otherId}}}));
  QVERIFY(
      setBindings(m_target, QJsonArray{QJsonObject{{"url", "child.md"}, {"targetId", childId}}}));
  QVERIFY(setBindings(other, QJsonArray{QJsonObject{{"url", "tail.md"}, {"targetId", tailId}}}));
  m_graph->show();
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(controller->isTraversedNode(rootId));
  QCOMPARE(editor()->outline().size(), 3);
  // With lazy snippet loading, expanding targetId queries SQLite edges only unless a link
  // arrow is selected. Select source->target so its re-query on invalidation exercises the
  // source-capture reentrancy boundary while expanding targetId.
  QVERIFY(editor()->selectLink(linkId(rootId, targetId)));
  QTRY_VERIFY(details() && details()->count() == 3);
  int captures = 0;
  m_buffers->registerActiveWriter(m_source.id(), 998, [&]() {
    if (++captures == 1) {
      controller->expandNode(otherId);
      if (interrupt == QLatin1String("invalidate"))
        controller->invalidate();
      else if (interrupt == QLatin1String("hide"))
        m_graph->hide();
    }
    return QString::fromUtf8(rootText);
  });
  const auto unregister =
      qScopeGuard([&]() { m_buffers->unregisterActiveWriter(m_source.id(), 998); });
  QSignalSpy published(controller, &GraphViewWindowController::graphChanged);
  controller->expandNode(targetId);
  if (interrupt == QLatin1String("hide")) {
    QTRY_COMPARE(captures, 1);
    QVERIFY(!controller->isTraversedNode(targetId));
    QCOMPARE(published.size(), 0);
    m_graph->show();
  }
  QTRY_VERIFY(controller->isTraversedNode(targetId) && controller->isTraversedNode(otherId));
  QCOMPARE(editor()->outline().size(), 5);
  QCOMPARE(published.size(), interrupt == QLatin1String("queue") ? 2 : 1);
  QVERIFY(!controller->isTraversedNode(childId) && !controller->isTraversedNode(tailId));
  QVERIFY(hasTraversalMarker(targetId, true) && hasTraversalMarker(otherId, true));
  QVERIFY(hasTraversalMarker(childId, false) && hasTraversalMarker(tailId, false));
}

void TestGraphViewWindow::traversalFailureAndRefreshKeepExploration() {
  const auto rootId = nodeId(m_source), targetId = nodeId(m_target);
  const auto child = createNote(QStringLiteral("child.md"), "Child\n");
  QVERIFY(child.isValid());
  const auto childId = nodeId(child);
  const auto foreignPath = m_directory.filePath(QStringLiteral("foreign"));
  const auto foreignNotebook = m_notebooks->createNotebook(
      foreignPath, QStringLiteral("{\"name\":\"Foreign graph\"}"), NotebookType::Bundled);
  QVERIFY(!foreignNotebook.isEmpty());
  const auto foreign =
      createNote(QStringLiteral("foreign.md"), "[child](child.md)\n", foreignNotebook);
  QVERIFY(foreign.isValid());
  const auto foreignId = nodeId(foreign);
  QVERIFY(
      setBindings(foreign, QJsonArray{QJsonObject{{"url", "child.md"}, {"targetId", childId}}}));
  QCOMPARE(m_source.getContentRaw(), m_text);
  QVERIFY(m_source.setContentRaw(m_text + "[foreign](foreign.md)\n"));
  QVERIFY(setBindings(m_source,
                      QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}},
                                 QJsonObject{{"url", "foreign.md"}, {"targetId", foreignId}}}));
  m_graph->show();
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(controller->isTraversedNode(rootId));
  QCOMPARE(editor()->outline().size(), 3);
  QSignalSpy messages(controller, &GraphViewWindowController::message);
  controller->expandNode(foreignId);
  QVERIFY(m_buffers->closeBuffer(foreign.id()));
  QVERIFY(m_notebooks->closeNotebook(foreignNotebook));
  QTRY_VERIFY(!messages.isEmpty());
  QVERIFY(controller->queryError().isEmpty());
  QVERIFY(!controller->isTraversedNode(foreignId));
  QVERIFY(hasTraversalMarker(foreignId, false));
  QCOMPARE(editor()->outline().size(), 3);
  const auto beforeRetry = messages.size();
  controller->expandNode(foreignId);
  QCOMPARE(messages.size(), beforeRetry + 1); // Terminal failure cannot leave the ID stuck pending.
  QCOMPARE(m_notebooks->openNotebook(foreignPath), foreignNotebook);
  QCOMPARE(vxcore_notebook_rebuild_cache(m_context, foreignNotebook.toUtf8().constData()),
           VXCORE_OK);
  QTRY_VERIFY(controller->isTraversedNode(foreignId));
  QCOMPARE(editor()->outline().size(), 4);
  QVERIFY(hasTraversalMarker(foreignId, true) && hasTraversalMarker(childId, false));
  QVERIFY(!linkId(foreignId, childId).isEmpty());
  QVERIFY(m_source.setContentRaw(m_text));
  QVERIFY(
      setBindings(m_source, QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}}}));
  emit m_links->linksChanged();
  QTRY_VERIFY(linkId(rootId, foreignId).isEmpty());
  QCOMPARE(editor()->outline().size(), 4); // No BFS/pruning: retain the explored foreign cluster.
  QVERIFY(controller->isTraversedNode(foreignId));
  QVERIFY(!controller->isTraversedNode(childId));
  QVERIFY(!linkId(foreignId, childId).isEmpty());
}

void TestGraphViewWindow::cleanup() {
  m_graph.reset();
  m_graphBuffer = {};
  m_source = {};
  m_target = {};
  m_buffers->setNoteLinkService(nullptr);
  m_links.reset();
  m_types.reset();
  m_transfers.reset();
  m_comments.reset();
  m_buffers.reset();
  m_notebooks.reset();
  m_hooks.reset();
  m_queues.reset();
  m_services.registerService<ConfigMgr2>(nullptr);
  m_services.registerService<ConfigCoreService>(nullptr);
  m_config.reset();
  m_configCore.reset();
  vxcore_context_destroy(m_context);
  m_context = nullptr;
  qputenv("TMP", m_processTemporaryRoot);
  qputenv("TEMP", m_processTemporaryRoot);
  qputenv("TMPDIR", m_processTemporaryRoot);
}

void TestGraphViewWindow::lazyNativeGraphAndCoalescedInvalidation() {
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QVERIFY(controller && editor());
  QVERIFY(controller->projection().isEmpty());
  m_graph->show();
  QTRY_VERIFY_WITH_TIMEOUT(!controller->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  QCOMPARE(QJsonDocument::fromJson(editor()->toJson())
               .object()
               .value(QStringLiteral("crossLinks"))
               .toArray()
               .size(),
           1);
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  QVERIFY(editor()->selectLink(linkId(nodeId(m_source), nodeId(m_target))));
  QTRY_VERIFY(details());
  QCOMPARE(details()->count(), 3);
  auto *canvas = editor()->findChild<QGraphicsView *>();
  auto *bubble = canvas->viewport()->findChild<QWidget *>(QStringLiteral("linkWidgetBubble"));
  QVERIFY(bubble && bubble->isAncestorOf(details()));
  QCOMPARE(bubble->parentWidget(), canvas->viewport());
  QVERIFY(!details()->graphicsProxyWidget());
  QVERIFY(!m_graph->findChild<QListWidget *>(QStringLiteral("graphRelationshipDetails")));
  QSignalSpy loads(editor(), &m3::qt::MindMapEditor::documentChanged);
  m_graph->hide();
  const auto before = editor()->toJson();
  QVERIFY(m_notebooks->renameFile(m_notebook, QStringLiteral("source.md"),
                                  QStringLiteral("renamed.md")));
  emit m_links->linksChanged();
  emit m_links->linksChanged();
  QCoreApplication::processEvents();
  QCOMPARE(editor()->toJson(), before);
  m_graph->show();
  QTRY_VERIFY(m_graph->getName().contains(QStringLiteral("renamed.md")));
  QCOMPARE(loads.size(), 1);
  emit m_links->linksChanged();
  emit m_links->linksChanged();
  QCoreApplication::processEvents();
  QCOMPARE(loads.size(), 1); // Identical queries do not reload the native document.
}

void TestGraphViewWindow::backlinksShowSourcePassagesAndNavigate() {
  openGraph(m_target);
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  const auto edge = linkId(nodeId(m_source), nodeId(m_target));
  QVERIFY(!edge.isEmpty());
  QVERIFY(editor()->selectLink(edge));
  QTRY_VERIFY(details() && details()->count() == 3);
  QCOMPARE(details()->item(0)->text(), QStringLiteral("Line 1: First [target](target.md)."));
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  const int starts[] = {6, 34, 55};
  const int ends[] = {25, 53, 74};
  QTRY_VERIFY(details()->isVisible());
  for (int row = 0; row < 3; ++row) {
    const auto point = locationPoint(row);
    QVERIFY(details()->viewport()->rect().contains(point));
    QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
    QCOMPARE(opened.size(), row); // An ordinary widget click selects, never opens.
    QTest::keyClick(details(), row % 2 ? Qt::Key_Enter : Qt::Key_Return);
    QCOMPARE(opened.size(), row + 1);
    QCOMPARE(opened.last().filePath, QStringLiteral("source.md"));
    QCOMPARE(opened.last().sourcePosition.m_start, starts[row]);
    QCOMPARE(opened.last().sourcePosition.m_end, ends[row]);
    QCOMPARE(opened.last().lineNumber, -1);
    QVERIFY(opened.last().searchPatterns.isEmpty());
    QVERIFY(opened.last().targetWorkspaceId.isEmpty());
    QCOMPARE(opened.last().previewSourceWindowId, ID(0));
    QCOMPARE(opened.last().previewSourceGeneration, quint64(0));
    QVERIFY(!opened.last().readOnly);
    QVERIFY(!opened.last().forceMode);
  }
  QCOMPARE(editor()->selectedLinkId(), edge);
  QVERIFY(!editor()->nodeWidget());
  QVERIFY(editor()->selectedNodeId().isEmpty());
  const auto point = locationPoint(0);
  QVERIFY(details()->viewport()->rect().contains(point));
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(opened.size(), 3);
  QTest::mouseDClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QTest::mouseRelease(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(opened.size(), 4);
  QCOMPARE(opened.last().sourcePosition.m_start, 6);
  QVERIFY(editor()->selectNode(nodeId(m_source)));
  editor()->commandAction(QStringLiteral("activateNode"))->trigger();
  QCOMPARE(opened.size(), 5);
  QCOMPARE(opened.last().filePath, QStringLiteral("source.md"));
  QVERIFY(!opened.last().sourcePosition.isValid());
  QVERIFY(opened.last().anchor.isEmpty());
  QCOMPARE(opened.last().lineNumber, -1);
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
}

void TestGraphViewWindow::directedRepeatedReciprocalAndSelfLinks() {
  const auto sourceId = nodeId(m_source);
  const auto targetId = nodeId(m_target);
  const auto thirdId = m_notebooks->createFile(m_notebook, {}, QStringLiteral("third.md"));
  QVERIFY(!thirdId.isEmpty());
  // Opening Buffer2 is lazy. Load the disk baseline before installing unsaved fixture text,
  // otherwise its first snapshot correctly reports an uninitialized mtime as an external change.
  QCOMPARE(m_source.getContentRaw(), m_text);
  QCOMPARE(m_target.getContentRaw(), QByteArray());
  QVERIFY(m_source.setContentRaw(m_text +
                                 "[self](source.md) [self again](source.md) [third](third.md)\n"));
  QVERIFY(m_target.setContentRaw("[back](source.md)\n"));
  const auto bindings = [&](const QString &path, const QJsonArray &links) {
    return m_notebooks->updateFileMetadata(
        m_notebook, path,
        QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("links"), links}})
                              .toJson(QJsonDocument::Compact)));
  };
  QVERIFY(bindings(QStringLiteral("source.md"),
                   QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}},
                              QJsonObject{{"url", "source.md"}, {"targetId", sourceId}},
                              QJsonObject{{"url", "third.md"}, {"targetId", thirdId}}}));
  QVERIFY(bindings(QStringLiteral("target.md"),
                   QJsonArray{QJsonObject{{"url", "source.md"}, {"targetId", sourceId}}}));
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 3);
  const auto document = QJsonDocument::fromJson(editor()->toJson()).object();
  const auto edges = document.value(QStringLiteral("crossLinks")).toArray();
  QCOMPARE(edges.size(), 4);
  int forward = 0, backward = 0, loops = 0;
  QSet<QString> ids;
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  int occurrenceCount = 0;
  for (const auto &value : edges) {
    const auto edge = value.toObject();
    QVERIFY(edge.value(QStringLiteral("directed")).toBool());
    ids.insert(edge.value(QStringLiteral("id")).toString());
    const auto edgeId = edge.value(QStringLiteral("id")).toString();
    const auto style = edge.value(QStringLiteral("style")).toObject();
    QVERIFY(!style.contains(QStringLiteral("vnoteOccurrence")));
    const auto snapshots = style.value(QStringLiteral("vnoteOccurrences")).toArray();
    QVERIFY(!snapshots.isEmpty());
    const auto occurrenceIds = controller->occurrencesForLink(edgeId);
    QVERIFY(!occurrenceIds.isEmpty());
    QVERIFY(!controller->occurrence(edgeId));
    QVERIFY(edge.value(QStringLiteral("topic")).toString().isEmpty());
    int previousStart = -1;
    for (int index = 0; index < occurrenceIds.size(); ++index) {
      const auto *occurrence = controller->occurrence(occurrenceIds.at(index));
      QVERIFY(occurrence);
      QVERIFY(!occurrence->row.needsRefresh);
      QVERIFY(occurrence->row.sourceStart > previousStart);
      previousStart = occurrence->row.sourceStart;
      ++occurrenceCount;
    }
    const auto source = edge.value(QStringLiteral("source")).toString();
    const auto target = edge.value(QStringLiteral("target")).toString();
    forward += source == sourceId && target == targetId;
    backward += source == targetId && target == sourceId;
    loops += source == sourceId && target == sourceId;
  }
  QCOMPARE(ids.size(), 4);
  QCOMPARE(occurrenceCount, 7);
  QCOMPARE(forward, 1);
  QCOMPARE(backward, 1);
  QCOMPARE(loops, 1);
  QCOMPARE(controller->occurrencesForLink(linkId(sourceId, sourceId)).size(), 2);
  QVERIFY(topicItem(sourceId) && topicItem(targetId) && topicItem(thirdId));
  const qreal rootX = topicItem(sourceId)->sceneBoundingRect().center().x();
  const qreal firstX = topicItem(targetId)->sceneBoundingRect().center().x();
  const qreal secondX = topicItem(thirdId)->sceneBoundingRect().center().x();
  QVERIFY((firstX < rootX && rootX < secondX) || (secondX < rootX && rootX < firstX));
  QCOMPARE(editor()->layoutDirection(), m3::qt::MindMapEditor::LayoutDirection::Balanced);
  bool incoming = false, outgoing = false;
  for (const auto &value : edges) {
    const auto edgeId = value.toObject().value(QStringLiteral("id")).toString();
    QVERIFY(editor()->selectLink(edgeId));
    QTRY_VERIFY(details());
    QCOMPARE(details()->count(), controller->occurrencesForLink(edgeId).size());
    for (int row = 0; row < details()->count(); ++row) {
      const auto *item = details()->item(row);
      const auto *occurrence = controller->occurrence(item->data(Qt::UserRole).toString());
      QVERIFY(occurrence);
      QCOMPARE(item->text(), QStringLiteral("Line %1: %2")
                                 .arg(occurrence->row.lineNumber)
                                 .arg(occurrence->row.context));
      QCOMPARE(item->toolTip(), item->text());
      incoming |= occurrence->incoming;
      outgoing |= !occurrence->incoming;
    }
  }
  QVERIFY(incoming && outgoing);
  for (const auto &id : {sourceId, targetId, thirdId}) {
    QVERIFY(editor()->selectNode(id));
    QTest::qWait(1);
    QVERIFY(!editor()->nodeWidget() && !details());
    QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  }
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  auto *canvas = editor()->findChild<QGraphicsView *>();
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_Return);
  QCOMPARE(opened.size(), 1); // A unique neighbor still opens directly from the canvas.
  QCOMPARE(opened.first().filePath, QStringLiteral("third.md"));
  QVERIFY(canvas->hasFocus());
  QVERIFY(!details());
  QVERIFY(editor()->selectNode(sourceId));
  canvas->ensureVisible(topicItem(targetId));
  const auto targetPoint = canvas->mapFromScene(topicItem(targetId)->sceneBoundingRect().center());
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::ControlModifier, targetPoint);
  QCOMPARE(editor()->selectedNodeIds().size(), 2);
  QVERIFY(editor()->selectedNodeId().isEmpty());
  QTRY_VERIFY(!editor()->nodeWidget());
  editor()->clearSelection();
  QVERIFY(editor()->selectedNodeIds().isEmpty());
  QVERIFY(!editor()->nodeWidget());
}

void TestGraphViewWindow::filenameTopicsKeepDistinctNoteIdentities() {
  const auto other = m_notebooks->createNotebook(
      m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"Other graph notebook\"}"), NotebookType::Bundled);
  QVERIFY(!other.isEmpty());
  QVERIFY(!m_notebooks->createFolder(m_notebook, {}, QStringLiteral("one")).isEmpty());
  QVERIFY(!m_notebooks->createFolder(m_notebook, {}, QStringLiteral("two")).isEmpty());
  QVERIFY(!m_notebooks->createFolder(other, {}, QStringLiteral("one")).isEmpty());
  const auto rootId =
      m_notebooks->createFile(m_notebook, QStringLiteral("one"), QStringLiteral("same.md"));
  const auto siblingId =
      m_notebooks->createFile(m_notebook, QStringLiteral("two"), QStringLiteral("same.md"));
  const auto otherId =
      m_notebooks->createFile(other, QStringLiteral("one"), QStringLiteral("same.md"));
  QVERIFY(!rootId.isEmpty() && !siblingId.isEmpty() && !otherId.isEmpty());
  const QSet<QString> expectedIds{rootId, siblingId, otherId};
  QCOMPARE(expectedIds.size(), 3);
  const QByteArray text("[same](../one/same.md)\n");
  const auto metadata = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("links"),
                                 QJsonArray{QJsonObject{
                                     {QStringLiteral("url"), QStringLiteral("../one/same.md")},
                                     {QStringLiteral("targetId"), rootId}}}}})
          .toJson(QJsonDocument::Compact));
  for (const auto &source : {NodeIdentifier{m_notebook, QStringLiteral("two/same.md")},
                             NodeIdentifier{other, QStringLiteral("one/same.md")}}) {
    QFile file(m_notebooks->buildAbsolutePath(source.notebookId, source.relativePath));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(text), text.size());
    file.close();
    QVERIFY(m_notebooks->updateFileMetadata(source.notebookId, source.relativePath, metadata));
  }
  const auto root = m_buffers->openBuffer({m_notebook, QStringLiteral("one/same.md")});
  QVERIFY(root.isValid());
  openGraph(root);
  m_graph->show();
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(!controller->projection().isEmpty());
  QVERIFY2(controller->queryError().isEmpty(), qPrintable(controller->queryError()));
  QCOMPARE(controller->rootLabel(), QStringLiteral("one/same.md"));
  QCOMPARE(m_graph->getName(), QStringLiteral("Graph: one/same.md"));
  const auto projection = QJsonDocument::fromJson(controller->projection()).object();
  const auto nodes = projection.value(QStringLiteral("nodes")).toArray();
  QCOMPARE(nodes.size(), 3);
  QSet<QString> actualIds;
  for (const auto &value : nodes) {
    const auto node = value.toObject();
    actualIds.insert(node.value(QStringLiteral("id")).toString());
    QCOMPARE(node.value(QStringLiteral("topic")).toString(), QStringLiteral("same.md"));
  }
  QCOMPARE(actualIds, expectedIds);
  const auto edges = projection.value(QStringLiteral("crossLinks")).toArray();
  QCOMPARE(edges.size(), 2);
  QSet<QString> sourceIds;
  QSet<QString> occurrenceIds;
  for (const auto &value : edges) {
    const auto edge = value.toObject();
    QCOMPARE(edge.value(QStringLiteral("target")).toString(), rootId);
    sourceIds.insert(edge.value(QStringLiteral("source")).toString());
    const auto rows = controller->occurrencesForLink(edge.value(QStringLiteral("id")).toString());
    QCOMPARE(rows.size(), 1);
    const auto id = rows.first();
    occurrenceIds.insert(id);
    const auto *occurrence = controller->occurrence(id);
    QVERIFY(occurrence && occurrence->incoming);
    QCOMPARE(occurrence->row.sourceStart, 0);
    QCOMPARE(occurrence->row.sourceEnd, text.indexOf('\n'));
    QCOMPARE(controller->occurrenceText(id),
             QStringLiteral("Line 1: %1").arg(occurrence->row.context));
  }
  QCOMPARE(sourceIds, (QSet<QString>{siblingId, otherId}));
  QCOMPARE(occurrenceIds.size(), 2);
  QVERIFY(editor()->selectLink(linkId(siblingId, rootId)));
  QTRY_VERIFY(details() && details()->count() == 1);
  QVERIFY(editor()->selectLink(linkId(otherId, rootId)));
  QTRY_VERIFY(details() && details()->count() == 1);
}

void TestGraphViewWindow::linkArrowShowsAllReferencesReadonly() {
  const auto metadata = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  const auto descriptor = m_graphBuffer.getContentRaw();
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(!controller->projection().isEmpty());
  const auto sourceId = nodeId(m_source);
  const auto targetId = nodeId(m_target);
  const auto edge = linkId(sourceId, targetId);
  const auto ids = controller->occurrencesForLink(edge);
  QCOMPARE(ids.size(), 3);
  QVERIFY(!edge.isEmpty());
  QVERIFY(!controller->occurrence(edge));
  const auto document = editor()->toJson();
  auto *canvas = editor()->findChild<QGraphicsView *>();
  QVERIFY(canvas && canvas->scene());
  QVERIFY(editor()->selectLink(edge));
  QCOMPARE(canvas->scene()->selectedItems().size(), 1);
  auto *arrow = canvas->scene()->selectedItems().first();
  QGraphicsTextItem *label = nullptr;
  for (auto *item : arrow->childItems()) {
    if (auto *text = dynamic_cast<QGraphicsTextItem *>(item)) {
      label = text;
      break;
    }
  }
  QVERIFY(label && !label->isVisible() && label->toPlainText().isEmpty());
  // Empty native link labels retain the rendered curve's midpoint as their editing anchor.
  const auto labelBounds = label->boundingRect();
  const auto scenePoint =
      label->mapToScene(QPointF(labelBounds.center().x(), labelBounds.bottom()));
  const auto point = canvas->mapFromScene(scenePoint);
  QVERIFY(arrow->contains(arrow->mapFromScene(scenePoint)));
  QVERIFY(canvas->viewport()->rect().contains(point));
  editor()->clearSelection();
  QVERIFY(!editor()->nodeWidget() && !editor()->linkWidget());
  const auto rootBounds = topicItem(sourceId)->parentItem()->sceneBoundingRect();
  const auto targetBounds = topicItem(targetId)->parentItem()->sceneBoundingRect();
  const auto sceneBounds = canvas->scene()->sceneRect();
  const auto viewBounds = canvas->sceneRect();
  const auto camera = canvas->viewportTransform();
  QSignalSpy changed(editor(), &m3::qt::MindMapEditor::documentChanged);
  QSignalSpy activated(editor(), &GraphViewEditor::occurrenceActivated);
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  canvas->setFocus();
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(editor()->selectedLinkId(), edge);
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  QTRY_VERIFY(editor()->linkWidget() && details()->isVisible());
  QVERIFY(!editor()->nodeWidget());
  QCOMPARE(details()->count(), 3);
  QVERIFY(details()->selectedItems().isEmpty());
  QVERIFY(canvas->hasFocus());
  QVERIFY(!details()->hasFocus());
  QVERIFY(opened.isEmpty());
  auto *bubble = canvas->viewport()->findChild<QWidget *>(QStringLiteral("linkWidgetBubble"));
  QVERIFY(bubble && bubble->isAncestorOf(details()));
  QCOMPARE(bubble->parentWidget(), canvas->viewport());
  QVERIFY(!details()->graphicsProxyWidget());
  QVERIFY(canvas->viewport()->rect().contains(bubble->geometry()));
  QCOMPARE(topicItem(sourceId)->parentItem()->sceneBoundingRect(), rootBounds);
  QCOMPARE(topicItem(targetId)->parentItem()->sceneBoundingRect(), targetBounds);
  QCOMPARE(canvas->scene()->sceneRect(), sceneBounds);
  QCOMPARE(canvas->sceneRect(), viewBounds);
  QCOMPARE(canvas->viewportTransform(), camera);
  const int starts[] = {6, 34, 55};
  const int ends[] = {25, 53, 74};
  for (int row = 0; row < ids.size(); ++row) {
    QCOMPARE(details()->item(row)->data(Qt::UserRole).toString(), ids.at(row));
    const auto *occurrence = controller->occurrence(ids.at(row));
    QVERIFY(occurrence && !occurrence->incoming);
    QCOMPARE(occurrence->row.sourceStart, starts[row]);
    QCOMPARE(occurrence->row.sourceEnd, ends[row]);
    QCOMPARE(details()->item(row)->text(), controller->occurrenceText(ids.at(row)));
  }
  const QPointer<QListWidget> locations(details());
  QSignalSpy linkWidgets(editor(), &m3::qt::MindMapEditor::linkWidgetChanged);
  editor()->refreshNodeWidget(); // Inactive-kind refresh cannot retire the active link list.
  QCOMPARE(details(), locations.data());
  QTest::qWait(1);
  QCOMPARE(details(), locations.data());
  QCOMPARE(linkWidgets.size(), 0);
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(2));
  QCOMPARE(editor()->selectedOccurrenceId(), ids.at(2));
  QVERIFY(opened.isEmpty());
  QTest::keyClick(details(), Qt::Key_Return);
  QCOMPARE(opened.size(), 1);
  QCOMPARE(opened.first().filePath, QStringLiteral("target.md"));
  QCOMPARE(activated.size(), 1);
  QVERIFY(editor()->selectNode(targetId));
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  QVERIFY(!editor()->linkWidget());
  if (locations) {
    locations->setCurrentRow(0);
    QTest::keyClick(locations.data(), Qt::Key_Return);
  }
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  QCOMPARE(activated.size(), 1);
  QCOMPARE(opened.size(), 1);
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  editor()->refreshNodeWidget();
  editor()->refreshLinkWidget();
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  QCOMPARE(editor()->toJson(), document);
  QCOMPARE(changed.size(), 0);
  QCOMPARE(m_graphBuffer.getContentRaw(), descriptor);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), metadata);
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::ReadOnly));
  QCOMPARE(source.readAll(), m_text);
  QVERIFY(editor()->isReadOnly() && !editor()->canUndo() && !m_graphBuffer.isModified());
}

void TestGraphViewWindow::linkIdentitySurvivesReferencesAndRename() {
  const auto sourceId = nodeId(m_source);
  const auto targetId = nodeId(m_target);
  const QStringList urls{QStringLiteral("target.md#zeta"), QStringLiteral("./target.md#alpha"),
                         QStringLiteral("target.md#two%20words")};
  const QStringList anchors{QStringLiteral("zeta"), QStringLiteral("alpha"),
                            QStringLiteral("two words")};
  QJsonArray bindings;
  for (const auto &url : urls)
    bindings.append(
        QJsonObject{{QStringLiteral("url"), url}, {QStringLiteral("targetId"), targetId}});
  const auto setBindings = [&](int count) {
    QJsonArray current;
    for (int index = 0; index < count; ++index)
      current.append(bindings.at(index));
    return m_notebooks->updateFileMetadata(
        m_notebook, m_links->resolve(sourceId).node.relativePath,
        QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("links"), current}})
                              .toJson(QJsonDocument::Compact)));
  };
  QVERIFY(setBindings(2));
  QCOMPARE(m_source.getContentRaw(), m_text);
  const QByteArray first = "[one](target.md#zeta)\n[two](./target.md#alpha)\n";
  const QByteArray third = "[three](target.md#two%20words)\n";
  const auto fullText = first + third;
  QVERIFY(m_source.setContentRaw(first));
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(!controller->projection().isEmpty());
  const auto edge = linkId(sourceId, targetId);
  QVERIFY(!edge.isEmpty());
  const auto originalIds = controller->occurrencesForLink(edge);
  QCOMPARE(originalIds.size(), 2);
  QVERIFY(editor()->selectLink(edge));
  QTRY_VERIFY(details() && details()->count() == 2);
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(1));
  const auto retained = details()->currentItem()->data(Qt::UserRole).toString();
  QVERIFY(m_source.setContentRaw(fullText));
  QVERIFY(setBindings(3));
  emit m_links->linksChanged();
  QTRY_COMPARE(controller->occurrencesForLink(edge).size(), 3);
  QCOMPARE(linkId(sourceId, targetId), edge);
  QCOMPARE(editor()->selectedLinkId(), edge);
  QTRY_VERIFY(details() && details()->count() == 3);
  QCOMPARE(details()->currentItem()->data(Qt::UserRole).toString(), retained);
  const auto ids = controller->occurrencesForLink(edge);
  QCOMPARE(ids.mid(0, 2), originalIds);
  const auto edges = QJsonDocument::fromJson(editor()->toJson())
                         .object()
                         .value(QStringLiteral("crossLinks"))
                         .toArray();
  QCOMPARE(edges.size(), 1);
  const auto snapshots = edges.first()
                             .toObject()
                             .value(QStringLiteral("style"))
                             .toObject()
                             .value(QStringLiteral("vnoteOccurrences"))
                             .toArray();
  QCOMPARE(snapshots.size(), 3);
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  int sourceStart = 0;
  for (int index = 0; index < ids.size(); ++index) {
    const auto *occurrence = controller->occurrence(ids.at(index));
    QVERIFY(occurrence && !occurrence->incoming);
    QCOMPARE(occurrence->row.url, urls.at(index));
    QCOMPARE(occurrence->row.sourceStart, sourceStart);
    const auto sourceEnd = fullText.indexOf('\n', sourceStart);
    QCOMPARE(occurrence->row.sourceEnd, sourceEnd);
    sourceStart = sourceEnd + 1;
    QCOMPARE(snapshots.at(index).toObject().value(QStringLiteral("url")).toString(),
             urls.at(index));
    QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(index));
    QCOMPARE(opened.size(), index);
    QTest::keyClick(details(), Qt::Key_Enter);
    QCOMPARE(opened.size(), index + 1);
    QCOMPARE(opened.last().anchor, anchors.at(index));
    QCOMPARE(opened.last().filePath, QStringLiteral("target.md"));
    QVERIFY(!opened.last().readOnly && !opened.last().forceMode);
    QVERIFY(opened.last().targetWorkspaceId.isEmpty());
    QCOMPARE(opened.last().previewSourceWindowId, ID(0));
  }
  QVERIFY(m_source.setContentRaw(first));
  QVERIFY(setBindings(2));
  emit m_links->linksChanged();
  QTRY_COMPARE(controller->occurrencesForLink(edge), originalIds);
  QCOMPARE(linkId(sourceId, targetId), edge);
  QTRY_VERIFY(details() && details()->count() == 2);
  QVERIFY(details()->selectedItems().isEmpty()); // Removed row cannot silently select another.
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  // The first occurrence retains its ID when only later references are removed.
  QVERIFY(m_source.setContentRaw(first.left(first.indexOf('\n') + 1)));
  QVERIFY(setBindings(1));
  emit m_links->linksChanged();
  QTRY_COMPARE(controller->occurrencesForLink(edge).size(), 1);
  QCOMPARE(editor()->selectedOccurrenceId(), originalIds.first());
  QTRY_VERIFY(details() && details()->count() == 1);
  QCOMPARE(details()->currentItem()->data(Qt::UserRole).toString(), originalIds.first());
  QVERIFY(m_buffers->saveBuffer(m_source.id()));
  QVERIFY(m_notebooks->renameFile(m_notebook, QStringLiteral("source.md"),
                                  QStringLiteral("renamed.md")));
  emit m_links->linksChanged();
  QTRY_COMPARE(controller->rootLabel(), QStringLiteral("renamed.md"));
  QCOMPARE(controller->rootId(), sourceId);
  QCOMPARE(linkId(sourceId, targetId), edge);
  QCOMPARE(controller->occurrencesForLink(edge), QStringList{originalIds.first()});
  QVERIFY(editor()->selectLink(edge));
  QTRY_VERIFY(details() && details()->count() == 1);
  QVERIFY(m_source.setContentRaw("No references remain.\n"));
  QVERIFY(setBindings(0));
  emit m_links->linksChanged();
  QTRY_VERIFY(controller->occurrencesForLink(edge).isEmpty());
  QTRY_VERIFY(!editor()->linkWidget());
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  QVERIFY(linkId(sourceId, targetId).isEmpty());
  QVERIFY(!editor()->selectLink(edge));
  QVERIFY(editor()->isReadOnly() && !editor()->canUndo());
}

void TestGraphViewWindow::nodeGesturesSelectOrActivateExactlyOnce() {
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  auto *canvas = editor()->findChild<QGraphicsView *>();
  QVERIFY(canvas && topicItem(nodeId(m_source)) && topicItem(nodeId(m_target)));
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  QSignalSpy sourceRequested(m_graph.get(), &GraphViewWindow::sourceNoteRequested);
  const auto graph = editor()->toJson();
  const auto metadata = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  QTRY_VERIFY(canvas->viewport()->rect().contains(
      canvas->mapFromScene(topicItem(nodeId(m_source))->parentItem()->sceneBoundingRect())
          .boundingRect()));
  const auto rootPoint =
      canvas->mapFromScene(topicItem(nodeId(m_source))->sceneBoundingRect().center());
  QCOMPARE(canvas->itemAt(rootPoint), topicItem(nodeId(m_source)));
  QVERIFY(!canvas->viewport()->childAt(rootPoint));
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, rootPoint);
  QCOMPARE(sourceRequested.size(), 0);
  QVERIFY(opened.isEmpty());
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_source));
  QCOMPARE(canvas->mapFromScene(topicItem(nodeId(m_source))->sceneBoundingRect().center()),
           rootPoint);
  QTest::mouseDClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, rootPoint);
  QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, rootPoint);
  QCOMPARE(sourceRequested.size(), 1);
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_Return);
  QCOMPARE(sourceRequested.size(), 2);
  QTest::keyClick(canvas, Qt::Key_Enter);
  QCOMPARE(sourceRequested.size(), 3);
  QVERIFY(canvas->hasFocus());
  QVERIFY(!editor()->nodeWidget() && !details());
  QTest::keyClick(canvas, Qt::Key_Right);
  QCOMPARE(sourceRequested.size(), 3);
  QVERIFY(opened.isEmpty());
  QTRY_COMPARE(editor()->selectedNodeId(), nodeId(m_target));
  QTRY_VERIFY(canvas->viewport()->rect().contains(
      canvas->mapFromScene(topicItem(nodeId(m_target))->parentItem()->sceneBoundingRect())
          .boundingRect()));
  auto relatedPoint =
      canvas->mapFromScene(topicItem(nodeId(m_target))->sceneBoundingRect().center());
  QCOMPARE(canvas->itemAt(relatedPoint), topicItem(nodeId(m_target)));
  QTest::mouseClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, relatedPoint);
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_target));
  QVERIFY(opened.isEmpty());
  QVERIFY(!QApplication::activeModalWidget());
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  relatedPoint = canvas->mapFromScene(topicItem(nodeId(m_target))->sceneBoundingRect().center());
  QTest::mouseDClick(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, relatedPoint);
  QTest::mouseRelease(canvas->viewport(), Qt::LeftButton, Qt::NoModifier, relatedPoint);
  QCOMPARE(opened.size(), 1);
  QVERIFY(!QApplication::activeModalWidget());
  QVERIFY(!editor()->nodeWidget() && !details());
  QCOMPARE(opened.first().filePath, QStringLiteral("target.md"));
  QCOMPARE(sourceRequested.size(), 3);
  canvas->setFocus();
  QTest::keyClick(canvas, Qt::Key_Return);
  QCOMPARE(opened.size(), 2);
  QTest::keyClick(canvas, Qt::Key_Enter);
  QCOMPARE(opened.size(), 3);
  for (const auto &event : opened) {
    QCOMPARE(event.filePath, QStringLiteral("target.md"));
    QVERIFY(event.anchor.isEmpty() && !event.sourcePosition.isValid());
    QCOMPARE(event.lineNumber, -1);
    QVERIFY(!event.readOnly && !event.forceMode && !event.detachedView);
    QVERIFY(event.targetWorkspaceId.isEmpty());
    QCOMPARE(event.previewSourceWindowId, ID(0));
    QCOMPARE(event.previewSourceGeneration, quint64(0));
  }
  QVERIFY(!editor()->nodeWidget() && !details());

  const auto edge = linkId(nodeId(m_source), nodeId(m_target));
  QVERIFY(editor()->selectLink(edge));
  QTRY_VERIFY(details() && details()->count() == 3);
  QVERIFY(!details()->hasFocus());
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(1));
  QTest::keyClick(details(), Qt::Key_Return);
  QCOMPARE(opened.size(), 4);
  QTest::keyClick(details(), Qt::Key_Down);
  QCOMPARE(details()->currentRow(), 2);
  QTest::keyClick(details(), Qt::Key_C, Qt::ControlModifier);
  QCOMPARE(QApplication::clipboard()->text(), details()->currentItem()->text());
  QTest::keyClick(details(), Qt::Key_Delete);
  QTest::keyClick(details(), Qt::Key_Escape);
  QCOMPARE(editor()->selectedLinkId(), edge);
  QCOMPARE(sourceRequested.size(), 3);
  QCOMPARE(opened.size(), 4);

  QVERIFY(editor()->selectNode(nodeId(m_target)));
  editor()->commandAction(QStringLiteral("activateNode"))->trigger();
  QCOMPARE(opened.size(), 5); // No deferred popup focus or arbitrary occurrence selection.
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  controller->activateNode(QUuid::createUuid().toString(QUuid::WithoutBraces));
  QCOMPARE(opened.size(), 5); // Unrelated UUIDs are not admitted by this graph.
  QVERIFY(editor()->loadProjection(controller->projection()));
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  QCOMPARE(opened.size(), 5);
  QCOMPARE(editor()->toJson(), graph);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), metadata);
}

void TestGraphViewWindow::referenceRowsFitTheirContent() {
  QCOMPARE(m_source.getContentRaw(), m_text);
  QVERIFY(m_source.setContentRaw("[target](target.md)\n"));
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY(!m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty());
  QVERIFY(editor()->selectLink(linkId(nodeId(m_source), nodeId(m_target))));
  QVERIFY(!editor()->linkWidget());
  QVERIFY(!editor()->selectedOccurrenceId().isEmpty()); // The sole row resolves synchronously.
  QTRY_VERIFY(details() && details()->isVisible() && details()->count() == 1);
  QCOMPARE(details()->item(0)->text(), QStringLiteral("Line 1: [target](target.md)"));
  const int rowHeight = details()->visualItemRect(details()->item(0)).height();
  QVERIFY(rowHeight > 0);
  QTRY_VERIFY(details()->viewport()->height() >= 3 * rowHeight);
  QVERIFY(details()->viewport()->height() < 4 * rowHeight);
  QCOMPARE(details()->verticalScrollBar()->maximum(), 0);
  QVERIFY(details()->visualItemRect(details()->item(0)).height() <=
          details()->viewport()->height());
  const int shortHeight = details()->height();
  const auto context = QStringLiteral("Long reference context ").repeated(20) +
                       QStringLiteral("[target](target.md)");
  QVERIFY(m_source.setContentRaw((context + QLatin1Char('\n')).toUtf8()));
  emit m_links->linksChanged();
  QTRY_VERIFY(details() && details()->count() == 1 &&
              details()->item(0)->text() == QStringLiteral("Line 1: %1").arg(context));
  QTRY_VERIFY(details()->height() > shortHeight);
  QVERIFY(details()->height() <= 240);
  QVERIFY(details()->visualItemRect(details()->item(0)).height() <=
          details()->viewport()->height());
  QVERIFY(!m_graphBuffer.isModified());
}

void TestGraphViewWindow::linkLocationsStayBoundedAndRefreshSurvivingState() {
  QCOMPARE(m_source.getContentRaw(), m_text);
  const QByteArray text = QByteArray("[target](target.md).\n").repeated(40);
  QVERIFY(m_source.setContentRaw(text));
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(!controller->projection().isEmpty());
  QVERIFY(editor()->selectLink(linkId(nodeId(m_source), nodeId(m_target))));
  QTRY_VERIFY(details() && details()->count() == 40);
  QTRY_VERIFY(details()->isVisible());
  auto *bubble = editor()->findChild<QWidget *>(QStringLiteral("linkWidgetBubble"));
  QVERIFY(bubble && bubble->isAncestorOf(details()));
  QVERIFY(details()->width() >= details()->minimumWidth());
  QVERIFY(details()->width() <= details()->maximumWidth());
  QVERIFY(details()->height() <= 240);
  QVERIFY(details()->verticalScrollBar()->maximum() > 0);
  auto *canvas = editor()->findChild<QGraphicsView *>();
  const auto point = locationPoint(30);
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(details()->currentRow(), 30);
  const auto wheel = [&](Qt::KeyboardModifiers modifiers) {
    const auto position = details()->viewport()->rect().center();
    QWheelEvent event(QPointF(position), QPointF(details()->viewport()->mapToGlobal(position)),
                      QPoint(), QPoint(0, -120), Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
    QApplication::sendEvent(details()->viewport(), &event);
  };
  const auto camera = canvas->viewportTransform();
  const auto zoom = editor()->zoomFactor();
  const int horizontal = canvas->horizontalScrollBar()->value();
  const int vertical = canvas->verticalScrollBar()->value();
  const int beforeWheel = details()->verticalScrollBar()->value();
  wheel(Qt::NoModifier);
  QVERIFY(details()->verticalScrollBar()->value() > beforeWheel);
  wheel(Qt::ControlModifier);
  details()->verticalScrollBar()->setValue(details()->verticalScrollBar()->maximum());
  wheel(Qt::NoModifier); // An exhausted child scrollbar must not scroll its canvas ancestor.
  QCOMPARE(canvas->viewportTransform(), camera);
  QCOMPARE(editor()->zoomFactor(), zoom);
  QCOMPARE(canvas->horizontalScrollBar()->value(), horizontal);
  QCOMPARE(canvas->verticalScrollBar()->value(), vertical);
  locationPoint(30);
  const auto selected = details()->currentItem()->data(Qt::UserRole).toString();
  const auto scroll = details()->verticalScrollBar()->value();
  QVERIFY(scroll > 0);
  QPointer<QListWidget> previous(details());
  const auto json = editor()->toJson();
  editor()->zoom(1.1);
  m_graph->handleThemeChanged();
  QTest::qWait(1);
  QCOMPARE(details(), previous.data());
  QCOMPARE(details()->currentItem()->data(Qt::UserRole).toString(), selected);
  QCOMPARE(details()->verticalScrollBar()->value(), scroll);
  QCOMPARE(editor()->toJson(), json);
  QSignalSpy selectedSignals(editor(), &GraphViewEditor::occurrenceSelected);
  QSignalSpy activated(editor(), &GraphViewEditor::occurrenceActivated);
  editor()->refreshLinkWidget();
  QVERIFY(!details());
  if (previous) {
    previous->setCurrentRow(0);
    QTest::keyClick(previous.data(), Qt::Key_Return);
  }
  QCOMPARE(selectedSignals.size(), 0);
  QCOMPARE(activated.size(), 0); // Retired list callbacks cannot change selection or navigate.
  QTRY_VERIFY(details() && details() != previous.data());
  QTRY_VERIFY(details()->currentItem() &&
              details()->currentItem()->data(Qt::UserRole).toString() == selected);
  QTRY_COMPARE(details()->verticalScrollBar()->value(), scroll);
  previous = details();
  QVERIFY(editor()->loadProjection(controller->projection()));
  QTRY_VERIFY(details() && details() != previous.data());
  QTRY_VERIFY(details()->currentItem() &&
              details()->currentItem()->data(Qt::UserRole).toString() == selected);
  QTRY_COMPARE(details()->verticalScrollBar()->value(), scroll);
  previous = details();

  auto changedText = text;
  changedText.replace("[target]", "[TARGET]"); // IDs and canonical source spans survive.
  QVERIFY(m_source.setContentRaw(changedText));
  emit m_links->linksChanged();
  QTRY_VERIFY(details() && details() != previous.data() &&
              details()->item(0)->text().contains(QStringLiteral("[TARGET]")));
  QTRY_VERIFY(details()->currentItem() &&
              details()->currentItem()->data(Qt::UserRole).toString() == selected);
  QTRY_COMPARE(details()->verticalScrollBar()->value(), scroll);
  previous = details();
  QVERIFY(
      m_source.setContentRaw(changedText.left(2 * QByteArray("[target](target.md).\n").size())));
  emit m_links->linksChanged();
  QTRY_VERIFY(details() && details() != previous.data() && details()->count() == 2);
  QVERIFY(details()->selectedItems().isEmpty());
  QTRY_COMPARE(details()->verticalScrollBar()->value(), 0);
  QVERIFY(editor()->isReadOnly());
  QVERIFY(!editor()->canUndo());
}

void TestGraphViewWindow::readonlyGraphNeverWrites() {
  const auto metadata = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  const auto descriptor = m_graphBuffer.getContentRaw();
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  const auto graph = editor()->toJson();
  auto *canvas = editor()->findChild<QGraphicsView *>();
  QVERIFY(canvas);
  canvas->setFocus();
  QApplication::clipboard()->setText(QStringLiteral("must not become a node"));
  for (const auto key : {Qt::Key_Tab, Qt::Key_Insert, Qt::Key_Delete, Qt::Key_F2, Qt::Key_E})
    QTest::keyClick(canvas, key);
  QTest::keyClick(canvas, Qt::Key_V, Qt::ControlModifier);
  QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
  QVERIFY(!editor()->renameNode(nodeId(m_source), QStringLiteral("changed")));
  QVERIFY(editor()->addNode(nodeId(m_source), QStringLiteral("child")).isEmpty());
  QVERIFY(!editor()->removeNode(nodeId(m_target)));
  QVERIFY(!editor()->moveNode(nodeId(m_target), QString()));
  QVERIFY(editor()->addLink(nodeId(m_source), nodeId(m_target), true).isEmpty());
  m_graph->setMode(ViewWindowMode::Edit);
  m_graph->handleEditorConfigChange();
  m_graph->handleThemeChanged();
  QVERIFY(editor()->isReadOnly());
  QVERIFY(!editor()->hasPendingEdit());
  QVERIFY(!editor()->canUndo());
  QVERIFY(!m_graph->isSaveSupported());
  QVERIFY(!m_graph->isModified());
  QVERIFY(!m_graph->save());
  QVERIFY(!m_graph->reload());
  QCOMPARE(m_graph->getMode(), ViewWindowMode::Read);
  QCOMPARE(editor()->toJson(), graph);
  QCOMPARE(m_graphBuffer.getContentRaw(), descriptor);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), metadata);
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::ReadOnly));
  QCOMPARE(source.readAll(), m_text);
  QVERIFY(m_graph->aboutToClose(false));
}

void TestGraphViewWindow::stalePassageIsNotFabricated() {
  QVERIFY(m_buffers->closeBuffer(m_source.id()));
  m_source = {};
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QVERIFY(source.write("Changed outside VNote.\n") > 0);
  source.close();
  openGraph(m_target);
  m_graph->show();
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  const auto sourceId = m_notebooks->getFileInfo(m_notebook, QStringLiteral("source.md"))
                            .value(QStringLiteral("id"))
                            .toString();
  QVERIFY(editor()->selectLink(linkId(sourceId, nodeId(m_target))));
  QTRY_VERIFY(details() && details()->count() == 1);
  QCOMPARE(details()->item(0)->text(),
           QStringLiteral("Source passage unavailable — metadata refresh needed"));
  const auto *controller = m_graph->findChild<GraphViewWindowController *>();
  const auto *occurrence =
      controller->occurrence(details()->item(0)->data(Qt::UserRole).toString());
  QVERIFY(occurrence && occurrence->row.needsRefresh);
  QCOMPARE(occurrence->row.sourceStart, -1);
}

void TestGraphViewWindow::metadataRefreshRequiresExplicitConsent() {
  NotificationService notifications;
  m_services.registerService(&notifications);
  const auto unregister =
      qScopeGuard([&]() { m_services.registerService<NotificationService>(nullptr); });
  NotificationRouter router(m_services);
  GraphViewWindowController otherGraph(m_services, nodeId(m_source));
  otherGraph.setRefreshNotebookId(m_notebook);
  QSignalSpy otherState(&otherGraph, &GraphViewWindowController::actionStateChanged);
  NotificationToast toast(m_services, m_graph.get());
  toast.setAnchorWidget(editor());
  toast.setCanShowInWindow([this]() { return m_graph->isVisible() && !m_graph->isMinimized(); });
  const auto displays = [&](const QString &text) {
    for (auto *label : toast.findChildren<QLabel *>()) {
      if (label->isVisible() && label->text() == text)
        return true;
    }
    return false;
  };
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY(!m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty());
  auto *canvas = editor()->findChild<QGraphicsView *>();
  QVERIFY(canvas);
  canvas->setFocus();
  QTRY_VERIFY(canvas->hasFocus());
  const auto editorGeometry = editor()->geometry();
  auto *banner = m_graph->findChild<QWidget *>(QStringLiteral("graphActionResult"));
  QVERIFY(banner && !banner->isVisible());
  QVERIFY(m_notebooks->updateFileMetadata(m_notebook, QStringLiteral("source.md"),
                                          QStringLiteral("{}")));
  auto *refresh = m_graph->findChild<QAction *>(QStringLiteral("refreshLinkMetadata"));
  QVERIFY(refresh && refresh->isEnabled());
  const auto before = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  bool sawDialog = false;
  bool defaultWasKeep = false;
  bool accept = false;
  QTimer driver;
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, m_graph.get(), [&]() {
    auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!dialog || dialog->objectName() != QStringLiteral("refreshLinkMetadataDialog")) {
      return;
    }
    sawDialog = true;
    QVERIFY(dialog->text().contains(QStringLiteral("Graph links")));
    defaultWasKeep = dialog->standardButtons() == (QMessageBox::Ok | QMessageBox::Cancel) &&
                     dialog->defaultButton() == dialog->button(QMessageBox::Cancel) &&
                     dialog->escapeButton() == dialog->button(QMessageBox::Cancel);
    driver.stop();
    if (auto *button = dialog->button(accept ? QMessageBox::Ok : QMessageBox::Cancel)) {
      button->click();
    } else {
      dialog->reject();
    }
  });
  driver.start();
  refresh->trigger();
  QVERIFY(sawDialog && defaultWasKeep);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), before);
  QVERIFY(notifications.messages().isEmpty() && !toast.isVisible());
  QSignalSpy completed(m_links.get(), &NoteLinkService::refreshFinished);
  accept = true;
  driver.start();
  refresh->trigger();
  m_graph->activateWindow();
  canvas->setFocus();
  QTRY_VERIFY(canvas->hasFocus());
  QTRY_COMPARE(completed.size(), 1);
  QVERIFY2(completed.first().at(1).toBool(), qPrintable(completed.first().at(2).toString()));
  QCOMPARE(notifications.messages().size(), 1); // Not one toast per open graph controller.
  const auto first = notifications.messages().last();
  QCOMPARE(first.m_severity, NotificationMessage::Severity::Success);
  QCOMPARE(first.m_duration, NotificationMessage::Duration::Short);
  QTRY_VERIFY(toast.isVisible() && toast.shownId() == first.m_id);
  QTRY_VERIFY(displays(completed.last().at(2).toString()));
  QCOMPARE(toast.property(PropertyDefs::c_state).toString(), QStringLiteral("success"));
  QTRY_VERIFY(canvas->hasFocus());
  QTRY_VERIFY(refresh->isEnabled());
  QVERIFY(!otherState.isEmpty() && otherGraph.canRefresh());
  QVERIFY(!banner->isVisible());
  QCOMPARE(editor()->geometry(), editorGeometry);

  auto *close = toast.findChild<QToolButton *>();
  QVERIFY(close);
  QTest::mouseClick(close, Qt::LeftButton);
  QVERIFY(!toast.isVisible());
  QVERIFY(notifications.isActive(first.m_id)); // Closing a toast does not dismiss its message.
  otherState.clear();
  driver.start();
  refresh->trigger();
  m_graph->activateWindow();
  canvas->setFocus();
  QTRY_VERIFY(canvas->hasFocus());
  QTRY_COMPARE(completed.size(), 2);
  QVERIFY(completed.last().at(1).toBool());
  QCOMPARE(notifications.messages().size(), 2);
  const auto second = notifications.messages().last();
  QVERIFY(second.m_id != first.m_id);
  QTRY_VERIFY(toast.isVisible() && toast.shownId() == second.m_id);
  QTRY_VERIFY(displays(completed.last().at(2).toString()));
  QTRY_VERIFY(refresh->isEnabled());
  QVERIFY(!otherState.isEmpty() && otherGraph.canRefresh());
  QTRY_VERIFY(canvas->hasFocus());

  // Exercise an actual service admission failure, not a fabricated controller message.
  m_links->refreshNotebook(QUuid::createUuid().toString(QUuid::WithoutBraces));
  QTRY_COMPARE(completed.size(), 3);
  QVERIFY(!completed.last().at(1).toBool());
  QCOMPARE(notifications.messages().size(), 3);
  const auto failure = notifications.messages().last();
  QCOMPARE(failure.m_severity, NotificationMessage::Severity::Error);
  QCOMPARE(failure.m_duration, NotificationMessage::Duration::Long);
  QTRY_VERIFY(toast.isVisible() && toast.shownId() == failure.m_id);
  QTRY_VERIFY(displays(completed.last().at(2).toString()));
  QCOMPARE(toast.property(PropertyDefs::c_state).toString(), QStringLiteral("error"));
  QTRY_VERIFY(canvas->hasFocus());
  QVERIFY(!banner->isVisible());
  QCOMPARE(editor()->geometry(), editorGeometry);
  QVERIFY(!m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"))
               .value(QStringLiteral("links"))
               .toArray()
               .isEmpty());
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::ReadOnly));
  QCOMPARE(source.readAll(), m_text);
}

void TestGraphViewWindow::refreshSelectionChangesCancelConsent() {
  const auto other = m_notebooks->createNotebook(
      m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"Other scope\"}"), NotebookType::Bundled);
  QVERIFY(!other.isEmpty());
  auto *refresh = m_graph->findChild<QAction *>(QStringLiteral("refreshLinkMetadata"));
  QSignalSpy completed(m_links.get(), &NoteLinkService::refreshFinished);
  QTimer driver;
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, m_graph.get(), [&]() {
    auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!dialog)
      return;
    driver.stop();
    m_graph->setRefreshNotebookId(other);
    m_graph->setRefreshNotebookId(m_notebook); // Even switching back cannot reuse consent.
    for (auto *button : dialog->buttons()) {
      if (dialog->buttonRole(button) == QMessageBox::AcceptRole) {
        button->click();
        return;
      }
    }
  });
  driver.start();
  refresh->trigger();
  QCoreApplication::processEvents();
  QCOMPARE(completed.size(), 0);
  QVERIFY(!m_links->isRefreshRunning());
}

void TestGraphViewWindow::pendingMoveResumeUsesDurableTransaction_data() {
  QTest::addColumn<bool>("deep");
  QTest::addColumn<bool>("rootFailure");
  QTest::newRow("root") << false << false;
  QTest::newRow("expanded-source") << true << false;
  QTest::newRow("expanded-source-root-unavailable") << true << true;
}

void TestGraphViewWindow::pendingMoveResumeUsesDurableTransaction() {
  QFETCH(bool, deep);
  QFETCH(bool, rootFailure);
  QString pinnedNotebook, pinnedPath;
  Buffer2 pinnedRoot;
  if (deep) {
    pinnedPath = m_directory.filePath(
        QStringLiteral("pinned-root-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    pinnedNotebook = m_notebooks->createNotebook(
        pinnedPath, QStringLiteral("{\"name\":\"Pinned graph root\"}"), NotebookType::Bundled);
    QVERIFY(!pinnedNotebook.isEmpty());
    pinnedRoot = createNote(QStringLiteral("root.md"), "[bridge](source.md)\n", pinnedNotebook);
    QVERIFY(pinnedRoot.isValid());
    QVERIFY(setBindings(
        pinnedRoot, QJsonArray{QJsonObject{{"url", "source.md"}, {"targetId", nodeId(m_source)}}}));
    openGraph(pinnedRoot);
  }
  const auto targetId = m_notebooks->getFileInfo(m_notebook, QStringLiteral("target.md"))
                            .value(QStringLiteral("id"))
                            .toString();
  QVERIFY(!targetId.isEmpty());
  QVERIFY(m_buffers->closeBuffer(m_target.id()));
  m_target = {};
  const auto destination = m_notebooks->createNotebook(
      m_directory.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces)),
      QStringLiteral("{\"name\":\"Move destination\"}"), NotebookType::Bundled);
  QVERIFY(!destination.isEmpty());
  VxCoreNodeTransferHandle prepared = nullptr;
  const auto sourceIdBytes = m_notebook.toUtf8();
  const auto destinationIdBytes = destination.toUtf8();
  const auto options = QByteArrayLiteral(
      R"({"operation":"move","conflictPolicy":"rename","timestampPolicy":"preserve","createMissingTags":true,"preserveRelativeLinks":true,"testFault":"sourceRemoval"})");
  QCOMPARE(vxcore_node_transfer_prepare(m_context, sourceIdBytes.constData(), "target.md",
                                        destinationIdBytes.constData(), ".", options.constData(),
                                        nullptr, nullptr, &prepared),
           VXCORE_OK);
  const auto releasePrepared = qScopeGuard([&]() {
    if (prepared)
      vxcore_node_transfer_free(m_context, prepared);
  });
  char *resultJson = nullptr;
  {
    auto maintenance = m_queues->tryAcquireMaintenance({m_notebook, destination});
    QVERIFY(maintenance.isValid());
    NotebookIoGate::ScopedLock sourceLock(m_gate, m_notebook);
    NotebookIoGate::ScopedLock destinationLock(m_gate, destination);
    const auto error = vxcore_node_transfer_commit(m_context, prepared, &resultJson);
    prepared = nullptr; // Commit consumes the prepared handle, including failure paths.
    QCOMPARE(error, VXCORE_OK);
  }
  const std::unique_ptr<char, decltype(&vxcore_string_free)> resultOwner(resultJson,
                                                                         vxcore_string_free);
  const auto published = QJsonDocument::fromJson(QByteArray(resultJson)).object();
  QCOMPARE(published.value(QStringLiteral("status")).toString(),
           QStringLiteral("copiedSourceRetained"));
  const auto eventBatch = published.value(QStringLiteral("eventBatchId")).toString().toUtf8();
  if (!eventBatch.isEmpty())
    QCOMPARE(vxcore_node_transfer_dispatch_events(m_context, eventBatch.constData()), VXCORE_OK);
  // Leave the destination committed and its original source retained, with no clipboard token.
  QCOMPARE(m_links->resolve(targetId).status, NoteLinkStatus::PendingMove);
  m_graph->show();
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  if (deep) {
    auto *graphController = m_graph->findChild<GraphViewWindowController *>();
    graphController->expandNode(nodeId(m_source));
    QTRY_VERIFY(graphController->isTraversedNode(nodeId(m_source)));
    QCOMPARE(editor()->outline().size(), 3);
  }
  QVERIFY(editor()->selectNode(targetId));
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget() && !details());
  auto *resume = m_graph->findChild<QAction *>(QStringLiteral("resumeNoteLinkMove"));
  QVERIFY(resume && !resume->isEnabled());
  int opens = 0;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileBeforeOpen, [&](HookContext &, const FileOpenEvent &) { ++opens; });
  const auto remove = qScopeGuard([&]() { m_hooks->removeAction(hook); });
  editor()->commandAction(QStringLiteral("activateNode"))->trigger();
  QCOMPARE(opens, 0); // A pending identity cannot open via the note-node shortcut.
  const auto edge = linkId(nodeId(m_source), targetId);
  QVERIFY(editor()->selectLink(edge));
  QTRY_VERIFY(details() && details()->count() == 3);
  QVERIFY(!resume->isEnabled()); // Multiple references require an explicit row.
  QTRY_VERIFY(details()->isVisible());
  const auto point = locationPoint(1);
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  const auto *controller = m_graph->findChild<GraphViewWindowController *>();
  const auto *row = controller->occurrence(details()->item(1)->data(Qt::UserRole).toString());
  QVERIFY(row && !row->row.target.pendingTransferId.isEmpty());
  QCOMPARE(QJsonDocument::fromJson(editor()->nodeJson(targetId))
               .object()
               .value(QStringLiteral("topic"))
               .toString(),
           row->row.target.node.relativePath.isEmpty()
               ? targetId
               : QFileInfo(row->row.target.node.relativePath).fileName());
  QVERIFY(!details()->item(1)->text().contains(QStringLiteral("Notebook:")));
  QVERIFY(resume && resume->isEnabled());
  const auto selected = details()->item(1)->data(Qt::UserRole).toString();
  editor()->refreshLinkWidget();
  QVERIFY(!editor()->linkWidget());
  QCOMPARE(editor()->selectedLinkId(), edge);
  QCOMPARE(editor()->selectedOccurrenceId(), selected);
  QVERIFY(resume->isEnabled());
  QTRY_VERIFY(editor()->linkWidget() && details()->count() == 3);
  QCOMPARE(details()->currentItem()->data(Qt::UserRole).toString(), selected);
  QVERIFY(editor()->selectNode(targetId));
  QVERIFY(!editor()->nodeWidget() && !editor()->linkWidget());
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  QVERIFY(!resume->isEnabled());
  QVERIFY(editor()->selectLink(edge));
  QVERIFY(!resume->isEnabled()); // A multi-reference arrow never arbitrarily picks a row.
  QVERIFY(editor()->selectedOccurrenceId().isEmpty());
  QTRY_VERIFY(details() && details()->isVisible());
  QVERIFY(details()->selectedItems().isEmpty());
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(1));
  QCOMPARE(editor()->selectedOccurrenceId(), selected);
  QVERIFY(resume->isEnabled());
  QSignalSpy completed(m_links.get(), &NoteLinkService::moveResumeFinished);
  if (rootFailure) {
    const auto pinnedId = controller->rootId();
    QVERIFY(m_buffers->closeBuffer(pinnedRoot.id()));
    pinnedRoot = {};
    QVERIFY(m_notebooks->closeNotebook(pinnedNotebook));
    QCOMPARE(m_links->resolve(pinnedId).status, NoteLinkStatus::Unavailable);
    QCOMPARE(m_links->resolve(nodeId(m_source)).status, NoteLinkStatus::Unique);
    QVERIFY(resume->isEnabled()); // Exercise the fresh-root guard before queued rebuilding.
    resume->trigger();
    QCOMPARE(completed.size(), 0);
    QCOMPARE(m_links->resolve(targetId).status, NoteLinkStatus::PendingMove);
    QTRY_VERIFY(!controller->queryError().isEmpty());
    QCOMPARE(editor()->outline().size(), 1);
    QVERIFY(hasTraversalMarker(pinnedId, false));
    QCOMPARE(m_notebooks->openNotebook(pinnedPath), pinnedNotebook);
    QCOMPARE(vxcore_notebook_rebuild_cache(m_context, pinnedNotebook.toUtf8().constData()),
             VXCORE_OK);
    QTRY_VERIFY(controller->queryError().isEmpty());
    QCOMPARE(editor()->outline().size(), 3);
    QVERIFY(hasTraversalMarker(nodeId(m_source), true));
    QVERIFY(editor()->selectLink(edge));
    QTRY_VERIFY(details() && details()->count() == 3);
    QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, locationPoint(1));
    QVERIFY(resume->isEnabled());
  }
  resume->trigger();
  QTRY_COMPARE(completed.size(), 1);
  QVERIFY2(completed.first().at(0).toBool(), qPrintable(completed.first().at(1).toString()));
  const auto canonical = m_links->resolve(targetId);
  QCOMPARE(canonical.status, NoteLinkStatus::Unique);
  QCOMPARE(canonical.node.notebookId, destination);
  QCOMPARE(canonical.node.relativePath, QStringLiteral("target.md"));
  QVERIFY(
      !QFileInfo::exists(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("target.md"))));
  QVERIFY(
      QFileInfo::exists(m_notebooks->buildAbsolutePath(destination, QStringLiteral("target.md"))));
}

void TestGraphViewWindow::validEmptyGraphDiffersFromUnavailableRoot() {
  QVERIFY(m_notebooks->updateFileMetadata(m_notebook, QStringLiteral("source.md"),
                                          QStringLiteral("{}")));
  m_graph->show();
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY_WITH_TIMEOUT(!controller->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->selectedNodeId(), controller->rootId());
  QCOMPARE(editor()->outline().size(), 1);
  QVERIFY(controller->queryError().isEmpty());
  QVERIFY(controller->isTraversedNode(controller->rootId()));
  QVERIFY(hasTraversalMarker(controller->rootId(), true)); // Empty success is still traversed.
  QTest::qWait(1);
  QVERIFY(!editor()->nodeWidget());
  QVERIFY(m_buffers->closeBuffer(m_source.id()));
  QVERIFY(m_buffers->closeBuffer(m_target.id()));
  m_source = {};
  m_target = {};
  QVERIFY(m_notebooks->closeNotebook(m_notebook));
  QTRY_VERIFY(!controller->queryError().isEmpty());
  QVERIFY(!controller->isTraversedNode(controller->rootId()));
  QVERIFY(hasTraversalMarker(controller->rootId(), false));
  QVERIFY(m_graph->findChild<QLabel *>(QStringLiteral("graphQueryError"))->isVisible());
  QVERIFY(!editor()->nodeWidget());
  QSignalSpy sourceRequested(m_graph.get(), &GraphViewWindow::sourceNoteRequested);
  editor()->commandAction(QStringLiteral("activateNode"))->trigger();
  QCOMPARE(sourceRequested.size(), 0); // Error projections must not focus a retired source.
  const auto root = m_links->resolve(controller->rootId());
  QCOMPARE(QJsonDocument::fromJson(editor()->nodeJson(controller->rootId()))
               .object()
               .value(QStringLiteral("topic"))
               .toString(),
           root.node.relativePath.isEmpty() ? controller->rootId()
                                            : QFileInfo(root.node.relativePath).fileName());
}

void TestGraphViewWindow::invalidationDuringSourceReadIsNotLost() {
  int captures = 0;
  QString prefix = QStringLiteral("Updated ");
  m_buffers->registerActiveWriter(m_source.id(), 987, [&]() {
    if (++captures == 1) {
      emit m_links->linksChanged();
      return QString::fromUtf8(m_text);
    }
    return prefix + QString::fromUtf8(m_text);
  });
  const auto unregister =
      qScopeGuard([&]() { m_buffers->unregisterActiveWriter(m_source.id(), 987); });
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QSignalSpy changed(controller, &GraphViewWindowController::graphChanged);
  m_graph->show();
  QTRY_VERIFY_WITH_TIMEOUT(!controller->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  QCOMPARE(captures, 0); // Initial graph build queries SQLite edges only.
  QCOMPARE(changed.size(), 1);
  // Selecting the link triggers lazy source read; the first capture emits linksChanged()
  // which invalidates and rebuilds the selected link without losing the update.
  QVERIFY(editor()->selectLink(linkId(nodeId(m_source), nodeId(m_target))));
  QTRY_VERIFY_WITH_TIMEOUT(captures >= 2 && changed.size() >= 2, 2000);
  QTRY_VERIFY(details() && details()->count() == 3);
  QVERIFY(details()->item(0)->text().contains(QStringLiteral("Updated First")));
  const auto occurrenceId = details()->item(0)->data(Qt::UserRole).toString();
  const int changedBefore = changed.size();
  prefix = QStringLiteral("Changed "); // Same lengths, topology, occurrence IDs and positions.
  emit m_links->linksChanged();
  QTRY_COMPARE_WITH_TIMEOUT(changed.size(), changedBefore + 1, 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QTRY_VERIFY(details() && details()->count() == 3);
  QVERIFY(details()->item(0)->text().contains(QStringLiteral("Changed First")));
  QCOMPARE(details()->item(0)->data(Qt::UserRole).toString(), occurrenceId);
  const auto edges = QJsonDocument::fromJson(editor()->toJson())
                         .object()
                         .value(QStringLiteral("crossLinks"))
                         .toArray();
  QCOMPARE(edges.size(), 1);
  const auto snapshots = edges.first()
                             .toObject()
                             .value(QStringLiteral("style"))
                             .toObject()
                             .value(QStringLiteral("vnoteOccurrences"))
                             .toArray();
  QCOMPARE(snapshots.size(), 3);
  const auto data = snapshots.first().toObject();
  QCOMPARE(data.value(QStringLiteral("id")).toString(), occurrenceId);
  QVERIFY(data.value(QStringLiteral("context")).toString().startsWith(prefix));
}

void TestGraphViewWindow::findAndReadableWidthKeepGraphReadonly() {
  ThemeServiceConfig themeConfig;
  themeConfig.themeName = QStringLiteral("pure");
  themeConfig.locale = QStringLiteral("en_US");
  const auto pure = QFINDTESTDATA("../../src/data/extra/themes/pure");
  QVERIFY(!pure.isEmpty());
  themeConfig.appDataPath = QFileInfo(QFileInfo(pure).absolutePath()).absolutePath();
  ThemeService theme(themeConfig);
  m_services.registerService(&theme);
  const auto clearTheme = qScopeGuard([&]() {
    m_graph.reset();
    m_services.registerService<ThemeService>(nullptr);
  });
  m_config->getWidgetConfig().setFindAndReplaceOptions(FindOption::WholeWordOnly |
                                                       FindOption::RegularExpression);
  m_config->getWidgetConfig().setReadableWidthMaxPx(500);
  openGraph(m_source);
  auto *message = m_graph->findChild<QLabel *>(QStringLiteral("StatusWidgetMessage"));
  QVERIFY(message);
  m_graph->findNext(QStringLiteral("Central topic"), FindOption::FindNone);
  QVERIFY(message->text().contains(QStringLiteral("Central topic")));
  QVERIFY(!message->text().contains(QStringLiteral("1/1")));
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  const auto descriptor = m_graphBuffer.getContentRaw();
  auto *toolBar = m_graph->findChild<QToolBar *>(QStringLiteral("graphViewToolBar"));
  QVERIFY(toolBar);
  QAction *find = nullptr;
  QAction *menuAction = nullptr;
  QAction *zoomOut = nullptr;
  for (auto *action : toolBar->actions()) {
    const auto icon = action->property("iconName").toString();
    if (icon == QLatin1String("find_replace_editor.svg"))
      find = action;
    else if (icon == QLatin1String("menu.svg"))
      menuAction = action;
    else if (icon == QLatin1String("zoom_out_editor.svg"))
      zoomOut = action;
  }
  QVERIFY(find && menuAction && menuAction->menu() && zoomOut);
  QVERIFY(toolBar->actions().indexOf(find) < toolBar->actions().indexOf(zoomOut));
  QVERIFY(toolBar->actions().indexOf(zoomOut) < toolBar->actions().indexOf(menuAction));
  QTest::mouseClick(toolBar->widgetForAction(find), Qt::LeftButton);
  auto *panel = m_graph->findChild<FindAndReplaceWidget2 *>();
  QVERIFY(panel && panel->isVisible());
  auto *input = qobject_cast<QLineEdit *>(panel->focusProxy());
  QVERIFY(input);
  QVERIFY(!panel->getOptions().testFlag(FindOption::WholeWordOnly));
  QVERIFY(!panel->getOptions().testFlag(FindOption::RegularExpression));
  for (auto *box : panel->findChildren<QCheckBox *>()) {
    const auto text = box->text().remove(QLatin1Char('&'));
    if (text.contains(QStringLiteral("word"), Qt::CaseInsensitive) ||
        text.contains(QStringLiteral("expression"), Qt::CaseInsensitive)) {
      QVERIFY(!box->isEnabled());
      QVERIFY(!box->isChecked());
    }
  }
  for (auto *line : panel->findChildren<QLineEdit *>()) {
    if (line != input)
      QVERIFY(!line->isEnabled());
  }
  for (auto *button : panel->findChildren<QPushButton *>()) {
    if (button->text().contains(QStringLiteral("Replace")))
      QVERIFY(!button->isEnabled());
  }
  QSignalSpy activated(m_graph.get(), &GraphViewWindow::sourceNoteRequested);
  panel->setFindOptions(FindOption::FindNone);
  input->setText(QStringLiteral(".md"));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_source));
  QVERIFY(message->isVisible());
  QVERIFY(message->text().contains(QStringLiteral("1/2")));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_target));
  QVERIFY(message->text().contains(QStringLiteral("2/2")));
  QTest::keyClick(input, Qt::Key_Return, Qt::ShiftModifier);
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_source));
  panel->setFindOptions(FindOption::CaseSensitive);
  input->setText(QStringLiteral("SOURCE.MD"));
  QTest::keyClick(input, Qt::Key_Return);
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_source));
  QCOMPARE(input->property(PropertyDefs::c_state).toString(), QStringLiteral("error"));
  QVERIFY(message->isVisible());
  QVERIFY(message->text().contains(QStringLiteral("SOURCE.MD")));
  panel->setFindOptions(FindOption::IncrementalSearch);
  input->setText(QStringLiteral("TARGET.MD"));
  QTRY_COMPARE(editor()->selectedNodeId(), nodeId(m_target));
  QVERIFY(!input->property(PropertyDefs::c_state).isValid());
  panel->setFindOptions(FindOption::FindNone);
  input->setText(QStringLiteral("Line 2"));
  QTest::keyClick(input, Qt::Key_Return);
  QVERIFY(editor()->selectedLinkId().isEmpty());
  QCOMPARE(editor()->selectedNodeId(), nodeId(m_target));
  QCOMPARE(input->property(PropertyDefs::c_state).toString(), QStringLiteral("error"));
  QTest::keyClick(input, Qt::Key_Return);
  QVERIFY(editor()->selectedLinkId().isEmpty());
  QVERIFY(!editor()->linkWidget());
  QTest::keyClick(input, Qt::Key_Escape);
  QVERIFY(!panel->isVisible());
  QCOMPARE(activated.size(), 0);

  QAction *readable = nullptr;
  for (auto *action : menuAction->menu()->actions()) {
    if (action->property("iconName").toString() == QLatin1String("readable_width_editor.svg"))
      readable = action;
  }
  QVERIFY(readable && readable->isCheckable());
  readable->setChecked(false);
  QTRY_VERIFY(editor()->width() > 500);
  const int fullWidth = editor()->width();
  readable->trigger();
  QCOMPARE(m_graph->getLayoutMode(), ViewWindowLayoutMode::ReadableWidth);
  QVERIFY(readable->isChecked());
  QTRY_VERIFY(editor()->width() < fullWidth);
  readable->trigger();
  QCOMPARE(m_graph->getLayoutMode(), ViewWindowLayoutMode::FullWidth);
  QTRY_COMPARE(editor()->width(), fullWidth);
  QVERIFY(!editor()->canUndo()); // Selection may update traversal markers, never source history.
  QCOMPARE(m_graphBuffer.getContentRaw(), descriptor);
  QVERIFY(editor()->isReadOnly());
  QVERIFY(!m_graphBuffer.isModified());
}

void TestGraphViewWindow::toolbarUsesThemedIconsAndSharedZoom() {
  ThemeServiceConfig themeConfig;
  themeConfig.themeName = QStringLiteral("pure");
  themeConfig.locale = QStringLiteral("en_US");
  const auto pure = QFINDTESTDATA("../../src/data/extra/themes/pure");
  QVERIFY(!pure.isEmpty());
  themeConfig.appDataPath = QFileInfo(QFileInfo(pure).absolutePath()).absolutePath();
  ThemeService theme(themeConfig);
  m_services.registerService(&theme);
  const auto clearServices = qScopeGuard([&]() {
    m_graph.reset();
    m_services.registerService<ThemeService>(nullptr);
  });
  openGraph(m_source);
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  const auto content = editor()->toJson();
  auto *toolBar = m_graph->findChild<QToolBar *>(QStringLiteral("graphViewToolBar"));
  QVERIFY(toolBar);
  QCOMPARE(toolBar->toolButtonStyle(), Qt::ToolButtonIconOnly);
  QAction *zoomIn = nullptr;
  QAction *zoomOut = nullptr;
  for (auto *action : toolBar->actions()) {
    if (action->isSeparator() || qobject_cast<QWidgetAction *>(action))
      continue;
    auto *button = qobject_cast<QToolButton *>(toolBar->widgetForAction(action));
    QVERIFY(button);
    QCOMPARE(button->toolButtonStyle(), Qt::ToolButtonIconOnly);
    QVERIFY(!button->icon().pixmap(toolBar->iconSize()).isNull());
    QVERIFY(!action->text().isEmpty());
    QVERIFY(!action->toolTip().isEmpty());
    const auto icon = action->property("iconName").toString();
    if (icon == QLatin1String("zoom_in_editor.svg"))
      zoomIn = action;
    else if (icon == QLatin1String("zoom_out_editor.svg"))
      zoomOut = action;
  }
  QVERIFY(zoomIn && zoomOut);
  auto *combo = toolBar->findChild<QComboBox *>(QStringLiteral("zoomCombo"));
  QVERIFY(combo && combo->lineEdit());
  QSignalSpy activated(m_graph.get(), &GraphViewWindow::sourceNoteRequested);
  const auto enterZoom = [&](const QString &text) {
    combo->lineEdit()->setFocus();
    combo->lineEdit()->setText(text);
    combo->lineEdit()->setModified(true);
    QTest::keyClick(combo->lineEdit(), Qt::Key_Return);
  };
  enterZoom(QStringLiteral("125%"));
  QTRY_VERIFY(qFuzzyCompare(editor()->zoomFactor(), 1.25));
  QTest::mouseClick(toolBar->widgetForAction(zoomIn), Qt::LeftButton);
  QVERIFY(qFuzzyCompare(editor()->zoomFactor(), 1.5));
  QTest::mouseClick(toolBar->widgetForAction(zoomIn), Qt::LeftButton);
  QVERIFY(qFuzzyCompare(editor()->zoomFactor(), 1.8));
  QTest::mouseClick(toolBar->widgetForAction(zoomOut), Qt::LeftButton);
  QVERIFY(qFuzzyCompare(editor()->zoomFactor(), 1.5));
  QCOMPARE(combo->currentText(), QStringLiteral("150%"));
  editor()->fitToWidth();
  QCOMPARE(combo->currentText(), combo->itemText(0));
  editor()->fitToContents();
  QCOMPARE(combo->currentText(), combo->itemText(1));
  enterZoom(QStringLiteral("137.5%"));
  QVERIFY(qFuzzyCompare(editor()->zoomFactor(), 1.375));
  QCOMPARE(activated.size(), 0);

  auto *refresh = m_graph->findChild<QAction *>(QStringLiteral("refreshLinkMetadata"));
  auto *resume = m_graph->findChild<QAction *>(QStringLiteral("resumeNoteLinkMove"));
  QVERIFY(refresh && resume);
  const auto lightIcon = refresh->icon().pixmap(toolBar->iconSize()).toImage();
  theme.switchTheme(QStringLiteral("vscode-dark"));
  QTRY_VERIFY(refresh->icon().pixmap(toolBar->iconSize()).toImage() != lightIcon);
  QVERIFY(!refresh->icon().pixmap(toolBar->iconSize()).isNull());
  QVERIFY(refresh->isEnabled());
  QVERIFY(!resume->isEnabled());

  toolBar->setFixedWidth(30);
  auto *extension = toolBar->findChild<QToolButton *>(QStringLiteral("qt_toolbar_ext_button"));
  QVERIFY(extension);
  QTRY_VERIFY(extension->isVisible());
  auto *menu = extension->menu();
  QVERIFY(menu);
  for (auto *action : {refresh, resume}) {
    // Qt can keep the first icon visible even at the narrowest toolbar width.
    QVERIFY(toolBar->widgetForAction(action)->isVisible() || menu->actions().contains(action));
  }
  QVERIFY(menu->actions().contains(zoomIn));
  QVERIFY(menu->actions().contains(zoomOut));
  menu->popup(toolBar->mapToGlobal(QPoint(0, toolBar->height())));
  QTRY_VERIFY(menu->isVisible());
  QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(zoomOut).center());
  QVERIFY(qFuzzyCompare(editor()->zoomFactor(), 1.375 / 1.2));
  QCOMPARE(editor()->toJson(), content);
  QVERIFY(!m_graphBuffer.isModified());
}

void TestGraphViewWindow::themeAndFontChangesPreserveReadonlyProjection() {
  ThemeServiceConfig themeConfig;
  themeConfig.themeName = QStringLiteral("pure");
  themeConfig.locale = QStringLiteral("en_US");
  const auto pure = QFINDTESTDATA("../../src/data/extra/themes/pure");
  QVERIFY(!pure.isEmpty());
  themeConfig.appDataPath = QFileInfo(QFileInfo(pure).absolutePath()).absolutePath();
  ThemeService theme(themeConfig);
  auto &config = *m_config;
  m_services.registerService(&theme);
  const auto clearServices = qScopeGuard([&]() {
    m_graph.reset();
    m_services.registerService<ThemeService>(nullptr);
  });
  openGraph(m_source);
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  QTRY_VERIFY_WITH_TIMEOUT(
      !m_graph->findChild<GraphViewWindowController *>()->projection().isEmpty(), 2000);
  QVERIFY2(editor()->lastError().isEmpty(), qPrintable(editor()->lastError()));
  QCOMPARE(editor()->outline().size(), 2);
  const auto before = editor()->toJson();
  QVERIFY(editor()->selectLink(linkId(nodeId(m_source), nodeId(m_target))));
  QTRY_VERIFY(editor()->linkWidget());
  QTRY_VERIFY(details());
  const QPointer<QListWidget> locations(details());
  QTRY_VERIFY(details()->isVisible());
  const auto point = locationPoint(1);
  QTest::mouseClick(details()->viewport(), Qt::LeftButton, Qt::NoModifier, point);
  QCOMPARE(details()->currentRow(), 1);
  const auto rowId = details()->currentItem()->data(Qt::UserRole).toString();
  const auto scroll = details()->verticalScrollBar()->value();
  const auto light = editor()->palette().color(QPalette::Base);
  const auto viewportBackground = [&]() {
    const auto image = details()->viewport()->grab().toImage();
    return image.pixelColor(image.width() - 4, 2);
  };
  QTRY_COMPARE(viewportBackground(), light);
  theme.switchTheme(QStringLiteral("vscode-dark"));
  QTRY_VERIFY(editor()->palette().color(QPalette::Base) != light);
  QCOMPARE(editor()->palette().color(QPalette::Base),
           QColor(theme.paletteColor(QStringLiteral("base#content#bg"))));
  QVERIFY(topicItem(nodeId(m_source)));
  const auto previousFont = topicItem(nodeId(m_source))->font();
  config.getEditorConfig().getMindMapEditorConfig().setFontPointSize(24);
  config.getEditorConfig().getMindMapEditorConfig().setAutoSectionNumbering(true);
  m_graph->handleEditorConfigChange();
  QVERIFY(topicItem(nodeId(m_source))->font() != previousFont);
  QTest::qWait(1);
  QCOMPARE(details(), locations.data());
  QCOMPARE(details()->currentItem()->data(Qt::UserRole).toString(), rowId);
  QCOMPARE(details()->verticalScrollBar()->value(), scroll);
  QCOMPARE(details()->palette().color(QPalette::Base), editor()->palette().color(QPalette::Base));
  QTRY_COMPARE(viewportBackground(), editor()->palette().color(QPalette::Base));
  QCOMPARE(details()->font(), QApplication::font("QListWidget"));
  QVERIFY(details()->hasFocus());
  QCOMPARE(editor()->toJson(), before);
  QVERIFY(editor()->isReadOnly());
}

void TestGraphViewWindow::incidentLinksFollowSelectionAndTheme() {
  ThemeServiceConfig themeConfig;
  themeConfig.themeName = QStringLiteral("pure");
  themeConfig.locale = QStringLiteral("en_US");
  const auto pure = QFINDTESTDATA("../../src/data/extra/themes/pure");
  QVERIFY(!pure.isEmpty());
  themeConfig.appDataPath = QFileInfo(QFileInfo(pure).absolutePath()).absolutePath();
  ThemeService theme(themeConfig);
  m_services.registerService(&theme);
  const auto clearServices = qScopeGuard([&]() {
    m_graph.reset();
    m_services.registerService<ThemeService>(nullptr);
  });
  const auto sourceId = nodeId(m_source);
  const auto targetId = nodeId(m_target);
  const auto third = createNote(QStringLiteral("third.md"), {});
  QVERIFY(third.isValid());
  const auto thirdId = nodeId(third);
  QCOMPARE(m_source.getContentRaw(), m_text);
  QCOMPARE(m_target.getContentRaw(), QByteArray());
  const auto sourceText = m_text + "[self](source.md)\n";
  const QByteArray targetText("[back](source.md) [third](third.md)\n");
  QVERIFY(m_source.setContentRaw(sourceText));
  QVERIFY(m_target.setContentRaw(targetText));
  QVERIFY(
      setBindings(m_source, QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}},
                                       QJsonObject{{"url", "source.md"}, {"targetId", sourceId}}}));
  QVERIFY(
      setBindings(m_target, QJsonArray{QJsonObject{{"url", "source.md"}, {"targetId", sourceId}},
                                       QJsonObject{{"url", "third.md"}, {"targetId", thirdId}}}));
  openGraph(m_source);
  m_graph->show();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY_WITH_TIMEOUT(!controller->projection().isEmpty(), 2000);
  QCOMPARE(editor()->selectedNodeId(), sourceId);
  auto *canvas = editor()->findChild<QGraphicsView *>();
  QVERIFY(canvas);
  // Obtain native item identities through public selection, never private m3 types.
  // Reacquire after every projection/theme replacement; scene items are borrowed.
  const auto linkItem = [&](const QString &from, const QString &to) -> QGraphicsItem * {
    if (!editor()->selectLink(linkId(from, to)))
      return nullptr;
    const auto selected = canvas->scene()->selectedItems();
    return selected.size() == 1 ? selected.first() : nullptr;
  };
  const auto containsColor = [](const QImage &image, const QColor &color) {
    int pixels = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (image.pixelColor(x, y) == color && ++pixels >= 6)
          return true;
      }
    }
    return false;
  };
  const auto paintsColor = [&](QGraphicsItem *item, const QColor &color) {
    const auto bounds = item->boundingRect();
    QImage image((bounds.size() * 2).toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(2, 2);
    painter.translate(-bounds.topLeft());
    item->paint(&painter, nullptr, nullptr);
    painter.end();
    return containsColor(image, color);
  };
  const auto incoming = [&]() {
    return QColor(theme.paletteColor(QStringLiteral("base#info#fg")));
  };
  const auto outgoing = [&]() {
    return QColor(theme.paletteColor(QStringLiteral("base#success#fg")));
  };
  const auto both = [&]() { return QColor(theme.paletteColor(QStringLiteral("base#warning#fg"))); };
  auto *forward = linkItem(sourceId, targetId);
  auto *backward = linkItem(targetId, sourceId);
  auto *self = linkItem(sourceId, sourceId);
  QVERIFY(forward && backward && self);
  QVERIFY(editor()->selectNode(sourceId));
  QVERIFY(incoming() != outgoing());
  QVERIFY(paintsColor(forward, outgoing()));
  QVERIFY(paintsColor(backward, incoming()));
  QVERIFY(paintsColor(self, both()));
  const auto lightFrame = canvas->viewport()->grab().toImage();
  QVERIFY(containsColor(lightFrame, incoming()));
  QVERIFY(containsColor(lightFrame, outgoing()));
  const auto capture = qEnvironmentVariable("VNOTE_TEST_GRAPH_CAPTURE");
  if (!capture.isEmpty())
    QVERIFY(lightFrame.save(capture + QStringLiteral("-light.png")));

  // Selecting the neighbor reveals another outgoing arrow without changing the root.
  QVERIFY(editor()->selectNode(targetId));
  QTRY_VERIFY_WITH_TIMEOUT(controller->isTraversedNode(targetId), 2000);
  QCOMPARE(editor()->selectedNodeId(), targetId);
  forward = linkItem(sourceId, targetId);
  backward = linkItem(targetId, sourceId);
  self = linkItem(sourceId, sourceId);
  auto *revealed = linkItem(targetId, thirdId);
  QVERIFY(forward && backward && self && revealed);
  QVERIFY(editor()->selectNode(targetId));
  QVERIFY(paintsColor(forward, incoming()));
  QVERIFY(paintsColor(backward, outgoing()));
  QVERIFY(paintsColor(revealed, outgoing()));
  QVERIFY(!paintsColor(self, both()));
  const auto snapshot = editor()->toJson();
  QVERIFY(editor()->loadProjection(controller->projection()));
  QCOMPARE(editor()->selectedNodeId(), targetId);
  QCOMPARE(editor()->toJson(), snapshot);

  QSignalSpy changes(editor(), &m3::qt::MindMapEditor::documentChanged);
  const auto lightIncoming = incoming();
  const auto lightOutgoing = outgoing();
  theme.switchTheme(QStringLiteral("vscode-dark"));
  QVERIFY(incoming() != lightIncoming || outgoing() != lightOutgoing);
  forward = linkItem(sourceId, targetId);
  backward = linkItem(targetId, sourceId);
  revealed = linkItem(targetId, thirdId);
  QVERIFY(forward && backward && revealed);
  QVERIFY(editor()->selectNode(targetId));
  QVERIFY(paintsColor(forward, incoming()));
  QVERIFY(paintsColor(backward, outgoing()));
  QVERIFY(paintsColor(revealed, outgoing()));
  const auto darkFrame = canvas->viewport()->grab().toImage();
  QVERIFY(containsColor(darkFrame, incoming()));
  QVERIFY(containsColor(darkFrame, outgoing()));
  if (!capture.isEmpty())
    QVERIFY(darkFrame.save(capture + QStringLiteral("-dark.png")));

  editor()->clearSelection();
  QVERIFY(!paintsColor(forward, incoming()));
  QVERIFY(!paintsColor(backward, outgoing()));
  QCOMPARE(changes.count(), 0);
  QCOMPARE(editor()->toJson(), snapshot);
  QVERIFY(editor()->isReadOnly());
  QVERIFY(!editor()->canUndo());
  QCOMPARE(m_source.getContentRaw(), sourceText);
  QCOMPARE(m_target.getContentRaw(), targetText);
}

void TestGraphViewWindow::lazySnippetLoadingDefersSourceReadsAndHandlesReentrancy() {
  const auto sourceId = nodeId(m_source);
  const auto targetId = nodeId(m_target);
  const QByteArray targetText = "Backlink [source](source.md).\n";
  QCOMPARE(m_target.getContentRaw(), QByteArray());
  QVERIFY(m_target.setContentRaw(targetText));
  QVERIFY(setBindings(m_target,
                      QJsonArray{QJsonObject{{QStringLiteral("url"), QStringLiteral("source.md")},
                                             {QStringLiteral("targetId"), sourceId}}}));
  int sourceReads = 0;
  int targetReads = 0;
  m_buffers->registerActiveWriter(m_source.id(), 997, [&]() {
    ++sourceReads;
    return QString::fromUtf8(m_text);
  });
  m_buffers->registerActiveWriter(m_target.id(), 998, [&]() {
    ++targetReads;
    return QString::fromUtf8(targetText);
  });
  const auto unregister = qScopeGuard([&]() {
    m_buffers->unregisterActiveWriter(m_source.id(), 997);
    m_buffers->unregisterActiveWriter(m_target.id(), 998);
  });
  m_graph->show();
  m_graph->activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(m_graph.get()));
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  QTRY_VERIFY(controller->isTraversedNode(sourceId));
  // Opening Graph View must not read any source file text.
  QCOMPARE(sourceReads, 0);
  QCOMPARE(targetReads, 0);

  // Expanding target node must also not read any source file text.
  QVERIFY(editor()->selectNode(targetId));
  QTRY_VERIFY(controller->isTraversedNode(targetId));
  QCOMPARE(sourceReads, 0);
  QCOMPARE(targetReads, 0);

  // Selecting source->target arrow reads only source.md, not target.md.
  const auto forwardEdge = linkId(sourceId, targetId);
  const auto backEdge = linkId(targetId, sourceId);
  QVERIFY(!forwardEdge.isEmpty() && !backEdge.isEmpty());
  QVERIFY(editor()->selectLink(forwardEdge));
  QTRY_VERIFY(details() && details()->count() == 3);
  QCOMPARE(sourceReads, 1);
  QCOMPARE(targetReads, 0);

  // Reentrant selection switch during lazy capture of backEdge must not cross-contaminate edges.
  bool switched = false;
  m_buffers->unregisterActiveWriter(m_target.id(), 998);
  m_buffers->registerActiveWriter(m_target.id(), 998, [&]() {
    ++targetReads;
    if (!switched) {
      switched = true;
      editor()->selectLink(forwardEdge);
    }
    return QString::fromUtf8(targetText);
  });
  editor()->selectLink(backEdge);
  QVERIFY(switched);
  QCOMPARE(editor()->selectedLinkId(), forwardEdge);
  QTRY_VERIFY(details() && details()->count() == 3);
  for (int i = 0; i < details()->count(); ++i)
    QVERIFY(!details()->item(i)->text().contains(QStringLiteral("Backlink")));

  // Reentrant destruction of GraphViewWindow during lazy capture must not crash.
  emit m_links->linksChanged();
  QTest::qWait(50);
  m_buffers->unregisterActiveWriter(m_target.id(), 998);
  m_buffers->registerActiveWriter(m_target.id(), 998, [&]() {
    m_graph.reset();
    return QString::fromUtf8(targetText);
  });
  editor()->selectLink(backEdge);
  QVERIFY(!m_graph);
}

void TestGraphViewWindow::unavailableTargetsBannerDetailsAndClose() {
  const auto targetId = nodeId(m_target);
  const auto foreignPath = m_directory.filePath(
      QStringLiteral("foreign-missing-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
  const auto foreignNotebook = m_notebooks->createNotebook(
      foreignPath, QStringLiteral("{\"name\":\"Foreign missing\"}"), NotebookType::Bundled);
  QVERIFY(!foreignNotebook.isEmpty());
  const auto foreign1 =
      createNote(QStringLiteral("missing1.md"), "Missing one.\n", foreignNotebook);
  const auto foreign2 =
      createNote(QStringLiteral("missing2.md"), "Missing two.\n", foreignNotebook);
  QVERIFY(foreign1.isValid() && foreign2.isValid());
  const auto foreign1Id = nodeId(foreign1);
  const auto foreign2Id = nodeId(foreign2);
  QVERIFY(m_source.setContentRaw(m_text + "[m1](missing1.md)\n[m2](missing2.md)\n"));
  QVERIFY(setBindings(m_source,
                      QJsonArray{QJsonObject{{"url", "target.md"}, {"targetId", targetId}},
                                 QJsonObject{{"url", "missing1.md"}, {"targetId", foreign1Id}},
                                 QJsonObject{{"url", "missing2.md"}, {"targetId", foreign2Id}}}));
  QVERIFY(m_buffers->closeBuffer(foreign1.id()));
  QVERIFY(m_buffers->closeBuffer(foreign2.id()));
  QVERIFY(m_notebooks->closeNotebook(foreignNotebook));

  m_graph->show();
  auto *controller = m_graph->findChild<GraphViewWindowController *>();
  auto *banner = m_graph->findChild<InlineBanner *>(QStringLiteral("graphActionResult"));
  auto *detailsBtn = m_graph->findChild<QPushButton *>(QStringLiteral("graphBannerDetailsButton"));
  auto *closeBtn = m_graph->findChild<QPushButton *>(QStringLiteral("graphBannerCloseButton"));
  QVERIFY(controller && banner && detailsBtn && closeBtn);

  // Opening a graph with unavailable targets shows the warning banner with Details and Close.
  QTRY_VERIFY(banner->isVisible());
  QCOMPARE(banner->getSeverity(), InlineBanner::Severity::Warning);
  QVERIFY(detailsBtn->isVisible());
  QVERIFY(closeBtn->isVisible());
  QCOMPARE(controller->unavailableTargetCount(), 2);
  QCOMPARE(controller->unavailableTargets().size(), 2);

  // Clicking Details opens a dialog listing all missing targets.
  bool sawDialog = false;
  QStringList dialogRows;
  QTimer driver;
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, m_graph.get(), [&]() {
    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!dialog || dialog->objectName() != QStringLiteral("graphUnavailableTargetsDialog"))
      return;
    sawDialog = true;
    auto *tree = dialog->findChild<QTreeWidget *>(QStringLiteral("graphUnavailableTargetsTree"));
    if (tree) {
      for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        const auto *item = tree->topLevelItem(i);
        dialogRows.append(item->text(0) + QLatin1Char('|') + item->text(1) + QLatin1Char('|') +
                          item->text(2));
      }
    }
    driver.stop();
    dialog->reject();
  });
  driver.start();
  detailsBtn->click();
  QVERIFY(sawDialog);
  QCOMPARE(dialogRows, (QStringList{QStringLiteral("missing1.md|source.md|") + foreign1Id,
                                    QStringLiteral("missing2.md|source.md|") + foreign2Id}));

  // Clicking Close hides the banner; expanding an unrelated valid node keeps it dismissed.
  closeBtn->click();
  QVERIFY(!banner->isVisible());
  controller->expandNode(targetId);
  QTRY_VERIFY(controller->isTraversedNode(targetId));
  QVERIFY(!banner->isVisible());

  // Activating a missing target shows the error banner with Details and Close, and restoring all
  // targets automatically hides that unavailable-target banner.
  controller->activateNode(foreign1Id);
  QTRY_VERIFY(banner->isVisible());
  QCOMPARE(banner->getSeverity(), InlineBanner::Severity::Error);
  QVERIFY(detailsBtn->isVisible());
  QVERIFY(closeBtn->isVisible());

  QCOMPARE(m_notebooks->openNotebook(foreignPath), foreignNotebook);
  QCOMPARE(vxcore_notebook_rebuild_cache(m_context, foreignNotebook.toUtf8().constData()),
           VXCORE_OK);
  QTRY_VERIFY(controller->unavailableTargets().isEmpty());
  QTRY_VERIFY(!banner->isVisible());
  QVERIFY(!detailsBtn->isVisible());

  // Unrelated action errors remain visible even when unavailable targets are empty, and Close hides
  // them.
  controller->activateNode(QStringLiteral("non-existent-node-id"));
  QTRY_VERIFY(banner->isVisible());
  QCOMPARE(banner->getSeverity(), InlineBanner::Severity::Error);
  QVERIFY(!detailsBtn->isVisible());
  QVERIFY(closeBtn->isVisible());
  closeBtn->click();
  QVERIFY(!banner->isVisible());
}

int main(int argc, char **argv) {
  QTemporaryDir storage;
  if (!storage.isValid())
    return 1;
  const auto temporaryRoot = storage.path().toLocal8Bit();
  qputenv("TMP", temporaryRoot);
  qputenv("TEMP", temporaryRoot);
  qputenv("TMPDIR", temporaryRoot);
  QApplication app(argc, argv);
  TestGraphViewWindow test;
  return QTest::qExec(&test, argc, argv);
}
#include "test_graphviewwindow.moc"
