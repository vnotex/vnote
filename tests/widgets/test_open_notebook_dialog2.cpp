// Tests for OpenNotebookDialog2 (T24 — Open Notebook two-mode dialog).
//
// Verifies the UI-level behavior of the dialog without exercising the actual
// clone path (T22's job). Specifically:
//   1. Default mode is Local Folder; remote-mode page is not the active stack
//      child.
//   2. Clicking the Remote URL radio swaps the stacked widget to the remote
//      page; local page is no longer current.
//   3. In remote mode, an invalid URL scheme (ssh://...) keeps the Open
//      button disabled.
//   4. A valid remote URL enables Open only for a destination that does not exist.
//
// This file also hosts the NewNoteDialog2 constructor-options coverage (macOS
// Services note capture) because it already owns a fully wired ServiceLocator +
// QApplication dialog harness, plus the platform-independent
// Application::dispatchCaptureText seam the native provider delegates to.
//
// Per ADR-9 patterns used in adjacent dialog tests (test_notebooksyncinfodialog2):
// the dialog is instantiated directly with a ServiceLocator wired to a real
// vxcore context (test mode). No actual notebook is opened in these subtests.

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTimer>
#include <QtTest>

#include <application.h>
#include <controllers/newnotebookcontroller.h>
#include <controllers/opennotebookcontroller.h>
#include <core/configmgr2.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/snippetcoreservice.h>
#include <core/services/syncerrorpresenter.h>
#include <core/services/templateservice.h>
#include <core/sessionconfig.h>
#include <core/widgetconfig.h>
#include <temp_dir_fixture.h>
#include <widgets/dialogs/newnotebookdialog2.h>
#include <widgets/dialogs/newnotedialog2.h>
#include <widgets/dialogs/notebooksyncinfodialog2.h>
#include <widgets/dialogs/notetemplateselector.h>
#include <widgets/dialogs/opennotebookdialog2.h>
#include <widgets/inlinebanner.h>
#include <widgets/lineeditwithsnippet.h>
#include <widgets/locationinputwithbrowsebutton.h>

#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

using namespace vnotex;

namespace tests {

class TestOpenNotebookDialog2 : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  // 1. Dialog opens, default mode is Local Folder, remote-mode page is NOT
  //    the active stack child.
  void testDefaultModeIsLocal();

  // 2. Click "Remote URL" radio -> stack swaps to remote page; local page is
  //    no longer current.
  void testSwitchToRemoteMode();

  // 3. Remote mode: paste invalid URL scheme (ssh://...) -> Open disabled.
  void testInvalidRemoteUrlSchemeKeepsOpenDisabled();

  // Existing destinations, including empty directories, must never be taken over.
  void testValidRemoteUrlEnablesOpenButton_data();
  void testValidRemoteUrlEnablesOpenButton();
  void testHttpUsernameEditableAfterCloneFailure();
  void testWebdavAnonymousAndAuthenticatedInputs();
  void testJianguoyunRequiresAuthenticatedManagedCollection();
  void testNewNotebookManagedSelectionRequiresConfiguration();
  void testNewNotebookSyncFailureShowsDetails();
  void testLocalModeSameTextTypedToLiteralRevalidates();

  // 5. The "Open V3 Notebook" secondary button exists, sits in ResetRole (so it
  //    sorts ahead of Open/Cancel on every platform layout), and closes the
  //    dialog with the OpenV3NotebookRequested result code.
  void testOpenV3NotebookButtonRequestsHandoff();

  // --- NewNoteDialog2 constructor options (macOS Services note capture) ---
  void testNewNoteDefaultOptionsKeepTemplate();
  void testNewNoteFitsLateRowSizes();
  void testNewNoteRespectsImmediateResize();
  void testExplicitFitAfterContentChanges();
  void testNewNoteLiteralOptionsShowEditableContent();
  void testNewNoteLiteralAcceptPersistsVerbatim();
  void testNewNoteLiteralClearedAcceptPersistsEmpty();

  // --- Per-file-type default template (WidgetConfig::newNoteDefaultTemplates) ---
  // Declared BEFORE the last-template subtest below because they rely on the
  // process-wide session cache still being empty for the types they use.
  void testNewNoteUsesConfiguredDefaultTemplateForFileType();
  void testNewNoteDefaultTemplateFollowsFileTypeChange();
  void testNewNoteMissingDefaultTemplateFallsBackToNone();
  void testNewNoteManualTemplateSurvivesFileTypeChange();
  void testNewNoteDefaultFollowsFileTypeDrivenByTheNameField();
  void testNewNoteSessionCacheOverridesConfiguredDefault();
  void testNewNoteRejectedAcceptDoesNotUpdateSessionCache();

  void testNewNoteLiteralDoesNotTouchLastTemplate();

  // --- Auto-generated default name avoids existing notes ---
  void testNewNoteDefaultNameAvoidsExistingNotes();
  void testNewNoteDefaultNameUnchangedWithoutConflict();
  void testNewNoteDefaultNameRecomputedOnFileTypeChange();
  void testNewNoteUserTypedNameIsNeverUniquified();

  // --- Application::dispatchCaptureText seam ---
  void testDispatchRejectsMissingAndWhitespaceOnly();
  void testDispatchAcceptsTextVerbatim();
  void testDispatchWithoutCallbackIsRefused();
  void testIgnoreTlsErrorsCheckBoxVisibleOnlyForWebDav();

private:
  // Build a ServiceLocator with a real NotebookCoreService bound to the shared
  // vxcore context. Each subtest is isolated because no actual notebooks are
  // created (the dialog only constructs the controller; remote mode does not
  // touch it, and local mode is not exercised through accept() here).
  void buildServices(ServiceLocator &services, NotebookCoreService *&svc);

  // Parent folder (notebook root) the NewNoteDialog2 subtests create into.
  NodeIdentifier newNoteParentId() const;

  // Raw on-disk bytes of a created note, so persistence is asserted rather than
  // the widget's own displayed text.
  QByteArray readNoteBytes(const NodeIdentifier &p_id) const;

  // Drive a constructed dialog to accept with the given note name.
  void acceptNewNoteDialog(NewNoteDialog2 &p_dialog, const QString &p_name);

  // Create a template file in the config templates folder; returns its name.
  QString seedTemplate(const QString &p_name, const QByteArray &p_body) const;

  // The dialog's FILE TYPE combo (the template selector owns one too).
  QComboBox *fileTypeComboOf(const NewNoteDialog2 &p_dialog) const;

  VxCoreContextHandle m_ctx = nullptr;

  // Fully wired service graph for the NewNoteDialog2 subtests. Owned here so a
  // dialog can actually be accepted (which needs config + notebook services).
  ServiceLocator m_newNoteServices;
  ConfigCoreService *m_configCore = nullptr;
  ConfigMgr2 *m_configMgr = nullptr;
  NotebookCoreService *m_newNoteNotebookSvc = nullptr;
  FileTypeCoreService *m_fileTypeSvc = nullptr;
  SnippetCoreService *m_snippetSvc = nullptr;
  TemplateService *m_templateSvc = nullptr;
  TempDirFixture m_newNoteTempDir;
  QString m_newNoteNotebookId;
};

void TestOpenNotebookDialog2::initTestCase() {
  // CRITICAL: enable test mode BEFORE any vxcore_context_create. Per
  // tests/AGENTS.md, this prevents tests from corrupting real user data.
  vxcore_set_test_mode(1);
  QCOMPARE(vxcore_context_create("{}", &m_ctx), VXCORE_OK);
  QVERIFY(m_ctx != nullptr);

  // Service graph for the NewNoteDialog2 subtests.
  QVERIFY(m_newNoteTempDir.isValid());

  m_configCore = new ConfigCoreService(m_ctx);
  m_configMgr = new ConfigMgr2(m_configCore);
  // Required so getWidgetConfig() works inside the dialog; skipping it crashes
  // that path (same rationale as test_node_explorer_reload_expansion).
  m_configMgr->init();

  m_newNoteNotebookSvc = new NotebookCoreService(m_ctx);
  m_fileTypeSvc = new FileTypeCoreService(m_ctx, QStringLiteral("en_US"));
  m_snippetSvc = new SnippetCoreService(m_ctx);
  m_templateSvc = new TemplateService(m_configMgr);

  m_newNoteServices.registerService<ConfigCoreService>(m_configCore);
  m_newNoteServices.registerService<ConfigMgr2>(m_configMgr);
  m_newNoteServices.registerService<NotebookCoreService>(m_newNoteNotebookSvc);
  m_newNoteServices.registerService<FileTypeCoreService>(m_fileTypeSvc);
  m_newNoteServices.registerService<SnippetCoreService>(m_snippetSvc);
  m_newNoteServices.registerService<TemplateService>(m_templateSvc);

  const QString root = m_newNoteTempDir.createDir("capture_nb");
  m_newNoteNotebookId =
      m_newNoteNotebookSvc->createNotebook(root, QStringLiteral("{}"), NotebookType::Bundled);
  QVERIFY(!m_newNoteNotebookId.isEmpty());
}

