#include <QtTest>

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>

#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/error.h>
#include <core/httpapiconfig.h>
#include <core/mainconfig.h>
#include <core/markdowneditorconfig.h>
#include <core/mindmapeditorconfig.h>
#include <core/pdfviewerconfig.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/commenttypes.h>
#include <core/services/configcoreservice.h>
#include <core/services/notificationservice.h>
#include <core/sessionconfig.h>
#include <core/texteditorconfig.h>
#include <core/todoeditorconfig.h>
#include <core/webresource.h>
#include <core/widgetconfig.h>
#include <gui/services/tooltipservice.h>
#include <utils/docsutils.h>
#include <utils/fileutils2.h>

#include <temp_dir_fixture.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestConfigMgr2 : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void init();
  void cleanup();

  void testConstruction();
  void testInitialization();
  void deferredBootstrapDoesNotPersistOnEarlyExit();
  void testPathAccessors();
  void testConfigDataFolders();
  void testUpdateMainConfig();
  void testUpdateSessionConfig();
  void testQuickNoteDetachedSettingPersistsWithoutOtherChanges();
  void testQuickNoteMigration_data();
  void testQuickNoteMigration();
  void testQuickNoteMigration_preservesUnreadableSession();
  void testMarkdownExperienceMigration_data();
  void testMarkdownExperienceMigration();
  void testAsciiDocPreferences_defaultsAndRestart();
  void testMarkdownPreviewPreferences_defaultsAndRestart();
  void testTypstPreviewPreferences_defaultsAndRestart();
  void testEditorZoom_sessionPersistence_data();
  void testEditorZoom_sessionPersistence();
  void testTodoEditor_sortOrderPersistence();
  void testTodoEditor_invalidSortOrder();
  void testDebouncing();
  void testVersionUpgrade_data();
  void testVersionUpgrade();

  // Extra-data install / recovery.
  void testExtraData_cleanRunInstallsEveryFolderAndStamps();
  void testExtraData_ignoresLegacySyntaxFolderAcrossRestarts();
  void testExtraData_failureIsReportedThenHealsOnRetry();
  void testExtraData_successfulRetryOnTheSameInstanceClearsTheFailureList();
  void testExtraData_missingBundleFailsEveryFolderAndInstallsNothing();
  void testExtraData_userCssSurvivesInstallAndFailedRecovery_data();
  void testExtraData_userCssSurvivesInstallAndFailedRecovery();
  void testExtraData_configVersionIsStampedEvenWhenACopyFailed();

  // In-place preview sources: persistence + the 4.4.4 table migration.
  void testInplacePreviewSources_jsonRoundTripCarriesTable();
  void testInplacePreviewSources_persistedStringWinsOverTheCppDefault();
  void testTableMigration_addsTableAndKeepsOtherChoices();
  void testTableMigration_leavesABlanketOptOutAlone();
  void testTableMigration_doesNotRunOnTheSameOrANewerVersion();
  void testUnitedEntryMigration_preservesCustomAliasesAndIsIdempotent();
  void testUnitedEntryMigration_preservesEmptyOptOut();
  void testUnitedEntryMigration_respectsVersionBoundary_data();
  void testUnitedEntryMigration_respectsVersionBoundary();
  void testUnitedEntryMigration_persistsAndDoesNotRepeatOnRestart();
  void testUnitedEntryDescriptionMigration_data();
  void testUnitedEntryDescriptionMigration();
  void testUnitedEntryDescriptionMigration_persistsAndRestarts();
  void testUnitedEntryListAllMigration_data();
  void testUnitedEntryListAllMigration();
  void testUnitedEntryListAllMigration_persistsAndRestarts();
  void testDefaultOpenModeMigration_data();
  void testDefaultOpenModeMigration();
  void testDefaultOpenModeMigration_persistsAndPreservesLaterChoice();
  void testPdfJsMigration_persistedListWinsOverTheCppDefault();
  void testPdfJsMigration_resetsTheV3ScriptListInMemoryAndOnSave();
  void testPdfJsMigration_doesNotRunOnTheSameOrANewerVersion();
  void testPdfJsMigration_realUpgradeRewritesTheConfigFile();
  void testNativeSyntaxMigration_data();
  void testNativeSyntaxMigration();
  void testNativeSyntaxMigration_persistenceAndRestart();
  void testLazyViewerLibsMigration();
  void testNativeSyntaxTheme_sessionPrecedence();
  void testPdfToolOptions_defaultsAndRoundTrips();

  void testPdfToolOptions_normalization_data();
  void testPdfToolOptions_normalization();

  void testAlignTableSource_jsonRoundTripAndAbsentKeyDefault();
  void testHeadingFolding_defaultsMergeAndRoundTrip();
  void testInactiveReaderTimeoutMinutes_roundTripAndNormalization();
  void testConcealmentMode_ignoresOldPreferencesAndNormalizes();
  void testConcealmentMode_persistsAllModes();
  void testAlwaysOpenNotesInNewTabs_defaultsMergeAndPersistedOptOut();
  void testAutoTagCompletion_mergeAndPersistedOptOut();
  void testAutoSectionNumber_defaultsMergeAndPersistedOptIn();
  void testEditSectionNumber_mergeAndIndependentPersistence();
  void testSectionNumberPattern_mergeNormalizationAndPersistence_data();
  void testSectionNumberPattern_mergeNormalizationAndPersistence();
  void testDetectHeading1ForSectionNumber_mergeAndPersistedOptOut();
  void testOutlineAutoSectionNumber_migrationAndPersistence_data();
  void testOutlineAutoSectionNumber_migrationAndPersistence();
  void testInputMode_migrationAndPersistence_data();
  void testInputMode_migrationAndPersistence();
  void testMathRenderer_mergeNormalizationAndPersistence();
  void testMindMapEditor_mergeAndNormalization_data();
  void testMindMapEditor_mergeAndNormalization();
  void testMindMapEditor_defaultLayoutNormalization_data();
  void testMindMapEditor_defaultLayoutNormalization();
  void testMindMapEditor_defaultLayoutUsesMainConfig();
  void testMindMapEditor_settersPersistAndClearStyleIndependently();
  void testMindMapEditor_shortcutFilteringPreservesRawOverrides();

  void testHttpApi_mergeAndPersistence();
  void testDefaultTheme_mergeAndPreservesSavedChoices_data();
  void testDefaultTheme_mergeAndPreservesSavedChoices();
  void testDefaultThemeMigration_data();
  void testDefaultThemeMigration();
  void testDefaultThemeMigration_persistsAndPreservesLaterChoice();
  void testHttpApi_rejectsMalformedSettings_data();
  void testHttpApi_rejectsMalformedSettings();

  // Absent-key safety, which is provided by the defaults merge in ConfigMgr2::init().
  void testAbsentKeyKeepsTheCppDefaultForEveryField();
  void testAbsentSectionKeepsTheWholeSectionDefault();
  void testUserValueStillWinsOverTheDefault();
  void testWebResourceMergesPerKeyButReplacesArrays();
  void testAnExplicitlyEmptiedUserOwnedMapIsNotResurrected();
  void testAnExplicitNullDeletesTheKey();
  void testAnUnreadableConfigIsNeverOverwritten();
  void testToolTips_dailyRotationSurvivesReload();
  void testToolTips_localeFallbackAndInvalidCatalog();
  void testToolTips_progressMigratesToSession();
  void testUpdateTimestamp_usesOnlySession_data();
  void testUpdateTimestamp_usesOnlySession();
  void testUpdateTimestamp_unreadableSessionIsPreserved();
  void testRichTextEditor_persistenceAndInvalidNormalization();

private:
  // Build an on-disk stand-in for the bundled vnote_extra.rcc tree.
  QString buildExtraDataFixture(TempDirFixture &p_tmp) const;

  // Write @p_onDisk as vnotex.json and load it back through a fresh ConfigMgr2, i.e. through
  // the real getConfigByNameWithDefaults() merge path. Returns the loaded MainConfig::toJson().
  QJsonObject loadThroughMergePath(const QJsonObject &p_onDisk) const;

  // Every leaf (non-object) key of @p_obj, as a path of key names.
  static QVector<QStringList> leafPaths(const QJsonObject &p_obj);

  static QJsonValue valueAt(const QJsonObject &p_obj, const QStringList &p_path);

  static QJsonObject withoutKeyAt(const QJsonObject &p_obj, const QStringList &p_path);

  static QString pathToString(const QStringList &p_path);

  // Wipe the installed extra-data folders (and therefore their stamps) so each
  // scenario starts from a known state.
  void resetInstalledExtraData() const;

  QString stampPath(ConfigMgr2::ConfigDataType p_type) const;

  VxCoreContextHandle m_context = nullptr;
  ConfigCoreService *m_configService = nullptr;
  ConfigMgr2 *m_configMgr = nullptr;
};

void TestConfigMgr2::initTestCase() {
  vxcore_set_test_mode(1);

  VxCoreError err = vxcore_context_create(nullptr, &m_context);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_context != nullptr);

  m_configService = new ConfigCoreService(m_context);
}

void TestConfigMgr2::cleanupTestCase() {
  delete m_configService;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

// A migration can queue a debounced write through this manager. Flush it at the
// end of its own data row, before the next case seeds a new on-disk version.
void TestConfigMgr2::init() { m_configMgr = new ConfigMgr2(m_configService); }

void TestConfigMgr2::cleanup() {
  delete m_configMgr;
  m_configMgr = nullptr;
}

void TestConfigMgr2::testConstruction() { QVERIFY(m_configMgr != nullptr); }

void TestConfigMgr2::testInitialization() {
  m_configMgr->init();
  QVERIFY(!m_configMgr->getAppDataPath().isEmpty());
  QVERIFY(!m_configMgr->getUserConfigPath().isEmpty());
}

void TestConfigMgr2::deferredBootstrapDoesNotPersistOnEarlyExit() {
  const auto before = m_configService->getConfigByName(DataLocation::Local, "session");
  {
    ConfigMgr2 early(m_configService);
    early.init(/*p_deferWrites=*/true);
    early.updateSessionConfig({{"startup", "not the profile owner"}});
  }
  QCOMPARE(m_configService->getConfigByName(DataLocation::Local, "session"), before);
}

void TestConfigMgr2::testPathAccessors() {
  QString appData = m_configMgr->getAppDataPath();
  QString userData = m_configMgr->getUserConfigPath();
  QString logFile = m_configMgr->getLogFile();

  QVERIFY(!appData.isEmpty());
  QVERIFY(!userData.isEmpty());
  QVERIFY(!logFile.isEmpty());
  QVERIFY(logFile.endsWith("vnote.log"));

  qDebug() << "AppData:" << appData;
  qDebug() << "UserData:" << userData;
  qDebug() << "LogFile:" << logFile;
}

void TestConfigMgr2::testConfigDataFolders() {
  QString mainFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Main);
  QString themesFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Themes);
  QString webFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Web);

  QCOMPARE(mainFolder, m_configMgr->getAppDataPath());
  QVERIFY(themesFolder.contains("themes"));
  QVERIFY(webFolder.contains("web"));

  qDebug() << "Main:" << mainFolder;
  qDebug() << "Themes:" << themesFolder;
  qDebug() << "Web:" << webFolder;
}

void TestConfigMgr2::testUpdateMainConfig() {
  QJsonObject testConfig;
  testConfig["test_key"] = "test_value";
  testConfig["version"] = "1.0";

  m_configMgr->updateMainConfig(testConfig);

  // Wait for debounced write (500ms + buffer)
  QTest::qWait(700);

  // Verify config was written via ConfigService
  QJsonObject loaded = m_configService->getConfigByName(DataLocation::App, "vnotex");
  QVERIFY(!loaded.isEmpty());
  QCOMPARE(loaded["test_key"].toString(), QString("test_value"));
}

void TestConfigMgr2::testUpdateSessionConfig() {
  QJsonObject testConfig;
  testConfig["session_key"] = "session_value";

  m_configMgr->updateSessionConfig(testConfig);

  // Wait for debounced write
  QTest::qWait(700);

  // Verify config was written
  QJsonObject loaded = m_configService->getConfigByName(DataLocation::Local, "session");
  QVERIFY(!loaded.isEmpty());
  QCOMPARE(loaded["session_key"].toString(), QString("session_value"));
}

void TestConfigMgr2::testQuickNoteDetachedSettingPersistsWithoutOtherChanges() {
  const auto savedSession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        savedSession);
  });
  ConfigMgr2 configMgr(m_configService);
  configMgr.init();
  auto &session = configMgr.getSessionConfig();
  const QJsonObject legacyScheme{{QStringLiteral("name"), QStringLiteral("tray")},
                                 {QStringLiteral("noteName"), QStringLiteral("tray.md")}};
  session.fromJson({{QStringLiteral("quickNoteSchemes"), QJsonArray{legacyScheme}}});
  auto schemes = session.getQuickNoteSchemes();
  QVERIFY(!schemes.first().m_detachedView);

  // Only the window preference changes. Scheme equality must not discard this edit.
  schemes.first().m_detachedView = true;
  session.setQuickNoteSchemes(schemes);
  const auto persistedDetached = [this]() {
    return m_configService->getConfigByName(DataLocation::Local, "session")
        .value(QStringLiteral("quickNoteSchemes"))
        .toArray()
        .first()
        .toObject()
        .value(QStringLiteral("detachedView"));
  };
  QTRY_COMPARE(persistedDetached(), QJsonValue(true));

  ConfigMgr2 reloaded(m_configService);
  reloaded.init();
  QVERIFY(reloaded.getSessionConfig().getQuickNoteSchemes().first().m_detachedView);

  schemes.first().m_detachedView = false;
  session.setQuickNoteSchemes(schemes);
  QTRY_COMPARE(persistedDetached(), QJsonValue(false));
  ConfigMgr2 reloadedAgain(m_configService);
  reloadedAgain.init();
  QVERIFY(!reloadedAgain.getSessionConfig().getQuickNoteSchemes().first().m_detachedView);
}

void TestConfigMgr2::testQuickNoteMigration_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<QJsonObject>("savedSession");
  QTest::addColumn<bool>("invokeHookDirectly");
  QTest::addColumn<bool>("expectDefault");
  const QJsonObject empty{{QStringLiteral("quickNoteSchemes"), QJsonArray()}};
  const QJsonObject missing{{QStringLiteral("core"), QJsonObject()}};
  const QJsonObject custom{
      {QStringLiteral("quickNoteSchemes"),
       QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("My capture")},
                              {QStringLiteral("folderPath"), QStringLiteral("")},
                              {QStringLiteral("noteName"), QStringLiteral("capture.md")},
                              {QStringLiteral("template"), QStringLiteral("custom.md")},
                              {QStringLiteral("detachedView"), true}}}}};
  QTest::newRow("legacy-empty") << QStringLiteral("4.12.0") << empty << false << true;
  QTest::newRow("legacy-missing") << QStringLiteral("4.12.0") << missing << false << true;
  QTest::newRow("legacy-custom") << QStringLiteral("4.12.0") << custom << false << false;
  // The current binary is still 4.14.1: test the next upgrade's gate directly.
  QTest::newRow("previous-release-hook") << QStringLiteral("4.14.1") << empty << true << true;
  QTest::newRow("migration-boundary") << QStringLiteral("4.14.2") << empty << false << false;
  QTest::newRow("newer-version") << QStringLiteral("4.15.0") << empty << false << false;
  QTest::newRow("same-version") << ConfigMgr2::getApplicationVersion() << empty << false << false;
}

void TestConfigMgr2::testQuickNoteMigration() {
  QFETCH(QString, previousVersion);
  QFETCH(QJsonObject, savedSession);
  QFETCH(bool, invokeHookDirectly);
  QFETCH(bool, expectDefault);
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  const QJsonObject main{
      {QStringLiteral("metadata"), QJsonObject{{QStringLiteral("version"), previousVersion}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", main));
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, "session", savedSession));
  const auto key = QStringLiteral("quickNoteSchemes");
  const auto expected = expectDefault ? SessionConfig(nullptr).toJson().value(key).toArray()
                                      : savedSession.value(key).toArray();
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getSessionConfig().toJson().value(key).toArray(),
             savedSession.value(key).toArray());
    if (invokeHookDirectly) {
      mgr.getSessionConfig().doVersionSpecificOverride(previousVersion);
    }
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getSessionConfig().toJson().value(key).toArray(), expected);
  }
  QCOMPARE(m_configService->getConfigByName(DataLocation::Local, "session").value(key).toArray(),
           expected);
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getSessionConfig().toJson().value(key).toArray(), expected);
    if (expectDefault) {
      // A deliberate deletion after migration survives an ordinary restart.
      restarted.getSessionConfig().setQuickNoteSchemes({});
    }
  }
  if (expectDefault) {
    ConfigMgr2 optedOut(m_configService);
    optedOut.setExtraDataSourceRootOverrideForTesting(fixture);
    optedOut.init();
    optedOut.initAfterQtAppStarted();
    QVERIFY(optedOut.getSessionConfig().getQuickNoteSchemes().isEmpty());
  }
}

void TestConfigMgr2::testQuickNoteMigration_preservesUnreadableSession() {
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  const QJsonObject main{{QStringLiteral("metadata"),
                          QJsonObject{{QStringLiteral("version"), QStringLiteral("4.12.0")}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", main));
  QFile sessionFile(m_configService->getDataPath(DataLocation::Local) + "/session.json");
  const QByteArray corrupt("{\"quickNoteSchemes\": [");
  QVERIFY(sessionFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(sessionFile.write(corrupt), corrupt.size());
  sessionFile.close();
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(buildExtraDataFixture(tmp));
    mgr.init();
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getConfig().getVersion(), ConfigMgr2::getApplicationVersion());
  }
  QVERIFY(sessionFile.open(QIODevice::ReadOnly));
  QCOMPARE(sessionFile.readAll(), corrupt);
}

void TestConfigMgr2::testMarkdownExperienceMigration_data() {
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<QString>("modeToken");
  QTest::addColumn<int>("modeValue");
  QTest::addColumn<QJsonValue>("confirmed");
  QTest::addColumn<bool>("invokeHookDirectly");
  QTest::addColumn<bool>("expectedConfirmed");
  const QList<QPair<QString, Mode>> modes{{QStringLiteral("none"), Mode::None},
                                          {QStringLiteral("passive"), Mode::Passive},
                                          {QStringLiteral("moderate"), Mode::Moderate},
                                          {QStringLiteral("aggressive"), Mode::Aggressive}};
  for (const auto &mode : modes) {
    const auto name = QStringLiteral("legacy-") + mode.first;
    QTest::newRow(qPrintable(name))
        << QStringLiteral("4.14.2") << mode.first << static_cast<int>(mode.second)
        << QJsonValue(true) << false << false;
  }
  const auto addModerateCase = [](const char *p_name, const QString &p_version,
                                  QJsonValue p_confirmed, bool p_direct, bool p_expected) {
    QTest::newRow(p_name) << p_version << QStringLiteral("moderate")
                          << static_cast<int>(Mode::Moderate) << p_confirmed << p_direct
                          << p_expected;
  };
  addModerateCase("already-unconfirmed", QStringLiteral("4.14.2"), false, false, false);
  addModerateCase("missing-confirmation", QStringLiteral("4.14.2"),
                  QJsonValue(QJsonValue::Undefined), false, false);
  // Exercise the next upgrade's gate while the application still carries the prior version.
  addModerateCase("previous-release-hook", QStringLiteral("4.14.3"), true, true, false);
  addModerateCase("migration-boundary", QStringLiteral("4.14.4"), true, false, true);
  addModerateCase("newer-version", QStringLiteral("4.15.0"), true, false, true);
  addModerateCase("same-version", ConfigMgr2::getApplicationVersion(), true, false, true);
  // Fresh or unversioned profiles must retain explicitly suppressed prompts.
  addModerateCase("missing-version", QString(), true, false, true);
  addModerateCase("empty-version", QStringLiteral(""), true, false, true);
  addModerateCase("invalid-version", QStringLiteral("unknown"), true, false, true);
}

void TestConfigMgr2::testMarkdownExperienceMigration() {
  QFETCH(QString, previousVersion);
  QFETCH(QString, modeToken);
  QFETCH(int, modeValue);
  QFETCH(QJsonValue, confirmed);
  QFETCH(bool, invokeHookDirectly);
  QFETCH(bool, expectedConfirmed);
  const auto mode = static_cast<MarkdownEditorConfig::ConcealmentMode>(modeValue);
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  QJsonObject main{{QStringLiteral("editor"),
                    QJsonObject{{QStringLiteral("markdown_editor"),
                                 QJsonObject{{QStringLiteral("concealmentMode"), modeToken}}}}}};
  if (!previousVersion.isNull()) {
    main.insert(QStringLiteral("metadata"),
                QJsonObject{{QStringLiteral("version"), previousVersion}});
  }
  const auto key = QStringLiteral("hasConfirmedMarkdownEditorConcealment");
  const QJsonObject session{{QStringLiteral("editor"), QJsonObject{{key, confirmed}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", main));
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, "session", session));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getSessionConfig().getHasConfirmedMarkdownEditorConcealment(),
             confirmed.toBool(false));
    QCOMPARE(mgr.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(), mode);
    if (invokeHookDirectly) {
      mgr.getSessionConfig().doVersionSpecificOverride(previousVersion);
    }
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getSessionConfig().getHasConfirmedMarkdownEditorConcealment(), expectedConfirmed);
    QCOMPARE(mgr.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(), mode);
  }
  const auto persistedFlag = m_configService->getConfigByName(DataLocation::Local, "session")
                                 .value(QStringLiteral("editor"))
                                 .toObject()
                                 .value(key);
  QCOMPARE(persistedFlag.toBool(false), expectedConfirmed);
  if (!confirmed.isUndefined()) {
    QCOMPARE(persistedFlag, QJsonValue(expectedConfirmed));
  }
  const QStringList modePath{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                             QStringLiteral("concealmentMode")};
  QCOMPARE(valueAt(m_configService->getConfigByName(DataLocation::App, "vnotex"), modePath),
           QJsonValue(modeToken));
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    QCOMPARE(restarted.getSessionConfig().getHasConfirmedMarkdownEditorConcealment(),
             expectedConfirmed);
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getSessionConfig().getHasConfirmedMarkdownEditorConcealment(),
             expectedConfirmed);
    QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(), mode);
    // Showing the prompt consumes it. Ordinary restarts must not reset it again.
    restarted.getSessionConfig().setHasConfirmedMarkdownEditorConcealment(true);
  }
  ConfigMgr2 confirmedAgain(m_configService);
  confirmedAgain.setExtraDataSourceRootOverrideForTesting(fixture);
  confirmedAgain.init();
  QVERIFY(confirmedAgain.getSessionConfig().getHasConfirmedMarkdownEditorConcealment());
  confirmedAgain.initAfterQtAppStarted();
  QVERIFY(confirmedAgain.getSessionConfig().getHasConfirmedMarkdownEditorConcealment());
  QCOMPARE(confirmedAgain.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(), mode);
}

void TestConfigMgr2::testAsciiDocPreferences_defaultsAndRestart() {
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("asciidoc_editor")};
  MainConfig defaults(m_configMgr);
  const auto defaultsJson = defaults.toJson();
  const auto normalized = [&](const QJsonObject &p_saved) {
    const QJsonObject onDisk{{path.first(), QJsonObject{{path.last(), p_saved}}}};
    return valueAt(loadThroughMergePath(onDisk), path).toObject();
  };
  const auto legacy = QStringLiteral("concealMarkup");
  const auto mode = QStringLiteral("concealmentMode");
  const auto enabled = normalized({{legacy, true}});
  QCOMPARE(enabled.value(mode).toString(), QStringLiteral("moderate"));
  QVERIFY(!enabled.contains(legacy));
  QCOMPARE(normalized({{legacy, false}}).value(mode).toString(), QStringLiteral("none"));
  for (const auto &token : {QStringLiteral("none"), QStringLiteral("passive"),
                            QStringLiteral("moderate"), QStringLiteral("aggressive")}) {
    QCOMPARE(normalized({{legacy, true}, {mode, token}}).value(mode).toString(), token);
  }
  QCOMPARE(normalized({{legacy, true}, {mode, QJsonValue::Null}}).value(mode).toString(),
           QStringLiteral("none"));
  QCOMPARE(normalized({{mode, QStringLiteral("unknown")}}).value(mode).toString(),
           QStringLiteral("none"));
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaultsJson, path));
  QCOMPARE(valueAt(loaded, path), valueAt(defaultsJson, path));

  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    auto &editor = settings.getEditorConfig();
    QVERIFY(!editor.getAsciiDocLivePreviewEnabled());
    QVERIFY(editor.getAsciiDocInplacePreviewEnabled());
    QCOMPARE(editor.getAsciiDocConcealmentMode(), Mode::None);
    editor.setAsciiDocLivePreviewEnabled(true);
    editor.setAsciiDocInplacePreviewEnabled(false);
    editor.setAsciiDocConcealmentMode(Mode::Passive);
  }
  const auto saved = m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const QJsonObject expected{{QStringLiteral("livePreviewEnabled"), true},
                             {QStringLiteral("inplacePreviewEnabled"), false},
                             {mode, QStringLiteral("passive")}};
  QCOMPARE(valueAt(saved, path).toObject(), expected);
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  const auto &editor = restarted.getEditorConfig();
  QVERIFY(editor.getAsciiDocLivePreviewEnabled());
  QVERIFY(!editor.getAsciiDocInplacePreviewEnabled());
  QCOMPARE(editor.getAsciiDocConcealmentMode(), Mode::Passive);
}

