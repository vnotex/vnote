#ifndef NOTEBOOKCORESERVICE_H
#define NOTEBOOKCORESERVICE_H

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <string>

#include <core/nodeidentifier.h>
#include <core/noncopyable.h>
#include <core/notebookresulttypes.h>
#include <core/services/isyncnotebookservice.h>

#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

namespace vnotex {

struct NoteLinkBinding;
struct NoteLinkLocation;
struct NoteLinkRow;

struct NoteLinkRefreshSummary {
  VxCoreError error = VXCORE_OK;
  qsizetype scanned = 0;
  qsizetype changed = 0;
  qsizetype deferred = 0;
  qsizetype unavailable = 0;
};

class PreparedNoteLinkRefresh {
public:
  PreparedNoteLinkRefresh() = default;
  ~PreparedNoteLinkRefresh();
  PreparedNoteLinkRefresh(const PreparedNoteLinkRefresh &) = delete;
  PreparedNoteLinkRefresh &operator=(const PreparedNoteLinkRefresh &) = delete;
  VxCoreError execute();

private:
  friend class NotebookCoreService;
  VxCoreContextHandle m_context = nullptr;
  VxCoreNoteLinkRefreshHandle m_handle = nullptr;
};
// Qt wrapper for notebook types matching VxCoreNotebookType.
enum class NotebookType { Bundled = VXCORE_NOTEBOOK_BUNDLED, Raw = VXCORE_NOTEBOOK_RAW };

// Storage roots needed to transplant a bundled folder's content plus its
// parallel metadata subtree (the folder-share bundle). Value type: all C-owned
// strings are converted and freed inside getFolderSharePaths(), so the rest of
// VNote never sees them.
struct FolderSharePaths {
  // VXCORE_OK when the query succeeded; otherwise the raw vxcore error code.
  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  // Human-readable detail pulled from the vxcore context on failure.
  QString m_errorMessage;

  QString m_notebookRoot;
  // Absolute physical directory of the selected folder.
  QString m_contentRoot;
  // Absolute directory CONTAINING the selected folder's vx.json (NOT the file).
  QString m_metadataRoot;

  bool isValid() const { return m_error == VXCORE_OK; }
};

// Storage roots needed to ATTACH an imported folder bundle. The mirror image of
// FolderSharePaths, with one deliberate difference: the notebook ROOT is a valid
// destination, so an empty / "." destination path is not an error. Value type:
// all C-owned strings are converted and freed inside getFolderImportPaths().
struct FolderImportPaths {
  // VXCORE_OK when the query succeeded; otherwise the raw vxcore error code.
  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  // Human-readable detail pulled from the vxcore context on failure.
  QString m_errorMessage;

  QString m_notebookRoot;
  // Absolute physical directory that will CONTAIN the imported folder.
  QString m_contentRoot;
  // Absolute metadata directory that will CONTAIN the imported folder's
  // metadata directory (NOT a vx.json file).
  QString m_metadataRoot;

  bool isValid() const { return m_error == VXCORE_OK; }
};

enum class NodeTransferOperation { Copy, Move };

struct NodeTransferCoreRequest {
  QString m_sourceNotebookId;
  QString m_sourceRelativePath;
  QString m_destinationNotebookId;
  QString m_destinationFolderPath;
  NodeTransferOperation m_operation = NodeTransferOperation::Copy;
};

struct NodeTransferProgress {
  QString m_phase;
  quint64 m_completedBytes = 0;
  quint64 m_totalBytes = 0;
};

using NodeTransferProgressCallback = std::function<bool(const NodeTransferProgress &)>;

struct NodeTransferCoreResult {
  enum class Status { Invalid, Copied, Moved, CopiedSourceRetained, MoveRecoveryRequired };

  bool isSuccess() const {
    return m_error == VXCORE_OK && m_status != Status::Invalid &&
           m_status != Status::MoveRecoveryRequired;
  }

  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  QString m_errorMessage;
  Status m_status = Status::Invalid;
  QString m_sourceNotebookId;
  QString m_sourceRelativePath;
  QString m_destinationNotebookId;
  QString m_destinationRelativePath;
  QString m_destinationNodeId;
  bool m_isFolder = false;
  QStringList m_createdTagPaths;
  QJsonObject m_resumeToken;
  QString m_eventBatchId;
};

struct PreparedNodeTransfer {
  PreparedNodeTransfer() = default;
  ~PreparedNodeTransfer();
  PreparedNodeTransfer(const PreparedNodeTransfer &) = delete;
  PreparedNodeTransfer &operator=(const PreparedNodeTransfer &) = delete;
  PreparedNodeTransfer(PreparedNodeTransfer &&p_other) noexcept;
  PreparedNodeTransfer &operator=(PreparedNodeTransfer &&p_other) noexcept;

