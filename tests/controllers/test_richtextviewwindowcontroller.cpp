#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QUrl>
#include <QtTest>

#include <vtextedit/richtexteditorconfig.h>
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
#include <core/sessionconfig.h>
#include <core/texteditorconfig.h>
#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestRichTextViewWindowController : public QObject {
  Q_OBJECT
private slots:
  void testBuildConfigAndZoomPersistence();
  void testPrepareBufferStateNormalizesUtf8();
  void testImportAndRollbackImageAssets();
  void testLoadImageResourceContainmentAndDenial();
  void testExtractOutlineHeadingsAndCurrentHeading();
  void testResolveLinkClassification();
};

void TestRichTextViewWindowController::testBuildConfigAndZoomPersistence() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QByteArray oldTmp = qgetenv("TMP");
  const QByteArray oldTemp = qgetenv("TEMP");
  qputenv("TMP", tempDir.path().toUtf8());
  qputenv("TEMP", tempDir.path().toUtf8());
  auto restoreEnv = qScopeGuard([&]() {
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
  });
  vxcore_set_test_mode(1);

  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  auto cleanup = qScopeGuard([&]() { vxcore_context_destroy(ctx); });

  ServiceLocator services;
  ConfigCoreService configCore(ctx);
  ConfigMgr2 configMgr(&configCore);
  configMgr.init();
  services.registerService<ConfigMgr2>(&configMgr);

  RichTextViewWindowController controller(services);
  controller.checkAndUpdateConfigRevision();
  QVERIFY(!controller.checkAndUpdateConfigRevision());

  auto &editorConfig = configMgr.getEditorConfig();
  editorConfig.setInputMode(EditorConfig::InputMode::ViMode);
  QVERIFY(controller.checkAndUpdateConfigRevision());
  QVERIFY(!controller.checkAndUpdateConfigRevision());

  // Changing TextEditorConfig must not trigger RichTextViewWindowController's revision gate.
  editorConfig.getTextEditorConfig().setTabStopWidth(2);
  QVERIFY(!controller.checkAndUpdateConfigRevision());

  // Changing RichTextEditorConfig must trigger the revision gate and map all 8 fields.
  auto &richConfig = editorConfig.getRichTextEditorConfig();
  richConfig.setCenterCursor(RichTextEditorConfig::CenterCursor::AlwaysCenter);
  richConfig.setWrapMode(RichTextEditorConfig::WrapMode::NoWrap);
  richConfig.setTabStopWidth(6);
  richConfig.setLineSpacing(1.5);
  richConfig.setConstrainImageWidthToViewport(false);
  richConfig.setMaxImageWidth(800);
  richConfig.setCodeBlockLanguageSelectorEnabled(false);
  richConfig.setCodeBlockLineWrapEnabled(true);
  richConfig.setHighlightCursorLine(true);
  QVERIFY(controller.checkAndUpdateConfigRevision());
  QVERIFY(!controller.checkAndUpdateConfigRevision());

  const auto cfg = RichTextViewWindowController::buildRichTextEditorConfigFromContent(
      editorConfig, richConfig, QString(), QStringLiteral("Breeze Dark"), 720);
  QVERIFY(cfg != nullptr);
  QCOMPARE(cfg->m_inputMode, vte::InputMode::ViMode);
  QCOMPARE(cfg->m_syntaxTheme, QStringLiteral("Breeze Dark"));
  QCOMPARE(cfg->m_maxContentWidth, 720);
  QCOMPARE(cfg->m_centerCursor, vte::CenterCursor::AlwaysCenter);
  QCOMPARE(cfg->m_wrapMode, vte::WrapMode::NoWrap);
  QCOMPARE(cfg->m_tabStopWidth, 6);
  QCOMPARE(cfg->m_lineSpacing, 1.5);
  QCOMPARE(cfg->m_constrainImageWidthToViewport, false);
  QCOMPARE(cfg->m_maxImageWidth, 800);
  QCOMPARE(cfg->m_codeBlockLanguageSelectorEnabled, false);
  QCOMPARE(cfg->m_codeBlockLineWrapEnabled, true);
  QCOMPARE(cfg->m_highlightCursorLine, true);
  QCOMPARE(controller.persistZoomDelta(2), 2);
  QCOMPARE(configMgr.getSessionConfig().getRichTextEditorZoomDelta(), 2);
  QCOMPARE(controller.currentEditorConfig().zoomDelta, 2);
}

