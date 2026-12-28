#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QPushButton>
#include <QTemporaryDir>
#include <QUuid>

#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <memory>

#include <controllers/momostickercontroller.h>
#include <controllers/momoviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/hookcontext.h>
#include <core/hooknames.h>
#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/syncservice.h>
#include <core/services/syncworkqueuemanager.h>
#include <core/sessionconfig.h>
#include <gui/services/stickerfactory.h>
#include <gui/services/themeservice.h>
#include <gui/services/viewwindowfactory.h>
#include <models/momomodels.h>
#include <vtextedit/vtextedit.h>
#include <vxcore/vxcore.h>
#include <widgets/dashboard/momosticker.h>
#include <widgets/editors/simplemarkdowneditor.h>
#include <widgets/momobrowsewidget.h>
#include <widgets/momoviewwindow.h>

using namespace vnotex;

namespace tests {

namespace {

QByteArray readBytes(const QString &p_path) {
  QFile file(p_path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

class TestMomoViewWindow : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void init();
  void cleanup();
  void cleanupTestCase();

  void factoryAndFileTypeRouting();
  void submitAppendsMemosAndKeepsFileTagsEmpty();
  void draftPersistenceReopenAndFinalize();
  void saveHookCancelDoesNotDuplicateOnRetry();
  void repeatedSaveAndSiblingSplitReconciliation();
  void crlfConversionPreservesDraftRoundTrip();
  void attachmentScanExcludesRepeatedReferenceLabels();
  void readOnlyBufferDisablesComposer();
  void bufferReplacementSwitchesDrafts();
  void browseLazyParseCtrlFAndFiltering();
  void browseInlineEditDeleteAndDraftPreservation();
  void browseDirtyInlineEditGuardsAndForeignPublication();
  void browseBufferReplacementResetsModeAndFilters();
  void browseCrlfOpenWithoutEditPreservesDisk();
  void readOnlyBrowseShowsMemosWithoutMutation();
  void stickerFactoryAndUiStructure();
  void stickerAutoCreatesDefaultFileAndRecordsViaCtrlEnter();
  void stickerPreservesLiveMomoViewWindowUnsavedDraft();
  void stickerSelectsUnindexedBundledFileAndTwoStickersSettle();
  void stickerCancelledSaveAndReadOnlyHooks();

private:
  Buffer2 createAndOpenMomo(const QString &p_name, const QByteArray &p_initialContent = {});
  QString filePath(const QString &p_name) const {
    return m_notebooks->buildAbsolutePath(m_notebook, p_name);
  }

  QTemporaryDir m_dir;
  VxCoreContextHandle m_context = nullptr;
  ServiceLocator m_services;
  std::unique_ptr<ConfigCoreService> m_configCore;
  std::unique_ptr<ConfigMgr2> m_config;
  std::unique_ptr<FileTypeCoreService> m_fileTypes;
  std::unique_ptr<HookManager> m_hooks;
  std::unique_ptr<NotebookIoGate> m_gate;
  std::unique_ptr<SyncWorkQueueManager> m_queues;
  std::unique_ptr<NotebookCoreService> m_notebooks;
  std::unique_ptr<BufferService> m_buffers;
  std::unique_ptr<SyncService> m_sync;
  std::unique_ptr<ThemeService> m_theme;
  QString m_notebook;
};

void TestMomoViewWindow::initTestCase() {
  QVERIFY(m_dir.isValid());
  vxcore_set_test_mode(1);
  vxcore_clear_test_directory();
  QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);

  m_configCore = std::make_unique<ConfigCoreService>(m_context);
  m_config = std::make_unique<ConfigMgr2>(m_configCore.get());
  m_config->init();
  m_fileTypes = std::make_unique<FileTypeCoreService>(m_context, QStringLiteral("en_US"));
  m_hooks = std::make_unique<HookManager>();
  m_gate = std::make_unique<NotebookIoGate>();
  m_queues = std::make_unique<SyncWorkQueueManager>();
  m_notebooks = std::make_unique<NotebookCoreService>(m_context);
  m_notebooks->setHookManager(m_hooks.get());
  m_notebooks->setNotebookIoGate(m_gate.get());
  m_buffers =
      std::make_unique<BufferService>(m_context, m_hooks.get(), m_gate.get(), AutoSavePolicy::None);
  m_buffers->setSyncWorkQueueManager(m_queues.get());

  m_services.registerService(m_configCore.get());
  m_services.registerService(m_config.get());
  m_services.registerService(m_fileTypes.get());
  m_services.registerService(m_hooks.get());
  m_services.registerService(m_gate.get());
  m_services.registerService(m_queues.get());
  m_services.registerService(m_notebooks.get());
  m_services.registerService(m_buffers.get());
  m_sync = std::make_unique<SyncService>(m_services);
  m_services.registerService(m_sync.get());
}

void TestMomoViewWindow::init() {
  ThemeServiceConfig themeCfg;
  themeCfg.themeName = QStringLiteral("pure");
  themeCfg.locale = QStringLiteral("en_US");
  themeCfg.appDataPath = QStringLiteral(VNOTE_SRC_DIR "/data/extra");
  m_theme = std::make_unique<ThemeService>(themeCfg);
  m_services.registerService(m_theme.get());

  const QString root = m_dir.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
  m_notebook = m_notebooks->createNotebook(root, QStringLiteral("{\"name\":\"MomoTest\"}"),
                                           NotebookType::Bundled);
  QVERIFY(!m_notebook.isEmpty());
  m_config->getSessionConfig().setMomoStickerFilePath({});
}

void TestMomoViewWindow::cleanup() {
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  m_theme.reset();
  if (m_notebooks && !m_notebook.isEmpty()) {
    m_notebooks->closeNotebook(m_notebook);
  }
  m_notebook.clear();
}

void TestMomoViewWindow::cleanupTestCase() {
  if (m_sync) {
    m_sync->shutdown();
    m_sync.reset();
  }
  m_buffers.reset();
  m_notebooks.reset();
  m_queues.reset();
  m_gate.reset();
  m_hooks.reset();
  m_fileTypes.reset();
  m_config.reset();
  m_configCore.reset();
  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

Buffer2 TestMomoViewWindow::createAndOpenMomo(const QString &p_name,
                                              const QByteArray &p_initialContent) {
  const QString fileId = m_notebooks->createFile(m_notebook, QString(), p_name);
  Q_ASSERT(!fileId.isEmpty());
  if (!p_initialContent.isEmpty()) {
    QFile file(filePath(p_name));
    const bool opened = file.open(QIODevice::WriteOnly | QIODevice::Truncate);
    Q_ASSERT(opened);
    file.write(p_initialContent);
    file.close();
  }
  return m_buffers->openBuffer(NodeIdentifier{m_notebook, p_name});
}

void TestMomoViewWindow::factoryAndFileTypeRouting() {
  const FileType ft = m_fileTypes->getFileType(QStringLiteral("inbox/ideas.momo"));
  QCOMPARE(ft.m_typeName, QStringLiteral("Momo"));
  QCOMPARE(ft.preferredSuffix(), QStringLiteral("momo"));
  QVERIFY(ft.m_isNewable);
  QVERIFY(ft.m_isSearchable);

  ViewWindowFactory factory;
  factory.registerBuiltInCreators();
  QVERIFY(factory.hasCreator(QStringLiteral("Momo")));

  Buffer2 buffer = createAndOpenMomo(QStringLiteral("routing.momo"));
  QVERIFY(buffer.isValid());
  std::unique_ptr<ViewWindow2> win(
      factory.create(QStringLiteral("Momo"), m_services, buffer, nullptr, ViewWindowMode::Edit));
  QVERIFY(qobject_cast<MomoViewWindow *>(win.get()) != nullptr);
  QVERIFY(win->aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::submitAppendsMemosAndKeepsFileTagsEmpty() {
  const QString name = QStringLiteral("capture.momo");
  Buffer2 buffer = createAndOpenMomo(name);
  QVERIFY(buffer.isValid());

  MomoViewWindow win(m_services, buffer);
  win.resize(900, 600);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  QVERIFY(win.getComposerEditor()->toPlainText().isEmpty());
  QVERIFY(!win.getSubmitButton()->isEnabled());

  // First memo submitted via Record button.
  win.getComposerEditor()->setPlainText(QStringLiteral("First quick memo #idea #work/vnote"));
  QVERIFY(win.getSubmitButton()->isEnabled());
  win.getSubmitButton()->click();

  QVERIFY(win.getComposerEditor()->toPlainText().isEmpty());
  QVERIFY(!win.getSubmitButton()->isEnabled());
  QVERIFY(!win.isModified());

  // Second memo submitted via Ctrl+Return shortcut.
  win.getComposerEditor()->setPlainText(QStringLiteral("Second memo via shortcut #daily"));
  win.getComposerEditor()->getTextEdit()->setFocus();
  QTest::keyClick(win.getComposerEditor()->getTextEdit(), Qt::Key_Return, Qt::ControlModifier);

  QVERIFY(win.getComposerEditor()->toPlainText().isEmpty());
  QVERIFY(!win.isModified());

  const QString diskContent = QString::fromUtf8(readBytes(filePath(name)));
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(diskContent, &parsed));
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("First quick memo #idea #work/vnote"));
  QCOMPARE(items[0].toObject().value(QStringLiteral("tags")).toArray(),
           QJsonArray({QStringLiteral("idea"), QStringLiteral("work/vnote")}));
  QCOMPARE(items[0].toObject().value(QStringLiteral("isDraft")).toBool(), false);
  QCOMPARE(items[1].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Second memo via shortcut #daily"));
  QCOMPARE(items[1].toObject().value(QStringLiteral("tags")).toArray(),
           QJsonArray({QStringLiteral("daily")}));

  // Memo inline tags must NOT be attached to the .momo file itself.
  const QJsonObject fileInfo = m_notebooks->getFileInfo(m_notebook, name);
  QVERIFY(fileInfo.value(QStringLiteral("tags")).toArray().isEmpty());

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::draftPersistenceReopenAndFinalize() {
  const QString name = QStringLiteral("drafts.momo");
  Buffer2 buffer = createAndOpenMomo(name);
  QVERIFY(buffer.isValid());

  {
    MomoViewWindow win(m_services, buffer);
    win.getComposerEditor()->setPlainText(QStringLiteral("Finalized #one"));
    win.submitMemo();

    // Type unfinished memo and close: forceAutoSave persists it as a draft.
    win.getComposerEditor()->setPlainText(QStringLiteral("Unfinished draft #wip"));
    QVERIFY(win.aboutToClose(false));
  }
  m_buffers->closeBuffer(buffer.id());

  // Verify draft was persisted to disk marked as draft.
  const QString savedContent = QString::fromUtf8(readBytes(filePath(name)));
  MomoDraftInfo diskDraft;
  QVERIFY(MomoViewWindowController::readDraft(savedContent, &diskDraft));
  QVERIFY(diskDraft.m_valid);
  QCOMPARE(diskDraft.m_body, QStringLiteral("Unfinished draft #wip"));
  QCOMPARE(diskDraft.m_tags, QStringList{QStringLiteral("wip")});

  // Reopen: composer must restore the draft body, and submitting finalizes it in place.
  Buffer2 reopened = m_buffers->openBuffer(NodeIdentifier{m_notebook, name});
  QVERIFY(reopened.isValid());
  {
    MomoViewWindow win(m_services, reopened);
    QCOMPARE(win.getComposerEditor()->toPlainText(), QStringLiteral("Unfinished draft #wip"));
    win.submitMemo();
    QVERIFY(win.getComposerEditor()->toPlainText().isEmpty());
    QVERIFY(win.aboutToClose(false));
  }
  m_buffers->closeBuffer(reopened.id());

  const QString finalizedContent = QString::fromUtf8(readBytes(filePath(name)));
  MomoDraftInfo noDraft;
  QVERIFY(MomoViewWindowController::readDraft(finalizedContent, &noDraft));
  QVERIFY(!noDraft.m_valid);
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(finalizedContent, &parsed));
  QCOMPARE(parsed.value(QStringLiteral("items")).toArray().size(), 2);
}

void TestMomoViewWindow::saveHookCancelDoesNotDuplicateOnRetry() {
  const QString name = QStringLiteral("cancel.momo");
  Buffer2 buffer = createAndOpenMomo(name);
  QVERIFY(buffer.isValid());

  bool cancelNextSave = true;
  const int hookId = m_hooks->addAction(
      HookNames::FileBeforeSave,
      [&cancelNextSave](HookContext &p_ctx, const QVariantMap &) {
        if (cancelNextSave) {
          cancelNextSave = false;
          p_ctx.cancel();
        }
      },
      10);

  MomoViewWindow win(m_services, buffer);
  win.getComposerEditor()->setPlainText(QStringLiteral("Memo under cancelled save"));
  win.submitMemo();

  // Composer was cleared and memo remains dirty in buffer (not duplicated).
  QVERIFY(win.getComposerEditor()->toPlainText().isEmpty());
  QVERIFY(win.isModified());

  // Subsequent save persists the single memo cleanly.
  QVERIFY(win.save());
  QVERIFY(!win.isModified());

  m_hooks->removeAction(hookId);

  const QString diskContent = QString::fromUtf8(readBytes(filePath(name)));
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(diskContent, &parsed));
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  QCOMPARE(items.size(), 1);
  QCOMPARE(items[0].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Memo under cancelled save"));

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::repeatedSaveAndSiblingSplitReconciliation() {
  const QString name = QStringLiteral("split.momo");
  Buffer2 buffer = createAndOpenMomo(name);
  QVERIFY(buffer.isValid());

  MomoViewWindow winA(m_services, buffer);
  MomoViewWindow winB(m_services, buffer);
  winA.show();
  winB.show();
  QVERIFY(QTest::qWaitForWindowExposed(&winA));
  QVERIFY(QTest::qWaitForWindowExposed(&winB));
  winA.activateWindow();
  winA.getComposerEditor()->getTextEdit()->setFocus();
  QVERIFY(QTest::qWaitFor(
      [&]() { return m_buffers->isActiveWriter(buffer.id(), reinterpret_cast<quintptr>(&winA)); },
      3000));
  // Repeated saves in the same view must succeed after own publication advances core revision.
  winA.getComposerEditor()->setPlainText(QStringLiteral("Draft in A"));
  QVERIFY(winA.save());
  QVERIFY(winA.save());

  // Immediately after A's publication, before B's queued refresh runs, B must stay read-only.
  winA.submitMemo();
  if (!winB.getController()->getBackingSource().contains(QStringLiteral("Draft in A"))) {
    QVERIFY(winB.getComposerEditor()->isReadOnly());
    QVERIFY(!winB.getSubmitButton()->isEnabled());
  }
  QVERIFY(QTest::qWaitFor(
      [&]() {
        return winB.getController()->getBackingSource().contains(QStringLiteral("Draft in A")) &&
               winB.getComposerEditor()->toPlainText().isEmpty() &&
               !winB.getComposerEditor()->isReadOnly();
      },
      3000));

  // Focusing B performs the normal split-view writer handoff before submitting B's memo.
  winB.activateWindow();
  winB.getComposerEditor()->getTextEdit()->setFocus();
  QVERIFY(QTest::qWaitFor(
      [&]() { return m_buffers->isActiveWriter(buffer.id(), reinterpret_cast<quintptr>(&winB)); },
      3000));
  winB.getComposerEditor()->setPlainText(QStringLiteral("Memo from B"));
  winB.submitMemo();

  const QString diskContent = QString::fromUtf8(readBytes(filePath(name)));
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(diskContent, &parsed));
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Draft in A"));
  QCOMPARE(items[1].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Memo from B"));

  QVERIFY(winA.aboutToClose(true));
  QVERIFY(winB.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::crlfConversionPreservesDraftRoundTrip() {
  const QString name = QStringLiteral("crlf.momo");
  Buffer2 buffer = createAndOpenMomo(name);
  QVERIFY(buffer.isValid());

  {
    MomoViewWindow win(m_services, buffer);
    win.getComposerEditor()->setPlainText(QStringLiteral("Line one #crlf\nLine two"));
    QVERIFY(win.aboutToClose(false));
  }
  m_buffers->closeBuffer(buffer.id());

  // Simulate CRLF line-ending conversion on disk (e.g. notebook/Git CRLF override).
  QByteArray bytes = readBytes(filePath(name));
  bytes.replace("\r\n", "\n");
  bytes.replace("\n", "\r\n");
  {
    QFile file(filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(bytes), qint64(bytes.size()));
  }

  Buffer2 reopened = m_buffers->openBuffer(NodeIdentifier{m_notebook, name});
  QVERIFY(reopened.isValid());
  {
    MomoViewWindow win(m_services, reopened);
    QCOMPARE(win.getComposerEditor()->toPlainText(), QStringLiteral("Line one #crlf\nLine two"));
    win.submitMemo();
    QVERIFY(win.aboutToClose(false));
  }
  m_buffers->closeBuffer(reopened.id());

  const QString finalContent = QString::fromUtf8(readBytes(filePath(name)));
  MomoDraftInfo noDraft;
  QVERIFY(MomoViewWindowController::readDraft(finalContent, &noDraft));
  QVERIFY(!noDraft.m_valid);
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(finalContent, &parsed));
  QCOMPARE(parsed.value(QStringLiteral("items")).toArray().size(), 1);
}

void TestMomoViewWindow::readOnlyBufferDisablesComposer() {
  MemoryBufferSource roSource;
  roSource.address = QStringLiteral("vx://momo-ro/test.momo");
  roSource.displayName = QStringLiteral("test.momo");
  roSource.editorType = QStringLiteral("Momo");
  roSource.readOnly = true;
  Buffer2 roBuffer = m_buffers->openMemoryBuffer(std::move(roSource));
  QVERIFY(roBuffer.isReadOnly());

  MomoViewWindow win(m_services, roBuffer);
  QVERIFY(win.getComposerEditor()->isReadOnly());
  QVERIFY(!win.getSubmitButton()->isEnabled());
  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(roBuffer.id());
}

void TestMomoViewWindow::bufferReplacementSwitchesDrafts() {
  QString contentA;
  QVERIFY(MomoViewWindowController::saveDraft(QString(), QStringLiteral("Draft A"),
                                              QStringLiteral("2026-12-28T01:00:00Z"),
                                              QStringLiteral("id-a"), &contentA));
  QString contentB;
  QVERIFY(MomoViewWindowController::saveDraft(QString(), QStringLiteral("Draft B"),
                                              QStringLiteral("2026-12-28T02:00:00Z"),
                                              QStringLiteral("id-b"), &contentB));

  Buffer2 bufA = createAndOpenMomo(QStringLiteral("a.momo"), contentA.toUtf8());
  Buffer2 bufB = createAndOpenMomo(QStringLiteral("b.momo"), contentB.toUtf8());
  QVERIFY(bufA.isValid());
  QVERIFY(bufB.isValid());

  MomoViewWindow win(m_services, bufA);
  QCOMPARE(win.getComposerEditor()->toPlainText(), QStringLiteral("Draft A"));

  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  QVERIFY(win.replaceBuffer(bufB, settings));
  QCOMPARE(win.getComposerEditor()->toPlainText(), QStringLiteral("Draft B"));

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(bufA.id());
  m_buffers->closeBuffer(bufB.id());
}

void TestMomoViewWindow::attachmentScanExcludesRepeatedReferenceLabels() {
  class ExposedMomoWindow : public MomoViewWindow {
  public:
    using MomoViewWindow::getAttachmentScanExcludedPaths;
    using MomoViewWindow::MomoViewWindow;
  };

  QString content;
  QVERIFY(MomoViewWindowController::appendMemo(
      QString(), QStringLiteral("First ![a][img]\n\n    ```indented\n\n[img]: vx_images/one.png"),
      QStringLiteral("2026-12-28T10:00:00Z"), QStringLiteral("m1"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(
      content, QStringLiteral("Second ![b][img]\n\n[img]: vx_images/two.png"),
      QStringLiteral("2026-12-28T10:05:00Z"), QStringLiteral("m2"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(
      content,
      QStringLiteral("Third ![c][img]\n\n```md\n## 2026-12-28 10:09:00\n"
                     "<!-- momo-item: {\"id\":\"ex\"} -->\n```\n\n[img]: vx_images/three.png"),
      QStringLiteral("2026-12-28T10:10:00Z"), QStringLiteral("m3"), &content));
  content.append(QStringLiteral("\r##\t2026-12-28 10:15:00\r<!-- momo-item: {\"id\":\"m4\"} -->\r\r"
                                "Fourth ![d][img]\r\r[img]: vx_images/four.png\r"));

  Buffer2 buffer = createAndOpenMomo(QStringLiteral("images.momo"), content.toUtf8());
  QVERIFY(buffer.isValid());

  ExposedMomoWindow win(m_services, buffer);
  const auto excluded = win.getAttachmentScanExcludedPaths();
  QVERIFY(excluded.has_value());
  const QString base = buffer.getResourceBasePath();
  QVERIFY(excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/one.png"))));
  QVERIFY(excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/two.png"))));
  QVERIFY(excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/three.png"))));
  QVERIFY(excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/four.png"))));
  QVERIFY(!excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/loose.png"))));

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::browseLazyParseCtrlFAndFiltering() {
  QString content;
  QVERIFY(MomoViewWindowController::appendMemo(QString(), QStringLiteral("Alpha #work #work/vnote"),
                                               QStringLiteral("2026-12-27T08:00:00Z"),
                                               QStringLiteral("m1"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(content, QStringLiteral("Beta #work/ideas"),
                                               QStringLiteral("2026-12-28T09:00:00Z"),
                                               QStringLiteral("m2"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(content, QStringLiteral("Gamma plain untagged"),
                                               QStringLiteral("2026-12-28T10:00:00Z"),
                                               QStringLiteral("m3"), &content));

  Buffer2 buffer = createAndOpenMomo(QStringLiteral("browse.momo"), content.toUtf8());
  QVERIFY(buffer.isValid());

  MomoViewWindow win(m_services, buffer);
  win.resize(960, 640);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  // Opening in Capture must NOT eagerly parse or construct BrowseWidget.
  QVERIFY(!win.isBrowseMode());
  QVERIFY(win.getBrowseWidget() == nullptr);
  QVERIFY(!win.getController()->isBrowseParsed());

  // Ctrl+F activates Browse mode, parses lazily, and focuses the search input.
  win.activateWindow();
  win.getComposerEditor()->getTextEdit()->setFocus();
  QTest::keyClick(win.getComposerEditor()->getTextEdit(), Qt::Key_F, Qt::ControlModifier);
  QVERIFY(win.isBrowseMode());
  QVERIFY(win.getBrowseWidget() != nullptr);
  QVERIFY(win.getController()->isBrowseParsed());
  QTRY_VERIFY(win.getBrowseWidget()->searchEdit()->hasFocus());
  QCOMPARE(win.getBrowseWidget()->listModel()->rowCount(), 3);
  QCOMPARE(win.getBrowseWidget()->proxyModel()->rowCount(), 3);
  // Default sort: newest first (m3, m2, m1).
  QCOMPARE(win.getBrowseWidget()->proxyModel()->index(0, 0).data(MomoListModel::IdRole).toString(),
           QStringLiteral("m3"));

  // Hierarchical tag counts deduplicated per memo: m1 has #work & #work/vnote, m2 has #work/ideas.
  const auto tagCounts = win.getBrowseWidget()->listModel()->hierarchicalTagCounts();
  QCOMPARE(tagCounts.value(QStringLiteral("work")), 2);
  QCOMPARE(tagCounts.value(QStringLiteral("work/vnote")), 1);
  QCOMPARE(tagCounts.value(QStringLiteral("work/ideas")), 1);

  // Filter by parent tag #work -> matches m1 and m2.
  win.getBrowseWidget()->proxyModel()->setTagFilter(QStringLiteral("work"));
  QCOMPARE(win.getBrowseWidget()->proxyModel()->rowCount(), 2);

  // Filter by child tag #work/vnote -> matches m1 only.
  win.getBrowseWidget()->proxyModel()->setTagFilter(QStringLiteral("work/vnote"));
  QCOMPARE(win.getBrowseWidget()->proxyModel()->rowCount(), 1);
  QCOMPARE(win.getBrowseWidget()->proxyModel()->index(0, 0).data(MomoListModel::IdRole).toString(),
           QStringLiteral("m1"));

  // Icon-only sort button menu actions + TreeChildCountDelegate count badges + no scope scrollbar.
  QCOMPARE(win.getBrowseWidget()->sortButton()->toolButtonStyle(), Qt::ToolButtonIconOnly);
  QCOMPARE(win.getBrowseWidget()->sortButton()->toolTip(), QStringLiteral("Sort By"));
  QCOMPARE(win.getBrowseWidget()->scopeList()->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
  QCOMPARE(win.getBrowseWidget()->scopeList()->item(0)->text(), QStringLiteral("All Memos"));
  QCOMPARE(win.getBrowseWidget()->scopeList()->item(0)->data(Qt::UserRole + 1).toInt(), 3);
  QCOMPARE(win.getBrowseWidget()->tagTree()->columnCount(), 1);
  QCOMPARE(win.getBrowseWidget()->tagTree()->topLevelItem(0)->data(0, Qt::UserRole + 1).toInt(), 2);
  win.getBrowseWidget()->proxyModel()->setTagFilter(QString());
  win.getBrowseWidget()->sortOldestAction()->trigger();
  QVERIFY(win.getBrowseWidget()->sortOldestAction()->isChecked());
  QCOMPARE(win.getBrowseWidget()->proxyModel()->index(0, 0).data(MomoListModel::IdRole).toString(),
           QStringLiteral("m1"));
  win.getBrowseWidget()->sortNewestAction()->trigger();
  QVERIFY(win.getBrowseWidget()->sortNewestAction()->isChecked());
  QCOMPARE(win.getBrowseWidget()->proxyModel()->index(0, 0).data(MomoListModel::IdRole).toString(),
           QStringLiteral("m3"));
  win.getBrowseWidget()->proxyModel()->setScope(MomoFilterProxyModel::Scope::Untagged);
  QCOMPARE(win.getBrowseWidget()->proxyModel()->rowCount(), 1);
  QCOMPARE(win.getBrowseWidget()->proxyModel()->index(0, 0).data(MomoListModel::IdRole).toString(),
           QStringLiteral("m3"));

  // Returning to Capture and appending invalidates cache without eagerly reparsing.
  win.showCaptureMode();
  win.getComposerEditor()->setPlainText(QStringLiteral("Delta #new"));
  win.submitMemo();
  QVERIFY(!win.getController()->isBrowseParsed());

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::browseInlineEditDeleteAndDraftPreservation() {
  const QString name = QStringLiteral("edit_delete.momo");
  QString content;
  QVERIFY(MomoViewWindowController::appendMemo(QString(), QStringLiteral("Keep me #keep"),
                                               QStringLiteral("2026-12-28T08:00:00Z"),
                                               QStringLiteral("k1"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(content, QStringLiteral("Delete me #drop"),
                                               QStringLiteral("2026-12-28T09:00:00Z"),
                                               QStringLiteral("d1"), &content));

  Buffer2 buffer = createAndOpenMomo(name, content.toUtf8());
  QVERIFY(buffer.isValid());

  MomoViewWindow win(m_services, buffer);
  win.resize(960, 640);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  // Type an unsaved draft in Capture before switching to Browse.
  win.getComposerEditor()->setPlainText(QStringLiteral("Live composer draft #draft"));
  win.showBrowseMode(false);

  // Inline edit k1 and commit via Save button.
  auto *browse = win.getBrowseWidget();
  QVERIFY(browse != nullptr);
  QCOMPARE(browse->inlineEditContainer()->parentWidget(), browse->streamView()->viewport());
  QVERIFY(browse->inlineSaveButton()->toolTip().isEmpty());
  browse->startInlineEdit(QStringLiteral("k1"));
  QVERIFY(browse->isInlineEditing());
  browse->inlineEditor()->setPlainText(QStringLiteral("Updated memo #updated"));
  QVERIFY(browse->hasUnsavedInlineEdit());
  browse->inlineEditor()->getTextEdit()->setFocus();
  QTest::keyClick(browse->inlineEditor()->getTextEdit(), Qt::Key_Return, Qt::ControlModifier);

  QVERIFY(!browse->isInlineEditing());
  QCOMPARE(win.getComposerEditor()->toPlainText(), QStringLiteral("Live composer draft #draft"));

  // Delete d1 via browse signal.
  emit browse->memoDeleteRequested(QStringLiteral("d1"));
  QCOMPARE(browse->listModel()->rowCount(), 1);
  QCOMPARE(win.getComposerEditor()->toPlainText(), QStringLiteral("Live composer draft #draft"));

  // Verify disk has updated k1 (with modifiedAt), no d1, AND the preserved trailing draft.
  const QString disk = QString::fromUtf8(readBytes(filePath(name)));
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(disk, &parsed));
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].toObject().value(QStringLiteral("id")).toString(), QStringLiteral("k1"));
  QCOMPARE(items[0].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Updated memo #updated"));
  QVERIFY(!items[0].toObject().value(QStringLiteral("modifiedAt")).toString().isEmpty());
  QCOMPARE(items[1].toObject().value(QStringLiteral("isDraft")).toBool(), true);
  QCOMPARE(items[1].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Live composer draft #draft"));

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::readOnlyBrowseShowsMemosWithoutMutation() {
  QString content;
  QVERIFY(MomoViewWindowController::appendMemo(QString(), QStringLiteral("Read-only memo #ro"),
                                               QStringLiteral("2026-12-28T08:00:00Z"),
                                               QStringLiteral("ro1"), &content));

  MemoryBufferSource roSource;
  roSource.address = QStringLiteral("vx://momo-ro/browse.momo");
  roSource.displayName = QStringLiteral("browse.momo");
  roSource.editorType = QStringLiteral("Momo");
  roSource.content = content.toUtf8();
  roSource.readOnly = true;
  Buffer2 roBuffer = m_buffers->openMemoryBuffer(std::move(roSource));
  QVERIFY(roBuffer.isValid());

  MomoViewWindow win(m_services, roBuffer);
  QVERIFY(win.getBrowseModeAction() != nullptr);
  win.showBrowseMode(false);
  QVERIFY(win.isBrowseMode());
  QCOMPARE(win.getBrowseWidget()->listModel()->rowCount(), 1);
  win.getBrowseWidget()->startInlineEdit(QStringLiteral("ro1"));
  QVERIFY(!win.getBrowseWidget()->isInlineEditing());

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(roBuffer.id());
}

void TestMomoViewWindow::browseDirtyInlineEditGuardsAndForeignPublication() {
  const QString name = QStringLiteral("guards.momo");
  QString content;
  QVERIFY(MomoViewWindowController::appendMemo(QString(), QStringLiteral("First #one"),
                                               QStringLiteral("2026-12-28T08:00:00Z"),
                                               QStringLiteral("g1"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(content, QStringLiteral("Second #two"),
                                               QStringLiteral("2026-12-28T09:00:00Z"),
                                               QStringLiteral("g2"), &content));

  Buffer2 buffer = createAndOpenMomo(name, content.toUtf8());
  QVERIFY(buffer.isValid());

  MomoViewWindow win(m_services, buffer);
  win.resize(960, 640);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  win.showBrowseMode(false);

  auto *browse = win.getBrowseWidget();
  QVERIFY(browse != nullptr);

  // Clean switch between two cards succeeds.
  browse->startInlineEdit(QStringLiteral("g1"));
  QCOMPARE(browse->editingMemoId(), QStringLiteral("g1"));
  QVERIFY(!browse->hasUnsavedInlineEdit());
  browse->startInlineEdit(QStringLiteral("g2"));
  QCOMPARE(browse->editingMemoId(), QStringLiteral("g2"));

  // Dirty edit blocks silent switch to another card and preserves text on same-card refocus.
  browse->inlineEditor()->setPlainText(QStringLiteral("Unsaved edit on g2"));
  QVERIFY(browse->hasUnsavedInlineEdit());
  browse->startInlineEdit(QStringLiteral("g2"));
  QCOMPARE(browse->editingMemoBody(), QStringLiteral("Unsaved edit on g2"));
  browse->startInlineEdit(QStringLiteral("g1"));
  QCOMPARE(browse->editingMemoId(), QStringLiteral("g2"));
  QCOMPARE(browse->editingMemoBody(), QStringLiteral("Unsaved edit on g2"));

  // Foreign buffer publication while inline edit is dirty must NOT discard unsaved inline text.
  QString external = content;
  QVERIFY(MomoViewWindowController::appendMemo(external, QStringLiteral("External #ext"),
                                               QStringLiteral("2026-12-28T10:00:00Z"),
                                               QStringLiteral("g3"), &external));
  QVERIFY(m_buffers->setContentRaw(buffer.id(), external.toUtf8()));
  QCoreApplication::processEvents();
  QVERIFY(browse->isInlineEditing());
  QCOMPARE(browse->editingMemoId(), QStringLiteral("g2"));
  QCOMPARE(browse->editingMemoBody(), QStringLiteral("Unsaved edit on g2"));

  // Same-ID foreign modification must block both explicit Save and normal close flush.
  QString sameIdExternal;
  QVERIFY(MomoViewWindowController::updateMemo(
      external, QStringLiteral("g2"), QStringLiteral("External body for g2"),
      QStringLiteral("2026-12-28T10:05:00Z"), &sameIdExternal));
  QVERIFY(m_buffers->setContentRaw(buffer.id(), sameIdExternal.toUtf8()));
  QCoreApplication::processEvents();
  QVERIFY(browse->isInlineEditing());
  QVERIFY(browse->hasEditingConflict());
  QCOMPARE(browse->editingMemoBody(), QStringLiteral("Unsaved edit on g2"));
  browse->inlineSaveButton()->click();
  QVERIFY(browse->isInlineEditing());
  QCOMPARE(browse->editingMemoBody(), QStringLiteral("Unsaved edit on g2"));
  QVERIFY(!win.aboutToClose(false));
  QVERIFY(browse->isInlineEditing());

  // Delete confirmation callback: decline keeps memo and dirty edit; accept deletes memo.
  bool sawDirtyFlag = false;
  browse->setDeleteConfirmCallback([&sawDirtyFlag](const QString &, bool p_dirty) {
    sawDirtyFlag = p_dirty;
    return false;
  });
  browse->requestDeleteMemo(QStringLiteral("g2"));
  QVERIFY(sawDirtyFlag);
  QVERIFY(browse->isInlineEditing());
  QCOMPARE(browse->listModel()->rowCount(), 3);
  // Stale delete confirmation: foreign update during modal confirmation must cancel deletion.
  browse->setDeleteConfirmCallback([&](const QString &, bool) {
    QString newer;
    if (MomoViewWindowController::updateMemo(sameIdExternal, QStringLiteral("g2"),
                                             QStringLiteral("Newer external body for g2"),
                                             QStringLiteral("2026-12-28T10:06:00Z"), &newer)) {
      m_buffers->setContentRaw(buffer.id(), newer.toUtf8());
      QCoreApplication::processEvents();
    }
    return true;
  });
  browse->requestDeleteMemo(QStringLiteral("g2"));
  QVERIFY(browse->isInlineEditing());
  QCOMPARE(browse->listModel()->rowCount(), 3);

  browse->setDeleteConfirmCallback([](const QString &, bool) { return true; });
  browse->requestDeleteMemo(QStringLiteral("g2"));
  QVERIFY(!browse->isInlineEditing());
  QCOMPARE(browse->listModel()->rowCount(), 2);
  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::browseBufferReplacementResetsModeAndFilters() {
  QString c1;
  QVERIFY(MomoViewWindowController::appendMemo(QString(), QStringLiteral("Doc1 #alpha"),
                                               QStringLiteral("2026-12-28T08:00:00Z"),
                                               QStringLiteral("r1"), &c1));
  QString c2;
  QVERIFY(MomoViewWindowController::appendMemo(QString(), QStringLiteral("Doc2 #beta"),
                                               QStringLiteral("2026-12-28T09:00:00Z"),
                                               QStringLiteral("r2"), &c2));

  Buffer2 b1 = createAndOpenMomo(QStringLiteral("rep1.momo"), c1.toUtf8());
  Buffer2 b2 = createAndOpenMomo(QStringLiteral("rep2.momo"), c2.toUtf8());
  QVERIFY(b1.isValid() && b2.isValid());

  MomoViewWindow win(m_services, b1);
  win.resize(960, 640);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  // Enter Browse and apply filters.
  win.showBrowseMode(false);
  QVERIFY(win.isBrowseMode());
  QVERIFY(win.getController()->isBrowseParsed());
  win.getBrowseWidget()->searchEdit()->setText(QStringLiteral("Doc1"));
  win.getBrowseWidget()->proxyModel()->setTagFilter(QStringLiteral("alpha"));

  // Replace buffer -> must return to Capture, reset filters, and NOT eagerly parse b2.
  FileOpenSettings settings;
  settings.m_mode = ViewWindowMode::Edit;
  QVERIFY(win.replaceBuffer(b2, settings));
  QVERIFY(!win.isBrowseMode());
  QVERIFY(win.getCaptureModeAction()->isChecked());
  QVERIFY(!win.getBrowseModeAction()->isChecked());
  QVERIFY(!win.getController()->isBrowseParsed());
  QVERIFY(win.getBrowseWidget()->searchEdit()->text().isEmpty());
  QVERIFY(win.getBrowseWidget()->proxyModel()->tagFilter().isEmpty());

  // Entering Browse on b2 now shows r2 (unhidden by old filters).
  win.showBrowseMode(false);
  QCOMPARE(win.getBrowseWidget()->proxyModel()->rowCount(), 1);
  QCOMPARE(win.getBrowseWidget()->proxyModel()->index(0, 0).data(MomoListModel::IdRole).toString(),
           QStringLiteral("r2"));

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(b1.id());
  m_buffers->closeBuffer(b2.id());
}

void TestMomoViewWindow::browseCrlfOpenWithoutEditPreservesDisk() {
  const QString name = QStringLiteral("crlf.momo");
  const QByteArray crlfBytes = "## 2026-12-28 08:00:00\r\n"
                               "<!-- momo-item: {\"id\":\"c1\"} -->\r\n"
                               "\r\n"
                               "Line one\r\n"
                               "Line two #crlf\r\n";
  Buffer2 buffer = createAndOpenMomo(name, crlfBytes);
  QVERIFY(buffer.isValid());

  MomoViewWindow win(m_services, buffer);
  win.resize(960, 640);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  win.showBrowseMode(false);

  auto *browse = win.getBrowseWidget();
  browse->startInlineEdit(QStringLiteral("c1"));
  QVERIFY(browse->isInlineEditing());
  QVERIFY(!browse->hasUnsavedInlineEdit());
  QVERIFY(win.aboutToClose(false));
  QCOMPARE(readBytes(filePath(name)), crlfBytes);

  m_buffers->closeBuffer(buffer.id());
  // Batched layout: editing memo #40 (beyond batch size 32) mounts editor visibly over its card.
  QString many;
  for (int i = 1; i <= 40; ++i) {
    QVERIFY(MomoViewWindowController::appendMemo(
        many, QStringLiteral("Memo item %1 with some wrapped body text").arg(i),
        QStringLiteral("2026-12-28T08:%1:00Z").arg(i, 2, 10, QLatin1Char('0')),
        QStringLiteral("b%1").arg(i), &many));
  }
  Buffer2 manyBuf = createAndOpenMomo(QStringLiteral("many.momo"), many.toUtf8());
  QVERIFY(manyBuf.isValid());
  MomoViewWindow manyWin(m_services, manyBuf);
  manyWin.resize(960, 640);
  manyWin.show();
  QVERIFY(QTest::qWaitForWindowExposed(&manyWin));
  manyWin.showBrowseMode(false);
  auto *manyBrowse = manyWin.getBrowseWidget();
  manyBrowse->startInlineEdit(QStringLiteral("b1"));
  QTRY_VERIFY(manyBrowse->inlineEditContainer()->isVisible());
  QVERIFY(manyWin.aboutToClose(true));
  m_buffers->closeBuffer(manyBuf.id());
}

void TestMomoViewWindow::stickerFactoryAndUiStructure() {
  StickerFactory factory;
  factory.registerBuiltInCreators();
  QVERIFY(factory.registeredTypes().contains(QStringLiteral("momo")));

  std::unique_ptr<Sticker> sticker(
      factory.create(QStringLiteral("momo"), m_services, QJsonObject()));
  QVERIFY(sticker != nullptr);
  QCOMPARE(sticker->typeId(), QStringLiteral("momo"));
  QCOMPARE(sticker->titleText(), QStringLiteral("Momo"));

  auto *slogan = sticker->findChild<QLabel *>(QStringLiteral("momoStickerSlogan"));
  auto *editor = sticker->findChild<QPlainTextEdit *>(QStringLiteral("momoStickerEditor"));
  auto *settings = sticker->findChild<QToolButton *>(QStringLiteral("momoStickerSettings"));
  QVERIFY(slogan != nullptr);
  QCOMPARE(slogan->text(), QStringLiteral("Capture a thought, idea, or moment"));
  QVERIFY(editor != nullptr);
  QVERIFY(settings != nullptr);
  QCOMPARE(sticker->findChildren<QPushButton *>().size(), 0);
  QCOMPARE(sticker->findChildren<QToolButton *>().size(), 1);
}

void TestMomoViewWindow::stickerAutoCreatesDefaultFileAndRecordsViaCtrlEnter() {
  QVERIFY(m_config->getSessionConfig().getMomoStickerFilePath().isEmpty());

  MomoSticker sticker(m_services);
  sticker.resize(360, 240);
  sticker.show();
  QVERIFY(QTest::qWaitForWindowExposed(&sticker));

  const QString expectedPath =
      QFileInfo(filePath(QStringLiteral("My Momos.momo"))).canonicalFilePath();
  QTRY_VERIFY(QFileInfo::exists(filePath(QStringLiteral("My Momos.momo"))));
  QTRY_COMPARE(QFileInfo(m_config->getSessionConfig().getMomoStickerFilePath()).canonicalFilePath(),
               expectedPath);

  auto *editor = sticker.findChild<QPlainTextEdit *>(QStringLiteral("momoStickerEditor"));
  QVERIFY(editor != nullptr);
  QTRY_VERIFY(editor->isEnabled());
  QVERIFY(!editor->isReadOnly());

  editor->setPlainText(QStringLiteral("First sticker memo"));
  QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
  QTRY_VERIFY(editor->toPlainText().isEmpty());

  editor->setPlainText(QStringLiteral("Second memo\nLine two"));
  QTest::keyClick(editor, Qt::Key_Enter, Qt::ControlModifier);
  QTRY_VERIFY(editor->toPlainText().isEmpty());

  // Whitespace-only input must not append a memo.
  editor->setPlainText(QStringLiteral("   \n  "));
  QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
  QTest::qWait(30);
  QCOMPARE(editor->toPlainText(), QStringLiteral("   \n  "));

  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(
      QString::fromUtf8(readBytes(filePath(QStringLiteral("My Momos.momo")))), &parsed));
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("First sticker memo"));
  QCOMPARE(items[1].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Second memo\nLine two"));
}

void TestMomoViewWindow::stickerPreservesLiveMomoViewWindowUnsavedDraft() {
  const QString name = QStringLiteral("live-draft.momo");
  Buffer2 buffer = createAndOpenMomo(name);
  QVERIFY(buffer.isValid());

  MomoViewWindow win(m_services, buffer);
  win.resize(960, 640);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *composer = win.findChild<SimpleMarkdownEditor *>(QStringLiteral("momoComposerEditor"));
  QVERIFY(composer != nullptr);
  composer->getTextEdit()->setPlainText(QStringLiteral("Unsaved draft in MomoViewWindow"));
  const QString origDraftId = win.getController()->getDraftId();
  const QString origDraftTs = win.getController()->getDraftCreatedAt();
  QVERIFY(!origDraftId.isEmpty());
  QVERIFY(!origDraftTs.isEmpty());

  MomoStickerController controller(m_services);
  QVERIFY(controller.setFilePath(filePath(name)));
  QSignalSpy recordedSpy(&controller, &MomoStickerController::memoRecorded);
  const int token = controller.recordMemo(QStringLiteral("Recorded from sticker"));
  QVERIFY(token > 0);
  QTRY_COMPARE(recordedSpy.count(), 1);
  QCOMPARE(recordedSpy.at(0).at(0).toInt(), token);
  QCOMPARE(recordedSpy.at(0).at(1).toBool(), true);

  const QString diskContent = QString::fromUtf8(readBytes(filePath(name)));
  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(diskContent, &parsed));
  const QJsonArray items = parsed.value(QStringLiteral("items")).toArray();
  QCOMPARE(items.size(), 2);
  QCOMPARE(items[0].toObject().value(QStringLiteral("isDraft")).toBool(), false);
  QCOMPARE(items[0].toObject().value(QStringLiteral("body")).toString(),
           QStringLiteral("Recorded from sticker"));

  MomoDraftInfo trailingDraft;
  QVERIFY(MomoViewWindowController::readDraft(diskContent, &trailingDraft));
  QVERIFY(trailingDraft.m_valid);
  QCOMPARE(trailingDraft.m_body, QStringLiteral("Unsaved draft in MomoViewWindow"));
  QCOMPARE(trailingDraft.m_id, origDraftId);
  QCOMPARE(trailingDraft.m_createdAt, origDraftTs);

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

void TestMomoViewWindow::stickerSelectsUnindexedBundledFileAndTwoStickersSettle() {
  // Write an unindexed .momo file directly to disk inside the bundled notebook.
  const QString unindexedName = QStringLiteral("unindexed-existing.momo");
  const QString unindexedPath = filePath(unindexedName);
  const QByteArray existingBytes = "## 2026-12-28 10:00:00\n"
                                   "<!-- momo-item: {\"id\":\"pre1\"} -->\n"
                                   "\n"
                                   "Pre-existing memo\n";
  {
    QFile f(unindexedPath);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(f.write(existingBytes), existingBytes.size());
  }

  MomoStickerController first(m_services);
  MomoStickerController second(m_services);
  first.initialize();
  second.initialize();

  // Non-.momo path is rejected without clobbering the current binding.
  const QString previousPath = first.getFilePath();
  QVERIFY(!first.setFilePath(filePath(QStringLiteral("not-a-momo.md"))));
  QCOMPARE(first.getFilePath(), previousPath);

  // Selecting the unindexed bundled .momo file indexes it safely and preserves its bytes.
  QVERIFY(first.setFilePath(unindexedPath));
  QCOMPARE(readBytes(unindexedPath), existingBytes);
  QTRY_COMPARE(QFileInfo(second.getFilePath()).canonicalFilePath(),
               QFileInfo(unindexedPath).canonicalFilePath());
  QTRY_VERIFY(second.isReady());

  // Verify two idle stickers do not ping-pong refresh via private snapshot reads.
  QSignalSpy firstStateSpy(&first, &MomoStickerController::stateChanged);
  QSignalSpy secondStateSpy(&second, &MomoStickerController::stateChanged);
  QTest::qWait(80);
  QCOMPARE(firstStateSpy.count(), 0);
  QCOMPARE(secondStateSpy.count(), 0);

  // Recording on first synchronizes second so a subsequent record on second succeeds.
  QSignalSpy firstRecSpy(&first, &MomoStickerController::memoRecorded);
  QVERIFY(first.recordMemo(QStringLiteral("From first")) > 0);
  QTRY_COMPARE(firstRecSpy.count(), 1);
  QCOMPARE(firstRecSpy.at(0).at(1).toBool(), true);

  QCoreApplication::processEvents();
  QTRY_VERIFY(second.canRecord());
  QSignalSpy secondRecSpy(&second, &MomoStickerController::memoRecorded);
  QVERIFY(second.recordMemo(QStringLiteral("From second")) > 0);
  QTRY_COMPARE(secondRecSpy.count(), 1);
  QCOMPARE(secondRecSpy.at(0).at(1).toBool(), true);

  QJsonObject parsed;
  QVERIFY(MomoViewWindowController::parseDocument(QString::fromUtf8(readBytes(unindexedPath)),
                                                  &parsed));
  QCOMPARE(parsed.value(QStringLiteral("items")).toArray().size(), 3);

  // Keep the backing buffer open in a live MomoViewWindow and verify sequential
  // submissions from both stickers succeed without stale-snapshot failures.
  Buffer2 openBuf = m_buffers->openBuffer(NodeIdentifier{m_notebook, unindexedName});
  QVERIFY(openBuf.isValid());
  MomoViewWindow liveWin(m_services, openBuf);
  liveWin.resize(800, 600);
  liveWin.show();
  QVERIFY(QTest::qWaitForWindowExposed(&liveWin));

  QSignalSpy firstOpenRecSpy(&first, &MomoStickerController::memoRecorded);
  QVERIFY(first.recordMemo(QStringLiteral("Open buffer first")) > 0);
  QTRY_COMPARE(firstOpenRecSpy.count(), 1);
  QCOMPARE(firstOpenRecSpy.at(0).at(1).toBool(), true);

  QSignalSpy secondOpenRecSpy(&second, &MomoStickerController::memoRecorded);
  QVERIFY(second.recordMemo(QStringLiteral("Open buffer second")) > 0);
  QTRY_COMPARE(secondOpenRecSpy.count(), 1);
  QCOMPARE(secondOpenRecSpy.at(0).at(1).toBool(), true);

  QVERIFY(MomoViewWindowController::parseDocument(QString::fromUtf8(readBytes(unindexedPath)),
                                                  &parsed));
  QCOMPARE(parsed.value(QStringLiteral("items")).toArray().size(), 5);

  QVERIFY(liveWin.aboutToClose(true));
  m_buffers->closeBuffer(openBuf.id());
}

void TestMomoViewWindow::stickerCancelledSaveAndReadOnlyHooks() {
  // Transient notebook sync contention during initialization recovers automatically on
  // syncFinished with no sibling controller present.
  {
    m_config->getSessionConfig().setMomoStickerFilePath({});
    m_queues->testForceInFlight(m_notebook, true);
    MomoStickerController contended(m_services);
    contended.initialize();
    QVERIFY(!contended.isReady());
    QVERIFY(!contended.getError().isEmpty());
    m_queues->testForceInFlight(m_notebook, false);
    QTest::qWait(30);
    QVERIFY(!contended.isReady());
    emit m_sync->syncFinished(m_notebook, VXCORE_OK);
    QTRY_VERIFY(contended.isReady());
    QVERIFY(contended.canRecord());
  }

  const QString name = QStringLiteral("hooks.momo");
  const QString path = filePath(name);
  QVERIFY(!m_notebooks->createFile(m_notebook, QString(), name).isEmpty());

  MomoStickerController controller(m_services);
  QVERIFY(controller.setFilePath(path));
  QVERIFY(controller.canRecord());

  // Cancel save via hook: error is reported and input is not falsely confirmed as recorded
  // when no live buffer retains the edit.
  const int cancelHookId = m_hooks->addAction(
      HookNames::FileBeforeSave, [](HookContext &p_ctx, const QVariantMap &) { p_ctx.cancel(); },
      10);
  QSignalSpy recSpy(&controller, &MomoStickerController::memoRecorded);
  QVERIFY(controller.recordMemo(QStringLiteral("Will be cancelled")) > 0);
  QTRY_COMPARE(recSpy.count(), 1);
  QCOMPARE(recSpy.at(0).at(1).toBool(), false);
  QVERIFY(!controller.getError().isEmpty());
  m_hooks->removeAction(cancelHookId);

  // Read-only backing file disables recording and the sticker editor while keeping Settings
  // enabled.
  const auto origPerms = QFile::permissions(path);
  const auto restorePerms = qScopeGuard([&]() { QFile::setPermissions(path, origPerms); });
  QVERIFY(QFile::setPermissions(path,
                                origPerms & ~(QFileDevice::WriteOwner | QFileDevice::WriteUser |
                                              QFileDevice::WriteGroup | QFileDevice::WriteOther)));
  controller.refresh();
  QVERIFY(controller.isReady());
  QVERIFY(!controller.canRecord());
  {
    MomoSticker roSticker(m_services);
    roSticker.show();
    QVERIFY(QTest::qWaitForWindowExposed(&roSticker));
    auto *editor = roSticker.findChild<QPlainTextEdit *>(QStringLiteral("momoStickerEditor"));
    auto *settings = roSticker.findChild<QToolButton *>(QStringLiteral("momoStickerSettings"));
    QVERIFY(editor != nullptr);
    QVERIFY(settings != nullptr);
    QTRY_VERIFY(!editor->isEnabled());
    QVERIFY(settings->isEnabled());
  }
  QVERIFY(QFile::setPermissions(path, origPerms));
  controller.refresh();
  QVERIFY(controller.canRecord());

  // Deleting the backing file marks controller unavailable; refresh recreates it.
  QVERIFY(m_notebooks->deleteFile(m_notebook, name));
  QTRY_VERIFY(!controller.isReady());
  QVERIFY(!controller.getError().isEmpty());
  controller.refresh();
  QVERIFY(controller.isReady());
  QVERIFY(QFileInfo::exists(path));

  // Closing the notebook marks controller unavailable.
  const QString closedId = m_notebook;
  m_notebook.clear();
  QVERIFY(m_notebooks->closeNotebook(closedId));
  QTRY_VERIFY(!controller.isReady());
  QVERIFY(!controller.getError().isEmpty());
}

} // namespace tests

QTEST_MAIN(tests::TestMomoViewWindow)
#include "test_momoviewwindow.moc"
