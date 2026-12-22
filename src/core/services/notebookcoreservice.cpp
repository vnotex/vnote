#include "notebookcoreservice.h"

#include <QByteArrayView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaObject>
#include <QPointer>
#include <QSaveFile>
#include <QScopeGuard>
#include <QVariantMap>
#include <QtConcurrent>

#include <memory>
#include <utility>

#include <nlohmann/json.hpp>

#include <core/hookcontext.h>
#include <core/hookevents.h>
#include <core/hooknames.h>
#include <core/services/hookmanager.h>
#include <core/services/notearchiveassets.h>
#include <core/services/notebookiogate.h>
#include <core/services/notelinkservice.h>
#include <core/services/noteoperationservice.h>
#include <core/services/synclog.h>
#include <core/services/syncsettings.h>
#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

PreparedNodeTransfer::~PreparedNodeTransfer() {
  if (m_context && m_handle) {
    vxcore_node_transfer_free(m_context, m_handle);
  }
}

PreparedNodeTransfer::PreparedNodeTransfer(PreparedNodeTransfer &&p_other) noexcept
    : m_error(p_other.m_error), m_errorMessage(std::move(p_other.m_errorMessage)),
      m_context(p_other.m_context), m_handle(p_other.m_handle) {
  p_other.m_context = nullptr;
  p_other.m_handle = nullptr;
}

PreparedNodeTransfer &PreparedNodeTransfer::operator=(PreparedNodeTransfer &&p_other) noexcept {
  if (this != &p_other) {
    if (m_context && m_handle) {
      vxcore_node_transfer_free(m_context, m_handle);
    }
    m_error = p_other.m_error;
    m_errorMessage = std::move(p_other.m_errorMessage);
    m_context = p_other.m_context;
    m_handle = p_other.m_handle;
    p_other.m_context = nullptr;
    p_other.m_handle = nullptr;
  }
  return *this;
}

PreparedNotebookEncryption::~PreparedNotebookEncryption() {
  if (m_context && m_handle) {
    vxcore_encryption_free_setup(m_context, m_handle);
  }
}

PreparedNotebookEncryption::PreparedNotebookEncryption(
    PreparedNotebookEncryption &&p_other) noexcept
    : m_error(p_other.m_error), m_errorMessage(std::move(p_other.m_errorMessage)),
      m_context(p_other.m_context), m_handle(p_other.m_handle) {
  p_other.m_context = nullptr;
  p_other.m_handle = nullptr;
}

PreparedNotebookEncryption &
PreparedNotebookEncryption::operator=(PreparedNotebookEncryption &&p_other) noexcept {
  if (this != &p_other) {
    if (m_context && m_handle) {
      vxcore_encryption_free_setup(m_context, m_handle);
    }
    m_error = p_other.m_error;
    m_errorMessage = std::move(p_other.m_errorMessage);
    m_context = p_other.m_context;
    m_handle = p_other.m_handle;
    p_other.m_context = nullptr;
    p_other.m_handle = nullptr;
  }
  return *this;
}

PreparedRecycleBinCleanup::~PreparedRecycleBinCleanup() {
  vxcore_recycle_bin_cleanup_free(m_handle);
}

PreparedRecycleBinCleanup::PreparedRecycleBinCleanup(PreparedRecycleBinCleanup &&p_other) noexcept
    : m_error(p_other.m_error), m_errorMessage(std::move(p_other.m_errorMessage)),
      m_handle(p_other.m_handle) {
  p_other.m_handle = nullptr;
}

PreparedRecycleBinCleanup &
PreparedRecycleBinCleanup::operator=(PreparedRecycleBinCleanup &&p_other) noexcept {
  if (this != &p_other) {
    vxcore_recycle_bin_cleanup_free(m_handle);
    m_error = p_other.m_error;
    m_errorMessage = std::move(p_other.m_errorMessage);
    m_handle = p_other.m_handle;
    p_other.m_handle = nullptr;
  }
  return *this;
}

void PreparedRecycleBinCleanup::cancel() { vxcore_recycle_bin_cleanup_cancel(m_handle); }

NotebookCoreService::NotebookCoreService(VxCoreContextHandle p_context, QObject *p_parent)
    : QObject(p_parent), m_context(p_context) {
  // Both the headless writer and desktop reader must use the registration
  // policy. The callback is stateless and lives independently of this service.
  if (m_context) {
    const auto result = vxcore_context_set_dav_url_normalizer(
        m_context,
        [](const char *backend, const char *url, void (*setUrl)(const char *, void *), void *data) {
          SyncSettings settings;
          settings.m_backend = QString::fromUtf8(backend);
          settings.m_remoteUrl = QString::fromUtf8(url);
          const auto canonical = canonicalSyncRemoteUrl(settings);
          if (!canonical.isEmpty())
            setUrl(canonical.toUtf8().constData(), data);
        });
    if (result != VXCORE_OK)
      qWarning() << "Could not install DAV destination normalization:"
                 << vxcore_error_message(result);
  }
}

void NotebookCoreService::setHookManager(HookManager *p_hookMgr) { m_hookMgr = p_hookMgr; }

void NotebookCoreService::setNotebookIoGate(NotebookIoGate *p_ioGate) { m_ioGate = p_ioGate; }

NotebookCoreService::~NotebookCoreService() {}

namespace {
template <typename Event>
bool nodeHookAccepted(HookManager &p_hooks, const QString &p_name, const Event &p_event,
                      const NotebookCoreService::CommitGuard &p_guard, VxCoreError *p_result,
                      bool p_after) {
  if (!p_guard) {
    const bool cancelled = p_hooks.doAction(p_name, p_event);
    return p_after || !cancelled;
  }
  HookContext context;
  const bool cancelled = p_hooks.doAction(p_name, p_event.toVariantMap(), &context);
  if (!cancelled && !context.hasFailed())
    return true;
  if (p_result)
    *p_result = p_after ? VXCORE_ERR_MUTATION_RECOVERY_REQUIRED : VXCORE_ERR_CANCELLED;
  return false;
}

template <typename Commit>
VxCoreError commitGuarded(NotebookIoGate *p_gate, const QString &p_id,
                          const NotebookCoreService::CommitGuard &p_guard, VxCoreError *p_result,
                          Commit p_commit) {
  const auto run = [&]() -> VxCoreError {
    if (!p_guard)
      return p_commit();
    if (!p_gate)
      return VXCORE_ERR_NOT_INITIALIZED;
    NotebookIoGate::ScopedTryLock lock(*p_gate, p_id, 0);
    if (!lock.isLocked())
      return VXCORE_ERR_BUSY;
    return p_guard() ? p_commit() : VXCORE_ERR_FILE_CHANGED_OUTSIDE;
  };
  const auto error = run();
  if (p_result)
    *p_result = error;
  return error;
}
} // namespace

VxCoreError NotebookCoreService::registerOwnerNotebook(const QString &p_root, const QString &p_name,
                                                       NotebookType p_type, bool p_create,
                                                       QString &p_id, bool &p_created) {
  char *id = nullptr;
  const auto error = vxcore_notebook_owner_register(
      m_context, p_root.toUtf8().constData(), p_name.toUtf8().constData(),
      static_cast<VxCoreNotebookType>(p_type), p_create, &id, &p_created);
  p_id = cstrToQString(id);
  if (error == VXCORE_OK) {
    const bool notified = notifyNotebookOpened(p_root, p_id, false);
    emit ownerRegistrationChanged();
    if (!notified)
      return VXCORE_ERR_MUTATION_RECOVERY_REQUIRED;
  }
  return error;
}

VxCoreError NotebookCoreService::prepareOwnerMutation(const QString &p_notebookId) {
  return vxcore_notebook_prepare_owner_mutation(m_context, p_notebookId.toUtf8().constData());
}

VxCoreError NotebookCoreService::checkOwnerClose(const QString &p_notebookId) const {
  return vxcore_notebook_check_owner_close(m_context, p_notebookId.toUtf8().constData());
}

VxCoreError NotebookCoreService::checkTransferState(const QString &p_notebookId) const {
  return vxcore_notebook_check_transfer_state(m_context, p_notebookId.toUtf8().constData());
}

// Notebook operations.
QString NotebookCoreService::createNotebook(const QString &p_path, const QString &p_configJson,
                                            NotebookType p_type) {
  if (!checkContext()) {
    return QString();
  }

  char *notebookId = nullptr;
  VxCoreError err = vxcore_notebook_create(m_context, p_path.toUtf8().constData(),
                                           p_configJson.toUtf8().constData(),
                                           static_cast<VxCoreNotebookType>(p_type), &notebookId);
  if (err != VXCORE_OK) {
    qWarning() << "createNotebook failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(notebookId);
}

QString NotebookCoreService::openNotebook(const QString &p_path) {
  // Back-compat shim: delegate to openNotebookEx with empty options.
  // Mirrors the vxcore_notebook_open -> vxcore_notebook_open_ex relationship
  // established by T14 so the hook-firing logic lives in exactly one place.
  return openNotebookEx(p_path, QStringLiteral("{}"));
}

QString NotebookCoreService::openNotebookEx(const QString &p_path, const QString &p_optionsJson) {
  if (!checkContext()) {
    return QString();
  }

  // vxcore_notebook_open_ex treats nullptr / empty options the same as "{}".
  // Forward the raw bytes when present; pass nullptr when the QString is
  // empty so we don't allocate a stale temporary.
  const QByteArray pathBytes = p_path.toUtf8();
  const QByteArray optsBytes = p_optionsJson.toUtf8();
  const char *optsCstr = p_optionsJson.isEmpty() ? nullptr : optsBytes.constData();

  char *notebookId = nullptr;
  VxCoreError err =
      vxcore_notebook_open_ex(m_context, pathBytes.constData(), optsCstr, &notebookId);
  if (err != VXCORE_OK) {
    qWarning() << "openNotebookEx failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  const QString resolvedId = cstrToQString(notebookId);
  if (!resolvedId.isEmpty()) {
    notifyNotebookOpened(p_path, resolvedId, false);
  }
  return resolvedId;
}

bool NotebookCoreService::notifyNotebookOpened(const QString &p_path, const QString &p_id,
                                               bool p_fromClone) {
  if (m_hookMgr) {
    NotebookOpenEvent event;
    event.notebookId = p_id;
    event.rootFolder = p_path;
    event.fromClone = p_fromClone;
    event.notebookName =
        getNotebookConfig(p_id).value(QLatin1String(vxcore::kJsonKeyName)).toString();
    HookContext context;
    m_hookMgr->doAction(HookNames::NotebookAfterOpen, event.toVariantMap(), &context);
    return !context.hasFailed();
  }
  return true;
}

QString NotebookCoreService::downloadNotebookFromUrl(const QString &p_targetDir,
                                                     const QString &p_configJson,
                                                     const QString &p_credentialsJson,
                                                     VxCoreSyncCancellation *p_cancellationToken,
                                                     VxCoreError &p_error) {
  if (!checkContext()) {
    p_error = VXCORE_ERR_NOT_INITIALIZED;
    return {};
  }
  char *id = nullptr;
  p_error = vxcore_sync_download_cancellable(
      m_context, p_targetDir.toUtf8().constData(), p_configJson.toUtf8().constData(),
      p_credentialsJson.isEmpty() ? nullptr : p_credentialsJson.toUtf8().constData(),
      p_cancellationToken, &id);
  return p_error == VXCORE_OK ? cstrToQString(id) : QString();
}

VxCoreError NotebookCoreService::openDownloadedNotebook(const QString &p_path,
                                                        const QString &p_downloadedId) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const auto error = vxcore_sync_open_download(m_context, p_path.toUtf8().constData(),
                                               p_downloadedId.toUtf8().constData());
  if (error == VXCORE_OK) {
    notifyNotebookCloned(p_path, p_downloadedId);
    notifyNotebookOpened(p_path, p_downloadedId, true);
  }
  return error;
}

QString NotebookCoreService::cloneNotebookFromUrl(const QString &p_targetDir,
                                                  const QString &p_configJson,
                                                  const QString &p_credentialsJson,
                                                  VxCoreSyncCancellation *p_cancellationToken,
                                                  VxCoreError *p_outErr) {
  if (p_outErr) {
    *p_outErr = VXCORE_OK;
  }
  if (!checkContext()) {
    if (p_outErr) {
      *p_outErr = VXCORE_ERR_NOT_INITIALIZED;
    }
    return QString();
  }

  // Match vxcore_sync_clone's contract for credentials_json: when empty pass
  // nullptr so the C ABI installs a NoOpCredentialProvider (anonymous clone).
  // PAT contents inside p_credentialsJson are NEVER logged.
  const QByteArray targetBytes = p_targetDir.toUtf8();
  const QByteArray configBytes = p_configJson.toUtf8();
  const QByteArray credsBytes = p_credentialsJson.toUtf8();
  const char *credsCstr = p_credentialsJson.isEmpty() ? nullptr : credsBytes.constData();

  // Route through the cancellable variant unconditionally. When
  // p_cancellationToken is null the C ABI behaves identically to the legacy
  // vxcore_sync_clone (by design — vxcore_sync_clone is now itself a shim
  // on top of vxcore_sync_clone_cancellable).
  char *notebookId = nullptr;
  VxCoreError err =
      vxcore_sync_clone_cancellable(m_context, targetBytes.constData(), configBytes.constData(),
                                    credsCstr, p_cancellationToken, &notebookId);
  if (p_outErr) {
    *p_outErr = err;
  }
  if (err != VXCORE_OK) {
    qWarning() << "cloneNotebookFromUrl failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "targetDir:" << p_targetDir;
    return QString();
  }
  const QString resolvedId = cstrToQString(notebookId);
  if (!resolvedId.isEmpty()) {
    notifyNotebookCloned(p_targetDir, resolvedId);
  }
  return resolvedId;
}

void NotebookCoreService::notifyNotebookCloned(const QString &p_path, const QString &p_id) {
  if (m_hookMgr) {
    NotebookCloneEvent event;
    event.notebookId = p_id;
    event.targetDir = p_path;
    event.isReadOnly = isNotebookReadOnly(p_id);
    // Legacy synchronous callers may still run on a private worker. Never
    // block one waiting for a GUI thread that could be joining it.
    QMetaObject::invokeMethod(m_hookMgr, [hooks = m_hookMgr, event]() {
      hooks->doAction(HookNames::NotebookAfterClone, event);
    });
  }
}

bool NotebookCoreService::closeNotebook(const QString &p_notebookId, QString *p_errorMessage,
                                        const CommitGuard &p_guard, VxCoreError *p_result) {
  // Always clear at entry so a caller-owned QString can never carry a stale
  // reason from a previous call into this one.
  if (p_errorMessage) {
    p_errorMessage->clear();
  }

  if (!checkContext()) {
    return false;
  }

  // Fire NotebookBeforeClose hook (cancellable).
  if (m_hookMgr) {
    NotebookCloseEvent event;
    event.notebookId = p_notebookId;
    HookContext ctx;
    if (m_hookMgr->doAction(HookNames::NotebookBeforeClose, event, &ctx) ||
        (p_guard && ctx.hasFailed())) {
      // The handler that cancelled may have stashed a user-visible reason.
      // This is the in-band channel that replaces the modal SyncService used to
      // pop from inside core_services (which is deliberately Qt-Widgets-free).
      if (p_errorMessage) {
        *p_errorMessage = ctx.getMetadata(QStringLiteral("syncCancelReason")).toString();
      }
      return false;
    }
  }

  const auto err = commitGuarded(m_ioGate, p_notebookId, p_guard, p_result, [&] {
    return vxcore_notebook_close(m_context, p_notebookId.toUtf8().constData());
  });
  if (err != VXCORE_OK) {
    qWarning() << "closeNotebook failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }

  // Fire NotebookAfterClose hook so other modules can react.
  if (m_hookMgr) {
    NotebookCloseEvent event;
    event.notebookId = p_notebookId;
    HookContext context;
    m_hookMgr->doAction(HookNames::NotebookAfterClose, event, &context);
    if (p_guard && context.hasFailed()) {
      if (p_result)
        *p_result = VXCORE_ERR_MUTATION_RECOVERY_REQUIRED;
      return false;
    }
  }

  return true;
}

QJsonArray NotebookCoreService::listNotebooks() const {
  if (!checkContext()) {
    return QJsonArray();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_notebook_list(m_context, &json);
  if (err != VXCORE_OK) {
    qWarning() << "listNotebooks failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonArray();
  }
  return parseJsonArrayFromCStr(json);
}

QJsonObject NotebookCoreService::getNotebookConfig(const QString &p_notebookId) const {
  if (!checkContext()) {
    return QJsonObject();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_notebook_get_config(m_context, p_notebookId.toUtf8().constData(), &json);
  if (err != VXCORE_OK) {
    qWarning() << "getNotebookConfig failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonObject();
  }
  return parseJsonObjectFromCStr(json);
}

bool NotebookCoreService::updateNotebookConfig(const QString &p_notebookId,
                                               const QString &p_configJson) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_notebook_update_config(m_context, p_notebookId.toUtf8().constData(),
                                                  p_configJson.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "updateNotebookConfig failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return true;
}

bool NotebookCoreService::rebuildNotebookCache(const QString &p_notebookId) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_notebook_rebuild_cache(m_context, p_notebookId.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "rebuildNotebookCache failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return true;
}

PreparedNotebookEncryption NotebookCoreService::prepareNotebookEncryption(
    const QString &p_notebookId, const QString &p_sourceNotebookId, const QByteArray &p_password) {
  PreparedNotebookEncryption prepared;
  prepared.m_context = m_context;
  if (!checkContext()) {
    prepared.m_error = VXCORE_ERR_NOT_INITIALIZED;
    prepared.m_errorMessage = QString::fromUtf8(vxcore_error_message(prepared.m_error));
    return prepared;
  }

  const QByteArray notebookId = p_notebookId.toUtf8();
  const QByteArray sourceNotebookId = p_sourceNotebookId.toUtf8();
  prepared.m_error = vxcore_encryption_prepare_notebook(
      m_context, notebookId.constData(),
      sourceNotebookId.isEmpty() ? nullptr : sourceNotebookId.constData(), p_password.constData(),
      static_cast<size_t>(p_password.size()), &prepared.m_handle);
  if (prepared.m_error != VXCORE_OK) {
    prepared.m_errorMessage = QString::fromUtf8(vxcore_error_message(prepared.m_error));
  }
  return prepared;
}

VxCoreError NotebookCoreService::commitNotebookEncryption(PreparedNotebookEncryption &p_prepared) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  if (!p_prepared.m_handle || p_prepared.m_context != m_context) {
    return VXCORE_ERR_INVALID_PARAM;
  }

  const VxCoreEncryptionSetupHandle handle = p_prepared.m_handle;
  p_prepared.m_handle = nullptr;
  p_prepared.m_context = nullptr;
  const VxCoreError error = vxcore_encryption_commit_notebook(m_context, handle);
  p_prepared.m_error = error;
  p_prepared.m_errorMessage =
      error == VXCORE_OK ? QString() : QString::fromUtf8(vxcore_error_message(error));
  return error;
}

VxCoreError NotebookCoreService::reconcileNotebookEncryption(const QString &p_notebookId,
                                                             bool p_confirmUninitialized) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray notebookId = p_notebookId.toUtf8();
  return vxcore_encryption_reconcile_notebook(m_context, notebookId.constData(),
                                              p_confirmUninitialized);
}

VxCoreError NotebookCoreService::unlockNotebookEncryption(const QString &p_notebookId,
                                                          const QByteArray &p_password) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray notebookId = p_notebookId.toUtf8();
  return vxcore_encryption_unlock_notebook(m_context, notebookId.constData(),
                                           p_password.constData(),
                                           static_cast<size_t>(p_password.size()));
}

VxCoreError NotebookCoreService::unlockNoteEncryption(const QString &p_notebookId,
                                                      const QString &p_filePath,
                                                      const QByteArray &p_password) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray notebookId = p_notebookId.toUtf8();
  const QByteArray filePath = p_filePath.toUtf8();
  return vxcore_encryption_unlock_note(m_context, notebookId.constData(), filePath.constData(),
                                       p_password.constData(),
                                       static_cast<size_t>(p_password.size()));
}

