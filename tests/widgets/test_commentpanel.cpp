// SPDX-License-Identifier: LGPL-3.0-or-later
//
// test_commentpanel.cpp
//
// The comment dock is a pure view, but "pure view" is exactly where a
// deterministic data-loss bug hid: the panel debounces keystrokes, and if the
// pending edit is resolved against the CURRENT selection when the timer fires
// (rather than against the comment that was being typed into), then typing in
// A and clicking B silently discards A's text.
//
// These cases drive the provider's INTENT signals directly — the panel must
// never mutate anything itself — so they also pin the MVC boundary.

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>

#include <core/servicelocator.h>
#include <core/services/commenttypes.h>
#include <core/services/notificationservice.h>
#include <gui/utils/commentcolorswatch.h>
#include <widgets/commentpanel.h>
#include <widgets/commentprovider.h>

using namespace vnotex;

namespace tests {

class TestCommentPanel : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();

  void listsEveryCommentAndFollowsTheSelection();
  void aHugeQuoteDoesNotBlowUpTheLayout();
  void colorBoxShowsCapitalizedNamesButStoresRawTokens();
  void typingEmitsOneIntentPerBurst();
  void switchingCommentsFlushesTheTypedTextToTheORIGINALComment();
  void switchingProvidersFlushesToTheOriginalProvider();
  void detachedMarkdownCanBeReattachedOnlyWhenEditable();
  void anAnchorRefreshDoesNotReplaceTheDraft();
  void flushingTheDraftDoesNotChangeTheClickedRow();
  void reusingTheProviderFlushesBeforeRebinding();
  void closingOrDestroyingThePanelFlushesTheDraft();
  void changingColorFlushesPendingText();
  void deletingDropsThePendingTextForThatComment();
  void aRepaintFromTheProviderDoesNotEchoAnIntent();
  void aNonEditableProviderDisablesEditing();
  void aNullProviderIsInert();
  void hasCommentsTracksEmptyTransitions();
  void formatCommentsAsMarkdownCoversAnchorTypesAndEscaping();
  void contextMenuExportsAllCommentsAndFlushesPendingEdit();
  void contextMenuExportsWhenReadOnly();
  void contextMenuExportDisabledWhenEmptyAndCancelWritesNothing();
  void contextMenuExportAbortsOnFlushFailureOrProviderChange();

private:
  static Comment makeComment(const QString &p_id, int p_page, const QString &p_text);

  static Comment makeMarkdownComment();

  static QSharedPointer<CommentProvider> makeProvider(int p_count);

  static QPlainTextEdit *editorOf(CommentPanel *p_panel);

  static QListWidget *listOf(CommentPanel *p_panel);

  static QComboBox *colorBoxOf(CommentPanel *p_panel);

  static QPushButton *deleteButtonOf(CommentPanel *p_panel);

  ServiceLocator m_services;
};

void TestCommentPanel::initTestCase() {}

Comment TestCommentPanel::makeComment(const QString &p_id, int p_page, const QString &p_text) {
  QVector<QVector<double>> quads;
  quads.append(QVector<double>{0, 0, 10, 0, 10, 10, 0, 10});
  Comment comment =
      Comment::create(PdfQuadsAnchor::make(p_page, quads, QStringLiteral("quoted %1").arg(p_page)),
                      p_text, CommentColor::defaultToken());
  comment.m_id = p_id;
  return comment;
}

Comment TestCommentPanel::makeMarkdownComment() {
  const QJsonObject anchor{{QStringLiteral("type"), MarkdownRangeAnchor::type()},
                           {QStringLiteral("start"), 0},
                           {QStringLiteral("end"), 7},
                           {QStringLiteral("text"), QStringLiteral("one\ntwo")},
                           {QStringLiteral("prefix"), QString()},
                           {QStringLiteral("suffix"), QString()},
                           {QStringLiteral("detached"), false}};
  return Comment::create(anchor, QString(), CommentColor::defaultToken());
}

QSharedPointer<CommentProvider> TestCommentPanel::makeProvider(int p_count) {
  auto provider = QSharedPointer<CommentProvider>::create();
  CommentSet set;
  for (int i = 0; i < p_count; ++i) {
    set.m_comments.append(makeComment(QStringLiteral("id-%1").arg(i), i, QString()));
  }
  provider->setComments(set);
  return provider;
}

// The panel builds its widgets in setupUI() and keeps them private; find them by
// type rather than exposing test-only accessors on production code.
QPlainTextEdit *TestCommentPanel::editorOf(CommentPanel *p_panel) {
  return p_panel->findChild<QPlainTextEdit *>();
}

