#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextTable>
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
  void testLoadImageResourceBytesContainmentAndDataUri();
  void testOutlineSourceEditRenameInsertMoveAndGuards();
  void testExtractOutlineHeadingsAndCurrentHeading();
  void testResolveLinkClassification();
  void testMimeClassificationAndSingleImageHtml();
  void testReadImageDataAndAttachmentRollbackIdentity();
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

void TestRichTextViewWindowController::testLoadImageResourceBytesContainmentAndDataUri() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString baseDir = tempDir.filePath(QStringLiteral("note_dir"));
  const QString assetsDir = QDir(baseDir).filePath(QStringLiteral("vx_images"));
  QVERIFY(QDir().mkpath(assetsDir));

  const QByteArray animGif =
      QByteArray::fromHex("47494638396101000100800000ff00000000ff"
                          "21ff0b4e45545343415045322e300301000000"
                          "21f90404050000002c0000000001000100000202440100"
                          "21f90404050000002c00000000010001000002024c01003b");
  const QString gifInBase = QDir(baseDir).filePath(QStringLiteral("anim.gif"));
  const QString gifInAssets = QDir(assetsDir).filePath(QStringLiteral("anim.gif"));
  const QString gifOutside = tempDir.filePath(QStringLiteral("outside.gif"));
  for (const QString &p : {gifInBase, gifInAssets, gifOutside}) {
    QFile f(p);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(animGif), animGif.size());
    f.close();
  }

  // Valid relative asset preserves exact animated GIF bytes.
  QByteArray out("stale");
  QVERIFY(RichTextViewWindowController::loadImageResourceBytes(
      baseDir, false, QStringLiteral("vx_images/anim.gif"), out));
  QCOMPARE(out, animGif);

  // Valid data:image/gif;base64 URI preserves exact animated GIF bytes.
  const QString dataUri =
      QStringLiteral("data:image/gif;base64,") + QString::fromLatin1(animGif.toBase64());
  out = QByteArray("stale");
  QVERIFY(RichTextViewWindowController::loadImageResourceBytes(baseDir, false, dataUri, out));
  QCOMPARE(out, animGif);

  // Traversal must be rejected even when a same-named file exists inside baseDir,
  // and failed calls must leave p_outBytes empty.
  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(
      baseDir, false, QStringLiteral("../anim.gif"), out));
  QVERIFY(out.isEmpty());

  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(
      baseDir, false, QStringLiteral("vx_images/../anim.gif"), out));
  QVERIFY(out.isEmpty());

  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(
      baseDir, false, QStringLiteral("../outside.gif"), out));
  QVERIFY(out.isEmpty());

  // Encrypted buffer must be refused.
  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(
      baseDir, true, QStringLiteral("vx_images/anim.gif"), out));
  QVERIFY(out.isEmpty());

  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(baseDir, true, dataUri, out));
  QVERIFY(out.isEmpty());

  // Non-relative URLs (file://, https://, absolute path, query/fragment) must be refused.
  for (const QString &bad :
       {QUrl::fromLocalFile(gifInAssets).toString(), QStringLiteral("https://example.com/a.gif"),
        gifInAssets, QStringLiteral("vx_images/anim.gif?v=1"),
        QStringLiteral("vx_images/anim.gif#top")}) {
    out = QByteArray("stale");
    QVERIFY2(!RichTextViewWindowController::loadImageResourceBytes(baseDir, false, bad, out),
             qPrintable(bad));
    QVERIFY(out.isEmpty());
  }

  // Inline loadImageResource preserves path-only resolution for query/fragment URLs,
  // while loadImageResourceBytes strictly refuses them.
  QVERIFY(RichTextViewWindowController::loadImageResource(
              baseDir, false, QTextDocument::ImageResource,
              QUrl(QStringLiteral("vxnote://note/vx_images/anim.gif?v=1")))
              .isValid());
  QVERIFY(RichTextViewWindowController::loadImageResource(
              baseDir, false, QTextDocument::ImageResource,
              QUrl(QStringLiteral("vxnote://note/vx_images/anim.gif#top")))
              .isValid());

  // SVG inside permitted directory and SVG data URI must be refused.
  const QString svgPath = QDir(assetsDir).filePath(QStringLiteral("bad.svg"));
  {
    QFile svgFile(svgPath);
    QVERIFY(svgFile.open(QIODevice::WriteOnly));
    svgFile.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"8\" height=\"8\"/>");
    svgFile.close();
  }
  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(
      baseDir, false, QStringLiteral("vx_images/bad.svg"), out));
  QVERIFY(out.isEmpty());

  const QString svgDataUri = QStringLiteral(
      "data:image/svg+xml;base64,PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciLz4=");
  out = QByteArray("stale");
  QVERIFY(!RichTextViewWindowController::loadImageResourceBytes(baseDir, false, svgDataUri, out));
  QVERIFY(out.isEmpty());
}

