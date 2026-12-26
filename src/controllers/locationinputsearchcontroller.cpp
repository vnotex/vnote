#include "locationinputsearchcontroller.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <memory>

#include <vtextedit/typstcompiler.h>
#include <vtextedit/typstruntime.h>

#include <core/error.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/searchresulttypes.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/searchservice.h>
#include <utils/headingslugger.h>
#include <utils/pathutils.h>
#include <vxcore/notebook_json_keys.h>
#include <widgets/locationinputsearchhelper.h>
using namespace vnotex;

namespace {

constexpr int kSearchDebounceMs = 150;
constexpr int kHeadingLoadingDelayMs = 80;
constexpr int kMaxSearchResults = 50;
constexpr int kMaxCachedOutlines = 32;

QString fileStamp(const QString &p_path) {
  const QFileInfo fi(p_path);
  if (!fi.exists() || !fi.isFile()) {
    return QStringLiteral("missing");
  }
  return QStringLiteral("%1:%2").arg(fi.lastModified().toMSecsSinceEpoch()).arg(fi.size());
}

QString canonicalOrNormalizedPath(const QString &p_path) {
  const QFileInfo fi(p_path);
  const QString canonical = fi.canonicalFilePath();
  return PathUtils::normalizePath(canonical.isEmpty() ? fi.absoluteFilePath() : canonical);
}

struct SyncOutlineJobResult {
  QVector<FileOutlineItem> items;
  QString error;
};
// Validates that every existing ancestor of p_normalizedRelPath stays inside p_rootFolder
// without traversing symbolic links or junctions, and that the destination itself neither
// exists nor is a symbolic link/junction.
bool validateNoteDestinationSafe(const QString &p_rootFolder, const QString &p_normalizedRelPath) {
  if (p_rootFolder.isEmpty() || p_normalizedRelPath.isEmpty()) {
    return false;
  }

  const QFileInfo rootInfo(p_rootFolder);
  if (!rootInfo.exists() || !rootInfo.isDir()) {
    return false;
  }
  const QString canonicalRoot = PathUtils::normalizePath(rootInfo.canonicalFilePath());
  if (canonicalRoot.isEmpty()) {
    return false;
  }

  const QStringList segments = p_normalizedRelPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if (segments.isEmpty()) {
    return false;
  }

  QString currentPath = rootInfo.absoluteFilePath();
  for (int i = 0; i < segments.size(); ++i) {
    currentPath = QDir(currentPath).filePath(segments.at(i));
    const QFileInfo fi(currentPath);
    if (fi.isSymbolicLink() || fi.isJunction()) {
      return false;
    }

    const bool isLast = (i == segments.size() - 1);
    if (isLast) {
      if (fi.exists()) {
        return false;
      }
    } else if (fi.exists()) {
      if (!fi.isDir()) {
        return false;
      }
      const QString canonicalCurrent = PathUtils::normalizePath(fi.canonicalFilePath());
      if (canonicalCurrent.isEmpty() || !PathUtils::pathContains(canonicalRoot, canonicalCurrent)) {
        return false;
      }
    }
  }
  return true;
}

// Verifies on-disk directory contents so unindexed files or unexpected entries are never removed
// by recursive folder deletion. In bundled notebooks, only the regular metadata file "vx.json"
// is permitted inside an otherwise empty folder.
bool isFolderEmptyOnDisk(const QString &p_absFolder, bool p_isBundled) {
  if (p_absFolder.isEmpty()) {
    return false;
  }
  const QFileInfo dirInfo(p_absFolder);
  if (!dirInfo.exists() || !dirInfo.isDir() || dirInfo.isSymbolicLink() || dirInfo.isJunction()) {
    return false;
  }
  const QDir dir(p_absFolder);
  const QFileInfoList entries =
      dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
  for (const QFileInfo &entry : entries) {
    if (p_isBundled && entry.fileName() == QLatin1String("vx.json") && entry.isFile() &&
        !entry.isSymbolicLink() && !entry.isJunction()) {
      continue;
    }
    return false;
  }
  return true;
}

// Removes empty folders walking bottom-up from p_deepestFolder up to (and including)
// p_topCreatedFolder. Stops immediately if any folder has indexed children, unindexed disk
// entries, or deletion fails.
// Must be called OUTSIDE NotebookIoGate because NotebookCoreService::deleteFolder fires hooks.
void cleanupEmptyCreatedFolders(NotebookCoreService *p_nbSvc, const QString &p_notebookId,
                                const QString &p_deepestFolder, const QString &p_topCreatedFolder) {
  if (!p_nbSvc || p_notebookId.isEmpty() || p_deepestFolder.isEmpty() ||
      p_topCreatedFolder.isEmpty()) {
    return;
  }

  const QJsonObject nbCfg = p_nbSvc->getNotebookConfig(p_notebookId);
  const bool isBundled = nbCfg.value(QString::fromLatin1(vxcore::kJsonKeyType))
                             .toString()
                             .compare(QLatin1String("bundled"), Qt::CaseInsensitive) == 0;

  QString current = p_deepestFolder;
  while (!current.isEmpty()) {
    const QJsonObject info = p_nbSvc->getFileInfo(p_notebookId, current);
    if (info.value(QString::fromLatin1(vxcore::kJsonKeyType)).toString() ==
        QLatin1String("folder")) {
      const auto children = p_nbSvc->listFolderChildren(p_notebookId, current);
      const QString absFolder = p_nbSvc->buildAbsolutePath(p_notebookId, current);
      if (!children.m_files.isEmpty() || !children.m_folders.isEmpty() ||
          !isFolderEmptyOnDisk(absFolder, isBundled)) {
        break;
      }
      if (!p_nbSvc->deleteFolder(p_notebookId, current)) {
        qWarning() << "Unable to clean up empty created folder" << current;
        break;
      }
    }
    if (current == p_topCreatedFolder) {
      break;
    }
    const int slash = current.lastIndexOf(QLatin1Char('/'));
    if (slash <= 0) {
      break;
    }
    current = current.left(slash);
  }
}

QString findFirstNonExistentFolderPrefix(NotebookCoreService *p_nbSvc, const QString &p_notebookId,
                                         const QString &p_rootFolder,
                                         const QString &p_parentFolderPath) {
  if (p_parentFolderPath.isEmpty() || !p_nbSvc) {
    return QString();
  }
  const QStringList segments = p_parentFolderPath.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  QString prefix;
  for (const QString &seg : segments) {
    prefix = prefix.isEmpty() ? seg : prefix + QLatin1Char('/') + seg;
    const QJsonObject info = p_nbSvc->getFileInfo(p_notebookId, prefix);
    const QString absPath =
        p_rootFolder.isEmpty() ? QString() : QDir(p_rootFolder).filePath(prefix);
    const QFileInfo fi(absPath);
    if (info.isEmpty() && (!fi.exists() && !fi.isSymbolicLink() && !fi.isJunction())) {
      return prefix;
    }
  }
  return QString();
}

} // namespace

LocationInputSearchController::LocationInputSearchController(QObject *p_parent)
    : QObject(p_parent) {
  m_searchTimer = new QTimer(this);
  m_searchTimer->setSingleShot(true);
  m_searchTimer->setInterval(kSearchDebounceMs);
  connect(m_searchTimer, &QTimer::timeout, this, [this]() {
    executeNodeSearch(m_pendingSearchNotebookId, m_pendingSearchKeyword, m_searchRequestId);
  });

  m_headingLoadingTimer = new QTimer(this);
  m_headingLoadingTimer->setSingleShot(true);
  m_headingLoadingTimer->setInterval(kHeadingLoadingDelayMs);
  connect(m_headingLoadingTimer, &QTimer::timeout, this, [this]() {
    if (m_headingQueryActive && m_headingJobRunning) {
      emit candidatesReady(buildMessageCandidates(tr("Loading headings...")));
    }
  });
}

LocationInputSearchController::~LocationInputSearchController() {
  cancelPendingSearch();
  m_typstCompiler.reset();
  disconnect(m_searchFinishedConn);
  disconnect(m_searchFailedConn);
  disconnect(m_searchCancelledConn);
}

void LocationInputSearchController::setContext(ServiceLocator *p_services,
                                               const QString &p_currentNotebookId,
                                               const QString &p_currentBufferId) {
  cancelPendingSearch();
  // Do NOT destroy m_typstCompiler here while m_headingJobRunning is true: destroying it would
  // suppress its terminal finished() signal and leak the single-slot execution flag. Delivery is
  // already invalidated by cancelPendingSearch(), so its eventual completion will cleanly release
  // the slot and drain any pending job.
  m_outlineCache.clear();
  m_outlineCacheOrder.clear();
  disconnect(m_searchFinishedConn);
  disconnect(m_searchFailedConn);
  disconnect(m_searchCancelledConn);

  clearSelectionProvenance();
  m_pinnedNotebookId.clear();
  m_pinnedNotebookName.clear();
  m_activeQueryNotebookName.clear();
  m_activeQueryNotebookPrefix.clear();
  m_services = p_services;
  m_currentNotebookId = p_currentNotebookId;
  m_currentBufferId = p_currentBufferId;
  m_hasCurrentBufferOutlineOverride = false;
  m_currentBufferOutlineOverride.clear();

  if (m_services) {
    if (auto *searchSvc = m_services->get<SearchService>()) {
      m_searchFinishedConn = connect(searchSvc, &SearchService::searchFinished, this,
                                     &LocationInputSearchController::handleSearchFinished);
      m_searchFailedConn = connect(searchSvc, &SearchService::searchFailed, this,
                                   &LocationInputSearchController::handleSearchFailed);
      m_searchCancelledConn = connect(searchSvc, &SearchService::searchCancelled, this,
                                      &LocationInputSearchController::handleSearchCancelled);
    }
  }
}

bool LocationInputSearchController::hasContext() const { return m_services != nullptr; }

void LocationInputSearchController::setBrowsePermissions(bool p_allowFiles, bool p_allowFolders) {
  m_allowFiles = p_allowFiles;
  m_allowFolders = p_allowFolders;
}

void LocationInputSearchController::setResourceCreatedCallback(
    std::function<void(const LocationCreatedResource &p_resource)> p_callback) {
  m_resourceCreatedCallback = std::move(p_callback);
}

void LocationInputSearchController::setCurrentBufferOutlineOverride(
    const QVector<FileOutlineItem> &p_items) {
  m_hasCurrentBufferOutlineOverride = true;
  m_currentBufferOutlineOverride = p_items;
}

