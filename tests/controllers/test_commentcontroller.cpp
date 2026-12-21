// SPDX-License-Identifier: LGPL-3.0-or-later
//
// test_commentcontroller.cpp
//
// CommentController is the ONLY mutator of a file's comment set, so the
// properties tested here are data-durability properties, not UI conveniences:
//
//   * a FAILED save must leave the file dirty and retryable — clearing the
//     dirty flag optimistically loses the user's edits on close, with only a
//     banner to show for it;
//   * a malformed store must go READ-ONLY, or the next edit overwrites a file
//     the user could still have recovered by hand;
//   * a rename must RE-AIM the pending write rather than reload, because
//     CommentService has a sidecar move queued behind it;
//   * a file switch must never carry a pending write across.

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSignalSpy>

#include <controllers/commentcontroller.h>
#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/commenttypes.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>

#include <temp_dir_fixture.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestCommentController : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void init();

  void addingACommentPublishesAndPersists();
  void editsAreCoalescedIntoOneWrite();
  void aFailedSaveKeepsTheFileDirtyAndRetryable();
  void aMalformedStoreIsReadOnlyAndIsNeverOverwritten();
  void switchingFilesFlushesThePendingWrite();
  void retargetingAfterARenameWritesToTheNewPath();
  void selectionIsClearedWhenItsCommentIsDeleted();
  void aDetachedControllerAcceptsNothing();

  void moveCommentRewritesOnlyPageXAndY();
  void moveCommentIsRefusedOnAReadOnlyStore();
  void moveCommentIgnoresNonFreeTextAnchors();
  void aMoveToTheSamePointIsANoOp();

  void markdownTracksOverlapsAndUtf16Boundaries();
  void markdownRestoresUndoGroupsWithoutRevertingMetadata();
  void markdownMovesTheCutBlockButNotACopy();
  void markdownDiscardKeepsOnlyDurablePositions();
  void markdownLateSavePromotesTheWrittenRevision();
  void markdownReopenIgnoresTheOldSaveReceipt();
  void markdownRecoveryUsesContextAndPreservesUnknownFields();
  void asciiDocHighlightsTrackPersistAndRecover();

private:
  NodeIdentifier externalFile(const QString &p_name) const;

  static QJsonObject anchor(int p_page);

  // A pdf-freetext anchor carrying a key this build knows nothing about, so a
  // mutation that rebuilds the object instead of copying it is caught.
  static QJsonObject freeTextAnchor(int p_page, double p_x, double p_y);

  QString createRawNotebook(const QString &p_name);

  // Drives the controller's debounce without waiting on wall-clock time.
  void flushAndSettle(CommentController &p_controller);

  VxCoreContextHandle m_context = nullptr;
  NotebookCoreService *m_notebooks = nullptr;
  NotebookIoGate *m_gate = nullptr;
  BufferService *m_buffers = nullptr;
  HookManager *m_hooks = nullptr;
  CommentService *m_service = nullptr;
  ServiceLocator *m_services = nullptr;
  TempDirFixture *m_tmp = nullptr;
};

void TestCommentController::initTestCase() {
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);

  m_hooks = new HookManager(this);
  m_notebooks = new NotebookCoreService(m_context);
  m_notebooks->setHookManager(m_hooks);
  m_gate = new NotebookIoGate();
  m_buffers = new BufferService(m_context, m_hooks, m_gate);
  m_service = new CommentService(m_notebooks, m_gate, m_hooks);

  m_services = new ServiceLocator();
  m_services->registerService<NotebookCoreService>(m_notebooks);
  m_services->registerService<BufferService>(m_buffers);
  m_services->registerService<CommentService>(m_service);
}

