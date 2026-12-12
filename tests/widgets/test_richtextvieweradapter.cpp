#include <QJsonObject>
#include <QSignalSpy>
#include <QtTest>

#include <widgets/editors/richtextvieweradapter.h>

using namespace vnotex;

namespace tests {

class TestRichTextViewerAdapter : public QObject {
  Q_OBJECT

private slots:
  void testQueuesActionsUntilReady();
  void testDirtyAndSyncRevisions();
  void testSelectionStateParsing();
  void testSaveAndLinkSignals();
};

void TestRichTextViewerAdapter::testQueuesActionsUntilReady() {
  RichTextViewerAdapter adapter;
  QSignalSpy loadSpy(&adapter, &RichTextViewerAdapter::loadContentRequested);
  QSignalSpy cmdSpy(&adapter, &RichTextViewerAdapter::commandRequested);
  QSignalSpy themeSpy(&adapter, &RichTextViewerAdapter::themeCssRequested);
  QSignalSpy editSpy(&adapter, &RichTextViewerAdapter::setEditableRequested);

  adapter.loadContent(QStringLiteral("<p>Hello</p>"), true);
  QCOMPARE(adapter.cachedHtml(), QStringLiteral("<p>Hello</p>"));
  QVERIFY(adapter.isSynced());
  adapter.execCommand(QStringLiteral("toggleBold"));
  adapter.applyThemeCss(QStringLiteral("body { margin: 0; }"));
  adapter.setEditable(false);

  QCOMPARE(loadSpy.count(), 0);
  QCOMPARE(cmdSpy.count(), 0);
  QCOMPARE(themeSpy.count(), 0);
  QCOMPARE(editSpy.count(), 0);
  adapter.setReady(true);
  QCOMPARE(loadSpy.count(), 1);
  QCOMPARE(loadSpy.at(0).at(0).toULongLong(), adapter.loadGeneration());
  QCOMPARE(loadSpy.at(0).at(1).toString(), QStringLiteral("<p>Hello</p>"));
  QCOMPARE(loadSpy.at(0).at(2).toBool(), true);
  QCOMPARE(cmdSpy.count(), 1);
  QCOMPARE(cmdSpy.at(0).at(0).toString(), QStringLiteral("toggleBold"));
  QCOMPARE(themeSpy.count(), 1);
  QCOMPARE(editSpy.count(), 1);
  QCOMPARE(editSpy.at(0).at(0).toBool(), false);
}

void TestRichTextViewerAdapter::testDirtyAndSyncRevisions() {
  RichTextViewerAdapter adapter;
  QSignalSpy dirtySpy(&adapter, &RichTextViewerAdapter::dirtyChanged);
  QSignalSpy syncSpy(&adapter, &RichTextViewerAdapter::contentSynced);
  adapter.loadContent(QStringLiteral("<p>Initial</p>"), true);
  const quint64 gen1 = adapter.loadGeneration();
  QCOMPARE(adapter.cachedHtml(), QStringLiteral("<p>Initial</p>"));
  QVERIFY(adapter.isSynced());

  adapter.notifyDirty(gen1, 1);
  QCOMPARE(dirtySpy.count(), 1);
  QCOMPARE(adapter.dirtyRev(), 1);
  QVERIFY(!adapter.isSynced());

  adapter.notifyDirty(gen1, 2);
  adapter.syncHtml(gen1, 2, QStringLiteral("<p>Updated</p>"));
  QCOMPARE(syncSpy.count(), 1);
  QCOMPARE(adapter.cachedHtml(), QStringLiteral("<p>Updated</p>"));
  QVERIFY(adapter.isSynced());

  // Out-of-order older sync in same generation must not overwrite newer content.
  adapter.syncHtml(gen1, 1, QStringLiteral("<p>Stale</p>"));
  QCOMPARE(adapter.cachedHtml(), QStringLiteral("<p>Updated</p>"));
  QCOMPARE(adapter.syncedRev(), 2);

  // Loading new buffer content advances generation and isolates delayed messages.
  adapter.loadContent(QStringLiteral("<p>Reloaded</p>"), true);
  const quint64 gen2 = adapter.loadGeneration();
  QVERIFY(gen2 > gen1);
  QCOMPARE(adapter.cachedHtml(), QStringLiteral("<p>Reloaded</p>"));
  QCOMPARE(adapter.dirtyRev(), 0);
  QCOMPARE(adapter.syncedRev(), 0);
  QVERIFY(adapter.isSynced());

  // Delayed dirty/sync from retired generation must be ignored.
  const int dirtyCountBefore = dirtySpy.count();
  const int syncCountBefore = syncSpy.count();
  adapter.notifyDirty(gen1, 99);
  adapter.syncHtml(gen1, 99, QStringLiteral("<p>Ghost from gen1</p>"));
  QCOMPARE(dirtySpy.count(), dirtyCountBefore);
  QCOMPARE(syncSpy.count(), syncCountBefore);
  QCOMPARE(adapter.cachedHtml(), QStringLiteral("<p>Reloaded</p>"));
  QCOMPARE(adapter.dirtyRev(), 0);
  QCOMPARE(adapter.syncedRev(), 0);
  QVERIFY(adapter.isSynced());
}

void TestRichTextViewerAdapter::testSelectionStateParsing() {
  RichTextViewerAdapter adapter;
  QSignalSpy stateSpy(&adapter, &RichTextViewerAdapter::selectionStateChanged);

  QJsonObject obj{
      {QStringLiteral("editable"), true},
      {QStringLiteral("headingLevel"), 2},
      {QStringLiteral("bold"), true},
      {QStringLiteral("italic"), false},
      {QStringLiteral("strike"), true},
      {QStringLiteral("highlight"), true},
      {QStringLiteral("code"), true},
      {QStringLiteral("bulletList"), true},
      {QStringLiteral("link"), true},
      {QStringLiteral("linkHref"), QStringLiteral("https://vnote.fun")},
      {QStringLiteral("selectedText"), QStringLiteral("VNote")},
      {QStringLiteral("inTable"), true},
      {QStringLiteral("canMergeCells"), true},
      {QStringLiteral("canSplitCell"), false},
      {QStringLiteral("canAddRowBefore"), true},
      {QStringLiteral("canAddRowAfter"), true},
      {QStringLiteral("canDeleteRow"), true},
      {QStringLiteral("canAddColumnBefore"), true},
      {QStringLiteral("canAddColumnAfter"), true},
      {QStringLiteral("canDeleteColumn"), false},
      {QStringLiteral("canDeleteTable"), true},
      {QStringLiteral("tableCellAlign"), QStringLiteral("center")},
      {QStringLiteral("canUndo"), true},
      {QStringLiteral("canRedo"), false},
  };
  adapter.setSelectionState(obj);
  QCOMPARE(stateSpy.count(), 1);

  const auto &st = adapter.selectionState();
  QVERIFY(st.m_editable);
  QCOMPARE(st.m_headingLevel, 2);
  QVERIFY(st.m_bold);
  QVERIFY(!st.m_italic);
  QVERIFY(st.m_strike);
  QVERIFY(st.m_highlight);
  QVERIFY(st.m_code);
  QVERIFY(st.m_bulletList);
  QVERIFY(st.m_link);
  QCOMPARE(st.m_linkHref, QStringLiteral("https://vnote.fun"));
  QCOMPARE(st.m_selectedText, QStringLiteral("VNote"));
  QVERIFY(st.m_inTable);
  QVERIFY(st.m_canMergeCells);
  QVERIFY(!st.m_canSplitCell);
  QVERIFY(st.m_canAddRowBefore);
  QVERIFY(st.m_canAddRowAfter);
  QVERIFY(st.m_canDeleteRow);
  QVERIFY(st.m_canAddColumnBefore);
  QVERIFY(st.m_canAddColumnAfter);
  QVERIFY(!st.m_canDeleteColumn);
  QVERIFY(st.m_canDeleteTable);
  QCOMPARE(st.m_tableCellAlign, QStringLiteral("center"));
  QVERIFY(st.m_canUndo);
  QVERIFY(!st.m_canRedo);
}

void TestRichTextViewerAdapter::testSaveAndLinkSignals() {
  RichTextViewerAdapter adapter;
  QSignalSpy saveSpy(&adapter, &RichTextViewerAdapter::saveRequested);
  QSignalSpy linkSpy(&adapter, &RichTextViewerAdapter::linkOpenRequested);
  QSignalSpy copyHtmlSpy(&adapter, &RichTextViewerAdapter::copyHtmlRequested);

  adapter.requestSave();
  adapter.openLink(QStringLiteral("https://example.com"));
  adapter.copyHtml(QStringLiteral("<table><tr><td>A</td></tr></table>"));

  QCOMPARE(saveSpy.count(), 1);
  QCOMPARE(linkSpy.count(), 1);
  QCOMPARE(linkSpy.at(0).at(0).toString(), QStringLiteral("https://example.com"));
  QCOMPARE(copyHtmlSpy.count(), 1);
  QCOMPARE(copyHtmlSpy.at(0).at(0).toString(),
           QStringLiteral("<table><tr><td>A</td></tr></table>"));
}

} // namespace tests

QTEST_GUILESS_MAIN(tests::TestRichTextViewerAdapter)
#include "test_richtextvieweradapter.moc"
