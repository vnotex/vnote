// Tests for OpenNotebookController::cloneAndOpen (T22).
//
// Per the open-notebook-remote-readonly plan, cloneAndOpen runs the clone on
// a worker thread (libgit2 fetch/checkout can take many seconds) and
// implements the staging-dir-then-rename pattern so the user's chosen final
// destination is never touched if anything fails. This test exercises the
// four key contract points enumerated in the plan:
//
//   1. testCloneNoPatWritableS2HappyPath
//      Empty PAT against a real bare-repo fixture seeded with a VNote
//      bundled-notebook layout. The clone succeeds, the notebook opens
//      WRITABLE with partial sync info persisted (sync state S2): syncEnabled
//      + git backend + remote URL on disk, but NO keychain entry and NO vxcore
//      sync registration. The final dir contains the cloned contents and the
//      classifier reports S2.
//
//   2. testValidationRejectsExistingDestDir
//      Pre-create the user-chosen destination dir. The controller's
//      pre-flight validateCloneInput rejects it BEFORE any staging dir is
//      generated, so nothing on disk changes. We also verify the existing
//      directory is preserved (we MUST NOT delete user content).
//
//   3. testNonNotebookRemoteCleansUp
//      Clone a bare repo that contains a single text file but NO
//      vx_notebook/config.json. The download validates the post-clone
//      contents and returns VXCORE_ERR_NOT_FOUND; the controller cleans up
//      the staging dir and the final dir is never created.
//
//   4. testCloneFailureRollback
//      Point at a file:// URL whose target does not exist. libgit2 fails the
//      clone outright; the controller cleans up the staging dir and emits
//      a failure cloneFinished signal. The final dir is never created.
//
// Note on "invalid PAT" coverage: file:// remotes do not authenticate, and
// network-backed PAT-checked URLs are too slow/flaky for unit tests. The
// invalid-PAT contract (hard fail, NEVER silent downgrade) is equivalent
// from the controller's perspective to "clone failed for whatever reason",
// which subtest 4 covers via the unreachable-remote path.

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QString>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QUuid>
#include <QtTest>
#include <curl/curl.h>
#include <stdexcept>

#include <controllers/notebooksyncinfocontroller.h>
#include <controllers/opennotebookcontroller.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/synccredentialsstore.h>
#include <core/services/syncservice.h>
#include <core/services/syncstateclassifier.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/storageownership.h>

#include "../helpers/keychain_guard.h"

#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

using namespace vnotex;

namespace tests {

namespace {

size_t collectTlsControl(char *p_bytes, size_t p_size, size_t p_count, void *p_output) {
  auto &output = *static_cast<QByteArray *>(p_output);
  const auto length = p_size * p_count;
  if (length > size_t(4 * 1024 * 1024 - output.size())) {
    return 0;
  }
  output.append(p_bytes, int(length));
  return length;
}

QJsonObject tlsControl(const QJsonObject &p_request) {
  const auto url = qgetenv("VXCORE_WEBDAV_TEST_CONTROL_URL");
  const auto ca = qgetenv("VXCORE_WEBDAV_TEST_CA_FILE");
  const auto authorization =
      QByteArray("Authorization: Bearer ") + qgetenv("VXCORE_WEBDAV_TEST_CONTROL_TOKEN");
  const auto body = QJsonDocument(p_request).toJson(QJsonDocument::Compact);
  auto *handle = curl_easy_init();
  if (!handle) {
    throw std::runtime_error("Could not initialize TLS fixture control");
  }
  auto *headers = curl_slist_append(nullptr, "Content-Type: application/json");
  headers = curl_slist_append(headers, authorization.constData());
  QByteArray response;
  curl_easy_setopt(handle, CURLOPT_URL, url.constData());
  curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body.constData());
  curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, curl_off_t(body.size()));
  curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(handle, CURLOPT_CAINFO, ca.constData());
  curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, collectTlsControl);
  curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response);
  curl_easy_setopt(handle, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
  const auto result = curl_easy_perform(handle);
  long status = 0;
  curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(headers);
  curl_easy_cleanup(handle);
  const auto document = QJsonDocument::fromJson(response);
  if (result != CURLE_OK || status != 200 || !document.isObject() ||
      !document.object().value(QStringLiteral("ok")).toBool()) {
    throw std::runtime_error("Verified TLS fixture control failed (details redacted)");
  }
  return document.object();
}

} // namespace

class TestOpenNotebookControllerClone : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  void testCloneNoPatWritableS2HappyPath();
  void testValidationRejectsExistingDestDir();
  void testValidationRejectsEmptyDestDir();
  void testCloneDeniedUnderOwnedRawRoot();
  void testDestroyControllerDuringClone();
  void testDestinationCreatedDuringCloneIsPreserved();
  void testNonNotebookRemoteCleansUp();
  void testCloneFailureRollback();
  void testCancellationRemovesOnlyOwnedStaging();
  void testDuplicateDownloadPreservesRawNotebook();
  void testRollbackRequiresClose();
  void testCloneOwnsInitialSync();
  void testWebDavAnonymousCloneUsesEmptyOwnedStaging();
  void testWebDavCloneWithIgnoreTlsErrorsSucceedsWithoutCa();
  void testToggleIgnoreTlsErrorsOnRegisteredWebDavNotebook();
  void testCloneWithExpandedEnvVarDestination();

private:
  // Initialize a bare git repo at p_bareRepoPath and seed it with a VNote
  // bundled-notebook layout (vx_notebook/config.json + id + name) on main.
  // Returns the file:// URL on success or empty on failure (git missing,
  // execution error, ...) so callers can QSKIP.
  //
  // Borrowed from tests/core/test_notebook_core_service_clone.cpp::
  // seedVNoteBareRepo and duplicated here verbatim to keep the controllers
  // test target self-contained (no transitive dep on the core test target).
  QString seedVNoteBareRepo(const QString &p_bareRepoPath, const QString &p_notebookGuid,
                            const QString &p_notebookName, QTemporaryDir &p_workTemp);

  // Initialize a bare git repo seeded with a single non-VNote text file so
  // the download's vx_notebook/config.json validation rejects it.
  QString seedNonVNoteBareRepo(const QString &p_bareRepoPath, QTemporaryDir &p_workTemp);

  // Convert a native Windows / POSIX path into a file:// URL acceptable to
  // libgit2 (always uses forward slashes + leading slash).
  static QString toFileUrl(const QString &p_nativePath);

  // VxCoreContextHandle is the canonical typedef for the opaque vxcore
  // context pointer; see libs/vxcore/include/vxcore/vxcore_types.h:73.
  VxCoreContextHandle m_ctx = nullptr;
  ServiceLocator m_services;
  tests::KeychainGuard *m_keychainGuard = nullptr;
};

