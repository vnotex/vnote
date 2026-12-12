#include "newnotebookcontroller.h"

#include <memory>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProgressDialog>
#include <QThread>

#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/synccredentialsstore.h>
#include <core/services/synclog.h>
#include <core/services/syncservice.h>
#include <utils/pathutils.h>

#include <sync/sync_json_keys.h>
#include <vxcore/notebook_json_keys.h>
#include <vxcore/vxcore_types.h>

using namespace vnotex;

namespace {
bool isRecognizedLineEnding(const QString &p_lineEnding) {
  return p_lineEnding == QStringLiteral("lf") || p_lineEnding == QStringLiteral("crlf") ||
         p_lineEnding == QStringLiteral("cr");
}
} // namespace

NewNotebookController::NewNotebookController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}

ValidationResult NewNotebookController::validateName(const QString &p_name) const {
  ValidationResult result;

  if (p_name.trimmed().isEmpty()) {
    result.valid = false;
    result.message = tr("Please specify a name for the notebook.");
  }

  return result;
}

ValidationResult NewNotebookController::validateRootFolder(const QString &p_path,
                                                           NotebookType p_type,
                                                           bool p_expandEnvVars) const {
  ValidationResult result;
  QString rootFolderPath = p_path.trimmed();
  if (p_expandEnvVars && !rootFolderPath.isEmpty()) {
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
    result.message = tr("Please specify a valid root folder for the notebook.");
    return result;
  }

  // Check if path exists and is valid.
  QFileInfo finfo(rootFolderPath);
  if (finfo.exists()) {
    if (!finfo.isDir()) {
      result.valid = false;
      result.message = tr("Root folder should be a directory.");
      return result;
    }
    // Only require empty directory for bundled notebooks.
    if (p_type == NotebookType::Bundled && !QDir(rootFolderPath).isEmpty()) {
      result.valid = false;
      result.message = tr("Root folder of the notebook must be empty. "
                          "If you want to import existing data, please try other operations.");
      return result;
    }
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
        result.message =
            tr("There already exists a notebook (%1) with the same root folder.").arg(existingName);
        return result;
      }
    }
  }

  return result;
}

ValidationResult NewNotebookController::validateAll(const NewNotebookInput &p_input) const {
  ValidationResult result;

  // Validate name.
  result = validateName(p_input.name);
  if (!result.valid) {
    return result;
  }

  // Validate root folder.
  result = validateRootFolder(p_input.rootFolderPath, p_input.type, p_input.expandRootFolderPath);
  if (!result.valid) {
    return result;
  }

  if (p_input.type == NotebookType::Bundled && !p_input.lineEnding.isEmpty() &&
      !isRecognizedLineEnding(p_input.lineEnding)) {
    result.valid = false;
    result.message = tr("Invalid line ending format.");
  }
  if (!result.valid) {
    return result;
  }
  if (p_input.syncMethod != QLatin1String("none")) {
    if (p_input.type != NotebookType::Bundled) {
      return {false, tr("Sync is not available for raw notebooks.")};
    }
    if (!isSupportedSyncBackend(p_input.syncMethod) ||
        p_input.syncMethod != p_input.syncSettings.m_backend) {
      return {false, tr("Unsupported or inconsistent sync backend.")};
    }
    const auto message = validateSyncSettings(p_input.syncSettings, true);
    if (!message.isEmpty()) {
      return {false, message};
    }
  }

  return result;
}

NewNotebookResult NewNotebookController::createNotebook(const NewNotebookInput &p_input) {
  qCDebug(syncCategory) << "NewNotebookController::createNotebook: entry syncMethod:"
                        << p_input.syncMethod;

  NewNotebookResult result;

  // Validate first.
  ValidationResult validation = validateAll(p_input);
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

  // Build config JSON for vxcore.
  QString configJson = buildConfigJson(p_input);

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

  // Create notebook via service.
  QString notebookId = notebookService->createNotebook(rootFolderPath, configJson, p_input.type);

  if (notebookId.isEmpty()) {
    result.success = false;
    result.errorMessage = tr("Failed to create notebook in (%1).").arg(p_input.rootFolderPath);
    return result;
  }

  if (!notebookService->setNotebookTrusted(notebookId, true)) {
    qWarning() << tr("Notebook was created, but its trust setting could not be saved");
  }

  qCDebug(syncCategory) << "NewNotebookController::createNotebook: created notebookId:"
                        << notebookId << "success:" << !notebookId.isEmpty();

  result.success = true;
  result.notebookId = notebookId;
  result.resolvedRootFolderPath = rootFolderPath;
  return result;
}

