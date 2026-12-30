#include "yearinreviewreportservice.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <limits>

#include <core/services/notebookcoreservice.h>
#include <core/services/tagservice.h>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

namespace {

constexpr int kFoldersPerBatch = 16;
constexpr int kMaxFoldersVisited = 8000;
constexpr int kMaxFolderDepth = 64;
constexpr int kHotFilesLimit = 10;
constexpr int kTopTagsLimit = 10;

QString monthShortName(int p_month) {
  switch (p_month) {
  case 1:
    return YearInReviewReportService::tr("Jan");
  case 2:
    return YearInReviewReportService::tr("Feb");
  case 3:
    return YearInReviewReportService::tr("Mar");
  case 4:
    return YearInReviewReportService::tr("Apr");
  case 5:
    return YearInReviewReportService::tr("May");
  case 6:
    return YearInReviewReportService::tr("Jun");
  case 7:
    return YearInReviewReportService::tr("Jul");
  case 8:
    return YearInReviewReportService::tr("Aug");
  case 9:
    return YearInReviewReportService::tr("Sep");
  case 10:
    return YearInReviewReportService::tr("Oct");
  case 11:
    return YearInReviewReportService::tr("Nov");
  case 12:
    return YearInReviewReportService::tr("Dec");
  default:
    return QString();
  }
}

QString dayOfWeekName(int p_dow) {
  switch (p_dow) {
  case 1:
    return YearInReviewReportService::tr("Monday");
  case 2:
    return YearInReviewReportService::tr("Tuesday");
  case 3:
    return YearInReviewReportService::tr("Wednesday");
  case 4:
    return YearInReviewReportService::tr("Thursday");
  case 5:
    return YearInReviewReportService::tr("Friday");
  case 6:
    return YearInReviewReportService::tr("Saturday");
  case 7:
    return YearInReviewReportService::tr("Sunday");
  default:
    return QString();
  }
}

QString formatNumber(qint64 p_value) { return QLocale::c().toString(p_value); }

QString formatDecimal(double p_value, int p_precision = 1) {
  return QString::number(p_value, 'f', p_precision);
}

bool hasProtectedMetadataMarker(const QJsonValue &p_metadataVal) {
  if (!p_metadataVal.isObject()) {
    return !p_metadataVal.isUndefined() && !p_metadataVal.isNull();
  }
  const QJsonObject meta = p_metadataVal.toObject();
  const auto it = meta.constFind(QLatin1String(vxcore::kJsonKeyEncrypted));
  if (it == meta.constEnd()) {
    return false;
  }
  // Fail closed: any present non-boolean encrypted marker (e.g. "true", 1, object)
  // is treated as protected, matching vxcore's StandardBufferProvider::SetFileState.
  return !it->isBool() || it->toBool();
}

bool isProtectedEntry(const FolderEntry &p_entry) {
  if (p_entry.m_name.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive)) {
    return true;
  }
  return hasProtectedMetadataMarker(p_entry.m_metadata);
}

QString classifyFormatLabel(const QString &p_fileName) {
  const int dotIdx = p_fileName.lastIndexOf(QLatin1Char('.'));
  if (dotIdx <= 0 || dotIdx + 1 >= p_fileName.size()) {
    return YearInReviewReportService::tr("Other");
  }
  const QString ext = p_fileName.mid(dotIdx + 1).toLower();
  if (ext == QLatin1String("md") || ext == QLatin1String("markdown") ||
      ext == QLatin1String("mkd")) {
    return QStringLiteral("Markdown (.md)");
  }
  if (ext == QLatin1String("todo")) {
    return QStringLiteral("TODO (.todo)");
  }
  if (ext == QLatin1String("momo")) {
    return QStringLiteral("Momo (.momo)");
  }
  if (ext == QLatin1String("typ")) {
    return QStringLiteral("Typst (.typ)");
  }
  if (ext == QLatin1String("adoc") || ext == QLatin1String("asciidoc")) {
    return QStringLiteral("AsciiDoc (.adoc)");
  }
  if (ext == QLatin1String("mm") || ext == QLatin1String("vmm")) {
    return YearInReviewReportService::tr("Mind Map");
  }
  if (ext == QLatin1String("pdf")) {
    return QStringLiteral("PDF (.pdf)");
  }
  if (ext == QLatin1String("txt")) {
    return YearInReviewReportService::tr("Text (.txt)");
  }
  if (ext == QLatin1String("vne")) {
    return YearInReviewReportService::tr("Protected (.vne)");
  }
  return QStringLiteral(".%1").arg(ext);
}

QVector<YearInReviewReportService::LabelCount>
sortAndTruncateCounts(const QHash<QString, int> &p_counts, int p_limit) {
  QVector<YearInReviewReportService::LabelCount> out;
  out.reserve(p_counts.size());
  for (auto it = p_counts.constBegin(); it != p_counts.constEnd(); ++it) {
    if (it.value() > 0) {
      out.append({it.key(), it.value()});
    }
  }
  std::sort(out.begin(), out.end(),
            [](const YearInReviewReportService::LabelCount &a,
               const YearInReviewReportService::LabelCount &b) {
              if (a.count != b.count) {
                return a.count > b.count;
              }
              return a.label.compare(b.label, Qt::CaseInsensitive) < 0;
            });
  if (p_limit > 0 && out.size() > p_limit) {
    out.resize(p_limit);
  }
  return out;
}

// Ensures every pie slice has a unique, non-empty, Mermaid-safe label so
// Mermaid's internal section map never silently drops duplicate labels.
QVector<QPair<QString, int>>
preparePieSlices(const QVector<YearInReviewReportService::LabelCount> &p_items, int p_maxSlices) {
  QVector<QPair<QString, int>> slices;
  int otherTotal = 0;
  for (int i = 0; i < p_items.size(); ++i) {
    const auto &item = p_items.at(i);
    if (item.count <= 0) {
      continue;
    }
    if (slices.size() < p_maxSlices) {
      slices.append({YearInReviewReportService::sanitizeMermaidLabel(item.label), item.count});
    } else {
      otherTotal += item.count;
    }
  }
  if (otherTotal > 0) {
    slices.append(
        {YearInReviewReportService::sanitizeMermaidLabel(YearInReviewReportService::tr("Other")),
         otherTotal});
  }

  QSet<QString> used;
  for (auto &slice : slices) {
    QString base =
        slice.first.isEmpty()
            ? YearInReviewReportService::sanitizeMermaidLabel(YearInReviewReportService::tr("Item"))
            : slice.first;
    if (base.isEmpty()) {
      base = QStringLiteral("Item");
    }
    QString candidate = base;
    int suffix = 2;
    while (used.contains(candidate)) {
      candidate = QStringLiteral("%1 (%2)").arg(base).arg(suffix++);
    }
    used.insert(candidate);
    slice.first = candidate;
  }
  return slices;
}