void TestOpenNotebookControllerClone::initTestCase() {
  // CRITICAL: enable test mode BEFORE vxcore_context_create so the test
  // operates in %TEMP%\vxcore_test* instead of real AppData.
  vxcore_set_test_mode(1);
  QVERIFY2(QUrl(QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_URL"))).scheme() ==
               QLatin1String("https"),
           "Run this test through the TLS WebDAV fixture runner");
  QVERIFY(QFileInfo::exists(QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_CA_FILE"))));
  QVERIFY(!qgetenv("VXCORE_WEBDAV_TEST_CONTROL_TOKEN").isEmpty());
  QCOMPARE(curl_global_init(CURL_GLOBAL_DEFAULT), CURLE_OK);

  VxCoreError err = vxcore_context_create("{}", &m_ctx);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_ctx != nullptr);

  // ServiceLocator stores non-owning pointers, so the service must outlive
  // m_services. NotebookCoreService takes (context, parent) and we want it
  // parented to this so QObject cleanup handles destruction at teardown.
  auto *nbSvc = new NotebookCoreService(m_ctx, this);
  m_services.registerService<NotebookCoreService>(nbSvc);

  // Register the sync services so the test can drive SyncStateClassifier::classify
  // against the live notebook config written by the no-PAT (S2) clone path.
  m_services.registerService<SyncCredentialsStore>(new SyncCredentialsStore(m_services));
  m_services.registerService<SyncService>(new SyncService(m_services));
  m_services.registerService<SyncStateClassifier>(new SyncStateClassifier(m_services));
  auto *credStore = m_services.get<SyncCredentialsStore>();
  m_keychainGuard = new tests::KeychainGuard(credStore, this);
}

void TestOpenNotebookControllerClone::cleanupTestCase() {
  // Close any notebooks registered during tests so vxcore can tear down
  // cleanly (matches the pattern in test_notebook_core_service_clone).
  auto *nbSvc = m_services.get<NotebookCoreService>();
  if (nbSvc) {
    const QJsonArray nbs = nbSvc->listNotebooks();
    for (const auto &val : nbs) {
      const QString id = val.toObject().value(QStringLiteral("id")).toString();
      if (!id.isEmpty()) {
        nbSvc->closeNotebook(id);
      }
    }
  }
  if (m_keychainGuard) {
    m_keychainGuard->cleanup();
    delete m_keychainGuard;
    m_keychainGuard = nullptr;
  }
  if (m_ctx) {
    vxcore_context_destroy(m_ctx);
    m_ctx = nullptr;
  }
}

QString TestOpenNotebookControllerClone::toFileUrl(const QString &p_nativePath) {
  QString normalized = QDir::fromNativeSeparators(p_nativePath);
  if (!normalized.startsWith(QLatin1Char('/'))) {
    normalized.prepend(QLatin1Char('/'));
  }
  return QStringLiteral("file://") + normalized;
}

QString TestOpenNotebookControllerClone::seedVNoteBareRepo(const QString &p_bareRepoPath,
                                                           const QString &p_notebookGuid,
                                                           const QString &p_notebookName,
                                                           QTemporaryDir &p_workTemp) {
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("init"), QStringLiteral("--bare"),
                         QStringLiteral("--initial-branch=main"), p_bareRepoPath}) != 0) {
    QDir().rmpath(p_bareRepoPath);
    if (QProcess::execute(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("--bare"),
                                                  p_bareRepoPath}) != 0) {
      return QString();
    }
  }

  const QString workDir = p_workTemp.filePath(QStringLiteral("seed_work_") +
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

  const QString vxDir = workDir + QStringLiteral("/vx_notebook");
  if (!QDir().mkpath(vxDir)) {
    return QString();
  }
  QFile cfg(vxDir + QStringLiteral("/config.json"));
  if (!cfg.open(QIODevice::WriteOnly)) {
    return QString();
  }
  const QString cfgJson =
      QStringLiteral(
          "{\"id\":\"%1\",\"name\":\"%2\",\"description\":\"Clone test\",\"version\":\"1\","
          "\"imageFolder\":\"_v_images\",\"attachmentFolder\":\"_v_attachments\","
          "\"syncEnabled\":true,\"syncBackend\":\"git\",\"syncRemoteUrl\":\"file:///old-route\","
          "\"recycleBinFolder\":\"_v_recycle_bin\",\"createdUtc\":1700000000000}")
          .arg(p_notebookGuid, p_notebookName);
  cfg.write(cfgJson.toUtf8());
  cfg.close();

  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("add"),
                         QStringLiteral("vx_notebook/config.json")}) != 0) {
    return QString();
  }
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("commit"),
                         QStringLiteral("-m"), QStringLiteral("seed vnote notebook")}) != 0) {
    return QString();
  }
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("push"),
                         QStringLiteral("origin"), QStringLiteral("HEAD")}) != 0) {
    return QString();
  }

  return toFileUrl(p_bareRepoPath);
}

QString TestOpenNotebookControllerClone::seedNonVNoteBareRepo(const QString &p_bareRepoPath,
                                                              QTemporaryDir &p_workTemp) {
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("init"), QStringLiteral("--bare"),
                         QStringLiteral("--initial-branch=main"), p_bareRepoPath}) != 0) {
    QDir().rmpath(p_bareRepoPath);
    if (QProcess::execute(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("--bare"),
                                                  p_bareRepoPath}) != 0) {
      return QString();
    }
  }

  const QString workDir = p_workTemp.filePath(QStringLiteral("seed_work_nonvnote_") +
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

  QFile readme(workDir + QStringLiteral("/README.md"));
  if (!readme.open(QIODevice::WriteOnly)) {
    return QString();
  }
  readme.write("# Not a VNote notebook\n");
  readme.close();

  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("add"),
                         QStringLiteral("README.md")}) != 0) {
    return QString();
  }
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("commit"),
                         QStringLiteral("-m"), QStringLiteral("seed plain repo")}) != 0) {
    return QString();
  }
  if (QProcess::execute(QStringLiteral("git"),
                        {QStringLiteral("-C"), workDir, QStringLiteral("push"),
                         QStringLiteral("origin"), QStringLiteral("HEAD")}) != 0) {
    return QString();
  }

  return toFileUrl(p_bareRepoPath);
}