void TestOpenNotebookDialog2::cleanupTestCase() {
  delete m_templateSvc;
  m_templateSvc = nullptr;
  delete m_snippetSvc;
  m_snippetSvc = nullptr;
  delete m_fileTypeSvc;
  m_fileTypeSvc = nullptr;
  delete m_newNoteNotebookSvc;
  m_newNoteNotebookSvc = nullptr;
  delete m_configMgr;
  m_configMgr = nullptr;
  delete m_configCore;
  m_configCore = nullptr;

  if (m_ctx) {
    vxcore_context_destroy(m_ctx);
    m_ctx = nullptr;
  }
}

NodeIdentifier TestOpenNotebookDialog2::newNoteParentId() const {
  NodeIdentifier id;
  id.notebookId = m_newNoteNotebookId;
  id.relativePath = QString();
  return id;
}

QByteArray TestOpenNotebookDialog2::readNoteBytes(const NodeIdentifier &p_id) const {
  const QJsonObject cfg = m_newNoteNotebookSvc->getNotebookConfig(p_id.notebookId);
  const QString root = cfg.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
  QFile f(QDir(root).filePath(p_id.relativePath));
  if (!f.open(QIODevice::ReadOnly)) {
    return QByteArray();
  }
  const QByteArray content = f.readAll();
  f.close();
  return content;
}

void TestOpenNotebookDialog2::acceptNewNoteDialog(NewNoteDialog2 &p_dialog, const QString &p_name) {
  auto *nameEdit = p_dialog.findChild<LineEditWithSnippet *>();
  QVERIFY(nameEdit);
  nameEdit->setText(p_name);

  auto *box = p_dialog.getDialogButtonBox();
  QVERIFY(box);
  auto *okBtn = box->button(QDialogButtonBox::Ok);
  QVERIFY(okBtn);
  okBtn->click();
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(p_dialog.result(), static_cast<int>(QDialog::Accepted));
}

void TestOpenNotebookDialog2::buildServices(ServiceLocator &services, NotebookCoreService *&svc) {
  svc = new NotebookCoreService(m_ctx);
  services.registerService<NotebookCoreService>(svc);
}

QString TestOpenNotebookDialog2::seedTemplate(const QString &p_name,
                                              const QByteArray &p_body) const {
  if (!m_templateSvc->ensureTemplateFolder()) {
    return QString();
  }
  QFile f(QDir(m_templateSvc->getTemplateFolder()).filePath(p_name));
  if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return QString();
  }
  f.write(p_body);
  f.close();
  return p_name;
}

QComboBox *TestOpenNotebookDialog2::fileTypeComboOf(const NewNoteDialog2 &p_dialog) const {
  // By object name, per the dialogs test-discovery rule: the template selector
  // owns a QComboBox too, and child order is an implementation detail.
  return p_dialog.findChild<QComboBox *>(QStringLiteral("newNoteFileTypeCombo"));
}

// =============================================================================
// Subtest 1: Default mode is Local Folder.
// =============================================================================
void TestOpenNotebookDialog2::testDefaultModeIsLocal() {
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);

  OpenNotebookDialog2 dialog(services);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *localRadio = dialog.findChild<QRadioButton *>(QStringLiteral("localModeRadio"));
  auto *remoteRadio = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  auto *stack = dialog.findChild<QStackedWidget *>(QStringLiteral("modeStack"));
  QVERIFY2(localRadio, "Local Folder radio button must exist with object name 'localModeRadio'");
  QVERIFY2(remoteRadio, "Remote URL radio button must exist with object name 'remoteModeRadio'");
  QVERIFY2(stack, "Mode stack must exist with object name 'modeStack'");

  // Default selection.
  QVERIFY2(localRadio->isChecked(), "Local Folder radio should be checked by default");
  QVERIFY2(!remoteRadio->isChecked(), "Remote URL radio should NOT be checked by default");
  QCOMPARE(dialog.currentMode(), OpenNotebookDialog2::LocalMode);

  // Stack shows the local page (index 0). The remote-mode page widget exists
  // but is not the current page, so its children are not the user-facing UI.
  QCOMPARE(stack->currentIndex(), 0);

  auto *localRootInput = dialog.findChild<QObject *>(QStringLiteral("localRootInput"));
  QVERIFY2(localRootInput, "Local root input must exist with object name 'localRootInput'");

  // Remote-mode widgets exist (constructed at setup) but their stack page is
  // not current.
  auto *urlEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  QVERIFY2(urlEdit, "Remote URL line edit must exist with object name 'remoteUrlEdit'");
  QVERIFY2(stack->currentWidget() != urlEdit->parentWidget(),
           "Remote page must NOT be the current stack page in default mode");

  // Open button starts disabled (no input yet).
  auto *box = dialog.getDialogButtonBox();
  QVERIFY(box);
  auto *openBtn = box->button(QDialogButtonBox::Open);
  QVERIFY2(openBtn, "Open button must exist");
  QVERIFY2(!openBtn->isEnabled(), "Open button must be disabled before any input");

  delete svc;
}

// =============================================================================
// Subtest 2: Switch to Remote mode flips the active stack page.
// =============================================================================
void TestOpenNotebookDialog2::testSwitchToRemoteMode() {
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);

  OpenNotebookDialog2 dialog(services);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *remoteRadio = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  auto *stack = dialog.findChild<QStackedWidget *>(QStringLiteral("modeStack"));
  QVERIFY(remoteRadio);
  QVERIFY(stack);

  // Sanity: starts at index 0 (Local).
  QCOMPARE(stack->currentIndex(), 0);

  // Click Remote -> mode switches.
  remoteRadio->setChecked(true);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  QCOMPARE(stack->currentIndex(), 1);
  QCOMPARE(dialog.currentMode(), OpenNotebookDialog2::RemoteMode);

  auto *urlEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *patEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remotePatEdit"));
  auto *destInput =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("remoteDestInput"));
  QVERIFY2(urlEdit, "remoteUrlEdit must exist");
  QVERIFY2(patEdit, "remotePatEdit must exist");
  QVERIFY2(destInput, "remoteDestInput (LocationInputWithBrowseButton) must exist");

  // PAT must use password echo mode (the password-mask contract).
  QCOMPARE(patEdit->echoMode(), QLineEdit::Password);

  // Switching back to Local should restore index 0.
  auto *localRadio = dialog.findChild<QRadioButton *>(QStringLiteral("localModeRadio"));
  QVERIFY(localRadio);
  localRadio->setChecked(true);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(stack->currentIndex(), 0);
  QCOMPARE(dialog.currentMode(), OpenNotebookDialog2::LocalMode);

  delete svc;
}

// =============================================================================
// Subtest 3: Invalid URL scheme keeps Open disabled.
// =============================================================================
void TestOpenNotebookDialog2::testInvalidRemoteUrlSchemeKeepsOpenDisabled() {
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);

  OpenNotebookDialog2 dialog(services);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  // Switch to remote.
  auto *remoteRadio = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  QVERIFY(remoteRadio);
  remoteRadio->setChecked(true);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *urlEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  QVERIFY(urlEdit);

  auto *box = dialog.getDialogButtonBox();
  QVERIFY(box);
  auto *openBtn = box->button(QDialogButtonBox::Open);
  QVERIFY(openBtn);

  TempDirFixture directory;
  QVERIFY(directory.isValid());
  auto *destInput =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("remoteDestInput"));
  QVERIFY(destInput);
  destInput->setText(directory.filePath("notebook"));

  // SSH remains unsupported; Git settings accept HTTP, HTTPS and file URLs.
  urlEdit->setText(QStringLiteral("ssh://example.com/repo.git"));
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  QVERIFY2(!openBtn->isEnabled(),
           "Open button must stay disabled for an unsupported Git URL scheme");

  // Other invalid schemes that previously surfaced in user reports:
  urlEdit->setText(QStringLiteral("git://example.com/repo.git"));
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QVERIFY(!openBtn->isEnabled());

  delete svc;
}