void TestRichTextViewWindowController::testResolveLinkClassification() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString noteFile = tempDir.filePath(QStringLiteral("target.vhtml"));
  QFile f(noteFile);
  QVERIFY(f.open(QIODevice::WriteOnly));
  f.write("<p>target</p>");
  f.close();

  const QString spacedFile = tempDir.filePath(QStringLiteral("my note.vhtml"));
  QFile sf(spacedFile);
  QVERIFY(sf.open(QIODevice::WriteOnly));
  sf.write("<p>spaced</p>");
  sf.close();

  const auto internal =
      RichTextViewWindowController::resolveLink(QStringLiteral("target.vhtml"), tempDir.path());
  QCOMPARE(internal.action, RichTextViewWindowController::LinkAction::OpenInternalFile);
  QCOMPARE(QFileInfo(internal.targetPath).canonicalFilePath(),
           QFileInfo(noteFile).canonicalFilePath());
  QVERIFY(internal.fragment.isEmpty());

  // Percent-encoded filename with fragment decodes both path and fragment.
  const auto encoded = RichTextViewWindowController::resolveLink(
      QStringLiteral("my%20note.vhtml#Section%20One"), tempDir.path());
  QCOMPARE(encoded.action, RichTextViewWindowController::LinkAction::OpenInternalFile);
  QCOMPARE(QFileInfo(encoded.targetPath).canonicalFilePath(),
           QFileInfo(spacedFile).canonicalFilePath());
  QCOMPARE(encoded.fragment, QStringLiteral("Section One"));

  // Pure same-document fragment resolves to ScrollToAnchor.
  const auto sameDoc =
      RichTextViewWindowController::resolveLink(QStringLiteral("#Intro%20Heading"), tempDir.path());
  QCOMPARE(sameDoc.action, RichTextViewWindowController::LinkAction::ScrollToAnchor);
  QCOMPARE(sameDoc.fragment, QStringLiteral("Intro Heading"));

  // UNC path must NEVER strip //server and collide with a local file under tempDir.
  const auto unc = RichTextViewWindowController::resolveLink(
      QStringLiteral("//nonexistent-server/share/target.vhtml"), tempDir.path());
  QVERIFY(unc.action != RichTextViewWindowController::LinkAction::OpenInternalFile);
#ifdef Q_OS_WIN
  // Drive-qualified path must preserve its drive letter (never strip it to collide with baseDir).
  const QString driveUrl = QDir::fromNativeSeparators(spacedFile) + QStringLiteral("#Top");
  const auto driveResolved = RichTextViewWindowController::resolveLink(driveUrl, tempDir.path());
  QCOMPARE(driveResolved.action, RichTextViewWindowController::LinkAction::OpenInternalFile);
  QCOMPARE(QFileInfo(driveResolved.targetPath).canonicalFilePath(),
           QFileInfo(spacedFile).canonicalFilePath());
  QCOMPARE(driveResolved.fragment, QStringLiteral("Top"));
  const auto missingDrive = RichTextViewWindowController::resolveLink(
      QStringLiteral("Z:/nonexistent_drive_path/target.vhtml"), tempDir.path());
  QVERIFY(missingDrive.action != RichTextViewWindowController::LinkAction::OpenInternalFile);
