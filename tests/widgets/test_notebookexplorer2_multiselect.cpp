#include <QtTest>

#include <QFile>
#include <QFileInfo>
#include <QMenu>
#include <QScopeGuard>
#include <QTemporaryDir>

#include <algorithm>

#include <controllers/notebooknodecontroller.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <models/notebooknodemodel.h>
#include <models/notebooknodeproxymodel.h>
#include <views/combinednodeexplorer.h>
#include <views/notebooknodeview.h>

using namespace vnotex;

namespace tests {

class TestNotebookExplorer2MultiSelect : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() { vxcore_set_test_mode(1); }
  void importSelectedExternalNodes_data();
  void importSelectedExternalNodes();
  void moveFailureEmitsDetailedError();
};

void TestNotebookExplorer2MultiSelect::importSelectedExternalNodes_data() {
  QTest::addColumn<QStringList>("selection");
  QTest::addColumn<QString>("clicked");
  QTest::addColumn<QStringList>("imported");
  QTest::addColumn<int>("readOnlyPhase");
  QTest::addColumn<bool>("removeFirst");

  QTest::newRow("multiple-files") << QStringList{"a.md", "b.md"} << QStringLiteral("a.md")
                                  << QStringList{"a.md", "b.md"} << 0 << false;
  QTest::newRow("file-and-folder")
      << QStringList{"a.md", "external-folder"} << QStringLiteral("external-folder")
      << QStringList{"a.md", "external-folder"} << 0 << false;
  QTest::newRow("different-parents") << QStringList{"a.md", "nested/c.md"} << QStringLiteral("a.md")
                                     << QStringList{"a.md", "nested/c.md"} << 0 << false;
  QTest::newRow("mixed-indexed") << QStringList{"a.md", "indexed.md", "b.md"}
                                 << QStringLiteral("a.md") << QStringList{"a.md", "b.md"} << 0
                                 << false;
  QTest::newRow("single") << QStringList{"a.md"} << QStringLiteral("a.md") << QStringList{"a.md"}
                          << 0 << false;
  QTest::newRow("clicked-outside")
      << QStringList{"a.md", "b.md"} << QStringLiteral("external-folder")
      << QStringList{"external-folder"} << 0 << false;
  QTest::newRow("read-only-menu") << QStringList{"a.md", "b.md"} << QStringLiteral("a.md")
                                  << QStringList{} << 1 << false;
  QTest::newRow("read-only-at-trigger")
      << QStringList{"a.md", "b.md"} << QStringLiteral("a.md") << QStringList{} << 2 << false;
  QTest::newRow("failure-continues")
      << QStringList{"a.md", "b.md"} << QStringLiteral("a.md") << QStringList{"b.md"} << 0 << true;
}

