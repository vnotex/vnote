#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextCodec>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <QtTest>
#include <core/services/notebookiogate.h>
#include <core/services/syncworkqueuemanager.h>

#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/nodeidentifier.h>
#include <core/searchresulttypes.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/noteoperationservice.h>
#include <temp_dir_fixture.h>
#include <vxcore/vxcore.h>

#include <atomic>
#include <functional>
#include <memory>
#include <new>
#include <stdexcept>
#include <thread>

using namespace vnotex;

namespace tests {

namespace {

QByteArray readReplacementFile(const QString &p_path) {
  QFile file(p_path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeReplacementFile(const QString &p_path, const QByteArray &p_bytes) {
  QFile file(p_path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
         file.write(p_bytes) == p_bytes.size();
}

VxCoreError runNoteConversionWorker(SyncWorkQueueManager &p_queues, NotebookIoGate &p_gate,
                                    const QString &p_notebookId,
                                    const std::function<VxCoreError()> &p_operation) {
  return QtConcurrent::run([&]() -> VxCoreError {
           auto maintenance = p_queues.tryAcquireMaintenance({p_notebookId});
           if (!maintenance.isValid()) {
             return VXCORE_ERR_INVALID_STATE;
           }
           NotebookIoGate::ScopedLock lock(p_gate, p_notebookId);
           return p_operation();
         })
      .result();
}

struct ReplacementCompletion {
  int token;
  NodeIdentifier nodeId;
  QString bufferId;
  int matches;
  bool saved;
  QString error;
};

struct ReplacementState {
  QString bufferId;
  bool active;
  bool changed;
  bool saved;
};

} // namespace

// BufferService's QObject base is private: retain the production named-slot boundary.
class ReplacementObserver : public QObject {
  Q_OBJECT

public:
  explicit ReplacementObserver(BufferService &p_buffers) {
    connect(p_buffers.asQObject(), SIGNAL(protectedOpenRequested(NodeIdentifier, FileOpenSettings)),
            this, SLOT(onProtectedOpenRequested(NodeIdentifier, FileOpenSettings)));
    connect(p_buffers.asQObject(),
            SIGNAL(contentReplacementStateChanged(QString, bool, bool, bool)), this,
            SLOT(onState(QString, bool, bool, bool)));
    connect(p_buffers.asQObject(),
            SIGNAL(searchReplacementFinished(int, NodeIdentifier, QString, int, bool, QString)),
            this, SLOT(onFinished(int, NodeIdentifier, QString, int, bool, QString)));
  }

  int unlockRequests = 0;
  QList<NodeIdentifier> protectedOpenNodes;
  QVector<ReplacementCompletion> completions;
  QVector<ReplacementState> states;
  std::function<void(const ReplacementState &)> stateCallback;
  std::function<void(const ReplacementCompletion &)> finishedCallback;

signals:
  void stateObserved();
  void finished();

private slots:
  void onProtectedOpenRequested(const NodeIdentifier &p_nodeId, const FileOpenSettings &) {
    ++unlockRequests;
    protectedOpenNodes.append(p_nodeId);
  }

  void onState(const QString &p_id, bool p_active, bool p_changed, bool p_saved) {
    const ReplacementState state{p_id, p_active, p_changed, p_saved};
    states.append(state);
    if (stateCallback) {
      stateCallback(state);
    }
    emit stateObserved();
  }

  void onFinished(int p_token, const NodeIdentifier &p_nodeId, const QString &p_bufferId,
                  int p_matches, bool p_saved, const QString &p_error) {
    const ReplacementCompletion result{p_token, p_nodeId, p_bufferId, p_matches, p_saved, p_error};
    completions.append(result);
    if (finishedCallback) {
      finishedCallback(result);
    }
    emit finished();
  }
};

namespace {

// A deterministic busy-save barrier; no polling sleeps or production queue internals.
class ReplacementGateBarrier {
public:
  ReplacementGateBarrier(NotebookIoGate &p_gate, const QString &p_notebookId)
      : m_thread([this, &p_gate, p_notebookId]() {
          NotebookIoGate::ScopedLock lock(p_gate, p_notebookId);
          m_started.release();
          m_release.acquire();
        }) {
    m_started.acquire();
  }

  ~ReplacementGateBarrier() { release(); }

  void release() {
    if (m_thread.joinable()) {
      m_release.release();
      m_thread.join();
    }
  }

private:
  QSemaphore m_started;
  QSemaphore m_release;
  std::thread m_thread;
};

// Hold the specified QtConcurrent preparation executor before it can read any source bytes.
class ReplacementPreparationBarrier {
public:
  ReplacementPreparationBarrier()
      : m_pool(QThreadPool::globalInstance()), m_previousMax(m_pool->maxThreadCount()) {
    m_pool->setMaxThreadCount(1);
    m_future = QtConcurrent::run([this]() {
      m_started.release();
      m_release.acquire();
    });
    m_started.acquire();
  }

  ~ReplacementPreparationBarrier() { release(); }

  void release() {
    if (!m_released) {
      m_released = true;
      m_release.release();
      m_future.waitForFinished();
      m_pool->setMaxThreadCount(m_previousMax);
    }
  }

private:
  QThreadPool *m_pool;
  int m_previousMax;
  QSemaphore m_started;
  QSemaphore m_release;
  QFuture<void> m_future;
  bool m_released = false;
};

// Real service/queue with a deterministic worker boundary. No persistence is
// replaced: the inherited operation installs and saves through vxcore.
class SnapshotBarrierService : public BufferService {
public:
  using BufferService::BufferService;
  QSemaphore entered;
  QSemaphore proceed;
  std::atomic_bool pauseInstall{false};
  std::atomic_bool pauseAfterSave{false};
  std::atomic_int workerSaves{0};
  std::atomic_int guiSaves{0};

  BufferSnapshotResult saveSnapshot(const QString &p_id, const QByteArray &p_bytes,
                                    const BufferSnapshotContext &p_context) override {
    if (pauseInstall.exchange(false)) {
      entered.release();
      proceed.acquire();
    }
    return BufferService::saveSnapshot(p_id, p_bytes, p_context);
  }
  bool saveBuffer(const QString &p_id) override {
    if (QThread::currentThread() == asQObject()->thread())
      ++guiSaves;
    else
      ++workerSaves;
    const bool saved = BufferService::saveBuffer(p_id);
    if (QThread::currentThread() != asQObject()->thread() && pauseAfterSave.exchange(false)) {
      entered.release();
      proceed.acquire();
    }
    return saved;
  }
};

// Inject one transient filesystem write failure at the established virtual save boundary,
// after the real queue has installed the transformed bytes. The original file remains intact.
class ReplacementWriteFailureService : public BufferService {
public:
  using BufferService::BufferService;

  QString failurePath;
  bool obstructionCreated = false;
  bool originalRestored = false;
  bool writeFailed = false;

  bool saveBuffer(const QString &p_bufferId) override {
    if (writeFailed && originalRestored)
      return BufferService::saveBuffer(p_bufferId);
    const auto preservedPath = failurePath + QStringLiteral(".preserved");
    if (!QFile::rename(failurePath, preservedPath)) {
      return false;
    }
    obstructionCreated = QDir().mkdir(failurePath);
    const bool saved = obstructionCreated && BufferService::saveBuffer(p_bufferId);
    writeFailed = obstructionCreated && !saved;
    if (obstructionCreated) {
      QDir().rmdir(failurePath);
    }
    originalRestored = QFile::rename(preservedPath, failurePath);
    return saved;
  }
};

class ReplacementDestructionService : public BufferService {
public:
  using BufferService::BufferService;
  std::function<void()> beforeDestruction;

  ~ReplacementDestructionService() override {
    // Enter destruction while preparation is still queued, then allow the base destructor
    // to cancel/join it. No GUI event loop may run while the service is being torn down.
    if (beforeDestruction) {
      beforeDestruction();
    }
  }
};

class NoteOperationFixture {
public:
  explicit NoteOperationFixture(VxCoreContextHandle p_context)
      : notebooks(p_context), buffers(p_context, &hooks, &gate, AutoSavePolicy::None),
        comments(&notebooks, &gate, &hooks), types(p_context, QStringLiteral("en_US")),
        operations(services) {
    notebooks.setHookManager(&hooks);
    notebooks.setNotebookIoGate(&gate);
    buffers.setSyncWorkQueueManager(&queues);
    services.registerService(&notebooks);
    services.registerService(&buffers);
    services.registerService(&comments);
    services.registerService(&types);
    services.registerService(&gate);
    services.registerService(&queues);
  }

  NotebookIoGate gate;
  HookManager hooks;
  NotebookCoreService notebooks;
  SyncWorkQueueManager queues;
  BufferService buffers;
  CommentService comments;
  FileTypeCoreService types;
  ServiceLocator services;
  NoteOperationService operations;
};

NoteOperationRequest noteRequest(const SearchFileResult &p_target, NoteOperationKind p_kind,
                                 const QByteArray &p_bytes) {
  NoteOperationRequest request;
  request.kind = p_kind;
  request.notebookId = p_target.m_notebookId;
  request.nodeId = p_target.m_id;
  request.relativePath = p_target.m_path;
  request.expectedPath = p_target.m_path;
  request.expectedFileSha256 = QCryptographicHash::hash(p_bytes, QCryptographicHash::Sha256);
  request.authorized = []() { return true; };
  return request;
}

} // namespace

class TestBuffer : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void cleanup();

  // Buffer handle basics
  void testDefaultConstructor();
  void testIsValid();
  void testId();
  void testNodeId();

  // Buffer via BufferService::openBuffer
  void testOpenReturnsValidBuffer();
  void testOpenCancelledByHook();

  // Per-buffer content operations
  void testSetContentRaw();
  void testSave();
  void testSaveCancelledByHook();
  void testSaveFiresAfterHook();
  void testReload();
  void testGetContent();
  void testSetContent();

  // Per-buffer state operations
  void testIsModified();
  void testGetState();
  void testGetBuffer();

  // Per-buffer asset operations
  void testInsertAssetRaw();
  void testInsertAsset();
  void testDeleteAsset();
  void testGetAssetsFolder();

  // Per-buffer attachment operations
  void testInsertAttachment();
  void testListAttachments();
  void testDeleteAttachment();
  void testRenameAttachment();
  void testGetAttachmentsFolder();
  void testInsertAttachmentFiresHooks();
  void testDeleteAttachmentHookCancel();
  void testRenameAttachmentFiresHooks();
  void testAttachmentChangedSignal();
  void testHasAttachments();

  // Invalid buffer guard
  void testInvalidBufferOperations();
  void testProtectedOpenWhileMaintenanceBusy();
  void testProtectedOpenFailureDispatch();
  void testMixedNoteSaveWhileProtectedLocking();
  void testEncryptedBodyKeepsAssetsPlaintext();
  void testEncryptedNoteConversionCancellationKeepsWriter();
  void testEncryptedNoteConversionPublishesCurrentWriter();
  void testUnloadedEncryptedNoteConversionKeepsPersistedBody();
  void testPlainNoteConversionStillPublishesCurrentWriter();
  void testNoteConversionRejectsReadOnlyUpgrade();

  // Editor snapshots must fail closed without losing the live writer.
  void testRejectedWriterSnapshots_data();
  void testRejectedWriterSnapshots();
  void testReentrantWriterSnapshot();

  // Search-result replacement persistence and lifecycle.
  void testSearchReplacementWriterDurability_data();
  void testSearchReplacementWriterDurability();
  void testSearchReplacementPrivateOpenAndNoop();
  void testSearchReplacementUnsupportedTarget();
  void testSearchReplacementReadOnly_data();
  void testSearchReplacementReadOnly();
  void testSearchReplacementProtected();
  void testSearchReplacementWaitsForAutosave();
  void testSearchReplacementBeforeSaveVeto();
  void testSearchReplacementDigestConflict();
  void testSearchReplacementExternalChangeErrors_data();
  void testSearchReplacementExternalChangeErrors();
  void testSearchReplacementWriteFailureRecovery();
  void testSearchReplacementStaleWriter();
  void testSearchReplacementAfterSaveEdit();
  void testSearchReplacementLifecycleGuards();
  void testSearchReplacementCancelPreparation_data();
  void testSearchReplacementCancelPreparation();
  void testSearchReplacementDestroyPreparation();
  void testSearchReplacementEncoding_data();
  void testSearchReplacementEncoding();
  void testTextSnapshotDirtyWriter();
  void testTextSnapshotRejectsStaleSource();
  void testTextSnapshotStandaloneLineEndings_data();
  void testTextSnapshotStandaloneLineEndings();
  void testTextSnapshotRejectsChangingHook_data();
  void testTextSnapshotRejectsChangingHook();
  void testTextSnapshotPrivateLifetime();
  void testNoteOperationsCreateRenameTrash();
  void testNoteOperationsRefuseDirtyAndStale_data();
  void testNoteOperationsRefuseDirtyAndStale();
  void testNoteOperationsPreserveEncoding_data();
  void testNoteOperationsPreserveEncoding();
  void testNoteOperationsRejectChangingHook();
  void testNoteOperationsPartialSave();
  void testNoteOperationsGateBusyAndCancel();
  void testNoteOperationsShutdownPendingNode();
  void testNoteOperationsCommentFailure();
  void testWriterCaptureAvailability();
  void testSnapshotPublicationChains();
  void testCoalescedSaveDoesNotAcknowledge();
  void testSnapshotWorkerRejectsForeignStamp();
  void testInstalledFailurePublishesOwnership();
  void testManualSaveJoinsPriorAutosave_data();
  void testManualSaveJoinsPriorAutosave();
  void testBusySaveExcludesGuiMutators();
  void testManualSaveRejectsNewerEdit();
  void testSnapshotTokenLifetimeAndRetirement();
  void testMemoryPublicationZeroDelta();
  void testRawManualSavePreservesBinary();
  void testManualSaveReportsActualFailure();

private:
  SearchFileResult
  createReplacementTarget(const QString &p_path,
                          const QByteArray &p_bytes = QByteArrayLiteral("foo foo\nkeep\n"));
  QString replacementFilePath(const SearchFileResult &p_target) const;

  VxCoreContextHandle m_context = nullptr;
  BufferService *m_bufferService = nullptr;
  HookManager *m_hookMgr = nullptr;
  NotebookCoreService *m_notebookService = nullptr;
  TempDirFixture m_tempDir;
  QString m_notebookId;
};

void TestBuffer::initTestCase() {
  QVERIFY(m_tempDir.isValid());

  vxcore_set_test_mode(1);
  VxCoreError err = vxcore_context_create(nullptr, &m_context);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_context != nullptr);

  m_notebookService = new NotebookCoreService(m_context, this);
  m_hookMgr = new HookManager(this);
  m_bufferService = new BufferService(m_context, m_hookMgr, AutoSavePolicy::AutoSave, this);

  QString nbPath = m_tempDir.filePath(QStringLiteral("buffer_handle_test"));
  QString configJson =
      QStringLiteral(R"({"name": "Buffer Handle Test", "description": "Test", "version": "1"})");
  m_notebookId = m_notebookService->createNotebook(nbPath, configJson, NotebookType::Bundled);
  QVERIFY(!m_notebookId.isEmpty());

  QString fileId =
      m_notebookService->createFile(m_notebookId, QString(), QStringLiteral("test.md"));
  QVERIFY(!fileId.isEmpty());
}

void TestBuffer::cleanupTestCase() {
  delete m_bufferService;
  m_bufferService = nullptr;

  delete m_hookMgr;
  m_hookMgr = nullptr;

  delete m_notebookService;
  m_notebookService = nullptr;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestBuffer::cleanup() {
  // Close all open buffers between tests.
  QJsonArray buffers = m_bufferService->listBuffers();
  for (const auto &bufVal : buffers) {
    QString id = bufVal.toObject()[QStringLiteral("id")].toString();
    if (!id.isEmpty()) {
      m_bufferService->closeBuffer(id);
    }
  }
}

// ============ Buffer handle basics ============

void TestBuffer::testDefaultConstructor() {
  Buffer2 buf;
  QVERIFY(!buf.isValid());
  QVERIFY(buf.id().isEmpty());
  QVERIFY(!buf.nodeId().isValid());
}

void TestBuffer::testIsValid() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
}

void TestBuffer::testId() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(!buf.id().isEmpty());
}

void TestBuffer::testNodeId() {
  NodeIdentifier nodeId{m_notebookId, QStringLiteral("test.md")};
  Buffer2 buf = m_bufferService->openBuffer(nodeId);
  QVERIFY(buf.isValid());
  QCOMPARE(buf.nodeId().notebookId, m_notebookId);
  QCOMPARE(buf.nodeId().relativePath, QStringLiteral("test.md"));
  QCOMPARE(buf.nodeId(), nodeId);
}

// ============ Buffer via BufferService::openBuffer ============

void TestBuffer::testOpenReturnsValidBuffer() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(!buf.id().isEmpty());
}

void TestBuffer::testOpenCancelledByHook() {
  int hookId = m_hookMgr->addAction(
      HookNames::FileBeforeOpen, [](HookContext &p_ctx, const QVariantMap &) { p_ctx.cancel(); },
      10);

  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(!buf.isValid());

  m_hookMgr->removeAction(hookId);
}

// ============ Per-buffer content operations ============

void TestBuffer::testSetContentRaw() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QByteArray expected("Hello Buffer");
  QVERIFY(buf.setContentRaw(expected));
  QCOMPARE(buf.getContentRaw(), expected);
}

void TestBuffer::testSave() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("save me")));
  QVERIFY(buf.save());
}

void TestBuffer::testSaveCancelledByHook() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("should not save")));

  int hookId = m_hookMgr->addAction(
      HookNames::FileBeforeSave, [](HookContext &p_ctx, const QVariantMap &) { p_ctx.cancel(); },
      10);

  QVERIFY(!buf.save());

  m_hookMgr->removeAction(hookId);
}

void TestBuffer::testSaveFiresAfterHook() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("fire after")));

  bool afterFired = false;
  int hookId = m_hookMgr->addAction(
      HookNames::FileAfterSave,
      [&afterFired](HookContext &, const QVariantMap &) { afterFired = true; }, 10);

  QVERIFY(buf.save());
  QVERIFY(afterFired);

  m_hookMgr->removeAction(hookId);
}

void TestBuffer::testReload() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("reload content")));
  QVERIFY(buf.save());
  QVERIFY(buf.reload());
}

void TestBuffer::testGetContent() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QJsonObject content = buf.getContent();
  // May be empty or contain "content" key — just verify no crash.
  QVERIFY(content.isEmpty() || content.contains(QStringLiteral("content")));
}

void TestBuffer::testSetContent() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  // Use setContentRaw + getContentRaw for reliable round-trip.
  QByteArray expected("JSON round-trip");
  QVERIFY(buf.setContentRaw(expected));
  QCOMPARE(buf.getContentRaw(), expected);
}

// ============ Per-buffer state operations ============

void TestBuffer::testIsModified() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QVERIFY(buf.setContentRaw(QByteArray("modified")));
  QVERIFY(buf.isModified());

  QVERIFY(buf.save());
  QVERIFY(!buf.isModified());
}

void TestBuffer::testGetState() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QCOMPARE(buf.getState(), BufferState::Normal);
}

void TestBuffer::testGetBuffer() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QJsonObject bufInfo = buf.getBuffer();
  QVERIFY(!bufInfo.isEmpty());
}

// ============ Per-buffer asset operations ============

void TestBuffer::testInsertAssetRaw() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString relativePath =
      buf.insertAssetRaw(QStringLiteral("asset.bin"), QByteArray("\x01\x02\x03", 3));
  QVERIFY(!relativePath.isEmpty());
}

void TestBuffer::testInsertAsset() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("insert_asset_src.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("asset file") > 0);
  src.close();

  QString relativePath = buf.insertAsset(srcPath);
  QVERIFY(!relativePath.isEmpty());
}

void TestBuffer::testDeleteAsset() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString relativePath = buf.insertAssetRaw(QStringLiteral("to_delete.bin"), QByteArray("abc"));
  QVERIFY(!relativePath.isEmpty());
  QVERIFY(buf.deleteAsset(relativePath));
}

void TestBuffer::testGetAssetsFolder() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(!buf.getAssetsFolder().isEmpty());
}

// ============ Per-buffer attachment operations ============

void TestBuffer::testInsertAttachment() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_attach_src.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("attachment") > 0);
  src.close();

  QString filename = buf.insertAttachment(srcPath);
  QVERIFY(!filename.isEmpty());
}

void TestBuffer::testListAttachments() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_list_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("list") > 0);
  src.close();

  QString filename = buf.insertAttachment(srcPath);
  QVERIFY(!filename.isEmpty());

  QJsonArray attachments = buf.listAttachments();
  bool found = false;
  for (const auto &val : attachments) {
    if (val.toString() == filename) {
      found = true;
      break;
    }
  }
  QVERIFY(found);
}

