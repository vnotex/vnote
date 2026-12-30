// GUILESS unit and integration tests for YearInReviewReportService.

#include <QtTest>

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>

#include <core/services/activitystatsservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/tagservice.h>
#include <core/services/yearinreviewreportservice.h>

#include <vxcore/vxcore.h>

using namespace vnotex;

namespace tests {

class TestYearInReviewReportService : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  void test_analyzeActivityRangeMetricsAndStreaks();
  void test_renderMarkdownContainsMermaidChartsAndTables();
  void test_renderMarkdownEscapesHtmlMarkdownAndMermaidLabels();
  void test_renderMarkdownEmptyState();
  void test_collectNotebookMetadataAndTagsAndPrivacy();
  void test_collectAsyncProducesSameStatsAsSync();
  void test_collectLiveActivityCurrentYear();
  void test_deletedHotFileIsAnonymized();
  void test_collectAsyncMultiBatchAndCancellation();
  void test_renderMarkdownEmptyStateWithIncompleteTraversal();
  void test_asyncMidScanDeletionAnonymizesHotNoteAndMilestone();
  void test_malformedEncryptedMetadataIsTreatedAsProtected();
  void test_rawNotebookOrdinaryNoteIsNotSuppressed();

private:
  VxCoreContextHandle m_context = nullptr;
};

void TestYearInReviewReportService::initTestCase() {
  vxcore_set_test_mode(1);
  const VxCoreError err = vxcore_context_create(nullptr, &m_context);
  QCOMPARE(err, VXCORE_OK);
  QVERIFY(m_context != nullptr);
}

void TestYearInReviewReportService::cleanupTestCase() {
  if (m_context) {
    vxcore_context_destroy(m_context);
    m_context = nullptr;
  }
}

void TestYearInReviewReportService::test_analyzeActivityRangeMetricsAndStreaks() {
  ActivityStatsService::ActivityRange range;
  range.from = QDate(2026, 1, 1);
  range.to = QDate(2026, 12, 31);

  // Streak of 3 days: Jan 2, 3, 4 (2026-01-02 is Friday).
  // Quiet gap: Jan 5..Jan 9 (5 days).
  // Streak of 2 days: Jan 10, 11 (Sat, Sun).
  // Another day in July (peak focus + peak edits).
  // Out-of-year day in 2025 should be ignored.
  const QVector<ActivityStatsService::ActivityDay> days = {
      {QDate(2025, 12, 31), 3600000, 1, 1, 1}, {QDate(2026, 1, 4), 1800000, 0, 2, 1},
      {QDate(2026, 1, 2), 3600000, 1, 4, 2},   {QDate(2026, 1, 3), 2400000, 1, 3, 3},
      {QDate(2026, 1, 10), 1200000, 0, 1, 1},  {QDate(2026, 1, 11), 600000, 0, 2, 0},
      {QDate(2026, 7, 15), 7200000, 2, 10, 9},
  };
  range.daily = days;

  YearInReviewReportService::YearInReviewStats stats;
  YearInReviewReportService::analyzeActivityRange(2026, range, stats);

  QVERIFY(stats.hasActivityData);
  QCOMPARE(stats.activeDays, 6);
  QCOMPARE(stats.totalActiveMs, qint64(16800000));
  QCOMPARE(stats.avgActiveMsPerActiveDay, qint64(2800000));
  QCOMPARE(stats.activityCoverageFrom, QDate(2026, 1, 2));
  QCOMPARE(stats.activityCoverageTo, QDate(2026, 7, 15));
  QCOMPARE(stats.activityNotesCreated, 4);
  QCOMPARE(stats.activityNotesRead, 22);
  QCOMPARE(stats.activityNotesEdited, 16);

  QCOMPARE(stats.longestStreak.days, 3);
  QCOMPARE(stats.longestStreak.startDate, QDate(2026, 1, 2));
  QCOMPARE(stats.longestStreak.endDate, QDate(2026, 1, 4));

  // Largest gap is Jan 12 .. Jul 14 (184 days).
  QCOMPARE(stats.longestQuietGap.startDate, QDate(2026, 1, 12));
  QCOMPARE(stats.longestQuietGap.endDate, QDate(2026, 7, 14));
  QCOMPARE(stats.longestQuietGap.days, 184);

  QCOMPARE(stats.peakFocusDate, QDate(2026, 7, 15));
  QCOMPARE(stats.peakFocusMs, qint64(7200000));
  QCOMPARE(stats.peakEditDate, QDate(2026, 7, 15));
  QCOMPARE(stats.peakEditCount, 9);

  // January total activeMs = 3.6 + 2.4 + 1.8 + 1.2 + 0.6 = 9.6M ms > July 7.2M ms.
  QCOMPARE(stats.busiestMonth, 1);
  QCOMPARE(stats.busiestMonthActiveMs, qint64(9600000));
  QCOMPARE(stats.quarterly[0].activeDays, 5);
  QCOMPARE(stats.quarterly[2].activeDays, 1);
}

