#ifndef LOCATIONINPUTSEARCHCONTROLLER_H
#define LOCATIONINPUTSEARCHCONTROLLER_H

#include <QHash>
#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <memory>

#include <core/nodeidentifier.h>
#include <utils/fileoutlineextractor.h>

class QTimer;

namespace vte {
class TypstCompiler;
}
namespace vnotex {
class Buffer2;
class Error;
class ServiceLocator;
struct SearchResult;

struct LocationSearchCandidate {
  enum class Kind {
    Usage,
    Message,
    Notebook,
    File,
    Folder,
    Attachment,
    CreateAttachment,
    CreateNote,
    Heading
  };

  Kind kind = Kind::Message;
  QString displayText;
  QString toolTip;
  QString notebookId;
  QString notebookName;
  QString relativePath;
  QString attachmentName;
  QString headingTitle;
  QString headingAnchor;
  QString headingTargetPath;
  bool headingIsCurrentBuffer = false;
  int headingLevel = 1;

  bool isSelectable() const {
    return kind == Kind::Notebook || kind == Kind::File || kind == Kind::Folder ||
           kind == Kind::Attachment || kind == Kind::CreateAttachment || kind == Kind::CreateNote ||
           kind == Kind::Heading;
  }
};

struct LocationCreatedResource {
  enum class Kind { Attachment, Note };

  Kind kind = Kind::Attachment;
  QString notebookId;
  QString relativePath;
  QString absolutePath;
  QString createdTopFolder;

  NodeIdentifier openTarget() const {
    if (absolutePath.isEmpty()) {
      return {};
    }
    // An attachment's relativePath is only its leaf name, not a notebook node path.
    return kind == Kind::Attachment ? NodeIdentifier{QString(), absolutePath}
                                    : NodeIdentifier{notebookId, relativePath};
  }
};

struct LocationConfirmResult {
  bool accepted = false;
  QString updatedInputText;
  bool moveCursorToEnd = false;
  bool refreshImmediately = false;
};

class LocationInputSearchController : public QObject {
  Q_OBJECT
public:
  explicit LocationInputSearchController(QObject *p_parent = nullptr);
  ~LocationInputSearchController() override;

  void setContext(ServiceLocator *p_services, const QString &p_currentNotebookId,
                  const QString &p_currentBufferId = QString());

  bool hasContext() const;

  void setBrowsePermissions(bool p_allowFiles, bool p_allowFolders);

  void setResourceCreatedCallback(
      std::function<void(const LocationCreatedResource &p_resource)> p_callback);
  void setCurrentBufferOutlineOverride(const QVector<FileOutlineItem> &p_items);

  void requestCandidates(const QString &p_text, bool p_immediate);

  void cancelPendingSearch();

  bool isSearchPending() const;

  LocationConfirmResult confirmCandidate(const LocationSearchCandidate &p_candidate);

  LocationConfirmResult completeCandidate(const LocationSearchCandidate &p_candidate);

  void clearSelectionProvenance();

  // Keep provenance when the user extends a confirmed/completed file with '#<filter>'.
  void onInputTextEdited(const QString &p_text);

  QString selectedCandidateNotebookId() const;

  QString selectedFilePath() const;

  QString selectedHeadingAnchor() const;

  QString selectedHeadingTitle() const;
  // Resolve the heading title in the current buffer matching @p_decodedAnchor (empty if none).
  // Uses the live outline override when installed, else extracts from the current buffer for
  // synchronous formats (Markdown, MindMap, AsciiDoc, RichText).
  QString resolveCurrentBufferHeadingTitle(const QString &p_decodedAnchor) const;

  // Test seam: override synchronous Markdown/MindMap extraction worker (default uses
  // FileOutlineExtractor).
  using SyncOutlineWorkerFn = std::function<QVector<FileOutlineItem>(
      FileOutlineExtractor::Format, const QString & /*p_filePath*/, const QByteArray & /*p_bytes*/,
      bool /*p_hasBytes*/, QString * /*p_error*/)>;
  void setSyncOutlineWorkerForTesting(SyncOutlineWorkerFn p_worker);

