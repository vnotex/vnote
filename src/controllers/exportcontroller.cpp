#include "exportcontroller.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QWidget>
#include <exception>
#include <utility>
#ifdef Q_OS_WIN
#include <QCoreApplication>
#include <QProcess>
#include <windows.h>
#endif

#include <core/configmgr2.h>
#include <core/coreconfig.h>
#include <core/exception.h>
#include <core/servicelocator.h>
#include <core/services/buffer2.h>
#include <core/services/bufferservice.h>
#include <core/services/filetypecoreservice.h>
#include <core/services/notebookcoreservice.h>
#include <core/services/workspacecoreservice.h>
#include <export/exporter.h>
#include <utils/fileutils2.h>
#include <utils/pathutils.h>

#include <vxcore/notebook_json_keys.h>

using namespace vnotex;

#ifdef Q_OS_WIN
namespace {
class WindowsUtilDownloadSession : public QObject {
public:
  explicit WindowsUtilDownloadSession(QObject *p_parent) : QObject(p_parent) {
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError p_error) {
      if (p_error == QProcess::FailedToStart && m_busy && !m_shuttingDown) {
        m_busy = false;
        broadcastLog(ExportController::tr("Failed to start Windows PowerShell: %1")
                         .arg(m_process.errorString()));
        broadcastState(false);
      }
    });
    connect(&m_process, &QProcess::finished, this,
            [this](int p_exitCode, QProcess::ExitStatus p_exitStatus) {
              if (!m_busy || m_shuttingDown) {
                return;
              }
              m_busy = false;
              if (p_exitStatus == QProcess::NormalExit && p_exitCode == 0) {
                const QString exeName = m_util == QLatin1String("pandoc")
                                            ? QStringLiteral("pandoc.exe")
                                            : QStringLiteral("wkhtmltopdf.exe");
                const auto exePath = QDir(m_installDir).filePath(exeName);
                if (QFileInfo(exePath).isFile()) {
                  const auto nativePath = QDir::toNativeSeparators(exePath);
                  broadcastLog(
                      ExportController::tr("Downloaded %1 to %2.").arg(m_util, nativePath));
                  if (m_util == QLatin1String("pandoc")) {
                    broadcastPandocDownloaded(nativePath);
                  } else {
                    m_pendingDownloadedExePath = nativePath;
                    broadcastWkhtmltopdfDownloaded(nativePath);
                  }
                } else {
                  broadcastLog(
                      ExportController::tr("The download finished, but %1 was not found in %2.")
                          .arg(exeName, QDir::toNativeSeparators(m_installDir)));
                }
              } else {
                const auto message =
                    p_exitStatus == QProcess::CrashExit
                        ? ExportController::tr("The %1 download helper stopped unexpectedly.")
                              .arg(m_util)
                        : ExportController::tr("Failed to download %1 (exit code %2).")
                              .arg(m_util)
                              .arg(p_exitCode);
                broadcastLog(message);
              }
              broadcastState(false);
            });
    if (auto *app = QCoreApplication::instance()) {
      connect(app, &QCoreApplication::aboutToQuit, this, &WindowsUtilDownloadSession::shutdown);
    }
  }

  ~WindowsUtilDownloadSession() override { shutdown(); }

  static WindowsUtilDownloadSession *ensureIn(ServiceLocator &p_services) {
    if (auto *existing = p_services.get<WindowsUtilDownloadSession>()) {
      return existing;
    }
    auto *session = new WindowsUtilDownloadSession(QCoreApplication::instance());
    p_services.registerService(session);
    return session;
  }
  void attach(ExportController *p_controller) {
    pruneListeners();
    if (p_controller && !m_listeners.contains(p_controller)) {
      m_listeners.append(p_controller);
    }
  }

  bool isBusy() const { return m_busy; }

  QString takePendingDownloadedExePath() {
    auto path = m_pendingDownloadedExePath;
    m_pendingDownloadedExePath.clear();
    return path;
  }

  void setTestOverrides(const QString &p_installDir, const QString &p_program,
                        bool p_createConsole) {
    m_hasTestOverrides = true;
    m_installDirOverride = p_installDir;
    m_programOverride = p_program;
    m_createConsole = p_createConsole;
  }

  void clearTestOverrides() {
    m_hasTestOverrides = false;
    m_installDirOverride.clear();
    m_programOverride.clear();
    m_createConsole = true;
  }

  bool start(const QString &p_source, const QString &p_util) {
    if (m_busy || m_shuttingDown) {
      return false;
    }

    const QString installDir = m_hasTestOverrides && !m_installDirOverride.isEmpty()
                                   ? m_installDirOverride
                                   : QCoreApplication::applicationDirPath();
    const QString scriptPath = QDir(installDir).filePath(QStringLiteral("download-vnote-util.ps1"));
    if (!QFileInfo(scriptPath).isFile()) {
      broadcastLog(ExportController::tr("The utility download script is missing: %1")
                       .arg(QDir::toNativeSeparators(scriptPath)));
      return false;
    }

    QString program;
    if (m_hasTestOverrides && !m_programOverride.isEmpty()) {
      program = m_programOverride;
    } else {
      wchar_t systemDirectory[MAX_PATH + 1];
      const UINT systemDirectorySize = GetSystemDirectoryW(systemDirectory, MAX_PATH + 1);
      if (systemDirectorySize == 0 || systemDirectorySize > MAX_PATH) {
        broadcastLog(ExportController::tr("Could not locate the Windows system directory."));
        return false;
      }
      program =
          QDir(QString::fromWCharArray(systemDirectory, static_cast<int>(systemDirectorySize)))
              .filePath(QStringLiteral("WindowsPowerShell/v1.0/powershell.exe"));
      if (!QFileInfo(program).isFile()) {
        broadcastLog(ExportController::tr("Windows PowerShell is unavailable at %1.")
                         .arg(QDir::toNativeSeparators(program)));
        return false;
      }
    }

    m_busy = true;
    m_util = p_util;
    m_installDir = installDir;
    broadcastState(true);
    broadcastLog(ExportController::tr("Downloading %1 from %2...").arg(p_util, p_source));
    m_process.setWorkingDirectory(installDir);
    const bool createConsole = m_createConsole;
    m_process.setCreateProcessArgumentsModifier([createConsole](
                                                    QProcess::CreateProcessArguments *p_arguments) {
      if (createConsole) {
        p_arguments->flags &= ~DWORD(DETACHED_PROCESS | CREATE_NO_WINDOW);
        p_arguments->flags |= CREATE_NEW_CONSOLE;
        p_arguments->startupInfo->dwFlags &= ~DWORD(STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW);
      } else {
        p_arguments->flags |= CREATE_NO_WINDOW;
      }
    });
    QStringList arguments{QStringLiteral("-NoLogo"),
                          QStringLiteral("-NoProfile"),
                          QStringLiteral("-ExecutionPolicy"),
                          QStringLiteral("Bypass"),
                          QStringLiteral("-File"),
                          QDir::toNativeSeparators(scriptPath),
                          QStringLiteral("-Source"),
                          p_source,
                          QStringLiteral("-Util"),
                          p_util,
                          QStringLiteral("-InstallDir"),
                          QDir::toNativeSeparators(installDir)};
    if (!createConsole) {
      arguments << QStringLiteral("-NoPause");
    }
    m_process.start(program, arguments);
    return true;
  }

  void shutdown() {
    if (m_shuttingDown) {
      return;
    }
    m_shuttingDown = true;
    m_busy = false;
    disconnect(&m_process, nullptr, this, nullptr);
    if (m_process.state() != QProcess::NotRunning && !m_process.waitForFinished(3000)) {
      m_process.kill();
      m_process.waitForFinished(1000);
    }
  }

  void resetForTesting() {
    const bool wasBusy = m_busy;
    m_shuttingDown = false;
    m_busy = false;
    m_pendingDownloadedExePath.clear();
    if (m_process.state() != QProcess::NotRunning && !m_process.waitForFinished(3000)) {
      m_process.kill();
      m_process.waitForFinished(1000);
    }
    clearTestOverrides();
    if (wasBusy) {
      broadcastState(false);
    }
  }