#endif

  const auto external = RichTextViewWindowController::resolveLink(
      QStringLiteral("https://example.com/page"), tempDir.path());
  QCOMPARE(external.action, RichTextViewWindowController::LinkAction::OpenExternalUrl);
  QCOMPARE(external.externalUrl, QUrl(QStringLiteral("https://example.com/page")));

  const auto empty = RichTextViewWindowController::resolveLink(QString(), tempDir.path());
  QCOMPARE(empty.action, RichTextViewWindowController::LinkAction::Ignore);

  // formatLinkHoverText resolves relative files to full file:// URLs with fragments, preserves
  // external URLs and in-document anchors, and clears on empty input.
  QCOMPARE(RichTextViewWindowController::formatLinkHoverText(QString(), tempDir.path()), QString());
  QCOMPARE(RichTextViewWindowController::formatLinkHoverText(
               QStringLiteral("https://example.com/page"), tempDir.path()),
           QStringLiteral("https://example.com/page"));
  QCOMPARE(RichTextViewWindowController::formatLinkHoverText(QStringLiteral("#Section%201"),
                                                             tempDir.path()),
           QStringLiteral("#Section 1"));
  const QString relHover = RichTextViewWindowController::formatLinkHoverText(
      QStringLiteral("my%20note.vhtml#Top"), tempDir.path());
  QVERIFY2(relHover.startsWith(QStringLiteral("file://")), qPrintable(relHover));
  QVERIFY2(relHover.endsWith(QStringLiteral("/my note.vhtml#Top")), qPrintable(relHover));

  // navigateToLinkAnchor matches exact run range and rejects stale digest.
  vte::VRichTextEditor editor;
  editor.setHtml(
      QStringLiteral("<p><a href=\"target.vhtml\">One</a><a href=\"target.vhtml\"><b>Two</b></a>"
                     " <a href=\"target.vhtml\">Three</a></p>"));
  int start = -1;
  int end = -1;
  const QString expectedFirst =
      QStringLiteral("vhtml-link:0:%1")
          .arg(QString::fromLatin1(
              QCryptographicHash::hash(QByteArrayLiteral("target.vhtml\nOneTwo"),
                                       QCryptographicHash::Sha256)
                  .toHex()
                  .left(16)));
  QVERIFY(RichTextViewWindowController::navigateToLinkAnchor(editor.document(), expectedFirst,
                                                             &start, &end));
  QCOMPARE(editor.document()->toPlainText().mid(start, end - start), QStringLiteral("OneTwo"));
  QVERIFY(!RichTextViewWindowController::navigateToLinkAnchor(
      editor.document(), QStringLiteral("vhtml-link:0:0000000000000000"), &start, &end));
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
  // Empty heading blocks are preserved literally so Mind Map Add-before-edit settles cleanly.
  QCOMPARE(headings.size(), 4);
  QCOMPARE(headings[0].name, QStringLiteral("Title One"));
  QCOMPARE(headings[0].level, 1);
  QCOMPARE(headings[0].blockNumber, 1);
  QCOMPARE(headings[1].name, QString());
  QCOMPARE(headings[1].level, 2);
  QCOMPARE(headings[1].blockNumber, 3);
  QCOMPARE(headings[2].name, QStringLiteral("Sub Heading"));
  QCOMPARE(headings[2].level, 2);
  QCOMPARE(headings[2].blockNumber, 4);
  QCOMPARE(headings[3].name, QStringLiteral("Deep"));
  QCOMPARE(headings[3].level, 6);
  QCOMPARE(headings[3].blockNumber, 5);

  // Current heading index lookup.
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 0), -1);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 1), 0);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 2), 0);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 3), 1);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 4), 2);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 5), 3);
  QCOMPARE(RichTextViewWindowController::findCurrentHeadingIndex(headings, 99), 3);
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

