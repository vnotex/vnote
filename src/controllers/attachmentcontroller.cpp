#include "attachmentcontroller.h"

#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QTemporaryDir>
#include <QUrl>

#include <core/servicelocator.h>
#include <core/services/bufferservice.h>
#include <core/services/commentservice.h>
#include <core/services/notebookcoreservice.h>
#include <utils/clipboardutils.h>
#include <utils/pathutils.h>

using namespace vnotex;

AttachmentController::AttachmentController(ServiceLocator &p_services, QObject *p_parent)
    : QObject(p_parent), m_services(p_services) {}

void AttachmentController::setBuffer(Buffer2 *p_buffer) { m_buffer = p_buffer; }

void AttachmentController::addAttachments(const QStringList &p_files) {
  if (!m_buffer || !m_buffer->isValid() || m_buffer->isReadOnly() || p_files.isEmpty()) {
    return;
  }
  bool anyAdded = false;
  for (const auto &file : p_files) {
    QString result = m_buffer->insertAttachment(file);
    if (!result.isEmpty()) {
      anyAdded = true;
    }
  }

  if (anyAdded) {
    emit attachmentAdded();
  }
}

void AttachmentController::scanAttachments(const QStringList &p_excludedPaths) {
  if (!m_buffer || !m_buffer->isValid() || !m_buffer->isAttachmentSupported() ||
      m_buffer->isReadOnly()) {
    return;
  }
  auto *notebookService = m_services.get<NotebookCoreService>();
  if (!notebookService) {
    qWarning() << "scanAttachments: notebook service unavailable";
    return;
  }
  auto *bufferService = m_services.get<BufferService>();
  if (bufferService && bufferService->removeObsoleteAttachments(*m_buffer)) {
    emit attachmentDeleted();
  }
  const auto candidates = m_buffer->listUnindexedAttachments();
  if (candidates.isEmpty()) {
    return;
  }
  const auto nodeId = m_buffer->nodeId();
  const auto folder = notebookService->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath);
  if (folder.isEmpty()) {
    return;
  }
  const QDir directory(folder);
  const auto normalizedPath = [](const QString &p_path) {
    const QFileInfo info(p_path);
    if (p_path.isEmpty() || !info.isAbsolute() || !PathUtils::isLocalFile(p_path)) {
      return QString();
    }
    const auto canonical = info.canonicalFilePath();
    return PathUtils::normalizePath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
  };
  QSet<QString> excluded;
  for (const auto &path : p_excludedPaths) {
    const auto normalized = normalizedPath(path);
    if (!normalized.isEmpty()) {
      excluded.insert(normalized);
    }
  }
  for (const auto &attachment : m_buffer->listAttachments()) {
    excluded.insert(normalizedPath(directory.filePath(attachment.toString())));
  }
  excluded.insert(normalizedPath(directory.filePath(CommentService::storeFileName())));
  const auto gitkeep = normalizedPath(directory.filePath(QStringLiteral(".gitkeep")));

  bool anyAdded = false;
  for (const auto &candidate : candidates) {
    const auto name = candidate.toString();
    const auto path = directory.filePath(name);
    const auto normalized = normalizedPath(path);
    if (excluded.contains(normalized) || (normalized == gitkeep && QFileInfo(path).size() == 0)) {
      continue;
    }
    if (m_buffer->registerAttachment(name)) {
      anyAdded = true;
    }
  }
  if (anyAdded) {
    emit attachmentAdded();
  }
}

void AttachmentController::openAttachments(const QStringList &p_filenames) {
  if (!m_buffer || !m_buffer->isValid() || p_filenames.isEmpty()) {
    return;
  }

  auto *bufferSvc = m_services.get<BufferService>();
  if (!bufferSvc) {
    return;
  }

  QString folder = m_buffer->getAttachmentsFolder();
  if (folder.isEmpty()) {
    return;
  }

  for (const auto &name : p_filenames) {
    QString path = folder + QLatin1Char('/') + name;
    NodeIdentifier nodeId;
    nodeId.relativePath = path;
    bufferSvc->openBuffer(nodeId, FileOpenSettings());
  }
}