void TestYearInReviewReportService::test_renderMarkdownContainsMermaidChartsAndTables() {
  YearInReviewReportService::YearInReviewStats stats;
  stats.year = 2026;
  stats.generatedDate = QDate(2026, 12, 31);
  stats.hasActivityData = true;
  stats.totalActiveMs = 14400000; // 4h
  stats.activeDays = 2;
  stats.avgActiveMsPerActiveDay = 7200000;
  stats.activityCoverageFrom = QDate(2026, 3, 1);
  stats.activityCoverageTo = QDate(2026, 11, 20);
  stats.activityNotesCreated = 5;
  stats.activityNotesRead = 20;
  stats.activityNotesEdited = 10;
  for (int m = 0; m < 12; ++m) {
    stats.monthly[m].month = m + 1;
  }
  for (int q = 0; q < 4; ++q) {
    stats.quarterly[q].quarter = q + 1;
  }
  for (int d = 0; d < 7; ++d) {
    stats.dayOfWeek[d].dayOfWeek = d + 1;
  }
  stats.monthly[2].activeMs = 7200000;
  stats.monthly[2].activeDays = 1;
  stats.monthly[10].activeMs = 7200000;
  stats.monthly[10].activeDays = 1;
  stats.openNotebookCount = 2;
  stats.bundledNotebookCount = 2;
  stats.notesCreatedInYear = 12;
  stats.notesModifiedInYear = 15;
  stats.notesTouchedInYear = 18;
  stats.taggedNotesInYear = 9;
  stats.notebooks = {
      {QStringLiteral("nb1"), QStringLiteral("Work"), true, true, false, 30, 4, 8, 10, 12, 2, 0},
      {QStringLiteral("nb2"), QStringLiteral("Personal"), true, false, true, 10, 2, 4, 5, 6, 0, 0},
  };
  stats.formatMix = {
      {QStringLiteral("Markdown (.md)"), 14},
      {QStringLiteral("TODO (.todo)"), 4},
  };
  stats.topTags = {{QStringLiteral("cpp"), 6}, {QStringLiteral("design"), 3}};
  stats.workflow = {4, 2, true, true};

  const QString md = YearInReviewReportService::renderMarkdown(stats);
  QVERIFY(md.contains(QStringLiteral("# 2026 Year in Review")));
  QVERIFY(md.contains(QStringLiteral("```mermaid\nxychart-beta\n")));
  QVERIFY(md.contains(QStringLiteral("```mermaid\npie showData\n")));
  QVERIFY(md.contains(QStringLiteral("Active Notes by Notebook (2026)")));
  QVERIFY(md.contains(QStringLiteral("Note Formats in 2026")));
  QVERIFY(md.contains(QStringLiteral("Quick Access pins: **4**")));
  QVERIFY(md.contains(QStringLiteral("TODO, Momo")));
  QVERIFY(md.contains(QStringLiteral("Read-Only")));
}

