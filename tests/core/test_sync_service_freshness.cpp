// Reconcile-on-open freshness and durable handoff. The first four cases
// exercise the ordinary gate; the Git case restarts the real notebook and
// holds its FIFO busy while delivering the enable completion.

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QSemaphore>
#include <QSignalSpy>
#include <QString>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/eventbridge.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/synccredentialsstore.h>
#include <core/services/syncservice.h>
#include <core/services/syncworkqueuemanager.h>

#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

#include "../helpers/keychain_guard.h"

using namespace vnotex;

namespace tests {
namespace {

class GitCredentials final : public SyncCredentialsStore {
public:
  using SyncCredentialsStore::SyncCredentialsStore;
  bool available = false;
  void retrieveCredentials(const QString &p_id) override {
    if (available)
      emit credentialsRetrieved(p_id, {QStringLiteral("git"), {}, QStringLiteral("local-only")});
    else
      emit credentialsError(p_id, QStringLiteral("not found"));
  }
};

} // namespace

class TestSyncServiceFreshness : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  void test_post_reconcile_triggers_when_stale();
  void test_post_reconcile_skips_when_fresh();
  void test_post_reconcile_skips_when_in_progress();
  void test_post_reconcile_skips_on_enable_failure();
  void offlineGitRestartQueuesBehindEnable();

private:
  QTemporaryDir m_profile;
  QMap<QByteArray, QByteArray> m_oldTemp;
  VxCoreContextHandle m_context = nullptr;
};

void TestSyncServiceFreshness::initTestCase() {
  QVERIFY(m_profile.isValid());
  for (const auto &key : {QByteArray("TMP"), QByteArray("TEMP"), QByteArray("TMPDIR")}) {
    m_oldTemp.insert(key, qgetenv(key.constData()));
    QVERIFY(qputenv(key.constData(), QFile::encodeName(m_profile.path())));
  }
  qRegisterMetaType<VxCoreError>("VxCoreError");
  // CRITICAL: enable test mode BEFORE creating vxcore context (per tests/AGENTS.md)
  vxcore_set_test_mode(1);
  VxCoreError err = vxcore_context_create(nullptr, &m_context);
  QVERIFY2(err == VXCORE_OK, "Failed to create vxcore context");
  QVERIFY(m_context != nullptr);
}

void TestSyncServiceFreshness::cleanupTestCase() {
  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
  for (auto it = m_oldTemp.cbegin(); it != m_oldTemp.cend(); ++it) {
    if (it.value().isNull())
      qunsetenv(it.key().constData());
    else
      qputenv(it.key().constData(), it.value());
  }
}

// Case 1: notebook last synced 10 minutes ago, no sync in progress.
// maybeTriggerPostReconcile must enqueue triggerSyncNow. We detect the
// trigger by spying on syncStarted, which fires from the work item that
// triggerSyncNow enqueues onto SyncWorkQueueManager.
void TestSyncServiceFreshness::test_post_reconcile_triggers_when_stale() {
  ServiceLocator services;
  NotebookCoreService notebookService(m_context);
  SyncCredentialsStore credStore(services);
  tests::KeychainGuard guard(&credStore);
  services.registerService<NotebookCoreService>(&notebookService);
  services.registerService<SyncCredentialsStore>(&credStore);
  SyncService syncService(services);

  const QString notebookId = QStringLiteral("test-nb-stale-triggers");

  // Let SyncService own its queue so it drains the worker before destroying
  // itself, including when an assertion returns before sync finishes.
  // Spy on syncStarted, which fires from triggerSyncNow's enqueued work.
  QSignalSpy startedSpy(&syncService, &SyncService::syncStarted);

  // Force the readiness check off (no real vxcore registration in this test)
  // and set lastSyncUtc to 10 minutes ago.
  syncService.testSetMaybeTriggerBypassReadinessCheck(true);
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  const qint64 tenMinutesAgo = nowMs - (10 * 60 * 1000);
  syncService.testForceLastSyncUtc(notebookId, tenMinutesAgo);

  // Invoke the post-reconcile gate. It should call triggerSyncNow, which
  // enqueues work that emits syncStarted on the next event-loop turn.
  syncService.testInvokeMaybeTriggerPostReconcile(notebookId);

  // syncStarted is emitted via QMetaObject::invokeMethod(... QueuedConnection)
  // from a worker; allow up to 2s for the bounce.
  const bool fired = startedSpy.wait(2000);
  QVERIFY2(fired, "syncStarted did not fire within 2s — triggerSyncNow was not called");
  QCOMPARE(startedSpy.first().at(0).toString(), notebookId);

  syncService.testSetMaybeTriggerBypassReadinessCheck(false);
  guard.cleanup();
}