QListWidget *TestCommentPanel::listOf(CommentPanel *p_panel) {
  return p_panel->findChild<QListWidget *>();
}

QComboBox *TestCommentPanel::colorBoxOf(CommentPanel *p_panel) {
  return p_panel->findChild<QComboBox *>();
}

QPushButton *TestCommentPanel::deleteButtonOf(CommentPanel *p_panel) {
  return p_panel->findChild<QPushButton *>(QStringLiteral("CommentDeleteButton"));
}

void TestCommentPanel::listsEveryCommentAndFollowsTheSelection() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(3);
  panel.setCommentProvider(provider);

  auto *list = listOf(&panel);
  QVERIFY(list);
  QCOMPARE(list->count(), 3);

  provider->setSelectedId(QStringLiteral("id-1"));
  QCOMPARE(list->currentRow(), 1);
  QCOMPARE(editorOf(&panel)->toPlainText(), QString());

  // A selection that does not resolve clears the row rather than sticking.
  provider->setSelectedId(QStringLiteral("nope"));
  QCOMPARE(list->currentRow(), -1);
}

// The label is presentation; the DATA is the token that reaches comments.json.
// Conflating the two (the combo used to show the raw lowercase token) makes a
// translation able to change what is stored.
// A user highlighting half a page produced an anchor with thousands of
// characters. A word-wrapped QLabel reports a content-sized minimumSizeHint,
// which beats the layout's stretch factors, so the quote grew without bound and
// pushed the comment list off the dock entirely.
void TestCommentPanel::aHugeQuoteDoesNotBlowUpTheLayout() {
  CommentPanel panel(m_services);
  panel.resize(300, 600);

  // As long as a real selection can get: the adapter truncates at
  // maxAnchorTextLength(), so this is the worst case that can reach the dock.
  const QString huge = QStringLiteral("lorem ipsum dolor sit amet ")
                           .repeated(vnotex::PdfQuadsAnchor::maxAnchorTextLength() / 27 + 1)
                           .left(vnotex::PdfQuadsAnchor::maxAnchorTextLength());

  auto provider = QSharedPointer<CommentProvider>::create();
  CommentSet set;
  QVector<QVector<double>> quads;
  quads.append(QVector<double>{0, 0, 10, 0, 10, 10, 0, 10});
  auto comment = Comment::create(vnotex::PdfQuadsAnchor::make(0, quads, huge), QString(),
                                 vnotex::CommentColor::defaultToken());
  comment.m_id = QStringLiteral("id-huge");
  set.m_comments.append(comment);
  provider->setComments(set);

  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-huge"));
  panel.show();
  QVERIFY(QTest::qWaitForWindowExposed(&panel));

  auto *anchor = panel.findChild<QLabel *>(QStringLiteral("CommentAnchorLabel"));
  QVERIFY(anchor);

  // The displayed quote is bounded...
  QVERIFY2(anchor->text().size() < 400,
           qPrintable(QStringLiteral("quote preview is %1 chars; it must be truncated")
                          .arg(anchor->text().size())));
  QVERIFY(anchor->text().endsWith(QStringLiteral("\u2026\u201D")));

  // ...nothing is lost...
  QCOMPARE(anchor->toolTip(), huge);

  // ...and, the actual bug: the label must not be allowed to eat the panel, so
  // the comment list keeps a usable share of the height.
  auto *list = listOf(&panel);
  QVERIFY(list);
  QVERIFY2(anchor->height() <= anchor->maximumHeight(), "the height cap is not being applied");
  QVERIFY2(anchor->height() < panel.height() / 3,
           qPrintable(QStringLiteral("quote label takes %1px of a %2px panel")
                          .arg(anchor->height())
                          .arg(panel.height())));
  QVERIFY2(list->height() > panel.height() / 4,
           qPrintable(QStringLiteral("comment list squeezed to %1px of a %2px panel")
                          .arg(list->height())
                          .arg(panel.height())));

  // The list row for the same comment is bounded too.
  QCOMPARE(list->count(), 1);
  QVERIFY(list->item(0)->text().size() < 400);
}