void TestRichTextViewWindowController::testPrepareBufferStateNormalizesUtf8() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  vxcore_set_test_mode(1);

  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  auto cleanup = qScopeGuard([&]() { vxcore_context_destroy(ctx); });

  HookManager hookMgr;
  NotebookCoreService notebookSvc(ctx);
  BufferService bufferSvc(ctx, &hookMgr, AutoSavePolicy::None);
  const QString nbRoot = tempDir.filePath(QStringLiteral("nb"));
  QVERIFY(QDir().mkpath(nbRoot));
  const QString nbId =
      notebookSvc.createNotebook(nbRoot, QStringLiteral("{}"), NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  const QString notePath = QStringLiteral("hello.vhtml");
  QVERIFY(!notebookSvc.createFile(nbId, QString(), notePath).isEmpty());

  Buffer2 buf = bufferSvc.openBuffer(NodeIdentifier{nbId, notePath});
  QVERIFY(buf.isValid());

  // Preconfigure a legacy codec override and non-ASCII UTF-8 bytes.
  const QString nonAsciiHtml = QStringLiteral("<p>你好世界 café</p>");
  QVERIFY(buf.setContentRaw(nonAsciiHtml.toUtf8()));
  QVERIFY(buf.setEncoding(QStringLiteral("ISO-8859-1")));
  QCOMPARE(buf.encoding(), QStringLiteral("ISO-8859-1"));

  const auto state = RichTextViewWindowController::prepareBufferState(buf);
  QVERIFY(state.valid);
  QVERIFY(!state.encrypted);
  QCOMPARE(state.html, nonAsciiHtml);
  QCOMPARE(buf.encoding(), QStringLiteral("UTF-8"));
}

void TestRichTextViewWindowController::testImportAndRollbackImageAssets() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  vxcore_set_test_mode(1);

  VxCoreContextHandle ctx = nullptr;
  QCOMPARE(vxcore_context_create(nullptr, &ctx), VXCORE_OK);
  auto cleanup = qScopeGuard([&]() { vxcore_context_destroy(ctx); });

  HookManager hookMgr;
  NotebookCoreService notebookSvc(ctx);
  BufferService bufferSvc(ctx, &hookMgr, AutoSavePolicy::None);
  const QString nbRoot = tempDir.filePath(QStringLiteral("nb"));
  QVERIFY(QDir().mkpath(nbRoot));
  const QString nbId =
      notebookSvc.createNotebook(nbRoot, QStringLiteral("{}"), NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());
  QVERIFY(!notebookSvc.createFile(nbId, QString(), QStringLiteral("doc.vhtml")).isEmpty());

  Buffer2 buf = bufferSvc.openBuffer(NodeIdentifier{nbId, QStringLiteral("doc.vhtml")});
  QVERIFY(buf.isValid());

  const QString srcImgPath = tempDir.filePath(QStringLiteral("sample.png"));
  QImage img(10, 10, QImage::Format_ARGB32);
  img.fill(Qt::blue);
  QVERIFY(img.save(srcImgPath, "PNG"));

  QString error;
  const QString relPath = RichTextViewWindowController::importImageFile(buf, srcImgPath, &error);
  QVERIFY2(!relPath.isEmpty(), qPrintable(error));

  // Verify the imported asset loads through the fail-closed loader.
  const QUrl opaqueUrl = vte::VRichTextEditor::opaqueResourceBaseUrl().resolved(QUrl(relPath));
  const QVariant loaded =
      RichTextViewWindowController::loadImageResource(buf, QTextDocument::ImageResource, opaqueUrl);
  QVERIFY(loaded.isValid());
  QCOMPARE(qvariant_cast<QImage>(loaded).size(), QSize(10, 10));

  // Rollback removes the imported asset.
  QVERIFY(RichTextViewWindowController::rollbackImportedAsset(buf, relPath));
  const QVariant afterRollback =
      RichTextViewWindowController::loadImageResource(buf, QTextDocument::ImageResource, opaqueUrl);
  QVERIFY(!afterRollback.isValid());
}