  bool isValid() const { return m_error == VXCORE_OK && m_handle != nullptr; }

  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  QString m_errorMessage;

private:
  friend class NotebookCoreService;
  VxCoreContextHandle m_context = nullptr;
  VxCoreNodeTransferHandle m_handle = nullptr;
};

// Owns an uncommitted encryption setup; the vxcore context must outlive it.
struct PreparedNotebookEncryption {
  PreparedNotebookEncryption() = default;
  ~PreparedNotebookEncryption();
  PreparedNotebookEncryption(const PreparedNotebookEncryption &) = delete;
  PreparedNotebookEncryption &operator=(const PreparedNotebookEncryption &) = delete;
  PreparedNotebookEncryption(PreparedNotebookEncryption &&p_other) noexcept;
  PreparedNotebookEncryption &operator=(PreparedNotebookEncryption &&p_other) noexcept;

  bool isValid() const { return m_error == VXCORE_OK && m_handle != nullptr; }

  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  QString m_errorMessage;

private:
  friend class NotebookCoreService;
  VxCoreContextHandle m_context = nullptr;
  VxCoreEncryptionSetupHandle m_handle = nullptr;
};

struct RecycleBinCleanupResult {
  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  QString m_errorMessage;
  int m_removedCount = 0;
};

class PreparedRecycleBinCleanup {
public:
  PreparedRecycleBinCleanup() = default;
  ~PreparedRecycleBinCleanup();
  PreparedRecycleBinCleanup(const PreparedRecycleBinCleanup &) = delete;
  PreparedRecycleBinCleanup &operator=(const PreparedRecycleBinCleanup &) = delete;
  PreparedRecycleBinCleanup(PreparedRecycleBinCleanup &&p_other) noexcept;
  PreparedRecycleBinCleanup &operator=(PreparedRecycleBinCleanup &&p_other) noexcept;

  bool isValid() const { return m_error == VXCORE_OK && m_handle != nullptr; }
  void cancel();

  VxCoreError m_error = VXCORE_ERR_NOT_INITIALIZED;
  QString m_errorMessage;

private:
  friend class NotebookCoreService;
  VxCoreRecycleBinCleanup *m_handle = nullptr;
};

class HookManager;
class NotebookIoGate;
class NoteOperationService;
struct NoteOperationRequest;
struct NoteArchiveAssets;
struct NoteOperationResult;

// Service layer for notebook operations. Wraps VxCore C API and provides Qt signals.
// NotebookCoreService IS the new notebook layer - replaces legacy NotebookMgr.
class NotebookCoreService : public QObject, public ISyncNotebookService, private Noncopyable {
  Q_OBJECT

public:
  // Constructor receives VxCore context handle via dependency injection.
  explicit NotebookCoreService(VxCoreContextHandle p_context, QObject *p_parent = nullptr);
  ~NotebookCoreService();

  // Set HookManager for firing node operation hooks.
  // Called from main() after both services are constructed.
  void setHookManager(HookManager *p_hookMgr);

  // Set NotebookIoGate for serializing reorder writes against save / sync work
  // on the same notebook's working tree. T6: required by reorderFolderChildren.
  // Called from main() with the SAME instance already injected into
  // BufferSaveQueue / SyncOps — sharing the gate is what makes per-notebook
  // serialization actually serialize across actors.
  void setNotebookIoGate(NotebookIoGate *p_ioGate);

  // Only acknowledge the same offline generation captured before successful sync.
  QString pendingOfflineSync(const QString &p_notebookId) const;
  bool acknowledgeOfflineSync(const QString &p_notebookId, const QString &p_generation) const;

  // Notebook operations (7 methods).
  // Owner-only management operations. Scoped guards are synchronous, run after
  // lifecycle hooks under the IO gate and must never pump events or emit signals.
  using CommitGuard = std::function<bool()>;
  VxCoreError registerOwnerNotebook(const QString &p_root, const QString &p_name,
                                    NotebookType p_type, bool p_create, QString &p_id,
                                    bool &p_created);
  VxCoreError prepareOwnerMutation(const QString &p_notebookId);
  VxCoreError checkOwnerClose(const QString &p_notebookId) const;
  VxCoreError checkTransferState(const QString &p_notebookId) const;
  QString createNotebook(const QString &p_path, const QString &p_configJson, NotebookType p_type);
  QString openNotebook(const QString &p_path);
  // Extended open accepting JSON options string. Currently honors:
  //   { "readOnly": bool }  // default false
  // Existing openNotebook(path) is preserved as a thin shim calling this
  // method with "{}". Fires NotebookAfterOpen on success (same as openNotebook).
  QString openNotebookEx(const QString &p_path, const QString &p_optionsJson);
  // Worker phase: validate the download but never open/register the staging
  // root. The returned identity is for openDownloadedNotebook, not a live ID.
  QString downloadNotebookFromUrl(const QString &p_targetDir, const QString &p_configJson,
                                  const QString &p_credentialsJson,
                                  VxCoreSyncCancellation *p_cancellationToken,
                                  VxCoreError &p_error);
  // Owner thread only. Register a new binding at the final destination and
  // deliver NotebookAfterClone and NotebookAfterOpen there, in that order.
  VxCoreError openDownloadedNotebook(const QString &p_path, const QString &p_downloadedId);