bool isWithinRoot(const QString &p_rootCanonical, const QString &p_dirCanonical) {
  if (p_rootCanonical.isEmpty() || p_dirCanonical.isEmpty()) {
    return true;
  }
  const Qt::CaseSensitivity cs =
#ifdef Q_OS_WIN
      Qt::CaseInsensitive;
#else
      Qt::CaseSensitive;
#endif
  if (p_dirCanonical.compare(p_rootCanonical, cs) == 0) {
    return true;
  }
  QString prefix = p_rootCanonical;
  if (!prefix.endsWith(QLatin1Char('/'))) {
    prefix += QLatin1Char('/');
  }
  return p_dirCanonical.startsWith(prefix, cs);
}

} // namespace

YearInReviewReportService::YearInReviewReportService(ActivityStatsService *p_activityStats,
                                                     NotebookCoreService *p_notebookService,
                                                     TagService *p_tagService, QObject *p_parent)
    : QObject(p_parent), m_activityStats(p_activityStats), m_notebookService(p_notebookService),
      m_tagService(p_tagService) {}

YearInReviewReportService::~YearInReviewReportService() { cancelPending(); }

QString YearInReviewReportService::reportAddress(int p_year) {
  return QStringLiteral("vx://year-in-review/%1").arg(p_year);
}

void YearInReviewReportService::cancelPending() {
  ++m_generation;
  m_pending.reset();
}

YearInReviewReportService::YearInReviewStats YearInReviewReportService::collect(int p_year) const {
  return collect(p_year, WorkflowFootprint{});
}

YearInReviewReportService::YearInReviewStats
YearInReviewReportService::collect(int p_year, const WorkflowFootprint &p_workflow) const {
  auto state = beginCollection(p_year, p_workflow);
  while (!stepCollection(*state, std::numeric_limits<int>::max())) {
  }
  finishCollection(*state);
  return state->stats;
}

void YearInReviewReportService::collectAsync(int p_year, const WorkflowFootprint &p_workflow,
                                             CompletionCallback p_onComplete) {
  cancelPending();
  m_pending = beginCollection(p_year, p_workflow);
  m_pending->onComplete = std::move(p_onComplete);
  scheduleNextBatch();
}

void YearInReviewReportService::scheduleNextBatch() {
  const quint64 gen = m_generation;
  const QPointer<YearInReviewReportService> self(this);
  QTimer::singleShot(0, this, [self, gen]() {
    if (!self || gen != self->m_generation || !self->m_pending) {
      return;
    }
    if (!self->stepCollection(*self->m_pending, kFoldersPerBatch)) {
      self->scheduleNextBatch();
      return;
    }
    auto state = std::move(self->m_pending);
    self->finishCollection(*state);
    if (state->onComplete) {
      state->onComplete(state->stats);
    }
  });
}

std::unique_ptr<YearInReviewReportService::CollectionState>
YearInReviewReportService::beginCollection(int p_year, const WorkflowFootprint &p_workflow) const {
  auto state = std::make_unique<CollectionState>();
  state->year = p_year;
  state->stats.year = p_year;
  state->stats.generatedDate = QDate::currentDate();
  state->stats.workflow = p_workflow;

  for (int m = 0; m < 12; ++m) {
    state->stats.monthly[m].month = m + 1;
  }
  for (int q = 0; q < 4; ++q) {
    state->stats.quarterly[q].quarter = q + 1;
  }
  for (int d = 0; d < 7; ++d) {
    state->stats.dayOfWeek[d].dayOfWeek = d + 1;
  }

  // 1. Query activity.db for the target year (fast SQLite range query).
  const QDate from(p_year, 1, 1);
  const QDate to(p_year, 12, 31);
  if (m_activityStats) {
    const auto range = m_activityStats->getRange(from, to);
    analyzeActivityRange(p_year, range, state->stats);
    if (state->stats.hasActivityData) {
      state->hotFiles = m_activityStats->getHotFiles(from, to, kHotFilesLimit);
    }
  }
  // 2. Snapshot open notebooks and seed root folder queue.
  if (m_notebookService) {
    const QJsonArray notebooks = m_notebookService->listNotebooks();
    for (const auto &nbVal : notebooks) {
      const QJsonObject nbObj = nbVal.toObject();
      const QString nbId = nbObj.value(QLatin1String(vxcore::kJsonKeyId)).toString();
      if (nbId.isEmpty()) {
        continue;
      }

      const QJsonObject cfg = m_notebookService->getNotebookConfig(nbId);
      QString nbName = cfg.value(QLatin1String(vxcore::kJsonKeyName)).toString();
      if (nbName.isEmpty()) {
        nbName = nbObj.value(QLatin1String(vxcore::kJsonKeyName)).toString();
      }
      if (nbName.isEmpty()) {
        nbName = nbId;
      }

      const QString typeStr = nbObj.value(QLatin1String(vxcore::kJsonKeyType)).toString();
      const bool isBundled = typeStr.compare(QLatin1String("raw"), Qt::CaseInsensitive) != 0;
      const bool syncEnabled = cfg.value(QStringLiteral("syncEnabled")).toBool(false) ||
                               cfg.value(QStringLiteral("sync_enabled")).toBool(false);
      const bool readOnly = m_notebookService->isNotebookReadOnly(nbId);

      const QString rootPath = nbObj.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
      const QString rootCanonical =
          rootPath.isEmpty() ? QString() : QFileInfo(rootPath).canonicalFilePath();

      NotebookSummary summary;
      summary.id = nbId;
      summary.name = nbName;
      summary.isBundled = isBundled;
      summary.syncEnabled = syncEnabled;
      summary.readOnly = readOnly;

      const int summaryIdx = state->stats.notebooks.size();
      state->stats.notebooks.append(summary);
      state->notebookNamesById.insert(nbId, nbName);

      state->stats.openNotebookCount++;
      if (isBundled) {
        state->stats.bundledNotebookCount++;
      } else {
        state->stats.rawNotebookCount++;
      }
      if (syncEnabled) {
        state->stats.syncEnabledNotebookCount++;
      }

      PendingNotebookWork work;
      work.id = nbId;
      work.name = nbName;
      work.rootCanonicalPath = rootCanonical;
      work.isBundled = isBundled;
      work.syncEnabled = syncEnabled;
      work.readOnly = readOnly;
      work.summaryIndex = summaryIdx;
      const int nbIdx = state->notebooks.size();
      state->notebooks.append(work);

      if (!rootCanonical.isEmpty()) {
        state->visitedCanonicalDirs.insert(rootCanonical);
      }
      state->folderQueue.append({nbIdx, QString(), 0});
    }
  }

  return state;
}

