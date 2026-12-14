#include <QAction>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QLineEdit>
#include <QMenu>
#include <QPdfWriter>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QToolBar>
#include <QToolButton>
#include <QtTest>

#include <vtextedit/vrichtexteditor.h>
#include <vtextedit/vtextedit.h>

#include <controllers/richtextviewwindowcontroller.h>
#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/buffercoreservice.h>
#include <core/services/bufferservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <gui/services/themeservice.h>
#include <gui/services/viewwindowfactory.h>
#include <notelinkextractors.h>
#include <vxcore/vxcore.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/editors/richtexteditor.h>
#include <widgets/editors/statusbar.h>
#include <widgets/outlinepopup.h>
#include <widgets/outlineprovider.h>
#include <widgets/propertydefs.h>
#include <widgets/richtextviewwindow.h>

using namespace vnotex;

namespace tests {

class TestRichTextViewWindow : public QObject {
  Q_OBJECT
private slots:
  void testFactoryCreatesRichTextWindowAndRoundTripsUtf8();
  void testReadOnlyBufferRefusesEdits();
  void testStatusBarViModeTransitionsAndDestruction();
  void testResourceDenialAndBufferReplacementIsolation();
  void testToolBarOrderAndCheckedTaskList();
  void testKeystrokesAndFormattingMarkWindowModified();
  void testRichTextConfigAppliesOnLoadRefreshAndThemeChange();
  void testOutlineSourceSnapshotEditAndPairedUndoRedo();
  void testOutlineProviderNavigationDebounceAndReset();
  void testLinksGraphActionRegisteredLinkAndBacklinkAnchor();
  void testContextMenuEditLinkOpensDialogAndUpdatesLink();
};

struct TestEnv {
  QTemporaryDir tempDir;
  VxCoreContextHandle ctx = nullptr;
  ServiceLocator services;
  ConfigCoreService *configCore = nullptr;
  ConfigMgr2 *configMgr = nullptr;
  HookManager *hookMgr = nullptr;
  NotebookCoreService *notebookSvc = nullptr;
  BufferCoreService *bufferCore = nullptr;
  BufferService *bufferSvc = nullptr;
  ThemeService *themeSvc = nullptr;
  QByteArray oldTmp;
  QByteArray oldTemp;
  QString notebookId;

  bool init() {
    if (!tempDir.isValid()) {
      return false;
    }
    oldTmp = qgetenv("TMP");
    oldTemp = qgetenv("TEMP");
    qputenv("TMP", tempDir.path().toUtf8());
    qputenv("TEMP", tempDir.path().toUtf8());
    vxcore_set_test_mode(1);
    if (vxcore_context_create(nullptr, &ctx) != VXCORE_OK || !ctx) {
      return false;
    }
    configCore = new ConfigCoreService(ctx);
    configMgr = new ConfigMgr2(configCore);
    configMgr->init();
    hookMgr = new HookManager();
    notebookSvc = new NotebookCoreService(ctx);
    bufferCore = new BufferCoreService(ctx);
    bufferSvc = new BufferService(ctx, hookMgr, AutoSavePolicy::None);
    ThemeServiceConfig themeCfg;
    themeCfg.themeName = QStringLiteral("pure");
    themeCfg.locale = QStringLiteral("en_US");
    const QString themesDir = QFINDTESTDATA("../../src/data/extra/themes");
    if (!themesDir.isEmpty()) {
      themeCfg.appDataPath = QFileInfo(themesDir).absolutePath();
    }
    themeSvc = new ThemeService(themeCfg);

    services.registerService<ConfigCoreService>(configCore);
    services.registerService<ConfigMgr2>(configMgr);
    services.registerService<HookManager>(hookMgr);
    services.registerService<NotebookCoreService>(notebookSvc);
    services.registerService<BufferCoreService>(bufferCore);
    services.registerService<BufferService>(bufferSvc);
    services.registerService<ThemeService>(themeSvc);

    const QString nbRoot = tempDir.filePath(QStringLiteral("nb"));
    if (!QDir().mkpath(nbRoot)) {
      return false;
    }
    notebookId = notebookSvc->createNotebook(nbRoot, QStringLiteral("{}"), NotebookType::Bundled);
    return !notebookId.isEmpty();
  }

  ~TestEnv() {
    delete themeSvc;
    delete bufferSvc;
    delete bufferCore;
    delete notebookSvc;
    delete hookMgr;
    delete configMgr;
    delete configCore;
    if (ctx) {
      vxcore_context_destroy(ctx);
    }
    if (oldTmp.isNull()) {
      qunsetenv("TMP");
    } else {
      qputenv("TMP", oldTmp);
    }
    if (oldTemp.isNull()) {
      qunsetenv("TEMP");
    } else {
      qputenv("TEMP", oldTemp);
    }
  }
};

void TestRichTextViewWindow::testFactoryCreatesRichTextWindowAndRoundTripsUtf8() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath = QStringLiteral("note.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());

  // Preconfigure a legacy codec override before opening the RichTextViewWindow.
  QVERIFY(buf.setEncoding(QStringLiteral("ISO-8859-1")));
  const QString initialHtml = QStringLiteral("<p>Hello 世界 café</p>");
  QVERIFY(buf.setContentRaw(initialHtml.toUtf8()));

  ViewWindowFactory factory;
  factory.registerBuiltInCreators();
  QVERIFY(factory.hasCreator(QStringLiteral("RichText")));

  QScopedPointer<ViewWindow2> win(
      factory.create(QStringLiteral("RichText"), env.services, buf, nullptr));
  auto *richWin = qobject_cast<RichTextViewWindow *>(win.data());
  QVERIFY(richWin != nullptr);
  QVERIFY(!richWin->isEncodingSupported());
  QCOMPARE(buf.encoding(), QStringLiteral("UTF-8"));

  auto *editor = richWin->findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QVERIFY(editor->document()->toPlainText().contains(QStringLiteral("世界 café")));

  // Edit with formatting and save through buffer.
  QTextCursor c = editor->getTextEdit()->textCursor();
  c.setPosition(0);
  c.setPosition(5, QTextCursor::KeepAnchor);
  editor->getTextEdit()->setTextCursor(c);
  editor->toggleBold();

  const QString latest = richWin->getLatestContent();
  QVERIFY(buf.setContentRaw(latest.toUtf8()));
  QVERIFY(buf.save());

  // Reopen in a fresh window and verify formatting + non-ASCII survived.
  QScopedPointer<ViewWindow2> win2(
      factory.create(QStringLiteral("RichText"), env.services, buf, nullptr));
  auto *editor2 = win2->findChild<RichTextEditor *>();
  QVERIFY(editor2 != nullptr);
  QVERIFY(editor2->document()->toPlainText().contains(QStringLiteral("世界 café")));
  QTextCursor c2(editor2->document());
  c2.setPosition(1);
  QVERIFY(c2.charFormat().fontWeight() > QFont::Normal);
}

void TestRichTextViewWindow::testReadOnlyBufferRefusesEdits() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath = QStringLiteral("ro.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  FileOpenSettings settings;
  settings.m_readOnly = true;
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath}, settings);
  QVERIFY(buf.isValid());
  QVERIFY(buf.isReadOnly());

  RichTextViewWindow win(env.services, buf);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QVERIFY(editor->isReadOnly());

  const QString before = win.getLatestContent();
  editor->toggleBold();
  editor->insertTable(2, 2);
  QCOMPARE(win.getLatestContent(), before);
}