void TestOpenNotebookControllerClone::testCloneNoPatWritableS2HappyPath() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(localTemp.isValid());

  const QString bareDir = localTemp.filePath(QStringLiteral("remote_happy.git"));
  const QString notebookGuid = QStringLiteral("clone-ctrl-test-001");
  const QString notebookName = QStringLiteral("CtrlClone NB 1");
  const QString remoteUrl = seedVNoteBareRepo(bareDir, notebookGuid, notebookName, localTemp);
  if (remoteUrl.isEmpty()) {
    QSKIP("git not available or bare-repo seeding failed");
  }

  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = remoteUrl;
  input.finalDestDir = localTemp.filePath(QStringLiteral("clone_dest_happy"));
  input.autoSyncEnabled = true;

  auto *nbSvc = m_services.get<NotebookCoreService>();
  HookManager hooks;
  nbSvc->setHookManager(&hooks);
  const auto detachHooks = qScopeGuard([&]() { nbSvc->setHookManager(nullptr); });
  QStringList publishedRoots;
  hooks.addAction<NotebookCloneEvent>(HookNames::NotebookAfterClone,
                                      [&](HookContext &, const NotebookCloneEvent &event) {
                                        QCOMPARE(QThread::currentThread(), nbSvc->thread());
                                        QCOMPARE(event.notebookId, notebookGuid);
                                        QVERIFY(!event.isReadOnly);
                                        publishedRoots.append(event.targetDir);
                                      });
  hooks.addAction<NotebookOpenEvent>(HookNames::NotebookAfterOpen,
                                     [&](HookContext &, const NotebookOpenEvent &event) {
                                       QCOMPARE(QThread::currentThread(), nbSvc->thread());
                                       QCOMPARE(event.notebookId, notebookGuid);
                                       QVERIFY(event.fromClone);
                                       publishedRoots.append(event.rootFolder);
                                     });
  hooks.addAction<NotebookCloseEvent>(
      HookNames::NotebookBeforeClose, [](HookContext &, const NotebookCloseEvent &) {
        QFAIL("Opening a download must not register and then close a staging notebook");
      });
  OpenNotebookController controller(m_services);
  QSignalSpy finishedSpy(&controller, &OpenNotebookController::cloneFinished);
  QVERIFY(finishedSpy.isValid());

  controller.cloneAndOpen(input);

  // Allow for libgit2 fetch + checkout on slower CI hardware.
  QVERIFY2(finishedSpy.wait(30000), "cloneAndOpen must emit cloneFinished within 30s");
  QCOMPARE(finishedSpy.count(), 1);

  const CloneAndOpenResult result = finishedSpy.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(result.success,
           qPrintable(QStringLiteral("expected success; error: %1").arg(result.errorMessage)));
  QCOMPARE(result.notebookId, notebookGuid);
  QCOMPARE(result.notebookName, notebookName);
  QCOMPARE(publishedRoots, QStringList({input.finalDestDir, input.finalDestDir}));
  QVERIFY2(!result.isReadOnly, "no-PAT clone must be WRITABLE (partial-sync S2), not read-only");
  QVERIFY2(result.partialSyncMissingCredentials, "anonymous clone must open silently in S2");

  // Final dir exists and contains the cloned VNote layout. The staging dir
  // must have been renamed away (no leftover .vnote-clone-pending-* sibling).
  QVERIFY2(QDir(input.finalDestDir).exists(), "final dest dir must exist after success");
  QVERIFY2(QFile::exists(input.finalDestDir + QStringLiteral("/vx_notebook/config.json")),
           "cloned vx_notebook/config.json must be present in final dir");

  const QFileInfoList pending =
      QDir(localTemp.path())
          .entryInfoList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot);
  QVERIFY2(pending.isEmpty(), "staging dir should not remain after a successful rename");

  // Regression: staging-marker.json must not be left behind in the final dir
  // after the staging-to-final rename. Without this gate, the marker surfaces
  // as an "external file" in the notebook explorer.
  QVERIFY2(!QFile::exists(input.finalDestDir + QStringLiteral("/staging-marker.json")),
           "staging-marker.json must not leak into the cloned notebook root");

  // Vxcore confirms the notebook is WRITABLE (not read-only) after the no-PAT clone.
  bool readOnly = true;
  QCOMPARE(vxcore_notebook_is_read_only(m_ctx, result.notebookId.toUtf8().constData(), &readOnly),
           VXCORE_OK);
  QCOMPARE(readOnly, false);

  // Partial sync info (S2) persisted to notebook config: enabled + git + url, no PAT.
  QVERIFY(!nbSvc->isNotebookTrusted(result.notebookId));
  const QJsonObject cfg = nbSvc->getNotebookConfig(result.notebookId);
  QCOMPARE(cfg.value(QStringLiteral("syncEnabled")).toBool(), true);
  QCOMPARE(cfg.value(QStringLiteral("syncBackend")).toString(), QStringLiteral("git"));
  QCOMPARE(cfg.value(QStringLiteral("syncRemoteUrl")).toString(), remoteUrl);

  // No PAT was stored in the keychain (no empty-PAT write).
  auto *credStore = m_services.get<SyncCredentialsStore>();
  QVERIFY2(!credStore->hasCredentials(result.notebookId),
           "no-PAT clone must NOT create a keychain entry");

  // Classifier confirms the canonical partial state S2.
  auto *classifier = m_services.get<SyncStateClassifier>();
  QCOMPARE(static_cast<int>(classifier->classify(result.notebookId)),
           static_cast<int>(SyncState::S2));
}

void TestOpenNotebookControllerClone::testValidationRejectsExistingDestDir() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(localTemp.isValid());

  // Existing directories are never owned by the download, even if empty.
  const QString existingDestDir = localTemp.filePath(QStringLiteral("non_empty_exists"));
  QVERIFY(QDir().mkpath(existingDestDir));
  // Add a sentinel file so we can confirm we don't touch it on rollback.
  QFile sentinel(existingDestDir + QStringLiteral("/sentinel.txt"));
  QVERIFY(sentinel.open(QIODevice::WriteOnly));
  sentinel.write("DO NOT TOUCH");
  sentinel.close();

  CloneAndOpenInput input;
  // URL must pass scheme validation so we reach the dest-exists check.
  input.syncSettings.m_remoteUrl = QStringLiteral("file:///nonexistent.git");
  input.finalDestDir = existingDestDir;

  OpenNotebookController controller(m_services);
  // Pre-flight validate: synchronous answer, no worker dispatch.
  const auto validation = controller.validateCloneInput(input);
  QVERIFY2(!validation.valid, "non-empty existing dest dir must be rejected by validation");

  // cloneAndOpen with the same input must short-circuit through
  // cloneFinished without ever creating a staging dir.
  QSignalSpy finishedSpy(&controller, &OpenNotebookController::cloneFinished);
  controller.cloneAndOpen(input);
  QVERIFY(finishedSpy.wait(5000));
  QCOMPARE(finishedSpy.count(), 1);

  const CloneAndOpenResult result = finishedSpy.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(!result.success, "validation failure must surface as cloneFinished(success=false)");
  QVERIFY(!result.errorMessage.isEmpty());

  // Sentinel intact (we never touched user content).
  QVERIFY(QFile::exists(existingDestDir + QStringLiteral("/sentinel.txt")));

  // No staging dir was generated alongside.
  const QFileInfoList pending =
      QDir(localTemp.path())
          .entryInfoList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot);
  QVERIFY2(pending.isEmpty(), "validation failure must not create a staging dir");
}

void TestOpenNotebookControllerClone::testValidationRejectsEmptyDestDir() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  const auto existing = localTemp.filePath(QStringLiteral("empty"));
  QVERIFY(QDir().mkdir(existing));
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = QStringLiteral("file:///not-contacted.git");
  input.finalDestDir = existing;
  OpenNotebookController controller(m_services);
  QVERIFY(!controller.validateCloneInput(input).valid);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  controller.cloneAndOpen(input);
  QTRY_COMPARE(finished.count(), 1);
  QVERIFY(!finished.first().at(0).value<CloneAndOpenResult>().success);
  QVERIFY(QDir(existing).exists());
  QVERIFY(QDir(existing).isEmpty());
  QVERIFY(QDir(localTemp.path())
              .entryList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)
              .isEmpty());
}

void TestOpenNotebookControllerClone::testCloneDeniedUnderOwnedRawRoot() {
  QTemporaryDir temp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(temp.isValid());
  const QDir raw(temp.filePath(QStringLiteral("raw")));
  QVERIFY(QDir().mkdir(raw.path()));
  QFile note(raw.filePath(QStringLiteral("keep.md")));
  QVERIFY(note.open(QIODevice::WriteOnly));
  QCOMPARE(note.write("local note"), 10);
  note.close();

  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl =
      seedVNoteBareRepo(temp.filePath(QStringLiteral("remote.git")),
                        QStringLiteral("clone-raw-ancestor"), QStringLiteral("Remote"), temp);
  QVERIFY(!input.syncSettings.m_remoteUrl.isEmpty());
  input.finalDestDir = raw.filePath(QStringLiteral("download"));

  StorageOwnership desktop(StorageOwnership::Role::Desktop);
  QVERIFY(desktop.acquireProfile(temp.filePath(QStringLiteral("app")),
                                 temp.filePath(QStringLiteral("local"))));
  desktop.startupComplete();
  ServiceLocator services;
  auto *notebooks = m_services.get<NotebookCoreService>();
  services.registerService(notebooks);
  services.registerService(&desktop);
  OpenNotebookController controller(services);
  QSignalSpy progress(&controller, &OpenNotebookController::cloneProgressUpdated);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  QVERIFY(controller.validateCloneInput(input).valid);
  {
    // A different profile is reading this whole raw tree, including any
    // would-be hidden staging siblings. Admission must precede the download.
    StorageOwnership reader(StorageOwnership::Role::Local);
    QVERIFY(reader.acquireProfile(temp.filePath(QStringLiteral("other-app")),
                                  temp.filePath(QStringLiteral("other-local"))));
    QVERIFY(reader.reserveRoot(raw.path()));
    controller.cloneAndOpen(input);
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(!finished.takeFirst().first().value<CloneAndOpenResult>().success);
    QVERIFY(progress.isEmpty());
    QCOMPARE(raw.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot),
             QStringList{QStringLiteral("keep.md")});
    QVERIFY(note.open(QIODevice::ReadOnly));
    QCOMPARE(note.readAll(), QByteArray("local note"));
    note.close();
  }

  controller.cloneAndOpen(input);
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
  const auto result = finished.first().first().value<CloneAndOpenResult>();
  QVERIFY2(result.success, qPrintable(result.errorMessage));
  QVERIFY(notebooks->closeNotebook(result.notebookId));
}