void LocationInputSearchController::cancelHeadingDelivery() {
  if (m_headingLoadingTimer) {
    m_headingLoadingTimer->stop();
  }
  m_headingQueryActive = false;
  m_pendingHeadingJob.reset();
}

void LocationInputSearchController::cancelPendingSearch() {
  if (m_searchTimer) {
    m_searchTimer->stop();
  }
  cancelHeadingDelivery();
  ++m_searchRequestId;

  if (m_activeSearchToken != 0) {
    const int token = m_activeSearchToken;
    m_activeSearchToken = 0;
    if (m_services) {
      if (auto *searchSvc = m_services->get<SearchService>()) {
        searchSvc->cancel(token);
      }
    }
  }
}

bool LocationInputSearchController::isSearchPending() const {
  return (m_searchTimer && m_searchTimer->isActive()) || m_activeSearchToken != 0 ||
         m_headingQueryActive || (m_headingLoadingTimer && m_headingLoadingTimer->isActive());
}

void LocationInputSearchController::clearSelectionProvenance() {
  m_selectedCandidateNotebookId.clear();
  m_selectedFilePath.clear();
  m_selectedHeadingAnchor.clear();
  m_selectedHeadingTitle.clear();
  m_pinnedTargetText.clear();
  m_pinnedTargetAbsPath.clear();
  m_pinnedTargetNotebookId.clear();
  m_pendingCreation.clear();
}

void LocationInputSearchController::onInputTextEdited(const QString &p_text) {
  // Preserve confirmed/completed file provenance when extending with '#<filter>'.
  if (!m_pinnedTargetText.isEmpty() &&
      (p_text == m_pinnedTargetText ||
       (p_text.size() > m_pinnedTargetText.size() && p_text.startsWith(m_pinnedTargetText) &&
        p_text.at(m_pinnedTargetText.size()) == QLatin1Char('#')))) {
    m_selectedHeadingAnchor.clear();
    m_selectedHeadingTitle.clear();
    return;
  }
  clearSelectionProvenance();
}

QString LocationInputSearchController::selectedCandidateNotebookId() const {
  return m_selectedCandidateNotebookId;
}

QString LocationInputSearchController::selectedFilePath() const { return m_selectedFilePath; }

QString LocationInputSearchController::selectedHeadingAnchor() const {
  return m_selectedHeadingAnchor;
}

QString LocationInputSearchController::selectedHeadingTitle() const {
  return m_selectedHeadingTitle;
}

QString LocationInputSearchController::resolveCurrentBufferHeadingTitle(
    const QString &p_decodedAnchor) const {
  if (p_decodedAnchor.isEmpty()) {
    return QString();
  }
  auto findInItems = [&](const QVector<FileOutlineItem> &p_items) -> QString {
    for (const auto &item : p_items) {
      if (item.anchor == p_decodedAnchor) {
        return item.title;
      }
    }
    for (const auto &item : p_items) {
      if (item.title.compare(p_decodedAnchor, Qt::CaseInsensitive) == 0) {
        return item.title;
      }
    }
    return QString();
  };
  if (m_hasCurrentBufferOutlineOverride) {
    return findInItems(m_currentBufferOutlineOverride);
  }
  const HeadingSource source = resolveHeadingSource(QString(), true, QString(), QString());
  if (!source.valid) {
    return QString();
  }
  if (source.hasPrecomputedItems) {
    return findInItems(source.precomputedItems);
  }
  auto cacheIt = m_outlineCache.constFind(source.cacheKey);
  if (cacheIt != m_outlineCache.constEnd() && isCacheEntryFresh(cacheIt.value())) {
    return findInItems(cacheIt.value().items);
  }
  if (source.format == FileOutlineExtractor::Format::Typst) {
    return QString();
  }
  // Populate the outline cache so repeated keystrokes reuse the parsed outline instead of
  // reparsing the document on every edit.
  QString err;
  QVector<FileOutlineItem> items =
      source.hasInMemoryBytes
          ? FileOutlineExtractor::extractFromBytes(source.format, source.utf8Bytes, &err)
          : FileOutlineExtractor::extractFromFile(source.filePath, source.format, &err);
  if (!err.isEmpty()) {
    return QString();
  }
  if (!source.cacheKey.isEmpty()) {
    auto *self = const_cast<LocationInputSearchController *>(this);
    if (!self->m_outlineCache.contains(source.cacheKey)) {
      while (self->m_outlineCacheOrder.size() >= kMaxCachedOutlines) {
        const QString oldest = self->m_outlineCacheOrder.takeFirst();
        self->m_outlineCache.remove(oldest);
      }
      self->m_outlineCacheOrder.append(source.cacheKey);
    }
    CachedOutline entry;
    entry.items = items;
    self->m_outlineCache.insert(source.cacheKey, std::move(entry));
  }
  return findInItems(items);
}

void LocationInputSearchController::setSyncOutlineWorkerForTesting(SyncOutlineWorkerFn p_worker) {
  m_syncOutlineWorker = std::move(p_worker);
}
bool LocationInputSearchController::hasPendingCreation() const {
  return m_pendingCreation.kind != PendingCreation::Kind::None;
}

QString LocationInputSearchController::pendingCreationLeafName() const {
  if (m_pendingCreation.kind == PendingCreation::Kind::Attachment) {
    return m_pendingCreation.attachmentName;
  }
  if (m_pendingCreation.kind == PendingCreation::Kind::Note) {
    return PathUtils::fileName(m_pendingCreation.relativePath);
  }
  return QString();
}

bool LocationInputSearchController::hasPendingAttachmentCreation() const {
  return m_pendingCreation.kind == PendingCreation::Kind::Attachment;
}

QString LocationInputSearchController::pendingAttachmentName() const {
  return hasPendingAttachmentCreation() ? m_pendingCreation.attachmentName : QString();
}

bool LocationInputSearchController::hasPendingNoteCreation() const {
  return m_pendingCreation.kind == PendingCreation::Kind::Note;
}

QString LocationInputSearchController::pendingNoteRelativePath() const {
  return hasPendingNoteCreation() ? m_pendingCreation.relativePath : QString();
}

void LocationInputSearchController::requestCandidates(const QString &p_text, bool p_immediate) {
  if (!m_services) {
    cancelPendingSearch();
    emit dismissRequested();
    return;
  }

  QVector<LocationInputNotebook> notebooks;
  if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
    const QJsonArray nbArray = nbSvc->listNotebooks();
    notebooks.reserve(nbArray.size());
    for (const QJsonValue &val : nbArray) {
      const QJsonObject obj = val.toObject();
      LocationInputNotebook nb;
      nb.id = obj.value(QString::fromLatin1(vxcore::kJsonKeyId)).toString();
      nb.name = obj.value(QString::fromLatin1(vxcore::kJsonKeyName)).toString();
      if (!nb.id.isEmpty()) {
        notebooks.append(nb);
      }
    }
  }

  const auto parsed = LocationInputSearchHelper::parse(p_text, notebooks, m_pinnedNotebookId,
                                                       m_pinnedNotebookName, m_pinnedTargetText);
  if (parsed.mode != LocationInputParsedQuery::Mode::NodeSearch ||
      parsed.notebookId != m_pinnedNotebookId) {
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::NodeSearch && !parsed.notebookName.isEmpty()) {
    m_activeQueryNotebookName = parsed.notebookName;
    m_activeQueryNotebookPrefix = QStringLiteral("@") + parsed.notebookName + QLatin1Char(' ');
  } else {
    m_activeQueryNotebookName.clear();
    m_activeQueryNotebookPrefix.clear();
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::HeadingSearch) {
    handleHeadingSearch(parsed.headingTarget, parsed.headingTargetIsCurrentBuffer,
                        parsed.headingFilter);
    return;
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::PassThrough) {
    QString directAbsPath;
    QString directFilter;
    QString directNbId;
    if (tryResolveDirectHeadingTarget(p_text, &directAbsPath, &directFilter, &directNbId)) {
      handleHeadingSearch(directAbsPath, false, directFilter, directAbsPath, directNbId);
      return;
    }
    cancelPendingSearch();
    emit dismissRequested();
    return;
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::AttachmentSearch) {
    QString attAbsPath;
    QString attFilter;
    QString attNbId;
    if (tryResolveAttachmentHeadingTarget(parsed.keyword, &attAbsPath, &attFilter, &attNbId)) {
      handleHeadingSearch(attAbsPath, false, attFilter, attAbsPath, attNbId);
      return;
    }
    cancelPendingSearch();
    emit candidatesReady(buildAttachmentCandidates(parsed.keyword));
    return;
  }

  cancelPendingSearch();

  if (parsed.mode == LocationInputParsedQuery::Mode::Usage) {
    emit candidatesReady(buildUsageCandidates());
    return;
  }

  if (parsed.mode == LocationInputParsedQuery::Mode::NotebookSelect) {
    emit candidatesReady(buildNotebookCandidates(parsed.notebookFilter));
    return;
  }

  // Mode::NodeSearch.
  const QString targetNotebookId =
      parsed.notebookId.isEmpty() ? m_currentNotebookId : parsed.notebookId;
  if (targetNotebookId.isEmpty()) {
    emit candidatesReady(
        buildMessageCandidates(tr("No current notebook. Type @ to select a notebook")));
    return;
  }

  // Check if the node keyword is "<existingFile>#<headingFilter>".
  {
    QString nodeAbsPath;
    QString nodeFilter;
    if (tryResolveNodeHeadingTarget(targetNotebookId, parsed.keyword, &nodeAbsPath, &nodeFilter)) {
      handleHeadingSearch(nodeAbsPath, false, nodeFilter, nodeAbsPath, targetNotebookId);
      return;
    }
  }

  // Trailing '/' (or '\'): synchronously list direct children of that folder.
  if (parsed.keyword.endsWith(QLatin1Char('/')) || parsed.keyword.endsWith(QLatin1Char('\\'))) {
    const QString folderPath =
        LocationInputSearchHelper::normalizeAndValidateFolderPrefix(parsed.keyword);
    if (folderPath.isEmpty()) {
      emit candidatesReady(buildMessageCandidates(tr("No matching items found")));
      return;
    }
    emit candidatesReady(buildFolderChildrenCandidates(targetNotebookId, folderPath));
    return;
  }

  // Path-qualified keyword (contains '/' or '\'): name-only notebook search can never match a
  // path separator, so resolve directly against the target folder without scanning the notebook.
  if (parsed.keyword.contains(QLatin1Char('/')) || parsed.keyword.contains(QLatin1Char('\\'))) {
    emit candidatesReady(buildFileCandidates(targetNotebookId, parsed.keyword, SearchResult()));
    return;
  }

  // Retire stale rows immediately during debounce/in-flight search.
  emit dismissRequested();

  m_pendingSearchNotebookId = targetNotebookId;
  m_pendingSearchKeyword = parsed.keyword;
  if (p_immediate) {
    executeNodeSearch(m_pendingSearchNotebookId, m_pendingSearchKeyword, m_searchRequestId);
  } else {
    m_searchTimer->start();
  }
}