void TestYearInReviewReportService::test_renderMarkdownEscapesHtmlMarkdownAndMermaidLabels() {
  YearInReviewReportService::YearInReviewStats stats;
  stats.year = 2026;
  stats.generatedDate = QDate(2026, 12, 31);
  stats.openNotebookCount = 2;
  stats.notesCreatedInYear = 2;
  stats.notesModifiedInYear = 2;
  stats.notesTouchedInYear = 2;
  for (int m = 0; m < 12; ++m) {
    stats.monthly[m].month = m + 1;
  }
  for (int q = 0; q < 4; ++q) {
    stats.quarterly[q].quarter = q + 1;
  }
  for (int d = 0; d < 7; ++d) {
    stats.dayOfWeek[d].dayOfWeek = d + 1;
  }
  stats.monthly[0].metadataNotesCreated = 2;

  // Two distinct notebooks whose sanitized Mermaid labels collide.
  const QString hostileName1 = QStringLiteral("NB <img src=x onerror=alert(1)> | [a](b)\nline2");
  const QString hostileName2 = QStringLiteral("NB \"img\" : [a] \\ #test");
  stats.notebooks = {
      {QStringLiteral("nb1"), hostileName1, true, false, false, 1, 0, 1, 1, 1, 0, 0},
      {QStringLiteral("nb2"), hostileName2, true, false, false, 1, 0, 1, 1, 1, 0, 0},
      {QStringLiteral("nb3"), QStringLiteral("Same:Name"), true, false, false, 1, 0, 1, 1, 1, 0, 0},
      {QStringLiteral("nb4"), QStringLiteral("Same\"Name"), true, false, false, 1, 0, 1, 1, 1, 0,
       0},
  };
  stats.hotNotes = {
      {QStringLiteral("nb1"), hostileName1, QStringLiteral("f1"),
       QStringLiteral("![evil](http://x) | <script>alert(1)</script>"), 5, 2, 7.0, false},
  };
  stats.topTags = {{QStringLiteral("<b>tag|1</b>"), 2}};
  stats.firstCreatedNote = {QStringLiteral("<svg onload=alert(1)>note.md"), hostileName1,
                            QDate(2026, 1, 5)};

  const QString md = YearInReviewReportService::renderMarkdown(stats);

  // Raw HTML tags and unescaped image/link syntax must never appear.
  QVERIFY(!md.contains(QStringLiteral("<img")));
  QVERIFY(!md.contains(QStringLiteral("<script>")));
  QVERIFY(!md.contains(QStringLiteral("<svg")));
  QVERIFY(!md.contains(QStringLiteral("<b>")));
  QVERIFY(!md.contains(QStringLiteral("![evil](http://x)")));
  QVERIFY(md.contains(QStringLiteral("&lt;img")));
  QVERIFY(md.contains(QStringLiteral("&lt;script&gt;")));
  QVERIFY(md.contains(QStringLiteral("\\!\\[evil\\]\\(http://x\\)")));

  // Duplicate sanitized pie labels ("Same Name") must be uniquified with " (2)".
  QVERIFY(md.contains(QStringLiteral("\"Same Name\" : 1")));
  QVERIFY(md.contains(QStringLiteral("\"Same Name (2)\" : 1")));
}

void TestYearInReviewReportService::test_renderMarkdownEmptyState() {
  YearInReviewReportService::YearInReviewStats stats;
  stats.year = 2026;
  stats.generatedDate = QDate(2026, 12, 31);

  QVERIFY(!stats.hasData());
  const QString md = YearInReviewReportService::renderMarkdown(stats);
  QVERIFY(md.contains(QStringLiteral("# 2026 Year in Review")));
  QVERIFY(
      md.contains(QStringLiteral("No activity or notebook changes were recorded for 2026 yet.")));
  QVERIFY(!md.contains(QStringLiteral("```mermaid")));
}

