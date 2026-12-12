#include "openvnote3notebookcontroller.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonObject>

#include <controllers/opennotebookcontroller.h>
#include <core/servicelocator.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/vnote3migrationservice.h>
#include <utils/pathutils.h>

#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

OpenVNote3NotebookController::OpenVNote3NotebookController(ServiceLocator &p_services,
                                                           QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}

VNote3SourceInspectionResult
OpenVNote3NotebookController::inspectSourceRootFolder(const QString &p_path,
                                                      bool p_expandEnvVars) const {
  auto *migrationService = m_services.get<VNote3MigrationService>();
  if (!migrationService) {
    VNote3SourceInspectionResult result;
    result.valid = false;
    result.errorMessage = tr("VNote3MigrationService not available.");
    return result;
  }
  QString sourcePath = p_path.trimmed();
  if (p_expandEnvVars && !sourcePath.isEmpty()) {
    QString unresolvedVar;
    sourcePath = PathUtils::expandPath(sourcePath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      VNote3SourceInspectionResult result;
      result.valid = false;
      result.errorMessage = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }
  return migrationService->inspectSourceNotebook(sourcePath);
}

OpenNotebookValidationResult OpenVNote3NotebookController::validateDestinationRootFolder(
    const QString &p_sourcePath, const QString &p_destinationPath, bool p_expandSourceEnvVars,
    bool p_expandDestEnvVars) const {
  OpenNotebookValidationResult result;

  QString destPath = p_destinationPath.trimmed();
  if (destPath.isEmpty()) {
    result.valid = false;
    result.message = tr("Please specify a destination folder path.");
    return result;
  }

  QString sourcePath = p_sourcePath.trimmed();
  if (p_expandSourceEnvVars && !sourcePath.isEmpty()) {
    QString unresolvedVar;
    sourcePath = PathUtils::expandPath(sourcePath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.valid = false;
      result.message = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }

  if (p_expandDestEnvVars) {
    QString unresolvedVar;
    destPath = PathUtils::expandPath(destPath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.valid = false;
      result.message = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }

  const QString src = QDir::cleanPath(sourcePath);
  const QString dst = QDir::cleanPath(destPath);
  // Same path check.
  if (src == dst) {
    result.valid = false;
    result.message = tr("Destination folder must be different from the source folder.");
    return result;
  }

  // Destination inside source check.
  if (dst.startsWith(src + QLatin1Char('/'))) {
    result.valid = false;
    result.message = tr("Destination folder must not be inside the source folder.");
    return result;
  }

  // Source inside destination check.
  if (src.startsWith(dst + QLatin1Char('/'))) {
    result.valid = false;
    result.message = tr("Source folder must not be inside the destination folder.");
    return result;
  }

  // Non-empty destination check.
  QDir destDir(destPath);
  if (destDir.exists() && !destDir.entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty()) {
    result.valid = false;
    result.message = tr("Destination folder must be empty or non-existent.");
    return result;
  }

  // Duplicate-open check via NotebookCoreService.
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (notebookService) {
    QJsonArray notebooks = notebookService->listNotebooks();
    for (const auto &nb : notebooks) {
      QJsonObject nbObj = nb.toObject();
      QString existingPath =
          QDir::cleanPath(nbObj.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString());
      if (existingPath == dst) {
        QString existingName = nbObj.value(QLatin1String(vxcore::kJsonKeyName)).toString();
        result.valid = false;
        result.message = tr("This path is already opened as notebook (%1).").arg(existingName);
        return result;
      }
    }
  }

  return result;
}

OpenVNote3NotebookResult
OpenVNote3NotebookController::convertAndOpen(const OpenVNote3NotebookInput &p_input) {
  OpenVNote3NotebookResult result;

  // Step 1: Require user confirmation.
  if (!p_input.confirmedConversion) {
    result.success = false;
    result.errorMessage = tr("Conversion not confirmed by user");
    return result;
  }

  // Step 2: Inspect source folder.
  VNote3SourceInspectionResult inspection =
      inspectSourceRootFolder(p_input.sourceRootFolderPath, p_input.expandSourcePath);
  if (!inspection.valid) {
    result.success = false;
    result.errorMessage = inspection.errorMessage;
    return result;
  }

  // Step 3: Validate destination folder.
  OpenNotebookValidationResult destValidation =
      validateDestinationRootFolder(p_input.sourceRootFolderPath, p_input.destinationRootFolderPath,
                                    p_input.expandSourcePath, p_input.expandDestinationPath);
  if (!destValidation.valid) {
    result.success = false;
    result.errorMessage = destValidation.message;
    return result;
  }

  QString sourcePath = p_input.sourceRootFolderPath.trimmed();
  if (p_input.expandSourcePath && !sourcePath.isEmpty()) {
    QString unresolvedVar;
    sourcePath = PathUtils::expandPath(sourcePath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.success = false;
      result.errorMessage = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }

  QString destPath = p_input.destinationRootFolderPath.trimmed();
  if (p_input.expandDestinationPath && !destPath.isEmpty()) {
    QString unresolvedVar;
    destPath = PathUtils::expandPath(destPath, &unresolvedVar);
    if (!unresolvedVar.isEmpty()) {
      result.success = false;
      result.errorMessage = tr("Environment variable '%1' is not defined.").arg(unresolvedVar);
      return result;
    }
  }
  // Step 4: Run conversion.
  auto *migrationService = m_services.get<VNote3MigrationService>();
  if (!migrationService) {
    result.success = false;
    result.errorMessage = tr("VNote3MigrationService not available.");
    return result;
  }

  connect(migrationService, &VNote3MigrationService::progressUpdated, this,
          &OpenVNote3NotebookController::progressUpdated);

  VNote3ConversionResult convResult = migrationService->convertNotebook(sourcePath, destPath);

  disconnect(migrationService, &VNote3MigrationService::progressUpdated, this,
             &OpenVNote3NotebookController::progressUpdated);
  if (!convResult.success) {
    result.success = false;
    result.errorMessage = convResult.errorMessage;
    return result;
  }

  // Step 5: Open the converted notebook directly with the already-resolved destination path
  // so it is never expanded a second time.
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!notebookService) {
    result.success = false;
    result.errorMessage = tr("NotebookService not available.");
    result.warnings = convResult.warnings;
    return result;
  }
  const QString notebookId = notebookService->openNotebookEx(destPath, QStringLiteral("{}"));
  if (notebookId.isEmpty()) {
    result.success = false;
    result.errorMessage = tr("Failed to open notebook from (%1). "
                             "The folder may not be a valid VNote notebook.")
                              .arg(destPath);
  } else {
    const QJsonObject cfg = notebookService->getNotebookConfig(notebookId);
    result.success = true;
    result.notebookId = notebookId;
    result.notebookName = cfg.value(QLatin1String(vxcore::kJsonKeyName)).toString();
  }
  // The conversion already happened; surface its warnings on both the success and the
  // open-failure paths.
  result.warnings = convResult.warnings;
  return result;
}
