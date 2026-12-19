#include <QtTest>

#include <QPersistentModelIndex>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTreeView>

#include <core/nodeidentifier.h>
#include <core/nodeinfo.h>
#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <models/notebooknodemodel.h>
#include <models/notebooknodeproxymodel.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestNotebookNodeModel : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  // Regression test: empty-state contract
  void testEmptyStateAfterSetNotebookId();
  void testRenameExpandedSubtree();
  void testFolderListingPreservesDisplayData();
  void testPrefetchChildrenUpdatesExistingProxyMapping();

private:
  VxCoreContextHandle m_context = nullptr;
  NotebookCoreService *m_service = nullptr;
  ServiceLocator m_services;
};

void TestNotebookNodeModel::initTestCase() {
  // CRITICAL: Enable test mode BEFORE creating vxcore context
  // to prevent tests from corrupting real user data
  vxcore_set_test_mode(1);

  // Initialize VxCore context
  QString configJson = "{}";
  VxCoreError err = vxcore_context_create(configJson.toUtf8().constData(), &m_context);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_context != nullptr);

  // Create NotebookCoreService and register it
  m_service = new NotebookCoreService(m_context, this);
  QVERIFY(m_service != nullptr);
  m_services.registerService<NotebookCoreService>(m_service);
}

void TestNotebookNodeModel::cleanupTestCase() {
  // Destroy service before context (service depends on context)
  delete m_service;
  m_service = nullptr;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestNotebookNodeModel::testEmptyStateAfterSetNotebookId() {
  // Create a temporary directory for the test notebook
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());

  // Create a test notebook with a child file to ensure populated state
  QString configJson = R"({
    "name": "Test",
    "description": "Test notebook",
    "version": "1"
  })";
  QString nbId =
      m_service->createNotebook(tmpDir.filePath("nb"), configJson, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  // Add a child file so the populated assertion is meaningful
  QString fileId = m_service->createFile(nbId, QString(), QStringLiteral("note.md"));
  QVERIFY(!fileId.isEmpty());

  // Create the model and set it to the populated notebook
  NotebookNodeModel model(m_services);
  model.setNotebookId(nbId);

  // Fetch children to populate the model
  QModelIndex root; // invalid == notebook root
  if (model.canFetchMore(root)) {
    model.fetchMore(root);
  }

  // PRE-RESET SANITY: Verify the model is populated before the reset
  int rowCountBefore = model.rowCount(root);
  QVERIFY2(rowCountBefore > 0, "Fixture must be non-empty for a meaningful regression test. "
                               "Model should have at least one child (the created file).");

  // THE TEST: Set notebook ID to empty string
  model.setNotebookId(QString());

  // ASSERTION 1: rowCount must be 0 after reset
  int rowCountAfter = model.rowCount(QModelIndex());
  QCOMPARE(rowCountAfter, 0);

  // ASSERTION 2: getNotebookId must return empty string
  QVERIFY(model.getNotebookId().isEmpty());

  // Cleanup: close the notebook
  m_service->closeNotebook(nbId);
}

void TestNotebookNodeModel::testRenameExpandedSubtree() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString nbId = m_service->createNotebook(tmpDir.filePath("nb"), R"({"name":"Rename tree"})",
                                                 NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());
  const auto closeNotebook = qScopeGuard([&]() { m_service->closeNotebook(nbId); });
  for (const auto &path : {"before/child/grandchild", "before/lazy", "before-other"}) {
    QVERIFY(!m_service->createFolderPath(nbId, QLatin1String(path)).isEmpty());
  }
  for (const auto &path : {"before/root.md", "before/child/grandchild/note.md",
                           "before/lazy/later.md", "before-other/untouched.md"}) {
    const QString filePath = QLatin1String(path);
    QVERIFY(!m_service->createFile(nbId, filePath.section('/', 0, -2), filePath.section('/', -1))
                 .isEmpty());
  }
  const auto idFor = [&](const QString &p_path) { return NodeIdentifier{nbId, p_path}; };

  NotebookNodeModel model(m_services);
  model.setNotebookId(nbId);
  model.fetchMore({});
  const QPersistentModelIndex folder = model.indexFromNodeId(idFor("before"));
  const QPersistentModelIndex child = model.indexFromNodeId(idFor("before/child"));
  QVERIFY(folder.isValid());
  QVERIFY(child.isValid());
  model.fetchMore(child);
  const QPersistentModelIndex grandchild = model.indexFromNodeId(idFor("before/child/grandchild"));
  const QPersistentModelIndex note =
      model.indexFromNodeId(idFor("before/child/grandchild/note.md"));
  const QPersistentModelIndex sibling = model.indexFromNodeId(idFor("before-other"));
  QVERIFY(grandchild.isValid());
  QVERIFY(note.isValid());
  QCOMPARE(model.rowCount(folder), 3);

  NotebookNodeProxyModel proxy;
  proxy.setSourceModel(&model);
  proxy.setViewOrder(ViewOrder::OrderedByName);
  proxy.sort(0);
  QTreeView view;
  view.setModel(&proxy);
  view.setUniformRowHeights(true);
  view.setHeaderHidden(true);
  view.resize(480, 400);
  view.show();
  for (const auto &index : {folder, child, grandchild}) {
    view.expand(proxy.mapFromSource(index));
  }
  view.setCurrentIndex(proxy.mapFromSource(note));
  QCoreApplication::processEvents();

  // The inline editor commits through the proxy into setData(). Existing
  // descendant indexes must keep describing the same rows at their new paths.