  bool hasPendingCreation() const;

  QString pendingCreationLeafName() const;

  bool hasPendingAttachmentCreation() const;

  QString pendingAttachmentName() const;

  bool hasPendingNoteCreation() const;

  QString pendingNoteRelativePath() const;

  bool commitPendingCreation(QString *p_errorMsg = nullptr, QString *p_resolvedAbsPath = nullptr);

  static bool rollbackCreatedResource(ServiceLocator *p_services,
                                      const LocationCreatedResource &p_resource,
                                      const Buffer2 &p_bufferSnapshot);

  static bool rollbackCreatedResource(ServiceLocator *p_services,
                                      const LocationCreatedResource &p_resource);

signals:
  void candidatesReady(const QVector<vnotex::LocationSearchCandidate> &p_candidates);

  void dismissRequested();

private:
  struct PendingCreation {
    enum class Kind { None, Attachment, Note };

    Kind kind = Kind::None;
    QString notebookId;
    QString relativePath;
    QString attachmentName;

    void clear() {
      kind = Kind::None;
      notebookId.clear();
      relativePath.clear();
      attachmentName.clear();
    }
  };

  struct HeadingSource {
    bool valid = false;
    QString errorMessage;
    FileOutlineExtractor::Format format = FileOutlineExtractor::Format::Unsupported;
    bool isCurrentBuffer = false;
    QString displayTargetPath; // Absolute path of target file (empty for bare '#').
    QString targetNotebookId;
    QString cacheKey;
    bool hasInMemoryBytes = false;
    QByteArray utf8Bytes;
    QString filePath; // Disk path when !hasInMemoryBytes or for Typst project context.
    // Typst project context:
    bool typstMemoryOnly = false;
    bool hasPrecomputedItems = false;
    QVector<FileOutlineItem> precomputedItems;
    QString typstProjectRoot;
    QString typstMainFile;
  };

  struct CachedOutline {
    QVector<FileOutlineItem> items;
    // Typst dependency stamps: (canonicalPath -> "mtime:size") to invalidate on included-file
    // edits.
    QVector<QPair<QString, QString>> dependencyStamps;
  };

  struct HeadingJob {
    quint64 requestId = 0;
    HeadingSource source;
  };

  void executeNodeSearch(const QString &p_notebookId, const QString &p_keyword,
                         quint64 p_requestId);
  void handleHeadingSearch(const QString &p_targetText, bool p_isCurrentBuffer,
                           const QString &p_filter, const QString &p_explicitAbsPath = QString(),
                           const QString &p_explicitNotebookId = QString());
  HeadingSource resolveHeadingSource(const QString &p_targetText, bool p_isCurrentBuffer,
                                     const QString &p_explicitAbsPath,
                                     const QString &p_explicitNotebookId) const;
  bool isCacheEntryFresh(const CachedOutline &p_entry) const;
  void startOrQueueHeadingJob(HeadingJob p_job);
  void startHeadingJob(HeadingJob p_job);
  void onHeadingJobFinished(quint64 p_requestId, const QString &p_cacheKey,
                            QVector<FileOutlineItem> p_items,
                            QVector<QPair<QString, QString>> p_depStamps, const QString &p_error);
  void drainPendingHeadingJob();
  void cancelHeadingDelivery();
  QVector<LocationSearchCandidate> buildHeadingCandidates(const QVector<FileOutlineItem> &p_items,
                                                          const QString &p_filter) const;
  bool canSearchCurrentBufferHeadings() const;
  bool tryResolveDirectHeadingTarget(const QString &p_text, QString *p_outAbsPath,
                                     QString *p_outFilter, QString *p_outNotebookId) const;
  bool tryResolveAttachmentHeadingTarget(const QString &p_keyword, QString *p_outAbsPath,
                                         QString *p_outFilter, QString *p_outNotebookId) const;
  bool tryResolveNodeHeadingTarget(const QString &p_notebookId, const QString &p_keyword,
                                   QString *p_outAbsPath, QString *p_outFilter) const;