void TestOpenNotebookControllerClone::testDestroyControllerDuringClone() {
  QTemporaryDir temp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(temp.isValid());
  const auto id = QStringLiteral("clone-destroyed-controller");
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = seedVNoteBareRepo(temp.filePath(QStringLiteral("remote.git")),
                                                     id, QStringLiteral("Remote"), temp);
  QVERIFY(!input.syncSettings.m_remoteUrl.isEmpty());
  input.finalDestDir = temp.filePath(QStringLiteral("download"));

  StorageOwnership reader(StorageOwnership::Role::Local);
  QVERIFY(reader.acquireProfile(temp.filePath(QStringLiteral("other-app")),
                                temp.filePath(QStringLiteral("other-local"))));
  QString staging;
  {
    StorageOwnership desktop(StorageOwnership::Role::Desktop);
    QVERIFY(desktop.acquireProfile(temp.filePath(QStringLiteral("app")),
                                   temp.filePath(QStringLiteral("local"))));
    desktop.startupComplete();
    ServiceLocator services;
    auto *notebooks = m_services.get<NotebookCoreService>();
    services.registerService(notebooks);
    services.registerService(&desktop);
    {
      OpenNotebookController controller(services);
      connect(&controller, &OpenNotebookController::cloneProgressUpdated, &controller, [&]() {
        const auto entries = QDir(temp.path())
                                 .entryInfoList({QStringLiteral(".*.vnote-clone-pending-*")},
                                                QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot);
        QCOMPARE(entries.size(), 1);
        staging = entries.first().absoluteFilePath();
        QVERIFY(!reader.reserveRoot(staging));
        QVERIFY(!reader.reserveRoot(input.finalDestDir));
      });
      controller.cloneAndOpen(input);
      // Deliberately never pump the event loop: even an already-completed
      // download must be retired without its queued GUI continuation.
    }
    QVERIFY(!staging.isEmpty());
    QVERIFY(!QFileInfo::exists(staging));
    QVERIFY(!QFileInfo::exists(input.finalDestDir));
    for (const auto &notebook : notebooks->listNotebooks()) {
      QVERIFY(notebook.toObject().value(QStringLiteral("id")).toString() != id);
    }
    QVERIFY(!reader.reserveRoot(staging));
    QVERIFY(!reader.reserveRoot(input.finalDestDir));
  }
  QVERIFY(reader.reserveRoot(staging));
  QVERIFY(reader.reserveRoot(input.finalDestDir));
}

void TestOpenNotebookControllerClone::testDestinationCreatedDuringCloneIsPreserved() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  const auto url = seedVNoteBareRepo(localTemp.filePath(QStringLiteral("raced.git")),
                                     QStringLiteral("clone-raced-destination"),
                                     QStringLiteral("Raced"), localTemp);
  QVERIFY(!url.isEmpty());
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = url;
  input.finalDestDir = localTemp.filePath(QStringLiteral("destination"));
  OpenNotebookController controller(m_services);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  QVERIFY(controller.validateCloneInput(input).valid);
  // Synchronous delivery of the progress callback precedes clone completion.
  // Create a foreign destination after validation/staging, before final rename.
  connect(&controller, &OpenNotebookController::cloneProgressUpdated, &controller,
          [&input](int, int, const QString &) {
            QDir().mkpath(input.finalDestDir);
            QFile sentinel(QDir(input.finalDestDir).filePath(QStringLiteral("foreign.txt")));
            if (sentinel.open(QIODevice::WriteOnly)) {
              sentinel.write("foreign data");
            }
          });
  controller.cloneAndOpen(input);
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
  QVERIFY(!finished.first().at(0).value<CloneAndOpenResult>().success);
  QFile sentinel(QDir(input.finalDestDir).filePath(QStringLiteral("foreign.txt")));
  QVERIFY(sentinel.open(QIODevice::ReadOnly));
  QCOMPARE(sentinel.readAll(), QByteArray("foreign data"));
  QVERIFY(QDir(localTemp.path())
              .entryList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)
              .isEmpty());
}

void TestOpenNotebookControllerClone::testNonNotebookRemoteCleansUp() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(localTemp.isValid());

  const QString bareDir = localTemp.filePath(QStringLiteral("remote_nonvnote.git"));
  const QString remoteUrl = seedNonVNoteBareRepo(bareDir, localTemp);
  if (remoteUrl.isEmpty()) {
    QSKIP("git not available or bare-repo seeding failed");
  }

  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = remoteUrl;
  input.finalDestDir = localTemp.filePath(QStringLiteral("clone_dest_nonvnote"));

  OpenNotebookController controller(m_services);
  QSignalSpy finishedSpy(&controller, &OpenNotebookController::cloneFinished);

  controller.cloneAndOpen(input);
  QVERIFY2(finishedSpy.wait(30000), "cloneAndOpen must emit cloneFinished within 30s");
  QCOMPARE(finishedSpy.count(), 1);

  const CloneAndOpenResult result = finishedSpy.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(!result.success, "non-notebook remote must surface as failure");
  QVERIFY(!result.errorMessage.isEmpty());

  // Final dir must NOT exist (we never reached the rename step).
  QVERIFY2(!QDir(input.finalDestDir).exists(),
           "final dest dir must not be created when clone fails post-staging");

  // Staging dir was cleaned up.
  const QFileInfoList pending =
      QDir(localTemp.path())
          .entryInfoList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot);
  QVERIFY2(pending.isEmpty(), "staging dir must be cleaned up after a non-notebook clone failure");
}

void TestOpenNotebookControllerClone::testCloneFailureRollback() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(localTemp.isValid());

  // Point at a file:// URL whose bare repo does not exist. libgit2 will fail
  // with a transport / not-found error. This exercises the "clone returned
  // non-OK" cleanup path which is the controller's response to ANY clone
  // failure -- network down, auth rejected, repo missing, etc.
  const QString badBareDir = localTemp.filePath(QStringLiteral("does_not_exist.git"));
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = toFileUrl(badBareDir);
  input.finalDestDir = localTemp.filePath(QStringLiteral("clone_dest_unreachable"));

  OpenNotebookController controller(m_services);
  QSignalSpy finishedSpy(&controller, &OpenNotebookController::cloneFinished);

  controller.cloneAndOpen(input);
  QVERIFY2(finishedSpy.wait(30000), "cloneAndOpen must emit cloneFinished within 30s");
  QCOMPARE(finishedSpy.count(), 1);

  const CloneAndOpenResult result = finishedSpy.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(!result.success, "unreachable remote must surface as failure");
  QVERIFY(!result.errorMessage.isEmpty());

  // Final dir never created; staging dir cleaned up.
  QVERIFY2(!QDir(input.finalDestDir).exists(),
           "final dest dir must not be created when clone fails outright");
  const QFileInfoList pending =
      QDir(localTemp.path())
          .entryInfoList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot);
  QVERIFY2(pending.isEmpty(), "staging dir must be cleaned up after a clone-step failure");
}

