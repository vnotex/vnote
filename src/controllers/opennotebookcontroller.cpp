#include "opennotebookcontroller.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QUuid>
#include <QtConcurrentRun>
#include <memory>
#include <utility>

#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/synccredentialsstore.h>
#include <core/services/syncservice.h>
#include <core/storageownership.h>
#include <utils/fileutils2.h>
#include <utils/pathutils.h>

#include <sync/sync_json_keys.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore.h>
#include <vxcore/vxcore_types.h>

using namespace vnotex;

namespace {

// Helper: extract the leaf notebook name from the just-cloned config.json so
// the cloneFinished signal can carry a human-readable name. Returns empty on
// any error -- callers should treat as advisory only.
QString notebookNameFromConfig(NotebookCoreService *p_svc, const QString &p_notebookId) {
  if (!p_svc || p_notebookId.isEmpty()) {
    return QString();
  }
  const QJsonObject cfg = p_svc->getNotebookConfig(p_notebookId);
  return cfg.value(QLatin1String(vxcore::kJsonKeyName)).toString();
}

bool isOwnedClone(const QString &p_root, const QString &p_marker, const QByteArray &p_owner) {
  const QFileInfo root(p_root);
  const QFileInfo marker(QDir(p_root).filePath(p_marker));
  if (!root.isDir() || root.isSymLink() || marker.isSymLink() ||
      QFileInfo(marker.absolutePath()).isSymLink() ||
      QDir::cleanPath(marker.canonicalFilePath()) !=
          QDir::cleanPath(QDir(root.canonicalFilePath()).filePath(p_marker))) {
    return false;
  }
  QFile file(marker.absoluteFilePath());
  return file.open(QIODevice::ReadOnly) && file.size() == p_owner.size() &&
         file.readAll() == p_owner;
}

bool markOwnedClone(const QString &p_root, const QString &p_marker, const QByteArray &p_owner) {
  const QDir metadata(QDir(p_root).filePath(QStringLiteral("vx_notebook")));
  const auto folder = metadata.filePath(QStringLiteral("vx_transfer"));
  if (QFileInfo(folder).isSymLink() ||
      (!QDir(folder).exists() && !metadata.mkdir(QStringLiteral("vx_transfer"))) ||
      QDir::cleanPath(QFileInfo(folder).canonicalFilePath()) !=
          QDir::cleanPath(QDir(QFileInfo(p_root).canonicalFilePath())
                              .filePath(QStringLiteral("vx_notebook/vx_transfer")))) {
    return false;
  }
  QFile file(QDir(p_root).filePath(p_marker));
  if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
    return false;
  }
  const bool written = file.write(p_owner) == p_owner.size() && file.flush();
  file.close();
  return written && isOwnedClone(p_root, p_marker, p_owner);
}

void removeCloneMarker(const QString &p_root, const QString &p_marker, const QByteArray &p_owner) {
  if (isOwnedClone(p_root, p_marker, p_owner)) {
    QFile::remove(QDir(p_root).filePath(p_marker));
  }
}

// Helper: tear down a notebook root that the controller CREATED (never an
// existing user dir). Mirrors NewNotebookController::bootstrapSync rollback
// (newnotebookcontroller.cpp:266-279) verbatim: 20 x 100ms QDir::removeRecursively
// retries to dodge the Windows libgit2 file-handle race.
void teardownCreatedDir(const QString &p_dir, const QString &p_marker, const QByteArray &p_owner) {
  if (p_dir.isEmpty()) {
    return;
  }
  QDir dir(p_dir);
  if (!dir.exists()) {
    return;
  }
  for (int attempt = 0; attempt < 20 && dir.exists(); ++attempt) {
    if (!isOwnedClone(p_dir, p_marker, p_owner)) {
      qWarning() << "OpenNotebookController: clone ownership changed; preserving destination";
      return;
    }
    if (dir.removeRecursively()) {
      break;
    }
    QThread::msleep(100);
  }
  if (dir.exists()) {
    qWarning() << "OpenNotebookController: failed to remove created dir after retries:" << p_dir;
  }
}

