// Regression tests for explorer-level reloadNode expansion preservation.
//
// Validates the T1 (CombinedNodeExplorer) and T2 (TwoColumnsNodeExplorer)
// patches that capture the current tree expansion before calling the model's
// reloadNode and replay the captured expansion afterward — so the tree shape
// survives the model's begin/endRemoveRows wipe.
//
// All assertions read expansion state via the public INodeExplorer API
// (captureState().expandedFolders / applyState({...})) — no friend access,
// no production-source modification.

#include <QtTest>

#include <QApplication>
#include <QFile>
#include <QList>
#include <QScopedPointer>
#include <QString>

#include <core/configmgr2.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/notebookcoreservice.h>
#include <models/inodelistmodel.h>
#include <views/combinednodeexplorer.h>
#include <views/inodeexplorer.h>
#include <views/notebooknodeview.h>
#include <views/twocolumnsnodeexplorer.h>

#include <vxcore/vxcore.h>

#include "../helpers/temp_dir_fixture.h"

using namespace vnotex;

namespace tests {

class TestNodeExplorerReloadExpansion : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void init();
  void cleanup();

  void testCombinedSiblingExpansionPreserved();              // (a)
  void testCombinedDescendantExpansionPreserved();           // (b)
  void testCombinedZeroExpandedNoop();                       // (c)
  void testNewNoteAncestorExpandedAndSelected();             // (d)
  void testTwoColumnsFolderReloadPreservesExpansion();       // (e)
  void testTwoColumnsFileReloadLeavesFolderExpansionAlone(); // (f)
  void testExpansionSurvivesRowSortOrderChange();            // (g)
  void testImportedCollisionCanBeSelectedAfterReload_data();
  void testImportedCollisionCanBeSelectedAfterReload();
  void testCombinedDeleteRootNotePreservesExpansion();
  void testCombinedDeleteExpandedThreeLevelFolderPreservesSiblingAndDoesNotExpandCollapsed();
  void testCombinedDeleteBatchMultiParentPreservesExpansion();
  void testTwoColumnsDeleteRootNoteAndRootFolderPreservesExpansion();
  void testInvalidIdReloadPreservesExpansion();
  void testMissingNodePromptDuringReloadAndReplayPreservesExpansion();
  void testCombinedDeleteRootNotePreservesExpansionUnderCollapsedAncestor();
  void testReloadPreservesChildrenOfPrefetchedSubfolders();

private:
  // Build a NodeIdentifier for the current test notebook at @p_relPath.
  NodeIdentifier idFor(const QString &p_relPath) const;
  NodeIdentifier rootId() const { return idFor(QString()); }

  // Seed the current test notebook with the canonical fixture layout:
  //   A/, A/Achild/, A/Achild/note0.md, B/, B/note1.md, C/, C/note2.md
  void seedFixtureNotebook();

  VxCoreContextHandle m_ctx = nullptr;
  ConfigCoreService *m_configCore = nullptr;
  ConfigMgr2 *m_configMgr = nullptr;
  NotebookCoreService *m_notebookSvc = nullptr;
  ServiceLocator *m_services = nullptr;
  TempDirFixture *m_tempDir = nullptr;
  QString m_nbId;
};

void TestNodeExplorerReloadExpansion::initTestCase() {
  // CRITICAL: redirect vxcore to test-mode temp dirs BEFORE any context_create.
  vxcore_set_test_mode(1);
}

void TestNodeExplorerReloadExpansion::cleanupTestCase() {
  // All per-test resources are torn down in cleanup(); nothing class-wide here.
}