void TestOpenNotebookControllerClone::testCancellationRemovesOnlyOwnedStaging() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  const auto url = seedVNoteBareRepo(localTemp.filePath(QStringLiteral("cancel.git")),
                                     QStringLiteral("clone-cancelled-notebook"),
                                     QStringLiteral("Cancelled"), localTemp);
  QVERIFY(!url.isEmpty());
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = url;
  input.finalDestDir = localTemp.filePath(QStringLiteral("cancelled"));
  OpenNotebookController controller(m_services);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  connect(&controller, &OpenNotebookController::cloneProgressUpdated, &controller,
          [&controller](int, int, const QString &) { controller.cancelClone(); });
  controller.cloneAndOpen(input);
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
  const auto result = finished.first().at(0).value<CloneAndOpenResult>();
  QVERIFY(!result.success);
  QVERIFY(result.notebookId.isEmpty());
  QVERIFY(!QFileInfo::exists(input.finalDestDir));
  QVERIFY(QDir(localTemp.path())
              .entryList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)
              .isEmpty());
  for (const auto &notebook : m_services.get<NotebookCoreService>()->listNotebooks()) {
    QVERIFY(notebook.toObject().value(QStringLiteral("id")).toString() !=
            QStringLiteral("clone-cancelled-notebook"));
  }
}

void TestOpenNotebookControllerClone::testDuplicateDownloadPreservesRawNotebook() {
  QTemporaryDir temp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(temp.isValid());
  auto *notebooks = m_services.get<NotebookCoreService>();
  const auto id =
      notebooks->createNotebook(temp.filePath(QStringLiteral("raw")),
                                QStringLiteral(R"({"name":"Original"})"), NotebookType::Raw);
  QVERIFY(!id.isEmpty());
  const auto close = qScopeGuard([&]() { notebooks->closeNotebook(id); });
  const auto file = QStringLiteral("local.md");
  const auto fileId = notebooks->createFile(id, QString(), file);
  QVERIFY(!fileId.isEmpty());
  notebooks->setLastSyncUtc(id, 1700000000123LL);
  QVERIFY(notebooks->setNotebookTrusted(id, true));
  QCOMPARE(vxcore_notebook_set_read_only(m_ctx, id.toUtf8().constData(), true), VXCORE_OK);
  const auto original = notebooks->listNotebooks();
  // On a case-insensitive volume a different spelling still targets the raw DB.
  const auto alternate = id.toUpper() == id ? id.toLower() : id.toUpper();
  char *local = nullptr;
  QCOMPARE(vxcore_context_get_data_path(m_ctx, VXCORE_DATA_LOCAL, &local), VXCORE_OK);
  const auto metadata = QDir(QString::fromUtf8(local)).filePath("notebooks/" + alternate);
  vxcore_string_free(local);
  if (alternate != id && QFileInfo::exists(metadata)) {
    const auto alias = temp.filePath("alias");
    QVERIFY(QDir().mkpath(alias + "/vx_notebook"));
    QFile config(alias + "/vx_notebook/config.json");
    QVERIFY(config.open(QIODevice::WriteOnly));
    const auto bytes = QJsonDocument(QJsonObject{{"id", alternate}, {"name", "Alias"}}).toJson();
    QCOMPARE(config.write(bytes), bytes.size());
    config.close();
    QCOMPARE(notebooks->openDownloadedNotebook(alias, alternate), VXCORE_ERR_ALREADY_EXISTS);
    QCOMPARE(notebooks->listNotebooks(), original);
    QCOMPARE(notebooks->getFileInfo(id, file).value("id").toString(), fileId);
    QCOMPARE(notebooks->getLastSyncUtc(id), 1700000000123LL);
  }

  auto *store = m_services.get<SyncCredentialsStore>();
  const SyncCredential saved{QStringLiteral("git"), {}, QStringLiteral("local-test-credential")};
  QSignalSpy stored(store, &SyncCredentialsStore::credentialsStored);
  QSignalSpy storeError(store, &SyncCredentialsStore::credentialsStoreError);
  m_keychainGuard->track(id);
  store->storeCredentials(id, saved);
  QTRY_VERIFY(!stored.isEmpty() || !storeError.isEmpty());
  const bool hasVault = !stored.isEmpty();
  if (!hasVault) {
    QCOMPARE(storeError.first().at(1).toString(), QStringLiteral("secure-keychain-unavailable"));
  }
  stored.clear();
  storeError.clear();
  QSignalSpy deleted(store, &SyncCredentialsStore::credentialsDeleted);
  QSignalSpy errors(store, &SyncCredentialsStore::credentialsError);

  HookManager hooks;
  notebooks->setHookManager(&hooks);
  const auto detachHooks = qScopeGuard([&]() { notebooks->setHookManager(nullptr); });
  for (const auto &hook : {HookNames::NotebookAfterClone, HookNames::NotebookAfterOpen,
                           HookNames::NotebookBeforeClose, HookNames::NotebookAfterClose}) {
    hooks.addAction(hook, [](HookContext &, const QVariantMap &) {
      QFAIL("An unpublished download must not fire notebook lifecycle hooks");
    });
  }

  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = seedVNoteBareRepo(temp.filePath(QStringLiteral("remote.git")),
                                                     id, QStringLiteral("Duplicate"), temp);
  QVERIFY(!input.syncSettings.m_remoteUrl.isEmpty());
  input.syncSettings.m_credentials = {
      QStringLiteral("git"), {}, QStringLiteral("new-test-credential")};
  input.finalDestDir = temp.filePath(QStringLiteral("download"));
  for (const bool cancel : {true, false}) {
    OpenNotebookController controller(m_services);
    QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
    bool downloaded = false;
    connect(&controller, &OpenNotebookController::cloneProgressUpdated, &controller,
            [&](int current, int, const QString &) {
              if (!current)
                return;
              const auto pending = QDir(temp.path())
                                       .entryInfoList({QStringLiteral(".*.vnote-clone-pending-*")},
                                                      QDir::Dirs | QDir::Hidden);
              QCOMPARE(pending.size(), 1);
              QVERIFY(QFileInfo::exists(pending.first().absoluteFilePath() +
                                        QStringLiteral("/vx_notebook/config.json")));
              downloaded = true;
              QCOMPARE(notebooks->listNotebooks(), original);
              if (cancel)
                controller.cancelClone();
            });
    controller.cloneAndOpen(input);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    QVERIFY(downloaded);
    const auto result = finished.first().first().value<CloneAndOpenResult>();
    QVERIFY(!result.success);
    QVERIFY(result.errorMessage.contains(cancel ? QStringLiteral("cancelled")
                                                : QStringLiteral("already registered")));
    QVERIFY(!QFileInfo::exists(input.finalDestDir));
    QVERIFY(QDir(temp.path())
                .entryList({QStringLiteral(".*.vnote-clone-pending-*")}, QDir::Dirs | QDir::Hidden)
                .isEmpty());
    QCOMPARE(notebooks->listNotebooks(), original);
    QVERIFY(notebooks->isNotebookTrusted(id));
    QVERIFY(notebooks->isNotebookReadOnly(id));
    QCOMPARE(notebooks->getLastSyncUtc(id), 1700000000123LL);
    QCOMPARE(notebooks->getFileInfo(id, file).value(QStringLiteral("id")).toString(), fileId);
    if (hasVault) {
      QSignalSpy retrieved(store, &SyncCredentialsStore::credentialsRetrieved);
      store->retrieveCredentials(id);
      QTRY_COMPARE(retrieved.count(), 1);
      QVERIFY(retrieved.first().at(1).value<SyncCredential>().m_secret == saved.m_secret);
    }
    QVERIFY(stored.isEmpty() && storeError.isEmpty() && deleted.isEmpty() && errors.isEmpty());
  }
}

