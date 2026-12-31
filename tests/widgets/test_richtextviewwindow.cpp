#include <QAbstractTextDocumentLayout>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFontDatabase>
#include <QFontDialog>
#include <QGraphicsPixmapItem>
#include <QGraphicsView>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMimeData>
#include <QMovie>
#include <QPdfWriter>
#include <QPixmap>
#include <QScopeGuard>
#include <QStyle>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTimer>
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
#include <utils/clipboardutils.h>
#include <vxcore/vxcore.h>
#include <widgets/dialogs/imageinsertdialog.h>
#include <widgets/dialogs/imagesizedialog.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/dialogs/selectdialog.h>
#include <widgets/editors/richtexteditor.h>
#include <widgets/editors/statusbar.h>
#include <widgets/imageviewer.h>
#include <widgets/outlinepopup.h>
#include <widgets/outlineprovider.h>
#include <widgets/propertydefs.h>
#include <widgets/richtextviewwindow.h>
#include <widgets/viewwindowtoolbarhelper2.h>

using namespace vnotex;

namespace tests {

class TestRichTextViewWindow : public QObject {
  Q_OBJECT
private slots:
  void testFactoryCreatesRichTextWindowAndRoundTripsUtf8();
  void testReadOnlyBufferRefusesEdits();
  void testStatusBarViModeTransitionsAndDestruction();
  void testResourceDenialAndBufferReplacementIsolation();
  void testAttachmentScanUsesLiveImageObjects();
  void testToolBarOrderAndCheckedTaskList();
  void testToolBarFonts();
  void testToolBarColors();
  void testToolBarClearFormatting();
  void testKeystrokesAndFormattingMarkWindowModified();
  void testAutoSectionNumber();
  void testCopyHeadingLink();
  void testRichTextConfigAppliesOnLoadRefreshAndThemeChange();
  void testOutlineSourceSnapshotEditAndPairedUndoRedo();
  void testOutlineProviderNavigationDebounceAndReset();
  void testLinksGraphActionRegisteredLinkAndBacklinkAnchor();
  void testContextMenuEditLinkOpensDialogAndUpdatesLink();
  void testLinkAndImageInsertDialogsPrefillAndBase64Size();
  void testMimePasteImagesUrlsAttachmentsAndGeneralHtmlPreservation();
  void testDragAndDropExternalInternalAndReadOnly();
  void testViewDestructionDuringModalLinkAndImageDialogs();
  void testWideImagePreviewParityLinkThemeOwnershipAndHookInvalidation();
  void testInsertLinkHeadingSearchIncludesListItemHeadingAndMatchesNavigation();
  void testInsertSelfHeadingLinkUsesStrippedHeadingTitle();
  void testPasteAsPlainText();
  void testToolBarCodeBlockDisablesCustomStyling();
  void testToolBarThemeSwitchRecoversStaleButtonSizeHints();
  void testAlignedImageContextMenuAndCtrlClick();
  void testAnimatedGifPreviewInImageViewerOverlay();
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
  QList<QPair<QByteArray, QByteArray>> savedEnvironment;
  QString notebookId;

  bool init() {
    if (!tempDir.isValid()) {
      return false;
    }
    // vxcore uses std::filesystem::temp_directory_path(), which prefers TMPDIR on Unix.
    const auto root = QFile::encodeName(tempDir.path());
    for (const char *name : {"TMP", "TEMP", "TMPDIR"}) {
      savedEnvironment.append({QByteArray(name), qgetenv(name)});
      if (!qputenv(name, root)) {
        return false;
      }
    }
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
    for (const auto &entry : savedEnvironment) {
      if (entry.second.isNull()) {
        qunsetenv(entry.first.constData());
      } else {
        qputenv(entry.first.constData(), entry.second);
      }
    }
  }
};

void TestRichTextViewWindow::testAttachmentScanUsesLiveImageObjects() {
  TestEnv env;
  QVERIFY(env.init());
  const auto name = QStringLiteral("scan.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, {}, name).isEmpty());
  auto buffer = env.bufferSvc->openBuffer({env.notebookId, name});
  QVERIFY(buffer.isValid());
  const auto live = buffer.insertAssetRaw(QStringLiteral("a #1.png"), "live");
  const auto nested = buffer.insertAssetRaw(QStringLiteral("table.png"), "nested");
  const auto rooted = buffer.insertAssetRaw(QStringLiteral("rooted.png"), "rooted");
  QVERIFY(!rooted.isEmpty());
  const auto loose = buffer.insertAssetRaw(QStringLiteral("loose.png"), "loose");
  const auto indexed = buffer.insertAssetRaw(QStringLiteral("indexed.png"), "indexed");
  QVERIFY(!live.isEmpty() && !nested.isEmpty() && !loose.isEmpty() && !indexed.isEmpty());
  QVERIFY(buffer.registerAttachment(QStringLiteral("indexed.png")));
  RichTextViewWindow window(env.services, buffer);
  auto *editor = window.findChild<RichTextEditor *>();
  auto *scan = window.findChild<QAction *>(QStringLiteral("scanAttachments"));
  QVERIFY(editor && scan);
  const auto encoded = QString::fromLatin1(QUrl::toPercentEncoding(live, "/"));
  editor->setHtml(QStringLiteral("<p><img src='./%1?size=3#preview'><img src='%2'>"
                                 "<a href='%3'>link</a><img src='https://example.org/%3'></p>"
                                 "<table><tr><td><img src='vxnote://note/%4'></td></tr></table>"
                                 "<p><img src='/%5'></p>")
                      .arg(encoded, indexed, loose, nested, rooted));
  const auto html = window.getLatestContent();
  const int revision = editor->document()->revision();
  const QJsonArray expected{QStringLiteral("indexed.png"), QStringLiteral("loose.png")};
  scan->trigger();
  QCOMPARE(buffer.listAttachments(), expected);
  scan->trigger();
  QCOMPARE(buffer.listAttachments(), expected);
  QCOMPARE(window.getLatestContent(), html);
  QCOMPARE(editor->document()->revision(), revision);
}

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

  auto *toolbar = win.findChild<QToolBar *>();
  QVERIFY(toolbar);
  for (auto *action : toolbar->actions()) {
    const auto icon = action->property("iconName").toString();
    if (icon == QStringLiteral("textbox_editor.svg") ||
        icon == QStringLiteral("text_color_editor.svg") ||
        icon == QStringLiteral("type_clear_formatting_editor.svg") ||
        icon == QStringLiteral("fill_color_editor.svg")) {
      QVERIFY(!action->isEnabled());
    }
  }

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

void TestRichTextViewWindow::testToolBarClearFormatting() {
  TestEnv env;
  QVERIFY(env.init());
  const QString path = QStringLiteral("clear.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<p><b>ab</b><img src='pic.png'><i>cd</i></p>")));
  RichTextViewWindow win(env.services, buf);
  win.resize(1200, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  auto *toolbar = win.findChild<QToolBar *>();
  QVERIFY(editor && toolbar);
  QToolButton *button = nullptr;
  for (auto *action : toolbar->actions()) {
    if (action->property("iconName") == QStringLiteral("type_clear_formatting_editor.svg")) {
      button = qobject_cast<QToolButton *>(toolbar->widgetForAction(action));
      break;
    }
  }
  QVERIFY(button && button->isVisible() && button->isEnabled());
  QVERIFY(!button->icon().pixmap(button->iconSize()).isNull());

  auto *edit = editor->getTextEdit();
  auto cursor = edit->textCursor();
  cursor.setPosition(1);
  cursor.setPosition(4, QTextCursor::KeepAnchor);
  edit->setTextCursor(cursor);
  const auto before = win.getLatestContent();
  QTest::mouseClick(button, Qt::LeftButton);
  QCOMPARE(edit->toPlainText(), QStringLiteral("ab\uFFFCcd"));
  cursor.setPosition(1);
  QVERIFY(cursor.charFormat().fontWeight() >= QFont::Bold);
  cursor.setPosition(2);
  QCOMPARE(cursor.charFormat().fontWeight(), QFont::Normal);
  cursor.setPosition(3);
  QCOMPARE(cursor.charFormat().toImageFormat().name(), QStringLiteral("pic.png"));
  cursor.setPosition(4);
  QVERIFY(!cursor.charFormat().fontItalic());
  cursor.setPosition(5);
  QVERIFY(cursor.charFormat().fontItalic());
  edit->undo();
  QCOMPARE(win.getLatestContent(), before);

  edit->setTextCursor(cursor);
  QTest::mouseClick(button, Qt::LeftButton);
  QTest::keyClicks(edit, "x");
  QCOMPARE(edit->toPlainText(), QStringLiteral("ab\uFFFCcdx"));
  QVERIFY(!edit->textCursor().charFormat().fontItalic());

  // A column selection skips the intervening cell in document order.
  editor->setHtml(QStringLiteral("<table><tr><td><b>one</b><img src='a.png'><img src='b.png'></td>"
                                 "<td><b>two</b></td></tr><tr><td><b>three</b></td>"
                                 "<td><b>four</b></td></tr></table>"));
  auto *doc = editor->document();
  cursor = doc->find(QStringLiteral("one"));
  cursor.setPosition(doc->find(QStringLiteral("three")).position(), QTextCursor::KeepAnchor);
  QVERIFY(cursor.hasComplexSelection());
  edit->setTextCursor(cursor);
  QTest::mouseClick(button, Qt::LeftButton);
  QCOMPARE(doc->find(QStringLiteral("one")).charFormat().fontWeight(), QFont::Normal);
  QCOMPARE(doc->find(QStringLiteral("three")).charFormat().fontWeight(), QFont::Normal);
  QVERIFY(doc->find(QStringLiteral("two")).charFormat().fontWeight() >= QFont::Bold);
  const int images = doc->find(QStringLiteral("one")).selectionEnd();
  cursor.setPosition(images + 1);
  QCOMPARE(cursor.charFormat().toImageFormat().name(), QStringLiteral("a.png"));
  cursor.setPosition(images + 2);
  QCOMPARE(cursor.charFormat().toImageFormat().name(), QStringLiteral("b.png"));
}

void TestRichTextViewWindow::testToolBarFonts() {
  TestEnv env;
  QVERIFY(env.init());
  const QString path = QStringLiteral("fonts.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<p><b>o</b>ne two</p>")));
  QVERIFY(buf.save());
  RichTextViewWindow win(env.services, buf);
  win.resize(1200, 480);
  win.show();
  win.activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  auto *toolbar = win.findChild<QToolBar *>();
  QVERIFY(editor && toolbar);
  QToolButton *button = nullptr;
  for (auto *action : toolbar->actions()) {
    if (action->property("iconName") == QStringLiteral("textbox_editor.svg")) {
      button = qobject_cast<QToolButton *>(toolbar->widgetForAction(action));
      break;
    }
  }
  QVERIFY(button && button->isVisible() && button->isEnabled());
  auto openFonts = [button]() {
    QTest::mouseClick(button, Qt::LeftButton);
    return qobject_cast<QFontDialog *>(QApplication::activeModalWidget());
  };
  auto *edit = editor->getTextEdit();
  QTextCursor cursor(editor->document());
  cursor.setPosition(1);
  const auto firstFormat = cursor.charFormat();
  cursor.setPosition(0);
  cursor.setPosition(3, QTextCursor::KeepAnchor);
  edit->setTextCursor(cursor);
  const auto lastFormat = cursor.charFormat();
  const auto before = win.getLatestContent();
  auto *dialog = openFonts();
  QVERIFY(dialog && dialog->isVisible());
  dialog->accept();
  QVERIFY(!win.isModified());
  QCOMPARE(win.getLatestContent(), before);

  dialog = openFonts();
  QVERIFY(dialog);
  auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setPointSize(24);
  font.setUnderline(true);
  dialog->setCurrentFont(font);
  const auto family = dialog->currentFont().family();
  dialog->accept();
  QCOMPARE(edit->textCursor().selectedText(), QStringLiteral("one"));
  QVERIFY(win.isModified());
  edit->undo();
  cursor.setPosition(1);
  QCOMPARE(cursor.charFormat(), firstFormat);
  cursor.setPosition(3);
  QCOMPARE(cursor.charFormat(), lastFormat);
  edit->redo();
  QVERIFY(win.save());
  auto doc = vte::VRichTextEditor::documentFromHtml(QString::fromUtf8(buf.getContentRaw()));
  QVERIFY(doc);
  QTextCursor saved(doc.data());
  saved.setPosition(1);
  QCOMPARE(saved.charFormat().font().family(), family);
  QCOMPARE(saved.charFormat().fontPointSize(), 24);
  QVERIFY(saved.charFormat().fontUnderline());
  QVERIFY(saved.charFormat().font().bold());
  saved.setPosition(3);
  QVERIFY(!saved.charFormat().font().bold());
  QVERIFY(saved.charFormat().fontUnderline());
  saved.movePosition(QTextCursor::End);
  QVERIFY(!saved.charFormat().fontUnderline());

  edit->moveCursor(QTextCursor::End);
  dialog = openFonts();
  QVERIFY(dialog);
  dialog->setCurrentFont(font);
  dialog->reject();
  QVERIFY(!edit->currentFont().underline());
  dialog = openFonts();
  QVERIFY(dialog);
  dialog->setCurrentFont(font);
  dialog->accept();
  QVERIFY(!QApplication::activeModalWidget());
  // Offscreen has no window manager to reactivate the parent. Let Qt restore its focus child.
  win.activateWindow();
  QTRY_VERIFY(edit->hasFocus());
  QTest::keyClicks(edit, QStringLiteral("!"));
  QCOMPARE(edit->toPlainText(), QStringLiteral("one two!"));
  QCOMPARE(edit->currentFont().pointSize(), 24);
  QVERIFY(edit->currentFont().underline());
  QVERIFY(win.save());

  edit->selectAll();
  dialog = openFonts();
  QVERIFY(dialog);
  font.setStrikeOut(true);
  dialog->setCurrentFont(font);
  const auto other = QStringLiteral("other.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), other).isEmpty());
  Buffer2 replacement = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, other});
  QVERIFY(replacement.setContentRaw(QByteArray("<p>other</p>")));
  QVERIFY(win.replaceBuffer(replacement, FileOpenSettings()));
  edit->selectAll();
  dialog->accept();
  QVERIFY(!edit->currentFont().strikeOut());
}