VxCoreError NotebookCoreService::migrateNoteEncryption(const QString &p_notebookId,
                                                       const QString &p_filePath) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray notebookId = p_notebookId.toUtf8();
  const QByteArray filePath = p_filePath.toUtf8();
  return vxcore_encryption_migrate_note(m_context, notebookId.constData(), filePath.constData());
}

VxCoreError NotebookCoreService::lockAllEncryption() {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  return vxcore_encryption_lock_all(m_context);
}

QJsonObject NotebookCoreService::encryptionStatus(const QString &p_notebookId,
                                                  const QString &p_filePath,
                                                  VxCoreError *p_outError) const {
  if (!checkContext()) {
    if (p_outError) {
      *p_outError = VXCORE_ERR_NOT_INITIALIZED;
    }
    return QJsonObject();
  }

  const QByteArray notebookId = p_notebookId.toUtf8();
  const QByteArray filePath = p_filePath.toUtf8();
  char *json = nullptr;
  const VxCoreError error =
      vxcore_encryption_get_status(m_context, notebookId.constData(),
                                   p_filePath.isNull() ? nullptr : filePath.constData(), &json);
  if (p_outError) {
    *p_outError = error;
  }
  if (error != VXCORE_OK) {
    vxcore_string_free(json);
    return QJsonObject();
  }

  const QJsonDocument document = QJsonDocument::fromJson(QByteArray(json));
  vxcore_string_free(json);
  if (!document.isObject()) {
    if (p_outError) {
      *p_outError = VXCORE_ERR_JSON_PARSE;
    }
    return QJsonObject();
  }
  return document.object();
}

VxCoreError NotebookCoreService::protectNote(const NodeIdentifier &p_nodeId,
                                             const QByteArray &p_body,
                                             const QByteArray &p_sourceSha256, QString *p_outPath) {
  if (p_outPath) {
    p_outPath->clear();
  }
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  char *path = nullptr;
  const VxCoreError error = vxcore_encryption_protect_note(
      m_context, p_nodeId.notebookId.toUtf8().constData(),
      p_nodeId.relativePath.toUtf8().constData(), p_body.constData(),
      static_cast<size_t>(p_body.size()), p_sourceSha256.constData(), &path);
  if (error == VXCORE_OK && p_outPath) {
    *p_outPath = QString::fromUtf8(path);
  }
  vxcore_string_free(path);
  return error;
}

VxCoreError NotebookCoreService::unprotectNote(const NodeIdentifier &p_nodeId,
                                               const QByteArray *p_body,
                                               const QByteArray &p_sourceSha256,
                                               QString *p_outPath) {
  if (p_outPath) {
    p_outPath->clear();
  }
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const char *body = p_body ? (p_body->isEmpty() ? "" : p_body->constData()) : nullptr;
  char *path = nullptr;
  const VxCoreError error = vxcore_encryption_unprotect_note(
      m_context, p_nodeId.notebookId.toUtf8().constData(),
      p_nodeId.relativePath.toUtf8().constData(), body,
      p_body ? static_cast<size_t>(p_body->size()) : 0, p_sourceSha256.constData(), &path);
  if (error == VXCORE_OK && p_outPath) {
    *p_outPath = QString::fromUtf8(path);
  }
  vxcore_string_free(path);
  return error;
}

VxCoreError
NotebookCoreService::createEncryptedNote(const QString &p_notebookId, const QString &p_parentPath,
                                         const QString &p_name, const QString &p_editorType,
                                         const QByteArray &p_body, QString *p_outFileId) {
  if (p_outFileId) {
    p_outFileId->clear();
  }
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  char *fileId = nullptr;
  const VxCoreError error = vxcore_encryption_create_note(
      m_context, p_notebookId.toUtf8().constData(), p_parentPath.toUtf8().constData(),
      p_name.toUtf8().constData(), p_editorType.toUtf8().constData(), p_body.constData(),
      static_cast<size_t>(p_body.size()), &fileId);
  if (error == VXCORE_OK && p_outFileId) {
    *p_outFileId = QString::fromUtf8(fileId);
  }
  vxcore_string_free(fileId);
  return error;
}

QJsonArray NotebookCoreService::getHistoryResolved(const QString &p_notebookId) const {
  if (!checkContext()) {
    return QJsonArray();
  }

  char *json = nullptr;
  VxCoreError err =
      vxcore_notebook_history_get_resolved(m_context, p_notebookId.toUtf8().constData(), &json);
  if (err != VXCORE_OK) {
    qWarning() << "getHistoryResolved failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonArray();
  }
  return parseJsonArrayFromCStr(json);
}

QJsonObject NotebookCoreService::resolvePathToNotebook(const QString &p_absolutePath) const {
  if (!checkContext()) {
    return QJsonObject();
  }

  char *notebookId = nullptr;
  char *relativePath = nullptr;
  VxCoreError err = vxcore_path_resolve(m_context, p_absolutePath.toUtf8().constData(), &notebookId,
                                        &relativePath);
  if (err != VXCORE_OK) {
    // Not finding the path is not necessarily an error - just return empty.
    if (err != VXCORE_ERR_NOT_FOUND) {
      qWarning() << "resolvePathToNotebook failed:" << QString::fromUtf8(vxcore_error_message(err));
    }
    return QJsonObject();
  }

  QJsonObject result;
  result[QLatin1String(vxcore::kJsonKeyNotebookId)] = QString::fromUtf8(notebookId);
  result["relativePath"] = QString::fromUtf8(relativePath);

  vxcore_string_free(notebookId);
  vxcore_string_free(relativePath);

  return result;
}

QString NotebookCoreService::buildAbsolutePath(const QString &p_notebookId,
                                               const QString &p_relativePath) const {
  if (!checkContext()) {
    return QString();
  }

  char *absPath = nullptr;
  VxCoreError err = vxcore_path_build_absolute(m_context, p_notebookId.toUtf8().constData(),
                                               p_relativePath.toUtf8().constData(), &absPath);
  if (err != VXCORE_OK) {
    qWarning() << "buildAbsolutePath failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }

  QString result = QString::fromUtf8(absPath);
  vxcore_string_free(absPath);
  return result;
}

QString NotebookCoreService::getNodePathById(const QString &p_notebookId,
                                             const QString &p_nodeId) const {
  if (!checkContext()) {
    return QString();
  }

  char *path = nullptr;
  VxCoreError err = vxcore_node_get_path_by_id(m_context, p_notebookId.toUtf8().constData(),
                                               p_nodeId.toUtf8().constData(), &path);
  if (err != VXCORE_OK) {
    qWarning() << "getNodePathById failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "nodeId:" << p_nodeId;
    return QString();
  }
  return cstrToQString(path);
}

bool NotebookCoreService::unindexNode(const QString &p_notebookId, const QString &p_nodePath,
                                      VxCoreError *p_outErr) {
  if (p_outErr) {
    *p_outErr = VXCORE_OK;
  }
  if (!checkContext()) {
    if (p_outErr) {
      *p_outErr = VXCORE_ERR_NOT_INITIALIZED;
    }
    return false;
  }

  VxCoreError err = vxcore_node_unindex(m_context, p_notebookId.toUtf8().constData(),
                                        p_nodePath.toUtf8().constData());
  if (p_outErr) {
    *p_outErr = err;
  }
  if (err != VXCORE_OK) {
    qWarning() << "unindexNode failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "nodePath:" << p_nodePath;
    return false;
  }
  return true;
}

QString NotebookCoreService::getRecycleBinPath(const QString &p_notebookId) const {
  if (!checkContext()) {
    return QString();
  }

  char *path = nullptr;
  VxCoreError err =
      vxcore_notebook_get_recycle_bin_path(m_context, p_notebookId.toUtf8().constData(), &path);
  if (err != VXCORE_OK) {
    // VXCORE_ERR_UNSUPPORTED is expected for raw notebooks.
    if (err != VXCORE_ERR_UNSUPPORTED) {
      qWarning() << "getRecycleBinPath failed:" << QString::fromUtf8(vxcore_error_message(err));
    }
    return QString();
  }
  return cstrToQString(path);
}

bool NotebookCoreService::emptyRecycleBin(const QString &p_notebookId) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_notebook_empty_recycle_bin(m_context, p_notebookId.toUtf8().constData());
  if (err != VXCORE_OK) {
    // VXCORE_ERR_UNSUPPORTED is expected for raw notebooks.
    if (err != VXCORE_ERR_UNSUPPORTED) {
      qWarning() << "emptyRecycleBin failed:" << QString::fromUtf8(vxcore_error_message(err));
    }
    return false;
  }
  return true;
}

PreparedRecycleBinCleanup NotebookCoreService::prepareRecycleBinCleanup(const QString &p_notebookId,
                                                                        qint64 p_cutoffUtcMs) {
  PreparedRecycleBinCleanup prepared;
  if (!checkContext()) {
    prepared.m_error = VXCORE_ERR_NOT_INITIALIZED;
    prepared.m_errorMessage = contextErrorMessage(prepared.m_error);
    return prepared;
  }

  const QByteArray notebookId = p_notebookId.toUtf8();
  prepared.m_error = vxcore_notebook_prepare_recycle_bin_cleanup(m_context, notebookId.constData(),
                                                                 p_cutoffUtcMs, &prepared.m_handle);
  if (prepared.m_error != VXCORE_OK) {
    prepared.m_errorMessage = contextErrorMessage(prepared.m_error);
  }
  return prepared;
}

RecycleBinCleanupResult
NotebookCoreService::executeRecycleBinCleanup(PreparedRecycleBinCleanup &p_prepared) {
  RecycleBinCleanupResult result;
  if (!p_prepared.m_handle) {
    result.m_error =
        p_prepared.m_error == VXCORE_OK ? VXCORE_ERR_INVALID_PARAM : p_prepared.m_error;
    result.m_errorMessage = QString::fromUtf8(vxcore_error_message(result.m_error));
    return result;
  }

  result.m_error = vxcore_recycle_bin_cleanup_execute(p_prepared.m_handle, &result.m_removedCount);
  if (result.m_error != VXCORE_OK) {
    result.m_errorMessage = QString::fromUtf8(vxcore_error_message(result.m_error));
  }
  return result;
}