void TestOpenNotebookControllerClone::testRollbackRequiresClose() {
  QTemporaryDir temp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(temp.isValid());
  auto *notebooks = m_services.get<NotebookCoreService>();
  const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = seedVNoteBareRepo(temp.filePath(QStringLiteral("remote.git")),
                                                     id, QStringLiteral("Rollback"), temp);
  QVERIFY(!input.syncSettings.m_remoteUrl.isEmpty());
  input.finalDestDir = temp.filePath(QStringLiteral("download"));
  HookManager hooks;
  notebooks->setHookManager(&hooks);
  const auto detachHooks = qScopeGuard([&]() { notebooks->setHookManager(nullptr); });
  // Exercise a real configuration failure after owner-thread registration.
  hooks.addAction<NotebookOpenEvent>(
      HookNames::NotebookAfterOpen, [&](HookContext &, const NotebookOpenEvent &event) {
        QCOMPARE(event.notebookId, id);
        QCOMPARE(vxcore_notebook_set_read_only(m_ctx, id.toUtf8().constData(), true), VXCORE_OK);
      });
  const auto original = notebooks->listNotebooks();
  for (const bool veto : {false, true}) {
    OpenNotebookController controller(m_services);
    QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
    const int beforeClose = hooks.addAction<NotebookCloseEvent>(
        HookNames::NotebookBeforeClose, [&](HookContext &ctx, const NotebookCloseEvent &event) {
          QCOMPARE(event.notebookId, id);
          if (veto) {
            ctx.setMetadata(QStringLiteral("syncCancelReason"), QStringLiteral("Busy notebook"));
            ctx.cancel();
          }
        });
    QTest::ignoreMessage(QtWarningMsg,
                         QRegularExpression(QStringLiteral("updateNotebookConfig failed.*")));
    if (veto) {
      QTest::ignoreMessage(QtWarningMsg,
                           QRegularExpression(QStringLiteral(
                               "OpenNotebookController: failed to roll back notebook at.*")));
    }
    controller.cloneAndOpen(input);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    hooks.removeAction(beforeClose);
    const auto result = finished.first().first().value<CloneAndOpenResult>();
    QVERIFY(!result.success);
    QVERIFY2(result.errorMessage.contains(QStringLiteral("Failed to save")),
             qPrintable(result.errorMessage));
    QCOMPARE(QDir(input.finalDestDir).exists(), veto);
    if (veto) {
      QVERIFY(result.errorMessage.contains(input.finalDestDir));
      QVERIFY(result.errorMessage.contains(QStringLiteral("Busy notebook")));
      QCOMPARE(notebooks->getNotebookConfig(id).value(QStringLiteral("rootFolder")).toString(),
               input.finalDestDir);
      QVERIFY(QFileInfo::exists(input.finalDestDir + QStringLiteral("/vx_notebook/config.json")));
      QVERIFY(notebooks->closeNotebook(id));
    }
    QCOMPARE(notebooks->listNotebooks(), original);
  }
}

void TestOpenNotebookControllerClone::testCloneOwnsInitialSync() {
  QTemporaryDir temp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(temp.isValid());
  ServiceLocator services;
  HookManager hooks;
  NotebookCoreService notebooks(m_ctx);
  notebooks.setHookManager(&hooks);
  SyncWorkQueueManager queue;
  // Count real vault operations, including those scheduled synchronously by close hooks.
  struct Store : SyncCredentialsStore {
    using SyncCredentialsStore::SyncCredentialsStore;
    int reads = 0, deletes = 0;
    void retrieveCredentials(const QString &p_id) override {
      ++reads;
      SyncCredentialsStore::retrieveCredentials(p_id);
    }
    void deleteCredentials(const QString &p_id) override {
      ++deletes;
      SyncCredentialsStore::deleteCredentials(p_id);
    }
  } store(services);
  services.registerService(&hooks);
  services.registerService(&notebooks);
  services.registerService(&queue);
  services.registerService<SyncCredentialsStore>(&store);
  SyncService sync(services);
  services.registerService(&sync);
  KeychainGuard vault(&store);
  const auto cleanup = qScopeGuard([&] { vault.cleanup(); });
  const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  vault.track(id);
  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = seedVNoteBareRepo(temp.filePath("sync.git"), id, "Synced", temp);
  QVERIFY(!input.syncSettings.m_remoteUrl.isEmpty());
  input.finalDestDir = temp.filePath("download");
  input.syncSettings.m_credentials = {"git", {}, "test-only"};
  // Reject dispatch after credential storage to exercise authenticated rollback.
  QVERIFY(queue.shutdown());
  int enables = 0;
  hooks.addAction(HookNames::SyncBeforeEnable, [&](HookContext &, const QVariantMap &) {
    ++enables;
    QCOMPARE(notebooks.getNotebookConfig(id).value("syncRemoteUrl").toString(),
             input.syncSettings.m_remoteUrl);
  });
  OpenNotebookController controller(services);
  QSignalSpy stored(&store, &SyncCredentialsStore::credentialsStored);
  QSignalSpy storeError(&store, &SyncCredentialsStore::credentialsStoreError);
  QSignalSpy enabled(&sync, &SyncService::enableFinished);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  controller.cloneAndOpen(input);
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
  QVERIFY(!finished.first().first().value<CloneAndOpenResult>().success);
  QCOMPARE(enabled.count(), 1);
  if (storeError.isEmpty()) {
    QCOMPARE(stored.count(), 1);
    QCOMPARE(enabled.first().at(1).value<VxCoreError>(), VXCORE_ERR_SYNC_IN_PROGRESS);
  } else {
    QCOMPARE(storeError.first().at(1).toString(), QStringLiteral("secure-keychain-unavailable"));
  }
  QCOMPARE(store.reads, 0);
  QCOMPARE(enables, 1);
  QCOMPARE(store.deletes, 1);
  QVERIFY(!QFileInfo::exists(input.finalDestDir));
  QTRY_VERIFY(!sync.isSyncInProgress(id));
}