// Case 2: notebook last synced 1 minute ago — within the 2-minute freshness
// window. maybeTriggerPostReconcile must NOT trigger. This is the critical
// "don't thrash" guarantee for rapid close/reopen cycles.
void TestSyncServiceFreshness::test_post_reconcile_skips_when_fresh() {
  ServiceLocator services;
  NotebookCoreService notebookService(m_context);
  SyncCredentialsStore credStore(services);
  tests::KeychainGuard guard(&credStore);
  services.registerService<NotebookCoreService>(&notebookService);
  services.registerService<SyncCredentialsStore>(&credStore);
  SyncService syncService(services);

  const QString notebookId = QStringLiteral("test-nb-fresh-skips");

  QSignalSpy startedSpy(&syncService, &SyncService::syncStarted);

  syncService.testSetMaybeTriggerBypassReadinessCheck(true);
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  const qint64 oneMinuteAgo = nowMs - (60 * 1000);
  syncService.testForceLastSyncUtc(notebookId, oneMinuteAgo);

  syncService.testInvokeMaybeTriggerPostReconcile(notebookId);

  // Negative assertion: confirm NO syncStarted within a short window. We
  // give the event loop a couple of spins to flush any pending invokes
  // (none should be queued because triggerSyncNow was never called).
  QTest::qWait(300);
  QCOMPARE(startedSpy.count(), 0);

  syncService.testSetMaybeTriggerBypassReadinessCheck(false);
  guard.cleanup();
}

// Case 3: sync is already in flight (per SyncWorkQueueManager state).
// maybeTriggerPostReconcile must NOT trigger another one. Defense against
// thrashing — even though the queue would coalesce, the gate avoids the
// spurious enqueue/coalesce cycle.
void TestSyncServiceFreshness::test_post_reconcile_skips_when_in_progress() {
  ServiceLocator services;
  NotebookCoreService notebookService(m_context);
  SyncCredentialsStore credStore(services);
  tests::KeychainGuard guard(&credStore);
  services.registerService<NotebookCoreService>(&notebookService);
  services.registerService<SyncCredentialsStore>(&credStore);
  SyncService syncService(services);

  const QString notebookId = QStringLiteral("test-nb-in-progress-skips");

  QSignalSpy startedSpy(&syncService, &SyncService::syncStarted);

  syncService.testSetMaybeTriggerBypassReadinessCheck(true);
  // Stale lastSync so the freshness gate does NOT short-circuit before the
  // in-progress check — we want the in-progress branch to be the sole gate.
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  const qint64 tenMinutesAgo = nowMs - (10 * 60 * 1000);
  syncService.testForceLastSyncUtc(notebookId, tenMinutesAgo);
  // Force in-flight via the existing seam used by test_sync_close_block.
  syncService.testSetInProgress(notebookId, true);
  QVERIFY(syncService.isSyncInProgress(notebookId));

  syncService.testInvokeMaybeTriggerPostReconcile(notebookId);

  QTest::qWait(300);
  QCOMPARE(startedSpy.count(), 0);

  // Reset the forced in-flight state so the queue dtor doesn't trip on it.
  syncService.testSetInProgress(notebookId, false);
  syncService.testSetMaybeTriggerBypassReadinessCheck(false);
  guard.cleanup();
}