bool YearInReviewReportService::stepCollection(CollectionState &p_state, int p_maxFolders) const {
  if (!m_notebookService) {
    return true;
  }

  int processed = 0;
  while (p_state.queueCursor < p_state.folderQueue.size() && processed < p_maxFolders) {
    if (p_state.queueCursor >= kMaxFoldersVisited) {
      p_state.stats.truncatedTraversal = true;
      return true;
    }

    const FolderQueueItem item = p_state.folderQueue.at(p_state.queueCursor++);
    ++processed;

    const PendingNotebookWork &nb = p_state.notebooks.at(item.notebookIndex);
    NotebookSummary &summary = p_state.stats.notebooks[nb.summaryIndex];

    VxCoreError err = VXCORE_OK;
    const FolderListing listing =
        m_notebookService->listFolderChildren(nb.id, item.folderPath, &err);
    if (err != VXCORE_OK) {
      p_state.stats.skippedFolders++;
      continue;
    }

    for (const auto &file : listing.m_files) {
      if (file.m_existsKnown && !file.m_exists) {
        continue;
      }
      const QString relPath = item.folderPath.isEmpty()
                                  ? file.m_name
                                  : item.folderPath + QLatin1Char('/') + file.m_name;
      const bool isProtected = isProtectedEntry(file);
      summary.totalNotes++;
      p_state.stats.totalNotesAllTime++;

      bool createdInYear = false;
      QDate createdDate;
      if (file.m_createdUtc > 0) {
        createdDate =
            QDateTime::fromMSecsSinceEpoch(file.m_createdUtc, Qt::UTC).toLocalTime().date();
        createdInYear = (createdDate.year() == p_state.year);
      }

      bool modifiedInYear = false;
      QDate modifiedDate;
      if (file.m_modifiedUtc > 0) {
        modifiedDate =
            QDateTime::fromMSecsSinceEpoch(file.m_modifiedUtc, Qt::UTC).toLocalTime().date();
        modifiedInYear = (modifiedDate.year() == p_state.year);
      }

      if (createdInYear) {
        summary.notesCreatedInYear++;
        p_state.stats.notesCreatedInYear++;
        const int monthIdx = createdDate.month() - 1;
        if (monthIdx >= 0 && monthIdx < 12) {
          p_state.stats.monthly[monthIdx].metadataNotesCreated++;
          p_state.stats.quarterly[monthIdx / 3].metadataNotesCreated++;
        }
        if (!isProtected &&
            (p_state.firstCreatedUtc == 0 || file.m_createdUtc < p_state.firstCreatedUtc)) {
          p_state.firstCreatedUtc = file.m_createdUtc;
          p_state.firstCreatedNotebookId = nb.id;
          p_state.firstCreatedRelPath = relPath;
          p_state.stats.firstCreatedNote = {file.m_name, nb.name, createdDate};
        }
      }

      if (modifiedInYear) {
        summary.notesModifiedInYear++;
        p_state.stats.notesModifiedInYear++;
        if (!isProtected &&
            (p_state.latestModifiedUtc == 0 || file.m_modifiedUtc > p_state.latestModifiedUtc)) {
          p_state.latestModifiedUtc = file.m_modifiedUtc;
          p_state.latestModifiedNotebookId = nb.id;
          p_state.latestModifiedRelPath = relPath;
          p_state.stats.latestModifiedNote = {file.m_name, nb.name, modifiedDate};
        }
      }
      if (createdInYear || modifiedInYear) {
        summary.notesTouchedInYear++;
        p_state.stats.notesTouchedInYear++;
        if (isProtected) {
          summary.protectedNotesInYear++;
          p_state.stats.protectedNotesInYear++;
        }
        const int attachCount = file.m_attachments.size();
        summary.attachmentsInYear += attachCount;
        p_state.stats.attachmentsInYear += attachCount;

        const QString formatLabel = classifyFormatLabel(file.m_name);
        p_state.formatCounts[formatLabel] += 1;

        if (!file.m_tags.isEmpty()) {
          p_state.stats.taggedNotesInYear++;
          for (const auto &tag : file.m_tags) {
            if (!tag.isEmpty()) {
              p_state.yearTagCounts[tag] += 1;
            }
          }
        }
      }
    }

    for (const auto &folder : listing.m_folders) {
      if (folder.m_existsKnown && !folder.m_exists) {
        continue;
      }
      if (folder.m_name.isEmpty()) {
        continue;
      }

      summary.totalFolders++;
      p_state.stats.totalFoldersAllTime++;

      if (p_state.folderQueue.size() >= kMaxFoldersVisited) {
        p_state.stats.truncatedTraversal = true;
        continue;
      }

      if (item.depth + 1 > kMaxFolderDepth) {
        p_state.stats.skippedFolders++;
        continue;
      }

      const QString childPath = item.folderPath.isEmpty()
                                    ? folder.m_name
                                    : item.folderPath + QLatin1Char('/') + folder.m_name;
      const QString absPath = m_notebookService->buildAbsolutePath(nb.id, childPath);
      if (!absPath.isEmpty()) {
        const QFileInfo fi(absPath);
        if (fi.isSymLink() || fi.isJunction()) {
          p_state.stats.skippedFolders++;
          continue;
        }
        const QString canonical = fi.canonicalFilePath();
        if (!canonical.isEmpty()) {
          if (!isWithinRoot(nb.rootCanonicalPath, canonical) ||
              p_state.visitedCanonicalDirs.contains(canonical)) {
            p_state.stats.skippedFolders++;
            continue;
          }
          p_state.visitedCanonicalDirs.insert(canonical);
        }
      }

      p_state.folderQueue.append({item.notebookIndex, childPath, item.depth + 1});
    }
  }

  return p_state.queueCursor >= p_state.folderQueue.size();
}