void TestRichTextViewWindow::testStatusBarViModeTransitionsAndDestruction() {
  TestEnv env;
  QVERIFY(env.init());

  env.configMgr->getEditorConfig().setInputMode(EditorConfig::InputMode::ViMode);
  const QString notePath = QStringLiteral("vi.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());

  RichTextViewWindow win(env.services, buf);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QVERIFY(editor->inputModeStatusWidget() != nullptr);

  // Switch Vi -> Normal -> VSCode -> Vi with mounted StatusBar.
  editor->setInputMode(vte::InputMode::NormalMode);
  QVERIFY(editor->inputModeStatusWidget().isNull());
  editor->setInputMode(vte::InputMode::VscodeMode);
  QVERIFY(editor->inputModeStatusWidget().isNull());
  editor->setInputMode(vte::InputMode::ViMode);
  QVERIFY(editor->inputModeStatusWidget() != nullptr);

  // Config refresh while remaining in Vi mode must not crash or detach improperly.
  env.configMgr->getEditorConfig().setInputMode(EditorConfig::InputMode::ViMode);
  win.handleEditorConfigChange();
  QVERIFY(editor->inputModeStatusWidget() != nullptr);
}

void TestRichTextViewWindow::testResourceDenialAndBufferReplacementIsolation() {
  TestEnv env;
  QVERIFY(env.init());

  QVERIFY(
      !env.notebookSvc->createFolder(env.notebookId, QString(), QStringLiteral("dirA")).isEmpty());
  QVERIFY(
      !env.notebookSvc->createFolder(env.notebookId, QString(), QStringLiteral("dirB")).isEmpty());
  const QString noteA = QStringLiteral("dirA/a.vhtml");
  const QString noteB = QStringLiteral("dirB/b.vhtml");
  QVERIFY(!env.notebookSvc
               ->createFile(env.notebookId, QStringLiteral("dirA"), QStringLiteral("a.vhtml"))
               .isEmpty());
  QVERIFY(!env.notebookSvc
               ->createFile(env.notebookId, QStringLiteral("dirB"), QStringLiteral("b.vhtml"))
               .isEmpty());

  Buffer2 bufA = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, noteA});
  Buffer2 bufB = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, noteB});
  QVERIFY(bufA.isValid() && bufB.isValid());

  // Forbidden local file outside notebook.
  const QString forbiddenPath = env.tempDir.filePath(QStringLiteral("outside.png"));
  QImage secret(12, 12, QImage::Format_ARGB32);
  secret.fill(Qt::red);
  QVERIFY(secret.save(forbiddenPath, "PNG"));

  // Place an image with the exact same relative name "pic.png" in dirA (12x12 red) and dirB (20x20
  // blue).
  QVERIFY(secret.save(QDir(bufA.getResourceBasePath()).filePath(QStringLiteral("pic.png")), "PNG"));
  QImage imgB(20, 20, QImage::Format_ARGB32);
  imgB.fill(Qt::blue);
  QVERIFY(imgB.save(QDir(bufB.getResourceBasePath()).filePath(QStringLiteral("pic.png")), "PNG"));
  // Also place a conflicting pic.png at the notebook root to verify note-directory containment
  // wins.
  QImage rootImg(30, 30, QImage::Format_ARGB32);
  rootImg.fill(Qt::yellow);
  const QString nbRootDir = QFileInfo(bufA.getResourceBasePath()).dir().absolutePath();
  QVERIFY(rootImg.save(QDir(nbRootDir).filePath(QStringLiteral("pic.png")), "PNG"));

  const QString htmlA =
      QStringLiteral("<p><img src=\"pic.png\"/><img src=\"%1\"/></p>").arg(forbiddenPath);
  QVERIFY(bufA.setContentRaw(htmlA.toUtf8()));
  QVERIFY(bufA.save());

  RichTextViewWindow win(env.services, bufA);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);

  // Allowed asset in bufA loads as 12x12; forbidden local path does not.
  const QVariant resA =
      editor->document()->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("pic.png")));
  QVERIFY(resA.isValid());
  QCOMPARE(qvariant_cast<QImage>(resA).size(), QSize(12, 12));
  QVERIFY(
      !editor->document()->resource(QTextDocument::ImageResource, QUrl(forbiddenPath)).isValid());

  // Replace buffer with bufB referencing the same relative URL "pic.png".
  // Cache must be cleared so "pic.png" resolves to bufB's 20x20 image, not bufA's cached 12x12.
  QVERIFY(bufB.setContentRaw(QStringLiteral("<p>Note B<img src=\"pic.png\"/></p>").toUtf8()));
  QVERIFY(bufB.save());
  QVERIFY(win.replaceBuffer(bufB, FileOpenSettings()));
  QVERIFY(editor->document()->toPlainText().contains(QStringLiteral("Note B")));
  const QVariant resB =
      editor->document()->resource(QTextDocument::ImageResource, QUrl(QStringLiteral("pic.png")));
  QVERIFY(resB.isValid());
  QCOMPARE(qvariant_cast<QImage>(resB).size(), QSize(20, 20));
}