void TestRichTextViewWindowController::testOutlineSourceEditRenameInsertMoveAndGuards() {
  // 1. Rename preserves formatting and is single-step undoable.
  {
    QTextDocument doc;
    doc.setHtml(QStringLiteral("<h1>Book</h1><p>intro</p><h2>Alpha</h2><p>body</p>"));
    const auto beforeHtml = doc.toHtml();
    const auto headings = RichTextViewWindowController::extractOutlineHeadings(&doc);
    const auto res = RichTextViewWindowController::renameOutlineHeading(
        &doc, headings, 1, QStringLiteral("Alpha Renamed"), 0, 0);
    QVERIFY(res.changed);
    const auto after = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(after.size(), 2);
    QCOMPARE(after[1].name, QStringLiteral("Alpha Renamed"));
    QCOMPARE(after[1].level, 2);
    // Multiline topic is rejected.
    QVERIFY(!RichTextViewWindowController::renameOutlineHeading(&doc, after, 1,
                                                                QStringLiteral("Bad\nLine"), 0, 0)
                 .changed);
    doc.undo();
    QCOMPARE(doc.toHtml(), beforeHtml);
  }

  // 2. Insert enforces structural placement (rejects adopting deeper skipped-level following
  //    heading) and supports empty heading creation.
  {
    QTextDocument doc;
    doc.setHtml(QStringLiteral("<h1>Root</h1><h4>Deep</h4>"));
    const auto headings = RichTextViewWindowController::extractOutlineHeadings(&doc);
    // Inserting H2 before H4 under H1 would adopt H4 -> must be rejected.
    QVERIFY(!RichTextViewWindowController::insertOutlineHeading(&doc, headings, 1, 0, 2,
                                                                QStringLiteral("Bad"), 0, 0)
                 .changed);
    // Appending empty H2 at end under H1 succeeds and extracts with empty name.
    const auto ins = RichTextViewWindowController::insertOutlineHeading(&doc, headings, -1, 0, 2,
                                                                        QString(), 0, 0);
    QVERIFY(ins.changed);
    const auto after = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(after.size(), 3);
    QCOMPARE(after[2].name, QString());
    QCOMPARE(after[2].level, 2);
    QCOMPARE(after[2].startPos, ins.headingPositions.last());
  }

  // 3. Pure same-level move preserves custom non-bold heading formatting ON THE MOVED HEADING
  //    AND tracks selection inside the moved section; multi-block move to pos 0 works;
  //    level-changing move shifts subtree levels; single undo restores.
  {
    QTextDocument doc;
    doc.setHtml(QStringLiteral("<h1>Book</h1>"
                               "<h2><span style=\"font-weight:400;\">Alpha</span></h2><p>A body</p>"
                               "<h3>Child</h3><p>C body</p>"
                               "<h2>Beta</h2><p>B body</p>"));
    const auto beforeHtml = doc.toHtml();
    const auto headings = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(headings.size(), 4);
    // Place selection inside "A body" (block 2) and move Alpha+Child AFTER Beta (end, same level
    // 2).
    const QTextBlock aBody = doc.findBlockByNumber(2);
    const int selStart = aBody.position();
    const int selEnd = aBody.position() + 4;
    const auto moved = RichTextViewWindowController::moveOutlineHeadingSection(
        &doc, headings, 1, -1, 2, selEnd, selStart, selStart, selEnd);
    QVERIFY(moved.changed);
    const auto afterMove = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(afterMove.size(), 4);
    QCOMPARE(afterMove[1].name, QStringLiteral("Beta"));
    QCOMPARE(afterMove[2].name, QStringLiteral("Alpha"));
    QCOMPARE(afterMove[3].name, QStringLiteral("Child"));
    // Selection stayed attached to "A bo" inside the moved section.
    QTextCursor checkSel(&doc);
    checkSel.setPosition(moved.cursorAnchor);
    checkSel.setPosition(moved.cursorPosition, QTextCursor::KeepAnchor);
    QCOMPARE(checkSel.selectedText(), QStringLiteral("A bo"));
    // Pure reorder preserved the MOVED Alpha heading's non-bold custom formatting.
    QTextCursor alphaSample(&doc);
    alphaSample.setPosition(afterMove[2].startPos + 1);
    QCOMPARE(alphaSample.charFormat().fontWeight(), QFont::Normal);

    // Move Alpha+Child under Beta (target level 3 -> Child becomes 4).
    const auto demoted =
        RichTextViewWindowController::moveOutlineHeadingSection(&doc, afterMove, 2, -1, 3, 0, 0);
    QVERIFY(demoted.changed);
    const auto afterDemote = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(afterDemote[2].level, 3);
    QCOMPARE(afterDemote[3].level, 4);

    doc.undo();
    doc.undo();
    QCOMPARE(doc.toHtml(), beforeHtml);
  }

  // 3b. Multi-block section moved to document position 0 preserves its leading heading format.
  {
    QTextDocument doc;
    doc.setHtml(QStringLiteral("<h1>A</h1><p>a body</p><h1>B</h1><p>b body</p>"));
    const auto beforeHtml = doc.toHtml();
    const auto headings = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(headings.size(), 2);
    const auto moved =
        RichTextViewWindowController::moveOutlineHeadingSection(&doc, headings, 1, 0, 1, 0, 0);
    QVERIFY(moved.changed);
    const auto after = RichTextViewWindowController::extractOutlineHeadings(&doc);
    QCOMPARE(after.size(), 2);
    QCOMPARE(after[0].name, QStringLiteral("B"));
    QCOMPARE(after[0].level, 1);
    QCOMPARE(after[0].startPos, 0);
    QCOMPARE(after[1].name, QStringLiteral("A"));
    QVERIFY(doc.toPlainText().contains(QStringLiteral("b body")));
    doc.undo();
    QCOMPARE(doc.toHtml(), beforeHtml);
  }

  // 4. Table boundary guards:
  //    (a) Section terminated by a heading inside a table cell is rejected.
  //    (b) Moving the final section immediately following a table preserves the table intact.
  //    (c) Moving a section containing an ordinary table preserves QTextTable structure & cells.
  {
    QTextDocument tableDoc;
    tableDoc.setHtml(
        QStringLiteral("<h1>S1</h1><table><tr><td><h1>CellH1</h1></td></tr></table><h1>S2</h1>"));
    const auto th = RichTextViewWindowController::extractOutlineHeadings(&tableDoc);
    QCOMPARE(th.size(), 3);
    QVERIFY(!th[1].inRootFrame);
    QVERIFY(!RichTextViewWindowController::moveOutlineHeadingSection(&tableDoc, th, 0, -1, 1, 0, 0)
                 .changed);
  }
  {
    QTextDocument adjDoc;
    adjDoc.setHtml(
        QStringLiteral("<h1>Book</h1><h2>A</h2><table><tr><td>keepA</td><td>keepB</td></tr></table>"
                       "<h2>B</h2><p>b body</p>"));
    const auto beforeHtml = adjDoc.toHtml();
    const auto th = RichTextViewWindowController::extractOutlineHeadings(&adjDoc);
    QCOMPARE(th.size(), 3);
    // Move final section B (immediately after the table) before A.
    const auto moved =
        RichTextViewWindowController::moveOutlineHeadingSection(&adjDoc, th, 2, 1, 2, 0, 0);
    QVERIFY(moved.changed);
    const auto after = RichTextViewWindowController::extractOutlineHeadings(&adjDoc);
    QCOMPARE(after.size(), 3);
    QCOMPARE(after[1].name, QStringLiteral("B"));
    QCOMPARE(after[2].name, QStringLiteral("A"));
    // Preceding table must survive intact as a QTextTable with both cells.
    QCOMPARE(adjDoc.rootFrame()->childFrames().size(), 1);
    auto *tbl = qobject_cast<QTextTable *>(adjDoc.rootFrame()->childFrames().first());
    QVERIFY(tbl != nullptr);
    QCOMPARE(tbl->rows(), 1);
    QCOMPARE(tbl->columns(), 2);
    QCOMPARE(tbl->cellAt(0, 0).firstCursorPosition().block().text(), QStringLiteral("keepA"));
    QCOMPARE(tbl->cellAt(0, 1).firstCursorPosition().block().text(), QStringLiteral("keepB"));
    adjDoc.undo();
    QCOMPARE(adjDoc.toHtml(), beforeHtml);
  }
  {
    QTextDocument okTableDoc;
    okTableDoc.setHtml(QStringLiteral(
        "<h1>S1</h1><table><tr><td>cellA</td><td>cellB</td></tr></table><h1>S2</h1><p>end</p>"));
    const auto th = RichTextViewWindowController::extractOutlineHeadings(&okTableDoc);
    QCOMPARE(th.size(), 2);
    const auto moved =
        RichTextViewWindowController::moveOutlineHeadingSection(&okTableDoc, th, 0, -1, 1, 0, 0);
    QVERIFY(moved.changed);
    const auto after = RichTextViewWindowController::extractOutlineHeadings(&okTableDoc);
    QCOMPARE(after.size(), 2);
    QCOMPARE(after[0].name, QStringLiteral("S2"));
    QCOMPARE(after[1].name, QStringLiteral("S1"));
    QCOMPARE(okTableDoc.rootFrame()->childFrames().size(), 1);
    auto *tbl = qobject_cast<QTextTable *>(okTableDoc.rootFrame()->childFrames().first());
    QVERIFY(tbl != nullptr);
    QCOMPARE(tbl->rows(), 1);
    QCOMPARE(tbl->columns(), 2);
    QCOMPARE(tbl->cellAt(0, 0).firstCursorPosition().block().text(), QStringLiteral("cellA"));
    QCOMPARE(tbl->cellAt(0, 1).firstCursorPosition().block().text(), QStringLiteral("cellB"));
  }
}