void TestCommentPanel::colorBoxShowsCapitalizedNamesButStoresRawTokens() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  auto *box = colorBoxOf(&panel);
  QVERIFY(box);

  const auto tokens = vnotex::CommentColor::all();
  QCOMPARE(box->count(), tokens.size());

  for (int i = 0; i < box->count(); ++i) {
    const QString label = box->itemText(i);
    const QString token = box->itemData(i).toString();

    QVERIFY2(
        tokens.contains(token),
        qPrintable(
            QStringLiteral("row %1 stores '%2', which is not a schema token").arg(i).arg(token)));
    QVERIFY2(!label.isEmpty() && label.at(0).isUpper(),
             qPrintable(
                 QStringLiteral("row %1 label '%2' must start with a capital").arg(i).arg(label)));
    QCOMPARE(label, vnotex::CommentColor::displayName(token));

    // The row now also carries a swatch. The fixture never calls
    // setSwatchResolver(), so it must match the UNTHEMED helper exactly -- and
    // adding an icon must not have changed what the row stores.
    QVERIFY2(!box->itemIcon(i).isNull(), qPrintable(QStringLiteral("row %1 has no swatch").arg(i)));
    QCOMPARE(box->itemIcon(i).pixmap(16, 16).toImage(),
             vnotex::CommentColorSwatch::icon(token).pixmap(16, 16).toImage());
  }

  // Picking a row must still emit the lowercase token, not the label.
  QSignalSpy colors(provider.data(), &CommentProvider::colorChangeRequested);
  const int idx = box->currentIndex() == 0 ? 1 : 0;
  const QString expected = box->itemData(idx).toString();
  box->setCurrentIndex(idx);

  QCOMPARE(colors.count(), 1);
  QCOMPARE(colors.at(0).at(1).toString(), expected);
  QVERIFY2(expected == expected.toLower(), "the stored token must stay lowercase");
}

void TestCommentPanel::typingEmitsOneIntentPerBurst() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);

  auto *editor = editorOf(&panel);
  for (int i = 0; i < 10; ++i) {
    editor->setPlainText(QStringLiteral("draft %1").arg(i));
  }
  QCOMPARE(edits.count(), 0); // still inside the debounce window

  QTRY_COMPARE_WITH_TIMEOUT(edits.count(), 1, 3000);
  QCOMPARE(edits.at(0).at(0).toString(), QStringLiteral("id-0"));
  QCOMPARE(edits.at(0).at(1).toString(), QStringLiteral("draft 9"));
}

// The regression. Resolving the pending edit against the CURRENT selection when
// the timer fires loses A's text entirely.
void TestCommentPanel::switchingCommentsFlushesTheTypedTextToTheORIGINALComment() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(2);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);

  editorOf(&panel)->setPlainText(QStringLiteral("belongs to A"));
  QCOMPARE(edits.count(), 0);

  // Select the other comment WELL inside the debounce window.
  provider->setSelectedId(QStringLiteral("id-1"));

  QVERIFY2(edits.count() >= 1, "the pending text was silently dropped");
  QCOMPARE(edits.at(0).at(0).toString(), QStringLiteral("id-0"));
  QCOMPARE(edits.at(0).at(1).toString(), QStringLiteral("belongs to A"));

  // ...and nothing was misattributed to B afterwards.
  QTest::qWait(600);
  for (int i = 0; i < edits.count(); ++i) {
    if (edits.at(i).at(0).toString() == QStringLiteral("id-1")) {
      QVERIFY2(edits.at(i).at(1).toString().isEmpty(), "A's text was written into B");
    }
  }
}

void TestCommentPanel::switchingProvidersFlushesToTheOriginalProvider() {
  CommentPanel panel(m_services);
  auto first = makeProvider(1);
  panel.setCommentProvider(first);
  first->setSelectedId(QStringLiteral("id-0"));

  QSignalSpy edits(first.data(), &CommentProvider::textEditRequested);
  editorOf(&panel)->setPlainText(QStringLiteral("belongs to the first file"));
  QCOMPARE(edits.count(), 0);

  // Another window becomes current mid-burst.
  auto second = makeProvider(1);
  panel.setCommentProvider(second);

  QCOMPARE(edits.count(), 1);
  QCOMPARE(edits.at(0).at(1).toString(), QStringLiteral("belongs to the first file"));

  // The second provider must not receive the first file's text.
  QSignalSpy secondEdits(second.data(), &CommentProvider::textEditRequested);
  QTest::qWait(600);
  QCOMPARE(secondEdits.count(), 0);
}