bool NotebookCoreService::isNotebookReadOnly(const QString &p_notebookId) const {
  if (!checkContext() || p_notebookId.isEmpty()) {
    return false;
  }
  bool readOnly = false;
  VxCoreError err =
      vxcore_notebook_is_read_only(m_context, p_notebookId.toUtf8().constData(), &readOnly);
  if (err != VXCORE_OK) {
    // Notebook may not exist (e.g. just-closed or never-opened); a read-only
    // hint that fails to resolve must NOT crash the UI. Log at debug level
    // because this is expected for some lifecycle races.
    qDebug() << "isNotebookReadOnly query failed for" << p_notebookId
             << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return readOnly;
}

bool NotebookCoreService::isNotebookTrusted(const QString &p_notebookId) const {
  if (!checkContext() || p_notebookId.isEmpty()) {
    return false;
  }
  bool trusted = false;
  VxCoreError err =
      vxcore_notebook_is_trusted(m_context, p_notebookId.toUtf8().constData(), &trusted);
  if (err != VXCORE_OK) {
    qDebug() << "isNotebookTrusted query failed for" << p_notebookId
             << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return trusted;
}

bool NotebookCoreService::setNotebookTrusted(const QString &p_notebookId, bool p_trusted) {
  if (!checkContext() || p_notebookId.isEmpty()) {
    return false;
  }
  VxCoreError err =
      vxcore_notebook_set_trusted(m_context, p_notebookId.toUtf8().constData(), p_trusted);
  if (err != VXCORE_OK) {
    qWarning() << "setNotebookTrusted failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return true;
}

PreparedNodeTransfer NotebookCoreService::prepareEncryptedBundleTransfer(
    const QString &p_bundleRoot, const QString &p_folderName, const QString &p_destinationId,
    const QString &p_destinationFolder, const QByteArray &p_password) {
  PreparedNodeTransfer prepared;
  prepared.m_context = m_context;
  if (!checkContext())
    return prepared;
  prepared.m_error = vxcore_node_transfer_prepare_encrypted_bundle(
      m_context, p_bundleRoot.toUtf8().constData(), p_folderName.toUtf8().constData(),
      p_destinationId.toUtf8().constData(),
      (p_destinationFolder.isEmpty() ? QStringLiteral(".") : p_destinationFolder)
          .toUtf8()
          .constData(),
      p_password.constData(), static_cast<size_t>(p_password.size()), &prepared.m_handle);
  if (prepared.m_error != VXCORE_OK) {
    prepared.m_errorMessage = prepared.m_error == VXCORE_ERR_ENCRYPTION_AUTH_FAILED
                                  ? tr("Unable to unlock: incorrect password or damaged key data")
                                  : contextErrorMessage(prepared.m_error);
  }
  return prepared;
}

PreparedNodeTransfer
NotebookCoreService::prepareNodeTransfer(const NodeTransferCoreRequest &p_request,
                                         const NodeTransferProgressCallback &p_progress) {
  PreparedNodeTransfer prepared;
  prepared.m_context = m_context;
  if (!checkContext()) {
    prepared.m_error = VXCORE_ERR_NOT_INITIALIZED;
    prepared.m_errorMessage = contextErrorMessage(prepared.m_error);
    return prepared;
  }
  if (p_request.m_sourceNotebookId.isEmpty() || p_request.m_sourceRelativePath.isEmpty() ||
      p_request.m_destinationNotebookId.isEmpty()) {
    prepared.m_error = VXCORE_ERR_INVALID_PARAM;
    prepared.m_errorMessage = QString::fromUtf8(vxcore_error_message(prepared.m_error));
    return prepared;
  }

  QJsonObject options;
  options[QStringLiteral("operation")] = p_request.m_operation == NodeTransferOperation::Move
                                             ? QStringLiteral("move")
                                             : QStringLiteral("copy");
  options[QStringLiteral("conflictPolicy")] = QStringLiteral("rename");
  options[QStringLiteral("timestampPolicy")] = p_request.m_operation == NodeTransferOperation::Move
                                                   ? QStringLiteral("preserve")
                                                   : QStringLiteral("reset");
  options[QStringLiteral("createMissingTags")] = true;
  options[QStringLiteral("preserveRelativeLinks")] = true;

  struct CallbackState {
    const NodeTransferProgressCallback *m_callback = nullptr;
  } callbackState;
  callbackState.m_callback = &p_progress;
  auto progressThunk = [](const char *p_phase, uint64_t p_completed, uint64_t p_total,
                          void *p_userData) -> int {
    auto *state = static_cast<CallbackState *>(p_userData);
    if (!state || !state->m_callback || !*state->m_callback) {
      return 0;
    }
    NodeTransferProgress progress;
    progress.m_phase = QString::fromUtf8(p_phase ? p_phase : "");
    progress.m_completedBytes = p_completed;
    progress.m_totalBytes = p_total;
    try {
      return (*state->m_callback)(progress) ? 0 : 1;
    } catch (...) {
      return 1;
    }
  };

  const QByteArray sourceNotebook = p_request.m_sourceNotebookId.toUtf8();
  const QByteArray sourcePath = p_request.m_sourceRelativePath.toUtf8();
  const QByteArray destinationNotebook = p_request.m_destinationNotebookId.toUtf8();
  const QByteArray destinationPath =
      (p_request.m_destinationFolderPath.isEmpty() ? QStringLiteral(".")
                                                   : p_request.m_destinationFolderPath)
          .toUtf8();
  const QByteArray optionsJson = QJsonDocument(options).toJson(QJsonDocument::Compact);
  const VxCoreNodeTransferProgressCallback progressCallback =
      p_progress ? static_cast<VxCoreNodeTransferProgressCallback>(progressThunk) : nullptr;
  prepared.m_error = vxcore_node_transfer_prepare(
      m_context, sourceNotebook.constData(), sourcePath.constData(),
      destinationNotebook.constData(), destinationPath.constData(), optionsJson.constData(),
      progressCallback, p_progress ? &callbackState : nullptr, &prepared.m_handle);
  if (prepared.m_error != VXCORE_OK) {
    prepared.m_errorMessage = contextErrorMessage(prepared.m_error);
  }
  return prepared;
}

NodeTransferCoreResult NotebookCoreService::commitNodeTransfer(PreparedNodeTransfer &p_prepared) {
  if (!checkContext()) {
    return parseNodeTransferResult(VXCORE_ERR_NOT_INITIALIZED, nullptr);
  }
  if (!p_prepared.m_handle || p_prepared.m_context != m_context) {
    return parseNodeTransferResult(VXCORE_ERR_INVALID_PARAM, nullptr);
  }
  VxCoreNodeTransferHandle handle = p_prepared.m_handle;
  p_prepared.m_handle = nullptr;
  p_prepared.m_context = nullptr;
  char *resultJson = nullptr;
  const VxCoreError error = vxcore_node_transfer_commit(m_context, handle, &resultJson);
  p_prepared.m_error = error;
  p_prepared.m_errorMessage = error == VXCORE_OK ? QString() : contextErrorMessage(error);
  return parseNodeTransferResult(error, resultJson);
}

VxCoreError NotebookCoreService::dispatchNodeTransferEvents(NodeTransferCoreResult &p_result) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  if (p_result.m_eventBatchId.isEmpty()) {
    return VXCORE_OK;
  }
  const QByteArray batchId = p_result.m_eventBatchId.toUtf8();
  const VxCoreError error = vxcore_node_transfer_dispatch_events(m_context, batchId.constData());
  if (error == VXCORE_OK) {
    p_result.m_eventBatchId.clear();
  }
  return error;
}

void NotebookCoreService::freePreparedNodeTransfer(PreparedNodeTransfer &p_prepared) {
  if (p_prepared.m_context && p_prepared.m_handle) {
    vxcore_node_transfer_free(p_prepared.m_context, p_prepared.m_handle);
  }
  p_prepared.m_handle = nullptr;
  p_prepared.m_context = nullptr;
}

NodeTransferCoreResult
NotebookCoreService::finalizeTransferredMove(const QJsonObject &p_resumeToken) {
  if (!checkContext()) {
    return parseNodeTransferResult(VXCORE_ERR_NOT_INITIALIZED, nullptr);
  }
  const QByteArray tokenJson = QJsonDocument(p_resumeToken).toJson(QJsonDocument::Compact);
  char *resultJson = nullptr;
  const VxCoreError error =
      vxcore_node_finalize_transfer_move(m_context, tokenJson.constData(), &resultJson);
  return parseNodeTransferResult(error, resultJson);
}

// Sync operations - thin wrappers around vxcore C sync APIs.
// Credential JSON contents are intentionally not logged.
VxCoreError NotebookCoreService::enableSync(const QString &p_notebookId,
                                            const QString &p_configJson,
                                            const QString &p_credentialsJson) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  const QByteArray cfg = p_configJson.toUtf8();
  // Wave 7.1 (sync-backend-phase4): unified vxcore_sync_enable. Pass
  // nullptr for credentials when caller has none — the C ABI installs a
  // NoOpCredentialProvider in that case. Otherwise forward the JSON bytes.
  if (p_credentialsJson.isEmpty()) {
    return vxcore_sync_enable(m_context, nbId.constData(), cfg.constData(), nullptr);
  }
  const QByteArray creds = p_credentialsJson.toUtf8();
  return vxcore_sync_enable(m_context, nbId.constData(), cfg.constData(), creds.constData());
}

VxCoreError NotebookCoreService::disableSync(const QString &p_notebookId) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  return vxcore_sync_disable(m_context, nbId.constData());
}

VxCoreError NotebookCoreService::unregisterSyncRuntime(const QString &p_notebookId) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  return vxcore_sync_unregister_notebook(m_context, nbId.constData());
}

VxCoreError NotebookCoreService::triggerSync(const QString &p_notebookId) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  return vxcore_sync_trigger(m_context, nbId.constData());
}

VxCoreError
NotebookCoreService::triggerSyncCancellable(const QString &p_notebookId,
                                            struct VxCoreSyncCancellation_ *p_cancellationHandle) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  return vxcore_sync_trigger_cancellable(
      m_context, nbId.constData(),
      reinterpret_cast<VxCoreSyncCancellation *>(p_cancellationHandle));
}

VxCoreError NotebookCoreService::syncStageOnly(const QString &p_notebookId,
                                               VxCoreSyncCancellation *p_cancellationToken,
                                               bool *p_didCommit) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  int didCommitInt = 0;
  const QByteArray nbId = p_notebookId.toUtf8();
  const VxCoreError err =
      vxcore_sync_stage_only(m_context, nbId.constData(), p_cancellationToken, &didCommitInt);
  if (p_didCommit) {
    *p_didCommit = (didCommitInt != 0);
  }
  return err;
}

VxCoreError NotebookCoreService::syncNetworkPhase(const QString &p_notebookId,
                                                  VxCoreSyncCancellation *p_cancellationToken) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  return vxcore_sync_network_phase(m_context, nbId.constData(), p_cancellationToken);
}

VxCoreError NotebookCoreService::syncCapabilities(const QString &p_notebookId,
                                                  uint32_t *p_capabilities) {
  if (!p_capabilities) {
    return VXCORE_ERR_NULL_POINTER;
  }
  *p_capabilities = 0;
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const auto notebookId = p_notebookId.toUtf8();
  return vxcore_sync_get_capabilities(m_context, notebookId.constData(), p_capabilities);
}

VxCoreError NotebookCoreService::syncApplyPhase(const QString &p_notebookId,
                                                VxCoreSyncCancellation *p_cancellationToken,
                                                const QStringList &p_protectedPaths,
                                                QStringList *p_changedPaths) {
  if (!p_changedPaths) {
    return VXCORE_ERR_NULL_POINTER;
  }
  p_changedPaths->clear();
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const auto notebookId = p_notebookId.toUtf8();
  const auto protectedPaths =
      QJsonDocument(QJsonArray::fromStringList(p_protectedPaths)).toJson(QJsonDocument::Compact);
  char *changedJson = nullptr;
  const auto error = vxcore_sync_apply_phase(m_context, notebookId.constData(), p_cancellationToken,
                                             protectedPaths.constData(), &changedJson);
  if (changedJson) {
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(QByteArray(changedJson), &parseError);
    vxcore_string_free(changedJson);
    if (parseError.error != QJsonParseError::NoError || !document.isArray()) {
      return error == VXCORE_OK ? VXCORE_ERR_INVALID_STATE : error;
    }
    QStringList changed;
    const auto array = document.array();
    changed.reserve(array.size());
    for (const auto &value : array) {
      if (!value.isString()) {
        return error == VXCORE_OK ? VXCORE_ERR_INVALID_STATE : error;
      }
      changed.append(value.toString());
    }
    *p_changedPaths = std::move(changed);
  }
  return error;
}

VxCoreError NotebookCoreService::setSyncApplyInProgress(const QString &p_notebookId,
                                                        bool p_active) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const auto notebookId = p_notebookId.toUtf8();
  return vxcore_sync_set_apply_in_progress(m_context, notebookId.constData(), p_active ? 1 : 0);
}

VxCoreError NotebookCoreService::refreshAfterSync(const QString &p_notebookId) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const auto notebookId = p_notebookId.toUtf8();
  return vxcore_sync_refresh_notebook(m_context, notebookId.constData());
}

VxCoreError NotebookCoreService::checkSyncReconfiguration(const QString &p_notebookId) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const auto notebookId = p_notebookId.toUtf8();
  return vxcore_sync_check_reconfiguration(m_context, notebookId.constData());
}

QString NotebookCoreService::syncErrorMessage(VxCoreError p_error) const {
  return p_error == VXCORE_OK ? QString() : contextErrorMessage(p_error);
}

VxCoreError NotebookCoreService::getSyncStatus(const QString &p_notebookId,
                                               QString &p_outStatusJson) {
  p_outStatusJson.clear();
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  char *out = nullptr;
  VxCoreError err = vxcore_sync_get_status(m_context, nbId.constData(), &out);
  if (err == VXCORE_OK && out) {
    p_outStatusJson = QString::fromUtf8(out);
  }
  if (out) {
    vxcore_string_free(out);
  }
  return err;
}

VxCoreError NotebookCoreService::getSyncConflicts(const QString &p_notebookId,
                                                  QString &p_outConflictsJson) {
  p_outConflictsJson.clear();
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  char *out = nullptr;
  VxCoreError err = vxcore_sync_get_conflicts(m_context, nbId.constData(), &out);
  if (err == VXCORE_OK && out) {
    p_outConflictsJson = QString::fromUtf8(out);
  }
  if (out) {
    vxcore_string_free(out);
  }
  return err;
}

VxCoreError NotebookCoreService::resolveSyncConflict(const QString &p_notebookId,
                                                     const QString &p_filePath,
                                                     const QString &p_resolution) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  const QByteArray path = p_filePath.toUtf8();
  const QByteArray res = p_resolution.toUtf8();
  return vxcore_sync_resolve_conflict(m_context, nbId.constData(), path.constData(),
                                      res.constData());
}

VxCoreError NotebookCoreService::setSyncCredentials(const QString &p_notebookId,
                                                    const QString &p_credentialsJson) {
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  const QByteArray creds = p_credentialsJson.toUtf8();
  return vxcore_sync_set_credentials(m_context, nbId.constData(), creds.constData());
}

bool NotebookCoreService::isSyncReady(const QString &p_notebookId) const {
  if (!checkContext()) {
    return false;
  }
  int ready = 0;
  VxCoreError err = vxcore_sync_is_ready(m_context, p_notebookId.toUtf8().constData(), &ready);
  const bool result = (err == VXCORE_OK && ready != 0);
  qCDebug(syncCategory) << "NotebookCoreService::isSyncReady: query notebookId:" << p_notebookId
                        << "vxResult:" << static_cast<int>(err) << "ready:" << ready;
  return result;
}