void TestRichTextViewWindow::testToolBarColors() {
  TestEnv env;
  QVERIFY(env.init());
  const QString path = QStringLiteral("colors.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<p>one two</p>")));
  QVERIFY(buf.save());
  RichTextViewWindow win(env.services, buf);
  win.resize(1200, 480);
  win.show();
  win.activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  auto *toolbar = win.findChild<QToolBar *>();
  QVERIFY(editor && toolbar);
  auto buttonFor = [toolbar](const QString &p_icon) -> QToolButton * {
    for (auto *action : toolbar->actions()) {
      if (action->property("iconName").toString() == p_icon) {
        return qobject_cast<QToolButton *>(toolbar->widgetForAction(action));
      }
    }
    return nullptr;
  };
  auto *text = buttonFor(QStringLiteral("text_color_editor.svg"));
  auto *background = buttonFor(QStringLiteral("fill_color_editor.svg"));
  QVERIFY(text && background);
  auto *edit = editor->getTextEdit();
  edit->setFocus();
  QTRY_VERIFY(edit->hasFocus());
  auto selectOne = [editor, edit]() {
    QTextCursor sel(editor->document());
    sel.setPosition(3, QTextCursor::KeepAnchor);
    edit->setTextCursor(sel);
  };
  selectOne();

  auto choose = [edit](QToolButton *p_button, Qt::Key p_key, const QString &p_code) {
    auto *menu = p_button->defaultAction()->menu();
    QVERIFY(menu);
    QVERIFY(p_button->isEnabled());
    QTimer::singleShot(0, menu, [menu, p_code]() {
      if (auto *popup = QApplication::activePopupWidget(); popup && popup != menu) {
        popup->hide();
      }
      QVERIFY(menu->isVisible());
      QTest::keyClicks(menu, p_code);
      const bool closed = !menu->isVisible();
      menu->hide();
      QVERIFY(closed);
    });
    QTest::keyClick(edit, p_key, Qt::ControlModifier | Qt::ShiftModifier);
  };
  choose(text, Qt::Key_C, QStringLiteral("22")); // Red.
  QVERIFY(win.isModified());
  QVERIFY(!edit->textCursor().hasSelection());
  QCOMPARE(edit->textCursor().position(), 3);
  selectOne();
  auto *menu = background->defaultAction()->menu();
  QVERIFY(menu);
  menu->popup(background->mapToGlobal(background->rect().bottomLeft()));
  auto *mint = menu->findChild<QToolButton *>(QStringLiteral("nodeColor_a8e6cf"));
  QVERIFY(mint && mint->isVisibleTo(menu));
  QTest::mouseClick(mint, Qt::LeftButton);
  QVERIFY(!menu->isVisible());
  QVERIFY(!edit->textCursor().hasSelection());
  QCOMPARE(edit->textCursor().position(), 3);
  QCOMPARE(editor->formatState().m_textColor, QColor("#e74c3c"));
  QCOMPARE(editor->formatState().m_backgroundColor, QColor("#a8e6cf"));
  QVERIFY(win.save());
  auto doc = vte::VRichTextEditor::documentFromHtml(QString::fromUtf8(buf.getContentRaw()));
  QVERIFY(doc);
  QTextCursor saved(doc.data());
  saved.setPosition(1);
  QCOMPARE(saved.charFormat().foreground().color(), QColor("#e74c3c"));
  QCOMPARE(saved.charFormat().background().color(), QColor("#a8e6cf"));
  saved.movePosition(QTextCursor::End);
  QCOMPARE(saved.charFormat().background().style(), Qt::NoBrush);

  // Auto affects only the requested brush; removing text or background color also collapses
  // selection.
  selectOne();
  choose(text, Qt::Key_C, QStringLiteral("11"));
  QVERIFY(!edit->textCursor().hasSelection());
  QCOMPARE(edit->textCursor().position(), 3);
  QVERIFY(!editor->formatState().m_textColor.isValid());
  QCOMPARE(editor->formatState().m_backgroundColor, QColor("#a8e6cf"));
  selectOne();
  choose(background, Qt::Key_B, QStringLiteral("11"));
  QVERIFY(!edit->textCursor().hasSelection());
  QCOMPARE(edit->textCursor().position(), 3);
  QVERIFY(!editor->formatState().m_backgroundColor.isValid());
  selectOne();
  editor->toggleInlineCode();
  QTRY_VERIFY(!background->isEnabled());
  QVERIFY(text->isEnabled());
  choose(text, Qt::Key_C, QStringLiteral("22"));
  QVERIFY(editor->formatState().m_inlineCode);
  QCOMPARE(editor->formatState().m_textColor, QColor("#e74c3c"));

  edit->moveCursor(QTextCursor::End);
  QTRY_VERIFY(background->isEnabled());
  // The shortcut must still open the palette from an overflowed toolbar.
  win.resize(240, 480);
  QTRY_VERIFY(!background->isVisible());
  choose(background, Qt::Key_B, QStringLiteral("45")); // Mint for subsequent typing.
  QTest::keyClicks(edit, QStringLiteral("!"));
  QCOMPARE(edit->textCursor().charFormat().background().color(), QColor("#a8e6cf"));
  edit->undo();
  QCOMPARE(edit->toPlainText(), QStringLiteral("one two"));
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