void YearInReviewReportService::finishCollection(CollectionState &p_state) const {
  auto &stats = p_state.stats;

  // Sort notebooks by 2026 touched notes descending, then total notes descending.
  std::sort(stats.notebooks.begin(), stats.notebooks.end(),
            [](const NotebookSummary &a, const NotebookSummary &b) {
              if (a.notesTouchedInYear != b.notesTouchedInYear) {
                return a.notesTouchedInYear > b.notesTouchedInYear;
              }
              if (a.totalNotes != b.totalNotes) {
                return a.totalNotes > b.totalNotes;
              }
              return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
            });

  stats.formatMix = sortAndTruncateCounts(p_state.formatCounts, 0);

  if (!p_state.yearTagCounts.isEmpty()) {
    stats.topTags = sortAndTruncateCounts(p_state.yearTagCounts, kTopTagsLimit);
    stats.tagsAreAllTimeFallback = false;
  } else if (m_tagService) {
    QHash<QString, int> allTimeTags;
    for (const auto &nb : p_state.notebooks) {
      if (!nb.isBundled) {
        continue;
      }
      const auto counts = m_tagService->countFilesByTag(nb.id);
      for (const auto &rec : counts) {
        if (!rec.m_tag.isEmpty() && rec.m_count > 0) {
          allTimeTags[rec.m_tag] += static_cast<int>(rec.m_count);
        }
      }
    }
    stats.topTags = sortAndTruncateCounts(allTimeTags, kTopTagsLimit);
    stats.tagsAreAllTimeFallback = !stats.topTags.isEmpty();
  }

  // Build notebook bundled-type lookup so raw notebooks do not call bundled-only
  // encryptionStatus (which returns VXCORE_ERR_UNSUPPORTED on raw notebooks).
  QHash<QString, bool> notebookIsBundled;
  for (const auto &nb : p_state.notebooks) {
    notebookIsBundled.insert(nb.id, nb.isBundled);
  }

  // Live-check helper: verifies a note still exists on disk and is not protected
  // at collection completion time (closing TOCTOU races between async batches).
  enum class LiveNoteStatus { Ordinary, Protected, Unavailable };
  const auto verifyLiveNote = [this,
                               &notebookIsBundled](const QString &p_notebookId,
                                                   const QString &p_relPath) -> LiveNoteStatus {
    if (!m_notebookService || p_notebookId.isEmpty() || p_relPath.isEmpty()) {
      return LiveNoteStatus::Unavailable;
    }
    if (p_relPath.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive)) {
      return LiveNoteStatus::Protected;
    }
    VxCoreError infoErr = VXCORE_OK;
    const QJsonObject info = m_notebookService->getFileInfo(p_notebookId, p_relPath, &infoErr);
    if (infoErr != VXCORE_OK || info.isEmpty()) {
      return LiveNoteStatus::Unavailable;
    }
    if (hasProtectedMetadataMarker(info.value(QLatin1String(vxcore::kJsonKeyMetadata)))) {
      return LiveNoteStatus::Protected;
    }
    const bool isBundled = notebookIsBundled.value(p_notebookId, true);
    if (isBundled) {
      VxCoreError encErr = VXCORE_OK;
      const QJsonObject encStatus =
          m_notebookService->encryptionStatus(p_notebookId, p_relPath, &encErr);
      if (encErr != VXCORE_OK) {
        return LiveNoteStatus::Unavailable;
      }
      const auto encIt = encStatus.constFind(QLatin1String(vxcore::kJsonKeyEncrypted));
      if (encIt != encStatus.constEnd() && (!encIt->isBool() || encIt->toBool())) {
        return LiveNoteStatus::Protected;
      }
    }
    const QString absPath = m_notebookService->buildAbsolutePath(p_notebookId, p_relPath);
    if (absPath.isEmpty() || !QFileInfo::exists(absPath)) {
      return LiveNoteStatus::Unavailable;
    }
    return LiveNoteStatus::Ordinary;
  };

  // Revalidate cached milestone titles at finish time so a note deleted or
  // protected between async batches is never disclosed.
  if (stats.firstCreatedNote.isValid() &&
      verifyLiveNote(p_state.firstCreatedNotebookId, p_state.firstCreatedRelPath) !=
          LiveNoteStatus::Ordinary) {
    stats.firstCreatedNote = {};
  }
  if (stats.latestModifiedNote.isValid() &&
      verifyLiveNote(p_state.latestModifiedNotebookId, p_state.latestModifiedRelPath) !=
          LiveNoteStatus::Ordinary) {
    stats.latestModifiedNote = {};
  }

  // Resolve top hot files with live protected-note & existence verification.
  if (!p_state.hotFiles.isEmpty()) {
    for (const auto &hf : p_state.hotFiles) {
      HotNoteEntry entry;
      entry.notebookId = hf.notebookId;
      entry.notebookName = p_state.notebookNamesById.value(hf.notebookId);
      entry.fileId = hf.fileId;
      entry.reads = hf.reads;
      entry.edits = hf.edits;
      entry.score = hf.score;

      const bool pathLooksProtected = hf.path.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive);
      if (pathLooksProtected) {
        entry.isProtected = true;
        entry.displayPath = tr("Protected note");
      } else if (!entry.notebookName.isEmpty() && m_notebookService) {
        const QString resolvedPath = m_notebookService->getNodePathById(hf.notebookId, hf.fileId);
        const LiveNoteStatus status = verifyLiveNote(hf.notebookId, resolvedPath);
        if (status == LiveNoteStatus::Protected) {
          entry.isProtected = true;
          entry.displayPath = tr("Protected note");
        } else if (status == LiveNoteStatus::Ordinary) {
          entry.displayPath = resolvedPath;
        } else {
          entry.displayPath = tr("Archived or removed note");
        }
      } else {
        // Closed notebook: cannot verify encryption status, so anonymize.
        entry.notebookName = tr("Closed notebook");
        entry.displayPath = tr("Unverified note");
      }

      stats.hotNotes.append(entry);
    }
  }
}