#ifdef Q_OS_WIN
  QVERIFY(proxy.setData(proxy.mapFromSource(note), QStringLiteral("Note.md"), Qt::EditRole));
  QCOMPARE(view.currentIndex().data().toString(), QStringLiteral("Note.md"));
  QVERIFY(proxy.setData(proxy.mapFromSource(note), QStringLiteral("NOTE.md"), Qt::EditRole));
  QCOMPARE(view.currentIndex().data().toString(), QStringLiteral("NOTE.md"));
  QVERIFY(proxy.setData(proxy.mapFromSource(folder), QStringLiteral("Before"), Qt::EditRole));
  QCOMPARE(proxy.mapFromSource(folder).data().toString(), QStringLiteral("Before"));
  QCOMPARE(view.currentIndex().data(NotebookNodeModel::PathRole).toString(),
           QStringLiteral("Before/child/grandchild/NOTE.md"));
  QVERIFY(proxy.setData(proxy.mapFromSource(note), QStringLiteral("note.md"), Qt::EditRole));
#endif

  QVERIFY(proxy.setData(proxy.mapFromSource(folder), QStringLiteral("renamed"), Qt::EditRole));
  QVERIFY(folder.isValid());
  QVERIFY(note.isValid());
  QCOMPARE(model.rowCount(folder), 3);
  QCOMPARE(model.rowCount(child), 1);
  QCOMPARE(model.rowCount(grandchild), 1);
  QCOMPARE(child.parent(), QModelIndex(folder));
  QCOMPARE(grandchild.parent(), QModelIndex(child));
  QCOMPARE(note.parent(), QModelIndex(grandchild));
  QCOMPARE(model.nodeIdFromIndex(note).relativePath,
           QStringLiteral("renamed/child/grandchild/note.md"));
  QCOMPARE(note.data(NotebookNodeModel::PathRole).toString(),
           QStringLiteral("renamed/child/grandchild/note.md"));
  QVERIFY(!model.indexFromNodeId(idFor("before/child/grandchild/note.md")).isValid());
  QCOMPARE(model.indexFromNodeId(idFor("renamed/child/grandchild/note.md")), QModelIndex(note));
  QCOMPARE(model.nodeIdFromIndex(sibling).relativePath, QStringLiteral("before-other"));
  QCOMPARE(proxy.mapToSource(view.currentIndex()), QModelIndex(note));
  for (const auto &index : {folder, child, grandchild}) {
    QVERIFY(view.isExpanded(proxy.mapFromSource(index)));
  }

  // A conflicting rename must leave the live subtree unchanged.
  QVERIFY(
      !proxy.setData(proxy.mapFromSource(folder), QStringLiteral("before-other"), Qt::EditRole));
  QCOMPARE(model.nodeIdFromIndex(folder).relativePath, QStringLiteral("renamed"));
  QCOMPARE(note.parent(), QModelIndex(grandchild));

  // Also rename an expanded nested folder, then expand a branch first visited
  // after the parent rename. Both cached and newly fetched paths must agree.
  QVERIFY(proxy.setData(proxy.mapFromSource(child), QStringLiteral("nested"), Qt::EditRole));
  QCOMPARE(model.nodeIdFromIndex(note).relativePath,
           QStringLiteral("renamed/nested/grandchild/note.md"));
  const QModelIndex lazy = model.indexFromNodeId(idFor("renamed/lazy"));
  QVERIFY(lazy.isValid());
  view.expand(proxy.mapFromSource(lazy));
  QCoreApplication::processEvents();
  QCOMPARE(model.rowCount(lazy), 1);
  QCOMPARE(model.nodeIdFromIndex(model.index(0, 0, lazy)).relativePath,
           QStringLiteral("renamed/lazy/later.md"));

  // File renames must also retain the selected descendant's identity.
  QVERIFY(proxy.setData(proxy.mapFromSource(note), QStringLiteral("renamed.md"), Qt::EditRole));
  QCOMPARE(note.data().toString(), QStringLiteral("renamed.md"));

  // Repeated folding must not accumulate invisible rows or blank vertical space.
  for (int cycle = 0; cycle < 3; ++cycle) {
    const QModelIndex proxyFolder = proxy.mapFromSource(folder);
    view.collapse(proxyFolder);
    view.expand(proxyFolder);
    QCoreApplication::processEvents();
    view.doItemsLayout();
    QStringList visiblePaths;
    int bottom = -1;
    for (QModelIndex index = proxy.index(0, 0); index.isValid(); index = view.indexBelow(index)) {
      const QRect rect = view.visualRect(index);
      QVERIFY(rect.isValid());
      if (bottom >= 0) {
        QCOMPARE(rect.top(), bottom + 1);
      }
      QCOMPARE(view.indexAt(rect.center()), index);
      bottom = rect.bottom();
      visiblePaths.append(index.data(NotebookNodeModel::PathRole).toString());
    }
    QCOMPARE(visiblePaths,
             QStringList({"before-other", "renamed", "renamed/lazy", "renamed/lazy/later.md",
                          "renamed/nested", "renamed/nested/grandchild",
                          "renamed/nested/grandchild/renamed.md", "renamed/root.md"}));
    QCOMPARE(proxy.mapToSource(view.currentIndex()), QModelIndex(note));
  }
}