void TestRichTextViewWindow::testAutoSectionNumber() {
  TestEnv env;
  QVERIFY(env.init());
  const QString path = QStringLiteral("sections.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  auto buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<h1>Book</h1><h2>42) <i>Alpha</i></h2><p>Body</p>"
                                       "<h4>Child</h4><h2>2024<br>Results</h2>")));
  QVERIFY(buf.save());
  auto &config = env.configMgr->getEditorConfig();
  config.setSectionNumberPattern(QStringLiteral("1.1)"));
  config.setDetectHeading1ForSectionNumber(true);
  auto &rich = config.getRichTextEditorConfig();
  rich.setAutoSectionNumberEnabled(true);
  RichTextViewWindow win(env.services, buf);
  env.bufferSvc->registerActiveWriter(buf.id(), reinterpret_cast<quintptr>(&win),
                                      [&win]() { return win.getLatestContent(); });
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  auto *doc = editor->document();
  const auto original = win.getLatestContent();
  edit->setTextCursor(doc->find(QStringLiteral("Alpha")));
  QTRY_COMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("1) Alpha"));
  QCOMPARE(doc->firstBlock().text(), QStringLiteral("Book"));
  QCOMPARE(doc->findBlockByNumber(2).text(), QStringLiteral("Body"));
  QCOMPARE(doc->findBlockByNumber(3).text(), QStringLiteral("1.1.1) Child"));
  QCOMPARE(doc->lastBlock().text(), QStringLiteral("2) 2024\u2028Results"));
  QCOMPARE(edit->textCursor().selectedText(), QStringLiteral("Alpha"));
  QVERIFY(doc->find(QStringLiteral("Alpha")).charFormat().fontItalic());
  QVERIFY(win.isModified());
  QVERIFY(win.getOutlineProvider()->getOutline()->m_hasSectionNumber);
  const auto numbered = win.getLatestContent();
  edit->undo();
  QCOMPARE(win.getLatestContent(), original);
  QTest::qWait(650);
  QCOMPARE(win.getLatestContent(), original);
  QVERIFY(doc->isRedoAvailable());
  edit->redo();
  QCOMPARE(win.getLatestContent(), numbered);

  config.setDetectHeading1ForSectionNumber(false);
  config.setSectionNumberPattern(QStringLiteral("1.1"));
  win.handleEditorConfigChange();
  QTRY_COMPARE(doc->firstBlock().text(), QStringLiteral("1 Book"));
  QCOMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("1.1 Alpha"));
  // AutoSavePolicy::None advances the buffer revision without a focus change or disk save.
  QVERIFY(env.bufferSvc->syncNow(buf.id()));
  edit->setTextCursor(doc->find(QStringLiteral("1.1 Alpha")));
  edit->insertPlainText(QStringLiteral("Renamed"));
  QTRY_COMPARE(doc->findBlockByNumber(1).text(), QStringLiteral("1.1 Renamed"));
  QVERIFY(env.bufferSvc->syncNow(buf.id()));
  edit->setTextCursor(doc->find(QStringLiteral("Body")));
  editor->setHeadingLevel(2);
  // Save before the debounce expires. A fresh view must already see the new numbers.
  ViewWindow2 *base = &win;
  QVERIFY(base->save());
  QVERIFY(!win.isModified());
  RichTextViewWindow reopened(env.services, buf);
  auto *reloaded = reopened.findChild<RichTextEditor *>();
  QVERIFY(reloaded);
  QCOMPARE(reloaded->document()->findBlockByNumber(2).text(), QStringLiteral("1.2 Body"));
  QCOMPARE(reloaded->document()->lastBlock().text(), QStringLiteral("1.3 2024\u2028Results"));
  QTest::qWait(650);
  QVERIFY(!win.isModified());
  QVERIFY(!reloaded->document()->isUndoAvailable());

  // Outline commands and their resulting renumbering share one history receipt.
  const auto snapshot = win.outlineSourceSnapshot();
  QVERIFY(snapshot.m_revision >= 0);
  OutlineSourceEdit rename;
  rename.m_kind = OutlineSourceEdit::Kind::Rename;
  rename.m_placement.m_sourceHeadingIndex = 2;
  rename.m_expectedRevision = snapshot.m_revision;
  rename.m_expectedFingerprint = snapshot.m_outline->navigationFingerprint();
  rename.m_topic = QStringLiteral("Revised");
  const auto receipt = win.applyOutlineSourceEdit(rename, false);
  QVERIFY(receipt && !receipt->m_pending && !receipt->m_stale);
  QCOMPARE(doc->findBlockByNumber(2).text(), QStringLiteral("1.2 Revised"));
  QVERIFY(receipt->m_undo());
  QCOMPARE(doc->findBlockByNumber(2).text(), QStringLiteral("1.2 Body"));
  QVERIFY(receipt->m_redo());
  QCOMPARE(doc->findBlockByNumber(2).text(), QStringLiteral("1.2 Revised"));

  rich.setAutoSectionNumberEnabled(false);
  win.handleEditorConfigChange();
  edit->setTextCursor(doc->find(QStringLiteral("1.2 Revised")));
  edit->insertPlainText(QStringLiteral("Manual"));
  QTest::qWait(650);
  QCOMPARE(doc->findBlockByNumber(2).text(), QStringLiteral("Manual"));
  QCOMPARE(doc->firstBlock().text(), QStringLiteral("1 Book"));
}

void TestRichTextViewWindow::testCopyHeadingLink() {
  TestEnv env;
  QVERIFY(env.init());
  const QString path = QStringLiteral("my headings.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  auto buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<p>Body</p><h2>1. Same title</h2>"
                                       "<h2>2. Same title</h2><h2><a href='https://example.com'>"
                                       "Link</a></h2>")));
  QVERIFY(buf.save());
  RichTextViewWindow win(env.services, buf);
  win.resize(900, 500);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  auto *doc = edit->document();
  edit->setTextCursor(QTextCursor(doc));
  QScopedPointer<QMenu> menu;
  auto menuAt = [&](int p_block) -> QAction * {
    QTextCursor target(doc->findBlockByNumber(p_block));
    target.movePosition(QTextCursor::NextCharacter);
    QContextMenuEvent event(QContextMenuEvent::Mouse, edit->cursorRect(target).center());
    bool handled = false;
    emit edit->contextMenuEventRequested(&event, &handled, &menu);
    return menu->findChild<QAction *>(QStringLiteral("richTextCopyHeadingLink"));
  };
  QVERIFY(!menuAt(0));
  QVERIFY(!menuAt(3));
  QVERIFY(menu->findChild<QAction *>(QStringLiteral("CopyLink")));
  auto *copy = menuAt(2);
  QVERIFY(copy);
  copy->trigger();
  const QUrl url(QApplication::clipboard()->text());
  QCOMPARE(url.toLocalFile(), buf.resolvedPath());
  QCOMPARE(url.fragment(), QStringLiteral("same-title-1"));
  QCOMPARE(edit->textCursor().blockNumber(), 0);
  emit editor->linkActivated(url.toString());
  QCOMPARE(edit->textCursor().blockNumber(), 2);

  editor->setReadOnly(true);
  edit->setTextCursor(QTextCursor(doc->findBlockByNumber(1)));
  QContextMenuEvent keyboard(QContextMenuEvent::Keyboard, QPoint());
  bool handled = false;
  emit edit->contextMenuEventRequested(&keyboard, &handled, &menu);
  copy = menu->findChild<QAction *>(QStringLiteral("richTextCopyHeadingLink"));
  QVERIFY(copy);
  copy->trigger();
  QCOMPARE(QUrl(QApplication::clipboard()->text()).fragment(), QStringLiteral("same-title"));
  FileOpenSettings settings;
  settings.m_anchor = url.fragment();
  win.applyFileOpenSettings(settings);
  QCOMPARE(edit->textCursor().blockNumber(), 2);
  QVERIFY(!win.isModified());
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

  // Hovering a link displays the resolved full address in the status bar and clears on unhover.
  auto *statusBar = win.findChild<StatusBar *>();
  QVERIFY(statusBar != nullptr);
  emit editor->linkHovered(QStringLiteral("preview_target.md#Sec"));
  QVERIFY(statusBar->isMessageVisible());
  const QString expectedHover = RichTextViewWindowController::formatLinkHoverText(
      QStringLiteral("preview_target.md#Sec"), buf.getResourceBasePath());
  bool foundHoverLabel = false;
  for (auto *lbl : statusBar->findChildren<QLabel *>()) {
    if (lbl->text() == expectedHover) {
      foundHoverLabel = true;
      break;
    }
  }
  QVERIFY2(foundHoverLabel, qPrintable(expectedHover));
  emit editor->linkHovered(QString());
  QVERIFY(!statusBar->isMessageVisible());

  // Context-menu "Copy Link" resolves relative note links to a full file:// URL on clipboard.
  QAction *copyAct = nullptr;
  for (QAction *a : openMenu->actions()) {
    if (a->objectName() == QLatin1String("CopyLink")) {
      copyAct = a;
      break;
    }
  }
  QVERIFY(copyAct != nullptr);
  copyAct->trigger();
  const auto *clipMime = QApplication::clipboard()->mimeData();
  QVERIFY(clipMime != nullptr);
  QVERIFY(clipMime->hasUrls());
  QCOMPARE(clipMime->urls().size(), 1);
  QVERIFY(clipMime->urls().first().isLocalFile());
  QCOMPARE(QFileInfo(clipMime->urls().first().toLocalFile()).canonicalFilePath(),
           QFileInfo(QDir(buf.getResourceBasePath()).filePath(targetPath)).canonicalFilePath());
  QVERIFY(clipMime->text().startsWith(QStringLiteral("file://")));
}

static void chooseSelectDialogItem(SelectDialog *p_dlg, const QString &p_label) {
  QVERIFY(p_dlg != nullptr);
  auto *list = p_dlg->findChild<QListWidget *>();
  QVERIFY(list != nullptr);
  for (int i = 0; i < list->count(); ++i) {
    if (list->item(i)->text() == p_label) {
      list->setCurrentRow(i);
      emit list->itemActivated(list->item(i));
      return;
    }
  }
  QFAIL(qPrintable(QStringLiteral("SelectDialog option not found: %1").arg(p_label)));
}

void TestRichTextViewWindow::testLinkAndImageInsertDialogsPrefillAndBase64Size() {
  TestEnv env;
  QVERIFY(env.init());

  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("dlg.vhtml"))
               .isEmpty());
  Buffer2 buf =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("dlg.vhtml")});
  QVERIFY(buf.isValid());

  RichTextViewWindow win(env.services, buf);
  win.resize(800, 600);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  editor->setHtml(QStringLiteral("<p>https://selected.example plainword</p>"));

  QAction *linkAct = nullptr;
  QAction *imageAct = nullptr;
  for (QAction *a : win.findChildren<QAction *>()) {
    if (a->text().contains(QStringLiteral("Link")) && a->isCheckable()) {
      linkAct = a;
    } else if (a->text().contains(QStringLiteral("Image")) && !a->isCheckable()) {
      imageAct = a;
    }
  }
  QVERIFY(linkAct != nullptr);
  QVERIFY(imageAct != nullptr);

  // 1. Selection looking like a URL prefills URL field.
  {
    QTextCursor c(editor->document());
    c.setPosition(0);
    c.setPosition(24, QTextCursor::KeepAnchor); // "https://selected.example"
    editor->getTextEdit()->setTextCursor(c);

    QString observedUrl;
    QTimer::singleShot(0, &win, [&]() {
      auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dlg != nullptr);
      observedUrl = dlg->getLinkUrl();
      dlg->reject();
    });
    linkAct->trigger();
    QCOMPARE(observedUrl, QStringLiteral("https://selected.example"));
  }

  // 2. No selection falls back to clipboard URL prefill.
  {
    QTextCursor c(editor->document());
    c.movePosition(QTextCursor::End);
    editor->getTextEdit()->setTextCursor(c);
    {
      auto *clipMime = new QMimeData();
      clipMime->setText(QStringLiteral("https://clip.example/path"));
      ClipboardUtils::setMimeDataToClipboard(QApplication::clipboard(), clipMime);
    }

    QString observedUrl;
    QTimer::singleShot(0, &win, [&]() {
      auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dlg != nullptr);
      observedUrl = dlg->getLinkUrl();
      dlg->accept();
    });
    linkAct->trigger();
    QCOMPARE(observedUrl, QStringLiteral("https://clip.example/path"));
    QVERIFY(editor->toHtml().contains(QStringLiteral("https://clip.example/path")));
  }

  // 3. Image dialog prefills clipboard QImage, supports Base64 + explicit width/height.
  {
    QImage clipImg(12, 8, QImage::Format_ARGB32);
    clipImg.fill(Qt::magenta);
    ClipboardUtils::setImageToClipboard(QApplication::clipboard(), clipImg);

    bool widthEnabledWithBase64 = false;
    QTimer::singleShot(0, &win, [&]() {
      auto *dlg = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dlg != nullptr);
      QCOMPARE(dlg->getImage().size(), QSize(12, 8));
      dlg->setInsertAsBase64(true);
      auto *wEdit = dlg->findChild<QLineEdit *>(QStringLiteral("imageWidthEdit"));
      auto *hEdit = dlg->findChild<QLineEdit *>(QStringLiteral("imageHeightEdit"));
      QVERIFY(wEdit != nullptr && hEdit != nullptr);
      widthEnabledWithBase64 = wEdit->isEnabled() && hEdit->isEnabled();
      wEdit->setText(QStringLiteral("24"));
      hEdit->setText(QStringLiteral("16"));
      dlg->accept();
    });
    imageAct->trigger();
    QVERIFY(widthEnabledWithBase64);
    const QString html = editor->toHtml();
    QVERIFY(html.contains(QStringLiteral("data:image/png;base64,")));
    QVERIFY(html.contains(QStringLiteral("width=\"24\"")));
    QVERIFY(html.contains(QStringLiteral("height=\"16\"")));
  }
}