private:
  void pruneListeners() {
    m_listeners.erase(
        std::remove_if(m_listeners.begin(), m_listeners.end(),
                       [](const QPointer<ExportController> &p_listener) { return !p_listener; }),
        m_listeners.end());
  }

  void broadcastState(bool p_downloading) {
    pruneListeners();
    const auto snapshot = m_listeners;
    for (const auto &listener : snapshot) {
      if (listener) {
        emit listener->utilDownloadStateChanged(p_downloading);
      }
    }
  }

  void broadcastWkhtmltopdfDownloaded(const QString &p_exePath) {
    pruneListeners();
    const auto snapshot = m_listeners;
    for (const auto &listener : snapshot) {
      if (listener) {
        emit listener->wkhtmltopdfDownloaded(p_exePath);
      }
    }
  }

  void broadcastPandocDownloaded(const QString &p_exePath) {
    pruneListeners();
    const auto snapshot = m_listeners;
    for (const auto &listener : snapshot) {
      if (listener) {
        emit listener->pandocDownloaded(p_exePath);
      }
    }
  }

  void broadcastLog(const QString &p_log) {
    pruneListeners();
    const auto snapshot = m_listeners;
    for (const auto &listener : snapshot) {
      if (listener) {
        emit listener->logRequested(p_log);
      }
    }
  }

  QProcess m_process;
  bool m_busy = false;
  bool m_shuttingDown = false;
  bool m_hasTestOverrides = false;
  bool m_createConsole = true;
  QString m_util;
  QString m_installDir;
  QString m_pendingDownloadedExePath;
  QString m_installDirOverride;
  QString m_programOverride;
  QVector<QPointer<ExportController>> m_listeners;
};
} // namespace
#endif