void TestNotebookNodeModel::testFolderListingPreservesDisplayData() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());
  const QString nbId = m_service->createNotebook(
      tmpDir.filePath("nb"), R"({"name":"Listing display"})", NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());
  const auto closeNotebook = qScopeGuard([&]() { m_service->closeNotebook(nbId); });
  QVERIFY(!m_service->createFile(nbId, QString(), QStringLiteral("z.md")).isEmpty());
  QVERIFY(!m_service->createFolder(nbId, QString(), QStringLiteral("z-folder")).isEmpty());
  QVERIFY(!m_service->createFolder(nbId, QString(), QStringLiteral("a-folder")).isEmpty());
  QVERIFY(!m_service->createFile(nbId, QString(), QStringLiteral("a.md")).isEmpty());
  const QStringList tags{QStringLiteral("first"), QStringLiteral("second")};
  for (const QString &tag : tags) {
    QVERIFY(m_service->createTag(nbId, tag));
  }
  QVERIFY(m_service->updateFileTags(nbId, QStringLiteral("z.md"), tags));
  const QString metadata = QStringLiteral(R"({"backgroundColor":"#112233","borderColor":"#445566",)"
                                          R"("textColor":"#778899","unrelated":null})");
  QVERIFY(m_service->updateFileMetadata(nbId, QStringLiteral("z.md"), metadata));
  QVERIFY(m_service->updateFolderMetadata(nbId, QStringLiteral("z-folder"), metadata));
  const qint64 created = Q_INT64_C(1700000000123);
  const qint64 modified = Q_INT64_C(1700000000456);
  QVERIFY(m_service->updateNodeTimestamps(nbId, QStringLiteral("z.md"), created, modified));
  QVERIFY(m_service->updateNodeTimestamps(nbId, QStringLiteral("z-folder"), created, modified));

  NotebookNodeModel model(m_services);
  model.setNotebookId(nbId);
  model.fetchMore({});
  QCOMPARE(model.rowCount(), 4);
  const QStringList expected{QStringLiteral("z-folder"), QStringLiteral("a-folder"),
                             QStringLiteral("z.md"), QStringLiteral("a.md")};
  for (int row = 0; row < expected.size(); ++row) {
    const QModelIndex index = model.index(row, 0);
    const NodeInfo info = model.nodeInfoFromIndex(index);
    QCOMPARE(index.data().toString(), expected.at(row));
    QCOMPARE(info.name, expected.at(row));
    QCOMPARE(info.id.notebookId, nbId);
    QCOMPARE(info.id.relativePath, expected.at(row));
    QCOMPARE(info.isFolder, row < 2);
    QVERIFY(!info.isMissing);
    QVERIFY(!info.isExternal);
  }
  for (const int row : {0, 2}) {
    const NodeInfo info = model.nodeInfoFromIndex(model.index(row, 0));
    QCOMPARE(info.createdTimeUtc.toMSecsSinceEpoch(), created);
    QCOMPARE(info.modifiedTimeUtc.toMSecsSinceEpoch(), modified);
    QCOMPARE(info.backgroundColor, QStringLiteral("#112233"));
    QCOMPARE(info.borderColor, QStringLiteral("#445566"));
    QCOMPARE(info.textColor, QStringLiteral("#778899"));
  }
  QCOMPARE(model.nodeInfoFromIndex(model.index(2, 0)).tags, tags);
}