  // Clone a remote VNote notebook into p_targetDir (which must exist and be
  // empty -- caller's responsibility). Wraps vxcore_sync_clone (T19). On
  // success returns the new notebook id and fires NotebookAfterClone hook
  // with NotebookCloneEvent {notebookId, targetDir, isReadOnly}.
  // Returns empty string on failure (hook does NOT fire).
  // p_credentialsJson may be empty -- the C ABI then installs a
  // NoOpCredentialProvider (anonymous clone). PAT contents are NEVER logged.
  // Per design (snapshot-only MVP), this method does NOT register sync; the
  // caller must invoke enableSync separately if they want a RW notebook.
  //
  // p_cancellationToken: optional cancellation handle (created by caller via
  //   vxcore_sync_create_cancellation, freed by caller via
  //   vxcore_sync_free_cancellation). When non-null, forwarded to
  //   vxcore_sync_clone_cancellable so the call can be aborted from another
  //   thread via vxcore_sync_cancel(token). When null, behavior matches the
  //   pre-cancellation contract bit-for-bit.
  //
  // p_outErr: optional out-pointer for the raw VxCoreError code. The empty
  //   QString return value cannot distinguish VXCORE_ERR_CANCELLED from any
  //   other failure; callers that need this distinction should pass a
  //   non-null p_outErr and inspect it on empty return.
  QString cloneNotebookFromUrl(const QString &p_targetDir, const QString &p_configJson,
                               const QString &p_credentialsJson,
                               VxCoreSyncCancellation *p_cancellationToken = nullptr,
                               VxCoreError *p_outErr = nullptr);
  // p_errorMessage: optional out-param carrying a human-readable reason when the
  //   close is CANCELLED by a NotebookBeforeClose hook handler (e.g. SyncService
  //   blocking the close while a sync is in flight). It is cleared at entry and
  //   filled only on hook cancellation - a raw vxcore failure leaves it empty so
  //   the caller falls back to its own generic message.
  bool closeNotebook(const QString &p_notebookId, QString *p_errorMessage = nullptr,
                     const CommitGuard &p_guard = {}, VxCoreError *p_result = nullptr);
  QJsonArray listNotebooks() const;
  QJsonObject getNotebookConfig(const QString &p_notebookId) const;
  bool updateNotebookConfig(const QString &p_notebookId, const QString &p_configJson);
  bool rebuildNotebookCache(const QString &p_notebookId);

  // Encryption operations are synchronous and acquire no locks here. The caller
  // must run prepare/unlock (KDF work) on a worker outside NotebookIoGate.
  // Password bytes are borrowed unchanged for the call; the caller owns wiping them.
  // An empty source notebook ID prepares a new context instead of reusing a source.
  PreparedNotebookEncryption prepareNotebookEncryption(const QString &p_notebookId,
                                                       const QString &p_sourceNotebookId,
                                                       const QByteArray &p_password);
  // Caller must hold the notebook maintenance lease and NotebookIoGate. Commit
  // performs no KDF and consumes a matching setup on both success and failure.
  VxCoreError commitNotebookEncryption(PreparedNotebookEncryption &p_prepared);
  // Same maintenance/gate contract; no KDF. Only explicit legacy consent may
  // confirm an unknown notebook without a key as uninitialized.
  VxCoreError reconcileNotebookEncryption(const QString &p_notebookId, bool p_confirmUninitialized);
  // Explicit compatibility operation for a legacy external key envelope.
  VxCoreError unlockNotebookEncryption(const QString &p_notebookId, const QByteArray &p_password);
  VxCoreError unlockNoteEncryption(const QString &p_notebookId, const QString &p_filePath,
                                   const QByteArray &p_password);
  // Explicit writable open only, before loading a buffer. Caller holds maintenance
  // and the worker IO gate; migration performs no password hashing.
  VxCoreError migrateNoteEncryption(const QString &p_notebookId, const QString &p_filePath);
  // Close protected buffers/read operations and discard prepared setups first.
  VxCoreError lockAllEncryption();
  // Explicit UI/protected-candidate query only, never an ordinary-operation preflight.
  // A null/default file path requests notebook status with encrypted=false.
  // On failure returns an empty object and writes the raw error when requested.
  QJsonObject encryptionStatus(const QString &p_notebookId, const QString &p_filePath = QString(),
                               VxCoreError *p_outError = nullptr) const;

  // Worker-only conversion. The caller holds maintenance, then NotebookIoGate,
  // and has quiesced every existing view/buffer without closing its backup.
  VxCoreError protectNote(const NodeIdentifier &p_nodeId, const QByteArray &p_body,
                          const QByteArray &p_sourceSha256, QString *p_outPath);
  // Same worker/lease/gate contract. Null body uses the authenticated persisted
  // body; nonnull (including empty) supplies the current editor bytes.
  VxCoreError unprotectNote(const NodeIdentifier &p_nodeId, const QByteArray *p_body,
                            const QByteArray &p_sourceSha256, QString *p_outPath);
  VxCoreError createEncryptedNote(const QString &p_notebookId, const QString &p_parentPath,
                                  const QString &p_name, const QString &p_editorType,
                                  const QByteArray &p_body, QString *p_outFileId);

  // History operations.
  QJsonArray getHistoryResolved(const QString &p_notebookId) const;

