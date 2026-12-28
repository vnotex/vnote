#include <QtTest>

#include <QAbstractTextDocumentLayout>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPalette>
#include <QPushButton>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextLayout>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>

#include <memory>
#include <vxcore/vxcore.h>

#include <vtextedit/markdownhighlighter.h>
#include <vtextedit/vtextedit.h>

#include <core/configmgr2.h>
#include <core/editorconfig.h>
#include <core/hooknames.h>
#include <core/markdowneditorconfig.h>
#include <core/servicelocator.h>
#include <core/services/configcoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <gui/services/themeservice.h>
#include <widgets/dialogs/linkinsertdialog.h>
#include <widgets/dialogs/updatedialog.h>
#include <widgets/editors/simplemarkdowneditor.h>
#include <widgets/locationinputwithbrowsebutton.h>

using namespace vnotex;

namespace {
qreal rangeWidth(SimpleMarkdownEditor &p_editor, int p_start, int p_end) {
  auto *doc = p_editor.document();
  const auto block = doc->findBlock(p_start);
  doc->documentLayout()->blockBoundingRect(block);
  const auto line = block.layout()->lineForTextPosition(p_start - block.position());
  if (!line.isValid()) {
    return -1;
  }
  return line.cursorToX(p_end - block.position()) - line.cursorToX(p_start - block.position());
}
} // namespace

