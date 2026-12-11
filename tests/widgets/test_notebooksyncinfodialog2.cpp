// Real sync-dialog behavior: backend-specific fields, strict validation, atomic
// enable failure, and Git username reconfiguration without losing local history.

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <controllers/notebooksyncinfocontroller.h>
#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/synccredentialsstore.h>
#include <core/services/syncservice.h>
#include <temp_dir_fixture.h>
#include <widgets/dialogs/notebooksyncinfodialog2.h>
#include <widgets/inlinebanner.h>

#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

using namespace vnotex;

namespace tests {

class TestNotebookSyncInfoDialog2 : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void testGitUsernameEditsRemoteWithoutExposingToken_data();
  void testGitUsernameEditsRemoteWithoutExposingToken();
  void testGitUsernameChangePreservesLocalHistory();
  void testPasswordPreCreateValidationAndSecretMasking_data();
  void testPasswordPreCreateValidationAndSecretMasking();
  void testExistingBackendSelectionAndRawProtection();

  void testFailedBootstrapLeavesNotebookAndDialogIntact();
  void testWebDavTakeoverAndTlsCheckBoxStateAndValidationOrder();
};

void TestNotebookSyncInfoDialog2::initTestCase() {
  // QtTest drives QWidget message-box buttons, not native Cocoa sheets.
  QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  // CRITICAL: enable test mode BEFORE any vxcore_context_create. Mirrors
  // tests/AGENTS.md guidance.
  vxcore_set_test_mode(1);
}

void TestNotebookSyncInfoDialog2::testGitUsernameEditsRemoteWithoutExposingToken_data() {
  QTest::addColumn<QString>("scheme");
  QTest::newRow("http") << QStringLiteral("http");
  QTest::newRow("https") << QStringLiteral("https");
}

void TestNotebookSyncInfoDialog2::testGitUsernameEditsRemoteWithoutExposingToken() {
  QFETCH(QString, scheme);
  ServiceLocator services;
  NotebookSyncInfoDialog2 dialog(services);
  auto *urlEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *usernameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"));
  auto *patEdit = dialog.findChild<QLineEdit *>(QStringLiteral("patEdit"));
  QVERIFY(urlEdit);
  QVERIFY(usernameEdit);
  QVERIFY(patEdit);
  urlEdit->setText(scheme + QStringLiteral("://gitee.com/team/notes.git"));
  dialog.setBackend(QStringLiteral("git"));
  QVERIFY(usernameEdit->isEnabled());
  patEdit->setText(QStringLiteral("test-token"));
  QTest::keyClicks(usernameEdit, "contributor");
  QCOMPARE(dialog.enteredRemoteUrl(),
           scheme + QStringLiteral("://contributor@gitee.com/team/notes.git"));
  QCOMPARE(dialog.enteredSettings().m_credentials.m_secret, QStringLiteral("test-token"));
  QCOMPARE(patEdit->echoMode(), QLineEdit::Password);

  // Loading/resetting the authoritative URL must not retain the previous login.
  urlEdit->setText(scheme + QStringLiteral("://other%40mail.test@gitee.com/team/notes.git"));
  QCOMPARE(usernameEdit->text(), QStringLiteral("other@mail.test"));
  usernameEdit->selectAll();
  QTest::keyClick(usernameEdit, Qt::Key_Backspace);
  QCOMPARE(dialog.enteredRemoteUrl(), scheme + QStringLiteral("://gitee.com/team/notes.git"));
  urlEdit->setText(QStringLiteral("file:///repo.git"));
  QVERIFY(!usernameEdit->isEnabled());

  urlEdit->setText(scheme + QStringLiteral("://gitee.com/team/notes.git"));
  QTest::keyClicks(usernameEdit, "writer@mail.test");
  const auto remote = scheme + QStringLiteral("://writer%40mail.test@gitee.com/team/notes.git");
  QCOMPARE(urlEdit->text(), remote);
  QVERIFY(!urlEdit->text().contains(patEdit->text()));
  auto *ok = dialog.getDialogButtonBox()->button(QDialogButtonBox::Ok);
  QVERIFY(ok && ok->isEnabled());
  QSignalSpy accepted(&dialog, &QDialog::accepted);
  ok->click();
  QCOMPARE(accepted.count(), 1);
  const auto settings = dialog.enteredSettings();
  QCOMPARE(settings.m_remoteUrl, remote);
  QCOMPARE(settings.m_credentials.m_secret, QStringLiteral("test-token"));
  QCOMPARE(patEdit->echoMode(), QLineEdit::Password);
}