// =============================================================================
// Subtest 4: Valid URL + valid destination enables Open.
//
// Destination ownership: only a new path is accepted.
//
// The user-typed/browse value lands in the LocationInputWithBrowseButton's
// internal QLineEdit; we drive it via setText() to bypass the modal QFileDialog
// (same observable state).
// =============================================================================
void TestOpenNotebookDialog2::testValidRemoteUrlEnablesOpenButton_data() {
  QTest::addColumn<QString>("scheme");
  QTest::newRow("http") << QStringLiteral("http");
  QTest::newRow("https") << QStringLiteral("https");
}

void TestOpenNotebookDialog2::testValidRemoteUrlEnablesOpenButton() {
  QFETCH(QString, scheme);
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);

  // Real parent directory the dialog can validate against.
  TempDirFixture parentTemp;
  QVERIFY(parentTemp.isValid());
  const QString parentDir = parentTemp.path();
  QVERIFY(QFileInfo::exists(parentDir));

  OpenNotebookDialog2 dialog(services);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  // Switch to remote.
  auto *remoteRadio = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  QVERIFY(remoteRadio);
  remoteRadio->setChecked(true);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *urlEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *destInput =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("remoteDestInput"));
  QVERIFY(urlEdit);
  QVERIFY(destInput);

  auto *box = dialog.getDialogButtonBox();
  QVERIFY(box);
  auto *openBtn = box->button(QDialogButtonBox::Open);
  QVERIFY(openBtn);

  urlEdit->setText(scheme + QStringLiteral("://github.com/vnotex/test-notebook.git"));
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  // Without a destination, Open must still be disabled.
  QVERIFY(!openBtn->isEnabled());

  // (a) Non-existing path with a writable parent: Open enabled.
  const QString nonExistingDest = QDir::cleanPath(parentDir + QStringLiteral("/test-notebook"));
  QVERIFY2(!QFileInfo::exists(nonExistingDest),
           "Test precondition: derived destination must not yet exist");
  destInput->setText(nonExistingDest);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QVERIFY2(openBtn->isEnabled(),
           "Open must be enabled for a supported URL and a nonexistent destination");

  if (scheme == QLatin1String("http")) {
    auto *usernameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"));
    auto *patEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remotePatEdit"));
    QVERIFY(usernameEdit && patEdit);
    QVERIFY(usernameEdit->isEnabled());
    patEdit->setText(QStringLiteral("test-token"));
    QTest::keyClicks(usernameEdit, "writer@mail.test");
    QCOMPARE(urlEdit->text(),
             QStringLiteral("http://writer%40mail.test@github.com/vnotex/test-notebook.git"));
    QVERIFY(!urlEdit->text().contains(patEdit->text()));
    QCOMPARE(patEdit->text(), QStringLiteral("test-token"));
    QCOMPARE(patEdit->echoMode(), QLineEdit::Password);
    QVERIFY(openBtn->isEnabled());
  }

  // (b) Existing EMPTY directory: refused just like the controller.
  const QString existingEmptyDest = QDir::cleanPath(parentDir + QStringLiteral("/empty-dest"));
  QVERIFY(QDir().mkpath(existingEmptyDest));
  QVERIFY(QFileInfo(existingEmptyDest).isDir());
  destInput->setText(existingEmptyDest);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QVERIFY2(!openBtn->isEnabled(), "Open must refuse an existing empty directory");

  // (c) Existing NON-EMPTY directory: disabled. Seed a sentinel file inside.
  const QString existingNonEmptyDest =
      QDir::cleanPath(parentDir + QStringLiteral("/nonempty-dest"));
  QVERIFY(QDir().mkpath(existingNonEmptyDest));
  {
    QFile sentinel(existingNonEmptyDest + QStringLiteral("/sentinel.txt"));
    QVERIFY(sentinel.open(QIODevice::WriteOnly));
    sentinel.write("x");
    sentinel.close();
  }
  destInput->setText(existingNonEmptyDest);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QVERIFY2(!openBtn->isEnabled(),
           "Open must be DISABLED when dest is an existing non-empty directory");

  delete svc;
}

void TestOpenNotebookDialog2::testHttpUsernameEditableAfterCloneFailure() {
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);
  const auto cleanup = qScopeGuard([&]() { delete svc; });
  TempDirFixture directory;
  QVERIFY(directory.isValid());
  OpenNotebookDialog2 dialog(services);
  auto *remoteRadio = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  auto *backend = dialog.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"));
  auto *urlEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *usernameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"));
  auto *patEdit = dialog.findChild<QLineEdit *>(QStringLiteral("remotePatEdit"));
  auto *destInput =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("remoteDestInput"));
  QVERIFY(remoteRadio && backend && urlEdit && usernameEdit && patEdit && destInput);
  remoteRadio->setChecked(true);
  backend->setCurrentIndex(backend->findData(QStringLiteral("git")));
  urlEdit->setText(QStringLiteral("http://writer@example.invalid/repo.git"));
  patEdit->setText(QStringLiteral("test-token"));
  destInput->setText(directory.filePath("notebook"));
  auto *openBtn = dialog.getDialogButtonBox()->button(QDialogButtonBox::Open);
  QVERIFY(openBtn);
  QSignalSpy accepted(&dialog, &QDialog::accepted);
  urlEdit->setEnabled(false);
  usernameEdit->setEnabled(false);
  patEdit->setEnabled(false);
  openBtn->setEnabled(false);

  CloneAndOpenResult failure;
  failure.success = false;
  failure.errorMessage = QStringLiteral("fixture clone failure");
  QVERIFY(QMetaObject::invokeMethod(&dialog, "onCloneFinished", Qt::DirectConnection,
                                    Q_ARG(CloneAndOpenResult, failure)));
  QVERIFY(urlEdit->isEnabled());
  QVERIFY(patEdit->isEnabled());
  QVERIFY(usernameEdit->isEnabled());
  QVERIFY(openBtn->isEnabled());
  usernameEdit->selectAll();
  QTest::keyClicks(usernameEdit, "writer2");
  QCOMPARE(urlEdit->text(), QStringLiteral("http://writer2@example.invalid/repo.git"));
  QCOMPARE(patEdit->text(), QStringLiteral("test-token"));
  QCOMPARE(patEdit->echoMode(), QLineEdit::Password);
  QVERIFY(openBtn->isEnabled());
  QCOMPARE(accepted.count(), 0);
}

void TestOpenNotebookDialog2::testJianguoyunRequiresAuthenticatedManagedCollection() {
  ServiceLocator services;
  NotebookCoreService notebooks(m_ctx);
  services.registerService<NotebookCoreService>(&notebooks);
  TempDirFixture temp;
  QVERIFY(temp.isValid());
  OpenNotebookDialog2 dialog(services);
  dialog.show();
  auto *backend = dialog.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"));
  auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *username = dialog.findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"));
  auto *secret = dialog.findChild<QLineEdit *>(QStringLiteral("remotePatEdit"));
  auto *destination =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("remoteDestInput"));
  auto *open = dialog.findChild<QPushButton *>(QStringLiteral("openButton"));
  auto *warning = dialog.findChild<InlineBanner *>(QStringLiteral("managedStorageHint"));
  QVERIFY(backend && url && username && secret && destination && open && warning);
  dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"))->setChecked(true);
  const auto index = backend->findData(QStringLiteral("jianguoyun"));
  QVERIFY(index >= 0);
  secret->setText(QStringLiteral("old-backend-secret"));
  backend->setCurrentIndex(index);
  QVERIFY(secret->text().isEmpty());
  QVERIFY(warning->isVisible());
  QCOMPARE(warning->getSeverity(), InlineBanner::Severity::Warning);
  QCOMPARE(secret->echoMode(), QLineEdit::Password);
  destination->setText(temp.filePath(QStringLiteral("managed-clone")));
  url->setText(QStringLiteral("https://dav.jianguoyun.com/dav/notebook/"));
  QVERIFY(!open->isEnabled());
  username->setText(QStringLiteral("account"));
  QVERIFY(!open->isEnabled());
  secret->setText(QStringLiteral(" app password "));
  QVERIFY(open->isEnabled());
  url->setText(QStringLiteral("https://dav.jianguoyun.com/dav/"));
  QVERIFY(!open->isEnabled());
  url->setText(QStringLiteral("http://dav.jianguoyun.com/dav/notebook/"));
  QVERIFY(!open->isEnabled());
  url->setText(QStringLiteral("https://example.com/dav/notebook/"));
  QVERIFY(!open->isEnabled());
  backend->setCurrentIndex(backend->findData(QStringLiteral("webdav")));
  QVERIFY(warning->isHidden());
  QVERIFY(secret->text().isEmpty());
  QVERIFY(username->text().isEmpty());
  QVERIFY(open->isEnabled()); // Strict WebDAV still permits anonymous download.
}

