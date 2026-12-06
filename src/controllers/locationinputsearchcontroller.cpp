#include "locationinputsearchcontroller.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QTemporaryDir>
#include <QTimer>

#include <memory>

#include <core/error.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/searchresulttypes.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/hookmanager.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/notebookiogate.h>
#include <core/services/searchservice.h>
#include <utils/pathutils.h>
#include <vxcore/notebook_json_keys.h>
#include <widgets/locationinputsearchhelper.h>

using namespace vnotex;

namespace {

constexpr int kSearchDebounceMs = 150;
constexpr int kMaxSearchResults = 50;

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
}

LocationInputSearchController::~LocationInputSearchController() {
  cancelPendingSearch();
  disconnect(m_searchFinishedConn);
  disconnect(m_searchFailedConn);
  disconnect(m_searchCancelledConn);
}

void LocationInputSearchController::setContext(ServiceLocator *p_services,
                                               const QString &p_currentNotebookId,
                                               const QString &p_currentBufferId) {
  cancelPendingSearch();
  disconnect(m_searchFinishedConn);
  disconnect(m_searchFailedConn);
  disconnect(m_searchCancelledConn);

  m_selectedCandidateNotebookId.clear();
  m_pendingCreation.clear();
  m_pinnedNotebookId.clear();
  m_pinnedNotebookName.clear();
  m_activeQueryNotebookName.clear();
  m_activeQueryNotebookPrefix.clear();

  m_services = p_services;
  m_currentNotebookId = p_currentNotebookId;
  m_currentBufferId = p_currentBufferId;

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

void LocationInputSearchController::cancelPendingSearch() {
  if (m_searchTimer) {
    m_searchTimer->stop();
  }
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
  return (m_searchTimer && m_searchTimer->isActive()) || m_activeSearchToken != 0;
}

void LocationInputSearchController::clearSelectionProvenance() {
  m_selectedCandidateNotebookId.clear();
  m_pendingCreation.clear();
}

QString LocationInputSearchController::selectedCandidateNotebookId() const {
  return m_selectedCandidateNotebookId;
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

  const auto parsed =
      LocationInputSearchHelper::parse(p_text, notebooks, m_pinnedNotebookId, m_pinnedNotebookName);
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

  if (parsed.mode == LocationInputParsedQuery::Mode::PassThrough) {
    cancelPendingSearch();
    emit dismissRequested();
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

  if (parsed.mode == LocationInputParsedQuery::Mode::AttachmentSearch) {
    emit candidatesReady(buildAttachmentCandidates(parsed.keyword));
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
  const bool canCreateNote = canCreateNoteInNotebook(m_currentNotebookId);
  hints << (canCreateNote ? tr("<keyword>: Search or create a note in current notebook")
                          : tr("<keyword>: Search files and folders in current notebook"))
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

  if (p_candidate.kind == LocationSearchCandidate::Kind::Notebook) {
    m_pinnedNotebookId = p_candidate.notebookId;
    m_pinnedNotebookName = p_candidate.notebookName;
    m_selectedCandidateNotebookId.clear();
    m_pendingCreation.clear();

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
    if (p_candidate.kind == LocationSearchCandidate::Kind::CreateNote) {
      m_pendingCreation.kind = PendingCreation::Kind::Note;
      m_pendingCreation.notebookId = p_candidate.notebookId;
      m_pendingCreation.relativePath = p_candidate.relativePath;
      m_pendingCreation.attachmentName.clear();
    } else {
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
    if (p_candidate.kind == LocationSearchCandidate::Kind::CreateAttachment) {
      m_pendingCreation.kind = PendingCreation::Kind::Attachment;
      m_pendingCreation.notebookId = resolvedNbId;
      m_pendingCreation.relativePath.clear();
      m_pendingCreation.attachmentName = p_candidate.attachmentName;
    } else {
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

  if (p_candidate.kind == LocationSearchCandidate::Kind::Notebook) {
    return confirmCandidate(p_candidate);
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Attachment ||
      p_candidate.kind == LocationSearchCandidate::Kind::CreateAttachment) {
    cancelPendingSearch();
    m_pinnedNotebookId.clear();
    m_pinnedNotebookName.clear();
    m_selectedCandidateNotebookId.clear();
    m_pendingCreation.clear();

    result.accepted = true;
    result.updatedInputText = QLatin1Char('!') + p_candidate.attachmentName;
    result.moveCursorToEnd = true;
    result.refreshImmediately = true;
    return result;
  }

  if (p_candidate.kind == LocationSearchCandidate::Kind::Folder ||
      p_candidate.kind == LocationSearchCandidate::Kind::File ||
      p_candidate.kind == LocationSearchCandidate::Kind::CreateNote) {
    cancelPendingSearch();
    m_selectedCandidateNotebookId.clear();
    m_pendingCreation.clear();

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

    result.accepted = true;
    result.updatedInputText = prefix + pathPart;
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
