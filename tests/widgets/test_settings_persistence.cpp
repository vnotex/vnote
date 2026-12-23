// Persistence and layout regressions on real settings pages:
//   - QuickAccessPage: emptying the quick-access box was skipped by an
//     `if (!text.isEmpty())` guard, so the old list survived the restart.
//   - FileAssociationPage: reloading and adding programs must keep their inputs
//     above the compact Add Program button, including when it is nested in a row.
//
// These pages use production implementations and require a QApplication.

#include <QCheckBox>
#include <QtTest>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QJsonArray>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/editorconfig.h>
#include <core/hooknames.h>
#include <core/mainconfig.h>
#include <core/mindmapeditorconfig.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/templateservice.h>
#include <core/sessionconfig.h>
#include <widgets/dialogs/settings/editorpage.h>
#include <widgets/dialogs/settings/fileassociationpage.h>
#include <widgets/dialogs/settings/generalpage.h>
#include <widgets/dialogs/settings/mindmapeditorpage.h>
#include <widgets/dialogs/settings/notemanagementpage.h>
#include <widgets/dialogs/settings/quickaccesspage.h>
#include <widgets/dialogs/settings/richtexteditorpage.h>
#include <widgets/dialogs/settings/shortcutspage.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestSettingsPersistence : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();
  void init();
  void cleanup();

  void test_editorChangesCoalescePerManager();
  void test_clearingQuickAccessPersistsAnEmptyList();
  void test_reloadClearsTheBoxWhenTheConfigIsEmpty();
  void test_quickAccessRoundTripsItsItems();
  void test_quickAccessSnippetPathsRoundTripAndClearEditedUuid();
  void test_reloadKeepsProgramRowsAboveTheAddButton();
  void test_generalPageLoadsAppNameAndRequiresRestartWhenEdited();
  void test_shortcutRecordingAndRestart();
  void test_mindMapShortcutAlternativesAndInheritance();

  void test_noteManagementLoadsRecycleBinCleanupSettings();
  void test_noteManagementPersistsRecycleBinCleanupSettings();
  void test_mindMapPreferencesPersistAndReset();
  void test_richTextEditorPreferencesPersistAndPreservePrecision();
  void test_linkPreviewPreferenceRequiresApplyAndPersists();

private:
  void seedQuickAccess(const QStringList &p_paths);

  QTemporaryDir m_tempDir;
  QList<QPair<QByteArray, QByteArray>> m_savedEnvironment;
  VxCoreContextHandle m_context = nullptr;
  ConfigCoreService *m_configService = nullptr;
  FileTypeCoreService *m_fileTypeService = nullptr;

  ServiceLocator *m_services = nullptr;
  ConfigMgr2 *m_configMgr = nullptr;
  TemplateService *m_templateService = nullptr;
  HookManager *m_hooks = nullptr;
  QJsonObject m_originalMainConfig;
};

void TestSettingsPersistence::initTestCase() {
  // Keep the on-disk config shared by managers in this suite, but not by other test processes.
  QVERIFY(m_tempDir.isValid());
  const auto root = QFile::encodeName(m_tempDir.path());
  for (const char *name : {"TMP", "TEMP", "TMPDIR"}) {
    m_savedEnvironment.append({QByteArray(name), qgetenv(name)});
    QVERIFY(qputenv(name, root));
  }

  // CRITICAL: before any vxcore context is created.
  vxcore_set_test_mode(1);

  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
  QVERIFY(m_context != nullptr);
  m_configService = new ConfigCoreService(m_context);
  m_fileTypeService = new FileTypeCoreService(m_context, QStringLiteral("en_US"));
  m_hooks = new HookManager();
}

void TestSettingsPersistence::cleanupTestCase() {
  delete m_hooks;
  m_hooks = nullptr;
  delete m_fileTypeService;
  m_fileTypeService = nullptr;
  delete m_configService;
  m_configService = nullptr;

  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
  for (const auto &entry : m_savedEnvironment) {
    if (entry.second.isNull()) {
      qunsetenv(entry.first.constData());
    } else {
      qputenv(entry.first.constData(), entry.second);
    }
  }
}

void TestSettingsPersistence::test_editorChangesCoalescePerManager() {
  int firstCount = 0;
  int secondCount = 0;
  HookManager first;
  HookManager second;
  first.addAction(HookNames::ConfigEditorChanged,
                  [&](HookContext &, const QVariantMap &) { ++firstCount; });
  second.addAction(HookNames::ConfigEditorChanged,
                   [&](HookContext &, const QVariantMap &) { ++secondCount; });
  EditorPage::notifyEditorConfigChange(&first);
  EditorPage::notifyEditorConfigChange(&second);
  EditorPage::notifyEditorConfigChange(&first);
  QTRY_COMPARE(firstCount, 1);
  QTRY_COMPARE(secondCount, 1);
}