class TestSimpleMarkdownEditor : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    m_themeConfig.themeName = QStringLiteral("pure");
    m_themeConfig.locale = QStringLiteral("en_US");
    const auto themesDir = QFINDTESTDATA("../../src/data/extra/themes");
    QVERIFY(!themesDir.isEmpty());
    m_themeConfig.appDataPath = QFileInfo(themesDir).absolutePath();
    m_palette = qApp->palette();
    m_directory = std::make_unique<QTemporaryDir>();
    QVERIFY(m_directory->isValid());
    for (const char *name : {"TMP", "TEMP", "TMPDIR"}) {
      m_environment.append({QByteArray(name), qgetenv(name)});
      QVERIFY(qputenv(name, QFile::encodeName(m_directory->path())));
    }
    m_searchPaths = QDir::searchPaths(QStringLiteral("app"));
    vxcore_set_test_mode(1);
    QCOMPARE(vxcore_context_create(nullptr, &m_context), VXCORE_OK);
    m_configCore = std::make_unique<ConfigCoreService>(m_context);
    m_config = std::make_unique<ConfigMgr2>(m_configCore.get());
    m_config->init();
    m_editorConfig = m_config->getEditorConfig().toJson();
  }

  void cleanupTestCase() {
    m_config.reset();
    m_configCore.reset();
    if (m_context) {
      vxcore_context_destroy(m_context);
    }
    QDir::setSearchPaths(QStringLiteral("app"), m_searchPaths);
    for (const auto &entry : m_environment) {
      if (entry.second.isNull()) {
        qunsetenv(entry.first.constData());
      } else {
        qputenv(entry.first.constData(), entry.second);
      }
    }
    m_directory.reset();
  }

  void cleanup() {
    m_config->getEditorConfig().fromJson(m_editorConfig);
    qApp->setPalette(m_palette);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QGuiApplication::styleHints()->unsetColorScheme();
#endif
  }

  void updateDialogOffersOnlySupportedActionsWithReleaseNotes() {
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    UpdateInfo info;
    info.updateAvailable = true;
    info.latestVersion = QStringLiteral("4.4.3");
    info.currentVersion = QStringLiteral("4.4.2");
    info.releaseNotes = QStringLiteral("# Release notes");
    UpdateDialog dialog(services, info);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto *notes = dialog.findChild<SimpleMarkdownEditor *>();
    QVERIFY(notes && notes->isReadOnly());
    QCOMPARE(notes->toPlainText(), info.releaseNotes);

    auto *box = dialog.findChild<QDialogButtonBox *>();
    QVERIFY(box);
    QPushButton *release = nullptr;
    QPushButton *update = nullptr;
    for (auto *button : box->findChildren<QPushButton *>()) {
      if (box->buttonRole(button) == QDialogButtonBox::AcceptRole) {
        release = button;
      } else if (box->buttonRole(button) == QDialogButtonBox::ActionRole) {
        update = button;
      }
    }
    QVERIFY(release && release->isVisible() && release->isEnabled());
    QCOMPARE(release->text(), QStringLiteral("Open Release Page"));
    bool disclosed = false;
    for (auto *label : dialog.findChildren<QLabel *>()) {
      disclosed |= label->isVisible() && label->text().contains(QStringLiteral("Update Now"));
    }
#if defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64) && QT_POINTER_SIZE == 8
    QVERIFY(disclosed);
    QVERIFY(update && update->isVisible() && !update->isDefault() && !update->autoDefault());
    QSignalSpy requested(&dialog, &UpdateDialog::updateRequested);
    update->click();
    QCOMPARE(requested.count(), 1);
#else
    QVERIFY(!disclosed);
    QVERIFY(!update);
#endif
  }

  void concealmentPreservesSource() {
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    SimpleMarkdownEditor editor(services);
    const auto destination = QStringLiteral("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
    const auto source = QStringLiteral("# Heading\n\n**bold** and `code`\n\n<b>literal</b>\n\n"
                                       "[label](%1)\n\n![image](%1)\n\n[ref]: %1\n\n%1\n\noutside")
                            .arg(destination);
    editor.setPlainText(source);
    editor.setReadOnly(true);
    auto cursor = editor.getTextEdit()->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor.getTextEdit()->setTextCursor(cursor);
    editor.resize(640, 360);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    const int bold = source.indexOf(QStringLiteral("**bold**"));
    const int code = source.indexOf(QStringLiteral("`code`"));
    QTRY_VERIFY(qAbs(rangeWidth(editor, 0, 2)) < 0.1);
    QTRY_VERIFY(qAbs(rangeWidth(editor, bold, bold + 2)) < 0.1);
    QTRY_VERIFY(qAbs(rangeWidth(editor, bold + 6, bold + 8)) < 0.1);
    QTRY_VERIFY(qAbs(rangeWidth(editor, code, code + 1)) < 0.1);
    QVERIFY(rangeWidth(editor, bold + 2, bold + 6) > 1);
    const int link = source.indexOf(destination);
    const int image = source.indexOf(destination, link + destination.size());
    const int reference = source.indexOf(destination, image + destination.size());
    const int raw = source.lastIndexOf(destination);
    QTRY_VERIFY(qAbs(rangeWidth(editor, link, link + destination.size())) < 0.1);
    for (const int start : {image, reference}) {
      QTRY_VERIFY(rangeWidth(editor, start, start + destination.size()) > 1);
      QTRY_VERIFY(rangeWidth(editor, start, start + destination.size()) + 1 <
                  rangeWidth(editor, raw, raw + destination.size()));
    }

    QTest::keyClicks(editor.getTextEdit(), "ignored");
    QCOMPARE(editor.toPlainText(), source);
    QVERIFY(!editor.isModified());
    QVERIFY(!editor.document()->isUndoAvailable());
  }

  void concealmentRespectsConfigPresetsAndLiveUpdates() {
    using Mode = MarkdownEditorConfig::ConcealmentMode;
    ThemeService theme(m_themeConfig);
    HookManager hooks;
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    services.registerService(&hooks);

    auto &mdConfig = m_config->getEditorConfig().getMarkdownEditorConfig();
    const auto destination = QStringLiteral("abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz");
    const auto source = QStringLiteral("# Heading\n\n**bold** and `code`\n\n[label](%1)\n\n"
                                       "![image](%1)\n\n[ref]: %1\n\n%1\n\noutside")
                            .arg(destination);
    const int bold = source.indexOf(QStringLiteral("**bold**"));
    const int code = source.indexOf(QStringLiteral("`code`"));
    const int link = source.indexOf(destination);
    const int image = source.indexOf(destination, link + destination.size());
    const int reference = source.indexOf(destination, image + destination.size());
    const int raw = source.lastIndexOf(destination);

    const auto matchesMode = [&](SimpleMarkdownEditor &p_editor, Mode p_mode) {
      const bool hidesMarkers = p_mode == Mode::Moderate || p_mode == Mode::Aggressive;
      const qreal headingWidth = rangeWidth(p_editor, 0, 2);
      const qreal boldOpenWidth = rangeWidth(p_editor, bold, bold + 2);
      const qreal boldCloseWidth = rangeWidth(p_editor, bold + 6, bold + 8);
      const qreal codeOpenWidth = rangeWidth(p_editor, code, code + 1);
      const qreal linkWidth = rangeWidth(p_editor, link, link + destination.size());
      const qreal imageWidth = rangeWidth(p_editor, image, image + destination.size());
      const qreal refWidth = rangeWidth(p_editor, reference, reference + destination.size());
      const qreal rawWidth = rangeWidth(p_editor, raw, raw + destination.size());
      if (rawWidth <= 1.0) {
        return false;
      }
      const auto markerOk = [&](qreal p_w) {
        return p_w >= 0.0 && (hidesMarkers ? qAbs(p_w) < 0.1 : p_w > 1.0);
      };
      if (!markerOk(headingWidth) || !markerOk(boldOpenWidth) || !markerOk(boldCloseWidth) ||
          !markerOk(codeOpenWidth)) {
        return false;
      }
      if (p_mode == Mode::None) {
        return qAbs(linkWidth - rawWidth) < 1.0 && qAbs(imageWidth - rawWidth) < 1.0 &&
               qAbs(refWidth - rawWidth) < 1.0;
      }
      if (p_mode == Mode::Passive) {
        return linkWidth > 1.0 && linkWidth + 1.0 < rawWidth && imageWidth > 1.0 &&
               imageWidth + 1.0 < rawWidth && refWidth > 1.0 && refWidth + 1.0 < rawWidth;
      }
      // Moderate and Aggressive hide inline link destinations and shorten image/reference URLs.
      return qAbs(linkWidth) < 0.1 && imageWidth > 1.0 && imageWidth + 1.0 < rawWidth &&
             refWidth > 1.0 && refWidth + 1.0 < rawWidth;
    };

    // Construction respects every configured preset; Literal always stays unconcealed.
    for (const auto mode : {Mode::None, Mode::Passive, Mode::Moderate, Mode::Aggressive}) {
      mdConfig.setConcealmentMode(mode);
      const int baselineHooks = hooks.actionCount(HookNames::ConfigEditorChanged);
      {
        SimpleMarkdownEditor concealed(services);
        SimpleMarkdownEditor literal(services, nullptr,
                                     SimpleMarkdownEditor::SourcePolicy::Literal);
        QCOMPARE(hooks.actionCount(HookNames::ConfigEditorChanged), baselineHooks + 1);
        for (auto *ed : {&concealed, &literal}) {
          ed->setPlainText(source);
          auto cursor = ed->getTextEdit()->textCursor();
          cursor.movePosition(QTextCursor::End);
          ed->getTextEdit()->setTextCursor(cursor);
          ed->resize(640, 360);
          ed->show();
          QVERIFY(QTest::qWaitForWindowExposed(ed));
        }
        QTRY_VERIFY(matchesMode(concealed, mode));
        QTRY_VERIFY(matchesMode(literal, Mode::None));

        // Distinguish Moderate (reveals bold markers on cursor entry) vs Aggressive (keeps hidden).
        if (mode == Mode::Moderate || mode == Mode::Aggressive) {
          auto cursor = concealed.getTextEdit()->textCursor();
          cursor.setPosition(bold + 3);
          concealed.getTextEdit()->setTextCursor(cursor);
          if (mode == Mode::Moderate) {
            QTRY_VERIFY(rangeWidth(concealed, bold, bold + 2) > 1.0);
          } else {
            QTRY_VERIFY(qAbs(rangeWidth(concealed, bold, bold + 2)) < 0.1);
          }
        }
      }
      // Destruction unregisters the hook cleanly.
      QCOMPARE(hooks.actionCount(HookNames::ConfigEditorChanged), baselineHooks);
      hooks.doAction(HookNames::ConfigEditorChanged);
    }

    // Live ConfigEditorChanged transitions update concealment while preserving editing state and
    // font size override; Literal remains unconcealed.
    mdConfig.setConcealmentMode(Mode::None);
    SimpleMarkdownEditor editor(services);
    SimpleMarkdownEditor literal(services, nullptr, SimpleMarkdownEditor::SourcePolicy::Literal);
    for (auto *ed : {&editor, &literal}) {
      ed->setPlainText(source);
      ed->resize(640, 360);
      ed->show();
      QVERIFY(QTest::qWaitForWindowExposed(ed));
    }
    auto *edit = editor.getTextEdit();
    auto cursor = edit->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral(" retained"));
    cursor.endEditBlock();
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral(" undone"));
    cursor.endEditBlock();
    edit->undo();
    cursor = edit->textCursor();
    cursor.setPosition(source.size());
    cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    edit->setTextCursor(cursor);
    const int pinnedSize = editor.editorFontPointSize() + 2;
    editor.setFontPointSize(pinnedSize);
    const QString expectedText = editor.toPlainText();
    const int undoSteps = editor.document()->availableUndoSteps();
    const int redoSteps = editor.document()->availableRedoSteps();

    QTRY_VERIFY(matchesMode(editor, Mode::None));
    for (const auto mode : {Mode::Passive, Mode::Moderate, Mode::Aggressive, Mode::None}) {
      mdConfig.setConcealmentMode(mode);
      hooks.doAction(HookNames::ConfigEditorChanged);
      QTRY_VERIFY(matchesMode(editor, mode));
      QTRY_VERIFY(matchesMode(literal, Mode::None));
      QCOMPARE(editor.toPlainText(), expectedText);
      QVERIFY(editor.isModified());
      QCOMPARE(editor.document()->availableUndoSteps(), undoSteps);
      QCOMPARE(editor.document()->availableRedoSteps(), redoSteps);
      QCOMPARE(edit->textCursor().position(), cursor.position());
      QCOMPARE(edit->textCursor().anchor(), cursor.anchor());
      QCOMPARE(editor.editorFontPointSize(), pinnedSize);
    }
  }

  void themeChangesPreserveEditingState_data() {
    QTest::addColumn<bool>("readOnly");
    QTest::addColumn<bool>("literalSource");
    QTest::newRow("editable") << false << false;
    QTest::newRow("read-only") << true << false;
    QTest::newRow("literal-editable") << false << true;
    QTest::newRow("literal-read-only") << true << true;
  }

  void themeChangesPreserveEditingState() {
    QFETCH(bool, readOnly);
    QFETCH(bool, literalSource);
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    SimpleMarkdownEditor editor(services, nullptr,
                                literalSource ? SimpleMarkdownEditor::SourcePolicy::Literal
                                              : SimpleMarkdownEditor::SourcePolicy::Concealed);
    const auto source = QStringLiteral("# Heading\n\n**bold**\n\nbody");
    editor.setText(source);
    editor.resize(640, 360);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    auto *edit = editor.getTextEdit();
    auto *doc = editor.document();
    auto cursor = edit->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral(" retained"));
    cursor.endEditBlock();
    cursor.beginEditBlock();
    cursor.insertText(QStringLiteral(" undone"));
    cursor.endEditBlock();
    edit->undo();
    cursor = edit->textCursor();
    cursor.setPosition(source.size());
    cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    edit->setTextCursor(cursor);
    editor.setReadOnly(readOnly);
    const int bold = source.indexOf(QStringLiteral("**bold**"));
    const auto markersMatchPolicy = [&]() {
      const auto width = rangeWidth(editor, bold, bold + 2);
      return literalSource ? width > 1 : qAbs(width) < 0.1;
    };
    QTRY_VERIFY(markersMatchPolicy());
    QVERIFY(doc->isUndoAvailable());
    QVERIFY(doc->isRedoAvailable());
    const auto text = editor.toPlainText();
    const int undoSteps = doc->availableUndoSteps();
    const int redoSteps = doc->availableRedoSteps();
    const auto lightColor = edit->palette().color(QPalette::Text);
    QColor darkColor;
    enum class ThemeChange { Dark, Refresh, Light };
    for (const auto change : {ThemeChange::Dark, ThemeChange::Refresh, ThemeChange::Light}) {
      switch (change) {
      case ThemeChange::Dark:
        theme.switchTheme(QStringLiteral("everforest-dark"));
        QTRY_VERIFY(edit->palette().color(QPalette::Text) != lightColor);
        darkColor = edit->palette().color(QPalette::Text);
        break;
      case ThemeChange::Refresh:
        theme.refreshCurrentTheme();
        QCOMPARE(edit->palette().color(QPalette::Text), darkColor);
        break;
      case ThemeChange::Light:
        theme.switchTheme(QStringLiteral("pure"));
        QTRY_COMPARE(edit->palette().color(QPalette::Text), lightColor);
        break;
      }

      QCOMPARE(editor.toPlainText(), text);
      QVERIFY(editor.isModified());
      QCOMPARE(doc->availableUndoSteps(), undoSteps);
      QCOMPARE(doc->availableRedoSteps(), redoSteps);
      QCOMPARE(edit->textCursor().position(), cursor.position());
      QCOMPARE(edit->textCursor().anchor(), cursor.anchor());
      QCOMPARE(editor.isReadOnly(), readOnly);
      QTRY_VERIFY(markersMatchPolicy());
    }

    editor.setReadOnly(false);
    edit->redo();
    QCOMPARE(editor.toPlainText(), text + QStringLiteral(" undone"));
    edit->undo();
    edit->undo();
    QCOMPARE(editor.toPlainText(), source);
    QVERIFY(!editor.isModified());
  }

  void fontSizeOverrideSurvivesThemeChanges() {
    QTemporaryDir tempAppData;
    QVERIFY(tempAppData.isValid());
    const QDir srcThemesDir(QDir(m_themeConfig.appDataPath).filePath(QStringLiteral("themes")));
    const QDir dstThemesDir(tempAppData.filePath(QStringLiteral("themes")));
    const auto copyTheme = [&](const QString &p_srcName, const QString &p_dstName) {
      const QDir srcDir(srcThemesDir.filePath(p_srcName));
      const QString dstPath = dstThemesDir.filePath(p_dstName);
      QVERIFY(QDir().mkpath(dstPath));
      const auto entries = srcDir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
      QVERIFY(!entries.isEmpty());
      for (const auto &entry : entries) {
        QVERIFY(QFile::copy(entry.absoluteFilePath(), QDir(dstPath).filePath(entry.fileName())));
      }
    };
    copyTheme(QStringLiteral("pure"), QStringLiteral("pure"));
    copyTheme(QStringLiteral("everforest-dark"), QStringLiteral("everforest-dark"));
    copyTheme(QStringLiteral("aurora-light"), QStringLiteral("larger-base-light"));
    {
      const QString editorThemePath =
          QDir(dstThemesDir.filePath(QStringLiteral("larger-base-light")))
              .filePath(QStringLiteral("text-editor.theme"));
      QFile themeFile(editorThemePath);
      QVERIFY(themeFile.open(QIODevice::ReadOnly));
      QJsonParseError parseError;
      QJsonDocument doc = QJsonDocument::fromJson(themeFile.readAll(), &parseError);
      themeFile.close();
      QCOMPARE(parseError.error, QJsonParseError::NoError);
      QJsonObject root = doc.object();
      QJsonObject mdStyles = root.value(QStringLiteral("markdown-editor-styles")).toObject();
      QJsonObject textStyle = mdStyles.value(QStringLiteral("Text")).toObject();
      textStyle.insert(QStringLiteral("font-size"), 14);
      mdStyles.insert(QStringLiteral("Text"), textStyle);
      root.insert(QStringLiteral("markdown-editor-styles"), mdStyles);
      doc.setObject(root);
      QVERIFY(themeFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
      QVERIFY(themeFile.write(doc.toJson(QJsonDocument::Indented)) > 0);
    }
    ThemeServiceConfig localThemeConfig = m_themeConfig;
    localThemeConfig.appDataPath = tempAppData.path();
    ThemeService theme(localThemeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    SimpleMarkdownEditor editor(services);
    SimpleMarkdownEditor peer(services);
    const auto source = QStringLiteral("# Heading\n\nbody");
    editor.setPlainText(source);
    peer.setPlainText(source);
    editor.resize(640, 360);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    auto *edit = editor.getTextEdit();
    auto cursor = edit->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(QStringLiteral(" retained"));
    cursor.setPosition(source.size());
    cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
    edit->setTextCursor(cursor);
    const auto text = editor.toPlainText();
    const int undoSteps = editor.document()->availableUndoSteps();
    const auto headingSize = [](SimpleMarkdownEditor &p_editor) {
      for (const auto &range : p_editor.document()->firstBlock().layout()->formats()) {
        if (range.start <= 2 && range.start + range.length > 2 &&
            range.format.fontPointSize() > 0) {
          return range.format.fontPointSize();
        }
      }
      return qreal(0);
    };
    QTRY_VERIFY(headingSize(editor) > 0);
    const auto baseSize = editor.editorFontPointSize();
    const auto baseHeadingSize = headingSize(editor);
    editor.setFontPointSize(baseSize + 3);
    QTRY_COMPARE(edit->font().pointSize(), baseSize + 3);
    QTRY_COMPARE(edit->viewport()->font().pointSize(), baseSize + 3);
    QCOMPARE(edit->viewport()->font().family(), edit->font().family());
    QTRY_COMPARE(headingSize(editor), baseHeadingSize + 3);
    QCOMPARE(peer.editorFontPointSize(), baseSize);
    editor.setFontPointSize(baseSize + 3);
    QCOMPARE(editor.editorFontPointSize(), baseSize + 3);
    editor.setFontPointSize(1);
    QCOMPARE(editor.editorFontPointSize(), 2);
    QTRY_COMPARE(edit->viewport()->font().pointSize(), 2);
    editor.setFontPointSize(0);
    QCOMPARE(editor.editorFontPointSize(), baseSize);
    QTRY_COMPARE(edit->viewport()->font().pointSize(), baseSize);
    QTRY_COMPARE(headingSize(editor), baseHeadingSize);
    // Setting the current size must still pin it when the next theme has a different base.
    editor.setFontPointSize(baseSize);
    editor.setReadOnly(true);
    bool sawDifferentPeerBase = false;
    for (const auto &name :
         {QStringLiteral("larger-base-light"), QStringLiteral("everforest-dark")}) {
      theme.switchTheme(name);
      theme.refreshCurrentTheme();
      if (name == QLatin1String("larger-base-light")) {
        QTRY_VERIFY(peer.editorFontPointSize() != baseSize);
        sawDifferentPeerBase = true;
      }
      QTRY_COMPARE(edit->font().pointSize(), baseSize);
      QTRY_COMPARE(edit->viewport()->font().pointSize(), baseSize);
      QCOMPARE(edit->viewport()->font().family(), edit->font().family());
      const QColor placeholder = edit->viewport()->palette().color(QPalette::PlaceholderText);
      const QColor textColor = edit->palette().color(QPalette::Text);
      QCOMPARE(placeholder.rgb(), textColor.rgb());
      QCOMPARE(placeholder.alpha(), 128);
      QTRY_VERIFY(headingSize(peer) > 0);
      QTRY_COMPARE(headingSize(editor), headingSize(peer) + baseSize - peer.editorFontPointSize());
      QCOMPARE(editor.toPlainText(), text);
      QCOMPARE(editor.document()->availableUndoSteps(), undoSteps);
      QCOMPARE(edit->textCursor().position(), cursor.position());
      QCOMPARE(edit->textCursor().anchor(), cursor.anchor());
      QVERIFY(editor.isReadOnly());
      QVERIFY(editor.isModified());
    }
    QVERIFY(sawDifferentPeerBase);
    editor.setFontPointSize(0);
    QCOMPARE(editor.editorFontPointSize(), peer.editorFontPointSize());
    editor.setReadOnly(false);
    edit->undo();
    QCOMPARE(editor.toPlainText(), source);
    QVERIFY(!editor.isModified());
    edit->redo();
    QCOMPARE(editor.toPlainText(), text);
  }

  void formattingShortcutsFollowFocusAndReadOnly() {
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    auto *first = new SimpleMarkdownEditor(services, &host);
    auto *second = new SimpleMarkdownEditor(services, &host);
    layout->addWidget(first);
    layout->addWidget(second);
    first->setPlainText(QStringLiteral("first"));
    second->setPlainText(QStringLiteral("second"));
    host.resize(640, 360);
    host.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host));
    host.activateWindow();
    QApplication::setActiveWindow(&host);
    first->getTextEdit()->setFocus();
    first->getTextEdit()->selectAll();
    QTRY_VERIFY(first->getTextEdit()->hasFocus());
    QTest::keySequence(first->getTextEdit(), QKeySequence(QStringLiteral("Ctrl+B")));
    QCOMPARE(first->toPlainText(), QStringLiteral("**first**"));
    QCOMPARE(second->toPlainText(), QStringLiteral("second"));
    QTest::keySequence(first->getTextEdit(), QKeySequence::Undo);
    QCOMPARE(first->toPlainText(), QStringLiteral("first"));

    second->getTextEdit()->setFocus();
    second->getTextEdit()->selectAll();
    QTRY_VERIFY(second->getTextEdit()->hasFocus());
    QTest::keySequence(second->getTextEdit(), QKeySequence(QStringLiteral("Ctrl+G, M")));
    QCOMPARE(second->toPlainText(), QStringLiteral("==second=="));
    QCOMPARE(first->toPlainText(), QStringLiteral("first"));
    second->setReadOnly(true);
    QTest::keySequence(second->getTextEdit(), QKeySequence(QStringLiteral("Ctrl+B")));
    QCOMPARE(second->toPlainText(), QStringLiteral("==second=="));
    QCOMPARE(first->toPlainText(), QStringLiteral("first"));
    second->getTextEdit()->setReadOnly(false);
    second->setPlainText(QStringLiteral("heading"));
    QTest::keySequence(second->getTextEdit(), QKeySequence(QStringLiteral("Ctrl+3")));
    QCOMPARE(second->toPlainText(), QStringLiteral("### heading"));
    QTest::keySequence(second->getTextEdit(), QKeySequence(QStringLiteral("Ctrl+7")));
    QCOMPARE(second->toPlainText(), QStringLiteral("heading"));
  }

  void formattingShortcutsRespectConfiguredBindings() {
    auto configured = m_editorConfig;
    auto core = configured.value(QStringLiteral("core")).toObject();
    auto shortcuts = core.value(QStringLiteral("shortcuts")).toObject();
    shortcuts.insert(QStringLiteral("TypeBold"), QStringLiteral("Ctrl+Alt+B"));
    shortcuts.insert(QStringLiteral("TypeItalic"), QString());
    core.insert(QStringLiteral("shortcuts"), shortcuts);
    configured.insert(QStringLiteral("core"), core);
    m_config->getEditorConfig().fromJson(configured);
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    SimpleMarkdownEditor editor(services);
    editor.setPlainText(QStringLiteral("custom"));
    editor.resize(640, 240);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));
    editor.activateWindow();
    QApplication::setActiveWindow(&editor);
    editor.getTextEdit()->setFocus();
    editor.getTextEdit()->selectAll();
    QTRY_VERIFY(editor.getTextEdit()->hasFocus());
    QTest::keySequence(editor.getTextEdit(), QKeySequence(QStringLiteral("Ctrl+B")));
    QTest::keySequence(editor.getTextEdit(), QKeySequence(QStringLiteral("Ctrl+I")));
    QCOMPARE(editor.toPlainText(), QStringLiteral("custom"));
    QTest::keySequence(editor.getTextEdit(), QKeySequence(QStringLiteral("Ctrl+Alt+B")));
    QCOMPARE(editor.toPlainText(), QStringLiteral("**custom**"));
  }

  void placeholderAlignsWithFirstBlock() {
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    SimpleMarkdownEditor editor(services);
    editor.resize(360, 160);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    auto *edit = editor.getTextEdit();
    edit->setPlaceholderText(QStringLiteral("MMMMMM"));
    QCOMPARE(edit->placeholderText(), QStringLiteral("MMMMMM"));
    QVERIFY(static_cast<QTextEdit *>(edit)->placeholderText().isEmpty());

    const QRectF firstBlockRect =
        edit->document()->documentLayout()->blockBoundingRect(edit->document()->firstBlock());
    QCOMPARE(firstBlockRect.top(), qreal(0));

    // Capture the empty viewport with placeholder vs. without placeholder to measure painted y.
    auto *vp = edit->viewport();
    const QImage withPlaceholder = vp->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    edit->setPlaceholderText(QString());
    const QImage withoutPlaceholder = vp->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    QCOMPARE(withPlaceholder.size(), withoutPlaceholder.size());

    int minY = withPlaceholder.height();
    int maxY = -1;
    for (int y = 0; y < withPlaceholder.height(); ++y) {
      for (int x = 0; x < withPlaceholder.width(); ++x) {
        if (withPlaceholder.pixel(x, y) != withoutPlaceholder.pixel(x, y)) {
          minY = qMin(minY, y);
          maxY = qMax(maxY, y);
        }
      }
    }
    QVERIFY(maxY >= minY);
    const qreal dpr = vp->devicePixelRatioF();
    const qreal logicalBottom = (maxY + 1) / dpr;
    // Placeholder glyphs must fit within the first block's height (not shifted down by margin).
    QVERIFY2(logicalBottom <= firstBlockRect.bottom() + 1.0,
             qPrintable(QStringLiteral("placeholder bottom %1 exceeded first block bottom %2")
                            .arg(logicalBottom)
                            .arg(firstBlockRect.bottom())));
  }

  void linkInsertRespectsDocumentContextAndInsertionGuard() {
    ThemeService theme(m_themeConfig);
    NotebookCoreService notebooks(m_context);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    services.registerService(&notebooks);
    auto mdJson = m_config->getEditorConfig().getMarkdownEditorConfig().toJson();
    mdJson[QStringLiteral("prependDotInRelativeLink")] = true;
    m_config->getEditorConfig().getMarkdownEditorConfig().fromJson(mdJson);

    const QString baseDir = m_directory->filePath(QStringLiteral("link_base"));
    const QString nbId = notebooks.createNotebook(
        baseDir, QStringLiteral("{\"name\":\"SimpleMD\"}"), NotebookType::Bundled);
    QVERIFY(!nbId.isEmpty());
    const auto closeNb = qScopeGuard([&]() { notebooks.closeNotebook(nbId); });
    const QString subDir = QDir(baseDir).filePath(QStringLiteral("sub"));
    QVERIFY(QDir().mkpath(subDir));
    const QString targetPath = QDir(subDir).filePath(QStringLiteral("doc.md"));
    QFile targetFile(targetPath);
    QVERIFY(targetFile.open(QIODevice::WriteOnly));
    targetFile.close();

    SimpleMarkdownEditor editor(services);
    editor.setDocumentContext(nbId, baseDir);
    editor.resize(640, 240);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    auto *toolBar = editor.findChild<QToolBar *>(QStringLiteral("simpleMarkdownToolBar"));
    QVERIFY(toolBar);
    QAction *linkAction = nullptr;
    for (auto *action : toolBar->actions()) {
      if (action->property("iconName").toString() == QLatin1String("type_link_editor.svg")) {
        linkAction = action;
        break;
      }
    }
    QVERIFY(linkAction);

    const auto runLinkDialog = [&](const QString &p_url, const QString &p_text) {
      bool accepted = false;
      QTimer::singleShot(0, &editor, [&]() {
        QPointer<LinkInsertDialog> dialog;
        const auto ensureClosed = qScopeGuard([&]() {
          if (!accepted && dialog) {
            dialog->reject();
          }
        });
        QVERIFY(QTest::qWaitFor([&]() {
          for (auto *w : QApplication::topLevelWidgets()) {
            if (auto *d = qobject_cast<LinkInsertDialog *>(w); d && d->isVisible()) {
              dialog = d;
              return true;
            }
          }
          return false;
        }));
        auto *urlInput = dialog->findChild<LocationInputWithBrowseButton *>();
        QVERIFY(urlInput);
        auto *urlEdit = urlInput->findChild<QLineEdit *>();
        QVERIFY(urlEdit);
        urlEdit->setText(p_url);
        const auto lineEdits = dialog->findChildren<QLineEdit *>();
        for (auto *edit : lineEdits) {
          if (edit != urlEdit) {
            edit->setText(p_text);
            break;
          }
        }
        auto *box = dialog->findChild<QDialogButtonBox *>();
        QVERIFY(box);
        auto *okBtn = box->button(QDialogButtonBox::Ok);
        QVERIFY(okBtn && okBtn->isEnabled());
        accepted = true;
        okBtn->click();
      });
      linkAction->trigger();
      QVERIFY(accepted);
    };

    runLinkDialog(targetPath, QStringLiteral("Doc"));
    QCOMPARE(editor.toPlainText(), QStringLiteral("[Doc](./sub/doc.md)"));

    bool allowInsert = false;
    editor.setInsertionGuardFactory([&allowInsert]() -> std::function<bool()> {
      return [&allowInsert]() { return allowInsert; };
    });
    runLinkDialog(QStringLiteral("https://example.com"), QStringLiteral("Blocked"));
    QCOMPARE(editor.toPlainText(), QStringLiteral("[Doc](./sub/doc.md)"));
  }

  void linkHandling_data() {
    QTest::addColumn<bool>("readOnly");
    QTest::newRow("editable") << false;
    QTest::newRow("read-only") << true;
  }

  void linkHandling() {
    QFETCH(bool, readOnly);
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());

    const QString baseDir = m_directory->filePath(readOnly ? QStringLiteral("link_handling_ro")
                                                           : QStringLiteral("link_handling_rw"));
    const QString subDir = QDir(baseDir).filePath(QStringLiteral("sub"));
    QVERIFY(QDir().mkpath(subDir));
    const QString localTarget = QDir(subDir).filePath(QStringLiteral("my doc.md"));
    QFile targetFile(localTarget);
    QVERIFY(targetFile.open(QIODevice::WriteOnly));
    targetFile.close();

    SimpleMarkdownEditor editor(services);
    editor.setDocumentContext(QString(), baseDir);
    const QString missingPath = QDir(subDir).filePath(QStringLiteral("missing file.md"));
    const QString missingFileUrl = QString::fromUtf8(QUrl::fromLocalFile(missingPath).toEncoded());
    const QString missingFileUrlWithFrag = missingFileUrl + QStringLiteral("#sec%203");
    const QString encodedAbsExisting =
        QDir::cleanPath(localTarget).replace(QLatin1Char(' '), QStringLiteral("%20")) +
        QStringLiteral("#sec%204");
    const QString encodedAbsMissing =
        QDir::cleanPath(missingPath).replace(QLatin1Char(' '), QStringLiteral("%20")) +
        QStringLiteral("#sec%205");
    const QString source =
        QStringLiteral("See [web](https://example.com/a%20b#sec%201)\n\n"
                       "And [local](sub/my%20doc.md#sec%202)\n\n"
                       "And [missing](%1)\n\n"
                       "And [missingFrag](%2)\n\n"
                       "And [absExist](%3)\n\n"
                       "And [absMiss](%4)\n\n"
                       "And [anchor](#heading)\n\nplain")
            .arg(missingFileUrl, missingFileUrlWithFrag, encodedAbsExisting, encodedAbsMissing);
    editor.setPlainText(source);
    editor.setReadOnly(readOnly);
    editor.resize(720, 600);
    editor.show();
    QVERIFY(QTest::qWaitForWindowExposed(&editor));

    auto *highlighter = editor.getHighlighter();
    QSignalSpy highlighted(highlighter, &vte::MarkdownHighlighter::highlightCompleted);
    highlighter->updateHighlight();
    QTRY_COMPARE(highlighter->getLinks().size(), 7);

    auto *textEdit = editor.getTextEdit();
    auto *viewport = textEdit->viewport();
    QSignalSpy activated(&editor, &SimpleMarkdownEditor::linkActivated);

    const auto pointAt = [&](int p_pos) {
      auto cursor = textEdit->textCursor();
      cursor.setPosition(p_pos);
      return textEdit->cursorRect(cursor).center();
    };

    const int webPos = source.indexOf(QStringLiteral("web")) + 1;
    const int localPos = source.indexOf(QStringLiteral("local")) + 1;
    const int missingPos = source.indexOf(QStringLiteral("[missing]")) + 2;
    const int missingFragPos = source.indexOf(QStringLiteral("[missingFrag]")) + 2;
    const int absExistPos = source.indexOf(QStringLiteral("[absExist]")) + 2;
    const int absMissPos = source.indexOf(QStringLiteral("[absMiss]")) + 2;
    const int anchorPos = source.indexOf(QStringLiteral("anchor")) + 1;
    const int plainPos = source.indexOf(QStringLiteral("plain")) + 1;

    // Plain click without Ctrl does not activate links.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, pointAt(webPos));
    QVERIFY(activated.isEmpty());

    // Ctrl+Click on non-link text does not activate links.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, pointAt(plainPos));
    QVERIFY(activated.isEmpty());

    // Ctrl+Click on external, relative, and anchor links emits CtrlClick with raw destinations.
    QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, pointAt(webPos));
    QCOMPARE(activated.size(), 1);
    QCOMPARE(activated.last().at(0).toString(),
             QStringLiteral("https://example.com/a%20b#sec%201"));
    QCOMPARE(activated.last().at(1).value<SimpleMarkdownEditor::LinkActivationType>(),
             SimpleMarkdownEditor::LinkActivationType::CtrlClick);

    QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, pointAt(localPos));
    QCOMPARE(activated.size(), 2);
    QCOMPARE(activated.last().at(0).toString(), QStringLiteral("sub/my%20doc.md#sec%202"));
    QCOMPARE(activated.last().at(1).value<SimpleMarkdownEditor::LinkActivationType>(),
             SimpleMarkdownEditor::LinkActivationType::CtrlClick);

    QTest::mouseClick(viewport, Qt::LeftButton, Qt::ControlModifier, pointAt(anchorPos));
    QCOMPARE(activated.size(), 3);
    QCOMPARE(activated.last().at(0).toString(), QStringLiteral("#heading"));
    QCOMPARE(activated.last().at(1).value<SimpleMarkdownEditor::LinkActivationType>(),
             SimpleMarkdownEditor::LinkActivationType::CtrlClick);

    // Ctrl+drag across a link selects text instead of activating the link.
    const QPoint dragStart = pointAt(webPos);
    const QPoint dragEnd = dragStart + QPoint(QApplication::startDragDistance() + 20, 0);
    QTest::mousePress(viewport, Qt::LeftButton, Qt::ControlModifier, dragStart);
    QTest::mouseMove(viewport, dragEnd);
    QTest::mouseRelease(viewport, Qt::LeftButton, Qt::ControlModifier, dragEnd);
    QCOMPARE(activated.size(), 3);

    // Clear any selection from the drag before testing context menus.
    auto clearCursor = textEdit->textCursor();
    clearCursor.clearSelection();
    textEdit->setTextCursor(clearCursor);

    const auto runContextMenu = [&](const QPoint &p_pos, const QString &p_actionText,
                                    bool &p_hasOpen, bool &p_hasCopy) {
      bool inspected = false;
      p_hasOpen = false;
      p_hasCopy = false;
      QTimer driver;
      connect(&driver, &QTimer::timeout, &editor, [&]() {
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        if (!menu) {
          return;
        }
        driver.stop();
        inspected = true;
        QAction *selected = nullptr;
        for (auto *action : menu->actions()) {
          p_hasOpen |= action->text() == QStringLiteral("Open Link") && action->isEnabled();
          p_hasCopy |= action->text() == QStringLiteral("Copy Link") && action->isEnabled();
          if (!p_actionText.isEmpty() && action->text() == p_actionText) {
            selected = action;
          }
        }
        if (selected) {
          QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                            menu->actionGeometry(selected).center());
        } else {
          menu->close();
        }
      });
      driver.start(10);
      QContextMenuEvent event(QContextMenuEvent::Mouse, p_pos, viewport->mapToGlobal(p_pos));
      QCoreApplication::sendEvent(viewport, &event);
      QVERIFY(inspected);
    };

    // Context menu on non-link text omits link actions.
    bool hasOpen = false;
    bool hasCopy = false;
    runContextMenu(pointAt(plainPos), QString(), hasOpen, hasCopy);
    QVERIFY(!hasOpen);
    QVERIFY(!hasCopy);

    // Context menu on a link with an active selection omits link actions.
    const QPoint webPoint = pointAt(webPos);
    auto selCursor = textEdit->textCursor();
    selCursor.setPosition(webPos - 1);
    selCursor.setPosition(webPos + 2, QTextCursor::KeepAnchor);
    textEdit->setTextCursor(selCursor);
    runContextMenu(webPoint, QString(), hasOpen, hasCopy);
    QVERIFY(!hasOpen);
    QVERIFY(!hasCopy);
    selCursor.clearSelection();
    textEdit->setTextCursor(selCursor);

    // Context menu "Open Link" emits ContextMenu activation type.
    runContextMenu(pointAt(webPos), QStringLiteral("Open Link"), hasOpen, hasCopy);
    QVERIFY(hasOpen);
    QVERIFY(hasCopy);
    QCOMPARE(activated.size(), 4);
    QCOMPARE(activated.last().at(0).toString(),
             QStringLiteral("https://example.com/a%20b#sec%201"));
    QCOMPARE(activated.last().at(1).value<SimpleMarkdownEditor::LinkActivationType>(),
             SimpleMarkdownEditor::LinkActivationType::ContextMenu);

    // Context menu "Copy Link" copies external URL with fragment.
    runContextMenu(pointAt(webPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    QCOMPARE(QApplication::clipboard()->text(),
             QStringLiteral("https://example.com/a%20b#sec%201"));

    // Context menu "Copy Link" copies document-relative existing local file + fragment as file:
    // URL.
    runContextMenu(pointAt(localPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    const QMimeData *mimeData = QApplication::clipboard()->mimeData();
    QVERIFY(mimeData && mimeData->hasUrls());
    QCOMPARE(mimeData->urls().size(), 1);
    const QUrl copiedLocalUrl = mimeData->urls().first();
    QVERIFY(copiedLocalUrl.isLocalFile());
    QCOMPARE(QDir::cleanPath(copiedLocalUrl.toLocalFile()), QDir::cleanPath(localTarget));
    QCOMPARE(copiedLocalUrl.fragment(), QStringLiteral("sec 2"));
    QVERIFY(QApplication::clipboard()->text().startsWith(QStringLiteral("file:")));
    QVERIFY(QApplication::clipboard()->text().endsWith(QStringLiteral("#sec%202")));

    // Context menu "Copy Link" preserves file: scheme for missing local-file URLs without fragment.
    runContextMenu(pointAt(missingPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    const QMimeData *missingMime = QApplication::clipboard()->mimeData();
    QVERIFY(missingMime && missingMime->hasUrls());
    QCOMPARE(missingMime->urls().size(), 1);
    const QUrl copiedMissingUrl = missingMime->urls().first();
    QCOMPARE(copiedMissingUrl.scheme(), QStringLiteral("file"));
    QVERIFY(copiedMissingUrl.isLocalFile());
    QCOMPARE(QDir::cleanPath(copiedMissingUrl.toLocalFile()), QDir::cleanPath(missingPath));
    QVERIFY(copiedMissingUrl.fragment().isEmpty());
    QVERIFY(QApplication::clipboard()->text().startsWith(QStringLiteral("file:")));

    // Context menu "Copy Link" preserves file: scheme and fragment for missing local-file URLs.
    runContextMenu(pointAt(missingFragPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    const QMimeData *missingFragMime = QApplication::clipboard()->mimeData();
    QVERIFY(missingFragMime && missingFragMime->hasUrls());
    QCOMPARE(missingFragMime->urls().size(), 1);
    const QUrl copiedMissingFragUrl = missingFragMime->urls().first();
    QCOMPARE(copiedMissingFragUrl.scheme(), QStringLiteral("file"));
    QVERIFY(copiedMissingFragUrl.isLocalFile());
    QCOMPARE(QDir::cleanPath(copiedMissingFragUrl.toLocalFile()), QDir::cleanPath(missingPath));
    QCOMPARE(copiedMissingFragUrl.fragment(), QStringLiteral("sec 3"));
    QVERIFY(QApplication::clipboard()->text().startsWith(QStringLiteral("file:")));
    QVERIFY(QApplication::clipboard()->text().endsWith(QStringLiteral("#sec%203")));

    // Context menu "Copy Link" decodes encoded absolute paths for existing and missing files.
    runContextMenu(pointAt(absExistPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    const QMimeData *absExistMime = QApplication::clipboard()->mimeData();
    QVERIFY(absExistMime && absExistMime->hasUrls());
    QCOMPARE(absExistMime->urls().size(), 1);
    const QUrl copiedAbsExistUrl = absExistMime->urls().first();
    QCOMPARE(copiedAbsExistUrl.scheme(), QStringLiteral("file"));
    QVERIFY(copiedAbsExistUrl.isLocalFile());
    QCOMPARE(QDir::cleanPath(copiedAbsExistUrl.toLocalFile()), QDir::cleanPath(localTarget));
    QCOMPARE(copiedAbsExistUrl.fragment(), QStringLiteral("sec 4"));
    QVERIFY(QApplication::clipboard()->text().startsWith(QStringLiteral("file:")));
    QVERIFY(QApplication::clipboard()->text().endsWith(QStringLiteral("#sec%204")));

    runContextMenu(pointAt(absMissPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    const QMimeData *absMissMime = QApplication::clipboard()->mimeData();
    QVERIFY(absMissMime && absMissMime->hasUrls());
    QCOMPARE(absMissMime->urls().size(), 1);
    const QUrl copiedAbsMissUrl = absMissMime->urls().first();
    QCOMPARE(copiedAbsMissUrl.scheme(), QStringLiteral("file"));
    QVERIFY(copiedAbsMissUrl.isLocalFile());
    QCOMPARE(QDir::cleanPath(copiedAbsMissUrl.toLocalFile()), QDir::cleanPath(missingPath));
    QCOMPARE(copiedAbsMissUrl.fragment(), QStringLiteral("sec 5"));
    QVERIFY(QApplication::clipboard()->text().startsWith(QStringLiteral("file:")));
    QVERIFY(QApplication::clipboard()->text().endsWith(QStringLiteral("#sec%205")));

    // Context menu "Copy Link" copies self-anchor link.
    runContextMenu(pointAt(anchorPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("#heading"));

    // Without document base dir, copying a relative link preserves raw text (never CWD-resolved).
    editor.setDocumentContext(QString());
    runContextMenu(pointAt(localPos), QStringLiteral("Copy Link"), hasOpen, hasCopy);
    QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("sub/my%20doc.md#sec%202"));

    // Source text and modified state are never altered by link interactions.
    QCOMPARE(editor.toPlainText(), source);
    QVERIFY(!editor.isModified());
  }

  void toolbarHasSeparatorAfterCheckedTodoList() {
    ThemeService theme(m_themeConfig);
    ServiceLocator services;
    services.registerService(&theme);
    services.registerService(m_config.get());
    SimpleMarkdownEditor editor(services);
    auto *toolBar = editor.findChild<QToolBar *>();
    QVERIFY(toolBar != nullptr);
    const QList<QAction *> actions = toolBar->actions();
    int checkedTodoIdx = -1;
    for (int i = 0; i < actions.size(); ++i) {
      if (actions[i]->property("iconName").toString() ==
          QStringLiteral("type_checked_todo_list_editor.svg")) {
        checkedTodoIdx = i;
        break;
      }
    }
    QVERIFY(checkedTodoIdx >= 0);
    QVERIFY(checkedTodoIdx + 1 < actions.size());
    QVERIFY(actions[checkedTodoIdx + 1]->isSeparator());
  }

private:
  VxCoreContextHandle m_context = nullptr;
  std::unique_ptr<QTemporaryDir> m_directory;
  QList<QPair<QByteArray, QByteArray>> m_environment;
  QStringList m_searchPaths;
  std::unique_ptr<ConfigCoreService> m_configCore;
  std::unique_ptr<ConfigMgr2> m_config;
  QJsonObject m_editorConfig;
  ThemeServiceConfig m_themeConfig;
  QPalette m_palette;
};

QTEST_MAIN(TestSimpleMarkdownEditor)
#include "test_simplemarkdowneditor.moc"