void TestConfigMgr2::testMarkdownPreviewPreferences_defaultsAndRestart() {
  using EditViewMode = MarkdownEditorConfig::EditViewMode;
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList inplacePath{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                                QStringLiteral("inplacePreviewEnabled")};
  const QStringList editViewPath{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                                 QStringLiteral("editViewMode")};
  MainConfig defaults(m_configMgr);
  const auto defaultsJson = defaults.toJson();
  QCOMPARE(valueAt(defaultsJson, inplacePath).toBool(false), true);
  QCOMPARE(valueAt(defaultsJson, editViewPath).toString(), QStringLiteral("editonly"));

  // Absent keys in an older vnotex.json preserve historical defaults on merge-load.
  const auto mergedInplace = loadThroughMergePath(withoutKeyAt(defaultsJson, inplacePath));
  QCOMPARE(valueAt(mergedInplace, inplacePath).toBool(false), true);
  const auto mergedEditView = loadThroughMergePath(withoutKeyAt(defaultsJson, editViewPath));
  QCOMPARE(valueAt(mergedEditView, editViewPath).toString(), QStringLiteral("editonly"));

  // Direct partial fromJson() also defaults inplacePreviewEnabled to true.
  defaults.getEditorConfig().getMarkdownEditorConfig().fromJson(QJsonObject{});
  QVERIFY(defaults.getEditorConfig().getMarkdownEditorConfig().getInplacePreviewEnabled());

  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    auto &md = settings.getEditorConfig().getMarkdownEditorConfig();
    QCOMPARE(md.getEditViewMode(), EditViewMode::EditOnly);
    QVERIFY(md.getInplacePreviewEnabled());
    md.setEditViewMode(EditViewMode::EditPreview);
    md.setInplacePreviewEnabled(false);
  }
  const auto saved = m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QCOMPARE(valueAt(saved, editViewPath).toString(), QStringLiteral("editpreview"));
  QCOMPARE(valueAt(saved, inplacePath).toBool(true), false);

  ConfigMgr2 restarted(m_configService);
  restarted.init();
  const auto &md = restarted.getEditorConfig().getMarkdownEditorConfig();
  QCOMPARE(md.getEditViewMode(), EditViewMode::EditPreview);
  QVERIFY(!md.getInplacePreviewEnabled());
}

void TestConfigMgr2::testTypstPreviewPreferences_defaultsAndRestart() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("typst_editor")};
  MainConfig defaults(m_configMgr);
  const auto defaultsJson = defaults.toJson();
  const QJsonObject defaultExpected{{QStringLiteral("livePreviewEnabled"), true},
                                    {QStringLiteral("inplacePreviewEnabled"), true}};
  QCOMPARE(valueAt(defaultsJson, path).toObject(), defaultExpected);

  // Absent typst_editor section preserves true/true defaults on merge-load.
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaultsJson, path));
  QCOMPARE(valueAt(loaded, path).toObject(), defaultExpected);

  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    auto &editor = settings.getEditorConfig();
    QVERIFY(editor.getTypstLivePreviewEnabled());
    QVERIFY(editor.getTypstInplacePreviewEnabled());
    editor.setTypstLivePreviewEnabled(false);
    editor.setTypstInplacePreviewEnabled(true);
    QVERIFY(!editor.getTypstLivePreviewEnabled());
    QVERIFY(editor.getTypstInplacePreviewEnabled());
    editor.setTypstInplacePreviewEnabled(false);
  }
  const auto saved = m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const QJsonObject expected{{QStringLiteral("livePreviewEnabled"), false},
                             {QStringLiteral("inplacePreviewEnabled"), false}};
  QCOMPARE(valueAt(saved, path).toObject(), expected);

  ConfigMgr2 restarted(m_configService);
  restarted.init();
  const auto &editor = restarted.getEditorConfig();
  QVERIFY(!editor.getTypstLivePreviewEnabled());
  QVERIFY(!editor.getTypstInplacePreviewEnabled());
}

void TestConfigMgr2::testEditorZoom_sessionPersistence_data() {
  QTest::addColumn<QJsonObject>("initialSession");
  QTest::addColumn<double>("initialMindMapZoom");
  QTest::addColumn<double>("initialTypstZoom");
  QTest::newRow("absent-editor") << QJsonObject{{QStringLiteral("core"), QJsonObject()}} << 1.0
                                 << 1.0;
  QTest::newRow("absent-zoom-keys")
      << QJsonObject{{QStringLiteral("editor"), QJsonObject()}} << 1.0 << 1.0;
  QTest::newRow("legacy-mind-map-fit")
      << QJsonObject{{QStringLiteral("editor"),
                      QJsonObject{{QStringLiteral("mindMapZoomFactor"), 0.0}}}}
      << 0.0 << 1.0;
  QTest::newRow("explicit-fit-width")
      << QJsonObject{{QStringLiteral("editor"),
                      QJsonObject{{QStringLiteral("mindMapZoomFactor"), -1.0},
                                  {QStringLiteral("typstZoomFactor"), -1.0}}}}
      << -1.0 << -1.0;
}

void TestConfigMgr2::testEditorZoom_sessionPersistence() {
  QFETCH(QJsonObject, initialSession);
  QFETCH(double, initialMindMapZoom);
  QFETCH(double, initialTypstZoom);
  const auto savedMain =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto savedSession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), savedMain);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        savedSession);
  });
  // A main-config write would expand this sparse document with defaults, exposing misrouting.
  const QJsonObject mainBefore{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), ConfigMgr2::getApplicationVersion()}}}};
  QVERIFY(
      m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), mainBefore)
          .isOk());
  QVERIFY(m_configService
              ->updateConfigByName(DataLocation::Local, QStringLiteral("session"), initialSession)
              .isOk());
  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    const auto &session = settings.getSessionConfig();
    QCOMPARE(session.getMarkdownZoomFactorInReadMode(), qreal(1.0));
    QCOMPARE(session.getAsciiDocZoomFactor(), qreal(1.0));
    QCOMPARE(session.getTextEditorZoomDelta(), 0);
    QCOMPARE(session.getMindMapZoomFactor(), qreal(initialMindMapZoom));
    QCOMPARE(session.getTypstZoomFactor(), qreal(initialTypstZoom));
  }

  struct ZoomState {
    qreal m_markdown;
    int m_text;
    qreal m_mindMap;
    qreal m_typst;
    qreal m_asciiDoc;
  };
  const ZoomState states[] = {{1.25, 3, 1.5, 1.375, 0.875},
                              {0.75, -2, 0.0, -1.0, 1.5},
                              {1.0, 0, -1.0, 0.0, 1.125},
                              {1.0, 0, 1.0, 1.0, 1.0}};
  for (const auto &state : states) {
    {
      ConfigMgr2 settings(m_configService);
      settings.init();
      auto &session = settings.getSessionConfig();
      session.setMarkdownZoomFactorInReadMode(state.m_markdown);
      session.setTextEditorZoomDelta(state.m_text);
      session.setMindMapZoomFactor(state.m_mindMap);
      session.setTypstZoomFactor(state.m_typst);
      session.setAsciiDocZoomFactor(state.m_asciiDoc);
      // Destruction flushes the normal pending write without event-loop timing dependencies.
    }
    QCOMPARE(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")),
             mainBefore);

    ConfigMgr2 restarted(m_configService);
    restarted.init();
    const auto &session = restarted.getSessionConfig();
    QCOMPARE(session.getMarkdownZoomFactorInReadMode(), state.m_markdown);
    QCOMPARE(session.getTextEditorZoomDelta(), state.m_text);
    QCOMPARE(session.getMindMapZoomFactor(), state.m_mindMap);
    QCOMPARE(session.getTypstZoomFactor(), state.m_typst);
    QCOMPARE(session.getAsciiDocZoomFactor(), state.m_asciiDoc);
    const auto mainEditor =
        restarted.getConfig().toJson().value(QStringLiteral("editor")).toObject();
    QVERIFY(!mainEditor.value(QStringLiteral("markdown_editor"))
                 .toObject()
                 .contains(QStringLiteral("zoomFactorInReadMode")));
    QVERIFY(!mainEditor.value(QStringLiteral("text_editor"))
                 .toObject()
                 .contains(QStringLiteral("zoomDelta")));
  }
}

void TestConfigMgr2::testDebouncing() {
  // Send multiple rapid updates
  for (int i = 0; i < 5; ++i) {
    QJsonObject config;
    config["counter"] = i;
    m_configMgr->updateMainConfig(config);
    QTest::qWait(50); // Small delay between updates
  }

  // Wait for debounced write
  QTest::qWait(700);

  // Verify only last update was written (debouncing)
  QJsonObject loaded = m_configService->getConfigByName(DataLocation::App, "vnotex");
  QVERIFY(!loaded.isEmpty());
  QCOMPARE(loaded["counter"].toInt(), 4); // Last value
}

void TestConfigMgr2::testVersionUpgrade_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<bool>("upgraded");

  const auto current = ConfigMgr2::getApplicationVersion();
  QTest::newRow("missing") << QString() << false;
  QTest::newRow("empty") << QStringLiteral("") << false;
  QTest::newRow("invalid") << QStringLiteral("unknown") << false;
  QTest::newRow("older") << QStringLiteral("0.0.1") << true;
  QTest::newRow("numeric-order") << QStringLiteral("4.9.0") << true;
  QTest::newRow("same") << current << false;
  QTest::newRow("equivalent-short")
      << QVersionNumber::fromString(current).normalized().toString() << false;
  QTest::newRow("equivalent-long") << current + QStringLiteral(".0") << false;
  QTest::newRow("newer") << QStringLiteral("999.0.0") << false;
}

void TestConfigMgr2::testVersionUpgrade() {
  QFETCH(QString, previousVersion);
  QFETCH(bool, upgraded);

  const auto original = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  QJsonObject config;
  if (!previousVersion.isNull()) {
    config.insert(QStringLiteral("metadata"),
                  QJsonObject{{QStringLiteral("version"), previousVersion}});
  }
  QVERIFY(
      !m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), config));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.isVersionUpgraded(), upgraded);
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getConfig().getVersion(), ConfigMgr2::getApplicationVersion());
    QCOMPARE(mgr.isVersionUpgraded(), upgraded);
  }

  // Destruction flushes the stamp; a subsequent launch must not announce it again.
  ConfigMgr2 reloaded(m_configService);
  reloaded.init();
  QCOMPARE(reloaded.getConfig().getVersion(), ConfigMgr2::getApplicationVersion());
  QVERIFY(!reloaded.isVersionUpgraded());
}

// =============================================================================
// Extra-data install / recovery
// =============================================================================

// The folders ensureExtraData() installs, in bundle order.
static const char *const kExtraFolders[] = {"themes", "tasks", "web", "dicts", "templates", "docs"};

// The typed extra-data folders; docs uses getFileFromConfigFolder().
static const ConfigMgr2::ConfigDataType kExtraTypes[] = {
    ConfigMgr2::ConfigDataType::Themes, ConfigMgr2::ConfigDataType::Tasks,
    ConfigMgr2::ConfigDataType::Web, ConfigMgr2::ConfigDataType::Dicts,
    ConfigMgr2::ConfigDataType::Templates};

// Content of the bundled note template shipped in templates/.
static const char *const kBundledTemplateContent = "# %no%\n\n@@";

QString TestConfigMgr2::buildExtraDataFixture(TempDirFixture &p_tmp) const {
  const QString root = p_tmp.createDir("extra");
  for (const char *folder : kExtraFolders) {
    const QString name = QString::fromLatin1(folder);
    p_tmp.createDir(QStringLiteral("extra/") + name);
    p_tmp.createTextFile(QStringLiteral("extra/%1/marker.txt").arg(name),
                         QStringLiteral("bundled %1").arg(name));
  }

  // The bundled note template, asserted byte-for-byte after install.
  p_tmp.createTextFile(QStringLiteral("extra/templates/title.md"),
                       QString::fromLatin1(kBundledTemplateContent));

  // Both user-owned stylesheets must survive installation/recovery.
  p_tmp.createDir(QStringLiteral("extra/web/css"));
  for (const auto &name : {QStringLiteral("user.css"), QStringLiteral("export.css")}) {
    p_tmp.createTextFile(QStringLiteral("extra/web/css/") + name,
                         QStringLiteral("/* bundled stub */"));
  }
  return root;
}

void TestConfigMgr2::resetInstalledExtraData() const {
  for (auto type : kExtraTypes) {
    QDir(m_configMgr->getConfigDataFolder(type)).removeRecursively();
  }
  QDir(m_configMgr->getFileFromConfigFolder(QStringLiteral("docs"))).removeRecursively();
}

QString TestConfigMgr2::stampPath(ConfigMgr2::ConfigDataType p_type) const {
  return QDir(m_configMgr->getConfigDataFolder(p_type))
      .filePath(QLatin1String(FileUtils2::c_versionStampFileName));
}

void TestConfigMgr2::testExtraData_cleanRunInstallsEveryFolderAndStamps() {
  resetInstalledExtraData();

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);

  ConfigMgr2 mgr(m_configService);
  mgr.setExtraDataSourceRootOverrideForTesting(fixture);
  mgr.init();
  mgr.initAfterQtAppStarted();

  QVERIFY2(mgr.extraDataCopyFailures().isEmpty(), "a clean install reported failures");

  for (auto type : kExtraTypes) {
    const QString folder = mgr.getConfigDataFolder(type);
    QVERIFY2(QFileInfo::exists(folder + QStringLiteral("/marker.txt")),
             qPrintable(QStringLiteral("not installed: %1").arg(folder)));
    QFile stamp(stampPath(type));
    QVERIFY2(stamp.open(QIODevice::ReadOnly),
             qPrintable(QStringLiteral("no stamp in %1").arg(folder)));
    QCOMPARE(QString::fromUtf8(stamp.readAll()).trimmed(), ConfigMgr2::getApplicationVersion());
  }

  const QDir docs(mgr.getFileFromConfigFolder(QStringLiteral("docs")));
  QFile doc(docs.filePath(QStringLiteral("marker.txt")));
  QVERIFY(doc.open(QIODevice::ReadOnly));
  QCOMPARE(doc.readAll(), QByteArray("bundled docs"));
  QFile docsStamp(docs.filePath(QLatin1String(FileUtils2::c_versionStampFileName)));
  QVERIFY(docsStamp.open(QIODevice::ReadOnly));
  QCOMPARE(QString::fromUtf8(docsStamp.readAll()).trimmed(), ConfigMgr2::getApplicationVersion());

  // The bundled note template lands byte-for-byte.
  QFile title(QDir(mgr.getConfigDataFolder(ConfigMgr2::ConfigDataType::Templates))
                  .filePath(QStringLiteral("title.md")));
  QVERIFY2(title.open(QIODevice::ReadOnly), "templates/title.md was not installed");
  QCOMPARE(title.readAll(), QByteArray(kBundledTemplateContent));
}

void TestConfigMgr2::testExtraData_ignoresLegacySyntaxFolderAcrossRestarts() {
  resetInstalledExtraData();

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);
  tmp.createDir(QStringLiteral("extra/syntax-highlighting"));
  tmp.createTextFile(QStringLiteral("extra/syntax-highlighting/marker.txt"),
                     QStringLiteral("old bundled syntax"));

  const QString legacyFolder =
      m_configMgr->getFileFromConfigFolder(QStringLiteral("syntax-highlighting"));
  // Previous test runs may have installed the now-retired bundle in the test profile.
  QVERIFY(QDir(legacyFolder).removeRecursively());
  const auto cleanup = qScopeGuard([&]() { QDir(legacyFolder).removeRecursively(); });
  {
    ConfigMgr2 fresh(m_configService);
    fresh.setExtraDataSourceRootOverrideForTesting(fixture);
    fresh.init();
    fresh.initAfterQtAppStarted();
    QVERIFY(fresh.extraDataCopyFailures().isEmpty());
    QVERIFY(!QFileInfo::exists(legacyFolder));
  }

  QVERIFY(QDir().mkpath(legacyFolder));
  const QString customPath = QDir(legacyFolder).filePath(QStringLiteral("marker.txt"));
  const QByteArray customContent("user-customized syntax");
  {
    QFile custom(customPath);
    QVERIFY(custom.open(QIODevice::WriteOnly));
    QCOMPARE(custom.write(customContent), qint64(customContent.size()));
  }
  for (int launch = 0; launch < 2; ++launch) {
    ConfigMgr2 reloaded(m_configService);
    reloaded.setExtraDataSourceRootOverrideForTesting(fixture);
    reloaded.init();
    reloaded.initAfterQtAppStarted();
    QVERIFY(reloaded.extraDataCopyFailures().isEmpty());
    QFile custom(customPath);
    QVERIFY(custom.open(QIODevice::ReadOnly));
    QCOMPARE(custom.readAll(), customContent);
    QVERIFY(!QFileInfo::exists(
        QDir(legacyFolder).filePath(QLatin1String(FileUtils2::c_versionStampFileName))));
  }
}

void TestConfigMgr2::testExtraData_failureIsReportedThenHealsOnRetry() {
  resetInstalledExtraData();

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);

  // Failure injection: a DIRECTORY where web/marker.txt must land. copyFile()
  // reaches QFile::remove(), which uses file-removal semantics and fails on a
  // directory on every platform.
  const QString webFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Web);
  const QString blocker = webFolder + QStringLiteral("/marker.txt");
  QVERIFY(QDir().mkpath(blocker));

  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    mgr.initAfterQtAppStarted();

    const auto &failures = mgr.extraDataCopyFailures();
    QCOMPARE(failures.size(), 1);
    QCOMPARE(failures.at(0).m_folderName, QStringLiteral("web"));
    QVERIFY(!failures.at(0).m_failedPaths.isEmpty());
    QVERIFY2(!QFileInfo::exists(stampPath(ConfigMgr2::ConfigDataType::Web)),
             "a partial web/ install was stamped as complete");
    // The healthy folders still installed and stamped.
    QVERIFY(QFileInfo::exists(stampPath(ConfigMgr2::ConfigDataType::Themes)));
  }

  QVERIFY(QDir(blocker).removeRecursively());

  ConfigMgr2 healed(m_configService);
  healed.setExtraDataSourceRootOverrideForTesting(fixture);
  healed.init();
  healed.initAfterQtAppStarted();

  QVERIFY2(healed.extraDataCopyFailures().isEmpty(), "the retry did not heal web/");
  QCOMPARE(QFileInfo::exists(webFolder + QStringLiteral("/marker.txt")), true);
  QVERIFY(QFileInfo::exists(stampPath(ConfigMgr2::ConfigDataType::Web)));
}

// The failure list is per-RUN, not cumulative: a second call on the SAME
// manager must empty it once the folder installs cleanly, otherwise the
// notification would keep reporting a healed folder.
void TestConfigMgr2::testExtraData_successfulRetryOnTheSameInstanceClearsTheFailureList() {
  resetInstalledExtraData();

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);

  const QString webFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Web);
  const QString blocker = webFolder + QStringLiteral("/marker.txt");
  QVERIFY(QDir().mkpath(blocker));

  ConfigMgr2 mgr(m_configService);
  mgr.setExtraDataSourceRootOverrideForTesting(fixture);
  mgr.init();
  mgr.initAfterQtAppStarted();
  QCOMPARE(mgr.extraDataCopyFailures().size(), 1);

  QVERIFY(QDir(blocker).removeRecursively());

  // Same object, second run.
  mgr.initAfterQtAppStarted();
  QVERIFY2(mgr.extraDataCopyFailures().isEmpty(), "the healed failure was not cleared");
}

// A missing/unregisterable bundle must fail ALL folders and install
// nothing. Falling through (as the old code did) would let a tolerant copy
// stamp empty folders as complete -- strictly worse than the old bug.
void TestConfigMgr2::testExtraData_missingBundleFailsEveryFolderAndInstallsNothing() {
  resetInstalledExtraData();

  ConfigMgr2 mgr(m_configService);
  // No source override, so ensureExtraData() tries the production
  // "app:vnote_extra.rcc" -- which is not deployed next to the test binary.
  mgr.init();
  mgr.initAfterQtAppStarted();

  QCOMPARE(mgr.extraDataCopyFailures().size(),
           static_cast<int>(sizeof(kExtraFolders) / sizeof(kExtraFolders[0])));
  for (const auto &failure : mgr.extraDataCopyFailures()) {
    QVERIFY(!failure.m_folderName.isEmpty());
    QVERIFY(failure.m_errorMessage.contains(QStringLiteral("vnote_extra.rcc")));
  }

  for (auto type : kExtraTypes) {
    QVERIFY2(
        !QFileInfo::exists(stampPath(type)),
        qPrintable(
            QStringLiteral("stamped without a bundle: %1").arg(mgr.getConfigDataFolder(type))));
  }
  QVERIFY(!QFileInfo::exists(mgr.getFileFromConfigFolder(QStringLiteral("docs/")) +
                             QLatin1String(FileUtils2::c_versionStampFileName)));
}

void TestConfigMgr2::testExtraData_userCssSurvivesInstallAndFailedRecovery_data() {
  QTest::addColumn<QString>("name");
  QTest::addColumn<QByteArray>("content");
  for (const auto &name : {QStringLiteral("user.css"), QStringLiteral("export.css")}) {
    QTest::newRow(qPrintable(name + QStringLiteral("-custom")))
        << name << QByteArray("body { max-width: 65%; margin-inline: auto; }");
    QTest::newRow(qPrintable(name + QStringLiteral("-empty"))) << name << QByteArray();
  }
}

void TestConfigMgr2::testExtraData_userCssSurvivesInstallAndFailedRecovery() {
  QFETCH(QString, name);
  QFETCH(QByteArray, content);
  resetInstalledExtraData();

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);

  const QString webFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Web);
  const QString userCss = webFolder + QStringLiteral("/css/") + name;

  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    mgr.initAfterQtAppStarted();
    QVERIFY(mgr.extraDataCopyFailures().isEmpty());
    // Seeded from the bundle on the initial install.
    QVERIFY(QFileInfo::exists(userCss));
  }

  // The user customizes it.
  {
    QFile file(userCss);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(content), content.size());
    file.close();
  }

  // Invalidate web/'s stamp so the next launch re-copies it, and make that
  // re-copy FAIL, i.e. the recovery scenario this whole feature exists for.
  {
    QFile stamp(stampPath(ConfigMgr2::ConfigDataType::Web));
    QVERIFY(stamp.open(QIODevice::WriteOnly | QIODevice::Truncate));
    stamp.write("0.0.1");
    stamp.close();
  }
  const QString blocker = webFolder + QStringLiteral("/marker.txt");
  QVERIFY(QFile::remove(blocker));
  QVERIFY(QDir().mkpath(blocker));

  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.extraDataCopyFailures().size(), 1);
  }

  QFile file(userCss);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), content);
  file.close();

  QVERIFY(QDir(blocker).removeRecursively());
  ConfigMgr2 healed(m_configService);
  healed.setExtraDataSourceRootOverrideForTesting(fixture);
  healed.init();
  healed.initAfterQtAppStarted();
  QVERIFY(healed.extraDataCopyFailures().isEmpty());
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), content);
}

// Pins the DELIBERATE decoupling: the data dump and the config migration are
// separate concerns, so a broken copy must NOT pin the config version to the
// old value forever (which would also re-run doVersionSpecificOverride on every
// launch). The per-folder stamp owns the retry instead.
void TestConfigMgr2::testExtraData_configVersionIsStampedEvenWhenACopyFailed() {
  resetInstalledExtraData();

  // Force a version change regardless of what previous runs persisted.
  QJsonObject metadata;
  metadata[QStringLiteral("version")] = QStringLiteral("0.0.1");
  QJsonObject mainConfig;
  mainConfig[QStringLiteral("metadata")] = metadata;
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"),
                                               mainConfig));

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);

  const QString webFolder = m_configMgr->getConfigDataFolder(ConfigMgr2::ConfigDataType::Web);
  const QString blocker = webFolder + QStringLiteral("/marker.txt");
  QVERIFY(QDir().mkpath(blocker));

  ConfigMgr2 mgr(m_configService);
  mgr.setExtraDataSourceRootOverrideForTesting(fixture);
  mgr.init();
  QVERIFY2(mgr.isVersionChanged(), "the fixture did not produce a version change");

  mgr.initAfterQtAppStarted();

  QCOMPARE(mgr.extraDataCopyFailures().size(), 1);
  QCOMPARE(mgr.getConfig().getVersion(), ConfigMgr2::getApplicationVersion());

  QVERIFY(QDir(blocker).removeRecursively());
}

// ============ In-place preview sources ============

using Sources = MarkdownEditorConfig::InplacePreviewSources;
using Source = MarkdownEditorConfig::InplacePreviewSource;

void TestConfigMgr2::testInplacePreviewSources_jsonRoundTripCarriesTable() {
  MainConfig config(m_configMgr);
  auto &mdConfig = config.getEditorConfig().getMarkdownEditorConfig();

  mdConfig.setInplacePreviewSources(Sources(Source::ImageLink | Source::Table));

  const auto json = mdConfig.toJson();
  const auto persisted = json.value(QStringLiteral("inplacePreviewSources")).toString();
  QVERIFY2(persisted.contains(QStringLiteral("table")), qPrintable(persisted));
  QVERIFY(!persisted.contains(QStringLiteral("math")));

  MainConfig reloaded(m_configMgr);
  auto &reloadedMd = reloaded.getEditorConfig().getMarkdownEditorConfig();
  reloadedMd.fromJson(json);
  QCOMPARE(reloadedMd.getInplacePreviewSources(), Sources(Source::ImageLink | Source::Table));
}

void TestConfigMgr2::testInplacePreviewSources_persistedStringWinsOverTheCppDefault() {
  MainConfig config(m_configMgr);
  auto &mdConfig = config.getEditorConfig().getMarkdownEditorConfig();

  // What every pre-4.4.4 installation has on disk.
  QJsonObject json = mdConfig.toJson();
  json[QStringLiteral("inplacePreviewSources")] = QStringLiteral("imagelink;codeblock;math");
  mdConfig.fromJson(json);

  QCOMPARE(mdConfig.getInplacePreviewSources(),
           Sources(Source::ImageLink | Source::CodeBlock | Source::Math));
}

void TestConfigMgr2::testTableMigration_addsTableAndKeepsOtherChoices() {
  MainConfig config(m_configMgr);
  auto &mdConfig = config.getEditorConfig().getMarkdownEditorConfig();

  // A user who kept image links but turned code blocks and math off.
  mdConfig.setInplacePreviewSources(Sources(Source::ImageLink));

  config.doVersionSpecificOverride(QStringLiteral("4.4.3"));

  QCOMPARE(mdConfig.getInplacePreviewSources(), Sources(Source::ImageLink | Source::Table));
}

void TestConfigMgr2::testTableMigration_leavesABlanketOptOutAlone() {
  MainConfig config(m_configMgr);
  auto &mdConfig = config.getEditorConfig().getMarkdownEditorConfig();

  mdConfig.setInplacePreviewSources(Sources(Source::NoInplacePreview));

  config.doVersionSpecificOverride(QStringLiteral("4.4.3"));

  QCOMPARE(mdConfig.getInplacePreviewSources(), Sources(Source::NoInplacePreview));
}

