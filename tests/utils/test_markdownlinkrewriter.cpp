#include <QtTest>

#include <QDir>
#include <QTextDocument>
#include <QUrl>

#include <utils/markdownlinkrewriter.h>

using namespace vnotex;

class TestMarkdownLinkRewriter : public QObject {
  Q_OBJECT

private slots:
  void unorderedSharedSpansAndUndo() {
    const auto source =
        QStringLiteral("前\U0001F600 [one](a.md) and ![two](b\\_c.png \"title\")\n\n"
                       "[x][id] ![y][id]\n\n[id]: <original.md> \"kept\"\n");
    MarkdownLinkRewriter edits(source);
    const int a = source.indexOf(QLatin1String("a.md"));
    const int b = source.indexOf(QLatin1String("b\\_c.png"));
    const int ref = source.indexOf(QLatin1String("<original.md>"));
    QVERIFY(edits.replaceDestination(a, a + 4, QStringLiteral("folder/long name.md")));
    for (int i = 0; i < 2; ++i)
      QVERIFY(edits.replaceDestination(ref, ref + 13, QStringLiteral("z.md")));
    QVERIFY(edits.replaceDestination(b, b + 8, QStringLiteral("x.png")));
    const auto expected =
        QStringLiteral("前\U0001F600 [one](<folder/long name.md>) and ![two](x.png \"title\")\n\n"
                       "[x][id] ![y][id]\n\n[id]: <z.md> \"kept\"\n");
    QCOMPARE(edits.rewritten(), expected);
    QTextDocument document;
    document.setPlainText(source);
    QVERIFY(edits.apply(&document));
    QCOMPARE(document.toPlainText(), expected);
    QVERIFY(!edits.apply(&document));
    document.undo();
    QCOMPARE(document.toPlainText(), source);
    QVERIFY(!document.isUndoAvailable());
    document.redo();
    QCOMPARE(document.toPlainText(), expected);
  }

  void rejectWholeInvalidBatch_data() {
    QTest::addColumn<int>("begin");
    QTest::addColumn<int>("end");
    QTest::newRow("negative") << -1 << 1;
    QTest::newRow("truncated") << 8 << 11;
    QTest::newRow("zero") << 2 << 2;
    QTest::newRow("backward") << 3 << 1;
    QTest::newRow("conflicting-definition") << 4 << 7;
    QTest::newRow("overlap-left") << 1 << 5;
    QTest::newRow("overlap-right") << 6 << 9;
    QTest::newRow("contains") << 0 << 10;
    QTest::newRow("contained") << 5 << 6;
  }

  void rejectWholeInvalidBatch() {
    QFETCH(int, begin);
    QFETCH(int, end);
    const auto text = QStringLiteral("[a](old) x");
    MarkdownLinkRewriter edits(text);
    QVERIFY(edits.replace(4, 7, QStringLiteral("new")));
    QVERIFY(!edits.replace(begin, end, QStringLiteral("conflict")));
    QCOMPARE(edits.rewritten(), text);
    QTextDocument doc;
    doc.setPlainText(text);
    QVERIFY(!edits.apply(&doc));
    QVERIFY(!doc.isUndoAvailable());
    QCOMPARE(doc.toPlainText(), text);
  }

  void staleAndEmptyBatchesDoNotTouchHistory() {
    const auto text = QStringLiteral("[a](old)\n");
    QTextDocument doc;
    doc.setPlainText(text);
    MarkdownLinkRewriter empty(text);
    QVERIFY(!empty.apply(&doc));
    MarkdownLinkRewriter stale(text);
    QVERIFY(!stale.replace(4, 7, QStringLiteral("new"), QStringLiteral("bad")));
    QVERIFY(!stale.apply(&doc));
    MarkdownLinkRewriter crlf(QStringLiteral("[a](old)\r\n"));
    QVERIFY(crlf.replace(4, 7, QStringLiteral("new")));
    QVERIFY(!crlf.apply(&doc));
    QCOMPARE(doc.toPlainText(), text);
    QVERIFY(!doc.isUndoAvailable());
  }

  void pathOnlyPreservesMarkdownAndHtml() {
    const QString ref = QStringLiteral("<./src/a.png?x=1#part 1 (A)>");
    const QString html = QStringLiteral("src/a.png?a=1&amp;b=2#tail");
    const auto source =
        QStringLiteral("[id]: %1 \"title\"\r\n<img src=%2 loading=lazy>").arg(ref, html);
    MarkdownLinkRewriter edits(source);
    const int start = source.indexOf(ref);
    const int second = source.indexOf(html);
    const auto file = QStringLiteral("x (a)#&+%图.png");
    QVERIFY(edits.replacePath(start, start + ref.size(), QUrl(ref.mid(1, ref.size() - 2)), file));
    QVERIFY(edits.replacePath(second, second + html.size(), QUrl(html), file));
    QCOMPARE(edits.rewritten(QStringLiteral("new assets/sub")),
             QStringLiteral(
                 "[id]: <./new%20assets/sub/x%20%28a%29%23%26%2B%25%E5%9B%BE.png?x=1#part 1 (A)> "
                 "\"title\"\r\n"
                 "<img src=new%20assets/sub/x%20%28a%29%23%26%2B%25%E5%9B%BE.png?a=1&amp;b=2#tail "
                 "loading=lazy>"));
  }

  void registeredUrlsKeepTheirForm() {
    const auto base = QDir::currentPath();
    const auto target = QDir(base).filePath(QStringLiteral("sub/new (1)#.md"));
    const auto tail = QStringLiteral("?view=a%20b#part?x");
    const auto relative =
        MarkdownLinkRewriter::relocatedUrl(QStringLiteral("old.md") + tail, base, target);
    QCOMPARE(relative, QStringLiteral("sub/new%20(1)%23.md") + tail);
    QCOMPARE(MarkdownLinkRewriter::spellDestination(relative),
             QLatin1Char('<') + relative + QLatin1Char('>'));
    const auto absolute =
        MarkdownLinkRewriter::relocatedUrl(QStringLiteral("file:///old.md#part"), base, target);
    QCOMPARE(QUrl(absolute).toLocalFile(), target);
    QCOMPARE(QUrl(absolute).fragment(), QStringLiteral("part"));
    QCOMPARE(MarkdownLinkRewriter::spellDestination(QStringLiteral("one\\two<3>")),
             QStringLiteral("one\\\\two\\<3\\>"));
  }
};

QTEST_GUILESS_MAIN(TestMarkdownLinkRewriter)
#include "test_markdownlinkrewriter.moc"