ExportController::ExportController(ServiceLocator &p_services, QObject *p_parent)
    : ExportController(p_services, nullptr, p_parent) {}

ExportController::ExportController(ServiceLocator &p_services, QWidget *p_widgetParent,
                                   QObject *p_parentObject)
    : QObject(p_parentObject), m_services(p_services), m_widgetParent(p_widgetParent) {
#ifdef Q_OS_WIN
  WindowsUtilDownloadSession::ensureIn(m_services)->attach(this);
#endif
}

void ExportController::doExport(const ExportOption &p_option, const ExportContext &p_context) {
  if (m_isExporting) {
    emit logRequested(tr("Export is already in progress."));
    return;
  }

  m_isExporting = true;

  QStringList outputFiles;

  do {
    auto *notebookService = m_services.get<NotebookCoreService>();
    if (!notebookService) {
      emit logRequested(tr("NotebookCoreService not available."));
      break;
    }

    auto *exporter = ensureExporter();
    if (!exporter) {
      emit logRequested(tr("Failed to create exporter."));
      break;
    }

    try {
      switch (p_option.m_source) {
      case ExportSource::CurrentBuffer: {
        if (isProtectedExportSource(p_context.currentNodeId, p_context.bufferPath)) {
          emit logRequested(tr("Exporting encrypted notes is not supported."));
          break;
        }
        QString filePath;
        QString attachmentsFolder;
        if (p_context.currentNodeId.isValid()) {
          const auto relativePath = normalizedRelativePath(p_context.currentNodeId.relativePath);
          filePath =
              notebookService->buildAbsolutePath(p_context.currentNodeId.notebookId, relativePath);
          if (p_option.m_exportAttachments) {
            attachmentsFolder = notebookService->getAttachmentsFolder(
                p_context.currentNodeId.notebookId, relativePath);
          }
        } else {
          // External file: no notebook, therefore no attachments folder.
          filePath = p_context.bufferPath;
        }

        if (filePath.isEmpty()) {
          emit logRequested(tr("No current buffer available for export."));
          break;
        }

        QString fileName = p_context.bufferName;
        if (fileName.isEmpty()) {
          fileName = QFileInfo(filePath).fileName();
        }

        const auto outputFile = exporter->doExportFile(p_option, p_context.bufferContent, filePath,
                                                       fileName, QFileInfo(filePath).absolutePath(),
                                                       attachmentsFolder, fileTypeName(filePath));
        if (!outputFile.isEmpty()) {
          outputFiles.append(outputFile);
        }
        break;
      }

      case ExportSource::CurrentNote: {
        if (!p_context.currentNodeId.isValid()) {
          emit logRequested(tr("No current note available for export."));
          break;
        }

        if (isProtectedExportSource(p_context.currentNodeId, QString())) {
          emit logRequested(tr("Exporting encrypted notes is not supported."));
          break;
        }

        const auto relativePath = normalizedRelativePath(p_context.currentNodeId.relativePath);
        const auto filePath =
            notebookService->buildAbsolutePath(p_context.currentNodeId.notebookId, relativePath);
        if (filePath.isEmpty()) {
          emit logRequested(tr("Failed to resolve current note path."));
          break;
        }

        QString fileContent;
        {
          Error err = FileUtils2::readTextFile(filePath, &fileContent);
          if (err) {
            qWarning() << err.what();
            emit logRequested(tr("Failed to read current note content."));
            break;
          }
        }
        const auto outputFile = exporter->doExportFile(
            p_option, fileContent, filePath, QFileInfo(filePath).fileName(),
            QFileInfo(filePath).absolutePath(),
            p_option.m_exportAttachments ? notebookService->getAttachmentsFolder(
                                               p_context.currentNodeId.notebookId, relativePath)
                                         : QString(),
            fileTypeName(filePath));
        if (!outputFile.isEmpty()) {
          outputFiles.append(outputFile);
        }
        break;
      }

      case ExportSource::CurrentFolder: {
        if (!p_context.currentFolderId.isValid()) {
          emit logRequested(tr("No current folder available for export."));
          break;
        }

        const auto relativePath = normalizedRelativePath(p_context.currentFolderId.relativePath);
        QVector<ExportFileInfo> files;
        QStringList protectedFiles;
        collectExportFiles(p_context.currentFolderId.notebookId, relativePath, p_option.m_recursive,
                           p_option.m_exportAttachments, files, protectedFiles);
        if (refuseProtectedBatch(protectedFiles)) {
          break;
        }
        outputFiles = exporter->doExportBatch(
            p_option, files, folderBatchName(p_context.currentFolderId.notebookId, relativePath));
        break;
      }

      case ExportSource::CurrentNotebook: {
        QString notebookId = p_context.notebookId;
        if (notebookId.isEmpty()) {
          notebookId = p_context.currentNodeId.notebookId;
        }

        if (notebookId.isEmpty()) {
          emit logRequested(tr("No current notebook available for export."));
          break;
        }

        QVector<ExportFileInfo> files;
        QStringList protectedFiles;
        collectExportFiles(notebookId, QStringLiteral("."), p_option.m_recursive,
                           p_option.m_exportAttachments, files, protectedFiles);
        if (refuseProtectedBatch(protectedFiles)) {
          break;
        }
        outputFiles = exporter->doExportBatch(p_option, files, notebookBatchName(notebookId));
        break;
      }

      case ExportSource::Workspace: {
        if (p_option.m_workspaceId.isEmpty()) {
          emit logRequested(tr("No workspace selected for export."));
          break;
        }

        QVector<ExportFileInfo> files;
        QStringList protectedFiles;
        collectWorkspaceFiles(p_option.m_workspaceId, p_option.m_exportAttachments, files,
                              protectedFiles);
        if (refuseProtectedBatch(protectedFiles)) {
          break;
        }
        if (files.isEmpty()) {
          emit logRequested(tr("Workspace has no exportable buffers."));
          break;
        }
        outputFiles =
            exporter->doExportBatch(p_option, files, workspaceBatchName(p_option.m_workspaceId));
        break;
      }

      default:
        emit logRequested(tr("Unsupported export source."));
        break;
      }
    } catch (const Exception &p_e) {
      emit logRequested(QString::fromUtf8(p_e.what()));
    } catch (const std::exception &p_e) {
      emit logRequested(QString::fromUtf8(p_e.what()));
    }
  } while (false);

  m_isExporting = false;
  emit exportFinished(outputFiles);
}