  // Resolve an absolute path to its containing notebook.
  // Returns JSON with "notebookId" and "relativePath" keys.
  // Returns empty object if path is not within any open notebook.
  QJsonObject resolvePathToNotebook(const QString &p_absolutePath) const;

  // Build an absolute path from a notebook ID and a relative path.
  // Returns empty string if the notebook is not open.
  QString buildAbsolutePath(const QString &p_notebookId, const QString &p_relativePath) const;

  // Get relative path of a node (file or folder) by its ID.
  // Returns empty string if node is not found.
  QString getNodePathById(const QString &p_notebookId, const QString &p_nodeId) const;

  // Remove a node (file or folder) from the notebook index.
  // Files remain on disk - only metadata is removed.
  bool unindexNode(const QString &p_notebookId, const QString &p_nodePath,
                   VxCoreError *p_outErr = nullptr);

  // Recycle bin operations (bundled notebooks only).
  QString getRecycleBinPath(const QString &p_notebookId) const;
  bool emptyRecycleBin(const QString &p_notebookId);
  PreparedRecycleBinCleanup prepareRecycleBinCleanup(const QString &p_notebookId,
                                                     qint64 p_cutoffUtcMs);
  RecycleBinCleanupResult executeRecycleBinCleanup(PreparedRecycleBinCleanup &p_prepared);

  // Read-only state query. Wraps vxcore_notebook_is_read_only so widgets do
  // not need a back-door into the private VxCore context. Returns false on
  // any error (notebook not found, null context, etc.) — defensive default
  // so UI badges fail closed rather than misreporting an editable notebook
  // as read-only.
  bool isNotebookReadOnly(const QString &p_notebookId) const;

  // Trust is local opened-notebook state. Both operations return false on any error.
  bool isNotebookTrusted(const QString &p_notebookId) const;
  bool setNotebookTrusted(const QString &p_notebookId, bool p_trusted);

  // Cross-notebook transfer operations. prepare may invoke the synchronous
  // progress callback; commit/finalize are callback-free and consume their
  // prepared handle/result JSON entirely inside this wrapper. commit performs
  // vxcore's final prepared-source fingerprint validation for Copy and Move.
  PreparedNodeTransfer prepareNodeTransfer(
      const NodeTransferCoreRequest &p_request,
      const NodeTransferProgressCallback &p_progress = NodeTransferProgressCallback());
  NodeTransferCoreResult commitNodeTransfer(PreparedNodeTransfer &p_prepared);
  VxCoreError dispatchNodeTransferEvents(NodeTransferCoreResult &p_result);
  void freePreparedNodeTransfer(PreparedNodeTransfer &p_prepared);
  NodeTransferCoreResult finalizeTransferredMove(const QJsonObject &p_resumeToken);
  PreparedNodeTransfer prepareEncryptedBundleTransfer(const QString &p_bundleRoot,
                                                      const QString &p_folderName,
                                                      const QString &p_destinationId,
                                                      const QString &p_destinationFolder,
                                                      const QByteArray &p_password);

  // Sync operations (8 methods). Thin wrappers around vxcore C sync APIs.
  // All methods return VxCoreError directly so callers can react to specific
  // codes (VXCORE_ERR_NOT_FOUND, VXCORE_ERR_UNSUPPORTED, etc.). Returns
  // VXCORE_ERR_NOT_INITIALIZED if the underlying vxcore context is null.
  // Credential JSON contents (e.g. "pat") are NEVER logged by these wrappers.
  // enableSync: unified vxcore_sync_enable wrapper. p_credentialsJson is optional;
  // when empty/null the C ABI installs a NoOpCredentialProvider (legacy
  // creds-less path). When non-empty, credentials are parsed and forwarded
  // BEFORE the backend's Initialize() runs — required for backends whose
  // initialization itself needs auth (e.g., authenticated git clone).
  VxCoreError enableSync(const QString &p_notebookId, const QString &p_configJson,
                         const QString &p_credentialsJson = QString());
  VxCoreError disableSync(const QString &p_notebookId);
  // Release the per-notebook sync runtime (frees the libgit2 repo handle and
  // unmaps any mmapped .pack files on Windows) WITHOUT touching on-disk sync
  // config or the keychain PAT. Wraps vxcore_sync_unregister_notebook.
  // Idempotent: returns VXCORE_OK on a notebook that was never registered.
  // Used by SyncService's NotebookAfterClose handler so closing a notebook
  // releases the file handles immediately instead of leaking them until app
  // exit. NEVER logs PAT or remote URL values.
  VxCoreError unregisterSyncRuntime(const QString &p_notebookId);
  VxCoreError triggerSync(const QString &p_notebookId);
  // Wave 12.2 / F5.9: cancellable triggerSync. @p_cancellationHandle is the
  // raw VxCoreSyncCancellation* (forward-declared below) owned by
  // the caller (typically SyncService). Null degrades to legacy behaviour.
  VxCoreError triggerSyncCancellable(const QString &p_notebookId,
                                     struct VxCoreSyncCancellation_ *p_cancellationHandle);
  // ISyncNotebookService overrides. Wrap vxcore_sync_stage_only /
  // vxcore_sync_network_phase so SyncOps::triggerSync can hold the per-
  // notebook IO gate around staging only and release it before network IO.
  VxCoreError syncStageOnly(const QString &p_notebookId,
                            VxCoreSyncCancellation *p_cancellationToken,
                            bool *p_didCommit) override;
  VxCoreError syncNetworkPhase(const QString &p_notebookId,
                               VxCoreSyncCancellation *p_cancellationToken) override;
  VxCoreError syncCapabilities(const QString &p_notebookId, uint32_t *p_capabilities) override;
  VxCoreError syncApplyPhase(const QString &p_notebookId,
                             VxCoreSyncCancellation *p_cancellationToken,
                             const QStringList &p_protectedPaths,
                             QStringList *p_changedPaths) override;
  // GUI-thread reservation and metadata finalization; never perform network I/O.
  VxCoreError setSyncApplyInProgress(const QString &p_notebookId, bool p_active);
  VxCoreError refreshAfterSync(const QString &p_notebookId);
  VxCoreError checkSyncReconfiguration(const QString &p_notebookId);
  // Copy immediately on the operation thread, before dispatching completion to the GUI.
  QString syncErrorMessage(VxCoreError p_error) const;
  VxCoreError getSyncStatus(const QString &p_notebookId, QString &p_outStatusJson);
  VxCoreError getSyncConflicts(const QString &p_notebookId, QString &p_outConflictsJson);
  VxCoreError resolveSyncConflict(const QString &p_notebookId, const QString &p_filePath,
                                  const QString &p_resolution);
  VxCoreError setSyncCredentials(const QString &p_notebookId, const QString &p_credentialsJson);
  bool isSyncReady(const QString &p_notebookId) const;