void TestNodeExplorerReloadExpansion::init() {
  m_tempDir = new TempDirFixture();
  QVERIFY(m_tempDir->isValid());

  // Fresh vxcore context per test so state never leaks between scenarios.
  const QString ctxConfig = QStringLiteral("{}");
  VxCoreError err = vxcore_context_create(ctxConfig.toUtf8().constData(), &m_ctx);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_ctx != nullptr);

  m_configCore = new ConfigCoreService(m_ctx);
  m_configMgr = new ConfigMgr2(m_configCore);
  // ConfigMgr2::init() loads MainConfig/SessionConfig (or falls back to defaults
  // when no on-disk config exists). Required so getWidgetConfig() works inside
  // the explorer's setupUI(); skipping it crashes that path.
  m_configMgr->init();

  m_notebookSvc = new NotebookCoreService(m_ctx);

  m_services = new ServiceLocator();
  m_services->registerService<ConfigCoreService>(m_configCore);
  m_services->registerService<ConfigMgr2>(m_configMgr);
  m_services->registerService<NotebookCoreService>(m_notebookSvc);
  // ThemeService is intentionally NOT registered: the delegate paint path is
  // never reached in headless tests (no explorer.show()), and the navigation
  // wrapper accepts a nullptr ThemeService without dereferencing it at
  // construction time.

  seedFixtureNotebook();
}

void TestNodeExplorerReloadExpansion::cleanup() {
  delete m_services;
  m_services = nullptr;

  delete m_notebookSvc;
  m_notebookSvc = nullptr;

  delete m_configMgr;
  m_configMgr = nullptr;

  delete m_configCore;
  m_configCore = nullptr;

  if (m_ctx) {
    vxcore_context_destroy(m_ctx);
    m_ctx = nullptr;
  }

  delete m_tempDir;
  m_tempDir = nullptr;

  m_nbId.clear();
}

NodeIdentifier TestNodeExplorerReloadExpansion::idFor(const QString &p_relPath) const {
  NodeIdentifier id;
  id.notebookId = m_nbId;
  id.relativePath = p_relPath;
  return id;
}

void TestNodeExplorerReloadExpansion::seedFixtureNotebook() {
  const QString nbPath = m_tempDir->filePath("nb");
  // NotebookCoreService::createNotebook rejects empty/invalid config JSON,
  // so we always pass a minimal valid object.
  const QString cfg = QStringLiteral(R"({"name":"reload_test","version":"1"})");
  m_nbId = m_notebookSvc->createNotebook(nbPath, cfg, NotebookType::Bundled);
  QVERIFY(!m_nbId.isEmpty());

  // Canonical fixture: 3 top-level folders, one nested folder under A, and one
  // file per leaf folder. This shape exercises sibling expansion (A/B/C),
  // descendant expansion (A → A/Achild), and sort-order changes (a folder
  // "0_new" prepended in scenario g).
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QString(), QStringLiteral("A")).isEmpty());
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QStringLiteral("A"), QStringLiteral("Achild"))
               .isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QStringLiteral("A/Achild"), QStringLiteral("note0.md"))
               .isEmpty());
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QString(), QStringLiteral("B")).isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QStringLiteral("B"), QStringLiteral("note1.md"))
               .isEmpty());
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QString(), QStringLiteral("C")).isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QStringLiteral("C"), QStringLiteral("note2.md"))
               .isEmpty());
}

// (a) Combined: sibling folders A and B expanded → reloadNode(root) → both still expanded.
void TestNodeExplorerReloadExpansion::testCombinedSiblingExpansionPreserved() {
  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B"))};
  explorer.applyState(pre);

  const auto seeded = explorer.captureState().expandedFolders;
  QVERIFY(seeded.contains(idFor(QStringLiteral("A"))));
  QVERIFY(seeded.contains(idFor(QStringLiteral("B"))));

  // Reload the root — without the T1 patch this collapses every top-level folder.
  explorer.reloadNode(rootId());

  const auto post = explorer.captureState().expandedFolders;
  QVERIFY2(post.contains(idFor(QStringLiteral("A"))),
           "A should remain expanded after reloadNode(root)");
  QVERIFY2(post.contains(idFor(QStringLiteral("B"))),
           "B should remain expanded after reloadNode(root)");
}