void TestYearInReviewReportService::test_collectNotebookMetadataAndTagsAndPrivacy() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("Journal 2026")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  // Create notes: two in 2026 (one markdown with tag, one .todo), one in 2025, one .vne in 2026.
  QVERIFY(!notebookService.createFile(nbId, QString(), QStringLiteral("jan_note.md")).isEmpty());
  QVERIFY(!notebookService.createFile(nbId, QString(), QStringLiteral("tasks.todo")).isEmpty());
  QVERIFY(!notebookService.createFile(nbId, QString(), QStringLiteral("old_2025.md")).isEmpty());
  QVERIFY(!notebookService.createFile(nbId, QString(), QStringLiteral("secret.vne")).isEmpty());

  const qint64 jan2026 =
      QDateTime(QDate(2026, 1, 15), QTime(10, 0), QTimeZone::UTC).toMSecsSinceEpoch();
  const qint64 oct2026 =
      QDateTime(QDate(2026, 10, 20), QTime(10, 0), QTimeZone::UTC).toMSecsSinceEpoch();
  const qint64 mid2025 =
      QDateTime(QDate(2025, 6, 10), QTime(10, 0), QTimeZone::UTC).toMSecsSinceEpoch();

  QVERIFY(notebookService.createTag(nbId, QStringLiteral("retrospective")));
  QVERIFY(notebookService.updateFileTags(nbId, QStringLiteral("jan_note.md"),
                                         {QStringLiteral("retrospective")}));

  QVERIFY(
      notebookService.updateNodeTimestamps(nbId, QStringLiteral("jan_note.md"), jan2026, jan2026));
  QVERIFY(
      notebookService.updateNodeTimestamps(nbId, QStringLiteral("tasks.todo"), oct2026, oct2026));
  QVERIFY(
      notebookService.updateNodeTimestamps(nbId, QStringLiteral("old_2025.md"), mid2025, mid2025));
  QVERIFY(
      notebookService.updateNodeTimestamps(nbId, QStringLiteral("secret.vne"), jan2026, oct2026));
  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);
  YearInReviewReportService::WorkflowFootprint workflow{3, 1, true, false};
  const auto stats = reportService.collect(2026, workflow);

  QVERIFY(stats.hasData());
  QVERIFY(stats.openNotebookCount >= 1);

  const auto it = std::find_if(
      stats.notebooks.cbegin(), stats.notebooks.cend(),
      [&nbId](const YearInReviewReportService::NotebookSummary &nb) { return nb.id == nbId; });
  QVERIFY(it != stats.notebooks.cend());
  QCOMPARE(it->name, QStringLiteral("Journal 2026"));
  QCOMPARE(it->totalNotes, 4);
  QCOMPARE(it->notesCreatedInYear, 3);
  QCOMPARE(it->notesModifiedInYear, 3);
  QCOMPARE(it->notesTouchedInYear, 3);
  QCOMPARE(it->protectedNotesInYear, 1);

  // Protected note title must not appear in milestones or rendered Markdown.
  QCOMPARE(stats.firstCreatedNote.name, QStringLiteral("jan_note.md"));
  QCOMPARE(stats.latestModifiedNote.name, QStringLiteral("tasks.todo"));
  const QString md = YearInReviewReportService::renderMarkdown(stats);
  QVERIFY(!md.contains(QStringLiteral("secret.vne")));
  QVERIFY(md.contains(QStringLiteral("retrospective")));
  QVERIFY(md.contains(QStringLiteral("Protected notes active in 2026: **1**")));

  QVERIFY(notebookService.closeNotebook(nbId));
}

void TestYearInReviewReportService::test_collectAsyncProducesSameStatsAsSync() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_async_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("Async NB")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());
  QVERIFY(!notebookService.createFile(nbId, QString(), QStringLiteral("note.md")).isEmpty());
  const qint64 may2026 =
      QDateTime(QDate(2026, 5, 1), QTime(12, 0), QTimeZone::UTC).toMSecsSinceEpoch();
  QVERIFY(notebookService.updateNodeTimestamps(nbId, QStringLiteral("note.md"), may2026, may2026));

  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);
  const auto syncStats = reportService.collect(2026);

  bool finished = false;
  YearInReviewReportService::YearInReviewStats asyncStats;
  reportService.collectAsync(2026, {},
                             [&](const YearInReviewReportService::YearInReviewStats &p_stats) {
                               asyncStats = p_stats;
                               finished = true;
                             });

  QVERIFY(QTest::qWaitFor([&]() { return finished; }, 5000));
  QCOMPARE(asyncStats.openNotebookCount, syncStats.openNotebookCount);
  QCOMPARE(asyncStats.notesCreatedInYear, syncStats.notesCreatedInYear);
  QCOMPARE(asyncStats.notesModifiedInYear, syncStats.notesModifiedInYear);
  QCOMPARE(asyncStats.totalActiveMs, syncStats.totalActiveMs);

  QVERIFY(notebookService.closeNotebook(nbId));
}