  // Lightweight runtime check whether a notebook is registered with vxcore's
  // SyncManager (i.e., present in states_ map). Wraps vxcore_sync_is_registered.
  // Unlike getSyncStatus, this NEVER acquires the per-backend op_mutex_,
  // making it safe to call from the UI thread at high frequency without
  // racing the worker-thread sync work that would otherwise be starved into
  // VXCORE_ERR_SYNC_IN_PROGRESS. Returns false on any error (null context,
  // notebook unknown, etc.).
  bool isSyncRegistered(const QString &p_notebookId) const;

  // Per-device last successful sync timestamp (milliseconds since Unix epoch).
  // Returns 0 if the notebook has never been successfully synced on this
  // device or if the underlying vxcore read fails. Backed by metadata.db
  // (NOT NotebookConfig JSON) to avoid a self-sync loop.
  qint64 getLastSyncUtc(const QString &p_notebookId) const;

  // Persist the per-device last successful sync timestamp (milliseconds since
  // Unix epoch) into metadata.db. Setter mirror of getLastSyncUtc. MUST be
  // called on the GUI thread (the single metadata.db owner in production); the
  // two-phase sync path does not write this itself. Called from
  // SyncService::onSyncFinished after a successful sync round-trip.
  void setLastSyncUtc(const QString &p_notebookId, qint64 p_utcMillis);
  // Folder operations (10 methods).
  QString createFolder(const QString &p_notebookId, const QString &p_parentPath,
                       const QString &p_folderName, const CommitGuard &p_guard = {},
                       VxCoreError *p_result = nullptr);
  QString createFolderPath(const QString &p_notebookId, const QString &p_folderPath);
  // Delete a folder. Fires NodeBeforeDelete hook (cancellable) before deletion.
  // Returns false if cancelled by hook or if deletion fails.
  bool deleteFolder(const QString &p_notebookId, const QString &p_folderPath);
  // p_outErr: optional out-pointer for the raw VxCoreError from the underlying
  // vxcore_node_get_config. Set to VXCORE_OK on success, or the failure code
  // (e.g. VXCORE_ERR_NODE_NOT_EXISTS for a bundled folder whose content was
  // deleted on disk). The returned QJsonObject is empty on failure, as before.
  QJsonObject getFolderConfig(const QString &p_notebookId, const QString &p_folderPath,
                              VxCoreError *p_outErr = nullptr) const;
  bool updateFolderMetadata(const QString &p_notebookId, const QString &p_folderPath,
                            const QString &p_metadataJson);
  QJsonObject getFolderMetadata(const QString &p_notebookId, const QString &p_folderPath) const;
  // Rename a folder. Fires NodeBeforeRename hook (cancellable) before rename,
  // and NodeAfterRename hook after success. Returns false if cancelled or failed.
  bool renameFolder(const QString &p_notebookId, const QString &p_folderPath,
                    const QString &p_newName, QString *p_error = nullptr,
                    const CommitGuard &p_guard = {}, VxCoreError *p_result = nullptr);

  // Move a folder. Fires NodeBeforeMove hook (cancellable) before move.
  // Returns false if cancelled or failed.
  bool moveFolder(const QString &p_notebookId, const QString &p_srcPath,
                  const QString &p_destParentPath, QString *p_error = nullptr,
                  const CommitGuard &p_guard = {}, VxCoreError *p_result = nullptr);
  QString copyFolder(const QString &p_notebookId, const QString &p_srcPath,
                     const QString &p_destParentPath, const QString &p_newName,
                     QString *p_error = nullptr);