// (b) Combined: A and A/Achild both expanded → reloadNode(A) → descendant expansion preserved.
void TestNodeExplorerReloadExpansion::testCombinedDescendantExpansionPreserved() {
  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  // Parent must appear before child so replayExpandedFolders can fetchMore
  // ancestors before trying to expand descendants.
  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("A/Achild"))};
  explorer.applyState(pre);

  const auto seeded = explorer.captureState().expandedFolders;
  QVERIFY(seeded.contains(idFor(QStringLiteral("A"))));
  QVERIFY(seeded.contains(idFor(QStringLiteral("A/Achild"))));

  explorer.reloadNode(idFor(QStringLiteral("A")));

  const auto post = explorer.captureState().expandedFolders;
  QVERIFY2(post.contains(idFor(QStringLiteral("A"))),
           "A should remain expanded after reloadNode(A)");
  QVERIFY2(post.contains(idFor(QStringLiteral("A/Achild"))),
           "A/Achild should remain expanded after reloadNode(A)");
}

// (c) Combined: nothing expanded → reloadNode(root) is a safe no-op (no crash, no spurious expand).
void TestNodeExplorerReloadExpansion::testCombinedZeroExpandedNoop() {
  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  QVERIFY(explorer.captureState().expandedFolders.isEmpty());

  explorer.reloadNode(rootId());

  QVERIFY2(explorer.captureState().expandedFolders.isEmpty(),
           "reloadNode(root) on an unexpanded tree must not spuriously expand anything");
}

// (d) Combined: A & B expanded; insert a new note under C; reloadNode(C) +
//     expandToNode(newNote) → original expansions kept AND C now expanded AND new note selected.
void TestNodeExplorerReloadExpansion::testNewNoteAncestorExpandedAndSelected() {
  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B"))};
  explorer.applyState(pre);

  // Create the new note before reload so the reload picks up the new row.
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QStringLiteral("C"), QStringLiteral("newNote.md"))
               .isEmpty());
  const NodeIdentifier newNoteId = idFor(QStringLiteral("C/newNote.md"));

  explorer.reloadNode(idFor(QStringLiteral("C")));
  // expandToNode walks ancestors of newNoteId — that's the C folder.
  explorer.expandToNode(newNoteId);
  explorer.selectNode(newNoteId);

  const auto state = explorer.captureState();
  QVERIFY2(state.expandedFolders.contains(idFor(QStringLiteral("A"))),
           "A expansion (set BEFORE reload) must survive reloadNode(C)");
  QVERIFY2(state.expandedFolders.contains(idFor(QStringLiteral("B"))),
           "B expansion (set BEFORE reload) must survive reloadNode(C)");
  QVERIFY2(state.expandedFolders.contains(idFor(QStringLiteral("C"))),
           "C should be expanded after expandToNode(newNoteId)");
  QCOMPARE(state.currentNodeId, newNoteId);
}

// (e) TwoColumns: A & B expanded in the left (folder) panel → reloadNode(root, isFolder=true)
//     → folder-panel expansion preserved by the T2 patch.
void TestNodeExplorerReloadExpansion::testTwoColumnsFolderReloadPreservesExpansion() {
  TwoColumnsNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B"))};
  explorer.applyState(pre);

  const auto seeded = explorer.captureState().expandedFolders;
  QVERIFY(seeded.contains(idFor(QStringLiteral("A"))));
  QVERIFY(seeded.contains(idFor(QStringLiteral("B"))));

  // Use the explicit two-arg overload so we exercise the patched code path
  // (single-arg overload would also work — it delegates to the two-arg form).
  explorer.reloadNode(rootId(), /*p_isFolder=*/true);

  const auto post = explorer.captureState().expandedFolders;
  QVERIFY2(post.contains(idFor(QStringLiteral("A"))),
           "A folder expansion should survive TwoColumns reloadNode(root, true)");
  QVERIFY2(post.contains(idFor(QStringLiteral("B"))),
           "B folder expansion should survive TwoColumns reloadNode(root, true)");
}