void AttachmentController::deleteAttachments(const QStringList &p_filenames) {
  if (!m_buffer || !m_buffer->isValid() || m_buffer->isReadOnly() || p_filenames.isEmpty()) {
    return;
  }

  bool anyDeleted = false;
  for (const auto &name : p_filenames) {
    if (m_buffer->deleteAttachment(name)) {
      anyDeleted = true;
    }
  }

  if (anyDeleted) {
    emit attachmentDeleted();
  }
}

void AttachmentController::startRename(const QModelIndex &p_index) {
  if (m_buffer && m_buffer->isValid() && !m_buffer->isReadOnly() && p_index.isValid()) {
    emit renameRequested(p_index);
  }
}

void AttachmentController::openAttachmentsFolder() {
  if (!m_buffer || !m_buffer->isValid()) {
    return;
  }

  QString folder = m_buffer->getAttachmentsFolder();
  if (!folder.isEmpty()) {
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
  }
}

void AttachmentController::copyAttachmentPaths(const QStringList &p_filenames) {
  if (!m_buffer || !m_buffer->isValid() || p_filenames.isEmpty()) {
    return;
  }

  QString folder = m_buffer->getAttachmentsFolder();
  QStringList paths;
  paths.reserve(p_filenames.size());
  for (const auto &name : p_filenames) {
    paths.append(QDir::toNativeSeparators(folder + QLatin1Char('/') + name));
  }

  ClipboardUtils::setTextToClipboard(paths.join(QLatin1Char('\n')));
}

QString AttachmentController::normalizeSelectedTextForAttachment(const QString &p_selectedText) {
  QString normalized = p_selectedText;
  normalized.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  normalized.replace(QChar::LineSeparator, QLatin1Char('\n'));
  return normalized;
}

bool AttachmentController::isValidAttachmentFileName(const QString &p_name) {
  if (p_name.isEmpty() || p_name == QLatin1String(".") || p_name == QLatin1String("..") ||
      p_name.contains(QChar::Null)) {
    return false;
  }
  if (p_name.compare(CommentService::storeFileName(), Qt::CaseInsensitive) == 0) {
    return false;
  }
  return PathUtils::isLegalFileName(p_name);
}

QString AttachmentController::formatMarkdownAttachmentLink(const QString &p_baseDir,
                                                           const QString &p_attachmentAbsPath,
                                                           const QString &p_displayName,
                                                           bool p_prependDot) {
  if (p_baseDir.isEmpty() || p_attachmentAbsPath.isEmpty() || p_displayName.isEmpty()) {
    return QString();
  }
  const QString relPath =
      QDir::fromNativeSeparators(PathUtils::relativePath(p_baseDir, p_attachmentAbsPath));
  if (relPath.isEmpty()) {
    return QString();
  }
  QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(relPath, "/"));
  if (p_prependDot) {
    PathUtils::prependDotIfRelative(encoded);
  }

  QString escapedLabel;
  escapedLabel.reserve(p_displayName.size() + 4);
  for (const QChar ch : p_displayName) {
    if (ch == QLatin1Char('\\') || ch == QLatin1Char('[') || ch == QLatin1Char(']')) {
      escapedLabel.append(QLatin1Char('\\'));
    }
    escapedLabel.append(ch);
  }
  return QStringLiteral("[%1](%2)").arg(escapedLabel, encoded);
}