QStringList ExportController::sourceFileTypes(const ExportOption &p_option,
                                              const ExportContext &p_context) {
  const QSignalBlocker blocker(this);
  auto *notebooks = m_services.get<NotebookCoreService>();
  if (!notebooks) {
    return {};
  }

  QVector<ExportFileInfo> files;
  QStringList protectedFiles;
  try {
    switch (p_option.m_source) {
    case ExportSource::CurrentBuffer:
    case ExportSource::CurrentNote: {
      const auto &node = p_context.currentNodeId;
      const bool currentBuffer = p_option.m_source == ExportSource::CurrentBuffer;
      if ((!currentBuffer && !node.isValid()) || node.isVirtual() ||
          (node.isValid() && !isExportableNode(node)) ||
          isProtectedExportSource(node, currentBuffer ? p_context.bufferPath : QString())) {
        return {};
      }
      const QString path =
          node.isValid() ? notebooks->buildAbsolutePath(node.notebookId,
                                                        normalizedRelativePath(node.relativePath))
                         : p_context.bufferPath;
      if (!QDir::isAbsolutePath(path) || !QFileInfo(path).isFile()) {
        return {};
      }
      return {fileTypeName(path)};
    }
    case ExportSource::CurrentFolder:
      if (!p_context.currentFolderId.isValid() || p_context.currentFolderId.isVirtual()) {
        return {};
      }
      collectExportFiles(p_context.currentFolderId.notebookId,
                         normalizedRelativePath(p_context.currentFolderId.relativePath),
                         p_option.m_recursive, false, files, protectedFiles);
      break;
    case ExportSource::CurrentNotebook: {
      const QString notebookId = p_context.notebookId.isEmpty() ? p_context.currentNodeId.notebookId
                                                                : p_context.notebookId;
      if (notebookId.isEmpty()) {
        return {};
      }
      collectExportFiles(notebookId, QStringLiteral("."), p_option.m_recursive, false, files,
                         protectedFiles);
      break;
    }
    case ExportSource::Workspace:
      if (p_option.m_workspaceId.isEmpty()) {
        return {};
      }
      collectWorkspaceFiles(p_option.m_workspaceId, false, files, protectedFiles);
      break;
    default:
      return {};
    }
  } catch (const Exception &) {
    return {};
  } catch (const std::exception &) {
    return {};
  }

  if (!protectedFiles.isEmpty()) {
    return {};
  }
  QStringList types;
  for (const auto &file : files) {
    if (QFileInfo(file.filePath).isFile() && !types.contains(file.fileTypeName)) {
      types.append(file.fileTypeName);
    }
  }
  return types;
}