void TestConfigMgr2::testTableMigration_doesNotRunOnTheSameOrANewerVersion() {
  MainConfig config(m_configMgr);
  auto &mdConfig = config.getEditorConfig().getMarkdownEditorConfig();

  // A later upgrade must not re-enable what the user turned off on 4.4.4+.
  mdConfig.setInplacePreviewSources(Sources(Source::ImageLink));
  config.doVersionSpecificOverride(QStringLiteral("4.4.4"));
  QCOMPARE(mdConfig.getInplacePreviewSources(), Sources(Source::ImageLink));

  config.doVersionSpecificOverride(QStringLiteral("4.5.0"));
  QCOMPARE(mdConfig.getInplacePreviewSources(), Sources(Source::ImageLink));
}

void TestConfigMgr2::testUnitedEntryMigration_preservesCustomAliasesAndIsIdempotent() {
  MainConfig config(m_configMgr);
  auto &core = config.getCoreConfig();
  const QJsonObject customLower{{QStringLiteral("name"), QStringLiteral("n")},
                                {QStringLiteral("description"), QStringLiteral("My search")},
                                {QStringLiteral("value"), QStringLiteral("find --scope folder")}};
  const QJsonObject customUpper{{QStringLiteral("name"), QStringLiteral("N")},
                                {QStringLiteral("description"), QStringLiteral("My history")},
                                {QStringLiteral("value"), QStringLiteral("history")}};
  const QJsonObject customOther{{QStringLiteral("name"), QStringLiteral("mine")},
                                {QStringLiteral("value"), QStringLiteral("windows")}};
  core.setUnitedEntryAlias(QJsonArray{customLower, customUpper, customOther});

  // Already-upgraded 4.14.0 profiles still need the fix on their next version change.
  config.doVersionSpecificOverride(QStringLiteral("4.14.0"));
  const auto migrated = core.getUnitedEntryAlias();
  QCOMPARE(migrated.at(0).toObject(), customLower);
  QCOMPARE(migrated.at(1).toObject(), customUpper);
  QCOMPARE(migrated.at(2).toObject(), customOther);
  QMap<QString, QString> commands;
  for (const auto &alias : migrated) {
    const auto object = alias.toObject();
    const auto name = object.value(QStringLiteral("name")).toString();
    QVERIFY2(!commands.contains(name), qPrintable(name));
    commands.insert(name, object.value(QStringLiteral("value")).toString());
  }
  const QMap<QString, QString> expected{
      {QStringLiteral("n"), QStringLiteral("find --scope folder")},
      {QStringLiteral("N"), QStringLiteral("history")},
      {QStringLiteral("mine"), QStringLiteral("windows")},
      {QStringLiteral("g"), QStringLiteral("find --scope notebook --object content")},
      {QStringLiteral("G"), QStringLiteral("find --scope all_notebook --object content")},
      {QStringLiteral("b"), QStringLiteral("find --scope buffer --object content")},
      {QStringLiteral("f"), QStringLiteral("find --scope folder --object name")},
      {QStringLiteral("t"), QStringLiteral("find --scope notebook --object tag")},
      {QStringLiteral("T"), QStringLiteral("find --scope all_notebook --object tag")}};
  QCOMPARE(commands, expected);

  config.doVersionSpecificOverride(QStringLiteral("4.14.0"));
  QCOMPARE(core.getUnitedEntryAlias(), migrated);
  MainConfig reloaded(m_configMgr);
  reloaded.fromJson(config.toJson());
  QCOMPARE(reloaded.getCoreConfig().getUnitedEntryAlias(), migrated);
}

void TestConfigMgr2::testUnitedEntryMigration_preservesEmptyOptOut() {
  MainConfig config(m_configMgr);
  config.getCoreConfig().setUnitedEntryAlias(QJsonArray());
  config.doVersionSpecificOverride(QStringLiteral("4.14.0"));
  QVERIFY(config.getCoreConfig().getUnitedEntryAlias().isEmpty());
  MainConfig reloaded(m_configMgr);
  reloaded.fromJson(config.toJson());
  QVERIFY(reloaded.getCoreConfig().getUnitedEntryAlias().isEmpty());
}

void TestConfigMgr2::testUnitedEntryMigration_respectsVersionBoundary_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::newRow("migration-version") << QStringLiteral("4.14.1");
  QTest::newRow("newer-version") << QStringLiteral("4.15.0");
}

void TestConfigMgr2::testUnitedEntryMigration_respectsVersionBoundary() {
  QFETCH(QString, previousVersion);
  MainConfig config(m_configMgr);
  const QJsonArray aliases{QJsonObject{{QStringLiteral("name"), QStringLiteral("mine")},
                                       {QStringLiteral("value"), QStringLiteral("history")}}};
  config.getCoreConfig().setUnitedEntryAlias(aliases);
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(config.getCoreConfig().getUnitedEntryAlias(), aliases);
}

void TestConfigMgr2::testUnitedEntryMigration_persistsAndDoesNotRepeatOnRestart() {
  const auto original = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QJsonArray oldAliases{
      QJsonObject{{QStringLiteral("name"), QStringLiteral("n")},
                  {QStringLiteral("value"), QStringLiteral("find --scope notebook --object name")}},
      QJsonObject{
          {QStringLiteral("name"), QStringLiteral("g")},
          {QStringLiteral("value"), QStringLiteral("find --scope notebook --object content")}},
      QJsonObject{
          {QStringLiteral("name"), QStringLiteral("b")},
          {QStringLiteral("value"), QStringLiteral("find --scope buffer --object content")}}};
  const QJsonObject onDisk{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), QStringLiteral("4.13.0")}}},
      {QStringLiteral("core"), QJsonObject{{QStringLiteral("unitedEntry"),
                                            QJsonObject{{QStringLiteral("alias"), oldAliases}}}}}};
  QVERIFY(
      !m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), onDisk));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  QJsonArray migrated;
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getCoreConfig().getUnitedEntryAlias(), oldAliases);
    QVERIFY(mgr.isVersionChanged());
    mgr.initAfterQtAppStarted();
    migrated = mgr.getCoreConfig().getUnitedEntryAlias();
    QMap<QString, QString> added;
    for (int i = oldAliases.size(); i < migrated.size(); ++i) {
      const auto alias = migrated.at(i).toObject();
      const auto name = alias.value(QStringLiteral("name")).toString();
      QVERIFY(!added.contains(name));
      added.insert(name, alias.value(QStringLiteral("value")).toString());
    }
    const QMap<QString, QString> expectedAdded{
        {QStringLiteral("N"), QStringLiteral("find --scope all_notebook --object name")},
        {QStringLiteral("G"), QStringLiteral("find --scope all_notebook --object content")},
        {QStringLiteral("f"), QStringLiteral("find --scope folder --object name")},
        {QStringLiteral("t"), QStringLiteral("find --scope notebook --object tag")},
        {QStringLiteral("T"), QStringLiteral("find --scope all_notebook --object tag")}};
    QCOMPARE(added, expectedAdded);
  } // ConfigMgr2 flushes its pending write on destruction.
  {
    ConfigMgr2 reloaded(m_configService);
    reloaded.setExtraDataSourceRootOverrideForTesting(fixture);
    reloaded.init();
    QCOMPARE(reloaded.getCoreConfig().getUnitedEntryAlias(), migrated);
    QCOMPARE(reloaded.getConfig().getVersion(), ConfigMgr2::getApplicationVersion());
    QVERIFY(!reloaded.isVersionChanged());
    // Deliberately remove the newly supplied aliases after upgrading.
    reloaded.getCoreConfig().setUnitedEntryAlias(oldAliases);
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getUnitedEntryAlias(), oldAliases);
  }
}

void TestConfigMgr2::testUnitedEntryDescriptionMigration_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<bool>("migrates");
  QTest::newRow("previous-release") << QStringLiteral("4.15.2") << true;
  QTest::newRow("older-release") << QStringLiteral("4.14.1") << true;
  QTest::newRow("missing-version") << QString() << true;
  QTest::newRow("invalid-version") << QStringLiteral("unknown") << true;
  QTest::newRow("boundary") << QStringLiteral("4.15.3") << false;
  QTest::newRow("newer-version") << QStringLiteral("4.16.0") << false;
}

void TestConfigMgr2::testUnitedEntryDescriptionMigration() {
  QFETCH(QString, previousVersion);
  QFETCH(bool, migrates);
  MainConfig config(m_configMgr);
  auto &core = config.getCoreConfig();
  const auto defaults = core.getUnitedEntryAlias();
  QJsonArray aliases;
  for (const auto &value : defaults) {
    auto alias = value.toObject();
    alias.remove(QStringLiteral("description"));
    aliases.append(alias);
  }
  auto lower = aliases.at(0).toObject();
  lower.insert(QStringLiteral("extra"), QStringLiteral("keep"));
  aliases[0] = lower;
  auto customDescription = aliases.at(1).toObject();
  customDescription.insert(QStringLiteral("description"), QStringLiteral("My search"));
  aliases[1] = customDescription;
  auto customCommand = aliases.at(2).toObject();
  customCommand.insert(QStringLiteral("value"), QStringLiteral("history"));
  aliases[2] = customCommand;
  auto blank = aliases.at(3).toObject();
  blank.insert(QStringLiteral("description"), QString());
  aliases[3] = blank;
  auto nullDescription = aliases.at(4).toObject();
  nullDescription.insert(QStringLiteral("description"), QJsonValue::Null);
  aliases[4] = nullDescription;
  aliases.append(QJsonObject{
      {QStringLiteral("name"), QStringLiteral("B")},
      {QStringLiteral("value"), QStringLiteral("find --scope buffer --object content")}});
  auto expected = aliases;
  if (migrates) {
    for (const auto index : {0, 5, 6, 7}) {
      auto alias = expected.at(index).toObject();
      alias.insert(QStringLiteral("description"),
                   defaults.at(index).toObject().value(QStringLiteral("description")));
      expected[index] = alias;
    }
  }
  core.setUnitedEntryAlias(aliases);
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(core.getUnitedEntryAlias(), expected);
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(core.getUnitedEntryAlias(), expected);
  MainConfig reloaded(m_configMgr);
  reloaded.fromJson(config.toJson());
  QCOMPARE(reloaded.getCoreConfig().getUnitedEntryAlias(), expected);
  core.setUnitedEntryAlias(QJsonArray());
  config.doVersionSpecificOverride(previousVersion);
  QVERIFY(core.getUnitedEntryAlias().isEmpty());
}

void TestConfigMgr2::testUnitedEntryDescriptionMigration_persistsAndRestarts() {
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  const QJsonObject legacyAlias{
      {QStringLiteral("name"), QStringLiteral("n")},
      {QStringLiteral("value"), QStringLiteral("find --scope notebook --object name")}};
  const QJsonArray legacy{legacyAlias};
  auto describedAlias = legacyAlias;
  describedAlias.insert(QStringLiteral("description"),
                        QStringLiteral("Search for files by name in current notebook"));
  describedAlias.insert(QStringLiteral("list_all"), false);
  const QJsonArray described{describedAlias};
  const QJsonObject onDisk{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), QStringLiteral("4.15.1")}}},
      {QStringLiteral("core"), QJsonObject{{QStringLiteral("unitedEntry"),
                                            QJsonObject{{QStringLiteral("alias"), legacy}}}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", onDisk));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getCoreConfig().getUnitedEntryAlias(), legacy);
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getCoreConfig().getUnitedEntryAlias(), described);
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getUnitedEntryAlias(), described);
    describedAlias.insert(QStringLiteral("description"), QString());
    restarted.getCoreConfig().setUnitedEntryAlias(QJsonArray{describedAlias});
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getUnitedEntryAlias(), QJsonArray{describedAlias});
  }
}

void TestConfigMgr2::testUnitedEntryListAllMigration_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<bool>("migrates");
  QTest::newRow("current-release") << QStringLiteral("4.18.0") << true;
  QTest::newRow("older-release") << QStringLiteral("4.15.3") << true;
  QTest::newRow("missing-version") << QString() << true;
  QTest::newRow("invalid-version") << QStringLiteral("unknown") << true;
  QTest::newRow("boundary") << QStringLiteral("4.18.1") << false;
  QTest::newRow("newer-version") << QStringLiteral("4.19.0") << false;
}

void TestConfigMgr2::testUnitedEntryListAllMigration() {
  QFETCH(QString, previousVersion);
  QFETCH(bool, migrates);
  MainConfig config(m_configMgr);
  auto &core = config.getCoreConfig();
  const auto defaults = core.getUnitedEntryAlias();
  QJsonArray aliases;
  for (const auto &value : defaults) {
    auto alias = value.toObject();
    alias.remove(QStringLiteral("list_all"));
    aliases.append(alias);
  }
  // Extra field on default 'n' (index 0) must be preserved.
  auto lower = aliases.at(0).toObject();
  lower.insert(QStringLiteral("extra"), QStringLiteral("keep"));
  aliases[0] = lower;
  // Explicit list_all=true on 'N' (index 1) must be preserved.
  auto customTrue = aliases.at(1).toObject();
  customTrue.insert(QStringLiteral("list_all"), true);
  aliases[1] = customTrue;
  // Custom command on 'g' (index 2) must not be touched.
  auto customCommand = aliases.at(2).toObject();
  customCommand.insert(QStringLiteral("value"), QStringLiteral("history"));
  aliases[2] = customCommand;
  // Explicit list_all=false opt-out on 'G' (index 3) must be preserved.
  auto explicitFalse = aliases.at(3).toObject();
  explicitFalse.insert(QStringLiteral("list_all"), false);
  aliases[3] = explicitFalse;
  // Case-mismatched custom alias 'F' must not match default 'f'.
  aliases.append(
      QJsonObject{{QStringLiteral("name"), QStringLiteral("F")},
                  {QStringLiteral("value"), QStringLiteral("find --scope folder --object name")}});
  auto expected = aliases;
  if (migrates) {
    for (const auto index : {0, 4, 5, 6, 7}) {
      auto alias = expected.at(index).toObject();
      alias.insert(QStringLiteral("list_all"),
                   defaults.at(index).toObject().value(QStringLiteral("list_all")));
      expected[index] = alias;
    }
    // Verify 'f' (index 5) receives list_all=true while others receive false.
    QCOMPARE(expected.at(5).toObject().value(QStringLiteral("name")).toString(),
             QStringLiteral("f"));
    QCOMPARE(expected.at(5).toObject().value(QStringLiteral("list_all")).toBool(), true);
    QCOMPARE(expected.at(0).toObject().value(QStringLiteral("list_all")).toBool(), false);
  }
  core.setUnitedEntryAlias(aliases);
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(core.getUnitedEntryAlias(), expected);
  // Idempotent on repeated call.
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(core.getUnitedEntryAlias(), expected);
  MainConfig reloaded(m_configMgr);
  reloaded.fromJson(config.toJson());
  QCOMPARE(reloaded.getCoreConfig().getUnitedEntryAlias(), expected);
  // Explicit list_all=false opt-out on 'f' is preserved even when migrating.
  auto optedOutAliases = defaults;
  auto optedOutF = optedOutAliases.at(5).toObject();
  optedOutF.insert(QStringLiteral("list_all"), false);
  optedOutAliases[5] = optedOutF;
  core.setUnitedEntryAlias(optedOutAliases);
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(core.getUnitedEntryAlias(), optedOutAliases);
  // Empty alias list opt-out is preserved.
  core.setUnitedEntryAlias(QJsonArray());
  config.doVersionSpecificOverride(previousVersion);
  QVERIFY(core.getUnitedEntryAlias().isEmpty());
}

void TestConfigMgr2::testUnitedEntryListAllMigration_persistsAndRestarts() {
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  const QJsonObject legacyFolderAlias{
      {QStringLiteral("name"), QStringLiteral("f")},
      {QStringLiteral("description"), QStringLiteral("Search for files by name in current folder")},
      {QStringLiteral("value"), QStringLiteral("find --scope folder --object name")}};
  const QJsonArray legacy{legacyFolderAlias};
  auto migratedFolderAlias = legacyFolderAlias;
  migratedFolderAlias.insert(QStringLiteral("list_all"), true);
  const QJsonArray migrated{migratedFolderAlias};
  const QJsonObject onDisk{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), QStringLiteral("4.17.0")}}},
      {QStringLiteral("core"), QJsonObject{{QStringLiteral("unitedEntry"),
                                            QJsonObject{{QStringLiteral("alias"), legacy}}}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", onDisk));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getCoreConfig().getUnitedEntryAlias(), legacy);
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getCoreConfig().getUnitedEntryAlias(), migrated);
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getUnitedEntryAlias(), migrated);
    // User explicitly opts out after upgrading.
    migratedFolderAlias.insert(QStringLiteral("list_all"), false);
    restarted.getCoreConfig().setUnitedEntryAlias(QJsonArray{migratedFolderAlias});
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getUnitedEntryAlias(), QJsonArray{migratedFolderAlias});
  }
}

void TestConfigMgr2::testNativeSyntaxMigration_data() {
  QTest::addColumn<QString>("version");
  QTest::addColumn<bool>("enabled");
  QTest::addColumn<bool>("present");
  QTest::addColumn<bool>("migrated");
  QTest::newRow("enabled") << QStringLiteral("4.15.2") << true << true << true;
  QTest::newRow("disabled") << QStringLiteral("4.15.2") << false << true << true;
  QTest::newRow("missing") << QStringLiteral("4.15.2") << true << false << true;
  QTest::newRow("boundary") << QStringLiteral("4.15.3") << false << true << false;
  QTest::newRow("newer") << QStringLiteral("4.16.0") << true << true << false;
}

void TestConfigMgr2::testNativeSyntaxMigration() {
  QFETCH(QString, version);
  QFETCH(bool, enabled);
  QFETCH(bool, present);
  QFETCH(bool, migrated);
  const QJsonObject custom{{"name", "custom"},
                           {"enabled", false},
                           {"scripts", QJsonArray{"custom.js"}},
                           {"styles", QJsonArray{"custom.css"}}};
  const QJsonObject syntax{
      {"name", "prism"},
      {"enabled", enabled},
      {"scripts",
       QJsonArray{"before.js", "web/js/prism.js", "web/js/prism/prism.min.js", "after.js"}},
      {"styles", QJsonArray{"themes/pure/highlight.css", "mine/highlight.css",
                            "themes/vx-idea/code_highlight/highlight-dark.css"}}};
  QJsonArray groups{custom};
  if (present) {
    groups.append(syntax);
  }
  groups.append(QJsonObject{{"name", "codeblock_actions"},
                            {"enabled", true},
                            {"scripts", QJsonArray{"web/js/codeblockactions.js"}},
                            {"styles", QJsonArray{"custom-actions.css"}}});
  MainConfig config(m_configMgr);
  auto json = config.toJson();
  auto editor = json["editor"].toObject();
  auto markdown = editor["markdown_editor"].toObject();
  for (const auto *key : {"viewerResource", "exportResource"}) {
    auto resource = markdown[key].toObject();
    resource["resources"] = groups;
    markdown[key] = resource;
  }
  editor["markdown_editor"] = markdown;
  json["editor"] = editor;
  config.fromJson(json);
  config.doVersionSpecificOverride(version);
  const auto &md = config.getEditorConfig().getMarkdownEditorConfig();
  for (const auto *resource : {&md.getViewerResource(), &md.getExportResource()}) {
    const auto result = resource->toJson()["resources"].toArray();
    QCOMPARE(result.size(), groups.size());
    QCOMPARE(result.first(), groups.first());
    QCOMPARE(result.last(), groups.last());
    if (present && migrated) {
      const auto native = result.at(1).toObject();
      QCOMPARE(native["name"].toString(), QStringLiteral("codehighlight"));
      QCOMPARE(native["enabled"].toBool(), enabled);
      QCOMPARE(native["scripts"].toArray(),
               QJsonArray({"before.js", "web/js/codeblockhighlighter.js", "after.js"}));
      QCOMPARE(native["styles"].toArray(), QJsonArray({"mine/highlight.css"}));
    } else {
      QCOMPARE(result, groups);
    }
  }
  const auto once = config.toJson();
  config.doVersionSpecificOverride(version);
  QCOMPARE(config.toJson(), once);
  MainConfig fresh(m_configMgr);
  int nativeGroups = 0;
  for (const auto &group :
       fresh.getEditorConfig().getMarkdownEditorConfig().getViewerResource().m_resources) {
    if (group.m_name == QStringLiteral("codehighlight")) {
      ++nativeGroups;
      QVERIFY(group.m_enabled);
      QCOMPARE(group.m_scripts, QStringList({QStringLiteral("web/js/codeblockhighlighter.js")}));
    }
  }
  QCOMPARE(nativeGroups, 1);
}

void TestConfigMgr2::testLazyViewerLibsMigration() {
  const QJsonArray groups{
      QJsonObject{
          {"name", "flowchart.js"},
          {"enabled", false},
          {"scripts", QJsonArray{"custom-flow.js", "web/js/flowchart.js/raphael.min.js",
                                 "web/js/flowchart.js/flowchart.min.js", "web/js/flowchartjs.js"}},
          {"styles", QJsonArray{}}},
      QJsonObject{{"name", "turndown"},
                  {"enabled", true},
                  {"scripts", QJsonArray{"web/js/turndown/turndown.js",
                                         "web/js/turndown/turndown-plugin-gfm.js",
                                         "web/js/turndown.js", "custom-td.js"}},
                  {"styles", QJsonArray{}}},
      QJsonObject{{"name", "mark.js"},
                  {"enabled", true},
                  {"scripts", QJsonArray{"web/js/mark.js/mark.min.js", "web/js/markjs.js"}},
                  {"styles", QJsonArray{}}},
      QJsonObject{{"name", "standalone-custom"},
                  {"enabled", true},
                  {"scripts", QJsonArray{"web/js/mark.js/mark.min.js"}},
                  {"styles", QJsonArray{}}}};

  // Existing profiles (including same-version 4.16.0) strip the bundled lazy libraries on load.
  MainConfig config(m_configMgr);
  auto json = config.toJson();
  auto meta = json["metadata"].toObject();
  meta["version"] = ConfigMgr2::getApplicationVersion();
  json["metadata"] = meta;
  auto editor = json["editor"].toObject();
  auto markdown = editor["markdown_editor"].toObject();
  auto viewer = markdown["viewerResource"].toObject();
  viewer["resources"] = groups;
  markdown["viewerResource"] = viewer;
  editor["markdown_editor"] = markdown;
  json["editor"] = editor;
  config.fromJson(json);

  const auto result = config.getEditorConfig()
                          .getMarkdownEditorConfig()
                          .getViewerResource()
                          .toJson()["resources"]
                          .toArray();
  QCOMPARE(result.size(), groups.size());
  QCOMPARE(result.at(0).toObject()["enabled"].toBool(), false);
  QCOMPARE(result.at(0).toObject()["scripts"].toArray(),
           QJsonArray({"custom-flow.js", "web/js/flowchartjs.js"}));
  QCOMPARE(result.at(1).toObject()["scripts"].toArray(),
           QJsonArray({"web/js/turndown.js", "custom-td.js"}));
  QCOMPARE(result.at(2).toObject()["scripts"].toArray(), QJsonArray({"web/js/markjs.js"}));
  // Without the wrapper script present, custom usage is untouched.
  QCOMPARE(result.at(3), groups.at(3));

  // Idempotent on re-load.
  const auto persisted = config.toJson();
  MainConfig reloaded(m_configMgr);
  reloaded.fromJson(persisted);
  QCOMPARE(reloaded.toJson(), persisted);

  // Fresh defaults omit the lazy-loaded library scripts.
  MainConfig fresh(m_configMgr);
  QStringList freshScripts;
  for (const auto &group :
       fresh.getEditorConfig().getMarkdownEditorConfig().getViewerResource().m_resources) {
    freshScripts += group.m_scripts;
  }
  QVERIFY(freshScripts.contains(QStringLiteral("web/js/flowchartjs.js")));
  QVERIFY(freshScripts.contains(QStringLiteral("web/js/turndown.js")));
  QVERIFY(freshScripts.contains(QStringLiteral("web/js/markjs.js")));
  QVERIFY(!freshScripts.contains(QStringLiteral("web/js/flowchart.js/raphael.min.js")));
  QVERIFY(!freshScripts.contains(QStringLiteral("web/js/flowchart.js/flowchart.min.js")));
  QVERIFY(!freshScripts.contains(QStringLiteral("web/js/turndown/turndown.js")));
  QVERIFY(!freshScripts.contains(QStringLiteral("web/js/turndown/turndown-plugin-gfm.js")));
  QVERIFY(!freshScripts.contains(QStringLiteral("web/js/mark.js/mark.min.js")));
}

void TestConfigMgr2::testNativeSyntaxTheme_sessionPrecedence() {
  for (const bool explicitSelection : {false, true}) {
    auto option = ExportOption().toJson();
    option.remove(QStringLiteral("syntaxHighlightTheme"));
    option["syntaxHighlightStyleFile"] = QStringLiteral("old/highlight.css");
    option["renderingStyleFile"] = QStringLiteral("custom/page.css");
    if (explicitSelection) {
      option["syntaxHighlightTheme"] = QStringLiteral("Breeze Dark");
    }
    const QJsonArray commands{QJsonObject{{"name", "Mine"}, {"command", "tool %1 %3 %4 %5"}}};
    SessionConfig session(m_configMgr);
    session.fromJson(QJsonObject{
        {"export", QJsonObject{{"exportOption", option}, {"customOptions", commands}}}});
    QCOMPARE(session.getExportOption().m_syntaxHighlightTheme,
             explicitSelection ? QStringLiteral("Breeze Dark") : QString());
    QCOMPARE(session.getExportOption().m_renderingStyleFile, QStringLiteral("custom/page.css"));
    QCOMPARE(session.getCustomExportOptions().first().m_command,
             QStringLiteral("tool %1 %3 %4 %5"));
    const auto saved = session.toJson()["export"].toObject()["exportOption"].toObject();
    QVERIFY(saved.contains(QStringLiteral("syntaxHighlightTheme")));
    QVERIFY(!saved.contains(QStringLiteral("syntaxHighlightStyleFile")));
  }
}