void TestSettingsPersistence::init() {
  m_services = new ServiceLocator();
  m_services->registerService<ConfigCoreService>(m_configService);
  m_services->registerService<FileTypeCoreService>(m_fileTypeService);
  m_services->registerService<HookManager>(m_hooks);

  m_configMgr = new ConfigMgr2(m_configService);
  m_configMgr->init();
  m_services->registerService<ConfigMgr2>(m_configMgr);
  m_originalMainConfig = m_configMgr->getConfig().toJson();

  // QuickAccessPage embeds a NoteTemplateSelector, which dereferences this
  // service unconditionally while building its combo box.
  m_templateService = new TemplateService(m_configMgr);
  m_services->registerService<TemplateService>(m_templateService);
}

void TestSettingsPersistence::cleanup() {
  m_configMgr->getConfig().fromJson(m_originalMainConfig);
  m_configMgr->updateMainConfig(m_configMgr->getConfig().toJson());
  m_configMgr->getCoreConfig().setAppName(QStringLiteral("VNote"));
  m_configMgr->getCoreConfig().setRecycleBinAutoCleanupEnabled(false, 0);
  m_configMgr->getCoreConfig().setRecycleBinRetentionDays(60);
  m_configMgr->getSessionConfig().setQuickAccessItems({});
  m_configMgr->getSessionConfig().setExternalPrograms({});

  // Destroy the locator first: it holds non-owning pointers, and its documented
  // contract is that registered services outlive it. The two core services are
  // owned by the fixture and outlive every case.
  delete m_services;
  m_services = nullptr;
  delete m_templateService;
  m_templateService = nullptr;
  delete m_configMgr;
  m_configMgr = nullptr;
}

void TestSettingsPersistence::seedQuickAccess(const QStringList &p_paths) {
  QVector<SessionConfig::QuickAccessItem> items;
  for (const auto &path : p_paths) {
    SessionConfig::QuickAccessItem item;
    item.m_path = path;
    item.m_openMode = QuickAccessOpenMode::Default;
    items.append(item);
  }
  m_configMgr->getSessionConfig().setQuickAccessItems(items);
}

void TestSettingsPersistence::test_clearingQuickAccessPersistsAnEmptyList() {
  seedQuickAccess({QStringLiteral("/tmp/a.md"), QStringLiteral("/tmp/b.md")});

  QuickAccessPage page(*m_services);
  page.load();

  auto *edit = page.findChild<QPlainTextEdit *>();
  QVERIFY(edit);
  QVERIFY(!edit->toPlainText().isEmpty());

  // The user selects everything and deletes it. textChanged marks the page
  // dirty, so save() actually runs saveInternal().
  edit->setPlainText(QString());
  QVERIFY(page.save());

  QVERIFY(m_configMgr->getSessionConfig().getQuickAccessItems().isEmpty());

  // A reload must not resurrect the old text either.
  page.load();
  QVERIFY(edit->toPlainText().isEmpty());
}

void TestSettingsPersistence::test_reloadClearsTheBoxWhenTheConfigIsEmpty() {
  // Pins the LOAD side on its own: the box holds text, the stored list becomes
  // empty behind its back (another window, or Reset after a save), and the
  // reload must clear it. The clearing case above cannot catch a regression
  // here, because there the box is already empty when load() runs.
  seedQuickAccess({QStringLiteral("/tmp/a.md")});

  QuickAccessPage page(*m_services);
  page.load();

  auto *edit = page.findChild<QPlainTextEdit *>();
  QVERIFY(edit);
  QVERIFY(!edit->toPlainText().isEmpty());

  m_configMgr->getSessionConfig().setQuickAccessItems({});
  page.load();
  QVERIFY(edit->toPlainText().isEmpty());
}

void TestSettingsPersistence::test_quickAccessRoundTripsItsItems() {
  seedQuickAccess({QStringLiteral("/tmp/a.md")});

  QuickAccessPage page(*m_services);
  page.load();

  auto *edit = page.findChild<QPlainTextEdit *>();
  QVERIFY(edit);
  edit->setPlainText(QStringLiteral("/tmp/a.md\n/tmp/c.md"));
  QVERIFY(page.save());

  const auto items = m_configMgr->getSessionConfig().getQuickAccessItems();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].m_path, QStringLiteral("/tmp/a.md"));
  QCOMPARE(items[1].m_path, QStringLiteral("/tmp/c.md"));
}