void TestRichTextViewWindow::testToolBarOrderAndCheckedTaskList() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath = QStringLiteral("toolbar.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("<p>task item</p>")));

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QVERIFY(editor->isVisible());
  QVERIFY(editor->width() > 100 && editor->height() > 100);
  auto *toolBar = win.findChild<QToolBar *>();
  QVERIFY(toolBar != nullptr);
  const QList<QAction *> actions = toolBar->actions();

  auto indexOfIcon = [&actions](const QString &p_iconName) -> int {
    for (int i = 0; i < actions.size(); ++i) {
      if (actions[i]->property("iconName").toString() == p_iconName) {
        return i;
      }
    }
    return -1;
  };

  const int todoIdx = indexOfIcon(QStringLiteral("type_todo_list_editor.svg"));
  const int checkedTodoIdx = indexOfIcon(QStringLiteral("type_checked_todo_list_editor.svg"));
  const int codeBlockIdx = indexOfIcon(QStringLiteral("type_code_block_editor.svg"));
  const int quoteIdx = indexOfIcon(QStringLiteral("type_quote_editor.svg"));

  QVERIFY(todoIdx >= 0);
  QCOMPARE(checkedTodoIdx, todoIdx + 1);
  QVERIFY(checkedTodoIdx + 1 < actions.size());
  QVERIFY(actions[checkedTodoIdx + 1]->isSeparator());
  QVERIFY(codeBlockIdx >= 0);
  QCOMPARE(quoteIdx, codeBlockIdx + 1);

  QAction *todoAct = actions[todoIdx];
  QAction *checkedTodoAct = actions[checkedTodoIdx];
  QVERIFY(todoAct->isCheckable());
  QVERIFY(checkedTodoAct->isCheckable());
  QVERIFY(!todoAct->isChecked());
  QVERIFY(!checkedTodoAct->isChecked());

  todoAct->trigger();
  QTRY_VERIFY(todoAct->isChecked() && !checkedTodoAct->isChecked());

  checkedTodoAct->trigger();
  QTRY_VERIFY(!todoAct->isChecked() && checkedTodoAct->isChecked());

  checkedTodoAct->trigger();
  QTRY_VERIFY(!todoAct->isChecked() && !checkedTodoAct->isChecked());

  const int tableIdx = indexOfIcon(QStringLiteral("type_table_editor.svg"));
  QVERIFY(tableIdx >= 0);
  auto *tableBtn = qobject_cast<QToolButton *>(toolBar->widgetForAction(actions[tableIdx]));
  QVERIFY(tableBtn != nullptr);
  QCOMPARE(tableBtn->popupMode(), QToolButton::InstantPopup);
  QVERIFY(tableBtn->property(PropertyDefs::c_toolButtonWithoutMenuIndicator).toBool());
}

void TestRichTextViewWindow::testKeystrokesAndFormattingMarkWindowModified() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath = QStringLiteral("dirty.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("<p>hello</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  QVERIFY(!win.isModified());

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  editor->getTextEdit()->setFocus();

  QSignalSpy statusSpy(&win, &ViewWindow2::statusChanged);
  QTest::keyClicks(editor->getTextEdit(), QStringLiteral("abc"));
  QVERIFY(win.isModified());
  QVERIFY(statusSpy.count() >= 3);
  QVERIFY(win.getLatestContent().contains(QStringLiteral("abc")));

  // Save resets modified state; subsequent edit flips it dirty again.
  QVERIFY(win.save());
  QVERIFY(!win.isModified());
  QVERIFY(QString::fromUtf8(buf.getContentRaw()).contains(QStringLiteral("abc")));

  statusSpy.clear();
  QTest::keyClicks(editor->getTextEdit(), QStringLiteral("z"));
  QVERIFY(win.isModified());
  QVERIFY(statusSpy.count() >= 1);
}