void TestConfigMgr2::testNativeSyntaxMigration_persistenceAndRestart() {
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  MainConfig defaults(m_configMgr);
  auto main = defaults.toJson();
  main["metadata"] = QJsonObject{{"version", "4.15.2"}};
  auto editor = main["editor"].toObject();
  auto markdown = editor["markdown_editor"].toObject();
  const QJsonArray legacy{QJsonObject{
      {"name", "prism"}, {"enabled", false}, {"scripts", QJsonArray{"web/js/prism.js", "my.js"}}}};
  for (const auto *key : {"viewerResource", "exportResource"}) {
    auto resource = markdown[key].toObject();
    resource["resources"] = legacy;
    markdown[key] = resource;
  }
  editor["markdown_editor"] = markdown;
  main["editor"] = editor;
  auto option = ExportOption().toJson();
  option.remove(QStringLiteral("syntaxHighlightTheme"));
  option["syntaxHighlightStyleFile"] = QStringLiteral("themes/pure/highlight.css");
  const QJsonObject session{{"export", QJsonObject{{"exportOption", option}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", main));
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, "session", session));
  TempDirFixture temporary;
  QVERIFY(temporary.isValid());
  const auto resources = buildExtraDataFixture(temporary);
  QJsonObject migrated;
  {
    ConfigMgr2 manager(m_configService);
    manager.setExtraDataSourceRootOverrideForTesting(resources);
    manager.init();
    QVERIFY(manager.isVersionChanged());
    manager.initAfterQtAppStarted();
    migrated = manager.getEditorConfig().getMarkdownEditorConfig().toJson();
    QCOMPARE(migrated["viewerResource"]
                 .toObject()["resources"]
                 .toArray()
                 .first()
                 .toObject()["name"]
                 .toString(),
             QStringLiteral("codehighlight"));
    QVERIFY(manager.getSessionConfig().getExportOption().m_syntaxHighlightTheme.isEmpty());
  }
  const auto savedSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto savedOption = savedSession["export"].toObject()["exportOption"].toObject();
  QVERIFY(savedOption.contains(QStringLiteral("syntaxHighlightTheme")));
  QVERIFY(!savedOption.contains(QStringLiteral("syntaxHighlightStyleFile")));
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(resources);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().toJson(), migrated);
    restarted.getConfig().doVersionSpecificOverride(QStringLiteral("4.15.3"));
    QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().toJson(), migrated);
  }
}

void TestConfigMgr2::testDefaultOpenModeMigration_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<ViewWindowMode>("savedMode");
  QTest::addColumn<ViewWindowMode>("expectedMode");
  QTest::newRow("legacy-read") << QStringLiteral("4.14.4") << ViewWindowMode::Read
                               << ViewWindowMode::Edit;
  QTest::newRow("legacy-edit") << QStringLiteral("4.14.4") << ViewWindowMode::Edit
                               << ViewWindowMode::Edit;
  // Exercise the next upgrade directly while the application is still 4.15.0.
  QTest::newRow("previous-release")
      << QStringLiteral("4.15.0") << ViewWindowMode::Read << ViewWindowMode::Edit;
  QTest::newRow("missing-version") << QString() << ViewWindowMode::Read << ViewWindowMode::Edit;
  QTest::newRow("invalid-version")
      << QStringLiteral("unknown") << ViewWindowMode::Read << ViewWindowMode::Edit;
  QTest::newRow("boundary") << QStringLiteral("4.15.1") << ViewWindowMode::Read
                            << ViewWindowMode::Read;
  QTest::newRow("newer-version") << QStringLiteral("4.16.0") << ViewWindowMode::Read
                                 << ViewWindowMode::Read;
}

void TestConfigMgr2::testDefaultOpenModeMigration() {
  QFETCH(QString, previousVersion);
  QFETCH(ViewWindowMode, savedMode);
  QFETCH(ViewWindowMode, expectedMode);
  MainConfig config(m_configMgr);
  auto json = config.toJson();
  auto core = json.value(QStringLiteral("core")).toObject();
  core.insert(QStringLiteral("defaultOpenMode"),
              savedMode == ViewWindowMode::Edit ? QStringLiteral("edit") : QStringLiteral("read"));
  json.insert(QStringLiteral("core"), core);
  config.fromJson(json);
  QCOMPARE(config.getCoreConfig().getDefaultOpenMode(), savedMode);
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(config.getCoreConfig().getDefaultOpenMode(), expectedMode);
}

void TestConfigMgr2::testDefaultOpenModeMigration_persistsAndPreservesLaterChoice() {
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });
  const QJsonObject onDisk{{QStringLiteral("metadata"),
                            QJsonObject{{QStringLiteral("version"), QStringLiteral("4.14.4")}}},
                           {QStringLiteral("core"), QJsonObject{{QStringLiteral("defaultOpenMode"),
                                                                 QStringLiteral("read")}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", onDisk));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  const auto persistedMode = [this]() {
    return m_configService->getConfigByName(DataLocation::App, "vnotex")
        .value(QStringLiteral("core"))
        .toObject()
        .value(QStringLiteral("defaultOpenMode"))
        .toString();
  };
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getCoreConfig().getDefaultOpenMode(), ViewWindowMode::Read);
    QVERIFY(mgr.isVersionChanged());
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getCoreConfig().getDefaultOpenMode(), ViewWindowMode::Edit);
    QTRY_COMPARE(persistedMode(), QStringLiteral("edit"));
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getDefaultOpenMode(), ViewWindowMode::Edit);
    restarted.getCoreConfig().setDefaultOpenMode(ViewWindowMode::Read);
    QTRY_COMPARE(persistedMode(), QStringLiteral("read"));
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getDefaultOpenMode(), ViewWindowMode::Read);
  }
}

void TestConfigMgr2::testAlignTableSource_jsonRoundTripAndAbsentKeyDefault() {
  MainConfig config(m_configMgr);
  auto &mdConfig = config.getEditorConfig().getMarkdownEditorConfig();

  QVERIFY2(!mdConfig.getAlignTableSourceEnabled(), "aligned table source must default to off");

  mdConfig.setAlignTableSourceEnabled(true);
  QJsonObject json = mdConfig.toJson();
  QCOMPARE(json.value(QStringLiteral("alignTableSource")).toBool(), true);

  MainConfig reloaded(m_configMgr);
  auto &reloadedMd = reloaded.getEditorConfig().getMarkdownEditorConfig();
  reloadedMd.fromJson(json);
  QCOMPARE(reloadedMd.getAlignTableSourceEnabled(), true);

  // An existing vnotex.json has no such key; it must read back as off.
  json.remove(QStringLiteral("alignTableSource"));
  reloadedMd.fromJson(json);
  QCOMPARE(reloadedMd.getAlignTableSourceEnabled(), false);
}

void TestConfigMgr2::testHeadingFolding_defaultsMergeAndRoundTrip() {
  MainConfig defaults(m_configMgr);
  auto &defaultMd = defaults.getEditorConfig().getMarkdownEditorConfig();
  QVERIFY(defaultMd.getHeadingFoldingEnabled());
  QCOMPARE(defaultMd.toJson().value(QStringLiteral("headingFolding")).toBool(), true);

  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("headingFolding")};
  const QJsonObject loaded = loadThroughMergePath(withoutKeyAt(defaults.toJson(), path));
  QVERIFY(!loaded.isEmpty());
  QCOMPARE(valueAt(loaded, path).toBool(), true);

  defaultMd.setHeadingFoldingEnabled(false);
  const QJsonObject json = defaultMd.toJson();
  QCOMPARE(json.value(QStringLiteral("headingFolding")).toBool(), false);

  MainConfig reloaded(m_configMgr);
  auto &reloadedMd = reloaded.getEditorConfig().getMarkdownEditorConfig();
  reloadedMd.fromJson(json);
  QCOMPARE(reloadedMd.getHeadingFoldingEnabled(), false);
}

void TestConfigMgr2::testInactiveReaderTimeoutMinutes_roundTripAndNormalization() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("inactiveReaderTimeoutMinutes")};
  MainConfig defaults(m_configMgr);
  QCOMPARE(defaults.getEditorConfig().getMarkdownEditorConfig().getInactiveReaderTimeoutMinutes(),
           5);
  const auto defaultsJson = defaults.toJson();
  QCOMPARE(valueAt(defaultsJson, path), QJsonValue(5));
  const auto legacy = loadThroughMergePath(withoutKeyAt(defaultsJson, path));
  QCOMPARE(valueAt(legacy, path), QJsonValue(5));

  struct Case {
    int m_input;
    int m_expected;
  };
  const Case cases[]{{0, 0}, {12, 12}, {-1, 0}, {1441, 1440}};
  for (const auto &testCase : cases) {
    const QJsonObject onDisk{
        {path[0], QJsonObject{{path[1], QJsonObject{{path[2], testCase.m_input}}}}}};
    const auto loaded = loadThroughMergePath(onDisk);
    QCOMPARE(valueAt(loaded, path), QJsonValue(testCase.m_expected));
    {
      ConfigMgr2 restarted(m_configService);
      restarted.init();
      QCOMPARE(
          restarted.getEditorConfig().getMarkdownEditorConfig().getInactiveReaderTimeoutMinutes(),
          testCase.m_expected);
    }

    // Start from the default so the setter exercises the normal pending-write path.
    QCOMPARE(valueAt(loadThroughMergePath(defaultsJson), path), QJsonValue(5));
    {
      ConfigMgr2 settings(m_configService);
      settings.init();
      auto &markdown = settings.getEditorConfig().getMarkdownEditorConfig();
      markdown.setInactiveReaderTimeoutMinutes(testCase.m_input);
      QCOMPARE(markdown.getInactiveReaderTimeoutMinutes(), testCase.m_expected);
      // Destruction flushes the pending write, as at application shutdown.
    }
    const auto persisted =
        m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
    QCOMPARE(valueAt(persisted, path), QJsonValue(testCase.m_expected));
    QCOMPARE(valueAt(loadThroughMergePath(persisted), path), QJsonValue(testCase.m_expected));
  }
}

void TestConfigMgr2::testConcealmentMode_ignoresOldPreferencesAndNormalizes() {
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("concealmentMode")};
  MainConfig defaults(m_configMgr);
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaults.toJson(), path));
  QCOMPARE(valueAt(loaded, path), QJsonValue(QStringLiteral("aggressive")));

  for (const bool destinations : {false, true}) {
    for (const bool markers : {false, true}) {
      QJsonObject markdown{{QStringLiteral("concealment"), destinations},
                           {QStringLiteral("concealMarkdownMarkers"), markers}};
      const auto legacy =
          loadThroughMergePath(QJsonObject{{path[0], QJsonObject{{path[1], markdown}}}});
      QCOMPARE(valueAt(legacy, path), QJsonValue(QStringLiteral("aggressive")));
      const auto normalized = valueAt(legacy, {path[0], path[1]}).toObject();
      QVERIFY(!normalized.contains(QStringLiteral("concealment")));
      QVERIFY(!normalized.contains(QStringLiteral("concealMarkdownMarkers")));
      {
        ConfigMgr2 restarted(m_configService);
        restarted.init();
        QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(),
                 Mode::Aggressive);
      }

      // Old booleans cannot override an explicit choice of the new mode, either.
      for (const auto mode : {Mode::Passive, Mode::Moderate}) {
        const auto token =
            mode == Mode::Passive ? QStringLiteral("passive") : QStringLiteral("moderate");
        markdown[path[2]] = token;
        const auto explicitMode =
            loadThroughMergePath(QJsonObject{{path[0], QJsonObject{{path[1], markdown}}}});
        QCOMPARE(valueAt(explicitMode, path), QJsonValue(token));
        ConfigMgr2 restarted(m_configService);
        restarted.init();
        QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(), mode);
      }
    }
  }

  const auto mixedCase = loadThroughMergePath(QJsonObject{
      {path[0], QJsonObject{{path[1], QJsonObject{{path[2], QStringLiteral("MoDeRaTe")}}}}}});
  QCOMPARE(valueAt(mixedCase, path), QJsonValue(QStringLiteral("moderate")));
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(),
             Mode::Moderate);
  }

  for (const auto &invalid : {QJsonValue(QJsonValue::Null), QJsonValue(true), QJsonValue(42),
                              QJsonValue(QString()), QJsonValue(QStringLiteral("unknown")),
                              QJsonValue(QJsonArray()), QJsonValue(QJsonObject())}) {
    const auto normalized = loadThroughMergePath(
        QJsonObject{{path[0], QJsonObject{{path[1], QJsonObject{{path[2], invalid}}}}}});
    QCOMPARE(valueAt(normalized, path), QJsonValue(QStringLiteral("aggressive")));
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(),
             Mode::Aggressive);
  }
}

void TestConfigMgr2::testConcealmentMode_persistsAllModes() {
  using Mode = MarkdownEditorConfig::ConcealmentMode;
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("concealmentMode")};
  MainConfig defaults(m_configMgr);
  QVERIFY(!loadThroughMergePath(defaults.toJson()).isEmpty());
  struct Case {
    Mode m_input;
    Mode m_expected;
    QString m_serialized;
  };
  const Case cases[]{{Mode::None, Mode::None, QStringLiteral("none")},
                     {Mode::Passive, Mode::Passive, QStringLiteral("passive")},
                     {Mode::Moderate, Mode::Moderate, QStringLiteral("moderate")},
                     {Mode::Aggressive, Mode::Aggressive, QStringLiteral("aggressive")},
                     {static_cast<Mode>(-1), Mode::Aggressive, QStringLiteral("aggressive")}};
  for (const auto &testCase : cases) {
    {
      ConfigMgr2 settings(m_configService);
      settings.init();
      auto &markdown = settings.getEditorConfig().getMarkdownEditorConfig();
      markdown.setConcealmentMode(testCase.m_input);
      QCOMPARE(markdown.getConcealmentMode(), testCase.m_expected);
      // Destruction flushes the normal pending write, as at application shutdown.
    }
    const auto persisted =
        m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
    QCOMPARE(valueAt(persisted, path), QJsonValue(testCase.m_serialized));
    const auto persistedMarkdown = valueAt(persisted, {path[0], path[1]}).toObject();
    QVERIFY(!persistedMarkdown.contains(QStringLiteral("concealment")));
    QVERIFY(!persistedMarkdown.contains(QStringLiteral("concealMarkdownMarkers")));
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QCOMPARE(restarted.getEditorConfig().getMarkdownEditorConfig().getConcealmentMode(),
             testCase.m_expected);
    QCOMPARE(valueAt(restarted.getConfig().toJson(), path), QJsonValue(testCase.m_serialized));
  }
}

void TestConfigMgr2::testTodoEditor_sortOrderPersistence() {
  const auto original = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("todoEditor"),
                         QStringLiteral("sortOrder")};
  const auto loaded = loadThroughMergePath(QJsonObject());
  QCOMPARE(valueAt(loaded, path), QJsonValue(QStringLiteral("manual")));
  const struct {
    TodoSortOrder m_order;
    const char *m_name;
  } cases[] = {{TodoSortOrder::Importance, "importance"},
               {TodoSortOrder::DueDate, "dueDate"},
               {TodoSortOrder::Title, "title"},
               {TodoSortOrder::AddedToMyDay, "addedToMyDay"},
               {TodoSortOrder::CreationDate, "creationDate"},
               {TodoSortOrder::Manual, "manual"}};
  for (const auto &entry : cases) {
    {
      ConfigMgr2 settings(m_configService);
      settings.init();
      settings.getEditorConfig().getTodoEditorConfig().setSortOrder(entry.m_order);
      // Shutdown flushes the preference even before the debounce timer fires.
    }
    const auto persisted = m_configService->getConfigByName(DataLocation::App, "vnotex");
    QCOMPARE(valueAt(persisted, path), QJsonValue(QString::fromLatin1(entry.m_name)));
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QCOMPARE(restarted.getEditorConfig().getTodoEditorConfig().getSortOrder(), entry.m_order);
  }
}

void TestConfigMgr2::testTodoEditor_invalidSortOrder() {
  const auto original = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("todoEditor"),
                         QStringLiteral("sortOrder")};
  for (const auto &invalid :
       {QJsonValue(), QJsonValue(QStringLiteral("unknown")), QJsonValue(2), QJsonValue(true),
        QJsonValue(QJsonArray()), QJsonValue(QJsonObject())}) {
    const auto normalized = loadThroughMergePath(
        QJsonObject{{path[0], QJsonObject{{path[1], QJsonObject{{path[2], invalid}}}}}});
    QCOMPARE(valueAt(normalized, path), QJsonValue(QStringLiteral("manual")));
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QCOMPARE(restarted.getEditorConfig().getTodoEditorConfig().getSortOrder(),
             TodoSortOrder::Manual);
  }
}

void TestConfigMgr2::testAlwaysOpenNotesInNewTabs_defaultsMergeAndPersistedOptOut() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("core"), QStringLiteral("alwaysOpenNotesInNewTabs")};
  MainConfig defaults(m_configMgr);
  QCOMPARE(valueAt(loadThroughMergePath(withoutKeyAt(defaults.toJson(), path)), path),
           QJsonValue(true));
  for (const auto &invalid :
       {QJsonValue(QJsonValue::Null), QJsonValue(0), QJsonValue(QStringLiteral("false"))}) {
    QCOMPARE(valueAt(loadThroughMergePath(QJsonObject{{path[0], QJsonObject{{path[1], invalid}}}}),
                     path),
             QJsonValue(true));
  }
  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    QVERIFY(settings.getCoreConfig().getAlwaysOpenNotesInNewTabs());
    settings.getCoreConfig().setAlwaysOpenNotesInNewTabs(false);
  }
  const auto persisted =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QCOMPARE(valueAt(persisted, path), QJsonValue(false));
  QCOMPARE(valueAt(loadThroughMergePath(persisted), path), QJsonValue(false));
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  QVERIFY(!restarted.getCoreConfig().getAlwaysOpenNotesInNewTabs());
}

void TestConfigMgr2::testAutoTagCompletion_mergeAndPersistedOptOut() {
  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("autoTagCompletion")};
  MainConfig defaults(m_configMgr);
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaults.toJson(), path));
  QCOMPARE(valueAt(loaded, path), QJsonValue(true));
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    mgr.getEditorConfig().getMarkdownEditorConfig().setAutoTagCompletionEnabled(false);
  }
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  QVERIFY(!restarted.getEditorConfig().getMarkdownEditorConfig().getAutoTagCompletionEnabled());
}

void TestConfigMgr2::testAutoSectionNumber_defaultsMergeAndPersistedOptIn() {
  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("autoSectionNumber")};
  MainConfig defaults(m_configMgr);
  const auto defaultsJson = defaults.toJson();
  QCOMPARE(valueAt(defaultsJson, path), QJsonValue(false));
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaultsJson, path));
  QCOMPARE(valueAt(loaded, path), QJsonValue(false));

  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    auto &editor = mgr.getConfig().getEditorConfig();
    auto &markdown = editor.getMarkdownEditorConfig();
    QVERIFY(!markdown.getAutoSectionNumberEnabled());
    QVERIFY(!markdown.getAutoSectionNumberInEditModeEnabled());
    QVERIFY(mgr.getConfig().getWidgetConfig().getOutlineAutoSectionNumberEnabled());
    markdown.setAutoSectionNumberEnabled(true);
    // Destruction flushes the normal pending config write, as at application shutdown.
  }

  const auto persisted =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QCOMPARE(valueAt(persisted, path), QJsonValue(true));
  const auto merged = loadThroughMergePath(persisted);
  QCOMPARE(valueAt(merged, path), QJsonValue(true));
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  QVERIFY(restarted.getConfig()
              .getEditorConfig()
              .getMarkdownEditorConfig()
              .getAutoSectionNumberEnabled());
}

void TestConfigMgr2::testEditSectionNumber_mergeAndIndependentPersistence() {
  const QStringList editPath{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                             QStringLiteral("autoSectionNumberInEditMode")};
  const QStringList readPath{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                             QStringLiteral("autoSectionNumber")};
  MainConfig defaults(m_configMgr);
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaults.toJson(), editPath));
  QCOMPARE(valueAt(loaded, editPath), QJsonValue(false));

  struct State {
    bool m_edit;
    bool m_read;
  };
  const State states[]{{true, false}, {false, true}, {true, true}, {false, false}};
  for (const auto &state : states) {
    {
      ConfigMgr2 mgr(m_configService);
      mgr.init();
      auto &markdown = mgr.getConfig().getEditorConfig().getMarkdownEditorConfig();
      const bool readBefore = markdown.getAutoSectionNumberEnabled();
      markdown.setAutoSectionNumberInEditModeEnabled(state.m_edit);
      QCOMPARE(markdown.getAutoSectionNumberEnabled(), readBefore);
      markdown.setAutoSectionNumberEnabled(state.m_read);
      QCOMPARE(markdown.getAutoSectionNumberInEditModeEnabled(), state.m_edit);
    }
    const auto persisted =
        m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
    QCOMPARE(valueAt(persisted, editPath), QJsonValue(state.m_edit));
    QCOMPARE(valueAt(persisted, readPath), QJsonValue(state.m_read));
    const auto merged = loadThroughMergePath(persisted);
    QCOMPARE(valueAt(merged, editPath), QJsonValue(state.m_edit));
    QCOMPARE(valueAt(merged, readPath), QJsonValue(state.m_read));
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    const auto &markdown = restarted.getConfig().getEditorConfig().getMarkdownEditorConfig();
    QCOMPARE(markdown.getAutoSectionNumberInEditModeEnabled(), state.m_edit);
    QCOMPARE(markdown.getAutoSectionNumberEnabled(), state.m_read);
  }
}

void TestConfigMgr2::testSectionNumberPattern_mergeNormalizationAndPersistence_data() {
  QTest::addColumn<QString>("input");
  QTest::addColumn<QString>("expected");
  QTest::newRow("no-suffix") << QStringLiteral("1.1") << QStringLiteral("1.1");
  QTest::newRow("dot-suffix") << QStringLiteral("1.1.") << QStringLiteral("1.1.");
  QTest::newRow("parenthesis-suffix") << QStringLiteral("1.1)") << QStringLiteral("1.1)");
  QTest::newRow("unknown") << QStringLiteral("I.II") << QStringLiteral("1.1.");
  QTest::newRow("empty") << QString() << QStringLiteral("1.1.");
}

void TestConfigMgr2::testSectionNumberPattern_mergeNormalizationAndPersistence() {
  QFETCH(QString, input);
  QFETCH(QString, expected);
  const QStringList path{QStringLiteral("editor"), QStringLiteral("core"),
                         QStringLiteral("sectionNumberPattern")};
  const QJsonObject onDisk{
      {QStringLiteral("editor"),
       QJsonObject{{QStringLiteral("core"),
                    QJsonObject{{QStringLiteral("sectionNumberPattern"), input}}}}}};
  const auto loaded = loadThroughMergePath(onDisk);
  QCOMPARE(valueAt(loaded, path).toString(), expected);

  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    auto &editor = mgr.getConfig().getEditorConfig();
    QCOMPARE(editor.getSectionNumberPattern(), expected);
    // Start from another valid pattern so normalization in the setter is also observable.
    editor.setSectionNumberPattern(expected == QStringLiteral("1.1") ? QStringLiteral("1.1)")
                                                                     : QStringLiteral("1.1"));
    editor.setSectionNumberPattern(input);
    QCOMPARE(editor.getSectionNumberPattern(), expected);
  }

  const auto persisted =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QCOMPARE(valueAt(persisted, path).toString(), expected);
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  QCOMPARE(restarted.getConfig().getEditorConfig().getSectionNumberPattern(), expected);
}

void TestConfigMgr2::testDetectHeading1ForSectionNumber_mergeAndPersistedOptOut() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QStringList path{QStringLiteral("editor"), QStringLiteral("core"),
                         QStringLiteral("detectHeading1ForSectionNumber")};
  MainConfig defaults(m_configMgr);
  const auto loaded = loadThroughMergePath(withoutKeyAt(defaults.toJson(), path));
  QCOMPARE(valueAt(loaded, path), QJsonValue(true));

  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    QVERIFY(settings.getEditorConfig().getDetectHeading1ForSectionNumber());
    settings.getEditorConfig().setDetectHeading1ForSectionNumber(false);
    // Destruction flushes the normal pending write, as at application shutdown.
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QVERIFY(!restarted.getEditorConfig().getDetectHeading1ForSectionNumber());
    restarted.getEditorConfig().setDetectHeading1ForSectionNumber(true);
  }
  ConfigMgr2 restored(m_configService);
  restored.init();
  QVERIFY(restored.getEditorConfig().getDetectHeading1ForSectionNumber());
}

void TestConfigMgr2::testOutlineAutoSectionNumber_migrationAndPersistence_data() {
  QTest::addColumn<QJsonObject>("widget");
  QTest::addColumn<bool>("expected");
  QTest::newRow("missing-default") << QJsonObject() << true;
  QTest::newRow("legacy-enabled") << QJsonObject{{QStringLiteral("outlineSectionNumberEnabled"),
                                                  true}}
                                  << true;
  QTest::newRow("legacy-disabled")
      << QJsonObject{{QStringLiteral("outlineSectionNumberEnabled"), false}} << false;
  QTest::newRow("nonboolean-legacy-ignored")
      << QJsonObject{{QStringLiteral("outlineSectionNumberEnabled"), 1}} << true;
  QTest::newRow("new-false-wins")
      << QJsonObject{{QStringLiteral("outlineSectionNumberEnabled"), true},
                     {QStringLiteral("outlineAutoSectionNumberEnabled"), false}}
      << false;
}

void TestConfigMgr2::testOutlineAutoSectionNumber_migrationAndPersistence() {
  QFETCH(QJsonObject, widget);
  QFETCH(bool, expected);
  widget[QStringLiteral("outlineSectionNumberBaseLevel")] = 4;
  const auto loaded = loadThroughMergePath(QJsonObject{{QStringLiteral("widget"), widget}});
  const auto loadedWidget = loaded.value(QStringLiteral("widget")).toObject();
  QCOMPARE(loadedWidget.value(QStringLiteral("outlineAutoSectionNumberEnabled")),
           QJsonValue(expected));
  QVERIFY(!loadedWidget.contains(QStringLiteral("outlineSectionNumberEnabled")));
  QVERIFY(!loadedWidget.contains(QStringLiteral("outlineSectionNumberBaseLevel")));

  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    QCOMPARE(mgr.getConfig().getWidgetConfig().getOutlineAutoSectionNumberEnabled(), expected);
    // Migration is saved with the next normal config update, not by init() alone.
    mgr.getConfig().update();
  }

  const auto persisted =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto persistedWidget = persisted.value(QStringLiteral("widget")).toObject();
  QCOMPARE(persistedWidget.value(QStringLiteral("outlineAutoSectionNumberEnabled")),
           QJsonValue(expected));
  QVERIFY(!persistedWidget.contains(QStringLiteral("outlineSectionNumberEnabled")));
  QVERIFY(!persistedWidget.contains(QStringLiteral("outlineSectionNumberBaseLevel")));
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  QCOMPARE(restarted.getConfig().getWidgetConfig().getOutlineAutoSectionNumberEnabled(), expected);
}