void TestSettingsPersistence::test_quickAccessSnippetPathsRoundTripAndClearEditedUuid() {
  SessionConfig::QuickAccessItem pinned;
  pinned.m_path = QStringLiteral("/tmp/pinned.md");
  pinned.m_openMode = QuickAccessOpenMode::Default;
  pinned.m_uuid = QStringLiteral("uuid-pinned");

  SessionConfig::QuickAccessItem converted;
  converted.m_path = QStringLiteral("/tmp/daily.md");
  converted.m_openMode = QuickAccessOpenMode::Read;
  converted.m_uuid = QStringLiteral("uuid-daily");

  m_configMgr->getSessionConfig().setQuickAccessItems({pinned, converted});

  QuickAccessPage page(*m_services);
  page.load();

  auto *edit = page.findChild<QPlainTextEdit *>();
  QVERIFY(edit);
  QVERIFY(edit->placeholderText().contains(QStringLiteral("%yyyy%")));

  // Keep the first pin untouched, convert the second into a snippet path with an explicit mode.
  edit->setPlainText(QStringLiteral("/tmp/pinned.md\n/tmp/journal/%yyyy%/%MM%/%da%.md, edit"));
  QVERIFY(page.save());

  const auto items = m_configMgr->getSessionConfig().getQuickAccessItems();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].m_path, QStringLiteral("/tmp/pinned.md"));
  QCOMPARE(items[0].m_uuid, QStringLiteral("uuid-pinned"));
  QCOMPARE(items[1].m_path, QStringLiteral("/tmp/journal/%yyyy%/%MM%/%da%.md"));
  QCOMPARE(items[1].m_openMode, QuickAccessOpenMode::Edit);
  QVERIFY(items[1].m_uuid.isEmpty());

  // Reload must preserve the literal snippet expression and open mode.
  page.load();
  QCOMPARE(edit->toPlainText(),
           QStringLiteral("/tmp/pinned.md\n/tmp/journal/%yyyy%/%MM%/%da%.md,edit"));
}

void TestSettingsPersistence::test_reloadKeepsProgramRowsAboveTheAddButton() {
  {
    QVector<SessionConfig::ExternalProgram> programs;
    SessionConfig::ExternalProgram prog;
    prog.m_name = QStringLiteral("viewer");
    prog.m_command = QStringLiteral("viewer %1");
    prog.m_suffixes = QStringList() << QStringLiteral("pdf");
    programs.append(prog);
    m_configMgr->getSessionConfig().setExternalPrograms(programs);
  }

  FileAssociationPage page(*m_services);

  page.resize(1000, 900);
  page.show();

  for (int reload = 0; reload < 2; ++reload) {
    page.load();

    QPushButton *addButton = nullptr;
    for (auto *button : page.findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Add Program")) {
        QVERIFY2(!addButton, "more than one Add Program button survived the reload");
        addButton = button;
      }
    }
    QVERIFY(addButton);
    QTRY_VERIFY(addButton->isVisible());
    QCOMPARE(page.findChildren<QLineEdit *>(QStringLiteral("nameEdit")).size(), 1);

    QTest::mouseClick(addButton, Qt::LeftButton);
    QTRY_COMPARE(page.findChildren<QLineEdit *>(QStringLiteral("nameEdit")).size(), 2);
    QTRY_COMPARE(addButton->width(), addButton->sizeHint().width());

    for (auto *edit : page.findChildren<QLineEdit *>(QStringLiteral("suffixesEdit"))) {
      QTRY_VERIFY(edit->mapTo(&page, QPoint(0, edit->height())).y() <=
                  addButton->mapTo(&page, QPoint()).y());
    }
  }
}

void TestSettingsPersistence::test_generalPageLoadsAppNameAndRequiresRestartWhenEdited() {
  m_configMgr->getCoreConfig().setAppName(QStringLiteral("My Notes"));

  GeneralPage page(*m_services);
  page.load();

  auto *edit = page.findChild<QLineEdit *>(QStringLiteral("applicationDisplayNameLineEdit"));
  QVERIFY(edit);
  QCOMPARE(edit->text(), QStringLiteral("My Notes"));
  QVERIFY(!page.isRestartNeeded());

  edit->setText(QStringLiteral("Work Notes"));
  QVERIFY(page.isRestartNeeded());
}

void TestSettingsPersistence::test_noteManagementLoadsRecycleBinCleanupSettings() {
  auto &config = m_configMgr->getCoreConfig();
  config.setRecycleBinAutoCleanupEnabled(false, 0);
  config.setRecycleBinRetentionDays(60);

  NoteManagementPage page(*m_services);
  page.load();
  auto *enabled = page.findChild<QCheckBox *>(QStringLiteral("RecycleBinAutoCleanupCheckBox"));
  auto *retention = page.findChild<QSpinBox *>(QStringLiteral("RecycleBinRetentionDaysSpinBox"));
  QVERIFY(enabled);
  QVERIFY(retention);
  QVERIFY(!enabled->isChecked());
  QVERIFY(!retention->isEnabled());
  QCOMPARE(retention->value(), 60);

  config.setRecycleBinRetentionDays(45);
  config.setRecycleBinAutoCleanupEnabled(true, Q_INT64_C(1785337074532));
  page.load();
  QVERIFY(enabled->isChecked());
  QVERIFY(retention->isEnabled());
  QCOMPARE(retention->value(), 45);

  enabled->setChecked(false);
  QVERIFY(!retention->isEnabled());
  enabled->setChecked(true);
  QVERIFY(retention->isEnabled());
}