void TestYearInReviewReportService::test_collectLiveActivityCurrentYear() {
  // vxcore records activity against the device's current local calendar date,
  // so verify live end-to-end activity recording against QDate::currentDate().year().
  const int currentYear = QDate::currentDate().year();
  QCOMPARE(vxcore_activity_add_focus_time(m_context, 180000), VXCORE_OK);
  QCOMPARE(vxcore_activity_flush(m_context), VXCORE_OK);

  ActivityStatsService activityStats(m_context);
  YearInReviewReportService reportService(&activityStats, nullptr, nullptr);
  const auto stats = reportService.collect(currentYear);

  QVERIFY(stats.hasActivityData);
  QVERIFY(stats.totalActiveMs >= 180000);
  QVERIFY(stats.activeDays >= 1);
}

void TestYearInReviewReportService::test_deletedHotFileIsAnonymized() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_deleted_hot_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("Deleted Hot NB")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  const QString secretName = QStringLiteral("removed_on_disk_secret.md");
  QVERIFY(!notebookService.createFile(nbId, QString(), secretName).isEmpty());

  // Record many reads so this file is guaranteed to appear in top hot files for current year.
  for (int i = 0; i < 50; ++i) {
    QCOMPARE(vxcore_activity_record_read(m_context, nbId.toUtf8().constData(),
                                         secretName.toUtf8().constData()),
             VXCORE_OK);
  }
  QCOMPARE(vxcore_activity_flush(m_context), VXCORE_OK);

  // Remove the backing file on disk while leaving its notebook metadata intact.
  const QString absPath = notebookService.buildAbsolutePath(nbId, secretName);
  QVERIFY(!absPath.isEmpty());
  QVERIFY(QFile::remove(absPath));

  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);
  const auto stats = reportService.collect(QDate::currentDate().year());
  const QString md = YearInReviewReportService::renderMarkdown(stats);

  // The missing file's title must not be disclosed in hot notes or rendered Markdown.
  QVERIFY(!md.contains(secretName));
  bool foundAnonymized = false;
  for (const auto &hn : stats.hotNotes) {
    if (hn.notebookId == nbId && hn.reads >= 50) {
      QCOMPARE(hn.displayPath, QStringLiteral("Archived or removed note"));
      foundAnonymized = true;
    }
  }
  QVERIFY(foundAnonymized);

  QVERIFY(notebookService.closeNotebook(nbId));
}

void TestYearInReviewReportService::test_collectAsyncMultiBatchAndCancellation() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_multibatch_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("MultiBatch NB")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  // Create > 16 folders (kFoldersPerBatch == 16) to force multiple async event-loop batches.
  const qint64 jun2026 =
      QDateTime(QDate(2026, 6, 15), QTime(12, 0), QTimeZone::UTC).toMSecsSinceEpoch();
  for (int i = 0; i < 20; ++i) {
    const QString folderName = QStringLiteral("folder_%1").arg(i, 2, 10, QLatin1Char('0'));
    QVERIFY(!notebookService.createFolder(nbId, QString(), folderName).isEmpty());
    const QString fileName = QStringLiteral("n_%1.md").arg(i);
    QVERIFY(!notebookService.createFile(nbId, folderName, fileName).isEmpty());
    QVERIFY(notebookService.updateNodeTimestamps(nbId, folderName + QLatin1Char('/') + fileName,
                                                 jun2026, jun2026));
  }

  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);

  // Start an async collection and immediately cancel it via a second request;
  // only the second callback must fire.
  int firstCalls = 0;
  int secondCalls = 0;
  YearInReviewReportService::YearInReviewStats secondStats;
  reportService.collectAsync(
      2026, {}, [&](const YearInReviewReportService::YearInReviewStats &) { ++firstCalls; });
  reportService.collectAsync(2026, {},
                             [&](const YearInReviewReportService::YearInReviewStats &p_stats) {
                               secondStats = p_stats;
                               ++secondCalls;
                             });

  QVERIFY(QTest::qWaitFor([&]() { return secondCalls == 1; }, 5000));
  QCOMPARE(firstCalls, 0);
  QCOMPARE(secondCalls, 1);
  const auto it = std::find_if(
      secondStats.notebooks.cbegin(), secondStats.notebooks.cend(),
      [&nbId](const YearInReviewReportService::NotebookSummary &nb) { return nb.id == nbId; });
  QVERIFY(it != secondStats.notebooks.cend());
  QCOMPARE(it->totalFolders, 20);
  QCOMPARE(it->notesCreatedInYear, 20);

  QVERIFY(notebookService.closeNotebook(nbId));
}

