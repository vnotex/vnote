#ifndef LOCATIONINPUTSEARCHCONTROLLER_H
#define LOCATIONINPUTSEARCHCONTROLLER_H

#include <QMetaObject>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

class QTimer;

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
    CreateNote
  };

  Kind kind = Kind::Message;
  QString displayText;
  QString toolTip;
  QString notebookId;
  QString notebookName;
  QString relativePath;
  QString attachmentName;

  bool isSelectable() const {
    return kind == Kind::Notebook || kind == Kind::File || kind == Kind::Folder ||
           kind == Kind::Attachment || kind == Kind::CreateAttachment || kind == Kind::CreateNote;
  }
};

struct LocationCreatedResource {
  enum class Kind { Attachment, Note };

  Kind kind = Kind::Attachment;
  QString notebookId;
  QString relativePath;
  QString absolutePath;
  QString createdTopFolder;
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

  void requestCandidates(const QString &p_text, bool p_immediate);

  void cancelPendingSearch();

  bool isSearchPending() const;

  LocationConfirmResult confirmCandidate(const LocationSearchCandidate &p_candidate);

  LocationConfirmResult completeCandidate(const LocationSearchCandidate &p_candidate);

  void clearSelectionProvenance();

  QString selectedCandidateNotebookId() const;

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

  void executeNodeSearch(const QString &p_notebookId, const QString &p_keyword,
                         quint64 p_requestId);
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
  QString m_pinnedNotebookId;
  QString m_pinnedNotebookName;
  QString m_activeQueryNotebookName;
  QString m_activeQueryNotebookPrefix;
  QString m_pendingSearchNotebookId;
  QString m_pendingSearchKeyword;
  PendingCreation m_pendingCreation;
  std::function<void(const LocationCreatedResource &)> m_resourceCreatedCallback;

  QTimer *m_searchTimer = nullptr;
  QMetaObject::Connection m_searchFinishedConn;
  QMetaObject::Connection m_searchFailedConn;
  QMetaObject::Connection m_searchCancelledConn;
  int m_activeSearchToken = 0;
  quint64 m_searchRequestId = 0;
};

} // namespace vnotex

#endif // LOCATIONINPUTSEARCHCONTROLLER_H