void TestCommentPanel::detachedMarkdownCanBeReattachedOnlyWhenEditable() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  auto set = provider->getComments();
  auto markdown = makeMarkdownComment();
  set.m_comments.append(markdown);
  provider->setComments(set);
  panel.setCommentProvider(provider);
  auto *button = panel.findChild<QPushButton *>(QStringLiteral("CommentReattachButton"));
  auto *quote = panel.findChild<QLabel *>(QStringLiteral("CommentAnchorLabel"));
  QVERIFY(button);
  QVERIFY(quote);
  QSignalSpy requests(provider.data(), &CommentProvider::reattachRequested);

  provider->setSelectedId(markdown.m_id);
  QCOMPARE(listOf(&panel)->item(1)->text(), QStringLiteral("one two"));
  QVERIFY(quote->text().contains(QStringLiteral("one two")));
  QVERIFY(button->isHidden());
  QVERIFY(!button->isEnabled());

  set.m_comments[1].m_anchor.insert(QStringLiteral("detached"), true);
  set.m_comments[1].m_text = QStringLiteral("keep me");
  provider->setComments(set);
  QCOMPARE(listOf(&panel)->item(1)->text(), QStringLiteral("Detached: keep me"));
  QVERIFY(quote->text().contains(QStringLiteral("Detached")));
  QVERIFY(quote->text().contains(QStringLiteral("one two")));
  QVERIFY(!button->isHidden());
  provider->setEditable(false);
  QVERIFY(!button->isEnabled());
  button->click();
  QCOMPARE(requests.count(), 0);

  provider->setEditable(true);
  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  editorOf(&panel)->setPlainText(QStringLiteral("changed before reattaching"));
  button->click();
  QCOMPARE(edits.count(), 1);
  QCOMPARE(edits.first().at(1).toString(), QStringLiteral("changed before reattaching"));
  QCOMPARE(requests.count(), 1);
  QCOMPARE(requests.first().at(0).toString(), markdown.m_id);

  provider->setSelectedId(QStringLiteral("id-0"));
  QVERIFY(button->isHidden());
  QVERIFY(!button->isEnabled());
  QCOMPARE(listOf(&panel)->item(0)->text(), QStringLiteral("p.1 quoted 0"));
}

void TestCommentPanel::anAnchorRefreshDoesNotReplaceTheDraft() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(0);
  CommentSet set;
  set.m_comments.append(makeMarkdownComment());
  provider->setComments(set);
  panel.setCommentProvider(provider);
  provider->setSelectedId(set.m_comments.first().m_id);
  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  auto *editor = editorOf(&panel);
  editor->insertPlainText(QStringLiteral("first"));
  set.m_comments[0].m_anchor.insert(QStringLiteral("detached"), true);
  provider->setComments(set);
  QCOMPARE(edits.count(), 0);
  editor->insertPlainText(QStringLiteral(" second"));
  provider->setSelectedId(QString());
  QCOMPARE(edits.count(), 1);
  QCOMPARE(edits.first().at(0).toString(), set.m_comments.first().m_id);
  QCOMPARE(edits.first().at(1).toString(), QStringLiteral("first second"));
}

void TestCommentPanel::flushingTheDraftDoesNotChangeTheClickedRow() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(2);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));
  connect(provider.data(), &CommentProvider::textEditRequested, &panel,
          [&](const QString &p_id, const QString &p_text) {
            auto set = provider->getComments();
            set.m_comments[set.indexOfId(p_id)].m_text = p_text;
            provider->setComments(set);
          });
  connect(provider.data(), &CommentProvider::activateRequested, provider.data(),
          &CommentProvider::setSelectedId);
  editorOf(&panel)->setPlainText(QStringLiteral("draft"));
  listOf(&panel)->setCurrentRow(1);
  QCOMPARE(provider->getSelectedId(), QStringLiteral("id-1"));
  QCOMPARE(provider->getComments().m_comments[0].m_text, QStringLiteral("draft"));
  QVERIFY(editorOf(&panel)->toPlainText().isEmpty());
}

void TestCommentPanel::reusingTheProviderFlushesBeforeRebinding() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));
  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  editorOf(&panel)->setPlainText(QStringLiteral("original document"));
  emit provider->flushPendingTextEditRequested();
  QCOMPARE(edits.count(), 1);
  QCOMPARE(edits.takeFirst().at(1).toString(), QStringLiteral("original document"));

  auto next = provider->getComments();
  next.m_comments[0].m_text = QStringLiteral("other document");
  provider->setComments(next);
  QCOMPARE(editorOf(&panel)->toPlainText(), QStringLiteral("other document"));
  panel.setCommentProvider(nullptr);
  QCOMPARE(edits.count(), 0);
}

void TestCommentPanel::closingOrDestroyingThePanelFlushesTheDraft() {
  auto provider = makeProvider(1);
  provider->setSelectedId(QStringLiteral("id-0"));
  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  {
    CommentPanel panel(m_services);
    panel.setCommentProvider(provider);
    editorOf(&panel)->setPlainText(QStringLiteral("before close"));
    panel.close();
    QCOMPARE(edits.count(), 1);
    QCOMPARE(edits.takeFirst().at(1).toString(), QStringLiteral("before close"));
    editorOf(&panel)->setPlainText(QStringLiteral("before destruction"));
  }
  QCOMPARE(edits.count(), 1);
  QCOMPARE(edits.first().at(1).toString(), QStringLiteral("before destruction"));
}