// (f) TwoColumns: A & B expanded; reloadNode(B/note1.md, isFolder=false) → folder-panel
//     expansion is byte-identical (file-panel reload must NOT touch folder expansion).
void TestNodeExplorerReloadExpansion::testTwoColumnsFileReloadLeavesFolderExpansionAlone() {
  TwoColumnsNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B"))};
  pre.displayRootId = idFor(QStringLiteral("B"));
  pre.currentNodeId = idFor(QStringLiteral("B/note1.md"));
  explorer.applyState(pre);

  const auto before = explorer.captureState().expandedFolders;
  QVERIFY(before.contains(idFor(QStringLiteral("A"))));
  QVERIFY(before.contains(idFor(QStringLiteral("B"))));

  // File-panel reload — T2 patch deliberately does NOT capture/replay folder
  // expansion in this branch (no model reload there), so the existing folder
  // expansion is untouched by the call.
  explorer.reloadNode(idFor(QStringLiteral("B/note1.md")), /*p_isFolder=*/false);

  const auto after = explorer.captureState().expandedFolders;
  // Byte-identical comparison: BFS order from NotebookNodeView::getExpandedFolders
  // is stable when the tree shape is unchanged.
  QCOMPARE(after, before);
}

// (g) Combined: A, B, C expanded; insert a new folder "0_new" that sort-orders BEFORE A;
//     reloadNode(root) → expansion is keyed by NodeIdentifier, so a row-order shift
//     does NOT lose any expansion entry.
void TestNodeExplorerReloadExpansion::testExpansionSurvivesRowSortOrderChange() {
  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("C"))};
  explorer.applyState(pre);

  // Insert a new folder that sorts BEFORE A under default alpha order.
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QString(), QStringLiteral("0_new")).isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QStringLiteral("0_new"), QStringLiteral("z.md"))
               .isEmpty());

  explorer.reloadNode(rootId());

  const auto post = explorer.captureState().expandedFolders;
  QVERIFY2(post.contains(idFor(QStringLiteral("A"))),
           "A expansion must survive insertion of a sibling that re-orders the row layout");
  QVERIFY2(post.contains(idFor(QStringLiteral("B"))),
           "B expansion must survive insertion of a sibling that re-orders the row layout");
  QVERIFY2(post.contains(idFor(QStringLiteral("C"))),
           "C expansion must survive insertion of a sibling that re-orders the row layout");
}

void TestNodeExplorerReloadExpansion::testImportedCollisionCanBeSelectedAfterReload_data() {
  QTest::addColumn<bool>("twoColumns");
  QTest::addColumn<QString>("folderPath");
  QTest::newRow("combined-root") << false << QString();
  QTest::newRow("combined-subfolder") << false << QStringLiteral("B");
  QTest::newRow("two-columns-root") << true << QString();
  QTest::newRow("two-columns-subfolder") << true << QStringLiteral("B");
}

void TestNodeExplorerReloadExpansion::testImportedCollisionCanBeSelectedAfterReload() {
  QFETCH(bool, twoColumns);
  QFETCH(QString, folderPath);
  if (folderPath.isEmpty()) {
    QVERIFY(!m_notebookSvc->createFile(m_nbId, folderPath, QStringLiteral("note1.md")).isEmpty());
  }
  const auto existingId =
      idFor(folderPath.isEmpty() ? QStringLiteral("note1.md") : folderPath + "/note1.md");
  QScopedPointer<INodeExplorer> explorer;
  if (twoColumns) {
    explorer.reset(new TwoColumnsNodeExplorer(*m_services));
  } else {
    explorer.reset(new CombinedNodeExplorer(*m_services));
  }
  explorer->setNotebookId(m_nbId);
  explorer->setExternalNodesVisible(true);
  explorer->selectNode(existingId);
  QCOMPARE(explorer->currentNodeId(), existingId);

  QFile source(m_tempDir->filePath("note1.md"));
  QVERIFY(source.open(QIODevice::WriteOnly));
  const QByteArray content("# Imported note\n");
  QCOMPARE(source.write(content), qint64(content.size()));
  source.close();
  const QString importedUuid = m_notebookSvc->importFile(m_nbId, folderPath, source.fileName());
  QVERIFY(!importedUuid.isEmpty());
  const QString importedPath = m_notebookSvc->getNodePathById(m_nbId, importedUuid);
  QVERIFY(!importedPath.isEmpty());
  const auto importedId = idFor(importedPath);
  QVERIFY(importedId != existingId);

  explorer->reloadNode(idFor(folderPath));
  explorer->expandToNode(importedId);
  explorer->selectNode(importedId);
  explorer->scrollToNode(importedId);
  QCOMPARE(explorer->currentNodeId(), importedId);
  QVERIFY(!explorer->getNodeInfo(importedId).isExternal);
  QCOMPARE(m_notebookSvc->getFileInfo(m_nbId, importedPath)["id"].toString(), importedUuid);
  QFile imported(m_notebookSvc->buildAbsolutePath(m_nbId, importedPath));
  QVERIFY(imported.open(QIODevice::ReadOnly));
  QCOMPARE(imported.readAll(), content);
}