void ExportController::stop() {
  if (m_exporter) {
    m_exporter->stop();
  }
}

bool ExportController::isExporting() const { return m_isExporting; }

Exporter *ExportController::ensureExporter() {
  if (!m_exporter) {
    ExportRendererFactory renderers(m_services);
    registerBuiltinExportRenderers(renderers);
    m_exporter = new Exporter(m_services, std::move(renderers), m_widgetParent.data());
    connect(m_exporter, &Exporter::progressUpdated, this, &ExportController::progressUpdated);
    connect(m_exporter, &Exporter::logRequested, this, &ExportController::logRequested);
  }

  return m_exporter;
}

void ExportController::collectExportFiles(const QString &p_notebookId, const QString &p_folderPath,
                                          bool p_recursive, bool p_exportAttachments,
                                          QVector<ExportFileInfo> &p_files,
                                          QStringList &p_protectedFiles) {
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!notebookService) {
    emit logRequested(tr("NotebookCoreService not available."));
    return;
  }

  const auto folderPath = normalizedRelativePath(p_folderPath);
  const auto children = notebookService->listFolderChildren(p_notebookId, folderPath);

  for (const auto &file : children.m_files) {
    const auto &name = file.m_name;
    if (name.isEmpty()) {
      continue;
    }

    const auto relativePath = folderPath.isEmpty() ? name : folderPath + QLatin1Char('/') + name;
    if (name.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive) ||
        file.m_metadata.toObject().value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool()) {
      p_protectedFiles.append(relativePath);
      continue;
    }
    const auto filePath = notebookService->buildAbsolutePath(p_notebookId, relativePath);
    if (filePath.isEmpty()) {
      emit logRequested(tr("Failed to resolve file path for (%1).").arg(relativePath));
      continue;
    }

    ExportFileInfo info;
    info.filePath = filePath;
    info.fileName = name;
    info.resourcePath = QFileInfo(filePath).absolutePath();
    info.attachmentFolderPath =
        p_exportAttachments ? notebookService->getAttachmentsFolder(p_notebookId, relativePath)
                            : QString();
    info.fileTypeName = fileTypeName(filePath);
    p_files.append(info);
  }

  if (!p_recursive) {
    return;
  }

  for (const auto &folder : children.m_folders) {
    const auto &name = folder.m_name;
    if (name.isEmpty()) {
      continue;
    }

    const auto childFolderPath = folderPath.isEmpty() ? name : folderPath + QLatin1Char('/') + name;
    collectExportFiles(p_notebookId, childFolderPath, p_recursive, p_exportAttachments, p_files,
                       p_protectedFiles);
  }
}