bool NotebookCoreService::isSyncRegistered(const QString &p_notebookId) const {
  if (!checkContext()) {
    return false;
  }
  int registered = 0;
  const QByteArray nbId = p_notebookId.toUtf8();
  const VxCoreError err = vxcore_sync_is_registered(m_context, nbId.constData(), &registered);
  const bool result = (err == VXCORE_OK && registered != 0);
  qCDebug(syncCategory) << "NotebookCoreService::isSyncRegistered: query notebookId:"
                        << p_notebookId << "vxResult:" << static_cast<int>(err)
                        << "registered:" << registered;
  return result;
}

qint64 NotebookCoreService::getLastSyncUtc(const QString &p_notebookId) const {
  if (!checkContext()) {
    return 0;
  }
  int64_t out = 0;
  const QByteArray nbId = p_notebookId.toUtf8();
  VxCoreError err = vxcore_sync_get_last_sync_utc(m_context, nbId.constData(), &out);
  qCDebug(syncCategory) << "NotebookCoreService::getLastSyncUtc: query notebookId:" << p_notebookId
                        << "vxResult:" << static_cast<int>(err)
                        << "utc:" << static_cast<qlonglong>(out);
  if (err != VXCORE_OK) {
    return 0;
  }
  return static_cast<qint64>(out);
}

void NotebookCoreService::setLastSyncUtc(const QString &p_notebookId, qint64 p_utcMillis) {
  if (!checkContext()) {
    return;
  }
  const QByteArray nbId = p_notebookId.toUtf8();
  VxCoreError err =
      vxcore_sync_set_last_sync_utc(m_context, nbId.constData(), static_cast<int64_t>(p_utcMillis));
  qCDebug(syncCategory) << "NotebookCoreService::setLastSyncUtc: notebookId:" << p_notebookId
                        << "utc:" << static_cast<qlonglong>(p_utcMillis)
                        << "vxResult:" << static_cast<int>(err);
}