void TestOpenNotebookControllerClone::testWebDavAnonymousCloneUsesEmptyOwnedStaging() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-XXXXXX"));
  QVERIFY(localTemp.isValid());
  auto *notebooks = m_services.get<NotebookCoreService>();
  const auto sourceId = notebooks->createNotebook(localTemp.filePath(QStringLiteral("source")),
                                                  QStringLiteral("{\"name\":\"WebDAV remote\"}"),
                                                  NotebookType::Bundled);
  QVERIFY(!sourceId.isEmpty());
  QVERIFY(!notebooks->createFile(sourceId, QString(), QStringLiteral("seed.md")).isEmpty());
  const QDir source(localTemp.filePath(QStringLiteral("source")));
  QFile folderMetadata(source.filePath(QStringLiteral("vx_notebook/contents/vx.json")));
  QVERIFY(folderMetadata.open(QIODevice::ReadOnly));
  const auto folderBytes = folderMetadata.readAll();
  folderMetadata.close();
  QFile seed(source.filePath(QStringLiteral("seed.md")));
  QVERIFY(seed.open(QIODevice::ReadOnly));
  const auto seedBytes = seed.readAll();
  seed.close();
  auto remoteConfig = notebooks->getNotebookConfig(sourceId);
  notebooks->closeNotebook(sourceId);
  const auto remoteId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  remoteConfig[QStringLiteral("id")] = remoteId;
  tlsControl({{QStringLiteral("action"), QStringLiteral("reset")}});
  tlsControl({{QStringLiteral("action"), QStringLiteral("configure")},
              {QStringLiteral("anonymous_read"), true}});
  const auto put = [](const QString &path, const QByteArray &bytes) {
    tlsControl({{QStringLiteral("action"), QStringLiteral("put")},
                {QStringLiteral("path"), path},
                {QStringLiteral("content_base64"), QString::fromLatin1(bytes.toBase64())},
                {QStringLiteral("parents"), true}});
  };
  put(QStringLiteral("vx_notebook/config.json"),
      QJsonDocument(remoteConfig).toJson(QJsonDocument::Compact));
  put(QStringLiteral("vx_notebook/contents/vx.json"), folderBytes);
  put(QStringLiteral("seed.md"), seedBytes);
  const auto notePath = QString::fromUtf8("notes/caf\xc3\xa9 #%.md");
  const QByteArray noteBytes("ordinary remote bytes\r\n");
  put(notePath, noteBytes);
  // This ordinary remote file must not be mistaken for an ownership marker.
  put(QStringLiteral("staging-marker.json"), QByteArray("{\"user\":\"data\"}"));
  const auto before = tlsControl({{QStringLiteral("action"), QStringLiteral("tree")}});

  CloneAndOpenInput input;
  input.syncSettings.m_backend = QStringLiteral("webdav");
  input.syncSettings.m_remoteUrl = QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_URL"));
  input.finalDestDir = localTemp.filePath(QStringLiteral("download"));
  input.autoSyncEnabled = false;
  OpenNotebookController controller(m_services);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  controller.cloneAndOpen(input);
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
  const auto result = finished.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(result.success, qPrintable(result.errorMessage));
  QCOMPARE(result.notebookId, remoteId);
  QVERIFY(result.partialSyncMissingCredentials);
  QVERIFY(!result.isReadOnly);
  QVERIFY(!m_services.get<SyncService>()->isSyncRegistered(remoteId));
  QCOMPARE(m_services.get<SyncStateClassifier>()->classify(remoteId), SyncState::S2);
  const auto config = notebooks->getNotebookConfig(remoteId);
  QCOMPARE(config.value(QStringLiteral("syncBackend")).toString(), QStringLiteral("webdav"));
  QCOMPARE(config.value(QStringLiteral("syncRemoteUrl")).toString(),
           input.syncSettings.m_remoteUrl);
  QVERIFY(!config.value(QStringLiteral("autoSyncEnabled")).toBool());
  QFile downloaded(QDir(input.finalDestDir).filePath(notePath));
  QVERIFY(downloaded.open(QIODevice::ReadOnly));
  QCOMPARE(downloaded.readAll(), noteBytes);
  downloaded.close();
  QFile markerPayload(QDir(input.finalDestDir).filePath(QStringLiteral("staging-marker.json")));
  QVERIFY(markerPayload.open(QIODevice::ReadOnly));
  QCOMPARE(markerPayload.readAll(), QByteArray("{\"user\":\"data\"}"));
  markerPayload.close();
  QVERIFY(!notebooks->isNotebookReadOnly(remoteId));
  QVERIFY(!notebooks->createFile(remoteId, QString(), QStringLiteral("local-only.md")).isEmpty());
  QVERIFY(QDir(localTemp.path())
              .entryList({QStringLiteral(".*.vnote-clone-pending-*")},
                         QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot)
              .isEmpty());
  QDirIterator markers(input.finalDestDir, {QStringLiteral(".clone-owner-*")},
                       QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
  QVERIFY(!markers.hasNext());
  QCOMPARE(tlsControl({{QStringLiteral("action"), QStringLiteral("tree")}}), before);
  const auto requests = tlsControl({{QStringLiteral("action"), QStringLiteral("requests")}})
                            .value(QStringLiteral("requests"))
                            .toArray();
  QVERIFY(!requests.isEmpty());
  for (const auto &request : requests) {
    const auto method = request.toObject().value(QStringLiteral("method")).toString();
    QVERIFY(method == QLatin1String("GET") || method == QLatin1String("PROPFIND") ||
            method == QLatin1String("OPTIONS"));
  }
  notebooks->closeNotebook(remoteId);
}

void TestOpenNotebookControllerClone::testWebDavCloneWithIgnoreTlsErrorsSucceedsWithoutCa() {
  auto *notebooks = m_services.get<NotebookCoreService>();
  QVERIFY(notebooks != nullptr);
  QTemporaryDir localTemp;
  QVERIFY(localTemp.isValid());
  const auto sourceDir = localTemp.filePath(QStringLiteral("source"));
  const auto sourceId = notebooks->createNotebook(
      sourceDir, QStringLiteral(R"({"name":"TLS Bypass Clone"})"), NotebookType::Bundled);
  QVERIFY(!sourceId.isEmpty());
  QFile folder(QDir(sourceDir).filePath(QStringLiteral("vx_notebook/contents/vx.json")));
  QVERIFY(folder.open(QIODevice::ReadOnly));
  const auto folderBytes = folder.readAll();
  folder.close();
  auto remoteConfig = notebooks->getNotebookConfig(sourceId);
  notebooks->closeNotebook(sourceId);
  const auto remoteId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  remoteConfig[QStringLiteral("id")] = remoteId;
  tlsControl({{QStringLiteral("action"), QStringLiteral("reset")}});
  tlsControl({{QStringLiteral("action"), QStringLiteral("configure")},
              {QStringLiteral("anonymous_read"), true}});
  const auto put = [](const QString &path, const QByteArray &bytes) {
    tlsControl({{QStringLiteral("action"), QStringLiteral("put")},
                {QStringLiteral("path"), path},
                {QStringLiteral("content_base64"), QString::fromLatin1(bytes.toBase64())},
                {QStringLiteral("parents"), true}});
  };
  put(QStringLiteral("vx_notebook/config.json"),
      QJsonDocument(remoteConfig).toJson(QJsonDocument::Compact));
  put(QStringLiteral("vx_notebook/contents/vx.json"), folderBytes);

  const QByteArray savedCa = qgetenv("VXCORE_WEBDAV_TEST_CA_FILE");
  QVERIFY(!savedCa.isEmpty());
  const auto restoreCa =
      qScopeGuard([savedCa]() { qputenv("VXCORE_WEBDAV_TEST_CA_FILE", savedCa); });
  qunsetenv("VXCORE_WEBDAV_TEST_CA_FILE");

  // Without test CA, strict clone must fail.
  {
    CloneAndOpenInput strictInput;
    strictInput.syncSettings.m_backend = QStringLiteral("webdav");
    strictInput.syncSettings.m_remoteUrl = QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_URL"));
    strictInput.syncSettings.m_ignoreTlsErrors = false;
    strictInput.finalDestDir = localTemp.filePath(QStringLiteral("strict-download"));
    OpenNotebookController controller(m_services);
    QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
    controller.cloneAndOpen(strictInput);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
    const auto result = finished.first().at(0).value<CloneAndOpenResult>();
    QVERIFY(!result.success);
  }

  // With m_ignoreTlsErrors = true, clone forwards ignoreTlsErrors and persists syncIgnoreTlsErrors.
  CloneAndOpenInput bypassInput;
  bypassInput.syncSettings.m_backend = QStringLiteral("webdav");
  bypassInput.syncSettings.m_remoteUrl = QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_URL"));
  bypassInput.syncSettings.m_ignoreTlsErrors = true;
  bypassInput.finalDestDir = localTemp.filePath(QStringLiteral("bypass-download"));
  OpenNotebookController controller(m_services);
  QSignalSpy finished(&controller, &OpenNotebookController::cloneFinished);
  controller.cloneAndOpen(bypassInput);
  QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 30000);
  const auto result = finished.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(result.success, qPrintable(result.errorMessage));
  QCOMPARE(result.notebookId, remoteId);
  const auto config = notebooks->getNotebookConfig(remoteId);
  QVERIFY(config.value(QStringLiteral("syncIgnoreTlsErrors")).toBool());
  notebooks->closeNotebook(remoteId);
}