void TestYearInReviewReportService::test_renderMarkdownEmptyStateWithIncompleteTraversal() {
  {
    YearInReviewReportService::YearInReviewStats stats;
    stats.year = 2026;
    stats.skippedFolders = 3;
    const QString md = YearInReviewReportService::renderMarkdown(stats);
    QVERIFY(md.contains(QStringLiteral("3 folders were skipped")));
    QVERIFY(md.contains(QStringLiteral("scanned portion of 2026")));
    QVERIFY(!md.contains(QStringLiteral("No activity or notebook changes were recorded")));
  }
  {
    YearInReviewReportService::YearInReviewStats stats;
    stats.year = 2026;
    stats.truncatedTraversal = true;
    const QString md = YearInReviewReportService::renderMarkdown(stats);
    QVERIFY(md.contains(QStringLiteral("folder traversal limit")));
    QVERIFY(md.contains(QStringLiteral("scanned portion of 2026")));
  }
}

void TestYearInReviewReportService::test_asyncMidScanDeletionAnonymizesHotNoteAndMilestone() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_midscan_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("MidScan NB")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  const int currentYear = QDate::currentDate().year();
  const QString targetName = QStringLiteral("midscan_vanished_secret.md");
  QVERIFY(!notebookService.createFile(nbId, QString(), targetName).isEmpty());
  const qint64 janCurrent =
      QDateTime(QDate(currentYear, 1, 2), QTime(10, 0), QTimeZone::UTC).toMSecsSinceEpoch();
  QVERIFY(notebookService.updateNodeTimestamps(nbId, targetName, janCurrent, janCurrent));

  // Ensure it is a top hot file for currentYear.
  for (int i = 0; i < 60; ++i) {
    QCOMPARE(vxcore_activity_record_read(m_context, nbId.toUtf8().constData(),
                                         targetName.toUtf8().constData()),
             VXCORE_OK);
  }
  QCOMPARE(vxcore_activity_flush(m_context), VXCORE_OK);

  // Add 20 subfolders so async collection spans > 1 batch (batch size == 16).
  for (int i = 0; i < 20; ++i) {
    QVERIFY(
        !notebookService.createFolder(nbId, QString(), QStringLiteral("sub_%1").arg(i)).isEmpty());
  }

  const QString absPath = notebookService.buildAbsolutePath(nbId, targetName);
  QVERIFY(QFileInfo::exists(absPath));

  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);
  bool done = false;
  YearInReviewReportService::YearInReviewStats stats;
  reportService.collectAsync(currentYear, {},
                             [&](const YearInReviewReportService::YearInReviewStats &p_stats) {
                               stats = p_stats;
                               done = true;
                             });

  // Process the first batch (which scans root and observes targetName), then
  // remove the backing file before the second batch completes finishCollection().
  QCoreApplication::processEvents();
  QVERIFY(!done);
  QVERIFY(QFile::remove(absPath));

  QVERIFY(QTest::qWaitFor([&]() { return done; }, 5000));
  const QString md = YearInReviewReportService::renderMarkdown(stats);
  QVERIFY(!md.contains(YearInReviewReportService::escapeMarkdownTableCell(targetName)));
  QVERIFY(stats.firstCreatedNote.name != targetName);
  QVERIFY(stats.latestModifiedNote.name != targetName);
  bool foundAnonymizedHot = false;
  for (const auto &hn : stats.hotNotes) {
    if (hn.notebookId == nbId && hn.reads >= 60) {
      QCOMPARE(hn.displayPath, QStringLiteral("Archived or removed note"));
      foundAnonymizedHot = true;
    }
  }
  QVERIFY(foundAnonymizedHot);

  QVERIFY(notebookService.closeNotebook(nbId));
}