void TestRichTextViewWindow::testRichTextConfigAppliesOnLoadRefreshAndThemeChange() {
  TestEnv env;
  QVERIFY(env.init());

  auto &richConfig = env.configMgr->getEditorConfig().getRichTextEditorConfig();
  richConfig.setWrapMode(RichTextEditorConfig::WrapMode::NoWrap);
  richConfig.setTabStopWidth(8);
  richConfig.setLineSpacing(1.5);
  richConfig.setHighlightCursorLine(true);

  const QString notePath = QStringLiteral("cfg.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());
  QVERIFY(
      buf.setContentRaw(QByteArray("<pre class=\"language-cpp\">int x = 1;</pre><p>hello</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QCOMPARE(editor->getTextEdit()->wordWrapMode(), QTextOption::NoWrap);
  QCOMPARE(editor->getTextEdit()->getTabStopWidthInSpaces(), 8);
  QVERIFY(!win.isModified());
  QVERIFY(editor->document()->findBlockByNumber(0).blockFormat().nonBreakableLines());

  // Live rich-only config change passes revision gate without marking buffer modified.
  richConfig.setWrapMode(RichTextEditorConfig::WrapMode::WrapAnywhere);
  richConfig.setTabStopWidth(6);
  richConfig.setCodeBlockLineWrapEnabled(true);
  win.handleEditorConfigChange();
  QCOMPARE(editor->getTextEdit()->wordWrapMode(), QTextOption::WrapAnywhere);
  QCOMPARE(editor->getTextEdit()->getTabStopWidthInSpaces(), 6);
  QVERIFY(!win.isModified());
  QVERIFY(!editor->document()->findBlockByNumber(0).blockFormat().nonBreakableLines());

  // Theme change preserves rich-text preferences without marking buffer modified.
  win.handleThemeChanged();
  QCOMPARE(editor->getTextEdit()->wordWrapMode(), QTextOption::WrapAnywhere);
  QCOMPARE(editor->getTextEdit()->getTabStopWidthInSpaces(), 6);
  QVERIFY(!win.isModified());

  // Editing creates undo history; changing lineSpacing afterward must preserve undo stack.
  editor->getTextEdit()->setFocus();
  QTest::keyClicks(editor->getTextEdit(), QStringLiteral("x"));
  QVERIFY(win.isModified());
  QVERIFY(editor->document()->isUndoAvailable());

  richConfig.setLineSpacing(2.0);
  win.handleEditorConfigChange();
  QVERIFY(editor->document()->isUndoAvailable());
  QCOMPARE(editor->getTextEdit()->wordWrapMode(), QTextOption::WrapAnywhere);
}

void TestRichTextViewWindow::testOutlineProviderNavigationDebounceAndReset() {
  TestEnv env;
  QVERIFY(env.init());

  const QString noteA = QStringLiteral("outline_a.vhtml");
  const QString noteB = QStringLiteral("outline_b.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), noteA).isEmpty());
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), noteB).isEmpty());
  Buffer2 bufA = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, noteA});
  Buffer2 bufB = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, noteB});
  QVERIFY(bufA.isValid() && bufB.isValid());
  QVERIFY(bufA.setContentRaw(QByteArray("<p>intro</p>"
                                        "<h1>Alpha</h1>"
                                        "<p>body 1</p>"
                                        "<h2>Beta</h2>"
                                        "<p>body 2</p>"
                                        "<h3>Gamma</h3>")));
  QVERIFY(bufA.save());
  QVERIFY(bufB.setContentRaw(QByteArray("<p>no headings here</p>")));
  QVERIFY(bufB.save());

  RichTextViewWindow win(env.services, bufA);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto provider = win.getOutlineProvider();
  QVERIFY(provider != nullptr);
  QVERIFY(!provider->getAutoSectionNumberAllowed());
  QVERIFY(provider->getOutline() != nullptr);
  QCOMPARE(provider->getOutline()->m_headings.size(), 3);
  QCOMPARE(provider->getOutline()->m_headings[0].m_name, QStringLiteral("Alpha"));
  QCOMPARE(provider->getOutline()->m_headings[0].m_level, 1);
  QCOMPARE(provider->getOutline()->m_headings[1].m_name, QStringLiteral("Beta"));
  QCOMPARE(provider->getOutline()->m_headings[1].m_level, 2);
  QCOMPARE(provider->getOutline()->m_headings[2].m_name, QStringLiteral("Gamma"));
  QCOMPARE(provider->getOutline()->m_headings[2].m_level, 3);

  // Toolbar exposes Mind Map button immediately before Outline button with OutlinePopup wired.
  auto *toolBar = win.findChild<QToolBar *>();
  QVERIFY(toolBar != nullptr);
  int mindMapIdx = -1;
  int outlineIdx = -1;
  const auto tbActions = toolBar->actions();
  for (int i = 0; i < tbActions.size(); ++i) {
    const QString icon = tbActions[i]->property("iconName").toString();
    if (icon == QStringLiteral("brain_editor.svg")) {
      mindMapIdx = i;
    } else if (icon == QStringLiteral("outline_editor.svg")) {
      outlineIdx = i;
    }
  }
  QVERIFY(mindMapIdx >= 0);
  QCOMPARE(outlineIdx, mindMapIdx + 1);
  QCOMPARE(tbActions[mindMapIdx]->objectName(), QStringLiteral("outlineMindMapAction"));
  auto *outlineBtn = qobject_cast<QToolButton *>(toolBar->widgetForAction(tbActions[outlineIdx]));
  QVERIFY(outlineBtn != nullptr);
  QVERIFY(qobject_cast<OutlinePopup *>(outlineBtn->menu()) != nullptr);
  // activateOutlineHeading navigates to Gamma (block 5) and updates current heading index.
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QVERIFY(win.activateOutlineHeading(2));
  QCOMPARE(editor->getTextEdit()->textCursor().blockNumber(), 5);
  QCOMPARE(provider->getCurrentHeadingIndex(), 2);
  QVERIFY(!win.activateOutlineHeading(-1));
  QVERIFY(!win.activateOutlineHeading(99));

  // Cursor movement updates current heading index.
  editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(2)));
  QCOMPARE(provider->getCurrentHeadingIndex(), 0);
  editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(0)));
  QCOMPARE(provider->getCurrentHeadingIndex(), -1);

  // Pending-debounce identity preservation: demote Alpha (index 0) while debounce is pending,
  // then activate displayed Beta (old index 1) -> must navigate to Beta (block 3), NOT Gamma!
  {
    editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(1)));
    editor->setHeadingLevel(0); // Demotes Alpha -> starts 250ms debounce timer.
    QVERIFY(win.activateOutlineHeading(1));
    QCOMPARE(editor->getTextEdit()->textCursor().blockNumber(), 3);
    QCOMPARE(provider->getOutline()->m_headings.size(), 2);
    QCOMPARE(provider->getOutline()->m_headings[0].m_name, QStringLiteral("Beta"));
    QCOMPARE(provider->getCurrentHeadingIndex(), 0);
  }

  // Pending-debounce target deletion: demote Beta (index 0) while debounce is pending,
  // then activate displayed Beta (index 0) -> must return false, NOT jump to Gamma.
  {
    editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(3)));
    editor->setHeadingLevel(0); // Demotes Beta -> starts debounce timer.
    QVERIFY(!win.activateOutlineHeading(0));
    QCOMPARE(provider->getOutline()->m_headings.size(), 1);
    QCOMPARE(provider->getOutline()->m_headings[0].m_name, QStringLiteral("Gamma"));
  }

  // Live format-only heading toggle (paragraph -> H2) updates outline after debounce.
  {
    editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(0)));
    editor->setHeadingLevel(2);
    QTRY_COMPARE(provider->getOutline()->m_headings.size(), 2);
    QCOMPARE(provider->getOutline()->m_headings[0].m_name, QStringLiteral("intro"));
    QCOMPARE(provider->getOutline()->m_headings[0].m_level, 2);
  }

  // Converting a heading to a code block removes it from the outline.
  {
    editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(0)));
    editor->toggleCodeBlock(QStringLiteral("cpp"));
    QTRY_COMPARE(provider->getOutline()->m_headings.size(), 1);
    QCOMPARE(provider->getOutline()->m_headings[0].m_name, QStringLiteral("Gamma"));
  }

  // Ordinary body-only edit must NOT emit outlineChanged (preserves tree expansion).
  {
    QSignalSpy outlineChangedSpy(provider.data(), &OutlineProvider::outlineChanged);
    QTextCursor bodyCur(editor->document()->findBlockByNumber(2));
    bodyCur.movePosition(QTextCursor::EndOfBlock);
    bodyCur.insertText(QStringLiteral(" extra body text"));
    QTest::qWait(350);
    QCOMPARE(outlineChangedSpy.count(), 0);
  }

  // Actual deletion of a heading block immediately before another heading (including
  // paragraph separator) while debounce is pending must NOT jump to the next heading.
  {
    editor->setHtml(QStringLiteral("<h1>One</h1><h2>Two</h2><h3>Three</h3>"));
    QTRY_COMPARE(provider->getOutline()->m_headings.size(), 3);
    const QTextBlock twoBlk = editor->document()->findBlockByNumber(1);
    QTextCursor del(editor->document());
    // Delete "Two\n" (from start of Two through the paragraph separator before Three).
    del.setPosition(twoBlk.position());
    del.setPosition(twoBlk.position() + twoBlk.length(), QTextCursor::KeepAnchor);
    del.removeSelectedText();
    // Immediately activate stale index 1 ("Two") before debounce fires -> must return false.
    QVERIFY(!win.activateOutlineHeading(1));
    QCOMPARE(provider->getOutline()->m_headings.size(), 2);
    QCOMPARE(provider->getOutline()->m_headings[0].m_name, QStringLiteral("One"));
    QCOMPARE(provider->getOutline()->m_headings[1].m_name, QStringLiteral("Three"));
  }

  // Buffer replacement with a heading-less note (even with a pending debounce) clears outline.
  QVERIFY(win.save());
  editor->getTextEdit()->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(2)));
  editor->setHeadingLevel(1); // Starts pending debounce right before buffer replacement.
  QVERIFY(win.save());
  QVERIFY(win.replaceBuffer(bufB, FileOpenSettings()));
  QVERIFY(provider->getOutline()->m_headings.isEmpty());
  QCOMPARE(provider->getCurrentHeadingIndex(), -1);
  QVERIFY(!win.activateOutlineHeading(0));
  // Wait past debounce window to ensure no stale timer restores previous headings.
  QTest::qWait(350);
  QVERIFY(provider->getOutline()->m_headings.isEmpty());
  QCOMPARE(provider->getCurrentHeadingIndex(), -1);

  // Populated-to-unavailable transition with pending debounce clears outline and stays empty.
  {
    QVERIFY(win.replaceBuffer(bufA, FileOpenSettings()));
    QCOMPARE(provider->getOutline()->m_headings.size(), 2);
    QTextCursor c(editor->document()->findBlockByNumber(0));
    c.movePosition(QTextCursor::EndOfBlock);
    c.insertText(QStringLiteral(" edit")); // Starts pending debounce.
    QVERIFY(win.save());
    // Replace with an empty/invalid buffer to exercise the !m_sourceAvailable reset path.
    Buffer2 invalidBuf;
    QVERIFY(!win.replaceBuffer(invalidBuf, FileOpenSettings()));
    // Simulate source becoming unavailable via a fresh window bound to an invalid buffer.
    RichTextViewWindow unavailableWin(env.services, invalidBuf);
    auto unavailProvider = unavailableWin.getOutlineProvider();
    QVERIFY(unavailProvider != nullptr);
    QVERIFY(unavailProvider->getOutline()->m_headings.isEmpty());
    QCOMPARE(unavailProvider->getCurrentHeadingIndex(), -1);
    QVERIFY(!unavailableWin.activateOutlineHeading(0));
  }
}