// A color change republishes the set, which repaints the editor; without a
// flush the repaint restores the last saved text over what is being typed.
void TestCommentPanel::changingColorFlushesPendingText() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  QSignalSpy colors(provider.data(), &CommentProvider::colorChangeRequested);

  editorOf(&panel)->setPlainText(QStringLiteral("typed while picking a color"));

  auto *box = colorBoxOf(&panel);
  QVERIFY(box);
  const int otherIndex = box->currentIndex() == 0 ? 1 : 0;
  box->setCurrentIndex(otherIndex);

  QCOMPARE(colors.count(), 1);
  QVERIFY2(edits.count() >= 1, "the pending text was lost to the color change");
  QCOMPARE(edits.at(0).at(1).toString(), QStringLiteral("typed while picking a color"));
}

void TestCommentPanel::deletingDropsThePendingTextForThatComment() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  QSignalSpy deletes(provider.data(), &CommentProvider::deleteRequested);

  editorOf(&panel)->setPlainText(QStringLiteral("about to be deleted"));
  deleteButtonOf(&panel)->click();

  QCOMPARE(deletes.count(), 1);
  // Writing to a comment that is about to cease to exist is a pointless round
  // trip, so the pending edit is DROPPED rather than flushed.
  QTest::qWait(600);
  QCOMPARE(edits.count(), 0);
}

// The panel repaints itself from the provider; a programmatic setPlainText must
// not be mistaken for user input and echoed straight back as an intent.
void TestCommentPanel::aRepaintFromTheProviderDoesNotEchoAnIntent() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  QSignalSpy edits(provider.data(), &CommentProvider::textEditRequested);
  QSignalSpy colors(provider.data(), &CommentProvider::colorChangeRequested);

  CommentSet set;
  auto comment = makeComment(QStringLiteral("id-0"), 0, QStringLiteral("set from the controller"));
  comment.m_color = QStringLiteral("purple");
  set.m_comments.append(comment);
  provider->setComments(set);

  QTest::qWait(600);
  QCOMPARE(edits.count(), 0);
  QCOMPARE(colors.count(), 0);
  QCOMPARE(editorOf(&panel)->toPlainText(), QStringLiteral("set from the controller"));
}

void TestCommentPanel::aNonEditableProviderDisablesEditing() {
  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  panel.setCommentProvider(provider);

  QVERIFY(!editorOf(&panel)->isReadOnly());

  provider->setEditable(false);
  QVERIFY2(editorOf(&panel)->isReadOnly(), "a read-only store must not be typeable");
  QVERIFY(!colorBoxOf(&panel)->isEnabled());
  QVERIFY(!deleteButtonOf(&panel)->isEnabled());
}

// The dock is re-pointed on every currentViewWindowChanged, including at a
// window type with no comment support.
void TestCommentPanel::aNullProviderIsInert() {
  CommentPanel panel(m_services);
  panel.setCommentProvider(makeProvider(2));
  QCOMPARE(listOf(&panel)->count(), 2);

  panel.setCommentProvider(nullptr);
  QCOMPARE(listOf(&panel)->count(), 0);

  // No crash, no intent, nothing.
  deleteButtonOf(&panel)->click();
  editorOf(&panel)->setPlainText(QStringLiteral("typing into nothing"));
  QTest::qWait(600);
}