void TestRichTextViewWindow::testMimePasteImagesUrlsAttachmentsAndGeneralHtmlPreservation() {
  TestEnv env;
  QVERIFY(env.init());

  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("paste.vhtml"))
               .isEmpty());
  Buffer2 buf =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("paste.vhtml")});
  QVERIFY(buf.isValid());

  RichTextViewWindow win(env.services, buf);
  win.resize(800, 600);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);

  // Prepare test files on disk.
  const QString img1Path = env.tempDir.filePath(QStringLiteral("img1.png"));
  const QString img2Path = env.tempDir.filePath(QStringLiteral("img2.png"));
  QImage im(10, 10, QImage::Format_ARGB32);
  im.fill(Qt::red);
  QVERIFY(im.save(img1Path, "PNG"));
  im.fill(Qt::blue);
  QVERIFY(im.save(img2Path, "PNG"));

  const QString txtPath = env.tempDir.filePath(QStringLiteral("note.txt"));
  {
    QFile f(txtPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("file-body-content");
  }

  // 1. General HTML with surrounding text + image pixels MUST NOT be hijacked (handled == false).
  {
    QMimeData mime;
    mime.setHtml(QStringLiteral("<p>before<img src=\"x.png\">after</p>"));
    mime.setImageData(im);
    mime.setText(QStringLiteral("https://example.com"));
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(!handled);
  }

  // 2. Formatted hyperlink HTML whose plain text is a URL MUST pass through (handled == false).
  {
    QMimeData mime;
    mime.setHtml(QStringLiteral("<a href=\"https://example.com\"><b>BoldLink</b></a>"));
    mime.setText(QStringLiteral("https://example.com"));
    mime.setUrls({QUrl(QStringLiteral("https://example.com"))});
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(!handled);
  }

  // 3. Raw QImage paste opens ImageInsertDialog and imports asset.
  {
    editor->setHtml(QStringLiteral("<p></p>"));
    QMimeData mime;
    mime.setImageData(im);
    QTimer::singleShot(0, &win, [&]() {
      auto *dlg = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dlg != nullptr);
      dlg->setInsertAsBase64(false);
      dlg->accept();
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    QVERIFY(editor->toHtml().contains(QStringLiteral("<img")));
    QVERIFY(!editor->toHtml().contains(QStringLiteral("data:image/")));
  }

  // 3b. Clipboard QImage paste into a note inside a subfolder of a bundled notebook:
  //     Buffer2::insertAssetRaw() returns a notebook-root-relative path ("sub/vx_assets/..."),
  //     which assetUrlForBuffer() must convert to note-relative ("vx_assets/...") so the
  //     resource loader resolves and renders the image instead of a 24x24 placeholder square.
  {
    QVERIFY(
        !env.notebookSvc->createFolder(env.notebookId, QString(), QStringLiteral("sub")).isEmpty());
    QVERIFY(!env.notebookSvc
                 ->createFile(env.notebookId, QStringLiteral("sub"), QStringLiteral("nested.vhtml"))
                 .isEmpty());
    Buffer2 subBuf = env.bufferSvc->openBuffer(
        NodeIdentifier{env.notebookId, QStringLiteral("sub/nested.vhtml")});
    QVERIFY(subBuf.isValid());
    RichTextViewWindow subWin(env.services, subBuf);
    subWin.resize(800, 600);
    auto *subEditor = subWin.findChild<RichTextEditor *>();
    QVERIFY(subEditor != nullptr);

    QImage clipImg(16, 12, QImage::Format_ARGB32);
    clipImg.fill(Qt::darkGreen);
    QMimeData mime;
    mime.setImageData(clipImg);
    QTimer::singleShot(0, &subWin, [&]() {
      auto *dlg = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
      QVERIFY(dlg != nullptr);
      dlg->setInsertAsBase64(false);
      dlg->accept();
    });
    bool handled = false;
    emit subEditor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);

    const QString html = subEditor->toHtml();
    const QRegularExpression srcRe(QStringLiteral("<img[^>]*src=\"([^\"]+)\""));
    const auto m = srcRe.match(html);
    QVERIFY2(m.hasMatch(), qPrintable(html));
    const QString src = m.captured(1);
    QVERIFY2(!src.startsWith(QStringLiteral("sub/")), qPrintable(src));
    QVERIFY2(src.startsWith(QStringLiteral("vx_assets/")), qPrintable(src));
    const QVariant loaded =
        subEditor->document()->resource(QTextDocument::ImageResource, QUrl(src));
    QVERIFY2(loaded.isValid(),
             qPrintable(QStringLiteral("Failed to load image resource: %1").arg(src)));
    QCOMPARE(qvariant_cast<QImage>(loaded).size(), QSize(16, 12));
  }

  // 4. Single local text file URL: Attach And Insert Link, then cancel LinkInsertDialog ->
  //    attachment must be rolled back.
  {
    const QString attDir = buf.getAttachmentsFolder();
    const int beforeCount = attDir.isEmpty() ? 0 : QDir(attDir).entryList(QDir::Files).size();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(txtPath)});
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Attach And Insert Link"));
      QTimer::singleShot(0, &win, [&]() {
        auto *linkDlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
        QVERIFY(linkDlg != nullptr);
        linkDlg->reject();
      });
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    const int afterCount = buf.getAttachmentsFolder().isEmpty()
                               ? 0
                               : QDir(buf.getAttachmentsFolder()).entryList(QDir::Files).size();
    QCOMPARE(afterCount, beforeCount);
  }

  // 5. Single local text file URL: Insert File Content.
  {
    editor->setHtml(QStringLiteral("<p></p>"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(txtPath)});
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Insert File Content"));
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    QVERIFY(editor->document()->toPlainText().contains(QStringLiteral("file-body-content")));
  }

  // 6. Pasting a URL as a link while cursor is inside an existing link inserts without
  //    overwriting the surrounding link's href.
  {
    editor->setHtml(QStringLiteral("<p><a href=\"https://orig.example\">OriginalLink</a></p>"));
    QTextCursor c(editor->document());
    c.setPosition(4); // Inside "OriginalLink"
    editor->getTextEdit()->setTextCursor(c);

    QMimeData mime;
    mime.setText(QStringLiteral("https://pasted.example"));
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Insert As Link"));
      QTimer::singleShot(0, &win, [&]() {
        auto *linkDlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
        QVERIFY(linkDlg != nullptr);
        linkDlg->accept();
      });
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    const QString html = editor->toHtml();
    QVERIFY(html.contains(QStringLiteral("https://orig.example")));
    QVERIFY(html.contains(QStringLiteral("https://pasted.example")));
  }

  // 7. Multiple image URLs batch paste as Base64.
  {
    editor->setHtml(QStringLiteral("<p></p>"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(img1Path), QUrl::fromLocalFile(img2Path)});
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Insert as Base64"));
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    QCOMPARE(editor->toHtml().count(QStringLiteral("data:image/png;base64,")), 2);
  }
}

void TestRichTextViewWindow::testDragAndDropExternalInternalAndReadOnly() {
  TestEnv env;
  QVERIFY(env.init());

  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("drop.vhtml"))
               .isEmpty());
  Buffer2 buf =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("drop.vhtml")});
  QVERIFY(buf.isValid());

  RichTextViewWindow win(env.services, buf);
  win.resize(800, 600);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  QWidget *vp = editor->getTextEdit()->viewport();
  const QPoint center = vp->rect().center();

  const QString imgPath = env.tempDir.filePath(QStringLiteral("dropped.png"));
  QImage im(8, 8, QImage::Format_ARGB32);
  im.fill(Qt::yellow);
  QVERIFY(im.save(imgPath, "PNG"));

  // 1. External image file DragEnter accepted with CopyAction.
  {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(imgPath)});
    QDragEnterEvent enter(center, Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton,
                          Qt::NoModifier);
    QApplication::sendEvent(vp, &enter);
    QVERIFY(enter.isAccepted());
    QCOMPARE(enter.dropAction(), Qt::CopyAction);
  }

  // 2. External image file Drop opens SelectDialog -> Insert as Base64 -> inserts image.
  {
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(imgPath)});
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Insert as Base64"));
      QTimer::singleShot(0, &win, [&]() {
        auto *imgDlg = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
        QVERIFY(imgDlg != nullptr);
        // Wait briefly for the debounced imageSourceRequested timer to populate preview.
        QTRY_VERIFY_WITH_TIMEOUT(!imgDlg->getImage().isNull(), 3000);
        imgDlg->accept();
      });
    });
    QDropEvent drop(center, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &drop);
    QVERIFY(drop.isAccepted());
    QVERIFY(editor->toHtml().contains(QStringLiteral("data:image/png;base64,")));
  }

  // 3. Read-only editor rejects external image drop.
  {
    editor->setReadOnly(true);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(imgPath)});
    QDragEnterEvent enter(center, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &enter);
    QVERIFY(!enter.isAccepted());
    editor->setReadOnly(false);
  }

  // 4. General HTML drop (whose plain text looks like a URL) passes through without triggering
  //    SelectDialog.
  {
    QMimeData htmlMime;
    htmlMime.setHtml(QStringLiteral("<p><b>kept</b></p>"));
    htmlMime.setText(QStringLiteral("https://should-not-hijack.example"));
    QDragEnterEvent htmlEnter(center, Qt::CopyAction, &htmlMime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(vp, &htmlEnter);
    QVERIFY(QApplication::activeModalWidget() == nullptr);
  }
}