  QVector<LocationSearchCandidate> buildUsageCandidates() const;
  QVector<LocationSearchCandidate> buildNotebookCandidates(const QString &p_filter) const;
  QVector<LocationSearchCandidate> buildAttachmentCandidates(const QString &p_filter) const;
  QVector<LocationSearchCandidate> buildFileCandidates(const QString &p_notebookId,
                                                       const QString &p_keyword,
                                                       const SearchResult &p_result) const;
  QVector<LocationSearchCandidate>
  buildFolderChildrenCandidates(const QString &p_notebookId, const QString &p_folderPath,
                                const QString &p_nameFilter = QString(),
                                bool *p_outFailed = nullptr) const;
  static QVector<LocationSearchCandidate> buildMessageCandidates(const QString &p_message);

  bool canSearchAttachments(bool *p_canCreate = nullptr) const;
  bool canCreateNoteInNotebook(const QString &p_notebookId) const;
  bool commitPendingAttachment(QString *p_errorMsg, QString *p_resolvedAbsPath);
  bool commitPendingNote(QString *p_errorMsg, QString *p_resolvedAbsPath);

  void handleSearchFinished(int p_token, const SearchResult &p_result);
  void handleSearchFailed(int p_token, const Error &p_error);
  void handleSearchCancelled(int p_token);
  ServiceLocator *m_services = nullptr;
  QString m_currentNotebookId;
  QString m_currentBufferId;
  bool m_allowFiles = true;
  bool m_allowFolders = true;

  QString m_selectedCandidateNotebookId;
  QString m_selectedFilePath;
  QString m_selectedHeadingAnchor;
  QString m_selectedHeadingTitle;
  // Provenance for Tab-completed or Enter-confirmed file/attachment targets so appending '#'
  // unambiguously enters heading search even when filenames themselves contain '#'.
  QString m_pinnedTargetText;
  QString m_pinnedTargetAbsPath;
  QString m_pinnedTargetNotebookId;
  QString m_pinnedNotebookId;
  QString m_pinnedNotebookName;
  QString m_activeQueryNotebookName;
  QString m_activeQueryNotebookPrefix;
  QString m_pendingSearchNotebookId;
  QString m_pendingSearchKeyword;
  PendingCreation m_pendingCreation;
  std::function<void(const LocationCreatedResource &)> m_resourceCreatedCallback;

  QTimer *m_searchTimer = nullptr;
  QTimer *m_headingLoadingTimer = nullptr;
  QMetaObject::Connection m_searchFinishedConn;
  QMetaObject::Connection m_searchFailedConn;
  QMetaObject::Connection m_searchCancelledConn;
  int m_activeSearchToken = 0;
  quint64 m_searchRequestId = 0;

  // Heading search state: at most one physically active job + one replaceable pending job.
  bool m_headingQueryActive = false;
  bool m_headingJobRunning = false;
  quint64 m_activeHeadingRequestId = 0;
  QString m_activeHeadingCacheKey;
  QString m_activeHeadingFilter;
  QString m_activeHeadingTargetPath;
  QString m_activeHeadingTargetNotebookId;
  bool m_activeHeadingIsCurrentBuffer = false;
  std::unique_ptr<HeadingJob> m_pendingHeadingJob;
  std::unique_ptr<vte::TypstCompiler> m_typstCompiler;
  QHash<QString, CachedOutline> m_outlineCache;
  QStringList m_outlineCacheOrder;
  SyncOutlineWorkerFn m_syncOutlineWorker;
  bool m_hasCurrentBufferOutlineOverride = false;
  QVector<FileOutlineItem> m_currentBufferOutlineOverride;
};

} // namespace vnotex

#endif // LOCATIONINPUTSEARCHCONTROLLER_H