void TestNodeExplorerReloadExpansion::testCombinedDeleteRootNotePreservesExpansion() {
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QStringLiteral("A/Achild"), QStringLiteral("Deep"))
               .isEmpty());
  QVERIFY(
      !m_notebookSvc->createFile(m_nbId, QStringLiteral("A/Achild/Deep"), QStringLiteral("d.md"))
           .isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("root_note.md")).isEmpty());

  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("A/Achild")), idFor(QStringLiteral("A/Achild/Deep"))};
  explorer.applyState(pre);

  const auto expected = explorer.captureState().expandedFolders;
  QCOMPARE(expected.size(), 4);
  QVERIFY(!expected.contains(idFor(QStringLiteral("C"))));

  explorer.handleDeleteConfirmed({idFor(QStringLiteral("root_note.md"))}, false);

  const auto post = explorer.captureState().expandedFolders;
  QCOMPARE(post, expected);
  QVERIFY(!explorer.getNodeInfo(idFor(QStringLiteral("root_note.md"))).isValid());
}

void TestNodeExplorerReloadExpansion::
    testCombinedDeleteExpandedThreeLevelFolderPreservesSiblingAndDoesNotExpandCollapsed() {
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QStringLiteral("A/Achild"), QStringLiteral("Deep"))
               .isEmpty());
  QVERIFY(
      !m_notebookSvc->createFile(m_nbId, QStringLiteral("A/Achild/Deep"), QStringLiteral("d.md"))
           .isEmpty());

  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  // Expand 3 levels under A and sibling B; leave sibling C collapsed.
  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("A/Achild")), idFor(QStringLiteral("A/Achild/Deep"))};
  explorer.applyState(pre);

  explorer.handleDeleteConfirmed({idFor(QStringLiteral("A"))}, false);

  const auto post = explorer.captureState().expandedFolders;
  const QList<NodeIdentifier> expected = {idFor(QStringLiteral("B"))};
  QCOMPARE(post, expected);
}

void TestNodeExplorerReloadExpansion::testCombinedDeleteBatchMultiParentPreservesExpansion() {
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("root_note.md")).isEmpty());

  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("A/Achild"))};
  explorer.applyState(pre);

  const auto expected = explorer.captureState().expandedFolders;
  QCOMPARE(expected.size(), 3);

  explorer.handleDeleteConfirmed(
      {idFor(QStringLiteral("root_note.md")), idFor(QStringLiteral("B/note1.md"))}, false);

  QCOMPARE(explorer.captureState().expandedFolders, expected);
  QVERIFY(!explorer.getNodeInfo(idFor(QStringLiteral("root_note.md"))).isValid());
  QVERIFY(!explorer.getNodeInfo(idFor(QStringLiteral("B/note1.md"))).isValid());
}

void TestNodeExplorerReloadExpansion::
    testTwoColumnsDeleteRootNoteAndRootFolderPreservesExpansion() {
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("root_note.md")).isEmpty());

  TwoColumnsNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("A/Achild"))};
  pre.displayRootId = rootId();
  explorer.applyState(pre);

  const auto beforeNoteDelete = explorer.captureState().expandedFolders;
  QCOMPARE(beforeNoteDelete.size(), 3);

  explorer.handleDeleteConfirmed({idFor(QStringLiteral("root_note.md"))}, false);
  QCOMPARE(explorer.captureState().expandedFolders, beforeNoteDelete);

  explorer.handleDeleteConfirmed({idFor(QStringLiteral("A"))}, false);
  const QList<NodeIdentifier> expectedAfterFolderDelete = {idFor(QStringLiteral("B"))};
  QCOMPARE(explorer.captureState().expandedFolders, expectedAfterFolderDelete);
}