void TestBuffer::testDeleteAttachment() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_del_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("delete") > 0);
  src.close();

  QString filename = buf.insertAttachment(srcPath);
  QVERIFY(!filename.isEmpty());
  QVERIFY(buf.deleteAttachment(filename));

  QJsonArray attachments = buf.listAttachments();
  bool found = false;
  for (const auto &val : attachments) {
    if (val.toString() == filename) {
      found = true;
      break;
    }
  }
  QVERIFY(!found);
}

void TestBuffer::testRenameAttachment() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_rename_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("rename") > 0);
  src.close();

  QString oldFilename = buf.insertAttachment(srcPath);
  QVERIFY(!oldFilename.isEmpty());

  QString newFilename = buf.renameAttachment(oldFilename, QStringLiteral("buf_renamed.txt"));
  QVERIFY(!newFilename.isEmpty());

  QJsonArray attachments = buf.listAttachments();
  bool foundOld = false;
  bool foundNew = false;
  for (const auto &val : attachments) {
    QString name = val.toString();
    if (name == oldFilename) {
      foundOld = true;
    }
    if (name == newFilename) {
      foundNew = true;
    }
  }
  QVERIFY(!foundOld);
  QVERIFY(foundNew);
}

void TestBuffer::testGetAttachmentsFolder() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());
  QVERIFY(!buf.getAttachmentsFolder().isEmpty());
}

void TestBuffer::testInsertAttachmentFiresHooks() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_hook_add_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("hook add") > 0);
  src.close();

  bool beforeFired = false;
  bool afterFired = false;
  AttachmentAddEvent beforeEvent;
  AttachmentAddEvent afterEvent;

  int beforeId = m_hookMgr->addAction<AttachmentAddEvent>(
      HookNames::AttachmentBeforeAdd,
      [&beforeFired, &beforeEvent](HookContext &, const AttachmentAddEvent &p_event) {
        beforeFired = true;
        beforeEvent = p_event;
      },
      10);

  int afterId = m_hookMgr->addAction<AttachmentAddEvent>(
      HookNames::AttachmentAfterAdd,
      [&afterFired, &afterEvent](HookContext &, const AttachmentAddEvent &p_event) {
        afterFired = true;
        afterEvent = p_event;
      },
      10);

  QString filename = buf.insertAttachment(srcPath);

  m_hookMgr->removeAction(beforeId);
  m_hookMgr->removeAction(afterId);

  QVERIFY(!filename.isEmpty());
  QVERIFY(beforeFired);
  QVERIFY(afterFired);
  QCOMPARE(beforeEvent.bufferId, buf.id());
  QCOMPARE(beforeEvent.sourcePath, srcPath);
  QVERIFY(beforeEvent.filename.isEmpty());
  QCOMPARE(afterEvent.bufferId, buf.id());
  QCOMPARE(afterEvent.sourcePath, srcPath);
  QCOMPARE(afterEvent.filename, filename);
}

void TestBuffer::testDeleteAttachmentHookCancel() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_hook_del_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("hook delete") > 0);
  src.close();

  QString filename = buf.insertAttachment(srcPath);
  QVERIFY(!filename.isEmpty());

  int hookId = m_hookMgr->addAction<AttachmentDeleteEvent>(
      HookNames::AttachmentBeforeDelete,
      [](HookContext &p_ctx, const AttachmentDeleteEvent &) { p_ctx.cancel(); }, 10);

  QVERIFY(!buf.deleteAttachment(filename));

  m_hookMgr->removeAction(hookId);

  QJsonArray attachments = buf.listAttachments();
  bool found = false;
  for (const auto &val : attachments) {
    if (val.toString() == filename) {
      found = true;
      break;
    }
  }
  QVERIFY(found);
}

void TestBuffer::testRenameAttachmentFiresHooks() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_hook_rename_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("hook rename") > 0);
  src.close();

  QString oldFilename = buf.insertAttachment(srcPath);
  QVERIFY(!oldFilename.isEmpty());

  bool beforeFired = false;
  bool afterFired = false;
  AttachmentRenameEvent beforeEvent;
  AttachmentRenameEvent afterEvent;

  int beforeId = m_hookMgr->addAction<AttachmentRenameEvent>(
      HookNames::AttachmentBeforeRename,
      [&beforeFired, &beforeEvent](HookContext &, const AttachmentRenameEvent &p_event) {
        beforeFired = true;
        beforeEvent = p_event;
      },
      10);

  int afterId = m_hookMgr->addAction<AttachmentRenameEvent>(
      HookNames::AttachmentAfterRename,
      [&afterFired, &afterEvent](HookContext &, const AttachmentRenameEvent &p_event) {
        afterFired = true;
        afterEvent = p_event;
      },
      10);

  QString requestedName = QStringLiteral("buf_hook_renamed.txt");
  QString actualName = buf.renameAttachment(oldFilename, requestedName);

  m_hookMgr->removeAction(beforeId);
  m_hookMgr->removeAction(afterId);

  QVERIFY(!actualName.isEmpty());
  QVERIFY(beforeFired);
  QVERIFY(afterFired);
  QCOMPARE(beforeEvent.bufferId, buf.id());
  QCOMPARE(beforeEvent.oldFilename, oldFilename);
  QCOMPARE(beforeEvent.newFilename, requestedName);
  QCOMPARE(afterEvent.bufferId, buf.id());
  QCOMPARE(afterEvent.oldFilename, oldFilename);
  QCOMPARE(afterEvent.newFilename, actualName);
}

void TestBuffer::testAttachmentChangedSignal() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  QSignalSpy spy(m_bufferService->asQObject(), SIGNAL(attachmentChanged(QString)));

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_signal_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("signal") > 0);
  src.close();

  QString filename = buf.insertAttachment(srcPath);
  QVERIFY(!filename.isEmpty());
  QCOMPARE(spy.count(), 1);

  QList<QVariant> args = spy.takeFirst();
  QCOMPARE(args.size(), 1);
  QCOMPARE(args[0].toString(), buf.id());
}

void TestBuffer::testHasAttachments() {
  Buffer2 buf =
      m_bufferService->openBuffer(NodeIdentifier{m_notebookId, QStringLiteral("test.md")});
  QVERIFY(buf.isValid());

  const QJsonArray existing = buf.listAttachments();
  for (const auto &val : existing) {
    const QString filename = val.toString();
    if (!filename.isEmpty()) {
      QVERIFY(buf.deleteAttachment(filename));
    }
  }

  QVERIFY(!buf.hasAttachments());

  QString srcPath = m_tempDir.filePath(QStringLiteral("buf_has_attach.txt"));
  QFile src(srcPath);
  QVERIFY(src.open(QIODevice::WriteOnly));
  QVERIFY(src.write("has") > 0);
  src.close();

  QString filename = buf.insertAttachment(srcPath);
  QVERIFY(!filename.isEmpty());
  QVERIFY(buf.hasAttachments());

  QVERIFY(buf.deleteAttachment(filename));
  QVERIFY(!buf.hasAttachments());
}

// ============ Invalid buffer guard ============

void TestBuffer::testInvalidBufferOperations() {
  Buffer2 buf; // Default-constructed, invalid.
  QVERIFY(!buf.isValid());

  // All operations should return safe defaults, not crash.
  QVERIFY(!buf.save());
  QVERIFY(!buf.reload());
  QVERIFY(buf.getContentRaw().isEmpty());
  QVERIFY(!buf.setContentRaw(QByteArray("fail")));
  QVERIFY(buf.getContent().isEmpty());
  QVERIFY(!buf.setContent(QStringLiteral("{}")));
  QCOMPARE(buf.getState(), BufferState::Normal);
  QVERIFY(!buf.isModified());
  QVERIFY(buf.getBuffer().isEmpty());
  QVERIFY(buf.insertAssetRaw(QStringLiteral("x"), QByteArray("y")).isEmpty());
  QVERIFY(buf.insertAsset(QStringLiteral("/tmp/x")).isEmpty());
  QVERIFY(!buf.deleteAsset(QStringLiteral("x")));
  QVERIFY(buf.getAssetsFolder().isEmpty());
  QVERIFY(buf.insertAttachment(QStringLiteral("/tmp/x")).isEmpty());
  QVERIFY(!buf.deleteAttachment(QStringLiteral("x")));
  QVERIFY(buf.renameAttachment(QStringLiteral("a"), QStringLiteral("b")).isEmpty());
  QVERIFY(buf.listAttachments().isEmpty());
  QVERIFY(buf.getAttachmentsFolder().isEmpty());
}

void TestBuffer::testProtectedOpenWhileMaintenanceBusy() {
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::None);
  buffers.setSyncWorkQueueManager(&queues);
  ReplacementObserver observer(buffers);
  const QByteArray password("protected-open-regression-password");
  auto setup = m_notebookService->prepareNotebookEncryption(m_notebookId, QString(), password);
  QVERIFY(setup.isValid());
  QString noteId;
  QCOMPARE(runNoteConversionWorker(queues, gate, m_notebookId,
                                   [&]() {
                                     auto error =
                                         m_notebookService->commitNotebookEncryption(setup);
                                     return error == VXCORE_OK
                                                ? m_notebookService->createEncryptedNote(
                                                      m_notebookId, QString(),
                                                      QStringLiteral("busy-protected.md"),
                                                      QStringLiteral("markdown"),
                                                      QByteArrayLiteral("protected body"), &noteId)
                                                : error;
                                   }),
           VXCORE_OK);
  const NodeIdentifier node{m_notebookId, QStringLiteral("busy-protected.md.vne")};
  QFile file(m_notebookService->buildAbsolutePath(node.notebookId, node.relativePath));
  QVERIFY(file.open(QIODevice::ReadOnly));
  const auto original = file.readAll();
  file.close();
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);

  // Same-notebook maintenance is busy, but a self-contained read does not migrate.
  auto maintenance = queues.tryAcquireMaintenance({m_notebookId});
  QVERIFY(maintenance);
  VxCoreError error = VXCORE_OK;
  QVERIFY(!buffers.openBuffer(node, FileOpenSettings(), &error).isValid());
  QCOMPARE(error, VXCORE_ERR_ENCRYPTION_LOCKED);
  QCOMPARE(observer.unlockRequests, 1);
  QCOMPARE(observer.protectedOpenNodes.constLast(), node);
  QCOMPARE(QtConcurrent::run([&]() {
             return m_notebookService->unlockNoteEncryption(node.notebookId, node.relativePath,
                                                            password);
           }).result(),
           VXCORE_OK);
  auto note = buffers.openBuffer(node, FileOpenSettings(), &error);
  QVERIFY(note.isValid());
  QCOMPARE(error, VXCORE_OK);
  QCOMPARE(note.getContentRaw(), QByteArrayLiteral("protected body"));
  QCOMPARE(observer.unlockRequests, 1);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), original);
  file.close();
  QVERIFY(buffers.closeBuffer(note.id()));
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
}

void TestBuffer::testProtectedOpenFailureDispatch() {
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::None);
  buffers.setSyncWorkQueueManager(&queues);
  ReplacementObserver observer(buffers);
  auto setup = m_notebookService->prepareNotebookEncryption(
      m_notebookId, QString(), QByteArrayLiteral("protected-open-errors-password"));
  QVERIFY(setup.isValid());
  QString noteId;
  QCOMPARE(runNoteConversionWorker(queues, gate, m_notebookId,
                                   [&]() {
                                     auto error =
                                         m_notebookService->commitNotebookEncryption(setup);
                                     return error == VXCORE_OK
                                                ? m_notebookService->createEncryptedNote(
                                                      m_notebookId, QString(),
                                                      QStringLiteral("failure-protected.md"),
                                                      QStringLiteral("markdown"),
                                                      QByteArrayLiteral("original body"), &noteId)
                                                : error;
                                   }),
           VXCORE_OK);
  const NodeIdentifier node{m_notebookId, QStringLiteral("failure-protected.md.vne")};
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
  VxCoreError error = VXCORE_OK;
  QStringList protectedPaths;
  QVERIFY(buffers.beginSyncApply(m_notebookId, &protectedPaths));
  const auto releaseApply = qScopeGuard([&]() { buffers.endSyncApply(m_notebookId, {}); });
  QVERIFY(!buffers.openBuffer(node, FileOpenSettings(), &error).isValid());
  QCOMPARE(error, VXCORE_ERR_SYNC_IN_PROGRESS);
  QCOMPARE(observer.unlockRequests, 1);
  QCOMPARE(observer.protectedOpenNodes.constLast(), node);
  buffers.endSyncApply(m_notebookId, {});

  const int cancelHook = hooks.addAction(
      HookNames::FileBeforeOpen,
      [](HookContext &context, const QVariantMap &) { context.cancel(); }, 10);
  QVERIFY(!buffers.openBuffer(node, FileOpenSettings(), &error).isValid());
  QCOMPARE(error, VXCORE_OK);
  QCOMPARE(observer.unlockRequests, 1);
  hooks.removeAction(cancelHook);
  QVERIFY(buffers.beginProtectedLocking());
  QVERIFY(!buffers.openBuffer(node, FileOpenSettings(), &error).isValid());
  QCOMPARE(error, VXCORE_ERR_ENCRYPTION_LOCKED);
  QCOMPARE(observer.unlockRequests, 1);
  buffers.cancelProtectedLocking();
  QVERIFY(!buffers.openBuffer(node, FileOpenSettings(), &error).isValid());
  QCOMPARE(error, VXCORE_ERR_ENCRYPTION_LOCKED);
  QCOMPARE(observer.unlockRequests, 2);

  QFile file(m_notebookService->buildAbsolutePath(node.notebookId, node.relativePath));
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const QByteArray malformed("invalid encrypted envelope");
  QCOMPARE(file.write(malformed), qint64(malformed.size()));
  file.close();
  QVERIFY(!buffers.openBuffer(node, FileOpenSettings(), &error).isValid());
  QCOMPARE(error, VXCORE_ERR_ENCRYPTION_FORMAT);
  QCOMPARE(observer.unlockRequests, 3);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), malformed);
}

void TestBuffer::testMixedNoteSaveWhileProtectedLocking() {
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  QString plainText = QStringLiteral("ordinary text while the vault locks");
  QString privateText = QStringLiteral("protected unsaved edit survives the lock barrier");
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::AutoSave);
  auto setup = m_notebookService->prepareNotebookEncryption(
      m_notebookId, QString(), QByteArrayLiteral("mixed-note-regression-password"));
  QVERIFY(setup.isValid());
  QString protectedId;
  {
    auto maintenance = queues.tryAcquireMaintenance({m_notebookId});
    QVERIFY(maintenance.isValid());
    NotebookIoGate::ScopedLock lock(gate, m_notebookId);
    QCOMPARE(m_notebookService->commitNotebookEncryption(setup), VXCORE_OK);
    QCOMPARE(m_notebookService->createEncryptedNote(
                 m_notebookId, QString(), QStringLiteral("mixed-private.md"),
                 QStringLiteral("markdown"), QByteArrayLiteral("original protected body"),
                 &protectedId),
             VXCORE_OK);
  }
  auto secret = buffers.openBufferByNodeId(protectedId);
  auto plain = buffers.openBuffer({m_notebookId, QStringLiteral("test.md")});
  QVERIFY(secret.isValid());
  QVERIFY(plain.isValid());
  const auto cleanup = qScopeGuard([&]() {
    buffers.cancelProtectedLocking();
    buffers.unregisterActiveWriter(secret.id(), 1);
    buffers.unregisterActiveWriter(plain.id(), 2);
    buffers.closeBuffer(secret.id());
    buffers.closeBuffer(plain.id());
    m_notebookService->lockAllEncryption();
  });
  buffers.registerActiveWriter(secret.id(), 1, [&]() { return privateText; });
  buffers.registerActiveWriter(plain.id(), 2, [&]() { return plainText; });
  buffers.markDirty(secret.id());
  buffers.markDirty(plain.id());
  QVERIFY(buffers.beginProtectedLocking());
  buffers.registerActiveWriter(secret.id(), 3,
                               []() { return QStringLiteral("stale sibling text"); });
  QVERIFY(!secret.setContentRaw(QByteArrayLiteral("rejected mutation")));
  buffers.syncNow(plain.id());
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(plain.id()), 10000);
  QFile publicFile(plain.resolvedPath());
  QVERIFY(publicFile.open(QIODevice::ReadOnly));
  QCOMPARE(publicFile.readAll(), plainText.toUtf8());
  publicFile.close();
  QString error;
  QVERIFY2(buffers.saveForSnapshot(secret.id(), 1000, &error), qPrintable(error));
  buffers.cancelProtectedLocking();
  QCOMPARE(secret.getContentRaw(), privateText.toUtf8());
  QFile ciphertext(secret.resolvedPath());
  QVERIFY(ciphertext.open(QIODevice::ReadOnly));
  QVERIFY(!ciphertext.readAll().contains(privateText.toUtf8()));
  ciphertext.close();
  buffers.unregisterActiveWriter(secret.id(), 1);
  QVERIFY(buffers.closeBuffer(secret.id()));
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
  plainText += QStringLiteral(" and after all keys are released");
  buffers.markDirty(plain.id());
  buffers.syncNow(plain.id());
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(plain.id()), 10000);
  QVERIFY(publicFile.open(QIODevice::ReadOnly));
  QCOMPARE(publicFile.readAll(), plainText.toUtf8());
}