void TestRichTextViewWindowController::testMimeClassificationAndSingleImageHtml() {
  // Exact single-<img> HTML with CF_HTML wrappers/comments.
  QCOMPARE(RichTextViewWindowController::extractSingleImageFromHtml(QStringLiteral(
               "<html><body><!--StartFragment--><img src=\"https://example.com/a.png?x=1&amp;y=2\" "
               "alt=\"a\"><!--EndFragment--></body></html>")),
           QStringLiteral("https://example.com/a.png?x=1&y=2"));

  // Surrounding text must NOT match single-image HTML.
  QCOMPARE(RichTextViewWindowController::extractSingleImageFromHtml(
               QStringLiteral("<p>before<img src=\"x.png\">after</p>")),
           QString());
  QCOMPARE(RichTextViewWindowController::extractSingleImageFromHtml(
               QStringLiteral("<html><body>hello <img src=\"x.png\"></body></html>")),
           QString());

  // Multiple <img> tags must NOT match single-image HTML.
  QCOMPARE(RichTextViewWindowController::extractSingleImageFromHtml(
               QStringLiteral("<img src=\"a.png\"><img src=\"b.png\">")),
           QString());

  // General HTML with surrounding text AND image pixels must stay NotHandled.
  {
    QImage px(4, 4, QImage::Format_ARGB32);
    px.fill(Qt::red);
    RichTextViewWindowController::MimeSnapshot snap;
    snap.hasHtml = true;
    snap.html = QStringLiteral("<p>before<img src=\"x.png\">after</p>");
    snap.hasImage = true;
    snap.image = px;
    snap.hasText = true;
    snap.text = QStringLiteral("https://example.com/should-not-hijack");
    const auto c = RichTextViewWindowController::classifyMimeData(snap);
    QCOMPARE(c.kind, RichTextViewWindowController::MimeKind::NotHandled);
  }

  // Formatted hyperlink HTML whose plain text is a URL (and even with non-local URL in urls)
  // must stay NotHandled so native rich paste preserves formatting.
  {
    RichTextViewWindowController::MimeSnapshot snap;
    snap.hasHtml = true;
    snap.html = QStringLiteral("<a href=\"https://example.com\"><b>Example</b></a>");
    snap.hasText = true;
    snap.text = QStringLiteral("https://example.com");
    snap.urls = {QUrl(QStringLiteral("https://example.com"))};
    const auto c = RichTextViewWindowController::classifyMimeData(snap);
    QCOMPARE(c.kind, RichTextViewWindowController::MimeKind::NotHandled);
  }

  // Single-<img> HTML + pixels -> HtmlImage with hasImagePixels == true.
  {
    QImage px(4, 4, QImage::Format_ARGB32);
    px.fill(Qt::blue);
    RichTextViewWindowController::MimeSnapshot snap;
    snap.hasHtml = true;
    snap.html = QStringLiteral("<img src=\"https://example.com/pic.png\">");
    snap.hasImage = true;
    snap.image = px;
    const auto c = RichTextViewWindowController::classifyMimeData(snap);
    QCOMPARE(c.kind, RichTextViewWindowController::MimeKind::HtmlImage);
    QCOMPARE(c.htmlImageSrc, QStringLiteral("https://example.com/pic.png"));
    QVERIFY(c.hasImagePixels);
  }

  // Raw image pixels without general HTML -> ImagePixels.
  {
    QImage px(4, 4, QImage::Format_ARGB32);
    px.fill(Qt::green);
    RichTextViewWindowController::MimeSnapshot snap;
    snap.hasImage = true;
    snap.image = px;
    const auto c = RichTextViewWindowController::classifyMimeData(snap);
    QCOMPARE(c.kind, RichTextViewWindowController::MimeKind::ImagePixels);
    QVERIFY(c.hasImagePixels);
  }

  // Plain-text http(s) URL without HTML -> SingleUrl.
  {
    RichTextViewWindowController::MimeSnapshot snap;
    snap.hasText = true;
    snap.text = QStringLiteral("https://example.com/page");
    const auto c = RichTextViewWindowController::classifyMimeData(snap);
    QCOMPARE(c.kind, RichTextViewWindowController::MimeKind::SingleUrl);
    QCOMPARE(c.urls.size(), 1);
    QCOMPARE(c.urls.first(), QUrl(QStringLiteral("https://example.com/page")));
  }

  // Local file URLs take precedence even when clipboard also has HTML.
  {
    RichTextViewWindowController::MimeSnapshot snap;
    snap.hasHtml = true;
    snap.html = QStringLiteral("<p>file</p>");
    snap.urls = {QUrl::fromLocalFile(QStringLiteral("/tmp/a.png")),
                 QUrl::fromLocalFile(QStringLiteral("/tmp/b.png"))};
    const auto c = RichTextViewWindowController::classifyMimeData(snap);
    QCOMPARE(c.kind, RichTextViewWindowController::MimeKind::MultipleUrls);
    QCOMPARE(c.urls.size(), 2);
  }
}