bool ExportController::isExportableNode(const NodeIdentifier &p_nodeId) {
  if (p_nodeId.relativePath.isEmpty() || p_nodeId.relativePath == QStringLiteral(".") ||
      p_nodeId.isVirtual()) {
    return false;
  }
  // An empty notebookId means an external file, whose relativePath is an ABSOLUTE path
  // (MainWindow2::doOpenFiles). Requiring that keeps a malformed or extension-created
  // NodeIdentifier{"", "draft.md"} from being resolved against the process working directory.
  if (p_nodeId.notebookId.isEmpty()) {
    return QDir::isAbsolutePath(p_nodeId.relativePath);
  }
  return true;
}

void ExportController::collectWorkspaceFiles(const QString &p_workspaceId, bool p_exportAttachments,
                                             QVector<ExportFileInfo> &p_files,
                                             QStringList &p_protectedFiles) {
  auto *workspaceService = m_services.get<WorkspaceCoreService>();
  auto *bufferService = m_services.get<BufferService>();
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!workspaceService || !bufferService || !notebookService) {
    emit logRequested(tr("Required services not available for workspace export."));
    return;
  }

  const auto wsConfig = workspaceService->getWorkspace(p_workspaceId);
  const auto bufferIds = wsConfig.value(QStringLiteral("bufferIds")).toArray();
  for (const auto &bufferValue : bufferIds) {
    const auto bufferId = bufferValue.toString();
    if (bufferId.isEmpty()) {
      continue;
    }

    // Resolve the buffer id to notebookId + relativePath WITHOUT opening it.
    const Buffer2 buffer = bufferService->getBufferHandle(bufferId);
    if (!buffer.isValid()) {
      continue;
    }

    const auto &nodeId = buffer.nodeId();
    // Skip virtual/unsaved buffers (e.g. vx://home).
    if (!isExportableNode(nodeId)) {
      continue;
    }
    const auto relativePath = normalizedRelativePath(nodeId.relativePath);
    if (buffer.isEncrypted() || relativePath.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive)) {
      p_protectedFiles.append(relativePath);
      continue;
    }

    QString filePath;
    QString attachmentFolderPath;
    if (!nodeId.notebookId.isEmpty()) {
      filePath = notebookService->buildAbsolutePath(nodeId.notebookId, relativePath);
      if (p_exportAttachments) {
        attachmentFolderPath =
            notebookService->getAttachmentsFolder(nodeId.notebookId, relativePath);
      }
    } else {
      filePath = buffer.resolvedPath();
    }
    if (filePath.isEmpty()) {
      emit logRequested(tr("Failed to resolve file path for (%1).").arg(relativePath));
      continue;
    }

    ExportFileInfo info;
    info.filePath = filePath;
    info.fileName = QFileInfo(filePath).fileName();
    info.resourcePath = QFileInfo(filePath).absolutePath();
    info.attachmentFolderPath = attachmentFolderPath;
    info.fileTypeName = fileTypeName(filePath);
    p_files.append(info);
  }
}