void TestCommentPanel::hasCommentsTracksEmptyTransitions() {
  CommentPanel panel(m_services);
  QSignalSpy spy(&panel, &CommentPanel::hasCommentsChanged);
  QVERIFY(!panel.hasComments());

  // Binding an empty provider does not emit a transition.
  auto emptyProvider = makeProvider(0);
  panel.setCommentProvider(emptyProvider);
  QVERIFY(!panel.hasComments());
  QCOMPARE(spy.count(), 0);

  // Empty -> non-empty emits true once.
  CommentSet one;
  one.m_comments.append(makeComment(QStringLiteral("c1"), 0, QStringLiteral("first")));
  emptyProvider->setComments(one);
  QVERIFY(panel.hasComments());
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toBool(), true);

  // Non-empty -> non-empty (adding another or editing text) does not emit.
  CommentSet two = one;
  two.m_comments.append(makeComment(QStringLiteral("c2"), 1, QStringLiteral("second")));
  emptyProvider->setComments(two);
  QVERIFY(panel.hasComments());
  QCOMPARE(spy.count(), 1);

  // Switching to another non-empty provider does not emit.
  auto otherPopulated = makeProvider(1);
  panel.setCommentProvider(otherPopulated);
  QVERIFY(panel.hasComments());
  QCOMPARE(spy.count(), 1);

  // Switching to an empty provider emits false once.
  auto anotherEmpty = makeProvider(0);
  panel.setCommentProvider(anotherEmpty);
  QVERIFY(!panel.hasComments());
  QCOMPARE(spy.count(), 2);
  QCOMPARE(spy.at(1).at(0).toBool(), false);

  // Switching to a populated provider emits true once.
  panel.setCommentProvider(otherPopulated);
  QVERIFY(panel.hasComments());
  QCOMPARE(spy.count(), 3);
  QCOMPARE(spy.at(2).at(0).toBool(), true);

  // Non-empty -> empty (deleting last comment) emits false once.
  otherPopulated->setComments(CommentSet());
  QVERIFY(!panel.hasComments());
  QCOMPARE(spy.count(), 4);
  QCOMPARE(spy.at(3).at(0).toBool(), false);

  // Populated -> null provider emits false once.
  panel.setCommentProvider(emptyProvider);
  QVERIFY(panel.hasComments());
  QCOMPARE(spy.count(), 5);
  QCOMPARE(spy.at(4).at(0).toBool(), true);

  panel.setCommentProvider(nullptr);
  QVERIFY(!panel.hasComments());
  QCOMPARE(spy.count(), 6);
  QCOMPARE(spy.at(5).at(0).toBool(), false);
}

void TestCommentPanel::formatCommentsAsMarkdownCoversAnchorTypesAndEscaping() {
  QCOMPARE(CommentPanel::formatCommentsAsMarkdown(CommentSet()), QString());

  CommentSet set;

  // 1. PDF highlight on page 3 (0-based 2) with quote and note containing
  // unmatched fence, heading-like line, HTML comment, and Setext underline.
  {
    QVector<QVector<double>> quads{{0, 0, 10, 0, 10, 10, 0, 10}};
    Comment c = Comment::create(
        PdfQuadsAnchor::make(2, quads, QStringLiteral("[quote\nref]: https://example.com")),
        QStringLiteral(
            "```cpp\n## Fake heading\n<!-- open\n===\n[multi\nref]: https://example.com"),
        QStringLiteral("yellow"));
    c.m_id = QStringLiteral("pdf-1");
    set.m_comments.append(c);
  }

  // 2. Markdown multi-line highlight (with blank line in quote) + note.
  {
    const QJsonObject anchor{
        {QStringLiteral("type"), MarkdownRangeAnchor::type()},
        {QStringLiteral("start"), 0},
        {QStringLiteral("end"), 10},
        {QStringLiteral("text"), QStringLiteral("Line 1\n\n# Heading in quote")},
        {QStringLiteral("detached"), false}};
    Comment c = Comment::create(anchor, QStringLiteral("Second note"), QStringLiteral("blue"));
    c.m_id = QStringLiteral("md-1");
    set.m_comments.append(c);
  }

  // 3. Detached AsciiDoc highlight (bare, no note).
  {
    const QJsonObject anchor{{QStringLiteral("type"), AsciiDocRangeAnchor::type()},
                             {QStringLiteral("start"), 0},
                             {QStringLiteral("end"), 5},
                             {QStringLiteral("text"), QStringLiteral("Old text")},
                             {QStringLiteral("detached"), true}};
    Comment c = Comment::create(anchor, QString(), QStringLiteral("green"));
    c.m_id = QStringLiteral("adoc-1");
    set.m_comments.append(c);
  }

  // 4. Empty PDF ink drawing on page 1 (0-based 0).
  {
    Comment c = Comment::create(PdfInkAnchor::make(0, {{0, 0, 5, 5}}, 1.5), QString(),
                                QStringLiteral("pink"));
    c.m_id = QStringLiteral("ink-1");
    set.m_comments.append(c);
  }

  // 5. PDF free-text box on page 2 (0-based 1) with note.
  {
    Comment c = Comment::create(PdfFreeTextAnchor::make(1, 10.0, 20.0, 12.0),
                                QStringLiteral("Free text body"), QStringLiteral("purple"));
    c.m_id = QStringLiteral("ft-1");
    set.m_comments.append(c);
  }

  // 6. Unknown future anchor type with no body.
  {
    const QJsonObject anchor{{QStringLiteral("type"), QStringLiteral("future-anchor")}};
    Comment c = Comment::create(anchor, QString(), QStringLiteral("yellow"));
    c.m_id = QStringLiteral("unknown-1");
    set.m_comments.append(c);
  }

  const QString expected = QStringLiteral("# Comments\n\n"
                                          "## 1. Page 3 (Yellow)\n\n"
                                          "> \\[quote\n"
                                          "> ref]: https://example.com\n\n"
                                          "\\```cpp\n"
                                          "\\## Fake heading\n"
                                          "&lt;!-- open\n"
                                          "\\===\n"
                                          "\\[multi\n"
                                          "ref]: https://example.com\n\n"
                                          "## 2. Blue\n\n"
                                          "> Line 1\n"
                                          ">\n"
                                          "> \\# Heading in quote\n\n"
                                          "Second note\n\n"
                                          "## 3. Detached (Green)\n\n"
                                          "> Old text\n\n"
                                          "## 4. Page 1 - Drawing (Pink)\n\n"
                                          "*(drawing)*\n\n"
                                          "## 5. Page 2 (Purple)\n\n"
                                          "Free text body\n\n"
                                          "## 6. Unsupported annotation (Yellow)\n\n"
                                          "*(unsupported annotation)*\n");

  QCOMPARE(CommentPanel::formatCommentsAsMarkdown(set), expected);
}