  // Owning direct-child snapshot. Bundled existence flags are transient; raw
  // listings reconcile disk state and leave existence unknown. Empty results
  // are valid: p_outErr distinguishes success from a missing parent or failure.
  FolderListing listFolderChildren(const QString &p_notebookId, const QString &p_folderPath,
                                   VxCoreError *p_outErr = nullptr) const;
  // Pure conversion of a borrowed C view into independently owned Qt values.
  static FolderListing folderListingFromView(const VxCoreFolderListingView &p_view);

  // Atomically rewrite the order of a folder's children (subfolders / files)
  // in its vx.json. Returns immediately; the actual disk write happens on a
  // worker thread holding NotebookIoGate::ScopedLock(notebookId), and the
  // result is delivered via the reorderCompleted signal.
  //
  // Hook contract:
  //   - vnote.node.before_reorder fires SYNCHRONOUSLY on the calling thread.
  //     A hook that calls ctx.cancel() short-circuits with success=false
  //     and errorMessage="Cancelled by hook"; the vxcore call is NOT made.
  //   - vnote.node.after_reorder fires on this service's owning thread AFTER
  //     the worker has released the IoGate, so handlers can safely re-enter
  //     the gate without deadlock risk.
  //
  // No-op contract:
  //   If both presented sub-arrays match (or are empty), the method emits
  //   reorderCompleted(true) WITHOUT firing hooks or dispatching to vxcore.
  //
  // Args:
  //   p_orderedFolders: empty = "do not reorder folders" (sub-array omitted
  //     from JSON); non-empty = exact permutation of current folder names.
  //   p_orderedFiles:   same semantics for files.
  //
  // Virtual to allow test subclasses (e.g. RecordingNotebookCoreService used
  // by tests/controllers/test_notebook_node_controller_reorder.cpp) to
  // intercept calls without touching vxcore or the filesystem. No runtime
  // overhead for production callers (single-inheritance vtable dispatch).
  virtual void reorderFolderChildren(const QString &p_notebookId, const QString &p_folderRelPath,
                                     const QStringList &p_orderedFolders,
                                     const QStringList &p_orderedFiles);

  // Resolve the storage roots for a folder-share bundle. Wraps
  // vxcore_folder_get_share_paths, which proves FULL root-to-selected index
  // reachability and rejects raw notebooks, the notebook root, escaping paths,
  // symlinked components, orphan metadata, name mismatches, and missing
  // physical content.
  FolderSharePaths getFolderSharePaths(const QString &p_notebookId,
                                       const QString &p_folderPath) const;

  // Resolve the storage roots for attaching an imported folder bundle. Wraps
  // vxcore_folder_get_import_paths, which proves the same FULL index
  // reachability as the share variant but ACCEPTS the notebook root, and which
  // rejects raw notebooks (VXCORE_ERR_UNSUPPORTED) and read-only notebooks
  // (VXCORE_ERR_READ_ONLY).
  FolderImportPaths getFolderImportPaths(const QString &p_notebookId,
                                         const QString &p_destFolderPath) const;

  // The AUTHORITATIVE set of node ids in a bundled notebook: every folder id
  // (root included) and every file id, in ONE namespace, read from the on-disk
  // vx.json tree. Wraps vxcore_notebook_collect_node_ids.
  //
  // Deliberately NOT a bool-returning convenience: bundle import must fail
  // CLOSED on any non-success code, so the caller needs the code itself. On
  // failure the list is empty and *p_outError carries the reason.
  QStringList collectNodeIds(const QString &p_notebookId, VxCoreError *p_outError) const;

  // Attach a STAGED imported folder bundle to a destination folder. Wraps
  // vxcore_folder_attach_imported, which performs the whole journaled commit
  // (publish, insert-only store transaction, atomic parent vx.json replace,
  // one folder.created) and rolls itself back on any failure before the commit
  // point.
  //
  // Returns the attached folder's id, or an empty string on failure with the
  // raw vxcore code written to *p_outError.
  QString attachImportedFolder(const QString &p_notebookId, const QString &p_destFolderPath,
                               const QString &p_name, const QString &p_stagingDir,
                               VxCoreError *p_outError);

  // List external (unindexed) nodes in a folder.
  // External nodes exist on filesystem but are not tracked in metadata.
  // Returns JSON with "files" and "folders" arrays (each entry has "name" and "type" only).
  QJsonObject listFolderExternal(const QString &p_notebookId, const QString &p_folderPath) const;

  // Index an external node (file or folder) into the notebook metadata.
  // The node must exist on filesystem but not be tracked in metadata.
  // Returns true on success, false if node doesn't exist or is already indexed.
  bool indexNode(const QString &p_notebookId, const QString &p_nodePath);

  // Get an available (non-conflicting) name for a new node in the given folder.
  // Returns p_desiredName if available, or a modified version (e.g., 'name_1') if not.
  // Returns empty string on error.
  QString getAvailableName(const QString &p_notebookId, const QString &p_folderPath,
                           const QString &p_desiredName) const;

