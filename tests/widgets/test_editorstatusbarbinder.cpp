#include <QApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QTextCursor>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtTest>

#include <vtextedit/global.h>
#include <vtextedit/vtextedit.h>
#include <vtextedit/vtexteditor.h>

#include <widgets/editors/editorstatusbarbinder.h>
#include <widgets/editors/statusbar.h>

using namespace vnotex;

namespace tests {

// Verifies EditorStatusBarBinder wires a real vte::VTextEditor's signals to a
// column-based StatusBar: cursor/syntax label updates, spellcheck menu rebuild,
// and Vi input-mode widget mounting.
class TestEditorStatusBarBinder : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void testInitialSyncAndCursorUpdate();
  void testSyntaxUpdate();
  void testSpellCheckMenuRebuild();
  void testViWidgetMountOnInputModeChange();
  void testViSearchWithTransientMessages_data();
  void testViSearchWithTransientMessages();
  void testBuildDefWithNullEditor();

private:
  // First column QLabel whose text contains p_needle (order-independent).
  static QLabel *labelContaining(StatusBar &p_bar, const QString &p_needle) {
    const auto labels = p_bar.findChildren<QLabel *>();
    for (auto *l : labels) {
      if (l->objectName() == QStringLiteral("StatusBarMessageLabel")) {
        continue;
      }
      if (l->text().contains(p_needle)) {
        return l;
      }
    }
    return nullptr;
  }
};

void TestEditorStatusBarBinder::initTestCase() {
  // Initialize the KSyntaxHighlighting repository so setSyntax() is safe.
  vte::VTextEditor::addSyntaxCustomSearchPaths(QStringList());
}

void TestEditorStatusBarBinder::testInitialSyncAndCursorUpdate() {
  vte::VTextEditor editor(nullptr, nullptr);
  EditorStatusBarBinder binder;
  auto def = binder.buildDef(&editor);
  StatusBar bar(def);
  binder.attach(&editor, &bar);

  // Initial cursor label shows the position.
  QVERIFY(labelContaining(bar, QStringLiteral("Line:")) != nullptr);

  editor.setText(QStringLiteral("aaa\nbbb\nccc"));
  auto *te = editor.getTextEdit();
  QTextCursor c = te->textCursor();
  c.movePosition(QTextCursor::End);
  te->setTextCursor(c);

  QVERIFY(labelContaining(bar, QStringLiteral("Line: 3")) != nullptr);
}

void TestEditorStatusBarBinder::testSyntaxUpdate() {
  vte::VTextEditor editor(nullptr, nullptr);
  EditorStatusBarBinder binder;
  auto def = binder.buildDef(&editor);
  StatusBar bar(def);
  binder.attach(&editor, &bar);

  editor.setSyntax(QStringLiteral("cpp"));
  // setSyntax normalizes unknown names to "plaintext"; the label must reflect
  // whatever getSyntax() resolves to, upper-cased.
  const QString expected = editor.getSyntax().toUpper();
  QVERIFY(!expected.isEmpty());
  QVERIFY(labelContaining(bar, expected) != nullptr);
}

void TestEditorStatusBarBinder::testSpellCheckMenuRebuild() {
  vte::VTextEditor editor(nullptr, nullptr);
  EditorStatusBarBinder binder;
  auto def = binder.buildDef(&editor);
  StatusBar bar(def);
  binder.attach(&editor, &bar);

  // The single QToolButton is the spellcheck menu.
  auto *btn = bar.findChild<QToolButton *>();
  QVERIFY(btn && btn->menu());

  editor.setSpellCheckEnabled(true);
  const auto acts = btn->menu()->actions();
  QVERIFY(acts.size() >= 2);
  // Item 0 = "Enable Spell Check", now checked.
  QVERIFY(acts.at(0)->isChecked());
}

void TestEditorStatusBarBinder::testViWidgetMountOnInputModeChange() {
  vte::VTextEditor editor(nullptr, nullptr);
  EditorStatusBarBinder binder;
  auto def = binder.buildDef(&editor);
  StatusBar bar(def);
  binder.attach(&editor, &bar);

  editor.setInputMode(vte::ViMode);

  auto viWidget = editor.inputModeStatusWidget();
  QVERIFY(!viWidget.isNull());
  QVERIFY(bar.isAncestorOf(viWidget.data()));

  // Leaving Vi mode detaches the widget from the bar.
  editor.setInputMode(vte::NormalMode);
  QVERIFY(!bar.isAncestorOf(viWidget.data()));

  // Even if another host keeps the old widget alive it no longer owns this bar.
  bar.showMessage(QStringLiteral("new mode"), 0);
  viWidget->setProperty("vteInputModePromptActive", true);
  QVERIFY(bar.isMessageVisible());
}

void TestEditorStatusBarBinder::testViSearchWithTransientMessages_data() {
  QTest::addColumn<bool>("backwards");
  QTest::addColumn<bool>("accept");
  QTest::newRow("slash-enter") << false << true;
  QTest::newRow("shift-slash-escape") << true << false;
}

