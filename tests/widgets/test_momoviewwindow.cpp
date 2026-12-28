#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QPushButton>
#include <QTemporaryDir>
#include <QUuid>

#include <memory>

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
#include <core/services/syncworkqueuemanager.h>
#include <gui/services/themeservice.h>
#include <gui/services/viewwindowfactory.h>
#include <vtextedit/vtextedit.h>
#include <vxcore/vxcore.h>
#include <widgets/editors/simplemarkdowneditor.h>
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
      QString(), QStringLiteral("First ![a][img]\n\n[img]: vx_images/one.png"),
      QStringLiteral("2026-12-28T10:00:00Z"), QStringLiteral("m1"), &content));
  QVERIFY(MomoViewWindowController::appendMemo(
      content, QStringLiteral("Second ![b][img]\n\n[img]: vx_images/two.png"),
      QStringLiteral("2026-12-28T10:05:00Z"), QStringLiteral("m2"), &content));

  Buffer2 buffer = createAndOpenMomo(QStringLiteral("images.momo"), content.toUtf8());
  QVERIFY(buffer.isValid());

  ExposedMomoWindow win(m_services, buffer);
  const auto excluded = win.getAttachmentScanExcludedPaths();
  QVERIFY(excluded.has_value());
  const QString base = buffer.getResourceBasePath();
  QVERIFY(excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/one.png"))));
  QVERIFY(excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/two.png"))));
  QVERIFY(!excluded->contains(QDir(base).filePath(QStringLiteral("vx_images/loose.png"))));

  QVERIFY(win.aboutToClose(true));
  m_buffers->closeBuffer(buffer.id());
}

} // namespace tests

QTEST_MAIN(tests::TestMomoViewWindow)
#include "test_momoviewwindow.moc"