void TestCommentPanel::contextMenuExportsAllCommentsAndFlushesPendingEdit() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString outPath = tempDir.filePath(QStringLiteral("exported.md"));

  ServiceLocator services;
  NotificationService notifications;
  services.registerService<NotificationService>(&notifications);

  CommentPanel panel(services);
  auto provider = makeProvider(2);
  // Wire synchronous intent -> provider publication, matching CommentController.
  auto *rawProvider = provider.data();
  connect(rawProvider, &CommentProvider::textEditRequested, rawProvider,
          [rawProvider](const QString &p_id, const QString &p_text) {
            CommentSet updated = rawProvider->getComments();
            const int idx = updated.indexOfId(p_id);
            if (idx >= 0) {
              updated.m_comments[idx].m_text = p_text;
              rawProvider->setComments(updated);
            }
          });

  QSignalSpy beforeExportSpy(provider.data(), &CommentProvider::flushBeforeExportRequested);

  panel.setCommentProvider(provider);
  provider->setSelectedId(QStringLiteral("id-0"));

  // Type into comment 0 without waiting for the 300ms debounce timer.
  editorOf(&panel)->setPlainText(QStringLiteral("Fresh unsaved note"));

  panel.setExportFilePathProvider(
      [outPath](const QString &p_title, const QString &p_suggested, const QString &p_filter) {
        Q_UNUSED(p_title);
        Q_UNUSED(p_suggested);
        Q_UNUSED(p_filter);
        return outPath;
      });

  auto *list = listOf(&panel);
  QVERIFY(list);
  QCOMPARE(list->contextMenuPolicy(), Qt::CustomContextMenu);

  bool triggered = false;
  QString actionText;
  QTimer::singleShot(0, [&triggered, &actionText]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    auto *action = menu->findChild<QAction *>(QStringLiteral("CommentExportAsMarkdownAction"));
    if (action && action->isEnabled()) {
      actionText = action->text();
      triggered = true;
      action->trigger();
    }
    menu->close();
  });

  emit list->customContextMenuRequested(QPoint(5, 5));

  QVERIFY(triggered);
  QCOMPARE(actionText, QStringLiteral("Export as Markdown"));
  QCOMPARE(beforeExportSpy.count(), 1);

  QFile file(outPath);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QString written = QString::fromUtf8(file.readAll());
  QVERIFY(written.contains(QStringLiteral("## 1. Page 1 (Yellow)")));
  QVERIFY(written.contains(QStringLiteral("Fresh unsaved note")));
  // Both comments are exported even though only row 0 is selected.
  QVERIFY(written.contains(QStringLiteral("## 2. Page 2 (Yellow)")));
  QVERIFY(written.contains(QStringLiteral("> quoted 1")));

  QCOMPARE(notifications.messages().size(), 1);
  const auto &msg = notifications.messages().first();
  QCOMPARE(msg.m_severity, NotificationMessage::Severity::Success);
  QCOMPARE(msg.m_attention, NotificationMessage::Attention::Interrupt);
  QCOMPARE(msg.m_title, QStringLiteral("Comments exported"));
  QVERIFY(msg.m_text.contains(QDir::toNativeSeparators(outPath)));
}