// Case 4: notebook is NOT ready (isSyncEnabled / isSyncRegistered return false).
// This simulates the post-enable-failure aftermath: even if the reconcile
// wiring slips and the gate is invoked, the defense check must short-circuit
// so we never try to triggerSyncNow on a non-registered notebook.
// Production guarantee: reconcileSyncForNotebook only schedules the gate
// when SyncOps::enableSync returns VXCORE_OK, so in normal operation
// maybeTriggerPostReconcile never runs after enable failure. This test
// validates the defense in depth.
void TestSyncServiceFreshness::test_post_reconcile_skips_on_enable_failure() {
  ServiceLocator services;
  NotebookCoreService notebookService(m_context);
  SyncCredentialsStore credStore(services);
  tests::KeychainGuard guard(&credStore);
  services.registerService<NotebookCoreService>(&notebookService);
  services.registerService<SyncCredentialsStore>(&credStore);
  SyncService syncService(services);

  const QString notebookId = QStringLiteral("test-nb-enable-failed-skips");

  QSignalSpy startedSpy(&syncService, &SyncService::syncStarted);

  // No notebook was created and no registration was performed, so both
  // isSyncEnabled and isSyncRegistered return false. Do NOT bypass the
  // readiness check — that is the gate under test here. Also set a stale
  // lastSyncUtc so we know the gate isn't bailing on freshness instead.
  const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
  const qint64 tenMinutesAgo = nowMs - (10 * 60 * 1000);
  syncService.testForceLastSyncUtc(notebookId, tenMinutesAgo);
  QVERIFY(!syncService.isSyncEnabled(notebookId));
  QVERIFY(!syncService.isSyncRegistered(notebookId));

  syncService.testInvokeMaybeTriggerPostReconcile(notebookId);

  QTest::qWait(300);
  QCOMPARE(startedSpy.count(), 0);

  guard.cleanup();
}