  // File operations (8 methods).
  QString createFile(const QString &p_notebookId, const QString &p_folderPath,
                     const QString &p_fileName);
  // Native initial-body creation. Caller holds the notebook maintenance lease.
  // Uses a conflict-free name and a checked atomic body write under a bounded IO gate.
  // Exact mode never suffixes: it restores only the requested missing body, preserving
  // any indexed identity/metadata, and rejects existing files, folders, and links.
  // Empty notebook ID denotes an absolute external folder. Never overwrites existing bytes.
  // If raw identity reconciliation fails after writing, committed/saved remain true and
  // recoveryRequired is set. Before/after creation hooks run outside the IO gate.
  NoteOperationResult createFileWithContent(const QString &p_notebookId,
                                            const QString &p_folderPath,
                                            const QString &p_desiredName,
                                            const QByteArray &p_content, bool p_exactName = false,
                                            NoteArchiveAssets *p_assets = nullptr);
  // Delete a file. Fires NodeBeforeDelete hook (cancellable) before deletion.
  // Returns false if cancelled by hook or if deletion fails.
  bool deleteFile(const QString &p_notebookId, const QString &p_filePath);
  // p_outErr: optional out-pointer for the raw VxCoreError from the underlying
  // vxcore_node_get_config. Set to VXCORE_OK on success, or the failure code
  // (e.g. VXCORE_ERR_NODE_NOT_EXISTS for a bundled file whose content was
  // deleted on disk). The returned QJsonObject is empty on failure, as before.
  QJsonObject getFileInfo(const QString &p_notebookId, const QString &p_filePath,
                          VxCoreError *p_outErr = nullptr) const;
  // Current on-disk byte count; output is zero on failure, never cached in NodeInfo.
  VxCoreError getFileSize(const QString &p_notebookId, const QString &p_filePath,
                          quint64 &p_outSize) const;
  QJsonObject getFileMetadata(const QString &p_notebookId, const QString &p_filePath) const;
  bool updateFileMetadata(const QString &p_notebookId, const QString &p_filePath,
                          const QString &p_metadataJson);

  bool registerNoteLinkExtractor(const QString &p_fileTypeName,
                                 VxCoreNoteLinkExtractorFn p_extractor,
                                 void *p_userData = nullptr) const;
  bool isNoteLinkTrackable(const QString &p_relativePath) const;
  VxCoreError parseNoteLinksForType(const QString &p_fileTypeName, const QByteArray &p_utf8,
                                    VxCoreNoteLinkParseResult **p_outResult) const;
  QVector<NoteLinkBinding> noteLinkBindings(const NodeIdentifier &p_source,
                                            const QString &p_sourceId,
                                            QString *p_error = nullptr) const;
  QVector<NoteLinkBinding> bindNoteLinkSnapshot(const NodeIdentifier &p_source,
                                                const QString &p_sourceId, const QByteArray &p_utf8,
                                                const QByteArray &p_knownBindings,
                                                QString *p_error = nullptr) const;
  bool syncNoteLinks(const NodeIdentifier &p_source, const QString &p_sourceId,
                     const QByteArray &p_utf8, const QByteArray &p_knownBindings,
                     bool p_draftIsComplete, bool *p_changed = nullptr,
                     QString *p_error = nullptr) const;
  NoteLinkLocation resolveNoteLink(const QString &p_targetId) const;
  QVector<NoteLinkRow> queryNoteLinks(const QString &p_nodeId, bool p_incoming,
                                      QString *p_error = nullptr) const;
  std::unique_ptr<PreparedNoteLinkRefresh>
  prepareNoteLinkRefresh(const QString &p_notebookId, const QStringList &p_deferredSourceIds,
                         QString *p_error = nullptr) const;
  NoteLinkRefreshSummary completeNoteLinkRefresh(PreparedNoteLinkRefresh &p_operation) const;
  VxCoreError pendingNodeTransfer(const QString &p_notebookId, const QString &p_nodeId,
                                  QJsonObject &p_outResumeToken) const;
  // Rename a file. Fires NodeBeforeRename hook (cancellable) before rename,
  // and NodeAfterRename hook after success. Returns false if cancelled or failed.
  bool renameFile(const QString &p_notebookId, const QString &p_filePath, const QString &p_newName,
                  QString *p_error = nullptr);

  // Move a file. Fires NodeBeforeMove hook (cancellable) before move.
  // Returns false if cancelled or failed.
  bool moveFile(const QString &p_notebookId, const QString &p_srcFilePath,
                const QString &p_destFolderPath, QString *p_error = nullptr,
                const CommitGuard &p_guard = {}, VxCoreError *p_result = nullptr);
  QString copyFile(const QString &p_notebookId, const QString &p_srcFilePath,
                   const QString &p_destFolderPath, const QString &p_newName,
                   QString *p_error = nullptr);
  // Import external file into notebook folder (copies file and adds to index).
  // Returns file ID on success, empty string on failure.
  QString importFile(const QString &p_notebookId, const QString &p_folderPath,
                     const QString &p_externalFilePath);