void TestOpenNotebookDialog2::testNewNotebookManagedSelectionRequiresConfiguration() {
  NewNotebookDialog2 dialog(m_newNoteServices);
  dialog.show();
  auto *method = dialog.findChild<QComboBox *>(QStringLiteral("syncMethodCombo"));
  auto *configure = dialog.findChild<QPushButton *>(QStringLiteral("configureSyncButton"));
  auto *ok = dialog.getDialogButtonBox()->button(QDialogButtonBox::Ok);
  QVERIFY(method && configure && ok);
  const int index = method->findData(QStringLiteral("jianguoyun"));
  QVERIFY(index >= 0);
  method->setCurrentIndex(index);
  QVERIFY(configure->isVisible());
  QVERIFY(!ok->isEnabled());
  bool configured = false;
  QTimer::singleShot(0, &dialog, [&]() {
    auto *form = qobject_cast<NotebookSyncInfoDialog2 *>(QApplication::activeModalWidget());
    if (!form)
      return;
    const auto closeOnFailure = qScopeGuard([form]() {
      if (form->isVisible())
        form->reject();
    });
    QCOMPARE(form->enteredSettings().m_backend, QStringLiteral("jianguoyun"));
    form->findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"))
        ->setText(QStringLiteral("https://dav.jianguoyun.com/dav/notebook/"));
    form->findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"))
        ->setText(QStringLiteral("account"));
    form->findChild<QLineEdit *>(QStringLiteral("patEdit"))
        ->setText(QStringLiteral("app-password"));
    form->findChild<QPushButton *>(QStringLiteral("okButton"))->click();
    configured = form->result() == QDialog::Accepted;
  });
  configure->click();
  QVERIFY(configured);
  QVERIFY(ok->isEnabled());
  method->setCurrentIndex(method->findData(QStringLiteral("webdav")));
  QVERIFY(!ok->isEnabled()); // Credentials cannot cross providers.
}

void TestOpenNotebookDialog2::testWebdavAnonymousAndAuthenticatedInputs() {
  ServiceLocator services;
  NotebookCoreService notebooks(m_ctx);
  services.registerService<NotebookCoreService>(&notebooks);
  TempDirFixture temp;
  QVERIFY(temp.isValid());
  OpenNotebookDialog2 dialog(services);
  dialog.show();
  auto *remote = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  auto *backend = dialog.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"));
  auto *url = dialog.findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
  auto *gitUsername = dialog.findChild<QLineEdit *>(QStringLiteral("gitUsernameEdit"));
  auto *username = dialog.findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"));
  auto *secret = dialog.findChild<QLineEdit *>(QStringLiteral("remotePatEdit"));
  auto *destination =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("remoteDestInput"));
  auto *open = dialog.findChild<QPushButton *>(QStringLiteral("openButton"));
  QVERIFY(remote && backend && url && gitUsername && username && secret && destination && open);
  remote->setChecked(true);
  secret->setText(QStringLiteral("git-token"));
  backend->setCurrentIndex(backend->findData(QStringLiteral("webdav")));
  QVERIFY(secret->text().isEmpty());
  QCOMPARE(secret->echoMode(), QLineEdit::Password);
  QVERIFY(gitUsername->isHidden());
  QVERIFY(username->isVisible());
  destination->setText(temp.filePath(QStringLiteral("download")));
  url->setText(QStringLiteral("https://example.com/dav/notebook/"));
  QVERIFY(open->isEnabled()); // Anonymous download is allowed, not anonymous enable.

  username->setText(QStringLiteral("writer"));
  QVERIFY(!open->isEnabled()); // No accidental partial credentials.
  secret->setText(QStringLiteral("  app password  "));
  QVERIFY(open->isEnabled());
  QCOMPARE(url->text(), QStringLiteral("https://example.com/dav/notebook/"));
  url->setText(QStringLiteral("http://example.com/dav/notebook/"));
  QVERIFY(open->isEnabled());
  url->setText(QStringLiteral("https://example.com/dav/notebook/?password=forbidden"));
  QVERIFY(!open->isEnabled());
  url->setText(QStringLiteral("https://example.com/dav/notebook/"));
  QVERIFY(open->isEnabled());
  username->clear();
  QVERIFY(!open->isEnabled()); // A password without an account is not anonymous.
  secret->clear();
  QVERIFY(open->isEnabled());

  backend->setCurrentIndex(backend->findData(QStringLiteral("git")));
  QVERIFY(username->isHidden());
  QVERIFY(gitUsername->isVisible());
  url->setText(QStringLiteral("file:///repo.git"));
  QVERIFY(open->isEnabled()); // Git local-file remotes retain their behavior.
}

// =============================================================================
// Subtest 5: "Open V3 Notebook" hands off to the caller.
//
// The dialog must NOT construct OpenVNote3NotebookDialog2 itself; it closes
// with the custom OpenV3NotebookRequested result code and lets
// NotebookExplorer2::importNotebook() open the legacy flow afterwards. The
// exec() return value is the actual integration contract, so it is asserted
// directly rather than result() on a never-shown dialog.
// =============================================================================
void TestOpenNotebookDialog2::testOpenV3NotebookButtonRequestsHandoff() {
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);

  OpenNotebookDialog2 dialog(services);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *btn = dialog.findChild<QPushButton *>(QStringLiteral("openV3NotebookButton"));
  QVERIFY2(btn, "The Open Notebook dialog must expose an 'openV3NotebookButton'");

  auto *box = dialog.getDialogButtonBox();
  QVERIFY(box);
  QCOMPARE(box->buttonRole(btn), QDialogButtonBox::ResetRole);

  QVERIFY(btn->isEnabled());
  QVERIFY2(!btn->autoDefault(), "The V3 button must not contend with Open for the Enter key");

  QSignalSpy spy(&dialog, &OpenNotebookDialog2::notebookOpened);

  QTimer::singleShot(0, btn, &QPushButton::click);
  QCOMPARE(dialog.exec(), static_cast<int>(OpenNotebookDialog2::OpenV3NotebookRequested));
  QVERIFY(!dialog.isVisible());
  QCOMPARE(spy.count(), 0); // the handoff path must NOT emit notebookOpened

  delete svc;
}

// =============================================================================
// NewNoteDialog2 constructor options.
//
// The macOS "Create Note in VNote" Service opens the ordinary New Note dialog
// in a literal-content mode. The mode is fixed at construction (there are no
// setters), so these subtests assert per-mode control existence and content
// handling. Persistence itself is the controller's job and is covered by
// tests/controllers/test_newnotecontroller.cpp.
// =============================================================================

// Default options must reproduce today's New Note dialog exactly: Template
// selector present, no Content field.
void TestOpenNotebookDialog2::testNewNoteDefaultOptionsKeepTemplate() {
  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  QVERIFY2(dialog.findChild<NoteTemplateSelector *>() != nullptr,
           "Default options must still show the template selector");
  QVERIFY2(dialog.findChild<QPlainTextEdit *>(QStringLiteral("newNoteContentEdit")) == nullptr,
           "Default options must NOT show a Content field");
}