void TestBuffer::testEncryptedBodyKeepsAssetsPlaintext() {
  const auto notebookId = m_notebookService->createNotebook(
      m_tempDir.filePath(QStringLiteral("body-only-assets")),
      QStringLiteral("{\"name\":\"Body-only assets\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::None);
  auto setup = m_notebookService->prepareNotebookEncryption(
      notebookId, QString(), QByteArrayLiteral("body-only-asset-password"));
  QVERIFY(setup.isValid());
  QString noteId;
  const QByteArray body("the note body alone is secret");
  {
    auto maintenance = queues.tryAcquireMaintenance({notebookId});
    QVERIFY(maintenance.isValid());
    NotebookIoGate::ScopedLock lock(gate, notebookId);
    QCOMPARE(m_notebookService->commitNotebookEncryption(setup), VXCORE_OK);
    QCOMPARE(m_notebookService->createEncryptedNote(notebookId, QString(),
                                                    QStringLiteral("assets.md"),
                                                    QStringLiteral("markdown"), body, &noteId),
             VXCORE_OK);
  }
  auto note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  const auto cleanup = qScopeGuard([&]() {
    buffers.cancelProtectedLocking();
    buffers.closeBuffer(note.id());
    m_notebookService->lockAllEncryption();
  });
  const QByteArray imageBytes("ordinary image asset bytes");
  const auto image = note.insertAssetRaw(QStringLiteral("image.png"), imageBytes);
  QVERIFY(!image.isEmpty());
  QVERIFY(!image.startsWith(QLatin1String("vxasset:")));
  const auto imagePath = QDir(note.getResourceBasePath()).filePath(image);
  QFile imageFile(imagePath);
  QVERIFY(imageFile.open(QIODevice::ReadOnly));
  QCOMPARE(imageFile.readAll(), imageBytes);
  imageFile.close();

  const auto sourcePath = m_tempDir.filePath(QStringLiteral("receipt.txt"));
  QFile source(sourcePath);
  QVERIFY(source.open(QIODevice::WriteOnly));
  const QByteArray attachmentBytes("ordinary attachment bytes");
  QCOMPARE(source.write(attachmentBytes), qint64(attachmentBytes.size()));
  source.close();
  const auto filename = note.insertAttachment(sourcePath);
  QCOMPARE(filename, QStringLiteral("receipt.txt"));
  QCOMPARE(note.listAttachments(), QJsonArray{filename});
  const auto renamed = note.renameAttachment(filename, QStringLiteral("renamed.txt"));
  QCOMPARE(renamed, QStringLiteral("renamed.txt"));
  const auto attachmentPath = QDir(note.getAttachmentsFolder()).filePath(renamed);
  QFile attachment(attachmentPath);
  QVERIFY(attachment.open(QIODevice::ReadOnly));
  QCOMPARE(attachment.readAll(), attachmentBytes);
  attachment.close();
  QCOMPARE(note.getContentRaw(), body);

  // The body lock barrier does not turn existing plaintext assets into encrypted resources.
  QVERIFY(buffers.beginProtectedLocking());
  VxCoreError error;
  QCOMPARE(note.readResource(image, &error), imageBytes);
  QCOMPARE(error, VXCORE_OK);
  QCOMPARE(note.listAttachments(), QJsonArray{renamed});
  buffers.cancelProtectedLocking();

  const auto node = note.nodeId();
  QVERIFY(buffers.closeBuffer(note.id()));
  FileOpenSettings settings;
  settings.m_readOnly = true;
  note = buffers.openBuffer(node, settings);
  QVERIFY(note.isValid());
  QVERIFY(note.isReadOnly());
  QVERIFY(note.insertAssetRaw(QStringLiteral("blocked.png"), imageBytes).isEmpty());
  QVERIFY(note.insertAttachment(sourcePath).isEmpty());
  QVERIFY(!note.deleteAsset(image));
  QVERIFY(!note.deleteAttachment(renamed));
  QVERIFY(note.renameAttachment(renamed, QStringLiteral("blocked.txt")).isEmpty());
  QCOMPARE(note.readResource(image), imageBytes);
  QVERIFY(QFileInfo::exists(attachmentPath));

  QVERIFY(buffers.closeBuffer(note.id()));
  note = buffers.openBuffer(node);
  QVERIFY(note.isValid());
  QVERIFY(note.deleteAttachment(renamed));
  QVERIFY(!QFileInfo::exists(attachmentPath));
  QVERIFY(note.deleteAsset(image));
  QVERIFY(!QFileInfo::exists(imagePath));
}

void TestBuffer::testEncryptedNoteConversionCancellationKeepsWriter() {
  const auto notebookId = m_notebookService->createNotebook(
      m_tempDir.filePath(QStringLiteral("conversion-cancel")),
      QStringLiteral("{\"name\":\"Conversion cancellation\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  const QByteArray password("conversion-cancel-password");
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  QString editor = QStringLiteral("dirty writer before cancellation\r\n");
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::AutoSave);
  PreparedNotebookEncryption setup;
  QCOMPARE(QtConcurrent::run([&]() {
             setup = m_notebookService->prepareNotebookEncryption(notebookId, QString(), password);
             return setup.m_error;
           }).result(),
           VXCORE_OK);
  QString noteId;
  QCOMPARE(runNoteConversionWorker(
               queues, gate, notebookId,
               [&]() {
                 const auto error = m_notebookService->commitNotebookEncryption(setup);
                 return error == VXCORE_OK ? m_notebookService->createEncryptedNote(
                                                 notebookId, QString(), QStringLiteral("cancel.md"),
                                                 QStringLiteral("markdown"),
                                                 QByteArrayLiteral("persisted body"), &noteId)
                                           : error;
               }),
           VXCORE_OK);
  auto note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QVERIFY(note.isEncrypted());
  QCOMPARE(note.getContentRaw(), QByteArrayLiteral("persisted body"));
  const auto sourcePath = note.resolvedPath();
  const auto ciphertext = readReplacementFile(sourcePath);
  const auto cleanup = qScopeGuard([&]() {
    buffers.endNoteConversion(note.id(), false);
    buffers.cancelProtectedLocking();
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
    m_notebookService->lockAllEncryption();
  });
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  QByteArray captured;
  QVERIFY(buffers.beginProtectedLocking());
  QVERIFY(!buffers.beginNoteConversion(note.id(), &captured));
  QVERIFY(buffers.isDirty(note.id()));
  QCOMPARE(readReplacementFile(sourcePath), ciphertext);
  buffers.cancelProtectedLocking();

  {
    QVERIFY(buffers.beginProtectedOperation());
    const auto operation = qScopeGuard([&]() { buffers.endProtectedOperation(); });
    QVERIFY(!buffers.isNoteConversionWritable(note.id()));
    QVERIFY(buffers.beginNoteConversion(note.id(), &captured));
    QCOMPARE(captured, editor.toUtf8());
    QVERIFY(note.isReadOnly());
    QVERIFY(buffers.isNoteConversionWritable(note.id()));
    buffers.endNoteConversion(note.id(), false);
    QVERIFY(!buffers.isNoteConversionWritable(note.id()));
    QVERIFY(!note.isReadOnly());
    QVERIFY(buffers.isDirty(note.id()));
    QCOMPARE(readReplacementFile(sourcePath), ciphertext);

    // Cancellation restores the live callback, not a frozen copy of its old text.
    editor = QStringLiteral("writer changed after cancellation\r\n");
    buffers.markDirty(note.id());
    ReplacementGateBarrier barrier(gate, notebookId);
    const auto releaseBarrier = qScopeGuard([&]() { barrier.release(); });
    buffers.syncNow(note.id());
    QVERIFY(buffers.isSaveQueueBusy(note.id()));
    editor = QStringLiteral("latest writer while the earlier save is held\r\n");
    buffers.markDirty(note.id());
    QVERIFY(!buffers.beginNoteConversion(note.id(), &captured));
    QVERIFY(!note.isReadOnly());
    QVERIFY(buffers.isDirty(note.id()));
    barrier.release();
    QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(buffers.protectedBufferOperationsIdle(note.id()), 10000);
    buffers.syncNow(note.id());
    QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 10000);
    QTRY_VERIFY_WITH_TIMEOUT(buffers.protectedBufferOperationsIdle(note.id()), 10000);
    QVERIFY(!buffers.isDirty(note.id()));
  }
  buffers.unregisterActiveWriter(note.id(), 1);
  QVERIFY(buffers.closeBuffer(note.id()));
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
  QCOMPARE(QtConcurrent::run([&]() {
             return m_notebookService->unlockNoteEncryption(
                 notebookId, QStringLiteral("cancel.md.vne"), password);
           }).result(),
           VXCORE_OK);
  note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QVERIFY(note.isEncrypted());
  QCOMPARE(note.getContentRaw(), editor.toUtf8());
}

void TestBuffer::testEncryptedNoteConversionPublishesCurrentWriter() {
  const auto notebookId = m_notebookService->createNotebook(
      m_tempDir.filePath(QStringLiteral("conversion-writer")),
      QStringLiteral("{\"name\":\"Conversion writer\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  const QByteArray password("conversion-writer-password");
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  PreparedNotebookEncryption setup;
  QCOMPARE(QtConcurrent::run([&]() {
             setup = m_notebookService->prepareNotebookEncryption(notebookId, QString(), password);
             return setup.m_error;
           }).result(),
           VXCORE_OK);
  QCOMPARE(
      runNoteConversionWorker(queues, gate, notebookId,
                              [&]() { return m_notebookService->commitNotebookEncryption(setup); }),
      VXCORE_OK);
  auto *gb18030 = QTextCodec::codecForName("GB18030");
  QVERIFY(gb18030);
  const QStringList writers = {QStringLiteral("current dirty writer\r\n"), QString(),
                               QStringLiteral("\u4F60\u597D current writer\r\n")};
  for (int index = 0; index < writers.size(); ++index) {
    const auto filename = QStringLiteral("writer-%1.md").arg(index);
    const auto encoding = index == 2 ? QStringLiteral("GB18030") : QStringLiteral("UTF-8");
    QString editor = writers[index];
    BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::AutoSave);
    const auto expected = index == 2 ? gb18030->fromUnicode(editor) : editor.toUtf8();
    if (index > 0) {
      QCOMPARE(QtConcurrent::run([&]() {
                 setup =
                     m_notebookService->prepareNotebookEncryption(notebookId, QString(), password);
                 return setup.m_error;
               }).result(),
               VXCORE_OK);
      QCOMPARE(runNoteConversionWorker(
                   queues, gate, notebookId,
                   [&]() { return m_notebookService->commitNotebookEncryption(setup); }),
               VXCORE_OK);
    }
    QString noteId;
    QCOMPARE(runNoteConversionWorker(queues, gate, notebookId,
                                     [&]() {
                                       return m_notebookService->createEncryptedNote(
                                           notebookId, QString(), filename,
                                           QStringLiteral("markdown"),
                                           QByteArrayLiteral("different nonempty persisted body"),
                                           &noteId);
                                     }),
             VXCORE_OK);
    auto note = buffers.openBufferByNodeId(noteId);
    QVERIFY(note.isValid());
    QVERIFY(note.isEncrypted());
    QCOMPARE(note.getContentRaw(), QByteArrayLiteral("different nonempty persisted body"));
    QVERIFY(note.setContentRaw(QByteArrayLiteral("different core-only body")));
    QVERIFY(note.setEncoding(encoding));
    buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
    buffers.markDirty(note.id());
    const auto sourcePath = note.resolvedPath();
    const auto sourceSha256 =
        QCryptographicHash::hash(readReplacementFile(sourcePath), QCryptographicHash::Sha256)
            .toHex();
    const auto sourceNode = note.nodeId();
    const auto cleanup = qScopeGuard([&]() {
      buffers.endNoteConversion(note.id(), false);
      buffers.cancelProtectedLocking();
      buffers.shutdown();
      buffers.unregisterActiveWriter(note.id(), 1);
      buffers.closeBuffer(note.id());
      m_notebookService->lockAllEncryption();
    });
    QString targetPath;
    {
      QVERIFY(buffers.beginProtectedOperation());
      const auto operation = qScopeGuard([&]() { buffers.endProtectedOperation(); });
      QByteArray captured;
      QVERIFY(buffers.beginNoteConversion(note.id(), &captured));
      QCOMPARE(captured, expected);
      // &captured remains nonnull for the empty-writer case: persisted bytes must not win.
      QCOMPARE(runNoteConversionWorker(queues, gate, notebookId,
                                       [&]() {
                                         return m_notebookService->unprotectNote(
                                             sourceNode, &captured, sourceSha256, &targetPath);
                                       }),
               VXCORE_OK);
      buffers.endNoteConversion(note.id(), true);
      QVERIFY(buffers.closeBuffer(note.id()));
    }
    QCOMPARE(targetPath, filename);
    QVERIFY(!QFileInfo::exists(sourcePath));
    note = buffers.openBufferByNodeId(noteId);
    QVERIFY(note.isValid());
    QVERIFY(!note.isEncrypted());
    QCOMPARE(note.nodeId().relativePath, filename);
    QVERIFY(QFileInfo::exists(note.resolvedPath()));
    QCOMPARE(QFileInfo(note.resolvedPath()).size(), qint64(expected.size()));
    QCOMPARE(readReplacementFile(note.resolvedPath()), expected);
    QCOMPARE(note.getContentRaw(), expected);

    // Encoding is transient; restore the captured view setting on the new ordinary handle.
    QVERIFY(note.setEncoding(encoding));
    QCOMPARE(buffers.decodeContent(note.id(), note.getContentRaw()), editor);
    buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
    editor += QStringLiteral("normal save after conversion\r\n");
    buffers.markDirty(note.id());
    buffers.syncNow(note.id());
    QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 10000);
    QCOMPARE(readReplacementFile(note.resolvedPath()),
             index == 2 ? gb18030->fromUnicode(editor) : editor.toUtf8());
    QVERIFY(buffers.beginProtectedLocking());
    QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
    QVERIFY(note.isValid());
    QVERIFY(!note.isReadOnly());
    editor += QStringLiteral("normal save after Lock All\r\n");
    buffers.markDirty(note.id());
    buffers.syncNow(note.id());
    QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 10000);
    QCOMPARE(readReplacementFile(note.resolvedPath()),
             index == 2 ? gb18030->fromUnicode(editor) : editor.toUtf8());
    QVERIFY(!buffers.isDirty(note.id()));
    buffers.cancelProtectedLocking();
  }
}

void TestBuffer::testUnloadedEncryptedNoteConversionKeepsPersistedBody() {
  const auto notebookId = m_notebookService->createNotebook(
      m_tempDir.filePath(QStringLiteral("conversion-placeholder")),
      QStringLiteral("{\"name\":\"Conversion placeholder\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  const QByteArray password("conversion-placeholder-password");
  const QByteArray body("persisted nonempty body\r\nwith another line\r\n");
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  PreparedNotebookEncryption setup;
  QCOMPARE(QtConcurrent::run([&]() {
             setup = m_notebookService->prepareNotebookEncryption(notebookId, QString(), password);
             return setup.m_error;
           }).result(),
           VXCORE_OK);
  QString noteId;
  QString dirtyNoteId;
  QCOMPARE(runNoteConversionWorker(
               queues, gate, notebookId,
               [&]() {
                 auto error = m_notebookService->commitNotebookEncryption(setup);
                 if (error == VXCORE_OK) {
                   error = m_notebookService->createEncryptedNote(
                       notebookId, QString(), QStringLiteral("placeholder.md"),
                       QStringLiteral("markdown"), body, &noteId);
                 }
                 return error == VXCORE_OK
                            ? m_notebookService->createEncryptedNote(
                                  notebookId, QString(), QStringLiteral("dirty-placeholder.md"),
                                  QStringLiteral("markdown"), body, &dirtyNoteId)
                            : error;
               }),
           VXCORE_OK);
  QString bufferId;
  QString dirtyBufferId;
  {
    const auto note = m_bufferService->openBufferByNodeId(noteId);
    const auto dirty = m_bufferService->openBufferByNodeId(dirtyNoteId);
    QVERIFY(note.isValid());
    QVERIFY(dirty.isValid());
    QCOMPARE(note.getContentRaw(), body);
    bufferId = note.id();
    dirtyBufferId = dirty.id();
  }
  char *configJson = nullptr;
  QCOMPARE(vxcore_context_get_config(m_context, &configJson), VXCORE_OK);
  const auto originalConfig = QByteArray(configJson);
  vxcore_string_free(configJson);
  const bool recoverSession = QJsonDocument::fromJson(originalConfig)
                                  .object()
                                  .value(QStringLiteral("recoverLastSession"))
                                  .toBool();
  const auto restoreConfiguration = qScopeGuard([&]() {
    if (m_context) {
      vxcore_context_update_config(m_context, recoverSession ? "{\"recoverLastSession\":true}"
                                                             : "{\"recoverLastSession\":false}");
    }
  });
  QCOMPARE(vxcore_context_update_config(m_context, "{\"recoverLastSession\":true}"), VXCORE_OK);

  // Recreate the real context, rather than opening/loading a buffer to mimic a restored tab.
  delete m_bufferService;
  m_bufferService = nullptr;
  delete m_hookMgr;
  m_hookMgr = nullptr;
  delete m_notebookService;
  m_notebookService = nullptr;
  const auto shutdownError = vxcore_prepare_shutdown(m_context);
  vxcore_context_destroy(m_context);
  m_context = nullptr;
  const auto createError = vxcore_context_create(nullptr, &m_context);
  m_notebookService = new NotebookCoreService(m_context, this);
  m_hookMgr = new HookManager(this);
  m_bufferService = new BufferService(m_context, m_hookMgr, AutoSavePolicy::AutoSave, this);
  QCOMPARE(createError, VXCORE_OK);
  QCOMPARE(shutdownError, VXCORE_OK);
  QVERIFY(
      !m_notebookService->encryptionStatus(notebookId).value(QStringLiteral("unlocked")).toBool());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::None);
  auto note = buffers.getBufferHandle(bufferId);
  auto dirty = buffers.getBufferHandle(dirtyBufferId);
  QVERIFY(note.isValid());
  QVERIFY(dirty.isValid());
  QVERIFY(note.isEncrypted());
  QVERIFY(dirty.isEncrypted());
  QVERIFY(note.editorType().isEmpty());
  QVERIFY(dirty.editorType().isEmpty());
  const auto sourceNode = note.nodeId();
  const auto sourcePath = note.resolvedPath();
  const auto ciphertext = readReplacementFile(sourcePath);
  const auto dirtyPath = dirty.resolvedPath();
  const auto dirtyCiphertext = readReplacementFile(dirtyPath);
  const auto sourceSha256 =
      QCryptographicHash::hash(ciphertext, QCryptographicHash::Sha256).toHex();
  const auto cleanup = qScopeGuard([&]() {
    buffers.endNoteConversion(note.id(), false);
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
    buffers.closeBuffer(dirty.id());
    m_notebookService->lockAllEncryption();
  });
  QString targetPath;
  {
    QVERIFY(buffers.beginProtectedOperation());
    const auto operation = qScopeGuard([&]() { buffers.endProtectedOperation(); });
    QCOMPARE(QtConcurrent::run([&]() {
               return m_notebookService->unlockNoteEncryption(notebookId, sourceNode.relativePath,
                                                              password);
             }).result(),
             VXCORE_OK);
    QVERIFY(note.editorType().isEmpty());
    const QString writer = QStringLiteral("a writer cannot be silently discarded");
    buffers.registerActiveWriter(note.id(), 1, [&]() { return writer; });
    QVERIFY(!buffers.beginNoteConversion(note.id(), nullptr));
    QVERIFY(!note.isReadOnly());
    QString retainedWriter;
    QVERIFY(buffers.captureActiveWriterContent(note.id(), &retainedWriter));
    QCOMPARE(retainedWriter, writer);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.markDirty(dirty.id());
    QVERIFY(!buffers.beginNoteConversion(dirty.id(), nullptr));
    QVERIFY(buffers.isDirty(dirty.id()));
    QVERIFY(!dirty.isReadOnly());
    QCOMPARE(readReplacementFile(dirtyPath), dirtyCiphertext);
    QVERIFY(buffers.beginNoteConversion(note.id(), nullptr));
    QVERIFY(note.editorType().isEmpty());
    QCOMPARE(readReplacementFile(sourcePath), ciphertext);
    QCOMPARE(runNoteConversionWorker(queues, gate, notebookId,
                                     [&]() {
                                       return m_notebookService->unprotectNote(
                                           sourceNode, nullptr, sourceSha256, &targetPath);
                                     }),
             VXCORE_OK);
    buffers.endNoteConversion(note.id(), true);
    QVERIFY(buffers.closeBuffer(note.id()));
    QVERIFY(buffers.closeBuffer(dirty.id()));
  }
  QCOMPARE(targetPath, QStringLiteral("placeholder.md"));
  QVERIFY(!QFileInfo::exists(sourcePath));
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
  note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QVERIFY(!note.isEncrypted());
  QCOMPARE(note.nodeId().relativePath, targetPath);
  QCOMPARE(note.getContentRaw(), body);
  QCOMPARE(readReplacementFile(note.resolvedPath()), body);
  QVERIFY(note.setContentRaw(QByteArrayLiteral("normal edit without any unlocked key")));
  QVERIFY(note.save());
  QCOMPARE(readReplacementFile(note.resolvedPath()),
           QByteArrayLiteral("normal edit without any unlocked key"));
}

void TestBuffer::testPlainNoteConversionStillPublishesCurrentWriter() {
  const auto notebookId = m_notebookService->createNotebook(
      m_tempDir.filePath(QStringLiteral("conversion-plain")),
      QStringLiteral("{\"name\":\"Ordinary conversion\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  const auto noteId =
      m_notebookService->createFile(notebookId, QString(), QStringLiteral("ordinary.md"));
  QVERIFY(!noteId.isEmpty());
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  QString editor = QStringLiteral("current ordinary writer, not disk or core\r\n");
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::AutoSave);
  const QByteArray password("ordinary-conversion-password");
  PreparedNotebookEncryption setup;
  QCOMPARE(QtConcurrent::run([&]() {
             setup = m_notebookService->prepareNotebookEncryption(notebookId, QString(), password);
             return setup.m_error;
           }).result(),
           VXCORE_OK);
  QCOMPARE(
      runNoteConversionWorker(queues, gate, notebookId,
                              [&]() { return m_notebookService->commitNotebookEncryption(setup); }),
      VXCORE_OK);
  auto note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QVERIFY(!note.isEncrypted());
  QVERIFY(note.editorType().isEmpty());
  QVERIFY(note.setContentRaw(QByteArrayLiteral("ordinary disk body")));
  QVERIFY(note.save());
  QVERIFY(note.setContentRaw(QByteArrayLiteral("different core-only ordinary body")));
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  const auto sourcePath = note.resolvedPath();
  const auto sourceNode = note.nodeId();
  const auto sourceSha256 =
      QCryptographicHash::hash(readReplacementFile(sourcePath), QCryptographicHash::Sha256).toHex();
  const auto cleanup = qScopeGuard([&]() {
    buffers.endNoteConversion(note.id(), false);
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
    m_notebookService->lockAllEncryption();
  });
  QVERIFY(!buffers.beginNoteConversion(note.id(), nullptr));
  QVERIFY(buffers.isDirty(note.id()));
  QByteArray captured;
  // Ordinary capture deliberately has no beginProtectedOperation() scope or authenticated editor.
  QVERIFY(!buffers.isNoteConversionWritable(note.id()));
  QVERIFY(buffers.beginNoteConversion(note.id(), &captured));
  QCOMPARE(captured, editor.toUtf8());
  QVERIFY(note.isReadOnly());
  QVERIFY(buffers.isNoteConversionWritable(note.id()));
  QVERIFY(!note.save());
  QCOMPARE(readReplacementFile(sourcePath), QByteArrayLiteral("ordinary disk body"));
  QString targetPath;
  QCOMPARE(runNoteConversionWorker(queues, gate, notebookId,
                                   [&]() {
                                     return m_notebookService->protectNote(
                                         sourceNode, captured, sourceSha256, &targetPath);
                                   }),
           VXCORE_OK);
  buffers.endNoteConversion(note.id(), true);
  QVERIFY(buffers.closeBuffer(note.id()));
  QCOMPARE(targetPath, QStringLiteral("ordinary.md.vne"));
  QVERIFY(!QFileInfo::exists(sourcePath));
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);
  QCOMPARE(QtConcurrent::run([&]() {
             return m_notebookService->unlockNoteEncryption(notebookId, targetPath, password);
           }).result(),
           VXCORE_OK);
  note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QVERIFY(note.isEncrypted());
  QCOMPARE(note.nodeId().relativePath, targetPath);
  QCOMPARE(note.editorType(), QStringLiteral("markdown"));
  QCOMPARE(note.getContentRaw(), editor.toUtf8());
}

void TestBuffer::testNoteConversionRejectsReadOnlyUpgrade() {
  const QString path = QStringLiteral("conversion-read-only.md");
  QVERIFY(!m_notebookService->createFile(m_notebookId, QString(), path).isEmpty());
  auto note = m_bufferService->openBuffer({m_notebookId, path});
  QVERIFY(note.isValid());
  const auto cleanup = qScopeGuard([&]() {
    m_bufferService->endNoteConversion(note.id(), false);
    m_bufferService->closeBuffer(note.id());
  });
  const QByteArray original("read-only conversion must preserve these bytes");
  QVERIFY(note.setContentRaw(original));
  QVERIFY(note.save());
  const auto sourcePath = note.resolvedPath();
  QVERIFY(!m_bufferService->isNoteConversionWritable(QString()));
  QVERIFY(!m_bufferService->isNoteConversionWritable(note.id()));

  QByteArray captured;
  QVERIFY(m_bufferService->beginNoteConversion(note.id(), &captured));
  QVERIFY(m_bufferService->isNoteConversionWritable(note.id()));
  QCOMPARE(captured, original);
  // A real read-only override acquired during confirmation must not be mistaken
  // for the conversion's temporary editing freeze.
  const auto readOnly = m_bufferService->getBufferHandle(note.id(), true);
  QVERIFY(readOnly.isReadOnly());
  QVERIFY(!m_bufferService->isNoteConversionWritable(note.id()));
  QVERIFY(!note.save());
  m_bufferService->endNoteConversion(note.id(), false);
  QVERIFY(!m_bufferService->isNoteConversionWritable(note.id()));
  QVERIFY(note.isReadOnly());
  QVERIFY(!m_bufferService->beginNoteConversion(note.id(), &captured));
  QVERIFY(!note.save());
  QCOMPARE(readReplacementFile(sourcePath), original);
  QVERIFY(m_bufferService->closeBuffer(note.id()));
  QVERIFY(!m_bufferService->isNoteConversionWritable(note.id()));
}

void TestBuffer::testRejectedWriterSnapshots_data() {
  QTest::addColumn<bool>("encrypted");
  QTest::addColumn<bool>("unknownException");
  QTest::newRow("ordinary-standard") << false << false;
  QTest::newRow("ordinary-unknown") << false << true;
  QTest::newRow("protected-standard") << true << false;
  QTest::newRow("protected-unknown") << true << true;
}

void TestBuffer::testRejectedWriterSnapshots() {
  QFETCH(bool, encrypted);
  QFETCH(bool, unknownException);
  const auto notebookId = m_notebookService->createNotebook(
      m_tempDir.filePath(QStringLiteral("snapshot-rejection-%1")
                             .arg(QString::fromLatin1(QTest::currentDataTag()))),
      QStringLiteral("{\"name\":\"Rejected writer snapshot\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  const QByteArray original("persisted body before the rejected native draft\n");
  const QString corrected = QStringLiteral("corrected native draft saved normally\n");
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  HookManager hooks;
  int afterSaves = 0;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::AutoSave);
  Buffer2 note;
  const auto cleanup = qScopeGuard([&]() {
    buffers.endNoteConversion(note.id(), false);
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    if (note.isValid())
      buffers.closeBuffer(note.id());
    if (encrypted)
      m_notebookService->lockAllEncryption();
  });
  QString noteId;
  if (encrypted) {
    PreparedNotebookEncryption setup;
    QCOMPARE(QtConcurrent::run([&]() {
               setup = m_notebookService->prepareNotebookEncryption(
                   notebookId, QString(), QByteArrayLiteral("snapshot-rejection-password"));
               return setup.m_error;
             }).result(),
             VXCORE_OK);
    QCOMPARE(runNoteConversionWorker(
                 queues, gate, notebookId,
                 [&]() {
                   const auto error = m_notebookService->commitNotebookEncryption(setup);
                   return error == VXCORE_OK
                              ? m_notebookService->createEncryptedNote(
                                    notebookId, QString(), QStringLiteral("snapshot.md"),
                                    QStringLiteral("markdown"), original, &noteId)
                              : error;
                 }),
             VXCORE_OK);
  } else {
    noteId = m_notebookService->createFile(notebookId, QString(), QStringLiteral("snapshot.md"));
    QVERIFY(!noteId.isEmpty());
  }
  note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QCOMPARE(note.isEncrypted(), encrypted);
  if (!encrypted) {
    QVERIFY(note.setContentRaw(original));
    QVERIFY(note.save());
  }
  QCOMPARE(note.getContentRaw(), original);
  const auto path = note.resolvedPath();
  const auto persisted = readReplacementFile(path);
  const auto savedRevision = buffers.lastSavedRevision(note.id());
  const auto coreRevision = note.getRevision();
  hooks.addAction(
      HookNames::FileAfterSave, [&](HookContext &, const QVariantMap &) { ++afterSaves; }, 10);
  QSignalSpy synced(buffers.asQObject(), SIGNAL(bufferContentSynced(QString)));
  QSignalSpy saved(buffers.asQObject(), SIGNAL(bufferAutoSaved(QString)));
  QSignalSpy failed(buffers.asQObject(), SIGNAL(bufferAutoSaveFailed(QString)));
  QSignalSpy errors(buffers.asQObject(), SIGNAL(saveError(QString, QString)));
  QVERIFY(synced.isValid());
  QVERIFY(saved.isValid());
  QVERIFY(failed.isValid());
  QVERIFY(errors.isValid());
  const ContentFetchCallback rejected = [unknownException]() -> QString {
    if (unknownException)
      throw 17;
    throw std::runtime_error("native draft rejected");
  };
  buffers.registerActiveWriter(note.id(), 1, rejected);
  buffers.markDirty(note.id());
  const auto dirtyRevision = buffers.currentRevision(note.id());
  QVERIFY(dirtyRevision > savedRevision);

  QString text = QStringLiteral("stale output must not survive failure");
  QString error;
  QVERIFY(!BufferService::fetchEditorContent(rejected, &text, &error));
  QVERIFY(text.isEmpty());
  QVERIFY(!error.isEmpty());
  QVERIFY(!buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), original);
  // Cover both the in-memory manual-save preparation and queued autosave policy.
  buffers.setAutoSavePolicy(AutoSavePolicy::None);
  QVERIFY(!buffers.syncNow(note.id()));
  QVERIFY(buffers.isDirty(note.id()));
  buffers.setAutoSavePolicy(AutoSavePolicy::AutoSave);
  QVERIFY(!buffers.syncNow(note.id()));
  QVERIFY(buffers.isDirty(note.id()));
  text = QStringLiteral("stale export snapshot");
  QVERIFY(!buffers.captureActiveWriterContent(note.id(), &text));
  QVERIFY(text.isEmpty());
  error.clear();
  QVERIFY(!buffers.saveForSnapshot(note.id(), 1000, &error));
  QVERIFY(!error.isEmpty());
  {
    if (encrypted)
      QVERIFY(buffers.beginProtectedOperation());
    const auto operation = qScopeGuard([&]() {
      if (encrypted)
        buffers.endProtectedOperation();
    });
    QByteArray body;
    QVERIFY(!buffers.beginNoteConversion(note.id(), &body));
    QVERIFY(!note.isReadOnly());
    QVERIFY(buffers.isDirty(note.id()));
    // A missing writer would make pull succeed with stale raw bytes.
    QVERIFY(!buffers.pullActiveWriterContent(note.id()));
  }
  QCOMPARE(note.getContentRaw(), original);
  QCOMPARE(readReplacementFile(path), persisted);
  QCOMPARE(note.getRevision(), coreRevision);
  QCOMPARE(buffers.currentRevision(note.id()), dirtyRevision);
  QCOMPARE(buffers.lastSavedRevision(note.id()), savedRevision);
  QCOMPARE(synced.count(), 0);
  QCOMPARE(saved.count(), 0);
  QCOMPARE(afterSaves, 0);
  QVERIFY(!buffers.isSaveQueueBusy(note.id()));

  // Let the real shared timer subtract its dirty set and attempt the failing capture.
  // No direct slot invocation, timer replacement, or new markDirty() masks a lost retry.
  const auto failuresBeforeTick = failed.count();
  const auto errorsBeforeTick = errors.count();
  QTRY_VERIFY_WITH_TIMEOUT(failed.count() > failuresBeforeTick, 10000);
  QVERIFY(errors.count() > errorsBeforeTick);
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(!buffers.isSaveQueueBusy(note.id()));
  QCOMPARE(note.getContentRaw(), original);
  QCOMPARE(readReplacementFile(path), persisted);
  QCOMPARE(note.getRevision(), coreRevision);
  QCOMPARE(buffers.currentRevision(note.id()), dirtyRevision);
  QCOMPARE(buffers.lastSavedRevision(note.id()), savedRevision);
  QCOMPARE(synced.count(), 0);
  QCOMPARE(saved.count(), 0);
  QCOMPARE(afterSaves, 0);

  buffers.registerActiveWriter(note.id(), 1, [corrected]() { return corrected; });
  // A second reservation proves the failed conversion released its freeze and writer.
  {
    if (encrypted)
      QVERIFY(buffers.beginProtectedOperation());
    const auto operation = qScopeGuard([&]() {
      if (encrypted)
        buffers.endProtectedOperation();
    });
    QByteArray body;
    QVERIFY(buffers.beginNoteConversion(note.id(), &body));
    QCOMPARE(body, corrected.toUtf8());
    buffers.endNoteConversion(note.id(), false);
  }
  QVERIFY(buffers.syncNow(note.id()));
  QTRY_COMPARE_WITH_TIMEOUT(buffers.lastSavedRevision(note.id()), dirtyRevision, 10000);
  QCOMPARE(note.getContentRaw(), corrected.toUtf8());
  QVERIFY(!buffers.isDirty(note.id()));
  if (!encrypted)
    QCOMPARE(readReplacementFile(path), corrected.toUtf8());
  buffers.unregisterActiveWriter(note.id(), 1);
  QVERIFY(buffers.closeBuffer(note.id()));
  note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QCOMPARE(note.getContentRaw(), corrected.toUtf8());

  // Empty text is a successful writer snapshot, not a missing writer or a failed capture.
  buffers.registerActiveWriter(note.id(), 1, []() { return QString(); });
  buffers.markDirty(note.id());
  text = QStringLiteral("previous nonempty snapshot");
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &text));
  QVERIFY(text.isEmpty());
  error.clear();
  QVERIFY2(buffers.saveForSnapshot(note.id(), 1000, &error), qPrintable(error));
  QCOMPARE(buffers.lastSavedRevision(note.id()), buffers.currentRevision(note.id()));
  QVERIFY(!buffers.isDirty(note.id()));
  QVERIFY(note.getContentRaw().isEmpty());
  buffers.unregisterActiveWriter(note.id(), 1);
  QVERIFY(buffers.closeBuffer(note.id()));
  note = buffers.openBufferByNodeId(noteId);
  QVERIFY(note.isValid());
  QCOMPARE(note.isEncrypted(), encrypted);
  QVERIFY(note.getContentRaw().isEmpty());
  if (!encrypted)
    QCOMPARE(readReplacementFile(path), QByteArray());
}