void TestNotebookSyncInfoDialog2::testPasswordPreCreateValidationAndSecretMasking_data() {
  QTest::addColumn<QString>("backendId");
  QTest::addColumn<QString>("remoteUrl");
  QTest::newRow("webdav-https") << QStringLiteral("webdav")
                                << QStringLiteral("https://example.com/dav/notebook/");
  QTest::newRow("webdav-http-nonloopback")
      << QStringLiteral("webdav") << QStringLiteral("http://example.com/dav/notebook/");
  QTest::newRow("jianguoyun") << QStringLiteral("jianguoyun")
                              << QStringLiteral("https://dav.jianguoyun.com/dav/notebook/");
}

void TestNotebookSyncInfoDialog2::testPasswordPreCreateValidationAndSecretMasking() {
  QFETCH(QString, backendId);
  QFETCH(QString, remoteUrl);
  ServiceLocator services;
  NotebookSyncInfoDialog2 dialog(services);
  dialog.show();
  auto *backend = dialog.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"));
  auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *username = dialog.findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"));
  auto *gitUsername = dialog.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"));
  auto *secret = dialog.findChild<QLineEdit *>(QStringLiteral("patEdit"));
  auto *ok = dialog.findChild<QPushButton *>(QStringLiteral("okButton"));
  QVERIFY(backend && url && username && gitUsername && secret && ok);
  secret->setText(QStringLiteral("git-token"));
  dialog.setBackend(backendId);
  QVERIFY(backend->isEnabled());
  QVERIFY(username->isVisible());
  QVERIFY(gitUsername->isHidden());
  auto *hint = dialog.findChild<InlineBanner *>(QStringLiteral("webdavHint"));
  QVERIFY(hint && hint->isVisible());
  QCOMPARE(hint->getSeverity(), backendId == QLatin1String("jianguoyun")
                                    ? InlineBanner::Severity::Warning
                                    : InlineBanner::Severity::Info);
  QVERIFY(secret->text().isEmpty()); // A Git token must not become a DAV password.
  QCOMPARE(secret->echoMode(), QLineEdit::Password);
  QSignalSpy accepted(&dialog, &QDialog::accepted);

  url->setText(remoteUrl);
  username->setText(QStringLiteral("writer"));
  ok->click();
  QCOMPARE(accepted.count(), 0); // No anonymous enable.
  secret->setText(QStringLiteral("  app password  "));
  url->setText(QStringLiteral("ftp://example.com/dav/notebook/"));
  ok->click();
  QCOMPARE(accepted.count(), 0); // Only HTTP and HTTPS collections are supported.
  url->setText(QStringLiteral("https://writer@example.com/dav/notebook/"));
  ok->click();
  QCOMPARE(accepted.count(), 0); // DAV credentials may not leak into a routing URL.
  url->setText(remoteUrl);
  ok->click();
  QCOMPARE(accepted.count(), 1);
  const auto settings = dialog.enteredSettings();
  QCOMPARE(settings.m_backend, backendId);
  QCOMPARE(settings.m_credentials.m_username, QStringLiteral("writer"));
  QCOMPARE(settings.m_credentials.m_secret, QStringLiteral("  app password  "));
  QCOMPARE(settings.m_remoteUrl, remoteUrl);
}