void TestOpenNotebookDialog2::testNewNoteFitsLateRowSizes() {
  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  auto *area = dialog.findChild<QScrollArea *>();
  auto *type = fileTypeComboOf(dialog);
  auto *name = dialog.findChild<LineEditWithSnippet *>(QStringLiteral("newNoteNameEdit"));
  auto *selector = dialog.findChild<NoteTemplateSelector *>();
  QVERIFY(area && type && name && selector);

  // Simulate a desktop style increasing control heights after the first layout query.
  dialog.sizeHint();
  type->setMinimumHeight(type->sizeHint().height() + 32);
  name->setMinimumHeight(name->sizeHint().height() + 32);
  const auto available = dialog.screen()->availableGeometry();
  dialog.move(available.topLeft());
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  auto *bar = area->verticalScrollBar();
  QTRY_COMPARE(bar->maximum(), 0);
  QVERIFY(selector->isVisibleTo(area->viewport()));
  QVERIFY(dialog.frameGeometry().top() >= available.top());
  QVERIFY(dialog.frameGeometry().bottom() <= available.bottom());

  // Constraining the window must still allow reaching the last row and the buttons.
  dialog.resize(dialog.width(), dialog.height() - type->height());
  QTRY_VERIFY(bar->maximum() > 0);
  bar->setValue(bar->maximum());
  const auto center = selector->mapTo(area->viewport(), selector->rect().center());
  QVERIFY(area->viewport()->rect().contains(center));
  QVERIFY(dialog.rect().contains(dialog.getDialogButtonBox()->geometry()));
}

void TestOpenNotebookDialog2::testNewNoteRespectsImmediateResize() {
  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  auto *area = dialog.findChild<QScrollArea *>();
  auto *type = fileTypeComboOf(dialog);
  QVERIFY(area && type);
  type->setMinimumHeight(type->sizeHint().height() + 64);
  dialog.show();
  dialog.resize(dialog.width(), dialog.minimumSizeHint().height());
  const int requestedHeight = dialog.height();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  // Allow the pending scrollbar adjustment to run before checking the user's size.
  QTest::qWait(300);
  QCOMPARE(dialog.height(), requestedHeight);
  QVERIFY(area->verticalScrollBar()->maximum() > 0);
}

void TestOpenNotebookDialog2::testExplicitFitAfterContentChanges() {
  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  auto *area = dialog.findChild<QScrollArea *>();
  auto *type = fileTypeComboOf(dialog);
  QVERIFY(area && type);
  dialog.resize(dialog.sizeHint());
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  // Dynamic forms such as Open V3 Notebook request a new fit each time metadata expands.
  for (int i = 0; i < 2; ++i) {
    type->setMinimumHeight(type->height() + 48);
    QTRY_VERIFY(area->verticalScrollBar()->maximum() > 0);
    dialog.resizeToHideScrollBarLater(true, false);
    QTRY_COMPARE(area->verticalScrollBar()->maximum(), 0);
  }
}

// Capture options must expose an editable, named Content field seeded verbatim
// (no trimming) and must NOT construct the template selector.
void TestOpenNotebookDialog2::testNewNoteLiteralOptionsShowEditableContent() {
  // Leading/trailing whitespace, a tab, and snippet markers that the template
  // path would otherwise consume.
  const QString captured = QStringLiteral("  lead\tkeep %note% @@ $$ trail  ");

  NewNoteDialog2::Options options;
  options.m_bodyMode = NewNoteDialog2::BodyMode::LiteralContent;
  options.m_initialContent = captured;

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId(), options);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *contentEdit = dialog.findChild<QPlainTextEdit *>(QStringLiteral("newNoteContentEdit"));
  QVERIFY2(contentEdit, "Content field must exist with object name 'newNoteContentEdit'");
  QVERIFY2(contentEdit->isEnabled(), "Content field must be enabled");
  QVERIFY2(!contentEdit->isReadOnly(), "Content field must be editable");
  QCOMPARE(contentEdit->toPlainText(), captured);

  QVERIFY2(dialog.findChild<NoteTemplateSelector *>() == nullptr,
           "Capture options must NOT construct the template selector");
}

// End-to-end through the REAL dialog -> NewNoteInput -> NewNoteController ->
// file path. Asserts the persisted bytes, not the widget's displayed text, so
// an accidental trim / template-mode forwarding / snippet expansion would fail
// here.
//
// Exactly one mutation is permitted: CRLF and lone CR collapse to LF. In
// particular U+00A0 must survive, which QPlainTextEdit::toPlainText() would
// silently rewrite to a plain space.
void TestOpenNotebookDialog2::testNewNoteLiteralAcceptPersistsVerbatim() {
  const QString captured =
      QStringLiteral("  a\r\nb\rc\n\u00A0nbsp\t%note% @@ $$ \U0001F4DD tail  ");
  const QString expected = QStringLiteral("  a\nb\nc\n\u00A0nbsp\t%note% @@ $$ \U0001F4DD tail  ");

  NewNoteDialog2::Options options;
  options.m_bodyMode = NewNoteDialog2::BodyMode::LiteralContent;
  options.m_initialContent = captured;

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId(), options);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  acceptNewNoteDialog(dialog, QStringLiteral("capture_verbatim.md"));

  const NodeIdentifier newId = dialog.getNewNodeId();
  QVERIFY(newId.isValid());
  QCOMPARE(readNoteBytes(newId), expected.toUtf8());

  // Caret lands at the end of the captured content (UTF-16 units).
  QCOMPARE(dialog.getNewCursorOffset(), expected.size());
}

// The user may clear the captured text entirely; the accepted note is then
// empty with an offset of zero (NOT the template path's -1 "no content"
// sentinel, and NOT the original content).
void TestOpenNotebookDialog2::testNewNoteLiteralClearedAcceptPersistsEmpty() {
  NewNoteDialog2::Options options;
  options.m_bodyMode = NewNoteDialog2::BodyMode::LiteralContent;
  options.m_initialContent = QStringLiteral("discard me");

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId(), options);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *contentEdit = dialog.findChild<QPlainTextEdit *>(QStringLiteral("newNoteContentEdit"));
  QVERIFY(contentEdit);
  contentEdit->clear();

  acceptNewNoteDialog(dialog, QStringLiteral("capture_cleared.md"));

  const NodeIdentifier newId = dialog.getNewNodeId();
  QVERIFY(newId.isValid());
  QCOMPARE(readNoteBytes(newId), QByteArray());
  QCOMPARE(dialog.getNewCursorOffset(), 0);
}

// =============================================================================
// Per-file-type default template.
//
// WidgetConfig::newNoteDefaultTemplates maps a file type name to a template
// file name (VNote ships {"Markdown": "title.md"}). The dialog uses it whenever
// the process-wide session cache has nothing for the current type. These
// subtests run BEFORE testNewNoteLiteralDoesNotTouchLastTemplate precisely
// because that cache is static and never reset within a run.
// =============================================================================

void TestOpenNotebookDialog2::testNewNoteUsesConfiguredDefaultTemplateForFileType() {
  const QString mdTemplate = seedTemplate(QStringLiteral("default_probe.md"), "md default");
  QVERIFY(!mdTemplate.isEmpty());
  m_configMgr->getWidgetConfig().setNewNoteDefaultTemplate(QStringLiteral("Markdown"), mdTemplate);

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *selector = dialog.findChild<NoteTemplateSelector *>();
  QVERIFY(selector);
  QCOMPARE(selector->getCurrentTemplate(), mdTemplate);
  // The body must be loaded too, not just the combo text.
  QCOMPARE(selector->getTemplateContent(), QStringLiteral("md default"));
}