void TestBuffer::testReentrantWriterSnapshot() {
  const auto target = createReplacementTarget(QStringLiteral("reentrant-snapshot.md"),
                                              QByteArrayLiteral("original disk bytes"));
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  QVERIFY(note.isValid());
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.unregisterActiveWriter(note.id(), 2);
    buffers.closeBuffer(note.id());
  });
  const QString first = QStringLiteral("snapshot from the writer that lost focus");
  const QString next = QStringLiteral("snapshot from the newly focused writer");
  buffers.registerActiveWriter(
      note.id(), 1, [&, snapshot = std::make_shared<QString>(first), next]() {
        buffers.registerActiveWriter(note.id(), 2, [next]() { return next; });
        buffers.unregisterActiveWriter(note.id(), 1);
        // The in-progress snapshot remains alive after its registration is replaced,
        // and the stale writer's snapshot is rejected.
        return *snapshot;
      });
  QVERIFY(!buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), QByteArrayLiteral("original disk bytes"));
  QCOMPARE(readReplacementFile(replacementFilePath(target)),
           QByteArrayLiteral("original disk bytes"));
  QString captured;
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &captured));
  QCOMPARE(captured, next);
  buffers.markDirty(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  QTRY_COMPARE_WITH_TIMEOUT(buffers.lastSavedRevision(note.id()),
                            buffers.currentRevision(note.id()), 10000);
  QCOMPARE(note.getContentRaw(), next.toUtf8());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), next.toUtf8());
  QVERIFY(!buffers.isDirty(note.id()));
}

// ============ Search-result replacement persistence ============

SearchFileResult TestBuffer::createReplacementTarget(const QString &p_path,
                                                     const QByteArray &p_bytes) {
  SearchFileResult target;
  const auto slash = p_path.lastIndexOf(QLatin1Char('/'));
  const auto parent = slash < 0 ? QString() : p_path.left(slash);
  if (!parent.isEmpty() && m_notebookService->createFolderPath(m_notebookId, parent).isEmpty()) {
    return target;
  }
  target.m_id = m_notebookService->createFile(m_notebookId, parent,
                                              slash < 0 ? p_path : p_path.mid(slash + 1));
  if (target.m_id.isEmpty()) {
    return target;
  }
  target.m_notebookId = m_notebookId;
  target.m_path = p_path;
  if (!writeReplacementFile(replacementFilePath(target), p_bytes)) {
    return SearchFileResult();
  }
  SearchLineMatch line;
  line.m_lineNumber = 1;
  line.m_lineText = QStringLiteral("foo foo");
  line.m_segments = {{0, 3}, {4, 7}};
  target.m_lineMatches = {line};
  target.m_matchCount = 2;
  target.m_replacementSupported = true;
  return target;
}

QString TestBuffer::replacementFilePath(const SearchFileResult &p_target) const {
  return QDir(m_tempDir.filePath(QStringLiteral("buffer_handle_test"))).filePath(p_target.m_path);
}

void TestBuffer::testSearchReplacementWriterDurability_data() {
  QTest::addColumn<int>("policy");
  QTest::newRow("sync-only") << int(AutoSavePolicy::None);
  QTest::newRow("auto-save") << int(AutoSavePolicy::AutoSave);
  QTest::newRow("backup-only") << int(AutoSavePolicy::BackupFile);
}

void TestBuffer::testSearchReplacementWriterDurability() {
  QFETCH(int, policy);
  const auto target = createReplacementTarget(QStringLiteral("replace-writer-%1.md").arg(policy),
                                              QByteArrayLiteral("foo foo\r\nkeep\r\n"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  const QByteArray original = readReplacementFile(path);
  const QByteArray expected("bar bar\r\ndraft\r\n");
  QString editor = QStringLiteral("foo foo\r\ndraft\r\n");
  NotebookIoGate gate;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy(policy));
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  const auto capturedRevision = buffers.currentRevision(note.id());
  QCOMPARE(note.getContentRaw(), original);
  QVERIFY(buffers.isDirty(note.id()));

  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool mutationsRejected = false;
  bool staleWriterSuppressedDuringRefresh = false;
  bool hooksOutsideGate = true;
  bool refreshedBeforeAfterSave = false;
  bool terminalDurable = false;
  bool terminalOnOwnerThread = false;
  observer.stateCallback = [&](const ReplacementState &p_state) {
    if (p_state.active) {
      const auto revision = buffers.currentRevision(note.id());
      const auto encoding = buffers.bufferEncoding(note.id());
      const bool guarded = buffers.isContentReplacementActive(note.id());
      const bool setRejected = !note.setContentRaw(QByteArrayLiteral("stale mutation"));
      const bool reloadRejected = !note.reload();
      const bool closeRejected = !buffers.closeBuffer(note.id());
      buffers.setBufferEncoding(note.id(), QStringLiteral("GB18030"));
      buffers.markDirty(note.id());
      buffers.registerActiveWriter(note.id(), 2,
                                   []() { return QStringLiteral("stale sibling writer"); });
      buffers.syncNow(note.id());
      mutationsRejected = guarded && setRejected && reloadRejected && closeRejected &&
                          buffers.bufferEncoding(note.id()) == encoding &&
                          buffers.currentRevision(note.id()) == revision &&
                          note.getContentRaw() == original;
    } else if (p_state.changed) {
      buffers.pullActiveWriterContent(note.id());
      staleWriterSuppressedDuringRefresh = note.getContentRaw() == expected;
      // This is the consumer refresh contract, not a direct write into BufferService.
      editor = buffers.decodeContent(note.id(), note.getContentRaw());
    }
  };
  const int beforeHook = hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave, [&](HookContext &, const BufferEvent &) {
        NotebookIoGate::ScopedTryLock lock(gate, target.m_notebookId, 0);
        hooksOutsideGate = hooksOutsideGate && lock.isLocked();
      });
  const int afterHook = hooks.addAction<BufferEvent>(
      HookNames::FileAfterSave, [&](HookContext &, const BufferEvent &) {
        NotebookIoGate::ScopedTryLock lock(gate, target.m_notebookId, 0);
        hooksOutsideGate = hooksOutsideGate && lock.isLocked();
        refreshedBeforeAfterSave = editor.toUtf8() == expected;
      });
  observer.finishedCallback = [&](const ReplacementCompletion &p_result) {
    terminalOnOwnerThread = QThread::currentThread() == buffers.asQObject()->thread();
    terminalDurable = p_result.saved && readReplacementFile(path) == expected &&
                      note.getContentRaw() == expected && !buffers.isSaveQueueBusy(note.id()) &&
                      !buffers.isDirty(note.id()) &&
                      buffers.lastSavedRevision(note.id()) == buffers.currentRevision(note.id()) &&
                      buffers.currentRevision(note.id()) > capturedRevision;
  };
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(beforeHook);
    hooks.removeAction(afterHook);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });

  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QCOMPARE(completed.count(), 0); // Completion cannot outrun the caller's token assignment.
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QCOMPARE(result.nodeId, note.nodeId());
  QCOMPARE(result.bufferId, note.id());
  QCOMPARE(result.matches, 2);
  QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
  QVERIFY(terminalOnOwnerThread);
  QVERIFY(terminalDurable);
  QVERIFY(mutationsRejected);
  QVERIFY(staleWriterSuppressedDuringRefresh);
  QVERIFY(hooksOutsideGate);
  QVERIFY(refreshedBeforeAfterSave);
  QVERIFY(!buffers.isContentReplacementActive(note.id()));
  QVERIFY(!note.isModified());
  QCOMPARE(observer.states.size(), 2);
  QVERIFY(observer.states.constLast().changed);
  QVERIFY(observer.states.constLast().saved);

  // A later focus-loss capture must not resurrect either pre-replacement editor.
  QVERIFY(buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), expected);
  editor += QStringLiteral("later edit\r\n");
  buffers.markDirty(note.id());
  QVERIFY(buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), editor.toUtf8());
  QCOMPARE(readReplacementFile(path), expected);
  QVERIFY(buffers.isDirty(note.id()));
  QCOMPARE(completed.count(), 1);
}

void TestBuffer::testSearchReplacementPrivateOpenAndNoop() {
  const auto target = createReplacementTarget(QStringLiteral("replace-unopened.md"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool openedUi = false;
  int beforeSaves = 0;
  int afterSaves = 0;
  bool durableInCompletion = false;
  const int openHook = hooks.addAction<FileOpenEvent>(
      HookNames::FileAfterOpen, [&](HookContext &, const FileOpenEvent &) { openedUi = true; });
  const int beforeHook = hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave, [&](HookContext &, const BufferEvent &) { ++beforeSaves; });
  const int afterHook = hooks.addAction<BufferEvent>(
      HookNames::FileAfterSave, [&](HookContext &, const BufferEvent &) { ++afterSaves; });
  observer.finishedCallback = [&](const ReplacementCompletion &p_result) {
    if (p_result.matches > 0) {
      durableInCompletion =
          p_result.saved && readReplacementFile(path) == QByteArrayLiteral("bar bar\nkeep\n");
    }
  };
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(openHook);
    hooks.removeAction(beforeHook);
    hooks.removeAction(afterHook);
  });
  QVERIFY(buffers.listBuffers().isEmpty());

  const int noopToken = buffers.replaceSearchMatches(target, QStringLiteral("foo"));
  QVERIFY(noopToken > 0);
  QCOMPARE(completed.count(), 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(observer.completions.constLast().token, noopToken);
  QCOMPARE(observer.completions.constLast().matches, 0);
  QVERIFY(observer.completions.constLast().error.isEmpty());
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("foo foo\nkeep\n"));
  QCOMPARE(beforeSaves, 0);
  QCOMPARE(afterSaves, 0);
  QVERIFY(buffers.listBuffers().isEmpty());

  const int changedToken = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(changedToken > noopToken);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 2);
  const auto result = observer.completions.constLast();
  QCOMPARE(result.token, changedToken);
  QCOMPARE(result.matches, 2);
  QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
  QVERIFY(durableInCompletion);
  QCOMPARE(beforeSaves, 1);
  QCOMPARE(afterSaves, 1);
  QVERIFY(!openedUi);
  QVERIFY(buffers.listBuffers().isEmpty());
}

