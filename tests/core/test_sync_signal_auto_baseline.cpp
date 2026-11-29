// Consumer contracts for saved-content synchronization:
// * The production auto route pushes saved bytes and reports paired service lifecycle signals.
// * An explicit vxcore sync round reaches EventBridge once, preserving raw lifecycle payloads.

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QtTest>

#include <test_helper.h>

#include <core/nodeidentifier.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/eventbridge.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/synccredentialsstore.h>
#include <core/services/syncservice.h>
#include <temp_dir_fixture.h>

#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

#include "../helpers/keychain_guard.h"

using namespace vnotex;

namespace tests {

class TestSyncSignalAutoBaseline : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();

  void autoSaveSyncsContent();
  void coreSyncLifecycleReachesEventBridgeOnce();

private:
  // Initialize a bare git repo and seed it with one commit so the GitSyncBackend
  // can fetch/clone it. Returns the file:// URL, or empty on failure.
  static QString seedBareRepo(const QString &p_bareRepoPath, TempDirFixture &p_workTemp);
  void verifySavedContentSync(bool p_autoRoute);
};

void TestSyncSignalAutoBaseline::initTestCase() {
  // CRITICAL: must run BEFORE vxcore_context_create. Without this, vxcore
  // points at real AppData and corrupts user state.
  vxcore_set_test_mode(1);
}

QString TestSyncSignalAutoBaseline::seedBareRepo(const QString &p_bareRepoPath,
                                                 TempDirFixture &p_workTemp) {
  // Try with explicit initial branch (newer git); fall back without if it fails.
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("init"), QStringLiteral("--bare"),
                         QStringLiteral("--initial-branch=main"), p_bareRepoPath}) != 0) {
    QDir().rmpath(p_bareRepoPath);
    if (QProcess::execute(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("--bare"),
                                                  p_bareRepoPath}) != 0) {
      return QString();
    }
  }

  QString workDir = p_workTemp.filePath(QStringLiteral("seed_work_") +
                                        QString::number(QDateTime::currentMSecsSinceEpoch()));
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("clone"), p_bareRepoPath, workDir}) != 0) {
    return QString();
  }

  QProcess::execute(QStringLiteral("git"),
                    {QStringLiteral("-C"), workDir, QStringLiteral("config"),
                     QStringLiteral("user.email"), QStringLiteral("seed@example.com")});
  QProcess::execute(QStringLiteral("git"), {QStringLiteral("-C"), workDir, QStringLiteral("config"),
                                            QStringLiteral("user.name"), QStringLiteral("Seed")});

  QFile seed(workDir + QStringLiteral("/seed.md"));
  if (!seed.open(QIODevice::WriteOnly)) {
    return QString();
  }
  seed.write("# Seed\n");
  seed.close();

  if (QProcess::execute(
          QStringLiteral("git"),
          {QStringLiteral("-C"), workDir, QStringLiteral("add"), QStringLiteral("seed.md")}) != 0) {
    return QString();
  }
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("commit"),
                         QStringLiteral("-m"), QStringLiteral("seed")}) != 0) {
    return QString();
  }
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("push"),
                         QStringLiteral("origin"), QStringLiteral("HEAD")}) != 0) {
    return QString();
  }

  QString normalized = QDir::fromNativeSeparators(p_bareRepoPath);
  if (!normalized.startsWith(QLatin1Char('/'))) {
    normalized.prepend(QLatin1Char('/'));
  }
  return QStringLiteral("file://") + normalized;
}

void TestSyncSignalAutoBaseline::autoSaveSyncsContent() { verifySavedContentSync(true); }

void TestSyncSignalAutoBaseline::coreSyncLifecycleReachesEventBridgeOnce() {
  verifySavedContentSync(false);
}