void TestNodeExplorerReloadExpansion::testInvalidIdReloadPreservesExpansion() {
  {
    CombinedNodeExplorer explorer(*m_services);
    explorer.setNotebookId(m_nbId);

    NodeExplorerState pre;
    pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                           idFor(QStringLiteral("A/Achild"))};
    explorer.applyState(pre);
    const auto expected = explorer.captureState().expandedFolders;
    QCOMPARE(expected.size(), 3);

    explorer.reloadNode(NodeIdentifier());
    QCOMPARE(explorer.captureState().expandedFolders, expected);
  }
  {
    TwoColumnsNodeExplorer explorer(*m_services);
    explorer.setNotebookId(m_nbId);

    NodeExplorerState pre;
    pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                           idFor(QStringLiteral("A/Achild"))};
    explorer.applyState(pre);
    const auto expected = explorer.captureState().expandedFolders;
    QCOMPARE(expected.size(), 3);

    explorer.reloadNode(NodeIdentifier(), /*p_isFolder=*/true);
    QCOMPARE(explorer.captureState().expandedFolders, expected);
  }
}

void TestNodeExplorerReloadExpansion::
    testMissingNodePromptDuringReloadAndReplayPreservesExpansion() {
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("root_note.md")).isEmpty());
  QVERIFY(
      !m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("phantom_root.md")).isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QStringLiteral("B"), QStringLiteral("note_b2.md"))
               .isEmpty());

  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("A/Achild"))};
  explorer.applyState(pre);

  const auto expected = explorer.captureState().expandedFolders;
  QCOMPARE(expected.size(), 3);

  int promptCount = 0;
  QList<NodeIdentifier> expandedWhenPrompted;
  connect(&explorer, &INodeExplorer::missingNodeRemovalRequested, this,
          [&](const QList<NodeIdentifier> &p_missingIds) {
            ++promptCount;
            expandedWhenPrompted = explorer.captureState().expandedFolders;
            explorer.handleMissingRemovalConfirmed(p_missingIds);
          });

  // 1. Missing indexed file in root: deleting root_note.md reloads root, which
  // restores expansion before missingNodeRemovalRequested fires, and confirming
  // removal re-enters reloadNode(root) while keeping all surviving expansion.
  const QString phantomRootAbs =
      m_notebookSvc->buildAbsolutePath(m_nbId, QStringLiteral("phantom_root.md"));
  QVERIFY(QFile::remove(phantomRootAbs));

  explorer.handleDeleteConfirmed({idFor(QStringLiteral("root_note.md"))}, false);

  QCOMPARE(promptCount, 1);
  QCOMPARE(expandedWhenPrompted, expected);
  QCOMPARE(explorer.captureState().expandedFolders, expected);
  QVERIFY(!explorer.getNodeInfo(idFor(QStringLiteral("phantom_root.md"))).isValid());

  // 2. Missing indexed file in subfolder B: deleting B/note_b2.md reloads B,
  // prompts for B/note1.md with full expansion intact, and keeps expansion
  // after handleMissingRemovalConfirmed reloads B.
  const QString note1Abs = m_notebookSvc->buildAbsolutePath(m_nbId, QStringLiteral("B/note1.md"));
  QVERIFY(QFile::remove(note1Abs));

  promptCount = 0;
  expandedWhenPrompted.clear();
  explorer.handleDeleteConfirmed({idFor(QStringLiteral("B/note_b2.md"))}, false);

  QCOMPARE(promptCount, 1);
  QCOMPARE(expandedWhenPrompted, expected);
  QCOMPARE(explorer.captureState().expandedFolders, expected);
  QVERIFY(!explorer.getNodeInfo(idFor(QStringLiteral("B/note1.md"))).isValid());

  // 3. Invalid-ID reload (full model reset) with missing root file:
  // replay-time fetchMore(root) must defer missingNodesDetected until
  // expansion is restored, and confirming removal must keep expansion intact.
  QVERIFY(
      !m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("phantom_root2.md")).isEmpty());
  explorer.reloadNode(rootId());
  const QString phantomRoot2Abs =
      m_notebookSvc->buildAbsolutePath(m_nbId, QStringLiteral("phantom_root2.md"));
  QVERIFY(QFile::remove(phantomRoot2Abs));

  promptCount = 0;
  expandedWhenPrompted.clear();
  explorer.reloadNode(NodeIdentifier());

  QCOMPARE(promptCount, 1);
  QCOMPARE(expandedWhenPrompted, expected);
  QCOMPARE(explorer.captureState().expandedFolders, expected);
  QVERIFY(!explorer.getNodeInfo(idFor(QStringLiteral("phantom_root2.md"))).isValid());
}