void TestBuffer::testSearchReplacementUnsupportedTarget() {
  auto target = createReplacementTarget(QStringLiteral("replace-unsupported.md"));
  QVERIFY(!target.m_id.isEmpty());
  // A handcrafted/default result and an old unsupported-backend result have no capability.
  target.m_replacementSupported = false;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool opened = false;
  const int hook = hooks.addAction<FileOpenEvent>(
      HookNames::FileAfterOpen, [&](HookContext &, const FileOpenEvent &) { opened = true; });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QCOMPARE(completed.count(), 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(!result.saved);
  QCOMPARE(result.matches, 0);
  QVERIFY(!result.error.isEmpty());
  QVERIFY(!opened);
  QVERIFY(observer.states.isEmpty());
  QVERIFY(buffers.listBuffers().isEmpty());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArrayLiteral("foo foo\nkeep\n"));
}

void TestBuffer::testSearchReplacementReadOnly_data() {
  QTest::addColumn<bool>("privateOpen");
  QTest::newRow("open-readonly-view") << false;
  QTest::newRow("unopened-readonly-notebook") << true;
}

void TestBuffer::testSearchReplacementReadOnly() {
  QFETCH(bool, privateOpen);
  const auto target =
      createReplacementTarget(QStringLiteral("replace-readonly-%1.md").arg(int(privateOpen)));
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  Buffer2 note;
  if (!privateOpen) {
    FileOpenSettings settings;
    settings.m_readOnly = true;
    note = buffers.openBuffer({target.m_notebookId, target.m_path}, settings);
    QVERIFY(note.isValid());
    QVERIFY(note.isReadOnly());
  }
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    vxcore_notebook_set_read_only(m_context, m_notebookId.toUtf8().constData(), false);
    if (note.isValid()) {
      buffers.closeBuffer(note.id());
    }
  });
  if (privateOpen) {
    QCOMPARE(vxcore_notebook_set_read_only(m_context, m_notebookId.toUtf8().constData(), true),
             VXCORE_OK);
  }
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(!result.saved);
  QCOMPARE(result.matches, 0);
  QVERIFY(!result.error.isEmpty());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArrayLiteral("foo foo\nkeep\n"));
  if (privateOpen) {
    QVERIFY(buffers.listBuffers().isEmpty());
  } else {
    QVERIFY(buffers.getBufferHandle(note.id()).isValid());
    QCOMPARE(note.getContentRaw(), QByteArrayLiteral("foo foo\nkeep\n"));
    QVERIFY(note.isReadOnly());
    QVERIFY(!buffers.isDirty(note.id()));
  }
}

void TestBuffer::testSearchReplacementProtected() {
  const auto root = m_tempDir.filePath(QStringLiteral("replace-protected-notebook"));
  const auto notebookId = m_notebookService->createNotebook(
      root, QStringLiteral("{\"name\":\"Replacement protection\"}"), NotebookType::Bundled);
  QVERIFY(!notebookId.isEmpty());
  NotebookIoGate gate;
  SyncWorkQueueManager queues;
  auto setup = m_notebookService->prepareNotebookEncryption(
      notebookId, QString(), QByteArrayLiteral("replacement-protection-password"));
  QVERIFY(setup.isValid());
  QString nodeId;
  {
    auto maintenance = queues.tryAcquireMaintenance({notebookId});
    QVERIFY(maintenance.isValid());
    NotebookIoGate::ScopedTryLock lock(gate, notebookId, 0);
    QVERIFY(lock.isLocked());
    QCOMPARE(m_notebookService->commitNotebookEncryption(setup), VXCORE_OK);
    QCOMPARE(m_notebookService->createEncryptedNote(
                 notebookId, QString(), QStringLiteral("private.md"), QStringLiteral("markdown"),
                 QByteArrayLiteral("foo foo\nkeep\n"), &nodeId),
             VXCORE_OK);
  }
  const auto relativePath = m_notebookService->getNodePathById(notebookId, nodeId);
  QVERIFY(!relativePath.isEmpty());
  const auto path = QDir(root).filePath(relativePath);
  const auto encryptedBytes = readReplacementFile(path);
  QVERIFY(!encryptedBytes.isEmpty());
  QVERIFY(!encryptedBytes.contains(QByteArrayLiteral("foo foo")));
  QCOMPARE(m_notebookService->lockAllEncryption(), VXCORE_OK);

  SearchFileResult target;
  target.m_notebookId = notebookId;
  target.m_path = relativePath;
  target.m_id = nodeId;
  target.m_replacementSupported = true;
  SearchLineMatch line;
  line.m_lineNumber = 1;
  line.m_lineText = QStringLiteral("foo foo");
  line.m_segments = {{0, 3}, {4, 7}};
  target.m_lineMatches = {line};
  target.m_matchCount = 2;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::None);
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool opened = false;
  const int hook = hooks.addAction<FileOpenEvent>(
      HookNames::FileAfterOpen, [&](HookContext &, const FileOpenEvent &) { opened = true; });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
    m_notebookService->lockAllEncryption();
  });

  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(!result.saved);
  QCOMPARE(result.matches, 0);
  QVERIFY(!result.error.isEmpty());
  QCOMPARE(readReplacementFile(path), encryptedBytes);
  QCOMPARE(observer.unlockRequests, 0);
  QVERIFY(!opened);
  QVERIFY(buffers.protectedBuffers().isEmpty());
  QVERIFY(buffers.listBuffers().isEmpty());
  // Even a subsequent normal open still needs explicit unlock; replacement did not decrypt it.
  QVERIFY(!buffers.openBuffer({notebookId, relativePath}).isValid());
  QCOMPARE(observer.unlockRequests, 1);
  QCOMPARE(readReplacementFile(path), encryptedBytes);
}

void TestBuffer::testSearchReplacementWaitsForAutosave() {
  const auto target = createReplacementTarget(QStringLiteral("replace-busy.md"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  QString editor = QStringLiteral("foo foo\nfirst draft\n");
  NotebookIoGate gate;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::AutoSave);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  int captures = 0;
  buffers.registerActiveWriter(note.id(), 1, [&]() {
    ++captures;
    return editor;
  });
  ReplacementObserver observer(buffers);
  QSignalSpy frozen(&observer, &ReplacementObserver::stateObserved);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  QSignalSpy autoSaved(buffers.asQObject(), SIGNAL(bufferAutoSaved(QString)));
  ReplacementGateBarrier barrier(gate, target.m_notebookId);
  const auto cleanup = qScopeGuard([&]() {
    barrier.release();
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  buffers.markDirty(note.id());
  buffers.syncNow(note.id());
  QVERIFY(buffers.isSaveQueueBusy(note.id()));
  QCOMPARE(captures, 1);
  editor = QStringLiteral("foo foo\nlatest unsaved draft\n");
  buffers.markDirty(note.id());
  const auto unsavedRevision = buffers.currentRevision(note.id());
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(frozen.wait(10000));
  QVERIFY(buffers.isContentReplacementActive(note.id()));
  QVERIFY(buffers.isSaveQueueBusy(note.id()));
  QCOMPARE(completed.count(), 0);
  QCOMPARE(captures, 1); // Capture must wait for the earlier queued snapshot to settle.
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("foo foo\nkeep\n"));
  barrier.release();
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY2(result.saved, qPrintable(result.error));
  QCOMPARE(result.matches, 2);
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("bar bar\nlatest unsaved draft\n"));
  QCOMPARE(note.getContentRaw(), readReplacementFile(path));
  QVERIFY(buffers.currentRevision(note.id()) > unsavedRevision);
  QCOMPARE(buffers.lastSavedRevision(note.id()), buffers.currentRevision(note.id()));
  QVERIFY(!buffers.isDirty(note.id()));
  QCOMPARE(autoSaved.count(), 0); // The old completion must not project old text into the view.
}

void TestBuffer::testSearchReplacementBeforeSaveVeto() {
  const auto target = createReplacementTarget(QStringLiteral("replace-veto.md"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  QString editor = QStringLiteral("foo foo\nunsaved writer\n");
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  const auto revision = buffers.currentRevision(note.id());
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool beforeSave = false;
  bool afterSave = false;
  const int beforeHook = hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave, [&](HookContext &p_ctx, const BufferEvent &p_event) {
        beforeSave = p_event.bufferId == note.id();
        p_ctx.cancel();
      });
  const int afterHook = hooks.addAction<BufferEvent>(
      HookNames::FileAfterSave, [&](HookContext &, const BufferEvent &) { afterSave = true; });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(beforeHook);
    hooks.removeAction(afterHook);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(beforeSave);
  QVERIFY(!afterSave);
  QVERIFY(!result.saved);
  QVERIFY(!result.error.isEmpty());
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("foo foo\nkeep\n"));
  QCOMPARE(note.getContentRaw(), QByteArrayLiteral("foo foo\nkeep\n"));
  QCOMPARE(buffers.currentRevision(note.id()), revision);
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(!buffers.isContentReplacementActive(note.id()));
  QVERIFY(!observer.states.constLast().changed);
  QString restoredWriter;
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &restoredWriter));
  QCOMPARE(restoredWriter, editor);
  QVERIFY(buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), editor.toUtf8());
}

void TestBuffer::testSearchReplacementExternalChangeErrors_data() {
  QTest::addColumn<int>("failure");
  QTest::addColumn<QString>("expectedError");
  QTest::newRow("check-api-failure")
      << 0 << QStringLiteral("Could not check the note for changes on disk.");
  QTest::newRow("file-changed") << 1
                                << QStringLiteral(
                                       "The note changed on disk. Search again before replacing.");
  QTest::newRow("file-missing") << 2
                                << QStringLiteral(
                                       "The note changed on disk. Search again before replacing.");
}

void TestBuffer::testSearchReplacementExternalChangeErrors() {
  QFETCH(int, failure);
  QFETCH(QString, expectedError);
  const auto target =
      createReplacementTarget(QStringLiteral("replace-external-error-%1.md").arg(failure));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  BufferCoreService core(m_context);
  const auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  const QByteArray original = note.getContentRaw(); // Load before changing the backing file.
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool injected = false;
  bool bufferClosed = false;
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    if (!bufferClosed)
      buffers.closeBuffer(note.id());
  });
  observer.stateCallback = [&](const ReplacementState &p_state) {
    if (!p_state.active)
      return;
    if (failure == 0) {
      // Bypass the reservation through the real core API to make the check itself fail.
      injected = bufferClosed = core.closeBuffer(note.id());
    } else if (failure == 1) {
      injected = writeReplacementFile(path, QByteArrayLiteral("external"));
      QFile file(path);
      injected = injected && file.open(QIODevice::ReadWrite) &&
                 file.setFileTime(QDateTime::currentDateTime().addSecs(2),
                                  QFileDevice::FileModificationTime);
    } else {
      injected = QFile::remove(path);
    }
  };
  QVERIFY(buffers.replaceSearchMatches(target, QStringLiteral("bar")) > 0);
  QVERIFY(completed.wait(10000));
  QVERIFY(injected);
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.error, expectedError);
  QCOMPARE(result.matches, 0);
  QVERIFY(!result.saved);
  QVERIFY(!buffers.isContentReplacementActive(note.id()));
  if (failure == 2) {
    QVERIFY(!QFile::exists(path));
    QCOMPARE(note.getState(), BufferState::FileMissing);
  } else {
    QCOMPARE(readReplacementFile(path), failure == 1 ? QByteArrayLiteral("external") : original);
    if (failure == 1)
      QCOMPARE(note.getState(), BufferState::FileChanged);
  }
}

void TestBuffer::testSearchReplacementDigestConflict() {
  const auto target = createReplacementTarget(QStringLiteral("replace-disk-conflict.md"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  const QByteArray external("foo foo\nexternal disk edit\n");
  QString editor = QStringLiteral("foo foo\nunsaved editor edit\n");
  NotebookIoGate gate;
  HookManager hooks;
  BufferService buffers(m_context, &hooks, &gate, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool changedAfterPreparation = false;
  const int hook = hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave, [&](HookContext &, const BufferEvent &) {
        // FileBeforeSave is after preparation but before enqueue. Change only an unrelated
        // line: matching the reviewed line again is not a substitute for the source digest.
        NotebookIoGate::ScopedTryLock lock(gate, target.m_notebookId, 0);
        changedAfterPreparation = lock.isLocked() && writeReplacementFile(path, external);
      });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(changedAfterPreparation);
  QVERIFY(!result.saved);
  QVERIFY(!result.error.isEmpty());
  QCOMPARE(readReplacementFile(path), external);
  QCOMPARE(note.getContentRaw(), QByteArrayLiteral("foo foo\nkeep\n"));
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(!buffers.isSaveQueueBusy(note.id()));
  QVERIFY(!buffers.isContentReplacementActive(note.id()));
  QVERIFY(!observer.states.constLast().changed);
  QString restoredWriter;
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &restoredWriter));
  QCOMPARE(restoredWriter, editor);
}

void TestBuffer::testSearchReplacementWriteFailureRecovery() {
  const auto target = createReplacementTarget(QStringLiteral("replace-write-failure.md"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  const QByteArray expected("bar bar\nkeep\n");
  HookManager hooks;
  ReplacementWriteFailureService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  buffers.failurePath = path;
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool afterSave = false;
  QByteArray refreshedRecoveryText;
  bool recoveryDirtyAtCompletion = false;
  const int hook = hooks.addAction<BufferEvent>(
      HookNames::FileAfterSave, [&](HookContext &, const BufferEvent &) { afterSave = true; });
  observer.stateCallback = [&](const ReplacementState &p_state) {
    if (!p_state.active && p_state.changed) {
      refreshedRecoveryText = buffers.getBufferHandle(p_state.bufferId).getContentRaw();
    }
  };
  observer.finishedCallback = [&](const ReplacementCompletion &p_result) {
    auto recovered = buffers.getBufferHandle(p_result.bufferId);
    recoveryDirtyAtCompletion =
        recovered.isValid() && recovered.getContentRaw() == expected &&
        buffers.isDirty(p_result.bufferId) &&
        buffers.lastSavedRevision(p_result.bufferId) < buffers.currentRevision(p_result.bufferId) &&
        !buffers.isSaveQueueBusy(p_result.bufferId);
  };
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
    for (const auto &entry : buffers.listBuffers()) {
      buffers.closeBuffer(entry.toObject().value(QStringLiteral("id")).toString());
    }
  });
  QVERIFY(buffers.listBuffers().isEmpty());
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(!result.saved);
  QVERIFY(!result.error.isEmpty());
  QVERIFY(buffers.obstructionCreated);
  QVERIFY(buffers.writeFailed);
  QVERIFY(buffers.originalRestored);
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("foo foo\nkeep\n"));
  QVERIFY(!afterSave);
  QVERIFY(recoveryDirtyAtCompletion);
  QCOMPARE(refreshedRecoveryText, expected);
  QVERIFY(observer.states.constLast().changed);
  QVERIFY(!observer.states.constLast().saved);
  QVERIFY(!buffers.isContentReplacementActive(result.bufferId));
  QCOMPARE(result.nodeId, (NodeIdentifier{target.m_notebookId, target.m_path}));

  // The completion-owned unopened buffer must survive until a recovery editor claims it.
  auto recovery = buffers.openBuffer(result.nodeId);
  QVERIFY(recovery.isValid());
  QCOMPARE(recovery.id(), result.bufferId);
  QCOMPARE(recovery.getContentRaw(), expected);
  QVERIFY(recovery.isModified());
  QVERIFY(buffers.isDirty(recovery.id()));

  QVERIFY(recovery.save());
  QCOMPARE(readReplacementFile(path), expected);
  QVERIFY(!recovery.isModified());
  QVERIFY(!buffers.isDirty(recovery.id()));
  QCOMPARE(buffers.lastSavedRevision(recovery.id()), buffers.currentRevision(recovery.id()));
  QVERIFY(afterSave);
}

void TestBuffer::testSearchReplacementStaleWriter() {
  const auto target = createReplacementTarget(QStringLiteral("replace-stale-writer.md"));
  QVERIFY(!target.m_id.isEmpty());
  QString editor = QStringLiteral("foo changed\nunsaved draft\n");
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  const auto revision = buffers.currentRevision(note.id());
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  bool saveAttempted = false;
  const int hook = hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave, [&](HookContext &, const BufferEvent &) { saveAttempted = true; });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  QVERIFY(!observer.completions.constFirst().saved);
  QVERIFY(!observer.completions.constFirst().error.isEmpty());
  QVERIFY(!saveAttempted);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArrayLiteral("foo foo\nkeep\n"));
  QCOMPARE(note.getContentRaw(), QByteArrayLiteral("foo foo\nkeep\n"));
  QCOMPARE(buffers.currentRevision(note.id()), revision);
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(!buffers.isContentReplacementActive(note.id()));
  QString captured;
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &captured));
  QCOMPARE(captured, editor);

  // Identical replacement on a valid line must not save unrelated dirty editor text either.
  editor = QStringLiteral("foo foo\nunsaved draft\n");
  buffers.markDirty(note.id());
  const auto noopRevision = buffers.currentRevision(note.id());
  const int noopToken = buffers.replaceSearchMatches(target, QStringLiteral("foo"));
  QVERIFY(noopToken > token);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 2);
  const auto noop = observer.completions.constLast();
  QCOMPARE(noop.token, noopToken);
  QCOMPARE(noop.matches, 0);
  QVERIFY(noop.error.isEmpty());
  QVERIFY(!saveAttempted);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArrayLiteral("foo foo\nkeep\n"));
  QCOMPARE(buffers.currentRevision(note.id()), noopRevision);
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &captured));
  QCOMPARE(captured, editor);
}

void TestBuffer::testSearchReplacementAfterSaveEdit() {
  const auto target = createReplacementTarget(QStringLiteral("replace-after-save-edit.md"));
  QVERIFY(!target.m_id.isEmpty());
  QString editor = QStringLiteral("foo foo\nunsaved draft\n");
  const QByteArray expected("bar bar\nunsaved draft\n");
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  observer.stateCallback = [&](const ReplacementState &p_state) {
    if (!p_state.active && p_state.changed) {
      editor = buffers.decodeContent(note.id(), note.getContentRaw());
    }
  };
  bool editedAfterDurability = false;
  const int hook = hooks.addAction<BufferEvent>(HookNames::FileAfterSave, [&](HookContext &,
                                                                              const BufferEvent &) {
    editedAfterDurability =
        editor.toUtf8() == expected && readReplacementFile(replacementFilePath(target)) == expected;
    editor += QStringLiteral("after-save edit\n");
    buffers.markDirty(note.id());
  });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  QVERIFY(editedAfterDurability);
  QVERIFY2(observer.completions.constFirst().saved,
           qPrintable(observer.completions.constFirst().error));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), expected);
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(buffers.lastSavedRevision(note.id()) < buffers.currentRevision(note.id()));
  QVERIFY(buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), editor.toUtf8());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), expected);
}