void TestConfigMgr2::testInputMode_migrationAndPersistence_data() {
  using Mode = EditorConfig::InputMode;
  QTest::addColumn<QJsonValue>("legacy");
  QTest::addColumn<QJsonValue>("global");
  QTest::addColumn<int>("expected");
  QTest::addColumn<QString>("token");
  const QJsonValue missing(QJsonValue::Undefined);
  const QJsonValue null(QJsonValue::Null);
  const QJsonValue normal(QStringLiteral("normal"));
  const QJsonValue vi(QStringLiteral("vi"));
  const QJsonValue vscode(QStringLiteral("vscode"));
  QTest::newRow("legacy-normal") << normal << missing << int(Mode::NormalMode)
                                 << QStringLiteral("normal");
  QTest::newRow("legacy-vi") << vi << missing << int(Mode::ViMode) << QStringLiteral("vi");
  QTest::newRow("legacy-vscode") << vscode << missing << int(Mode::VscodeMode)
                                 << QStringLiteral("vscode");
  QTest::newRow("legacy-case-insensitive")
      << QJsonValue(QStringLiteral("VI")) << missing << int(Mode::ViMode) << QStringLiteral("vi");
  QTest::newRow("global-normal-wins")
      << vi << normal << int(Mode::NormalMode) << QStringLiteral("normal");
  QTest::newRow("global-vi-wins") << normal << vi << int(Mode::ViMode) << QStringLiteral("vi");
  QTest::newRow("global-vscode-wins")
      << vi << vscode << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("global-null-wins")
      << vi << null << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("missing-default")
      << missing << missing << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("legacy-unknown") << QJsonValue(QStringLiteral("unknown")) << missing
                                  << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("legacy-not-a-string")
      << QJsonValue(42) << missing << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("legacy-null") << null << missing << int(Mode::VscodeMode)
                               << QStringLiteral("vscode");
  QTest::newRow("global-unknown-wins") << normal << QJsonValue(QStringLiteral("unknown"))
                                       << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("global-empty-wins")
      << vi << QJsonValue(QString()) << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("global-number-wins")
      << vi << QJsonValue(42) << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("global-bool-wins")
      << vi << QJsonValue(false) << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("global-array-wins")
      << vi << QJsonValue(QJsonArray()) << int(Mode::VscodeMode) << QStringLiteral("vscode");
  QTest::newRow("global-object-wins")
      << vi << QJsonValue(QJsonObject()) << int(Mode::VscodeMode) << QStringLiteral("vscode");
}

void TestConfigMgr2::testInputMode_migrationAndPersistence() {
  using Mode = EditorConfig::InputMode;
  QFETCH(QJsonValue, legacy);
  QFETCH(QJsonValue, global);
  QFETCH(int, expected);
  QFETCH(QString, token);
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  QJsonObject text{{QStringLiteral("tabStopWidth"), 8}};
  QJsonObject core;
  if (!legacy.isUndefined()) {
    text[QStringLiteral("inputMode")] = legacy;
  }
  if (!global.isUndefined()) {
    core[QStringLiteral("inputMode")] = global;
  }
  // Relocation must also work for profiles already stamped with the current version.
  const QJsonObject onDisk{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), ConfigMgr2::getApplicationVersion()}}},
      {QStringLiteral("editor"),
       QJsonObject{{QStringLiteral("core"), core}, {QStringLiteral("text_editor"), text}}}};
  const QStringList globalPath{QStringLiteral("editor"), QStringLiteral("core"),
                               QStringLiteral("inputMode")};
  const QStringList legacyPath{QStringLiteral("editor"), QStringLiteral("text_editor"),
                               QStringLiteral("inputMode")};
  const auto loaded = loadThroughMergePath(onDisk);
  QCOMPARE(valueAt(loaded, globalPath), QJsonValue(token));
  QVERIFY(valueAt(loaded, legacyPath).isUndefined());

  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    QVERIFY(!settings.isVersionChanged());
    const auto &editor = settings.getEditorConfig();
    QCOMPARE(int(editor.getInputMode()), expected);
    QCOMPARE(int(editor.getTextEditorConfig().getInputMode()), expected);
    QCOMPARE(int(editor.getMarkdownEditorConfig().getTextEditorConfig().getInputMode()), expected);
    QCOMPARE(editor.getTextEditorConfig().getTabStopWidth(), 8);
    // init() only normalizes in memory; the next ordinary update persists the relocation.
    settings.getConfig().update();
  }
  const auto persisted =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QCOMPARE(valueAt(persisted, globalPath), QJsonValue(token));
  QVERIFY(valueAt(persisted, legacyPath).isUndefined());

  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    auto &editor = restarted.getEditorConfig();
    const auto &textConfig = editor.getTextEditorConfig();
    const auto &markdownTextConfig = editor.getMarkdownEditorConfig().getTextEditorConfig();
    QCOMPARE(int(editor.getInputMode()), expected);
    QCOMPARE(int(textConfig.getInputMode()), expected);
    QCOMPARE(int(markdownTextConfig.getInputMode()), expected);
    QCOMPARE(textConfig.getTabStopWidth(), 8);
    // Existing consumers see every global change, without reloading or copying config state.
    for (const auto mode : {Mode::NormalMode, Mode::ViMode, Mode::VscodeMode}) {
      editor.setInputMode(mode);
      QCOMPARE(editor.getInputMode(), mode);
      QCOMPARE(textConfig.getInputMode(), mode);
      QCOMPARE(markdownTextConfig.getInputMode(), mode);
      QVERIFY(!textConfig.toJson().contains(QStringLiteral("inputMode")));
    }
    // Destruction flushes the normal pending setter write; no timer waits are needed.
  }
  const auto changed =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QCOMPARE(valueAt(changed, globalPath), QJsonValue(QStringLiteral("vscode")));
  QVERIFY(valueAt(changed, legacyPath).isUndefined());
  ConfigMgr2 reloaded(m_configService);
  reloaded.init();
  const auto &editor = reloaded.getEditorConfig();
  QCOMPARE(editor.getInputMode(), Mode::VscodeMode);
  QCOMPARE(editor.getTextEditorConfig().getInputMode(), Mode::VscodeMode);
  QCOMPARE(editor.getMarkdownEditorConfig().getTextEditorConfig().getInputMode(), Mode::VscodeMode);
}

void TestConfigMgr2::testMathRenderer_mergeNormalizationAndPersistence() {
  MainConfig config(m_configMgr);
  auto &md = config.getEditorConfig().getMarkdownEditorConfig();
  const QString overrideScript = QStringLiteral("https://example.test/tex-svg.js");
  md.setMathJaxScript(overrideScript);
  const QStringList section{QStringLiteral("editor"), QStringLiteral("markdown_editor")};
  const QStringList rendererPath = section + QStringList{QStringLiteral("mathRenderer")};
  const QStringList scriptPath = section + QStringList{QStringLiteral("mathJaxScript")};

  const auto legacy = loadThroughMergePath(withoutKeyAt(config.toJson(), rendererPath));
  QCOMPARE(valueAt(legacy, rendererPath).toString(), QStringLiteral("katex"));
  QCOMPARE(valueAt(legacy, scriptPath).toString(), overrideScript);

  md.setMathRenderer(QStringLiteral("MathJax"));
  const auto saved = loadThroughMergePath(config.toJson());
  const auto reloaded = loadThroughMergePath(saved);
  QCOMPARE(valueAt(reloaded, rendererPath).toString(), QStringLiteral("mathjax"));
  QCOMPARE(valueAt(reloaded, scriptPath).toString(), overrideScript);

  const QVector<QJsonValue> inputs{QStringLiteral("MaThJaX"),    QStringLiteral("TyPsT"),
                                   QStringLiteral("untrusted'"), QString(),
                                   QJsonValue(QJsonValue::Null), QJsonValue(42)};
  for (const auto &input : inputs) {
    auto onDisk = config.toJson();
    auto editor = onDisk.value(section[0]).toObject();
    auto markdown = editor.value(section[1]).toObject();
    markdown[QStringLiteral("mathRenderer")] = input;
    editor[section[1]] = markdown;
    onDisk[section[0]] = editor;
    const auto loaded = loadThroughMergePath(onDisk);
    const auto expected = input.toString() == QStringLiteral("MaThJaX") ? QStringLiteral("mathjax")
                          : input.toString() == QStringLiteral("TyPsT") ? QStringLiteral("typst")
                                                                        : QStringLiteral("katex");
    QCOMPARE(valueAt(loaded, rendererPath).toString(), expected);
    QCOMPARE(valueAt(loaded, scriptPath).toString(), overrideScript);
  }

  md.setMathRenderer(QStringLiteral("TyPsT"));
  QCOMPARE(md.getMathRenderer(), QStringLiteral("typst"));
  const auto typstReloaded = loadThroughMergePath(loadThroughMergePath(config.toJson()));
  QCOMPARE(valueAt(typstReloaded, rendererPath).toString(), QStringLiteral("typst"));
  QCOMPARE(valueAt(typstReloaded, scriptPath).toString(), overrideScript);

  md.setMathRenderer(QStringLiteral("invalid"));
  QCOMPARE(md.getMathRenderer(), QStringLiteral("katex"));
  QCOMPARE(md.getMathJaxScript(), overrideScript);
}

void TestConfigMgr2::testMindMapEditor_mergeAndNormalization_data() {
  QTest::addColumn<QJsonObject>("onDisk");
  QTest::addColumn<QString>("family");
  QTest::addColumn<int>("pointSize");
  QTest::addColumn<int>("undoLimit");
  QTest::addColumn<bool>("confirmDeletion");
  QTest::addColumn<bool>("branchColors");

  const auto document = [](const QJsonObject &p_section) {
    return QJsonObject{
        {QStringLiteral("editor"), QJsonObject{{QStringLiteral("mindMapEditor"), p_section}}}};
  };
  QTest::newRow("absent-section") << QJsonObject() << QString() << 0 << 100 << true << true;
  QTest::newRow("partial-family")
      << document({{QStringLiteral("style"),
                    QJsonObject{{QStringLiteral("font-family"),
                                 QStringLiteral("  Missing Family, Arial  ")}}}})
      << QStringLiteral("Missing Family, Arial") << 0 << 100 << true << true;
  QTest::newRow("partial-point-size")
      << document({{QStringLiteral("style"), QJsonObject{{QStringLiteral("font-size"), 18}}}})
      << QString() << 18 << 100 << true << true;
  QTest::newRow("explicit-zero-and-false")
      << document({{QStringLiteral("style"),
                    QJsonObject{{QStringLiteral("font-family"), QStringLiteral("Arial")},
                                {QStringLiteral("font-size"), 0}}},
                   {QStringLiteral("undoLimit"), 0},
                   {QStringLiteral("confirmSubtreeDeletion"), false},
                   {QStringLiteral("autoRandomBranchColor"), false}})
      << QStringLiteral("Arial") << 0 << 0 << false << false;
  QTest::newRow("clamp-negative") << document({{QStringLiteral("style"),
                                                QJsonObject{{QStringLiteral("font-size"), -20}}},
                                               {QStringLiteral("undoLimit"), -10}})
                                  << QString() << 0 << 0 << true << true;
  QTest::newRow("clamp-large-font")
      << document({{QStringLiteral("style"), QJsonObject{{QStringLiteral("font-size"), 300}}},
                   {QStringLiteral("undoLimit"), 7}})
      << QString() << 256 << 7 << true << true;
  QTest::newRow("malformed-types")
      << document({{QStringLiteral("style"),
                    QJsonObject{{QStringLiteral("font-family"), 42},
                                {QStringLiteral("font-size"), QStringLiteral("18")}}},
                   {QStringLiteral("undoLimit"), QStringLiteral("7")},
                   {QStringLiteral("confirmSubtreeDeletion"), 0},
                   {QStringLiteral("autoRandomBranchColor"), QStringLiteral("false")}})
      << QString() << 0 << 100 << true << true;
  QTest::newRow("fractional-integers")
      << document({{QStringLiteral("style"), QJsonObject{{QStringLiteral("font-size"), 18.5}}},
                   {QStringLiteral("undoLimit"), 7.5}})
      << QString() << 0 << 100 << true << true;
  QTest::newRow("out-of-range-integers")
      << document({{QStringLiteral("style"), QJsonObject{{QStringLiteral("font-size"), 1e20}}},
                   {QStringLiteral("undoLimit"), 1e20}})
      << QString() << 0 << 100 << true << true;
  QTest::newRow("malformed-style-and-booleans")
      << document({{QStringLiteral("style"), false},
                   {QStringLiteral("undoLimit"), true},
                   {QStringLiteral("confirmSubtreeDeletion"), QJsonArray()},
                   {QStringLiteral("autoRandomBranchColor"), QJsonObject()}})
      << QString() << 0 << 100 << true << true;
}

void TestConfigMgr2::testMindMapEditor_mergeAndNormalization() {
  QFETCH(QJsonObject, onDisk);
  QFETCH(QString, family);
  QFETCH(int, pointSize);
  QFETCH(int, undoLimit);
  QFETCH(bool, confirmDeletion);
  QFETCH(bool, branchColors);
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });

  const QStringList path{QStringLiteral("editor"), QStringLiteral("mindMapEditor")};
  const auto loaded = valueAt(loadThroughMergePath(onDisk), path).toObject();
  const auto style = loaded.value(QStringLiteral("style")).toObject();
  QCOMPARE(style.value(QStringLiteral("font-family")), QJsonValue(family));
  QCOMPARE(style.value(QStringLiteral("font-size")), QJsonValue(pointSize));
  QCOMPARE(loaded.value(QStringLiteral("undoLimit")), QJsonValue(undoLimit));
  QCOMPARE(loaded.value(QStringLiteral("confirmSubtreeDeletion")), QJsonValue(confirmDeletion));
  QCOMPARE(loaded.value(QStringLiteral("autoRandomBranchColor")), QJsonValue(branchColors));

  ConfigMgr2 restarted(m_configService);
  restarted.init();
  const auto &mindMap = restarted.getEditorConfig().getMindMapEditorConfig();
  QCOMPARE(mindMap.getFontFamily(), family);
  QCOMPARE(mindMap.getFontPointSize(), pointSize);
  QCOMPARE(mindMap.getUndoLimit(), undoLimit);
  QCOMPARE(mindMap.getConfirmSubtreeDeletion(), confirmDeletion);
  QCOMPARE(mindMap.getAutoRandomBranchColor(), branchColors);
}

void TestConfigMgr2::testMindMapEditor_defaultLayoutNormalization_data() {
  using Layout = MindMapEditorConfig::LayoutDirection;
  QTest::addColumn<QJsonValue>("value");
  QTest::addColumn<int>("direction");
  QTest::addColumn<QString>("token");
  QTest::newRow("missing") << QJsonValue(QJsonValue::Undefined) << int(Layout::Balanced)
                           << QStringLiteral("balanced");
  QTest::newRow("balanced") << QJsonValue(QStringLiteral("balanced")) << int(Layout::Balanced)
                            << QStringLiteral("balanced");
  QTest::newRow("right-case-insensitive")
      << QJsonValue(QStringLiteral("RIGHT")) << int(Layout::Right) << QStringLiteral("right");
  QTest::newRow("left") << QJsonValue(QStringLiteral("left")) << int(Layout::Left)
                        << QStringLiteral("left");
  QTest::newRow("outline") << QJsonValue(QStringLiteral("outline")) << int(Layout::Outline)
                           << QStringLiteral("outline");
  QTest::newRow("unknown") << QJsonValue(QStringLiteral("unknown")) << int(Layout::Balanced)
                           << QStringLiteral("balanced");
  QTest::newRow("not-a-string") << QJsonValue(2) << int(Layout::Balanced)
                                << QStringLiteral("balanced");
}

void TestConfigMgr2::testMindMapEditor_defaultLayoutNormalization() {
  QFETCH(QJsonValue, value);
  QFETCH(int, direction);
  QFETCH(QString, token);
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  QJsonObject section;
  if (!value.isUndefined()) {
    section[QStringLiteral("defaultLayoutDirection")] = value;
  }
  const QJsonObject onDisk{
      {QStringLiteral("editor"), QJsonObject{{QStringLiteral("mindMapEditor"), section}}}};
  const QStringList path{QStringLiteral("editor"), QStringLiteral("mindMapEditor"),
                         QStringLiteral("defaultLayoutDirection")};
  QCOMPARE(valueAt(loadThroughMergePath(onDisk), path), QJsonValue(token));
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  QCOMPARE(int(restarted.getEditorConfig().getMindMapEditorConfig().getDefaultLayoutDirection()),
           direction);
}

void TestConfigMgr2::testMindMapEditor_defaultLayoutUsesMainConfig() {
  using Layout = MindMapEditorConfig::LayoutDirection;
  const auto savedMain =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto savedSession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), savedMain);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        savedSession);
  });
  const QJsonObject mainBefore{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), ConfigMgr2::getApplicationVersion()}}}};
  const QJsonObject sessionBefore{
      {QStringLiteral("editor"), QJsonObject{{QStringLiteral("mindMapZoomFactor"), 1.5}}}};
  QVERIFY(
      m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), mainBefore)
          .isOk());
  QVERIFY(m_configService
              ->updateConfigByName(DataLocation::Local, QStringLiteral("session"), sessionBefore)
              .isOk());
  const struct {
    Layout direction;
    const char *token;
  } choices[] = {{Layout::Right, "right"},
                 {Layout::Left, "left"},
                 {Layout::Outline, "outline"},
                 {Layout::Balanced, "balanced"}};
  const QStringList path{QStringLiteral("editor"), QStringLiteral("mindMapEditor"),
                         QStringLiteral("defaultLayoutDirection")};
  for (const auto &choice : choices) {
    {
      ConfigMgr2 settings(m_configService);
      settings.init();
      settings.getEditorConfig().getMindMapEditorConfig().setDefaultLayoutDirection(
          choice.direction);
      // Destruction flushes the normal pending main-config write.
    }
    QCOMPARE(valueAt(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")),
                     path),
             QJsonValue(QString::fromLatin1(choice.token)));
    QCOMPARE(m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session")),
             sessionBefore);
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    QCOMPARE(int(restarted.getEditorConfig().getMindMapEditorConfig().getDefaultLayoutDirection()),
             int(choice.direction));
  }
}

void TestConfigMgr2::testMindMapEditor_settersPersistAndClearStyleIndependently() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  QVERIFY(!loadThroughMergePath(QJsonObject()).isEmpty());
  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    auto &mindMap = settings.getEditorConfig().getMindMapEditorConfig();
    mindMap.setFontFamily(QStringLiteral("  Missing Family, Arial  "));
    mindMap.setFontPointSize(300);
    QCOMPARE(mindMap.getFontPointSize(), 256);
    mindMap.setFontPointSize(-1);
    QCOMPARE(mindMap.getFontPointSize(), 0);
    mindMap.setFontPointSize(18);
    mindMap.setUndoLimit(-1);
    QCOMPARE(mindMap.getUndoLimit(), 0);
    mindMap.setUndoLimit(2);
    mindMap.setConfirmSubtreeDeletion(false);
    mindMap.setAutoRandomBranchColor(false);
    mindMap.setAutoSectionNumbering(false);
    // Destruction flushes the normal pending configuration write.
  }
  const QStringList path{QStringLiteral("editor"), QStringLiteral("mindMapEditor")};
  const auto persisted =
      valueAt(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")), path)
          .toObject();
  QCOMPARE(persisted.value(QStringLiteral("style")).toObject(),
           (QJsonObject{{QStringLiteral("font-family"), QStringLiteral("Missing Family, Arial")},
                        {QStringLiteral("font-size"), 18}}));
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    auto &mindMap = restarted.getEditorConfig().getMindMapEditorConfig();
    QCOMPARE(mindMap.getFontFamily(), QStringLiteral("Missing Family, Arial"));
    QCOMPARE(mindMap.getFontPointSize(), 18);
    QCOMPARE(mindMap.getUndoLimit(), 2);
    QVERIFY(!mindMap.getConfirmSubtreeDeletion());
    QVERIFY(!mindMap.getAutoRandomBranchColor());
    QVERIFY(!mindMap.getAutoSectionNumbering());
    mindMap.setAutoSectionNumbering(true);
    mindMap.setFontFamily(QStringLiteral("  "));
    QCOMPARE(mindMap.getFontPointSize(), 18);
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    auto &mindMap = restarted.getEditorConfig().getMindMapEditorConfig();
    QVERIFY(mindMap.getFontFamily().isEmpty());
    QCOMPARE(mindMap.getFontPointSize(), 18);
    mindMap.setFontPointSize(0);
  }
  ConfigMgr2 restarted(m_configService);
  restarted.init();
  const auto &mindMap = restarted.getEditorConfig().getMindMapEditorConfig();
  QVERIFY(mindMap.getFontFamily().isEmpty());
  QCOMPARE(mindMap.getFontPointSize(), 0);
  QCOMPARE(mindMap.getUndoLimit(), 2);
  QVERIFY(!mindMap.getConfirmSubtreeDeletion());
  QVERIFY(!mindMap.getAutoRandomBranchColor());
  QVERIFY(mindMap.getAutoSectionNumbering());
}

void TestConfigMgr2::testMindMapEditor_shortcutFilteringPreservesRawOverrides() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });
  const QJsonArray allowed{QStringLiteral("Ctrl+J"), QStringLiteral("Ctrl+K, Alt+J"), 42,
                           QJsonValue(QJsonValue::Null), QStringLiteral("")};
  auto mixed = allowed;
  mixed.prepend(QStringLiteral("Ctrl+K, Ctrl+Alt+Shift+J"));
  const QJsonObject raw{{QStringLiteral("addChild"), mixed},
                        {QStringLiteral("redo"), QJsonArray{QStringLiteral("Ctrl+Alt+R")}},
                        {QStringLiteral("toggleBold"), QJsonArray()},
                        {QStringLiteral("resetStyle"), QStringLiteral("invalid-non-array")},
                        {QStringLiteral("futureCommand"), QJsonValue(QJsonValue::Null)},
                        {QStringLiteral("futureOptions"),
                         QJsonObject{{QStringLiteral("unknown"), QJsonValue(QJsonValue::Null)}}}};
  const QJsonObject onDisk{
      {QStringLiteral("core"), QJsonObject{{QStringLiteral("allowCtrlAltShortcuts"), false}}},
      {QStringLiteral("editor"), QJsonObject{{QStringLiteral("mindMapEditor"),
                                              QJsonObject{{QStringLiteral("shortcuts"), raw}}}}}};
  const QStringList path{QStringLiteral("editor"), QStringLiteral("mindMapEditor"),
                         QStringLiteral("shortcuts")};
  QCOMPARE(valueAt(loadThroughMergePath(onDisk), path).toObject(), raw);
  auto filtered = raw;
  filtered[QStringLiteral("addChild")] = allowed;
  filtered[QStringLiteral("redo")] = QJsonArray();
  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    auto &mindMap = settings.getEditorConfig().getMindMapEditorConfig();
    QCOMPARE(mindMap.getShortcuts(), filtered);
    mindMap.setFontFamily(QStringLiteral("Arial"));
    mindMap.setFontPointSize(18);
    settings.getCoreConfig().setCtrlAltShortcutsAllowed(true);
    // Editing the policy must not alter the loaded runtime view before restart.
    QCOMPARE(mindMap.getShortcuts(), filtered);
    QCOMPARE(mindMap.toJson().value(QStringLiteral("shortcuts")).toObject(), raw);
  }
  QCOMPARE(
      valueAt(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")), path)
          .toObject(),
      raw);
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    auto &mindMap = restarted.getEditorConfig().getMindMapEditorConfig();
    QCOMPARE(mindMap.getShortcuts(), raw);
    QCOMPARE(mindMap.getFontPointSize(), 18);
    // Reloading the same object must replace, not accumulate, its previous filter.
    auto loaded = restarted.getConfig().toJson();
    auto core = loaded.value(QStringLiteral("core")).toObject();
    core[QStringLiteral("allowCtrlAltShortcuts")] = false;
    loaded[QStringLiteral("core")] = core;
    restarted.getConfig().fromJson(loaded);
    QCOMPARE(mindMap.getShortcuts(), filtered);
    core[QStringLiteral("allowCtrlAltShortcuts")] = true;
    loaded[QStringLiteral("core")] = core;
    restarted.getConfig().fromJson(loaded);
    QCOMPARE(mindMap.getShortcuts(), raw);
    mindMap.setFontFamily(QString());
    mindMap.setFontPointSize(0);
  }
  QCOMPARE(
      valueAt(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")), path)
          .toObject(),
      raw);
}