// Folder operations.
QString NotebookCoreService::createFolder(const QString &p_notebookId, const QString &p_parentPath,
                                          const QString &p_folderName, const CommitGuard &p_guard,
                                          VxCoreError *p_result) {
  qCDebug(syncCategory) << "NotebookCoreService::createFolder: entry notebookId:" << p_notebookId
                        << "parentPath:" << p_parentPath << "name:" << p_folderName;
  if (!checkContext()) {
    return QString();
  }

  char *folderId = nullptr;
  const auto err = commitGuarded(m_ioGate, p_notebookId, p_guard, p_result, [&] {
    return vxcore_folder_create(m_context, p_notebookId.toUtf8().constData(),
                                p_parentPath.toUtf8().constData(),
                                p_folderName.toUtf8().constData(), &folderId);
  });
  qCDebug(syncCategory) << "NotebookCoreService::createFolder: vxResult:" << static_cast<int>(err)
                        << "newFolderId:"
                        << (folderId ? QString::fromUtf8(folderId) : QStringLiteral("(null)"));
  if (err != VXCORE_OK) {
    qWarning() << "createFolder failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(folderId);
}

QString NotebookCoreService::createFolderPath(const QString &p_notebookId,
                                              const QString &p_folderPath) {
  if (!checkContext()) {
    return QString();
  }

  char *folderId = nullptr;
  VxCoreError err = vxcore_folder_create_path(m_context, p_notebookId.toUtf8().constData(),
                                              p_folderPath.toUtf8().constData(), &folderId);
  if (err != VXCORE_OK) {
    qWarning() << "createFolderPath failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(folderId);
}

bool NotebookCoreService::deleteFolder(const QString &p_notebookId, const QString &p_folderPath) {
  if (!checkContext()) {
    return false;
  }

  // Build the operation event once; reused for both before- and after-hooks.
  NodeOperationEvent event;
  event.notebookId = p_notebookId;
  event.relativePath = p_folderPath;
  event.isFolder = true;
  event.name = p_folderPath.mid(p_folderPath.lastIndexOf(QLatin1Char('/')) + 1);
  event.operation = QStringLiteral("delete");

  // Fire NodeBeforeDelete hook (cancellable).
  if (m_hookMgr) {
    if (m_hookMgr->doAction(HookNames::NodeBeforeDelete, event)) {
      return false;
    }
  }

  VxCoreError err = vxcore_node_delete(m_context, p_notebookId.toUtf8().constData(),
                                       p_folderPath.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "deleteFolder failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }

  // Fire NodeAfterDelete hook so subscribers (e.g. ViewAreaController) can
  // close any open view windows referencing the just-deleted folder.
  if (m_hookMgr) {
    m_hookMgr->doAction(HookNames::NodeAfterDelete, event);
  }
  return true;
}

QJsonObject NotebookCoreService::getFolderConfig(const QString &p_notebookId,
                                                 const QString &p_folderPath,
                                                 VxCoreError *p_outErr) const {
  if (p_outErr) {
    *p_outErr = VXCORE_OK;
  }
  if (!checkContext()) {
    if (p_outErr) {
      *p_outErr = VXCORE_ERR_NOT_INITIALIZED;
    }
    return QJsonObject();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_node_get_config(m_context, p_notebookId.toUtf8().constData(),
                                           p_folderPath.toUtf8().constData(), &json);
  if (p_outErr) {
    *p_outErr = err;
  }
  if (err != VXCORE_OK) {
    qWarning() << "getFolderConfig failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "folderPath:" << p_folderPath;
    return QJsonObject();
  }
  return parseJsonObjectFromCStr(json);
}

bool NotebookCoreService::updateFolderMetadata(const QString &p_notebookId,
                                               const QString &p_folderPath,
                                               const QString &p_metadataJson) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_node_update_metadata(m_context, p_notebookId.toUtf8().constData(),
                                                p_folderPath.toUtf8().constData(),
                                                p_metadataJson.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "updateFolderMetadata failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return true;
}

QJsonObject NotebookCoreService::getFolderMetadata(const QString &p_notebookId,
                                                   const QString &p_folderPath) const {
  if (!checkContext()) {
    return QJsonObject();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_node_get_metadata(m_context, p_notebookId.toUtf8().constData(),
                                             p_folderPath.toUtf8().constData(), &json);
  if (err != VXCORE_OK) {
    qWarning() << "getFolderMetadata failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonObject();
  }
  return parseJsonObjectFromCStr(json);
}

bool NotebookCoreService::renameFolder(const QString &p_notebookId, const QString &p_folderPath,
                                       const QString &p_newName, QString *p_error,
                                       const CommitGuard &p_guard, VxCoreError *p_result) {
  if (p_error) {
    p_error->clear();
  }
  if (!checkContext()) {
    if (p_error) {
      *p_error = tr("Notebook service context is not initialized.");
    }
    return false;
  }

  // Fire NodeBeforeRename hook (cancellable).
  if (m_hookMgr) {
    NodeRenameEvent event;
    event.notebookId = p_notebookId;
    event.relativePath = p_folderPath;
    event.isFolder = true;
    event.oldName = p_folderPath.mid(p_folderPath.lastIndexOf(QLatin1Char('/')) + 1);
    event.newName = p_newName;
    if (!nodeHookAccepted(*m_hookMgr, HookNames::NodeBeforeRename, event, p_guard, p_result,
                          false)) {
      if (p_error) {
        *p_error = tr("Operation was cancelled by a plugin or hook.");
      }
      return false;
    }
  }

  emit folderRenameStarted(p_notebookId);
  const auto err = commitGuarded(m_ioGate, p_notebookId, p_guard, p_result, [&] {
    return vxcore_node_rename(m_context, p_notebookId.toUtf8().constData(),
                              p_folderPath.toUtf8().constData(), p_newName.toUtf8().constData());
  });
  // Capture diagnostic detail immediately before emitting folderRenameFinished,
  // whose connected slots may call back into vxcore and overwrite last_error.
  const QString errDetail =
      (err != VXCORE_OK)
          ? formatNodeOperationError(err, QStringLiteral("Rename folder"), p_folderPath, p_newName)
          : QString();
  emit folderRenameFinished(p_notebookId, p_folderPath, p_newName, err == VXCORE_OK);
  if (err != VXCORE_OK) {
    if (p_error) {
      *p_error = errDetail;
    }
    qWarning() << "renameFolder failed:" << errDetail;
    return false;
  }

  // Fire NodeAfterRename hook so other modules can react.
  if (m_hookMgr) {
    NodeRenameEvent event;
    event.notebookId = p_notebookId;
    event.relativePath = p_folderPath;
    event.isFolder = true;
    event.oldName = p_folderPath.mid(p_folderPath.lastIndexOf(QLatin1Char('/')) + 1);
    event.newName = p_newName;
    return nodeHookAccepted(*m_hookMgr, HookNames::NodeAfterRename, event, p_guard, p_result, true);
  }

  return true;
}

bool NotebookCoreService::moveFolder(const QString &p_notebookId, const QString &p_srcPath,
                                     const QString &p_destParentPath, QString *p_error,
                                     const CommitGuard &p_guard, VxCoreError *p_result) {
  if (p_error) {
    p_error->clear();
  }
  if (!checkContext()) {
    if (p_error) {
      *p_error = tr("Notebook service context is not initialized.");
    }
    return false;
  }

  // Fire NodeBeforeMove hook (cancellable).
  if (m_hookMgr) {
    NodeOperationEvent event;
    event.notebookId = p_notebookId;
    event.relativePath = p_srcPath;
    event.isFolder = true;
    event.name = p_srcPath.mid(p_srcPath.lastIndexOf(QLatin1Char('/')) + 1);
    event.operation = QStringLiteral("move");
    if (!nodeHookAccepted(*m_hookMgr, HookNames::NodeBeforeMove, event, p_guard, p_result, false)) {
      if (p_error) {
        *p_error = tr("Operation was cancelled by a plugin or hook.");
      }
      return false;
    }
  }

  const auto err = commitGuarded(m_ioGate, p_notebookId, p_guard, p_result, [&] {
    return vxcore_node_move(m_context, p_notebookId.toUtf8().constData(),
                            p_srcPath.toUtf8().constData(), p_destParentPath.toUtf8().constData());
  });
  if (err != VXCORE_OK) {
    const QString destDisplay = p_destParentPath.isEmpty() ? QStringLiteral(".") : p_destParentPath;
    const QString errDetail =
        formatNodeOperationError(err, QStringLiteral("Move folder"), p_srcPath, destDisplay);
    if (p_error) {
      *p_error = errDetail;
    }
    qWarning() << "moveFolder failed:" << errDetail;
    return false;
  }

  // Fire NodeAfterMove hook so subscribers (e.g. ViewAreaController) can
  // refresh open view windows to point at the new path.
  if (m_hookMgr) {
    const QString basename = p_srcPath.mid(p_srcPath.lastIndexOf(QLatin1Char('/')) + 1);
    QString newPath;
    if (p_destParentPath.isEmpty() || p_destParentPath == QStringLiteral(".")) {
      newPath = basename;
    } else {
      newPath = p_destParentPath + QLatin1Char('/') + basename;
    }
    NodeMoveEvent moveEvent;
    moveEvent.notebookId = p_notebookId;
    moveEvent.oldRelativePath = p_srcPath;
    moveEvent.newRelativePath = newPath;
    moveEvent.isFolder = true;
    return nodeHookAccepted(*m_hookMgr, HookNames::NodeAfterMove, moveEvent, p_guard, p_result,
                            true);
  }
  return true;
}

QString NotebookCoreService::copyFolder(const QString &p_notebookId, const QString &p_srcPath,
                                        const QString &p_destParentPath, const QString &p_newName,
                                        QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  if (!checkContext()) {
    if (p_error) {
      *p_error = tr("Notebook service context is not initialized.");
    }
    return QString();
  }

  char *folderId = nullptr;
  VxCoreError err =
      vxcore_node_copy(m_context, p_notebookId.toUtf8().constData(), p_srcPath.toUtf8().constData(),
                       p_destParentPath.isEmpty() ? "." : p_destParentPath.toUtf8().constData(),
                       p_newName.toUtf8().constData(), &folderId);
  if (err != VXCORE_OK) {
    const QString destDisplay = p_destParentPath.isEmpty() ? QStringLiteral(".") : p_destParentPath;
    const QString errDetail =
        formatNodeOperationError(err, QStringLiteral("Copy folder"), p_srcPath, destDisplay);
    if (p_error) {
      *p_error = errDetail;
    }
    qWarning() << "copyFolder failed:" << errDetail;
    return QString();
  }
  return cstrToQString(folderId);
}

FolderListing NotebookCoreService::listFolderChildren(const QString &p_notebookId,
                                                      const QString &p_folderPath,
                                                      VxCoreError *p_outErr) const {
  if (p_outErr) {
    *p_outErr = VXCORE_OK;
  }
  if (!checkContext()) {
    if (p_outErr) {
      *p_outErr = VXCORE_ERR_NOT_INITIALIZED;
    }
    return {};
  }

  VxCoreFolderListing *result = nullptr;
  const auto err = vxcore_folder_list_children_typed(
      m_context, p_notebookId.toUtf8().constData(),
      p_folderPath.isEmpty() ? "." : p_folderPath.toUtf8().constData(), &result);
  const std::unique_ptr<VxCoreFolderListing, decltype(&vxcore_folder_listing_free)> owner(
      result, vxcore_folder_listing_free);
  if (p_outErr) {
    *p_outErr = err;
  }
  if (err != VXCORE_OK) {
    qWarning() << "listFolderChildren failed:" << QString::fromUtf8(vxcore_error_message(err));
    return {};
  }
  return folderListingFromView(*vxcore_folder_listing_view(owner.get()));
}

FolderListing NotebookCoreService::folderListingFromView(const VxCoreFolderListingView &p_view) {
  const auto text = [](VxCoreUtf8View value) {
    return QString::fromUtf8(value.data, static_cast<qsizetype>(value.size));
  };
  const auto copyEntries = [&text](const VxCoreFolderEntryView *entries, size_t count) {
    QVector<FolderEntry> values;
    values.reserve(static_cast<qsizetype>(count));
    for (size_t i = 0; i < count; ++i) {
      const auto &entry = entries[i];
      FolderEntry value;
      value.m_id = text(entry.id);
      value.m_name = text(entry.name);
      value.m_createdUtc = entry.created_utc;
      value.m_modifiedUtc = entry.modified_utc;
      value.m_existsKnown = entry.exists_known != 0;
      value.m_exists = entry.exists != 0;
      if (entry.metadata_json.size) {
        value.m_metadata = QJsonValue::fromJson(QByteArrayView(
            entry.metadata_json.data, static_cast<qsizetype>(entry.metadata_json.size)));
      }
      value.m_tags.reserve(static_cast<qsizetype>(entry.tag_count));
      for (size_t j = 0; j < entry.tag_count; ++j) {
        value.m_tags.append(text(entry.tags[j]));
      }
      value.m_attachments.reserve(static_cast<qsizetype>(entry.attachment_count));
      for (size_t j = 0; j < entry.attachment_count; ++j) {
        value.m_attachments.append(text(entry.attachments[j]));
      }
      values.append(std::move(value));
    }
    return values;
  };
  return {copyEntries(p_view.files, p_view.file_count),
          copyEntries(p_view.folders, p_view.folder_count)};
}

// T6 (notebook-explorer-drag-reorder): async reorder with hooks + IoGate.
//
// Threading layout:
//   Caller thread (typically GUI):
//     1. Pre-validate args.
//     2. Snapshot current order via listFolderChildren.
//     3. No-op short-circuit (no hooks, no worker).
//     4. Fire before_reorder synchronously (gives plugins a cancel slot
//        BEFORE any disk work is queued).
//     5. Dispatch to QtConcurrent worker; return.
//   Worker thread:
//     6. Hold NotebookIoGate::ScopedLock(notebookId) for the duration of
//        the vxcore_folder_set_children_order call ONLY.
//     7. Release the gate by leaving the inner { } scope (RAII).
//     8. Queue completion (after-hook + reorderCompleted signal) onto the
//        service's owning thread via QMetaObject::invokeMethod /
//        Qt::QueuedConnection. Releasing the gate BEFORE queuing the
//        after-hook is what makes it safe for plugins to re-enter the gate
//        from inside the after-hook callback (e.g., to stage a follow-up
//        write) without deadlocking.
void NotebookCoreService::reorderFolderChildren(const QString &p_notebookId,
                                                const QString &p_folderRelPath,
                                                const QStringList &p_orderedFolders,
                                                const QStringList &p_orderedFiles) {
  if (p_notebookId.isEmpty() || (p_orderedFolders.isEmpty() && p_orderedFiles.isEmpty()) ||
      !m_hookMgr || !m_ioGate) {
    emit reorderCompleted(p_notebookId, p_folderRelPath, false, tr("Invalid arguments"));
    return;
  }

  // Snapshot current order so the event payload carries the "previous" state
  // and the no-op check has something to compare against.
  const auto children = listFolderChildren(p_notebookId, p_folderRelPath);
  QStringList previousFolderOrder;
  previousFolderOrder.reserve(children.m_folders.size());
  for (const auto &folder : children.m_folders) {
    previousFolderOrder.append(folder.m_name);
  }
  QStringList previousFileOrder;
  previousFileOrder.reserve(children.m_files.size());
  for (const auto &file : children.m_files) {
    previousFileOrder.append(file.m_name);
  }

  // No-op short-circuit: an absent sub-array means "do not reorder this kind";
  // a sub-array equal to the current order means "no effective change". When
  // BOTH kinds satisfy one of those, neither vxcore nor the hooks need to fire.
  const bool foldersUnchanged =
      p_orderedFolders.isEmpty() || p_orderedFolders == previousFolderOrder;
  const bool filesUnchanged = p_orderedFiles.isEmpty() || p_orderedFiles == previousFileOrder;
  if (foldersUnchanged && filesUnchanged) {
    emit reorderCompleted(p_notebookId, p_folderRelPath, true, QString());
    return;
  }

  NodeReorderEvent event;
  event.notebookId = p_notebookId;
  event.folderRelPath = p_folderRelPath;
  event.previousFolderOrder = previousFolderOrder;
  event.previousFileOrder = previousFileOrder;
  event.newFolderOrder = p_orderedFolders;
  event.newFileOrder = p_orderedFiles;

  // Synchronous before-hook lets plugins cancel BEFORE any worker dispatch.
  // The typed doAction overload returns true when a callback called cancel().
  if (m_hookMgr->doAction(HookNames::NodeBeforeReorder, event)) {
    emit reorderCompleted(p_notebookId, p_folderRelPath, false, tr("Cancelled by hook"));
    return;
  }

  // Capture by value so the worker has stable copies (Qt strings are CoW so
  // this is cheap). Capturing `this` is safe — the service outlives all in-
  // flight reorders by construction (it is destroyed only at shutdown after
  // QThreadPool::waitForDone via ~QtConcurrent::run cleanup).
  const QString notebookId = p_notebookId;
  const QString folderRelPath = p_folderRelPath;
  const QStringList orderedFolders = p_orderedFolders;
  const QStringList orderedFiles = p_orderedFiles;

  (void)QtConcurrent::run([this, notebookId, folderRelPath, orderedFolders, orderedFiles, event]() {
    int rc = VXCORE_ERR_UNKNOWN;
    {
      // Acquire-release window: hold the gate for the working-tree write ONLY.
      // Mirrors the SyncOps::triggerSync stage-phase pattern.
      NotebookIoGate::ScopedLock lock(*m_ioGate, notebookId);
      const std::string orderedJson = buildOrderedJson(orderedFolders, orderedFiles);
      // THREADING: vxcore's FolderManager is NOT thread-safe — its folder-config
      // cache is shared with main-thread reads (NotebookNodeModel::fetchMore ->
      // listFolderChildren). Run the actual vxcore folder write on the MAIN
      // thread so it is serialized with all other main-thread vxcore folder
      // access; otherwise a concurrent main-thread cache reload can free the
      // cached FolderConfig under the worker, yielding the current=0
      // PERMUTATION_MISMATCH that made this reorder spuriously fail. The
      // NotebookIoGate stays held HERE on the worker (async acquisition that
      // never blocks the UI thread) to keep serializing the working-tree write
      // against save/sync workers; BlockingQueuedConnection keeps the gate held
      // across the write without releasing it early.
      QMetaObject::invokeMethod(
          this,
          [this, &rc, &notebookId, &folderRelPath, &orderedJson]() {
            rc = static_cast<int>(vxcore_folder_set_children_order(
                m_context, notebookId.toUtf8().constData(),
                folderRelPath.isEmpty() ? "." : folderRelPath.toUtf8().constData(),
                orderedJson.c_str()));
          },
          Qt::BlockingQueuedConnection);
    } // Gate released here BEFORE queuing the after-hook.

    QMetaObject::invokeMethod(
        this,
        [this, notebookId, folderRelPath, event, rc]() {
          if (rc == VXCORE_OK) {
            if (m_hookMgr) {
              m_hookMgr->doAction(HookNames::NodeAfterReorder, event);
            }
            emit reorderCompleted(notebookId, folderRelPath, true, QString());
          } else {
            emit reorderCompleted(notebookId, folderRelPath, false, reorderErrorToString(rc));
          }
        },
        Qt::QueuedConnection);
  });
}

std::string NotebookCoreService::buildOrderedJson(const QStringList &p_orderedFolders,
                                                  const QStringList &p_orderedFiles) {
  // Either sub-array is OPTIONAL; vxcore treats a missing key as "do not touch
  // this kind" (per vxcore_folder_set_children_order contract).
  nlohmann::json j = nlohmann::json::object();
  if (!p_orderedFolders.isEmpty()) {
    nlohmann::json arr = nlohmann::json::array();
    for (const QString &name : p_orderedFolders) {
      arr.push_back(name.toStdString());
    }
    j["folders"] = arr;
  }
  if (!p_orderedFiles.isEmpty()) {
    nlohmann::json arr = nlohmann::json::array();
    for (const QString &name : p_orderedFiles) {
      arr.push_back(name.toStdString());
    }
    j["files"] = arr;
  }
  return j.dump();
}

QString NotebookCoreService::reorderErrorToString(int p_rc) {
  switch (p_rc) {
  case VXCORE_OK:
    return tr("OK");
  case VXCORE_ERR_INVALID_PARAM:
    return tr("Invalid argument");
  case VXCORE_ERR_NOT_FOUND:
    return tr("Folder not found");
  case VXCORE_ERR_INVALID_STATE:
    return tr("Invalid state");
  case VXCORE_ERR_PERMUTATION_MISMATCH:
    return tr("Submitted order is not a valid permutation of the folder's children");
  case VXCORE_ERR_NOT_IMPLEMENTED:
    return tr("Reorder is not supported for this notebook type");
  case VXCORE_ERR_UNKNOWN:
    return tr("Unknown error while reordering");
  default:
    return tr("vxcore error %1 while reordering").arg(p_rc);
  }
}

FolderSharePaths NotebookCoreService::getFolderSharePaths(const QString &p_notebookId,
                                                          const QString &p_folderPath) const {
  FolderSharePaths result;

  if (!checkContext()) {
    result.m_error = VXCORE_ERR_NOT_INITIALIZED;
    result.m_errorMessage = tr("vxcore context is not initialized");
    return result;
  }

  char *notebookRoot = nullptr;
  char *contentRoot = nullptr;
  char *metadataRoot = nullptr;

  result.m_error = vxcore_folder_get_share_paths(m_context, p_notebookId.toUtf8().constData(),
                                                 p_folderPath.toUtf8().constData(), &notebookRoot,
                                                 &contentRoot, &metadataRoot);

  if (result.m_error == VXCORE_OK) {
    result.m_notebookRoot = cstrToQString(notebookRoot);
    result.m_contentRoot = cstrToQString(contentRoot);
    result.m_metadataRoot = cstrToQString(metadataRoot);
    return result;
  }

  // Defensive: vxcore initializes all three outputs to null before validating,
  // so nothing should be allocated on a failure path.
  vxcore_string_free(notebookRoot);
  vxcore_string_free(contentRoot);
  vxcore_string_free(metadataRoot);

  // Prefer the context's detailed message; fall back to the generic code text.
  const char *detail = nullptr;
  if (vxcore_context_get_last_error(m_context, &detail) == VXCORE_OK && detail && *detail) {
    result.m_errorMessage = QString::fromUtf8(detail);
  } else {
    result.m_errorMessage = QString::fromUtf8(vxcore_error_message(result.m_error));
  }

  qWarning() << "getFolderSharePaths failed:" << result.m_errorMessage
             << "notebookId:" << p_notebookId << "folderPath:" << p_folderPath;
  return result;
}

FolderImportPaths NotebookCoreService::getFolderImportPaths(const QString &p_notebookId,
                                                            const QString &p_destFolderPath) const {
  FolderImportPaths result;

  if (!checkContext()) {
    result.m_error = VXCORE_ERR_NOT_INITIALIZED;
    result.m_errorMessage = tr("vxcore context is not initialized");
    return result;
  }

  char *notebookRoot = nullptr;
  char *contentRoot = nullptr;
  char *metadataRoot = nullptr;

  result.m_error = vxcore_folder_get_import_paths(m_context, p_notebookId.toUtf8().constData(),
                                                  p_destFolderPath.toUtf8().constData(),
                                                  &notebookRoot, &contentRoot, &metadataRoot);

  if (result.m_error == VXCORE_OK) {
    result.m_notebookRoot = cstrToQString(notebookRoot);
    result.m_contentRoot = cstrToQString(contentRoot);
    result.m_metadataRoot = cstrToQString(metadataRoot);
    return result;
  }

  // Defensive: vxcore initializes all three outputs to null before validating,
  // so nothing should be allocated on a failure path.
  vxcore_string_free(notebookRoot);
  vxcore_string_free(contentRoot);
  vxcore_string_free(metadataRoot);

  const char *detail = nullptr;
  if (vxcore_context_get_last_error(m_context, &detail) == VXCORE_OK && detail && *detail) {
    result.m_errorMessage = QString::fromUtf8(detail);
  } else {
    result.m_errorMessage = QString::fromUtf8(vxcore_error_message(result.m_error));
  }

  qWarning() << "getFolderImportPaths failed:" << result.m_errorMessage
             << "notebookId:" << p_notebookId << "destFolderPath:" << p_destFolderPath;
  return result;
}

QStringList NotebookCoreService::collectNodeIds(const QString &p_notebookId,
                                                VxCoreError *p_outError) const {
  QStringList ids;

  if (!checkContext()) {
    if (p_outError) {
      *p_outError = VXCORE_ERR_NOT_INITIALIZED;
    }
    return ids;
  }

  char *json = nullptr;
  const VxCoreError rc =
      vxcore_notebook_collect_node_ids(m_context, p_notebookId.toUtf8().constData(), &json);
  if (p_outError) {
    *p_outError = rc;
  }
  if (rc != VXCORE_OK) {
    vxcore_string_free(json);
    qWarning() << "collectNodeIds failed for notebook" << p_notebookId << "error" << rc;
    return ids;
  }

  const QString raw = cstrToQString(json);
  const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
  if (!doc.isArray()) {
    // The oracle must be trustworthy or not used at all, so an unparseable
    // answer is an ERROR, never an empty (= "no collisions") result.
    if (p_outError) {
      *p_outError = VXCORE_ERR_JSON_PARSE;
    }
    return ids;
  }
  for (const QJsonValue &value : doc.array()) {
    if (value.isString()) {
      ids.append(value.toString());
    }
  }
  return ids;
}

QString NotebookCoreService::attachImportedFolder(const QString &p_notebookId,
                                                  const QString &p_destFolderPath,
                                                  const QString &p_name,
                                                  const QString &p_stagingDir,
                                                  VxCoreError *p_outError) {
  if (!checkContext()) {
    if (p_outError) {
      *p_outError = VXCORE_ERR_NOT_INITIALIZED;
    }
    return QString();
  }

  char *folderId = nullptr;
  const VxCoreError rc = vxcore_folder_attach_imported(
      m_context, p_notebookId.toUtf8().constData(), p_destFolderPath.toUtf8().constData(),
      p_name.toUtf8().constData(), p_stagingDir.toUtf8().constData(), &folderId);
  if (p_outError) {
    *p_outError = rc;
  }
  if (rc != VXCORE_OK) {
    vxcore_string_free(folderId);
    qWarning() << "attachImportedFolder failed:" << rc << "notebookId:" << p_notebookId
               << "dest:" << p_destFolderPath << "name:" << p_name;
    return QString();
  }

  return cstrToQString(folderId);
}

QJsonObject NotebookCoreService::listFolderExternal(const QString &p_notebookId,
                                                    const QString &p_folderPath) const {
  if (!checkContext()) {
    return QJsonObject();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_folder_list_external(
      m_context, p_notebookId.toUtf8().constData(),
      p_folderPath.isEmpty() ? "." : p_folderPath.toUtf8().constData(), &json);
  if (err != VXCORE_OK) {
    qWarning() << "listFolderExternal failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonObject();
  }
  return parseJsonObjectFromCStr(json);
}

bool NotebookCoreService::indexNode(const QString &p_notebookId, const QString &p_nodePath) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_node_index(m_context, p_notebookId.toUtf8().constData(),
                                      p_nodePath.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "indexNode failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "nodePath:" << p_nodePath;
    return false;
  }
  return true;
}

QString NotebookCoreService::getAvailableName(const QString &p_notebookId,
                                              const QString &p_folderPath,
                                              const QString &p_desiredName) const {
  if (!checkContext()) {
    return QString();
  }

  char *availableName = nullptr;
  VxCoreError err = vxcore_folder_get_available_name(
      m_context, p_notebookId.toUtf8().constData(),
      p_folderPath.isEmpty() ? "." : p_folderPath.toUtf8().constData(),
      p_desiredName.toUtf8().constData(), &availableName);
  if (err != VXCORE_OK) {
    qWarning() << "getAvailableName failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(availableName);
}

VxCoreError NotebookCoreService::prepareOfflineWrite(const QString &p_notebookId,
                                                     const QString &p_source,
                                                     const QString &p_target) {
  return vxcore_notebook_prepare_offline_write(m_context, p_notebookId.toUtf8().constData(),
                                               p_source.toUtf8().constData(),
                                               p_target.toUtf8().constData());
}

QString NotebookCoreService::pendingOfflineSync(const QString &p_notebookId) const {
  char *generation = nullptr;
  const auto error = vxcore_notebook_get_pending_offline_sync(
      m_context, p_notebookId.toUtf8().constData(), &generation);
  if (error != VXCORE_OK) {
    qWarning() << "Could not check pending offline sync:" << vxcore_error_message(error);
    return {};
  }
  return cstrToQString(generation);
}

bool NotebookCoreService::acknowledgeOfflineSync(const QString &p_notebookId,
                                                 const QString &p_generation) const {
  return vxcore_notebook_ack_offline_sync(m_context, p_notebookId.toUtf8().constData(),
                                          p_generation.toUtf8().constData()) == VXCORE_OK;
}

// File operations.
QString NotebookCoreService::createFile(const QString &p_notebookId, const QString &p_folderPath,
                                        const QString &p_fileName) {
  NoteOperationRequest request;
  request.kind = NoteOperationKind::Create;
  request.notebookId = p_notebookId;
  request.relativePath = p_folderPath;
  request.name = p_fileName;
  NoteOperationResult result;
  return commitFileMutation(request, &result) == VXCORE_OK ? result.nodeId : QString();
}

NoteOperationResult NotebookCoreService::createFileWithContent(
    const QString &p_notebookId, const QString &p_folderPath, const QString &p_desiredName,
    const QByteArray &p_content, bool p_exactName, NoteArchiveAssets *p_assets) {
  NoteOperationResult result;
  result.notebookId = p_notebookId;
  const auto fail = [&](const QString &p_code, const QString &p_message) {
    result.errorCode = p_code;
    result.errorMessage = p_message;
    return result;
  };
  const bool external = p_notebookId.isEmpty();
  if (!checkContext() || !m_ioGate || p_desiredName.isEmpty() ||
      QFileInfo(p_desiredName).fileName() != p_desiredName ||
      (p_exactName &&
       (p_desiredName.contains(QLatin1Char('\\')) || p_desiredName.contains(QLatin1Char(':')))) ||
      (external && !QDir::isAbsolutePath(p_folderPath)))
    return fail(QStringLiteral("unavailable"), tr("The destination folder is unavailable."));
  if (!external && isNotebookReadOnly(p_notebookId))
    return fail(QStringLiteral("read_only"), tr("The notebook is read-only."));
  const auto folder = external ? p_folderPath : buildAbsolutePath(p_notebookId, p_folderPath);
  const auto availableName = [&]() {
    const QDir directory(folder);
    const QFileInfo desired(p_desiredName);
    const auto base = desired.completeBaseName();
    const auto extension =
        desired.suffix().isEmpty() ? QString() : QLatin1Char('.') + desired.suffix();
    // Match the core's suffix ceiling, but also reserve dangling link/junction names.
    for (int suffix = 0; suffix <= 10000; ++suffix) {
      const auto name = suffix == 0 ? p_desiredName
                                    : base + QLatin1Char('_') + QString::number(suffix) + extension;
      const QFileInfo candidate(directory.filePath(name));
      if (external && p_assets) {
        const QFileInfo assets(
            NoteArchiveAssets::folder(*this, {{}, candidate.absoluteFilePath()}));
        if (assets.exists() || assets.isSymbolicLink() || assets.isJunction())
          continue;
      }
      if (!candidate.exists() && !candidate.isSymbolicLink() && !candidate.isJunction())
        return name;
    }
    return QString();
  };
  NoteOperationRequest request;
  request.kind = NoteOperationKind::Create;
  request.notebookId = p_notebookId;
  request.relativePath = p_folderPath;
  request.name = p_exactName ? p_desiredName : availableName();
  if (request.name.isEmpty())
    return fail(QStringLiteral("invalid_name"), tr("Unable to choose a file name."));
  result.relativePath =
      p_folderPath.isEmpty() ? request.name : p_folderPath + QLatin1Char('/') + request.name;
  const QPointer<NotebookCoreService> self(this);
  if (!beforeFileMutation(request) || !self)
    return fail(QStringLiteral("cancelled"), tr("File creation was cancelled."));
  {
    NotebookIoGate::ScopedTryLock lock(*m_ioGate, p_notebookId, 50);
    if (!lock.isLocked())
      return fail(QStringLiteral("resource_busy"), tr("The notebook is busy. Try again shortly."));
    const auto path = QDir(folder).filePath(request.name);
    const QFileInfo before(path);
    if ((!external && isNotebookReadOnly(p_notebookId)) ||
        (!p_exactName && availableName() != request.name) || before.exists() ||
        before.isSymbolicLink() || before.isJunction())
      return fail(QStringLiteral("precondition_failed"), tr("The file destination changed."));
    if (p_assets && (p_exactName || p_assets->source.nodeId().notebookId != p_notebookId ||
                     !p_assets->validSources(*this)))
      return fail(QStringLiteral("asset_unavailable"),
                  tr("An archive asset is missing or unsafe."));
    bool reconcileRaw = false;
    if (p_exactName) {
      const QFileInfo folderInfo(folder);
      const auto canonicalFolder = folderInfo.canonicalFilePath();
      if (folder.isEmpty() || !folderInfo.isDir() || canonicalFolder.isEmpty())
        return fail(QStringLiteral("unavailable"), tr("The destination folder is unavailable."));
      // These paths bypass native CreateFile for missing indexed bodies. Check
      // every parent component as well as canonical notebook containment.
      for (QFileInfo part = folderInfo;; part = QFileInfo(part.absolutePath())) {
        if (part.isSymbolicLink() || part.isJunction())
          return fail(QStringLiteral("unavailable"), tr("The destination folder is unavailable."));
        if (part.isRoot())
          break;
      }
      if (!external) {
        const auto config = getNotebookConfig(p_notebookId);
        const auto type = config.value(QLatin1String(vxcore::kJsonKeyType)).toString();
        const auto root =
            QFileInfo(config.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString())
                .canonicalFilePath();
        const auto relative = QDir(root).relativeFilePath(canonicalFolder);
        if (root.isEmpty() || QDir::isAbsolutePath(relative) || relative == QLatin1String("..") ||
            relative.startsWith(QLatin1String("../")) ||
            (type != QLatin1String("bundled") && type != QLatin1String("raw")))
          return fail(QStringLiteral("unavailable"), tr("The destination folder is unavailable."));
        reconcileRaw = type == QLatin1String("raw");
        if (!reconcileRaw) {
          // Bundled children are a non-syncing metadata read. Preserve a missing
          // file's UUID and metadata rather than deleting/recreating its record.
          VxCoreError error = VXCORE_OK;
          const auto children = listFolderChildren(p_notebookId, p_folderPath, &error);
          if (error != VXCORE_OK)
            return fail(QStringLiteral("create_failed"),
                        QString::fromUtf8(vxcore_error_message(error)));
#ifdef Q_OS_WIN
          constexpr auto sensitivity = Qt::CaseInsensitive;
#else
          constexpr auto sensitivity = Qt::CaseSensitive;
#endif
          for (const auto &folder : children.m_folders) {
            if (folder.m_name.compare(request.name, sensitivity) == 0)
              return fail(QStringLiteral("precondition_failed"),
                          tr("The file destination changed."));
          }
          for (const auto &record : children.m_files) {
            const auto &name = record.m_name;
            if (name.compare(request.name, sensitivity) != 0)
              continue;
            const auto &id = record.m_id;
            if (name != request.name || id.isEmpty() || !result.nodeId.isEmpty())
              return fail(QStringLiteral("precondition_failed"),
                          tr("The file destination changed."));
            result.nodeId = id;
          }
        }
      }
    }
    if (external || reconcileRaw || !result.nodeId.isEmpty()) {
      QFile reservation(path);
      if (!reservation.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return fail(QStringLiteral("create_failed"), reservation.errorString());
      reservation.close();
      result.committed = true;
    } else {
      const auto error = commitFileMutation(request, &result);
      // A metadata-only empty create is not a saved body.
      result.saved = false;
      if (error != VXCORE_OK) {
        return fail(QStringLiteral("create_failed"),
                    QString::fromUtf8(vxcore_error_message(error)));
      }
    }
    const QFileInfo created(path);
    if (!created.isFile() || created.isSymbolicLink() || created.isJunction() ||
        created.size() != 0 ||
        (!external && !reconcileRaw &&
         (result.nodeId.isEmpty() ||
          getNodePathById(p_notebookId, result.nodeId) != result.relativePath))) {
      result.recoveryRequired = true;
      return fail(QStringLiteral("precondition_failed"),
                  tr("The created file needs recovery; its contents were not overwritten."));
    }
    const NodeIdentifier target{p_notebookId, result.relativePath};
    const auto rollback = qScopeGuard([&]() {
      if (p_assets && !result.saved)
        p_assets->rollback(*this, target);
    });
    QByteArray archiveBody;
    if (p_assets && !p_assets->stage(*this, target, path, archiveBody)) {
      result.recoveryRequired = true;
      return fail(QStringLiteral("asset_copy_failed"),
                  tr("Could not prepare the archive's assets."));
    }
    const auto &body = p_assets ? archiveBody : p_content;
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(body) != body.size() || !file.commit()) {
      result.recoveryRequired = true;
      return fail(QStringLiteral("write_failed"), file.errorString());
    }
    result.saved = true;
    if (reconcileRaw) {
      // Raw reads synchronize missing records away. Reconcile only after the
      // body is restored so a stored target UUID and its metadata survive.
      VxCoreError error = VXCORE_OK;
      const auto info = getFileInfo(p_notebookId, result.relativePath, &error);
      result.nodeId = info.value(QLatin1String(vxcore::kJsonKeyId)).toString();
      if (error != VXCORE_OK || result.nodeId.isEmpty() ||
          getNodePathById(p_notebookId, result.nodeId) != result.relativePath) {
        result.recoveryRequired = true;
        return fail(QStringLiteral("reconcile_failed"),
                    tr("The file was written, but its notebook identity needs recovery."));
      }
    }
  }
  if (!afterFileMutation(request))
    return fail(QStringLiteral("after_hook_failed"),
                tr("The file was written, but an after-create hook failed."));
  return result;
}

bool NotebookCoreService::deleteFile(const QString &p_notebookId, const QString &p_filePath) {
  if (!checkContext()) {
    return false;
  }

  // Build the operation event once; reused for both before- and after-hooks.
  NodeOperationEvent event;
  event.notebookId = p_notebookId;
  event.relativePath = p_filePath;
  event.isFolder = false;
  event.name = p_filePath.mid(p_filePath.lastIndexOf(QLatin1Char('/')) + 1);
  event.operation = QStringLiteral("delete");

  // Fire NodeBeforeDelete hook (cancellable).
  if (m_hookMgr) {
    if (m_hookMgr->doAction(HookNames::NodeBeforeDelete, event)) {
      return false;
    }
  }

  VxCoreError err = vxcore_node_delete(m_context, p_notebookId.toUtf8().constData(),
                                       p_filePath.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "deleteFile failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }

  // Fire NodeAfterDelete hook so subscribers (e.g. ViewAreaController) can
  // close any open view windows referencing the just-deleted file.
  if (m_hookMgr) {
    m_hookMgr->doAction(HookNames::NodeAfterDelete, event);
  }
  return true;
}

QJsonObject NotebookCoreService::getFileInfo(const QString &p_notebookId, const QString &p_filePath,
                                             VxCoreError *p_outErr) const {
  if (p_outErr) {
    *p_outErr = VXCORE_OK;
  }
  if (!checkContext()) {
    if (p_outErr) {
      *p_outErr = VXCORE_ERR_NOT_INITIALIZED;
    }
    return QJsonObject();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_node_get_config(m_context, p_notebookId.toUtf8().constData(),
                                           p_filePath.toUtf8().constData(), &json);
  if (p_outErr) {
    *p_outErr = err;
  }
  if (err != VXCORE_OK) {
    qWarning() << "getFileInfo failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonObject();
  }
  return parseJsonObjectFromCStr(json);
}

VxCoreError NotebookCoreService::getFileSize(const QString &p_notebookId, const QString &p_filePath,
                                             quint64 &p_outSize) const {
  p_outSize = 0;
  if (!checkContext()) {
    return VXCORE_ERR_NOT_INITIALIZED;
  }
  uint64_t size = 0;
  const auto error = vxcore_node_get_file_size(m_context, p_notebookId.toUtf8().constData(),
                                               p_filePath.toUtf8().constData(), &size);
  p_outSize = size;
  return error;
}

QJsonObject NotebookCoreService::getFileMetadata(const QString &p_notebookId,
                                                 const QString &p_filePath) const {
  if (!checkContext()) {
    return QJsonObject();
  }

  char *json = nullptr;
  VxCoreError err = vxcore_node_get_metadata(m_context, p_notebookId.toUtf8().constData(),
                                             p_filePath.toUtf8().constData(), &json);
  if (err != VXCORE_OK) {
    qWarning() << "getFileMetadata failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonObject();
  }
  return parseJsonObjectFromCStr(json);
}

bool NotebookCoreService::updateFileMetadata(const QString &p_notebookId, const QString &p_filePath,
                                             const QString &p_metadataJson) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_node_update_metadata(m_context, p_notebookId.toUtf8().constData(),
                                                p_filePath.toUtf8().constData(),
                                                p_metadataJson.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "updateFileMetadata failed:" << QString::fromUtf8(vxcore_error_message(err));
    return false;
  }
  return true;
}

bool NotebookCoreService::renameFile(const QString &p_notebookId, const QString &p_filePath,
                                     const QString &p_newName, QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  NoteOperationRequest request;
  request.kind = NoteOperationKind::Rename;
  request.notebookId = p_notebookId;
  request.relativePath = p_filePath;
  request.name = p_newName;
  if (!checkContext()) {
    if (p_error) {
      *p_error = tr("Notebook service context is not initialized.");
    }
    return false;
  }
  if (!beforeFileMutation(request)) {
    if (p_error) {
      *p_error = tr("Operation was cancelled by a plugin or hook.");
    }
    return false;
  }
  NoteOperationResult result;
  const VxCoreError err = commitFileMutation(request, &result);
  if (err != VXCORE_OK) {
    if (p_error) {
      const QString base =
          formatNodeOperationError(err, QStringLiteral("Rename file"), p_filePath, p_newName);
      *p_error = (!result.errorMessage.isEmpty() && !base.contains(result.errorMessage))
                     ? (base + QLatin1Char('\n') + result.errorMessage)
                     : base;
    }
    return false;
  }
  afterFileMutation(request);
  return true;
}

bool NotebookCoreService::beforeFileMutation(const NoteOperationRequest &p_request) {
  if (!m_hookMgr)
    return true;
  HookContext context;
  if (p_request.kind == NoteOperationKind::Rename) {
    NodeRenameEvent event;
    event.notebookId = p_request.notebookId;
    event.relativePath = p_request.relativePath;
    event.isFolder = false;
    event.oldName = p_request.relativePath.section(QLatin1Char('/'), -1);
    event.newName = p_request.name;
    const bool cancelled =
        m_hookMgr->doAction(HookNames::NodeBeforeRename, event.toVariantMap(), &context);
    return !cancelled && !context.hasFailed();
  }
  NodeOperationEvent event;
  event.notebookId = p_request.notebookId;
  event.relativePath = p_request.relativePath;
  event.isFolder = false;
  event.name = p_request.kind == NoteOperationKind::Create
                   ? p_request.name
                   : p_request.relativePath.section('/', -1);
  event.operation = p_request.kind == NoteOperationKind::Create ? QStringLiteral("create")
                                                                : QStringLiteral("delete");
  const bool cancelled =
      m_hookMgr->doAction(p_request.kind == NoteOperationKind::Create ? HookNames::NodeBeforeCreate
                                                                      : HookNames::NodeBeforeDelete,
                          event.toVariantMap(), &context);
  return !cancelled && !context.hasFailed();
}

bool NotebookCoreService::afterFileMutation(const NoteOperationRequest &p_request) {
  if (!m_hookMgr)
    return true;
  HookContext context;
  if (p_request.kind == NoteOperationKind::Rename) {
    NodeRenameEvent event;
    event.notebookId = p_request.notebookId;
    event.relativePath = p_request.relativePath;
    event.isFolder = false;
    event.oldName = p_request.relativePath.section(QLatin1Char('/'), -1);
    event.newName = p_request.name;
    m_hookMgr->doAction(HookNames::NodeAfterRename, event.toVariantMap(), &context);
    return !context.hasFailed();
  }
  NodeOperationEvent event;
  event.notebookId = p_request.notebookId;
  event.relativePath = p_request.relativePath;
  event.isFolder = false;
  event.name = p_request.kind == NoteOperationKind::Create
                   ? p_request.name
                   : p_request.relativePath.section('/', -1);
  event.operation = p_request.kind == NoteOperationKind::Create ? QStringLiteral("create")
                                                                : QStringLiteral("delete");
  m_hookMgr->doAction(p_request.kind == NoteOperationKind::Create ? HookNames::NodeAfterCreate
                                                                  : HookNames::NodeAfterDelete,
                      event.toVariantMap(), &context);
  return !context.hasFailed();
}

VxCoreError NotebookCoreService::commitFileMutation(const NoteOperationRequest &p_request,
                                                    NoteOperationResult *p_result) {
  if (!checkContext() || !p_result)
    return VXCORE_ERR_NOT_INITIALIZED;
  const auto notebook = p_request.notebookId.toUtf8();
  const auto path = p_request.relativePath.toUtf8();
  const bool guardedMetadata =
      bool(p_request.authorized) &&
      (p_request.kind == NoteOperationKind::Create || p_request.kind == NoteOperationKind::Rename);
  QString destination;
  if (guardedMetadata) {
    const auto parent = p_request.kind == NoteOperationKind::Create
                            ? p_request.relativePath
                            : p_request.relativePath.left(
                                  qMax(0, p_request.relativePath.lastIndexOf(QLatin1Char('/'))));
    destination = parent.isEmpty() ? p_request.name : parent + QLatin1Char('/') + p_request.name;
  }
  VxCoreError error = VXCORE_ERR_UNSUPPORTED;
  if (p_request.kind == NoteOperationKind::Create) {
    char *id = nullptr;
    error = vxcore_file_create(m_context, notebook.constData(), path.constData(),
                               p_request.name.toUtf8().constData(), &id);
    p_result->nodeId = cstrToQString(id);
  } else if (p_request.kind == NoteOperationKind::Rename) {
    error = vxcore_node_rename(m_context, notebook.constData(), path.constData(),
                               p_request.name.toUtf8().constData());
  } else if (p_request.kind == NoteOperationKind::Trash) {
    error = vxcore_node_trash(m_context, notebook.constData(), path.constData(),
                              &p_result->committed, &p_result->recoveryRequired);
  }
  if (error == VXCORE_OK) {
    p_result->committed = true;
    p_result->saved = true;
    if (guardedMetadata) {
      const auto id =
          p_request.kind == NoteOperationKind::Create ? p_result->nodeId : p_request.nodeId;
      // A native metadata-store write may fail after the filesystem changed.
      // Never advertise a stable identity/path that the index cannot resolve.
      if (!id.isEmpty() && getNodePathById(p_request.notebookId, id) != destination) {
        p_result->saved = false;
        p_result->recoveryRequired = true;
        p_result->relativePath = destination;
        error = VXCORE_ERR_INVALID_STATE;
      }
    }
  } else if (error == VXCORE_ERR_MUTATION_RECOVERY_REQUIRED ||
             error == VXCORE_ERR_INTENT_RECOVERY_REQUIRED) {
    // Neither an outstanding journal nor an occupied destination proves publication.
    p_result->committed = error == VXCORE_ERR_MUTATION_RECOVERY_REQUIRED;
    p_result->saved = false;
    p_result->recoveryRequired = true;
    if (guardedMetadata && p_result->committed)
      p_result->relativePath = destination;
  }
  return error;
}

bool NotebookCoreService::moveFile(const QString &p_notebookId, const QString &p_srcFilePath,
                                   const QString &p_destFolderPath, QString *p_error,
                                   const CommitGuard &p_guard, VxCoreError *p_result) {
  if (p_error) {
    p_error->clear();
  }
  if (!checkContext()) {
    if (p_error) {
      *p_error = tr("Notebook service context is not initialized.");
    }
    return false;
  }

  // Fire NodeBeforeMove hook (cancellable).
  if (m_hookMgr) {
    NodeOperationEvent event;
    event.notebookId = p_notebookId;
    event.relativePath = p_srcFilePath;
    event.isFolder = false;
    event.name = p_srcFilePath.mid(p_srcFilePath.lastIndexOf(QLatin1Char('/')) + 1);
    event.operation = QStringLiteral("move");
    if (!nodeHookAccepted(*m_hookMgr, HookNames::NodeBeforeMove, event, p_guard, p_result, false)) {
      if (p_error) {
        *p_error = tr("Operation was cancelled by a plugin or hook.");
      }
      return false;
    }
  }

  const auto err = commitGuarded(m_ioGate, p_notebookId, p_guard, p_result, [&] {
    const auto move = p_guard ? vxcore_node_move_managed : vxcore_node_move;
    return move(m_context, p_notebookId.toUtf8().constData(), p_srcFilePath.toUtf8().constData(),
                p_destFolderPath.toUtf8().constData());
  });
  if (err != VXCORE_OK) {
    const QString destDisplay = p_destFolderPath.isEmpty() ? QStringLiteral(".") : p_destFolderPath;
    const QString errDetail =
        formatNodeOperationError(err, QStringLiteral("Move file"), p_srcFilePath, destDisplay);
    if (p_error) {
      *p_error = errDetail;
    }
    qWarning() << "moveFile failed:" << errDetail;
    return false;
  }

  // Fire NodeAfterMove hook so subscribers (e.g. ViewAreaController) can
  // refresh open view windows to point at the new path.
  if (m_hookMgr) {
    const QString basename = p_srcFilePath.mid(p_srcFilePath.lastIndexOf(QLatin1Char('/')) + 1);
    QString newPath;
    if (p_destFolderPath.isEmpty() || p_destFolderPath == QStringLiteral(".")) {
      newPath = basename;
    } else {
      newPath = p_destFolderPath + QLatin1Char('/') + basename;
    }
    NodeMoveEvent moveEvent;
    moveEvent.notebookId = p_notebookId;
    moveEvent.oldRelativePath = p_srcFilePath;
    moveEvent.newRelativePath = newPath;
    moveEvent.isFolder = false;
    return nodeHookAccepted(*m_hookMgr, HookNames::NodeAfterMove, moveEvent, p_guard, p_result,
                            true);
  }
  return true;
}

QString NotebookCoreService::copyFile(const QString &p_notebookId, const QString &p_srcFilePath,
                                      const QString &p_destFolderPath, const QString &p_newName,
                                      QString *p_error) {
  if (p_error) {
    p_error->clear();
  }
  if (!checkContext()) {
    if (p_error) {
      *p_error = tr("Notebook service context is not initialized.");
    }
    return QString();
  }

  char *fileId = nullptr;
  VxCoreError err = vxcore_node_copy(
      m_context, p_notebookId.toUtf8().constData(), p_srcFilePath.toUtf8().constData(),
      p_destFolderPath.isEmpty() ? "." : p_destFolderPath.toUtf8().constData(),
      p_newName.toUtf8().constData(), &fileId);
  if (err != VXCORE_OK) {
    const QString destDisplay = p_destFolderPath.isEmpty() ? QStringLiteral(".") : p_destFolderPath;
    const QString errDetail =
        formatNodeOperationError(err, QStringLiteral("Copy file"), p_srcFilePath, destDisplay);
    if (p_error) {
      *p_error = errDetail;
    }
    qWarning() << "copyFile failed:" << errDetail;
    return QString();
  }
  return cstrToQString(fileId);
}

QString NotebookCoreService::importFile(const QString &p_notebookId, const QString &p_folderPath,
                                        const QString &p_externalFilePath) {
  if (!checkContext()) {
    return QString();
  }

  char *fileId = nullptr;
  VxCoreError err = vxcore_file_import(m_context, p_notebookId.toUtf8().constData(),
                                       p_folderPath.toUtf8().constData(),
                                       p_externalFilePath.toUtf8().constData(), &fileId);
  if (err != VXCORE_OK) {
    qWarning() << "importFile failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(fileId);
}
QString NotebookCoreService::importFolder(const QString &p_notebookId,
                                          const QString &p_destFolderPath,
                                          const QString &p_externalFolderPath,
                                          const QString &p_suffixAllowlist) {
  if (!checkContext()) {
    return QString();
  }

  char *folderId = nullptr;
  VxCoreError err = vxcore_folder_import(
      m_context, p_notebookId.toUtf8().constData(), p_destFolderPath.toUtf8().constData(),
      p_externalFolderPath.toUtf8().constData(),
      p_suffixAllowlist.isEmpty() ? nullptr : p_suffixAllowlist.toUtf8().constData(), &folderId);
  if (err != VXCORE_OK) {
    qWarning() << "importFolder failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(folderId);
}

bool NotebookCoreService::createTag(const QString &p_notebookId, const QString &p_tagName) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err = vxcore_tag_create(m_context, p_notebookId.toUtf8().constData(),
                                      p_tagName.toUtf8().constData());
  if (err != VXCORE_OK && err != VXCORE_ERR_ALREADY_EXISTS) {
    qWarning() << "createTag failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "tagName:" << p_tagName;
    return false;
  }
  return true;
}

bool NotebookCoreService::updateFileTags(const QString &p_notebookId, const QString &p_filePath,
                                         const QStringList &p_tags) {
  if (!checkContext()) {
    return false;
  }

  QJsonArray tagsArray;
  for (const auto &tag : p_tags) {
    tagsArray.append(tag);
  }
  QString tagsJson = QString::fromUtf8(QJsonDocument(tagsArray).toJson(QJsonDocument::Compact));

  VxCoreError err =
      vxcore_file_update_tags(m_context, p_notebookId.toUtf8().constData(),
                              p_filePath.toUtf8().constData(), tagsJson.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "updateFileTags failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "filePath:" << p_filePath;
    return false;
  }
  return true;
}

bool NotebookCoreService::updateNodeTimestamps(const QString &p_notebookId,
                                               const QString &p_nodePath, qint64 p_createdUtc,
                                               qint64 p_modifiedUtc) {
  if (!checkContext()) {
    return false;
  }

  VxCoreError err =
      vxcore_node_update_timestamps(m_context, p_notebookId.toUtf8().constData(),
                                    p_nodePath.toUtf8().constData(), p_createdUtc, p_modifiedUtc);
  if (err != VXCORE_OK) {
    qWarning() << "updateNodeTimestamps failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "nodePath:" << p_nodePath;
    return false;
  }
  return true;
}

bool NotebookCoreService::updateFileAttachments(const QString &p_notebookId,
                                                const QString &p_filePath,
                                                const QStringList &p_attachments) {
  if (!checkContext()) {
    return false;
  }

  QJsonArray attachArray;
  for (const auto &att : p_attachments) {
    attachArray.append(att);
  }
  QString attachJson = QString::fromUtf8(QJsonDocument(attachArray).toJson(QJsonDocument::Compact));

  VxCoreError err = vxcore_file_update_attachments(m_context, p_notebookId.toUtf8().constData(),
                                                   p_filePath.toUtf8().constData(),
                                                   attachJson.toUtf8().constData());
  if (err != VXCORE_OK) {
    qWarning() << "updateFileAttachments failed:" << QString::fromUtf8(vxcore_error_message(err))
               << "notebookId:" << p_notebookId << "filePath:" << p_filePath;
    return false;
  }
  return true;
}

QString NotebookCoreService::peekFile(const QString &p_notebookId, const QString &p_filePath,
                                      int p_maxChars) const {
  if (!checkContext()) {
    return QString();
  }

  char *content = nullptr;
  VxCoreError err =
      vxcore_file_peek(m_context, p_notebookId.toUtf8().constData(),
                       p_filePath.toUtf8().constData(), static_cast<size_t>(p_maxChars), &content);
  if (err != VXCORE_OK) {
    // Not found is expected for some files, don't warn
    if (err != VXCORE_ERR_NOT_FOUND) {
      qWarning() << "peekFile failed:" << QString::fromUtf8(vxcore_error_message(err));
    }
    return QString();
  }
  return cstrToQString(content);
}

QString NotebookCoreService::getAttachmentsFolder(const QString &p_notebookId,
                                                  const QString &p_filePath) const {
  if (!checkContext()) {
    return QString();
  }

  char *outPath = nullptr;
  VxCoreError err = vxcore_node_get_attachments_folder(m_context, p_notebookId.toUtf8().constData(),
                                                       p_filePath.toUtf8().constData(), &outPath);
  if (err != VXCORE_OK) {
    qWarning() << "getAttachmentsFolder failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QString();
  }
  return cstrToQString(outPath);
}

QJsonArray NotebookCoreService::listAttachments(const QString &p_notebookId,
                                                const QString &p_filePath) const {
  if (!checkContext()) {
    return QJsonArray();
  }

  char *outJson = nullptr;
  VxCoreError err = vxcore_node_list_attachments(m_context, p_notebookId.toUtf8().constData(),
                                                 p_filePath.toUtf8().constData(), &outJson);
  if (err != VXCORE_OK) {
    qWarning() << "listAttachments failed:" << QString::fromUtf8(vxcore_error_message(err));
    return QJsonArray();
  }
  return parseJsonArrayFromCStr(outJson);
}

// Private methods.
bool NotebookCoreService::checkContext() const {
  if (!m_context) {
    qWarning() << "NotebookCoreService: VxCore context not initialized";
    return false;
  }
  return true;
}

// Private helper methods.
QString NotebookCoreService::cstrToQString(char *p_str) {
  if (!p_str) {
    return QString();
  }
  QString result = QString::fromUtf8(p_str);
  vxcore_string_free(p_str);
  return result;
}

const char *NotebookCoreService::qstringToCStr(const QString &p_str) {
  if (p_str.isEmpty()) {
    return nullptr;
  }
  // Note: Returns pointer to temporary data. Only safe for immediate use.
  return p_str.toUtf8().constData();
}

QJsonObject NotebookCoreService::parseJsonObjectFromCStr(char *p_str) {
  if (!p_str) {
    return QJsonObject();
  }
  QJsonParseError error;
  QJsonDocument doc = QJsonDocument::fromJson(QByteArray(p_str), &error);
  vxcore_string_free(p_str);
  if (error.error != QJsonParseError::NoError) {
    qWarning() << "Failed to parse JSON object:" << error.errorString();
    return QJsonObject();
  }
  return doc.object();
}

QJsonArray NotebookCoreService::parseJsonArrayFromCStr(char *p_str) {
  if (!p_str) {
    return QJsonArray();
  }
  QJsonParseError error;
  QJsonDocument doc = QJsonDocument::fromJson(QByteArray(p_str), &error);
  vxcore_string_free(p_str);
  if (error.error != QJsonParseError::NoError) {
    qWarning() << "Failed to parse JSON array:" << error.errorString();
    return QJsonArray();
  }
  return doc.array();
}

NodeTransferCoreResult NotebookCoreService::parseNodeTransferResult(VxCoreError p_error,
                                                                    char *p_resultJson) const {
  NodeTransferCoreResult result;
  result.m_error = p_error;
  if (p_error != VXCORE_OK) {
    if (p_resultJson) {
      vxcore_string_free(p_resultJson);
    }
    result.m_errorMessage = contextErrorMessage(p_error);
    return result;
  }

  QJsonParseError parseError;
  const QJsonDocument document =
      QJsonDocument::fromJson(p_resultJson ? QByteArray(p_resultJson) : QByteArray(), &parseError);
  if (p_resultJson) {
    vxcore_string_free(p_resultJson);
  }
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    result.m_errorMessage =
        QStringLiteral("Invalid node transfer result: %1").arg(parseError.errorString());
    return result;
  }

  const QJsonObject object = document.object();
  const QString status = object.value(QStringLiteral("status")).toString();
  if (status == QLatin1String("copied")) {
    result.m_status = NodeTransferCoreResult::Status::Copied;
  } else if (status == QLatin1String("moved")) {
    result.m_status = NodeTransferCoreResult::Status::Moved;
  } else if (status == QLatin1String("copiedSourceRetained")) {
    result.m_status = NodeTransferCoreResult::Status::CopiedSourceRetained;
  } else if (status == QLatin1String("moveRecoveryRequired")) {
    result.m_status = NodeTransferCoreResult::Status::MoveRecoveryRequired;
    result.m_error = VXCORE_ERR_INVALID_STATE;
    result.m_errorMessage =
        QStringLiteral("Move destination is durable, but source recovery is required");
  } else {
    result.m_errorMessage = QStringLiteral("Invalid node transfer status: %1").arg(status);
    return result;
  }
  result.m_sourceNotebookId = object.value(QStringLiteral("sourceNotebookId")).toString();
  result.m_sourceRelativePath = object.value(QStringLiteral("sourceRelativePath")).toString();
  result.m_destinationNotebookId = object.value(QStringLiteral("destinationNotebookId")).toString();
  result.m_destinationRelativePath =
      object.value(QStringLiteral("destinationRelativePath")).toString();
  result.m_destinationNodeId = object.value(QStringLiteral("destinationNodeId")).toString();
  result.m_isFolder = object.value(QStringLiteral("isFolder")).toBool();
  const QJsonArray createdTags = object.value(QStringLiteral("createdTagPaths")).toArray();
  for (const auto &tag : createdTags) {
    if (tag.isString()) {
      result.m_createdTagPaths.append(tag.toString());
    }
  }
  result.m_resumeToken = object.value(QStringLiteral("resumeToken")).toObject();
  result.m_eventBatchId = object.value(QStringLiteral("eventBatchId")).toString();
  return result;
}

QString NotebookCoreService::contextErrorMessage(VxCoreError p_error) const {
  const char *message = nullptr;
  if (m_context && vxcore_context_get_last_error(m_context, &message) == VXCORE_OK && message &&
      *message) {
    return QString::fromUtf8(message);
  }
  return QString::fromUtf8(vxcore_error_message(p_error));
}

QString NotebookCoreService::formatNodeOperationError(VxCoreError p_error,
                                                      const QString &p_operation,
                                                      const QString &p_srcPath,
                                                      const QString &p_destOrName) const {
  const QString codeMsg = QString::fromUtf8(vxcore_error_message(p_error));
  QStringList lines;
  if (!p_destOrName.isEmpty()) {
    lines.append(QStringLiteral("%1: %2 -> %3").arg(p_operation, p_srcPath, p_destOrName));
  } else if (!p_srcPath.isEmpty()) {
    lines.append(QStringLiteral("%1: %2").arg(p_operation, p_srcPath));
  }
  lines.append(QStringLiteral("Error: %1 (%2)").arg(codeMsg).arg(static_cast<int>(p_error)));
  const char *detail = nullptr;
  if (m_context && vxcore_context_get_last_error(m_context, &detail) == VXCORE_OK && detail &&
      *detail) {
    const QString detailStr = QString::fromUtf8(detail);
    if (detailStr != QStringLiteral("No error") && detailStr != codeMsg) {
      lines.append(QStringLiteral("Detail: %1").arg(detailStr));
    }
  }
  return lines.join(QLatin1Char('\n'));
}

namespace {
QString noteLinkText(VxCoreUtf8View p_text) {
  return p_text.size ? QString::fromUtf8(p_text.data, static_cast<qsizetype>(p_text.size))
                     : QString();
}

NoteLinkLocation noteLinkLocation(const VxCoreNoteLinkLocationView &p_view) {
  NoteLinkLocation result;
  result.targetId = noteLinkText(p_view.target_id);
  result.node = {noteLinkText(p_view.notebook_id), noteLinkText(p_view.path)};
  result.pendingTransferId = noteLinkText(p_view.pending_transfer_id);
  switch (p_view.status) {
  case VXCORE_NOTE_LINK_UNIQUE:
    result.status = p_view.is_folder ? NoteLinkStatus::Unsupported : NoteLinkStatus::Unique;
    break;
  case VXCORE_NOTE_LINK_UNAVAILABLE:
    result.status = NoteLinkStatus::Unavailable;
    break;
  case VXCORE_NOTE_LINK_AMBIGUOUS:
    result.status = NoteLinkStatus::Ambiguous;
    break;
  case VXCORE_NOTE_LINK_PENDING_MOVE:
    result.status = NoteLinkStatus::PendingMove;
    break;
  case VXCORE_NOTE_LINK_RECOVERY_ERROR:
    result.status = NoteLinkStatus::RecoveryError;
    break;
  }
  return result;
}
} // namespace

bool NotebookCoreService::registerNoteLinkExtractor(const QString &p_fileTypeName,
                                                    VxCoreNoteLinkExtractorFn p_extractor,
                                                    void *p_userData) const {
  return vxcore_note_links_register_extractor(m_context, p_fileTypeName.toUtf8().constData(),
                                              p_extractor, p_userData) == VXCORE_OK;
}

bool NotebookCoreService::isNoteLinkTrackable(const QString &p_relativePath) const {
  return vxcore_note_links_is_trackable_path(m_context, p_relativePath.toUtf8().constData()) != 0;
}

VxCoreError
NotebookCoreService::parseNoteLinksForType(const QString &p_fileTypeName, const QByteArray &p_utf8,
                                           VxCoreNoteLinkParseResult **p_outResult) const {
  return vxcore_note_links_parse_for_type(m_context, p_fileTypeName.toUtf8().constData(),
                                          p_utf8.constData(), static_cast<size_t>(p_utf8.size()),
                                          p_outResult);
}

QVector<NoteLinkBinding> NotebookCoreService::noteLinkBindings(const NodeIdentifier &p_source,
                                                               const QString &p_sourceId,
                                                               QString *p_error) const {
  if (p_error)
    p_error->clear();
  VxCoreNoteLinkBindings *raw = nullptr;
  const auto error = vxcore_note_links_get_bindings(
      m_context, p_source.notebookId.toUtf8().constData(),
      p_source.relativePath.toUtf8().constData(), p_sourceId.toUtf8().constData(), &raw);
  const std::unique_ptr<VxCoreNoteLinkBindings, decltype(&vxcore_note_link_bindings_free)> owner(
      raw, vxcore_note_link_bindings_free);
  if (error != VXCORE_OK) {
    if (p_error)
      *p_error = QString::fromUtf8(vxcore_error_message(error));
    return {};
  }
  QVector<NoteLinkBinding> result;
  const auto *view = vxcore_note_link_bindings_view(raw);
  result.reserve(static_cast<qsizetype>(view->count));
  for (size_t i = 0; i < view->count; ++i)
    result.append({noteLinkText(view->bindings[i].url), noteLinkText(view->bindings[i].target_id)});
  return result;
}

NoteLinkLocation NotebookCoreService::resolveNoteLink(const QString &p_targetId) const {
  VxCoreNoteLinkLocation *raw = nullptr;
  const auto error = vxcore_note_links_resolve(m_context, p_targetId.toUtf8().constData(), &raw);
  const std::unique_ptr<VxCoreNoteLinkLocation, decltype(&vxcore_note_link_location_free)> owner(
      raw, vxcore_note_link_location_free);
  if (error != VXCORE_OK) {
    NoteLinkLocation result;
    result.targetId = p_targetId;
    result.status = error == VXCORE_ERR_UNSUPPORTED ? NoteLinkStatus::Unsupported
                                                    : NoteLinkStatus::RecoveryError;
    result.error = QString::fromUtf8(vxcore_error_message(error));
    return result;
  }
  return noteLinkLocation(*vxcore_note_link_location_view(raw));
}

QVector<NoteLinkRow> NotebookCoreService::queryNoteLinks(const QString &p_nodeId, bool p_incoming,
                                                         QString *p_error) const {
  if (p_error)
    p_error->clear();
  VxCoreNoteLinkQueryResult *raw = nullptr;
  const auto error =
      vxcore_note_links_query(m_context, p_nodeId.toUtf8().constData(), p_incoming, &raw);
  const std::unique_ptr<VxCoreNoteLinkQueryResult, decltype(&vxcore_note_link_query_result_free)>
      owner(raw, vxcore_note_link_query_result_free);
  if (error != VXCORE_OK) {
    if (p_error) {
      *p_error = error == VXCORE_ERR_DATABASE
                     ? tr("Failed to query the links database. Please rebuild the notebook "
                          "database from JSON metadata.")
                     : QString::fromUtf8(vxcore_error_message(error));
    }
    return {};
  }
  QVector<NoteLinkRow> result;
  const auto *view = vxcore_note_link_query_result_view(raw);
  result.reserve(static_cast<qsizetype>(view->count));
  for (size_t i = 0; i < view->count; ++i) {
    const auto &edge = view->edges[i];
    NoteLinkRow row;
    row.sourceId = noteLinkText(edge.source_id);
    row.source = {noteLinkText(edge.source_notebook_id), noteLinkText(edge.source_path)};
    row.url = noteLinkText(edge.url);
    row.target = noteLinkLocation(edge.target);
    row.targetId = row.target.targetId;
    result.append(std::move(row));
  }
  return result;
}

PreparedNoteLinkRefresh::~PreparedNoteLinkRefresh() { vxcore_note_links_free_refresh(m_handle); }

VxCoreError PreparedNoteLinkRefresh::execute() {
  return vxcore_note_links_execute_refresh(m_handle);
}

std::unique_ptr<PreparedNoteLinkRefresh> NotebookCoreService::prepareNoteLinkRefresh(
    const QString &p_notebookId, const QStringList &p_deferredSourceIds, QString *p_error) const {
  if (p_error)
    p_error->clear();
  QVector<QByteArray> ids;
  ids.reserve(p_deferredSourceIds.size());
  for (const auto &id : p_deferredSourceIds)
    ids.append(id.toUtf8());
  QVector<const char *> pointers;
  pointers.reserve(ids.size());
  for (const auto &id : ids)
    pointers.append(id.constData());
  auto operation = std::make_unique<PreparedNoteLinkRefresh>();
  operation->m_context = m_context;
  const auto error = vxcore_note_links_prepare_refresh(
      m_context, p_notebookId.toUtf8().constData(), pointers.constData(),
      static_cast<size_t>(pointers.size()), &operation->m_handle);
  if (error != VXCORE_OK) {
    if (p_error)
      *p_error = QString::fromUtf8(vxcore_error_message(error));
    return {};
  }
  return operation;
}

NoteLinkRefreshSummary
NotebookCoreService::completeNoteLinkRefresh(PreparedNoteLinkRefresh &p_operation) const {
  NoteLinkRefreshSummary summary;
  if (p_operation.m_context != m_context) {
    summary.error = VXCORE_ERR_INVALID_STATE;
    return summary;
  }
  VxCoreNoteLinkRefreshResult *raw = nullptr;
  summary.error = vxcore_note_links_complete_refresh(m_context, p_operation.m_handle, &raw);
  const std::unique_ptr<VxCoreNoteLinkRefreshResult,
                        decltype(&vxcore_note_link_refresh_result_free)>
      owner(raw, vxcore_note_link_refresh_result_free);
  if (const auto *view = vxcore_note_link_refresh_result_view(raw)) {
    summary.scanned = static_cast<qsizetype>(view->count);
    for (size_t i = 0; i < view->count; ++i) {
      const auto &entry = view->entries[i];
      summary.changed += entry.changed != 0;
      summary.deferred += entry.deferred != 0;
      summary.unavailable += static_cast<qsizetype>(entry.unavailable_count);
      if (summary.error == VXCORE_OK && entry.error != VXCORE_OK)
        summary.error = entry.error;
    }
  }
  return summary;
}

VxCoreError NotebookCoreService::pendingNodeTransfer(const QString &p_notebookId,
                                                     const QString &p_nodeId,
                                                     QJsonObject &p_outResumeToken) const {
  p_outResumeToken = {};
  char *raw = nullptr;
  const auto error = vxcore_node_transfer_get_pending(m_context, p_notebookId.toUtf8().constData(),
                                                      p_nodeId.toUtf8().constData(), &raw);
  const std::unique_ptr<char, decltype(&vxcore_string_free)> owner(raw, vxcore_string_free);
  if (error != VXCORE_OK)
    return error;
  QJsonParseError parseError;
  const auto document = QJsonDocument::fromJson(QByteArray(raw), &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject())
    return VXCORE_ERR_INVALID_STATE;
  p_outResumeToken = document.object();
  return VXCORE_OK;
}

QVector<NoteLinkBinding> NotebookCoreService::bindNoteLinkSnapshot(
    const NodeIdentifier &p_source, const QString &p_sourceId, const QByteArray &p_utf8,
    const QByteArray &p_knownBindings, QString *p_error) const {
  if (p_error)
    p_error->clear();
  VxCoreNoteLinkBindings *raw = nullptr;
  const auto error = vxcore_note_links_bind_snapshot(
      m_context, p_source.notebookId.toUtf8().constData(),
      p_source.relativePath.toUtf8().constData(), p_sourceId.toUtf8().constData(),
      p_utf8.constData(), static_cast<size_t>(p_utf8.size()), p_knownBindings.constData(), &raw);
  const std::unique_ptr<VxCoreNoteLinkBindings, decltype(&vxcore_note_link_bindings_free)> owner(
      raw, vxcore_note_link_bindings_free);
  if (error != VXCORE_OK) {
    if (p_error)
      *p_error = QString::fromUtf8(vxcore_error_message(error));
    return {};
  }
  QVector<NoteLinkBinding> result;
  const auto *view = vxcore_note_link_bindings_view(raw);
  result.reserve(static_cast<qsizetype>(view->count));
  for (size_t i = 0; i < view->count; ++i)
    result.append({noteLinkText(view->bindings[i].url), noteLinkText(view->bindings[i].target_id)});
  return result;
}

bool NotebookCoreService::syncNoteLinks(const NodeIdentifier &p_source, const QString &p_sourceId,
                                        const QByteArray &p_utf8, const QByteArray &p_knownBindings,
                                        bool p_draftIsComplete, bool *p_changed,
                                        QString *p_error) const {
  if (p_changed)
    *p_changed = false;
  if (p_error)
    p_error->clear();
  int changed = 0;
  const auto error = vxcore_note_links_sync_file(
      m_context, p_source.notebookId.toUtf8().constData(),
      p_source.relativePath.toUtf8().constData(), p_sourceId.toUtf8().constData(),
      p_utf8.constData(), static_cast<size_t>(p_utf8.size()), p_knownBindings.constData(),
      p_draftIsComplete ? 1 : 0, &changed);
  if (error != VXCORE_OK) {
    if (p_error)
      *p_error = QString::fromUtf8(vxcore_error_message(error));
    return false;
  }
  if (p_changed)
    *p_changed = changed != 0;
  return true;
}