void TestCommentController::cleanupTestCase() {
  delete m_services;
  m_services = nullptr;
  delete m_service;
  m_service = nullptr;
  delete m_buffers;
  m_buffers = nullptr;
  delete m_gate;
  m_gate = nullptr;
  delete m_notebooks;
  m_notebooks = nullptr;
  delete m_tmp;
  m_tmp = nullptr;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestCommentController::init() {
  delete m_tmp;
  m_tmp = new TempDirFixture();
  QVERIFY(m_tmp->isValid());
}

NodeIdentifier TestCommentController::externalFile(const QString &p_name) const {
  NodeIdentifier id;
  id.relativePath = QDir(m_tmp->path()).filePath(p_name);
  return id;
}

QJsonObject TestCommentController::anchor(int p_page) {
  QVector<QVector<double>> quads;
  quads.append(QVector<double>{0, 0, 10, 0, 10, 10, 0, 10});
  return PdfQuadsAnchor::make(p_page, quads, QStringLiteral("quoted"));
}

QJsonObject TestCommentController::freeTextAnchor(int p_page, double p_x, double p_y) {
  auto obj = PdfFreeTextAnchor::make(p_page, p_x, p_y, 17.5);
  obj.insert(QStringLiteral("vxFutureKey"), QStringLiteral("keep me"));
  return obj;
}

QString TestCommentController::createRawNotebook(const QString &p_name) {
  const QString root = QDir(m_tmp->path()).filePath(p_name);
  if (!QDir().mkpath(root)) {
    return QString();
  }
  const QString configJson = QStringLiteral("{\"name\": \"%1\", \"version\": \"1\"}").arg(p_name);
  return m_notebooks->createNotebook(root, configJson, NotebookType::Raw);
}

void TestCommentController::flushAndSettle(CommentController &p_controller) {
  QSignalSpy spy(m_service, &CommentService::saveFinished);
  p_controller.flushPendingSave();
  if (spy.isEmpty()) {
    spy.wait(5000);
  }
  QTest::qWait(50);
}

void TestCommentController::addingACommentPublishesAndPersists() {
  CommentController controller(*m_services);
  const auto nodeId = externalFile(QStringLiteral("a.pdf"));
  controller.setActiveFile(nodeId);
  QVERIFY(controller.isEditable());

  QSignalSpy changed(&controller, &CommentController::commentsChanged);
  QSignalSpy added(&controller, &CommentController::commentAdded);

  controller.addComment(anchor(1), QStringLiteral("green"));

  QCOMPARE(added.count(), 1);
  QVERIFY(changed.count() >= 1);
  QCOMPARE(controller.getComments().m_comments.size(), 1);
  QVERIFY(controller.hasUnsavedChanges());

  flushAndSettle(controller);
  QVERIFY2(!controller.hasUnsavedChanges(), "a confirmed save must clear the dirty state");

  const auto reloaded = m_service->load(nodeId);
  QCOMPARE(reloaded.m_status, CommentService::LoadResult::Status::Loaded);
  QCOMPARE(reloaded.m_comments.m_comments.size(), 1);
  QCOMPARE(reloaded.m_comments.m_comments.first().m_color, QStringLiteral("green"));
}

// Two debounces exist and are not redundant: this one is the controller's.
void TestCommentController::editsAreCoalescedIntoOneWrite() {
  CommentController controller(*m_services);
  const auto nodeId = externalFile(QStringLiteral("busy.pdf"));
  controller.setActiveFile(nodeId);

  controller.addComment(anchor(0), CommentColor::defaultToken());
  const auto id = controller.getComments().m_comments.first().m_id;

  QSignalSpy saves(m_service, &CommentService::saveFinished);
  for (int i = 0; i < 30; ++i) {
    controller.setCommentText(id, QStringLiteral("draft %1").arg(i));
  }
  // Still inside the debounce window: nothing has been handed to the service.
  QCOMPARE(saves.count(), 0);

  flushAndSettle(controller);
  QCOMPARE(saves.count(), 1);

  const auto reloaded = m_service->load(nodeId);
  QCOMPARE(reloaded.m_comments.m_comments.first().m_text, QStringLiteral("draft 29"));
}

// The regression that matters most: an optimistic dirty-clear silently discards
// the user's work on close after a transient I/O failure.
void TestCommentController::aFailedSaveKeepsTheFileDirtyAndRetryable() {
  CommentController controller(*m_services);

  // A path whose parent is a FILE, so mkpath and the QSaveFile commit both fail.
  const QString blocker = QDir(m_tmp->path()).filePath(QStringLiteral("blocker"));
  QFile blockerFile(blocker);
  QVERIFY(blockerFile.open(QIODevice::WriteOnly));
  blockerFile.close();

  NodeIdentifier nodeId;
  nodeId.relativePath = QDir(blocker).filePath(QStringLiteral("inside.pdf"));
  controller.setActiveFile(nodeId);
  QVERIFY(controller.isEditable());

  QSignalSpy failures(&controller, &CommentController::failed);
  controller.addComment(anchor(0), CommentColor::defaultToken());
  QVERIFY(controller.hasUnsavedChanges());

  flushAndSettle(controller);

  QVERIFY2(!failures.isEmpty(), "a failed write must be surfaced");
  QVERIFY2(controller.hasUnsavedChanges(),
           "a FAILED save must leave the file dirty, or closing the tab loses the edits");

  // ...and the edits are still in memory, so a later successful flush persists them.
  QCOMPARE(controller.getComments().m_comments.size(), 1);
}

void TestCommentController::aMalformedStoreIsReadOnlyAndIsNeverOverwritten() {
  const auto nodeId = externalFile(QStringLiteral("corrupt.pdf"));
  const QString storePath = nodeId.relativePath + CommentService::siblingSuffix();

  const QByteArray original = "{ this is not json, but it may be recoverable by hand";
  QFile store(storePath);
  QVERIFY(store.open(QIODevice::WriteOnly));
  store.write(original);
  store.close();

  CommentController controller(*m_services);
  QSignalSpy failures(&controller, &CommentController::failed);
  controller.setActiveFile(nodeId);

  QVERIFY2(!controller.isEditable(),
           "a malformed store must go read-only rather than present as empty");
  QVERIFY(!failures.isEmpty());

  // Every mutation is refused, so the file on disk is untouched.
  controller.addComment(anchor(0), CommentColor::defaultToken());
  QVERIFY(controller.getComments().m_comments.isEmpty());
  flushAndSettle(controller);

  QFile check(storePath);
  QVERIFY(check.open(QIODevice::ReadOnly));
  QCOMPARE(check.readAll(), original);
}

void TestCommentController::switchingFilesFlushesThePendingWrite() {
  CommentController controller(*m_services);
  const auto first = externalFile(QStringLiteral("first.pdf"));
  const auto second = externalFile(QStringLiteral("second.pdf"));

  controller.setActiveFile(first);
  controller.addComment(anchor(0), CommentColor::defaultToken());
  QVERIFY(controller.hasUnsavedChanges());

  QSignalSpy saves(m_service, &CommentService::saveFinished);
  // The switch itself must flush; nothing else prompts it.
  controller.setActiveFile(second);
  if (saves.isEmpty()) {
    QVERIFY(saves.wait(5000));
  }
  QTest::qWait(50);

  const auto firstStore = m_service->load(first);
  QCOMPARE(firstStore.m_status, CommentService::LoadResult::Status::Loaded);
  QCOMPARE(firstStore.m_comments.m_comments.size(), 1);

  // ...and it did NOT leak into the newly active file.
  QCOMPARE(m_service->load(second).m_status, CommentService::LoadResult::Status::Missing);
  QVERIFY(controller.getComments().m_comments.isEmpty());
}

// After a rename the controller must keep its in-memory set and write to the NEW
// path. Reloading instead would race the sidecar move queued in CommentService.
void TestCommentController::retargetingAfterARenameWritesToTheNewPath() {
  CommentController controller(*m_services);
  const auto oldId = externalFile(QStringLiteral("before.pdf"));
  const auto newId = externalFile(QStringLiteral("after.pdf"));

  controller.setActiveFile(oldId);
  controller.addComment(anchor(2), QStringLiteral("blue"));
  const auto commentId = controller.getComments().m_comments.first().m_id;

  controller.retargetActiveFile(newId);

  QCOMPARE(controller.getActiveFile(), newId);
  QVERIFY2(controller.getComments().indexOfId(commentId) >= 0,
           "retarget must NOT reload and discard the in-memory set");

  flushAndSettle(controller);

  QCOMPARE(m_service->load(newId).m_comments.m_comments.size(), 1);
  QCOMPARE(m_service->load(oldId).m_status, CommentService::LoadResult::Status::Missing);
}

void TestCommentController::selectionIsClearedWhenItsCommentIsDeleted() {
  CommentController controller(*m_services);
  controller.setActiveFile(externalFile(QStringLiteral("sel.pdf")));

  controller.addComment(anchor(0), CommentColor::defaultToken());
  const auto id = controller.getComments().m_comments.first().m_id;

  // addComment() already selects the new comment, so re-selecting it is a
  // deliberate no-op; clear first so the round trip is actually observed.
  QSignalSpy selection(&controller, &CommentController::selectionChanged);
  controller.selectComment(QString());
  QVERIFY(!selection.isEmpty());
  QVERIFY(selection.last().at(0).toString().isEmpty());

  selection.clear();
  controller.selectComment(id);
  QVERIFY(!selection.isEmpty());
  QCOMPARE(selection.last().at(0).toString(), id);

  selection.clear();
  controller.deleteComment(id);
  QVERIFY(!selection.isEmpty());
  QVERIFY2(selection.last().at(0).toString().isEmpty(),
           "a dangling selection would keep a deleted highlight ringed");
  QVERIFY(controller.getComments().m_comments.isEmpty());

  // An unknown id clears rather than being ignored, which is what makes a click
  // on empty space work.
  controller.selectComment(QStringLiteral("nope"));
  QVERIFY(controller.getComments().indexOfId(QStringLiteral("nope")) < 0);
}

void TestCommentController::aDetachedControllerAcceptsNothing() {
  CommentController controller(*m_services);
  QSignalSpy failures(&controller, &CommentController::failed);

  controller.setActiveFile(NodeIdentifier());
  QVERIFY(!controller.isEditable());

  controller.addComment(anchor(0), CommentColor::defaultToken());
  QVERIFY(controller.getComments().m_comments.isEmpty());
  QVERIFY(!controller.hasUnsavedChanges());
  QVERIFY(!failures.isEmpty());

  // A virtual document (vx://home) has no file behind it either.
  NodeIdentifier virtualId;
  virtualId.relativePath = QStringLiteral("vx://home");
  controller.setActiveFile(virtualId);
  QVERIFY(!controller.isEditable());
}

// A move is the first GEOMETRY mutation, and the anchor is stored VERBATIM
// (commenttypes.h:285). Rebuilding it from typed fields would silently destroy
// a newer build's keys, so the move must rewrite a COPY.
void TestCommentController::moveCommentRewritesOnlyPageXAndY() {
  CommentController controller(*m_services);
  const auto nodeId = externalFile(QStringLiteral("move.pdf"));
  controller.setActiveFile(nodeId);

  controller.addComment(freeTextAnchor(0, 100.0, 640.0), QStringLiteral("blue"));
  const auto id = controller.getComments().m_comments.first().m_id;
  controller.setCommentText(id, QStringLiteral("body"));

  QSignalSpy changed(&controller, &CommentController::commentsChanged);
  QSignalSpy added(&controller, &CommentController::commentAdded);

  controller.moveComment(id, 2, 55.5, 120.25);

  QVERIFY(!changed.isEmpty());
  QVERIFY2(added.isEmpty(), "commentAdded would re-open the inline editor on the moved box");

  const auto &comment = controller.getComments().m_comments.first();
  QCOMPARE(comment.m_anchor.value(QStringLiteral("page")).toInt(), 2);
  QCOMPARE(comment.m_anchor.value(QStringLiteral("x")).toDouble(), 55.5);
  QCOMPARE(comment.m_anchor.value(QStringLiteral("y")).toDouble(), 120.25);
  // Everything else survived.
  QCOMPARE(comment.m_anchor.value(QStringLiteral("type")).toString(), PdfFreeTextAnchor::type());
  QCOMPARE(comment.m_anchor.value(QStringLiteral("fontSize")).toDouble(), 17.5);
  QCOMPARE(comment.m_anchor.value(QStringLiteral("vxFutureKey")).toString(),
           QStringLiteral("keep me"));
  QCOMPARE(comment.m_text, QStringLiteral("body"));
  QCOMPARE(comment.m_color, QStringLiteral("blue"));

  flushAndSettle(controller);
  const auto reloaded = m_service->load(nodeId);
  QCOMPARE(reloaded.m_comments.m_comments.first().m_anchor.value(QStringLiteral("x")).toDouble(),
           55.5);
}

void TestCommentController::moveCommentIsRefusedOnAReadOnlyStore() {
  const QString notebookId = createRawNotebook(QStringLiteral("ro-move"));
  QVERIFY(!notebookId.isEmpty());
  const QString root = m_notebooks->buildAbsolutePath(notebookId, QString());
  const QString file = QDir(root).filePath(QStringLiteral("locked.pdf"));
  QVERIFY(QFile(file).open(QIODevice::WriteOnly));

  NodeIdentifier nodeId;
  nodeId.notebookId = notebookId;
  nodeId.relativePath = QStringLiteral("locked.pdf");

  // Seed a store while the notebook is still writable.
  CommentSet seed;
  seed.m_comments.append(
      Comment::create(freeTextAnchor(0, 10.0, 20.0), QString(), CommentColor::defaultToken()));
  const QString seededId = seed.m_comments.first().m_id;
  QSignalSpy saved(m_service, &CommentService::saveFinished);
  m_service->scheduleSave(nodeId, seed);
  QVERIFY(saved.wait(5000));

  QCOMPARE(vxcore_notebook_set_read_only(m_context, notebookId.toUtf8().constData(), true),
           VXCORE_OK);

  CommentController controller(*m_services);
  controller.setActiveFile(nodeId);
  QVERIFY2(!controller.isEditable(), "a read-only notebook must not be editable");
  QCOMPARE(controller.getComments().m_comments.size(), 1);

  QSignalSpy changed(&controller, &CommentController::commentsChanged);
  controller.moveComment(seededId, 0, 999.0, 999.0);

  QVERIFY(changed.isEmpty());
  QVERIFY(!controller.hasUnsavedChanges());
  const auto &untouched = controller.getComments().m_comments.first();
  QCOMPARE(untouched.m_anchor.value(QStringLiteral("x")).toDouble(), 10.0);

  QCOMPARE(vxcore_notebook_set_read_only(m_context, notebookId.toUtf8().constData(), false),
           VXCORE_OK);
}

// pdf-ink and pdf-quads carry their geometry in a shape this narrow intent
// cannot express, so a move must leave them completely alone.
void TestCommentController::moveCommentIgnoresNonFreeTextAnchors() {
  CommentController controller(*m_services);
  controller.setActiveFile(externalFile(QStringLiteral("quads.pdf")));

  controller.addComment(anchor(1), CommentColor::defaultToken());
  const auto id = controller.getComments().m_comments.first().m_id;
  const auto before = controller.getComments().m_comments.first().m_anchor;

  QSignalSpy changed(&controller, &CommentController::commentsChanged);
  controller.moveComment(id, 0, 1.0, 2.0);

  QVERIFY(changed.isEmpty());
  QCOMPARE(controller.getComments().m_comments.first().m_anchor, before);
}

// A drag that ends where it started must produce NO publish -- so nothing on
// the page may be left waiting on one -- and no write.
void TestCommentController::aMoveToTheSamePointIsANoOp() {
  CommentController controller(*m_services);
  controller.setActiveFile(externalFile(QStringLiteral("noop.pdf")));

  controller.addComment(freeTextAnchor(1, 33.0, 44.0), CommentColor::defaultToken());
  const auto id = controller.getComments().m_comments.first().m_id;

  // Settle first, so hasUnsavedChanges() below reflects only the move.
  flushAndSettle(controller);
  QVERIFY(!controller.hasUnsavedChanges());

  QSignalSpy changed(&controller, &CommentController::commentsChanged);
  controller.moveComment(id, 1, 33.0, 44.0);

  QVERIFY2(changed.isEmpty(), "a same-point move must not publish");
  QVERIFY2(!controller.hasUnsavedChanges(), "a same-point move must not schedule a write");
}

void TestCommentController::markdownTracksOverlapsAndUtf16Boundaries() {
  CommentController controller(*m_services);
  controller.setActiveFile(externalFile(QStringLiteral("ranges.md")));
  controller.initializeMarkdown(QStringLiteral("a\U0001f600bc\ndef"));
  const auto color = CommentColor::defaultToken();
  QVERIFY(!controller.addMarkdownHighlight(1, 2, color)); // half a surrogate pair
  QVERIFY(!controller.addMarkdownHighlight(3, 3, color));
  QVERIFY(!controller.addMarkdownHighlight(3, 10, color));
  QVERIFY(controller.addMarkdownHighlight(1, 5, color));
  QVERIFY(controller.addMarkdownHighlight(3, 7, color));
  const auto range = [&controller](int p_index) {
    return controller.getComments().m_comments.at(p_index).m_anchor;
  };

  QSignalSpy changes(&controller, &CommentController::commentsChanged);
  controller.updateMarkdown(QStringLiteral("#"), 1, 0, 1, 1, 0, true);
  controller.updateMarkdown(QStringLiteral("!"), 6, 0, 1, 2, 0, true);
  QCOMPARE(MarkdownRangeAnchor::start(range(0)), 2);
  QCOMPARE(MarkdownRangeAnchor::end(range(0)), 6);
  QCOMPARE(MarkdownRangeAnchor::text(range(1)), QStringLiteral("bc!\nd"));

  controller.updateMarkdown(QStringLiteral("x"), 4, 0, 1, 3, 0, true);
  QCOMPARE(MarkdownRangeAnchor::text(range(0)), QStringLiteral("\U0001f600xbc"));
  QCOMPARE(MarkdownRangeAnchor::start(range(1)), 5);
  controller.updateMarkdown({}, 2, 3, 0, 4, 0, true);
  QCOMPARE(MarkdownRangeAnchor::text(range(0)), QStringLiteral("bc"));
  controller.updateMarkdown(QStringLiteral("B"), 2, 2, 1, 6, 0, true);
  QCOMPARE(MarkdownRangeAnchor::text(range(0)), QStringLiteral("B"));
  QCOMPARE(MarkdownRangeAnchor::text(range(1)), QStringLiteral("B!\nd"));
  QVERIFY(changes.isEmpty());
  QTRY_COMPARE(changes.count(), 1);
}

void TestCommentController::markdownRestoresUndoGroupsWithoutRevertingMetadata() {
  CommentController controller(*m_services);
  controller.setActiveFile(externalFile(QStringLiteral("history.md")));
  controller.initializeMarkdown(QStringLiteral("tag tag"));
  QVERIFY(controller.addMarkdownHighlight(4, 7, QStringLiteral("blue")));
  const auto id = controller.selectedId();
  const auto range = [&controller]() {
    return controller.getComments().m_comments.first().m_anchor;
  };

  // The document already had an undo stack when tracking started. Qt merged
  // the second deletion into the first; undo inserts the entire group at once.
  controller.updateMarkdown({}, 4, 1, 0, 23, 0, true);
  controller.updateMarkdown({}, 4, 2, 0, 23, 0, false);
  QVERIFY(MarkdownRangeAnchor::isDetached(range()));
  controller.setCommentText(id, QStringLiteral("keep this"));
  controller.updateMarkdown(QStringLiteral("tag"), 4, 0, 3, 22, 0, false);
  QCOMPARE(MarkdownRangeAnchor::start(range()), 4);
  QCOMPARE(MarkdownRangeAnchor::text(range()), QStringLiteral("tag"));
  controller.updateMarkdown({}, 4, 3, 0, 23, 0, false);
  QVERIFY(MarkdownRangeAnchor::isDetached(range()));
  controller.updateMarkdown(QStringLiteral("tag"), 4, 0, 3, 22, 0, false);
  QCOMPARE(MarkdownRangeAnchor::start(range()), 4);
  QCOMPARE(controller.getComments().m_comments.first().m_text, QStringLiteral("keep this"));

  // A new command at the same depth is not a redo.
  controller.updateMarkdown(QStringLiteral("X"), 0, 0, 1, 23, 0, true);
  QCOMPARE(MarkdownRangeAnchor::start(range()), 5);
}

void TestCommentController::markdownMovesTheCutBlockButNotACopy() {
  CommentController controller(*m_services);
  controller.setActiveFile(externalFile(QStringLiteral("move.md")));
  const auto block = QStringLiteral("alpha\ntag\n");
  const auto other = QStringLiteral("beta\ntag\n");
  controller.initializeMarkdown(block + other);
  QVERIFY(controller.addMarkdownHighlight(6, 9, CommentColor::defaultToken()));
  const auto range = [&controller]() {
    return controller.getComments().m_comments.first().m_anchor;
  };
  controller.updateMarkdown({}, 0, 10, 0, 1, 0, true);
  QVERIFY(MarkdownRangeAnchor::isDetached(range()));
  QCOMPARE(MarkdownRangeAnchor::text(range()), QStringLiteral("tag"));
  controller.updateMarkdown(block, 9, 0, 10, 2, 0, true);
  QCOMPARE(MarkdownRangeAnchor::start(range()), 15);
  controller.updateMarkdown(block, 19, 0, 10, 3, 0, true);
  QCOMPARE(MarkdownRangeAnchor::start(range()), 15);
  QCOMPARE(controller.getComments().m_comments.size(), 1);
  controller.updateMarkdown({}, 19, 10, 0, 4, 0, true);
  controller.updateMarkdown(block + other, 0, 19, 19, 7, 0, true);
  QCOMPARE(MarkdownRangeAnchor::start(range()), 6);
}

void TestCommentController::markdownDiscardKeepsOnlyDurablePositions() {
  CommentController controller(*m_services);
  const auto file = externalFile(QStringLiteral("discard.md"));
  const auto original = QStringLiteral("one two");
  controller.setActiveFile(file);
  controller.initializeMarkdown(original);
  QVERIFY(controller.addMarkdownHighlight(4, 7, QStringLiteral("yellow")));
  const auto existing = controller.selectedId();
  flushAndSettle(controller);
  controller.updateMarkdown(QStringLiteral("X "), 0, 0, 2, 1, 0, true);
  QVERIFY(!controller.hasUnsavedChanges()); // no successful source save
  QCOMPARE(MarkdownRangeAnchor::start(controller.getComments().m_comments.first().m_anchor), 6);

  // Even a clean controller must pull in an uncommitted dock draft on flush.
  connect(&controller, &CommentController::flushing, &controller,
          [&]() { controller.setCommentText(existing, QStringLiteral("draft")); });
  flushAndSettle(controller);
  auto saved = m_service->load(file).m_comments;
  QCOMPARE(saved.m_comments.first().m_text, QStringLiteral("draft"));
  QCOMPARE(MarkdownRangeAnchor::start(saved.m_comments.first().m_anchor), 4);

  QVERIFY(controller.addMarkdownHighlight(0, 1, QStringLiteral("green")));
  const auto added = controller.selectedId();
  controller.setCommentText(added, QStringLiteral("retain"));
  flushAndSettle(controller);
  saved = m_service->load(file).m_comments;
  const auto detached = saved.m_comments.at(saved.indexOfId(added)).m_anchor;
  QVERIFY(MarkdownRangeAnchor::isDetached(detached));
  QCOMPARE(MarkdownRangeAnchor::start(detached), -1);
  QCOMPARE(MarkdownRangeAnchor::text(detached), QStringLiteral("X"));

  controller.resetMarkdown(original, true);
  const auto &live = controller.getComments().m_comments;
  QCOMPARE(MarkdownRangeAnchor::start(live.first().m_anchor), 4);
  QVERIFY(MarkdownRangeAnchor::isDetached(live.last().m_anchor));
  QVERIFY(controller.addMarkdownHighlight(0, 3, QStringLiteral("blue"), added));
  QVERIFY(!controller.addMarkdownHighlight(4, 7, QStringLiteral("blue"), added));
  QCOMPARE(live.last().m_id, added);
  QCOMPARE(live.last().m_color, QStringLiteral("green"));
  QCOMPARE(live.last().m_text, QStringLiteral("retain"));
  QCOMPARE(MarkdownRangeAnchor::text(live.last().m_anchor), QStringLiteral("one"));
}

void TestCommentController::markdownLateSavePromotesTheWrittenRevision() {
  CommentController controller(*m_services);
  const auto file = externalFile(QStringLiteral("async.md"));
  controller.setActiveFile(file);
  controller.initializeMarkdown(QStringLiteral("abc"));
  QVERIFY(controller.addMarkdownHighlight(0, 3, QStringLiteral("yellow")));
  const auto id = controller.selectedId();
  controller.updateMarkdown(QStringLiteral("first"), 0, 3, 5, 2, 0, true);
  const auto pending = controller.markdownSource();
  controller.updateMarkdown(QStringLiteral("second"), 0, 5, 6, 4, 0, true);
  controller.updateMarkdown(QStringLiteral("+"), 0, 0, 1, 5, 0, true);
  controller.setCommentColor(id, QStringLiteral("green"));
  controller.markdownSaved(pending);
  flushAndSettle(controller);
  const auto written = m_service->load(file).m_comments.m_comments.first();
  QCOMPARE(written.m_color, QStringLiteral("green"));
  QCOMPARE(MarkdownRangeAnchor::text(written.m_anchor), QStringLiteral("first"));
  QCOMPARE(MarkdownRangeAnchor::start(written.m_anchor), 0);
  const auto live = controller.getComments().m_comments.first().m_anchor;
  QCOMPARE(MarkdownRangeAnchor::text(live), QStringLiteral("second"));
  QCOMPARE(MarkdownRangeAnchor::start(live), 1);
  controller.markdownSaved(controller.markdownSource());
  flushAndSettle(controller);
  QCOMPARE(m_service->load(file).m_comments.m_comments.first().m_anchor, live);
  controller.updateMarkdown({}, 1, 6, 0, 6, 0, true);
  controller.resetMarkdown(QStringLiteral("+second"), true);
  QCOMPARE(controller.getComments().m_comments.first().m_anchor, live);

  // Replacing a writer's document resets its undo stack. An outstanding save
  // can still finish afterwards and must project its own (not the new) text.
  controller.updateMarkdown(QStringLiteral("third"), 1, 6, 5, 1, 0, true);
  controller.resetMarkdown(QStringLiteral("other"), false);
  controller.markdownSaved(QStringLiteral("+third"));
  flushAndSettle(controller);
  const auto older = m_service->load(file).m_comments.m_comments.first().m_anchor;
  QCOMPARE(MarkdownRangeAnchor::text(older), QStringLiteral("third"));
  QCOMPARE(MarkdownRangeAnchor::start(older), 1);
  QCOMPARE(controller.markdownSource(), QStringLiteral("other"));
}

void TestCommentController::markdownReopenIgnoresTheOldSaveReceipt() {
  const auto file = externalFile(QStringLiteral("reopen.md"));
  const auto text = QStringLiteral("abc");
  QString id;
  {
    CommentController first(*m_services);
    first.setActiveFile(file);
    first.initializeMarkdown(text);
    QVERIFY(first.addMarkdownHighlight(0, 3, QStringLiteral("blue")));
    id = first.selectedId();
    const auto flush =
        m_service->flushAndWaitForIdle(file.notebookId, file.relativePath, false, 5000);
    QCOMPARE(flush.m_status, CommentService::FlushResult::Status::Succeeded);
  }

  // The write is durable but its completion is still on the GUI queue. Force
  // another write for the same path before delivering either completion.
  CommentController reopened(*m_services);
  reopened.setActiveFile(file);
  reopened.initializeMarkdown(text);
  reopened.setCommentText(id, QStringLiteral("new draft"));
  bool firstReceipt = true;
  bool stillDirty = false;
  connect(m_service, &CommentService::saveFinished, &reopened, [&](const NodeIdentifier &p_node) {
    if (p_node == file && firstReceipt) {
      firstReceipt = false;
      stillDirty = reopened.hasUnsavedChanges();
    }
  });
  reopened.flushPendingSave();
  QTRY_VERIFY(!reopened.hasUnsavedChanges());
  QVERIFY(stillDirty);
  QCOMPARE(m_service->load(file).m_comments.m_comments.first().m_text, QStringLiteral("new draft"));
}

void TestCommentController::markdownRecoveryUsesContextAndPreservesUnknownFields() {
  const auto file = externalFile(QStringLiteral("recovery.md"));
  const auto original = QStringLiteral("alpha TODO\nbeta TODO\n");
  const QString padding(40, QLatin1Char('.'));
  const auto uniqueBlock = padding + original + padding;
  {
    CommentController controller(*m_services);
    controller.setActiveFile(file);
    controller.initializeMarkdown(uniqueBlock);
    const int pos = static_cast<int>(uniqueBlock.lastIndexOf(QStringLiteral("TODO")));
    QVERIFY(controller.addMarkdownHighlight(pos, pos + 4, QStringLiteral("pink")));
    flushAndSettle(controller);
  }
  auto set = m_service->load(file).m_comments;
  set.m_comments.first().m_anchor.insert(QStringLiteral("future"), 17);
  set.m_comments.first().m_extraKeys.insert(QStringLiteral("extra"), true);
  set.m_extraKeys.insert(QStringLiteral("document"), QStringLiteral("preserve"));
  QFile store(file.relativePath + CommentService::siblingSuffix());
  QVERIFY(store.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const auto bytes = QJsonDocument(set.toJson()).toJson();
  QCOMPARE(store.write(bytes), bytes.size());
  store.close();

  CommentController reopened(*m_services);
  reopened.setActiveFile(file);
  const auto shifted = QStringLiteral("header\n") + uniqueBlock;
  reopened.initializeMarkdown(shifted);
  const auto id = reopened.getComments().m_comments.first().m_id;
  QCOMPARE(MarkdownRangeAnchor::start(reopened.getComments().m_comments.first().m_anchor),
           shifted.lastIndexOf(QStringLiteral("TODO")));
  // Even if the old offset is an exact match, two identical contexts after a
  // fingerprint change are ambiguous. Preserve the comment, not a guess.
  reopened.resetMarkdown(shifted + uniqueBlock, true);
  QVERIFY(MarkdownRangeAnchor::isDetached(reopened.getComments().m_comments.first().m_anchor));
  QVERIFY(reopened.addMarkdownHighlight(0, 6, QStringLiteral("yellow"), id));
  flushAndSettle(reopened);
  const auto result = m_service->load(file).m_comments;
  QCOMPARE(result.m_comments.first().m_id, id);
  QCOMPARE(result.m_comments.first().m_anchor.value(QStringLiteral("future")).toInt(), 17);
  QCOMPARE(result.m_comments.first().m_anchor.value(QStringLiteral("text")).toString(),
           QStringLiteral("header"));
  QVERIFY(result.m_comments.first().m_extraKeys.value(QStringLiteral("extra")).toBool());
  QCOMPARE(result.m_extraKeys.value(QStringLiteral("document")).toString(),
           QStringLiteral("preserve"));
}

void TestCommentController::asciiDocHighlightsTrackPersistAndRecover() {
  const auto file = externalFile(QStringLiteral("note.adoc"));
  const auto source = QStringLiteral("= Title\n\nAlpha beta gamma.\n");
  {
    CommentController controller(*m_services);
    controller.setActiveFile(file);
    controller.initializeMarkdown(source, AsciiDocRangeAnchor::type(),
                                  QStringLiteral("asciidocSourceSha256"));
    const int pos = static_cast<int>(source.indexOf(QStringLiteral("beta")));
    QVERIFY(controller.addMarkdownHighlight(pos, pos + 4, QStringLiteral("green")));
    const auto &comments = controller.getComments().m_comments;
    QCOMPARE(comments.size(), 1);
    QCOMPARE(comments.first().m_anchor.value(QStringLiteral("type")).toString(),
             AsciiDocRangeAnchor::type());
    QCOMPARE(AsciiDocRangeAnchor::start(comments.first().m_anchor), pos);
    QCOMPARE(AsciiDocRangeAnchor::end(comments.first().m_anchor), pos + 4);
    QCOMPARE(AsciiDocRangeAnchor::text(comments.first().m_anchor), QStringLiteral("beta"));
    // Direct addComment for asciidoc-range must be rejected.
    controller.addComment(comments.first().m_anchor, QStringLiteral("yellow"));
    QCOMPARE(controller.getComments().m_comments.size(), 1);
    flushAndSettle(controller);
  }
  const auto persisted = m_service->load(file).m_comments;
  QCOMPARE(persisted.m_comments.size(), 1);
  QVERIFY(persisted.m_extraKeys.contains(QStringLiteral("asciidocSourceSha256")));

  CommentController reopened(*m_services);
  reopened.setActiveFile(file);
  const auto shifted = QStringLiteral(":author: Ada\n") + source;
  reopened.initializeMarkdown(shifted, AsciiDocRangeAnchor::type(),
                              QStringLiteral("asciidocSourceSha256"));
  const auto &anchor = reopened.getComments().m_comments.first().m_anchor;
  QVERIFY(!AsciiDocRangeAnchor::isDetached(anchor));
  QCOMPARE(AsciiDocRangeAnchor::start(anchor), shifted.indexOf(QStringLiteral("beta")));
}

} // namespace tests

QTEST_GUILESS_MAIN(tests::TestCommentController)
#include "test_commentcontroller.moc"
