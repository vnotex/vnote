#ifndef YEARINREVIEWREPORTSERVICE_H
#define YEARINREVIEWREPORTSERVICE_H

#include <QDate>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <array>
#include <functional>
#include <memory>

#include <core/noncopyable.h>
#include <core/services/activitystatsservice.h>

namespace vnotex {

class NotebookCoreService;
class TagService;

// Collects per-device activity (activity.db) and cross-device notebook metadata
// for a given calendar year and renders a self-contained Markdown report with
// Mermaid charts.
//
// Main-thread only (vxcore activity & metadata queries require the owner thread).
// Supports incremental, event-loop-friendly batched collection via collectAsync()
// so startup and manual invocation never freeze the UI on large vaults.
class YearInReviewReportService : public QObject, private Noncopyable {
  Q_OBJECT

public:
  // Lightweight workflow footprint extracted from SessionConfig by the caller
  // (core_services deliberately does not depend on SessionConfig).
  struct WorkflowFootprint {
    int quickAccessCount = 0;
    int quickNoteSchemeCount = 0;
    bool hasTodoSticker = false;
    bool hasMomoSticker = false;
  };

  struct MonthlyBucket {
    int month = 0; // 1..12
    qint64 activeMs = 0;
    int activeDays = 0;
    int activityNotesCreated = 0;
    int activityNotesRead = 0;
    int activityNotesEdited = 0;
    int metadataNotesCreated = 0;
  };

  struct QuarterlyBucket {
    int quarter = 0; // 1..4
    qint64 activeMs = 0;
    int activeDays = 0;
    int activityNotesCreated = 0;
    int activityNotesEdited = 0;
    int metadataNotesCreated = 0;
  };

  struct DayOfWeekBucket {
    int dayOfWeek = 1; // 1=Mon .. 7=Sun (Qt::DayOfWeek)
    qint64 totalActiveMs = 0;
    int activeDays = 0;
    int notesEdited = 0;
  };

  struct DateSpan {
    int days = 0;
    QDate startDate;
    QDate endDate;
  };

  struct HotNoteEntry {
    QString notebookId;
    QString notebookName;
    QString fileId;
    QString displayPath;
    int reads = 0;
    int edits = 0;
    double score = 0;
    bool isProtected = false;
  };

  struct NotebookSummary {
    QString id;
    QString name;
    bool isBundled = true;
    bool syncEnabled = false;
    bool readOnly = false;
    int totalNotes = 0;
    int totalFolders = 0;
    int notesCreatedInYear = 0;
    int notesModifiedInYear = 0;
    // Distinct notes either created OR modified in the target year.
    int notesTouchedInYear = 0;
    int attachmentsInYear = 0;
    int protectedNotesInYear = 0;
  };

  struct NoteMilestone {
    QString name;
    QString notebookName;
    QDate date;
    bool isValid() const { return date.isValid() && !name.isEmpty(); }
  };

  struct LabelCount {
    QString label;
    int count = 0;
  };

  struct YearInReviewStats {
    int year = 2026;
    QDate generatedDate;

    // --- Activity (per-device activity.db) ---
    bool hasActivityData = false;
    qint64 totalActiveMs = 0;
    int activeDays = 0;
    qint64 avgActiveMsPerActiveDay = 0;
    QDate activityCoverageFrom;
    QDate activityCoverageTo;
    int activityNotesCreated = 0;
    int activityNotesRead = 0;
    int activityNotesEdited = 0;

    std::array<MonthlyBucket, 12> monthly{};
    std::array<QuarterlyBucket, 4> quarterly{};
    std::array<DayOfWeekBucket, 7> dayOfWeek{};

    DateSpan longestStreak;
    DateSpan longestQuietGap;

    QDate peakFocusDate;
    qint64 peakFocusMs = 0;
    QDate peakEditDate;
    int peakEditCount = 0;
    int busiestMonth = 0; // 1..12, 0 if none
    qint64 busiestMonthActiveMs = 0;

    QVector<HotNoteEntry> hotNotes;

    // --- Notebook metadata (cross-device) ---
    int openNotebookCount = 0;
    int bundledNotebookCount = 0;
    int rawNotebookCount = 0;
    int syncEnabledNotebookCount = 0;
    int totalNotesAllTime = 0;
    int totalFoldersAllTime = 0;
    int notesCreatedInYear = 0;
    int notesModifiedInYear = 0;
    int notesTouchedInYear = 0;
    int attachmentsInYear = 0;
    int taggedNotesInYear = 0;
    int protectedNotesInYear = 0;
    int skippedFolders = 0;
    bool truncatedTraversal = false;