// Helper: convert a free-form vxcore error message into a user-facing
// sentence. Strips trailing newlines so the dialog renders cleanly.
QString trimDiagnostic(QString p_msg) {
  while (p_msg.endsWith(QLatin1Char('\n')) || p_msg.endsWith(QLatin1Char(' '))) {
    p_msg.chop(1);
  }
  return p_msg;
}

} // namespace

struct OpenNotebookController::Clone {
  std::unique_ptr<VxCoreSyncCancellation, decltype(&vxcore_sync_free_cancellation)> token{
      vxcore_sync_create_cancellation(), vxcore_sync_free_cancellation};
  QFutureWatcher<void> worker;
  bool cancelled = false;

  // The worker owns these from dispatch until completion or a shutdown join.
  QString stagingDir;
  QString downloadedId;
  VxCoreError error = VXCORE_OK;

  // Only a successful rename gives us authority to roll back a final root.
  QString finalDir;
  QString marker;
  QByteArray owner;
  QMetaObject::Connection enableConnection;

  void keepRoot() {
    removeCloneMarker(finalDir, marker, owner);
    finalDir.clear();
  }

  // Only an acknowledged close permits destructive rollback of a published
  // notebook. A hook may veto it, or session persistence may fail.
  void rollback(NotebookCoreService &p_notebooks, QString &p_error) {
    QString reason;
    const auto root = p_notebooks.getNotebookConfig(downloadedId)
                          .value(QLatin1String(vxcore::kJsonKeyRootFolder))
                          .toString();
    if (root.isEmpty() || QDir(root) != QDir(finalDir) ||
        !p_notebooks.closeNotebook(downloadedId, &reason)) {
      p_error +=
          tr("\nCould not close the downloaded notebook. Its files were kept at %1.").arg(finalDir);
      if (!reason.isEmpty()) {
        p_error += QLatin1Char('\n') + reason;
      }
      qWarning() << "OpenNotebookController: failed to roll back notebook at" << finalDir;
      keepRoot();
      return;
    }
    discardRoot();
  }

  void discardRoot() {
    teardownCreatedDir(finalDir, marker, owner);
    finalDir.clear();
  }

  ~Clone() {
    // SyncService can shut down without delivering enableFinished. The
    // registered notebook is already published; only retire our marker.
    if (!finalDir.isEmpty()) {
      removeCloneMarker(finalDir, marker, owner);
    }
  }
};

OpenNotebookController::OpenNotebookController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {
  // T22: enable cross-thread marshalling of cloneFinished's struct payload.
  // qRegisterMetaType is idempotent so multiple controller instances are safe.
  qRegisterMetaType<CloneAndOpenResult>("vnotex::CloneAndOpenResult");
  qRegisterMetaType<CloneAndOpenResult>("CloneAndOpenResult");
  connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this,
          &OpenNotebookController::resetClone);
}

OpenNotebookController::~OpenNotebookController() { resetClone(); }