void TestRichTextViewWindowController::testLoadImageResourceContainmentAndDenial() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString baseDir = tempDir.filePath(QStringLiteral("note_dir"));
  const QString assetsDir = QDir(baseDir).filePath(QStringLiteral("vx_images"));
  QVERIFY(QDir().mkpath(assetsDir));

  QImage img(8, 8, QImage::Format_ARGB32);
  img.fill(Qt::green);
  const QString insidePath = QDir(assetsDir).filePath(QStringLiteral("ok.png"));
  const QString outsidePath = tempDir.filePath(QStringLiteral("outside.png"));
  QVERIFY(img.save(insidePath, "PNG"));
  QVERIFY(img.save(outsidePath, "PNG"));

  // Allowed opaque note-relative image.
  const QVariant ok = RichTextViewWindowController::loadImageResource(
      baseDir, false, QTextDocument::ImageResource,
      QUrl(QStringLiteral("vxnote://note/vx_images/ok.png")));
  QVERIFY(ok.isValid());

  // Refused: encrypted buffer.
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, true, QTextDocument::ImageResource,
               QUrl(QStringLiteral("vxnote://note/vx_images/ok.png")))
               .isValid());

  // Refused: non-image resource type.
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, false, QTextDocument::StyleSheetResource,
               QUrl(QStringLiteral("vxnote://note/vx_images/ok.png")))
               .isValid());

  // Refused: path traversal.
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, false, QTextDocument::ImageResource,
               QUrl(QStringLiteral("vxnote://note/../outside.png")))
               .isValid());

  // Refused: file:// URL, http:// URL, absolute path.
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, false, QTextDocument::ImageResource, QUrl::fromLocalFile(outsidePath))
               .isValid());
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, false, QTextDocument::ImageResource,
               QUrl(QStringLiteral("https://example.com/a.png")))
               .isValid());
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, false, QTextDocument::ImageResource, QUrl(outsidePath))
               .isValid());

  // Refused: SVG file inside permitted directory (must not invoke Qt's SVG handler).
  const QString svgPath = QDir(assetsDir).filePath(QStringLiteral("malicious.svg"));
  QFile svgFile(svgPath);
  QVERIFY(svgFile.open(QIODevice::WriteOnly));
  svgFile.write(QStringLiteral("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"8\" height=\"8\">"
                               "<image href=\"%1\" width=\"8\" height=\"8\"/></svg>")
                    .arg(outsidePath)
                    .toUtf8());
  svgFile.close();
  QVERIFY(!RichTextViewWindowController::loadImageResource(
               baseDir, false, QTextDocument::ImageResource,
               QUrl(QStringLiteral("vxnote://note/vx_images/malicious.svg")))
               .isValid());

  // buildImageDataUri accepts passive PNG and rejects SVG.
  QString dataErr;
  const QString pngDataUri =
      RichTextViewWindowController::buildImageDataUriFromFile(insidePath, &dataErr);
  QVERIFY(pngDataUri.startsWith(QStringLiteral("data:image/png;base64,")));
  QVERIFY(RichTextViewWindowController::buildImageDataUriFromFile(svgPath, &dataErr).isEmpty());
}

void TestRichTextViewWindowController::testResolveLinkClassification() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString noteFile = tempDir.filePath(QStringLiteral("target.vhtml"));
  QFile f(noteFile);
  QVERIFY(f.open(QIODevice::WriteOnly));
  f.write("<p>target</p>");
  f.close();

  const auto internal =
      RichTextViewWindowController::resolveLink(QStringLiteral("target.vhtml"), tempDir.path());
  QCOMPARE(internal.action, RichTextViewWindowController::LinkAction::OpenInternalFile);
  QCOMPARE(QFileInfo(internal.targetPath).canonicalFilePath(),
           QFileInfo(noteFile).canonicalFilePath());

  const auto external = RichTextViewWindowController::resolveLink(
      QStringLiteral("https://example.com/page"), tempDir.path());
  QCOMPARE(external.action, RichTextViewWindowController::LinkAction::OpenExternalUrl);
  QCOMPARE(external.externalUrl, QUrl(QStringLiteral("https://example.com/page")));

  const auto empty = RichTextViewWindowController::resolveLink(QString(), tempDir.path());
  QCOMPARE(empty.action, RichTextViewWindowController::LinkAction::Ignore);
}

void TestRichTextViewWindowController::testExtractOutlineHeadingsAndCurrentHeading() {
  QTextDocument doc;
  doc.setHtml(QStringLiteral("<p>intro</p>"
                             "<h1>Title One</h1>"
                             "<p>body</p>"
                             "<h2>&nbsp;</h2>"
                             "<h2>Sub<br/>Heading</h2>"
                             "<h6>Deep</h6>"));

  const auto headings = RichTextViewWindowController::extractOutlineHeadings(&doc);
  QCOMPARE(headings.size(), 3);
  QCOMPARE(headings[0].name, QStringLiteral("Title One"));
  QCOMPARE(headings[0].level, 1);
  QCOMPARE(headings[0].blockNumber, 1);
  QCOMPARE(headings[1].name, QStringLiteral("Sub Heading"));
  QCOMPARE(headings[1].level, 2);
  QCOMPARE(headings[1].blockNumber, 4);
  QCOMPARE(headings[2].name, QStringLiteral("Deep"));
  QCOMPARE(headings[2].level, 6);
  QCOMPARE(headings[2].blockNumber, 5);

  // Current heading index lookup.
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 0), -1);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 1), 0);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 3), 0);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 4), 1);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 5), 2);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 99), 2);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex({}, 0), -1);

  // Code-block semantic property must exclude blocks even if headingLevel() is non-zero.
  vte::VRichTextEditor editor;
  editor.setHtml(QStringLiteral("<h1>Keep</h1><h2>Convert To Code</h2>"));
  {
    QTextCursor c(editor.document()->findBlockByNumber(1));
    editor.getTextEdit()->setTextCursor(c);
    editor.toggleCodeBlock(QStringLiteral("cpp"));
  }
  const auto afterCode = RichTextViewWindowController::extractOutlineHeadings(editor.document());
  QCOMPARE(afterCode.size(), 1);
  QCOMPARE(afterCode[0].name, QStringLiteral("Keep"));
}

} // namespace tests

QTEST_MAIN(tests::TestRichTextViewWindowController)
#include "test_richtextviewwindowcontroller.moc"
