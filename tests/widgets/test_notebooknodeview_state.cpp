// Tests for NotebookNodeView::getExpandedFolders() and replayExpandedFolders().
// We compile notebooknodeview.cpp directly and stub NotebookNodeController
// to satisfy linker references from event handlers we don't exercise.

#include <QtTest>

#include <QStandardItemModel>

#include <views/notebooknodeview.h>

#include <core/services/notebookcoreservice.h>
#include <models/notebooknodemodel.h>
#include <vxcore/vxcore.h>

#include "../helpers/temp_dir_fixture.h"

// --- NotebookNodeController stubs (satisfy linker for notebooknodeview.cpp) ---
// The view's event handlers reference controller methods, but our tests never
// trigger those code paths. Provide minimal stubs so the linker is happy.

#include <controllers/notebooknodecontroller.h>
#include <core/servicelocator.h>

namespace vnotex {

namespace {
bool g_singleClickActivationEnabled = false;
int g_openNodeCallCount = 0;
NodeIdentifier g_lastOpenedNode;
bool g_lastAlwaysNewWindow = false;
bool g_lastFocus = true;
} // namespace

NotebookNodeController::NotebookNodeController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}
NotebookNodeController::~NotebookNodeController() = default;

void NotebookNodeController::setModel(INodeListModel *) {}
INodeListModel *NotebookNodeController::model() const { return nullptr; }
void NotebookNodeController::setView(NotebookNodeView *) {}
NotebookNodeView *NotebookNodeController::view() const { return nullptr; }
QMenu *NotebookNodeController::createContextMenu(const NodeIdentifier &, QWidget *) {
  return nullptr;
}
QMenu *NotebookNodeController::createExternalNodeContextMenu(const NodeIdentifier &, QWidget *) {
  return nullptr;
}
void NotebookNodeController::newNote(const NodeIdentifier &) {}
void NotebookNodeController::newFolder(const NodeIdentifier &) {}
void NotebookNodeController::openNode(const NodeIdentifier &p_nodeId, bool p_alwaysNewWindow,
                                      bool p_focus) {
  ++g_openNodeCallCount;
  g_lastOpenedNode = p_nodeId;
  g_lastAlwaysNewWindow = p_alwaysNewWindow;
  g_lastFocus = p_focus;
}
void NotebookNodeController::openNodeWithDefaultApp(const NodeIdentifier &) {}
void NotebookNodeController::deleteNodes(const QList<NodeIdentifier> &) {}
void NotebookNodeController::removeNodesFromNotebook(const QList<NodeIdentifier> &) {}
void NotebookNodeController::copyNodes(const QList<NodeIdentifier> &) {}
void NotebookNodeController::cutNodes(const QList<NodeIdentifier> &) {}
void NotebookNodeController::pasteNodes(const NodeIdentifier &) {}
void NotebookNodeController::duplicateNode(const NodeIdentifier &) {}
void NotebookNodeController::renameNode(const NodeIdentifier &) {}
void NotebookNodeController::moveNodes(const QList<NodeIdentifier> &, const NodeIdentifier &) {}
void NotebookNodeController::exportNode(const NodeIdentifier &) {}
void NotebookNodeController::importExternalNode(const NodeIdentifier &) {}
void NotebookNodeController::showNodeProperties(const NodeIdentifier &) {}
void NotebookNodeController::copyNodePath(const NodeIdentifier &) {}
void NotebookNodeController::locateNodeInFileManager(const NodeIdentifier &) {}
void NotebookNodeController::sortNodes(const NodeIdentifier &, const NodeIdentifier &) {}
void NotebookNodeController::reloadNode(const NodeIdentifier &) {}
void NotebookNodeController::reorderNodes(const NodeIdentifier &, const QList<NodeIdentifier> &,
                                          const QList<NodeIdentifier> &) {
  // Stub for test linkage — not exercised by this test.
}
void NotebookNodeController::reloadAll() {}
void NotebookNodeController::pinNodeToQuickAccess(const NodeIdentifier &) {}
void NotebookNodeController::manageNodeTags(const NodeIdentifier &) {}
bool NotebookNodeController::canPaste() const { return false; }
void NotebookNodeController::shareClipboardWith(NotebookNodeController *) {}
bool NotebookNodeController::isSingleClickActivationEnabled() const {
  return g_singleClickActivationEnabled;
}
// Read-only gating helpers (read-only feature) — writable in tests.
bool NotebookNodeController::isNotebookReadOnly(const QString &) const { return false; }
bool NotebookNodeController::isSelectionReadOnly(const QList<NodeIdentifier> &) const {
  return false;
}
void NotebookNodeController::setSelectedNodesCallback(SelectedNodesCallback) {}
void NotebookNodeController::handleNewNoteResult(const NodeIdentifier &, const NodeIdentifier &) {}
void NotebookNodeController::handleNewFolderResult(const NodeIdentifier &, const NodeIdentifier &) {
}
void NotebookNodeController::handleRenameResult(const NodeIdentifier &, const QString &) {}
bool NotebookNodeController::handleTagDeltaResult(const NodeIdentifier &, const QSet<QString> &,
                                                  const QSet<QString> &) {
  return true;
}
void NotebookNodeController::handleDeleteConfirmed(const QList<NodeIdentifier> &, bool) {}
void NotebookNodeController::handleRemoveConfirmed(const QList<NodeIdentifier> &) {}
void NotebookNodeController::handleImportFiles(const NodeIdentifier &, const QStringList &) {}
void NotebookNodeController::handleImportFolder(const NodeIdentifier &, const QString &) {}
NodeIdentifier NotebookNodeController::getParentFolder(const NodeIdentifier &) const {
  return NodeIdentifier();
}

} // namespace vnotex