void TestEditorStatusBarBinder::testViSearchWithTransientMessages() {
  QFETCH(bool, backwards);
  QFETCH(bool, accept);
  QWidget window;
  QVBoxLayout layout(&window);
  vte::VTextEditor editor(nullptr, nullptr);
  EditorStatusBarBinder binder;
  StatusBar bar(binder.buildDef(&editor));
  binder.attach(&editor, &bar);
  layout.addWidget(&editor);
  layout.addWidget(&bar);
  editor.setInputMode(vte::ViMode);
  const QString text = QStringLiteral("hit start hit");
  editor.setText(text);
  auto *te = editor.getTextEdit();
  auto cursor = te->textCursor();
  const int origin = 4;
  cursor.setPosition(origin);
  te->setTextCursor(cursor);
  window.resize(900, 320);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  window.activateWindow();
  te->setFocus();
  QTRY_VERIFY(te->hasFocus());

  const auto viWidget = editor.inputModeStatusWidget();
  QVERIFY(viWidget && viWidget->isVisible());
  auto *prompt = viWidget->findChild<QLineEdit *>();
  QVERIFY(prompt);
  bar.showMessage(QStringLiteral("Saved"), 10000);
  QVERIFY(!viWidget->isVisible());
  QVERIFY(bar.testAttribute(Qt::WA_TransparentForMouseEvents));
  if (backwards) {
    // Supply the shifted text as a keyboard layout would, not a literal '/'.
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Slash, Qt::ShiftModifier, QStringLiteral("?"));
    QApplication::sendEvent(te, &press);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Slash, Qt::ShiftModifier, QStringLiteral("?"));
    QApplication::sendEvent(te, &release);
  } else {
    QTest::keyClick(te, Qt::Key_Slash);
  }
  QVERIFY(prompt->isVisible());
  QVERIFY(prompt->hasFocus());
  QVERIFY(!bar.isMessageVisible());
  QVERIFY(!bar.testAttribute(Qt::WA_TransparentForMouseEvents));

  QTest::keyClicks(prompt, QStringLiteral("hi"));
  bar.showMessage(QStringLiteral("Updated"), 10000);
  QVERIFY(prompt->isVisible());
  QVERIFY(prompt->hasFocus());
  QVERIFY(!bar.testAttribute(Qt::WA_TransparentForMouseEvents));
  QTest::keyClicks(prompt, QStringLiteral("t"));
  QCOMPARE(prompt->text(), QStringLiteral("hit"));
  const int target = backwards ? 0 : 10;
  QCOMPARE(te->textCursor().position(), target);
  QTest::keyClick(prompt, accept ? Qt::Key_Return : Qt::Key_Escape);
  QTRY_VERIFY(te->hasFocus());
  QCOMPARE(te->textCursor().position(), accept ? target : origin);
  QVERIFY(!prompt->isVisible());
  QVERIFY(bar.isMessageVisible());
  auto *message = bar.findChild<QLabel *>(QStringLiteral("StatusBarMessageLabel"));
  QVERIFY(message && message->isVisible());
  QCOMPARE(message->text(), QStringLiteral("Updated"));

  QTest::keyClick(te, Qt::Key_I);
  QCOMPARE(editor.getEditorMode(), vte::ViModeInsert);
  const int insertion = te->textCursor().position();
  QTest::keyClicks(te, QStringLiteral("/?"));
  QCOMPARE(te->toPlainText(), QString(text).insert(insertion, QStringLiteral("/?")));
  QVERIFY(te->hasFocus());
  QVERIFY(bar.isMessageVisible());

  QTest::keyClick(te, Qt::Key_Escape);
  QTest::keyClick(te, Qt::Key_Slash);
  QVERIFY(prompt->hasFocus());
  editor.setInputMode(vte::NormalMode);
  QVERIFY(!bar.isAncestorOf(viWidget.data()));
  QVERIFY(bar.isMessageVisible());
  QVERIFY(bar.testAttribute(Qt::WA_TransparentForMouseEvents));
}

void TestEditorStatusBarBinder::testBuildDefWithNullEditor() {
  EditorStatusBarBinder binder;
  // No editor yet: def has the 6 columns with empty editor-derived text.
  auto def = binder.buildDef();
  QCOMPARE(def.size(), 6);
  QVERIFY(def.at(EditorStatusBarBinder::ColCursor).text.isEmpty());
  QVERIFY(def.at(EditorStatusBarBinder::ColSyntax).text.isEmpty());
  QVERIFY(def.at(EditorStatusBarBinder::ColMode).text.isEmpty());
  QVERIFY(def.at(EditorStatusBarBinder::ColSpellCheck).menuItems.isEmpty());

  // Attaching an editor later populates the columns.
  StatusBar bar(def);
  vte::VTextEditor editor(nullptr, nullptr);
  binder.attach(&editor, &bar);
  QVERIFY(labelContaining(bar, QStringLiteral("Line:")) != nullptr);
}

} // namespace tests

QTEST_MAIN(tests::TestEditorStatusBarBinder)
#include "test_editorstatusbarbinder.moc"