void LocationInputSearchController::executeNodeSearch(const QString &p_notebookId,
                                                      const QString &p_keyword,
                                                      quint64 p_requestId) {
  if (p_requestId != m_searchRequestId || !m_services) {
    return;
  }

  auto *searchSvc = m_services->get<SearchService>();
  if (!searchSvc) {
    emit candidatesReady(buildMessageCandidates(tr("Search service is unavailable")));
    return;
  }

  const QString queryJson = LocationInputSearchHelper::buildFileSearchQueryJson(
      p_keyword, m_allowFiles, m_allowFolders, kMaxSearchResults);

  m_pendingSearchNotebookId = p_notebookId;
  m_pendingSearchKeyword = p_keyword;
  m_activeSearchToken = searchSvc->searchFiles(p_notebookId, queryJson);
  if (m_activeSearchToken <= 0) {
    m_activeSearchToken = 0;
    emit candidatesReady(buildFileCandidates(p_notebookId, p_keyword, SearchResult()));
  }
}

QVector<LocationSearchCandidate> LocationInputSearchController::buildUsageCandidates() const {
  QStringList hints;
  hints << tr("@: Select a notebook");
  bool canCreateAttachment = false;
  if (canSearchAttachments(&canCreateAttachment)) {
    hints << (canCreateAttachment ? tr("!: Search or create an attachment for current note")
                                  : tr("!: Search attachments in current note"));
  }
  if (canSearchCurrentBufferHeadings()) {
    hints << tr("#: Search headings in current note");
  }
  const bool canCreateNote = canCreateNoteInNotebook(m_currentNotebookId);
  hints << (canCreateNote ? tr("<keyword>: Search or create a note in current notebook")
                          : tr("<keyword>: Search files and folders in current notebook"))
        << tr("<file>#: Search headings in a selected file")
        << tr("Or enter a URL / path directly");

  QVector<LocationSearchCandidate> result;
  result.reserve(hints.size());
  for (const QString &hint : hints) {
    LocationSearchCandidate c;
    c.kind = LocationSearchCandidate::Kind::Usage;
    c.displayText = hint;
    result.append(c);
  }
  return result;
}

QVector<LocationSearchCandidate>
LocationInputSearchController::buildNotebookCandidates(const QString &p_filter) const {
  QVector<LocationInputNotebook> notebooks;
  if (m_services) {
    if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
      const QJsonArray nbArray = nbSvc->listNotebooks();
      notebooks.reserve(nbArray.size());
      for (const QJsonValue &val : nbArray) {
        const QJsonObject obj = val.toObject();
        LocationInputNotebook nb;
        nb.id = obj.value(QString::fromLatin1(vxcore::kJsonKeyId)).toString();
        nb.name = obj.value(QString::fromLatin1(vxcore::kJsonKeyName)).toString();
        if (!nb.id.isEmpty()) {
          notebooks.append(nb);
        }
      }
    }
  }

  const auto filtered = LocationInputSearchHelper::filterNotebooks(notebooks, p_filter);
  if (filtered.isEmpty()) {
    return buildMessageCandidates(tr("No matching notebooks found"));
  }

  QVector<LocationSearchCandidate> result;
  result.reserve(filtered.size());
  for (const auto &nb : filtered) {
    LocationSearchCandidate c;
    c.kind = LocationSearchCandidate::Kind::Notebook;
    c.displayText = nb.name;
    c.notebookId = nb.id;
    c.notebookName = nb.name;
    result.append(c);
  }
  return result;
}

QVector<LocationSearchCandidate>
LocationInputSearchController::buildAttachmentCandidates(const QString &p_filter) const {
  if (!m_allowFiles || !m_services || m_currentBufferId.isEmpty()) {
    return buildMessageCandidates(tr("Attachments are not available for the current note"));
  }

  auto *bufferSvc = m_services->get<BufferService>();
  if (!bufferSvc) {
    return buildMessageCandidates(tr("Attachments are not available for the current note"));
  }

  const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid()) {
    return buildMessageCandidates(tr("Attachments are not available for the current note"));
  }
  if (!buf.isAttachmentSupported()) {
    return buildMessageCandidates(tr("Attachments are not supported for the current note"));
  }

  const QJsonArray attArray = buf.listAttachments();
  QStringList attachments;
  attachments.reserve(attArray.size());
  for (const QJsonValue &val : attArray) {
    const QString name = val.toString();
    if (!name.isEmpty()) {
      attachments.append(name);
    }
  }

  const QStringList filtered = LocationInputSearchHelper::filterAttachments(attachments, p_filter);
  const QString nbId = buf.nodeId().notebookId;

  if (!filtered.isEmpty()) {
    QVector<LocationSearchCandidate> result;
    result.reserve(filtered.size());
    for (const QString &name : filtered) {
      LocationSearchCandidate c;
      c.kind = LocationSearchCandidate::Kind::Attachment;
      c.displayText = name;
      c.toolTip = name;
      c.notebookId = nbId;
      c.attachmentName = name;
      result.append(c);
    }
    return result;
  }

  if (p_filter.isEmpty()) {
    return buildMessageCandidates(buf.isReadOnly()
                                      ? tr("No attachments found")
                                      : tr("No attachments found. Type a filename to create one"));
  }

  if (buf.isReadOnly()) {
    return buildMessageCandidates(tr("No matching attachments found"));
  }

  if (!LocationInputSearchHelper::isValidAttachmentFileName(p_filter)) {
    return buildMessageCandidates(tr("Invalid attachment filename"));
  }

  LocationSearchCandidate createCandidate;
  createCandidate.kind = LocationSearchCandidate::Kind::CreateAttachment;
  createCandidate.displayText = tr("Create attachment: %1").arg(p_filter);
  createCandidate.toolTip = p_filter;
  createCandidate.notebookId = nbId;
  createCandidate.attachmentName = p_filter;
  return {createCandidate};
}

QVector<LocationSearchCandidate> LocationInputSearchController::buildFileCandidates(
    const QString &p_notebookId, const QString &p_keyword, const SearchResult &p_result) const {
  if (!p_result.m_fileResults.isEmpty()) {
    QVector<LocationSearchCandidate> result;
    result.reserve(p_result.m_fileResults.size());
    for (const auto &entry : p_result.m_fileResults) {
      const bool isFolder = entry.m_type == SearchResultType::Folder;
      const QString nbId = entry.m_notebookId.isEmpty() ? p_notebookId : entry.m_notebookId;
      LocationSearchCandidate c;
      c.kind =
          isFolder ? LocationSearchCandidate::Kind::Folder : LocationSearchCandidate::Kind::File;
      c.displayText = entry.m_path;
      c.toolTip = entry.m_path;
      c.notebookId = nbId;
      c.relativePath = entry.m_path;
      result.append(c);
    }
    return result;
  }

  // Zero search hits: check whether p_keyword specifies a valid relative path in p_notebookId.
  QString parentFolderPath;
  QString fileName;
  const QString normPath = LocationInputSearchHelper::normalizeAndValidateNotePath(
      p_keyword, &parentFolderPath, &fileName);
  if (!normPath.isEmpty() && m_services) {
    if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
      // Query once and branch on returned "type" ("file" vs "folder").
      const QJsonObject nodeInfo = nbSvc->getFileInfo(p_notebookId, normPath);
      const QString nodeType = nodeInfo.value(QString::fromLatin1(vxcore::kJsonKeyType)).toString();
      if (nodeType == QLatin1String("file")) {
        if (m_allowFiles) {
          LocationSearchCandidate existing;
          existing.kind = LocationSearchCandidate::Kind::File;
          existing.displayText = normPath;
          existing.toolTip = normPath;
          existing.notebookId = p_notebookId;
          existing.relativePath = normPath;
          return {existing};
        }
        return buildMessageCandidates(tr("No matching items found"));
      }
      if (nodeType == QLatin1String("folder")) {
        if (m_allowFolders) {
          LocationSearchCandidate existing;
          existing.kind = LocationSearchCandidate::Kind::Folder;
          existing.displayText = normPath;
          existing.toolTip = normPath;
          existing.notebookId = p_notebookId;
          existing.relativePath = normPath;
          return {existing};
        }
        return buildMessageCandidates(tr("No matching items found"));
      }

      // If parentFolderPath exists as a folder, filter its direct children by fileName before
      // falling back to CreateNote (enables incremental filtering after Tab-completing a folder).
      if (!parentFolderPath.isEmpty()) {
        const QJsonObject parentInfo = nbSvc->getFileInfo(p_notebookId, parentFolderPath);
        if (parentInfo.value(QString::fromLatin1(vxcore::kJsonKeyType)).toString() ==
            QLatin1String("folder")) {
          bool listFailed = false;
          const auto childMatches =
              buildFolderChildrenCandidates(p_notebookId, parentFolderPath, fileName, &listFailed);
          if (listFailed) {
            return buildMessageCandidates(tr("Failed to list folder contents"));
          }
          if (!childMatches.isEmpty()) {
            return childMatches;
          }
        }
      }

      // Path does not exist in notebook metadata: offer note creation if writable & safe.
      if (canCreateNoteInNotebook(p_notebookId)) {
        const QJsonObject nbCfg = nbSvc->getNotebookConfig(p_notebookId);
        const QString rootFolder =
            nbCfg.value(QString::fromLatin1(vxcore::kJsonKeyRootFolder)).toString();
        if (validateNoteDestinationSafe(rootFolder, normPath)) {
          LocationSearchCandidate createNote;
          createNote.kind = LocationSearchCandidate::Kind::CreateNote;
          createNote.displayText = tr("Create note: %1").arg(normPath);
          createNote.toolTip = normPath;
          createNote.notebookId = p_notebookId;
          createNote.relativePath = normPath;
          return {createNote};
        }
      }
    }
  }

  return buildMessageCandidates(tr("No matching items found"));
}