  // Import external folder into notebook folder (copies folder recursively and adds to index).
  // p_suffixAllowlist: semicolon-separated list of file extensions (e.g., "md;txt"), or empty to
  // import all. Returns folder ID on success, empty string on failure.
  QString importFolder(const QString &p_notebookId, const QString &p_destFolderPath,
                       const QString &p_externalFolderPath,
                       const QString &p_suffixAllowlist = QString());

  // Tag operations.
  // Create a tag in the notebook. Returns true on success or if tag already exists (idempotent).
  bool createTag(const QString &p_notebookId, const QString &p_tagName);

  // Update the tags of a file. p_tags is the full list of tags to set.
  bool updateFileTags(const QString &p_notebookId, const QString &p_filePath,
                      const QStringList &p_tags);

  // Update timestamps (created/modified) for a node (file or folder).
  // Timestamps are millisecond epoch values. Pass <= 0 to preserve existing value.
  bool updateNodeTimestamps(const QString &p_notebookId, const QString &p_nodePath,
                            qint64 p_createdUtc, qint64 p_modifiedUtc);

  // Update the list of attachments for a file.
  bool updateFileAttachments(const QString &p_notebookId, const QString &p_filePath,
                             const QStringList &p_attachments);

  // Peek file content (first N characters for preview).
  // p_maxChars: maximum number of characters to return (default 256).
  // Returns empty string if file doesn't exist or on error.
  QString peekFile(const QString &p_notebookId, const QString &p_filePath,
                   int p_maxChars = 256) const;

  // Get absolute path to the file's attachments folder.
  // Returns empty string on error.
  QString getAttachmentsFolder(const QString &p_notebookId, const QString &p_filePath) const;

  // List attachment filenames for a file.
  // Returns empty array on error.
  QJsonArray listAttachments(const QString &p_notebookId, const QString &p_filePath) const;

signals:
  // Commands outside the explorer have no initiating view to update.
  void ownerRegistrationChanged();
  void ownerTreeChanged(const QString &p_notebookId);

  // Synchronous folder-rename boundary, after cancellable hooks. Every started
  // operation finishes, including failures; observers may release OS handles.
  void folderRenameStarted(const QString &p_notebookId);
  void folderRenameFinished(const QString &p_notebookId, const QString &p_folderPath,
                            const QString &p_newName, bool p_success);

  // T6 (notebook-explorer-drag-reorder): emitted from this service's owning
  // thread when reorderFolderChildren() finishes (success OR failure path).
  // success=true with empty errorMessage signals OK; success=false carries a
  // translated, user-facing message.
  void reorderCompleted(const QString &notebookId, const QString &folderRelPath, bool success,
                        const QString &errorMessage);

private:
  friend class NoteOperationService;
  VxCoreError prepareOfflineWrite(const QString &p_notebookId, const QString &p_source,
                                  const QString &p_target);
  bool notifyNotebookOpened(const QString &p_path, const QString &p_id, bool p_fromClone);
  void notifyNotebookCloned(const QString &p_path, const QString &p_id);
  // Owner-thread phases: hooks run outside NotebookIoGate. The primitive is
  // callback-free at the Qt boundary and must run only under the caller's gate.
  bool beforeFileMutation(const NoteOperationRequest &p_request);
  bool afterFileMutation(const NoteOperationRequest &p_request);
  VxCoreError commitFileMutation(const NoteOperationRequest &p_request,
                                 NoteOperationResult *p_result);
  // Check context validity before operations.
  bool checkContext() const;

  // Convert C string from vxcore and free it.
  static QString cstrToQString(char *p_str);

  // Convert QString to C string for vxcore (immediate use only).
  static const char *qstringToCStr(const QString &p_str);

  // Parse JSON string to QJsonObject from C string (takes ownership, frees p_str).
  static QJsonObject parseJsonObjectFromCStr(char *p_str);

  // Parse JSON string to QJsonArray from C string (takes ownership, frees p_str).
  static QJsonArray parseJsonArrayFromCStr(char *p_str);

  NodeTransferCoreResult parseNodeTransferResult(VxCoreError p_error, char *p_resultJson) const;
  QString contextErrorMessage(VxCoreError p_error) const;
  QString formatNodeOperationError(VxCoreError p_error, const QString &p_operation,
                                   const QString &p_srcPath,
                                   const QString &p_destOrName = QString()) const;

  // T6 helper: build the {"folders":[...],"files":[...]} JSON consumed by
  // vxcore_folder_set_children_order. Either sub-array is omitted if its
  // corresponding QStringList is empty (matches vxcore's "do not touch"
  // contract for missing keys).
  static std::string buildOrderedJson(const QStringList &p_orderedFolders,
                                      const QStringList &p_orderedFiles);

  // T6 helper: translate a VxCoreError code from
  // vxcore_folder_set_children_order into a user-facing message.
  static QString reorderErrorToString(int p_rc);

  VxCoreContextHandle m_context = nullptr;
  HookManager *m_hookMgr = nullptr;
  NotebookIoGate *m_ioGate = nullptr;
};

} // namespace vnotex

#endif // NOTEBOOKCORESERVICE_H