void TestRichTextViewWindowController::testReadImageDataAndAttachmentRollbackIdentity() {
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
  HookManager hookMgr;
  NotebookCoreService notebookSvc(ctx);
  BufferService bufferSvc(ctx, &hookMgr, AutoSavePolicy::None);
  services.registerService<BufferService>(&bufferSvc);
  services.registerService<NotebookCoreService>(&notebookSvc);

  const QString nbRoot = tempDir.filePath(QStringLiteral("nb"));
  QVERIFY(QDir().mkpath(nbRoot));
  const QString nbId =
      notebookSvc.createNotebook(nbRoot, QStringLiteral("{}"), NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());
  QVERIFY(!notebookSvc.createFile(nbId, QString(), QStringLiteral("doc.vhtml")).isEmpty());
  Buffer2 buf = bufferSvc.openBuffer(NodeIdentifier{nbId, QStringLiteral("doc.vhtml")});
  QVERIFY(buf.isValid());

  // Valid PNG local file and data: URI.
  const QString pngPath = tempDir.filePath(QStringLiteral("ok.png"));
  QImage img(6, 6, QImage::Format_ARGB32);
  img.fill(Qt::cyan);
  QVERIFY(img.save(pngPath, "PNG"));

  QByteArray outBytes;
  QByteArray fmt;
  QString error;
  QVERIFY(RichTextViewWindowController::readImageData(pngPath, outBytes, &fmt, &error));
  QVERIFY(!outBytes.isEmpty());
  QCOMPARE(fmt.toLower(), QByteArrayLiteral("png"));

  const QString dataUri =
      QStringLiteral("data:image/png;base64,%1").arg(QString::fromLatin1(outBytes.toBase64()));
  QByteArray dataUriBytes;
  QVERIFY(RichTextViewWindowController::readImageData(dataUri, dataUriBytes, nullptr, &error));
  QCOMPARE(dataUriBytes, outBytes);

  // Percent-escaped Base64 data URI (%2B, %2F, %3D) must decode identically.
  QString escapedPayload = QString::fromLatin1(outBytes.toBase64());
  escapedPayload.replace(QLatin1Char('+'), QStringLiteral("%2B"));
  escapedPayload.replace(QLatin1Char('/'), QStringLiteral("%2F"));
  escapedPayload.replace(QLatin1Char('='), QStringLiteral("%3D"));
  const QString escapedDataUri = QStringLiteral("data:image/png;base64,%1").arg(escapedPayload);
  QByteArray escapedUriBytes;
  QVERIFY(RichTextViewWindowController::readImageData(escapedDataUri, escapedUriBytes, nullptr,
                                                      &error));
  QCOMPARE(escapedUriBytes, outBytes);

  // SVG local file must be rejected by both readImageData and importImageFile.
  const QString svgPath = tempDir.filePath(QStringLiteral("bad.svg"));
  {
    QFile f(svgPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\"></svg>");
  }
  QByteArray svgBytes;
  QVERIFY(!RichTextViewWindowController::readImageData(svgPath, svgBytes, nullptr, &error));
  QVERIFY(RichTextViewWindowController::importImageFile(buf, svgPath, &error).isEmpty());
  QVERIFY(RichTextViewWindowController::importImageData(buf, QByteArrayLiteral("<svg></svg>"),
                                                        QStringLiteral("bad"), &error)
              .isEmpty());

  // Relative link & isCurrentFile helpers.
  QVERIFY(RichTextViewWindowController::isCurrentFile(buf, buf.resolvedPath()));
  QVERIFY(!RichTextViewWindowController::isCurrentFile(buf, pngPath));
  const QString subFile =
      QDir(buf.getResourceBasePath()).filePath(QStringLiteral("sub dir/a#b%20c.txt"));
  QCOMPARE(RichTextViewWindowController::getRelativeLink(buf.getResourceBasePath(), subFile),
           QStringLiteral("sub%20dir/a%23b%2520c.txt"));
  // Cross-drive / UNC paths that cannot be made relative must fall back to file:// URLs, never
  // empty strings.
#ifdef Q_OS_WIN
  QCOMPARE(RichTextViewWindowController::getRelativeLink(QStringLiteral("C:/notes"),
                                                         QStringLiteral("D:/files/a#b.txt")),
           QStringLiteral("file:///D:/files/a%23b.txt"));
  QCOMPARE(RichTextViewWindowController::getRelativeLink(QStringLiteral("C:/notes"),
                                                         QStringLiteral("//server/share/a b.txt")),
           QStringLiteral("file://server/share/a%20b.txt"));
#endif

  // Attachment import + identity-checked rollback.
  const QString attSrc = tempDir.filePath(QStringLiteral("attach.txt"));
  {
    QFile f(attSrc);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("hello");
  }
  QString attAbsPath;
  const QString attName =
      RichTextViewWindowController::importAttachment(buf, attSrc, &attAbsPath, &error);
  QVERIFY2(!attName.isEmpty(), qPrintable(error));
  QVERIFY(QFileInfo::exists(attAbsPath));

  RichTextViewWindowController::InsertionIdentity id;
  id.bufferId = buf.id();
  id.nodeId = buf.nodeId();
  id.resolvedPath = buf.resolvedPath();
  id.resourceBasePath = buf.getResourceBasePath();
  id.attachmentsFolder = buf.getAttachmentsFolder();
  id.bufferSnapshot = buf;

  // Mismatched identity (simulated retarget) must refuse rollback and preserve the attachment.
  auto wrongId = id;
  wrongId.resolvedPath = id.resolvedPath + QStringLiteral(".other");
  QVERIFY(!RichTextViewWindowController::rollbackAttachmentIfCurrent(&services, wrongId, attName));
  QVERIFY(QFileInfo::exists(attAbsPath));

  // Matching identity succeeds and removes the attachment.
  QVERIFY(RichTextViewWindowController::rollbackAttachmentIfCurrent(&services, id, attName));
  QVERIFY(!QFileInfo::exists(attAbsPath));

  // Asset identity-checked rollback refuses when path mismatches and succeeds when matching.
  const QString assetRel =
      RichTextViewWindowController::importImageData(buf, outBytes, QStringLiteral("pic"), &error);
  QVERIFY2(!assetRel.isEmpty(), qPrintable(error));
  QVERIFY(assetRel.endsWith(QStringLiteral(".png")));
  QVERIFY(!RichTextViewWindowController::rollbackAssetIfCurrent(&services, wrongId, assetRel));
  QVERIFY(RichTextViewWindowController::rollbackAssetIfCurrent(&services, id, assetRel));

  // Non-PNG passive raster format (XPM) must retain its actual .xpm suffix, not a false .png.
  QByteArray xpmBytes;
  {
    QBuffer xpmBuf(&xpmBytes);
    QVERIFY(xpmBuf.open(QIODevice::WriteOnly));
    QVERIFY(img.save(&xpmBuf, "XPM"));
  }
  const QString xpmRel =
      RichTextViewWindowController::importImageData(buf, xpmBytes, QStringLiteral("icon"), &error);
  QVERIFY2(!xpmRel.isEmpty(), qPrintable(error));
  QVERIFY2(xpmRel.endsWith(QStringLiteral(".xpm")), qPrintable(xpmRel));
  QVERIFY(RichTextViewWindowController::rollbackAssetIfCurrent(&services, id, xpmRel));

  // Read-only buffer must refuse rollback and leave the asset intact.
  const QString roAssetRel =
      RichTextViewWindowController::importImageData(buf, outBytes, QStringLiteral("ro"), &error);
  QVERIFY(!roAssetRel.isEmpty());
  QVERIFY(!notebookSvc.createFile(nbId, QString(), QStringLiteral("ro_doc.vhtml")).isEmpty());
  FileOpenSettings roSettings;
  roSettings.m_readOnly = true;
  Buffer2 roBuf =
      bufferSvc.openBuffer(NodeIdentifier{nbId, QStringLiteral("ro_doc.vhtml")}, roSettings);
  QVERIFY(roBuf.isValid() && roBuf.isReadOnly());
  RichTextViewWindowController::InsertionIdentity roId;
  roId.bufferId = roBuf.id();
  roId.nodeId = roBuf.nodeId();
  roId.resolvedPath = roBuf.resolvedPath();
  roId.resourceBasePath = roBuf.getResourceBasePath();
  roId.attachmentsFolder = roBuf.getAttachmentsFolder();
  roId.bufferSnapshot = roBuf;
  QVERIFY(!RichTextViewWindowController::rollbackAssetIfCurrent(&services, roId, roAssetRel));
  QVERIFY(RichTextViewWindowController::rollbackAssetIfCurrent(&services, id, roAssetRel));
}

} // namespace tests

QTEST_MAIN(tests::TestRichTextViewWindowController)
#include "test_richtextviewwindowcontroller.moc"
