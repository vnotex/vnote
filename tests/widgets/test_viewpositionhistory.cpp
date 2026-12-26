#include <QtTest>

#include <QJsonObject>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

#include <core/editorconfig.h>
#include <widgets/viewpositionhistory.h>

using namespace vnotex;

namespace tests {

class TestViewPositionHistory : public QObject {
  Q_OBJECT

private slots:
  void testDefaultShortcuts();
  void testFirstJumpAndBackForward();
  void testCoalescingBoundaryAndBranching();
  void testForcedNearbyJumpAndDuplicateSuppression();
  void testCapacityEvictionAt64();
  void testLiveTextCursorTrackingAndReloadInvalidation();
  void testAsyncReplayTargetAnchorAllowsReturnJump();
  void testRemovedWidgetTargetBecomesNull();
  void testRapidAsyncBackPreservesForwardBranch();
  void testNestedScopedNavigationGuard();
  void testCrossModeRestoredAnchorPreservesForwardBranch();
  void testJumpBasedCustomStateAndValidChannelComparison();
};

namespace {

ViewPositionHistory::Entry makeCaretEntry(int p_line, int p_col = 0,
                                          ViewWindowMode p_mode = ViewWindowMode::Edit) {
  ViewPositionHistory::Entry entry;
  entry.m_mode = p_mode;
  entry.m_cursorLine = p_line;
  entry.m_cursorPositionInBlock = p_col;
  return entry;
}

ViewPositionHistory::Entry makeTopLineEntry(int p_topLine) {
  ViewPositionHistory::Entry entry;
  entry.m_mode = ViewWindowMode::Read;
  entry.m_topLineNumber = p_topLine;
  return entry;
}

ViewPositionHistory::Entry makeCustomEntry(const QString &p_anchor, const QJsonObject &p_state,
                                           ViewWindowMode p_mode = ViewWindowMode::Read) {
  ViewPositionHistory::Entry entry;
  entry.m_mode = p_mode;
  entry.m_anchorKey = p_anchor;
  entry.m_customState = p_state;
  return entry;
}

} // namespace

void TestViewPositionHistory::testDefaultShortcuts() {
  const auto &defaults = EditorConfig::defaultShortcuts();
  QCOMPARE(defaults.at(EditorConfig::NavigateBack), QStringLiteral("Alt+Left"));
  QCOMPARE(defaults.at(EditorConfig::NavigateForward), QStringLiteral("Alt+Right"));
}

void TestViewPositionHistory::testFirstJumpAndBackForward() {
  ViewPositionHistory history;
  QCOMPARE(history.maxSize(), 64);
  QVERIFY(!history.canGoBack());
  QVERIFY(!history.canGoForward());

  // Seed initial origin at line 0, then jump to line 50.
  history.record(makeCaretEntry(0, 0));
  QCOMPARE(history.size(), 1);
  QVERIFY(!history.canGoBack());

  history.record(makeCaretEntry(50, 4));
  QCOMPARE(history.size(), 2);
  QVERIFY(history.canGoBack());
  QVERIFY(!history.canGoForward());

  // Back returns to line 0, forward returns to line 50.
  history.syncCurrentBeforeBack(makeCaretEntry(50, 4));
  auto back = history.stepBack();
  QVERIFY(back.has_value());
  QCOMPARE(back->effectiveCursorLine(), 0);
  QVERIFY(!history.canGoBack());
  QVERIFY(history.canGoForward());

  auto fwd = history.stepForward();
  QVERIFY(fwd.has_value());
  QCOMPARE(fwd->effectiveCursorLine(), 50);
  QCOMPARE(fwd->effectiveCursorPositionInBlock(), 4);
  QVERIFY(history.canGoBack());
  QVERIFY(!history.canGoForward());
}

void TestViewPositionHistory::testCoalescingBoundaryAndBranching() {
  ViewPositionHistory history;
  history.record(makeCaretEntry(10, 0));
  // Delta = 7 (< 8) coalesces in place.
  history.record(makeCaretEntry(17, 3));
  QCOMPARE(history.size(), 1);
  QCOMPARE(history.entryAt(0)->effectiveCursorLine(), 17);

  // Delta = 8 (>= 8) pushes a new entry.
  history.record(makeCaretEntry(25, 1));
  QCOMPARE(history.size(), 2);
  QCOMPARE(history.currentIndex(), 1);

  // Step back to index 0, move within threshold (delta 3) — forward branch must survive.
  auto back = history.stepBack();
  QVERIFY(back.has_value());
  QCOMPARE(back->effectiveCursorLine(), 17);
  history.record(makeCaretEntry(20, 2));
  QCOMPARE(history.size(), 2);
  QVERIFY(history.canGoForward());

  // Jump >= 8 lines from index 0 — forward branch must truncate.
  history.record(makeCaretEntry(40, 0));
  QCOMPARE(history.size(), 2);
  QCOMPARE(history.currentIndex(), 1);
  QVERIFY(!history.canGoForward());
  QCOMPARE(history.entryAt(1)->effectiveCursorLine(), 40);
}

void TestViewPositionHistory::testForcedNearbyJumpAndDuplicateSuppression() {
  ViewPositionHistory history;
  history.record(makeCaretEntry(10, 2));
  // Exact duplicate is suppressed even with forceNew = true.
  history.record(makeCaretEntry(10, 2), true);
  QCOMPARE(history.size(), 1);

  // Nearby explicit jump (delta 2): synchronous intermediate cursor change under
  // ScopedNavigation must not overwrite the origin before force-recording destination.
  {
    ViewPositionHistory::ScopedNavigation navGuard(history);
    history.record(makeCaretEntry(12, 0));
  }
  history.record(makeCaretEntry(12, 0), true);
  QCOMPARE(history.size(), 2);
  QVERIFY(history.canGoBack());
  auto back = history.stepBack();
  QVERIFY(back.has_value());
  QCOMPARE(back->effectiveCursorLine(), 10);
}

void TestViewPositionHistory::testCapacityEvictionAt64() {
  ViewPositionHistory history;
  for (int i = 0; i < 100; ++i) {
    history.record(makeCaretEntry(i * 20, 0));
  }
  QCOMPARE(history.size(), 64);
  QCOMPARE(history.currentIndex(), 63);
  // Oldest 36 entries evicted; index 0 should be i = 36 -> line 720.
  QCOMPARE(history.entryAt(0)->effectiveCursorLine(), 36 * 20);
  QCOMPARE(history.entryAt(63)->effectiveCursorLine(), 99 * 20);
}

void TestViewPositionHistory::testLiveTextCursorTrackingAndReloadInvalidation() {
  QTextDocument doc;
  QStringList lines;
  for (int i = 0; i < 40; ++i) {
    lines << QStringLiteral("line %1").arg(i);
  }
  doc.setPlainText(lines.join(QLatin1Char('\n')));

  ViewPositionHistory history;
  QTextCursor cursor(&doc);
  cursor.setPosition(doc.findBlockByNumber(20).position() + 3);

  ViewPositionHistory::Entry entry;
  entry.m_mode = ViewWindowMode::Edit;
  entry.m_cursorLine = 20;
  entry.m_cursorPositionInBlock = 3;
  entry.m_document = &doc;
  entry.m_textCursor = cursor;
  history.record(entry);

  // Insert 5 lines at the top of the document: live QTextCursor tracks to line 25.
  QTextCursor editCursor(&doc);
  editCursor.setPosition(0);
  editCursor.insertText(QStringLiteral("a\nb\nc\nd\ne\n"));
  QCOMPARE(history.entryAt(0)->effectiveCursorLine(), 25);
  QCOMPARE(history.entryAt(0)->effectiveCursorPositionInBlock(), 3);

  // Wholesale reload invalidates live cursors and falls back to logical coordinates.
  history.invalidateTextCursors();
  QCOMPARE(history.entryAt(0)->effectiveCursorLine(), 20);
  QCOMPARE(history.entryAt(0)->effectiveCursorPositionInBlock(), 3);
}

void TestViewPositionHistory::testNestedScopedNavigationGuard() {
  ViewPositionHistory history;
  history.record(makeCaretEntry(0, 0));
  QVERIFY(!history.isNavigating());
  {
    ViewPositionHistory::ScopedNavigation outer(history);
    QVERIFY(history.isNavigating());
    {
      ViewPositionHistory::ScopedNavigation inner(history);
      QVERIFY(history.isNavigating());
      history.record(makeCaretEntry(50, 0));
      QCOMPARE(history.size(), 1);
    }
    QVERIFY(history.isNavigating());
    history.record(makeCaretEntry(80, 0));
    QCOMPARE(history.size(), 1);
  }
  QVERIFY(!history.isNavigating());
  history.record(makeCaretEntry(80, 0));
  QCOMPARE(history.size(), 2);
}

void TestViewPositionHistory::testCrossModeRestoredAnchorPreservesForwardBranch() {
  ViewPositionHistory history;
  history.record(makeTopLineEntry(5));
  history.record(makeTopLineEntry(50));
  history.record(makeCaretEntry(100, 0, ViewWindowMode::Edit));
  QCOMPARE(history.size(), 3);

  // Back from Edit(100) to Read(50) while currently in Edit mode.
  history.syncCurrentBeforeBack(makeCaretEntry(100, 0, ViewWindowMode::Edit));
  auto back1 = history.stepBack();
  QVERIFY(back1.has_value());
  QCOMPARE(back1->m_topLineNumber, 50);

  // Restoring Read(50) into Edit mode lands the caret at Edit(50).
  history.setRestoredAnchor(makeCaretEntry(50, 0, ViewWindowMode::Edit));

  // Pressing Back again must NOT treat Edit(50) as a new jump or truncate Forward.
  history.syncCurrentBeforeBack(makeCaretEntry(50, 0, ViewWindowMode::Edit));
  QCOMPARE(history.size(), 3);
  QVERIFY(history.canGoForward());

  auto back2 = history.stepBack();
  QVERIFY(back2.has_value());
  QCOMPARE(back2->m_topLineNumber, 5);
  QVERIFY(history.canGoForward());
}

void TestViewPositionHistory::testJumpBasedCustomStateAndValidChannelComparison() {
  ViewPositionHistory history;
  // Two custom-state entries with absent (-1) cursorLine/topLine must NOT be treated as nearby.
  const auto pdfPage1 =
      makeCustomEntry(QStringLiteral("pdf:1"), QJsonObject{{QStringLiteral("page"), 1}});
  const auto pdfPage5 =
      makeCustomEntry(QStringLiteral("pdf:5"), QJsonObject{{QStringLiteral("page"), 5}});
  const auto pdfPage5Scroll =
      makeCustomEntry(QStringLiteral("pdf:5"),
                      QJsonObject{{QStringLiteral("page"), 5}, {QStringLiteral("y"), 0.5}});

  history.record(pdfPage1);
  history.record(pdfPage5);
  QCOMPARE(history.size(), 2);

  // Same anchorKey ("pdf:5") without forceNew coalesces in place.
  history.record(pdfPage5Scroll);
  QCOMPARE(history.size(), 2);
  QCOMPARE(history.entryAt(1)->m_customState.value(QStringLiteral("y")).toDouble(), 0.5);

  // Same anchorKey with forceNew pushes a distinct same-page jump.
  const auto pdfPage5Bottom =
      makeCustomEntry(QStringLiteral("pdf:5"),
                      QJsonObject{{QStringLiteral("page"), 5}, {QStringLiteral("y"), 0.9}});
  history.record(pdfPage5Bottom, true);
  QCOMPARE(history.size(), 3);
}

void TestViewPositionHistory::testAsyncReplayTargetAnchorAllowsReturnJump() {
  ViewPositionHistory history;
  history.record(makeTopLineEntry(20));
  history.record(makeTopLineEntry(100));

  // Async reader navigates back to 20: restoredAnchor is set to target (20), not departure (100).
  auto back = history.stepBack();
  QVERIFY(back.has_value());
  QCOMPARE(back->m_topLineNumber, 20);
  history.setRestoredAnchor(*back);

  // User explicitly jumps back to line 100 — must NOT be swallowed as a replay echo.
  history.record(makeTopLineEntry(100), true);
  QCOMPARE(history.size(), 2);
  QCOMPARE(history.currentIndex(), 1);
  QCOMPARE(history.entryAt(1)->m_topLineNumber, 100);
}

void TestViewPositionHistory::testRapidAsyncBackPreservesForwardBranch() {
  ViewPositionHistory history;
  history.record(makeTopLineEntry(30));
  history.record(makeTopLineEntry(70));
  history.record(makeTopLineEntry(120));

  // First Back from 120 to 70 before async reader acknowledges.
  const auto departure = makeTopLineEntry(120);
  history.syncCurrentBeforeBack(departure);
  auto back1 = history.stepBack();
  QVERIFY(back1.has_value());
  QCOMPARE(back1->m_topLineNumber, 70);
  history.setRestoredAnchor(*back1, departure);

  // Second Back while async reader still reports stale departure 120.
  history.syncCurrentBeforeBack(departure);
  QCOMPARE(history.size(), 3);
  auto back2 = history.stepBack();
  QVERIFY(back2.has_value());
  QCOMPARE(back2->m_topLineNumber, 30);
  history.setRestoredAnchor(*back2, departure);

  // Remapped landing > 8 lines away (line 10 instead of 30, exceeding coalescing threshold):
  // 1) Direct jump from remapped 10 to original 30 must NOT be suppressed as duplicate.
  ViewPositionHistory directJumpCheck = history;
  directJumpCheck.adoptRestoredPosition(makeTopLineEntry(10));
  directJumpCheck.record(makeTopLineEntry(30));
  QCOMPARE(directJumpCheck.size(), 2);
  QCOMPARE(directJumpCheck.currentIndex(), 1);
  QVERIFY(!directJumpCheck.canGoForward());
  QCOMPARE(directJumpCheck.entryAt(1)->m_topLineNumber, 30);

  // 2) Echo at 10 and small movement (10 -> 11) coalesce and keep Forward intact.
  history.adoptRestoredPosition(makeTopLineEntry(10));
  history.record(makeTopLineEntry(10));
  history.record(makeTopLineEntry(11));
  QCOMPARE(history.size(), 3);
  QCOMPARE(history.currentIndex(), 0);
  QVERIFY(history.canGoForward());

  // Subsequent genuine significant user jump after replay DOES truncate Forward.
  ViewPositionHistory forwardCheck = history;
  auto fwd1 = forwardCheck.stepForward();
  QVERIFY(fwd1.has_value());
  QCOMPARE(fwd1->m_topLineNumber, 70);
  auto fwd2 = forwardCheck.stepForward();
  QVERIFY(fwd2.has_value());
  QCOMPARE(fwd2->m_topLineNumber, 120);

  history.record(makeTopLineEntry(200));
  QCOMPARE(history.size(), 2);
  QCOMPARE(history.currentIndex(), 1);
  QVERIFY(!history.canGoForward());
  QCOMPARE(history.entryAt(1)->m_topLineNumber, 200);
}

void TestViewPositionHistory::testRemovedWidgetTargetBecomesNull() {
  ViewPositionHistory history;
  auto *widget = new QWidget();
  auto entry =
      makeCustomEntry(QStringLiteral("widget:1"), QJsonObject{{QStringLiteral("scrollValue"), 40}});
  entry.m_widget = widget;
  history.record(entry);
  QVERIFY(!history.entryAt(0)->m_widget.isNull());

  delete widget;
  QVERIFY(history.entryAt(0)->m_widget.isNull());
}

} // namespace tests

QTEST_MAIN(tests::TestViewPositionHistory)
#include "test_viewpositionhistory.moc"