void YearInReviewReportService::analyzeActivityRange(
    int p_year, const ActivityStatsService::ActivityRange &p_range, YearInReviewStats &p_stats) {
  p_stats.year = p_year;
  for (int m = 0; m < 12; ++m) {
    p_stats.monthly[m].month = m + 1;
  }
  for (int q = 0; q < 4; ++q) {
    p_stats.quarterly[q].quarter = q + 1;
  }
  for (int d = 0; d < 7; ++d) {
    p_stats.dayOfWeek[d].dayOfWeek = d + 1;
  }

  QVector<ActivityStatsService::ActivityDay> activeSeries;
  activeSeries.reserve(p_range.daily.size());

  for (const auto &day : p_range.daily) {
    if (!day.date.isValid() || day.date.year() != p_year) {
      continue;
    }
    const bool active =
        day.activeMs > 0 || day.notesCreated > 0 || day.notesRead > 0 || day.notesEdited > 0;
    if (!active) {
      continue;
    }
    activeSeries.append(day);
  }

  std::sort(activeSeries.begin(), activeSeries.end(),
            [](const ActivityStatsService::ActivityDay &a,
               const ActivityStatsService::ActivityDay &b) { return a.date < b.date; });

  if (activeSeries.isEmpty()) {
    p_stats.hasActivityData = false;
    return;
  }

  p_stats.hasActivityData = true;
  p_stats.activityCoverageFrom = activeSeries.first().date;
  p_stats.activityCoverageTo = activeSeries.last().date;

  QDate prevDate;
  DateSpan currentStreak;

  for (const auto &day : activeSeries) {
    p_stats.totalActiveMs += day.activeMs;
    p_stats.activeDays++;
    p_stats.activityNotesCreated += day.notesCreated;
    p_stats.activityNotesRead += day.notesRead;
    p_stats.activityNotesEdited += day.notesEdited;

    const int monthIdx = day.date.month() - 1;
    if (monthIdx >= 0 && monthIdx < 12) {
      auto &mb = p_stats.monthly[monthIdx];
      mb.activeMs += day.activeMs;
      mb.activeDays++;
      mb.activityNotesCreated += day.notesCreated;
      mb.activityNotesRead += day.notesRead;
      mb.activityNotesEdited += day.notesEdited;

      auto &qb = p_stats.quarterly[monthIdx / 3];
      qb.activeMs += day.activeMs;
      qb.activeDays++;
      qb.activityNotesCreated += day.notesCreated;
      qb.activityNotesEdited += day.notesEdited;
    }

    const int dowIdx = day.date.dayOfWeek() - 1;
    if (dowIdx >= 0 && dowIdx < 7) {
      auto &db = p_stats.dayOfWeek[dowIdx];
      db.totalActiveMs += day.activeMs;
      db.activeDays++;
      db.notesEdited += day.notesEdited;
    }

    if (day.activeMs > p_stats.peakFocusMs) {
      p_stats.peakFocusMs = day.activeMs;
      p_stats.peakFocusDate = day.date;
    }
    if (day.notesEdited > p_stats.peakEditCount) {
      p_stats.peakEditCount = day.notesEdited;
      p_stats.peakEditDate = day.date;
    }

    if (!prevDate.isValid()) {
      currentStreak = {1, day.date, day.date};
    } else {
      const qint64 gap = prevDate.daysTo(day.date);
      if (gap == 1) {
        currentStreak.days++;
        currentStreak.endDate = day.date;
      } else if (gap > 1) {
        const int quietDays = static_cast<int>(gap - 1);
        if (quietDays > p_stats.longestQuietGap.days) {
          p_stats.longestQuietGap = {quietDays, prevDate.addDays(1), day.date.addDays(-1)};
        }
        currentStreak = {1, day.date, day.date};
      }
    }

    if (currentStreak.days > p_stats.longestStreak.days) {
      p_stats.longestStreak = currentStreak;
    }
    prevDate = day.date;
  }

  p_stats.avgActiveMsPerActiveDay =
      p_stats.activeDays > 0 ? (p_stats.totalActiveMs / p_stats.activeDays) : 0;

  for (const auto &mb : p_stats.monthly) {
    if (mb.activeMs > p_stats.busiestMonthActiveMs) {
      p_stats.busiestMonthActiveMs = mb.activeMs;
      p_stats.busiestMonth = mb.month;
    }
  }
}

QString YearInReviewReportService::formatDuration(qint64 p_ms) {
  if (p_ms <= 0) {
    return tr("0m");
  }
  const qint64 totalMinutes = (p_ms + 30000) / 60000;
  if (totalMinutes < 1) {
    return tr("< 1m");
  }
  const qint64 hours = totalMinutes / 60;
  const qint64 mins = totalMinutes % 60;
  if (hours == 0) {
    return tr("%1m").arg(mins);
  }
  if (mins == 0) {
    return tr("%1h").arg(hours);
  }
  return tr("%1h %2m").arg(hours).arg(mins);
}

QString YearInReviewReportService::escapeMarkdownText(const QString &p_text) {
  QString out;
  out.reserve(p_text.size() + 16);
  for (const QChar ch : p_text) {
    switch (ch.unicode()) {
    case '\r':
    case '\n':
      out.append(QLatin1Char(' '));
      break;
    case '&':
      out.append(QLatin1String("&amp;"));
      break;
    case '<':
      out.append(QLatin1String("&lt;"));
      break;
    case '>':
      out.append(QLatin1String("&gt;"));
      break;
    case '\\':
    case '`':
    case '*':
    case '_':
    case '{':
    case '}':
    case '[':
    case ']':
    case '(':
    case ')':
    case '#':
    case '!':
    case '|':
    case '~':
      out.append(QLatin1Char('\\'));
      out.append(ch);
      break;
    default:
      out.append(ch);
      break;
    }
  }
  return out;
}

QString YearInReviewReportService::escapeMarkdownTableCell(const QString &p_text) {
  return escapeMarkdownText(p_text).trimmed();
}

QString YearInReviewReportService::sanitizeMermaidLabel(const QString &p_label) {
  QString out;
  out.reserve(p_label.size());
  for (const QChar ch : p_label) {
    const ushort u = ch.unicode();
    if (u < 0x20 || ch == QLatin1Char('"') || ch == QLatin1Char('\'') || ch == QLatin1Char(':') ||
        ch == QLatin1Char('[') || ch == QLatin1Char(']') || ch == QLatin1Char('{') ||
        ch == QLatin1Char('}') || ch == QLatin1Char('<') || ch == QLatin1Char('>') ||
        ch == QLatin1Char('\\') || ch == QLatin1Char(';') || ch == QLatin1Char('#')) {
      out.append(QLatin1Char(' '));
    } else {
      out.append(ch);
    }
  }
  out = out.simplified();
  if (out.size() > 36) {
    out = out.left(33) + QStringLiteral("...");
  }
  return out;
}

