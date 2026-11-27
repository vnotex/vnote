#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <QtTest>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/nodetransferservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <memory>
#include <models/searchresultmodel.h>
#include <views/searchresultview.h>
#include <vxcore/vxcore.h>
#include <widgets/locationlist2.h>
#include <widgets/notelinkpanel.h>

using namespace vnotex;

class TestNoteLinkPanel : public QObject {
  Q_OBJECT
private slots:
  void init();
  void cleanup();
  void isolatedModelsAndLazyPopulation();
  void backlinksShowSourcePassagesAndNavigate();
  void stalePassageIsNotFabricated();
  void metadataRefreshRequiresExplicitConsent();
  void pendingMoveResumeUsesDurableTransaction();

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
  std::unique_ptr<SyncWorkQueueManager> m_queues;
  std::unique_ptr<CommentService> m_comments;
  std::unique_ptr<NodeTransferService> m_transfers;
  std::unique_ptr<NoteLinkPanel> m_panel;
  QString m_notebook;
  Buffer2 m_source;
  Buffer2 m_target;
  const QByteArray m_text =
      "First [target](target.md).\nSecond [target](target.md), [target](target.md).\n";
};

void TestNoteLinkPanel::init() {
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
      QStringLiteral("{\"name\":\"Panel links\"}"), NotebookType::Bundled);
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
  m_panel = std::make_unique<NoteLinkPanel>(m_services);
  m_panel->setNotebookId(m_notebook);
  m_panel->resize(800, 480);
}

void TestNoteLinkPanel::cleanup() {
  m_panel.reset();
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
  vxcore_context_destroy(m_context);
  m_context = nullptr;
  qputenv("TMP", m_processTemporaryRoot);
  qputenv("TEMP", m_processTemporaryRoot);
  qputenv("TMPDIR", m_processTemporaryRoot);
}

void TestNoteLinkPanel::isolatedModelsAndLazyPopulation() {
  const QIcon icon(QStringLiteral(":/vnotex/data/core/icons/type_link_editor.svg"));
  QVERIFY(!icon.pixmap(24, 24).isNull());
  LocationList2 search(m_services);
  SearchResult result;
  SearchFileResult sentinel;
  sentinel.m_path = QStringLiteral("search-result.md");
  result.m_fileResults.append(sentinel);
  search.getModel()->setSearchResult(result);
  auto *outgoing = m_panel->outgoingList()->getModel();
  auto *incoming = m_panel->incomingList()->getModel();
  QVERIFY(outgoing != incoming && outgoing != search.getModel() && incoming != search.getModel());
  m_panel->setBuffer(m_source);
  QCOMPARE(outgoing->rowCount(), 0);
  m_panel->setPanelVisible(true);
  QCOMPARE(outgoing->rowCount(), 1);
  QCOMPARE(incoming->rowCount(), 0);
  QCOMPARE(search.getModel()->rowCount(), 1);
  QCOMPARE(search.getModel()->index(0, 0).data().toString(), QStringLiteral("search-result.md"));
  QSignalSpy reset(outgoing, &QAbstractItemModel::modelReset);
  m_panel->setPanelVisible(false);
  m_panel->setPanelVisible(true);
  QCOMPARE(reset.size(), 0);
}

void TestNoteLinkPanel::backlinksShowSourcePassagesAndNavigate() {
  m_panel->setBuffer(m_target);
  m_panel->setPanelVisible(true);
  auto *model = m_panel->incomingList()->getModel();
  QCOMPARE(model->rowCount(), 1);
  const auto source = model->index(0, 0);
  QCOMPARE(source.data().toString(), QStringLiteral("source.md"));
  QCOMPARE(model->rowCount(source), 3);
  const auto first = model->index(0, 0, source);
  QVERIFY(first.data().toString().contains(QStringLiteral("First [target](target.md).")));
  QCOMPARE(first.data(SearchResultModel::LineNumberRole).toInt(), 1);
  QVector<FileOpenEvent> opened;
  const auto hook = m_hooks->addAction<FileOpenEvent>(
      HookNames::FileAfterOpen,
      [&](HookContext &, const FileOpenEvent &event) { opened.append(event); });
  m_panel->incomingList()->resultActivated(first);
  QVERIFY(!opened.isEmpty());
  QCOMPARE(opened.last().filePath, QStringLiteral("source.md"));
  QCOMPARE(opened.last().sourcePosition.m_start, 6);
  QCOMPARE(opened.last().sourcePosition.m_end, 25);
  QCOMPARE(opened.last().lineNumber, -1);
  QVERIFY(opened.last().searchPatterns.isEmpty());
  const auto second = model->index(1, 0, source);
  m_panel->incomingList()->resultActivated(second);
  QCOMPARE(opened.last().filePath, QStringLiteral("source.md"));
  QCOMPARE(opened.last().sourcePosition.m_start, 34);
  QCOMPARE(opened.last().sourcePosition.m_end, 53);
  QCOMPARE(opened.last().lineNumber, -1);
  QVERIFY(opened.last().searchPatterns.isEmpty());
  const auto duplicate = model->index(2, 0, source);
  m_panel->incomingList()->resultActivated(duplicate);
  QCOMPARE(opened.last().sourcePosition.m_start, 55);
  QCOMPARE(opened.last().sourcePosition.m_end, 74);
  QVERIFY(opened.last().searchPatterns.isEmpty());
  m_hooks->removeAction(hook);
}