QVector<LocationSearchCandidate> LocationInputSearchController::buildFolderChildrenCandidates(
    const QString &p_notebookId, const QString &p_folderPath, const QString &p_nameFilter,
    bool *p_outFailed) const {
  if (p_outFailed) {
    *p_outFailed = false;
  }
  if (!m_services || p_notebookId.isEmpty() || p_folderPath.isEmpty()) {
    return p_nameFilter.isEmpty() ? buildMessageCandidates(tr("No matching items found"))
                                  : QVector<LocationSearchCandidate>();
  }

  auto *nbSvc = m_services->get<NotebookCoreService>();
  if (!nbSvc) {
    return p_nameFilter.isEmpty() ? buildMessageCandidates(tr("No matching items found"))
                                  : QVector<LocationSearchCandidate>();
  }

  const QJsonObject folderInfo = nbSvc->getFileInfo(p_notebookId, p_folderPath);
  if (folderInfo.value(QString::fromLatin1(vxcore::kJsonKeyType)).toString() !=
      QLatin1String("folder")) {
    return p_nameFilter.isEmpty() ? buildMessageCandidates(tr("No matching items found"))
                                  : QVector<LocationSearchCandidate>();
  }

  VxCoreError listErr = VXCORE_OK;
  const auto children = nbSvc->listFolderChildren(p_notebookId, p_folderPath, &listErr);
  if (listErr != VXCORE_OK) {
    if (p_outFailed) {
      *p_outFailed = true;
    }
    return p_nameFilter.isEmpty() ? buildMessageCandidates(tr("Failed to list folder contents"))
                                  : QVector<LocationSearchCandidate>();
  }

  QVector<LocationSearchCandidate> result;
  if (m_allowFolders) {
    for (const auto &folder : children.m_folders) {
      if (folder.m_name.isEmpty()) {
        continue;
      }
      if (!p_nameFilter.isEmpty() && !folder.m_name.contains(p_nameFilter, Qt::CaseInsensitive)) {
        continue;
      }
      const QString relPath = p_folderPath + QLatin1Char('/') + folder.m_name;
      LocationSearchCandidate c;
      c.kind = LocationSearchCandidate::Kind::Folder;
      c.displayText = relPath;
      c.toolTip = relPath;
      c.notebookId = p_notebookId;
      c.relativePath = relPath;
      result.append(c);
    }
  }
  if (m_allowFiles) {
    for (const auto &file : children.m_files) {
      if (file.m_name.isEmpty()) {
        continue;
      }
      if (!p_nameFilter.isEmpty() && !file.m_name.contains(p_nameFilter, Qt::CaseInsensitive)) {
        continue;
      }
      const QString relPath = p_folderPath + QLatin1Char('/') + file.m_name;
      LocationSearchCandidate c;
      c.kind = LocationSearchCandidate::Kind::File;
      c.displayText = relPath;
      c.toolTip = relPath;
      c.notebookId = p_notebookId;
      c.relativePath = relPath;
      result.append(c);
    }
  }

  if (!result.isEmpty()) {
    return result;
  }

  if (!p_nameFilter.isEmpty()) {
    return {};
  }

  return buildMessageCandidates(canCreateNoteInNotebook(p_notebookId)
                                    ? tr("Folder is empty. Type a filename to create a note")
                                    : tr("Folder is empty"));
}

QVector<LocationSearchCandidate>
LocationInputSearchController::buildMessageCandidates(const QString &p_message) {
  LocationSearchCandidate c;
  c.kind = LocationSearchCandidate::Kind::Message;
  c.displayText = p_message;
  return {c};
}

bool LocationInputSearchController::canSearchAttachments(bool *p_canCreate) const {
  if (p_canCreate) {
    *p_canCreate = false;
  }
  if (!m_allowFiles || !m_services || m_currentBufferId.isEmpty()) {
    return false;
  }
  auto *bufferSvc = m_services->get<BufferService>();
  if (!bufferSvc) {
    return false;
  }
  const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid() || !buf.isAttachmentSupported()) {
    return false;
  }
  if (p_canCreate) {
    *p_canCreate = !buf.isReadOnly();
  }
  return true;
}

bool LocationInputSearchController::canCreateNoteInNotebook(const QString &p_notebookId) const {
  if (!m_allowFiles || !m_services || p_notebookId.isEmpty()) {
    return false;
  }
  auto *nbSvc = m_services->get<NotebookCoreService>();
  if (!nbSvc) {
    return false;
  }
  const QJsonObject cfg = nbSvc->getNotebookConfig(p_notebookId);
  if (cfg.isEmpty()) {
    return false;
  }
  return !nbSvc->isNotebookReadOnly(p_notebookId);
}

LocationConfirmResult
LocationInputSearchController::confirmCandidate(const LocationSearchCandidate &p_candidate) {
  LocationConfirmResult result;
  if (!p_candidate.isSelectable()) {
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Heading) {
    cancelPendingSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    m_pendingCreation.clear();

    m_selectedHeadingAnchor = p_candidate.headingAnchor;
    m_selectedHeadingTitle = p_candidate.headingTitle;

    result.accepted = true;
    if (p_candidate.headingIsCurrentBuffer) {
      m_selectedCandidateNotebookId.clear();
      m_selectedFilePath.clear();
      m_pinnedTargetText.clear();
      m_pinnedTargetAbsPath.clear();
      m_pinnedTargetNotebookId.clear();
      result.updatedInputText = QLatin1Char('#') + p_candidate.headingAnchor;
    } else {
      m_selectedCandidateNotebookId = p_candidate.notebookId;
      m_selectedFilePath = p_candidate.headingTargetPath;
      m_pinnedTargetText = p_candidate.headingTargetPath;
      m_pinnedTargetAbsPath = p_candidate.headingTargetPath;
      m_pinnedTargetNotebookId = p_candidate.notebookId;
      result.updatedInputText =
          p_candidate.headingTargetPath + QLatin1Char('#') + p_candidate.headingAnchor;
    }
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Notebook) {
    clearSelectionProvenance();
    m_pinnedNotebookId = p_candidate.notebookId;
    m_pinnedNotebookName = p_candidate.notebookName;

    result.accepted = true;
    result.updatedInputText = QStringLiteral("@") + p_candidate.notebookName + QLatin1Char(' ');
    result.moveCursorToEnd = true;
    result.refreshImmediately = true;
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::File ||
      p_candidate.kind == LocationSearchCandidate::Kind::Folder ||
      p_candidate.kind == LocationSearchCandidate::Kind::CreateNote) {
    QString absPath;
    if (m_services) {
      if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
        absPath = nbSvc->buildAbsolutePath(p_candidate.notebookId, p_candidate.relativePath);
      }
    }
    if (absPath.isEmpty()) {
      emit candidatesReady(buildMessageCandidates(tr("Unable to resolve selected item path")));
      return result;
    }

    cancelPendingSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    m_selectedCandidateNotebookId = p_candidate.notebookId;
    m_selectedHeadingAnchor.clear();
    m_selectedHeadingTitle.clear();
    if (p_candidate.kind == LocationSearchCandidate::Kind::CreateNote) {
      m_selectedFilePath.clear();
      m_pinnedTargetText.clear();
      m_pinnedTargetAbsPath.clear();
      m_pinnedTargetNotebookId.clear();
      m_pendingCreation.kind = PendingCreation::Kind::Note;
      m_pendingCreation.notebookId = p_candidate.notebookId;
      m_pendingCreation.relativePath = p_candidate.relativePath;
      m_pendingCreation.attachmentName.clear();
    } else if (p_candidate.kind == LocationSearchCandidate::Kind::File) {
      m_selectedFilePath = absPath;
      m_pinnedTargetText = absPath;
      m_pinnedTargetAbsPath = absPath;
      m_pinnedTargetNotebookId = p_candidate.notebookId;
      m_pendingCreation.clear();
    } else {
      m_selectedFilePath.clear();
      m_pinnedTargetText.clear();
      m_pinnedTargetAbsPath.clear();
      m_pinnedTargetNotebookId.clear();
      m_pendingCreation.clear();
    }

    result.accepted = true;
    result.updatedInputText = absPath;
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Attachment ||
      p_candidate.kind == LocationSearchCandidate::Kind::CreateAttachment) {
    QString absPath;
    QString resolvedNbId = p_candidate.notebookId;
    if (m_services && !m_currentBufferId.isEmpty()) {
      auto *bufferSvc = m_services->get<BufferService>();
      auto *nbSvc = m_services->get<NotebookCoreService>();
      if (bufferSvc && nbSvc) {
        const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
        if (buf.isValid() && buf.isAttachmentSupported()) {
          const auto nodeId = buf.nodeId();
          const QString folder =
              nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath);
          if (!folder.isEmpty()) {
            absPath = QDir(folder).filePath(p_candidate.attachmentName);
            resolvedNbId = nodeId.notebookId;
          }
        }
      }
    }
    if (absPath.isEmpty()) {
      emit candidatesReady(buildMessageCandidates(tr("Unable to resolve attachment path")));
      return result;
    }

    cancelPendingSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    m_selectedCandidateNotebookId = resolvedNbId;
    m_selectedHeadingAnchor.clear();
    m_selectedHeadingTitle.clear();
    if (p_candidate.kind == LocationSearchCandidate::Kind::CreateAttachment) {
      m_selectedFilePath.clear();
      m_pinnedTargetText.clear();
      m_pinnedTargetAbsPath.clear();
      m_pinnedTargetNotebookId.clear();
      m_pendingCreation.kind = PendingCreation::Kind::Attachment;
      m_pendingCreation.notebookId = resolvedNbId;
      m_pendingCreation.relativePath.clear();
      m_pendingCreation.attachmentName = p_candidate.attachmentName;
    } else {
      m_selectedFilePath = absPath;
      m_pinnedTargetText = absPath;
      m_pinnedTargetAbsPath = absPath;
      m_pinnedTargetNotebookId = resolvedNbId;
      m_pendingCreation.clear();
    }

    result.accepted = true;
    result.updatedInputText = absPath;
    return result;
  }

  return result;
}