// Switching the file type re-resolves the default: a type with its own mapping
// gets that template, and a type with none falls back to "None".
void TestOpenNotebookDialog2::testNewNoteDefaultTemplateFollowsFileTypeChange() {
  const QString mdTemplate = seedTemplate(QStringLiteral("default_probe.md"), "md default");
  const QString txtTemplate = seedTemplate(QStringLiteral("default_probe.txt"), "txt default");
  QVERIFY(!mdTemplate.isEmpty());
  QVERIFY(!txtTemplate.isEmpty());

  auto &widgetConfig = m_configMgr->getWidgetConfig();
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Markdown"), mdTemplate);
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Text"), txtTemplate);

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *selector = dialog.findChild<NoteTemplateSelector *>();
  QVERIFY(selector);
  QCOMPARE(selector->getCurrentTemplate(), mdTemplate);

  auto *typeCombo = fileTypeComboOf(dialog);
  QVERIFY(typeCombo);

  const int textIdx = typeCombo->findData(QStringLiteral("Text"));
  QVERIFY(textIdx >= 0);
  typeCombo->setCurrentIndex(textIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(selector->getCurrentTemplate(), txtTemplate);

  // A type with no mapping at all resolves to "None".
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Text"), QString());
  const int mdIdx = typeCombo->findData(QStringLiteral("Markdown"));
  QVERIFY(mdIdx >= 0);
  typeCombo->setCurrentIndex(mdIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(selector->getCurrentTemplate(), mdTemplate);

  typeCombo->setCurrentIndex(textIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(selector->getCurrentTemplate(), QString());
}

// A default naming a template the user has since deleted must degrade to
// "None" rather than leaving the combo on a stale entry.
void TestOpenNotebookDialog2::testNewNoteMissingDefaultTemplateFallsBackToNone() {
  m_configMgr->getWidgetConfig().setNewNoteDefaultTemplate(QStringLiteral("Markdown"),
                                                           QStringLiteral("gone_forever.md"));

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *selector = dialog.findChild<NoteTemplateSelector *>();
  QVERIFY(selector);
  QCOMPARE(selector->getCurrentTemplate(), QString());
}

// Once the user picks a template by hand, a later file-type change must NOT
// overwrite it with that type's default. Applying a default programmatically
// must not itself count as a manual pick.
void TestOpenNotebookDialog2::testNewNoteManualTemplateSurvivesFileTypeChange() {
  const QString mdTemplate = seedTemplate(QStringLiteral("default_probe.md"), "md default");
  const QString txtTemplate = seedTemplate(QStringLiteral("default_probe.txt"), "txt default");
  const QString manual = seedTemplate(QStringLiteral("manual_probe.md"), "manual body");
  QVERIFY(!mdTemplate.isEmpty());
  QVERIFY(!txtTemplate.isEmpty());
  QVERIFY(!manual.isEmpty());

  auto &widgetConfig = m_configMgr->getWidgetConfig();
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Markdown"), mdTemplate);
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Text"), txtTemplate);

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *selector = dialog.findChild<NoteTemplateSelector *>();
  QVERIFY(selector);
  // Programmatically applied default: still not a manual choice.
  QCOMPARE(selector->getCurrentTemplate(), mdTemplate);

  auto *typeCombo = fileTypeComboOf(dialog);
  QVERIFY(typeCombo);
  const int textIdx = typeCombo->findData(QStringLiteral("Text"));
  const int mdIdx = typeCombo->findData(QStringLiteral("Markdown"));
  QVERIFY(textIdx >= 0);
  QVERIFY(mdIdx >= 0);

  // Still tracking the type at this point.
  typeCombo->setCurrentIndex(textIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(selector->getCurrentTemplate(), txtTemplate);

  // Now the user chooses one explicitly: it must stick across type changes.
  QVERIFY(selector->setCurrentTemplate(manual));
  typeCombo->setCurrentIndex(mdIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(selector->getCurrentTemplate(), manual);

  typeCombo->setCurrentIndex(textIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  QCOMPARE(selector->getCurrentTemplate(), manual);
}

// The file type also changes implicitly when the user types a suffix in the
// Name field. That path mutes the name<->type sync, but the template default
// must still follow the new type.
void TestOpenNotebookDialog2::testNewNoteDefaultFollowsFileTypeDrivenByTheNameField() {
  const QString mdTemplate = seedTemplate(QStringLiteral("default_probe.md"), "md default");
  const QString txtTemplate = seedTemplate(QStringLiteral("default_probe.txt"), "txt default");
  QVERIFY(!mdTemplate.isEmpty());
  QVERIFY(!txtTemplate.isEmpty());

  auto &widgetConfig = m_configMgr->getWidgetConfig();
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Markdown"), mdTemplate);
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Text"), txtTemplate);

  NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  auto *selector = dialog.findChild<NoteTemplateSelector *>();
  auto *nameEdit = dialog.findChild<LineEditWithSnippet *>();
  auto *typeCombo = fileTypeComboOf(dialog);
  QVERIFY(selector);
  QVERIFY(nameEdit);
  QVERIFY(typeCombo);
  QCOMPARE(selector->getCurrentTemplate(), mdTemplate);

  // textEdited is what the dialog listens to; setText() alone would not fire it.
  nameEdit->setText(QStringLiteral("typed.txt"));
  emit nameEdit->textEdited(nameEdit->text());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  QCOMPARE(typeCombo->currentData().toString(), QStringLiteral("Text"));
  QCOMPARE(selector->getCurrentTemplate(), txtTemplate);
  // The name the user typed must survive the type sync (no suffix rewrite).
  QCOMPARE(nameEdit->text(), QStringLiteral("typed.txt"));
}

// Once a template has been used for a file type in this run, that choice wins
// over the configured default -- including an explicit "None".
void TestOpenNotebookDialog2::testNewNoteSessionCacheOverridesConfiguredDefault() {
  const QString mdTemplate = seedTemplate(QStringLiteral("default_probe.md"), "md default");
  const QString sessionTemplate = seedTemplate(QStringLiteral("session_probe.md"), "session body");
  QVERIFY(!mdTemplate.isEmpty());
  QVERIFY(!sessionTemplate.isEmpty());
  m_configMgr->getWidgetConfig().setNewNoteDefaultTemplate(QStringLiteral("Markdown"), mdTemplate);

  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QVERIFY(selector->setCurrentTemplate(sessionTemplate));
    acceptNewNoteDialog(dialog, QStringLiteral("session_cache_a.md"));
  }

  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QCOMPARE(selector->getCurrentTemplate(), sessionTemplate);

    // An explicit "None" is a real choice and must survive too.
    QVERIFY(selector->setCurrentTemplate(QString()));
    acceptNewNoteDialog(dialog, QStringLiteral("session_cache_b.md"));
  }

  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QCOMPARE(selector->getCurrentTemplate(), QString());
  }
}

// The cache records the last template that actually produced a note. An
// attempt rejected by validation must leave it alone, otherwise abandoning a
// dialog would silently redefine the next one's starting point.
void TestOpenNotebookDialog2::testNewNoteRejectedAcceptDoesNotUpdateSessionCache() {
  const QString mdTemplate = seedTemplate(QStringLiteral("default_probe.md"), "md default");
  const QString rejected = seedTemplate(QStringLiteral("rejected_probe.md"), "rejected body");
  QVERIFY(!mdTemplate.isEmpty());
  QVERIFY(!rejected.isEmpty());

  auto &widgetConfig = m_configMgr->getWidgetConfig();
  widgetConfig.setNewNoteDefaultTemplate(QStringLiteral("Markdown"), mdTemplate);
  // Start from a clean slate for this file type: the previous subtest cached an
  // explicit "None", and this one is about the WRITE, not the read.
  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QVERIFY(selector->setCurrentTemplate(mdTemplate));
    acceptNewNoteDialog(dialog, QStringLiteral("cache_baseline.md"));
  }

  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    auto *nameEdit = dialog.findChild<LineEditWithSnippet *>();
    QVERIFY(selector);
    QVERIFY(nameEdit);
    QVERIFY(selector->setCurrentTemplate(rejected));

    // An empty name is rejected by the controller's validation.
    nameEdit->setText(QString());
    auto *box = dialog.getDialogButtonBox();
    QVERIFY(box);
    box->button(QDialogButtonBox::Ok)->click();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QVERIFY2(dialog.result() != static_cast<int>(QDialog::Accepted),
             "an empty name must not be accepted");
  }

  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QCOMPARE(selector->getCurrentTemplate(), mdTemplate);
  }
}