void TestRichTextViewWindow::testOutlineSourceSnapshotEditAndPairedUndoRedo() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath = QStringLiteral("mindmap_edit.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("<h1>Book</h1><p>intro</p>"
                                       "<h2>Alpha</h2><pre class=\"language-cpp\">int a = 1;</pre>"
                                       "<h3>Child</h3><p>c body</p>"
                                       "<h2>Beta</h2><p>b body</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  // Register active writer as ViewArea2 does so outlineSourceWriterCurrent() validates.
  env.bufferSvc->registerActiveWriter(buf.id(), reinterpret_cast<quintptr>(&win),
                                      [&win]() { return win.getLatestContent(); });
  auto snap = win.outlineSourceSnapshot();
  QVERIFY(snap.m_revision >= 0);
  QVERIFY(snap.m_outline != nullptr);
  QVERIFY(snap.m_outline->m_reorderSupported);
  QCOMPARE(snap.m_outline->m_headings.size(), 4);
  QCOMPARE(snap.m_headingPositions.size(), 4);

  // Rename Alpha -> Alpha2 via applyOutlineSourceEdit.
  OutlineSourceEdit renameEdit;
  renameEdit.m_kind = OutlineSourceEdit::Kind::Rename;
  renameEdit.m_placement.m_sourceHeadingIndex = 1;
  renameEdit.m_topic = QStringLiteral("Alpha2");
  renameEdit.m_expectedRevision = snap.m_revision;
  renameEdit.m_expectedFingerprint = snap.m_outline->navigationFingerprint();
  auto renameReceipt = win.applyOutlineSourceEdit(renameEdit, false);
  QVERIFY(renameReceipt != nullptr);
  QVERIFY(!renameReceipt->m_pending && !renameReceipt->m_stale);
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[1].m_name, QStringLiteral("Alpha2"));

  // Insert an empty H2 at the end (Mind Map Add contract: startPos == endPos).
  snap = win.outlineSourceSnapshot();
  QVERIFY(snap.m_revision >= 0);
  OutlineSourceEdit insertEdit;
  insertEdit.m_kind = OutlineSourceEdit::Kind::Insert;
  insertEdit.m_placement = {-1, -1, 2, 0};
  insertEdit.m_topic = QString();
  insertEdit.m_expectedRevision = snap.m_revision;
  insertEdit.m_expectedFingerprint = snap.m_outline->navigationFingerprint();
  auto insertReceipt = win.applyOutlineSourceEdit(insertEdit, false);
  QVERIFY(insertReceipt != nullptr);
  QVERIFY(!insertReceipt->m_pending && !insertReceipt->m_stale);
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings.size(), 5);
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[4].m_name, QString());
  // Snapshot remains valid with empty heading (startPos == endPos).
  snap = win.outlineSourceSnapshot();
  QVERIFY(snap.m_revision >= 0);

  // Move Beta (index 3) before Alpha2 (index 1) at level 2.
  OutlineSourceEdit moveEdit;
  moveEdit.m_kind = OutlineSourceEdit::Kind::Move;
  moveEdit.m_placement = snap.m_outline->planMove(3, 1, OutlineDropPosition::AboveItem);
  QVERIFY(moveEdit.m_placement.isValid());
  moveEdit.m_expectedRevision = snap.m_revision;
  moveEdit.m_expectedFingerprint = snap.m_outline->navigationFingerprint();
  auto moveReceipt = win.applyOutlineSourceEdit(moveEdit, false);
  QVERIFY(moveReceipt != nullptr);
  QVERIFY(!moveReceipt->m_pending && !moveReceipt->m_stale);
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[1].m_name, QStringLiteral("Beta"));
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[2].m_name, QStringLiteral("Alpha2"));

  // Paired Undo/Redo replays cleanly and navigation still works after replay.
  QVERIFY(moveReceipt->m_undo());
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[1].m_name, QStringLiteral("Alpha2"));
  QVERIFY(moveReceipt->m_redo());
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[1].m_name, QStringLiteral("Beta"));
  QVERIFY(win.activateOutlineHeading(2));
  QCOMPARE(win.getOutlineProvider()->getCurrentHeadingIndex(), 2);

  // Undo all three edits back to original state.
  QVERIFY(moveReceipt->m_undo());
  QVERIFY(insertReceipt->m_undo());
  QVERIFY(renameReceipt->m_undo());
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings.size(), 4);
  QCOMPARE(win.getOutlineProvider()->getOutline()->m_headings[1].m_name, QStringLiteral("Alpha"));
}