void TestSettingsPersistence::test_noteManagementPersistsRecycleBinCleanupSettings() {
  auto &config = m_configMgr->getCoreConfig();
  config.setRecycleBinAutoCleanupEnabled(false, 0);
  config.setRecycleBinRetentionDays(60);

  NoteManagementPage page(*m_services);
  page.load();
  auto *enabled = page.findChild<QCheckBox *>(QStringLiteral("RecycleBinAutoCleanupCheckBox"));
  auto *retention = page.findChild<QSpinBox *>(QStringLiteral("RecycleBinRetentionDaysSpinBox"));
  QVERIFY(enabled);
  QVERIFY(retention);
  enabled->setChecked(true);
  retention->setValue(90);
  QVERIFY(page.save());
  QVERIFY(config.isRecycleBinAutoCleanupEnabled());
  QCOMPARE(config.getRecycleBinRetentionDays(), 90);
  QVERIFY(config.getRecycleBinCleanupEnabledSinceUtc() > 0);

  NoteManagementPage reloaded(*m_services);
  reloaded.load();
  auto *reloadedEnabled =
      reloaded.findChild<QCheckBox *>(QStringLiteral("RecycleBinAutoCleanupCheckBox"));
  auto *reloadedRetention =
      reloaded.findChild<QSpinBox *>(QStringLiteral("RecycleBinRetentionDaysSpinBox"));
  QVERIFY(reloadedEnabled);
  QVERIFY(reloadedRetention);
  QVERIFY(reloadedEnabled->isChecked());
  QVERIFY(reloadedRetention->isEnabled());
  QCOMPARE(reloadedRetention->value(), 90);
}

namespace {
QPushButton *button(QWidget &p_widget, const QString &p_text) {
  for (auto *candidate : p_widget.findChildren<QPushButton *>()) {
    if (candidate->text() == p_text) {
      return candidate;
    }
  }
  return nullptr;
}

void recordShortcut(ShortcutsPage &p_page, const std::function<void(QDialog &)> &p_record) {
  auto *edit = button(p_page, QStringLiteral("Edit…"));
  QVERIFY(edit && edit->isEnabled());
  QTimer::singleShot(0, &p_page, [&]() {
    auto *dialog = p_page.findChild<QDialog *>();
    QVERIFY(dialog);
    p_record(*dialog);
    // Also close on a failed assertion inside the recording callback.
    if (dialog->isVisible()) {
      dialog->reject();
    }
  });
  edit->click();
}
} // namespace