LocationConfirmResult
LocationInputSearchController::completeCandidate(const LocationSearchCandidate &p_candidate) {
  LocationConfirmResult result;
  if (!p_candidate.isSelectable()) {
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Notebook ||
      p_candidate.kind == LocationSearchCandidate::Kind::Heading) {
    return confirmCandidate(p_candidate);
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Attachment ||
      p_candidate.kind == LocationSearchCandidate::Kind::CreateAttachment) {
    cancelPendingSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    clearSelectionProvenance();

    const QString completedText = QLatin1Char('!') + p_candidate.attachmentName;
    if (p_candidate.kind == LocationSearchCandidate::Kind::Attachment && m_services &&
        !m_currentBufferId.isEmpty()) {
      auto *bufferSvc = m_services->get<BufferService>();
      auto *nbSvc = m_services->get<NotebookCoreService>();
      if (bufferSvc && nbSvc) {
        const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
        if (buf.isValid() && buf.isAttachmentSupported()) {
          const auto nodeId = buf.nodeId();
          const QString folder =
              nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath);
          if (!folder.isEmpty()) {
            m_pinnedTargetText = completedText;
            m_pinnedTargetAbsPath = QDir(folder).filePath(p_candidate.attachmentName);
            m_pinnedTargetNotebookId = nodeId.notebookId;
          }
        }
      }
    }

    result.accepted = true;
    result.updatedInputText = completedText;
    result.moveCursorToEnd = true;
    result.refreshImmediately = true;
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Folder ||
      p_candidate.kind == LocationSearchCandidate::Kind::File ||
      p_candidate.kind == LocationSearchCandidate::Kind::CreateNote) {
    cancelPendingSearch();
    clearSelectionProvenance();

    QString pathPart = p_candidate.relativePath;
    if (p_candidate.kind == LocationSearchCandidate::Kind::Folder &&
        !pathPart.endsWith(QLatin1Char('/'))) {
      pathPart.append(QLatin1Char('/'));
    }

    QString prefix = m_activeQueryNotebookPrefix;
    QString pinName = m_activeQueryNotebookName;

    // Guard against unprefixed legal filenames/folders starting with '@', '!', '#', '~/', etc.
    // that would switch query mode when reparsed.
    const bool needsExplicitPrefix =
        prefix.isEmpty() &&
        (pathPart.startsWith(QLatin1Char('@')) || pathPart.startsWith(QLatin1Char('!')) ||
         LocationInputSearchHelper::isDirectLocation(pathPart));
    if (needsExplicitPrefix && m_services && !p_candidate.notebookId.isEmpty()) {
      if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
        const QJsonObject cfg = nbSvc->getNotebookConfig(p_candidate.notebookId);
        const QString nbName = cfg.value(QString::fromLatin1(vxcore::kJsonKeyName)).toString();
        if (!nbName.isEmpty()) {
          pinName = nbName;
          prefix = QStringLiteral("@") + nbName + QLatin1Char(' ');
        }
      }
    }

    // Pin the candidate's notebook ID whenever an explicit '@' prefix is emitted so
    // overlapping or duplicate notebook names cannot silently reparse into another notebook.
    if (!prefix.isEmpty() && !p_candidate.notebookId.isEmpty() && !pinName.isEmpty()) {
      m_pinnedNotebookId = p_candidate.notebookId;
      m_pinnedNotebookName = pinName;
    } else {
      m_pinnedNotebookId.clear();
      m_pinnedNotebookName.clear();
    }

    const QString completedText = prefix + pathPart;
    if (p_candidate.kind == LocationSearchCandidate::Kind::File && m_services &&
        !p_candidate.notebookId.isEmpty()) {
      if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
        const QString absPath =
            nbSvc->buildAbsolutePath(p_candidate.notebookId, p_candidate.relativePath);
        if (!absPath.isEmpty()) {
          m_pinnedTargetText = completedText;
          m_pinnedTargetAbsPath = absPath;
          m_pinnedTargetNotebookId = p_candidate.notebookId;
        }
      }
    }

    result.accepted = true;
    result.updatedInputText = completedText;
    result.moveCursorToEnd = true;
    result.refreshImmediately = true;
    return result;
  }

  return result;
}

bool LocationInputSearchController::commitPendingCreation(QString *p_errorMsg,
                                                          QString *p_resolvedAbsPath) {
  if (m_pendingCreation.kind == PendingCreation::Kind::None) {
    return true;
  }
  if (m_pendingCreation.kind == PendingCreation::Kind::Attachment) {
    return commitPendingAttachment(p_errorMsg, p_resolvedAbsPath);
  }
  return commitPendingNote(p_errorMsg, p_resolvedAbsPath);
}

bool LocationInputSearchController::commitPendingAttachment(QString *p_errorMsg,
                                                            QString *p_resolvedAbsPath) {
  const QString requestedName = m_pendingCreation.attachmentName;
  if (!LocationInputSearchHelper::isValidAttachmentFileName(requestedName)) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Invalid attachment filename.");
    }
    return false;
  }

  auto *bufferSvc = m_services ? m_services->get<BufferService>() : nullptr;
  auto *nbSvc = m_services ? m_services->get<NotebookCoreService>() : nullptr;
  if (!bufferSvc || m_currentBufferId.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Attachments are not available for the current note.");
    }
    return false;
  }

  Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid() || !buf.isAttachmentSupported() || buf.isReadOnly()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Attachments cannot be created for the current note.");
    }
    return false;
  }

  QTemporaryDir tempDir;
  if (!tempDir.isValid()) {
    if (p_errorMsg) {
      *p_errorMsg =
          tr("Failed to prepare temporary file for attachment \"%1\".").arg(requestedName);
    }
    return false;
  }

  const QString tempFilePath = tempDir.filePath(requestedName);
  {
    QFile tempFile(tempFilePath);
    if (!tempFile.open(QIODevice::WriteOnly)) {
      if (p_errorMsg) {
        *p_errorMsg =
            tr("Failed to prepare temporary file for attachment \"%1\".").arg(requestedName);
      }
      return false;
    }
    tempFile.close();
  }

  const auto nodeId = buf.nodeId();
  const auto onCreated = m_resourceCreatedCallback;
  const QPointer<LocationInputSearchController> guard(this);

  const QString actualFilename = buf.insertAttachment(tempFilePath);
  if (actualFilename.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Failed to create attachment \"%1\".").arg(requestedName);
    }
    return false;
  }

  QString folder =
      nbSvc ? nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath) : QString();
  if (folder.isEmpty()) {
    folder = buf.getAttachmentsFolder();
  }
  const QString actualAbsPath =
      folder.isEmpty() ? QString() : QDir(folder).filePath(actualFilename);

  if (onCreated) {
    LocationCreatedResource created;
    created.kind = LocationCreatedResource::Kind::Attachment;
    created.notebookId = nodeId.notebookId;
    created.relativePath = actualFilename;
    created.absolutePath = actualAbsPath;
    onCreated(created);
  }

  if (!guard) {
    return false;
  }

  m_pendingCreation.clear();
  if (actualAbsPath.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Unable to resolve created attachment path.");
    }
    return false;
  }

  m_selectedCandidateNotebookId = nodeId.notebookId;
  if (p_resolvedAbsPath) {
    *p_resolvedAbsPath = actualAbsPath;
  }
  return true;
}

bool LocationInputSearchController::commitPendingNote(QString *p_errorMsg,
                                                      QString *p_resolvedAbsPath) {
  const QString nbId = m_pendingCreation.notebookId;
  QString parentFolderPath;
  QString fileName;
  const QString normalizedPath = LocationInputSearchHelper::normalizeAndValidateNotePath(
      m_pendingCreation.relativePath, &parentFolderPath, &fileName);
  if (normalizedPath.isEmpty() || nbId.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Invalid note path.");
    }
    return false;
  }

  auto *nbSvc = m_services ? m_services->get<NotebookCoreService>() : nullptr;
  auto *ioGate = m_services ? m_services->get<NotebookIoGate>() : nullptr;
  auto *hookMgr = m_services ? m_services->get<HookManager>() : nullptr;
  if (!nbSvc) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Notebook service is unavailable.");
    }
    return false;
  }

  if (nbSvc->isNotebookReadOnly(nbId)) {
    if (p_errorMsg) {
      *p_errorMsg = tr("The notebook is read-only.");
    }
    return false;
  }

  const QJsonObject nbCfg = nbSvc->getNotebookConfig(nbId);
  const QString rootFolder =
      nbCfg.value(QString::fromLatin1(vxcore::kJsonKeyRootFolder)).toString();
  if (rootFolder.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Notebook root folder is unavailable.");
    }
    return false;
  }

  QString firstNewFolderPath;
  QString actualRelPath;
  QString actualAbsPath;
  bool folderCreationFailed = false;
  bool fileCreationFailed = false;
  QString gateFailureMsg;

  {
    std::unique_ptr<NotebookIoGate::ScopedTryLock> lock;
    if (ioGate) {
      lock = std::make_unique<NotebookIoGate::ScopedTryLock>(*ioGate, nbId, 0);
      if (!lock->isLocked()) {
        if (p_errorMsg) {
          *p_errorMsg = tr("The notebook is busy. Retry after the current operation finishes.");
        }
        return false;
      }
    }

    // Re-validate metadata collision and symlink/junction containment inside the gate.
    if (!nbSvc->getFileInfo(nbId, normalizedPath).isEmpty() ||
        !validateNoteDestinationSafe(rootFolder, normalizedPath)) {
      gateFailureMsg = tr("Note path \"%1\" already exists or is not valid.").arg(normalizedPath);
    } else {
      firstNewFolderPath =
          findFirstNonExistentFolderPrefix(nbSvc, nbId, rootFolder, parentFolderPath);

      if (!parentFolderPath.isEmpty()) {
        const QString folderId = nbSvc->createFolderPath(nbId, parentFolderPath);
        if (folderId.isEmpty()) {
          folderCreationFailed = true;
          gateFailureMsg = tr("Failed to create folder \"%1\".").arg(parentFolderPath);
        }
      }

      if (!folderCreationFailed) {
        const QString fileId = nbSvc->createFile(nbId, parentFolderPath, fileName);
        if (fileId.isEmpty()) {
          fileCreationFailed = true;
          gateFailureMsg = tr("Failed to create note \"%1\".").arg(normalizedPath);
        } else {
          actualRelPath = nbSvc->getNodePathById(nbId, fileId);
          if (actualRelPath.isEmpty()) {
            actualRelPath = normalizedPath;
          }
          actualAbsPath = nbSvc->buildAbsolutePath(nbId, actualRelPath);
        }
      }
    }
  }

  // Clean up any newly created empty folders OUTSIDE NotebookIoGate (deleteFolder fires hooks).
  if (folderCreationFailed || fileCreationFailed) {
    if (!firstNewFolderPath.isEmpty()) {
      cleanupEmptyCreatedFolders(nbSvc, nbId, parentFolderPath, firstNewFolderPath);
    }
    if (p_errorMsg) {
      *p_errorMsg = gateFailureMsg;
    }
    return false;
  }

  if (!gateFailureMsg.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = gateFailureMsg;
    }
    return false;
  }

  // Snapshot callback and created resource BEFORE firing NodeAfterCreate hook.
  LocationCreatedResource created;
  created.kind = LocationCreatedResource::Kind::Note;
  created.notebookId = nbId;
  created.relativePath = actualRelPath;
  created.absolutePath = actualAbsPath;
  created.createdTopFolder = firstNewFolderPath;

  const auto onCreated = m_resourceCreatedCallback;
  const QPointer<LocationInputSearchController> guard(this);

  if (hookMgr) {
    NodeOperationEvent event;
    event.notebookId = nbId;
    event.relativePath = actualRelPath;
    event.isFolder = false;
    event.name = PathUtils::fileName(actualRelPath);
    event.operation = QStringLiteral("create");
    hookMgr->doAction(HookNames::NodeAfterCreate, event);
  }

  if (onCreated) {
    onCreated(created);
  }

  if (!guard) {
    return false;
  }

  m_pendingCreation.clear();
  if (actualAbsPath.isEmpty()) {
    if (p_errorMsg) {
      *p_errorMsg = tr("Unable to resolve created note path.");
    }
    return false;
  }

  m_selectedCandidateNotebookId = nbId;
  if (p_resolvedAbsPath) {
    *p_resolvedAbsPath = actualAbsPath;
  }
  return true;
}