void TestYearInReviewReportService::test_malformedEncryptedMetadataIsTreatedAsProtected() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_malformed_enc_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("Malformed Enc NB")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Bundled);
  QVERIFY(!nbId.isEmpty());

  const QString noteName = QStringLiteral("malformed_marker.md");
  QVERIFY(!notebookService.createFile(nbId, QString(), noteName).isEmpty());
  // Non-boolean encrypted marker (string "yes") must fail closed as protected.
  QVERIFY(
      notebookService.updateFileMetadata(nbId, noteName, QStringLiteral(R"({"encrypted":"yes"})")));
  const qint64 feb2026 =
      QDateTime(QDate(2026, 2, 10), QTime(10, 0), QTimeZone::UTC).toMSecsSinceEpoch();
  QVERIFY(notebookService.updateNodeTimestamps(nbId, noteName, feb2026, feb2026));

  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);
  const auto stats = reportService.collect(2026);

  const auto it = std::find_if(
      stats.notebooks.cbegin(), stats.notebooks.cend(),
      [&nbId](const YearInReviewReportService::NotebookSummary &nb) { return nb.id == nbId; });
  QVERIFY(it != stats.notebooks.cend());
  QCOMPARE(it->protectedNotesInYear, 1);
  QVERIFY(stats.firstCreatedNote.name != noteName);
  QVERIFY(stats.latestModifiedNote.name != noteName);
  const QString md = YearInReviewReportService::renderMarkdown(stats);
  QVERIFY(!md.contains(YearInReviewReportService::escapeMarkdownText(noteName)));

  QVERIFY(notebookService.closeNotebook(nbId));
}

void TestYearInReviewReportService::test_rawNotebookOrdinaryNoteIsNotSuppressed() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  HookManager hookManager;
  ActivityStatsService activityStats(m_context);
  NotebookCoreService notebookService(m_context);
  TagService tagService(m_context, &hookManager);

  const QString nbRoot = QDir(tempDir.path()).filePath(QStringLiteral("yir_raw_nb"));
  const QString nbConfig = QString::fromUtf8(
      QJsonDocument(QJsonObject{{QStringLiteral("name"), QStringLiteral("Raw Notes")}})
          .toJson(QJsonDocument::Compact));
  const QString nbId = notebookService.createNotebook(nbRoot, nbConfig, NotebookType::Raw);
  QVERIFY(!nbId.isEmpty());

  const QString noteName = QStringLiteral("raw_note.md");
  QVERIFY(!notebookService.createFile(nbId, QString(), noteName).isEmpty());
  const int currentYear = QDate::currentDate().year();

  YearInReviewReportService reportService(&activityStats, &notebookService, &tagService);
  const auto stats = reportService.collect(currentYear);

  const auto it = std::find_if(
      stats.notebooks.cbegin(), stats.notebooks.cend(),
      [&nbId](const YearInReviewReportService::NotebookSummary &nb) { return nb.id == nbId; });
  QVERIFY(it != stats.notebooks.cend());
  QVERIFY(!it->isBundled);
  QCOMPARE(it->totalNotes, 1);
  // Ordinary raw-notebook note must NOT be suppressed as unavailable.
  QVERIFY(stats.firstCreatedNote.isValid() || stats.latestModifiedNote.isValid());

  QVERIFY(notebookService.closeNotebook(nbId));
}

} // namespace tests

QTEST_GUILESS_MAIN(tests::TestYearInReviewReportService)
#include "test_yearinreviewreportservice.moc"
