#ifndef NOTELINKSERVICE_H
#define NOTELINKSERVICE_H

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>

#include <core/nodeidentifier.h>

namespace vnotex {

class Buffer2;
class MarkdownLinkRewriter;
class ServiceLocator;

struct NoteLinkBinding {
  QString url;
  QString targetId;
};

struct NoteLinkHistory {
  int undoSteps = 0;
  int redoSteps = 0;
  quint64 editSerial = 0;
};

enum class NoteLinkStatus {
  Unique,
  Unavailable,
  Ambiguous,
  PendingMove,
  RecoveryError,
  Unsupported
};

struct NoteLinkLocation {
  NoteLinkStatus status = NoteLinkStatus::Unavailable;
  QString targetId;
  NodeIdentifier node;
  QString pendingTransferId;
  QString error;
};

struct NoteLinkOccurrence {
  QString url;
  int sourceStart = -1;
  int sourceEnd = -1;
  int destinationStart = -1;
  int destinationEnd = -1;
  int lineNumber = 0;
  bool isImage = false;
  bool isReference = false;
  QString nodeId;
  QString context;
};

struct NoteLinkReplacement {
  QString oldUrl;
  QString newUrl;
  QString targetId;
  int start = -1;
  int end = -1;
  QString rawBefore;
  QString rawAfter;
  int occurrenceCount = 0;
  int imageCount = 0;
};

struct NoteLinkRepairPlan {
  QString bufferId;
  QString sourceId;
  NodeIdentifier source;
  quint64 bufferEpoch = 0;
  quint64 viewGeneration = 0;
  quint64 editorRevision = 0;
  QString expectedText;
  QByteArray metadataFingerprint;
  QVector<NoteLinkBinding> bindings;
  QVector<NoteLinkReplacement> replacements;
  QString error;