void TestRichTextViewWindow::testViewDestructionDuringModalLinkAndImageDialogs() {
  TestEnv env;
  QVERIFY(env.init());

  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("destroy.vhtml"))
               .isEmpty());
  Buffer2 buf =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("destroy.vhtml")});
  QVERIFY(buf.isValid());

  // Destroy view while LinkInsertDialog is open: must not crash or double-delete.
  {
    auto *win = new RichTextViewWindow(env.services, buf);
    QPointer<RichTextViewWindow> guard(win);
    QAction *linkAct = nullptr;
    for (QAction *a : win->findChildren<QAction *>()) {
      if (a->text().contains(QStringLiteral("Link")) && a->isCheckable()) {
        linkAct = a;
        break;
      }
    }
    QVERIFY(linkAct != nullptr);
    QTimer::singleShot(0, [win]() { delete win; });
    linkAct->trigger();
    QVERIFY(guard.isNull());
  }

  // Destroy view while ImageInsertDialog is open: must not crash or double-delete.
  {
    auto *win = new RichTextViewWindow(env.services, buf);
    QPointer<RichTextViewWindow> guard(win);
    QAction *imageAct = nullptr;
    for (QAction *a : win->findChildren<QAction *>()) {
      if (a->text().contains(QStringLiteral("Image")) && !a->isCheckable()) {
        imageAct = a;
        break;
      }
    }
    QVERIFY(imageAct != nullptr);
    QTimer::singleShot(0, [win]() { delete win; });
    imageAct->trigger();
    QVERIFY(guard.isNull());
  }
}

void TestRichTextViewWindow::testWideImagePreviewParityLinkThemeOwnershipAndHookInvalidation() {
  TestEnv env;
  QVERIFY(env.init());

  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("wide.vhtml"))
               .isEmpty());
  Buffer2 buf =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("wide.vhtml")});
  QVERIFY(buf.isValid());

  RichTextViewWindow win(env.services, buf);
  win.resize(800, 600);
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);

  // 1. Narrow wide image (> 8192px wide, <= 16384px, small file) must preview and insert cleanly
  //    in interactive RichText mode (matching quiet batch policy).
  const QString widePath = env.tempDir.filePath(QStringLiteral("wide_9000x10.png"));
  {
    QImage wideImg(9000, 10, QImage::Format_ARGB32);
    wideImg.fill(Qt::darkCyan);
    QVERIFY(wideImg.save(widePath, "PNG"));
  }
  {
    editor->setHtml(QStringLiteral("<p></p>"));
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(widePath)});
    bool previewLoaded = false;
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Insert As Image"));
      QTimer::singleShot(0, &win, [&]() {
        auto *imgDlg = qobject_cast<ImageInsertDialog *>(QApplication::activeModalWidget());
        QVERIFY(imgDlg != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(!imgDlg->getImage().isNull(), 3000);
        previewLoaded = (imgDlg->getImage().width() == 9000);
        imgDlg->accept();
      });
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    QVERIFY(previewLoaded);
    QVERIFY(editor->toHtml().contains(QStringLiteral("<img")));
  }

  // 2. Link inserted via MIME path must NOT bake theme foreground color into exported HTML
  //    (theme-owned color properties must be preserved so it stays portable across themes).
  {
    editor->setHtml(QStringLiteral("<p>hello </p>"));
    QTextCursor c(editor->document());
    c.movePosition(QTextCursor::End);
    editor->getTextEdit()->setTextCursor(c);

    QMimeData mime;
    mime.setText(QStringLiteral("https://portable.example"));
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Insert As Link"));
      QTimer::singleShot(0, &win, [&]() {
        auto *linkDlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
        QVERIFY(linkDlg != nullptr);
        linkDlg->accept();
      });
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    const QString exported = editor->toHtml();
    QVERIFY(exported.contains(QStringLiteral("https://portable.example")));
    // Inspect the entire <a ...>...</a> subtree: neither the anchor nor any child <span> may
    // bake theme foreground/background colors into exported HTML.
    const int aIdx = exported.indexOf(QStringLiteral("<a "));
    QVERIFY(aIdx >= 0);
    const int aClose = exported.indexOf(QStringLiteral("</a>"), aIdx);
    QVERIFY(aClose > aIdx);
    const QString anchorSubtree = exported.mid(aIdx, aClose - aIdx + 4);
    QVERIFY2(!anchorSubtree.contains(QStringLiteral("color:")), qPrintable(anchorSubtree));
    QVERIFY2(!anchorSubtree.contains(QStringLiteral("background-color:")),
             qPrintable(anchorSubtree));
  }

  // 3. Batch attachment hook that retargets/invalidates the view mid-batch must stop cleanly
  //    and roll back already-created uncommitted attachments when identity still matches, or
  //    refuse rollback when retargeted.
  {
    const QString a1 = env.tempDir.filePath(QStringLiteral("b1.txt"));
    const QString a2 = env.tempDir.filePath(QStringLiteral("b2.txt"));
    for (const QString &p : {a1, a2}) {
      QFile f(p);
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("data");
    }
    const int beforeCount = buf.getAttachmentsFolder().isEmpty()
                                ? 0
                                : QDir(buf.getAttachmentsFolder()).entryList(QDir::Files).size();
    QVERIFY(buf.setContentRaw(win.getLatestContent().toUtf8()));
    QVERIFY(buf.save());
    editor->setModified(false);
    int hookCalls = 0;
    const int hookId = env.hookMgr->addAction<AttachmentAddEvent>(
        HookNames::AttachmentAfterAdd, [&](HookContext &, const AttachmentAddEvent &) {
          ++hookCalls;
          if (hookCalls == 1) {
            // Invalidate operation epoch (e.g. buffer reload) while buffer identity still matches
            // so rollbackAttachmentIfCurrent cleans up the uncommitted attachment.
            win.reload();
          }
        });
    const auto removeHook = qScopeGuard([&]() { env.hookMgr->removeAction(hookId); });

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(a1), QUrl::fromLocalFile(a2)});
    QTimer::singleShot(0, &win, [&]() {
      auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
      chooseSelectDialogItem(selDlg, QStringLiteral("Attach And Insert Link"));
    });
    bool handled = false;
    emit editor->insertFromMimeDataRequested(&mime, &handled);
    QVERIFY(handled);
    QCOMPARE(hookCalls, 1); // Second attachment never attempted after invalidation.
    const int afterCount = buf.getAttachmentsFolder().isEmpty()
                               ? 0
                               : QDir(buf.getAttachmentsFolder()).entryList(QDir::Files).size();
    QCOMPARE(afterCount, beforeCount); // First uncommitted attachment rolled back.
  }
}