OpenNotebookValidationResult
OpenNotebookController::validateRootFolder(const QString &p_path, bool p_expandEnvVars) const {
  OpenNotebookValidationResult result;
  QString rootFolderPath = p_path.trimmed();

  // Check if path is provided.
  if (rootFolderPath.isEmpty()) {
    result.valid = false;
    result.message = tr("Please specify a folder path.");
    return result;
  }

  if (p_expandEnvVars) {
    QString unresolvedVar;
    rootFolderPath = PathUtils::expandPath(rootFolderPath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.valid = false;
      result.message = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }

  // Check if path is legal.
  if (!PathUtils::isLegalPath(rootFolderPath)) {
    result.valid = false;
    result.message = tr("Please specify a valid folder path.");
    return result;
  }

  // Check if path exists and is a directory.
  QFileInfo finfo(rootFolderPath);
  if (!finfo.exists()) {
    result.valid = false;
    result.message = tr("The specified folder does not exist.");
    return result;
  }

  if (!finfo.isDir()) {
    result.valid = false;
    result.message = tr("The specified path is not a folder.");
    return result;
  }

  // Check for duplicate notebook with same root folder via NotebookService.
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (notebookService) {
    QJsonArray notebooks = notebookService->listNotebooks();
    for (const auto &nb : notebooks) {
      QJsonObject nbObj = nb.toObject();
      QString existingPath = nbObj.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
      if (QDir(existingPath) == QDir(rootFolderPath)) {
        QString existingName = nbObj.value(QLatin1String(vxcore::kJsonKeyName)).toString();
        result.valid = false;
        result.message = tr("This notebook (%1) is already open.").arg(existingName);
        return result;
      }
    }
  }

  return result;
}

OpenNotebookResult OpenNotebookController::openNotebook(const OpenNotebookInput &p_input) {
  OpenNotebookResult result;

  // Validate first.
  OpenNotebookValidationResult validation =
      validateRootFolder(p_input.rootFolderPath, p_input.expandRootFolderPath);
  if (!validation.valid) {
    result.success = false;
    result.errorMessage = validation.message;
    return result;
  }

  // Get NotebookService.
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!notebookService) {
    result.success = false;
    result.errorMessage = tr("NotebookService not available.");
    return result;
  }

  // T23: Route through openNotebookEx so the readOnly flag (default false)
  // reaches vxcore. Existing callers that leave readOnly default produce the
  // identical byte sequence ("{}") that openNotebook(path) -> openNotebookEx
  // back-compat shim would emit, so no behavior change for legacy paths.
  const QString optionsJson =
      p_input.readOnly ? QStringLiteral("{\"readOnly\":true}") : QStringLiteral("{}");
  QString rootFolderPath = p_input.rootFolderPath.trimmed();
  if (p_input.expandRootFolderPath && !rootFolderPath.isEmpty()) {
    QString unresolvedVar;
    rootFolderPath = PathUtils::expandPath(rootFolderPath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.success = false;
      result.errorMessage = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }
  QString notebookId = notebookService->openNotebookEx(rootFolderPath, optionsJson);

  if (notebookId.isEmpty()) {
    result.success = false;
    result.errorMessage = tr("Failed to open notebook from (%1). "
                             "The folder may not be a valid VNote notebook.")
                              .arg(p_input.rootFolderPath);
    return result;
  }

  // Get notebook name from config for display.
  result.notebookName = notebookNameFromConfig(notebookService, notebookId);

  result.success = true;
  result.notebookId = notebookId;
  return result;
}

CloneAndOpenValidationResult
OpenNotebookController::validateCloneInput(const CloneAndOpenInput &p_input) const {
  CloneAndOpenValidationResult result;

  const auto &credentials = p_input.syncSettings.m_credentials;
  const bool suppliedCredentials =
      !credentials.m_username.isEmpty() || !credentials.m_secret.isEmpty();
  const auto message = validateSyncSettings(p_input.syncSettings, suppliedCredentials);
  if (!message.isEmpty()) {
    return {false, message};
  }

  QString finalDir = p_input.finalDestDir.trimmed();
  if (finalDir.isEmpty()) {
    result.valid = false;
    result.message = tr("Local root folder path must not be empty.");
    return result;
  }
  if (p_input.expandFinalDestDir) {
    QString unresolvedVar;
    finalDir = PathUtils::expandPath(finalDir, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.valid = false;
      result.message = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }
  if (!PathUtils::isLegalPath(finalDir)) {
    result.valid = false;
    result.message = tr("Local root folder path is not valid.");
    return result;
  }

  const QFileInfo finalInfo(finalDir);
  if (finalInfo.exists() || finalInfo.isSymLink()) {
    return {false, tr("Local root folder must not already exist.")};
  }
  const QFileInfo parentInfo(finalInfo.absolutePath());
  if (!parentInfo.exists() || !parentInfo.isDir() || !parentInfo.isWritable()) {
    return {false, tr("Parent folder of destination must exist and be writable.")};
  }

  // Duplicate-open guard against the resolved final dir.
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (notebookService) {
    const QJsonArray notebooks = notebookService->listNotebooks();
    for (const auto &nb : notebooks) {
      const QJsonObject nbObj = nb.toObject();
      const QString existingPath =
          nbObj.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
      if (QDir(existingPath) == QDir(finalDir)) {
        const QString existingName = nbObj.value(QLatin1String(vxcore::kJsonKeyName)).toString();
        result.valid = false;
        result.message =
            tr("A notebook (%1) is already open at this destination.").arg(existingName);
        return result;
      }
    }
  }

  return result;
}

void OpenNotebookController::cloneAndOpen(const CloneAndOpenInput &p_input) {
  if (m_clone) {
    CloneAndOpenResult result;
    result.errorMessage = tr("A remote notebook is already being opened.");
    emit cloneFinished(result);
    return;
  }
  const auto postError = [this](const QString &message) {
    CloneAndOpenResult result;
    result.errorMessage = message;
    QMetaObject::invokeMethod(
        this, [this, result]() { emit cloneFinished(result); }, Qt::QueuedConnection);
  };
  const auto validation = validateCloneInput(p_input);
  if (!validation.valid) {
    postError(validation.message);
    return;
  }

  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!notebookService) {
    postError(tr("NotebookService not available."));
    return;
  }
  // Resolve services before dispatch; anonymous downloads need no vault access.
  const bool needsSync = !p_input.syncSettings.m_credentials.m_secret.isEmpty();
  if (needsSync && (!m_services.get<SyncService>() || !m_services.get<SyncCredentialsStore>())) {
    postError(tr("Sync services not available; cannot save credentials."));
    return;
  }

  QString expandedFinalDir = p_input.finalDestDir.trimmed();
  if (p_input.expandFinalDestDir && !expandedFinalDir.isEmpty()) {
    QString unresolvedVar;
    expandedFinalDir = PathUtils::expandPath(expandedFinalDir, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      postError(tr("Environment variable '%1' is not defined.").arg(unresolvedVar));
      return;
    }
  }
  const QString finalDir = QFileInfo(expandedFinalDir).absoluteFilePath();
  // libgit2 needs headroom for nested repository paths on Windows. Do not repeat
  // the destination name in this temporary sibling. Exclusive mkdir claims it.
  const auto stagingDir = QDir(QFileInfo(finalDir).absolutePath())
                              .filePath(QStringLiteral(".tmp.vnote-clone-pending-") +
                                        QUuid::createUuid().toString(QUuid::Id128).left(16));

  // Native admission at open time would be too late for both the download
  // and the rename. These claims belong to the desktop, not to the dialog.
  auto *ownership = m_services.get<StorageOwnership>();
  if (ownership && (!ownership->reserveRoot(finalDir) || !ownership->reserveRoot(stagingDir))) {
    postError(tr("The destination is in use by another VNote process."));
    return;
  }
  auto clone = std::make_shared<Clone>();
  if (!clone->token) {
    postError(tr("Could not start the notebook download."));
    return;
  }
  // Exclusive mkdir, not mkpath: never adopt an existing staging directory.
  // WebDAV requires an empty target, so defer the marker until after download.
  if (!QDir().mkdir(stagingDir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner)) {
    postError(tr("Failed to create staging directory."));
    return;
  }
  clone->stagingDir = stagingDir;
  m_clone = std::move(clone);

  SyncSettings settings = p_input.syncSettings;
  settings.m_remoteUrl = canonicalSyncRemoteUrl(settings);
  QJsonObject configObj;
  configObj[QLatin1String(vxcore::kJsonKeyBackend)] = settings.m_backend;
  configObj[QLatin1String(vxcore::kJsonKeyRemoteUrl)] = settings.m_remoteUrl;
  configObj[QLatin1String(vxcore::kJsonKeyAutoSyncEnabled)] = p_input.autoSyncEnabled;
  if (settings.m_ignoreTlsErrors) {
    configObj[QLatin1String(vxcore::kJsonKeyIgnoreTlsErrors)] = true;
  }
  const QString configJson =
      QString::fromUtf8(QJsonDocument(configObj).toJson(QJsonDocument::Compact));
  const QString credentialsJson =
      needsSync ? syncCredentialsJson(settings.m_credentials) : QString();
  const bool autoSyncEnabled = p_input.autoSyncEnabled;

  // Progress is synchronous: a listener can cancel or close the dialog here.
  const QPointer<OpenNotebookController> guard(this);
  emit cloneProgressUpdated(0, 100, tr("Cloning..."));
  if (!guard || !m_clone) {
    return;
  }

  // Queue publication separately from the watcher's event so completion can
  // safely retire the watcher. The worker never waits for this callback.
  auto *download = m_clone.get();
  connect(
      &download->worker, &QFutureWatcher<void>::finished, this,
      [this, finalDir, settings, autoSyncEnabled]() {
        finishDownload(finalDir, settings, autoSyncEnabled);
      },
      Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
  download->worker.setFuture(QtConcurrent::run([download, notebookService, configJson,
                                                credentialsJson]() {
    download->downloadedId = notebookService->downloadNotebookFromUrl(
        download->stagingDir, configJson, credentialsJson, download->token.get(), download->error);
    if (download->error != VXCORE_OK) {
      FileUtils2::removeStagingDir(download->stagingDir, nullptr);
      download->stagingDir.clear();
    }
  }));
}

void OpenNotebookController::finishDownload(const QString &p_finalDir,
                                            const SyncSettings &p_settings,
                                            bool p_autoSyncEnabled) {
  if (!m_clone) {
    return; // aboutToQuit already drained the download.
  }
  const auto op = m_clone;
  auto &clone = *op;
  const QPointer<OpenNotebookController> guard(this);
  if (!clone.cancelled && clone.error == VXCORE_OK) {
    // Last cancellation point. The validated tree is still private and no
    // notebook or credential callbacks have run.
    emit cloneProgressUpdated(90, 100, tr("Opening downloaded notebook..."));
    if (!guard || m_clone != op) {
      return;
    }
  }
  clone.token.reset();
  const auto fail = [this](const QString &message) {
    CloneAndOpenResult result;
    result.errorMessage = message;
    finishClone(result);
  };
  if (clone.cancelled || clone.error == VXCORE_ERR_CANCELLED) {
    fail(tr("Clone cancelled by user."));
    return;
  }
  if (clone.error != VXCORE_OK) {
    fail(tr("Failed to clone remote notebook. "
            "Verify the URL is reachable, the credentials (if any) are valid, "
            "and the remote is an actual VNote notebook."));
    return;
  }

  clone.owner = QUuid::createUuid().toString(QUuid::WithoutBraces).toLatin1();
  clone.marker =
      QStringLiteral("vx_notebook/vx_transfer/.clone-owner-") + QString::fromLatin1(clone.owner);
  if (!markOwnedClone(clone.stagingDir, clone.marker, clone.owner)) {
    fail(tr("Could not record ownership of the downloaded notebook."));
    return;
  }
  const QFileInfo destination(p_finalDir);
  if (destination.exists() || destination.isSymLink() ||
      !QDir().rename(clone.stagingDir, p_finalDir)) {
    fail(tr("Failed to move cloned notebook into the destination."));
    return;
  }
  clone.stagingDir.clear();
  clone.finalDir = p_finalDir;

  // Registration and both lifecycle hooks belong to the desktop owner.
  auto *notebooks = m_services.get<NotebookCoreService>();
  const auto &id = clone.downloadedId;
  const auto openError = notebooks->openDownloadedNotebook(p_finalDir, id);
  if (openError != VXCORE_OK) {
    clone.discardRoot();
    fail(openError == VXCORE_ERR_ALREADY_EXISTS
             ? tr("The downloaded notebook or its destination is already registered.")
             : tr("Cloned notebook could not be opened from %1.").arg(p_finalDir));
    return;
  }
  if (!guard || m_clone != op) {
    // A synchronous hook dismissed the dialog after registration.
    QString error;
    clone.rollback(*notebooks, error);
    return;
  }

  auto cfg = notebooks->getNotebookConfig(id);
  const auto name = cfg.value(QLatin1String(vxcore::kJsonKeyName)).toString();
  cfg[QLatin1String(vxcore::kJsonKeySyncEnabled)] = true;
  cfg[QLatin1String(vxcore::kJsonKeySyncBackend)] = p_settings.m_backend;
  cfg[QLatin1String(vxcore::kJsonKeySyncRemoteUrl)] = p_settings.m_remoteUrl;
  if (p_settings.m_ignoreTlsErrors) {
    cfg[QLatin1String(vxcore::kJsonKeySyncIgnoreTlsErrors)] = true;
  }
  cfg[QLatin1String(vxcore::kJsonKeyAutoSyncEnabled)] = p_autoSyncEnabled;
  if (!notebooks->updateNotebookConfig(
          id, QString::fromUtf8(QJsonDocument(cfg).toJson(QJsonDocument::Compact)))) {
    auto error = tr("Failed to save the downloaded notebook's sync settings.");
    clone.rollback(*notebooks, error);
    if (guard && m_clone == op) {
      fail(error);
    }
    return;
  }

  if (p_settings.m_credentials.m_secret.isEmpty()) {
    CloneAndOpenResult result;
    result.success = true;
    result.notebookId = id;
    result.notebookName = name;
    result.partialSyncMissingCredentials = true;
    clone.keepRoot();
    finishClone(result);
    return;
  }

  // Once enable begins, SyncService owns its worker and shutdown drain. Keep
  // the rollback alive even if the user dismisses the dialog in the meantime.
  auto *sync = m_services.get<SyncService>();
  clone.enableConnection = connect(
      sync, &SyncService::enableFinished, sync,
      [controller = guard, op, notebooks, id, name](const QString &p_id, VxCoreError p_error,
                                                    const QString &p_message) {
        if (p_id != id) {
          return;
        }
        QObject::disconnect(op->enableConnection);
        CloneAndOpenResult result;
        result.success = p_error == VXCORE_OK;
        if (result.success) {
          result.notebookId = id;
          result.notebookName = name;
          op->keepRoot();
        } else {
          result.errorMessage =
              tr("Cloned notebook but failed to enable sync: %1").arg(trimDiagnostic(p_message));
          // NotebookAfterClose owns credential cleanup, only after a successful close.
          op->rollback(*notebooks, result.errorMessage);
        }
        if (controller && controller->m_clone == op) {
          controller->finishClone(result);
        }
      },
      Qt::QueuedConnection);
  sync->enableSyncForNotebook(id, p_settings);
}

void OpenNotebookController::finishClone(const CloneAndOpenResult &p_result) {
  resetClone();
  emit cloneFinished(p_result);
}

void OpenNotebookController::cancelClone() {
  if (m_clone && m_clone->token) {
    m_clone->cancelled = true;
    vxcore_sync_cancel(m_clone->token.get());
  }
}

void OpenNotebookController::resetClone() {
  auto clone = std::move(m_clone);
  if (!clone) {
    return;
  }
  if (clone->token && clone->worker.future().isValid()) {
    vxcore_sync_cancel(clone->token.get());
    clone->worker.waitForFinished();
  }
  if (!clone->stagingDir.isEmpty()) {
    FileUtils2::removeStagingDir(clone->stagingDir, nullptr);
  }
}
