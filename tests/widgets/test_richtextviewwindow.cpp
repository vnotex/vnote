#include <QAction>
#include <QDir>
#include <QFile>
#include <QImage>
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
#include <core/richtexteditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/buffercoreservice.h>
#include <core/services/bufferservice.h>
#include <core/services/configcoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <gui/services/themeservice.h>
#include <gui/services/viewwindowfactory.h>
#include <vxcore/vxcore.h>
#include <widgets/editors/richtexteditor.h>
#include <widgets/editors/statusbar.h>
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

} // namespace tests

QTEST_MAIN(tests::TestRichTextViewWindow)
#include "test_richtextviewwindow.moc"