void TestRichTextViewWindow::testPasteAsPlainText() {
  TestEnv env;
  QVERIFY(env.init());

  const QString path = QStringLiteral("plain_paste.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<p><i>dest </i></p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(900, 420);
  win.show();
  win.activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  auto *edit = editor->getTextEdit();
  QVERIFY(edit != nullptr);
  edit->setFocus();
  QTRY_VERIFY(edit->hasFocus());

  auto buildMenu = [&]() -> std::unique_ptr<QMenu> {
    QContextMenuEvent ev(QContextMenuEvent::Mouse, QPoint(10, 10),
                         edit->viewport()->mapToGlobal(QPoint(10, 10)));
    bool handled = false;
    QScopedPointer<QMenu> menu;
    emit edit->contextMenuEventRequested(&ev, &handled, &menu);
    return std::unique_ptr<QMenu>(menu.take());
  };

  auto setRichClipboard = [](const QString &p_html, const QString &p_text) {
    auto *mime = new QMimeData();
    mime->setHtml(p_html);
    mime->setText(p_text);
    QApplication::clipboard()->setMimeData(mime);
  };

  // 1. Context menu places Paste as Plain Text directly below Paste, enabled with rich HTML+text,
  //    disabled with image-only clipboard, and omitted in read-only mode.
  setRichClipboard(QStringLiteral("<span style=\"color:#ff0000;background:#ffff00;"
                                  "font-weight:bold;\">Styled</span>"),
                   QStringLiteral("Styled"));
  {
    auto menu = buildMenu();
    QVERIFY(menu != nullptr);
    const auto acts = menu->actions();
    int pasteIdx = -1;
    int plainIdx = -1;
    for (int i = 0; i < acts.size(); ++i) {
      if (acts[i]->objectName() == QLatin1String("edit-paste")) {
        pasteIdx = i;
      } else if (acts[i]->objectName() == QLatin1String("edit-paste-plain-text")) {
        plainIdx = i;
      }
    }
    QVERIFY(pasteIdx >= 0);
    QCOMPARE(plainIdx, pasteIdx + 1);
    QVERIFY(acts[plainIdx]->isEnabled());

    // Trigger Paste as Plain Text at the end of italic "dest ":
    // strips source red/yellow/bold and inherits destination italic.
    QTextCursor cur(editor->document());
    cur.movePosition(QTextCursor::End);
    edit->setTextCursor(cur);
    acts[plainIdx]->trigger();
    QCoreApplication::processEvents();

    QCOMPARE(editor->document()->toPlainText(), QStringLiteral("dest Styled"));
    QTextCursor check(editor->document());
    check.setPosition(7); // inside "Styled"
    const QTextCharFormat cf = check.charFormat();
    QVERIFY(cf.fontItalic());
    QVERIFY(cf.fontWeight() < QFont::Bold);
    QVERIFY(cf.foreground().color() != QColor(0xff, 0x00, 0x00));
    QVERIFY(cf.background().color() != QColor(0xff, 0xff, 0x00));
  }

  // 2. Typing a prefix then pasting without selection keeps an independent undo step.
  {
    QTextCursor cur(editor->document());
    cur.movePosition(QTextCursor::End);
    edit->setTextCursor(cur);
    QTest::keyClicks(edit, QStringLiteral(" pre"));
    QCOMPARE(editor->document()->toPlainText(), QStringLiteral("dest Styled pre"));

    QTest::keyClick(edit, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QCOMPARE(editor->document()->toPlainText(), QStringLiteral("dest Styled preStyled"));

    edit->undo();
    QCOMPARE(editor->document()->toPlainText(), QStringLiteral("dest Styled pre"));
  }

  // 3. Replaces active selection and bypasses URL/resource import (no anchor created).
  {
    const QString urlText = QStringLiteral("https://example.com/plain");
    setRichClipboard(QStringLiteral("<a href=\"https://example.com/plain\">link</a>"), urlText);
    QTextCursor sel(editor->document());
    sel.setPosition(5);
    sel.setPosition(11, QTextCursor::KeepAnchor); // selects "Styled"
    edit->setTextCursor(sel);
    QTest::keyClick(edit, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QCOMPARE(editor->document()->toPlainText(),
             QStringLiteral("dest https://example.com/plain pre"));
    QTextCursor check(editor->document());
    check.setPosition(10); // inside pasted URL
    QVERIFY(!check.charFormat().isAnchor());
  }

  // 4. Image-only clipboard disables the menu action and Ctrl+Shift+V leaves selection untouched.
  {
    QImage img(4, 4, QImage::Format_ARGB32);
    img.fill(Qt::blue);
    auto *mime = new QMimeData();
    mime->setImageData(img);
    QApplication::clipboard()->setMimeData(mime);

    auto menu = buildMenu();
    QVERIFY(menu != nullptr);
    auto *plainAct = menu->findChild<QAction *>(QStringLiteral("edit-paste-plain-text"));
    QVERIFY(plainAct != nullptr);
    QVERIFY(!plainAct->isEnabled());

    const QString before = editor->document()->toPlainText();
    QTextCursor sel(editor->document());
    sel.setPosition(0);
    sel.setPosition(4, QTextCursor::KeepAnchor);
    edit->setTextCursor(sel);
    QTest::keyClick(edit, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QCOMPARE(editor->document()->toPlainText(), before);
    QCOMPARE(edit->textCursor().selectedText(), QStringLiteral("dest"));
  }

  // 5. Stale context menu after reload() refuses to paste into the reloaded buffer.
  {
    setRichClipboard(QStringLiteral("<b>stale</b>"), QStringLiteral("stale"));
    QVERIFY(win.save());
    auto menu = buildMenu();
    QVERIFY(menu != nullptr);
    auto *plainAct = menu->findChild<QAction *>(QStringLiteral("edit-paste-plain-text"));
    QVERIFY(plainAct != nullptr && plainAct->isEnabled());
    win.reload();
    QCoreApplication::processEvents();
    const QString reloaded = editor->document()->toPlainText();
    plainAct->trigger();
    QCoreApplication::processEvents();
    QCOMPARE(editor->document()->toPlainText(), reloaded);
  }

  // 6. Read-only mode omits Paste as Plain Text from context menu and ignores Ctrl+Shift+V.
  {
    editor->setReadOnly(true);
    QCoreApplication::processEvents();
    auto menu = buildMenu();
    QVERIFY(menu != nullptr);
    QVERIFY(menu->findChild<QAction *>(QStringLiteral("edit-paste-plain-text")) == nullptr);
    const QString before = editor->document()->toPlainText();
    QTest::keyClick(edit, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QCOMPARE(editor->document()->toPlainText(), before);
  }
}

void TestRichTextViewWindow::testToolBarCodeBlockDisablesCustomStyling() {
  TestEnv env;
  QVERIFY(env.init());
  const QString path = QStringLiteral("code_style.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.setContentRaw(QByteArray("<p>normal</p><pre class=\"language-cpp\">code</pre>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(1200, 480);
  win.show();
  win.activateWindow();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  auto *toolbar = win.findChild<QToolBar *>();
  QVERIFY(editor && toolbar);
  auto *edit = editor->getTextEdit();

  auto findActionByIcon = [toolbar](const QString &p_iconName) -> QAction * {
    for (QAction *act : toolbar->actions()) {
      if (act->property("iconName").toString() == p_iconName) {
        return act;
      }
    }
    return nullptr;
  };

  QAction *fontsAct = findActionByIcon(QStringLiteral("textbox_editor.svg"));
  QAction *boldAct = findActionByIcon(QStringLiteral("type_bold_editor.svg"));
  QAction *italicAct = findActionByIcon(QStringLiteral("type_italic_editor.svg"));
  QAction *underlineAct = findActionByIcon(QStringLiteral("type_underline_editor.svg"));
  QAction *strikeAct = findActionByIcon(QStringLiteral("type_strikethrough_editor.svg"));
  QAction *markAct = findActionByIcon(QStringLiteral("type_mark_format_editor.svg"));
  QAction *textColorAct = findActionByIcon(QStringLiteral("text_color_editor.svg"));
  QAction *bgColorAct = findActionByIcon(QStringLiteral("fill_color_editor.svg"));
  QAction *inlineCodeAct = findActionByIcon(QStringLiteral("type_code_editor.svg"));
  QAction *headingAct = findActionByIcon(QStringLiteral("type_heading_editor.svg"));
  QAction *codeBlockAct = findActionByIcon(QStringLiteral("type_code_block_editor.svg"));
  QAction *clearAct = findActionByIcon(QStringLiteral("type_clear_formatting_editor.svg"));
  QVERIFY(fontsAct && boldAct && italicAct && underlineAct && strikeAct && markAct &&
          textColorAct && bgColorAct && inlineCodeAct && headingAct && codeBlockAct && clearAct);

  // Caret in normal paragraph: inline styling actions are enabled.
  edit->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(0)));
  QCoreApplication::processEvents();
  QVERIFY(fontsAct->isEnabled());
  QVERIFY(boldAct->isEnabled());
  QVERIFY(italicAct->isEnabled());
  QVERIFY(underlineAct->isEnabled());
  QVERIFY(strikeAct->isEnabled());
  QVERIFY(markAct->isEnabled());
  QVERIFY(textColorAct->isEnabled());
  QVERIFY(bgColorAct->isEnabled());
  QVERIFY(inlineCodeAct->isEnabled());
  QVERIFY(headingAct->isEnabled());
  QVERIFY(codeBlockAct->isEnabled());
  QVERIFY(clearAct->isEnabled());

  // Caret moves into code block: inline styling & heading actions are disabled;
  // Code Block and Clear Format remain enabled.
  edit->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(1)));
  QCoreApplication::processEvents();
  QVERIFY(!fontsAct->isEnabled());
  QVERIFY(!boldAct->isEnabled());
  QVERIFY(!italicAct->isEnabled());
  QVERIFY(!underlineAct->isEnabled());
  QVERIFY(!strikeAct->isEnabled());
  QVERIFY(!markAct->isEnabled());
  QVERIFY(!textColorAct->isEnabled());
  QVERIFY(!bgColorAct->isEnabled());
  QVERIFY(!inlineCodeAct->isEnabled());
  QVERIFY(!headingAct->isEnabled());
  QVERIFY(codeBlockAct->isEnabled());
  QVERIFY(codeBlockAct->isChecked());
  QVERIFY(clearAct->isEnabled());

  // Accepting an already-open Fonts dialog after cursor moves into a code block is a no-op.
  edit->setTextCursor(QTextCursor(editor->document()->findBlockByNumber(0)));
  QCoreApplication::processEvents();
  auto *fontsBtn = qobject_cast<QToolButton *>(toolbar->widgetForAction(fontsAct));
  QVERIFY(fontsBtn);
  QTest::mouseClick(fontsBtn, Qt::LeftButton);
  auto *dialog = qobject_cast<QFontDialog *>(QApplication::activeModalWidget());
  QVERIFY(dialog && dialog->isVisible());
  QTextCursor codeSel(editor->document()->findBlockByNumber(1));
  codeSel.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
  edit->setTextCursor(codeSel);
  QFont chosenFont = dialog->currentFont();
  chosenFont.setUnderline(true);
  chosenFont.setPointSize(24);
  dialog->setCurrentFont(chosenFont);
  dialog->accept();
  QCoreApplication::processEvents();
  QTextCursor probe(editor->document());
  probe.setPosition(editor->document()->findBlockByNumber(1).position() + 2);
  QVERIFY(!probe.charFormat().fontUnderline());

  // Mixed selection (normal + code) via Fonts dialog styles only the normal paragraph.
  QTextCursor mixed(editor->document());
  mixed.setPosition(editor->document()->findBlockByNumber(1).position() + 4);
  mixed.setPosition(0, QTextCursor::KeepAnchor);
  edit->setTextCursor(mixed);
  QCoreApplication::processEvents();
  QVERIFY(fontsAct->isEnabled());
  QTest::mouseClick(fontsBtn, Qt::LeftButton);
  dialog = qobject_cast<QFontDialog *>(QApplication::activeModalWidget());
  QVERIFY(dialog && dialog->isVisible());
  chosenFont = dialog->currentFont();
  chosenFont.setUnderline(true);
  dialog->setCurrentFont(chosenFont);
  dialog->accept();
  QCoreApplication::processEvents();
  probe.setPosition(2);
  QVERIFY(probe.charFormat().fontUnderline());
  probe.setPosition(editor->document()->findBlockByNumber(1).position() + 2);
  QVERIFY(!probe.charFormat().fontUnderline());
}

void TestRichTextViewWindow::testToolBarThemeSwitchRecoversStaleButtonSizeHints() {
  const QString origStyleSheet = qApp->styleSheet();
  const auto restoreStyleSheet = qScopeGuard([&origStyleSheet]() {
    qApp->setStyleSheet(origStyleSheet);
    QCoreApplication::processEvents();
  });

  TestEnv env;
  QVERIFY(env.init());

  // Mirror MainWindow2::onThemeChanged() applying the active theme QSS before
  // ViewWindow2::handleThemeChanged() runs.
  env.themeSvc->switchTheme(QStringLiteral("native"));
  qApp->setStyleSheet(env.themeSvc->fetchQtStyleSheet());
  QCoreApplication::processEvents();
  QObject::connect(env.themeSvc, &ThemeService::themeChanged, env.themeSvc, [&env]() {
    const QString qss = env.themeSvc->fetchQtStyleSheet();
    if (!qss.isEmpty()) {
      qApp->setStyleSheet(qss);
    }
  });

  const QString notePath = QStringLiteral("theme_toolbar.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), notePath).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, notePath});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("<p>hello</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(1400, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *toolBar = win.findChild<QToolBar *>();
  QVERIFY(toolBar != nullptr);

  // Add an action without an "iconName" property so refreshActionIcons() does
  // not touch its QAction, allowing us to prove that refreshToolBarGeometry()
  // itself clears a stale cached QToolButton::sizeHint().
  QPixmap probePixmap(24, 24);
  probePixmap.fill(Qt::black);
  auto *probeAct = new QAction(QIcon(probePixmap), QStringLiteral("Probe"), toolBar);
  toolBar->insertAction(toolBar->actions().value(0), probeAct);
  QCoreApplication::processEvents();
  auto *probeBtn = qobject_cast<QToolButton *>(toolBar->widgetForAction(probeAct));
  QVERIFY(probeBtn != nullptr);
  QVERIFY(probeBtn->sizeHint().isValid());

  // Switch from native -> aurora-light and drain the deferred repolish pass.
  env.themeSvc->switchTheme(QStringLiteral("aurora-light"));
  QCoreApplication::processEvents();
  QTest::qWait(20);
  QCoreApplication::processEvents();

  // Every visible action-backed button (excluding the narrow overflow extension)
  // must reflect Aurora Light's QSS box metrics rather than stale native sizeHints.
  int checkedVisibleButtons = 0;
  for (QAction *act : toolBar->actions()) {
    if (!act || act->isSeparator() || !act->isVisible()) {
      continue;
    }
    auto *btn = qobject_cast<QToolButton *>(toolBar->widgetForAction(act));
    if (!btn || !btn->isVisible()) {
      continue;
    }
    ++checkedVisibleButtons;
    QVERIFY2(btn->sizeHint().width() >= 28 && btn->sizeHint().height() >= 28,
             qPrintable(QStringLiteral("Stale sizeHint on '%1': %2x%3")
                            .arg(act->text())
                            .arg(btn->sizeHint().width())
                            .arg(btn->sizeHint().height())));
    QCOMPARE(btn->size(), btn->sizeHint());
  }
  QVERIFY(checkedVisibleButtons >= 20);

  // Explicitly simulate a stale cached QToolButton::sizeHint() (unpolish/polish
  // without StyleChange after a dynamic property change) on the probe button
  // whose action is untouched by refreshActionIcons(), then verify
  // ViewWindowToolBarHelper2::refreshToolBarIcons() recovers it.
  qApp->setStyleSheet(
      QStringLiteral("QToolButton[StaleProbe=\"true\"] { border: 1px solid #000000; "
                     "margin: 4px; padding: 10px; }"));
  QCoreApplication::processEvents();
  const QSize unstyledSize = probeBtn->sizeHint();
  QVERIFY(unstyledSize.isValid());

  probeBtn->setProperty("StaleProbe", true);
  probeBtn->style()->unpolish(probeBtn);
  probeBtn->style()->polish(probeBtn);
  QCoreApplication::processEvents();
  // Confirm Qt leaves d->sizeHint stale across unpolish/polish alone.
  QCOMPARE(probeBtn->sizeHint(), unstyledSize);

  ViewWindowToolBarHelper2::refreshToolBarIcons(toolBar, env.services);
  QCoreApplication::processEvents();
  QTest::qWait(20);
  QCoreApplication::processEvents();
  QVERIFY2(probeBtn->sizeHint().width() >= unstyledSize.width() + 10 &&
               probeBtn->sizeHint().height() >= unstyledSize.height() + 10,
           qPrintable(QStringLiteral("Probe sizeHint did not recover from %1x%2: got %3x%4")
                          .arg(unstyledSize.width())
                          .arg(unstyledSize.height())
                          .arg(probeBtn->sizeHint().width())
                          .arg(probeBtn->sizeHint().height())));
  QVERIFY(probeBtn->isVisible());
  QTRY_COMPARE(probeBtn->size(), probeBtn->sizeHint());
}

void TestRichTextViewWindow::
    testInsertLinkHeadingSearchIncludesListItemHeadingAndMatchesNavigation() {
  TestEnv env;
  QVERIFY(env.init());

  const QString path = QStringLiteral("list_headings.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("<ul><li>Topic</li></ul><h2>Topic</h2><p>Body</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(900, 500);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  auto *doc = edit->document();

  // Promote the list item (block 0) to H2; Qt's toHtml() drops headingLevel on <li>,
  // but the live document outline and navigateToAnchor() include it as "topic" and the
  // ordinary heading (block 1) as "topic-1".
  QTextCursor listCur(doc->findBlockByNumber(0));
  edit->setTextCursor(listCur);
  editor->setHeadingLevel(2);
  QCOMPARE(doc->findBlockByNumber(0).blockFormat().headingLevel(), 2);
  QCOMPARE(doc->findBlockByNumber(1).blockFormat().headingLevel(), 2);

  // Move cursor to the body paragraph (block 2) before opening Insert Link.
  QTextCursor bodyCur(doc->findBlockByNumber(2));
  bodyCur.movePosition(QTextCursor::EndOfBlock);
  edit->setTextCursor(bodyCur);

  QAction *linkAct = nullptr;
  for (QToolBar *tb : win.findChildren<QToolBar *>()) {
    for (QAction *act : tb->actions()) {
      if (act->objectName() == QLatin1String("richTextLinkAction") ||
          act->text().contains(QStringLiteral("Link"))) {
        linkAct = act;
        break;
      }
    }
    if (linkAct) {
      break;
    }
  }
  QVERIFY(linkAct);

  int observedCandidateCount = 0;
  QString observedUrl;
  int observedExplicitCount = 0;
  QString observedExplicitUrl;
  QTimer::singleShot(30, &win, [&]() {
    auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
    if (!dlg) {
      return;
    }
    const auto rejectIfStillOpen = qScopeGuard([dlg]() {
      if (dlg->isVisible()) {
        dlg->reject();
      }
    });
    auto *urlInput = dlg->findChild<LocationInputWithBrowseButton *>();
    QVERIFY(urlInput);
    auto *lineEdit = urlInput->findChild<QLineEdit *>();
    QVERIFY(lineEdit);
    lineEdit->setFocus();

    // 1. Explicit file path targeting the same open .vhtml buffer must also use the live outline.
    lineEdit->setText(buf.resolvedPath() + QStringLiteral("#"));
    QTRY_VERIFY_WITH_TIMEOUT(dlg->findChild<QListWidget *>() &&
                                 dlg->findChild<QListWidget *>()->isVisible() &&
                                 dlg->findChild<QListWidget *>()->count() == 2,
                             3000);
    auto *list = dlg->findChild<QListWidget *>();
    observedExplicitCount = list->count();
    list->setCurrentRow(1);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QApplication::processEvents();
    observedExplicitUrl = dlg->getLinkUrl();

    // 2. Bare '#' targeting the current buffer.
    lineEdit->setText(QStringLiteral("#"));
    QTRY_VERIFY_WITH_TIMEOUT(dlg->findChild<QListWidget *>() &&
                                 dlg->findChild<QListWidget *>()->isVisible() &&
                                 dlg->findChild<QListWidget *>()->count() == 2,
                             3000);
    list = dlg->findChild<QListWidget *>();
    observedCandidateCount = list->count();
    // Select the second candidate (the ordinary H2 "Topic" -> #topic-1).
    list->setCurrentRow(1);
    QTest::keyClick(lineEdit, Qt::Key_Return);
    QApplication::processEvents();
    observedUrl = dlg->getLinkUrl();
    dlg->accept();
  });
  linkAct->trigger();

  QCOMPARE(observedExplicitCount, 2);
  QCOMPARE(observedExplicitUrl, QStringLiteral("list_headings.vhtml#topic-1"));
  QCOMPARE(observedCandidateCount, 2);
  QCOMPARE(observedUrl, QStringLiteral("#topic-1"));

  // Navigating either anchor form must land on block 1 (ordinary H2), not block 0 (list item).
  emit editor->linkActivated(observedExplicitUrl);
  QCOMPARE(edit->textCursor().blockNumber(), 1);
  emit editor->linkActivated(QStringLiteral("#topic"));
  QCOMPARE(edit->textCursor().blockNumber(), 0);
  emit editor->linkActivated(observedUrl);
  QCOMPARE(edit->textCursor().blockNumber(), 1);
}

void TestRichTextViewWindow::testInsertSelfHeadingLinkUsesStrippedHeadingTitle() {
  TestEnv env;
  QVERIFY(env.init());

  const QString path = QStringLiteral("self_heading.vhtml");
  QVERIFY(!env.notebookSvc->createFile(env.notebookId, QString(), path).isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, path});
  QVERIFY(buf.isValid());
  QVERIFY(buf.setContentRaw(QByteArray("<h1>1.2. Target Section</h1><p>Body</p>")));
  QVERIFY(buf.save());

  RichTextViewWindow win(env.services, buf);
  win.resize(800, 500);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));
  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor);
  auto *edit = editor->getTextEdit();
  QTextCursor cur(edit->document()->findBlockByNumber(1));
  cur.movePosition(QTextCursor::EndOfBlock);
  edit->setTextCursor(cur);

  QUrl selfHeadingUrl = QUrl::fromLocalFile(buf.resolvedPath());
  selfHeadingUrl.setFragment(QStringLiteral("target-section"), QUrl::DecodedMode);

  QMimeData mime;
  mime.setUrls({selfHeadingUrl});
  QString observedText;
  QString observedUrl;
  QTimer::singleShot(0, &win, [&]() {
    auto *selDlg = qobject_cast<SelectDialog *>(QApplication::activeModalWidget());
    chooseSelectDialogItem(selDlg, QStringLiteral("Insert As Relative Link"));
    QTimer::singleShot(0, &win, [&]() {
      auto *dlg = qobject_cast<LinkInsertDialog *>(QApplication::activeModalWidget());
      if (!dlg) {
        return;
      }
      const auto rejectIfStillOpen = qScopeGuard([dlg]() {
        if (dlg->isVisible()) {
          dlg->reject();
        }
      });
      observedText = dlg->getLinkText();
      observedUrl = dlg->getLinkUrl();
      dlg->accept();
    });
  });
  bool handled = false;
  emit editor->insertFromMimeDataRequested(&mime, &handled);
  QVERIFY(handled);
  QCOMPARE(observedText, QStringLiteral("Target Section"));
  QCOMPARE(observedUrl, QStringLiteral("#target-section"));
}

void TestRichTextViewWindow::testAlignedImageContextMenuAndCtrlClick() {
  TestEnv env;
  QVERIFY(env.init());

  const QString fileId =
      env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("img_align.vhtml"));
  QVERIFY(!fileId.isEmpty());
  Buffer2 buf =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("img_align.vhtml")});
  QVERIFY(buf.isValid());

  const QString imgFile = QDir(buf.getResourceBasePath()).filePath(QStringLiteral("sample.png"));
  QImage sample(40, 20, QImage::Format_ARGB32);
  sample.fill(Qt::blue);
  QVERIFY(sample.save(imgFile, "PNG"));

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  auto *edit = editor->getTextEdit();
  QVERIFY(edit != nullptr);

  editor->setHtml(QStringLiteral("<p><a href=\"https://example.org/\"><img src=\"sample.png\" "
                                 "width=\"60\" height=\"30\" /></a></p>"));
  QCoreApplication::processEvents();

  const QTextBlock blk = editor->document()->firstBlock();
  const QRectF br = editor->document()->documentLayout()->blockBoundingRect(blk);
  const QPoint imgPt(qRound(br.left() + 20), qRound(br.center().y()));

  // Context menu on linked image: top-level image actions (no submenu) above link actions.
  QScopedPointer<QMenu> menu;
  bool handled = false;
  QContextMenuEvent ctxEvent(QContextMenuEvent::Mouse, imgPt, edit->viewport()->mapToGlobal(imgPt));
  emit edit->contextMenuEventRequested(&ctxEvent, &handled, &menu);
  QVERIFY(handled && menu != nullptr);
  QVERIFY(menu->findChild<QMenu *>(QStringLiteral("vteRichTextImageMenu")) == nullptr);

  QStringList topNames;
  for (int i = 0; i < 7 && i < menu->actions().size(); ++i) {
    topNames.append(menu->actions()[i]->isSeparator() ? QStringLiteral("---")
                                                      : menu->actions()[i]->objectName());
  }
  QCOMPARE(topNames, (QStringList{QStringLiteral("ViewImage"), QStringLiteral("CopyImage"),
                                  QStringLiteral("CopyImageAddress"), QStringLiteral("ResizeImage"),
                                  QStringLiteral("ResetImageSize"), QStringLiteral("DeleteImage"),
                                  QStringLiteral("---")}));
  QVERIFY(menu->findChild<QAction *>(QStringLiteral("CopyLink")) != nullptr);

  // Copy Image Address resolves relative path to file:// URL.
  QApplication::clipboard()->clear();
  menu->findChild<QAction *>(QStringLiteral("CopyImageAddress"))->trigger();
  QCOMPARE(QFileInfo(QUrl(QApplication::clipboard()->text()).toLocalFile()).canonicalFilePath(),
           QFileInfo(imgFile).canonicalFilePath());

  // View Image opens ImageViewer overlay and Escape closes it.
  menu->findChild<QAction *>(QStringLiteral("ViewImage"))->trigger();
  QTRY_VERIFY(editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer")) != nullptr);
  QPointer<ImageViewer> overlay =
      editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer"));
  QVERIFY(overlay->isVisible());
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(overlay.isNull());

  // Ctrl+Click on the linked image (including bottom-right resize handle area) opens View Image.
  const QPoint cornerPt(qRound(br.left() + 58), qRound(br.bottom() - 2));
  QTest::mouseMove(edit->viewport(), cornerPt);
  QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::ControlModifier, cornerPt);
  QTRY_VERIFY(editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer")) != nullptr);
  overlay = editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer"));
  QVERIFY(overlay->isVisible());
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(overlay.isNull());

  // Resize Image uses shared ImageSizeDialog, applies one-axis resize and single-step undo.
  QTimer::singleShot(0, editor, [&]() {
    auto *dlg = editor->findChild<ImageSizeDialog *>();
    QVERIFY(dlg != nullptr);
    QCOMPARE(dlg->getImageWidth(), 60);
    QCOMPARE(dlg->getImageHeight(), 30);
    dlg->findChild<QLineEdit *>(QStringLiteral("imageSizeWidthEdit"))
        ->setText(QStringLiteral("100"));
    dlg->findChild<QLineEdit *>(QStringLiteral("imageSizeHeightEdit"))->clear();
    dlg->accept();
  });
  menu->findChild<QAction *>(QStringLiteral("ResizeImage"))->trigger();
  QCoreApplication::processEvents();
  edit->setTextCursor(QTextCursor(editor->document()->firstBlock()));
  QCOMPARE(editor->imageAtCursor().m_width, 100);
  QCOMPARE(editor->imageAtCursor().m_height, 0);
  edit->undo();
  QCOMPARE(editor->imageAtCursor().m_width, 60);
  QCOMPARE(editor->imageAtCursor().m_height, 30);

  // Read-only mode hides ResizeImage and DeleteImage while keeping View/Copy actions.
  editor->setReadOnly(true);
  QScopedPointer<QMenu> roMenu;
  handled = false;
  emit edit->contextMenuEventRequested(&ctxEvent, &handled, &roMenu);
  QVERIFY(handled && roMenu != nullptr);
  QVERIFY(roMenu->findChild<QAction *>(QStringLiteral("ViewImage")) != nullptr);
  QVERIFY(roMenu->findChild<QAction *>(QStringLiteral("CopyImage")) != nullptr);
  QVERIFY(roMenu->findChild<QAction *>(QStringLiteral("CopyImageAddress")) != nullptr);
  QVERIFY(roMenu->findChild<QAction *>(QStringLiteral("ResizeImage")) == nullptr);
  QVERIFY(roMenu->findChild<QAction *>(QStringLiteral("ResetImageSize")) == nullptr);
  QVERIFY(roMenu->findChild<QAction *>(QStringLiteral("DeleteImage")) == nullptr);
}