// A capture dialog must neither READ nor OVERWRITE the shared static
// last-template state that ordinary New Note dialogs restore and save.
void TestOpenNotebookDialog2::testNewNoteLiteralDoesNotTouchLastTemplate() {
  // Seed one template so the selector has something to remember.
  QVERIFY(m_templateSvc->ensureTemplateFolder());
  const QString templateName = QStringLiteral("capture_probe.md");
  {
    QFile f(QDir(m_templateSvc->getTemplateFolder()).filePath(templateName));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("template body");
    f.close();
  }

  // (a) Ordinary dialog selects the template and is accepted -> remembered.
  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QVERIFY2(selector->setCurrentTemplate(templateName), "Seeded template must be selectable");
    acceptNewNoteDialog(dialog, QStringLiteral("last_tpl_a.md"));
  }

  // (b) A capture dialog runs in between and is accepted.
  {
    NewNoteDialog2::Options options;
    options.m_bodyMode = NewNoteDialog2::BodyMode::LiteralContent;
    options.m_initialContent = QStringLiteral("captured body");

    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId(), options);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    acceptNewNoteDialog(dialog, QStringLiteral("last_tpl_b.md"));
  }

  // (c) The next ordinary dialog must still restore the template from (a).
  {
    NewNoteDialog2 dialog(m_newNoteServices, newNoteParentId());
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *selector = dialog.findChild<NoteTemplateSelector *>();
    QVERIFY(selector);
    QCOMPARE(selector->getCurrentTemplate(), templateName);
  }
}

// =============================================================================
// The auto-generated default name must not conflict with an existing node.
//
// Each case creates its own folder so the shared notebook root (which earlier
// subtests populate) cannot influence the probe.
// =============================================================================

void TestOpenNotebookDialog2::testNewNoteDefaultNameAvoidsExistingNotes() {
  m_configMgr->getWidgetConfig().setNewNoteDefaultFileTypeName(QStringLiteral("Markdown"));

  // createFolderPath keys off the RELATIVE path, which is also what the dialog's
  // NodeIdentifier carries; createFolder would hand back an opaque folder id.
  const QString folder = QStringLiteral("avail_conflict");
  QVERIFY(!m_newNoteNotebookSvc->createFolderPath(m_newNoteNotebookId, folder).isEmpty());
  QVERIFY(!m_newNoteNotebookSvc->createFile(m_newNoteNotebookId, folder, QStringLiteral("note.md"))
               .isEmpty());

  NodeIdentifier parentId;
  parentId.notebookId = m_newNoteNotebookId;
  parentId.relativePath = folder;

  {
    NewNoteDialog2 dialog(m_newNoteServices, parentId);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("newNoteNameEdit"));
    QVERIFY(nameEdit);
    QCOMPARE(nameEdit->text(), QStringLiteral("note_1.md"));
    // The whole base name stays selected, so the first keystroke replaces it.
    QCOMPARE(nameEdit->selectedText(), QStringLiteral("note_1"));
  }

  QVERIFY(
      !m_newNoteNotebookSvc->createFile(m_newNoteNotebookId, folder, QStringLiteral("note_1.md"))
           .isEmpty());

  {
    NewNoteDialog2 dialog(m_newNoteServices, parentId);
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("newNoteNameEdit"));
    QVERIFY(nameEdit);
    QCOMPARE(nameEdit->text(), QStringLiteral("note_2.md"));
  }
}

void TestOpenNotebookDialog2::testNewNoteDefaultNameUnchangedWithoutConflict() {
  m_configMgr->getWidgetConfig().setNewNoteDefaultFileTypeName(QStringLiteral("Markdown"));

  const QString folder = QStringLiteral("avail_free");
  QVERIFY(!m_newNoteNotebookSvc->createFolderPath(m_newNoteNotebookId, folder).isEmpty());

  NodeIdentifier parentId;
  parentId.notebookId = m_newNoteNotebookId;
  parentId.relativePath = folder;

  NewNoteDialog2 dialog(m_newNoteServices, parentId);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("newNoteNameEdit"));
  QVERIFY(nameEdit);
  QCOMPARE(nameEdit->text(), QStringLiteral("note.md"));
}

void TestOpenNotebookDialog2::testNewNoteDefaultNameRecomputedOnFileTypeChange() {
  m_configMgr->getWidgetConfig().setNewNoteDefaultFileTypeName(QStringLiteral("Markdown"));

  const QString folder = QStringLiteral("avail_type");
  QVERIFY(!m_newNoteNotebookSvc->createFolderPath(m_newNoteNotebookId, folder).isEmpty());
  QVERIFY(!m_newNoteNotebookSvc->createFile(m_newNoteNotebookId, folder, QStringLiteral("note.txt"))
               .isEmpty());

  NodeIdentifier parentId;
  parentId.notebookId = m_newNoteNotebookId;
  parentId.relativePath = folder;

  NewNoteDialog2 dialog(m_newNoteServices, parentId);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("newNoteNameEdit"));
  auto *typeCombo = fileTypeComboOf(dialog);
  QVERIFY(nameEdit);
  QVERIFY(typeCombo);
  // .md is free in this folder.
  QCOMPARE(nameEdit->text(), QStringLiteral("note.md"));

  const int textIdx = typeCombo->findData(QStringLiteral("Text"));
  QVERIFY(textIdx >= 0);
  typeCombo->setCurrentIndex(textIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  // note.txt is taken, so the untouched default is recomputed against .txt.
  QCOMPARE(nameEdit->text(), QStringLiteral("note_1.txt"));
}

void TestOpenNotebookDialog2::testNewNoteUserTypedNameIsNeverUniquified() {
  m_configMgr->getWidgetConfig().setNewNoteDefaultFileTypeName(QStringLiteral("Markdown"));

  const QString folder = QStringLiteral("avail_typed");
  QVERIFY(!m_newNoteNotebookSvc->createFolderPath(m_newNoteNotebookId, folder).isEmpty());
  QVERIFY(!m_newNoteNotebookSvc->createFile(m_newNoteNotebookId, folder, QStringLiteral("foo.txt"))
               .isEmpty());

  NodeIdentifier parentId;
  parentId.notebookId = m_newNoteNotebookId;
  parentId.relativePath = folder;

  NewNoteDialog2 dialog(m_newNoteServices, parentId);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
  auto *nameEdit = dialog.findChild<QLineEdit *>(QStringLiteral("newNoteNameEdit"));
  auto *typeCombo = fileTypeComboOf(dialog);
  QVERIFY(nameEdit);
  QVERIFY(typeCombo);

  // textEdited is what marks the name as user-owned; setText() alone does not.
  nameEdit->setText(QStringLiteral("foo"));
  emit nameEdit->textEdited(nameEdit->text());
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  const int textIdx = typeCombo->findData(QStringLiteral("Text"));
  QVERIFY(textIdx >= 0);
  typeCombo->setCurrentIndex(textIdx);
  QCoreApplication::processEvents(QEventLoop::AllEvents, 50);

  // foo.txt already exists, but the user's base name must survive verbatim.
  QCOMPARE(nameEdit->text(), QStringLiteral("foo.txt"));
}