void TestNotebookNodeModel::testPrefetchChildrenUpdatesExistingProxyMapping() {
  QTemporaryDir tmpDir;
  QVERIFY(tmpDir.isValid());

  const QString configJson = R"({"name": "PrefetchProxyTest", "version": "1"})";
  const QString nbId =
      m_service->createNotebook(tmpDir.filePath("nb"), configJson, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  QVERIFY(!m_service->createFolder(nbId, QString(), QStringLiteral("Parent")).isEmpty());
  QVERIFY(
      !m_service->createFolder(nbId, QStringLiteral("Parent"), QStringLiteral("Sub1")).isEmpty());
  QVERIFY(!m_service->createFile(nbId, QStringLiteral("Parent/Sub1"), QStringLiteral("note0.md"))
               .isEmpty());
  QVERIFY(
      !m_service->createFolder(nbId, QStringLiteral("Parent"), QStringLiteral("Sub2")).isEmpty());
  QVERIFY(!m_service->createFile(nbId, QStringLiteral("Parent/Sub2"), QStringLiteral("note1.md"))
               .isEmpty());
  QVERIFY(!m_service->createFile(nbId, QStringLiteral("Parent/Sub2"), QStringLiteral("note2.md"))
               .isEmpty());

  NotebookNodeModel model(m_services);
  NotebookNodeProxyModel proxy;
  proxy.setSourceModel(&model);
  model.setNotebookId(nbId);

  // Fetch root; this also prefetches Parent so Sub1 and Sub2 are in cache but unfetched.
  model.fetchMore(QModelIndex());

  const QModelIndex sourceParent =
      model.indexFromNodeId(NodeIdentifier{nbId, QStringLiteral("Parent")});
  const QModelIndex sourceSub1 =
      model.indexFromNodeId(NodeIdentifier{nbId, QStringLiteral("Parent/Sub1")});
  const QModelIndex sourceSub2 =
      model.indexFromNodeId(NodeIdentifier{nbId, QStringLiteral("Parent/Sub2")});
  QVERIFY(sourceParent.isValid());
  QVERIFY(sourceSub1.isValid());
  QVERIFY(sourceSub2.isValid());

  const QModelIndex proxySub1 = proxy.mapFromSource(sourceSub1);
  const QModelIndex proxySub2 = proxy.mapFromSource(sourceSub2);
  QVERIFY(proxySub1.isValid());
  QVERIFY(proxySub2.isValid());

  // Precondition: Sub1 and Sub2 are not yet fetched.
  QVERIFY(proxy.canFetchMore(proxySub1));
  QVERIFY(proxy.canFetchMore(proxySub2));

  // Force QSortFilterProxyModel to materialize empty mappings for Sub1 and Sub2
  // before prefetchChildrenOfChildren populates them.
  QCOMPARE(proxy.rowCount(proxySub1), 0);
  QCOMPARE(proxy.rowCount(proxySub2), 0);

  model.prefetchChildrenOfChildren(sourceParent);

  // After prefetch, proxy must expose all children instead of retaining stale 0-row mappings.
  QVERIFY(!proxy.canFetchMore(proxySub1));
  QVERIFY(!proxy.canFetchMore(proxySub2));
  QCOMPARE(proxySub1.data(INodeListModel::ChildCountRole).toInt(), 1);
  QCOMPARE(proxySub2.data(INodeListModel::ChildCountRole).toInt(), 2);
  QVERIFY(proxy.hasChildren(proxySub1));
  QVERIFY(proxy.hasChildren(proxySub2));
  QCOMPARE(proxy.rowCount(proxySub1), 1);
  QCOMPARE(proxy.rowCount(proxySub2), 2);
  QCOMPARE(proxy.index(0, 0, proxySub1).data(Qt::DisplayRole).toString(),
           QStringLiteral("note0.md"));
}

} // namespace tests

QTEST_MAIN(tests::TestNotebookNodeModel)
#include "test_notebooknodemodel.moc"