void TestRichTextViewWindow::testAnimatedGifPreviewInImageViewerOverlay() {
  TestEnv env;
  QVERIFY(env.init());

  const QString notePath =
      env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("gif_preview.vhtml"));
  QVERIFY(!notePath.isEmpty());
  Buffer2 buf = env.bufferSvc->openBuffer(
      NodeIdentifier{env.notebookId, QStringLiteral("gif_preview.vhtml")});
  QVERIFY(buf.isValid());

  const QByteArray animGif =
      QByteArray::fromHex("47494638396101000100800000ff00000000ff"
                          "21ff0b4e45545343415045322e300301000000"
                          "21f90404050000002c0000000001000100000202440100"
                          "21f90404050000002c00000000010001000002024c01003b");
  const QString gifFilePath = QDir(buf.getResourceBasePath()).filePath(QStringLiteral("anim.gif"));
  {
    QFile f(gifFilePath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(animGif), animGif.size());
    f.close();
  }

  RichTextViewWindow win(env.services, buf);
  win.resize(640, 480);
  win.show();
  QVERIFY(QTest::qWaitForWindowExposed(&win));

  auto *editor = win.findChild<RichTextEditor *>();
  QVERIFY(editor != nullptr);
  auto *edit = editor->getTextEdit();
  QVERIFY(edit != nullptr);

  const auto overlayPixel = [](ImageViewer *p_overlay) -> QColor {
    auto *canvas = p_overlay ? p_overlay->findChild<QGraphicsView *>() : nullptr;
    if (!canvas || !canvas->scene()) {
      return QColor();
    }
    for (auto *item : canvas->scene()->items()) {
      if (auto *pixmap = qgraphicsitem_cast<QGraphicsPixmapItem *>(item);
          pixmap && !pixmap->pixmap().isNull()) {
        return pixmap->pixmap().toImage().pixelColor(0, 0);
      }
    }
    return QColor();
  };

  // 1. Relative GIF file opened via context menu "View Image" animates through both frames.
  editor->setHtml(QStringLiteral("<p><img src=\"anim.gif\" width=\"40\" height=\"40\" /></p>"));
  QCoreApplication::processEvents();

  const QTextBlock blk = editor->document()->firstBlock();
  const QRectF br = editor->document()->documentLayout()->blockBoundingRect(blk);
  const QPoint imgPt(qRound(br.left() + 20), qRound(br.center().y()));

  QScopedPointer<QMenu> menu;
  bool handled = false;
  QContextMenuEvent ctxEvent(QContextMenuEvent::Mouse, imgPt, edit->viewport()->mapToGlobal(imgPt));
  emit edit->contextMenuEventRequested(&ctxEvent, &handled, &menu);
  QVERIFY(handled && menu != nullptr);
  QAction *viewAct = menu->findChild<QAction *>(QStringLiteral("ViewImage"));
  QVERIFY(viewAct != nullptr && viewAct->isEnabled());
  viewAct->trigger();

  QTRY_VERIFY(editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer")) != nullptr);
  QPointer<ImageViewer> overlay =
      editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer"));
  QVERIFY(overlay->isVisible());
  auto *movie = overlay->findChild<QMovie *>();
  QVERIFY(movie != nullptr);
  QCOMPARE(movie->state(), QMovie::Running);
  QTRY_COMPARE(overlayPixel(overlay), QColor(Qt::blue));
  QTRY_COMPARE(overlayPixel(overlay), QColor(Qt::red));
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(overlay.isNull());

  // 2. Fallback to decoded QImage when the underlying asset disappears after load.
  QVERIFY(QFile::remove(gifFilePath));
  QTest::mouseMove(edit->viewport(), imgPt);
  QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::ControlModifier, imgPt);
  QTRY_VERIFY(editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer")) != nullptr);
  overlay = editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer"));
  QVERIFY(overlay->isVisible());
  QVERIFY(overlay->findChild<QMovie *>() == nullptr);
  QCOMPARE(overlayPixel(overlay), QColor(Qt::red));
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(overlay.isNull());

  // 3. Stale context menu action from before buffer replacement must not preview another note's
  // asset.
  QVERIFY(win.save());
  const QString note2Path =
      env.notebookSvc->createFile(env.notebookId, QString(), QStringLiteral("other_note.vhtml"));
  QVERIFY(!note2Path.isEmpty());
  Buffer2 buf2 =
      env.bufferSvc->openBuffer(NodeIdentifier{env.notebookId, QStringLiteral("other_note.vhtml")});
  QVERIFY(buf2.isValid());
  QVERIFY(win.replaceBuffer(buf2, FileOpenSettings()));
  QCoreApplication::processEvents();
  viewAct->trigger();
  QCoreApplication::processEvents();
  QVERIFY(editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer")) == nullptr);

  // 4. Data-URI animated GIF opened via Ctrl+Click animates through both frames.
  const QString dataUri =
      QStringLiteral("data:image/gif;base64,") + QString::fromLatin1(animGif.toBase64());
  editor->setHtml(
      QStringLiteral("<p><img src=\"%1\" width=\"40\" height=\"40\" /></p>").arg(dataUri));
  QCoreApplication::processEvents();
  const QRectF br2 =
      editor->document()->documentLayout()->blockBoundingRect(editor->document()->firstBlock());
  const QPoint imgPt2(qRound(br2.left() + 20), qRound(br2.center().y()));
  QTest::mouseMove(edit->viewport(), imgPt2);
  QTest::mouseClick(edit->viewport(), Qt::LeftButton, Qt::ControlModifier, imgPt2);
  QTRY_VERIFY(editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer")) != nullptr);
  overlay = editor->findChild<ImageViewer *>(QStringLiteral("richTextImageViewer"));
  QVERIFY(overlay->isVisible());
  auto *dataMovie = overlay->findChild<QMovie *>();
  QVERIFY(dataMovie != nullptr);
  QCOMPARE(dataMovie->state(), QMovie::Running);
  QTRY_COMPARE(overlayPixel(overlay), QColor(Qt::blue));
  QTRY_COMPARE(overlayPixel(overlay), QColor(Qt::red));
  QTest::keyClick(overlay->focusProxy(), Qt::Key_Escape);
  QTRY_VERIFY(overlay.isNull());
}

} // namespace tests

QTEST_MAIN(tests::TestRichTextViewWindow)
#include "test_richtextviewwindow.moc"