QString YearInReviewReportService::renderMarkdown(const YearInReviewStats &p_stats) {
  QString md;
  md.reserve(8192);

  const QString yearStr = QString::number(p_stats.year);
  md += QStringLiteral("# %1\n\n").arg(tr("%1 Year in Review").arg(yearStr));

  // Subtitle / coverage banner.
  QStringList subtitleParts;
  if (p_stats.generatedDate.isValid()) {
    subtitleParts.append(tr("Generated on %1").arg(p_stats.generatedDate.toString(Qt::ISODate)));
  }
  if (p_stats.hasActivityData && p_stats.activityCoverageFrom.isValid() &&
      p_stats.activityCoverageTo.isValid()) {
    subtitleParts.append(tr("Device activity tracked from %1 to %2")
                             .arg(p_stats.activityCoverageFrom.toString(Qt::ISODate),
                                  p_stats.activityCoverageTo.toString(Qt::ISODate)));
  }
  if (!subtitleParts.isEmpty()) {
    md += QStringLiteral("> %1\n\n").arg(subtitleParts.join(QStringLiteral(" · ")));
  }

  const auto formatTraversalWarning = [&p_stats]() -> QString {
    if (p_stats.truncatedTraversal && p_stats.skippedFolders > 0) {
      return QStringLiteral("> %1\n\n")
          .arg(tr("Note: Scanning stopped at the folder traversal limit and %1 folders "
                  "were skipped (symlink, depth limit, or read error).")
                   .arg(formatNumber(p_stats.skippedFolders)));
    }
    if (p_stats.truncatedTraversal) {
      return QStringLiteral("> %1\n\n")
          .arg(tr("Note: Scanning stopped at the folder traversal limit; totals reflect "
                  "the scanned portion of your notebooks."));
    }
    if (p_stats.skippedFolders > 0) {
      return QStringLiteral("> %1\n\n")
          .arg(tr("Note: %1 folders were skipped during scanning (symlink, depth limit, "
                  "or read error).")
                   .arg(formatNumber(p_stats.skippedFolders)));
    }
    return QString();
  };

  if (!p_stats.hasData()) {
    const QString warning = formatTraversalWarning();
    if (!warning.isEmpty()) {
      md += warning;
      md += tr("No activity or notebook changes were found in the scanned portion of %1.")
                .arg(yearStr);
      md += QStringLiteral("\n");
      return md;
    }
    md += tr("No activity or notebook changes were recorded for %1 yet.").arg(yearStr);
    md += QStringLiteral("\n\n");
    md += tr("As you create, read, and edit notes in VNote, your Year in Review will "
             "automatically summarize your focus time, writing cadence, notebooks, and tags.");
    md += QStringLiteral("\n");
    return md;
  }
  // 1. Highlights.
  md += QStringLiteral("## %1\n\n").arg(tr("Highlights"));
  md += QStringLiteral("| %1 | %2 |\n| --- | --- |\n").arg(tr("Metric"), tr("Value"));
  if (p_stats.hasActivityData) {
    md += QStringLiteral("| %1 | **%2** |\n")
              .arg(tr("Focused Time (this device)"), formatDuration(p_stats.totalActiveMs));
    md += QStringLiteral("| %1 | **%2** (%3 / %4) |\n")
              .arg(tr("Active Days"), formatNumber(p_stats.activeDays),
                   formatDuration(p_stats.avgActiveMsPerActiveDay), tr("avg per active day"));
    md += QStringLiteral("| %1 | **%2** |\n")
              .arg(tr("Notes Read (this device)"), formatNumber(p_stats.activityNotesRead));
    md += QStringLiteral("| %1 | **%2** |\n")
              .arg(tr("Notes Edited (this device)"), formatNumber(p_stats.activityNotesEdited));
    const int writes = p_stats.activityNotesCreated + p_stats.activityNotesEdited;
    if (p_stats.activityNotesRead > 0 || writes > 0) {
      const QString ratioStr =
          writes > 0 ? tr("%1 reads per write")
                           .arg(formatDecimal(static_cast<double>(p_stats.activityNotesRead) /
                                              static_cast<double>(writes)))
                     : tr("Read-focused");
      md += QStringLiteral("| %1 | %2 |\n").arg(tr("Read / Write Balance"), ratioStr);
    }
  }
  if (p_stats.openNotebookCount > 0) {
    md += QStringLiteral("| %1 | **%2** |\n")
              .arg(tr("Notes Created in %1 (all open notebooks)").arg(yearStr),
                   formatNumber(p_stats.notesCreatedInYear));
    md += QStringLiteral("| %1 | **%2** |\n")
              .arg(tr("Notes Modified in %1 (all open notebooks)").arg(yearStr),
                   formatNumber(p_stats.notesModifiedInYear));
  }
  if (p_stats.longestStreak.days > 0) {
    md += QStringLiteral("| %1 | **%2** (%3 -> %4) |\n")
              .arg(tr("Longest Active Streak"),
                   tr("%1 days").arg(formatNumber(p_stats.longestStreak.days)),
                   p_stats.longestStreak.startDate.toString(Qt::ISODate),
                   p_stats.longestStreak.endDate.toString(Qt::ISODate));
  }
  if (p_stats.peakFocusDate.isValid() && p_stats.peakFocusMs > 0) {
    md += QStringLiteral("| %1 | **%2** (%3) |\n")
              .arg(tr("Peak Focus Day"), formatDuration(p_stats.peakFocusMs),
                   p_stats.peakFocusDate.toString(Qt::ISODate));
  }
  md += QLatin1Char('\n');

  // 2. Monthly Rhythm (Mermaid xychart-beta + table).
  md += QStringLiteral("## %1\n\n").arg(tr("Monthly Rhythm"));
  {
    QStringList xLabels;
    QStringList barValues;
    double maxVal = 0.0;
    const bool useFocusHours = p_stats.hasActivityData && p_stats.totalActiveMs > 0;

    for (const auto &mb : p_stats.monthly) {
      xLabels.append(QStringLiteral("\"%1\"").arg(sanitizeMermaidLabel(monthShortName(mb.month))));
      const double v = useFocusHours ? (static_cast<double>(mb.activeMs) / 3600000.0)
                                     : static_cast<double>(mb.metadataNotesCreated);
      if (v > maxVal) {
        maxVal = v;
      }
      barValues.append(useFocusHours ? formatDecimal(v, 1)
                                     : QString::number(mb.metadataNotesCreated));
    }

    if (maxVal > 0.0) {
      const double yMax = useFocusHours ? std::max(1.0, std::ceil(maxVal * 1.15))
                                        : std::max(1.0, std::ceil(maxVal * 1.2));
      const QString chartTitle = useFocusHours ? tr("Monthly Focused Hours (%1)").arg(yearStr)
                                               : tr("Monthly Notes Created (%1)").arg(yearStr);
      const QString yLabel = useFocusHours ? tr("Hours") : tr("Notes");

      md += QStringLiteral("```mermaid\nxychart-beta\n");
      md += QStringLiteral("    title \"%1\"\n").arg(sanitizeMermaidLabel(chartTitle));
      md += QStringLiteral("    x-axis [%1]\n").arg(xLabels.join(QStringLiteral(", ")));
      md += QStringLiteral("    y-axis \"%1\" 0 --> %2\n")
                .arg(sanitizeMermaidLabel(yLabel), QString::number(static_cast<int>(yMax)));
      md += QStringLiteral("    bar [%1]\n").arg(barValues.join(QStringLiteral(", ")));
      md += QStringLiteral("```\n\n");
    }

    if (p_stats.hasActivityData) {
      md += QStringLiteral(
                "| %1 | %2 | %3 | %4 | %5 | %6 |\n| --- | ---: | ---: | ---: | ---: | ---: |\n")
                .arg(tr("Month"), tr("Active Days"), tr("Focused Time"), tr("Created (Notebooks)"),
                     tr("Edited"), tr("Read"));
      for (const auto &mb : p_stats.monthly) {
        if (mb.activeDays == 0 && mb.metadataNotesCreated == 0) {
          continue;
        }
        md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 | %6 |\n")
                  .arg(monthShortName(mb.month), formatNumber(mb.activeDays),
                       formatDuration(mb.activeMs), formatNumber(mb.metadataNotesCreated),
                       formatNumber(mb.activityNotesEdited), formatNumber(mb.activityNotesRead));
      }
      md += QLatin1Char('\n');
    } else if (p_stats.notesCreatedInYear > 0) {
      md += QStringLiteral("| %1 | %2 |\n| --- | ---: |\n").arg(tr("Month"), tr("Notes Created"));
      for (const auto &mb : p_stats.monthly) {
        if (mb.metadataNotesCreated == 0) {
          continue;
        }
        md += QStringLiteral("| %1 | %2 |\n")
                  .arg(monthShortName(mb.month), formatNumber(mb.metadataNotesCreated));
      }
      md += QLatin1Char('\n');
    }
  }

  // 3. Habits & Cadence (Quarterly + Day of Week + Streaks/Peaks).
  if (p_stats.hasActivityData) {
    md += QStringLiteral("## %1\n\n").arg(tr("Habits & Cadence"));

    md += QStringLiteral("### %1\n\n").arg(tr("Quarterly Pace"));
    md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n| --- | ---: | ---: | ---: | ---: |\n")
              .arg(tr("Quarter"), tr("Active Days"), tr("Focused Time"), tr("Created (Notebooks)"),
                   tr("Edited"));
    for (const auto &qb : p_stats.quarterly) {
      md += QStringLiteral("| Q%1 | %2 | %3 | %4 | %5 |\n")
                .arg(qb.quarter)
                .arg(formatNumber(qb.activeDays), formatDuration(qb.activeMs),
                     formatNumber(qb.metadataNotesCreated), formatNumber(qb.activityNotesEdited));
    }
    md += QLatin1Char('\n');

    md += QStringLiteral("### %1\n\n").arg(tr("Day-of-Week Rhythm"));
    md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n| --- | ---: | ---: | ---: | ---: |\n")
              .arg(tr("Day"), tr("Active Days"), tr("Total Focused Time"), tr("Avg / Active Day"),
                   tr("Edits"));
    qint64 weekdayMs = 0;
    int weekdayDays = 0;
    qint64 weekendMs = 0;
    int weekendDays = 0;
    for (const auto &db : p_stats.dayOfWeek) {
      const qint64 avgMs = db.activeDays > 0 ? (db.totalActiveMs / db.activeDays) : 0;
      if (db.dayOfWeek <= 5) {
        weekdayMs += db.totalActiveMs;
        weekdayDays += db.activeDays;
      } else {
        weekendMs += db.totalActiveMs;
        weekendDays += db.activeDays;
      }
      md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n")
                .arg(dayOfWeekName(db.dayOfWeek), formatNumber(db.activeDays),
                     formatDuration(db.totalActiveMs), formatDuration(avgMs),
                     formatNumber(db.notesEdited));
    }
    md += QLatin1Char('\n');

    if (weekdayDays > 0 || weekendDays > 0) {
      const qint64 weekdayAvg = weekdayDays > 0 ? (weekdayMs / weekdayDays) : 0;
      const qint64 weekendAvg = weekendDays > 0 ? (weekendMs / weekendDays) : 0;
      md += QStringLiteral("- %1\n").arg(
          tr("Weekday average: **%1** across %2 active days · Weekend average: "
             "**%3** across %4 active days.")
              .arg(formatDuration(weekdayAvg), formatNumber(weekdayDays),
                   formatDuration(weekendAvg), formatNumber(weekendDays)));
    }
    if (p_stats.busiestMonth >= 1 && p_stats.busiestMonth <= 12) {
      md += QStringLiteral("- %1\n").arg(tr("Busiest month: **%1** (%2).")
                                             .arg(monthShortName(p_stats.busiestMonth),
                                                  formatDuration(p_stats.busiestMonthActiveMs)));
    }
    if (p_stats.peakEditDate.isValid() && p_stats.peakEditCount > 0) {
      md += QStringLiteral("- %1\n").arg(tr("Peak editing day: **%1** (%2 edits).")
                                             .arg(p_stats.peakEditDate.toString(Qt::ISODate),
                                                  formatNumber(p_stats.peakEditCount)));
    }
    if (p_stats.longestQuietGap.days > 0) {
      md += QStringLiteral("- %1\n").arg(
          tr("Longest break (within tracked period): **%1 days** (%2 -> %3).")
              .arg(formatNumber(p_stats.longestQuietGap.days),
                   p_stats.longestQuietGap.startDate.toString(Qt::ISODate),
                   p_stats.longestQuietGap.endDate.toString(Qt::ISODate)));
    }
    md += QLatin1Char('\n');
  }

  // 4. Notebooks & Format Mix.
  if (!p_stats.notebooks.isEmpty()) {
    md += QStringLiteral("## %1\n\n").arg(tr("Notebooks & Formats"));
    md += QStringLiteral(
              "| %1 | %2 | %3 | %4 | %5 | %6 |\n| --- | --- | ---: | ---: | ---: | ---: |\n")
              .arg(tr("Notebook"), tr("Type"), tr("Created in %1").arg(yearStr),
                   tr("Modified in %1").arg(yearStr), tr("Active in %1").arg(yearStr),
                   tr("Total Notes"));
    for (const auto &nb : p_stats.notebooks) {
      QStringList flags;
      flags.append(nb.isBundled ? tr("Bundled") : tr("Raw"));
      if (nb.syncEnabled) {
        flags.append(tr("Synced"));
      }
      if (nb.readOnly) {
        flags.append(tr("Read-Only"));
      }
      md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 | %6 |\n")
                .arg(escapeMarkdownTableCell(nb.name), flags.join(QStringLiteral(", ")),
                     formatNumber(nb.notesCreatedInYear), formatNumber(nb.notesModifiedInYear),
                     formatNumber(nb.notesTouchedInYear), formatNumber(nb.totalNotes));
    }
    md += QLatin1Char('\n');

    // Notebook share pie chart (distinct notes created or modified in year).
    QVector<LabelCount> nbCounts;
    for (const auto &nb : p_stats.notebooks) {
      if (nb.notesTouchedInYear > 0) {
        nbCounts.append({nb.name, nb.notesTouchedInYear});
      }
    }
    if (nbCounts.size() >= 2) {
      const auto slices = preparePieSlices(nbCounts, 6);
      if (slices.size() >= 2) {
        md += QStringLiteral("```mermaid\npie showData\n");
        md += QStringLiteral("    title %1\n")
                  .arg(sanitizeMermaidLabel(tr("Active Notes by Notebook (%1)").arg(yearStr)));
        for (const auto &s : slices) {
          md += QStringLiteral("    \"%1\" : %2\n").arg(s.first).arg(s.second);
        }
        md += QStringLiteral("```\n\n");
      }
    }

    // Format mix pie chart (when >= 2 distinct formats).
    if (p_stats.formatMix.size() >= 2) {
      const auto slices = preparePieSlices(p_stats.formatMix, 6);
      if (slices.size() >= 2) {
        md += QStringLiteral("```mermaid\npie showData\n");
        md += QStringLiteral("    title %1\n")
                  .arg(sanitizeMermaidLabel(tr("Note Formats in %1").arg(yearStr)));
        for (const auto &s : slices) {
          md += QStringLiteral("    \"%1\" : %2\n").arg(s.first).arg(s.second);
        }
        md += QStringLiteral("```\n\n");
      }
    }

    if (p_stats.attachmentsInYear > 0 || p_stats.protectedNotesInYear > 0 ||
        p_stats.notesTouchedInYear > 0) {
      QStringList notes;
      if (p_stats.notesTouchedInYear > 0) {
        const double tagPct = 100.0 * static_cast<double>(p_stats.taggedNotesInYear) /
                              static_cast<double>(p_stats.notesTouchedInYear);
        notes.append(tr("Tag coverage on %1 active notes: **%2%** (%3 / %4)")
                         .arg(yearStr, formatDecimal(tagPct, 0),
                              formatNumber(p_stats.taggedNotesInYear),
                              formatNumber(p_stats.notesTouchedInYear)));
      }
      if (p_stats.attachmentsInYear > 0) {
        notes.append(tr("Attachments on %1 active notes: **%2**")
                         .arg(yearStr, formatNumber(p_stats.attachmentsInYear)));
      }
      if (p_stats.protectedNotesInYear > 0) {
        notes.append(tr("Protected notes active in %1: **%2** (titles withheld for privacy)")
                         .arg(yearStr, formatNumber(p_stats.protectedNotesInYear)));
      }
      for (const auto &line : notes) {
        md += QStringLiteral("- %1\n").arg(line);
      }
      md += QLatin1Char('\n');
    }

    md += formatTraversalWarning();
  }

  // 5. Top Notes, Tags & Milestones.
  if (!p_stats.hotNotes.isEmpty() || !p_stats.topTags.isEmpty() ||
      p_stats.firstCreatedNote.isValid() || p_stats.latestModifiedNote.isValid()) {
    md += QStringLiteral("## %1\n\n").arg(tr("Top Notes, Tags & Milestones"));

    if (!p_stats.hotNotes.isEmpty()) {
      md += QStringLiteral("### %1\n\n").arg(tr("Most Revisited & Edited Notes (this device)"));
      md += QStringLiteral("| # | %1 | %2 | %3 | %4 |\n| ---: | --- | --- | ---: | ---: |\n")
                .arg(tr("Note"), tr("Notebook"), tr("Reads"), tr("Edits"));
      for (int i = 0; i < p_stats.hotNotes.size(); ++i) {
        const auto &hn = p_stats.hotNotes.at(i);
        md += QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n")
                  .arg(i + 1)
                  .arg(escapeMarkdownTableCell(hn.displayPath),
                       escapeMarkdownTableCell(hn.notebookName), formatNumber(hn.reads),
                       formatNumber(hn.edits));
      }
      md += QLatin1Char('\n');
    }

    if (!p_stats.topTags.isEmpty()) {
      const QString tagHeading = p_stats.tagsAreAllTimeFallback
                                     ? tr("Top Tags (All-Time across open notebooks)")
                                     : tr("Top Tags in %1").arg(yearStr);
      md += QStringLiteral("### %1\n\n").arg(tagHeading);
      md += QStringLiteral("| %1 | %2 |\n| --- | ---: |\n").arg(tr("Tag"), tr("Notes"));
      for (const auto &t : p_stats.topTags) {
        md += QStringLiteral("| %1 | %2 |\n")
                  .arg(escapeMarkdownTableCell(t.label), formatNumber(t.count));
      }
      md += QLatin1Char('\n');
    }

    if (p_stats.firstCreatedNote.isValid() || p_stats.latestModifiedNote.isValid()) {
      md += QStringLiteral("### %1\n\n").arg(tr("Milestones"));
      if (p_stats.firstCreatedNote.isValid()) {
        md += QStringLiteral("- **%1**: %2 (%3, %4)\n")
                  .arg(tr("First note created in %1").arg(yearStr),
                       escapeMarkdownText(p_stats.firstCreatedNote.name),
                       escapeMarkdownText(p_stats.firstCreatedNote.notebookName),
                       p_stats.firstCreatedNote.date.toString(Qt::ISODate));
      }
      if (p_stats.latestModifiedNote.isValid()) {
        md += QStringLiteral("- **%1**: %2 (%3, %4)\n")
                  .arg(tr("Latest note updated in %1").arg(yearStr),
                       escapeMarkdownText(p_stats.latestModifiedNote.name),
                       escapeMarkdownText(p_stats.latestModifiedNote.notebookName),
                       p_stats.latestModifiedNote.date.toString(Qt::ISODate));
      }
      md += QLatin1Char('\n');
    }
  }

  // 6. Your VNote Setup (SessionConfig workflow footprint).
  md += QStringLiteral("## %1\n\n").arg(tr("Your VNote Setup"));
  md += QStringLiteral("- %1\n").arg(
      tr("Open notebooks: **%1** (%2 bundled, %3 raw, %4 sync-enabled)")
          .arg(formatNumber(p_stats.openNotebookCount), formatNumber(p_stats.bundledNotebookCount),
               formatNumber(p_stats.rawNotebookCount),
               formatNumber(p_stats.syncEnabledNotebookCount)));
  md += QStringLiteral("- %1\n").arg(tr("Quick Access pins: **%1** · Quick Note schemes: **%2**")
                                         .arg(formatNumber(p_stats.workflow.quickAccessCount),
                                              formatNumber(p_stats.workflow.quickNoteSchemeCount)));
  if (p_stats.workflow.hasTodoSticker || p_stats.workflow.hasMomoSticker) {
    QStringList stickers;
    if (p_stats.workflow.hasTodoSticker) {
      stickers.append(tr("TODO"));
    }
    if (p_stats.workflow.hasMomoSticker) {
      stickers.append(tr("Momo"));
    }
    md += QStringLiteral("- %1\n").arg(
        tr("Active dashboard stickers: **%1**").arg(stickers.join(QStringLiteral(", "))));
  }

  return md;
}