void TestBuffer::testSearchReplacementLifecycleGuards() {
  const auto target = createReplacementTarget(QStringLiteral("replace-guard/child.md"));
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  ReplacementObserver observer(buffers);
  QSignalSpy frozen(&observer, &ReplacementObserver::stateObserved);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  ReplacementPreparationBarrier barrier;
  const auto cleanup = qScopeGuard([&]() {
    barrier.release();
    buffers.shutdown();
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(frozen.wait(10000));
  QVERIFY(observer.states.constFirst().active);
  const auto reservedId = observer.states.constFirst().bufferId;
  QVERIFY(buffers.isContentReplacementActive(reservedId));

  NotebookCloseEvent notebookEvent;
  notebookEvent.notebookId = target.m_notebookId;
  QVERIFY(hooks.doAction(HookNames::NotebookBeforeClose, notebookEvent));
  notebookEvent.notebookId = QStringLiteral("another-notebook");
  QVERIFY(!hooks.doAction(HookNames::NotebookBeforeClose, notebookEvent));
  NodeOperationEvent operation;
  operation.notebookId = target.m_notebookId;
  operation.relativePath = target.m_path;
  QVERIFY(hooks.doAction(HookNames::NodeBeforeDelete, operation));
  QVERIFY(hooks.doAction(HookNames::NodeBeforeMove, operation));
  operation.relativePath = QStringLiteral("replace-guard");
  operation.isFolder = true;
  QVERIFY(hooks.doAction(HookNames::NodeBeforeDelete, operation));
  QVERIFY(hooks.doAction(HookNames::NodeBeforeMove, operation));
  operation.relativePath.clear();
  QVERIFY(hooks.doAction(HookNames::NodeBeforeDelete, operation));
  operation.relativePath = QStringLiteral("replace");
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeDelete, operation));
  operation.relativePath = QStringLiteral("replace-guard-other");
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeMove, operation));
  operation.relativePath = QStringLiteral("replace-guard");
  operation.notebookId = QStringLiteral("another-notebook");
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeDelete, operation));
  NodeRenameEvent rename;
  rename.notebookId = target.m_notebookId;
  rename.relativePath = target.m_path;
  rename.newName = QStringLiteral("renamed.md");
  QVERIFY(hooks.doAction(HookNames::NodeBeforeRename, rename));
  rename.relativePath = QStringLiteral("replace-guard");
  rename.isFolder = true;
  QVERIFY(hooks.doAction(HookNames::NodeBeforeRename, rename));
  rename.relativePath = QStringLiteral("replace");
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeRename, rename));

  // A competing request may receive a token, but cannot steal this file's reservation.
  const int competingToken = buffers.replaceSearchMatches(target, QStringLiteral("other"));
  QVERIFY(competingToken > token);
  QVERIFY(completed.wait(10000));
  QCOMPARE(observer.completions.constFirst().token, competingToken);
  QVERIFY(!observer.completions.constFirst().saved);
  QVERIFY(!observer.completions.constFirst().error.isEmpty());
  QVERIFY(buffers.isContentReplacementActive(reservedId));
  buffers.cancelSearchReplacement(token);
  barrier.release();
  QVERIFY(completed.count() == 2 || completed.wait(10000));
  QCOMPARE(completed.count(), 2);
  QCOMPARE(observer.completions.constLast().token, token);
  QVERIFY(!observer.completions.constLast().saved);
  QVERIFY(!buffers.isContentReplacementActive(reservedId));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArrayLiteral("foo foo\nkeep\n"));
  QVERIFY(buffers.listBuffers().isEmpty());

  notebookEvent.notebookId = target.m_notebookId;
  operation.notebookId = target.m_notebookId;
  operation.relativePath = QStringLiteral("replace-guard");
  rename.relativePath = target.m_path;
  rename.isFolder = false;
  QVERIFY(!hooks.doAction(HookNames::NotebookBeforeClose, notebookEvent));
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeDelete, operation));
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeMove, operation));
  QVERIFY(!hooks.doAction(HookNames::NodeBeforeRename, rename));
}

void TestBuffer::testSearchReplacementCancelPreparation_data() {
  QTest::addColumn<bool>("existingWriter");
  QTest::newRow("private-unopened") << false;
  QTest::newRow("existing-dirty-writer") << true;
}

void TestBuffer::testSearchReplacementCancelPreparation() {
  QFETCH(bool, existingWriter);
  const auto target = createReplacementTarget(
      QStringLiteral("replace-cancel-preparation-%1.md").arg(int(existingWriter)));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  QString editor = QStringLiteral("foo foo\nunsaved cancellation draft\n");
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  Buffer2 note;
  if (existingWriter) {
    note = buffers.openBuffer({target.m_notebookId, target.m_path});
    QVERIFY(note.isValid());
    buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
    buffers.markDirty(note.id());
  }
  ReplacementObserver observer(buffers);
  QSignalSpy frozen(&observer, &ReplacementObserver::stateObserved);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  ReplacementPreparationBarrier barrier;
  const auto cleanup = qScopeGuard([&]() {
    barrier.release();
    buffers.shutdown();
    if (note.isValid()) {
      buffers.unregisterActiveWriter(note.id(), 1);
      buffers.closeBuffer(note.id());
    }
  });
  const int token = buffers.replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QCOMPARE(completed.count(), 0);
  QVERIFY(frozen.wait(10000));
  const auto reservedId = observer.states.constFirst().bufferId;
  QVERIFY(buffers.isContentReplacementActive(reservedId));
  QVERIFY(!buffers.isSaveQueueBusy(reservedId));
  QCOMPARE(completed.count(), 0);
  buffers.cancelSearchReplacement(token);
  barrier.release();
  QVERIFY(completed.count() == 1 || completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY(!result.saved);
  QCOMPARE(result.matches, 0);
  QVERIFY(!buffers.isContentReplacementActive(reservedId));
  QVERIFY(!observer.states.constLast().active);
  QVERIFY(!observer.states.constLast().changed);
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("foo foo\nkeep\n"));
  if (existingWriter) {
    QVERIFY(buffers.getBufferHandle(note.id()).isValid());
    QVERIFY(buffers.isDirty(note.id()));
    QString restored;
    QVERIFY(buffers.captureActiveWriterContent(note.id(), &restored));
    QCOMPARE(restored, editor);
  } else {
    QVERIFY(buffers.listBuffers().isEmpty());
  }

  // The canceled request cannot later overwrite a successful successor or emit twice.
  const int nextToken = buffers.replaceSearchMatches(target, QStringLiteral("baz"));
  QVERIFY(nextToken > token);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 2);
  QCOMPARE(observer.completions.constLast().token, nextToken);
  QVERIFY2(observer.completions.constLast().saved,
           qPrintable(observer.completions.constLast().error));
  QCOMPARE(readReplacementFile(path),
           existingWriter ? QByteArrayLiteral("baz baz\nunsaved cancellation draft\n")
                          : QByteArrayLiteral("baz baz\nkeep\n"));
}

void TestBuffer::testSearchReplacementDestroyPreparation() {
  const auto target = createReplacementTarget(QStringLiteral("replace-destroy-preparation.md"));
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  HookManager hooks;
  auto buffers = std::unique_ptr<ReplacementDestructionService>(
      new ReplacementDestructionService(m_context, &hooks, AutoSavePolicy::None));
  ReplacementObserver observer(*buffers);
  QSignalSpy frozen(&observer, &ReplacementObserver::stateObserved);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  ReplacementPreparationBarrier barrier;
  bool enteredWithReservation = false;
  auto *pendingService = buffers.get();
  buffers->beforeDestruction = [&, pendingService]() {
    enteredWithReservation =
        !observer.states.isEmpty() &&
        pendingService->isContentReplacementActive(observer.states.constFirst().bufferId);
    barrier.release();
  };
  const auto cleanup = qScopeGuard([&]() {
    barrier.release();
    buffers.reset();
  });
  const int token = buffers->replaceSearchMatches(target, QStringLiteral("bar"));
  QVERIFY(token > 0);
  QVERIFY(frozen.wait(10000));
  QCOMPARE(completed.count(), 0);
  buffers.reset();
  QVERIFY(enteredWithReservation);
  QCOMPARE(completed.count(), 1);
  QCOMPARE(observer.completions.constFirst().token, token);
  QVERIFY(!observer.completions.constFirst().saved);
  QVERIFY(!observer.states.constLast().active);
  QVERIFY(!observer.states.constLast().changed);
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("foo foo\nkeep\n"));
  QVERIFY(m_bufferService->listBuffers().isEmpty());

  HookManager nextHooks;
  BufferService next(m_context, &nextHooks, AutoSavePolicy::None);
  ReplacementObserver nextObserver(next);
  QSignalSpy nextCompleted(&nextObserver, &ReplacementObserver::finished);
  const auto nextCleanup = qScopeGuard([&]() { next.shutdown(); });
  QVERIFY(next.replaceSearchMatches(target, QStringLiteral("baz")) > 0);
  QVERIFY(nextCompleted.wait(10000));
  QVERIFY2(nextObserver.completions.constFirst().saved,
           qPrintable(nextObserver.completions.constFirst().error));
  QCOMPARE(readReplacementFile(path), QByteArrayLiteral("baz baz\nkeep\n"));
  QCOMPARE(completed.count(), 1);
  QVERIFY(next.listBuffers().isEmpty());
}

void TestBuffer::testSearchReplacementEncoding_data() {
  QTest::addColumn<QByteArray>("source");
  QTest::addColumn<QString>("encoding");
  QTest::addColumn<QString>("replacement");
  QTest::addColumn<QByteArray>("expected");
  QTest::addColumn<bool>("privateOpen");
  QTest::addColumn<bool>("success");

  const auto bom = QByteArray::fromHex("efbbbf");
  QTest::newRow("private-utf8-bom")
      << (bom + QByteArrayLiteral("foo foo\r\nkeep\r\n")) << QString() << QStringLiteral("bar")
      << (bom + QByteArrayLiteral("bar bar\r\nkeep\r\n")) << true << true;

  auto *gb18030 = QTextCodec::codecForName("GB18030");
  QVERIFY(gb18030);
  const auto sourceText = QStringLiteral("foo foo\r\n\u4F60\u597D\r\n");
  const auto replacement = QStringLiteral("\u4E16\u754C");
  const auto expectedText =
      replacement + QLatin1Char(' ') + replacement + QStringLiteral("\r\n\u4F60\u597D\r\n");
  const auto gbSource = gb18030->fromUnicode(sourceText);
  const auto gbExpected = gb18030->fromUnicode(expectedText);
  QTest::newRow("private-gb18030")
      << gbSource << QString() << replacement << gbExpected << true << true;
  QTest::newRow("existing-gb18030")
      << gbSource << QStringLiteral("GB18030") << replacement << gbExpected << false << true;

  const auto latinSource =
      QByteArrayLiteral("foo foo\r\ncaf") + char(0xE9) + QByteArrayLiteral("\r\n");
  QTest::newRow("unrepresentable-latin1")
      << latinSource << QStringLiteral("ISO-8859-1") << QStringLiteral("\u20AC") << latinSource
      << false << false;
  const auto binarySource =
      QByteArrayLiteral("foo foo\n") + QByteArray(1, '\0') + QByteArrayLiteral("binary");
  QTest::newRow("nul-body") << binarySource << QString() << QStringLiteral("bar") << binarySource
                            << true << false;
  const auto invalidSource = QByteArrayLiteral("foo foo\n") + QByteArray::fromHex("ffff");
  QTest::newRow("invalid-supported-codecs")
      << invalidSource << QString() << QStringLiteral("bar") << invalidSource << true << false;
}

void TestBuffer::testSearchReplacementEncoding() {
  QFETCH(QByteArray, source);
  QFETCH(QString, encoding);
  QFETCH(QString, replacement);
  QFETCH(QByteArray, expected);
  QFETCH(bool, privateOpen);
  QFETCH(bool, success);
  const auto target = createReplacementTarget(
      QStringLiteral("replace-codec-%1.md").arg(QString::fromLatin1(QTest::currentDataTag())),
      source);
  QVERIFY(!target.m_id.isEmpty());
  const auto path = replacementFilePath(target);
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  Buffer2 note;
  if (!privateOpen) {
    note = buffers.openBuffer({target.m_notebookId, target.m_path});
    QVERIFY(note.isValid());
    buffers.setBufferEncoding(note.id(), encoding);
  }
  ReplacementObserver observer(buffers);
  QSignalSpy completed(&observer, &ReplacementObserver::finished);
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    if (note.isValid()) {
      buffers.closeBuffer(note.id());
    }
  });
  const int token = buffers.replaceSearchMatches(target, replacement);
  QVERIFY(token > 0);
  QVERIFY(completed.wait(10000));
  QCOMPARE(completed.count(), 1);
  const auto result = observer.completions.constFirst();
  QCOMPARE(result.token, token);
  QVERIFY2(result.saved == success, qPrintable(result.error));
  QCOMPARE(result.matches, success ? 2 : 0);
  QCOMPARE(result.error.isEmpty(), success);
  QCOMPARE(readReplacementFile(path), expected);
  if (privateOpen) {
    QVERIFY(buffers.listBuffers().isEmpty());
  } else {
    QCOMPARE(note.getContentRaw(), expected);
    QVERIFY(!buffers.isDirty(note.id()));
  }
}

void TestBuffer::testTextSnapshotDirtyWriter() {
  const QByteArray original("# TODOs\r\n## Tasks\r\n- [ ] task\r\n");
  const auto target = createReplacementTarget(QStringLiteral("snapshot-dirty.todo"), original);
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QVERIFY(note.isValid());
  QCOMPARE(note.getContentRaw(), original);
  QString editor =
      QChar(0xfeff) + QString::fromUtf8(original) + QStringLiteral("unrelated draft\r\n");
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  buffers.markDirty(note.id());
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  QString snapshot, error;
  bool readOnly = true;
  QVERIFY2(buffers.readTextSnapshot(note.nodeId(), &snapshot, &readOnly, &error),
           qPrintable(error));
  QCOMPARE(snapshot, QStringLiteral("# TODOs\n## Tasks\n- [ ] task\nunrelated draft\n"));
  QVERIFY(!readOnly);
  QCOMPARE(buffers.listBuffers().size(), 1); // The shared editor remains open.
  const auto expected = QByteArray("# TODOs\r\n## Tasks\r\n- [x] task\r\nunrelated draft\r\n");
  ReplacementObserver observer(buffers);
  observer.stateCallback = [&](const ReplacementState &p_state) {
    if (!p_state.active && p_state.changed)
      editor = buffers.decodeContent(note.id(), note.getContentRaw());
  };
  bool done = false, saved = false, reservedOnGui = false, busyReadRejected = false;
  const auto token = buffers.editTextSnapshot(
      note.nodeId(), snapshot,
      [&](const Buffer2 &p_buffer, const QString &p_source, QString *p_replacement, QString *) {
        reservedOnGui = p_buffer.id() == note.id() && p_source == snapshot &&
                        QThread::currentThread() == buffers.asQObject()->thread() &&
                        buffers.isContentReplacementActive(p_buffer.id());
        QString busyText, busyError;
        bool busyReadOnly = false;
        busyReadRejected =
            !buffers.readTextSnapshot(note.nodeId(), &busyText, &busyReadOnly, &busyError) &&
            !busyError.isEmpty();
        *p_replacement = p_source;
        p_replacement->replace(QStringLiteral("- [ ] task"), QStringLiteral("- [x] task"));
        return true;
      },
      [&](bool p_saved, const QString &p_error) {
        saved = p_saved;
        error = p_error;
        done = true;
      });
  QVERIFY(token > 0);
  QVERIFY(!done);
  QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
  QVERIFY2(saved, qPrintable(error));
  QVERIFY(error.isEmpty());
  QVERIFY(reservedOnGui);
  QVERIFY(busyReadRejected);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), expected);
  QCOMPARE(editor.toUtf8(), expected);
  QVERIFY(!buffers.isDirty(note.id()));
  QVERIFY(buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(note.getContentRaw(), expected); // Restored writer cannot resurrect the old checkbox.
}

void TestBuffer::testTextSnapshotRejectsStaleSource() {
  const QByteArray original("## Tasks\n- [ ] task\n");
  const auto target = createReplacementTarget(QStringLiteral("snapshot-stale.todo"), original);
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QString editor = QString::fromUtf8(original);
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  QString snapshot, error;
  bool readOnly = false;
  QVERIFY(buffers.readTextSnapshot(note.nodeId(), &snapshot, &readOnly, &error));
  editor.prepend(QStringLiteral("new heading\n"));
  buffers.markDirty(note.id());
  bool done = false, saved = true, called = false;
  QVERIFY(buffers.editTextSnapshot(
              note.nodeId(), snapshot,
              [&](const Buffer2 &, const QString &, QString *, QString *) {
                called = true;
                return true;
              },
              [&](bool p_saved, const QString &p_error) {
                saved = p_saved;
                error = p_error;
                done = true;
              }) > 0);
  QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
  QVERIFY(!saved);
  QVERIFY(!error.isEmpty());
  QVERIFY(!called);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), original);
  QVERIFY(buffers.isDirty(note.id()));
  QString retained;
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &retained));
  QCOMPARE(retained, editor);
  QCOMPARE(retained, QStringLiteral("new heading\n## Tasks\n- [ ] task\n"));
}

void TestBuffer::testTextSnapshotStandaloneLineEndings_data() {
  QTest::addColumn<QByteArray>("ending");
  QTest::addColumn<bool>("bom");
  QTest::newRow("crlf-bom") << QByteArray("\r\n") << true;
  QTest::newRow("cr-bom") << QByteArray("\r") << true;
  QTest::newRow("lf") << QByteArray("\n") << false;
}

void TestBuffer::testTextSnapshotStandaloneLineEndings() {
  QFETCH(QByteArray, ending);
  QFETCH(bool, bom);
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const auto path = directory.filePath(QStringLiteral("standalone.todo"));
  const QByteArray prefix = bom ? QByteArray::fromHex("efbbbf") : QByteArray();
  const auto original = prefix + "## Tasks" + ending + "- [ ] task" + ending;
  QVERIFY(writeReplacementFile(path, original));
  HookManager hooks;
  SyncWorkQueueManager queues;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  buffers.setSyncWorkQueueManager(&queues); // Standalone must not request notebook maintenance.
  const auto cleanup = qScopeGuard([&]() { buffers.shutdown(); });
  const NodeIdentifier node{QString(), path};
  QString snapshot, error;
  bool readOnly = true;
  QVERIFY2(buffers.readTextSnapshot(node, &snapshot, &readOnly, &error), qPrintable(error));
  QCOMPARE(snapshot, QStringLiteral("## Tasks\n- [ ] task\n"));
  QVERIFY(!readOnly);
  QVERIFY(buffers.listBuffers().isEmpty());
  for (const bool complete : {true, false}) {
    bool done = false, saved = false;
    QVERIFY(buffers.editTextSnapshot(
                node, snapshot,
                [complete](const Buffer2 &, const QString &p_source, QString *p_replacement,
                           QString *) {
                  *p_replacement = p_source;
                  p_replacement->replace(complete ? QStringLiteral("[ ]") : QStringLiteral("[x]"),
                                         complete ? QStringLiteral("[x]") : QStringLiteral("[ ]"));
                  return true;
                },
                [&](bool p_saved, const QString &p_error) {
                  saved = p_saved;
                  error = p_error;
                  done = true;
                }) > 0);
    QVERIFY(!done);
    QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
    QVERIFY2(saved, qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(readReplacementFile(path),
             prefix + "## Tasks" + ending + (complete ? "- [x] task" : "- [ ] task") + ending);
    QVERIFY(buffers.listBuffers().isEmpty());
    QVERIFY2(buffers.readTextSnapshot(node, &snapshot, &readOnly, &error), qPrintable(error));
    QVERIFY(buffers.listBuffers().isEmpty());
  }
  QCOMPARE(readReplacementFile(path), original);
}

void TestBuffer::testTextSnapshotRejectsChangingHook_data() {
  QTest::addColumn<bool>("changesText");
  QTest::newRow("changed-writer") << true;
  QTest::newRow("same-normalized-writer") << false;
}

void TestBuffer::testTextSnapshotRejectsChangingHook() {
  QFETCH(bool, changesText);
  const QByteArray original("## Tasks\r\n- [ ] task\r\n");
  const auto target =
      createReplacementTarget(QStringLiteral("snapshot-hook-%1.todo").arg(changesText), original);
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBuffer({target.m_notebookId, target.m_path});
  QString editor = QChar(0xfeff) + QString::fromUtf8(original);
  buffers.registerActiveWriter(note.id(), 1, [&]() { return editor; });
  const int hook = hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave, [&](HookContext &, const BufferEvent &) {
        editor = QString::fromUtf8(original);
        editor.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        if (changesText)
          editor += QStringLiteral("hook draft\n");
      });
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    hooks.removeAction(hook);
    buffers.unregisterActiveWriter(note.id(), 1);
    buffers.closeBuffer(note.id());
  });
  QString snapshot, error;
  bool readOnly = false;
  QVERIFY(buffers.readTextSnapshot(note.nodeId(), &snapshot, &readOnly, &error));
  bool done = false, saved = false;
  QVERIFY(buffers.editTextSnapshot(
              note.nodeId(), snapshot,
              [](const Buffer2 &, const QString &p_source, QString *p_replacement, QString *) {
                *p_replacement = p_source;
                p_replacement->replace(QStringLiteral("[ ]"), QStringLiteral("[x]"));
                return true;
              },
              [&](bool p_saved, const QString &p_error) {
                saved = p_saved;
                error = p_error;
                done = true;
              }) > 0);
  QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
  QVERIFY(!buffers.isContentReplacementActive(note.id()));
  if (changesText) {
    QVERIFY(!saved);
    QVERIFY(!error.isEmpty());
    QCOMPARE(readReplacementFile(replacementFilePath(target)), original);
    QVERIFY(buffers.isDirty(note.id()));
    QString retained;
    QVERIFY(buffers.captureActiveWriterContent(note.id(), &retained));
    QCOMPARE(retained, QStringLiteral("## Tasks\n- [ ] task\nhook draft\n"));
  } else {
    QVERIFY2(saved, qPrintable(error));
    QCOMPARE(readReplacementFile(replacementFilePath(target)),
             QByteArray("## Tasks\r\n- [x] task\r\n"));
  }
}