void TestSyncSignalAutoBaseline::verifySavedContentSync(bool p_autoRoute) {
  // Keep storage alive until all services and the vxcore context have been released.
  TempDirFixture localTemp;
  QVERIFY(localTemp.isValid());
  QHash<QByteArray, QByteArray> previousTemp;
  const auto temporaryRoot = QFile::encodeName(localTemp.path());
  for (const auto *key : {"TMP", "TEMP", "TMPDIR"}) {
    previousTemp.insert(key, qgetenv(key));
    qputenv(key, temporaryRoot);
  }
  const auto restoreTemp = qScopeGuard([&]() {
    for (auto it = previousTemp.cbegin(); it != previousTemp.cend(); ++it) {
      if (it.value().isNull())
        qunsetenv(it.key());
      else
        qputenv(it.key(), it.value());
    }
  });
  VxCoreContextHandle ctx = nullptr;
  const auto contextResult = vxcore_context_create("{}", &ctx);
  const auto releaseContext = qScopeGuard([&]() {
    if (ctx) {
      vxcore_context_destroy(ctx);
    }
  });
  QCOMPARE(contextResult, VXCORE_OK);
  QVERIFY(ctx != nullptr);

  ServiceLocator services;
  NotebookCoreService notebookService(ctx);
  services.registerService<NotebookCoreService>(&notebookService);
  SyncCredentialsStore credStore(services);
  services.registerService<SyncCredentialsStore>(&credStore);
  tests::KeychainGuard guard(&credStore);
  EventBridge eventBridge(ctx);
  services.registerService<EventBridge>(&eventBridge);
  HookManager hookMgr;
  services.registerService<HookManager>(&hookMgr);
  BufferService bufferService(ctx, &hookMgr, AutoSavePolicy::None);
  // No ConfigCoreService: the real auto route uses its zero-debounce policy.
  // Its work queue still applies ordinary coalescing to concurrent requests.
  SyncService syncService(services);
  const auto releaseServices = qScopeGuard([&]() {
    syncService.shutdown();
    guard.cleanup();
  });

  const QString bareDir = localTemp.filePath(QStringLiteral("remote.git"));
  const QString remoteUrl = seedBareRepo(bareDir, localTemp);
  if (remoteUrl.isEmpty()) {
    QSKIP("git not available or bare-repo seeding failed");
  }

  const QString nbRoot = localTemp.filePath(QStringLiteral("nb_root"));
  QVERIFY(QDir().mkpath(nbRoot));
  const QString nbId = notebookService.createNotebook(
      nbRoot, R"({"name":"Auto Sync NB","description":"","version":"1"})", NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  if (!p_autoRoute) {
    // Isolate the explicit trigger by policy, not by an incomplete readiness state.
    auto config = notebookService.getNotebookConfig(nbId);
    config[QStringLiteral("autoSyncEnabled")] = false;
    QVERIFY(notebookService.updateNotebookConfig(
        nbId, QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Compact))));
    QCOMPARE(notebookService.getNotebookConfig(nbId).value(QStringLiteral("autoSyncEnabled")),
             QJsonValue(false));
  }

  const int syncTimeoutMs = 15000;
  QSignalSpy setupFinishedSpy(&syncService, &SyncService::syncFinished);
  QSignalSpy enableSpy(&syncService, p_autoRoute ? &SyncService::bootstrapAndPersistFinished
                                                 : &SyncService::enableFinished);
  const SyncSettings settings{
      QStringLiteral("git"),
      remoteUrl,
      {QStringLiteral("git"), QString(), QStringLiteral("ghp_TEST_PAT_SYNC_BASELINE")}};
  if (p_autoRoute) {
    syncService.bootstrapAndPersist(nbId, settings);
  } else {
    syncService.enableSyncForNotebook(nbId, settings);
  }
  QVERIFY2(enableSpy.wait(syncTimeoutMs), "Sync setup did not complete within 15s");
  QCOMPARE(enableSpy.count(), 1);
  const QString enableMsg = enableSpy.first().at(2).toString();
  if (enableSpy.first().at(1).toInt() != static_cast<int>(VXCORE_OK) &&
      (enableMsg.contains(QStringLiteral("secrets"), Qt::CaseInsensitive) ||
       enableMsg.contains(QStringLiteral("keychain"), Qt::CaseInsensitive))) {
    QSKIP("OS keychain backend not usable in this test environment");
  }
  QCOMPARE(enableSpy.first().at(0).toString(), nbId);
  QCOMPARE(enableSpy.first().at(1).toInt(), static_cast<int>(VXCORE_OK));
  guard.track(nbId);

  const auto deliverQueuedEvents = [&]() {
    QCoreApplication::sendPostedEvents(&eventBridge, QEvent::MetaCall);
    QCoreApplication::sendPostedEvents(&syncService, QEvent::MetaCall);
  };
  QVERIFY2(QTest::qWaitFor(
               [&]() {
                 deliverQueuedEvents();
                 return (!p_autoRoute || !setupFinishedSpy.isEmpty()) &&
                        !syncService.isSyncInProgress(nbId);
               },
               syncTimeoutMs),
           "Setup synchronization did not drain within 15s");
  deliverQueuedEvents();
  for (const auto &finished : setupFinishedSpy) {
    QCOMPARE(finished.at(0).toString(), nbId);
    QCOMPARE(finished.at(1).toInt(), static_cast<int>(VXCORE_OK));
  }
  if (p_autoRoute) {
    QVERIFY(syncService.isSyncReady(nbId));
  }

  // Bootstrap requires one empty side. Create/open content only after registration,
  // then drain their setup synchronization before observing the measured save.
  setupFinishedSpy.clear();
  const QString fileId = notebookService.createFile(nbId, QString(), QStringLiteral("auto.md"));
  QVERIFY(!fileId.isEmpty());
  Buffer2 buf = bufferService.openBuffer(NodeIdentifier{nbId, QStringLiteral("auto.md")});
  QVERIFY(buf.isValid());
  QVERIFY2(QTest::qWaitFor(
               [&]() {
                 deliverQueuedEvents();
                 return (!p_autoRoute || !setupFinishedSpy.isEmpty()) &&
                        !syncService.isSyncInProgress(nbId);
               },
               syncTimeoutMs),
           "Note setup synchronization did not drain within 15s");
  deliverQueuedEvents();
  for (const auto &finished : setupFinishedSpy) {
    QCOMPARE(finished.at(0).toString(), nbId);
    QCOMPARE(finished.at(1).toInt(), static_cast<int>(VXCORE_OK));
  }

  const QJsonObject expectedStarted{{QStringLiteral("event"), QStringLiteral("sync.started")},
                                    {QStringLiteral("notebookId"), nbId}};
  const QJsonObject expectedFinished{{QStringLiteral("event"), QStringLiteral("sync.finished")},
                                     {QStringLiteral("notebookId"), nbId},
                                     {QStringLiteral("result"), static_cast<int>(VXCORE_OK)}};
  QJsonArray serviceLifecycle;
  QObject serviceObserver;
  connect(&syncService, &SyncService::syncStarted, &serviceObserver, [&](const QString &id) {
    serviceLifecycle.append(QJsonObject{{QStringLiteral("event"), QStringLiteral("sync.started")},
                                        {QStringLiteral("notebookId"), id}});
  });
  connect(&syncService, &SyncService::syncFinished, &serviceObserver,
          [&](const QString &id, VxCoreError result) {
            serviceLifecycle.append(
                QJsonObject{{QStringLiteral("event"), QStringLiteral("sync.finished")},
                            {QStringLiteral("notebookId"), id},
                            {QStringLiteral("result"), static_cast<int>(result)}});
          });
  QSignalSpy finishedSpy(&syncService, &SyncService::syncFinished);
  QSignalSpy failedSpy(&syncService, &SyncService::syncFailed);
  QSignalSpy conflictSpy(&syncService, &SyncService::conflictsDetected);
  QSignalSpy bridgeConflictSpy(&eventBridge, &EventBridge::syncConflict);

  const QByteArray content("auto sync trigger\n");
  QVERIFY(buf.setContentRaw(content));
  QVERIFY(buf.isModified());
  QVERIFY(buf.save());
  QVERIFY(!buf.isModified());

  if (p_autoRoute) {
    // Saving may request multiple rounds. Observe actual completed work, not
    // an implementation-dependent number of metadata persistence notifications.
    QVERIFY2(QTest::qWaitFor(
                 [&]() {
                   deliverQueuedEvents();
                   return !finishedSpy.isEmpty() && !syncService.isSyncInProgress(nbId);
                 },
                 syncTimeoutMs),
             "Auto synchronization did not finish and drain within 15s");
    deliverQueuedEvents();
    QVERIFY(!serviceLifecycle.isEmpty());
    QCOMPARE(serviceLifecycle.size(), finishedSpy.count() * 2);
    for (qsizetype i = 0; i < serviceLifecycle.size(); i += 2) {
      QCOMPARE(serviceLifecycle.at(i).toObject(), expectedStarted);
      QCOMPARE(serviceLifecycle.at(i + 1).toObject(), expectedFinished);
    }
  } else {
    struct RawLifecycle {
      QMutex mutex;
      QJsonArray events;
    } raw;
    const auto recordRawEvent = [](const char *eventName, const char *json, void *userdata) {
      auto *capture = static_cast<RawLifecycle *>(userdata);
      const auto payload = QJsonDocument::fromJson(QByteArray(json)).object();
      QJsonObject event{
          {QStringLiteral("event"), QString::fromUtf8(eventName)},
          {QStringLiteral("notebookId"), payload.value(QStringLiteral("notebookId"))}};
      if (event.value(QStringLiteral("event")) == QStringLiteral("sync.finished")) {
        event.insert(QStringLiteral("result"), payload.value(QStringLiteral("result")));
      }
      QMutexLocker locker(&capture->mutex);
      capture->events.append(event);
    };
    QCOMPARE(vxcore_on_event(ctx, "sync.started", recordRawEvent, &raw), VXCORE_OK);
    const auto unsubscribeStarted =
        qScopeGuard([&]() { vxcore_off_event(ctx, "sync.started", recordRawEvent); });
    QCOMPARE(vxcore_on_event(ctx, "sync.finished", recordRawEvent, &raw), VXCORE_OK);
    const auto unsubscribeFinished =
        qScopeGuard([&]() { vxcore_off_event(ctx, "sync.finished", recordRawEvent); });

    QJsonArray bridgeLifecycle;
    QObject bridgeObserver;
    connect(&eventBridge, &EventBridge::syncStarted, &bridgeObserver, [&](const QString &id) {
      bridgeLifecycle.append(QJsonObject{{QStringLiteral("event"), QStringLiteral("sync.started")},
                                         {QStringLiteral("notebookId"), id}});
    });
    connect(&eventBridge, &EventBridge::syncFinished, &bridgeObserver,
            [&](const QString &id, VxCoreError result) {
              bridgeLifecycle.append(
                  QJsonObject{{QStringLiteral("event"), QStringLiteral("sync.finished")},
                              {QStringLiteral("notebookId"), id},
                              {QStringLiteral("result"), static_cast<int>(result)}});
            });

    const QByteArray notebookId = nbId.toUtf8();
    QCOMPARE(vxcore_sync_trigger(ctx, notebookId.constData()), VXCORE_OK);
    // The synchronous producer has returned: deliver every queued bridge event
    // before comparing, so duplicate or missing translations cannot pass.
    deliverQueuedEvents();
    QJsonArray rawLifecycle;
    {
      QMutexLocker locker(&raw.mutex);
      rawLifecycle = raw.events;
    }
    QCOMPARE(rawLifecycle, QJsonArray({expectedStarted, expectedFinished}));
    QCOMPARE(bridgeLifecycle, rawLifecycle);
  }

  QVERIFY(!syncService.isSyncInProgress(nbId));
  QCOMPARE(failedSpy.count(), 0);
  QCOMPARE(conflictSpy.count(), 0);
  QCOMPARE(bridgeConflictSpy.count(), 0);

  QFile savedFile(buf.resolvedPath());
  QVERIFY(savedFile.open(QIODevice::ReadOnly));
  QCOMPARE(savedFile.readAll(), content);
  QProcess remoteContent;
  remoteContent.start(QStringLiteral("git"),
                      {QStringLiteral("--git-dir"), bareDir, QStringLiteral("show"),
                       QStringLiteral("HEAD:auto.md")});
  QVERIFY2(remoteContent.waitForFinished(syncTimeoutMs), "Reading remote content timed out");
  QCOMPARE(remoteContent.exitStatus(), QProcess::NormalExit);
  QCOMPARE(remoteContent.exitCode(), 0);
  QCOMPARE(remoteContent.readAllStandardOutput(), content);
}

} // namespace tests

VNOTE_KEYCHAIN_TEST_MAIN(tests::TestSyncSignalAutoBaseline)
#include "test_sync_signal_auto_baseline.moc"
