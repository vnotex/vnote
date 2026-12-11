#ifndef EXPORTCONTROLLER_H
#define EXPORTCONTROLLER_H

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVector>

#include <core/exportcontext.h>
#include <export/exportdata.h>

class QWidget;

namespace vnotex {

class Exporter;
struct ExportFileInfo;
class ServiceLocator;

class ExportController : public QObject {
  Q_OBJECT

public:
  explicit ExportController(ServiceLocator &p_services, QObject *p_parent = nullptr);
  ExportController(ServiceLocator &p_services, QWidget *p_widgetParent,
                   QObject *p_parentObject = nullptr);

  void doExport(const ExportOption &p_option, const ExportContext &p_context);
  // Metadata-only preview of the selected, unprotected on-disk sources.
  // Returns canonical, deduplicated types without reading content or saving buffers.
  QStringList sourceFileTypes(const ExportOption &p_option, const ExportContext &p_context);
  void stop();
  bool isExporting() const;

#ifdef Q_OS_WIN
  bool downloadWkhtmltopdf();
  bool downloadPandoc();
  bool isDownloadingUtil() const;
  QString takePendingDownloadedWkhtmltopdfPath();

  static void setWkhtmltopdfDownloadTestOverrides(ServiceLocator &p_services,
                                                  const QString &p_installDir,
                                                  const QString &p_program = QString(),
                                                  bool p_createConsole = false);
  static void clearWkhtmltopdfDownloadTestOverrides(ServiceLocator &p_services);
  static void shutdownWkhtmltopdfDownloadForTesting(ServiceLocator &p_services);
#endif

  // Returns true if a resolved buffer node identifies a real, on-disk exportable
  // file (i.e. not a virtual/unsaved buffer such as vx://home). Shared by the
  // export dialog's availability check and collectWorkspaceFiles so the two
  // cannot drift out of sync.
  static bool isExportableNode(const NodeIdentifier &p_nodeId);

signals:
  void exportFinished(const QStringList &p_outputFiles);
  void progressUpdated(int p_val, int p_maximum);
  void logRequested(const QString &p_log);
  void utilDownloadStateChanged(bool p_downloading);
  void wkhtmltopdfDownloaded(const QString &p_exePath);
  void pandocDownloaded(const QString &p_exePath);

private:
  Exporter *ensureExporter();
  void collectExportFiles(const QString &p_notebookId, const QString &p_folderPath,
                          bool p_recursive, bool p_exportAttachments,
                          QVector<ExportFileInfo> &p_files, QStringList &p_protectedFiles);
  void collectWorkspaceFiles(const QString &p_workspaceId, bool p_exportAttachments,
                             QVector<ExportFileInfo> &p_files, QStringList &p_protectedFiles);
  bool isProtectedExportSource(const NodeIdentifier &p_nodeId, const QString &p_path) const;
  bool refuseProtectedBatch(const QStringList &p_protectedFiles);
  QString fileTypeName(const QString &p_filePath) const;
  QString normalizedRelativePath(const QString &p_relativePath) const;
  QString notebookBatchName(const QString &p_notebookId) const;
  QString folderBatchName(const QString &p_notebookId, const QString &p_folderPath) const;
  QString workspaceBatchName(const QString &p_workspaceId) const;

  ServiceLocator &m_services;
  QPointer<QWidget> m_widgetParent;
  QPointer<Exporter> m_exporter;
  bool m_isExporting = false;
};

} // namespace vnotex

#endif // EXPORTCONTROLLER_H