void TestNoteLinkPanel::stalePassageIsNotFabricated() {
  QVERIFY(m_buffers->closeBuffer(m_source.id()));
  m_source = {};
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QVERIFY(source.write("Changed outside VNote.\n") > 0);
  source.close();
  m_panel->setBuffer(m_target);
  m_panel->setPanelVisible(true);
  auto *model = m_panel->incomingList()->getModel();
  QCOMPARE(model->rowCount(), 1);
  const auto parent = model->index(0, 0);
  QCOMPARE(model->rowCount(parent), 1);
  const auto passage = model->index(0, 0, parent);
  QVERIFY(passage.data().toString().contains(QStringLiteral("metadata refresh needed")));
  QCOMPARE(passage.data(SearchResultModel::LineNumberRole).toInt(), -1);
}

void TestNoteLinkPanel::metadataRefreshRequiresExplicitConsent() {
  QVERIFY(m_notebooks->updateFileMetadata(m_notebook, QStringLiteral("source.md"),
                                          QStringLiteral("{}")));
  auto *refresh = m_panel->findChild<QAction *>(QStringLiteral("refreshLinkMetadata"));
  QVERIFY(refresh && refresh->isEnabled());
  const auto before = m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"));
  bool sawDialog = false;
  bool defaultWasKeep = false;
  bool accept = false;
  QTimer driver;
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, m_panel.get(), [&]() {
    auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    if (!dialog || dialog->objectName() != QStringLiteral("refreshLinkMetadataDialog")) {
      return;
    }
    sawDialog = true;
    defaultWasKeep = dialog->defaultButton() &&
                     dialog->defaultButton()->text() == QStringLiteral("Keep unchanged");
    driver.stop();
    if (!accept) {
      dialog->reject();
      return;
    }
    for (auto *button : dialog->buttons()) {
      if (dialog->buttonRole(button) == QMessageBox::AcceptRole) {
        button->click();
        return;
      }
    }
  });
  driver.start();
  refresh->trigger();
  QVERIFY(sawDialog && defaultWasKeep);
  QCOMPARE(m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md")), before);
  QSignalSpy completed(m_links.get(), &NoteLinkService::refreshFinished);
  accept = true;
  driver.start();
  refresh->trigger();
  QTRY_COMPARE(completed.size(), 1);
  QVERIFY2(completed.first().at(1).toBool(), qPrintable(completed.first().at(2).toString()));
  QVERIFY(!m_notebooks->getFileMetadata(m_notebook, QStringLiteral("source.md"))
               .value(QStringLiteral("links"))
               .toArray()
               .isEmpty());
  QFile source(m_notebooks->buildAbsolutePath(m_notebook, QStringLiteral("source.md")));
  QVERIFY(source.open(QIODevice::ReadOnly));
  QCOMPARE(source.readAll(), m_text);
}

void TestNoteLinkPanel::pendingMoveResumeUsesDurableTransaction() {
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
  m_panel->setBuffer(m_source);
  m_panel->setPanelVisible(true);
  auto *model = m_panel->outgoingList()->getModel();
  QCOMPARE(model->rowCount(), 1);
  auto *view = m_panel->outgoingList()->findChild<SearchResultView *>();
  QVERIFY(view);
  view->selectionModel()->select(model->index(0, 0),
                                 QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  auto *resume = m_panel->findChild<QAction *>(QStringLiteral("resumeNoteLinkMove"));
  QVERIFY(resume && resume->isEnabled());
  QSignalSpy completed(m_links.get(), &NoteLinkService::moveResumeFinished);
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

int main(int argc, char **argv) {
  QTemporaryDir storage;
  if (!storage.isValid())
    return 1;
  const auto temporaryRoot = storage.path().toLocal8Bit();
  qputenv("TMP", temporaryRoot);
  qputenv("TEMP", temporaryRoot);
  qputenv("TMPDIR", temporaryRoot);
  QApplication app(argc, argv);
  TestNoteLinkPanel test;
  return QTest::qExec(&test, argc, argv);
}
#include "test_notelinkpanel.moc"