  MarkdownLinkRewriter rewriter() const;
  bool isEmpty() const { return replacements.isEmpty(); }
};

struct NoteLinkRow {
  QString sourceId;
  NodeIdentifier source;
  QString url;
  QString targetId;
  NoteLinkLocation target;
  QString context;
  int lineNumber = 0;
  int columnStart = 0;
  int columnEnd = 0;
  // Full occurrence in the canonical source snapshot, not the clipped display line.
  int sourceStart = -1;
  int sourceEnd = -1;
  int occurrenceCount = 0;
  bool needsRefresh = false;
  QString nodeId;
};

// Owns relationship policy and transient draft identity; vx.json owns persisted links.
class NoteLinkService : public QObject {
  Q_OBJECT

public:
  explicit NoteLinkService(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ~NoteLinkService() override;

  bool supports(const Buffer2 &p_buffer) const;
  static QVector<NoteLinkOccurrence> parseMarkdownLinks(const QString &p_text,
                                                        QString *p_error = nullptr);
  QVector<NoteLinkOccurrence> parseLinks(const QString &p_fileTypeName, const QString &p_text,
                                         QString *p_error = nullptr) const;
  QVector<NoteLinkBinding> bindings(const Buffer2 &p_buffer, QString *p_error = nullptr) const;
  QByteArray persistedBindings(const Buffer2 &p_buffer, QString *p_error = nullptr) const;
  NoteLinkLocation resolve(const QString &p_targetId) const;
  NoteLinkLocation resolveLink(const Buffer2 &p_buffer, const QString &p_url,
                               bool *p_registered = nullptr) const;

  // One check per buffer lifetime, shared across split/detached views. No persisted flag.
  bool claimOpenCheck(const Buffer2 &p_buffer);
  NoteLinkRepairPlan prepareRepair(const Buffer2 &p_buffer, const QString &p_text,
                                   quint64 p_viewGeneration);
  bool validateRepair(const Buffer2 &p_buffer, const QString &p_text, quint64 p_viewGeneration,
                      const NoteLinkRepairPlan &p_plan, QString *p_error = nullptr) const;
  // Called on the GUI thread immediately before applying the reviewed undoable edit.
  // Retains both forward and inverse identities through autosave and undo/redo.
  bool rememberRepair(const Buffer2 &p_buffer, const NoteLinkRepairPlan &p_plan,
                      QString *p_error = nullptr);

  void registerDraftHistory(const QString &p_bufferId, QObject *p_owner, quint64 p_writerKey,
                            std::function<NoteLinkHistory()> p_provider);
  void unregisterDraftHistory(const QString &p_bufferId, QObject *p_owner);
  void observeDraftHistory(const Buffer2 &p_buffer, const QString &p_text,
                           const NoteLinkHistory &p_history);

  // Full map for this exact snapshot, not a delta against the last committed keys.
  QByteArray draftBindings(const Buffer2 &p_buffer, const QString &p_text,
                           QString *p_error = nullptr, bool p_useEditorHistory = true);
  void didSave(const Buffer2 &p_buffer);
  // Best-effort synchronization of a single note's metadata.links in its parent
  // vx.json and SQLite cache. Called on buffer close/replacement and before
  // opening Graph View. Never blocks if the notebook IO gate is busy.
  bool syncBufferLinks(const Buffer2 &p_buffer, QString *p_error = nullptr);
  void didReload(const QString &p_bufferId);
  void forgetBuffer(const QString &p_bufferId);

  // Stable root identity; observational only.
  // linkEdges() queries SQLite only without reading source note files.
  QVector<NoteLinkRow> linkEdges(const QString &p_rootId, bool p_incoming,
                                 QString *p_error = nullptr) const;
  // Expand DB edges into canonical source occurrences by reading/parsing only
  // the source files referenced by p_edges.
  QVector<NoteLinkRow> expandOccurrences(const QVector<NoteLinkRow> &p_edges) const;
  // Convenience wrapper combining linkEdges() and expandOccurrences().
  QVector<NoteLinkRow> links(const QString &p_rootId, bool p_incoming,
                             QString *p_error = nullptr) const;
  void refreshNotebook(const QString &p_notebookId);
  void resumeMove(const QString &p_transferId);
  bool isRefreshRunning() const;

signals:
  void linksChanged();
  void refreshFinished(const QString &p_notebookId, bool p_ok, const QString &p_message);
  void moveResumeFinished(bool p_ok, const QString &p_message);

private:
  struct DraftVersion {
    QByteArray fingerprint;
    QHash<QString, QString> bindings;
  };
  struct HistoryProvider {
    QPointer<QObject> owner;
    quint64 writerKey = 0;
    std::function<NoteLinkHistory()> get;
  };
  struct DraftState {
    quint64 epoch = 0;
    QString sourceId;
    bool checked = false;
    bool hasHistory = false;
    NoteLinkHistory history;
    QByteArray fingerprint;
    QByteArray authoritativeFingerprint;
    QHash<QString, QString> currentBindings;
    QMap<int, DraftVersion> versions;
    QByteArray repairFingerprint;
    QHash<QString, QString> repairBindings;
    QSet<QString> removedUrls;
  };
  struct RefreshTask;

  DraftState *draftState(const Buffer2 &p_buffer, QString *p_error);
  QByteArray metadataFingerprint(const Buffer2 &p_buffer, QString *p_error) const;
  bool updateDraft(const Buffer2 &p_buffer, const QString &p_text, const NoteLinkHistory *p_history,
                   QString *p_error);

  ServiceLocator &m_services;
  QHash<QString, DraftState> m_drafts;
  QHash<QString, QVector<HistoryProvider>> m_historyProviders;
  mutable QHash<QString, QPair<QString, QString>> m_pendingMoves;
  std::unique_ptr<RefreshTask> m_refresh;
  void finishRefresh(bool p_notify);
  bool m_refreshRunning = false;
};

} // namespace vnotex

#endif // NOTELINKSERVICE_H