void TestSettingsPersistence::test_shortcutRecordingAndRestart() {
  auto &core = m_configMgr->getCoreConfig();
  auto &editor = m_configMgr->getEditorConfig();
  core.setConfiguredShortcuts(CoreConfig::defaultShortcuts());
  editor.setConfiguredShortcuts(EditorConfig::defaultShortcuts());
  core.setCtrlAltShortcutsAllowed(false);
  m_configMgr->getConfig().fromJson(m_configMgr->getConfig().toJson());
  QVERIFY(core.getShortcut(CoreConfig::Settings).isEmpty());

  ShortcutsPage page(*m_services);
  page.load();
  page.resize(760, 560);
  page.show();
  auto *filter = page.findChild<QLineEdit *>();
  auto *table = page.findChild<QTreeWidget *>();
  auto *clear = button(page, QStringLiteral("Clear"));
  auto *restore = button(page, QStringLiteral("Restore Default"));
  QVERIFY(filter && table && clear && restore);
  QVERIFY(page.search(QStringLiteral("SearchDock")));
  filter->setText(QStringLiteral("Open Settings"));
  QVERIFY(table->currentItem());
  QCOMPARE(table->currentItem()->text(1),
           QKeySequence(QStringLiteral("Ctrl+Alt+P")).toString(QKeySequence::NativeText));
  clear->click();
  QVERIFY(page.isRestartNeeded());
  QCOMPARE(core.getConfiguredShortcuts().at(CoreConfig::Settings), QStringLiteral("Ctrl+Alt+P"));
  page.reset();
  QVERIFY(!page.isRestartNeeded());
  QVERIFY(clear->isEnabled());

  filter->setText(QStringLiteral("Global_WakeUp"));
  recordShortcut(page, [](QDialog &p_dialog) {
    auto *field = p_dialog.findChild<QKeySequenceEdit *>();
    QVERIFY(field);
    QCOMPARE(field->maximumSequenceLength(), 1);
    QTest::keyClick(field, Qt::Key_F8);
    p_dialog.reject();
  });
  QVERIFY(!page.isRestartNeeded());
  filter->setText(QStringLiteral("searchdock"));
  recordShortcut(page, [](QDialog &p_dialog) {
    auto *field = p_dialog.findChild<QKeySequenceEdit *>();
    auto *buttons = p_dialog.findChild<QDialogButtonBox *>();
    QVERIFY(field && buttons);
    QTest::keyClick(field, Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(field, Qt::Key_F);
    QTRY_VERIFY(buttons->button(QDialogButtonBox::Ok)->isEnabled());
    buttons->button(QDialogButtonBox::Ok)->click();
  });
  QVERIFY(page.isRestartNeeded());
  QVERIFY(core.getConfiguredShortcuts().at(CoreConfig::SearchDock).isEmpty());
  filter->setText(QStringLiteral("Links Graph"));
  recordShortcut(page, [](QDialog &p_dialog) {
    auto *field = p_dialog.findChild<QKeySequenceEdit *>();
    QVERIFY(field);
    field->setKeySequence(QKeySequence(QStringLiteral("Ctrl+G, Z")));
    p_dialog.accept();
  });
  filter->setText(QStringLiteral("TypeBold"));
  recordShortcut(page, [](QDialog &p_dialog) {
    auto *field = p_dialog.findChild<QKeySequenceEdit *>();
    QVERIFY(field);
    for (const auto &sequence : {QStringLiteral("Ctrl+K"), QStringLiteral("Ctrl+K, F")}) {
      field->setKeySequence(QKeySequence(sequence));
      bool warned = false;
      for (auto *label : p_dialog.findChildren<QLabel *>()) {
        warned |= label->isVisible() && label->text().contains(QStringLiteral("Search Dock"));
      }
      QVERIFY(warned);
    }
    p_dialog.reject();
  });
  clear->click();
  QVERIFY(page.save());
  QCOMPARE(editor.getShortcut(EditorConfig::TypeBold), QStringLiteral("Ctrl+B"));
  QVERIFY(core.getShortcut(CoreConfig::SearchDock).isEmpty());
  const auto persisted = [&]() {
    return m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"))
        .value(QStringLiteral("core"))
        .toObject()
        .value(QStringLiteral("shortcuts"))
        .toObject()
        .value(QStringLiteral("SearchDock"))
        .toString();
  };
  QTRY_COMPARE(persisted(), QStringLiteral("Ctrl+K, F"));
  ConfigMgr2 fresh(m_configService);
  fresh.init();
  QCOMPARE(fresh.getCoreConfig().getShortcut(CoreConfig::SearchDock), QStringLiteral("Ctrl+K, F"));
  QVERIFY(fresh.getEditorConfig().getShortcut(EditorConfig::TypeBold).isEmpty());
  QCOMPARE(fresh.getEditorConfig().getShortcut(EditorConfig::LinksGraph),
           QStringLiteral("Ctrl+G, Z"));
  QVERIFY(fresh.getCoreConfig().getShortcut(CoreConfig::Settings).isEmpty());
  QCOMPARE(fresh.getCoreConfig().getConfiguredShortcuts().at(CoreConfig::Settings),
           QStringLiteral("Ctrl+Alt+P"));
  page.load();
  restore->click();
  QVERIFY(page.save());
  QCOMPARE(editor.getConfiguredShortcuts().at(EditorConfig::TypeBold), QStringLiteral("Ctrl+B"));
}

void TestSettingsPersistence::test_mindMapShortcutAlternativesAndInheritance() {
  auto &config = m_configMgr->getEditorConfig().getMindMapEditorConfig();
  const auto child = QStringLiteral("addChild");
  const QJsonObject original{{child, QJsonArray{QStringLiteral("Ctrl+J")}},
                             {QStringLiteral("unknown"), QJsonValue::Null},
                             {QStringLiteral("editTags"), QJsonArray{17, QStringLiteral("bad")}}};
  config.setConfiguredShortcuts(original);
  ShortcutsPage page(*m_services);
  page.load();
  page.show();
  auto *filter = page.findChild<QLineEdit *>();
  auto *clear = button(page, QStringLiteral("Clear"));
  auto *restore = button(page, QStringLiteral("Restore Default"));
  QVERIFY(filter && clear && restore);
  filter->setText(child);
  recordShortcut(page, [](QDialog &p_dialog) {
    auto *add = button(p_dialog, QStringLiteral("Add Alternative"));
    QVERIFY(add);
    add->click();
    const auto fields = p_dialog.findChildren<QKeySequenceEdit *>();
    QCOMPARE(fields.size(), 2);
    fields.last()->setKeySequence(QKeySequence(Qt::Key_Tab));
    p_dialog.accept();
  });
  QCOMPARE(config.getConfiguredShortcuts(), original);
  QVERIFY(page.save());
  auto expected = original;
  expected[child] = QJsonArray{QStringLiteral("Ctrl+J"), QStringLiteral("Tab")};
  QCOMPARE(config.getConfiguredShortcuts(), expected);
  clear->click();
  QVERIFY(page.save());
  expected[child] = QJsonArray{};
  QCOMPARE(config.getConfiguredShortcuts(), expected);
  page.load();
  restore->click();
  QVERIFY(page.save());
  expected.remove(child);
  QCOMPARE(config.getConfiguredShortcuts(), expected);
  QVERIFY(clear->isEnabled());
}

void TestSettingsPersistence::test_linkPreviewPreferenceRequiresApplyAndPersists() {
  auto &config = m_configMgr->getEditorConfig();
  config.setLinkPreviewEnabled(true);
  {
    EditorPage unapplied(*m_services);
    unapplied.load();
    auto *enabled = unapplied.findChild<QCheckBox *>(QStringLiteral("linkPreviewEnabledCheckBox"));
    QVERIFY(enabled);
    QVERIFY(enabled->isChecked());
    enabled->setChecked(false);
    QVERIFY(config.getLinkPreviewEnabled());
  }

  EditorPage page(*m_services);
  page.load();
  auto *enabled = page.findChild<QCheckBox *>(QStringLiteral("linkPreviewEnabledCheckBox"));
  QVERIFY(enabled);
  QVERIFY(enabled->isChecked());
  QVERIFY(page.search(QStringLiteral("preview")));
  const auto persisted = [&] {
    return m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"))
        .value(QStringLiteral("editor"))
        .toObject()
        .value(QStringLiteral("core"))
        .toObject()
        .value(QStringLiteral("linkPreviewEnabled"));
  };
  for (const bool value : {false, true}) {
    enabled->setChecked(value);
    QCOMPARE(config.getLinkPreviewEnabled(), !value);
    QVERIFY(!page.isRestartNeeded());
    // Settings Apply invokes this page's save path.
    QVERIFY(page.save());
    QCOMPARE(config.getLinkPreviewEnabled(), value);
    QTRY_COMPARE(persisted(), QJsonValue(value));

    ConfigMgr2 freshManager(m_configService);
    freshManager.init();
    QCOMPARE(freshManager.getEditorConfig().getLinkPreviewEnabled(), value);
    ServiceLocator freshServices;
    freshServices.registerService<ConfigMgr2>(&freshManager);
    freshServices.registerService<HookManager>(m_hooks);
    EditorPage recreated(freshServices);
    recreated.load();
    auto *reloaded = recreated.findChild<QCheckBox *>(QStringLiteral("linkPreviewEnabledCheckBox"));
    QVERIFY(reloaded);
    QCOMPARE(reloaded->isChecked(), value);
  }
}

void TestSettingsPersistence::test_mindMapPreferencesPersistAndReset() {
  auto &config = m_configMgr->getEditorConfig().getMindMapEditorConfig();
  const QJsonObject shortcuts{{QStringLiteral("addChild"), QJsonArray{QStringLiteral("Ctrl+J")}},
                              {QStringLiteral("toggleBold"), QJsonArray{}},
                              {QStringLiteral("unknown"), QJsonValue::Null}};
  config.fromJson(QJsonObject{{QStringLiteral("shortcuts"), shortcuts}});
  MindMapEditorPage page(*m_services);
  page.load();
  auto *family = page.findChild<QLineEdit *>(QStringLiteral("mindMapFontFamily"));
  auto *size = page.findChild<QSpinBox *>(QStringLiteral("mindMapFontSize"));
  auto *limit = page.findChild<QSpinBox *>(QStringLiteral("mindMapUndoLimit"));
  auto *confirm = page.findChild<QCheckBox *>(QStringLiteral("mindMapConfirmSubtreeDeletion"));
  auto *colors = page.findChild<QCheckBox *>(QStringLiteral("mindMapAutoRandomBranchColor"));
  auto *numbering = page.findChild<QCheckBox *>(QStringLiteral("mindMapAutoSectionNumbering"));
  auto *separate =
      page.findChild<QCheckBox *>(QStringLiteral("mindMapSeparateNodePropertiesPanel"));
  QVERIFY(family && size && limit && confirm && colors && numbering && separate);
  QVERIFY(separate->isChecked());
  QVERIFY(config.getSeparateNodePropertiesPanel());
  const auto savedDefaults = config.toJson();
  family->setText(QStringLiteral("  Missing Font, Noto Sans  "));
  size->setValue(18);
  limit->setValue(2);
  confirm->setChecked(false);
  colors->setChecked(false);
  numbering->setChecked(false);
  separate->setChecked(false);
  QCOMPARE(config.toJson(), savedDefaults);
  QVERIFY(!page.isRestartNeeded());
  QVERIFY(page.save());
  QCOMPARE(config.getFontFamily(), QStringLiteral("Missing Font, Noto Sans"));
  QCOMPARE(config.getFontPointSize(), 18);
  QCOMPARE(config.getUndoLimit(), 2);
  QVERIFY(!config.getConfirmSubtreeDeletion() && !config.getAutoRandomBranchColor());
  QVERIFY(!config.getSeparateNodePropertiesPanel());
  QVERIFY(!config.getAutoSectionNumbering());
  QCOMPARE(config.toJson().value(QStringLiteral("shortcuts")).toObject(), shortcuts);
  for (const auto &query :
       {QStringLiteral("font"), QStringLiteral("undo"), QStringLiteral("branch"),
        QStringLiteral("shortcuts"), QStringLiteral("properties"), QStringLiteral("Tools")}) {
    QVERIFY(page.search(query));
  }
  const auto persisted = [&] {
    return m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"))
        .value(QStringLiteral("editor"))
        .toObject()
        .value(QStringLiteral("mindMapEditor"))
        .toObject();
  };
  QTRY_COMPARE(persisted(), config.toJson());
  {
    ConfigMgr2 freshManager(m_configService);
    freshManager.init();
    QCOMPARE(freshManager.getEditorConfig().getMindMapEditorConfig().toJson(), config.toJson());
    m_services->registerService<ConfigMgr2>(&freshManager);
    MindMapEditorPage freshPage(*m_services);
    freshPage.load();
    QCOMPARE(freshPage.findChild<QLineEdit *>(QStringLiteral("mindMapFontFamily"))->text(),
             config.getFontFamily());
    QCOMPARE(freshPage.findChild<QSpinBox *>(QStringLiteral("mindMapFontSize"))->value(), 18);
    QCOMPARE(freshPage.findChild<QSpinBox *>(QStringLiteral("mindMapUndoLimit"))->value(), 2);
    QVERIFY(!freshPage.findChild<QCheckBox *>(QStringLiteral("mindMapConfirmSubtreeDeletion"))
                 ->isChecked());
    QVERIFY(!freshPage.findChild<QCheckBox *>(QStringLiteral("mindMapAutoRandomBranchColor"))
                 ->isChecked());
    QVERIFY(!freshPage.findChild<QCheckBox *>(QStringLiteral("mindMapSeparateNodePropertiesPanel"))
                 ->isChecked());
    QVERIFY(!freshPage.findChild<QCheckBox *>(QStringLiteral("mindMapAutoSectionNumbering"))
                 ->isChecked());
    m_services->registerService<ConfigMgr2>(m_configMgr);
  }
  family->setText(QStringLiteral("Discarded"));
  size->setValue(40);
  limit->setValue(0);
  confirm->setChecked(true);
  colors->setChecked(true);
  numbering->setChecked(true);
  separate->setChecked(true);
  page.reset();
  QCOMPARE(family->text(), QStringLiteral("Missing Font, Noto Sans"));
  QCOMPARE(size->value(), 18);
  QCOMPARE(limit->value(), 2);
  QVERIFY(!confirm->isChecked() && !colors->isChecked());
  QVERIFY(!separate->isChecked());
  QVERIFY(!numbering->isChecked());
  family->clear();
  size->setValue(0);
  QVERIFY(page.save());
  QVERIFY(config.getFontFamily().isEmpty());
  QCOMPARE(config.getFontPointSize(), 0);
  QCOMPARE(config.getUndoLimit(), 2);
  QVERIFY(!config.getConfirmSubtreeDeletion() && !config.getAutoRandomBranchColor());
  QCOMPARE(config.toJson().value(QStringLiteral("shortcuts")).toObject(), shortcuts);
  QTRY_COMPARE(persisted(), config.toJson());
  separate->setChecked(true);
  QVERIFY(!page.isRestartNeeded());
  QVERIFY(page.save());
  QVERIFY(config.getSeparateNodePropertiesPanel());
  QTRY_COMPARE(persisted(), config.toJson());
  separate->setChecked(false);
  page.load();
  QVERIFY(separate->isChecked());
}

void TestSettingsPersistence::test_richTextEditorPreferencesPersistAndPreservePrecision() {
  auto &config = m_configMgr->getEditorConfig().getRichTextEditorConfig();
  // Seed high-precision line spacing and large maxImageWidth to verify saving an unrelated
  // checkbox does not silently truncate or clamp untouched preferences.
  config.setLineSpacing(1.25);
  config.setMaxImageWidth(12000);

  RichTextEditorPage page(*m_services);
  page.load();
  auto *centerCursor = page.findChild<QComboBox *>(QStringLiteral("richTextCenterCursor"));
  auto *wrapMode = page.findChild<QComboBox *>(QStringLiteral("richTextWrapMode"));
  auto *tabStop = page.findChild<QSpinBox *>(QStringLiteral("richTextTabStopWidth"));
  auto *lineSpacing = page.findChild<QDoubleSpinBox *>(QStringLiteral("richTextLineSpacing"));
  auto *highlightLine = page.findChild<QCheckBox *>(QStringLiteral("richTextHighlightCursorLine"));
  auto *constrainImg = page.findChild<QCheckBox *>(QStringLiteral("richTextConstrainImageWidth"));
  auto *maxImgWidth = page.findChild<QSpinBox *>(QStringLiteral("richTextMaxImageWidth"));
  auto *codeLang = page.findChild<QCheckBox *>(QStringLiteral("richTextCodeBlockLanguageSelector"));
  auto *codeWrap = page.findChild<QCheckBox *>(QStringLiteral("richTextCodeBlockLineWrap"));
  auto *numbering = page.findChild<QCheckBox *>(QStringLiteral("richTextAutoSectionNumber"));
  QVERIFY(numbering && !numbering->isChecked());
  QVERIFY(centerCursor && wrapMode && tabStop && lineSpacing && highlightLine && constrainImg &&
          maxImgWidth && codeLang && codeWrap);

  QCOMPARE(lineSpacing->value(), 1.25);
  QCOMPARE(maxImgWidth->value(), 12000);
  QVERIFY(!highlightLine->isChecked());

  // Toggle only one checkbox and save; untouched values must stay intact.
  highlightLine->setChecked(true);
  QVERIFY(!page.isRestartNeeded());
  QVERIFY(page.save());
  QCOMPARE(config.getLineSpacing(), 1.25);
  QCOMPARE(config.getMaxImageWidth(), 12000);
  QVERIFY(config.getHighlightCursorLine());

  // Edit all remaining controls and verify persistence across a fresh ConfigMgr2.
  centerCursor->setCurrentIndex(
      centerCursor->findData(static_cast<int>(RichTextEditorConfig::CenterCursor::CenterOnBottom)));
  wrapMode->setCurrentIndex(
      wrapMode->findData(static_cast<int>(RichTextEditorConfig::WrapMode::WordWrapOrAnywhere)));
  tabStop->setValue(8);
  lineSpacing->setValue(1.75);
  constrainImg->setChecked(false);
  maxImgWidth->setValue(1400);
  codeLang->setChecked(false);
  codeWrap->setChecked(true);
  numbering->setChecked(true);
  QVERIFY(page.save());
  QVERIFY(config.getAutoSectionNumberEnabled());

  const auto persisted = [&] {
    return m_configService->getConfigByName(DataLocation::App, QStringLiteral("vnotex"))
        .value(QStringLiteral("editor"))
        .toObject()
        .value(QStringLiteral("richTextEditor"))
        .toObject();
  };
  QTRY_COMPARE(persisted(), config.toJson());

  {
    ConfigMgr2 freshManager(m_configService);
    freshManager.init();
    QCOMPARE(freshManager.getEditorConfig().getRichTextEditorConfig().toJson(), config.toJson());
    m_services->registerService<ConfigMgr2>(&freshManager);
    RichTextEditorPage freshPage(*m_services);
    freshPage.load();
    QCOMPARE(freshPage.findChild<QComboBox *>(QStringLiteral("richTextCenterCursor"))
                 ->currentData()
                 .toInt(),
             static_cast<int>(RichTextEditorConfig::CenterCursor::CenterOnBottom));
    QCOMPARE(
        freshPage.findChild<QComboBox *>(QStringLiteral("richTextWrapMode"))->currentData().toInt(),
        static_cast<int>(RichTextEditorConfig::WrapMode::WordWrapOrAnywhere));
    QCOMPARE(freshPage.findChild<QSpinBox *>(QStringLiteral("richTextTabStopWidth"))->value(), 8);
    QCOMPARE(freshPage.findChild<QDoubleSpinBox *>(QStringLiteral("richTextLineSpacing"))->value(),
             1.75);
    QVERIFY(freshPage.findChild<QCheckBox *>(QStringLiteral("richTextHighlightCursorLine"))
                ->isChecked());
    QVERIFY(!freshPage.findChild<QCheckBox *>(QStringLiteral("richTextConstrainImageWidth"))
                 ->isChecked());
    QCOMPARE(freshPage.findChild<QSpinBox *>(QStringLiteral("richTextMaxImageWidth"))->value(),
             1400);
    QVERIFY(!freshPage.findChild<QCheckBox *>(QStringLiteral("richTextCodeBlockLanguageSelector"))
                 ->isChecked());
    QVERIFY(
        freshPage.findChild<QCheckBox *>(QStringLiteral("richTextCodeBlockLineWrap"))->isChecked());
    QVERIFY(
        freshPage.findChild<QCheckBox *>(QStringLiteral("richTextAutoSectionNumber"))->isChecked());
    m_services->registerService<ConfigMgr2>(m_configMgr);
  }

  for (const auto &query :
       {QStringLiteral("wrap"), QStringLiteral("spacing"), QStringLiteral("cursor"),
        QStringLiteral("image"), QStringLiteral("code block"), QStringLiteral("section number")}) {
    QVERIFY(page.search(query));
  }

  // Unsaved edits revert on reset().
  tabStop->setValue(2);
  highlightLine->setChecked(false);
  numbering->setChecked(false);
  page.reset();
  QCOMPARE(tabStop->value(), 8);
  QVERIFY(highlightLine->isChecked());
  QVERIFY(numbering->isChecked());
}

} // namespace tests

QTEST_MAIN(tests::TestSettingsPersistence)
#include "test_settings_persistence.moc"