void TestConfigMgr2::testHttpApi_mergeAndPersistence() {
  const auto savedMain =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto savedSession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), savedMain);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        savedSession);
  });
  // Main-config listener values are ignored, not migrated into a local profile.
  const QJsonObject mainBefore{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), ConfigMgr2::getApplicationVersion()}}},
      {QStringLiteral("httpApi"), QJsonObject{{QStringLiteral("enabled"), true},
                                              {QStringLiteral("address"), QStringLiteral("::1")},
                                              {QStringLiteral("port"), 34567}}}};
  QVERIFY(
      m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), mainBefore)
          .isOk());
  QVERIFY(m_configService
              ->updateConfigByName(DataLocation::Local, QStringLiteral("session"), QJsonObject())
              .isOk());
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    auto &api = mgr.getSessionConfig().getHttpApiConfig();
    QVERIFY(api.isValid());
    QVERIFY(!api.isEnabled());
    QCOMPARE(api.getAddress(), QStringLiteral("127.0.0.1"));
    QCOMPARE(api.getPort(), 18765);
    QVERIFY(!mgr.getConfig().toJson().contains(QStringLiteral("httpApi")));

    // Repeated loads reset omitted HTTP fields, without merging other session sections.
    auto &session = mgr.getSessionConfig();
    session.fromJson(QJsonObject{
        {QStringLiteral("httpApi"), QJsonObject{{QStringLiteral("enabled"), true},
                                                {QStringLiteral("address"), QStringLiteral("::1")},
                                                {QStringLiteral("port"), 23456}}}});
    session.fromJson(
        QJsonObject{{QStringLiteral("httpApi"), QJsonObject{{QStringLiteral("enabled"), true}}}});
    QVERIFY(api.isEnabled());
    QCOMPARE(api.getAddress(), QStringLiteral("127.0.0.1"));
    QCOMPARE(api.getPort(), 18765);
    session.fromJson(QJsonObject());
    QVERIFY(api.isValid());
    QVERIFY(!api.isEnabled());
  }
  QVERIFY(m_configService
              ->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                   QJsonObject{{QStringLiteral("httpApi"),
                                                QJsonObject{{QStringLiteral("enabled"), true},
                                                            {QStringLiteral("externalBaseUrl"),
                                                             QJsonObject{{"obsolete", true}}}}}})
              .isOk());
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    auto &api = mgr.getSessionConfig().getHttpApiConfig();
    QVERIFY(api.isValid());
    QVERIFY(api.isEnabled());
    QCOMPARE(api.getPort(), 18765);
    api.setAddress(QStringLiteral("::1"));
    api.setPort(23456);
    QVERIFY(api.isValid());
  }
  const auto persisted =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"))
          .value(QStringLiteral("httpApi"))
          .toObject();
  QVERIFY(!persisted.contains("externalBaseUrl"));
  QCOMPARE(persisted.value("enabled"), QJsonValue(true));
  QCOMPARE(persisted.value("address").toString(), QStringLiteral("::1"));
  QCOMPARE(persisted.value("port").toInt(), 23456);
  QCOMPARE(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")),
           mainBefore);
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    auto &api = restarted.getSessionConfig().getHttpApiConfig();
    QVERIFY(api.isValid());
    QVERIFY(api.isEnabled());
    QCOMPARE(api.getAddress(), QStringLiteral("::1"));
    QCOMPARE(api.getPort(), 23456);
    api.setEnabled(false);
  }
  ConfigMgr2 disabled(m_configService);
  disabled.init();
  const auto &api = std::as_const(disabled).getSessionConfig().getHttpApiConfig();
  QVERIFY(api.isValid());
  QVERIFY(!api.isEnabled());
  QCOMPARE(api.getAddress(), QStringLiteral("::1"));
  QCOMPARE(api.getPort(), 23456);
}

void TestConfigMgr2::testHttpApi_rejectsMalformedSettings_data() {
  QTest::addColumn<QJsonObject>("patch");
  const QString section = QStringLiteral("httpApi");
  auto field = [&section](const char *p_name, const QString &p_key, const QJsonValue &p_value) {
    QTest::newRow(p_name) << QJsonObject{{section, QJsonObject{{p_key, p_value}}}};
  };
  field("enabled-string", QStringLiteral("enabled"), QStringLiteral("true"));
  field("enabled-number", QStringLiteral("enabled"), 1);
  field("enabled-null", QStringLiteral("enabled"), QJsonValue(QJsonValue::Null));
  field("address-number", QStringLiteral("address"), 127);
  field("address-null", QStringLiteral("address"), QJsonValue(QJsonValue::Null));
  field("port-string", QStringLiteral("port"), QStringLiteral("18765"));
  field("port-bool", QStringLiteral("port"), true);
  field("port-null", QStringLiteral("port"), QJsonValue(QJsonValue::Null));
  field("port-fraction", QStringLiteral("port"), 18765.5);
  field("port-zero", QStringLiteral("port"), 0);
  field("port-negative", QStringLiteral("port"), -1);
  field("port-too-large", QStringLiteral("port"), 65536);
  field("wildcard", QStringLiteral("address"), QStringLiteral("0.0.0.0"));
  field("ipv6-wildcard", QStringLiteral("address"), QStringLiteral("::"));
  field("nonloopback", QStringLiteral("address"), QStringLiteral("192.168.1.2"));
  field("hostname", QStringLiteral("address"), QStringLiteral("localhost"));
  field("short-ipv4", QStringLiteral("address"), QStringLiteral("127.1"));
  field("other-loopback-ipv4", QStringLiteral("address"), QStringLiteral("127.0.0.2"));
  field("scoped-ipv6", QStringLiteral("address"), QStringLiteral("::1%1"));
  field("mapped-ipv6", QStringLiteral("address"), QStringLiteral("::ffff:127.0.0.1"));
  QTest::newRow("enabled-invalid-port")
      << QJsonObject{{section, QJsonObject{{QStringLiteral("enabled"), true},
                                           {QStringLiteral("port"), QStringLiteral("18765")}}}};
  QTest::newRow("section-string") << QJsonObject{{section, QStringLiteral("enabled")}};
  QTest::newRow("section-bool") << QJsonObject{{section, true}};
  QTest::newRow("section-array") << QJsonObject{{section, QJsonArray()}};
  QTest::newRow("section-null") << QJsonObject{{section, QJsonValue(QJsonValue::Null)}};
}

void TestConfigMgr2::testHttpApi_rejectsMalformedSettings() {
  QFETCH(QJsonObject, patch);
  const auto savedMain =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto savedSession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), savedMain);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        savedSession);
  });
  QVERIFY(m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"), patch)
              .isOk());
  QJsonObject rejected;
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    auto &api = mgr.getSessionConfig().getHttpApiConfig();
    QString error;
    QVERIFY(!api.isValid(&error));
    QVERIFY(!error.isEmpty());
    rejected = api.toJson();
    // An unrelated preference save must not normalize the invalid API fields into
    // valid defaults and silently permit startup on the next launch.
    auto &session = mgr.getSessionConfig();
    session.setTextEditorZoomDelta(session.getTextEditorZoomDelta() + 1);
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    auto &api = restarted.getSessionConfig().getHttpApiConfig();
    QVERIFY(!api.isValid());
    QCOMPARE(api.toJson(), rejected);
    // Repair through the same setters used by Settings, rather than reconstructing config.
    api.setEnabled(false);
    api.setAddress(QStringLiteral("127.0.0.1"));
    api.setPort(18765);
    QVERIFY(api.isValid());
  }
  ConfigMgr2 repaired(m_configService);
  repaired.init();
  QVERIFY(repaired.getSessionConfig().getHttpApiConfig().isValid());
  QVERIFY(!repaired.getSessionConfig().getHttpApiConfig().isEnabled());
}

// ============ Absent-key safety (the defaults merge) ============

QJsonObject TestConfigMgr2::loadThroughMergePath(const QJsonObject &p_onDisk) const {
  const Error err =
      m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), p_onDisk);
  if (!err.isOk()) {
    qWarning() << "failed to write the vnotex.json fixture:" << err.message();
    return QJsonObject();
  }

  ConfigMgr2 mgr(m_configService);
  mgr.init();
  return mgr.getConfig().toJson();
}

QVector<QStringList> TestConfigMgr2::leafPaths(const QJsonObject &p_obj) {
  QVector<QStringList> paths;
  for (auto it = p_obj.begin(); it != p_obj.end(); ++it) {
    if (it.value().isObject()) {
      const auto childPaths = leafPaths(it.value().toObject());
      if (childPaths.isEmpty()) {
        // An empty object is itself a leaf.
        paths.append(QStringList{it.key()});
        continue;
      }
      for (const auto &child : childPaths) {
        paths.append(QStringList{it.key()} + child);
      }
    } else {
      paths.append(QStringList{it.key()});
    }
  }
  return paths;
}

QJsonValue TestConfigMgr2::valueAt(const QJsonObject &p_obj, const QStringList &p_path) {
  QJsonValue value(p_obj);
  for (const auto &key : p_path) {
    value = value.toObject().value(key);
  }
  return value;
}

QJsonObject TestConfigMgr2::withoutKeyAt(const QJsonObject &p_obj, const QStringList &p_path) {
  Q_ASSERT(!p_path.isEmpty());
  QJsonObject obj = p_obj;
  if (p_path.size() == 1) {
    obj.remove(p_path.first());
    return obj;
  }

  obj[p_path.first()] = withoutKeyAt(obj.value(p_path.first()).toObject(), p_path.mid(1));
  return obj;
}

QString TestConfigMgr2::pathToString(const QStringList &p_path) {
  return p_path.join(QLatin1Char('.'));
}

void TestConfigMgr2::testAbsentKeyKeepsTheCppDefaultForEveryField() {
  // The generic gate. Serialize a default-constructed MainConfig, then drop each leaf key in
  // turn, load the result through the real merge path, and assert the value still equals the
  // default. This is what makes adding a config field with a non-zero default safe: the
  // IConfig read helpers are not presence-aware, so absent-key safety comes entirely from the
  // defaults merge in ConfigMgr2::init().
  MainConfig defaults(m_configMgr);
  const QJsonObject defaultsJson = defaults.toJson();

  const auto paths = leafPaths(defaultsJson);
  QVERIFY2(paths.size() > 50, qPrintable(QStringLiteral("only %1 leaf keys found; the defaults "
                                                        "document looks wrong")
                                             .arg(paths.size())));

  for (const auto &path : paths) {
    // widget.newNoteDefaultTemplates is owned wholesale by the user (a present but empty
    // object means "none"), so it is deliberately restored from the RAW document and does
    // not follow per-key merge semantics. testAnExplicitlyEmptiedUserOwnedMapIsNotResurrected
    // covers it instead.
    if (path.size() > 1 && path.first() == QStringLiteral("widget") &&
        path.at(1) == QStringLiteral("newNoteDefaultTemplates")) {
      continue;
    }

    const QJsonObject loaded = loadThroughMergePath(withoutKeyAt(defaultsJson, path));
    QVERIFY2(!loaded.isEmpty(), "the config could not be loaded back");
    QVERIFY2(
        valueAt(loaded, path) == valueAt(defaultsJson, path),
        qPrintable(QStringLiteral("dropping \"%1\" did not keep its default (got %2, "
                                  "expected %3)")
                       .arg(pathToString(path),
                            QString::fromUtf8(QJsonDocument(QJsonArray{valueAt(loaded, path)})
                                                  .toJson(QJsonDocument::Compact)),
                            QString::fromUtf8(QJsonDocument(QJsonArray{valueAt(defaultsJson, path)})
                                                  .toJson(QJsonDocument::Compact)))));
  }
}

void TestConfigMgr2::testAbsentSectionKeepsTheWholeSectionDefault() {
  // A whole missing section (the shape a hand-truncated vnotex.json has) must not zero out
  // every field in it. merge_patch merges objects per key, so the section comes back whole.
  MainConfig defaults(m_configMgr);
  const QJsonObject defaultsJson = defaults.toJson();

  QJsonObject onDisk = defaultsJson;
  onDisk.remove(QStringLiteral("editor"));

  const QJsonObject loaded = loadThroughMergePath(onDisk);
  QVERIFY(!loaded.isEmpty());
  QCOMPARE(loaded.value(QStringLiteral("editor")), defaultsJson.value(QStringLiteral("editor")));
}

void TestConfigMgr2::testUserValueStillWinsOverTheDefault() {
  // The merge must not turn into "defaults always win": a persisted value, including a
  // non-default one nested inside the WebResource objects, has to survive.
  MainConfig source(m_configMgr);
  auto &sourceMd = source.getEditorConfig().getMarkdownEditorConfig();
  sourceMd.setAutoFoldPreviewedBlocksEnabled(false);
  sourceMd.setAlignTableSourceEnabled(true);

  const QJsonObject loaded = loadThroughMergePath(source.toJson());
  QVERIFY(!loaded.isEmpty());

  MainConfig reloaded(m_configMgr);
  reloaded.fromJson(loaded);
  auto &reloadedMd = reloaded.getEditorConfig().getMarkdownEditorConfig();
  QCOMPARE(reloadedMd.getAutoFoldPreviewedBlocksEnabled(), false);
  QCOMPARE(reloadedMd.getAlignTableSourceEnabled(), true);
}

void TestConfigMgr2::testWebResourceMergesPerKeyButReplacesArrays() {
  // The nested WebResource objects used to be replaced wholesale by whatever the file held.
  // After the merge they merge per key - a custom "template" with no "resources" keeps the
  // default resources - while the "resources" ARRAY itself is still replaced wholesale
  // (RFC 7386 does not merge arrays element-wise).
  MainConfig defaults(m_configMgr);
  const QJsonObject defaultsJson = defaults.toJson();
  const QStringList mdPath{QStringLiteral("editor"), QStringLiteral("markdown_editor")};
  const QJsonObject defaultViewer =
      valueAt(defaultsJson, mdPath + QStringList{QStringLiteral("viewerResource")}).toObject();
  QVERIFY2(!defaultViewer.value(QStringLiteral("resources")).toArray().isEmpty(),
           "the default viewerResource carries no resources");

  // Case 1: only "template" on disk.
  {
    QJsonObject onDisk = defaultsJson;
    QJsonObject editor = onDisk.value(QStringLiteral("editor")).toObject();
    QJsonObject md = editor.value(QStringLiteral("markdown_editor")).toObject();
    md[QStringLiteral("viewerResource")] =
        QJsonObject{{QStringLiteral("template"), QStringLiteral("web/custom.html")}};
    editor[QStringLiteral("markdown_editor")] = md;
    onDisk[QStringLiteral("editor")] = editor;

    const QJsonObject loaded = loadThroughMergePath(onDisk);
    QVERIFY(!loaded.isEmpty());
    const QJsonObject viewer =
        valueAt(loaded, mdPath + QStringList{QStringLiteral("viewerResource")}).toObject();
    QCOMPARE(viewer.value(QStringLiteral("template")).toString(),
             QStringLiteral("web/custom.html"));
    QCOMPARE(viewer.value(QStringLiteral("resources")),
             defaultViewer.value(QStringLiteral("resources")));
  }

  // Case 2: only "resources" on disk - the array replaces, the template defaults.
  {
    QJsonObject onDisk = defaultsJson;
    QJsonObject editor = onDisk.value(QStringLiteral("editor")).toObject();
    QJsonObject md = editor.value(QStringLiteral("markdown_editor")).toObject();
    QJsonObject only{{QStringLiteral("name"), QStringLiteral("global_styles")},
                     {QStringLiteral("enabled"), true},
                     {QStringLiteral("styles"), QJsonArray{QStringLiteral("web/only.css")}},
                     {QStringLiteral("scripts"), QJsonArray{}}};
    md[QStringLiteral("viewerResource")] =
        QJsonObject{{QStringLiteral("resources"), QJsonArray{only}}};
    editor[QStringLiteral("markdown_editor")] = md;
    onDisk[QStringLiteral("editor")] = editor;

    const QJsonObject loaded = loadThroughMergePath(onDisk);
    QVERIFY(!loaded.isEmpty());
    const QJsonObject viewer =
        valueAt(loaded, mdPath + QStringList{QStringLiteral("viewerResource")}).toObject();
    QCOMPARE(viewer.value(QStringLiteral("resources")).toArray().size(), 1);
    QCOMPARE(viewer.value(QStringLiteral("template")).toString(),
             defaultViewer.value(QStringLiteral("template")).toString());
  }
}

void TestConfigMgr2::testAnExplicitlyEmptiedUserOwnedMapIsNotResurrected() {
  // widget.newNoteDefaultTemplates is owned wholesale by the user: a PRESENT but empty object
  // means "no default templates at all". merge_patch merges objects per key, so without the
  // user-owned-object restore in ConfigMgr2::init() the bundled Markdown entry would come
  // back and the setting could never be turned off.
  MainConfig defaults(m_configMgr);
  const QJsonObject defaultsJson = defaults.toJson();
  const QStringList path{QStringLiteral("widget"), QStringLiteral("newNoteDefaultTemplates")};
  QVERIFY2(!valueAt(defaultsJson, path).toObject().isEmpty(),
           "the bundled default mapping is expected to be non-empty");

  QJsonObject onDisk = withoutKeyAt(defaultsJson, path);
  const auto absent = loadThroughMergePath(onDisk);
  QCOMPARE(valueAt(absent, path).toObject().value(QStringLiteral("AsciiDoc")).toString(),
           QStringLiteral("title.adoc"));
  QJsonObject widget = onDisk.value(QStringLiteral("widget")).toObject();
  widget[QStringLiteral("newNoteDefaultTemplates")] = QJsonObject();
  onDisk[QStringLiteral("widget")] = widget;

  const QJsonObject loaded = loadThroughMergePath(onDisk);
  QVERIFY(!loaded.isEmpty());
  QVERIFY2(valueAt(loaded, path).toObject().isEmpty(),
           "an explicitly emptied newNoteDefaultTemplates was resurrected by the merge");

  // A user-chosen mapping survives too, without the bundled entries leaking back in.
  widget[QStringLiteral("newNoteDefaultTemplates")] =
      QJsonObject{{QStringLiteral("Text"), QStringLiteral("mine.txt")}};
  onDisk[QStringLiteral("widget")] = widget;
  const QJsonObject loaded2 = loadThroughMergePath(onDisk);
  QVERIFY(!loaded2.isEmpty());
  QCOMPARE(valueAt(loaded2, path).toObject().size(), 1);
  QCOMPARE(valueAt(loaded2, path).toObject().value(QStringLiteral("Text")).toString(),
           QStringLiteral("mine.txt"));
}

void TestConfigMgr2::testAnExplicitNullDeletesTheKey() {
  // Pinning merge_patch's (RFC 7386) null semantics: a JSON null DELETES the key rather than
  // selecting the default, so the ordinary read helper's zero value applies.
  MainConfig defaults(m_configMgr);
  const QJsonObject defaultsJson = defaults.toJson();

  const QStringList path{QStringLiteral("editor"), QStringLiteral("markdown_editor"),
                         QStringLiteral("autoFoldPreviewedBlocks")};
  QCOMPARE(valueAt(defaultsJson, path).toBool(), true);

  QJsonObject onDisk = defaultsJson;
  QJsonObject editor = onDisk.value(QStringLiteral("editor")).toObject();
  QJsonObject md = editor.value(QStringLiteral("markdown_editor")).toObject();
  md[QStringLiteral("autoFoldPreviewedBlocks")] = QJsonValue(QJsonValue::Null);
  editor[QStringLiteral("markdown_editor")] = md;
  onDisk[QStringLiteral("editor")] = editor;

  const QJsonObject loaded = loadThroughMergePath(onDisk);
  QVERIFY(!loaded.isEmpty());
  QCOMPARE(valueAt(loaded, path).toBool(), false);
}

void TestConfigMgr2::testAnUnreadableConfigIsNeverOverwritten() {
  // A present-but-unparseable vnotex.json must not be mistaken for an absent one: the merge
  // hands back the defaults so the app can still run, but ConfigMgr2 must then refuse EVERY
  // main-config write for the session, or the user's settings would be replaced by defaults
  // the moment anything touched the config.
  const QString configFile =
      QDir(m_configService->getDataPath(DataLocation::App)).filePath(QStringLiteral("vnotex.json"));

  // Drain any debounced write the shared manager still owes (constructing a MainConfig on it
  // schedules one), or it would land on our corrupt fixture mid-test.
  const QJsonObject healthy = m_configMgr->getConfig().toJson();
  QTest::qWait(700);

  const QByteArray corrupt("{ this is not json");
  const auto writeCorrupt = [&]() {
    QFile file(configFile);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(corrupt) == static_cast<qint64>(corrupt.size());
  };
  const auto onDiskBytes = [&]() {
    QFile file(configFile);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
  };
  // Whatever happens below, do not leave the corrupt fixture behind for the next test.
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), healthy);
  });

  QVERIFY(writeCorrupt());

  // Path 1: the debounced timer fires while the manager is alive.
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();

    // Running on defaults, and no upgrade migration is attempted.
    QVERIFY(!mgr.isVersionChanged());
    QVERIFY(!mgr.isVersionUpgraded());
    QVERIFY(mgr.getConfig()
                .getEditorConfig()
                .getMarkdownEditorConfig()
                .getAutoFoldPreviewedBlocksEnabled());

    mgr.getConfig().getEditorConfig().getMarkdownEditorConfig().setAlignTableSourceEnabled(true);
    QTest::qWait(700);
    QCOMPARE(onDiskBytes(), corrupt);
  }
  QCOMPARE(onDiskBytes(), corrupt);

  // Path 2: the manager is destroyed with the write still PENDING, so the destructor's flush
  // is the one that has to refuse.
  QVERIFY(writeCorrupt());
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    mgr.getConfig().getEditorConfig().getMarkdownEditorConfig().setAlignTableSourceEnabled(true);
    // No qWait: the 500 ms timer is still armed when the manager goes out of scope.
  }
  QCOMPARE(onDiskBytes(), corrupt);

  // Path 3: syntactically valid JSON that is not an OBJECT. It parses, so it must not be
  // mistaken for an empty config and overwritten either.
  const QByteArray notAnObject("[1, 2, 3]");
  {
    QFile file(configFile);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(notAnObject), static_cast<qint64>(notAnObject.size()));
  }
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    QVERIFY(!mgr.isVersionChanged());
    mgr.getConfig().getEditorConfig().getMarkdownEditorConfig().setAlignTableSourceEnabled(true);
    QTest::qWait(700);
  }
  QCOMPARE(onDiskBytes(), notAnObject);
}

// ============ pdf.js v6 migration (4.6.0) ============

namespace {

// The exact `editor.pdf_viewer.viewerResource` object every pre-4.6.0
// installation has on disk (pdf.js v3.11.174, classic scripts).
QJsonObject legacyPdfViewerResourceJson() {
  auto makeResource = [](const QString &p_name, const QStringList &p_scripts,
                         const QStringList &p_styles) {
    QJsonObject obj;
    obj[QStringLiteral("name")] = p_name;
    obj[QStringLiteral("enabled")] = true;
    obj[QStringLiteral("scripts")] = QJsonArray::fromStringList(p_scripts);
    obj[QStringLiteral("styles")] = QJsonArray::fromStringList(p_styles);
    return obj;
  };

  QJsonArray resources;
  resources.append(makeResource(
      QStringLiteral("built_in"),
      {QStringLiteral("web/js/qwebchannel.js"), QStringLiteral("web/js/eventemitter.js"),
       QStringLiteral("web/js/utils.js"), QStringLiteral("web/js/vxcore.js"),
       QStringLiteral("web/pdf.js/pdfviewercore.js")},
      {}));
  resources.append(makeResource(
      QStringLiteral("pdf.js"),
      {QStringLiteral("web/pdf.js/build/pdf.js"), QStringLiteral("web/pdf.js/web/viewer.js")},
      {QStringLiteral("web/pdf.js/web/viewer.css")}));
  resources.append(makeResource(QStringLiteral("pdf_viewer"),
                                {QStringLiteral("web/pdf.js/pdfviewer.js")},
                                {QStringLiteral("web/pdf.js/pdfviewer.css")}));

  QJsonObject viewerResource;
  viewerResource[QStringLiteral("template")] =
      QStringLiteral("web/pdf.js/web/pdf-viewer-template.html");
  viewerResource[QStringLiteral("resources")] = resources;

  QJsonObject section;
  section[QStringLiteral("viewerResource")] = viewerResource;
  return section;
}

QStringList allScripts(const WebResource &p_resource) {
  QStringList out;
  for (const auto &r : p_resource.m_resources) {
    out += r.m_scripts;
  }
  return out;
}

} // namespace

// The load-bearing precondition of the whole migration: WebResource::init takes
// the persisted object WHOLESALE. If this ever stopped being true the override
// below could be relaxed; while it IS true, the override is mandatory.
void TestConfigMgr2::testPdfJsMigration_persistedListWinsOverTheCppDefault() {
  MainConfig config(m_configMgr);
  auto &pdfConfig = config.getEditorConfig().getPdfViewerConfig();

  pdfConfig.fromJson(legacyPdfViewerResourceJson());

  const auto scripts = allScripts(pdfConfig.getViewerResource());
  QVERIFY2(scripts.contains(QStringLiteral("web/pdf.js/build/pdf.js")),
           "the persisted v3 list must survive fromJson, or this test proves nothing");
  QVERIFY(!scripts.contains(QStringLiteral("web/pdf.js/build/pdf.mjs")));
}

void TestConfigMgr2::testPdfJsMigration_resetsTheV3ScriptListInMemoryAndOnSave() {
  MainConfig config(m_configMgr);
  auto &pdfConfig = config.getEditorConfig().getPdfViewerConfig();

  pdfConfig.fromJson(legacyPdfViewerResourceJson());
  config.doVersionSpecificOverride(QStringLiteral("4.5.0"));

  const auto scripts = allScripts(pdfConfig.getViewerResource());
  // The v3 entries are gone...
  QVERIFY2(
      !scripts.contains(QStringLiteral("web/pdf.js/build/pdf.js")),
      qPrintable(
          QStringLiteral("stale v3 script survived: %1").arg(scripts.join(QStringLiteral(", ")))));
  QVERIFY(!scripts.contains(QStringLiteral("web/pdf.js/web/viewer.js")));
  QVERIFY(!scripts.contains(QStringLiteral("web/pdf.js/pdfviewer.js")));
  // ...and the v6 ones are in.
  QVERIFY(scripts.contains(QStringLiteral("web/pdf.js/build/pdf.mjs")));
  QVERIFY(scripts.contains(QStringLiteral("web/pdf.js/web/viewer.mjs")));
  QVERIFY(scripts.contains(QStringLiteral("web/pdf.js/pdfviewer.mjs")));

  // The reset must also be what gets PERSISTED, or the next launch reloads v3.
  const QString persisted =
      QString::fromUtf8(QJsonDocument(pdfConfig.toJson()).toJson(QJsonDocument::Compact));
  QVERIFY2(persisted.contains(QStringLiteral("web/pdf.js/build/pdf.mjs")), qPrintable(persisted));
  QVERIFY2(!persisted.contains(QStringLiteral("web/pdf.js/build/pdf.js\"")), qPrintable(persisted));
}