void TestRichTextViewWindow::testLinksGraphActionRegisteredLinkAndBacklinkAnchor() {
  TestEnv env;
  QVERIFY(env.init());

  NotebookIoGate ioGate;
  env.notebookSvc->setNotebookIoGate(&ioGate);
  env.services.registerService<NotebookIoGate>(&ioGate);
  FileTypeCoreService fileTypes(env.ctx, QStringLiteral("en_US"));
  env.services.registerService<FileTypeCoreService>(&fileTypes);
  NoteLinkService noteLinks(env.services);
  env.services.registerService<NoteLinkService>(&noteLinks);
  env.bufferSvc->setNoteLinkService(&noteLinks);
  registerNoteLinkExtractors(*env.notebookSvc);
  const auto detachLinks = qScopeGuard([&]() { env.bufferSvc->setNoteLinkService(nullptr); });

  const QString targetId =
      env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("target.md"));
  const QString sourcePath = QStringLiteral("source.vhtml");
  const QString otherPath = QStringLiteral("other.vhtml");
  QVERIFY(!targetId.isEmpty());
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), sourcePath).isEmpty());
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), otherPath).isEmpty());

  Buffer2 sourceBuf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, sourcePath});
  Buffer2 otherBuf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, otherPath});
  QVERIFY(sourceBuf.isValid() && otherBuf.isValid());
  QVERIFY(sourceBuf.setContentRaw(
      QByteArray("<h1>Intro</h1><p>Go to <a href=\"target.md\">Target Link</a> here.</p>")));
  QVERIFY(sourceBuf.save());

  RichTextViewWindow win(env.services, sourceBuf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  // 1. Links Graph toolbar action exists before MindMap and Outline, is enabled, and emits
  // graphRequested().
  auto *toolBar = win.findChild<QToolBar *>();
  QVERIFY(toolBar != nullptr);
  QAction *graphAct = nullptr;
  int graphIdx = -1;
  int mindMapIdx = -1;
  const auto actions = toolBar->actions();
  for (int i = 0; i < actions.size(); ++i) {
    if (actions[i]->objectName() == QStringLiteral("graphViewAction")) {
      graphAct = actions[i];
      graphIdx = i;
    } else if (actions[i]->objectName() == QStringLiteral("outlineMindMapAction")) {
      mindMapIdx = i;
    }
  }
  QVERIFY(graphAct != nullptr);
  QVERIFY(graphIdx >= 0 && mindMapIdx > graphIdx);
  QVERIFY(graphAct->isVisible());
  QVERIFY(graphAct->isEnabled());
  QSignalSpy graphSpy(&win, &ViewWindow2::graphRequested);
  graphAct->trigger();
  QCOMPARE(graphSpy.count(), 1);

  // 2. Buffer replacement invokes finalizeBufferNoteLinks(), indexing target.md in vx.json.
  QVERIFY(win.replaceBuffer(otherBuf, FileOpenSettings()));
  QString err;
  const auto bindings = noteLinks.bindings(sourceBuf, &err);
  QVERIFY2(err.isEmpty(), qPrintable(err));
  QCOMPARE(bindings.size(), 1);
  QCOMPARE(bindings.first().targetId, targetId);

  // 3. Reload sourceBuf and apply backlink vhtml-link anchor -> selects exact link text.
  QVERIFY(win.replaceBuffer(sourceBuf, FileOpenSettings()));
  const auto backlinks = noteLinks.links(targetId, true, &err);
  QVERIFY2(err.isEmpty(), qPrintable(err));
  QCOMPARE(backlinks.size(), 1);
  FileOpenSettings openSettings;
  openSettings.m_anchor = backlinks.first().nodeId;
  win.applyFileOpenSettings(openSettings);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QCOMPARE(editor->getTextEdit()->textCursor().selectedText(), QStringLiteral("Target Link"));

  // 4. Heading fragment anchor navigates to matching heading.
  FileOpenSettings headingSettings;
  headingSettings.m_anchor = QStringLiteral("Intro");
  win.applyFileOpenSettings(headingSettings);
  QCOMPARE(editor->getTextEdit()->textCursor().blockNumber(), 0);

  // 5. Rename target.md and place an imposter at target.md; activating the link opens moved.md
  // by UUID rather than the imposter.
  QVERIFY(env.notebookSvc->renameFile(env.notebookId, QStringLiteral("target.md"),
                                      QStringLiteral("moved.md")));
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("target.md"))
               .isEmpty());
  emit editor->linkActivated(QStringLiteral("target.md"));
  bool openedMoved = false;
  bool openedImposter = false;
  for (const auto &entry : env.bufferSvc->listBuffers()) {
    const QString rel = entry.toObject().value(QStringLiteral("filePath")).toString();
    if (rel == QStringLiteral("moved.md")) {
      openedMoved = true;
    } else if (rel == QStringLiteral("target.md")) {
      openedImposter = true;
    }
  }
  QVERIFY(openedMoved);
  QVERIFY(!openedImposter);
}
void TestRichTextViewWindow::testContextMenuEditLinkOpensDialogAndUpdatesLink() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath = QStringLiteral("edit_link.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(
      QByteArray("<p>Before <a href=\"https://old.example\">Old Text</a> after</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);

  // Position cursor inside the link ("Old Text") and request a keyboard context menu.
  QTextCursor cur(editor->document());
  cur.setPosition(10); // Inside "Old Text"
  editor->getTextEdit()->setTextCursor(cur);

  QContextMenuEvent ctxEvent(QContextMenuEvent::Keyboard, QPoint(5, 5));
  bool handled = false;
  QScopedPointer<QMenu> menu;
  emit editor->getTextEdit()->contextMenuEventRequested(&ctxEvent, &handled, &menu);
  QVERIFY(handled);
  QVERIFY(menu != nullptr);

  QAction *editAct = nullptr;
  int copyIdx = -1;
  int editIdx = -1;
  const auto acts = menu->actions();
  for (int i = 0; i < acts.size(); ++i) {
    if (acts[i]->objectName() == QLatin1String("CopyLink")) {
      copyIdx = i;
    } else if (acts[i]->objectName() == QLatin1String("EditLink")) {
      editAct = acts[i];
      editIdx = i;
    }
  }
  QVERIFY(editAct != nullptr);
  QCOMPARE(editIdx, copyIdx + 1);

  // Intercept the modal LinkInsertDialog, verify pre-filled text/URL, edit both, and accept.
  QString observedText;
  QString observedUrl;
  QTimer::singleShot(0, &win, [&]() {
    auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
    if (!dlg) {
      return;
    }
    observedText = dlg->getLinkText();
    observedUrl = dlg->getLinkUrl();
    const auto edits = dlg->findChildren<QLineEdit *>();
    if (edits.size() >= 2) {
      edits[0]->setText(QStringLiteral("https://new.example"));
      edits[1]->setText(QStringLiteral("New Text"));
    }
    dlg->accept();
  });
  editAct->trigger();

  QCOMPARE(observedText, QStringLiteral("Old Text"));
  QCOMPARE(observedUrl, QStringLiteral("https://old.example"));
  QVERIFY(editor->document()->toPlainText().contains(QStringLiteral("New Text")));
  QVERIFY(!editor->document()->toPlainText().contains(QStringLiteral("Old Text")));
  QVERIFY(editor->toHtml().contains(QStringLiteral("https://new.example")));
  QVERIFY(!editor->toHtml().contains(QStringLiteral("https://old.example")));

  // Mixed-formatting link: URL-only edit must preserve bold + regular fragments inside the link.
  editor->setHtml(QStringLiteral("<p><a href=\"https://a.example\"><b>Bold</b>Plain</a>"
                                 "<a href=\"https://b.example\">Second</a></p>"));
  QTextCursor mixCur(editor->document());
  mixCur.setPosition(2); // Inside "Bold" of first link
  editor->getTextEdit()->setTextCursor(mixCur);
  QScopedPointer<QMenu> mixMenu;
  handled = false;
  emit editor->getTextEdit()->contextMenuEventRequested(&ctxEvent, &handled, &mixMenu);
  QVERIFY(handled && mixMenu != nullptr);
  QAction *mixEditAct = nullptr;
  for (QAction *a : mixMenu->actions()) {
    if (a->objectName() == QLatin1String("EditLink")) {
      mixEditAct = a;
      break;
    }
  }
  QVERIFY(mixEditAct != nullptr);
  QTimer::singleShot(0, &win, [&]() {
    auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
    if (!dlg) {
      return;
    }
    const auto edits = dlg->findChildren<QLineEdit *>();
    if (edits.size() >= 1) {
      edits[0]->setText(QStringLiteral("https://a-updated.example"));
    }
    dlg->accept();
  });
  mixEditAct->trigger();
  QVERIFY(editor->toHtml().contains(QStringLiteral("https://a-updated.example")));
  // Verify "Bold" is still bold and "Plain" is still non-bold.
  QTextCursor checkBold(editor->document());
  checkBold.setPosition(2);
  QVERIFY(checkBold.charFormat().fontWeight() >= QFont::Bold);
  QTextCursor checkPlain(editor->document());
  checkPlain.setPosition(6);
  QVERIFY(checkPlain.charFormat().fontWeight() < QFont::Bold);

  // Mouse context menu on the second of two adjacent links while caret is elsewhere must edit
  // the clicked second link ("https://b.example"), never the first link.
  QTextCursor caretElsewhere(editor->document());
  caretElsewhere.setPosition(0);
  editor->getTextEdit()->setTextCursor(caretElsewhere);
  QTextCursor secondLinkCur(editor->document());
  secondLinkCur.setPosition(10); // Inside "Second"
  const QPoint secondLinkPos = editor->getTextEdit()->cursorRect(secondLinkCur).center();
  QContextMenuEvent mouseCtx(QContextMenuEvent::Mouse, secondLinkPos);
  QScopedPointer<QMenu> adjMenu;
  handled = false;
  emit editor->getTextEdit()->contextMenuEventRequested(&mouseCtx, &handled, &adjMenu);
  QVERIFY(handled && adjMenu != nullptr);
  QAction *adjEditAct = nullptr;
  for (QAction *a : adjMenu->actions()) {
    if (a->objectName() == QLatin1String("EditLink")) {
      adjEditAct = a;
      break;
    }
  }
  QVERIFY(adjEditAct != nullptr);
  QString observedSecondUrl;
  QString observedSecondText;
  QTimer::singleShot(0, &win, [&]() {
    auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
    if (!dlg) {
      return;
    }
    observedSecondUrl = dlg->getLinkUrl();
    observedSecondText = dlg->getLinkText();
    const auto edits = dlg->findChildren<QLineEdit *>();
    if (edits.size() >= 1) {
      edits[0]->setText(QStringLiteral("https://b-updated.example"));
    }
    dlg->accept();
  });
  adjEditAct->trigger();
  QCOMPARE(observedSecondUrl, QStringLiteral("https://b.example"));
  QCOMPARE(observedSecondText, QStringLiteral("Second"));
  QVERIFY(editor->toHtml().contains(QStringLiteral("https://b-updated.example")));
  QVERIFY(editor->toHtml().contains(QStringLiteral("https://a-updated.example")));

  // In read-only mode, Edit Link must NOT appear in the context menu.
  editor->setReadOnly(true);
  QScopedPointer<QMenu> roMenu;
  handled = false;
  emit editor->getTextEdit()->contextMenuEventRequested(&ctxEvent, &handled, &roMenu);
  QVERIFY(handled && roMenu != nullptr);
  for (QAction *a : roMenu->actions()) {
    QVERIFY(a->objectName() != QLatin1String("EditLink"));
  }

  // Ctrl+Click (linkActivated) opens internal link with preview settings
  // (m_previewSourceWindowId), while context-menu "Open Link" opens in a normal tab
  // (m_alwaysNewWindow, no preview source).
  editor->setReadOnly(false);
  const QString targetPath = QStringLiteral("preview_target.md");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), targetPath).isEmpty());
  editor->setHtml(QStringLiteral("<p><a href=\"preview_target.md\">Preview Target</a></p>"));
  win.setViewWindowId(42);
  env.configMgr->getEditorConfig().setLinkPreviewEnabled(true);

  FileOpenSettings capturedCtrlClick;
  FileOpenSettings capturedContextMenu;
  int hookCalls = 0;
  const int hookId = env.hookMgr->addAction<FileOpenEvent>(
      HookNames::FileBeforeOpen, [&](HookContext &, const FileOpenEvent &p_event) {
        ++hookCalls;
        if (hookCalls == 1) {
          capturedCtrlClick.m_previewSourceWindowId = p_event.previewSourceWindowId;
          capturedCtrlClick.m_alwaysNewWindow = p_event.alwaysNewWindow;
        } else {
          capturedContextMenu.m_previewSourceWindowId = p_event.previewSourceWindowId;
          capturedContextMenu.m_alwaysNewWindow = p_event.alwaysNewWindow;
        }
      });
  const auto removeHook = qScopeGuard([&]() { env.hookMgr->removeAction(hookId); });

  emit editor->linkActivated(QStringLiteral("preview_target.md"));
  QCOMPARE(hookCalls, 1);
  QCOMPARE(capturedCtrlClick.m_previewSourceWindowId, quint64(42));
  QVERIFY(!capturedCtrlClick.m_alwaysNewWindow);

  QTextCursor linkCur(editor->document());
  linkCur.setPosition(2);
  editor->getTextEdit()->setTextCursor(linkCur);
  QScopedPointer<QMenu> openMenu;
  handled = false;
  emit editor->getTextEdit()->contextMenuEventRequested(&ctxEvent, &handled, &openMenu);
  QVERIFY(handled && openMenu != nullptr);
  QAction *openAct = nullptr;
  for (QAction *a : openMenu->actions()) {
    if (a->objectName() == QLatin1String("OpenLink")) {
      openAct = a;
      break;
    }
  }
  QVERIFY(openAct != nullptr);
  openAct->trigger();
  QCOMPARE(hookCalls, 2);
  QCOMPARE(capturedContextMenu.m_previewSourceWindowId, quint64(0));
  QVERIFY(capturedContextMenu.m_alwaysNewWindow);
}

} // namespace tests

QTEST_MAIN(tests::TestRichTextViewWindow)
#include "test_richtextviewwindow.moc"