    QVector<NotebookSummary> notebooks;
    NoteMilestone firstCreatedNote;
    NoteMilestone latestModifiedNote;

    // Sorted descending by count.
    QVector<LabelCount> formatMix;
    QVector<LabelCount> topTags;
    bool tagsAreAllTimeFallback = false;

    WorkflowFootprint workflow;

    bool hasData() const {
      return hasActivityData || notesCreatedInYear > 0 || notesModifiedInYear > 0;
    }
  };

  using CompletionCallback = std::function<void(const YearInReviewStats &)>;

  YearInReviewReportService(ActivityStatsService *p_activityStats,
                            NotebookCoreService *p_notebookService, TagService *p_tagService,
                            QObject *p_parent = nullptr);
  ~YearInReviewReportService() override;

  // Synchronous collection (intended for unit tests and small vaults).
  YearInReviewStats collect(int p_year) const;
  YearInReviewStats collect(int p_year, const WorkflowFootprint &p_workflow) const;
  // Asynchronous owner-thread batched collection that yields to the Qt event
  // loop between small folder batches so startup never stalls. Calling again
  // cancels any prior in-flight collection.
  void collectAsync(int p_year, const WorkflowFootprint &p_workflow,
                    CompletionCallback p_onComplete);

  // Cancel any in-flight collectAsync() request.
  void cancelPending();

  // Pure analytics helper: populates activity totals, monthly/quarterly/DOW
  // buckets, streaks, quiet gaps, and peaks from an ActivityRange.
  static void analyzeActivityRange(int p_year, const ActivityStatsService::ActivityRange &p_range,
                                   YearInReviewStats &p_stats);

  // Pure Markdown renderer. Escapes all user-derived text for Markdown/HTML
  // safety and sanitizes/uniquifies Mermaid pie labels.
  static QString renderMarkdown(const YearInReviewStats &p_stats);

  // Formatting & escaping helpers exposed for direct unit testing.
  static QString formatDuration(qint64 p_ms);
  static QString escapeMarkdownText(const QString &p_text);
  static QString escapeMarkdownTableCell(const QString &p_text);
  static QString sanitizeMermaidLabel(const QString &p_label);

  static QString reportAddress(int p_year);

private:
  struct PendingNotebookWork {
    QString id;
    QString name;
    QString rootCanonicalPath;
    bool isBundled = true;
    bool syncEnabled = false;
    bool readOnly = false;
    int summaryIndex = -1;
  };

  struct FolderQueueItem {
    int notebookIndex = -1;
    QString folderPath;
    int depth = 0;
  };

  struct CollectionState {
    int year = 2026;
    YearInReviewStats stats;
    QVector<PendingNotebookWork> notebooks;
    QHash<QString, QString> notebookNamesById;
    QVector<FolderQueueItem> folderQueue;
    int queueCursor = 0;
    QSet<QString> visitedCanonicalDirs;
    QHash<QString, int> formatCounts;
    QHash<QString, int> yearTagCounts;
    QVector<ActivityStatsService::HotFile> hotFiles;
    qint64 firstCreatedUtc = 0;
    QString firstCreatedNotebookId;
    QString firstCreatedRelPath;
    qint64 latestModifiedUtc = 0;
    QString latestModifiedNotebookId;
    QString latestModifiedRelPath;
    CompletionCallback onComplete;
  };

  std::unique_ptr<CollectionState> beginCollection(int p_year,
                                                   const WorkflowFootprint &p_workflow) const;
  // Processes up to p_maxFolders from state->folderQueue. Returns true when done.
  bool stepCollection(CollectionState &p_state, int p_maxFolders) const;
  void finishCollection(CollectionState &p_state) const;

  void scheduleNextBatch();

  ActivityStatsService *m_activityStats = nullptr;
  NotebookCoreService *m_notebookService = nullptr;
  TagService *m_tagService = nullptr;

  std::unique_ptr<CollectionState> m_pending;
  quint64 m_generation = 0;
};

} // namespace vnotex

#endif // YEARINREVIEWREPORTSERVICE_H