void TestCommentPanel::contextMenuExportsWhenReadOnly() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString outPath = tempDir.filePath(QStringLiteral("readonly.md"));

  CommentPanel panel(m_services);
  auto provider = makeProvider(1);
  provider->setEditable(false);
  panel.setCommentProvider(provider);
  panel.setExportFilePathProvider(
      [outPath](const QString &, const QString &, const QString &) { return outPath; });

  auto *list = listOf(&panel);
  QVERIFY(list);

  bool enabled = false;
  QTimer::singleShot(0, [&enabled]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    auto *action = menu->findChild<QAction *>(QStringLiteral("CommentExportAsMarkdownAction"));
    if (action) {
      enabled = action->isEnabled();
      action->trigger();
    }
    menu->close();
  });

  emit list->customContextMenuRequested(QPoint(5, 5));

  QVERIFY(enabled);
  QVERIFY(QFile::exists(outPath));
}

void TestCommentPanel::contextMenuExportDisabledWhenEmptyAndCancelWritesNothing() {
  CommentPanel panel(m_services);
  auto emptyProvider = makeProvider(0);
  panel.setCommentProvider(emptyProvider);

  auto *list = listOf(&panel);
  QVERIFY(list);

  bool foundAction = false;
  bool enabledWhenEmpty = true;
  QTimer::singleShot(0, [&foundAction, &enabledWhenEmpty]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    auto *action = menu->findChild<QAction *>(QStringLiteral("CommentExportAsMarkdownAction"));
    if (action) {
      foundAction = true;
      enabledWhenEmpty = action->isEnabled();
    }
    menu->close();
  });

  emit list->customContextMenuRequested(QPoint(5, 5));
  QVERIFY(foundAction);
  QVERIFY(!enabledWhenEmpty);

  // Cancelling the file dialog with non-empty comments is a no-op.
  auto populated = makeProvider(1);
  panel.setCommentProvider(populated);
  int dialogCalls = 0;
  panel.setExportFilePathProvider(
      [&dialogCalls](const QString &, const QString &, const QString &) {
        ++dialogCalls;
        return QString();
      });

  QTimer::singleShot(0, []() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    auto *action = menu->findChild<QAction *>(QStringLiteral("CommentExportAsMarkdownAction"));
    if (action) {
      action->trigger();
    }
    menu->close();
  });

  emit list->customContextMenuRequested(QPoint(5, 5));
  QCOMPARE(dialogCalls, 1);
}

void TestCommentPanel::contextMenuExportAbortsOnFlushFailureOrProviderChange() {
  // 1. A failed view-side flush aborts export and warns the user.
  {
    CommentPanel panel(m_services);
    auto provider = makeProvider(1);
    connect(provider.data(), &CommentProvider::flushBeforeExportRequested, provider.data(),
            [](bool *p_ok) {
              if (p_ok) {
                *p_ok = false;
              }
            });
    panel.setCommentProvider(provider);

    int dialogCalls = 0;
    panel.setExportFilePathProvider(
        [&dialogCalls](const QString &, const QString &, const QString &) {
          ++dialogCalls;
          return QStringLiteral("should-not-be-used.md");
        });

    auto *list = listOf(&panel);
    QVERIFY(list);

    bool warningShown = false;
    QTimer::singleShot(0, [&warningShown]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      auto *action = menu->findChild<QAction *>(QStringLiteral("CommentExportAsMarkdownAction"));
      QTimer::singleShot(0, [&warningShown]() {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
          warningShown = true;
          box->accept();
        }
      });
      if (action) {
        action->trigger();
      }
      menu->close();
    });

    emit list->customContextMenuRequested(QPoint(5, 5));
    QCOMPARE(dialogCalls, 0);
    QVERIFY(warningShown);
  }

  // 2. Rebinding the panel to another provider during flush aborts export.
  {
    CommentPanel panel(m_services);
    auto providerA = makeProvider(1);
    auto providerB = makeProvider(2);
    connect(providerA.data(), &CommentProvider::flushBeforeExportRequested, &panel,
            [&panel, providerB](bool *) { panel.setCommentProvider(providerB); });
    panel.setCommentProvider(providerA);

    int dialogCalls = 0;
    panel.setExportFilePathProvider(
        [&dialogCalls](const QString &, const QString &, const QString &) {
          ++dialogCalls;
          return QStringLiteral("should-not-be-used.md");
        });

    auto *list = listOf(&panel);
    QVERIFY(list);

    QTimer::singleShot(0, []() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        return;
      }
      auto *action = menu->findChild<QAction *>(QStringLiteral("CommentExportAsMarkdownAction"));
      if (action) {
        action->trigger();
      }
      menu->close();
    });

    emit list->customContextMenuRequested(QPoint(5, 5));
    QCOMPARE(dialogCalls, 0);
  }
}

} // namespace tests

QTEST_MAIN(tests::TestCommentPanel)
#include "test_commentpanel.moc"
