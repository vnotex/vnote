#include "notearchiveassets.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <utils/pathutils.h>

#include "commentservice.h"
#include "notebookcoreservice.h"

using namespace vnotex;

namespace {
QByteArray digest(const QString &p_path) {
  const QFileInfo info(p_path);
  QFile file(p_path);
  if (info.isSymLink() || info.isJunction() || !info.isFile() || !file.open(QIODevice::ReadOnly))
    return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  if (!hash.addData(&file) || file.error() != QFile::NoError)
    return {};
  return hash.result();
}
} // namespace

QString NoteArchiveAssets::folder(NotebookCoreService &p_notebooks, const NodeIdentifier &p_node) {
  if (!p_node.notebookId.isEmpty())
    return p_notebooks.getAttachmentsFolder(p_node.notebookId, p_node.relativePath);
  const QFileInfo file(p_node.relativePath);
  const auto stem = file.completeBaseName();
  return file.dir().filePath((stem.isEmpty() ? file.fileName() : stem) + QStringLiteral("_assets"));
}

bool NoteArchiveAssets::safeFolder(const QString &p_base, const QString &p_folder) {
  if (!QDir::isAbsolutePath(p_base) || !QDir::isAbsolutePath(p_folder) ||
      !PathUtils::pathContains(p_base, p_folder))
    return false;
  auto current = p_base;
  for (const auto &part : QDir(p_base).relativeFilePath(p_folder).split(QLatin1Char('/'))) {
    const QFileInfo child(QDir(current), part);
    if (part == QLatin1String(".") || !child.isDir() || child.isSymLink() || child.isJunction())
      return false;
    current = child.absoluteFilePath();
  }
  return true;
}

bool NoteArchiveAssets::validSources(NotebookCoreService &p_notebooks) const {
  if (!source.isValid() || !source.isFileBacked() || source.isEncrypted() || source.isReadOnly() ||
      sourceFolder != folder(p_notebooks, source.nodeId()) ||
      !safeFolder(source.getResourceBasePath(), sourceFolder))
    return false;
  for (const auto &name : names) {
    const QFileInfo file(QDir(sourceFolder), name);
    if (name.isEmpty() || name != file.fileName() || name.contains(QLatin1Char('\\')) ||
        name.contains(QLatin1Char(':')) || name.contains(QChar::Null) ||
        name.compare(CommentService::storeFileName(), Qt::CaseInsensitive) == 0 ||
        name == QLatin1String(".gitkeep") || !file.isFile() || file.isSymLink() ||
        file.isJunction() || !file.isReadable())
      return false;
  }
  return true;
}

bool NoteArchiveAssets::stage(NotebookCoreService &p_notebooks, const NodeIdentifier &p_target,
                              const QString &p_path, QByteArray &p_body) {
  const auto dest = folder(p_notebooks, p_target);
  const auto base = source.getResourceBasePath();
  // The two folders are siblings in the same managed assets root. Reserve a fresh leaf;
  // never merge with a pre-existing tree or overwrite a dangling link.
  if (dest.isEmpty() || QFileInfo(dest).absolutePath() != QFileInfo(sourceFolder).absolutePath() ||
      !QDir().mkdir(dest))
    return false;
  m_createdFolder = dest;
  if (!safeFolder(base, dest))
    return false;
  p_body = render(QDir(base).relativeFilePath(dest));
  if (p_body.isEmpty())
    return false;
  const auto bodyHash = QCryptographicHash::hash(p_body, QCryptographicHash::Sha256);
  const bool bundled = source.isAttachmentSupported();
  const auto indexed = bundled ? source.listAttachments() : QJsonArray();
  const auto unindexed = bundled ? source.listUnindexedAttachments() : QJsonArray();
  QStringList attachments;
  for (const auto &name : names) {
    const bool attachment = indexed.contains(name);
    if (bundled && !attachment && !unindexed.contains(name))
      return false;
    const auto src = QDir(sourceFolder).filePath(name);
    const auto target = QDir(dest).filePath(name);
    if (!QFile::copy(src, target))
      return false;
    const auto hash = digest(target);
    copies.append({src, target, p_path, hash, bodyHash, attachment});
    if (hash.isEmpty() || hash != digest(src))
      return false;
    if (attachment)
      attachments.append(name);
  }
  if (!attachments.isEmpty()) {
    attachments.sort();
    m_indexed = true;
    if (!p_notebooks.updateFileAttachments(p_target.notebookId, p_target.relativePath, attachments))
      return false;
  }
  return true;
}

void NoteArchiveAssets::rollback(NotebookCoreService &p_notebooks, const NodeIdentifier &p_target) {
  if (m_createdFolder.isEmpty())
    return;
  if (m_indexed)
    p_notebooks.updateFileAttachments(p_target.notebookId, p_target.relativePath, {});
  for (const auto &copy : std::as_const(copies))
    QFile::remove(copy.copyPath);
  QDir().rmdir(m_createdFolder);
  copies.clear();
}

bool ArchivedAsset::unchanged() const {
  const auto base = QFileInfo(archivePath).absolutePath();
  return NoteArchiveAssets::safeFolder(base, QFileInfo(sourcePath).absolutePath()) &&
         NoteArchiveAssets::safeFolder(base, QFileInfo(copyPath).absolutePath()) &&
         digest(sourcePath) == assetHash && digest(copyPath) == assetHash &&
         digest(archivePath) == archiveHash;
}

bool NoteArchiveAssets::unchanged() const {
  for (const auto &copy : copies) {
    if (!copy.unchanged())
      return false;
  }
  return true;
}