void TestNotebookSyncInfoDialog2::testExistingBackendSelectionAndRawProtection() {
  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create("{}", &ctx), VXCORE_OK);
  {
    ServiceLocator services;
    NotebookCoreService notebooks(ctx);
    services.registerService<NotebookCoreService>(&notebooks);
    TempDirFixture temp;
    QVERIFY(temp.isValid());
    const QString activeId = notebooks.createNotebook(
        temp.createDir("active"),
        QStringLiteral(
            R"({"name":"DAV","syncEnabled":true,"syncBackend":"webdav","syncRemoteUrl":"https://example.com/dav/"})"),
        NotebookType::Bundled);
    QVERIFY(!activeId.isEmpty());
    {
      NotebookSyncInfoDialog2 active(services, activeId);
      auto *backend = active.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"));
      auto *secret = active.findChild<QLineEdit *>(QStringLiteral("patEdit"));
      auto *username = active.findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"));
      QVERIFY(backend && secret && username);
      QCOMPARE(backend->currentData().toString(), QStringLiteral("webdav"));
      QVERIFY(!backend->isEnabled());
      QVERIFY(secret->text().isEmpty());
      QVERIFY(username->text().isEmpty()); // No vault read is needed to display settings.
      username->setText(QStringLiteral("different-account"));
      QSignalSpy accepted(&active, &QDialog::accepted);
      active.findChild<QPushButton *>(QStringLiteral("okButton"))->click();
      QCOMPARE(accepted.count(), 0);
      QVERIFY(active.changesPending());
    }
    const QString unknownId = notebooks.createNotebook(
        temp.createDir("unknown"),
        QStringLiteral(
            R"({"name":"Unknown","syncEnabled":true,"syncBackend":"unknown","syncRemoteUrl":"https://example.com/"})"),
        NotebookType::Bundled);
    QVERIFY(!unknownId.isEmpty());
    // The controller reports unsupported/raw configurations synchronously from
    // loadInitialData(), inside the dialog constructor. Drive those real modal
    // errors before inspecting the disabled controls.
    int rejectedConfigurations = 0;
    QTimer dismissConfigurationError;
    connect(&dismissConfigurationError, &QTimer::timeout, this, [&rejectedConfigurations]() {
      if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
        ++rejectedConfigurations;
        box->accept();
      }
    });
    dismissConfigurationError.start(10);
    {
      NotebookSyncInfoDialog2 unknown(services, unknownId);
      QCOMPARE(rejectedConfigurations, 1);
      QCOMPARE(unknown.enteredSettings().m_backend, QStringLiteral("unknown"));
      QVERIFY(!unknown.findChild<QPushButton *>(QStringLiteral("okButton"))->isEnabled());
      QVERIFY(unknown.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"))->isHidden());
      QVERIFY(unknown.findChild<QLineEdit *>(QStringLiteral("patEdit"))->isHidden());
    }
    const QString rawId = notebooks.createNotebook(
        temp.createDir("raw"), QStringLiteral(R"({"name":"Raw"})"), NotebookType::Raw);
    QVERIFY(!rawId.isEmpty());
    {
      NotebookSyncInfoDialog2 raw(services, rawId);
      QCOMPARE(rejectedConfigurations, 2);
      QVERIFY(!raw.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"))->isEnabled());
      QVERIFY(!raw.findChild<QPushButton *>(QStringLiteral("okButton"))->isEnabled());
    }
    dismissConfigurationError.stop();
    QVERIFY(notebooks.closeNotebook(rawId));
    QVERIFY(notebooks.closeNotebook(unknownId));
    QVERIFY(notebooks.closeNotebook(activeId));
  }
  vxcore_context_destroy(ctx);
}

void TestNotebookSyncInfoDialog2::testGitUsernameChangePreservesLocalHistory() {
  class MemoryCredentialsStore : public SyncCredentialsStore {
  public:
    explicit MemoryCredentialsStore(ServiceLocator &p_services)
        : SyncCredentialsStore(p_services) {}
    void storeCredentials(const QString &p_id, const SyncCredential &p_credentials) override {
      QTimer::singleShot(0, this, [this, p_id, p_credentials]() {
        m_credentials = p_credentials;
        emit credentialsStored(p_id);
      });
    }
    void retrieveCredentials(const QString &p_id) override {
      QTimer::singleShot(0, this,
                         [this, p_id]() { emit credentialsRetrieved(p_id, m_credentials); });
    }
    void deleteCredentials(const QString &p_id) override {
      QTimer::singleShot(0, this, [this, p_id]() {
        m_credentials = SyncCredential();
        emit credentialsDeleted(p_id);
      });
    }
    SyncCredential m_credentials;
  };

  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create("{}", &ctx), VXCORE_OK);
  {
    ServiceLocator services;
    NotebookCoreService notebookService(ctx);
    services.registerService<NotebookCoreService>(&notebookService);
    MemoryCredentialsStore credentials(services);
    services.registerService<SyncCredentialsStore>(&credentials);
    SyncService syncService(services);
    services.registerService<SyncService>(&syncService);
    TempDirFixture temp;
    QVERIFY(temp.isValid());
    const QString root = temp.filePath(QStringLiteral("username-history"));
    QVERIFY(QDir().mkpath(root));
    // The initial sync after re-enable may try this loopback URL. No external
    // network or real token is used; the re-enable itself must stay local.
    const QString oldUrl = QStringLiteral("https://127.0.0.1:1/team/notes.git");
    const QString newUrl = QStringLiteral("https://contributor@127.0.0.1:1/team/notes.git");
    QJsonObject config{{QStringLiteral("name"), QStringLiteral("Username history")},
                       {QStringLiteral("syncEnabled"), true},
                       {QStringLiteral("syncBackend"), QStringLiteral("git")},
                       {QStringLiteral("syncRemoteUrl"), oldUrl}};
    const QString id = notebookService.createNotebook(
        root, QString::fromUtf8(QJsonDocument(config).toJson()), NotebookType::Bundled);
    QVERIFY(!id.isEmpty());
    const QString gitDir = root + QStringLiteral("/vx_notebook/vx_sync");
    QCOMPARE(QProcess::execute(QStringLiteral("git"),
                               {QStringLiteral("init"), QStringLiteral("--initial-branch=main"),
                                QStringLiteral("--separate-git-dir"), gitDir, root}),
             0);
    const auto runGit = [&](QStringList p_args, QByteArray *p_output = nullptr) {
      QProcess process;
      process.start(QStringLiteral("git"), QStringList{QStringLiteral("--git-dir=") + gitDir,
                                                       QStringLiteral("--work-tree=") + root} +
                                               p_args);
      if (!process.waitForFinished(10000))
        return -1;
      if (p_output)
        *p_output = process.readAllStandardOutput().trimmed();
      return process.exitCode();
    };
    QCOMPARE(
        runGit({QStringLiteral("remote"), QStringLiteral("add"), QStringLiteral("origin"), oldUrl}),
        0);
    QFile note(root + QStringLiteral("/local.md"));
    QVERIFY(note.open(QIODevice::WriteOnly));
    note.write("local content not pushed anywhere\n");
    note.close();
    QCOMPARE(runGit({QStringLiteral("add"), QStringLiteral("local.md")}), 0);
    QCOMPARE(runGit({QStringLiteral("-c"), QStringLiteral("user.name=Test"), QStringLiteral("-c"),
                     QStringLiteral("user.email=test@example.com"), QStringLiteral("commit"),
                     QStringLiteral("-m"), QStringLiteral("local only")}),
             0);
    QCOMPARE(runGit({QStringLiteral("branch"), QStringLiteral("keep-local")}), 0);
    QByteArray originalCommit;
    QCOMPARE(runGit({QStringLiteral("rev-parse"), QStringLiteral("keep-local")}, &originalCommit),
             0);
    const QByteArray syncConfig =
        QJsonDocument(QJsonObject{{QStringLiteral("backend"), QStringLiteral("git")},
                                  {QStringLiteral("remoteUrl"), oldUrl},
                                  {QStringLiteral("autoSyncEnabled"), false}})
            .toJson();
    QCOMPARE(vxcore_sync_enable(ctx, id.toUtf8().constData(), syncConfig.constData(),
                                R"({"pat":"test-token"})"),
             VXCORE_OK);
    credentials.storeCredentials(id,
                                 {QStringLiteral("git"), QString(), QStringLiteral("test-token")});
    QTRY_VERIFY(credentials.hasCredentials(id));

    NotebookSyncInfoDialog2 dialog(services, id);
    auto *controller = dialog.findChild<NotebookSyncInfoController *>();
    auto *username = dialog.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"));
    auto *ok = dialog.findChild<QPushButton *>(QStringLiteral("okButton"));
    QVERIFY(controller);
    QVERIFY(username);
    QVERIFY(ok);
    QSignalSpy confirmation(controller, &NotebookSyncInfoController::confirmUrlChangeRequested);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    dialog.show();
    QTest::keyClicks(username, "contributor");
    ok->click();
    QVERIFY(dialog.isVisible()); // Saved-token retrieval has not finished yet.
    QCOMPARE(confirmation.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(accepted.count(), 1, 10000);
    QVERIFY(syncService.isSyncRegistered(id));
    QCOMPARE(
        notebookService.getNotebookConfig(id).value(QStringLiteral("syncRemoteUrl")).toString(),
        newUrl);
    QByteArray remoteUrl;
    QCOMPARE(runGit({QStringLiteral("config"), QStringLiteral("--get"),
                     QStringLiteral("remote.origin.url")},
                    &remoteUrl),
             0);
    QCOMPARE(remoteUrl, newUrl.toUtf8());
    QByteArray retainedCommit;
    QCOMPARE(runGit({QStringLiteral("rev-parse"), QStringLiteral("keep-local")}, &retainedCommit),
             0);
    QCOMPARE(retainedCommit, originalCommit);
    QVERIFY(note.open(QIODevice::ReadOnly));
    QCOMPARE(note.readAll(), QByteArray("local content not pushed anywhere\n"));
    QCOMPARE(credentials.m_credentials.m_secret, QStringLiteral("test-token"));
    syncService.shutdown();
    QVERIFY(notebookService.closeNotebook(id));
  }
  vxcore_context_destroy(ctx);
}

void TestNotebookSyncInfoDialog2::testFailedBootstrapLeavesNotebookAndDialogIntact() {
  class DeniedCredentialsStore : public SyncCredentialsStore {
  public:
    explicit DeniedCredentialsStore(ServiceLocator &p_services)
        : SyncCredentialsStore(p_services) {}
    void storeCredentials(const QString &p_id, const SyncCredential &) override {
      QTimer::singleShot(0, this, [this, p_id]() {
        emit credentialsStoreError(p_id, QStringLiteral("secure-keychain-unavailable"));
      });
    }
  };

  VxCoreContextHandle context = nullptr;
  QCOMPARE(vxcore_context_create("{}", &context), VXCORE_OK);
  {
    ServiceLocator services;
    NotebookCoreService notebooks(context);
    services.registerService<NotebookCoreService>(&notebooks);
    DeniedCredentialsStore credentials(services);
    services.registerService<SyncCredentialsStore>(&credentials);
    SyncService sync(services);
    services.registerService<SyncService>(&sync);
    TempDirFixture temp;
    QVERIFY(temp.isValid());
    const auto root = temp.createDir("failed-enable");
    const auto id = notebooks.createNotebook(root, QStringLiteral(R"({"name":"Failed enable"})"),
                                             NotebookType::Bundled);
    QVERIFY(!id.isEmpty());
    NotebookSyncInfoDialog2 dialog(services, id);
    dialog.setBootstrapMode(true);
    dialog.setBackend(QStringLiteral("webdav"));
    dialog.show();
    auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
    auto *username = dialog.findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"));
    auto *secret = dialog.findChild<QLineEdit *>(QStringLiteral("patEdit"));
    auto *ok = dialog.findChild<QPushButton *>(QStringLiteral("okButton"));
    auto *controller = dialog.findChild<NotebookSyncInfoController *>();
    QVERIFY(url && username && secret && ok && controller);
    url->setText(QStringLiteral("https://example.com/dav/notebook/"));
    username->setText(QStringLiteral("writer"));
    secret->setText(QStringLiteral("app-password"));
    QSignalSpy completed(controller, &NotebookSyncInfoController::applyComplete);
    QSignalSpy accepted(&dialog, &QDialog::accepted);
    QTimer dismissError;
    bool sawErrorBox = false;
    connect(&dismissError, &QTimer::timeout, this, [&]() {
      // Keep dismissing until applyComplete: Cocoa may deliver the first click
      // during show(), hiding the box before exec() starts its nested loop.
      auto *modal = QApplication::activeModalWidget();
      auto widgets = QApplication::topLevelWidgets();
      widgets.prepend(modal);
      for (auto *widget : widgets) {
        auto *box = qobject_cast<QMessageBox *>(widget);
        if (!box || box->parentWidget() != &dialog) {
          continue;
        }
        sawErrorBox = sawErrorBox || box->isVisible() || box == modal;
        if (!sawErrorBox) {
          continue;
        }
        if (auto *button = box->button(QMessageBox::Ok)) {
          button->click();
          return;
        }
      }
    });
    dismissError.start(10);
    ok->click();
    QVERIFY(!ok->isEnabled()); // No duplicate enables while the vault operation is pending.
    QVERIFY(completed.wait(5000));
    QCOMPARE(completed.count(), 1);
    dismissError.stop();
    QVERIFY(sawErrorBox);
    QVERIFY(!completed.first().first().toBool());
    QCOMPARE(accepted.count(), 0);
    QVERIFY(dialog.isVisible());
    QVERIFY(ok->isEnabled());
    QVERIFY(QDir(root).exists());
    QVERIFY(!sync.isSyncRegistered(id));
    const auto config = notebooks.getNotebookConfig(id);
    QVERIFY(!config.value(QStringLiteral("syncEnabled")).toBool());
    QVERIFY(config.value(QStringLiteral("syncRemoteUrl")).toString().isEmpty());
    QCOMPARE(secret->text(), QStringLiteral("app-password")); // Retry retains user input.
    sync.shutdown();
    QVERIFY(notebooks.closeNotebook(id));
  }
  vxcore_context_destroy(context);
}

void TestNotebookSyncInfoDialog2::testWebDavTakeoverAndTlsCheckBoxStateAndValidationOrder() {
  VxCoreContextHandle context = nullptr;
  QCOMPARE(vxcore_context_create("{}", &context), VXCORE_OK);
  {
    ServiceLocator services;
    NotebookCoreService notebooks(context);
    services.registerService<NotebookCoreService>(&notebooks);
    SyncService sync(services);
    services.registerService<SyncService>(&sync);
    TempDirFixture temp;
    QVERIFY(temp.isValid());
    const auto root = temp.createDir("webdav-checkbox-state");
    const auto id = notebooks.createNotebook(
        root, QStringLiteral(R"({"name":"WebDAV State","syncBackend":"webdav"})"),
        NotebookType::Bundled);
    QVERIFY(!id.isEmpty());

    NotebookSyncInfoDialog2 dialog(services, id);
    dialog.show();
    auto *takeover = dialog.findChild<QCheckBox *>(QStringLiteral("takeoverRemoteCheckBox"));
    auto *ignoreTls = dialog.findChild<QCheckBox *>(QStringLiteral("ignoreTlsErrorsCheckBox"));
    auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
    auto *ok = dialog.findChild<QPushButton *>(QStringLiteral("okButton"));
    auto *reset = dialog.findChild<QPushButton *>(QStringLiteral("resetButton"));
    QVERIFY(takeover && ignoreTls && url && ok && reset);

    // Before setBootstrapMode(true), takeover is hidden even though saved backend is webdav.
    QVERIFY(!takeover->isVisible());
    QVERIFY(ignoreTls->isVisible());

    // Calling setBootstrapMode(true) after construction must reveal takeoverCheckBox.
    dialog.setBootstrapMode(true);
    QVERIFY(takeover->isVisible());
    QVERIFY(takeover->isEnabled());

    // Validation (including missing bootstrap credentials) must run BEFORE confirmation modals.
    url->setText(QStringLiteral("https://example.com/dav/notes/"));
    takeover->setChecked(true);
    ignoreTls->setChecked(true);
    bool sawModal = false;
    QTimer modalWatcher;
    connect(&modalWatcher, &QTimer::timeout, this, [&]() {
      if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
        sawModal = true;
        box->reject();
      }
    });
    modalWatcher.start(10);
    ok->click();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    modalWatcher.stop();
    QVERIFY2(!sawModal, "Invalid/incomplete bootstrap input must fail validation before modals");
    QVERIFY(dialog.isVisible());

    // Reset must restore ignoreTlsErrorsCheckBox and clear takeoverRemoteCheckBox.
    dialog.setBootstrapMode(false);
    QVERIFY(!takeover->isVisible());
    QVERIFY(!takeover->isChecked());
    ignoreTls->setChecked(true);
    QVERIFY(dialog.changesPending());
    reset->click();
    QVERIFY(!ignoreTls->isChecked());
    QVERIFY(!dialog.changesPending());

    // Raw notebooks must never expose takeover or ignoreTlsErrors even in bootstrap mode.
    const auto rawRoot = temp.createDir("raw-webdav-check");
    const auto rawId =
        notebooks.createNotebook(rawRoot, QStringLiteral(R"({"name":"Raw"})"), NotebookType::Raw);
    QVERIFY(!rawId.isEmpty());
    QTimer dismissRawError;
    connect(&dismissRawError, &QTimer::timeout, this, []() {
      if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
        if (auto *button = box->button(QMessageBox::Ok)) {
          button->click();
        }
      }
    });
    dismissRawError.start(10);
    NotebookSyncInfoDialog2 rawDialog(services, rawId);
    dismissRawError.stop();
    rawDialog.setBootstrapMode(true);
    rawDialog.setBackend(QStringLiteral("webdav"));
    rawDialog.show();
    auto *rawTakeover = rawDialog.findChild<QCheckBox *>(QStringLiteral("takeoverRemoteCheckBox"));
    auto *rawIgnoreTls =
        rawDialog.findChild<QCheckBox *>(QStringLiteral("ignoreTlsErrorsCheckBox"));
    QVERIFY(rawTakeover && rawIgnoreTls);
    QVERIFY(!rawTakeover->isVisible());
    QVERIFY(!rawIgnoreTls->isVisible());

    sync.shutdown();
    QVERIFY(notebooks.closeNotebook(id));
    QVERIFY(notebooks.closeNotebook(rawId));
  }
  vxcore_context_destroy(context);
}

} // namespace tests

QTEST_MAIN(tests::TestNotebookSyncInfoDialog2)
#include "test_notebooksyncinfodialog2.moc"