// --- End stubs ---

using namespace vnotex;

namespace tests {

class TestNotebookNodeViewState : public QObject {
  Q_OBJECT

private slots:
  void testGetExpandedFolders_noModel();
  void testGetExpandedFolders_emptyModel();
  void testReplayExpandedFolders_noModel();
  void testReplayExpandedFolders_emptyList();
  void testReplayExpandedFolders_staleIds();
  void testSingleClickActivation_folderExpandCollapse();
  void testSingleClickActivation_branchIndicatorTogglesOnce();
  void testSingleClickActivation_modifiersDoNotToggleFolder();
  void testSingleClickActivation_disabledDoesNotToggleFolder();
  void testSingleClickActivation_fileOpensNode();
  void testKeyboardActivation_shiftEnterOpensWithoutFocus();
};

void TestNotebookNodeViewState::testGetExpandedFolders_noModel() {
  // View with no model set — getExpandedFolders returns empty immediately.
  NotebookNodeView view;
  QVERIFY(view.model() == nullptr);

  QList<NodeIdentifier> folders = view.getExpandedFolders();
  QVERIFY(folders.isEmpty());
}

void TestNotebookNodeViewState::testGetExpandedFolders_emptyModel() {
  // View with a model but no items — getExpandedFolders returns empty.
  NotebookNodeView view;
  QStandardItemModel model;
  view.setModel(&model);

  QList<NodeIdentifier> folders = view.getExpandedFolders();
  QVERIFY(folders.isEmpty());
}

void TestNotebookNodeViewState::testReplayExpandedFolders_noModel() {
  // No model — replayExpandedFolders returns immediately without crash.
  NotebookNodeView view;
  QVERIFY(view.model() == nullptr);

  NodeIdentifier staleId;
  staleId.notebookId = QStringLiteral("nb-999");
  staleId.relativePath = QStringLiteral("gone/folder");

  // Should not crash.
  view.replayExpandedFolders({staleId});
}

void TestNotebookNodeViewState::testReplayExpandedFolders_emptyList() {
  // Model set but empty folder list — no-op.
  NotebookNodeView view;
  QStandardItemModel model;
  view.setModel(&model);

  view.replayExpandedFolders({});
  // No crash, no expanded items.
  QVERIFY(view.getExpandedFolders().isEmpty());
}

void TestNotebookNodeViewState::testReplayExpandedFolders_staleIds() {
  // Model set with some items, but replay with IDs that don't match any node.
  // indexFromNodeId will fail qobject_cast to NotebookNodeModel → returns invalid index → skips.
  NotebookNodeView view;
  QStandardItemModel model;

  // Add a dummy item so the model isn't empty.
  auto *item = new QStandardItem(QStringLiteral("folder1"));
  model.appendRow(item);
  view.setModel(&model);

  NodeIdentifier staleId;
  staleId.notebookId = QStringLiteral("nb-999");
  staleId.relativePath = QStringLiteral("nonexistent/folder");

  // Should skip gracefully — no crash, no expansion.
  view.replayExpandedFolders({staleId});

  // The dummy item should NOT be expanded (stale ID doesn't match).
  QVERIFY(!view.isExpanded(model.index(0, 0)));
  QVERIFY(view.getExpandedFolders().isEmpty());
}

namespace {

struct NotebookFixture {
  TempDirFixture tempDir;
  VxCoreContextHandle ctx = nullptr;
  NotebookCoreService *notebookSvc = nullptr;
  ServiceLocator services;
  QString notebookId;