void TestOpenNotebookDialog2::testNewNotebookSyncFailureShowsDetails() {
  auto &session = m_configMgr->getSessionConfig();
  const QString oldRoot = session.getNewNotebookDefaultRootFolderPath();
  QStringList existingIds;
  for (const auto &value : m_newNoteNotebookSvc->listNotebooks()) {
    existingIds.append(value.toObject().value(QLatin1String(vxcore::kJsonKeyId)).toString());
  }
  const auto cleanup = qScopeGuard([&]() {
    session.setNewNotebookDefaultRootFolderPath(oldRoot);
    // Missing SyncService fails before bootstrap owns rollback.
    for (const auto &value : m_newNoteNotebookSvc->listNotebooks()) {
      const QString id = value.toObject().value(QLatin1String(vxcore::kJsonKeyId)).toString();
      if (!existingIds.contains(id)) {
        m_newNoteNotebookSvc->closeNotebook(id);
      }
    }
  });

  NewNotebookDialog2 dialog(m_newNoteServices);
  dialog.show();
  auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("notebookNameEdit"));
  auto *root = dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("rootFolderInput"));
  auto *backend = dialog.findChild<QComboBox *>(QStringLiteral("syncMethodCombo"));
  auto *configure = dialog.findChild<QPushButton *>(QStringLiteral("configureSyncButton"));
  auto *controller = dialog.findChild<NewNotebookController *>();
  auto *buttons = dialog.findChild<QDialogButtonBox *>();
  QVERIFY(name && root && backend && configure && controller && buttons);
  name->setText(QStringLiteral("WebDAV diagnostic"));
  root->setText(m_newNoteTempDir.filePath(QStringLiteral("webdav_diagnostic")));
  backend->setCurrentIndex(backend->findData(QStringLiteral("webdav")));

  QTimer timeout;
  timeout.setSingleShot(true);
  connect(&timeout, &QTimer::timeout, &dialog, [&]() {
    if (auto *settings = dialog.findChild<NotebookSyncInfoDialog2 *>()) {
      settings->reject();
    }
  });
  timeout.start(5000);
  QTimer::singleShot(0, &dialog, [&]() {
    auto *settings = dialog.findChild<NotebookSyncInfoDialog2 *>();
    QVERIFY(settings);
    auto *url = settings->findChild<QLineEdit *>(QStringLiteral("remoteUrlEdit"));
    auto *username = settings->findChild<QLineEdit *>(QStringLiteral("webdavUsernameEdit"));
    auto *secret = settings->findChild<QLineEdit *>(QStringLiteral("patEdit"));
    auto *ok = settings->findChild<QPushButton *>(QStringLiteral("okButton"));
    QVERIFY(url && username && secret && ok);
    url->setText(QStringLiteral("https://example.test/dav/notebook/"));
    username->setText(QStringLiteral("writer"));
    secret->setText(QStringLiteral("test-password"));
    ok->click();
  });
  configure->click();
  timeout.stop();
  auto *ok = buttons->button(QDialogButtonBox::Ok);
  QVERIFY(ok && ok->isEnabled());

  // No SyncService is registered: exercise an actual bootstrap failure without
  // a network or native keychain dependency, then inspect what the user sees.
  QSignalSpy failed(controller, &NewNotebookController::bootstrapFailed);
  QSignalSpy finished(&dialog, &QDialog::finished);
  ok->click();
  QCOMPARE(failed.count(), 1);
  const QString diagnostic = failed.first().at(1).toString();
  const QString summary = SyncErrorPresenter::present(SyncErrorPresenter::Context::CredentialWrite,
                                                      VXCORE_ERR_UNKNOWN, QString())
                              .primary;
  QVERIFY(!diagnostic.isEmpty());
  QPlainTextEdit *information = nullptr;
  for (auto *edit : dialog.findChildren<QPlainTextEdit *>()) {
    if (edit->isReadOnly() && edit->isVisible()) {
      information = edit;
      break;
    }
  }
  QVERIFY(information);
  QVERIFY2(information->toPlainText().contains(diagnostic), qPrintable(information->toPlainText()));
  QVERIFY(information->toPlainText().contains(summary));
  QVERIFY(!information->toPlainText().contains(QStringLiteral("test-password")));
  QCOMPARE(finished.count(), 0);
  QVERIFY(dialog.isVisible());
  QVERIFY(dialog.getNewNotebookId().isEmpty());
}

// =============================================================================
// Application::dispatchCaptureText
//
// The native Objective-C provider does the AppKit pasteboard read and then
// delegates every decision here, so this seam IS the Service contract.
// =============================================================================

void TestOpenNotebookDialog2::testDispatchRejectsMissingAndWhitespaceOnly() {
  const QStringList rejected = {QString(),                   // no pasteboard string at all
                                QString::fromLatin1(""),     // empty
                                QStringLiteral("   "),       // spaces
                                QStringLiteral("\t\n \r\n"), // whitespace mix
                                QStringLiteral("\n")};

  for (const QString &input : rejected) {
    int calls = 0;
    QString error = QStringLiteral("pre-existing");
    const bool accepted =
        Application::dispatchCaptureText(input, error, [&calls](const QString &) { ++calls; });

    QVERIFY2(!accepted, "whitespace-only or missing input must be rejected");
    QVERIFY2(!error.isEmpty(), "a rejection must report a non-empty error");
    QCOMPARE(calls, 0);
  }
}

void TestOpenNotebookDialog2::testDispatchAcceptsTextVerbatim() {
  // Surrounding whitespace and Unicode must survive untouched: validation may
  // inspect trimmed(), but it must never trim what it forwards.
  const QString captured = QStringLiteral("  \u4E2D\u6587 \U0001F4DD tail\t");

  int calls = 0;
  QString seen;
  QString error = QStringLiteral("pre-existing");

  const bool accepted =
      Application::dispatchCaptureText(captured, error, [&](const QString &p_text) {
        ++calls;
        seen = p_text;
      });

  QVERIFY(accepted);
  QVERIFY2(error.isEmpty(), "an accepted request must clear the error");
  QCOMPARE(calls, 1);
  QCOMPARE(seen, captured);
}

// A true return must mean the request was actually dispatched, so an absent
// callback is reported as a failure rather than a silent success.
void TestOpenNotebookDialog2::testDispatchWithoutCallbackIsRefused() {
  QString error;
  const bool accepted =
      Application::dispatchCaptureText(QStringLiteral("some text"), error, nullptr);

  QVERIFY(!accepted);
  QVERIFY(!error.isEmpty());
}

void TestOpenNotebookDialog2::testIgnoreTlsErrorsCheckBoxVisibleOnlyForWebDav() {
  ServiceLocator services;
  NotebookCoreService *svc = nullptr;
  buildServices(services, svc);
  const auto cleanup = qScopeGuard([&]() { delete svc; });
  OpenNotebookDialog2 dialog(services);
  dialog.show();
  auto *remoteRadio = dialog.findChild<QRadioButton *>(QStringLiteral("remoteModeRadio"));
  auto *backend = dialog.findChild<QComboBox *>(QStringLiteral("syncBackendCombo"));
  auto *ignoreTls = dialog.findChild<QCheckBox *>(QStringLiteral("ignoreTlsErrorsCheckBox"));
  QVERIFY(remoteRadio && backend && ignoreTls);
  remoteRadio->setChecked(true);

  backend->setCurrentIndex(backend->findData(QStringLiteral("git")));
  QVERIFY(!ignoreTls->isVisible());
  QVERIFY(!ignoreTls->isChecked());

  backend->setCurrentIndex(backend->findData(QStringLiteral("webdav")));
  QVERIFY(ignoreTls->isVisible());
  QVERIFY(ignoreTls->isEnabled());
  ignoreTls->setChecked(true);
  QVERIFY(ignoreTls->isChecked());

  backend->setCurrentIndex(backend->findData(QStringLiteral("jianguoyun")));
  QVERIFY(!ignoreTls->isVisible());
  QVERIFY(!ignoreTls->isChecked());
}

void TestOpenNotebookDialog2::testLocalModeSameTextTypedToLiteralRevalidates() {
  ServiceLocator services;
  NotebookCoreService notebooks(m_ctx);
  services.registerService<NotebookCoreService>(&notebooks);

  TempDirFixture temp;
  QVERIFY(temp.isValid());
  const QString literalRoot = temp.filePath(QStringLiteral("nb_$UNSET_DIALOG_TOKEN"));
  const QString nbId = notebooks.createNotebook(
      literalRoot, QStringLiteral(R"({"name":"Literal Dialog NB","version":"1"})"),
      NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());
  notebooks.closeNotebook(nbId);

  qunsetenv("UNSET_DIALOG_TOKEN");
  auto envGuard = qScopeGuard([]() { qunsetenv("UNSET_DIALOG_TOKEN"); });

  OpenNotebookDialog2 dialog(services);
  dialog.show();
  auto *localInput =
      dialog.findChild<LocationInputWithBrowseButton *>(QStringLiteral("localRootInput"));
  auto *openBtn = dialog.findChild<QPushButton *>(QStringLiteral("openButton"));
  QVERIFY(localInput && openBtn);

  // Typed (non-literal) path with unset $UNSET_DIALOG_TOKEN -> validation fails, Open disabled.
  localInput->setText(literalRoot, false);
  QVERIFY(!openBtn->isEnabled());

  // Selecting the exact same path via Browse flips provenance to literal without changing text;
  // dialog must revalidate and enable Open.
  localInput->setText(literalRoot, true);
  QVERIFY(localInput->isLiteralPath());
  QVERIFY(openBtn->isEnabled());
}

} // namespace tests

QTEST_MAIN(tests::TestOpenNotebookDialog2)
#include "test_open_notebook_dialog2.moc"
