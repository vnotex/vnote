#ifndef ATTACHMENTCONTROLLER_H
#define ATTACHMENTCONTROLLER_H

#include <QModelIndex>
#include <QObject>
#include <QStringList>
#include <core/nodeidentifier.h>

namespace vnotex {

class Buffer2;
class ServiceLocator;

// Controller for attachment operations on the current buffer.
// Mediates between UI (popup) and Buffer2 API for add, open, delete,
// rename, open folder, and copy path actions.
class AttachmentController : public QObject {
  Q_OBJECT

public:
  struct PromoteAttachmentResult {
    QString filename;
    QString absolutePath;
    QString errorMessage;

    bool isSuccess() const { return !filename.isEmpty() && !absolutePath.isEmpty(); }
  };

  explicit AttachmentController(ServiceLocator &p_services, QObject *p_parent = nullptr);

  // Set the current buffer whose attachments are managed.
  void setBuffer(Buffer2 *p_buffer);

  // Copy the given files into the buffer's attachments folder.
  // The caller (view) owns the file dialog; this never shows UI.
  void addAttachments(const QStringList &p_files);

  // Remove missing attachment entries and register unindexed files in place,
  // excluding local paths owned by the viewer. Never delete files or edit note content.
  void scanAttachments(const QStringList &p_excludedPaths);

  // Open attachments through the standard buffer/view-window flow.
  void openAttachments(const QStringList &p_filenames);

  // Delete the given attachments.
  // The caller (view) owns the confirmation dialog; this never shows UI.
  void deleteAttachments(const QStringList &p_filenames);

  // Request a view-owned rename editor for the given model index.
  void startRename(const QModelIndex &p_index);

  // Open the attachments folder in the system file manager.
  void openAttachmentsFolder();

  // Copy full paths of attachments to the system clipboard.
  void copyAttachmentPaths(const QStringList &p_filenames);

  // Normalize Qt selection text (ParagraphSeparator/LineSeparator -> '\n').
  static QString normalizeSelectedTextForAttachment(const QString &p_selectedText);

  // Validate a candidate attachment filename (single legal basename, not "."/"..",
  // and not the reserved comment sidecar filename).
  static bool isValidAttachmentFileName(const QString &p_name);

  // Format a Markdown link `[escapedDisplay](encodedRelativePath)` to an attachment.
  static QString formatMarkdownAttachmentLink(const QString &p_baseDir,
                                              const QString &p_attachmentAbsPath,
                                              const QString &p_displayName, bool p_prependDot);

  // Create a new attachment on @p_buffer with UTF-8 encoded @p_content and requested @p_fileName.
  // On partial failure after insertion, result.filename is still populated so the caller can
  // roll back the created attachment.
  static PromoteAttachmentResult createAttachmentWithContent(ServiceLocator *p_services,
                                                             Buffer2 &p_buffer,
                                                             const QString &p_fileName,
                                                             const QString &p_content);

  // Verify that the created attachment still exists, is indexed on the original note,
  // and matches @p_expectedUtf8.
  static bool verifyCreatedAttachmentMatches(ServiceLocator *p_services, const QString &p_bufferId,
                                             const NodeIdentifier &p_nodeId,
                                             const QString &p_resolvedPath,
                                             const QString &p_filename,
                                             const QByteArray &p_expectedUtf8);

  // Ownership- and content-checked rollback for an attachment created by promote-as-attachment.
  static bool rollbackCreatedAttachment(ServiceLocator *p_services, const QString &p_bufferId,
                                        const NodeIdentifier &p_nodeId,
                                        const QString &p_resolvedPath, const QString &p_filename,
                                        const QByteArray &p_expectedUtf8);

signals:
  void renameRequested(const QModelIndex &p_index);
  void attachmentAdded();
  void attachmentDeleted();

private:
  ServiceLocator &m_services;
  Buffer2 *m_buffer = nullptr;
};

} // namespace vnotex

#endif // ATTACHMENTCONTROLLER_H