bool ExportController::isProtectedExportSource(const NodeIdentifier &p_nodeId,
                                               const QString &p_path) const {
  if (p_path.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive) ||
      p_nodeId.relativePath.endsWith(QLatin1String(".vne"), Qt::CaseInsensitive)) {
    return true;
  }
  if (auto *buffers = m_services.get<BufferService>()) {
    if (buffers->findOpenProtectedBuffer(p_nodeId).isValid()) {
      return true;
    }
  }
  if (p_nodeId.isValid()) {
    if (auto *notebooks = m_services.get<NotebookCoreService>()) {
      VxCoreError error;
      const auto info = notebooks->getFileInfo(p_nodeId.notebookId, p_nodeId.relativePath, &error);
      return error != VXCORE_OK || info.value(QLatin1String(vxcore::kJsonKeyEncrypted)).toBool() ||
             info.value(QLatin1String(vxcore::kJsonKeyMetadata))
                 .toObject()
                 .value(QLatin1String(vxcore::kJsonKeyEncrypted))
                 .toBool();
    }
  }
  return false;
}

bool ExportController::refuseProtectedBatch(const QStringList &p_protectedFiles) {
  if (p_protectedFiles.isEmpty()) {
    return false;
  }
  emit logRequested(tr("Export refused: this selection contains encrypted notes. "
                       "No files were exported.\n%1")
                        .arg(p_protectedFiles.join(QLatin1Char('\n'))));
  return true;
}

QString ExportController::fileTypeName(const QString &p_filePath) const {
  auto *fileTypeService = m_services.get<FileTypeCoreService>();
  if (fileTypeService) {
    const auto suffix = QFileInfo(p_filePath).suffix().toLower();
    const auto name = fileTypeService->getFileTypeBySuffix(suffix).m_typeName;
    if (!name.isEmpty()) {
      return name;
    }
  }
  return QStringLiteral("Others");
}

QString ExportController::normalizedRelativePath(const QString &p_relativePath) const {
  return p_relativePath == QStringLiteral(".") ? QString() : p_relativePath;
}

QString ExportController::notebookBatchName(const QString &p_notebookId) const {
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!notebookService) {
    return p_notebookId;
  }

  const auto config = notebookService->getNotebookConfig(p_notebookId);
  const auto rootFolder = config.value(QLatin1String(vxcore::kJsonKeyRootFolder)).toString();
  const auto name = QFileInfo(rootFolder).fileName();
  return name.isEmpty() ? p_notebookId : name;
}

QString ExportController::folderBatchName(const QString &p_notebookId,
                                          const QString &p_folderPath) const {
  const auto folderPath = normalizedRelativePath(p_folderPath);
  if (folderPath.isEmpty()) {
    return notebookBatchName(p_notebookId);
  }

  const auto name = QFileInfo(folderPath).fileName();
  return name.isEmpty() ? notebookBatchName(p_notebookId) : name;
}