void TestConfigMgr2::testPdfJsMigration_doesNotRunOnTheSameOrANewerVersion() {
  MainConfig config(m_configMgr);
  auto &pdfConfig = config.getEditorConfig().getPdfViewerConfig();

  pdfConfig.fromJson(legacyPdfViewerResourceJson());

  config.doVersionSpecificOverride(QStringLiteral("4.6.0"));
  QVERIFY(allScripts(pdfConfig.getViewerResource())
              .contains(QStringLiteral("web/pdf.js/build/pdf.js")));

  config.doVersionSpecificOverride(QStringLiteral("4.7.0"));
  QVERIFY(allScripts(pdfConfig.getViewerResource())
              .contains(QStringLiteral("web/pdf.js/build/pdf.js")));
}

// The three cases above drive doVersionSpecificOverride() directly. This one
// drives the PRODUCTION path end to end — an old vnotex.json on disk, a real
// ConfigMgr2::init() + initAfterQtAppStarted(), and the debounced write back —
// because that wiring (m_versionChanged, override-before-stamp, MainConfig::update)
// is what actually has to reach an upgrading user, and none of it is exercised
// by constructing a MainConfig by hand.
void TestConfigMgr2::testPdfJsMigration_realUpgradeRewritesTheConfigFile() {
  resetInstalledExtraData();

  // A complete pre-4.6.0 vnotex.json: an old version stamp plus the v3 script list.
  QJsonObject metadata;
  metadata[QStringLiteral("version")] = QStringLiteral("4.5.0");
  QJsonObject editor;
  editor[QStringLiteral("pdf_viewer")] = legacyPdfViewerResourceJson();
  QJsonObject mainConfig;
  mainConfig[QStringLiteral("metadata")] = metadata;
  mainConfig[QStringLiteral("editor")] = editor;
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"),
                                               mainConfig));

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QString fixture = buildExtraDataFixture(tmp);

  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QVERIFY2(mgr.isVersionChanged(), "the fixture did not produce a version change");

    // The persisted v3 list must have been loaded, or the migration below would
    // be proving nothing.
    QVERIFY(allScripts(mgr.getConfig().getEditorConfig().getPdfViewerConfig().getViewerResource())
                .contains(QStringLiteral("web/pdf.js/build/pdf.js")));

    mgr.initAfterQtAppStarted();

    QCOMPARE(mgr.getConfig().getVersion(), ConfigMgr2::getApplicationVersion());
    const auto scripts =
        allScripts(mgr.getConfig().getEditorConfig().getPdfViewerConfig().getViewerResource());
    QVERIFY(!scripts.contains(QStringLiteral("web/pdf.js/build/pdf.js")));
    QVERIFY(scripts.contains(QStringLiteral("web/pdf.js/build/pdf.mjs")));

    // MainConfig::update() goes through ConfigMgr2's debounced writer, so the
    // file only changes once the timer fires.
    QTest::qWait(1500);
  }

  // Reload from disk exactly as the next launch would.
  const auto persisted =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  QVERIFY2(!persisted.isEmpty(), "the upgraded config was never written back");
  QCOMPARE(MainConfig::peekVersion(persisted), ConfigMgr2::getApplicationVersion());

  ConfigMgr2 reloaded(m_configService);
  reloaded.init();
  const auto reloadedScripts =
      allScripts(reloaded.getConfig().getEditorConfig().getPdfViewerConfig().getViewerResource());
  QVERIFY2(!reloadedScripts.contains(QStringLiteral("web/pdf.js/build/pdf.js")),
           qPrintable(QStringLiteral("the v3 list came back from disk: %1")
                          .arg(reloadedScripts.join(QStringLiteral(", ")))));
  QVERIFY(reloadedScripts.contains(QStringLiteral("web/pdf.js/build/pdf.mjs")));
  QVERIFY(reloadedScripts.contains(QStringLiteral("web/pdf.js/web/viewer.mjs")));
  QVERIFY(reloadedScripts.contains(QStringLiteral("web/pdf.js/pdfviewer.mjs")));
  // And a second launch must not be treated as another upgrade.
  QVERIFY(!reloaded.isVersionChanged());
}

// Per-tool authoring options are persisted so the toolbar comes back armed the
// way it was left, and each tool owns its OWN colour. The colour is a semantic
// token, never a literal; the scalars are clamped to the anchor validators'
// bounds so config can never express an anchor those validators would reject.
//
// The normalization table under test (see the plan's Task 0):
//   key absent / wrong type -> default; invalid colour -> default;
//   non-finite scalar -> default; out-of-range scalar -> CLAMPED.
void TestConfigMgr2::testPdfToolOptions_defaultsAndRoundTrips() {
  const auto highlight = PdfToolOptions::highlightTool();
  const auto ink = PdfToolOptions::inkTool();
  const auto freetext = PdfToolOptions::freeTextTool();

  {
    MainConfig config(m_configMgr);
    auto &pdfConfig = config.getEditorConfig().getPdfViewerConfig();

    // Absent key -> C++ defaults, which is what makes this safe to add without
    // a config migration.
    for (const auto &tool : PdfViewerConfig::toolNames()) {
      QCOMPARE(pdfConfig.getToolOptions(tool).m_color, CommentColor::defaultToken());
    }
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, PdfToolOptions::defaultWidth());
    QCOMPARE(pdfConfig.getToolOptions(freetext).m_fontSize, PdfToolOptions::defaultFontSize());
    // Opacity is ink-only, defaults to solid, and needs no config migration:
    // an existing vnotex.json simply has no `opacity` key.
    QCOMPARE(pdfConfig.getToolOptions(ink).m_opacity, PdfToolOptions::defaultOpacity());

    pdfConfig.fromJson(QJsonObject());
    QCOMPARE(pdfConfig.getToolOptions(highlight).m_color, CommentColor::defaultToken());

    // === Per-tool independence (requirement 4) ===
    auto inkOptions = pdfConfig.getToolOptions(ink);
    inkOptions.m_color = QStringLiteral("blue");
    inkOptions.m_width = 3.0;
    inkOptions.m_opacity = 0.4;
    pdfConfig.setToolOptions(ink, inkOptions);

    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, QStringLiteral("blue"));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, 3.0);
    QCOMPARE(pdfConfig.getToolOptions(ink).m_opacity, 0.4);
    // The other two are untouched: a shared-value regression would break this
    // silently otherwise.
    QCOMPARE(pdfConfig.getToolOptions(highlight).m_color, CommentColor::defaultToken());
    QCOMPARE(pdfConfig.getToolOptions(freetext).m_color, CommentColor::defaultToken());

    auto textOptions = pdfConfig.getToolOptions(freetext);
    textOptions.m_color = QStringLiteral("purple");
    textOptions.m_fontSize = 16.0;
    pdfConfig.setToolOptions(freetext, textOptions);
    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, QStringLiteral("blue"));

    // Round-trips through toJson/fromJson, exactly.
    MainConfig reloaded(m_configMgr);
    auto &reloadedPdf = reloaded.getEditorConfig().getPdfViewerConfig();
    reloadedPdf.fromJson(pdfConfig.toJson());
    QCOMPARE(reloadedPdf.getToolOptions(ink).m_color, QStringLiteral("blue"));
    QCOMPARE(reloadedPdf.getToolOptions(ink).m_width, 3.0);
    QCOMPARE(reloadedPdf.getToolOptions(ink).m_opacity, 0.4);
    QCOMPARE(reloadedPdf.getToolOptions(freetext).m_color, QStringLiteral("purple"));
    QCOMPARE(reloadedPdf.getToolOptions(freetext).m_fontSize, 16.0);
    QCOMPARE(reloadedPdf.getToolOptions(highlight).m_color, CommentColor::defaultToken());

    // The serialized JSON carries the same values, and only the keys the tool
    // actually owns.
    const auto tools = pdfConfig.toJson().value(QStringLiteral("tools")).toObject();
    QCOMPARE(tools.value(ink).toObject().value(QStringLiteral("width")).toDouble(), 3.0);
    QCOMPARE(tools.value(ink).toObject().value(QStringLiteral("opacity")).toDouble(), 0.4);
    QVERIFY(!tools.value(highlight).toObject().contains(QStringLiteral("width")));
    QVERIFY(!tools.value(highlight).toObject().contains(QStringLiteral("fontSize")));
    // Opacity belongs to ink alone.
    QVERIFY(!tools.value(highlight).toObject().contains(QStringLiteral("opacity")));
    QVERIFY(!tools.value(freetext).toObject().contains(QStringLiteral("opacity")));
  }

  {
    // Normalization, asserting the EXACT resulting value -- "the anchor still
    // validates" would pass for both a default and a clamped value and could
    // not distinguish the two policies.
    MainConfig config(m_configMgr);
    auto &pdfConfig = config.getEditorConfig().getPdfViewerConfig();

    const auto build = [&](const QJsonObject &p_inkObj) {
      QJsonObject tools;
      tools.insert(ink, p_inkObj);
      QJsonObject obj;
      obj.insert(QStringLiteral("tools"), tools);
      return obj;
    };

    // An invalid or literal colour falls back to the default, so a hand-edited
    // config cannot produce an unstyled highlight.
    QJsonObject inkObj;
    inkObj.insert(QStringLiteral("color"), QStringLiteral("#ff00ff"));
    pdfConfig.fromJson(build(inkObj));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, CommentColor::defaultToken());

    inkObj.insert(QStringLiteral("color"), QStringLiteral("chartreuse"));
    pdfConfig.fromJson(build(inkObj));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, CommentColor::defaultToken());

    // Wrong JSON type is treated as absent.
    inkObj.insert(QStringLiteral("color"), QJsonValue(7));
    inkObj.insert(QStringLiteral("width"), QStringLiteral("3.0"));
    pdfConfig.fromJson(build(inkObj));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, CommentColor::defaultToken());
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, PdfToolOptions::defaultWidth());

    // Out of range CLAMPS: "width 1e9" plainly means "as thick as possible".
    inkObj.insert(QStringLiteral("color"), QStringLiteral("green"));
    inkObj.insert(QStringLiteral("width"), 1.0e9);
    pdfConfig.fromJson(build(inkObj));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, PdfInkAnchor::maxWidth());

    inkObj.insert(QStringLiteral("width"), -5.0);
    pdfConfig.fromJson(build(inkObj));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, PdfInkAnchor::minWidth());

    // Non-finite carries no intent to preserve, so it takes the DEFAULT rather
    // than a bound.
    inkObj.insert(QStringLiteral("width"), QJsonValue(qQNaN()));
    pdfConfig.fromJson(build(inkObj));
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, PdfToolOptions::defaultWidth());

    // Font size, same table.
    {
      QJsonObject tools;
      QJsonObject textObj;
      textObj.insert(QStringLiteral("fontSize"), 1000.0);
      tools.insert(freetext, textObj);
      QJsonObject obj;
      obj.insert(QStringLiteral("tools"), tools);
      pdfConfig.fromJson(obj);
      QCOMPARE(pdfConfig.getToolOptions(freetext).m_fontSize, PdfFreeTextAnchor::maxFontSize());
    }

    // fromJson RESETS before overlaying, so a second call cannot retain stale
    // state from the first: the ink colour set two calls ago is gone.
    pdfConfig.fromJson(QJsonObject());
    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, CommentColor::defaultToken());
    QCOMPARE(pdfConfig.getToolOptions(freetext).m_fontSize, PdfToolOptions::defaultFontSize());

    // The setter normalizes too, rather than storing garbage.
    auto bad = pdfConfig.getToolOptions(ink);
    bad.m_color = QStringLiteral("not-a-token");
    bad.m_width = 1.0e9;
    pdfConfig.setToolOptions(ink, bad);
    QCOMPARE(pdfConfig.getToolOptions(ink).m_color, CommentColor::defaultToken());
    QCOMPARE(pdfConfig.getToolOptions(ink).m_width, PdfInkAnchor::maxWidth());
  }
}

// The Task 0 normalization table, one row per class, asserted on BOTH the
// getter and the serialized JSON.
//
// The serialized value matters independently: a getter that normalizes while
// toJson() writes the raw value would persist something fromJson() then
// rewrites, and the config would silently change under the user across a
// restart. (The adapter payload for the same table is gated by
// test_pdfvieweradapter_comments, which shares the PdfToolOptions choke point.)
void TestConfigMgr2::testPdfToolOptions_normalization_data() {
  QTest::addColumn<QString>("tool");
  QTest::addColumn<QString>("key");
  QTest::addColumn<QJsonValue>("input");
  QTest::addColumn<QJsonValue>("expected");

  const auto ink = PdfToolOptions::inkTool();
  const auto freetext = PdfToolOptions::freeTextTool();
  const auto highlight = PdfToolOptions::highlightTool();
  const auto colorKey = PdfToolOptions::colorKey();
  const auto widthKey = PdfToolOptions::widthKey();
  const auto sizeKey = PdfToolOptions::fontSizeKey();

  const QJsonValue defaultColor(CommentColor::defaultToken());
  const QJsonValue defaultWidth(PdfToolOptions::defaultWidth());
  const QJsonValue defaultSize(PdfToolOptions::defaultFontSize());

  // --- colour ---
  QTest::newRow("colour valid") << ink << colorKey << QJsonValue(QStringLiteral("blue"))
                                << QJsonValue(QStringLiteral("blue"));
  QTest::newRow("colour absent") << ink << colorKey << QJsonValue(QJsonValue::Undefined)
                                 << defaultColor;
  QTest::newRow("colour literal hex")
      << ink << colorKey << QJsonValue(QStringLiteral("#ff00ff")) << defaultColor;
  QTest::newRow("colour css name")
      << ink << colorKey << QJsonValue(QStringLiteral("chartreuse")) << defaultColor;
  QTest::newRow("colour wrong type") << ink << colorKey << QJsonValue(7) << defaultColor;
  QTest::newRow("colour null") << ink << colorKey << QJsonValue(QJsonValue::Null) << defaultColor;
  QTest::newRow("colour on highlight")
      << highlight << colorKey << QJsonValue(QStringLiteral("pink"))
      << QJsonValue(QStringLiteral("pink"));

  // --- ink width ---
  QTest::newRow("width in range") << ink << widthKey << QJsonValue(3.0) << QJsonValue(3.0);
  QTest::newRow("width absent") << ink << widthKey << QJsonValue(QJsonValue::Undefined)
                                << defaultWidth;
  QTest::newRow("width wrong type")
      << ink << widthKey << QJsonValue(QStringLiteral("3.0")) << defaultWidth;
  // Non-finite carries no intent to preserve -> DEFAULT, not a bound.
  QTest::newRow("width nan") << ink << widthKey << QJsonValue(qQNaN()) << defaultWidth;
  QTest::newRow("width +inf") << ink << widthKey << QJsonValue(qInf()) << defaultWidth;
  QTest::newRow("width -inf") << ink << widthKey << QJsonValue(-qInf()) << defaultWidth;
  // Finite but out of range -> CLAMPED: "width 1e9" plainly means "as thick as
  // possible", and the bound is the anchor validator's.
  QTest::newRow("width above max")
      << ink << widthKey << QJsonValue(1.0e9) << QJsonValue(PdfInkAnchor::maxWidth());
  QTest::newRow("width below min")
      << ink << widthKey << QJsonValue(-5.0) << QJsonValue(PdfInkAnchor::minWidth());
  QTest::newRow("width exactly max") << ink << widthKey << QJsonValue(PdfInkAnchor::maxWidth())
                                     << QJsonValue(PdfInkAnchor::maxWidth());
  QTest::newRow("width exactly min") << ink << widthKey << QJsonValue(PdfInkAnchor::minWidth())
                                     << QJsonValue(PdfInkAnchor::minWidth());

  // --- free-text font size ---
  QTest::newRow("size in range") << freetext << sizeKey << QJsonValue(16.0) << QJsonValue(16.0);
  QTest::newRow("size absent") << freetext << sizeKey << QJsonValue(QJsonValue::Undefined)
                               << defaultSize;
  QTest::newRow("size wrong type") << freetext << sizeKey << QJsonValue(true) << defaultSize;
  QTest::newRow("size nan") << freetext << sizeKey << QJsonValue(qQNaN()) << defaultSize;
  QTest::newRow("size +inf") << freetext << sizeKey << QJsonValue(qInf()) << defaultSize;
  QTest::newRow("size above max") << freetext << sizeKey << QJsonValue(1.0e9)
                                  << QJsonValue(PdfFreeTextAnchor::maxFontSize());
  QTest::newRow("size below min") << freetext << sizeKey << QJsonValue(0.0)
                                  << QJsonValue(PdfFreeTextAnchor::minFontSize());
  QTest::newRow("size exactly min")
      << freetext << sizeKey << QJsonValue(PdfFreeTextAnchor::minFontSize())
      << QJsonValue(PdfFreeTextAnchor::minFontSize());

  // --- ink opacity (same table as the width) ---
  const auto opacityKey = PdfToolOptions::opacityKey();
  const QJsonValue defaultOpacity(PdfToolOptions::defaultOpacity());
  QTest::newRow("opacity in range") << ink << opacityKey << QJsonValue(0.35) << QJsonValue(0.35);
  QTest::newRow("opacity absent") << ink << opacityKey << QJsonValue(QJsonValue::Undefined)
                                  << defaultOpacity;
  QTest::newRow("opacity wrong type")
      << ink << opacityKey << QJsonValue(QStringLiteral("0.5")) << defaultOpacity;
  QTest::newRow("opacity nan") << ink << opacityKey << QJsonValue(qQNaN()) << defaultOpacity;
  QTest::newRow("opacity above max")
      << ink << opacityKey << QJsonValue(1.0e9) << QJsonValue(PdfInkAnchor::maxOpacity());
  QTest::newRow("opacity below min")
      << ink << opacityKey << QJsonValue(0.0) << QJsonValue(PdfInkAnchor::minOpacity());
}

void TestConfigMgr2::testPdfToolOptions_normalization() {
  QFETCH(QString, tool);
  QFETCH(QString, key);
  QFETCH(QJsonValue, input);
  QFETCH(QJsonValue, expected);

  MainConfig config(m_configMgr);
  auto &pdfConfig = config.getEditorConfig().getPdfViewerConfig();

  QJsonObject toolObj;
  if (!input.isUndefined()) {
    toolObj.insert(key, input);
  }
  QJsonObject tools;
  tools.insert(tool, toolObj);
  QJsonObject obj;
  obj.insert(QStringLiteral("tools"), tools);

  pdfConfig.fromJson(obj);

  // QJsonValue is not debug-streamable, so compare a canonical serialization.
  const auto canonical = [](const QJsonValue &p_value) {
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("v"), p_value}}).toJson(QJsonDocument::Compact));
  };

  // 1. the getter
  const auto options = pdfConfig.getToolOptions(tool);
  const QJsonValue fromGetter = key == PdfToolOptions::colorKey()   ? QJsonValue(options.m_color)
                                : key == PdfToolOptions::widthKey() ? QJsonValue(options.m_width)
                                : key == PdfToolOptions::opacityKey()
                                    ? QJsonValue(options.m_opacity)
                                    : QJsonValue(options.m_fontSize);
  QCOMPARE(canonical(fromGetter), canonical(expected));

  // 2. the serialized JSON
  const auto serialized =
      pdfConfig.toJson().value(QStringLiteral("tools")).toObject().value(tool).toObject();
  QCOMPARE(canonical(serialized.value(key)), canonical(expected));

  // 3. and it is a FIXED POINT: re-reading what was written changes nothing.
  QJsonObject reTools;
  reTools.insert(tool, serialized);
  QJsonObject reObj;
  reObj.insert(QStringLiteral("tools"), reTools);
  pdfConfig.fromJson(reObj);
  QCOMPARE(canonical(pdfConfig.toJson()
                         .value(QStringLiteral("tools"))
                         .toObject()
                         .value(tool)
                         .toObject()
                         .value(key)),
           canonical(expected));
}

void TestConfigMgr2::testToolTips_dailyRotationSurvivesReload() {
  const auto healthy = m_configMgr->getConfig().toJson();
  QTest::qWait(700);
  const auto healthySession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const QLocale previousLocale;
  const auto restore = qScopeGuard([&] {
    QLocale::setDefault(previousLocale);
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), healthy);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        healthySession);
  });
  QLocale::setDefault(QLocale(QStringLiteral("en_US")));
  QVERIFY(!m_configService->updateConfigByName(
      DataLocation::App, QStringLiteral("vnotex"),
      QJsonObject{{"metadata", QJsonObject{{"version", ConfigMgr2::getApplicationVersion()}}},
                  {"core", QJsonObject{{"toolTipsEnabled", true}}}}));
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                               QJsonObject()));
  const auto mainBefore =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto path =
      tmp.createFile(QStringLiteral("tips.json"), R"([{"en_US":"Tip A"},{"en_US":"Tip B"}])");
  const QDate today(2026, 9, 12);
  NotificationService notifications;
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    ServiceLocator services;
    services.registerService(&mgr);
    services.registerService(&notifications);
    // A synchronous observer must not be able to post a second tip for this day.
    bool nestedPosted = true;
    const auto connection = connect(&notifications, &NotificationService::messageAdded, &mgr,
                                    [&](const NotificationMessage &) {
                                      ToolTipService nested(services);
                                      nested.setCatalogPathOverrideForTesting(path);
                                      nestedPosted = nested.showTipIfDue(today);
                                    });
    {
      ToolTipService producer(services);
      producer.setCatalogPathOverrideForTesting(path);
      QVERIFY(producer.showTipIfDue(today));
    }
    disconnect(connection);
    QVERIFY(!nestedPosted);
    QCOMPARE(notifications.messages().size(), 1);
    QCOMPARE(notifications.messages().last().m_text, QStringLiteral("Tip A"));
    ToolTipService sameDay(services);
    sameDay.setCatalogPathOverrideForTesting(path);
    QVERIFY(!sameDay.showTipIfDue(today));
    QCOMPARE(notifications.messages().size(), 1);
  }

  // Each iteration reloads from disk; the destructor flushes the pending write.
  for (int day = 0; day < 3; ++day) {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    ServiceLocator services;
    services.registerService(&mgr);
    services.registerService(&notifications);
    ToolTipService producer(services);
    producer.setCatalogPathOverrideForTesting(path);
    QCOMPARE(producer.showTipIfDue(today.addDays(day)), day != 0);
    QCOMPARE(notifications.messages().size(), day + 1);
    QCOMPARE(notifications.messages().last().m_text,
             day == 1 ? QStringLiteral("Tip B") : QStringLiteral("Tip A"));
    if (day == 2) {
      mgr.getSessionConfig().setLastToolTipDate(today.addDays(10).toString(Qt::ISODate));
    }
  }
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    ServiceLocator services;
    services.registerService(&mgr);
    services.registerService(&notifications);
    ToolTipService producer(services);
    producer.setCatalogPathOverrideForTesting(path);
    QVERIFY(!producer.showTipIfDue(today.addDays(3)));
    QVERIFY(!producer.showTipIfDue(today.addDays(10)));
    QCOMPARE(notifications.messages().size(), 3);
    QVERIFY(producer.showTipIfDue(today.addDays(11)));
    QCOMPARE(notifications.messages().last().m_text, QStringLiteral("Tip B"));
  }
  // Daily progress must not churn the user's preferences file.
  QVERIFY(m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex")) ==
          mainBefore);
  const auto sessionCore =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"))
          .value(QStringLiteral("core"))
          .toObject();
  QCOMPARE(sessionCore.value(QStringLiteral("lastToolTipDate")).toString(),
           today.addDays(11).toString(Qt::ISODate));
}