void TestOpenNotebookControllerClone::testToggleIgnoreTlsErrorsOnRegisteredWebDavNotebook() {
  auto *notebooks = m_services.get<NotebookCoreService>();
  auto *sync = m_services.get<SyncService>();
  QVERIFY(notebooks && sync);
  tlsControl({{QStringLiteral("action"), QStringLiteral("reset")}});
  QTemporaryDir localTemp;
  QVERIFY(localTemp.isValid());
  const auto root = localTemp.filePath(QStringLiteral("toggle-tls"));
  const auto id = notebooks->createNotebook(root, QStringLiteral(R"({"name":"Toggle TLS"})"),
                                            NotebookType::Bundled);
  QVERIFY(!id.isEmpty());

  SyncSettings initial;
  initial.m_backend = QStringLiteral("webdav");
  initial.m_remoteUrl = QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_URL"));
  initial.m_credentials.m_backend = QStringLiteral("webdav");
  initial.m_credentials.m_username = QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_USERNAME"));
  initial.m_credentials.m_secret = QString::fromUtf8(qgetenv("VXCORE_WEBDAV_TEST_PASSWORD"));
  initial.m_ignoreTlsErrors = false;

  NotebookSyncInfoController controller(m_services, id);
  {
    QSignalSpy applied(&controller, &NotebookSyncInfoController::applyComplete);
    controller.bootstrapApply(initial);
    QTRY_COMPARE_WITH_TIMEOUT(applied.count(), 1, 30000);
    QVERIFY(applied.first().at(0).toBool());
  }
  QVERIFY(sync->isSyncRegistered(id));
  QVERIFY(!controller.ignoreTlsErrors());

  // Wait for initial sync triggered by bootstrapAndPersist to settle.
  QTRY_VERIFY_WITH_TIMEOUT(!sync->isSyncInProgress(id), 30000);

  // Toggle ignoreTlsErrors ON on the already-registered notebook (leaving secret empty to reuse).
  const QByteArray savedCa = qgetenv("VXCORE_WEBDAV_TEST_CA_FILE");
  const auto restoreCa =
      qScopeGuard([savedCa]() { qputenv("VXCORE_WEBDAV_TEST_CA_FILE", savedCa); });
  qunsetenv("VXCORE_WEBDAV_TEST_CA_FILE");
  {
    SyncSettings enableBypass;
    enableBypass.m_backend = initial.m_backend;
    enableBypass.m_remoteUrl = initial.m_remoteUrl;
    enableBypass.m_credentials.m_backend = initial.m_backend;
    enableBypass.m_ignoreTlsErrors = true;
    QSignalSpy applied(&controller, &NotebookSyncInfoController::applyComplete);
    controller.applyChanges(enableBypass);
    QTRY_COMPARE_WITH_TIMEOUT(applied.count(), 1, 30000);
    QVERIFY(applied.first().at(0).toBool());
  }
  QVERIFY(controller.ignoreTlsErrors());
  QVERIFY(notebooks->getNotebookConfig(id).value(QStringLiteral("syncIgnoreTlsErrors")).toBool());
  QTRY_VERIFY_WITH_TIMEOUT(!sync->isSyncInProgress(id), 30000);

  // Restore CA and toggle ignoreTlsErrors back OFF on the registered notebook.
  qputenv("VXCORE_WEBDAV_TEST_CA_FILE", savedCa);
  {
    SyncSettings disableBypass;
    disableBypass.m_backend = initial.m_backend;
    disableBypass.m_remoteUrl = initial.m_remoteUrl;
    disableBypass.m_credentials = initial.m_credentials;
    disableBypass.m_ignoreTlsErrors = false;
    QSignalSpy applied(&controller, &NotebookSyncInfoController::applyComplete);
    controller.applyChanges(disableBypass);
    QTRY_COMPARE_WITH_TIMEOUT(applied.count(), 1, 30000);
    QVERIFY(applied.first().at(0).toBool());
  }
  QVERIFY(!controller.ignoreTlsErrors());
  QVERIFY(!notebooks->getNotebookConfig(id).value(QStringLiteral("syncIgnoreTlsErrors")).toBool());
  QTRY_VERIFY_WITH_TIMEOUT(!sync->isSyncInProgress(id), 30000);

  notebooks->closeNotebook(id);
}

void TestOpenNotebookControllerClone::testCloneWithExpandedEnvVarDestination() {
  QTemporaryDir localTemp(QDir::tempPath() + QStringLiteral("/oc-env-XXXXXX"));
  QVERIFY(localTemp.isValid());
  const auto url = seedVNoteBareRepo(localTemp.filePath(QStringLiteral("env_clone.git")),
                                     QStringLiteral("clone-env-dest-notebook"),
                                     QStringLiteral("Env Cloned NB"), localTemp);
  if (url.isEmpty()) {
    QSKIP("git executable not available for bare repo seeding");
  }

  qputenv("VNOTE_TEST_CLONE_PARENT", localTemp.path().toUtf8());
  auto envGuard = qScopeGuard([]() { qunsetenv("VNOTE_TEST_CLONE_PARENT"); });

  CloneAndOpenInput input;
  input.syncSettings.m_remoteUrl = url;
  input.finalDestDir = QStringLiteral("%VNOTE_TEST_CLONE_PARENT%/cloned_env_nb");

  OpenNotebookController controller(m_services);
  QSignalSpy finishedSpy(&controller, &OpenNotebookController::cloneFinished);
  controller.cloneAndOpen(input);
  QVERIFY2(finishedSpy.wait(30000), "cloneAndOpen must emit cloneFinished within 30s");
  QCOMPARE(finishedSpy.count(), 1);

  const CloneAndOpenResult result = finishedSpy.first().at(0).value<CloneAndOpenResult>();
  QVERIFY2(result.success, qPrintable(result.errorMessage));
  QCOMPARE(result.notebookName, QStringLiteral("Env Cloned NB"));

  const QString expectedDest = QDir::cleanPath(localTemp.filePath(QStringLiteral("cloned_env_nb")));
  QVERIFY(QFileInfo::exists(expectedDest + QStringLiteral("/vx_notebook/config.json")));

  auto *notebooks = m_services.get<NotebookCoreService>();
  notebooks->closeNotebook(result.notebookId);
}

} // namespace tests

QTEST_MAIN(tests::TestOpenNotebookControllerClone)
#include "test_open_notebook_controller_clone.moc"