void TestBuffer::testTextSnapshotPrivateLifetime() {
  const QByteArray original("## Tasks\n- [ ] task\n");
  const auto target = createReplacementTarget(QStringLiteral("snapshot-private.todo"), original);
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  bool openedUi = false;
  hooks.addAction<FileOpenEvent>(HookNames::FileAfterOpen,
                                 [&](HookContext &, const FileOpenEvent &) { openedUi = true; });
  const auto cleanup = qScopeGuard([&]() { buffers.shutdown(); });
  const NodeIdentifier node{target.m_notebookId, target.m_path};
  QString snapshot, error;
  bool readOnly = true;
  QVERIFY(buffers.listBuffers().isEmpty());
  QVERIFY2(buffers.readTextSnapshot(node, &snapshot, &readOnly, &error), qPrintable(error));
  QCOMPARE(snapshot, QString::fromUtf8(original));
  QVERIFY(buffers.listBuffers().isEmpty());
  bool done = false, saved = false;
  QVERIFY(buffers.editTextSnapshot(
              node, snapshot,
              [](const Buffer2 &, const QString &p_source, QString *p_replacement, QString *) {
                *p_replacement = p_source;
                p_replacement->replace(QStringLiteral("[ ]"), QStringLiteral("[x]"));
                return true;
              },
              [&](bool p_saved, const QString &p_error) {
                saved = p_saved;
                error = p_error;
                done = true;
              }) > 0);
  QTRY_VERIFY_WITH_TIMEOUT(done, 10000);
  QVERIFY2(saved, qPrintable(error));
  QVERIFY(!openedUi);
  QVERIFY(buffers.listBuffers().isEmpty());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("## Tasks\n- [x] task\n"));

  auto shared = buffers.openBuffer(node);
  QVERIFY(shared.isValid());
  QVERIFY(buffers.readTextSnapshot(node, &snapshot, &readOnly, &error));
  QCOMPARE(buffers.listBuffers().size(), 1);
  buffers.registerActiveWriter(shared.id(), 1,
                               []() -> QString { throw std::runtime_error("writer unavailable"); });
  QVERIFY(!buffers.readTextSnapshot(node, &snapshot, &readOnly, &error));
  QVERIFY(snapshot.isEmpty()); // A failed editor capture never exposes stale persisted bytes.
  QVERIFY(!error.isEmpty());
  QCOMPARE(buffers.listBuffers().size(), 1);
  buffers.unregisterActiveWriter(shared.id(), 1);
  QVERIFY(buffers.closeBuffer(shared.id()));
}

void TestBuffer::testNoteOperationsCreateRenameTrash() {
  NoteOperationFixture fixture(m_context);
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  NoteOperationRequest create;
  create.kind = NoteOperationKind::Create;
  create.notebookId = m_notebookId;
  create.name = QStringLiteral("domain-created.md");
  create.authorized = []() { return true; };
  const auto token = fixture.operations.execute(create);
  QCOMPARE(finished.count(), 0);
  QVERIFY(finished.wait(10000));
  QCOMPARE(finished.first().first().toULongLong(), token);
  auto result = qvariant_cast<NoteOperationResult>(finished.takeFirst().at(1));
  QVERIFY2(result.errorCode.isEmpty(), qPrintable(result.errorCode));
  QVERIFY(result.committed && result.saved);
  QVERIFY(!result.nodeId.isEmpty());
  const auto id = result.nodeId;
  QCOMPARE(result.relativePath, create.name);
  const auto path = fixture.notebooks.buildAbsolutePath(m_notebookId, create.name);
  QVERIFY(QFileInfo(path).isFile());
  QCOMPARE(QFileInfo(path).size(), qint64(0));

  fixture.operations.execute(create);
  QVERIFY(finished.wait(10000));
  result = qvariant_cast<NoteOperationResult>(finished.takeFirst().at(1));
  QCOMPARE(result.errorCode, QStringLiteral("name_conflict"));
  QVERIFY(!result.committed && !result.saved);

  auto buffer = fixture.buffers.openBuffer({m_notebookId, create.name});
  QVERIFY(buffer.isValid());
  int before = 0, after = 0;
  bool hooksOutsideGate = true;
  fixture.hooks.addAction<NodeRenameEvent>(
      HookNames::NodeBeforeRename, [&](HookContext &, const NodeRenameEvent &) {
        ++before;
        NotebookIoGate::ScopedTryLock lock(fixture.gate, m_notebookId, 0);
        hooksOutsideGate = hooksOutsideGate && lock.isLocked();
      });
  fixture.hooks.addAction<NodeRenameEvent>(
      HookNames::NodeAfterRename, [&](HookContext &, const NodeRenameEvent &) {
        ++after;
        NotebookIoGate::ScopedTryLock lock(fixture.gate, m_notebookId, 0);
        hooksOutsideGate = hooksOutsideGate && lock.isLocked();
      });
  NoteOperationRequest rename;
  rename.kind = NoteOperationKind::Rename;
  rename.notebookId = m_notebookId;
  rename.nodeId = id;
  rename.relativePath = create.name;
  rename.expectedPath = create.name;
  rename.name = QStringLiteral("domain-renamed.md");
  rename.authorized = create.authorized;
  fixture.operations.execute(rename);
  QVERIFY(finished.wait(10000));
  result = qvariant_cast<NoteOperationResult>(finished.takeFirst().at(1));
  QVERIFY2(result.errorCode.isEmpty(), qPrintable(result.errorCode));
  QVERIFY(result.committed && result.saved);
  QCOMPARE(result.nodeId, id);
  QCOMPARE(fixture.notebooks.getNodePathById(m_notebookId, id), rename.name);
  QCOMPARE(fixture.buffers.getBuffer(buffer.id()).value(QStringLiteral("filePath")).toString(),
           rename.name);
  QCOMPARE(before, 1);
  QCOMPARE(after, 1);
  QVERIFY(hooksOutsideGate);
  QVERIFY(!fixture.buffers.isContentReplacementActive(buffer.id()));

  NoteOperationRequest trash = rename;
  trash.kind = NoteOperationKind::Trash;
  trash.relativePath = rename.name;
  trash.expectedPath = rename.name;
  trash.expectedFileSha256 = QCryptographicHash::hash(QByteArray(), QCryptographicHash::Sha256);
  fixture.operations.execute(trash);
  QVERIFY(finished.wait(10000));
  result = qvariant_cast<NoteOperationResult>(finished.takeFirst().at(1));
  QVERIFY2(result.errorCode.isEmpty(), qPrintable(result.errorCode));
  QVERIFY(result.committed && result.saved && !result.recoveryRequired);
  QVERIFY(!QFileInfo::exists(fixture.notebooks.buildAbsolutePath(m_notebookId, rename.name)));
  QVERIFY(!QDir(fixture.notebooks.getRecycleBinPath(m_notebookId))
               .entryList(QDir::AllEntries | QDir::NoDotAndDotDot)
               .isEmpty());
}

void TestBuffer::testNoteOperationsRefuseDirtyAndStale_data() {
  QTest::addColumn<QString>("condition");
  QTest::addColumn<QString>("errorCode");
  QTest::newRow("dirty") << QStringLiteral("dirty") << QStringLiteral("unsaved_changes");
  QTest::newRow("unreported-dirty")
      << QStringLiteral("unreported") << QStringLiteral("unsaved_changes");
  QTest::newRow("stale-digest") << QStringLiteral("digest")
                                << QStringLiteral("precondition_failed");
  QTest::newRow("moved") << QStringLiteral("moved") << QStringLiteral("precondition_failed");
  QTest::newRow("read-only") << QStringLiteral("read-only") << QStringLiteral("read_only");
  QTest::newRow("revoked") << QStringLiteral("revoked") << QStringLiteral("forbidden");
  QTest::newRow("protected") << QStringLiteral("protected")
                             << QStringLiteral("protected_note_unavailable");
  QTest::newRow("binary") << QStringLiteral("binary") << QStringLiteral("unsupported_note_type");
}

void TestBuffer::testNoteOperationsRefuseDirtyAndStale() {
  QFETCH(QString, condition);
  QFETCH(QString, errorCode);
  const QByteArray original("guarded original\n");
  const auto suffix = condition == QLatin1String("protected") ? QStringLiteral(".vne")
                      : condition == QLatin1String("binary")  ? QStringLiteral(".pdf")
                                                              : QStringLiteral(".md");
  const auto target =
      createReplacementTarget(QStringLiteral("domain-guard-") + condition + suffix, original);
  NoteOperationFixture fixture(m_context);
  auto request = noteRequest(target, NoteOperationKind::Replace, original);
  request.text = QStringLiteral("must not be installed");
  Buffer2 buffer;
  QString currentPath = replacementFilePath(target);
  if (condition == QLatin1String("dirty") || condition == QLatin1String("unreported") ||
      condition == QLatin1String("read-only")) {
    FileOpenSettings settings;
    settings.m_readOnly = condition == QLatin1String("read-only");
    buffer = fixture.buffers.openBuffer({m_notebookId, target.m_path}, settings);
    QVERIFY(buffer.isValid());
    if (condition != QLatin1String("read-only")) {
      fixture.buffers.registerActiveWriter(buffer.id(), 1,
                                           []() { return QStringLiteral("draft"); });
      if (condition == QLatin1String("dirty"))
        fixture.buffers.markDirty(buffer.id());
    }
  } else if (condition == QLatin1String("digest")) {
    request.expectedFileSha256 = QCryptographicHash::hash("stale", QCryptographicHash::Sha256);
  } else if (condition == QLatin1String("moved")) {
    const auto newName = QStringLiteral("domain-guard-moved-new.md");
    QVERIFY(fixture.notebooks.renameFile(m_notebookId, target.m_path, newName));
    currentPath = fixture.notebooks.buildAbsolutePath(m_notebookId, newName);
  } else if (condition == QLatin1String("revoked")) {
    request.authorized = []() { return false; };
  }
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  fixture.operations.execute(request);
  QCOMPARE(finished.count(), 0);
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QCOMPARE(result.errorCode, errorCode);
  QVERIFY(!result.committed && !result.saved);
  QCOMPARE(readReplacementFile(currentPath), original);
  if (buffer.isValid())
    QVERIFY(!fixture.buffers.isContentReplacementActive(buffer.id()));
}

void TestBuffer::testNoteOperationsPreserveEncoding_data() {
  QTest::addColumn<QByteArray>("original");
  QTest::addColumn<QString>("text");
  QTest::addColumn<QByteArray>("expected");
  QTest::addColumn<bool>("append");
  QTest::newRow("replace-crlf-bom")
      << QByteArray::fromHex("efbbbf") + "old\r\n"
      << QStringLiteral("new\nline\n") << QByteArray::fromHex("efbbbf") + "new\r\nline\r\n"
      << false;
  QTest::newRow("append-crlf") << QByteArray("old\r\n") << QStringLiteral("next\n")
                               << QByteArray("old\r\nnext\r\n") << true;
  auto *codec = QTextCodec::codecForName("GB18030");
  QTest::newRow("append-gb18030") << codec->fromUnicode(QString::fromUtf8("原文\n"))
                                  << QString::fromUtf8("追加\n")
                                  << codec->fromUnicode(QString::fromUtf8("原文\n追加\n")) << true;
}

void TestBuffer::testNoteOperationsPreserveEncoding() {
  QFETCH(QByteArray, original);
  QFETCH(QString, text);
  QFETCH(QByteArray, expected);
  QFETCH(bool, append);
  const auto target = createReplacementTarget(
      QStringLiteral("domain-encoding-%1.md").arg(QString::fromLatin1(QTest::currentDataTag())),
      original);
  NoteOperationFixture fixture(m_context);
  int before = 0, after = 0;
  fixture.hooks.addAction<BufferEvent>(HookNames::FileBeforeSave,
                                       [&](HookContext &, const BufferEvent &) { ++before; });
  fixture.hooks.addAction<BufferEvent>(HookNames::FileAfterSave,
                                       [&](HookContext &, const BufferEvent &) {
                                         ++after;
                                         throw std::runtime_error("test after-hook failure");
                                       });
  auto request = noteRequest(
      target, append ? NoteOperationKind::Append : NoteOperationKind::Replace, original);
  request.text = text;
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  fixture.operations.execute(request);
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QVERIFY(result.committed && result.saved);
  QCOMPARE(result.errorCode, QStringLiteral("after_hook_failed"));
  QCOMPARE(result.fileSha256, QCryptographicHash::hash(expected, QCryptographicHash::Sha256));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), expected);
  QCOMPARE(before, 1);
  QCOMPARE(after, 1);
  QVERIFY(fixture.buffers.listBuffers().isEmpty());
}

void TestBuffer::testNoteOperationsRejectChangingHook() {
  const QByteArray original("clean note\n");
  const auto target = createReplacementTarget(QStringLiteral("domain-hook-change.md"), original);
  NoteOperationFixture fixture(m_context);
  auto buffer = fixture.buffers.openBuffer({m_notebookId, target.m_path});
  QString editor = QString::fromUtf8(original);
  fixture.buffers.registerActiveWriter(buffer.id(), 1, [&]() { return editor; });
  fixture.hooks.addAction<BufferEvent>(
      HookNames::FileBeforeSave,
      [&](HookContext &, const BufferEvent &) { editor = QStringLiteral("hook draft"); });
  auto request = noteRequest(target, NoteOperationKind::Replace, original);
  request.text = QStringLiteral("external replacement");
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  fixture.operations.execute(request);
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QCOMPARE(result.errorCode, QStringLiteral("precondition_failed"));
  QVERIFY(!result.committed && !result.saved);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), original);
  QCOMPARE(editor, QStringLiteral("hook draft"));
  QVERIFY(!fixture.buffers.isContentReplacementActive(buffer.id()));
}

void TestBuffer::testNoteOperationsPartialSave() {
  const QByteArray original("durable original\n");
  const auto target = createReplacementTarget(QStringLiteral("domain-partial.md"), original);
  NoteOperationFixture fixture(m_context);
  ReplacementWriteFailureService failing(m_context, &fixture.hooks, &fixture.gate,
                                         AutoSavePolicy::None);
  failing.setSyncWorkQueueManager(&fixture.queues);
  failing.failurePath = replacementFilePath(target);
  fixture.services.registerService<BufferService>(&failing);
  auto request = noteRequest(target, NoteOperationKind::Replace, original);
  request.text = QStringLiteral("recoverable replacement\n");
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  fixture.operations.execute(request);
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QVERIFY(result.committed && !result.saved);
  QCOMPARE(result.errorCode, QStringLiteral("save_failed"));
  QCOMPARE(readReplacementFile(failing.failurePath), original);
  QCOMPARE(failing.listBuffers().size(), 1);
  const auto id = failing.listBuffers().first().toObject().value(QStringLiteral("id")).toString();
  QVERIFY(failing.isDirty(id));
  QVERIFY(!failing.isContentReplacementActive(id));
  QCOMPARE(failing.getBufferHandle(id).getContentRaw(), request.text.toUtf8());
  failing.closeBuffer(id);
  fixture.services.registerService<BufferService>(&fixture.buffers);
}

void TestBuffer::testNoteOperationsGateBusyAndCancel() {
  const QByteArray original("not renamed\n");
  const auto target = createReplacementTarget(QStringLiteral("domain-busy.md"), original);
  NoteOperationFixture fixture(m_context);
  auto request = noteRequest(target, NoteOperationKind::Rename, original);
  request.name = QStringLiteral("domain-busy-renamed.md");
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  {
    ReplacementGateBarrier barrier(fixture.gate, m_notebookId);
    fixture.operations.execute(request);
    QVERIFY(finished.wait(10000)); // Completion does not require the GUI to acquire the gate.
    const auto result = qvariant_cast<NoteOperationResult>(finished.takeFirst().at(1));
    QCOMPARE(result.errorCode, QStringLiteral("resource_busy"));
    QVERIFY(!result.committed);
  }
  const auto token = fixture.operations.execute(request);
  fixture.operations.cancel(token);
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QCOMPARE(result.errorCode, QStringLiteral("cancelled"));
  QVERIFY(!result.committed);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), original);
}

void TestBuffer::testNoteOperationsShutdownPendingNode() {
  const QByteArray original("cancel before metadata commitment\n");
  const auto target = createReplacementTarget(QStringLiteral("domain-shutdown.md"), original);
  NoteOperationFixture fixture(m_context);
  const auto buffer = fixture.buffers.openBuffer({m_notebookId, target.m_path});
  QVERIFY(buffer.isValid());
  ReplacementObserver observer(fixture.buffers);
  ReplacementPreparationBarrier barrier;
  auto request = noteRequest(target, NoteOperationKind::Rename, original);
  request.name = QStringLiteral("domain-shutdown-renamed.md");
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  fixture.operations.execute(request);
  QTRY_VERIFY_WITH_TIMEOUT(fixture.buffers.isContentReplacementActive(buffer.id()), 5000);
  fixture.operations.shutdown();
  barrier.release();
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QCOMPARE(result.errorCode, QStringLiteral("cancelled"));
  QVERIFY(!result.committed && !result.saved);
  QVERIFY(!fixture.buffers.isContentReplacementActive(buffer.id()));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), original);
  QCOMPARE(observer.states.size(), 2);
  QVERIFY(observer.states.first().active);
  QVERIFY(!observer.states.last().active);
}

void TestBuffer::testNoteOperationsCommentFailure() {
  const QByteArray original("note with unsaved comments\n");
  const auto target = createReplacementTarget(QStringLiteral("domain-comments.md"), original);
  NoteOperationFixture fixture(m_context);
  auto participant = fixture.comments.registerFlushParticipant(
      {m_notebookId, target.m_path}, []() { throw std::runtime_error("comment capture failed"); },
      1);
  auto request = noteRequest(target, NoteOperationKind::Trash, original);
  QSignalSpy finished(&fixture.operations, &NoteOperationService::finished);
  fixture.operations.execute(request);
  QVERIFY(finished.wait(10000));
  const auto result = qvariant_cast<NoteOperationResult>(finished.first().at(1));
  QCOMPARE(result.errorCode, QStringLiteral("comments_not_saved"));
  QVERIFY(!result.committed);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), original);
}

void TestBuffer::testWriterCaptureAvailability() {
  const auto target = createReplacementTarget(QStringLiteral("domain-capture.md"));
  NoteOperationFixture fixture(m_context);
  const auto buffer = fixture.buffers.openBuffer({m_notebookId, target.m_path});
  bool hasWriter = true;
  QString text;
  QVERIFY(!fixture.buffers.captureActiveWriterContent(buffer.id(), &text, &hasWriter));
  QVERIFY(!hasWriter);
  fixture.buffers.registerActiveWriter(
      buffer.id(), 1, []() -> QString { throw std::runtime_error("unavailable editor"); });
  QVERIFY(!fixture.buffers.captureActiveWriterContent(buffer.id(), &text, &hasWriter));
  QVERIFY(hasWriter);
}