bool LocationInputSearchController::rollbackCreatedResource(
    ServiceLocator *p_services, const LocationCreatedResource &p_resource,
    const Buffer2 &p_bufferSnapshot) {
  if (p_resource.kind == LocationCreatedResource::Kind::Attachment) {
    if (p_resource.relativePath.isEmpty()) {
      return true;
    }
    Buffer2 buffer = p_bufferSnapshot;
    if (!buffer.isValid() || !buffer.deleteAttachment(p_resource.relativePath)) {
      qWarning() << "Unable to clean up an uncommitted attachment" << p_resource.relativePath;
      return false;
    }
    return true;
  }

  if (p_resource.relativePath.isEmpty() || p_resource.notebookId.isEmpty() || !p_services) {
    return false;
  }

  auto *nbSvc = p_services->get<NotebookCoreService>();
  if (!nbSvc) {
    qWarning() << "Unable to clean up an uncommitted note: NotebookCoreService unavailable";
    return false;
  }

  const bool deleted = nbSvc->deleteFile(p_resource.notebookId, p_resource.relativePath);
  if (!deleted) {
    qWarning() << "Unable to clean up an uncommitted note" << p_resource.relativePath;
  }

  if (!p_resource.createdTopFolder.isEmpty()) {
    const int slash = p_resource.relativePath.lastIndexOf(QLatin1Char('/'));
    const QString parentFolder =
        slash > 0 ? p_resource.relativePath.left(slash) : p_resource.createdTopFolder;
    cleanupEmptyCreatedFolders(nbSvc, p_resource.notebookId, parentFolder,
                               p_resource.createdTopFolder);
  }
  return deleted;
}

bool LocationInputSearchController::rollbackCreatedResource(
    ServiceLocator *p_services, const LocationCreatedResource &p_resource) {
  return rollbackCreatedResource(p_services, p_resource, Buffer2());
}

void LocationInputSearchController::handleSearchFinished(int p_token,
                                                         const SearchResult &p_result) {
  if (p_token == 0 || p_token != m_activeSearchToken) {
    return;
  }
  m_activeSearchToken = 0;

  emit candidatesReady(
      buildFileCandidates(m_pendingSearchNotebookId, m_pendingSearchKeyword, p_result));
}

void LocationInputSearchController::handleSearchFailed(int p_token, const Error &p_error) {
  if (p_token == 0 || p_token != m_activeSearchToken) {
    return;
  }
  m_activeSearchToken = 0;

  const QString msg = p_error.message().isEmpty() ? tr("Search failed") : p_error.message();
  emit candidatesReady(buildMessageCandidates(msg));
}

void LocationInputSearchController::handleSearchCancelled(int p_token) {
  if (p_token == 0 || p_token != m_activeSearchToken) {
    return;
  }
  m_activeSearchToken = 0;
}

bool LocationInputSearchController::canSearchCurrentBufferHeadings() const {
  if (!m_services || m_currentBufferId.isEmpty()) {
    return false;
  }
  auto *bufferSvc = m_services->get<BufferService>();
  if (!bufferSvc) {
    return false;
  }
  const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid() || buf.isEncrypted()) {
    return false;
  }
  const auto *fileTypeSvc = m_services->get<FileTypeCoreService>();
  const auto fmt =
      FileOutlineExtractor::detectFormat(buf.resolvedPath(), fileTypeSvc, buf.editorType());
  return fmt != FileOutlineExtractor::Format::Unsupported;
}

bool LocationInputSearchController::tryResolveDirectHeadingTarget(const QString &p_text,
                                                                  QString *p_outAbsPath,
                                                                  QString *p_outFilter,
                                                                  QString *p_outNotebookId) const {
  if (p_outAbsPath) {
    p_outAbsPath->clear();
  }
  if (p_outFilter) {
    p_outFilter->clear();
  }
  if (p_outNotebookId) {
    p_outNotebookId->clear();
  }
  if (!p_text.contains(QLatin1Char('#'))) {
    return false;
  }
  // Never split remote URLs (http://, https://, mailto:, etc.).
  const QUrl probe = QUrl::fromUserInput(p_text);
  if (!probe.scheme().isEmpty() && !probe.isLocalFile()) {
    return false;
  }

  QString filePath;
  QString fragment;
  if (!LocationInputSearchHelper::splitLocalPathAndFragment(p_text, m_selectedFilePath, QString(),
                                                            &filePath, &fragment)) {
    return false;
  }

  if (p_outAbsPath) {
    *p_outAbsPath = filePath;
  }
  if (p_outFilter) {
    *p_outFilter = fragment.trimmed();
  }
  if (p_outNotebookId && m_services) {
    if (auto *nbSvc = m_services->get<NotebookCoreService>()) {
      const QJsonObject resolved = nbSvc->resolvePathToNotebook(filePath);
      *p_outNotebookId = resolved.value(QString::fromLatin1(vxcore::kJsonKeyNotebookId)).toString();
    }
  }
  return true;
}

bool LocationInputSearchController::tryResolveAttachmentHeadingTarget(
    const QString &p_keyword, QString *p_outAbsPath, QString *p_outFilter,
    QString *p_outNotebookId) const {
  if (!p_keyword.contains(QLatin1Char('#')) || !m_services || m_currentBufferId.isEmpty()) {
    return false;
  }
  auto *bufferSvc = m_services->get<BufferService>();
  auto *nbSvc = m_services->get<NotebookCoreService>();
  if (!bufferSvc || !nbSvc) {
    return false;
  }
  const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
  if (!buf.isValid() || !buf.isAttachmentSupported()) {
    return false;
  }

  const QJsonArray attArray = buf.listAttachments();
  QStringList attachments;
  attachments.reserve(attArray.size());
  for (const QJsonValue &val : attArray) {
    const QString name = val.toString();
    if (!name.isEmpty()) {
      attachments.append(name);
    }
  }

  // Prefer an exact literal attachment name before attempting fragment splitting.
  for (const QString &att : attachments) {
    if (att.compare(p_keyword, Qt::CaseInsensitive) == 0) {
      return false;
    }
  }

  // Longest matching existing attachment name followed by '#'.
  QString bestAtt;
  for (const QString &att : attachments) {
    if (p_keyword.size() > att.size() && p_keyword.startsWith(att, Qt::CaseInsensitive) &&
        p_keyword.at(att.size()) == QLatin1Char('#')) {
      if (att.size() > bestAtt.size()) {
        bestAtt = att;
      }
    }
  }
  if (bestAtt.isEmpty()) {
    return false;
  }

  const auto nodeId = buf.nodeId();
  const QString folder = nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath);
  if (folder.isEmpty()) {
    return false;
  }
  const QString absPath = QDir(folder).filePath(bestAtt);
  if (!QFileInfo(absPath).isFile()) {
    return false;
  }
  if (p_outAbsPath) {
    *p_outAbsPath = absPath;
  }
  if (p_outFilter) {
    *p_outFilter = p_keyword.mid(bestAtt.size() + 1).trimmed();
  }
  if (p_outNotebookId) {
    *p_outNotebookId = nodeId.notebookId;
  }
  return true;
}

bool LocationInputSearchController::tryResolveNodeHeadingTarget(const QString &p_notebookId,
                                                                const QString &p_keyword,
                                                                QString *p_outAbsPath,
                                                                QString *p_outFilter) const {
  if (!p_keyword.contains(QLatin1Char('#')) || !m_services || p_notebookId.isEmpty()) {
    return false;
  }
  auto *nbSvc = m_services->get<NotebookCoreService>();
  if (!nbSvc) {
    return false;
  }

  // Prefer an exact literal file in the notebook before attempting fragment splitting.
  const QString fullNormalized = LocationInputSearchHelper::normalizeAndValidateNotePath(p_keyword);
  if (!fullNormalized.isEmpty() && !nbSvc->getFileInfo(p_notebookId, fullNormalized).isEmpty()) {
    return false;
  }

  int hashPos = p_keyword.lastIndexOf(QLatin1Char('#'));
  while (hashPos > 0) {
    const QString candidateRel =
        LocationInputSearchHelper::normalizeAndValidateNotePath(p_keyword.left(hashPos));
    if (!candidateRel.isEmpty() && !nbSvc->getFileInfo(p_notebookId, candidateRel).isEmpty()) {
      const QString absPath = nbSvc->buildAbsolutePath(p_notebookId, candidateRel);
      if (!absPath.isEmpty() && QFileInfo(absPath).isFile()) {
        if (p_outAbsPath) {
          *p_outAbsPath = absPath;
        }
        if (p_outFilter) {
          *p_outFilter = p_keyword.mid(hashPos + 1).trimmed();
        }
        return true;
      }
    }
    hashPos = p_keyword.lastIndexOf(QLatin1Char('#'), hashPos - 1);
  }
  return false;
}