  NotebookFixture() {
    vxcore_set_test_mode(1);
    const QString ctxConfig = QStringLiteral("{}");
    if (vxcore_context_create(ctxConfig.toUtf8().constData(), &ctx) != VXCORE_OK) {
      return;
    }
    notebookSvc = new NotebookCoreService(ctx);
    services.registerService<NotebookCoreService>(notebookSvc);

    const QString nbPath = tempDir.filePath(QStringLiteral("nb"));
    const QString nbConfig = QStringLiteral(R"({"name":"TestNB"})");
    notebookId = notebookSvc->createNotebook(nbPath, nbConfig, NotebookType::Bundled);
    if (!notebookId.isEmpty()) {
      notebookSvc->createFolder(notebookId, QString(), QStringLiteral("FolderA"));
      notebookSvc->createFile(notebookId, QStringLiteral("FolderA"), QStringLiteral("child.md"));
      notebookSvc->createFile(notebookId, QString(), QStringLiteral("root.md"));
    }
  }

  ~NotebookFixture() {
    delete notebookSvc;
    if (ctx) {
      vxcore_context_destroy(ctx);
    }
  }
};

} // namespace

void TestNotebookNodeViewState::testSingleClickActivation_folderExpandCollapse() {
  NotebookFixture fixture;
  QVERIFY(!fixture.notebookId.isEmpty());

  NotebookNodeModel model(fixture.services);
  model.setNotebookId(fixture.notebookId);

  NotebookNodeController controller(fixture.services);
  g_singleClickActivationEnabled = true;
  g_openNodeCallCount = 0;

  NotebookNodeView view;
  view.setAnimated(false);
  view.setModel(&model);
  view.setController(&controller);
  view.resize(300, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  NodeIdentifier folderId{fixture.notebookId, QStringLiteral("FolderA")};
  QModelIndex folderIdx = model.indexFromNodeId(folderId);
  QVERIFY(folderIdx.isValid());
  QVERIFY(!view.isExpanded(folderIdx));

  const QPoint itemCenter = view.visualRect(folderIdx).center();
  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, itemCenter);
  QVERIFY(view.isExpanded(folderIdx));
  QCOMPARE(g_openNodeCallCount, 0);

  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, itemCenter);
  QVERIFY(!view.isExpanded(folderIdx));
  QCOMPARE(g_openNodeCallCount, 0);
}

void TestNotebookNodeViewState::testSingleClickActivation_branchIndicatorTogglesOnce() {
  NotebookFixture fixture;
  QVERIFY(!fixture.notebookId.isEmpty());

  NotebookNodeModel model(fixture.services);
  model.setNotebookId(fixture.notebookId);

  NotebookNodeController controller(fixture.services);
  g_singleClickActivationEnabled = true;

  NotebookNodeView view;
  view.setAnimated(false);
  view.setModel(&model);
  view.setController(&controller);
  view.resize(300, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  NodeIdentifier folderId{fixture.notebookId, QStringLiteral("FolderA")};
  QModelIndex folderIdx = model.indexFromNodeId(folderId);
  QVERIFY(folderIdx.isValid());
  QVERIFY(!view.isExpanded(folderIdx));

  const QRect itemRect = view.visualRect(folderIdx);
  QVERIFY(itemRect.left() > 0);
  const QPoint branchCenter(itemRect.left() / 2, itemRect.center().y());

  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, branchCenter);
  QVERIFY(view.isExpanded(folderIdx));

  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, branchCenter);
  QVERIFY(!view.isExpanded(folderIdx));
}

void TestNotebookNodeViewState::testSingleClickActivation_modifiersDoNotToggleFolder() {
  NotebookFixture fixture;
  QVERIFY(!fixture.notebookId.isEmpty());

  NotebookNodeModel model(fixture.services);
  model.setNotebookId(fixture.notebookId);

  NotebookNodeController controller(fixture.services);
  g_singleClickActivationEnabled = true;

  NotebookNodeView view;
  view.setAnimated(false);
  view.setModel(&model);
  view.setController(&controller);
  view.resize(300, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  NodeIdentifier folderId{fixture.notebookId, QStringLiteral("FolderA")};
  QModelIndex folderIdx = model.indexFromNodeId(folderId);
  QVERIFY(folderIdx.isValid());
  QVERIFY(!view.isExpanded(folderIdx));

  const QPoint itemCenter = view.visualRect(folderIdx).center();
  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::ControlModifier, itemCenter);
  QVERIFY(!view.isExpanded(folderIdx));

  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::ShiftModifier, itemCenter);
  QVERIFY(!view.isExpanded(folderIdx));
}