void TestBuffer::testSnapshotPublicationChains() {
  const auto target = createReplacementTarget(QStringLiteral("publication-chain.todo"), "base");
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  QCOMPARE(note.getContentRaw(), QByteArray("base"));
  QObject owner;
  int base = note.getRevision();
  const int loadedBase = base;
  const auto token = buffers.registerSnapshotWriter(note.id(), &owner, 11, [&]() { return base; });
  QVERIFY(token != 0);
  QString text = QStringLiteral("first draft");
  buffers.registerActiveWriter(note.id(), 11, [&]() { return text; });
  QString observed;
  QVERIFY(buffers.captureActiveWriterContent(note.id(), &observed));
  QCOMPARE(buffers.snapshotPublication(note.id()).writerToken, quint64(0));
  buffers.pauseInstall = true;
  buffers.markDirty(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  auto fact = buffers.snapshotPublication(note.id(), token);
  QVERIFY(fact.busy && fact.ownPending && !fact.foreignPending);
  QCOMPARE(fact.coreRevision, loadedBase);
  const auto foreign = buffers.snapshotPublication(note.id(), token + 1);
  QVERIFY(foreign.foreignPending && !foreign.ownPending);
  // Undo is a newer editor revision even though its bytes are the loaded body.
  text = QStringLiteral("base");
  buffers.markDirty(note.id());
  const auto undoRevision = buffers.currentRevision(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  buffers.proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QTRY_COMPARE(buffers.lastSavedRevision(note.id()), undoRevision);
  fact = buffers.snapshotPublication(note.id(), token);
  QCOMPARE(fact.writerToken, token);
  QCOMPARE(fact.editorRevision, undoRevision);
  QCOMPARE(fact.chainStartRevision, loadedBase);
  QVERIFY(fact.durable);
  QCOMPARE(note.getContentRaw(), QByteArray("base"));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("base"));

  BufferSnapshotContext stale{token, fact.bufferEpoch, loadedBase, undoRevision - 1};
  const auto rejected = QtConcurrent::run([&]() {
                          return buffers.saveSnapshot(note.id(), QByteArray("stale"), stale);
                        }).result();
  QVERIFY(!rejected.installed && !rejected.saved);
  QCOMPARE(note.getContentRaw(), QByteArray("base"));

  // A token-zero same-text installation is foreign and breaks the entire chain.
  QVERIFY(note.setContentRaw(QByteArray("base")));
  const auto foreignRevision = note.getRevision();
  QCOMPARE(buffers.snapshotPublication(note.id()).writerToken, quint64(0));
  text = QStringLiteral("must not overwrite foreign stamp");
  buffers.markDirty(note.id());
  QVERIFY(!buffers.syncNow(note.id()));
  QCOMPARE(note.getRevision(), foreignRevision);
  QCOMPARE(note.getContentRaw(), QByteArray("base"));
  // An actual reload/reconciliation, not text equality, can establish a new base.
  base = foreignRevision;
  QVERIFY(buffers.syncNow(note.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), text.toUtf8());
  QObject otherOwner;
  int otherBase = note.getRevision();
  const auto otherToken =
      buffers.registerSnapshotWriter(note.id(), &otherOwner, 12, [&]() { return otherBase; });
  buffers.registerActiveWriter(note.id(), 12, [&]() { return text; });
  buffers.markDirty(note.id());
  QVERIFY(buffers.pullActiveWriterContent(note.id()));
  QCOMPARE(buffers.snapshotPublication(note.id()).writerToken, otherToken);
  buffers.registerActiveWriter(note.id(), 11, [&]() { return text; });
  buffers.markDirty(note.id());
  QVERIFY(!buffers.syncNow(note.id())); // Same bytes from another live token are foreign.
}

void TestBuffer::testManualSaveJoinsPriorAutosave_data() {
  QTest::addColumn<bool>("stringOverload");
  QTest::newRow("buffer-handle") << false;
  QTest::newRow("service-string") << true;
}

void TestBuffer::testManualSaveJoinsPriorAutosave() {
  QFETCH(bool, stringOverload);
  const auto target = createReplacementTarget(
      QStringLiteral("manual-join-%1.todo").arg(stringOverload), "old bytes");
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  QCOMPARE(note.getContentRaw(), QByteArray("old bytes"));
  QObject owner;
  int base = note.getRevision();
  const auto token = buffers.registerSnapshotWriter(note.id(), &owner, 21, [&]() { return base; });
  const QString text = QStringLiteral("actual editor snapshot");
  buffers.registerActiveWriter(note.id(), 21, [&]() { return text; });
  buffers.pauseInstall = true;
  buffers.markDirty(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  QVERIFY(!buffers.isDirty(note.id())); // Earlier autosave already cleared dirty.
  QVERIFY(buffers.syncNow(note.id()));  // Duplicate Ctrl+S preparation joins as well.
  bool eventLoopRan = false;
  QTimer::singleShot(0, [&]() {
    eventLoopRan = true;
    buffers.proceed.release();
  });
  QVERIFY(stringOverload ? buffers.saveBuffer(note.id()) : note.save());
  QVERIFY(eventLoopRan);
  QCOMPARE(buffers.workerSaves.load(), 1);
  QCOMPARE(buffers.guiSaves.load(), stringOverload ? 1 : 0);
  const auto fact = buffers.snapshotPublication(note.id(), token);
  QVERIFY(fact.durable);
  QCOMPARE(fact.editorRevision, buffers.currentRevision(note.id()));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), text.toUtf8());
  QCOMPARE(note.getContentRaw(), text.toUtf8());

  // Saving the unchanged editor again must await this write, not reuse its old receipt.
  base = note.getRevision();
  buffers.pauseInstall = true;
  bool repeatedWriteEntered = false;
  QTimer releaseRepeatedWrite;
  releaseRepeatedWrite.setSingleShot(true);
  connect(&releaseRepeatedWrite, &QTimer::timeout, &releaseRepeatedWrite, [&]() {
    repeatedWriteEntered = buffers.entered.tryAcquire(1, 5000);
    buffers.proceed.release();
  });
  releaseRepeatedWrite.start(0);
  QVERIFY(stringOverload ? buffers.saveBuffer(note.id()) : note.save());
  QVERIFY(repeatedWriteEntered);
  const auto repeatedFact = buffers.snapshotPublication(note.id(), token);
  QVERIFY(repeatedFact.durable);
  QVERIFY(repeatedFact.coreRevision > base);
  QCOMPARE(repeatedFact.editorRevision, fact.editorRevision);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), text.toUtf8());
}

void TestBuffer::testBusySaveExcludesGuiMutators() {
  const auto target = createReplacementTarget(QStringLiteral("busy-core-writes.todo"), "original");
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  QCOMPARE(note.getContentRaw(), QByteArray("original"));
  QObject owner;
  int base = note.getRevision();
  buffers.registerSnapshotWriter(note.id(), &owner, 31, [&]() { return base; });
  buffers.registerActiveWriter(note.id(), 31, []() { return QStringLiteral("queued body"); });
  buffers.markDirty(note.id());
  buffers.pauseInstall = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  QVERIFY(!note.setContentRaw("GUI overwrite"));
  QVERIFY(!buffers.setContentRaw(note.id(), "GUI overwrite"));
  QVERIFY(!note.setContent(QStringLiteral("{}")));
  QVERIFY(!note.reload());
  QVERIFY(!buffers.pullActiveWriterContent(note.id()));
  QString error;
  QVERIFY(!buffers.saveForSnapshot(note.id(), 0, &error));
  for (auto policy : {AutoSavePolicy::None, AutoSavePolicy::BackupFile}) {
    buffers.setAutoSavePolicy(policy);
    buffers.markDirty(note.id());
    QVERIFY(!buffers.syncNow(note.id()));
  }
  QCOMPARE(note.getRevision(), base);
  VxCoreError unavailable = VXCORE_OK;
  QVERIFY(note.getContentRaw(&unavailable).isEmpty());
  QCOMPARE(unavailable, VXCORE_ERR_INVALID_STATE);
  buffers.proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QCOMPARE(note.getContentRaw(), QByteArray("queued body"));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("queued body"));
  QCOMPARE(buffers.workerSaves.load(), 1);
}

void TestBuffer::testManualSaveRejectsNewerEdit() {
  const auto target = createReplacementTarget(QStringLiteral("manual-newer.todo"), "original");
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  note.getContentRaw();
  QObject owner;
  int base = note.getRevision();
  buffers.registerSnapshotWriter(note.id(), &owner, 41, [&]() { return base; });
  QString text = QStringLiteral("requested");
  buffers.registerActiveWriter(note.id(), 41, [&]() { return text; });
  buffers.markDirty(note.id());
  buffers.pauseInstall = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  QTimer::singleShot(0, [&]() {
    text = QStringLiteral("newer edit during manual wait");
    buffers.markDirty(note.id());
    buffers.proceed.release();
  });
  QVERIFY(!note.save());
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QVERIFY(buffers.isDirty(note.id()));
  QVERIFY(buffers.lastSavedRevision(note.id()) < buffers.currentRevision(note.id()));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("requested"));
  // Saving the newer revision while the prior job is still admitted captures
  // authoritative editor bytes, never the older raw core snapshot.
  buffers.pauseInstall = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  text = QStringLiteral("newest manual snapshot");
  buffers.markDirty(note.id());
  QTimer::singleShot(0, [&]() { buffers.proceed.release(); });
  QVERIFY(note.save());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), text.toUtf8());
}

void TestBuffer::testSnapshotTokenLifetimeAndRetirement() {
  const auto target = createReplacementTarget(QStringLiteral("token-lifetime.todo"), "original");
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  note.getContentRaw();
  int base = note.getRevision();
  alignas(QObject) unsigned char storage[sizeof(QObject)];
  auto *owner = new (storage) QObject;
  const auto destroyOwner = qScopeGuard([&]() { owner->~QObject(); });
  const auto oldToken =
      buffers.registerSnapshotWriter(note.id(), owner, 51, [&]() { return base; });
  buffers.registerActiveWriter(note.id(), 51, []() { return QStringLiteral("old owner body"); });
  buffers.markDirty(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QCOMPARE(buffers.snapshotPublication(note.id()).writerToken, oldToken);
  owner->~QObject();
  owner = new (storage) QObject; // Deterministic address AND writer-key reuse.
  const auto token = buffers.registerSnapshotWriter(note.id(), owner, 51, [&]() { return base; });
  QVERIFY(token > oldToken);
  buffers.registerActiveWriter(note.id(), 51, []() { return QStringLiteral("owned"); });
  buffers.markDirty(note.id());
  QVERIFY(!buffers.syncNow(note.id())); // Reused QObject address cannot claim old token's chain.
  QCOMPARE(note.getContentRaw(), QByteArray("old owner body"));
  base = note.getRevision(); // A real load establishes the replacement binding's base.
  buffers.pauseAfterSave = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  // Actual IO is done but the worker has not published its result yet. Retiring
  // this live epoch must prevent both late publication and GUI accounting.
  const auto epoch = buffers.snapshotPublication(note.id()).bufferEpoch;
  QVERIFY(buffers.closeBuffer(note.id()));
  QVERIFY(!buffers.snapshotPublication(note.id(), token).live);
  buffers.proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QVERIFY(buffers.shutdown());
  QVERIFY(!buffers.snapshotPublication(note.id(), oldToken).live);
  QCOMPARE(buffers.lastSavedRevision(note.id()), quint64(0));
  auto reopened = buffers.openBufferByNodeId(target.m_id);
  QVERIFY(reopened.isValid());
  QVERIFY(buffers.snapshotPublication(reopened.id()).bufferEpoch > epoch);
  QCOMPARE(buffers.snapshotPublication(reopened.id()).writerToken, quint64(0));
  buffers.closeBuffer(reopened.id());
}

void TestBuffer::testMemoryPublicationZeroDelta() {
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  QSemaphore entered;
  QSemaphore proceed;
  std::atomic_bool pause{false};
  QByteArray durable;
  MemoryBufferSource source;
  source.address = QStringLiteral("vx://publication-memory");
  source.displayName = QStringLiteral("Publication memory");
  source.editorType = QStringLiteral("todo");
  source.content = "initial";
  source.save = [&](QByteArrayView bytes) {
    if (pause.exchange(false)) {
      entered.release();
      proceed.acquire();
    }
    durable = QByteArray(bytes.data(), bytes.size());
    return VXCORE_OK;
  };
  auto note = buffers.openMemoryBuffer(std::move(source));
  QVERIFY(note.isMemoryBacked());
  const auto cleanup = qScopeGuard([&]() {
    proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  QObject owner;
  int base = note.getRevision();
  const auto token = buffers.registerSnapshotWriter(note.id(), &owner, 61, [&]() { return base; });
  QString text = QStringLiteral("first");
  buffers.registerActiveWriter(note.id(), 61, [&]() { return text; });
  buffers.markDirty(note.id());
  pause = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(entered.tryAcquire(1, 5000));
  const auto installed = buffers.snapshotPublication(note.id(), token);
  QVERIFY(!installed.durable);
  proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  auto saved = buffers.snapshotPublication(note.id(), token);
  QCOMPARE(saved.coreRevision, installed.coreRevision); // CompleteSave adds zero.
  QVERIFY(saved.durable);
  QCOMPARE(saved.writerToken, token);
  QCOMPARE(durable, QByteArray("first"));

  base = saved.coreRevision;
  text = QStringLiteral("older callback");
  buffers.markDirty(note.id());
  pause = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(entered.tryAcquire(1, 5000));
  const auto oldOrigin = buffers.snapshotPublication(note.id());
  text = QStringLiteral("newer live source");
  buffers.markDirty(note.id());
  buffers.setAutoSavePolicy(AutoSavePolicy::None);
  QVERIFY(buffers.syncNow(note.id()));
  const auto newer = buffers.snapshotPublication(note.id(), token);
  QVERIFY(newer.coreRevision > oldOrigin.coreRevision);
  proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  saved = buffers.snapshotPublication(note.id(), token);
  QCOMPARE(saved.coreRevision, newer.coreRevision);
  QCOMPARE(saved.editorRevision, newer.editorRevision);
  QVERIFY(!saved.durable);
  QCOMPARE(note.getContentRaw(), text.toUtf8());
  QCOMPARE(durable, QByteArray("older callback"));

  // Even when a newer edit/undo has identical bytes and thus zero core delta,
  // the old completion must not regress that newer editor origin.
  base = saved.coreRevision;
  buffers.setAutoSavePolicy(AutoSavePolicy::AutoSave);
  buffers.markDirty(note.id());
  pause = true;
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(entered.tryAcquire(1, 5000));
  const auto sameCore = note.getRevision();
  buffers.markDirty(note.id());
  buffers.setAutoSavePolicy(AutoSavePolicy::None);
  QVERIFY(buffers.syncNow(note.id()));
  const auto latest = buffers.snapshotPublication(note.id());
  QCOMPARE(latest.coreRevision, sameCore);
  proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  saved = buffers.snapshotPublication(note.id());
  QCOMPARE(saved.coreRevision, sameCore);
  QCOMPARE(saved.editorRevision, latest.editorRevision);
  QVERIFY(!saved.durable);
}

void TestBuffer::testRawManualSavePreservesBinary() {
  const auto target = createReplacementTarget(QStringLiteral("raw-manual.bin"), "old");
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  const QByteArray bytes = QByteArray::fromHex("00ff80fe0d0a01007f");
  QVERIFY(note.setContentRaw(bytes));
  // An unregistered editor must not broaden the binary save capture policy.
  buffers.registerActiveWriter(note.id(), 71, []() { return QStringLiteral("not binary"); });
  QVERIFY(note.save());
  QCOMPARE(readReplacementFile(replacementFilePath(target)), bytes);
  QCOMPARE(note.getContentRaw(), bytes);
}

void TestBuffer::testSnapshotWorkerRejectsForeignStamp() {
  const auto target = createReplacementTarget(QStringLiteral("worker-foreign.todo"), "same bytes");
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  QCOMPARE(note.getContentRaw(), QByteArray("same bytes"));
  QObject owner;
  const int base = note.getRevision();
  const auto token =
      buffers.registerSnapshotWriter(note.id(), &owner, 81, [base]() { return base; });
  buffers.registerActiveWriter(note.id(), 81, []() { return QStringLiteral("stale snapshot"); });
  buffers.markDirty(note.id());
  buffers.pauseInstall = true;
  QSignalSpy failure(buffers.asQObject(), SIGNAL(bufferAutoSaveFailed(QString)));
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  // A separately owned backend path creates an unknown revision before worker
  // admission. No raw read is performed while a core operation is running.
  BufferCoreService foreign(m_context);
  QVERIFY(foreign.setContentRaw(note.id(), QByteArray("same bytes")));
  const int foreignRevision = foreign.getRevision(note.id());
  buffers.proceed.release();
  QTRY_COMPARE_WITH_TIMEOUT(failure.size(), 1, 5000);
  QTRY_VERIFY(!buffers.isSaveQueueBusy(note.id()));
  QCOMPARE(note.getRevision(), foreignRevision);
  QCOMPARE(note.getContentRaw(), QByteArray("same bytes"));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("same bytes"));
  const auto fact = buffers.snapshotPublication(note.id(), token);
  QCOMPARE(fact.writerToken, quint64(0));
  QVERIFY(!fact.durable);
  QCOMPARE(buffers.workerSaves.load(), 0);
  QCOMPARE(buffers.lastSavedRevision(note.id()), quint64(0));
}

void TestBuffer::testInstalledFailurePublishesOwnership() {
  const auto target = createReplacementTarget(QStringLiteral("installed-failure.todo"), "original");
  HookManager hooks;
  ReplacementWriteFailureService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  QCOMPARE(note.getContentRaw(), QByteArray("original"));
  buffers.failurePath = replacementFilePath(target);
  QObject owner;
  const int base = note.getRevision();
  const auto token =
      buffers.registerSnapshotWriter(note.id(), &owner, 91, [base]() { return base; });
  buffers.registerActiveWriter(note.id(), 91,
                               []() { return QStringLiteral("recoverable own body"); });
  buffers.markDirty(note.id());
  QSignalSpy failure(buffers.asQObject(), SIGNAL(bufferAutoSaveFailed(QString)));
  QVERIFY(buffers.syncNow(note.id()));
  QTRY_COMPARE_WITH_TIMEOUT(failure.size(), 1, 5000);
  QTRY_VERIFY(!buffers.isSaveQueueBusy(note.id()));
  const auto fact = buffers.snapshotPublication(note.id(), token);
  QCOMPARE(fact.writerToken, token);
  QCOMPARE(fact.editorRevision, buffers.currentRevision(note.id()));
  QVERIFY(fact.coreRevision > base);
  QVERIFY(!fact.durable);
  QCOMPARE(note.getContentRaw(), QByteArray("recoverable own body"));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("original"));
  QCOMPARE(buffers.lastSavedRevision(note.id()), quint64(0));
}

void TestBuffer::testManualSaveReportsActualFailure() {
  const auto target = createReplacementTarget(QStringLiteral("manual-failure.bin"), "persisted");
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  BufferService buffers(m_context, &hooks, AutoSavePolicy::None);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto path = replacementFilePath(target);
  const auto cleanup = qScopeGuard([&]() {
    buffers.shutdown();
    buffers.closeBuffer(note.id());
    QDir().rmdir(path);
    writeReplacementFile(path, QByteArray("persisted"));
  });
  QVERIFY(note.setContentRaw(QByteArray("unsaved binary")));
  QVERIFY(QFile::remove(path));
  QVERIFY(QDir().mkdir(path));
  VxCoreError error = VXCORE_OK;
  QVERIFY(!note.save(&error));
  QVERIFY(error != VXCORE_OK);
  QVERIFY(!buffers.saveBuffer(note.id()));
  QVERIFY(!buffers.snapshotPublication(note.id()).durable);
  QCOMPARE(note.getContentRaw(), QByteArray("unsaved binary"));
  QVERIFY(note.isModified());
}

void TestBuffer::testCoalescedSaveDoesNotAcknowledge() {
  const auto target = createReplacementTarget(QStringLiteral("coalesced-publication.todo"), "base");
  QVERIFY(!target.m_id.isEmpty());
  HookManager hooks;
  SnapshotBarrierService buffers(m_context, &hooks, AutoSavePolicy::AutoSave);
  auto note = buffers.openBufferByNodeId(target.m_id);
  const auto cleanup = qScopeGuard([&]() {
    buffers.proceed.release();
    buffers.shutdown();
    buffers.closeBuffer(note.id());
  });
  note.getContentRaw();
  QObject owner;
  const int base = note.getRevision();
  const auto token =
      buffers.registerSnapshotWriter(note.id(), &owner, 101, [base]() { return base; });
  QString text = QStringLiteral("running");
  buffers.registerActiveWriter(note.id(), 101, [&]() { return text; });
  buffers.pauseInstall = true;
  buffers.markDirty(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  QVERIFY(buffers.entered.tryAcquire(1, 5000));
  text = QStringLiteral("coalesced, never installed");
  buffers.markDirty(note.id());
  const auto supersededRevision = buffers.currentRevision(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  text = QStringLiteral("newest durable body");
  buffers.markDirty(note.id());
  QVERIFY(buffers.syncNow(note.id()));
  // Deliver synthetic settlement while the first real attempt is still gated.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
  QCOMPARE(buffers.lastSavedRevision(note.id()), quint64(0));
  QVERIFY(buffers.lastSavedRevision(note.id()) < supersededRevision);
  QCOMPARE(buffers.snapshotPublication(note.id(), token).writerToken, quint64(0));
  QCOMPARE(readReplacementFile(replacementFilePath(target)), QByteArray("base"));
  buffers.proceed.release();
  QTRY_VERIFY_WITH_TIMEOUT(!buffers.isSaveQueueBusy(note.id()), 5000);
  QTRY_COMPARE(buffers.lastSavedRevision(note.id()), buffers.currentRevision(note.id()));
  QCOMPARE(buffers.workerSaves.load(), 2);
  QCOMPARE(readReplacementFile(replacementFilePath(target)), text.toUtf8());
  QCOMPARE(buffers.snapshotPublication(note.id()).editorRevision,
           buffers.currentRevision(note.id()));
}

} // namespace tests

QTEST_GUILESS_MAIN(tests::TestBuffer)
#include "test_buffer.moc"