LocationInputSearchController::HeadingSource LocationInputSearchController::resolveHeadingSource(
    const QString &p_targetText, bool p_isCurrentBuffer, const QString &p_explicitAbsPath,
    const QString &p_explicitNotebookId) const {
  HeadingSource src;
  src.isCurrentBuffer = p_isCurrentBuffer;

  auto *bufferSvc = m_services ? m_services->get<BufferService>() : nullptr;
  auto *fileTypeSvc = m_services ? m_services->get<FileTypeCoreService>() : nullptr;

  const auto populateFromOpenBuffer = [&](const Buffer2 &p_buf, const QString &p_displayPath,
                                          const QString &p_nbId) -> HeadingSource {
    HeadingSource out;
    out.isCurrentBuffer = p_isCurrentBuffer;
    out.displayTargetPath = p_displayPath;
    out.targetNotebookId = p_nbId;
    if (!p_buf.isValid()) {
      out.errorMessage = tr("Headings are not available for the current note");
      return out;
    }
    if (p_buf.isEncrypted()) {
      out.errorMessage = tr("Headings are not available for protected notes");
      return out;
    }
    const QString resolvedPath = p_buf.resolvedPath();
    out.format = FileOutlineExtractor::detectFormat(resolvedPath, fileTypeSvc, p_buf.editorType());
    if (out.format == FileOutlineExtractor::Format::Unsupported) {
      out.errorMessage = tr("Headings are not supported for this file type");
      return out;
    }
    if (m_hasCurrentBufferOutlineOverride && !m_currentBufferId.isEmpty() &&
        p_buf.id() == m_currentBufferId) {
      out.hasPrecomputedItems = true;
      out.precomputedItems = m_currentBufferOutlineOverride;
      out.valid = true;
      return out;
    }

    // Capture authoritative editor content when an active writer exists; never fall back to
    // stale core bytes on capture failure.
    QString capturedText;
    bool hasWriter = false;
    const bool captured =
        bufferSvc->captureActiveWriterContent(p_buf.id(), &capturedText, &hasWriter);
    if (hasWriter && !captured) {
      out.errorMessage = tr("Unable to read current note content");
      return out;
    }
    if (hasWriter) {
      out.hasInMemoryBytes = true;
      out.utf8Bytes = capturedText.toUtf8();
      const QByteArray digest =
          QCryptographicHash::hash(out.utf8Bytes, QCryptographicHash::Sha256).toHex();
      out.cacheKey = QStringLiteral("writer:%1:%2:%3")
                         .arg(p_buf.id())
                         .arg(static_cast<int>(out.format))
                         .arg(QString::fromLatin1(digest));
    } else {
      VxCoreError err = VXCORE_OK;
      const QByteArray raw = p_buf.getContentRaw(&err);
      if (err != VXCORE_OK) {
        out.errorMessage = tr("Unable to read note content");
        return out;
      }
      const QString decoded = bufferSvc->decodeContent(p_buf.id(), raw);
      out.hasInMemoryBytes = true;
      out.utf8Bytes = decoded.toUtf8();
      out.cacheKey = QStringLiteral("core:%1:%2:%3:%4")
                         .arg(p_buf.id())
                         .arg(static_cast<int>(out.format))
                         .arg(p_buf.getRevision())
                         .arg(bufferSvc->bufferEncoding(p_buf.id()));
    }
    if (out.utf8Bytes.size() > FileOutlineExtractor::kMaxFileSizeBytes) {
      out.errorMessage = tr("File is too large to extract headings");
      return out;
    }

    out.filePath = resolvedPath;
    if (out.format == FileOutlineExtractor::Format::Typst) {
      if (p_buf.isMemoryBacked()) {
        const QString base = p_buf.getResourceBasePath();
        out.typstMemoryOnly = base.isEmpty();
        if (!base.isEmpty()) {
          out.typstProjectRoot = canonicalOrNormalizedPath(base);
        }
        const QString name = p_buf.displayName();
        out.typstMainFile = (!name.isEmpty() && !name.contains(QLatin1Char('/')) &&
                             !name.contains(QLatin1Char('\\')))
                                ? name
                                : QStringLiteral("main.typ");
      } else if (!resolvedPath.isEmpty()) {
        const QFileInfo fi(resolvedPath);
        out.typstMemoryOnly = false;
        out.typstProjectRoot = canonicalOrNormalizedPath(fi.dir().absolutePath());
        out.typstMainFile = fi.fileName();
      } else {
        out.typstMemoryOnly = true;
        out.typstMainFile = QStringLiteral("main.typ");
      }
      out.cacheKey += QStringLiteral("|typst:%1:%2:%3")
                          .arg(out.typstMemoryOnly ? 1 : 0)
                          .arg(out.typstProjectRoot, out.typstMainFile);
    }
    out.valid = true;
    return out;
  };

  if (p_isCurrentBuffer) {
    if (!bufferSvc || m_currentBufferId.isEmpty()) {
      src.errorMessage = tr("Headings are not available for the current note");
      return src;
    }
    const Buffer2 buf = bufferSvc->getBufferHandle(m_currentBufferId);
    return populateFromOpenBuffer(buf, QString(), QString());
  }

  // File or attachment target.
  if (hasPendingCreation()) {
    src.errorMessage = tr("Create the file first to search its headings");
    return src;
  }

  QString absPath = p_explicitAbsPath;
  QString targetNbId = p_explicitNotebookId;
  if (absPath.isEmpty() && !m_pinnedTargetText.isEmpty() && p_targetText == m_pinnedTargetText) {
    absPath = m_pinnedTargetAbsPath;
    targetNbId = m_pinnedTargetNotebookId;
  }
  if (absPath.isEmpty()) {
    absPath = p_targetText;
  }

  const QFileInfo fi(absPath);
  if (absPath.isEmpty() || !fi.exists() || !fi.isFile()) {
    src.errorMessage = tr("File does not exist");
    return src;
  }

  const QString canonicalTarget = canonicalOrNormalizedPath(absPath);

  // Fast path: if this file is already open in BufferService, read its authoritative content.
  if (bufferSvc) {
    const QJsonArray openBuffers = bufferSvc->listBuffers();
    for (const QJsonValue &val : openBuffers) {
      const QString openId =
          val.toObject().value(QString::fromLatin1(vxcore::kJsonKeyId)).toString();
      if (openId.isEmpty()) {
        continue;
      }
      const Buffer2 openBuf = bufferSvc->getBufferHandle(openId);
      if (!openBuf.isValid() || openBuf.isMemoryBacked()) {
        continue;
      }
      const QString openPath = openBuf.resolvedPath();
      if (!openPath.isEmpty() && canonicalOrNormalizedPath(openPath) == canonicalTarget) {
        return populateFromOpenBuffer(openBuf, absPath, targetNbId);
      }
    }
  }

  src.displayTargetPath = absPath;
  src.targetNotebookId = targetNbId;
  src.filePath = absPath;
  src.format = FileOutlineExtractor::detectFormat(absPath, fileTypeSvc);
  if (src.format == FileOutlineExtractor::Format::Unsupported) {
    src.errorMessage = tr("Headings are not supported for this file type");
    return src;
  }
  if (fi.size() > FileOutlineExtractor::kMaxFileSizeBytes) {
    src.errorMessage = tr("File is too large to extract headings");
    return src;
  }

  src.cacheKey = QStringLiteral("file:%1:%2:%3")
                     .arg(canonicalTarget)
                     .arg(static_cast<int>(src.format))
                     .arg(fileStamp(absPath));
  if (src.format == FileOutlineExtractor::Format::Typst) {
    src.typstMemoryOnly = false;
    src.typstProjectRoot = canonicalOrNormalizedPath(fi.dir().absolutePath());
    src.typstMainFile = fi.fileName();
    src.cacheKey += QStringLiteral("|typst:0:%1:%2").arg(src.typstProjectRoot, src.typstMainFile);
  }
  src.valid = true;
  return src;
}

bool LocationInputSearchController::isCacheEntryFresh(const CachedOutline &p_entry) const {
  for (const auto &dep : p_entry.dependencyStamps) {
    if (fileStamp(dep.first) != dep.second) {
      return false;
    }
  }
  return true;
}

void LocationInputSearchController::handleHeadingSearch(const QString &p_targetText,
                                                        bool p_isCurrentBuffer,
                                                        const QString &p_filter,
                                                        const QString &p_explicitAbsPath,
                                                        const QString &p_explicitNotebookId) {
  // Stop any non-heading node search timer/token without disturbing an in-flight heading job
  // if it matches the same source key.
  if (m_searchTimer) {
    m_searchTimer->stop();
  }
  if (m_activeSearchToken != 0) {
    const int token = m_activeSearchToken;
    m_activeSearchToken = 0;
    if (m_services) {
      if (auto *searchSvc = m_services->get<SearchService>()) {
        searchSvc->cancel(token);
      }
    }
  }

  HeadingSource source = resolveHeadingSource(p_targetText, p_isCurrentBuffer, p_explicitAbsPath,
                                              p_explicitNotebookId);
  if (!source.valid) {
    cancelHeadingDelivery();
    ++m_searchRequestId;
    emit candidatesReady(buildMessageCandidates(
        source.errorMessage.isEmpty() ? tr("Headings are not available") : source.errorMessage));
    return;
  }

  m_activeHeadingFilter = p_filter;
  m_activeHeadingTargetPath = source.displayTargetPath;
  m_activeHeadingTargetNotebookId = source.targetNotebookId;
  m_activeHeadingIsCurrentBuffer = source.isCurrentBuffer;

  if (source.hasPrecomputedItems) {
    cancelHeadingDelivery();
    ++m_searchRequestId;
    emit candidatesReady(buildHeadingCandidates(source.precomputedItems, p_filter));
    return;
  }

  // 1. Cache hit (checking Typst dependency freshness).
  auto cacheIt = m_outlineCache.find(source.cacheKey);
  if (cacheIt != m_outlineCache.end()) {
    if (isCacheEntryFresh(cacheIt.value())) {
      cancelHeadingDelivery();
      ++m_searchRequestId;
      emit candidatesReady(buildHeadingCandidates(cacheIt.value().items, p_filter));
      return;
    }
    m_outlineCache.erase(cacheIt);
    m_outlineCacheOrder.removeAll(source.cacheKey);
  }

  // 2. Coalesce with already in-flight extraction for the exact same source.
  if (m_headingJobRunning && m_headingQueryActive && m_activeHeadingCacheKey == source.cacheKey) {
    return;
  }

  // 3. New target: retire stale popup rows immediately so old headings cannot be confirmed
  // while extraction is in flight, then schedule/queue under single-slot bound.
  emit dismissRequested();
  ++m_searchRequestId;
  const quint64 requestId = m_searchRequestId;
  m_headingQueryActive = true;
  m_activeHeadingRequestId = requestId;
  m_activeHeadingCacheKey = source.cacheKey;

  HeadingJob job;
  job.requestId = requestId;
  job.source = std::move(source);
  startOrQueueHeadingJob(std::move(job));

  if (m_headingQueryActive && m_headingJobRunning && m_headingLoadingTimer &&
      !m_headingLoadingTimer->isActive()) {
    m_headingLoadingTimer->start();
  }
}