void TestSyncServiceFreshness::offlineGitRestartQueuesBehindEnable() {
  const auto remote = m_profile.filePath(QStringLiteral("remote.git"));
  QCOMPARE(
      QProcess::execute(QStringLiteral("git"), {"init", "--bare", "--initial-branch=main", remote}),
      0);
  const auto url = QUrl::fromLocalFile(remote).toString(QUrl::FullyEncoded);
  const auto root = m_profile.filePath(QStringLiteral("notebook"));
  QString id;
  const auto lastSuccess = QDateTime::currentMSecsSinceEpoch();
  {
    NotebookCoreService desktop(m_context);
    id = desktop.createNotebook(root, QStringLiteral(R"({"name":"Offline Git"})"),
                                NotebookType::Bundled);
    QVERIFY(!id.isEmpty());
    QVERIFY(!desktop.createFile(id, {}, QStringLiteral("note.md")).isEmpty());
    auto config = desktop.getNotebookConfig(id);
    config[QStringLiteral("syncEnabled")] = true;
    config[QStringLiteral("syncBackend")] = QStringLiteral("git");
    config[QStringLiteral("syncRemoteUrl")] = url;
    config[QStringLiteral("autoSyncEnabled")] = true;
    QVERIFY(desktop.updateNotebookConfig(id, QString::fromUtf8(QJsonDocument(config).toJson())));
    const QJsonObject runtime{{"backend", "git"}, {"remoteUrl", url}};
    QCOMPARE(desktop.enableSync(id, QString::fromUtf8(QJsonDocument(runtime).toJson()),
                                QStringLiteral(R"({"pat":"local-only"})")),
             VXCORE_OK);
    desktop.setLastSyncUtc(id, lastSuccess);
    QCOMPARE(vxcore_prepare_shutdown(m_context), VXCORE_OK);
  }
  vxcore_context_destroy(m_context);
  m_context = nullptr;

  const auto utf8 = id.toUtf8();
  const char *book = utf8.constData();
  QCOMPARE(vxcore_context_begin_startup(&m_context), VXCORE_OK);
  QCOMPARE(vxcore_context_set_notebook_admission(
               m_context, [](const char *, void *) { return 1; }, nullptr),
           VXCORE_OK);
  QCOMPARE(vxcore_context_finish_headless_startup(m_context, &book, 1), VXCORE_OK);
  QCOMPARE(vxcore_notebook_prepare_offline_write(m_context, book, "note.md", ""), VXCORE_OK);
  const QByteArray offline("saved while the desktop was stopped\n");
  QFile note(QDir(root).filePath(QStringLiteral("note.md")));
  QVERIFY(note.open(QIODevice::WriteOnly));
  QCOMPARE(note.write(offline), qint64(offline.size()));
  note.close();
  vxcore_context_destroy(m_context);
  m_context = nullptr;

  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  ServiceLocator services;
  NotebookIoGate gate;
  NotebookCoreService desktop(m_context);
  desktop.setNotebookIoGate(&gate);
  HookManager hooks;
  EventBridge events(m_context);
  GitCredentials credentials(services);
  services.registerService(&desktop);
  services.registerService(&gate);
  services.registerService(&hooks);
  services.registerService(&events);
  services.registerService<SyncCredentialsStore>(&credentials);
  QSemaphore running, release;
  SyncService sync(services);
  QSignalSpy reconciled(&sync, &SyncService::reconcileFinished);
  QSignalSpy finished(&sync, &SyncService::syncFinished);
  QCOMPARE(desktop.getLastSyncUtc(id), lastSuccess);
  const auto pending = desktop.pendingOfflineSync(id);
  QVERIFY(!pending.isEmpty());
  hooks.doAction(HookNames::MainWindowAfterStart);
  QCOMPARE(reconciled.count(), 1);
  QCOMPARE(qvariant_cast<VxCoreError>(reconciled.takeFirst().at(1)), VXCORE_ERR_SYNC_AUTH_FAILED);
  QCOMPARE(desktop.pendingOfflineSync(id), pending);

  credentials.available = true;
  hooks.doAction(HookNames::MainWindowAfterStart);
  // Deliver the posted enable callback only after the same runner has
  // entered the next item. Its running flag cannot clear under the gate.
  auto *queue = sync.workQueueManager();
  const auto unblock = qScopeGuard([&]() { release.release(); });
  QCOMPARE(queue->enqueue(id,
                          [&]() {
                            running.release();
                            release.acquire();
                          }),
           SyncWorkQueueManager::EnqueueResult::Accepted);
  QVERIFY(running.tryAcquire(1, 10000));
  QCoreApplication::sendPostedEvents(&sync, QEvent::MetaCall);
  QCOMPARE(reconciled.count(), 1);
  QCOMPARE(qvariant_cast<VxCoreError>(reconciled.first().at(1)), VXCORE_OK);
  QCOMPARE(queue->queueDepth(id), 1);
  QVERIFY(finished.isEmpty());
  emit events.syncFinished(id, VXCORE_OK);
  QCOMPARE(finished.count(), 1);
  QCOMPARE(desktop.pendingOfflineSync(id), pending);
  finished.clear();
  release.release();
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
  QCOMPARE(qvariant_cast<VxCoreError>(finished.first().at(1)), VXCORE_OK);
  QVERIFY(desktop.pendingOfflineSync(id).isEmpty());
  QProcess git;
  git.start(QStringLiteral("git"), {"--git-dir=" + remote, "show", "main:note.md"});
  QVERIFY(git.waitForFinished(10000));
  QCOMPARE(git.exitCode(), 0);
  QCOMPARE(git.readAllStandardOutput(), offline);
}

} // namespace tests

QTEST_GUILESS_MAIN(tests::TestSyncServiceFreshness)
#include "test_sync_service_freshness.moc"