QString NewNotebookController::buildConfigJson(const NewNotebookInput &p_input) {
  QJsonObject configObj;
  configObj[QLatin1String(vxcore::kJsonKeyName)] = p_input.name.trimmed();
  if (!p_input.description.trimmed().isEmpty()) {
    configObj[QLatin1String(vxcore::kJsonKeyDescription)] = p_input.description.trimmed();
  }
  QString assetsFolderTrimmed = p_input.assetsFolder.trimmed();
  if (!assetsFolderTrimmed.isEmpty() && assetsFolderTrimmed != QStringLiteral("vx_assets")) {
    configObj[QLatin1String(vxcore::kJsonKeyAssetsFolder)] = assetsFolderTrimmed;
  }
  if (p_input.type == NotebookType::Bundled && isRecognizedLineEnding(p_input.lineEnding)) {
    QJsonObject metadata;
    metadata[QLatin1String(vxcore::kJsonKeyLineEnding)] = p_input.lineEnding;
    configObj[QLatin1String(vxcore::kJsonKeyMetadata)] = metadata;
  }
  // Per ADR-8: sync configuration uses FLAT keys on the notebook config
  // (syncEnabled, syncBackend), not a nested "sync" object. syncRemoteUrl is
  // intentionally NOT set here — it stays empty until T14 bootstrap runs
  // enableSync against the empty root (per ADR-7: create-then-enable).
  if (p_input.type == NotebookType::Bundled && isSupportedSyncBackend(p_input.syncMethod)) {
    Q_ASSERT(p_input.syncMethod == p_input.syncSettings.m_backend);
    configObj[QLatin1String(vxcore::kJsonKeySyncEnabled)] = true;
    configObj[QLatin1String(vxcore::kJsonKeySyncBackend)] = p_input.syncMethod;
  }
  return QString::fromUtf8(QJsonDocument(configObj).toJson(QJsonDocument::Compact));
}

QProgressDialog *NewNotebookController::createBootstrapModal(QWidget *p_parent) {
  auto *modal = new QProgressDialog(p_parent);
  modal->setWindowTitle(QObject::tr("Setting up sync"));
  modal->setLabelText(QObject::tr("Connecting to remote and syncing... "
                                  "(Sync cannot be cancelled once started.)"));
  modal->setRange(0, 0); // Indeterminate spinner.
  // CRITICAL (per plan rule): no cancel button. setCancelButton(nullptr) removes
  // the cancel button entirely, unlike setCancelButtonText("") which would just
  // blank its text but leave it interactable.
  modal->setCancelButton(nullptr);
  modal->setMinimumDuration(0); // Show immediately, don't wait for default 4s.
  modal->setAttribute(Qt::WA_DeleteOnClose, false);
  modal->setModal(true);
  return modal;
}

void NewNotebookController::bootstrapSync(const QString &p_notebookId,
                                          const SyncSettings &p_settings, QWidget *p_dialogParent) {
  auto *notebookService = m_services.get<NotebookCoreService>();
  auto *syncService = m_services.get<SyncService>();
  if (!notebookService || !syncService) {
    emit bootstrapFailed(p_notebookId,
                         tr("Sync services not available; cannot bootstrap notebook."));
    return;
  }

  // Capture the notebook root path BEFORE invoking enableSync, because on
  // failure we need to closeNotebook (which discards the rootPath in vxcore)
  // and then QDir::removeRecursively() the on-disk directory (per ADR-2).
  // listNotebooks returns camelCase JSON keys (per vxcore convention): the
  // notebook id is "id" and the root folder is "rootFolder".
  QString rootPath;
  {
    const QJsonArray notebooks = notebookService->listNotebooks();
    for (const auto &nbVal : notebooks) {
      const QJsonObject nbObj = nbVal.toObject();
      if (nbObj.value(QLatin1String(vxcore::kJsonKeyId)).toString() == p_notebookId) {
        rootPath = nbObj.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
        break;
      }
    }
  }

  // Show the indeterminate, no-cancel progress modal.
  QProgressDialog *modal = createBootstrapModal(p_dialogParent);
  modal->show();

  // Use the atomic service path so persistence failure also rolls back enable.
  auto conn = std::make_shared<QMetaObject::Connection>();
  *conn =
      connect(syncService, &SyncService::bootstrapAndPersistFinished, this,
              [this, conn, notebookService, syncService, p_notebookId, rootPath,
               modal](const QString &p_resultId, VxCoreError p_result, const QString &p_message) {
                if (p_resultId != p_notebookId) {
                  return;
                }
                QObject::disconnect(*conn);

                // Close + delete the modal regardless of outcome.
                modal->close();
                modal->deleteLater();

                if (p_result == VXCORE_OK) {
                  emit bootstrapSucceeded(p_notebookId);
                  return;
                }

                // Failure path. Per ADR-2: cleanup uses closeNotebook +
                // QDir::removeRecursively (no notebook_delete C API exists).
                qCritical() << "Bootstrap sync failed for notebook" << p_notebookId
                            << "result:" << static_cast<int>(p_result) << "message:" << p_message;

                // T1: Delete the just-stored PAT from the keychain to prevent
                // orphan vault entries. Mirror the pattern from
                // SyncService::bootstrapAndPersist rollback (line 774-776).
                auto *credStore = syncService->credentialsStore();
                if (credStore) {
                  credStore->deleteCredentials(p_notebookId);
                }

                notebookService->closeNotebook(p_notebookId);
                if (!rootPath.isEmpty()) {
                  // SQLite/libgit2 may hold transient file handles on Windows just
                  // after close; retry removeRecursively a few times to give the OS
                  // a chance to release the locks.
                  QDir dir(rootPath);
                  bool removed = false;
                  for (int attempt = 0; attempt < 20 && dir.exists(); ++attempt) {
                    removed = dir.removeRecursively();
                    if (removed && !dir.exists()) {
                      break;
                    }
                    QThread::msleep(100);
                  }
                  if (dir.exists()) {
                    qWarning() << "Bootstrap cleanup: failed to remove root after retries:"
                               << rootPath;
                  }
                }
                emit bootstrapFailed(p_notebookId, p_message);
              });

  // Validation/keychain/backend failure all use the same owned-notebook rollback.
  syncService->bootstrapAndPersist(p_notebookId, p_settings);
}