void TestNodeExplorerReloadExpansion::
    testCombinedDeleteRootNotePreservesExpansionUnderCollapsedAncestor() {
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QStringLiteral("A/Achild"), QStringLiteral("Deep"))
               .isEmpty());
  QVERIFY(
      !m_notebookSvc->createFile(m_nbId, QStringLiteral("A/Achild/Deep"), QStringLiteral("d.md"))
           .isEmpty());
  QVERIFY(!m_notebookSvc->createFile(m_nbId, QString(), QStringLiteral("root_note.md")).isEmpty());

  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  NodeExplorerState pre;
  pre.expandedFolders = {idFor(QStringLiteral("A")), idFor(QStringLiteral("B")),
                         idFor(QStringLiteral("A/Achild")), idFor(QStringLiteral("A/Achild/Deep"))};
  explorer.applyState(pre);

  auto *view = explorer.findChild<NotebookNodeView *>();
  QVERIFY(view != nullptr);

  // Collapse A while leaving A/Achild and A/Achild/Deep expanded underneath.
  auto findIndexByName = [&](const QString &p_name) {
    auto *m = view->model();
    for (int row = 0; row < m->rowCount(); ++row) {
      QModelIndex idx = m->index(row, 0);
      if (idx.data(Qt::DisplayRole).toString() == p_name) {
        return idx;
      }
    }
    return QModelIndex();
  };
  QModelIndex idxA = findIndexByName(QStringLiteral("A"));
  QVERIFY(idxA.isValid());
  view->collapse(idxA);

  const QList<NodeIdentifier> visibleBefore = {idFor(QStringLiteral("B"))};
  QCOMPARE(explorer.captureState().expandedFolders, visibleBefore);

  // Delete root note: A must remain collapsed, B remains expanded.
  explorer.handleDeleteConfirmed({idFor(QStringLiteral("root_note.md"))}, false);
  QCOMPARE(explorer.captureState().expandedFolders, visibleBefore);

  // Re-expanding A must reveal A/Achild and A/Achild/Deep still expanded.
  idxA = findIndexByName(QStringLiteral("A"));
  QVERIFY(idxA.isValid());
  view->expand(idxA);

  const QList<NodeIdentifier> expectedAfterReopen = {
      idFor(QStringLiteral("A")), idFor(QStringLiteral("B")), idFor(QStringLiteral("A/Achild")),
      idFor(QStringLiteral("A/Achild/Deep"))};
  QCOMPARE(explorer.captureState().expandedFolders, expectedAfterReopen);
}