void TestNotebookNodeViewState::testSingleClickActivation_disabledDoesNotToggleFolder() {
  NotebookFixture fixture;
  QVERIFY(!fixture.notebookId.isEmpty());

  NotebookNodeModel model(fixture.services);
  model.setNotebookId(fixture.notebookId);

  NotebookNodeController controller(fixture.services);
  g_singleClickActivationEnabled = false;

  NotebookNodeView view;
  view.setAnimated(false);
  view.setModel(&model);
  view.setController(&controller);
  view.resize(300, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  NodeIdentifier folderId{fixture.notebookId, QStringLiteral("FolderA")};
  QModelIndex folderIdx = model.indexFromNodeId(folderId);
  QVERIFY(folderIdx.isValid());
  QVERIFY(!view.isExpanded(folderIdx));

  const QPoint itemCenter = view.visualRect(folderIdx).center();
  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, itemCenter);
  QVERIFY(!view.isExpanded(folderIdx));
}

void TestNotebookNodeViewState::testSingleClickActivation_fileOpensNode() {
  NotebookFixture fixture;
  QVERIFY(!fixture.notebookId.isEmpty());

  NotebookNodeModel model(fixture.services);
  model.setNotebookId(fixture.notebookId);

  NotebookNodeController controller(fixture.services);
  g_singleClickActivationEnabled = true;
  g_openNodeCallCount = 0;
  g_lastOpenedNode = NodeIdentifier();

  NotebookNodeView view;
  view.setAnimated(false);
  view.setModel(&model);
  view.setController(&controller);
  view.resize(300, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  NodeIdentifier fileId{fixture.notebookId, QStringLiteral("root.md")};
  QModelIndex fileIdx = model.indexFromNodeId(fileId);
  QVERIFY(fileIdx.isValid());

  const QPoint itemCenter = view.visualRect(fileIdx).center();
  QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, itemCenter);
  QCOMPARE(g_openNodeCallCount, 1);
  QCOMPARE(g_lastOpenedNode, fileId);
}

void TestNotebookNodeViewState::testKeyboardActivation_shiftEnterOpensWithoutFocus() {
  NotebookFixture fixture;
  QVERIFY(!fixture.notebookId.isEmpty());

  NotebookNodeModel model(fixture.services);
  model.setNotebookId(fixture.notebookId);

  NotebookNodeController controller(fixture.services);
  g_singleClickActivationEnabled = false;
  g_openNodeCallCount = 0;
  g_lastOpenedNode = NodeIdentifier();
  g_lastAlwaysNewWindow = false;
  g_lastFocus = true;

  NotebookNodeView view;
  view.setAnimated(false);
  view.setModel(&model);
  view.setController(&controller);
  view.resize(300, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  const NodeIdentifier fileId{fixture.notebookId, QStringLiteral("root.md")};
  const QModelIndex fileIdx = model.indexFromNodeId(fileId);
  QVERIFY(fileIdx.isValid());
  view.setCurrentIndex(fileIdx);

  QTest::keyClick(&view, Qt::Key_Return, Qt::NoModifier);
  QCOMPARE(g_openNodeCallCount, 1);
  QCOMPARE(g_lastOpenedNode, fileId);
  QCOMPARE(g_lastAlwaysNewWindow, false);
  QCOMPARE(g_lastFocus, true);

  QTest::keyClick(&view, Qt::Key_Return, Qt::ShiftModifier);
  QCOMPARE(g_openNodeCallCount, 2);
  QCOMPARE(g_lastOpenedNode, fileId);
  QCOMPARE(g_lastAlwaysNewWindow, false);
  QCOMPARE(g_lastFocus, false);

  QTest::keyClick(&view, Qt::Key_Enter, Qt::ControlModifier | Qt::ShiftModifier);
  QCOMPARE(g_openNodeCallCount, 3);
  QCOMPARE(g_lastOpenedNode, fileId);
  QCOMPARE(g_lastAlwaysNewWindow, true);
  QCOMPARE(g_lastFocus, false);

  const NodeIdentifier folderId{fixture.notebookId, QStringLiteral("FolderA")};
  const QModelIndex folderIdx = model.indexFromNodeId(folderId);
  QVERIFY(folderIdx.isValid());
  view.setCurrentIndex(folderIdx);
  QTest::keyClick(&view, Qt::Key_Return, Qt::ShiftModifier);
  QCOMPARE(g_openNodeCallCount, 3);
}

} // namespace tests

QTEST_MAIN(tests::TestNotebookNodeViewState)
#include "test_notebooknodeview_state.moc"