QString ExportController::workspaceBatchName(const QString &p_workspaceId) const {
  // Reduce arbitrary text to a single safe filename leaf: strip path separators /
  // drive markers / platform-invalid characters and ASCII control chars, drop
  // trailing dots/spaces, and reject pure-dot names and Windows reserved device
  // names so the result can never escape or break the selected output directory.
  const auto sanitizeLeaf = [](const QString &p_raw) -> QString {
    QString leaf = p_raw;
    leaf.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), QStringLiteral("_"));
    leaf.remove(QRegularExpression(QStringLiteral("[\\x00-\\x1f]")));
    leaf = leaf.trimmed();
    while (leaf.endsWith(QLatin1Char('.')) || leaf.endsWith(QLatin1Char(' '))) {
      leaf.chop(1);
    }
    leaf = leaf.trimmed();
    if (leaf.isEmpty() || leaf == QStringLiteral(".") || leaf == QStringLiteral("..")) {
      return QString();
    }
    static const QRegularExpression reserved(
        QStringLiteral("^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])$"),
        QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(leaf).hasMatch()) {
      return QString();
    }
    return leaf;
  };

  const QString fallback = sanitizeLeaf(QStringLiteral("workspace-") + p_workspaceId);

  auto *workspaceService = m_services.get<WorkspaceCoreService>();
  if (workspaceService) {
    const auto wsConfig = workspaceService->getWorkspace(p_workspaceId);
    const QString name = sanitizeLeaf(wsConfig.value(QStringLiteral("name")).toString());
    if (!name.isEmpty()) {
      return name;
    }
  }

  return fallback.isEmpty() ? QStringLiteral("workspace") : fallback;
}

#ifdef Q_OS_WIN
bool ExportController::downloadWkhtmltopdf() {
  auto *cfg = m_services.get<ConfigMgr2>();
  const QString source =
      cfg ? cfg->getCoreConfig().getUpdateSource() : CoreConfig::normalizeUpdateSource(QString());
  auto *session = WindowsUtilDownloadSession::ensureIn(m_services);
  session->attach(this);
  return session->start(source, QStringLiteral("wkhtmltopdf"));
}

bool ExportController::downloadPandoc() {
  auto *cfg = m_services.get<ConfigMgr2>();
  const QString source =
      cfg ? cfg->getCoreConfig().getUpdateSource() : CoreConfig::normalizeUpdateSource(QString());
  auto *session = WindowsUtilDownloadSession::ensureIn(m_services);
  session->attach(this);
  return session->start(source, QStringLiteral("pandoc"));
}

bool ExportController::isDownloadingUtil() const {
  const auto *session = m_services.get<WindowsUtilDownloadSession>();
  return session && session->isBusy();
}
QString ExportController::takePendingDownloadedWkhtmltopdfPath() {
  auto *session = m_services.get<WindowsUtilDownloadSession>();
  return session ? session->takePendingDownloadedExePath() : QString();
}

void ExportController::setWkhtmltopdfDownloadTestOverrides(ServiceLocator &p_services,
                                                           const QString &p_installDir,
                                                           const QString &p_program,
                                                           bool p_createConsole) {
  WindowsUtilDownloadSession::ensureIn(p_services)
      ->setTestOverrides(p_installDir, p_program, p_createConsole);
}

void ExportController::clearWkhtmltopdfDownloadTestOverrides(ServiceLocator &p_services) {
  if (auto *session = p_services.get<WindowsUtilDownloadSession>()) {
    session->clearTestOverrides();
  }
}

void ExportController::shutdownWkhtmltopdfDownloadForTesting(ServiceLocator &p_services) {
  if (auto *session = p_services.get<WindowsUtilDownloadSession>()) {
    session->resetForTesting();
  }
}
#endif