void TestConfigMgr2::testToolTips_localeFallbackAndInvalidCatalog() {
  const auto healthy = m_configMgr->getConfig().toJson();
  QTest::qWait(700);
  const auto healthySession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const QLocale previousLocale;
  const auto restore = qScopeGuard([&] {
    QLocale::setDefault(previousLocale);
    DocsUtils::setLocale(QStringLiteral("en_US"));
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), healthy);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        healthySession);
  });
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const QDate today(2026, 9, 12);
  QVERIFY(!m_configService->updateConfigByName(
      DataLocation::App, QStringLiteral("vnotex"),
      QJsonObject{{"metadata", QJsonObject{{"version", ConfigMgr2::getApplicationVersion()}}},
                  {"core", QJsonObject{{"toolTipsEnabled", true}, {"locale", ""}}}}));
  const auto seed = [&](int p_index) {
    return m_configService->updateConfigByName(
        DataLocation::Local, QStringLiteral("session"),
        QJsonObject{{"core", QJsonObject{{"lastToolTipDate", "invalid-date"},
                                         {"nextToolTipIndex", p_index}}}});
  };

  struct SelectionCase {
    const char *locale;
    QByteArray catalog;
    int index;
    QString expected;
    QString next;
  };
  const QByteArray bilingual(R"([{"en_US":"English","zh_CN":"中文"},{"en_US":"Next"}])");
  // A system UI tag must win over an unrelated regional-format locale, even
  // when Qt supplies no expanded aliases for the tag.
  QLocale::setDefault(QLocale(QStringLiteral("en_US")));
  QCOMPARE(QLocale().name(), QStringLiteral("en_US"));
  const auto tip = QJsonDocument::fromJson(bilingual).array().first().toObject();
  QCOMPARE(ToolTipService::selectTipText(tip, {"zh-Hans-CN", "en-US"}), QStringLiteral("中文"));
  QCOMPARE(ToolTipService::selectTipText(tip, {"en-US", "zh-Hans-CN"}), QStringLiteral("English"));
  QCOMPARE(ToolTipService::selectTipText(QJsonObject{{"ja", "日本語"}, {"en_US", "English"}},
                                         {"ja-Jpan-JP", "en-US"}),
           QStringLiteral("日本語"));

  const SelectionCase cases[] = {
      {"zh_CN", bilingual, 0, QStringLiteral("中文"), QStringLiteral("Next")},
      {"zh_CN", R"([{"zh_Hans_CN":"中文","en_US":"English"},{"en_US":"Next"}])", 0,
       QStringLiteral("中文"), QStringLiteral("Next")},
      {"ja_JP", R"([{"ja":"日本語","en_US":"English"},{"en_US":"Next"}])", 0,
       QStringLiteral("日本語"), QStringLiteral("Next")},
      {"en_US", bilingual, 0, QStringLiteral("English"), QStringLiteral("Next")},
      {"ja_JP", bilingual, 0, QStringLiteral("English"), QStringLiteral("Next")},
      {"zh_CN", R"([{"en_US":"Fallback"},{"en_US":"Next"}])", 0, QStringLiteral("Fallback"),
       QStringLiteral("Next")},
      {"zh_CN", R"([{"zh_CN":" \t ","en_US":" Fallback "},{"en_US":"Next"}])", 0,
       QStringLiteral("Fallback"), QStringLiteral("Next")},
      {"zh_CN", R"([null,17,{}, {"zh_CN":false,"en_US":5},{"en_US":"Selected"},
                     {"en_US":"Next"}])",
       2, QStringLiteral("Selected"), QStringLiteral("Next")},
      {"en_US", bilingual, -9, QStringLiteral("English"), QStringLiteral("Next")},
      {"en_US", bilingual, 5, QStringLiteral("Next"), QStringLiteral("English")},
      {"en_US", R"([{"en_US":"First"},null,{"en_US":"Last"},false])", 3, QStringLiteral("First"),
       QStringLiteral("Last")},
  };
  for (const auto &test : cases) {
    const auto locale = QString::fromLatin1(test.locale);
    const QLocale regionalLocale(locale == QStringLiteral("en_US") ? QStringLiteral("zh_CN")
                                                                   : QStringLiteral("en_US"));
    QLocale::setDefault(regionalLocale);
    DocsUtils::setLocale(locale);
    QVERIFY(!seed(test.index));
    const auto path = tmp.createFile(QStringLiteral("selection.json"), test.catalog);
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    NotificationService notifications;
    ServiceLocator services;
    services.registerService(&mgr);
    services.registerService(&notifications);
    ToolTipService producer(services);
    producer.setCatalogPathOverrideForTesting(path);
    QVERIFY(producer.showTipIfDue(today));
    QCOMPARE(notifications.messages().size(), 1);
    QCOMPARE(notifications.messages().last().m_text, test.expected);
    QVERIFY(producer.showTipIfDue(today.addDays(1)));
    QCOMPARE(notifications.messages().size(), 2);
    QCOMPARE(notifications.messages().last().m_text, test.next);
    QCOMPARE(QLocale(), regionalLocale);
  }

  QLocale::setDefault(QLocale(QStringLiteral("en_US")));
  // A missing file, syntax error, wrong root, empty array, and wholly unusable array.
  const QByteArray failures[] = {QByteArray(), "{", "{}", "[]",
                                 R"([null,{}, {"en_US":"  ","zh_CN":true}])"};
  for (int i = 0; i < 5; ++i) {
    QVERIFY(!seed(7));
    const auto name = QStringLiteral("failure-%1.json").arg(i);
    const auto path = i == 0 ? tmp.filePath(name) : tmp.createFile(name, failures[i]);
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    NotificationService notifications;
    ServiceLocator services;
    services.registerService(&mgr);
    services.registerService(&notifications);
    ToolTipService producer(services);
    producer.setCatalogPathOverrideForTesting(path);
    QVERIFY(!producer.showTipIfDue(today));
    QVERIFY(notifications.messages().isEmpty());
    QCOMPARE(mgr.getSessionConfig().getLastToolTipDate(), QStringLiteral("invalid-date"));
    QCOMPARE(mgr.getSessionConfig().getNextToolTipIndex(), 7);
    tmp.createFile(name, R"([{"en_US":"Other"},{"en_US":"Repaired"}])");
    QVERIFY(producer.showTipIfDue(today));
    QCOMPARE(notifications.messages().size(), 1);
    QCOMPARE(notifications.messages().last().m_text, QStringLiteral("Repaired"));
  }

  QVERIFY(!seed(0));
  ConfigMgr2 mgr(m_configService);
  mgr.init();
  NotificationService notifications;
  ServiceLocator services;
  ToolTipService producer(services);
  producer.setCatalogPathOverrideForTesting(
      tmp.createFile(QStringLiteral("valid.json"), R"([{"en_US":"After prerequisites"}])"));
  QVERIFY(!producer.showTipIfDue(today));
  services.registerService(&mgr);
  QVERIFY(!producer.showTipIfDue(today));
  services.registerService(&notifications);
  QVERIFY(!producer.showTipIfDue(QDate()));
  QVERIFY(notifications.messages().isEmpty());
  QVERIFY(producer.showTipIfDue(today));
  QCOMPARE(notifications.messages().size(), 1);
  QCOMPARE(notifications.messages().last().m_text, QStringLiteral("After prerequisites"));
}

void TestConfigMgr2::testToolTips_progressMigratesToSession() {
  const auto healthy = m_configMgr->getConfig().toJson();
  QTest::qWait(700);
  const auto healthySession =
      m_configService->getConfigByName(DataLocation::Local, QStringLiteral("session"));
  const QLocale previousLocale;
  const auto restore = qScopeGuard([&] {
    QLocale::setDefault(previousLocale);
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), healthy);
    m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                        healthySession);
  });
  QLocale::setDefault(QLocale(QStringLiteral("en_US")));
  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto path =
      tmp.createFile(QStringLiteral("tips.json"), R"([{"en_US":"Tip A"},{"en_US":"Tip B"}])");
  const QDate today(2026, 9, 12);

  for (bool sessionHasProgress : {false, true}) {
    QVERIFY(!m_configService->updateConfigByName(
        DataLocation::App, QStringLiteral("vnotex"),
        QJsonObject{{"metadata", QJsonObject{{"version", ConfigMgr2::getApplicationVersion()}}},
                    {"core", QJsonObject{{"toolTipsEnabled", true},
                                         {"lastToolTipDate", today.toString(Qt::ISODate)},
                                         {"nextToolTipIndex", 1}}}}));
    QJsonObject sessionCore;
    if (sessionHasProgress) {
      // Explicit empty/zero session values must win over stale main-config progress.
      sessionCore.insert(QStringLiteral("lastToolTipDate"), QString());
      sessionCore.insert(QStringLiteral("nextToolTipIndex"), 0);
    }
    QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                                 QJsonObject{{"core", sessionCore}}));
    NotificationService notifications;
    {
      ConfigMgr2 mgr(m_configService);
      mgr.init();
      ServiceLocator services;
      services.registerService(&mgr);
      services.registerService(&notifications);
      ToolTipService producer(services);
      producer.setCatalogPathOverrideForTesting(path);
      QCOMPARE(producer.showTipIfDue(today), sessionHasProgress);
      if (!sessionHasProgress) {
        QVERIFY(notifications.messages().isEmpty());
        QVERIFY(producer.showTipIfDue(today.addDays(1)));
      }
      QCOMPARE(notifications.messages().size(), 1);
      QCOMPARE(notifications.messages().last().m_text,
               sessionHasProgress ? QStringLiteral("Tip A") : QStringLiteral("Tip B"));
    }
    const auto mainCore =
        m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"))
            .value(QStringLiteral("core"))
            .toObject();
    QVERIFY(!mainCore.contains(QStringLiteral("lastToolTipDate")));
    QVERIFY(!mainCore.contains(QStringLiteral("nextToolTipIndex")));
    {
      ConfigMgr2 mgr(m_configService);
      mgr.init();
      ServiceLocator services;
      services.registerService(&mgr);
      services.registerService(&notifications);
      ToolTipService producer(services);
      producer.setCatalogPathOverrideForTesting(path);
      QVERIFY(!producer.showTipIfDue(sessionHasProgress ? today : today.addDays(1)));
      QCOMPARE(notifications.messages().size(), 1);
    }
  }

  // After migration, clearing session state must not re-import an old consumed day.
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, QStringLiteral("session"),
                                               QJsonObject()));
  ConfigMgr2 mgr(m_configService);
  mgr.init();
  NotificationService notifications;
  ServiceLocator services;
  services.registerService(&mgr);
  services.registerService(&notifications);
  ToolTipService producer(services);
  producer.setCatalogPathOverrideForTesting(path);
  QVERIFY(producer.showTipIfDue(today));
  QCOMPARE(notifications.messages().size(), 1);
  QCOMPARE(notifications.messages().last().m_text, QStringLiteral("Tip A"));
}

void TestConfigMgr2::testUpdateTimestamp_usesOnlySession_data() {
  QTest::addColumn<QJsonValue>("session");
  QTest::addColumn<qint64>("expected");
  QTest::addColumn<bool>("due");
  const qint64 now = Q_INT64_C(1785337074532);
  QTest::newRow("absent") << QJsonValue(QJsonValue::Undefined) << qint64(0) << true;
  QTest::newRow("recent") << QJsonValue(QString::number(now - 1)) << now - 1 << false;
  const qint64 expired = now - SessionConfig::c_updateCheckIntervalMs;
  QTest::newRow("expired") << QJsonValue(QString::number(expired)) << expired << true;
  QTest::newRow("reset") << QJsonValue("0") << qint64(0) << true;
  QTest::newRow("null") << QJsonValue(QJsonValue::Null) << qint64(0) << true;
}

void TestConfigMgr2::testUpdateTimestamp_usesOnlySession() {
  QFETCH(QJsonValue, session);
  QFETCH(qint64, expected);
  QFETCH(bool, due);
  QTest::qWait(700);
  const auto healthy = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto healthySession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", healthy);
    m_configService->updateConfigByName(DataLocation::Local, "session", healthySession);
  });
  const auto key = QStringLiteral("lastUpdateCheckTime");
  const qint64 now = Q_INT64_C(1785337074532);
  // An old app timestamp must neither suppress a check nor trigger a config rewrite.
  QVERIFY(!m_configService->updateConfigByName(
      DataLocation::App, "vnotex",
      QJsonObject{{"metadata", QJsonObject{{"version", ConfigMgr2::getApplicationVersion()}}},
                  {"core", QJsonObject{{key, QString::number(now)}}}}));
  QJsonObject sessionCore;
  sessionCore.insert(key, session);
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, "session",
                                               QJsonObject{{"core", sessionCore}}));
  QFile mainFile(m_configMgr->getAppDataPath() + QStringLiteral("/vnotex.json"));
  QVERIFY(mainFile.open(QIODevice::ReadOnly));
  const auto mainBytes = mainFile.readAll();
  mainFile.close();
  QFile sessionFile(m_configMgr->getUserConfigPath() + QStringLiteral("/session.json"));
  QVERIFY(sessionFile.open(QIODevice::ReadOnly));
  const auto sessionBytes = sessionFile.readAll();
  sessionFile.close();
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    const auto &state = mgr.getSessionConfig();
    QCOMPARE(state.getLastUpdateCheckTime(), expected);
    QCOMPARE(state.isUpdateCheckDue(now, SessionConfig::c_updateCheckIntervalMs), due);
  }
  QVERIFY(mainFile.open(QIODevice::ReadOnly));
  QCOMPARE(mainFile.readAll(), mainBytes);
  mainFile.close();
  QVERIFY(sessionFile.open(QIODevice::ReadOnly));
  QCOMPARE(sessionFile.readAll(), sessionBytes);
  sessionFile.close();
  const qint64 next = now + 1000;
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    mgr.getSessionConfig().setLastUpdateCheckTime(next);
  }
  QVERIFY(mainFile.open(QIODevice::ReadOnly));
  QCOMPARE(mainFile.readAll(), mainBytes);
  mainFile.close();
  QCOMPARE(m_configService->getConfigByName(DataLocation::Local, "session")
               .value("core")
               .toObject()
               .value(key),
           QJsonValue(QString::number(next)));
  {
    ConfigMgr2 mgr(m_configService);
    mgr.init();
    const auto &state = mgr.getSessionConfig();
    QCOMPARE(state.getLastUpdateCheckTime(), next);
    QVERIFY(!state.isUpdateCheckDue(next + SessionConfig::c_updateCheckIntervalMs - 1,
                                    SessionConfig::c_updateCheckIntervalMs));
    QVERIFY(state.isUpdateCheckDue(next + SessionConfig::c_updateCheckIntervalMs,
                                   SessionConfig::c_updateCheckIntervalMs));
  }
  // Clearing session state must not fall back to the untouched app timestamp.
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, "session", QJsonObject()));
  ConfigMgr2 reset(m_configService);
  reset.init();
  QCOMPARE(reset.getSessionConfig().getLastUpdateCheckTime(), qint64(0));
}

void TestConfigMgr2::testUpdateTimestamp_unreadableSessionIsPreserved() {
  QTest::qWait(700);
  const auto healthy = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto healthySession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", healthy);
    m_configService->updateConfigByName(DataLocation::Local, "session", healthySession);
  });
  const qint64 stamp = Q_INT64_C(1785337074532);
  QVERIFY(!m_configService->updateConfigByName(
      DataLocation::App, "vnotex",
      QJsonObject{{"core", QJsonObject{{"lastUpdateCheckTime", QString::number(stamp)}}}}));
  QFile mainFile(m_configMgr->getAppDataPath() + QStringLiteral("/vnotex.json"));
  QVERIFY(mainFile.open(QIODevice::ReadOnly));
  const auto mainBytes = mainFile.readAll();
  mainFile.close();
  QFile sessionFile(m_configMgr->getUserConfigPath() + QStringLiteral("/session.json"));
  for (const QByteArray malformed : {QByteArray("{broken"), QByteArray("[]")}) {
    QVERIFY(sessionFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(sessionFile.write(malformed), qint64(malformed.size()));
    sessionFile.close();
    {
      ConfigMgr2 mgr(m_configService);
      mgr.init();
      QVERIFY(!mgr.isSessionConfigLoaded());
      mgr.getSessionConfig().setLastUpdateCheckTime(stamp + 1);
      // Cover both the debounced writer and the destructor's pending-write flush.
      QTest::qWait(700);
      mgr.getSessionConfig().setLastUpdateCheckTime(stamp + 2);
    }
    QVERIFY(sessionFile.open(QIODevice::ReadOnly));
    QCOMPARE(sessionFile.readAll(), malformed);
    sessionFile.close();
    QVERIFY(mainFile.open(QIODevice::ReadOnly));
    QCOMPARE(mainFile.readAll(), mainBytes);
    mainFile.close();
  }
  QVERIFY(!m_configService->updateConfigByName(DataLocation::Local, "session", QJsonObject()));
  {
    ConfigMgr2 repaired(m_configService);
    repaired.init();
    QCOMPARE(repaired.getSessionConfig().getLastUpdateCheckTime(), qint64(0));
    repaired.getSessionConfig().setLastUpdateCheckTime(stamp + 3);
  }
  ConfigMgr2 reloaded(m_configService);
  reloaded.init();
  QCOMPARE(reloaded.getSessionConfig().getLastUpdateCheckTime(), stamp + 3);
}

void TestConfigMgr2::testRichTextEditor_persistenceAndInvalidNormalization() {
  const auto original =
      m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"));
  const auto restore = qScopeGuard([&] {
    m_configService->updateConfigByName(DataLocation::App, QStringLiteral("vnotex"), original);
  });

  const QStringList sectionPath{QStringLiteral("editor"), QStringLiteral("richTextEditor")};
  const auto defaults = loadThroughMergePath(QJsonObject());
  const auto defaultObj = valueAt(defaults, sectionPath).toObject();
  QCOMPARE(defaultObj.value(QStringLiteral("centerCursor")).toString(), QStringLiteral("never"));
  QCOMPARE(defaultObj.value(QStringLiteral("wrapMode")).toString(), QStringLiteral("word"));
  QCOMPARE(defaultObj.value(QStringLiteral("tabStopWidth")).toInt(), 4);
  QCOMPARE(defaultObj.value(QStringLiteral("lineSpacing")).toDouble(), 1.0);
  QCOMPARE(defaultObj.value(QStringLiteral("constrainImageWidthToViewport")).toBool(), true);
  QCOMPARE(defaultObj.value(QStringLiteral("maxImageWidth")).toInt(), 0);
  QCOMPARE(defaultObj.value(QStringLiteral("codeBlockLanguageSelectorEnabled")).toBool(), true);
  QCOMPARE(defaultObj.value(QStringLiteral("codeBlockLineWrapEnabled")).toBool(), false);
  QCOMPARE(defaultObj.value(QStringLiteral("highlightCursorLine")).toBool(), false);
  QCOMPARE(defaultObj.value(QStringLiteral("autoSectionNumber")), QJsonValue(false));

  {
    ConfigMgr2 settings(m_configService);
    settings.init();
    auto &richConfig = settings.getEditorConfig().getRichTextEditorConfig();
    richConfig.setCenterCursor(RichTextEditorConfig::CenterCursor::CenterOnBottom);
    richConfig.setWrapMode(RichTextEditorConfig::WrapMode::WordWrapOrAnywhere);
    richConfig.setTabStopWidth(8);
    richConfig.setLineSpacing(1.25);
    richConfig.setConstrainImageWidthToViewport(false);
    richConfig.setMaxImageWidth(12000);
    richConfig.setCodeBlockLanguageSelectorEnabled(false);
    richConfig.setCodeBlockLineWrapEnabled(true);
    richConfig.setHighlightCursorLine(true);
    richConfig.setAutoSectionNumberEnabled(true);
  }

  {
    ConfigMgr2 restarted(m_configService);
    restarted.init();
    const auto &richConfig = restarted.getEditorConfig().getRichTextEditorConfig();
    QCOMPARE(richConfig.getCenterCursor(), RichTextEditorConfig::CenterCursor::CenterOnBottom);
    QCOMPARE(richConfig.getWrapMode(), RichTextEditorConfig::WrapMode::WordWrapOrAnywhere);
    QCOMPARE(richConfig.getTabStopWidth(), 8);
    QCOMPARE(richConfig.getLineSpacing(), 1.25);
    QCOMPARE(richConfig.getConstrainImageWidthToViewport(), false);
    QCOMPARE(richConfig.getMaxImageWidth(), 12000);
    QCOMPARE(richConfig.getCodeBlockLanguageSelectorEnabled(), false);
    QCOMPARE(richConfig.getCodeBlockLineWrapEnabled(), true);
    QCOMPARE(richConfig.getHighlightCursorLine(), true);
    QVERIFY(richConfig.getAutoSectionNumberEnabled());
  }

  const QJsonObject invalidObj{
      {QStringLiteral("centerCursor"), QStringLiteral("unknown")},
      {QStringLiteral("wrapMode"), 123},
      {QStringLiteral("tabStopWidth"), 999},
      {QStringLiteral("lineSpacing"), 0.2},
      {QStringLiteral("constrainImageWidthToViewport"), QStringLiteral("false")},
      {QStringLiteral("maxImageWidth"), -50},
      {QStringLiteral("codeBlockLanguageSelectorEnabled"), 0},
      {QStringLiteral("codeBlockLineWrapEnabled"), QStringLiteral("true")},
      {QStringLiteral("autoSectionNumber"), QStringLiteral("true")},
      {QStringLiteral("highlightCursorLine"), QStringLiteral("true")}};
  const auto normalized = loadThroughMergePath(QJsonObject{
      {QStringLiteral("editor"), QJsonObject{{QStringLiteral("richTextEditor"), invalidObj}}}});
  const auto normalizedObj = valueAt(normalized, sectionPath).toObject();
  QCOMPARE(normalizedObj.value(QStringLiteral("centerCursor")).toString(), QStringLiteral("never"));
  QCOMPARE(normalizedObj.value(QStringLiteral("wrapMode")).toString(), QStringLiteral("word"));
  QCOMPARE(normalizedObj.value(QStringLiteral("tabStopWidth")).toInt(), 32);
  QCOMPARE(normalizedObj.value(QStringLiteral("lineSpacing")).toDouble(), 1.0);
  QCOMPARE(normalizedObj.value(QStringLiteral("constrainImageWidthToViewport")).toBool(), true);
  QCOMPARE(normalizedObj.value(QStringLiteral("maxImageWidth")).toInt(), 0);
  QCOMPARE(normalizedObj.value(QStringLiteral("codeBlockLanguageSelectorEnabled")).toBool(), true);
  QCOMPARE(normalizedObj.value(QStringLiteral("codeBlockLineWrapEnabled")).toBool(), false);
  QCOMPARE(normalizedObj.value(QStringLiteral("highlightCursorLine")).toBool(), false);
  QCOMPARE(normalizedObj.value(QStringLiteral("autoSectionNumber")), QJsonValue(false));
}

void TestConfigMgr2::testDefaultTheme_mergeAndPreservesSavedChoices_data() {
  QTest::addColumn<QJsonObject>("coreSection");
  QTest::addColumn<QString>("expectedTheme");
  QTest::newRow("missing-theme") << QJsonObject{} << QStringLiteral("aurora-light");
  QTest::newRow("saved-pure-migrated")
      << QJsonObject{{QStringLiteral("theme"), QStringLiteral("pure")}}
      << QStringLiteral("aurora-light");
  QTest::newRow("saved-custom") << QJsonObject{{QStringLiteral("theme"),
                                                QStringLiteral("my-custom-theme")}}
                                << QStringLiteral("my-custom-theme");
}

void TestConfigMgr2::testDefaultTheme_mergeAndPreservesSavedChoices() {
  QFETCH(QJsonObject, coreSection);
  QFETCH(QString, expectedTheme);

  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });

  const QJsonObject onDisk{{QStringLiteral("metadata"),
                            QJsonObject{{QStringLiteral("version"), QStringLiteral("4.20.0")}}},
                           {QStringLiteral("core"), coreSection}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", onDisk));

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getCoreConfig().getTheme(),
             coreSection.value(QStringLiteral("theme")).toString(QStringLiteral("aurora-light")));
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getCoreConfig().getTheme(), expectedTheme);
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getTheme(), expectedTheme);
  }
}

void TestConfigMgr2::testDefaultThemeMigration_data() {
  QTest::addColumn<QString>("previousVersion");
  QTest::addColumn<QString>("savedTheme");
  QTest::addColumn<QString>("expectedTheme");
  QTest::newRow("older-release-pure")
      << QStringLiteral("4.20.0") << QStringLiteral("pure") << QStringLiteral("aurora-light");
  QTest::newRow("current-release-pure")
      << QStringLiteral("4.21.0") << QStringLiteral("pure") << QStringLiteral("aurora-light");
  QTest::newRow("missing-version-pure")
      << QString() << QStringLiteral("pure") << QStringLiteral("aurora-light");
  QTest::newRow("invalid-version-pure")
      << QStringLiteral("unknown") << QStringLiteral("pure") << QStringLiteral("aurora-light");
  QTest::newRow("older-release-other-bundled")
      << QStringLiteral("4.20.0") << QStringLiteral("vscode-dark") << QStringLiteral("vscode-dark");
  QTest::newRow("older-release-custom")
      << QStringLiteral("4.20.0") << QStringLiteral("my-custom-theme")
      << QStringLiteral("my-custom-theme");
  QTest::newRow("boundary-pure") << QStringLiteral("4.21.1") << QStringLiteral("pure")
                                 << QStringLiteral("pure");
  QTest::newRow("newer-version-pure")
      << QStringLiteral("4.22.0") << QStringLiteral("pure") << QStringLiteral("pure");
}

void TestConfigMgr2::testDefaultThemeMigration() {
  QFETCH(QString, previousVersion);
  QFETCH(QString, savedTheme);
  QFETCH(QString, expectedTheme);

  MainConfig config(m_configMgr);
  auto json = config.toJson();
  auto core = json.value(QStringLiteral("core")).toObject();
  core.insert(QStringLiteral("theme"), savedTheme);
  json.insert(QStringLiteral("core"), core);
  config.fromJson(json);
  QCOMPARE(config.getCoreConfig().getTheme(), savedTheme);

  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(config.getCoreConfig().getTheme(), expectedTheme);
  // Idempotent on repeated call.
  config.doVersionSpecificOverride(previousVersion);
  QCOMPARE(config.getCoreConfig().getTheme(), expectedTheme);
}

void TestConfigMgr2::testDefaultThemeMigration_persistsAndPreservesLaterChoice() {
  const auto originalMain = m_configService->getConfigByName(DataLocation::App, "vnotex");
  const auto originalSession = m_configService->getConfigByName(DataLocation::Local, "session");
  const auto restore = qScopeGuard([&]() {
    m_configService->updateConfigByName(DataLocation::App, "vnotex", originalMain);
    m_configService->updateConfigByName(DataLocation::Local, "session", originalSession);
  });

  const QJsonObject onDisk{
      {QStringLiteral("metadata"),
       QJsonObject{{QStringLiteral("version"), QStringLiteral("4.20.0")}}},
      {QStringLiteral("core"), QJsonObject{{QStringLiteral("theme"), QStringLiteral("pure")}}}};
  QVERIFY(!m_configService->updateConfigByName(DataLocation::App, "vnotex", onDisk));

  TempDirFixture tmp;
  QVERIFY(tmp.isValid());
  const auto fixture = buildExtraDataFixture(tmp);
  const auto persistedTheme = [this]() {
    return m_configService->getConfigByName(DataLocation::App, "vnotex")
        .value(QStringLiteral("core"))
        .toObject()
        .value(QStringLiteral("theme"))
        .toString();
  };
  {
    ConfigMgr2 mgr(m_configService);
    mgr.setExtraDataSourceRootOverrideForTesting(fixture);
    mgr.init();
    QCOMPARE(mgr.getCoreConfig().getTheme(), QStringLiteral("pure"));
    QVERIFY(mgr.isVersionChanged());
    mgr.initAfterQtAppStarted();
    QCOMPARE(mgr.getCoreConfig().getTheme(), QStringLiteral("aurora-light"));
    QTRY_COMPARE(persistedTheme(), QStringLiteral("aurora-light"));
  }
  {
    ConfigMgr2 restarted(m_configService);
    restarted.setExtraDataSourceRootOverrideForTesting(fixture);
    restarted.init();
    QVERIFY(!restarted.isVersionChanged());
    restarted.initAfterQtAppStarted();
    QCOMPARE(restarted.getCoreConfig().getTheme(), QStringLiteral("aurora-light"));

    // Explicit choice back to "pure" persists across same-version restarts.
    restarted.getCoreConfig().setTheme(QStringLiteral("pure"));
    QTRY_COMPARE(persistedTheme(), QStringLiteral("pure"));
  }
  {
    ConfigMgr2 afterOptOut(m_configService);
    afterOptOut.setExtraDataSourceRootOverrideForTesting(fixture);
    afterOptOut.init();
    QVERIFY(!afterOptOut.isVersionChanged());
    afterOptOut.initAfterQtAppStarted();
    QCOMPARE(afterOptOut.getCoreConfig().getTheme(), QStringLiteral("pure"));
  }
}

} // namespace tests
QTEST_GUILESS_MAIN(tests::TestConfigMgr2)
#include "test_configmgr2.moc"