void LocationInputSearchController::startOrQueueHeadingJob(HeadingJob p_job) {
  if (m_headingJobRunning) {
    // Physically busy: replace any pending job so at most one job executes at a time.
    m_pendingHeadingJob = std::make_unique<HeadingJob>(std::move(p_job));
    return;
  }
  startHeadingJob(std::move(p_job));
}

void LocationInputSearchController::startHeadingJob(HeadingJob p_job) {
  m_headingJobRunning = true;

  const quint64 requestId = p_job.requestId;
  const QString cacheKey = p_job.source.cacheKey;

  if (p_job.source.format == FileOutlineExtractor::Format::Typst) {
    auto *runtime = m_services ? m_services->get<vte::TypstRuntime>() : nullptr;
    if (!runtime || !runtime->isAvailable()) {
      onHeadingJobFinished(requestId, cacheKey, {}, {}, tr("Typst runtime is unavailable"));
      return;
    }

    QString sourceText;
    if (p_job.source.hasInMemoryBytes) {
      sourceText = QString::fromUtf8(p_job.source.utf8Bytes);
    } else {
      QFile file(p_job.source.filePath);
      if (!file.open(QIODevice::ReadOnly)) {
        onHeadingJobFinished(requestId, cacheKey, {}, {}, tr("Failed to read Typst file"));
        return;
      }
      const QByteArray bytes = file.read(FileOutlineExtractor::kMaxFileSizeBytes + 1);
      if (bytes.size() > FileOutlineExtractor::kMaxFileSizeBytes) {
        onHeadingJobFinished(requestId, cacheKey, {}, {},
                             tr("File is too large to extract headings"));
        return;
      }
      sourceText = QString::fromUtf8(bytes);
    }

    vte::TypstEditorConfig config;
    config.m_runtime = runtime;
    config.m_memoryOnly = p_job.source.typstMemoryOnly;
    config.m_projectRoot = p_job.source.typstProjectRoot;
    config.m_mainFile = p_job.source.typstMainFile;
    config.m_allowDownloads = false;
    config.m_debounceMs = 0;

    m_typstCompiler = std::make_unique<vte::TypstCompiler>(config);
    const QPointer<LocationInputSearchController> guard(this);
    const QString projectRoot = p_job.source.typstProjectRoot;
    const bool memoryOnly = p_job.source.typstMemoryOnly;
    connect(
        m_typstCompiler.get(), &vte::TypstCompiler::finished, this,
        [guard, requestId, cacheKey, projectRoot,
         memoryOnly](const vte::TypstCompiler::Result &p_result) {
          if (!guard) {
            return;
          }
          guard->m_typstCompiler.reset();
          if (!p_result.isSuccess()) {
            guard->onHeadingJobFinished(requestId, cacheKey, {}, {}, p_result.m_error);
            return;
          }
          QVector<FileOutlineItem> items;
          items.reserve(p_result.m_headings.size());
          HeadingSlugger slugger;
          for (const auto &heading : p_result.m_headings) {
            const QString anchor = slugger.slug(heading.m_title);
            if (anchor.isEmpty()) {
              continue;
            }
            FileOutlineItem item;
            item.title = heading.m_title;
            item.anchor = anchor;
            item.level = qMax(1, heading.m_level);
            items.append(std::move(item));
          }
          QVector<QPair<QString, QString>> depStamps;
          if (!memoryOnly && !projectRoot.isEmpty()) {
            const QDir rootDir(projectRoot);
            depStamps.reserve(p_result.m_dependencies.size());
            for (const QString &dep : p_result.m_dependencies) {
              if (dep.isEmpty()) {
                continue;
              }
              const QString depAbs = QDir::isAbsolutePath(dep) ? dep : rootDir.filePath(dep);
              depStamps.append(qMakePair(depAbs, fileStamp(depAbs)));
            }
          }
          guard->onHeadingJobFinished(requestId, cacheKey, std::move(items), std::move(depStamps),
                                      QString());
        },
        Qt::SingleShotConnection);

    if (!m_typstCompiler->compileHeadings(sourceText)) {
      m_typstCompiler.reset();
      onHeadingJobFinished(requestId, cacheKey, {}, {},
                           tr("Failed to start Typst outline compile"));
    }
    return;
  }

  // Markdown / MindMap / AsciiDoc / RichText: immutable worker inputs + QFutureWatcher.
  const auto format = p_job.source.format;
  const QString filePath = p_job.source.filePath;
  const QByteArray utf8Bytes = p_job.source.utf8Bytes;
  const bool hasBytes = p_job.source.hasInMemoryBytes;
  const SyncOutlineWorkerFn worker = m_syncOutlineWorker;

  auto *watcher = new QFutureWatcher<SyncOutlineJobResult>();
  const QPointer<LocationInputSearchController> guard(this);
  connect(
      watcher, &QFutureWatcher<SyncOutlineJobResult>::finished, watcher,
      [watcher, guard, requestId, cacheKey]() {
        auto output = watcher->future().takeResult();
        watcher->deleteLater();
        if (guard) {
          guard->onHeadingJobFinished(requestId, cacheKey, std::move(output.items), {},
                                      output.error);
        }
      },
      Qt::SingleShotConnection);

  watcher->setFuture(QtConcurrent::run([format, filePath, utf8Bytes, hasBytes, worker]() {
    SyncOutlineJobResult res;
    if (worker) {
      res.items = worker(format, filePath, utf8Bytes, hasBytes, &res.error);
    } else if (hasBytes) {
      res.items = FileOutlineExtractor::extractFromBytes(format, utf8Bytes, &res.error);
    } else {
      res.items = FileOutlineExtractor::extractFromFile(filePath, format, &res.error);
    }
    return res;
  }));
}

void LocationInputSearchController::onHeadingJobFinished(
    quint64 p_requestId, const QString &p_cacheKey, QVector<FileOutlineItem> p_items,
    QVector<QPair<QString, QString>> p_depStamps, const QString &p_error) {
  m_headingJobRunning = false;

  if (p_error.isEmpty() && !p_cacheKey.isEmpty()) {
    if (!m_outlineCache.contains(p_cacheKey)) {
      while (m_outlineCacheOrder.size() >= kMaxCachedOutlines) {
        const QString oldest = m_outlineCacheOrder.takeFirst();
        m_outlineCache.remove(oldest);
      }
      m_outlineCacheOrder.append(p_cacheKey);
    }
    CachedOutline entry;
    entry.items = p_items;
    entry.dependencyStamps = std::move(p_depStamps);
    m_outlineCache.insert(p_cacheKey, std::move(entry));
  }

  const bool stillCurrent = m_headingQueryActive && p_requestId == m_activeHeadingRequestId &&
                            p_requestId == m_searchRequestId &&
                            p_cacheKey == m_activeHeadingCacheKey;

  if (stillCurrent) {
    if (m_headingLoadingTimer) {
      m_headingLoadingTimer->stop();
    }
    m_headingQueryActive = false;
    if (!p_error.isEmpty()) {
      emit candidatesReady(buildMessageCandidates(p_error));
    } else {
      emit candidatesReady(buildHeadingCandidates(p_items, m_activeHeadingFilter));
    }
  }

  drainPendingHeadingJob();
}

void LocationInputSearchController::drainPendingHeadingJob() {
  if (m_headingJobRunning || !m_pendingHeadingJob) {
    return;
  }
  auto nextJob = std::move(m_pendingHeadingJob);
  // Drop obsolete queued job if delivery was already cancelled or superseded.
  if (!m_headingQueryActive || nextJob->requestId != m_activeHeadingRequestId ||
      nextJob->requestId != m_searchRequestId) {
    return;
  }
  startHeadingJob(std::move(*nextJob));
}

QVector<LocationSearchCandidate>
LocationInputSearchController::buildHeadingCandidates(const QVector<FileOutlineItem> &p_items,
                                                      const QString &p_filter) const {
  if (p_items.isEmpty()) {
    return buildMessageCandidates(tr("No headings found"));
  }

  const auto filtered = LocationInputSearchHelper::filterHeadings(p_items, p_filter);
  if (filtered.isEmpty()) {
    return buildMessageCandidates(tr("No matching headings found"));
  }

  constexpr int kMaxVisualIndentLevels = 12;
  QVector<LocationSearchCandidate> result;
  result.reserve(filtered.size());
  for (const auto &item : filtered) {
    LocationSearchCandidate c;
    c.kind = LocationSearchCandidate::Kind::Heading;
    const int clampedLevel = qBound(1, item.level, kMaxVisualIndentLevels);
    const QString indent((clampedLevel - 1) * 2, QLatin1Char(' '));
    c.displayText = QStringLiteral("%1H%2  %3").arg(indent).arg(item.level).arg(item.title);
    c.toolTip = QStringLiteral("#%1").arg(item.anchor);
    c.notebookId = m_activeHeadingTargetNotebookId;
    c.headingTitle = item.title;
    c.headingAnchor = item.anchor;
    c.headingTargetPath = m_activeHeadingTargetPath;
    c.headingIsCurrentBuffer = m_activeHeadingIsCurrentBuffer;
    c.headingLevel = item.level;
    result.append(std::move(c));
  }
  return result;
}