void TestNodeExplorerReloadExpansion::testReloadPreservesChildrenOfPrefetchedSubfolders() {
  // Reproduce: Project -> vnote -> {wiki (1), releases (2)}, sibling Daily -> todo.md.
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QString(), QStringLiteral("Project")).isEmpty());
  QVERIFY(!m_notebookSvc->createFolder(m_nbId, QStringLiteral("Project"), QStringLiteral("vnote"))
               .isEmpty());
  QVERIFY(
      !m_notebookSvc->createFolder(m_nbId, QStringLiteral("Project/vnote"), QStringLiteral("wiki"))
           .isEmpty());
  QVERIFY(!m_notebookSvc
               ->createFile(m_nbId, QStringLiteral("Project/vnote/wiki"), QStringLiteral("doc.md"))
               .isEmpty());
  QVERIFY(!m_notebookSvc
               ->createFolder(m_nbId, QStringLiteral("Project/vnote"), QStringLiteral("releases"))
               .isEmpty());
  QVERIFY(
      !m_notebookSvc
           ->createFile(m_nbId, QStringLiteral("Project/vnote/releases"), QStringLiteral("r1.md"))
           .isEmpty());
  QVERIFY(
      !m_notebookSvc
           ->createFile(m_nbId, QStringLiteral("Project/vnote/releases"), QStringLiteral("r2.md"))
           .isEmpty());

  CombinedNodeExplorer explorer(*m_services);
  explorer.setNotebookId(m_nbId);

  auto *view = explorer.findChild<NotebookNodeView *>();
  QVERIFY(view != nullptr);
  auto *model = view->model();
  QVERIFY(model != nullptr);
  if (model->canFetchMore(QModelIndex())) {
    model->fetchMore(QModelIndex());
  }

  auto findChildByName = [model](const QModelIndex &p_parent, const QString &p_name) {
    for (int row = 0; row < model->rowCount(p_parent); ++row) {
      const QModelIndex idx = model->index(row, 0, p_parent);
      if (idx.data(Qt::DisplayRole).toString() == p_name) {
        return idx;
      }
    }
    return QModelIndex();
  };

  // Expand Project so onItemExpanded prefetches vnote's children (wiki, releases),
  // leaving wiki and releases themselves unfetched.
  const QModelIndex idxProject = findChildByName(QModelIndex(), QStringLiteral("Project"));
  QVERIFY(idxProject.isValid());
  view->expand(idxProject);

  const QModelIndex idxVnote = findChildByName(idxProject, QStringLiteral("vnote"));
  QVERIFY(idxVnote.isValid());
  const QModelIndex idxWikiBefore = findChildByName(idxVnote, QStringLiteral("wiki"));
  const QModelIndex idxReleasesBefore = findChildByName(idxVnote, QStringLiteral("releases"));
  QVERIFY(idxWikiBefore.isValid());
  QVERIFY(idxReleasesBefore.isValid());
  QVERIFY(model->canFetchMore(idxWikiBefore));
  QVERIFY(model->canFetchMore(idxReleasesBefore));

  // Reload an unrelated sibling folder (triggers captureLoadedExpandedFolders).
  explorer.reloadNode(idFor(QStringLiteral("B")));

  // Expand vnote (triggers onItemExpanded -> prefetchChildrenOfChildren(vnote)).
  const QModelIndex idxProjectAfter = findChildByName(QModelIndex(), QStringLiteral("Project"));
  const QModelIndex idxVnoteAfter = findChildByName(idxProjectAfter, QStringLiteral("vnote"));
  QVERIFY(idxVnoteAfter.isValid());
  view->expand(idxVnoteAfter);

  const QModelIndex idxWiki = findChildByName(idxVnoteAfter, QStringLiteral("wiki"));
  const QModelIndex idxReleases = findChildByName(idxVnoteAfter, QStringLiteral("releases"));
  QVERIFY(idxWiki.isValid());
  QVERIFY(idxReleases.isValid());

  QCOMPARE(idxWiki.data(INodeListModel::ChildCountRole).toInt(), 1);
  QCOMPARE(idxReleases.data(INodeListModel::ChildCountRole).toInt(), 2);
  QVERIFY(model->hasChildren(idxWiki));
  QVERIFY(model->hasChildren(idxReleases));
  QCOMPARE(model->rowCount(idxWiki), 1);
  QCOMPARE(model->rowCount(idxReleases), 2);

  view->expand(idxWiki);
  view->expand(idxReleases);
  QVERIFY(view->isExpanded(idxWiki));
  QVERIFY(view->isExpanded(idxReleases));
}

} // namespace tests

QTEST_MAIN(tests::TestNodeExplorerReloadExpansion)
#include "test_node_explorer_reload_expansion.moc"