void TestNotebookExplorer2MultiSelect::importSelectedExternalNodes() {
  QFETCH(QStringList, selection);
  QFETCH(QString, clicked);
  QFETCH(QStringList, imported);
  QFETCH(int, readOnlyPhase);
  QFETCH(bool, removeFirst);

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create("{}", &ctx), VXCORE_OK);
  const auto destroyContext = qScopeGuard([&]() { vxcore_context_destroy(ctx); });
  ConfigCoreService configCore(ctx);
  ConfigMgr2 config(&configCore);
  config.init();
  HookManager hooks;
  NotebookIoGate ioGate;
  NotebookCoreService notebooks(ctx);
  notebooks.setHookManager(&hooks);
  notebooks.setNotebookIoGate(&ioGate);
  ServiceLocator services;
  services.registerService<ConfigCoreService>(&configCore);
  services.registerService<ConfigMgr2>(&config);
  services.registerService<HookManager>(&hooks);
  services.registerService<NotebookCoreService>(&notebooks);

  const auto notebookId = notebooks.createNotebook(
      tempDir.filePath("nb"), QStringLiteral(R"({"name":"batch-import","version":"1"})"),
      NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  QVERIFY(!notebooks.createFolder(notebookId, {}, "nested").isEmpty());
  QVERIFY(!notebooks.createFolder(notebookId, {}, "external-folder").isEmpty());
  const QStringList files{"a.md", "b.md", "nested/c.md", "indexed.md"};
  for (const auto &path : files) {
    const NodeIdentifier id{notebookId, path};
    QVERIFY(
        !notebooks.createFile(notebookId, id.parentPath(), QFileInfo(path).fileName()).isEmpty());
    QFile file(notebooks.buildAbsolutePath(notebookId, path));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("batch import content\n"), qint64(21));
    file.close();
    if (path != QLatin1String("indexed.md")) {
      QVERIFY(notebooks.unindexNode(notebookId, path));
    }
  }
  QVERIFY(notebooks.unindexNode(notebookId, "external-folder"));
  const auto indexedInfo = notebooks.getFileInfo(notebookId, "indexed.md");
  QVERIFY(!indexedInfo.isEmpty());

  CombinedNodeExplorer explorer(services);
  explorer.setExternalNodesVisible(true);
  explorer.setNotebookId(notebookId);
  auto *view = explorer.findChild<NotebookNodeView *>();
  auto *model = explorer.findChild<NotebookNodeModel *>();
  auto *proxy = explorer.findChild<NotebookNodeProxyModel *>();
  auto *controller = explorer.findChild<NotebookNodeController *>();
  QVERIFY(view && model && proxy && controller);
  explorer.expandToNode({notebookId, "nested/c.md"});
  QList<NodeIdentifier> selectedIds;
  for (const auto &path : selection) {
    const NodeIdentifier id{notebookId, path};
    const auto index = proxy->mapFromSource(model->indexFromNodeId(id));
    QVERIFY(index.isValid());
    view->selectionModel()->select(index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
    selectedIds.append(id);
  }
  const auto actualSelection = explorer.selectedNodeIds();
  QCOMPARE(actualSelection.size(), selectedIds.size());
  for (const auto &id : selectedIds) {
    QVERIFY(actualSelection.contains(id));
  }
  if (readOnlyPhase == 1) {
    QCOMPARE(vxcore_notebook_set_read_only(ctx, notebookId.toUtf8().constData(), 1), VXCORE_OK);
  }

  QSignalSpy errors(controller, &NotebookNodeController::errorOccurred);
  QScopedPointer<QMenu> menu(controller->createContextMenu({notebookId, clicked}));
  QAction *importAction = nullptr;
  for (auto *action : menu->actions()) {
    if (action->text() == NotebookNodeController::tr("&Import to Index")) {
      importAction = action;
      break;
    }
  }
  QVERIFY(importAction);
  QCOMPARE(importAction->isEnabled(), readOnlyPhase != 1);
  if (readOnlyPhase == 2) {
    QCOMPARE(vxcore_notebook_set_read_only(ctx, notebookId.toUtf8().constData(), 1), VXCORE_OK);
  }
  if (removeFirst) {
    QCOMPARE(actualSelection.first(), (NodeIdentifier{notebookId, "a.md"}));
    QVERIFY(QFile::remove(notebooks.buildAbsolutePath(notebookId, "a.md")));
  }

  // Drive the real popup once; parent reloads must not truncate this selection's batch.
  menu->popup(QPoint(100, 100));
  QVERIFY(QTest::qWaitForWindowExposed(menu.data()));
  QTest::mouseClick(menu.data(), Qt::LeftButton, Qt::NoModifier,
                    menu->actionGeometry(importAction).center());
  menu->close();
  QCOMPARE(errors.count(), removeFirst ? 1 : 0);

  const QStringList externalPaths{"a.md", "b.md", "nested/c.md", "external-folder"};
  for (const auto &path : externalPaths) {
    const NodeIdentifier id{notebookId, path};
    VxCoreError error = VXCORE_OK;
    const auto listing = notebooks.listFolderChildren(notebookId, id.parentPath(), &error);
    QCOMPARE(error, VXCORE_OK);
    const auto &entries =
        path == QLatin1String("external-folder") ? listing.m_folders : listing.m_files;
    const bool indexed =
        std::any_of(entries.cbegin(), entries.cend(), [&](const FolderEntry &entry) {
          return entry.m_name == QFileInfo(path).fileName();
        });
    QCOMPARE(indexed, imported.contains(path));
    if (imported.contains(path)) {
      const auto info = explorer.getNodeInfo(id);
      QVERIFY(info.isValid());
      QVERIFY(!info.isExternal);
      if (!info.isFolder) {
        QFile file(notebooks.buildAbsolutePath(notebookId, path));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("batch import content\n"));
      }
    }
  }
  QCOMPARE(notebooks.getFileInfo(notebookId, "indexed.md"), indexedInfo);
}

void TestNotebookExplorer2MultiSelect::moveFailureEmitsDetailedError() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  const auto destroyCtx = qScopeGuard([&] { vxcore_context_destroy(ctx); });

  HookManager hooks;
  NotebookIoGate ioGate;
  NotebookCoreService notebooks(ctx);
  notebooks.setHookManager(&hooks);
  notebooks.setNotebookIoGate(&ioGate);
  ConfigCoreService configService(ctx);
  ConfigMgr2 configMgr(&configService);
  ServiceLocator services;
  services.registerService<NotebookCoreService>(&notebooks);
  services.registerService<ConfigMgr2>(&configMgr);
  services.registerService<HookManager>(&hooks);

  const QString notebookId =
      notebooks.createNotebook(tempDir.filePath("nb_move_err"),
                               QStringLiteral(R"({"name":"MoveErr"})"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  QVERIFY(!notebooks.createFolder(notebookId, QString(), QStringLiteral("dst")).isEmpty());
  QVERIFY(!notebooks.createFile(notebookId, QString(), QStringLiteral("dup.md")).isEmpty());
  QVERIFY(
      !notebooks.createFile(notebookId, QStringLiteral("dst"), QStringLiteral("dup.md")).isEmpty());

  CombinedNodeExplorer explorer(services);
  explorer.setNotebookId(notebookId);
  auto *controller = explorer.findChild<NotebookNodeController *>();
  QVERIFY(controller);

  QSignalSpy explorerErrors(&explorer, &CombinedNodeExplorer::errorOccurred);
  controller->cutNodes({NodeIdentifier{notebookId, QStringLiteral("dup.md")}});
  controller->pasteNodes(NodeIdentifier{notebookId, QStringLiteral("dst")});

  QCOMPARE(explorerErrors.count(), 1);
  const QList<QVariant> args = explorerErrors.takeFirst();
  QCOMPARE(args.size(), 3);
  QVERIFY(!args.at(0).toString().isEmpty());
  QVERIFY(args.at(1).toString().contains(QStringLiteral("dup.md")));
  const QString details = args.at(2).toString();
  QVERIFY(details.contains(QStringLiteral("dup.md")));
  QVERIFY(details.contains(QStringLiteral("dst")));
  QVERIFY(details.contains(QStringLiteral("Already exists")));
}

} // namespace tests

QTEST_MAIN(tests::TestNotebookExplorer2MultiSelect)
#include "test_notebookexplorer2_multiselect.moc"