AttachmentController::PromoteAttachmentResult
AttachmentController::createAttachmentWithContent(ServiceLocator *p_services, Buffer2 &p_buffer,
                                                  const QString &p_fileName,
                                                  const QString &p_content) {
  PromoteAttachmentResult result;
  const QString trimmedName = p_fileName.trimmed();
  if (!isValidAttachmentFileName(trimmedName)) {
    result.errorMessage = tr("Invalid attachment file name.");
    return result;
  }
  if (!p_buffer.isValid() || !p_buffer.isAttachmentSupported() || p_buffer.isReadOnly()) {
    result.errorMessage = tr("Attachments cannot be created for this note.");
    return result;
  }

  const NodeIdentifier nodeId = p_buffer.nodeId();
  QTemporaryDir tempDir;
  if (!tempDir.isValid()) {
    result.errorMessage =
        tr("Failed to prepare temporary file for attachment \"%1\".").arg(trimmedName);
    return result;
  }

  const QString tempFilePath = tempDir.filePath(trimmedName);
  {
    QFile tempFile(tempFilePath);
    if (!tempFile.open(QIODevice::WriteOnly)) {
      result.errorMessage =
          tr("Failed to prepare temporary file for attachment \"%1\".").arg(trimmedName);
      return result;
    }
    const QByteArray utf8 = p_content.toUtf8();
    if ((!utf8.isEmpty() && tempFile.write(utf8) != utf8.size()) || !tempFile.flush()) {
      result.errorMessage =
          tr("Failed to write temporary file for attachment \"%1\".").arg(trimmedName);
      return result;
    }
    tempFile.close();
  }

  const QString actualFilename = p_buffer.insertAttachment(tempFilePath);
  if (actualFilename.isEmpty()) {
    result.errorMessage = tr("Failed to create attachment \"%1\".").arg(trimmedName);
    return result;
  }
  result.filename = actualFilename;

  auto *nbSvc = p_services ? p_services->get<NotebookCoreService>() : nullptr;
  const QString folder =
      nbSvc ? nbSvc->getAttachmentsFolder(nodeId.notebookId, nodeId.relativePath) : QString();
  if (folder.isEmpty() || !QDir::isAbsolutePath(folder)) {
    result.errorMessage = tr("Unable to resolve created attachment path.");
    return result;
  }

  result.absolutePath = QDir(folder).filePath(actualFilename);
  return result;
}

bool AttachmentController::verifyCreatedAttachmentMatches(
    ServiceLocator *p_services, const QString &p_bufferId, const NodeIdentifier &p_nodeId,
    const QString &p_resolvedPath, const QString &p_filename, const QByteArray &p_expectedUtf8) {
  if (!p_services || p_bufferId.isEmpty() || p_filename.isEmpty()) {
    return false;
  }
  auto *bufSvc = p_services->get<BufferService>();
  auto *nbSvc = p_services->get<NotebookCoreService>();
  if (!bufSvc || !nbSvc) {
    return false;
  }
  const Buffer2 live = bufSvc->getBufferHandle(p_bufferId);
  if (!live.isValid() || !live.isAttachmentSupported() || live.isReadOnly() ||
      live.nodeId() != p_nodeId || live.resolvedPath() != p_resolvedPath) {
    return false;
  }
  const QJsonArray indexed = live.listAttachments();
  bool isIndexed = false;
  for (const auto &entry : indexed) {
    if (entry.toString() == p_filename) {
      isIndexed = true;
      break;
    }
  }
  if (!isIndexed) {
    return false;
  }
  const QString folder = nbSvc->getAttachmentsFolder(p_nodeId.notebookId, p_nodeId.relativePath);
  if (folder.isEmpty() || !QDir::isAbsolutePath(folder)) {
    return false;
  }
  const QString absPath = QDir(folder).filePath(p_filename);
  const QFileInfo info(absPath);
  if (!info.exists() || !info.isFile() || info.isSymLink() ||
      info.size() != p_expectedUtf8.size()) {
    return false;
  }
  QFile file(absPath);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  return file.readAll() == p_expectedUtf8;
}

bool AttachmentController::rollbackCreatedAttachment(
    ServiceLocator *p_services, const QString &p_bufferId, const NodeIdentifier &p_nodeId,
    const QString &p_resolvedPath, const QString &p_filename, const QByteArray &p_expectedUtf8) {
  if (!verifyCreatedAttachmentMatches(p_services, p_bufferId, p_nodeId, p_resolvedPath, p_filename,
                                      p_expectedUtf8)) {
    return false;
  }
  auto *bufSvc = p_services->get<BufferService>();
  const Buffer2 live = bufSvc->getBufferHandle(p_bufferId);
  return bufSvc->deleteAttachment(
      live, p_filename,
      [p_services, p_bufferId, p_nodeId, p_resolvedPath, p_filename, p_expectedUtf8]() {
        return verifyCreatedAttachmentMatches(p_services, p_bufferId, p_nodeId, p_resolvedPath,
                                              p_filename, p_expectedUtf8);
      });
}
